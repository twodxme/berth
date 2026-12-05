#include "appcatalog.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QIcon>
#include <QImageReader>
#include <QLocale>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QSvgRenderer>
#include <QtConcurrent/QtConcurrentRun>

namespace {
constexpr int IconPx = 128;
// Sizes a folder name can claim; "scalable" outranks them all.
constexpr int ScalableScore = 100000;
constexpr int MaxInherits = 10;

QString unescape(const QString &value)
{
    QString out;
    out.reserve(value.size());
    for (int i = 0; i < value.size(); ++i) {
        if (value[i] != '\\' || i + 1 == value.size()) {
            out += value[i];
            continue;
        }
        const QChar next = value[++i];
        out += next == 's' ? QChar(' ') : next == 'n' ? QChar('\n') : next == 't' ? QChar('\t')
             : next == 'r' ? QChar('\r') : next;
    }
    return out;
}

// The [Desktop Entry] group of a .desktop (or index.theme's [Icon Theme]).
QHash<QString, QString> readGroup(const QString &path, const QString &group)
{
    QHash<QString, QString> keys;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return keys;
    bool inGroup = false;
    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        if (line.startsWith('[')) {
            inGroup = line == '[' + group + ']';
            continue;
        }
        const int eq = line.indexOf('=');
        if (!inGroup || eq <= 0)
            continue;
        const QString key = line.left(eq).trimmed();
        if (!keys.contains(key))
            keys.insert(key, unescape(line.mid(eq + 1).trimmed()));
    }
    return keys;
}

// How big the icons in a theme folder are, from its path below the theme:
// "48x48/apps", "apps/48", "64x64@2", "scalable/apps". Unknown: 0.
int folderScore(const QString &relative)
{
    static const QRegularExpression size(QStringLiteral("^(\\d+)(?:x(\\d+))?(?:@(\\d+)x?)?$"));
    int score = 0;
    for (const QString &part : relative.split('/', Qt::SkipEmptyParts)) {
        if (part == "scalable")
            return ScalableScore;
        const QRegularExpressionMatch m = size.match(part);
        if (m.hasMatch())
            score = m.captured(1).toInt() * (m.captured(3).isEmpty() ? 1 : m.captured(3).toInt());
    }
    return score;
}

// Finds an Icon= value as a file: the theme, what it inherits, hicolor and
// Adwaita, then the pixmaps folders. Built once per scan: it lists the
// theme folders.
class IconFinder {
public:
    IconFinder(const QStringList &bases, const QString &theme)
    {
        QStringList chain{theme.isEmpty() ? QStringLiteral("hicolor") : theme};
        for (int i = 0; i < chain.size() && i < MaxInherits; ++i) {
            for (const QString &base : bases) {
                const QString index = base + "/" + chain[i] + "/index.theme";
                if (!QFileInfo::exists(index))
                    continue;
                for (const QString &parent : readGroup(index, "Icon Theme").value("Inherits").split(',', Qt::SkipEmptyParts))
                    if (!chain.contains(parent.trimmed()))
                        chain << parent.trimmed();
                break;
            }
        }
        // hicolor is every theme's fallback; Adwaita, as GTK's, catches the
        // generic names (camera-web) a theme only has as symbolic glyphs.
        chain.removeAll("hicolor");
        chain << "hicolor";
        if (!chain.contains("Adwaita"))
            chain << "Adwaita";
        for (const QString &name : std::as_const(chain)) {
            QList<Folder> folders;
            for (const QString &base : bases)
                addFolders(base + "/" + name, folders);
            if (!folders.isEmpty())
                m_themes << folders;
        }
        for (const QString &base : bases)
            if (QFileInfo(base).fileName() == "icons")
                m_pixmaps << QDir::cleanPath(base + "/../pixmaps");
    }

    QString find(const QString &icon) const
    {
        if (icon.isEmpty())
            return {};
        if (QDir::isAbsolutePath(icon))
            return QFileInfo(icon).isFile() ? icon : QString();
        QString name = icon;
        for (const char *ext : {".png", ".svg", ".xpm"})
            if (name.endsWith(QLatin1String(ext)))
                name.chop(4);
        if (name.isEmpty() || name.contains('/') || name.startsWith('.'))
            return {};
        for (const QList<Folder> &folders : m_themes) {
            QString best;
            int bestScore = -1;
            for (const Folder &folder : folders) {
                const QString svg = folder.path + "/" + name + ".svg", png = folder.path + "/" + name + ".png";
                if (ScalableScore * 2 + folder.apps > bestScore && QFileInfo::exists(svg)) {
                    best = svg;
                    bestScore = ScalableScore * 2 + folder.apps;
                }
                if (folder.score * 2 + folder.apps > bestScore && QFileInfo::exists(png)) {
                    best = png;
                    bestScore = folder.score * 2 + folder.apps;
                }
            }
            if (!best.isEmpty())
                return best;
        }
        for (const QString &dir : m_pixmaps)
            for (const char *ext : {".png", ".svg", ".xpm"})
                if (const QString path = dir + "/" + name + ext; QFileInfo::exists(path))
                    return path;
        return {};
    }

private:
    struct Folder {
        QString path;
        int score;
        int apps;  // 1 for an apps folder, which wins a tie
    };

