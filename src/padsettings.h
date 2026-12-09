#pragma once

#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QTimer>

#include "padfilewatcher.h"

class Driver;

// The pad's own settings (brightness, key style, blank on exit, off while
// away, dimmed at night and how dim, the knob's turns reversed), which
// belong to the pad rather than to a set: a change goes out at once, never
// through Save or undo. Every read and change is `streamdock sets pad`; Berth
// never writes pad.yaml, it only watches it to notice changes made elsewhere
// (the Appearance panel).
//
// Changes show in the properties at once. Calls go out one at a time, at most
// one per ThrottleMs, each carrying the newest values, so a dragged slider
// costs a few calls and its last value always lands. A reply only overwrites
// the properties when no newer change is waiting to be sent.
//
// Give it a Driver of its own: replies carry no request id.
class PadSettings : public QObject {
    Q_OBJECT
    // False until the first successful read; the controls stay disabled.
    Q_PROPERTY(bool loaded READ loaded NOTIFY loadedChanged)
    Q_PROPERTY(int brightness READ brightness NOTIFY brightnessChanged)
    Q_PROPERTY(QString style READ style NOTIFY styleChanged)
    Q_PROPERTY(bool clearOnExit READ clearOnExit NOTIFY clearOnExitChanged)
    // Off while the screen is locked or off.
    Q_PROPERTY(bool awayOff READ awayOff NOTIFY awayOffChanged)
    // At nightBrightness while the night light is on.
    Q_PROPERTY(bool nightDim READ nightDim NOTIFY nightDimChanged)
    Q_PROPERTY(int nightBrightness READ nightBrightness NOTIFY nightBrightnessChanged)
    // The knob's turns swapped (pad.yaml's knob_reverse), on a service that
    // lists "knob_reverse".
    Q_PROPERTY(bool knobReverse READ knobReverse NOTIFY knobReverseChanged)
    Q_PROPERTY(QStringList styles READ styles CONSTANT)
    // The last failed call's message. A refused change's message outlasts
    // the read that puts the controls back, so it can say why they moved;
    // it clears when a change lands or refresh() reads again.
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)

public:
    static constexpr int ThrottleMs = 100;

    // `setsRoot` is the streamdock root holding pad.yaml; empty means
    // ~/.config/streamdock, the CLI's own default.
    PadSettings(Driver *driver, const QString &setsRoot, QObject *parent = nullptr);

    bool loaded() const { return m_loaded; }
    int brightness() const { return m_brightness; }
    QString style() const { return m_style; }
    bool clearOnExit() const { return m_clearOnExit; }
    bool awayOff() const { return m_awayOff; }
    bool nightDim() const { return m_nightDim; }
    int nightBrightness() const { return m_nightBrightness; }
    bool knobReverse() const { return m_knobReverse; }
    QStringList styles() const { return {"slate", "neon", "vivid"}; }
    QString error() const { return m_error; }

    // 0-100, clamped.
    Q_INVOKABLE void setBrightness(int value);
    // One of styles(); anything else is ignored.
    Q_INVOKABLE void setStyle(const QString &style);
    Q_INVOKABLE void setClearOnExit(bool clear);
    Q_INVOKABLE void setAwayOff(bool off);
    Q_INVOKABLE void setNightDim(bool dim);
    // 0-100, clamped; throttled like brightness.
    Q_INVOKABLE void setNightBrightness(int value);
    Q_INVOKABLE void setKnobReverse(bool reverse);
    // Read the settings again (and drop a refused change's message).
    Q_INVOKABLE void refresh();

signals:
    void loadedChanged();
    void brightnessChanged();
    void styleChanged();
    void clearOnExitChanged();
    void awayOffChanged();
    void nightDimChanged();
    void nightBrightnessChanged();
    void knobReverseChanged();
    void errorChanged();
    // The style in pad.yaml changed (after a change of ours reached it, or
    // one made elsewhere was read): key previews drawn now show it.
    // styleChanged fires earlier, before the change is on disk.
    void styleApplied();

private:
    void read();
    void change(const QString &key, const QJsonValue &value);
    void sendNext();
    void apply(const QJsonObject &settings, bool fromChange);
    void setError(const QString &message);
    void onFinished(const QString &op, const QJsonValue &result);
    void onFailed(const QString &op, const QString &message);

    Driver *m_driver;
    PadFileWatcher m_file;
    QTimer m_throttle;

    bool m_loaded = false;
    int m_brightness = 0;
    QString m_style;
    bool m_clearOnExit = false;
    bool m_awayOff = false;
    bool m_nightDim = false;
    int m_nightBrightness = 25;
    bool m_knobReverse = false;
    QString m_error;
    // The style the CLI last reported, i.e. what pad.yaml holds.
    QString m_appliedStyle;

    // Changes not sent yet, in Driver::pad's keys.
    QJsonObject m_pending;
    bool m_refreshWanted = false;
    bool m_busy = false;
    bool m_busyWriting = false;
    // m_error is a refused change's: only a landed change or refresh() clears it.
    bool m_errorFromChange = false;
};
