#include "cli.h"

#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "berth_version.h"
#include "driver.h"

namespace {
const char *usage =
    "Usage:\n"
    "  berth [open]                  open the window\n"
    "  berth set list [--json]       list the sets; * marks the live one\n"
    "  berth set activate <folder>   make a set live on the pad\n"
    "  berth help                    show this text\n"
    "  berth --version               print Berth's version\n";

// Runs one Driver call to its end. The Driver stays asynchronous; the CLI just
// waits in a local event loop for the one finished/failed that call produces.
bool callDriver(Driver &driver, const std::function<void()> &start, QJsonValue *result, QString *error)
{
    QEventLoop loop;
    bool ok = false;
    QObject::connect(&driver, &Driver::finished, &loop, [&](const QString &, const QJsonValue &value) {
        ok = true;
        *result = value;
        loop.quit();
    });
    QObject::connect(&driver, &Driver::failed, &loop, [&](const QString &, const QString &message) {
        *error = message;
        loop.quit();
    });
    start();
    loop.exec();
    return ok;
}

int mistake(QTextStream &err, const QString &message)
{
    if (!message.isEmpty())
        err << "berth: " << message << "\n";
    err << usage;
    return 1;
}
}  // namespace

bool isCliCommand(const QString &arg)
{
    return arg == "set" || arg == "help" || arg == "--help" || arg == "-h" || arg == "--version";
}

int runCli(const QStringList &args, QTextStream &out, QTextStream &err)
{
    if (args.isEmpty())
        return mistake(err, {});
    if (args[0] == "help" || args[0] == "--help" || args[0] == "-h") {
        out << usage;
        return 0;
    }
    if (args[0] == "--version" && args.size() == 1) {
        out << "berth " << BERTH_VERSION << "\n";
        return 0;
    }
    if (args[0] != "set" || args.size() < 2)
        return mistake(err, args[0] == "set" ? QString() : "unknown command: " + args[0]);

    Driver driver(qEnvironmentVariable("BERTH_STREAMDOCK", "streamdock"),
                  qEnvironmentVariable("BERTH_SETS_ROOT"));
    QJsonValue result;
    QString error;

    if (args[1] == "list" && (args.size() == 2 || (args.size() == 3 && args[2] == "--json"))) {
        if (!callDriver(driver, [&] { driver.listSets(); }, &result, &error)) {
            err << "berth: " << error << "\n";
            return 1;
        }
        const QJsonArray sets = result.toArray();
        if (args.size() == 3) {
            out << QJsonDocument(sets).toJson(QJsonDocument::Compact) << "\n";
            return 0;
        }
        for (const QJsonValue &value : sets) {
            const QJsonObject set = value.toObject();
            out << (set.value("live").toBool() ? "* " : "  ") << set.value("name").toString() << " ("
                << set.value("folder").toString() << ")\n";
        }
        return 0;
    }

    if (args[1] == "activate" && args.size() == 3) {
        if (!callDriver(driver, [&] { driver.activate(args[2]); }, &result, &error)) {
            err << "berth: " << error << "\n";
            return 1;
        }
        return 0;
    }

    return mistake(err, "unknown command: " + args.join(' '));
}
