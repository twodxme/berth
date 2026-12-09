#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

// Copies a GIF, WebP, APNG or short video into a set folder as a key's
// animation, unchanged: the pad service decodes it (video through ffmpeg).
// The user's file is only read, never changed.
class AnimationImport : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    // A copy started with start() is still running.
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

public:
    // The pad service's own cap (MAX_ANIMATION_BYTES): bigger files are
    // refused here, before anything is copied.
    static constexpr qint64 MaxBytes = 64LL * 1024 * 1024;

    explicit AnimationImport(QObject *parent = nullptr) : QObject(parent) {}

    // Copies `sourcePath` into `setFolderPath`/animations/ and returns
    // "animations/<hash>.<suffix>" relative to the set folder (the same file
    // twice: the same path), or "" with lastError set. The copy is atomic.
    Q_INVOKABLE QString import(QString sourcePath, QString setFolderPath);
    // The same copy off the window's thread: imported(index, relative,
    // place, sourcePath) or importFailed(message) when done. `index` and
    // `place` (the screen and the page it is for) and `sourcePath` are
    // passed back as they are.
    Q_INVOKABLE void start(const QString &sourcePath, const QString &setFolderPath, int index,
                           const QString &place);
    bool busy() const { return m_running > 0; }
    // The local path of a dropped URL when its suffix is a kind of
    // animation, else "".
    Q_INVOKABLE QString localAnimationPath(const QUrl &url) const;
    // A video (ffmpeg on the pad, Video in the preview) rather than a
    // picture that moves (AnimatedImage), by its suffix.
    Q_INVOKABLE bool isVideo(const QString &path) const;

    QString lastError() const { return m_lastError; }

signals:
    void lastErrorChanged();
    void busyChanged();
    void imported(int index, const QString &relative, const QString &place, const QString &sourcePath);
    void importFailed(const QString &message);

private:
    QString fail(const QString &message);
    QString m_lastError;
    int m_running = 0;
};
