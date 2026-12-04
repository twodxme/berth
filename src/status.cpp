#include "status.h"

QString statusFor(bool tooOld, bool running, bool connected, bool asleep, bool openIsLive)
{
    if (tooOld)
        return QStringLiteral("tooOld");
    if (!running)
        return QStringLiteral("stopped");
    if (!connected)
        return QStringLiteral("unplugged");
    if (asleep)
        return QStringLiteral("asleep");
    return openIsLive ? QStringLiteral("live") : QStringLiteral("notLive");
}
