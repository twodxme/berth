#include "animationimport.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace {
// What the pad service plays: pictures that move (decoded with Pillow) and
// videos (turned into frames with ffmpeg).
const QStringList PictureSuffixes{"gif", "webp", "png", "apng"};
const QStringList VideoSuffixes{"mp4", "webm", "mov", "mkv", "m4v", "avi"};
constexpr qint64 Chunk = 1024 * 1024;

QString suffixOf(const QString &path) { return QFileInfo(path).suffix().toLower(); }
bool isAnimation(const QString &path)
{
    const QString suffix = suffixOf(path);
    return PictureSuffixes.contains(suffix) || VideoSuffixes.contains(suffix);
}
}  // namespace

QString AnimationImport::fail(const QString &message)
{
    m_lastError = message;
    emit lastErrorChanged();
    return QString();
}

bool AnimationImport::isVideo(const QString &path) const { return VideoSuffixes.contains(suffixOf(path)); }

QString AnimationImport::localAnimationPath(const QUrl &url) const
{
    if (!url.isLocalFile())
        return {};
    const QString path = url.toLocalFile();
    return isAnimation(path) ? path : QString();
}

QString AnimationImport::import(QString sourcePath, QString setFolderPath)
{
    if (!m_lastError.isEmpty()) {
        m_lastError.clear();
        emit lastErrorChanged();
    }
    const QFileInfo info(sourcePath);
    const QString name = info.fileName();

    if (setFolderPath.isEmpty() || !QFileInfo(setFolderPath).isDir())
        return fail(tr("Cannot save %1: the set folder does not exist.").arg(name));
    if (!isAnimation(sourcePath))
        return fail(tr("%1 is not a GIF, WebP, APNG or video.").arg(name));
    // A regular file only: never a folder, a pipe or a device.
    if (!info.exists() || !info.isFile())
        return fail(tr("Cannot read %1: it is not a file.").arg(name));
    if (info.size() > MaxBytes)
        return fail(tr("%1 is too big for a key: animations can be up to 64 MiB.").arg(name));

    // Read it once for its name (the hash of its bytes), then once more into
    // the set: never more than a chunk in memory, and never past the cap if
    // the file grows meanwhile.
    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly))
        return fail(tr("Cannot read %1: %2").arg(name, source.errorString()));
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 total = 0;
    while (!source.atEnd()) {
        const QByteArray chunk = source.read(Chunk);
        if (chunk.isEmpty())
            return fail(tr("Cannot read %1: %2").arg(name, source.errorString()));
        total += chunk.size();
        if (total > MaxBytes)
            return fail(tr("%1 is too big for a key: animations can be up to 64 MiB.").arg(name));
        hash.addData(chunk);
    }
    if (total == 0)
        return fail(tr("Cannot read %1: it is empty.").arg(name));

    const QString relative = QStringLiteral("animations/%1.%2")
                                 .arg(QString::fromLatin1(hash.result().toHex().left(16)), suffixOf(sourcePath));
    QDir set(setFolderPath);
    const QString target = set.filePath(relative);
    if (QFileInfo(target).isFile() && QFileInfo(target).size() == total)
        return relative;
    if (!set.mkpath(QStringLiteral("animations")))
        return fail(tr("Cannot create the animations folder for %1.").arg(name));

    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly) || !source.seek(0))
        return fail(tr("Cannot save the animation %1: %2").arg(name, file.errorString()));
    qint64 written = 0;
    while (!source.atEnd()) {
        const QByteArray chunk = source.read(Chunk);
        written += chunk.size();
        if (chunk.isEmpty() || written > total)
            break;
        if (file.write(chunk) != chunk.size()) {
            const QString why = file.errorString();
            file.cancelWriting();
            file.commit();
            return fail(tr("Cannot save the animation %1: %2").arg(name, why));
        }
    }
    // Changed while copying: what was hashed is not what would be saved.
    if (written != total) {
        file.cancelWriting();
        file.commit();
        return fail(tr("Cannot save the animation %1: it changed while it was copied.").arg(name));
    }
    if (!file.commit())
        return fail(tr("Cannot save the animation %1: %2").arg(name, file.errorString()));
    return relative;
}
