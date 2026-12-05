#pragma once

#include <QAbstractListModel>
#include <QFutureWatcher>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>

// The installed apps, from their .desktop files, each with its own icon as a
// 128 px picture. Rows: roles `name`, `desktopId` and `iconUrl` (a file URL
// of the cached picture, empty when the app has no icon that can be read).
//
// Listing the apps and drawing their icons reads many files, so load() does
// it away from the window's thread; the rows arrive in one reset.
class AppCatalog : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)

public:
    enum Role { NameRole = Qt::UserRole + 1, DesktopIdRole, IconUrlRole };

    // `appDirs`: applications folders, the most important first (empty: the
    // user's, then the system's, as XDG says). `iconDirs`: folders holding
    // icon themes (empty: icons/ in every XDG data folder, and ~/.icons);
    // pixmaps/ beside each is the last resort. `theme`: the icon theme
    // looked in first, before what it inherits and hicolor. `cacheDir`:
    // where the pictures are kept (empty: ~/.cache/berth/appicons).
    explicit AppCatalog(QStringList appDirs = {}, QStringList iconDirs = {}, QString theme = {},
                        QString cacheDir = {}, QObject *parent = nullptr);
    ~AppCatalog() override;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    bool loading() const { return m_loading; }

    // Reads the apps again. A call while a load is running does nothing.
    Q_INVOKABLE void load();
    // Writes the app's icon into `setFolder` as icons/<desktop id>.png (128 x
    // 128) and returns that set-relative path; "" when the app is unknown,
    // has no icon that can be read, or the folder cannot take it.
    Q_INVOKABLE QString exportIcon(const QString &desktopId, const QString &setFolder) const;
    // The apps that have an icon, in order, as {name, desktopId, iconUrl}:
    // what the inspector's app icon picker offers.
    Q_INVOKABLE QVariantList appsWithIcons() const;

    struct App {
        QString name, desktopId;
        QString iconPath;  // the icon file found for it, or ""
        QUrl iconUrl;      // its cached picture, or empty
    };

signals:
    void loadingChanged();

private:
    struct Config {
        QStringList appDirs, iconDirs;
        QString theme, cacheDir, locale;
    };
    static QList<App> scan(const Config &config);

    Config m_config;
    QList<App> m_apps;
    bool m_loading = false;
    QFutureWatcher<QList<App>> m_watcher;
};
