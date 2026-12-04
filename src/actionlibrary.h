#pragma once

#include <QAbstractListModel>
#include <QList>
#include <QString>
#include <QVariantMap>

class SetList;

// Ready-made actions for the library panel: the bundled commands from
// actions.json, plus one "Switch to <set>" row per set that follows the
// SetList. Rows: roles `title`, `icon`, `color`, `kind`, `value`, `category`.
// `query` filters on title and category, case-insensitively.
class ActionLibrary : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)

public:
    enum Role { TitleRole = Qt::UserRole + 1, IconRole, ColorRole, KindRole, ValueRole, CategoryRole };

    explicit ActionLibrary(SetList *sets, const QString &jsonPath = ":/actions.json", QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString query() const { return m_query; }
    void setQuery(const QString &query);

    Q_INVOKABLE QVariantMap entry(int row) const;
    // The entry, shown or not, whose action is `kind` + `value`, or an empty
    // map. An empty value matches nothing.
    Q_INVOKABLE QVariantMap entryFor(const QString &kind, const QString &value) const;

public slots:
    // Serve titles and categories again in the current language.
    void retranslate() { rebuild(); }

signals:
    void queryChanged();

private:
    struct Item {
        QString title, icon, color, kind, value, category;
    };

    void rebuild();
    static QVariantMap toMap(const Item &e);

    SetList *m_sets;
    QList<Item> m_bundled;     // from the JSON, English source strings
    QList<Item> m_all;         // translated, with switches, unfiltered
    QList<Item> m_items;       // what is served: m_all, filtered
    QString m_query;
};
