#include "imagekeeper.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QSaveFile>

#include "animationimport.h"

namespace {
bool isAnimation(const QString &path) { return path.startsWith(QLatin1String("animations/")); }
}  // namespace

ImageKeeper::ImageKeeper(QObject *parent) : QObject(parent)
{
    // One worker: jobs run in the order they were asked for, so a restore
    // always sees every read queued before it.
    m_pool.setMaxThreadCount(1);
}

ImageKeeper::~ImageKeeper()
{
    // Running jobs use this object's mutex and hash: let them end first.
    m_pool.waitForDone();
}

void ImageKeeper::run(std::function<void()> job)
{
    ++m_running;
    m_pool.start([this, job = std::move(job)] {
        job();
        // Counted down on the window's thread, where busy() is read.
        QMetaObject::invokeMethod(this, [this] {
            if (--m_running == 0)
                emit idle();
        }, Qt::QueuedConnection);
    });
}

void ImageKeeper::keep(const QStringList &paths, const QString &dir)
{
    if (dir.isEmpty() || paths.isEmpty())
        return;
    QStringList wanted;
    {
        QMutexLocker lock(&m_mutex);
        for (const QString &path : paths)
            if (!m_bytes.contains(path))
                wanted << path;
    }
    if (wanted.isEmpty())
        return;
    const int generation = [this] {
        QMutexLocker lock(&m_mutex);
        return m_generation;
    }();
    run([this, wanted, dir, generation] {
        for (const QString &path : wanted)
            readOne(path, dir, generation);
    });
}

void ImageKeeper::readOne(const QString &path, const QString &dir, int generation)
{
    {
        QMutexLocker lock(&m_mutex);
        if (generation != m_generation || m_bytes.contains(path))
            return;
    }
    QFile file(QDir(dir).filePath(path));
    const qint64 most = isAnimation(path) ? MaxAnimationBytes : MaxPictureBytes;
    // A regular file only: never a pipe or a device.
    if (!QFileInfo(file.fileName()).isFile() || file.size() > most || !file.open(QIODevice::ReadOnly))
        return;
    const QByteArray bytes = file.readAll();
    QMutexLocker lock(&m_mutex);
    if (generation == m_generation && !m_bytes.contains(path))
        m_bytes.insert(path, bytes);
}

void ImageKeeper::clear()
{
    QMutexLocker lock(&m_mutex);
    ++m_generation;
    m_bytes.clear();
}

bool ImageKeeper::contains(const QString &path) const
{
    QMutexLocker lock(&m_mutex);
    return m_bytes.contains(path);
}

QByteArray ImageKeeper::bytes(const QString &path) const
{
    QMutexLocker lock(&m_mutex);
    return m_bytes.value(path);
}

void ImageKeeper::insert(const QString &path, const QByteArray &bytes)
{
    QMutexLocker lock(&m_mutex);
    m_bytes.insert(path, bytes);
}

void ImageKeeper::rememberSource(const QString &path, const QString &source)
{
    m_sources.insert(path, source);
}

void ImageKeeper::restoreThen(const QStringList &paths, const QString &dir, std::function<void()> done)
{
    // The sources as they are now; only the window's thread changes them.
    const QHash<QString, QString> sources = m_sources;
    run([this, paths, dir, sources] {
        if (dir.isEmpty())
            return;
        for (const QString &path : paths)
            restoreOne(path, dir, sources.value(path));
    });
    // Queued behind the restore: the counter's own callback runs first,
    // then this, both on this object's thread.
    m_pool.start([this, done = std::move(done)] {
        QMetaObject::invokeMethod(this, done, Qt::QueuedConnection);
    });
}

void ImageKeeper::restoreOne(const QString &path, const QString &dir, const QString &source)
{
    const QString target = QDir(dir).filePath(path);
    // Only into a set folder that exists: a folder made here, without its
    // set.yaml, would block that set name in the service.
    if (QFileInfo::exists(target) || !QFileInfo(dir).isDir())
        return;
    QByteArray bytes;
    bool held;
    {
        QMutexLocker lock(&m_mutex);
        held = m_bytes.contains(path);
        if (held)
            bytes = m_bytes.value(path);
    }
    if (!QDir(dir).mkpath(path.section('/', 0, 0)))
        return;
    if (held) {
        QSaveFile file(target);
        if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size())
            file.commit();
        return;
    }
    // Too big to hold: copied again from the file it was imported from,
    // a regular file only, as at import.
    if (source.isEmpty() || !isAnimation(path) || !QFileInfo(source).isFile())
        return;
    QFile in(source);
    if (in.size() > AnimationImport::MaxBytes || !in.open(QIODevice::ReadOnly))
        return;
    // Named by its bytes ("<16 hex of sha256>.<suffix>"): only the same
    // bytes may land under that name. Atomic: all or nothing.
    QSaveFile out(target);
    if (!out.open(QIODevice::WriteOnly))
        return;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!in.atEnd()) {
        const QByteArray chunk = in.read(1024 * 1024);
        if (chunk.isEmpty() || out.write(chunk) != chunk.size()) {
            out.cancelWriting();
            return;
        }
        hash.addData(chunk);
    }
    if (QString::fromLatin1(hash.result().toHex().left(16)) != QFileInfo(path).completeBaseName()) {
        out.cancelWriting();
        return;
    }
    out.commit();
}