    // The theme's folders one and two levels down, symbolic ones left out.
    static void addFolders(const QString &root, QList<Folder> &folders)
    {
        const QDir dir(root);
        if (!dir.exists())
            return;
        for (const QString &first : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QStringList second = QDir(root + "/" + first).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
            QStringList relatives{first};
            for (const QString &s : second)
                relatives << first + "/" + s;
            for (const QString &relative : std::as_const(relatives)) {
                if (relative.contains("symbolic"))
                    continue;
                const bool apps = relative.split('/').contains("apps");
                folders.append({root + "/" + relative, folderScore(relative), apps ? 1 : 0});
            }
        }
    }

    QList<QList<Folder>> m_themes;
    QStringList m_pixmaps;
};

// A file that does not even look like an SVG never reaches the SVG reader,
// which would only complain about it.
bool looksLikeSvg(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.read(4096).contains("<svg");
}

// The icon at `path` drawn into a transparent 128 x 128 square, its shape
// kept and centred; a null image when it cannot be read.
QImage drawIcon(const QString &path)
{
    QImage out(IconPx, IconPx, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    if (path.endsWith(".svg", Qt::CaseInsensitive)) {
        if (!looksLikeSvg(path))
            return {};
        QSvgRenderer svg(path);
        if (!svg.isValid())
            return {};
        QSizeF size = svg.viewBoxF().size();
        if (size.isEmpty())
            size = svg.defaultSize();
        if (size.isEmpty())
            size = QSizeF(IconPx, IconPx);
        const QSizeF fit = size.scaled(IconPx, IconPx, Qt::KeepAspectRatio);
        QPainter painter(&out);
        painter.setRenderHint(QPainter::Antialiasing);
        svg.render(&painter, QRectF((IconPx - fit.width()) / 2, (IconPx - fit.height()) / 2, fit.width(), fit.height()));
        return out;
    }
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QSize size = reader.size();
    if (size.isValid() && (size.width() > IconPx || size.height() > IconPx))
        reader.setScaledSize(size.scaled(IconPx, IconPx, Qt::KeepAspectRatio));
    const QImage image = reader.read();
    if (image.isNull())
        return {};
    const QSize fit = image.size().scaled(IconPx, IconPx, Qt::KeepAspectRatio);
    QPainter painter(&out);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(QRect((IconPx - fit.width()) / 2, (IconPx - fit.height()) / 2, fit.width(), fit.height()), image);
    return out;
}

bool savePng(const QImage &image, const QString &path)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && image.save(&file, "PNG") && file.commit();
}

// The cached picture of an icon file: named after the file and its time, so
// a changed or moved icon is drawn again.
QString cacheName(const QString &iconPath)
{
    const QByteArray key = (iconPath + '\n' + QString::number(QFileInfo(iconPath).lastModified().toMSecsSinceEpoch())).toUtf8();
    return QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex()) + ".png";
}

QString localName(const QHash<QString, QString> &keys, const QString &locale)
{
    for (const QString &tag : {locale, locale.section('_', 0, 0)})
        if (!tag.isEmpty())
            if (const QString name = keys.value("Name[" + tag + "]"); !name.isEmpty())
                return name;
    return keys.value("Name");
}
}  // namespace

AppCatalog::AppCatalog(QStringList appDirs, QStringList iconDirs, QString theme, QString cacheDir, QObject *parent)
    : QAbstractListModel(parent)
{
    if (appDirs.isEmpty())
        appDirs = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
    if (iconDirs.isEmpty()) {
        iconDirs << QDir::homePath() + "/.icons";
        for (const QString &data : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation))
            iconDirs << data + "/icons";
    }
    if (theme.isEmpty())
        theme = QIcon::themeName();
    if (cacheDir.isEmpty())
        cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/appicons";
    iconDirs.removeDuplicates();
    appDirs.removeDuplicates();
    m_config = {appDirs, iconDirs, theme, cacheDir, QLocale().name()};

    connect(&m_watcher, &QFutureWatcher<QList<App>>::finished, this, [this] {
        beginResetModel();
        m_apps = m_watcher.result();
        endResetModel();
        m_loading = false;
        emit loadingChanged();
    });
}

