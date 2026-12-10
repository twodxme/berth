#pragma once

#include <QAbstractListModel>
#include <QJsonArray>
#include <QJsonValue>
#include <QString>
#include <QTimer>

class Driver;

// The sets on disk, as a list the window can show, switch, name and delete.
// Rows: roles `folder`, `name`, `live`. It reacts only to replies for the ops
// it issued itself, so a Driver shared with other components stays harmless.
//
// `live` follows the pad: once setLiveFolder() has been given a folder, that
// folder is live and the list's own flag is ignored; with an empty folder
// (service not running, unknown) the list's flag is used.
class SetList : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    // The first list reply has arrived, so an empty list means no sets.
    Q_PROPERTY(bool loaded READ loaded NOTIFY loadedChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    // A failure said the streamdock CLI is too old; stays set once seen.
    Q_PROPERTY(bool serviceTooOld READ serviceTooOld NOTIFY lastErrorChanged)
    // The streamdock CLI could not be started before any list answered (a
    // first start without the pad program). The list is asked again every
    // FirstStartRetryMs meanwhile; one that answers clears it. Once a list
    // has answered, a call that cannot start never sets it: the list is
    // asked again after AfterLoadRetryMs, a few times, and the failure is
    // that call's alone.
    Q_PROPERTY(bool serviceMissing READ serviceMissing NOTIFY lastErrorChanged)
    // What a too-old CLI says its version is (asked once, when it is found
    // too old), or "" when it cannot say.
    Q_PROPERTY(QString serviceVersion READ serviceVersion NOTIFY serviceVersionChanged)
    // The oldest pad program Berth works with (Driver::minimumServiceVersion).
    Q_PROPERTY(QString minimumServiceVersion READ minimumServiceVersion CONSTANT)

public:
    enum Role { FolderRole = Qt::UserRole + 1, NameRole, LiveRole };

    static constexpr int FirstStartRetryMs = 5000;
    static constexpr int AfterLoadRetryMs = 2000;
    static constexpr int AfterLoadRetries = 3;

    explicit SetList(Driver *driver, QObject *parent = nullptr);
    // For tests: shorter waits than the defaults above.
    void setRetryIntervals(int firstStartMs, int afterLoadMs);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_sets.size(); }
    bool loaded() const { return m_loaded; }
    QString lastError() const { return m_lastError; }
    bool serviceTooOld() const { return m_tooOld; }
    bool serviceMissing() const { return m_missing; }
    QString serviceVersion() const { return m_serviceVersion; }
    QString minimumServiceVersion() const;

    Q_INVOKABLE void refresh();
    // Asks the pad program for its version again (About Berth shows it); quiet.
    Q_INVOKABLE void refreshServiceVersion();
    Q_INVOKABLE void activate(const QString &folder);
    Q_INVOKABLE void saveAs(const QString &name, const QString &fromFolder);
    Q_INVOKABLE void rename(const QString &folder, const QString &name);
    Q_INVOKABLE void duplicate(const QString &folder, const QString &name);
    Q_INVOKABLE void remove(const QString &folder);
    Q_INVOKABLE QString nameOf(const QString &folder) const;
    // The folder of the live row, or "" when no row is live.
    Q_INVOKABLE QString liveFolder() const;

public slots:
    void setLiveFolder(const QString &folder);

signals:
    void created(const QString &folder);
    // The folder a rename or duplicate produced, and the folder a delete removed.
    void renamed(const QString &folder);
    void duplicated(const QString &folder);
    void removed(const QString &folder);
    void error(const QString &message);
    void countChanged();
    void loadedChanged();
    void lastErrorChanged();
    void serviceVersionChanged();

private:
    struct Entry {
        QString folder, name;
        bool live;
    };

    void onFinished(const QString &op, const QJsonValue &result);
    void onFailed(const QString &op, const QString &message);
    // Remember that `op` is ours; replies for ops nobody here asked for are ignored.
    void expect(const QString &op) { m_pending.append(op); }
    bool claim(const QString &op);

    Driver *m_driver;
    QList<Entry> m_sets;
    QString m_liveFolder, m_lastError;
    bool m_tooOld = false;
    bool m_missing = false;
    bool m_versionAsked = false;
    QTimer m_retry;
    int m_firstStartRetryMs = FirstStartRetryMs, m_afterLoadRetryMs = AfterLoadRetryMs;
    int m_retriesLeft = 0;
    QString m_serviceVersion;
    bool m_loaded = false;
    QStringList m_pending;
    QStringList m_removing;  // folders of delete calls in flight, oldest first
};
