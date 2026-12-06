#include "keyclipboard.h"

void KeyClipboard::hold(const QString &kind, const QVariantMap &entry, const QString &sourceSet,
                        const QString &sourceName, const QString &sourceFolder,
                        const QHash<QString, QByteArray> &pictures)
{
    m_kind = kind;
    m_entry = entry;
    m_sourceSet = sourceSet;
    m_sourceName = sourceName;
    m_sourceFolder = sourceFolder;
    m_pictures = pictures;
    emit changed();
}

void KeyClipboard::clear()
{
    if (m_kind.isEmpty())
        return;
    hold({}, {}, {}, {}, {}, {});
}
