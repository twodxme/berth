#include "padsettings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include "driver.h"

namespace {
QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
}  // namespace

PadSettings::PadSettings(Driver *driver, const QString &setsRoot, QObject *parent)
    : QObject(parent), m_driver(driver)
{
    const QString root = !setsRoot.isEmpty()
        ? setsRoot
        : QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/streamdock";
    m_padFile = QDir(root).filePath("pad.yaml");

    connect(m_driver, &Driver::finished, this, &PadSettings::onFinished);
    connect(m_driver, &Driver::failed, this, &PadSettings::onFailed);

    m_throttle.setSingleShot(true);
    m_throttle.setInterval(ThrottleMs);
    connect(&m_throttle, &QTimer::timeout, this, &PadSettings::sendNext);

    // pad.yaml is replaced atomically, which drops the watch on the file:
    // the folder's watch sees the new one arrive, and the file is watched
    // again once the burst of events settles.
    m_watchDebounce.setSingleShot(true);
    m_watchDebounce.setInterval(WatchDebounceMs);
    connect(&m_watchDebounce, &QTimer::timeout, this, &PadSettings::onFileEvent);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_watchDebounce, qOverload<>(&QTimer::start));
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_watchDebounce, qOverload<>(&QTimer::start));
    if (QFileInfo::exists(root))
        m_watcher.addPath(root);
    if (QFileInfo::exists(m_padFile))
        m_watcher.addPath(m_padFile);
    m_fileSeen = readFile(m_padFile);
}

void PadSettings::setBrightness(int value)
{
    value = qBound(0, value, 100);
    // Equal to the newest value asked for: nothing to send.
    if (value == m_brightness)
        return;
    m_brightness = value;
    emit brightnessChanged();
    change("brightness", value);
}

void PadSettings::setStyle(const QString &style)
{
    if (!styles().contains(style) || style == m_style)
        return;
    m_style = style;
    emit styleChanged();
    change("style", style);
}

void PadSettings::setClearOnExit(bool clear)
{
    if (clear == m_clearOnExit)
        return;
    m_clearOnExit = clear;
    emit clearOnExitChanged();
    change("clearOnExit", clear);
}

void PadSettings::setAwayOff(bool off)
{
    if (off == m_awayOff)
        return;
    m_awayOff = off;
    emit awayOffChanged();
    change("awayOff", off);
}

void PadSettings::setNightDim(bool dim)
{
    if (dim == m_nightDim)
        return;
    m_nightDim = dim;
    emit nightDimChanged();
    change("nightDim", dim);
}

void PadSettings::setNightBrightness(int value)
{
    value = qBound(0, value, 100);
    if (value == m_nightBrightness)
        return;
    m_nightBrightness = value;
    emit nightBrightnessChanged();
    change("nightBrightness", value);
}

void PadSettings::refresh()
{
    m_errorFromChange = false;
    read();
}

void PadSettings::read()
{
    m_refreshWanted = true;
    sendNext();
}

void PadSettings::change(const QString &key, const QJsonValue &value)
{
    m_pending.insert(key, value);
    sendNext();
}

void PadSettings::sendNext()
{
    if (m_busy || m_throttle.isActive())
        return;
    if (!m_pending.isEmpty()) {
        // A change reports the settings back, so it answers a refresh too.
        const QJsonObject changes = m_pending;
        m_pending = {};
        m_refreshWanted = false;
        m_busy = m_busyWriting = true;
        m_throttle.start();
        m_driver->pad(changes);
    } else if (m_refreshWanted) {
        m_refreshWanted = false;
        m_busy = true;
        m_busyWriting = false;
        m_driver->pad();
    }
}

void PadSettings::apply(const QJsonObject &settings, bool fromChange)
{
    const QString diskStyle = settings.value("style").toString();
    const bool styleMoved = m_loaded && diskStyle != m_appliedStyle;
    m_appliedStyle = diskStyle;

    // A newer change of ours is on its way; its reply will tell.
    if (m_pending.isEmpty()) {
        const int brightness = settings.value("brightness").toInt();
        if (brightness != m_brightness) {
            m_brightness = brightness;
            emit brightnessChanged();
        }
        if (diskStyle != m_style) {
            m_style = diskStyle;
            emit styleChanged();
        }
        const bool clear = settings.value("clear_on_exit").toBool();
        if (clear != m_clearOnExit) {
            m_clearOnExit = clear;
            emit clearOnExitChanged();
        }
        // An older service leaves these out: pad.yaml's defaults.
        const bool away = settings.value("away_off").toBool(false);
        if (away != m_awayOff) {
            m_awayOff = away;
            emit awayOffChanged();
        }
        const bool night = settings.value("night_dim").toBool(false);
        if (night != m_nightDim) {
            m_nightDim = night;
            emit nightDimChanged();
        }
        const int nightBrightness = settings.value("night_brightness").toInt(25);
        if (nightBrightness != m_nightBrightness) {
            m_nightBrightness = nightBrightness;
            emit nightBrightnessChanged();
        }
    }
    if (!m_loaded) {
        m_loaded = true;
        emit loadedChanged();
    }
    if (fromChange || !m_errorFromChange) {
        m_errorFromChange = false;
        setError({});
    }
    if (styleMoved)
        emit styleApplied();
}

void PadSettings::setError(const QString &message)
{
    if (message == m_error)
        return;
    m_error = message;
    emit errorChanged();
}

void PadSettings::onFileEvent()
{
    if (QFileInfo::exists(m_padFile) && !m_watcher.files().contains(m_padFile))
        m_watcher.addPath(m_padFile);
    const QString root = QFileInfo(m_padFile).path();
    if (QFileInfo::exists(root) && !m_watcher.directories().contains(root))
        m_watcher.addPath(root);
    // Folder events also come from other files; only a new pad.yaml counts.
    const QByteArray contents = readFile(m_padFile);
    if (contents == m_fileSeen)
        return;
    m_fileSeen = contents;
    read();
}

void PadSettings::onFinished(const QString &op, const QJsonValue &result)
{
    if (op != "pad")
        return;
    m_busy = false;
    // Our own write replaced pad.yaml; the watcher must not read it again.
    if (m_busyWriting)
        m_fileSeen = readFile(m_padFile);
    apply(result.toObject(), m_busyWriting);
    sendNext();
}

void PadSettings::onFailed(const QString &op, const QString &message)
{
    if (op != "pad")
        return;
    m_busy = false;
    // A refused change leaves the properties showing what never landed.
    if (m_busyWriting && m_loaded)
        m_refreshWanted = true;
    if (m_busyWriting)
        m_errorFromChange = true;
    setError(message);
    sendNext();
}
