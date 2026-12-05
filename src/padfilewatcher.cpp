#include "padfilewatcher.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace {
QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
}  // namespace

PadFileWatcher::PadFileWatcher(const QString &setsRoot, QObject *parent) : QObject(parent)
{
    const QString root = !setsRoot.isEmpty()
        ? setsRoot
        : QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/streamdock";
    m_padFile = QDir(root).filePath("pad.yaml");

    m_debounce.setSingleShot(true);
    m_debounce.setInterval(DebounceMs);
    connect(&m_debounce, &QTimer::timeout, this, &PadFileWatcher::onEvent);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_debounce, qOverload<>(&QTimer::start));
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_debounce, qOverload<>(&QTimer::start));
    if (QFileInfo::exists(root))
        m_watcher.addPath(root);
    if (QFileInfo::exists(m_padFile))
        m_watcher.addPath(m_padFile);
    m_seen = readFile(m_padFile);
}

void PadFileWatcher::noteOwnWrite() { m_seen = readFile(m_padFile); }

void PadFileWatcher::onEvent()
{
    if (QFileInfo::exists(m_padFile) && !m_watcher.files().contains(m_padFile))
        m_watcher.addPath(m_padFile);
    const QString root = QFileInfo(m_padFile).path();
    if (QFileInfo::exists(root) && !m_watcher.directories().contains(root))
        m_watcher.addPath(root);
    const QByteArray contents = readFile(m_padFile);
    if (contents == m_seen)
        return;
    m_seen = contents;
    emit changedElsewhere();
}
