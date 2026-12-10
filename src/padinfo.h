#pragma once

#include <QJsonObject>
#include <QObject>
#include <QVariantList>

class Driver;

// What "About this pad" shows: the attached pad, its connection and how it is
// set up, from `streamdock info --json`. Nothing is asked until refresh();
// the dialog refreshes when it opens and now and then while it stays open.
//
// sections(now) gives the rows for the moment `now` (epoch seconds), so the
// dialog can recompute the uptimes every second without asking again. Each
// section is {title, note, rows}; each row is {name, label, value, detail,
// missing}: `name` is a stable id (e.g. "serial"), `value` reads "Not
// available" (and `missing` is true) when the service does not know, and
// `detail` is an optional second line ("Connected for 2 h 14 min").
//
// Give it a Driver of its own: replies carry no request id.
class PadInfo : public QObject {
    Q_OBJECT
    // Bumped whenever an answer or a failure arrives, so bindings that call
    // sections() or text() read again.
    Q_PROPERTY(int revision READ revision NOTIFY changed)
    // An answer has arrived (sections() is empty until then).
    Q_PROPERTY(bool loaded READ loaded NOTIFY changed)
    // The last call's failure; cleared by the next answer.
    Q_PROPERTY(QString error READ error NOTIFY changed)
    // Berth's own version, as `berth --version` prints it (About Berth shows it).
    Q_PROPERTY(QString berthVersion READ berthVersion CONSTANT)

public:
    // `berthVersion` is shown as Berth's own version.
    PadInfo(Driver *driver, QString berthVersion, QObject *parent = nullptr);

    int revision() const { return m_revision; }
    bool loaded() const { return m_loaded; }
    QString error() const { return m_error; }
    QString berthVersion() const { return m_berthVersion; }

    // Ask the service again. A call still out is not doubled.
    Q_INVOKABLE void refresh();
    // What an answer does: the info to show from now on.
    void setInfo(const QJsonObject &info);
    // Whether the pad service runs (LiveView). While it does not, a stopped
    // or crashed service's last word is not believed: Connected reads "No"
    // and Pad program started "Not running", whatever `info` said.
    void setServiceRunning(bool running);
    bool serviceRunning() const { return m_serviceRunning; }

    Q_INVOKABLE QVariantList sections(double now) const;
    // Every row as a "Label: value" line (a detail in brackets after it),
    // and every note as a line of its own; plain spaces throughout.
    Q_INVOKABLE QString text(double now) const;
    // text(now) to the clipboard.
    Q_INVOKABLE void copy(double now) const;
    // The serial number alone to the clipboard; false when it is unknown.
    Q_INVOKABLE bool copySerial() const;

    // "45 s", "3 min", "2 h 14 min", "1 d 3 h", in whole units, rounded down,
    // with no-break spaces so it never wraps.
    static QString formatDuration(qint64 seconds);

signals:
    void changed();

private:
    void onFinished(const QString &op, const QJsonValue &result);
    void onFailed(const QString &op, const QString &message);

    Driver *m_driver;
    QString m_berthVersion;
    QJsonObject m_info;
    QString m_error;
    int m_revision = 0;
    bool m_loaded = false;
    bool m_busy = false;
    bool m_serviceRunning = true;
};
