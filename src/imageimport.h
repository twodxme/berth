#pragma once

#include <QObject>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QUrl>

// Turns any picture on disk into a 128x128 key image inside a set folder.
class ImageImport : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)

public:
    explicit ImageImport(QObject *parent = nullptr) : QObject(parent) {}

    // cropNormalized is x,y,w,h in 0..1 of the (auto-transformed) image. It is
    // made a square inside the image; an empty rect means the largest centered
    // square. Returns "images/<hash>.png" relative to the set folder, or ""
    // with lastError set.
    Q_INVOKABLE QString import(QString sourcePath, QRectF cropNormalized, QString setFolderPath);
    // Size after EXIF auto-transform; an invalid size when unreadable.
    Q_INVOKABLE QSizeF imageSize(QString path);
    // The local path of a dropped URL when it is a file Qt can read as a
    // picture (by its suffix), else "".
    Q_INVOKABLE QString localPicturePath(const QUrl &url) const;

    QString lastError() const { return m_lastError; }

    // Lets Qt's image readers allocate up to 1 GiB (about 256 megapixels)
    // instead of 256 MB. Formats that cannot clip while decoding (PNG) are
    // read whole, here and in the crop dialog. Called once at start.
    static void liftReaderLimit();

signals:
    void lastErrorChanged();

private:
    QString fail(const QString &message);
    QString m_lastError;
};
