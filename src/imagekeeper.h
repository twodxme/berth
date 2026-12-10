#pragma once

#include <functional>

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QStringList>
#include <QThreadPool>

// The bytes of every picture, app icon and animation a set names, kept so
// a save can put back what the pad service pruned (an undo past a save, a
// Save as into a fresh folder). Files are read and written on one worker
// thread, in the order asked, so opening a set with big animations never
// blocks the window; the window's thread only ever waits for the mutex.
class ImageKeeper : public QObject {
    Q_OBJECT

public:
    // Held up to these sizes; a bigger animation is copied again from the
    // file it was imported from (rememberSource) when it is needed.
    static constexpr qint64 MaxPictureBytes = 4 * 1024 * 1024;
    static constexpr qint64 MaxAnimationBytes = 16 * 1024 * 1024;

    explicit ImageKeeper(QObject *parent = nullptr);
    ~ImageKeeper() override;

    // Read, in the background, each set-relative path in `dir` that is
    // not held yet and is small enough.
    void keep(const QStringList &paths, const QString &dir);
    // Forget every byte (another set opened); reads still waiting for the
    // old set are dropped.
    void clear();
    bool contains(const QString &path) const;
    QByteArray bytes(const QString &path) const;
    // Hold `bytes` for `path` now (a picture just written by the window).
    void insert(const QString &path, const QByteArray &bytes);
    // The file the animation at `path` was imported from this session.
    void rememberSource(const QString &path, const QString &source);
    // Once every read asked for so far is done, put back into `dir`, in
    // the background, each of `paths` missing there (from the bytes held,
    // else an animation copied again from its source), then call `done`
    // on this object's thread.
    void restoreThen(const QStringList &paths, const QString &dir, std::function<void()> done);
    // Reads or restores are still running.
    bool busy() const { return m_running > 0; }

signals:
    // The last job finished: nothing is running.
    void idle();

private:
    void run(std::function<void()> job);
    void readOne(const QString &path, const QString &dir, int generation);
    void restoreOne(const QString &path, const QString &dir, const QString &source);

    mutable QMutex m_mutex;
    QHash<QString, QByteArray> m_bytes;
    // Bumped by clear(): a read for an older generation keeps nothing.
    int m_generation = 0;
    QHash<QString, QString> m_sources;
    QThreadPool m_pool;
    int m_running = 0;
};
