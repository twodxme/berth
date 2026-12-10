#pragma once

#include <QAbstractListModel>
#include <QList>
#include <QString>
#include <QUrl>
#include <QVariantMap>

class AppCatalog;
class SetList;

// Ready-made actions for the library panel: the bundled commands from
// actions.json, one "Switch to <set>" row per set that follows the SetList,
// and last the installed apps, which follow the AppCatalog. Rows: roles
// `title`, `icon`, `color`, `kind`, `value`, `category`, and for an app
// `desktopId` and `iconUrl` (its own icon; `icon` is the built-in stand-in).
// `query` filters on title and category, case-insensitively. A bundled entry
// naming a `feature` (kind "action": a built-in service action such as
// "pad:brighter") is listed only while the pad service has that feature. One
// naming a `live` screen kind is listed only while `liveKind` is that kind
// (the selected key shows it) and never for a hold; `help` is a line saying what it does.
class ActionLibrary : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(bool forHold READ forHold WRITE setForHold NOTIFY forHoldChanged)
    Q_PROPERTY(QString liveKind READ liveKind WRITE setLiveKind NOTIFY liveKindChanged)

public:
    enum Role { TitleRole = Qt::UserRole + 1, IconRole, ColorRole, KindRole, ValueRole, CategoryRole, DesktopIdRole,
                IconUrlRole, HelpRole };

    explicit ActionLibrary(SetList *sets, const QString &jsonPath = ":/actions.json", QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // The installed apps to list, under "Installed apps".
    void setApps(AppCatalog *apps);

    QString query() const { return m_query; }
    void setQuery(const QString &query);

    // The entries are for a hold: "Open folder", which would make a folder
    // behind the key, is left out.
    bool forHold() const { return m_forHold; }
    void setForHold(bool forHold);

    // What the selected key shows ("agent", "timer", ... or ""): entries for
    // another kind of live screen are left out of the list (entryFor still
    // knows them).
    QString liveKind() const { return m_liveKind; }
    void setLiveKind(const QString &kind);

    // What the pad service can do (Driver::features); none until told.
    void setFeatures(const QStringList &features);

    // The command that starts an installed app the way Omarchy does:
    // `uwsm-app -- <desktop id>`. The service runs it through a shell, so an
    // id with anything but letters, digits and ._+- is single-quoted.
    static QString appCommand(const QString &desktopId);

    Q_INVOKABLE QVariantMap entry(int row) const;
    // The entry, shown or not, whose action is `kind` + `value`, or an empty
    // map. An empty value matches nothing; any value of kind "agent" (a jump
    // to an agent by title) matches that entry.
    Q_INVOKABLE QVariantMap entryFor(const QString &kind, const QString &value) const;

public slots:
    // Serve titles and categories again in the current language.
    void retranslate() { rebuild(); }

signals:
    void queryChanged();
    void forHoldChanged();
    void liveKindChanged();

private:
    struct Item {
        QString title, icon, color, kind, value, category;
        QString desktopId;
        QUrl iconUrl;
        // The service feature it needs, or "".
        QString feature;
        // The live screen kind it is for, or "" for any key; and its help line.
        QString live, help;
    };

    void rebuild();
    static QVariantMap toMap(const Item &e);

    SetList *m_sets;
    AppCatalog *m_apps = nullptr;
    QList<Item> m_bundled;     // from the JSON, English source strings
    QList<Item> m_all;         // translated, with switches, unfiltered
    QList<Item> m_items;       // what is served: m_all, filtered
    QString m_query;
    bool m_forHold = false;
    QString m_liveKind;
    QStringList m_features;
};
