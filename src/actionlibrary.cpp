#include "actionlibrary.h"

#include "appcatalog.h"
#include "setlist.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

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
                                  o.value("value").toString(), category, {}, {}, o.value("feature").toString(),
                                  o.value("live").toString(), o.value("help").toString()});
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
    case DesktopIdRole: return e.desktopId;
    case IconUrlRole: return e.iconUrl;
    case HelpRole: return e.help;
    }
    return {};
}

QHash<int, QByteArray> ActionLibrary::roleNames() const
{
    return {{TitleRole, "title"}, {IconRole, "icon"},         {ColorRole, "color"},
            {KindRole, "kind"},   {ValueRole, "value"},       {CategoryRole, "category"},
            {DesktopIdRole, "desktopId"}, {IconUrlRole, "iconUrl"}, {HelpRole, "help"}};
}

void ActionLibrary::setApps(AppCatalog *apps)
{
    if (m_apps)
        disconnect(m_apps, nullptr, this, nullptr);
    m_apps = apps;
    if (m_apps)
        connect(m_apps, &QAbstractItemModel::modelReset, this, &ActionLibrary::rebuild);
    rebuild();
}

void ActionLibrary::setFeatures(const QStringList &features)
{
    if (features == m_features)
        return;
    m_features = features;
    rebuild();
}

void ActionLibrary::setForHold(bool forHold)
{
    if (forHold == m_forHold)
        return;
    m_forHold = forHold;
    rebuild();
    emit forHoldChanged();
}

void ActionLibrary::setLiveKind(const QString &kind)
{
    if (kind == m_liveKind)
        return;
    m_liveKind = kind;
    rebuild();
    emit liveKindChanged();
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
    return {{"title", e.title}, {"icon", e.icon},   {"color", e.color},       {"kind", e.kind},
            {"value", e.value}, {"category", e.category}, {"desktopId", e.desktopId}, {"iconUrl", e.iconUrl}, {"help", e.help}};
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
    // The jump to an agent by title is one entry whatever machine and title
    // it is given: its value is filled in on the key.
    for (const Item &e : m_all)
        if (e.kind == kind && (e.value == value || kind == "agent"))
            return toMap(e);
    return {};
}

QString ActionLibrary::appCommand(const QString &desktopId)
{
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9._+-]+$"));
    const QString id = plain.match(desktopId).hasMatch()
        ? desktopId
        : "'" + QString(desktopId).replace("'", "'\\''") + "'";
    return "uwsm-app -- " + id;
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
                                    "cycle", "blue", "set", ix.data(SetList::FolderRole).toString(), "Deck", {}, {}, {}, {}, {}});
        }
    }
    // The apps come last, launched the way Omarchy launches them.
    const QString apps = QCoreApplication::translate("actions", "Installed apps");
    if (m_apps) {
        for (int i = 0; i < m_apps->rowCount(); ++i) {
            const QModelIndex ix = m_apps->index(i);
            const QString id = ix.data(AppCatalog::DesktopIdRole).toString();
            all.append({ix.data(AppCatalog::NameRole).toString(), "monitor", "", "command", appCommand(id), apps, id,
                        ix.data(AppCatalog::IconUrlRole).toUrl(), {}, {}, {}});
        }
    }
    const QString q = m_query.trimmed();
    beginResetModel();
    m_all.clear();
    m_items.clear();
    for (Item e : all) {
        if (!e.feature.isEmpty() && !m_features.contains(e.feature))
            continue;
        if (m_forHold && e.kind == "folder")
            continue;
        // Bundled rows hold English source strings; the switch and app rows
        // are translated (or named) already.
        if (e.kind != "set" && e.desktopId.isEmpty())
            e.title = translated(e.title);
        if (!e.help.isEmpty())
            e.help = translated(e.help);
        if (e.desktopId.isEmpty())
            e.category = translated(e.category);
        m_all.append(e);
        // Offered on the selected key only if it shows that kind of screen.
        // Never as a hold: the pad program takes those on the press only.
        if (!e.live.isEmpty() && (e.live != m_liveKind || m_forHold))
            continue;
        if (q.isEmpty() || e.title.contains(q, Qt::CaseInsensitive) || e.category.contains(q, Qt::CaseInsensitive))
            m_items.append(e);
    }
    endResetModel();
}
