#include "actionlibrary.h"

#include "setlist.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

ActionLibrary::ActionLibrary(SetList *sets, const QString &jsonPath, QObject *parent)
    : QAbstractListModel(parent), m_sets(sets)
{
    QFile file(jsonPath);
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonArray groups = QJsonDocument::fromJson(file.readAll()).array();
        for (const QJsonValue &g : groups) {
            const QString category = g.toObject().value("category").toString();
            for (const QJsonValue &v : g.toObject().value("entries").toArray()) {
                const QJsonObject o = v.toObject();
                m_bundled.append({o.value("title").toString(), o.value("icon").toString(), o.value("color").toString(), o.value("kind").toString(),
                                  o.value("value").toString(), category});
            }
        }
    }
    if (m_sets)
        connect(m_sets, &QAbstractItemModel::modelReset, this, &ActionLibrary::rebuild);
    rebuild();
}

int ActionLibrary::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_items.size(); }

QVariant ActionLibrary::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_items.size())
        return {};
    const Item &e = m_items.at(index.row());
    switch (role) {
    case TitleRole: return e.title;
    case IconRole: return e.icon;
    case ColorRole: return e.color;
    case KindRole: return e.kind;
    case ValueRole: return e.value;
    case CategoryRole: return e.category;
    }
    return {};
}

QHash<int, QByteArray> ActionLibrary::roleNames() const
{
    return {{TitleRole, "title"}, {IconRole, "icon"}, {ColorRole, "color"},
            {KindRole, "kind"},   {ValueRole, "value"}, {CategoryRole, "category"}};
}

void ActionLibrary::setQuery(const QString &query)
{
    if (query == m_query)
        return;
    m_query = query;
    rebuild();
    emit queryChanged();
}

QVariantMap ActionLibrary::toMap(const Item &e)
{
    return {{"title", e.title}, {"icon", e.icon}, {"color", e.color},
            {"kind", e.kind},   {"value", e.value}, {"category", e.category}};
}

QVariantMap ActionLibrary::entry(int row) const
{
    if (row < 0 || row >= m_items.size())
        return {};
    return toMap(m_items.at(row));
}

QVariantMap ActionLibrary::entryFor(const QString &kind, const QString &value) const
{
    if (value.isEmpty())
        return {};
    for (const Item &e : m_all)
        if (e.kind == kind && e.value == value)
            return toMap(e);
    return {};
}

static QString translated(const QString &source)
{
    return QCoreApplication::translate("actions", source.toUtf8().constData());
}

void ActionLibrary::rebuild()
{
    // Set switches follow the last bundled row of the "Deck" category.
    int setsAt = m_bundled.size();
    for (int i = 0; i < m_bundled.size(); ++i)
        if (m_bundled.at(i).category == "Deck")
            setsAt = i + 1;

    QList<Item> all = m_bundled;
    if (m_sets) {
        for (int i = 0; i < m_sets->rowCount(); ++i) {
            const QModelIndex ix = m_sets->index(i);
            all.insert(setsAt + i, {QCoreApplication::translate("actions", "Switch to %1").arg(ix.data(SetList::NameRole).toString()),
                                    "cycle", "blue", "set", ix.data(SetList::FolderRole).toString(), "Deck"});
        }
    }
    const QString q = m_query.trimmed();
    beginResetModel();
    m_all.clear();
    m_items.clear();
    for (Item e : all) {
        // Bundled rows hold English source strings; the switch rows are translated already.
        if (e.kind != "set")
            e.title = translated(e.title);
        e.category = translated(e.category);
        m_all.append(e);
        if (q.isEmpty() || e.title.contains(q, Qt::CaseInsensitive) || e.category.contains(q, Qt::CaseInsensitive))
            m_items.append(e);
    }
    endResetModel();
}
