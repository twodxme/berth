#include "setfilestamp.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>

SetFileStamp SetFileStamp::of(const QString &path)
{
    SetFileStamp stamp;
    if (path.isEmpty())
        return stamp;
    const QFileInfo info(path);
    QFile file(path);
    if (!info.isFile() || !file.open(QIODevice::ReadOnly))
        return stamp;
    stamp.m_exists = true;
    stamp.m_size = info.size();
    stamp.m_modified = info.lastModified();
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&file);
    stamp.m_sha256 = hash.result();
    return stamp;
}

QString SetFileStamp::changeTo(const SetFileStamp &now) const
{
    if (m_exists && !now.m_exists)
        return QStringLiteral("deleted");
    if (!m_exists && !now.m_exists)
        return {};
    // Written again with the same bytes (touched, or saved unchanged) is
    // no change; the size and time only say where to look.
    if (m_exists && m_size == now.m_size && m_modified == now.m_modified && m_sha256 == now.m_sha256)
        return {};
    return m_exists && m_sha256 == now.m_sha256 ? QString() : QStringLiteral("changed");
}
