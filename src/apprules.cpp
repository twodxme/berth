#include "apprules.h"

#include "driver.h"
#include "setlist.h"

AppRules::AppRules(Driver *driver, SetList *sets, const QString &setsRoot, QObject *parent)
    : QAbstractListModel(parent), m_driver(driver), m_sets(sets), m_file(setsRoot)
{
    connect(m_driver, &Driver::finished, this, &AppRules::onFinished);
    connect(m_driver, &Driver::failed, this, &AppRules::onFailed);
    connect(&m_file, &PadFileWatcher::changedElsewhere, this, &AppRules::read);
    // SetList resets itself whenever it has read the list again.
    connect(m_sets, &QAbstractItemModel::modelReset, this, &AppRules::onSetsChanged);
    // A list read before we were made counts too.
    if (m_sets->rowCount() > 0)
        onSetsChanged();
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
    QSet<QString> folders;
    for (int row = 0; row < m_sets->rowCount(); ++row)
        folders.insert(m_sets->data(m_sets->index(row), SetList::FolderRole).toString());
    // SetList also resets when only the live set moved (every app switch):
    // nothing a rule depends on changed then.
    if (m_setsKnown && folders == m_folders)
        return;
    const bool firstList = !m_setsKnown;
    m_setsKnown = true;
    m_folders = folders;
    for (int row = 0; row < m_rules.size(); ++row) {
        Rule &rule = m_rules[row];
        const bool missing = isMissing(rule.set);
        if (missing == rule.missing)
            continue;
        rule.missing = missing;
        emit dataChanged(index(row), index(row), {SetMissingRole});
    }
    // A set renamed or deleted elsewhere may have taken rules with it. The
    // first list only says what the sets are; the rules are read on refresh().
    if (!firstList)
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
        m_file.noteOwnWrite();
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
