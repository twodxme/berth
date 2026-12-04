#pragma once

#include <QObject>
#include <QString>

// What the toolbar's status pill shows, most important first: "tooOld",
// "stopped", "unplugged", "asleep", "notLive" or "live".
QString statusFor(bool tooOld, bool running, bool connected, bool asleep, bool openIsLive);

// The same function for QML (context property `statusHelper`).
class StatusHelper : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    Q_INVOKABLE QString stateFor(bool tooOld, bool running, bool connected, bool asleep, bool openIsLive) const
    {
        return statusFor(tooOld, running, connected, asleep, openIsLive);
    }
};
