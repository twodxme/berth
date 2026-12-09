#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include "padlayout.h"

// What the pad shows right now, read from the service's mirror directory
// ($XDG_RUNTIME_DIR/streamdock/live: state.json and slot-01.png..slot-18.png).
//
// The service replaces files atomically, so the watcher re-arms after every
// change; the folder's parent is watched too, so a folder that does not
// exist yet is noticed when it comes. Whether the service runs is asked
// (`systemctl --user is-active`) at start, after Start, and then once per
// slow tick (ServiceCheckMs), never more often. The slot
// pictures are not removed when the pad sleeps or disconnects, and state.json
// outlives a killed service, so slotUrl() simply follows the files; the QML
// dims the picture using connected / asleep / serviceRunning.
//
// Every property shares one NOTIFY signal, changed(), which also fires when a
// slot file appears, vanishes or is rewritten. `revision` bumps with it.
class LiveView : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool serviceRunning READ serviceRunning NOTIFY changed)
    // The first is-active check has answered; until then serviceRunning is
    // only a guess.
    Q_PROPERTY(bool checked READ checked NOTIFY changed)
    Q_PROPERTY(bool connected READ connected NOTIFY changed)
    Q_PROPERTY(bool asleep READ asleep NOTIFY changed)
    Q_PROPERTY(QString setFolder READ setFolder NOTIFY changed)
    Q_PROPERTY(QString setName READ setName NOTIFY changed)
    // Name of the page the pad shows (main or a folder); empty when unknown.
    Q_PROPERTY(QString page READ page NOTIFY changed)
    // The set picked by hand; setFolder differs from it while an app rule
    // has switched the pad.
    Q_PROPERTY(QString pickedFolder READ pickedFolder NOTIFY changed)
    // The app (window class) whose rule chose the set on the pad; empty when
    // no rule did.
    Q_PROPERTY(QString byApp READ byApp NOTIFY changed)
    // Night light is on (the service's `night`), whatever night dimming says.
    Q_PROPERTY(bool night READ night NOTIFY changed)
    // The service can follow the desktop (Hyprland); false only when a
    // running service reports `desktop: "unavailable"`.
    Q_PROPERTY(bool desktopAvailable READ desktopAvailable NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString warning READ warning NOTIFY changed)
    Q_PROPERTY(int revision READ revision NOTIFY changed)

public:
    // Program + arguments for "is the service active?" (exit 0 = yes) and for
    // "start it". Tests inject fakes; the defaults talk to systemd.
    struct Commands {
        QStringList isActive{"systemctl", "--user", "is-active", "streamdock"};
        QStringList start{"systemctl", "--user", "start", "streamdock"};
    };

    // How often the service's state is asked, by default.
    static constexpr int ServiceCheckMs = 10000;

    // An empty `liveDir` means the service's own default.
    explicit LiveView(QString liveDir = {}, QObject *parent = nullptr);
    // `pollMs`: how often the service's state is asked (and the files read
    // again besides the watcher).
    LiveView(QString liveDir, Commands commands, int pollMs = ServiceCheckMs, QObject *parent = nullptr);

    ~LiveView() override;

    static QString defaultLiveDir();

    bool serviceRunning() const { return m_running; }
    bool checked() const { return m_checked; }
    // A dead service's stale state.json must not claim the pad is connected.
    bool connected() const { return m_running && m_connected; }
    bool asleep() const { return m_asleep; }
    QString setFolder() const { return m_setFolder; }
    QString setName() const { return m_setName; }
    QString page() const { return m_page; }
    QString pickedFolder() const { return m_pickedFolder; }
    QString byApp() const { return m_byApp; }
    // A dead service's stale state.json says nothing about now.
    bool night() const { return m_running && m_night; }
    bool desktopAvailable() const { return !m_running || m_desktopAvailable; }
    // A failed Start click wins over the service's own error until the service runs.
    QString error() const { return m_startError.isEmpty() ? m_error : m_startError; }
    QString warning() const { return m_warning; }
    int revision() const { return m_revision; }

    // `position` is a pad position 0-17; empty URL when out of range or the
    // slot file is absent. The ?r= query makes QML reload a replaced file.
    Q_INVOKABLE QUrl slotUrl(int position) const;
    Q_INVOKABLE void startService();

public slots:
    void refresh();

signals:
    void changed();
    // A control was pressed or turned since the last read (not on the first read).
    void input(const QString &id);

private:
    void init(int pollMs);
    void checkService();
    void setStartError(const QString &message);
    void readState();
    void rearm();

    QString m_dir;
    Commands m_commands;
    QFileSystemWatcher m_watcher;
    QTimer m_poll;
    QProcess *m_check = nullptr;
    QProcess *m_start = nullptr;
    QString m_startError;

    bool m_checked = false;
    bool m_running = false, m_connected = false, m_asleep = false;
    bool m_night = false, m_desktopAvailable = true;
    QString m_setFolder, m_setName, m_page, m_pickedFolder, m_byApp, m_error, m_warning;
    int m_revision = 0;
    // Per slot: size and mtime, to notice a rewritten file. mtime 0 = absent.
    struct SlotStamp {
        qint64 size = -1, mtime = 0;
        bool operator==(const SlotStamp &o) const { return size == o.size && mtime == o.mtime; }
    };
    SlotStamp m_stamps[PadLayout::GridCount + PadLayout::StripCount];
    QByteArray m_lastState;
    double m_inputAt = 0;
    bool m_stateSeen = false;  // state.json has been read once
};
