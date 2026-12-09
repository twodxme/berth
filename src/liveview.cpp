#include "liveview.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <unistd.h>

namespace {
constexpr int SlotTotal = PadLayout::GridCount + PadLayout::StripCount;

QString slotPath(const QString &dir, int position)
{
    return QDir(dir).filePath(QString("slot-%1.png").arg(PadLayout::slotFor(position), 2, 10, QChar('0')));
}
}  // namespace

QString LiveView::defaultLiveDir()
{
    QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (runtime.isEmpty())
        runtime = QString("/run/user/%1").arg(getuid());
    return runtime + "/streamdock/live";
}

LiveView::LiveView(QString liveDir, QObject *parent)
    : LiveView(std::move(liveDir), Commands{}, ServiceCheckMs, parent)
{
}

LiveView::LiveView(QString liveDir, Commands commands, int pollMs, QObject *parent)
    : QObject(parent), m_dir(liveDir.isEmpty() ? defaultLiveDir() : std::move(liveDir)), m_commands(std::move(commands))
{
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &LiveView::refresh);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &LiveView::refresh);
    init(pollMs);
}

LiveView::~LiveView()
{
    if (m_start) {
        m_start->disconnect(this);
        m_start->kill();
        m_start->waitForFinished(1000);
    }
    if (m_check) {
        m_check->disconnect(this);
        m_check->kill();
        m_check->waitForFinished(1000);
    }
}

void LiveView::init(int pollMs)
{
    // The files are followed by the watcher, so this slow tick is for the
    // service's state, which no file tells: is-active runs once per tick at
    // most. The files are read again with it, which costs a few stats.
    m_poll.setInterval(pollMs);
    connect(&m_poll, &QTimer::timeout, this, [this] {
        refresh();
        checkService();
    });
    m_poll.start();
    refresh();
    checkService();
}

QUrl LiveView::slotUrl(int position) const
{
    if (position < 0 || position >= SlotTotal)
        return {};
    const QString path = slotPath(m_dir, position);
    if (!QFileInfo::exists(path))
        return {};
    QUrl url = QUrl::fromLocalFile(path);
    url.setQuery(QString("r=%1").arg(m_revision));
    return url;
}

void LiveView::setStartError(const QString &message)
{
    if (message == m_startError)
        return;
    m_startError = message;
    ++m_revision;
    emit changed();
}

void LiveView::startService()
{
    if (m_start || m_commands.start.isEmpty())
        return;
    const QString program = m_commands.start.first();
    m_start = new QProcess(this);
    connect(m_start, &QProcess::errorOccurred, this, [this, program](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        m_start->deleteLater();
        m_start = nullptr;
        setStartError(tr("Could not run %1 to start the service").arg(program));
    });
    connect(m_start, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        const QString err = QString::fromUtf8(m_start->readAllStandardError()).trimmed();
        m_start->deleteLater();
        m_start = nullptr;
        if (status == QProcess::NormalExit && code == 0) {
            checkService();
            return;
        }
        setStartError(err.isEmpty() ? tr("Starting the service failed (exit %1)").arg(code) : err);
    });
    m_start->start(program, m_commands.start.mid(1));
}

void LiveView::checkService()
{
    if (m_commands.isActive.isEmpty() && !m_checked) {
        m_checked = true;  // nothing to ask: what there is, is known
        emit changed();
    }
    if (m_check || m_commands.isActive.isEmpty())
        return;  // one check at a time
    m_check = new QProcess(this);
    connect(m_check, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        const bool running = status == QProcess::NormalExit && code == 0;
        m_check->deleteLater();
        m_check = nullptr;
        if (running != m_running || !m_checked) {
            m_checked = true;
            m_running = running;
            if (running)
                m_startError.clear();
            ++m_revision;
            emit changed();
        }
    });
    connect(m_check, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        m_check->deleteLater();
        m_check = nullptr;
        if (m_running || !m_checked) {
            m_checked = true;
            m_running = false;
            ++m_revision;
            emit changed();
        }
    });
    m_check->start(m_commands.isActive.first(), m_commands.isActive.mid(1));
}

