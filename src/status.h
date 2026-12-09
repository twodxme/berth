#pragma once

#include <QObject>
#include <QString>

// What the toolbar's status pill shows, most important first: "missing"
// (no pad program), "tooOld", "stopped", "unplugged", "asleep", "notLive"
// or "live".
QString statusFor(bool missing, bool tooOld, bool running, bool connected, bool asleep, bool openIsLive);

// The same function for QML (context property `statusHelper`).
class StatusHelper : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    Q_INVOKABLE QString stateFor(bool missing, bool tooOld, bool running, bool connected, bool asleep,
                                 bool openIsLive) const
    {
        return statusFor(missing, tooOld, running, connected, asleep, openIsLive);
    }
    // The message is about the pad program as a whole (not installed, too
    // old), which the window shows as its own state, not in a banner.
    Q_INVOKABLE bool isServiceProblem(const QString &message) const;
};
