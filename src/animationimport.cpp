#include "animationimport.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QTemporaryFile>
#include <QtConcurrent/QtConcurrentRun>

#include <unistd.h>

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
QString tr(const char *text) { return QCoreApplication::translate("AnimationImport", text); }

// The relative path, or "" and why.
struct Outcome {
    QString relative, error;
};

// One read of the file: streamed into a temp file inside animations/ while
// it is hashed, then renamed to its hash. Runs on any thread.
Outcome copy(const QString &sourcePath, const QString &setFolderPath)
{
    auto fail = [](const QString &message) { return Outcome{QString(), message}; };
    const QFileInfo info(sourcePath);
    const QString name = info.fileName();
    const QString tooBig = tr("%1 is too big for a key: animations can be up to 64 MiB.").arg(name);

    if (setFolderPath.isEmpty() || !QFileInfo(setFolderPath).isDir())
        return fail(tr("Cannot save %1: the set folder does not exist.").arg(name));
    if (!isAnimation(sourcePath))
        return fail(tr("%1 is not a GIF, WebP, APNG or video.").arg(name));
    // A regular file only: never a folder, a pipe or a device.
    if (!info.exists() || !info.isFile())
        return fail(tr("Cannot read %1: it is not a file.").arg(name));
    if (info.size() > AnimationImport::MaxBytes)
        return fail(tooBig);

    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly))
        return fail(tr("Cannot read %1: %2").arg(name, source.errorString()));
    QDir set(setFolderPath);
    if (!set.mkpath(QStringLiteral("animations")))
        return fail(tr("Cannot create the animations folder for %1.").arg(name));
    // Removed on every way out but the rename.
    QTemporaryFile temp(set.filePath(QStringLiteral("animations/.import-XXXXXX")));
    if (!temp.open())
        return fail(tr("Cannot save the animation %1: %2").arg(name, temp.errorString()));

    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 total = 0;
    while (!source.atEnd()) {
        const QByteArray chunk = source.read(Chunk);
        if (chunk.isEmpty())
            return fail(tr("Cannot read %1: %2").arg(name, source.errorString()));
        total += chunk.size();
        // It grew past the cap while being read.
        if (total > AnimationImport::MaxBytes)
            return fail(tooBig);
        hash.addData(chunk);
        if (temp.write(chunk) != chunk.size())
            return fail(tr("Cannot save the animation %1: %2").arg(name, temp.errorString()));
    }
    if (total == 0)
        return fail(tr("Cannot read %1: it is empty.").arg(name));
    // Changed while it was read: what was copied may be no one version.
    if (QFileInfo(sourcePath).size() != total)
        return fail(tr("Cannot save the animation %1: it changed while it was copied.").arg(name));
    if (!temp.flush() || ::fsync(temp.handle()) != 0)
        return fail(tr("Cannot save the animation %1: %2").arg(name, temp.errorString()));

    const QString relative = QStringLiteral("animations/%1.%2")
                                 .arg(QString::fromLatin1(hash.result().toHex().left(16)), suffixOf(sourcePath));
    const QString target = set.filePath(relative);
    // Already there (named by the same bytes): the temp file goes.
    if (QFileInfo(target).isFile() && QFileInfo(target).size() == total)
        return {relative, {}};
    temp.close();
    if (!QFile::rename(temp.fileName(), target)) {
        // Another copy of the same bytes landed meanwhile.
        if (QFileInfo(target).isFile() && QFileInfo(target).size() == total)
            return {relative, {}};
        return fail(tr("Cannot save the animation %1: %2").arg(name, temp.errorString()));
    }
    temp.setAutoRemove(false);
    return {relative, {}};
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
    const Outcome outcome = copy(sourcePath, setFolderPath);
    return outcome.error.isEmpty() ? outcome.relative : fail(outcome.error);
}

void AnimationImport::start(const QString &sourcePath, const QString &setFolderPath, int index,
                            const QString &place)
{
    if (m_running++ == 0)
        emit busyChanged();
    auto *watcher = new QFutureWatcher<Outcome>(this);
    connect(watcher, &QFutureWatcher<Outcome>::finished, this, [this, watcher, index, place, sourcePath] {
        const Outcome outcome = watcher->result();
        watcher->deleteLater();
        if (--m_running == 0)
            emit busyChanged();
        if (outcome.error.isEmpty()) {
            emit imported(index, outcome.relative, place, sourcePath);
        } else {
            fail(outcome.error);
            emit importFailed(outcome.error);
        }
    });
    watcher->setFuture(QtConcurrent::run(copy, sourcePath, setFolderPath));
}
