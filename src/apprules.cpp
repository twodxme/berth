#include "apprules.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include "driver.h"
#include "setlist.h"

namespace {
QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
}  // namespace

AppRules::AppRules(Driver *driver, SetList *sets, const QString &setsRoot, QObject *parent)
    : QAbstractListModel(parent), m_driver(driver), m_sets(sets)
{
    const QString root = !setsRoot.isEmpty()
        ? setsRoot
        : QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/streamdock";
    m_padFile = QDir(root).filePath("pad.yaml");

    connect(m_driver, &Driver::finished, this, &AppRules::onFinished);
    connect(m_driver, &Driver::failed, this, &AppRules::onFailed);
    // SetList resets itself whenever it has read the list again.
    connect(m_sets, &QAbstractItemModel::modelReset, this, &AppRules::onSetsChanged);

    // As in PadSettings: pad.yaml is replaced atomically, so the folder is
    // watched too and the file is watched again once events settle.
    m_watchDebounce.setSingleShot(true);
    m_watchDebounce.setInterval(WatchDebounceMs);
    connect(&m_watchDebounce, &QTimer::timeout, this, &AppRules::onFileEvent);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_watchDebounce, qOverload<>(&QTimer::start));
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_watchDebounce, qOverload<>(&QTimer::start));
    if (QFileInfo::exists(root))
        m_watcher.addPath(root);
    if (QFileInfo::exists(m_padFile))
        m_watcher.addPath(m_padFile);
    m_fileSeen = readFile(m_padFile);
}

int AppRules::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_rules.size(); }

QVariant AppRules::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rules.size())
        return {};
    const Rule &rule = m_rules.at(index.row());
    switch (role) {
    case AppRole:
        return rule.app;
    case SetRole:
        return rule.set;
    case SetMissingRole:
        return rule.missing;
    default:
        return {};
    }
}

QHash<int, QByteArray> AppRules::roleNames() const
{
    return {{AppRole, "app"}, {SetRole, "set"}, {SetMissingRole, "setMissing"}};
}

void AppRules::add(const QString &app, const QString &folder)
{
    if (app.trimmed().isEmpty() || folder.isEmpty())
        return;
    m_pending.append(QJsonObject{{"add", app}, {"to", folder}});
    sendNext();
}

void AppRules::remove(const QString &app)
{
    if (app.trimmed().isEmpty())
        return;
    m_pending.append(QJsonObject{{"remove", app}});
    sendNext();
}

void AppRules::refresh()
{
    m_errorFromChange = false;
    read();
}

void AppRules::read()
{
    m_readWanted = true;
    sendNext();
}

void AppRules::refreshApps()
{
    if (m_appsBusy) {
        m_appsWanted = true;
        return;
    }
    m_appsBusy = true;
    m_driver->apps();
}

void AppRules::sendNext()
{
    if (m_busy)
        return;
    if (!m_pending.isEmpty()) {
        // A change reports the rules back, so it answers a read too.
        m_readWanted = false;
        m_busy = m_busyWriting = true;
        m_driver->rules(m_pending.takeFirst());
    } else if (m_readWanted) {
        m_readWanted = false;
        m_busy = true;
        m_busyWriting = false;
        m_driver->rules();
    }
}

bool AppRules::isMissing(const QString &folder) const { return m_setsKnown && !m_folders.contains(folder); }

void AppRules::apply(const QJsonArray &rules)
{
    QList<Rule> next;
    for (const QJsonValue &v : rules) {
        const QJsonObject o = v.toObject();
        const QString set = o.value("set").toString();
        next.append({o.value("app").toString(), set, isMissing(set)});
    }
    const bool same = std::equal(next.cbegin(), next.cend(), m_rules.cbegin(), m_rules.cend(),
                                 [](const Rule &a, const Rule &b) {
                                     return a.app == b.app && a.set == b.set && a.missing == b.missing;
                                 });
    if (same)
        return;
    beginResetModel();
    m_rules = next;
    endResetModel();
}

void AppRules::onSetsChanged()
{
    m_setsKnown = true;
    m_folders.clear();
    for (int row = 0; row < m_sets->rowCount(); ++row)
        m_folders.insert(m_sets->data(m_sets->index(row), SetList::FolderRole).toString());
    for (int row = 0; row < m_rules.size(); ++row) {
        Rule &rule = m_rules[row];
        const bool missing = isMissing(rule.set);
        if (missing == rule.missing)
            continue;
        rule.missing = missing;
        emit dataChanged(index(row), index(row), {SetMissingRole});
    }
    // A set renamed or deleted elsewhere may have taken rules with it.
    read();
}

void AppRules::setError(const QString &message, bool fromChange, bool fromApps)
{
    m_errorFromChange = fromChange;
    m_errorFromApps = fromApps;
    if (message == m_error)
        return;
    m_error = message;
    emit errorChanged();
}

void AppRules::clearError(bool fromChange)
{
    if (m_errorFromApps || (m_errorFromChange && !fromChange))
        return;
    setError({}, false, false);
}

void AppRules::onFileEvent()
{
    if (QFileInfo::exists(m_padFile) && !m_watcher.files().contains(m_padFile))
        m_watcher.addPath(m_padFile);
    const QString root = QFileInfo(m_padFile).path();
    if (QFileInfo::exists(root) && !m_watcher.directories().contains(root))
        m_watcher.addPath(root);
    const QByteArray contents = readFile(m_padFile);
    if (contents == m_fileSeen)
        return;
    m_fileSeen = contents;
    read();
}

void AppRules::onFinished(const QString &op, const QJsonValue &result)
{
    if (op == "apps") {
        m_appsBusy = false;
        QStringList apps;
        for (const QJsonValue &v : result.toArray()) {
            const QString app = v.toString();
            // Berth is always open while it asks; a rule for it is pointless.
            if (!app.isEmpty() && app != "berth")
                apps << app;
        }
        if (apps != m_openApps) {
            m_openApps = apps;
            emit openAppsChanged();
        }
        if (m_errorFromApps)
            setError({}, false, false);
        if (m_appsWanted) {
            m_appsWanted = false;
            refreshApps();
        }
        return;
    }
    if (op != "rules")
        return;
    m_busy = false;
    const bool wrote = m_busyWriting;
    // Our own change replaced pad.yaml; the watcher must not read it again.
    if (wrote)
        m_fileSeen = readFile(m_padFile);
    apply(result.toArray());
    clearError(wrote);
    sendNext();
}

void AppRules::onFailed(const QString &op, const QString &message)
{
    if (op == "apps") {
        m_appsBusy = false;
        setError(message, false, true);
        if (m_appsWanted) {
            m_appsWanted = false;
            refreshApps();
        }
        return;
    }
    if (op != "rules")
        return;
    m_busy = false;
    setError(message, m_busyWriting, false);
    sendNext();
}
