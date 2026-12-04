#include "imageimport.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QBuffer>
#include <QPainter>
#include <QSaveFile>
#include <QTransform>
#include <QtMath>

#include "padlayout.h"

namespace {
// The largest side a crop is decoded at before it is scaled to the key; far
// more than the key's 128 px, so the result looks the same as from the whole.
constexpr int DecodeSide = 1024;

// The crop (x,y,w,h in 0..1) as a square in a w x h picture: centered on the
// requested rect, then pulled inside. An empty rect is the largest centered
// square.
QRect cropSquare(const QRectF &crop, int w, int h)
{
    QRectF rect(0, 0, w, h);
    if (crop.isValid() && !crop.isEmpty() && crop.width() > 0 && crop.height() > 0)
        rect = QRectF(crop.x() * w, crop.y() * h, crop.width() * w, crop.height() * h);
    const double side = qBound(1.0, qMin(rect.width(), rect.height()), double(qMin(w, h)));
    const double x = qBound(0.0, rect.center().x() - side / 2, w - side);
    const double y = qBound(0.0, rect.center().y() - side / 2, h - side);
    const QRect square(qRound(x), qRound(y), qMax(1, qRound(side)), qMax(1, qRound(side)));
    return square.intersected(QRect(0, 0, w, h));
}

// A rect of the shown picture as a rect of the stored one. Showing mirrors
// and flips the stored picture first, then turns it a quarter clockwise.
QRect storedRect(const QRect &shown, const QSize &stored, QImageIOHandler::Transformations turn)
{
    const qreal w = stored.width(), h = stored.height();
    QTransform show;
    if (turn & QImageIOHandler::TransformationMirror)
        show *= QTransform(-1, 0, 0, 1, w, 0);
    if (turn & QImageIOHandler::TransformationFlip)
        show *= QTransform(1, 0, 0, -1, 0, h);
    if (turn & QImageIOHandler::TransformationRotate90)
        show *= QTransform(0, 1, -1, 0, h, 0);
    return show.inverted().mapRect(QRectF(shown)).toRect().intersected(QRect(QPoint(0, 0), stored));
}
}  // namespace

void ImageImport::liftReaderLimit()
{
    QImageReader::setAllocationLimit(1024);
}

QSizeF ImageImport::imageSize(QString path)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QSize size = reader.size();
    if (size.isValid())
        return size;
    // Some formats don't report a size up front.
    const QImage image = reader.read();
    return image.isNull() ? QSizeF() : QSizeF(image.size());
}

QString ImageImport::localPicturePath(const QUrl &url) const
{
    if (!url.isLocalFile())
        return {};
    const QString path = url.toLocalFile();
    const QByteArray suffix = QFileInfo(path).suffix().toLower().toLatin1();
    if (suffix.isEmpty() || !QImageReader::supportedImageFormats().contains(suffix))
        return {};
    return path;
}

QString ImageImport::fail(const QString &message)
{
    m_lastError = message;
    emit lastErrorChanged();
    return QString();
}

QString ImageImport::import(QString sourcePath, QRectF crop, QString setFolderPath)
{
    if (!m_lastError.isEmpty()) {
        m_lastError.clear();
        emit lastErrorChanged();
    }
    const QString name = QFileInfo(sourcePath).fileName();

    if (setFolderPath.isEmpty() || !QFileInfo(setFolderPath).isDir())
        return fail(tr("Cannot save %1: the set folder does not exist.").arg(name));

    QImageReader reader(sourcePath);
    reader.setAutoTransform(true);
    // The stored size and how it is turned for showing; the crop is in shown
    // coordinates. Only the first frame of an animated picture is read.
    const QSize stored = reader.size();
    const QImageIOHandler::Transformations turn = reader.transformation();
    const bool sideways = turn & QImageIOHandler::TransformationRotate90;
    const QSize shownSize = !stored.isValid() ? QSize() : sideways ? stored.transposed() : stored;

    QImage source;
    QRect inside;
    if (shownSize.isValid() && !shownSize.isEmpty()) {
        // Decode only the square, and no bigger than DecodeSide: a huge
        // photo never has to fit in memory whole.
        const QRect square = cropSquare(crop, shownSize.width(), shownSize.height());
        reader.setClipRect(storedRect(square, stored, turn));
        if (square.width() > DecodeSide)
            reader.setScaledSize(QSize(DecodeSide, DecodeSide));
        source = reader.read();
        inside = source.rect();
    } else {
        // A format that does not tell its size up front: read it whole.
        source = reader.read();
        if (!source.isNull())
            inside = cropSquare(crop, source.width(), source.height());
    }
    if (source.isNull())
        return fail(tr("Cannot read %1 as a picture: %2").arg(name, reader.errorString()));

    QImage flat(inside.size(), QImage::Format_RGB32);
    flat.fill(Qt::black);
    {
        QPainter painter(&flat);
        painter.drawImage(QPoint(0, 0), source, inside);
    }
    const QImage key = flat.scaled(PadLayout::KeyPx, PadLayout::KeyPx, Qt::IgnoreAspectRatio,
                                   Qt::SmoothTransformation);

    QByteArray png;
    QBuffer buffer(&png);
    buffer.open(QIODevice::WriteOnly);
    if (!key.save(&buffer, "PNG"))
        return fail(tr("Cannot encode %1 as a key image.").arg(name));

    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(png, QCryptographicHash::Sha256).toHex().left(16));
    const QString relative = QStringLiteral("images/%1.png").arg(hash);

    QDir set(setFolderPath);
    if (!set.mkpath(QStringLiteral("images")))
        return fail(tr("Cannot create the images folder for %1.").arg(name));
    const QString target = set.filePath(relative);
    if (QFileInfo::exists(target))
        return relative;

    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly) || file.write(png) != png.size() || !file.commit())
        return fail(tr("Cannot save the key image for %1: %2").arg(name, file.errorString()));
    return relative;
}
