#include "iconcatalog.h"

#include "driver.h"

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTimer>
#include <memory>

namespace {
constexpr int kMaxRenders = 4;
constexpr int kListTimeoutMs = 30000;

// A name from the service becomes a file name, so anything that could leave
// the cache folder is left out.
bool usableName(const QString &name)
{
    return !name.isEmpty() && !name.startsWith('.') && !name.contains('/') && !name.contains('\\');
}
}  // namespace

IconCatalog::IconCatalog(Driver *driver, QString cacheDir, QObject *parent)
    : QObject(parent), m_driver(driver), m_cacheDir(std::move(cacheDir))
{
    if (m_cacheDir.isEmpty())
        m_cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/icons";

    connect(m_driver, &Driver::finished, this, [this](const QString &op, const QJsonValue &result) {
        if (op != "renderKey" || !m_loading)
            return;
        --m_inFlight;
        const QString path = result.toString();
        if (QFileInfo(path).dir() == QDir(m_cacheDir) && QFile::exists(path))
            emit previewReady(QFileInfo(path).completeBaseName());
        pump();
    });
    // A failed render leaves that icon without a preview; the others go on.
    connect(m_driver, &Driver::failed, this, [this](const QString &op, const QString &) {
        if (op != "renderKey" || !m_loading)
            return;
        --m_inFlight;
        pump();
    });
}

QString IconCatalog::previewPath(const QString &name) const { return m_cacheDir + "/" + name + ".png"; }

QUrl IconCatalog::previewUrl(const QString &name) const
{
    if (!usableName(name) || !QFile::exists(previewPath(name)))
        return {};
    return QUrl::fromLocalFile(previewPath(name));
}

void IconCatalog::fail(const QString &message)
{
    m_loading = false;
    if (!m_names.isEmpty()) {
        m_names.clear();
        emit changed();
    }
    emit failed(message);
}

void IconCatalog::load()
{
    if (m_loading)
        return;
    m_loading = true;
    m_queue.clear();
    m_inFlight = 0;

    // `icons` prints one name per line, not JSON, so Driver cannot run it.
    auto *process = new QProcess(this);
    auto done = std::make_shared<bool>(false);
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, [=] {
        if (*done)
            return;
        *done = true;
        process->disconnect(this);
        process->kill();
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        fail(tr("streamdock did not answer"));
    });
    timer->start(kListTimeoutMs);

    connect(process, &QProcess::errorOccurred, this, [=](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || *done)
            return;
        *done = true;
        process->deleteLater();
        fail(tr("streamdock is not installed or not runnable"));
    });
    connect(process, &QProcess::finished, this, [=](int exitCode, QProcess::ExitStatus status) {
        if (*done)
            return;
        *done = true;
        const QByteArray out = process->readAllStandardOutput();
        const QString err = QString::fromUtf8(process->readAllStandardError()).trimmed();
        process->deleteLater();
        if (status != QProcess::NormalExit || exitCode != 0)
            return fail(err.contains("No such command") ? Driver::tooOldMessage()
                        : !err.isEmpty()                ? err
                                                        : tr("streamdock did not list its icons"));
        listed(out);
    });
    process->start(m_driver->program(), {"icons"});
    process->closeWriteChannel();
}

void IconCatalog::listed(const QByteArray &out)
{
    QStringList names;
    for (const QString &line : QString::fromUtf8(out).split('\n', Qt::SkipEmptyParts)) {
        const QString name = line.trimmed();
        if (usableName(name) && !names.contains(name))
            names << name;
    }
    names.sort();
    m_names = names;
    emit changed();

    QDir().mkpath(m_cacheDir);
    for (const QString &name : m_names)
        if (!QFile::exists(previewPath(name)))
            m_queue.enqueue(name);
    pump();
}

void IconCatalog::pump()
{
    while (m_inFlight < kMaxRenders && !m_queue.isEmpty()) {
        const QString name = m_queue.dequeue();
        ++m_inFlight;
        m_driver->renderKey(QJsonObject{{"icon", name}, {"color", "foreground"}}, {}, previewPath(name));
    }
    if (m_inFlight == 0 && m_queue.isEmpty())
        m_loading = false;
}
