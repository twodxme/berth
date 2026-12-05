#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QTimer>

// Watches <root>/pad.yaml for changes Berth did not make itself (the
// Appearance panel, the service, another window).
//
// pad.yaml is replaced atomically, which drops the watch on the file: the
// folder's watch sees the new one arrive, and the file is watched again once
// the burst of events settles (DebounceMs). Only new contents count, so
// events about other files in the folder are ignored.
class PadFileWatcher : public QObject {
    Q_OBJECT

public:
    static constexpr int DebounceMs = 150;

    // `setsRoot` is the streamdock root holding pad.yaml; empty means
    // ~/.config/streamdock, the CLI's own default.
    explicit PadFileWatcher(const QString &setsRoot, QObject *parent = nullptr);

    // Call after a write of Berth's own has landed: the file as it is now
    // is not reported as a change.
    void noteOwnWrite();

signals:
    // pad.yaml holds contents not seen before.
    void changedElsewhere();

private:
    void onEvent();

    QString m_padFile;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
    QByteArray m_seen;
};