void LiveView::readState()
{
    QFile file(QDir(m_dir).filePath("state.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        if (m_lastState.isEmpty() && !m_connected && m_setFolder.isEmpty())
            return;
        // File gone: everything false/empty.
        m_lastState.clear();
        m_connected = m_asleep = m_night = false;
        m_desktopAvailable = true;
        m_setFolder = m_setName = m_page = m_pickedFolder = m_byApp = m_error = m_warning = QString();
        return;
    }
    const QByteArray raw = file.readAll();
    if (raw == m_lastState)
        return;
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return;  // half-written: keep the previous values
    m_lastState = raw;
    const QJsonObject o = doc.object();
    m_connected = o.value("connected").toBool();
    m_asleep = o.value("asleep").toBool();
    m_setFolder = o.value("set").toString();
    m_setName = o.value("set_name").toString();
    m_page = o.value("page").toString();
    m_pickedFolder = o.value("picked").toString();
    m_byApp = o.value("by_app").toString();  // null: no rule
    m_night = o.value("night").toBool();
    // An older service writes no `desktop`: nothing to warn about.
    m_desktopAvailable = o.value("desktop").toString() != "unavailable";
    m_error = o.value("error").toString();
    m_warning = o.value("warning").toString();

    const QJsonObject in = o.value("input").toObject();
    const QString id = in.value("id").toString();
    const double at = in.value("at").toDouble();
    const bool first = !m_stateSeen;
    m_stateSeen = true;
    if (id.isEmpty() || at <= m_inputAt)
        return;
    m_inputAt = at;
    if (!first)
        emit input(id);
}

void LiveView::rearm()
{
    // A replaced file drops out of the watcher; watch whatever exists now.
    // The live folder's parent (and its parent, while that one is missing
    // too) is watched as well, so a folder that is made or removed later,
    // when the service starts or stops, is noticed without polling.
    const QString state = QDir(m_dir).filePath("state.json");
    const QString parent = QFileInfo(m_dir).absolutePath();
    const QString grandparent = QFileInfo(parent).absolutePath();
    QStringList wanted;
    for (const QString &path : {m_dir, state, parent})
        if (QFileInfo::exists(path))
            wanted << path;
    if (!QFileInfo::exists(parent) && QFileInfo::exists(grandparent))
        wanted << grandparent;
    const QStringList watched = m_watcher.files() + m_watcher.directories();
    for (const QString &path : watched)
        if (!wanted.contains(path))
            m_watcher.removePath(path);
    for (const QString &path : std::as_const(wanted))
        if (!watched.contains(path))
            m_watcher.addPath(path);
}

void LiveView::refresh()
{
    const bool wasConnected = m_connected, wasAsleep = m_asleep, wasNight = m_night,
               wasDesktop = m_desktopAvailable;
    const QString f = m_setFolder, n = m_setName, pg = m_page, p = m_pickedFolder, b = m_byApp, e = m_error, w = m_warning;
    readState();
    bool dirty = wasConnected != m_connected || wasAsleep != m_asleep || wasNight != m_night
                 || wasDesktop != m_desktopAvailable || f != m_setFolder || n != m_setName || pg != m_page
                 || p != m_pickedFolder || b != m_byApp || e != m_error || w != m_warning;

    for (int i = 0; i < SlotTotal; ++i) {
        const QFileInfo info(slotPath(m_dir, i));
        SlotStamp stamp;
        if (info.exists())
            stamp = {info.size(), info.lastModified().toMSecsSinceEpoch() + 1};
        if (!(stamp == m_stamps[i])) {
            m_stamps[i] = stamp;
            dirty = true;
        }
    }
    rearm();
    if (dirty) {
        ++m_revision;
        emit changed();
    }
}
