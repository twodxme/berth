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

public:
    // The pad service's own cap (MAX_ANIMATION_BYTES): bigger files are
    // refused here, before anything is copied.
    static constexpr qint64 MaxBytes = 64LL * 1024 * 1024;

    explicit AnimationImport(QObject *parent = nullptr) : QObject(parent) {}

    // Copies `sourcePath` into `setFolderPath`/animations/ and returns
    // "animations/<hash>.<suffix>" relative to the set folder (the same file
    // twice: the same path), or "" with lastError set. The copy is atomic.
    Q_INVOKABLE QString import(QString sourcePath, QString setFolderPath);
    // The local path of a dropped URL when its suffix is a kind of
    // animation, else "".
    Q_INVOKABLE QString localAnimationPath(const QUrl &url) const;
    // A video (ffmpeg on the pad, Video in the preview) rather than a
    // picture that moves (AnimatedImage), by its suffix.
    Q_INVOKABLE bool isVideo(const QString &path) const;

    QString lastError() const { return m_lastError; }

signals:
    void lastErrorChanged();

private:
    QString fail(const QString &message);
    QString m_lastError;
};