AppCatalog::~AppCatalog() { m_watcher.waitForFinished(); }

int AppCatalog::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_apps.size(); }

QVariant AppCatalog::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_apps.size())
        return {};
    const App &app = m_apps.at(index.row());
    switch (role) {
    case NameRole: return app.name;
    case DesktopIdRole: return app.desktopId;
    case IconUrlRole: return app.iconUrl;
    }
    return {};
}

QHash<int, QByteArray> AppCatalog::roleNames() const
{
    return {{NameRole, "name"}, {DesktopIdRole, "desktopId"}, {IconUrlRole, "iconUrl"}};
}

void AppCatalog::load()
{
    if (m_loading)
        return;
    m_loading = true;
    emit loadingChanged();
    m_watcher.setFuture(QtConcurrent::run(&AppCatalog::scan, m_config));
}

QList<AppCatalog::App> AppCatalog::scan(const Config &config)
{
    // Per XDG the first folder holding a desktop id decides it, also when
    // that entry is hidden: a user's Hidden=true removes the system's app.
    QSet<QString> seen;
    QList<App> apps;
    QStringList icons;
    for (const QString &root : config.appDirs) {
        const QDir rootDir(root);
        QDirIterator it(root, {"*.desktop"}, QDir::Files, QDirIterator::Subdirectories | QDirIterator::FollowSymlinks);
        QStringList files;
        while (it.hasNext())
            files << it.next();
        files.sort();
        for (const QString &file : std::as_const(files)) {
            const QString id = rootDir.relativeFilePath(file).replace('/', '-');
            if (seen.contains(id))
                continue;
            seen.insert(id);
            const QHash<QString, QString> keys = readGroup(file, "Desktop Entry");
            const QString name = localName(keys, config.locale);
            if (keys.value("Type") != "Application" || keys.value("NoDisplay") == "true"
                || keys.value("Hidden") == "true" || name.isEmpty())
                continue;
            apps.append({name, id, {}, {}});
            icons << keys.value("Icon");
        }
    }

    const IconFinder finder(config.iconDirs, config.theme);
    QDir().mkpath(config.cacheDir);
    QSet<QString> used;
    for (int i = 0; i < apps.size(); ++i) {
        App &app = apps[i];
        app.iconPath = finder.find(icons.at(i));
        if (app.iconPath.isEmpty())
            continue;
        const QString cached = config.cacheDir + "/" + cacheName(app.iconPath);
        if (!QFileInfo::exists(cached)) {
            const QImage image = drawIcon(app.iconPath);
            if (image.isNull() || !savePng(image, cached))
                continue;
        }
        used.insert(QFileInfo(cached).fileName());
        app.iconUrl = QUrl::fromLocalFile(cached);
    }
    // Pictures of icons no app uses any more go.
    for (const QString &file : QDir(config.cacheDir).entryList({"*.png"}, QDir::Files))
        if (!used.contains(file))
            QFile::remove(config.cacheDir + "/" + file);

    std::sort(apps.begin(), apps.end(), [](const App &a, const App &b) {
        const int byName = a.name.compare(b.name, Qt::CaseInsensitive);
        return byName != 0 ? byName < 0 : a.desktopId < b.desktopId;
    });
    return apps;
}

QString AppCatalog::exportIcon(const QString &desktopId, const QString &setFolder) const
{
    if (setFolder.isEmpty() || !QFileInfo(setFolder).isDir())
        return {};
    const auto app = std::find_if(m_apps.cbegin(), m_apps.cend(), [&](const App &a) { return a.desktopId == desktopId; });
    if (app == m_apps.cend())
        return {};
    QImage image;
    if (app->iconUrl.isLocalFile())
        image.load(app->iconUrl.toLocalFile(), "PNG");
    if (image.size() != QSize(IconPx, IconPx) && !app->iconPath.isEmpty())
        image = drawIcon(app->iconPath);
    if (image.isNull())
        return {};
    const QString relative = "icons/" + desktopId + ".png";
    QDir dir(setFolder);
    if (!dir.mkpath("icons") || !savePng(image, dir.filePath(relative)))
        return {};
    return relative;
}

QVariantList AppCatalog::appsWithIcons() const
{
    QVariantList out;
    for (const App &app : m_apps)
        if (!app.iconUrl.isEmpty())
            out << QVariantMap{{"name", app.name}, {"desktopId", app.desktopId}, {"iconUrl", app.iconUrl}};
    return out;
}
