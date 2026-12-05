#pragma once

#include <QAbstractListModel>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <QTimer>

class Driver;
class SetList;

// The app rules: while a window of `app` is in front, the pad shows `set`.
// They belong to the pad, not to a set, so a change goes out at once, never
// through Save or undo. Every read and change is `streamdock sets rules`;
// Berth never writes pad.yaml, it only watches it to notice changes made
// elsewhere.
//
// Rows: roles `app` (lowercase window class), `set` (folder) and
// `setMissing` (the folder is not in the set list, so the service ignores
// the rule). The rules are read again when pad.yaml changes and when the
// set list does; setMissing is false until the set list has been read.
//
// Changes go out one at a time, in order; the model shows a change once the
// service reports the rules back.
//
// Give it a Driver of its own: replies carry no request id.
class AppRules : public QAbstractListModel {
    Q_OBJECT
    // The classes of the open windows, from the last refreshApps(), without
    // Berth itself.
    Q_PROPERTY(QStringList openApps READ openApps NOTIFY openAppsChanged)
    // The last failed call's message. A refused change's message outlasts
    // the reads after it; it clears when a change lands or refresh() reads
    // again.
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)

public:
    enum Role { AppRole = Qt::UserRole + 1, SetRole, SetMissingRole };
    static constexpr int WatchDebounceMs = 150;

    // `setsRoot` is the streamdock root holding pad.yaml; empty means
    // ~/.config/streamdock, the CLI's own default. `sets` gives the folders
    // a rule may point at.
    AppRules(Driver *driver, SetList *sets, const QString &setsRoot, QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QStringList openApps() const { return m_openApps; }
    QString error() const { return m_error; }

    // `app` is lowercased by the service; an app's earlier rule is replaced.
    Q_INVOKABLE void add(const QString &app, const QString &folder);
    Q_INVOKABLE void remove(const QString &app);
    // Read the rules again (and drop a refused change's message).
    Q_INVOKABLE void refresh();
    // Ask which apps have windows open now.
    Q_INVOKABLE void refreshApps();

signals:
    void openAppsChanged();
    void errorChanged();

private:
    struct Rule {
        QString app, set;
        bool missing = false;
    };

    void read();
    void sendNext();
    void apply(const QJsonArray &rules);
    void onSetsChanged();
    // True when `folder` is known not to be a set.
    bool isMissing(const QString &folder) const;
    void setError(const QString &message, bool fromChange, bool fromApps);
    void clearError(bool fromChange);
    void onFileEvent();
    void onFinished(const QString &op, const QJsonValue &result);
    void onFailed(const QString &op, const QString &message);

    Driver *m_driver;
    SetList *m_sets;
    QString m_padFile;
    QFileSystemWatcher m_watcher;
    QTimer m_watchDebounce;
    QByteArray m_fileSeen;

    QList<Rule> m_rules;
    QStringList m_openApps;
    QString m_error;
    bool m_errorFromChange = false;  // only a landed change or refresh() clears it
    bool m_errorFromApps = false;    // only an apps answer clears it

    // The set list's folders, once it has been read.
    QSet<QString> m_folders;
    bool m_setsKnown = false;

    // Changes not sent yet, in Driver::rules' keys, oldest first.
    QList<QJsonObject> m_pending;
    bool m_readWanted = false;
    bool m_busy = false;
    bool m_busyWriting = false;
    bool m_appsBusy = false;
    bool m_appsWanted = false;
};
