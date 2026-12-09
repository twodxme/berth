#include "status.h"

#include "driver.h"

bool StatusHelper::isServiceProblem(const QString &message) const { return Driver::isServiceProblem(message); }

QString statusFor(bool missing, bool tooOld, bool running, bool connected, bool asleep, bool openIsLive)
{
    if (missing)
        return QStringLiteral("missing");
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
