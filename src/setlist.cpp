#include "setlist.h"

#include "driver.h"

#include <QJsonObject>

SetList::SetList(Driver *driver, QObject *parent) : QAbstractListModel(parent), m_driver(driver)
{
    connect(driver, &Driver::finished, this, &SetList::onFinished);
    connect(driver, &Driver::failed, this, &SetList::onFailed);
    connect(driver, &Driver::versionProbed, this, [this](const QString &version) {
        // A probe that failed says nothing: a version known stays.
        if (version == m_serviceVersion || (version.isEmpty() && !m_serviceVersion.isEmpty()))
            return;
        m_serviceVersion = version;
        emit serviceVersionChanged();
    });
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, &SetList::refresh);
}

void SetList::setRetryIntervals(int firstStartMs, int afterLoadMs)
{
    m_firstStartRetryMs = firstStartMs;
    m_afterLoadRetryMs = afterLoadMs;
}

QString SetList::minimumServiceVersion() const { return Driver::minimumServiceVersion(); }

int SetList::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_sets.size(); }

QVariant SetList::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_sets.size())
        return {};
    const Entry &e = m_sets.at(index.row());
    switch (role) {
    case FolderRole: return e.folder;
    case NameRole: return e.name;
    case LiveRole: return m_liveFolder.isEmpty() ? e.live : e.folder == m_liveFolder;
    }
    return {};
}

QHash<int, QByteArray> SetList::roleNames() const
{
    return {{FolderRole, "folder"}, {NameRole, "name"}, {LiveRole, "live"}};
}

void SetList::refresh()
{
    expect("list");
    m_driver->listSets();
}

void SetList::activate(const QString &folder)
{
    expect("activate");
    m_driver->activate(folder);
}

void SetList::saveAs(const QString &name, const QString &fromFolder)
{
    expect("create");
    m_driver->create(name, fromFolder);
}

void SetList::rename(const QString &folder, const QString &name)
{
    expect("rename");
    m_driver->rename(folder, name);
}

void SetList::duplicate(const QString &folder, const QString &name)
{
    expect("duplicate");
    m_driver->duplicate(folder, name);
}

void SetList::remove(const QString &folder)
{
    expect("remove");
    m_removing.append(folder);
    m_driver->remove(folder);
}

QString SetList::nameOf(const QString &folder) const
{
    for (const Entry &e : m_sets)
        if (e.folder == folder)
            return e.name;
    return {};
}

QString SetList::liveFolder() const
{
    if (!m_liveFolder.isEmpty())
        return m_liveFolder;
    for (const Entry &e : m_sets)
        if (e.live)
            return e.folder;
    return {};
}

void SetList::setLiveFolder(const QString &folder)
{
    if (folder == m_liveFolder)
        return;
    m_liveFolder = folder;
    refresh();
}

bool SetList::claim(const QString &op)
{
    return m_pending.removeOne(op);
}

void SetList::onFinished(const QString &op, const QJsonValue &result)
{
    if (!claim(op))
        return;
    if (op == "list") {
        const int before = m_sets.size();
        beginResetModel();
        m_sets.clear();
        for (const QJsonValue &v : result.toArray()) {
            const QJsonObject o = v.toObject();
            m_sets.append({o.value("folder").toString(), o.value("name").toString(), o.value("live").toBool()});
        }
        endResetModel();
        m_retry.stop();
        m_retriesLeft = AfterLoadRetries;
        if (m_missing) {
            m_missing = false;
            emit lastErrorChanged();
        }
        if (before != m_sets.size())
            emit countChanged();
        if (!m_loaded) {
            m_loaded = true;
            emit loadedChanged();
        }
        return;
    }
    const QString folder = result.toObject().value("folder").toString();
    if (op == "create")
        emit created(folder);
    else if (op == "rename")
        emit renamed(folder);
    else if (op == "duplicate")
        emit duplicated(folder);
    else if (op == "remove" && !m_removing.isEmpty())
        emit removed(m_removing.takeFirst());
    refresh();
}

void SetList::refreshServiceVersion()
{
    m_driver->probeVersion();
}

void SetList::onFailed(const QString &op, const QString &message)
{
    if (!claim(op))
        return;
    if (op == "remove" && !m_removing.isEmpty())
        m_removing.removeFirst();
    m_lastError = message;
    if (Driver::isTooOld(message))
        m_tooOld = true;
    if (Driver::isNotInstalled(message)) {
        if (!m_loaded) {
            // A first start without the program: keep asking, so installing
            // it needs no restart.
            m_missing = true;
            m_retry.start(m_firstStartRetryMs);
        } else if (m_retriesLeft > 0 && !m_retry.isActive()) {
            // Mid-session (an update replacing the program): look again soon.
            --m_retriesLeft;
            m_retry.start(m_afterLoadRetryMs);
        }
    }
    // Too old: the message says which version this is, asked once.
    if (m_tooOld && !m_versionAsked) {
        m_versionAsked = true;
        m_driver->probeVersion();
    }
    emit lastErrorChanged();
    emit error(message);
}
