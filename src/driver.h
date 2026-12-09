#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QStringList>

#include <functional>

// The window's only door to the streamdock CLI. Every call starts one
// QProcess with an argument list (never a shell string) and reports back
// asynchronously, so the UI never blocks and calls may overlap.
//
// `op` in finished/failed is the Driver's own method name: "list", "show",
// "write", "activate", "create", "rename", "duplicate", "remove", "pad",
// "rules", "apps", "info", "renderKey" (so "remove", not the CLI's "delete").
//
// Exactly one of finished/failed fires per call. `result` is the CLI's parsed
// stdout JSON, except for write/activate/remove (`{"ok":true}`, passed
// through) and renderKey, whose CLI prints nothing on success: its result is
// the output path as a string.
//
// lastError holds the most recent failure message. A success does not clear
// it: the status line should keep showing what went wrong until the next
// failure replaces it or the window decides to forget it.
class Driver : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    // What the pad service says it can do (`streamdock features --json`):
    // "timer", "agents", "folders", "pad-actions", "toggles", "info", ...
    // Empty until probeFeatures() hears back, and for a service too old to
    // have the command.
    Q_PROPERTY(QStringList features READ features NOTIFY featuresChanged)

public:
    // An empty `root` leaves --root/--sets off so the CLI uses its own default.
    explicit Driver(QString program = "streamdock", QString root = {}, QObject *parent = nullptr);

    QString lastError() const { return m_lastError; }
    QStringList features() const { return m_features; }
    Q_INVOKABLE bool hasFeature(const QString &name) const { return m_features.contains(name); }
    // The CLI this Driver runs, for callers that need a call Driver does not wrap.
    QString program() const { return m_program; }
    // True for the message a streamdock without `sets` produces.
    static bool isTooOld(const QString &message);
    // What any call says when the streamdock predates the commands Berth uses.
    static QString tooOldMessage();
    // What any call says when the streamdock program cannot be started.
    static QString notInstalledMessage();
    static bool isNotInstalled(const QString &message);
    // Too old or not installed: about the pad program as a whole, which the
    // window shows as its own state rather than as one call's failure.
    static bool isServiceProblem(const QString &message);
    // The oldest pad program Berth works with: the first with `sets`.
    static QString minimumServiceVersion();
    // A call that has not answered after this long is killed and fails.
    void setTimeout(int ms) { m_timeoutMs = ms; }

    void listSets();
    void showSet(const QString &folder);
    void writeSet(const QString &folder, const QJsonObject &set);
    void activate(const QString &folder);
    void create(const QString &name, const QString &fromFolder = {});
    void rename(const QString &folder, const QString &name);
    void duplicate(const QString &folder, const QString &name);
    void remove(const QString &folder);
    // Reads the pad's own settings; `changes` (keys brightness: int,
    // style: string, clearOnExit: bool, awayOff: bool, nightDim: bool,
    // nightBrightness: int, knobReverse: bool) are applied first. Either
    // way the result is the settings after the call.
    void pad(const QJsonObject &changes = {});
    // Reads the app rules ([{"app","set"}]); `change` (keys add + to: the
    // app and the set folder it switches to, or remove: an app) is applied
    // first. Either way the result is the rules after the call.
    void rules(const QJsonObject &change = {});
    // The window classes of the open windows, lowercase and sorted.
    void apps();
    // What pad is attached, since when, and how it is set up (`info --json`):
    // {"device": {...} or null, "service": {...}, "pad": {...}}.
    void info();
    // `iconImage`, when given, is the full path of the key's icon picture
    // (its icon_image), passed as --icon-image; `live`, when given, draws the
    // key as that live screen with sample values (--live).
    void renderKey(const QJsonObject &key, const QString &folder, const QString &outPath,
                   const QString &iconImage = {}, const QString &live = {});

    // Asks `render-key --help` whether this streamdock draws live screens
    // and app icons (it names --live and --icon-image). Not an op: the
    // answer comes as liveScreensProbed only, and a CLI that fails or does
    // not answer says nothing (no failed, no lastError).
    void probeLiveScreens();

    // Asks `streamdock features --json` what the service can do (a list of
    // names, or {"features": [...]}) and sets `features`. A service that
    // answers draws live screens and app icons too, so liveScreensProbed(true)
    // follows. One without the command (or with an answer that is not a
    // list) falls back to probeLiveScreens() and keeps `features` empty.
    // Not an op either: no finished, failed or lastError.
    void probeFeatures();

    // Asks `streamdock --version` for the program's version ("0.6.0"); the
    // answer comes as versionProbed, empty when it cannot say. Quiet, like
    // the other probes.
    void probeVersion();

signals:
    void versionProbed(const QString &version);
    void finished(const QString &op, const QJsonValue &result);
    void liveScreensProbed(bool supported);
    void featuresChanged();
    void failed(const QString &op, const QString &message);
    void lastErrorChanged();

private:
    // `cliArgs` are the arguments after the program name, root options excluded.
    void run(const QString &op, QStringList cliArgs, const QByteArray &input = {});
    void setsCall(const QString &op, const QString &cliOp, const QStringList &positional,
                  const QByteArray &input = {});
    void fail(const QString &op, const QString &message);
    // A quiet question to the CLI, outside the ops: `done` gets its stdout
    // when it exits 0; `failed`, when given, hears any other end (an exit
    // code, a crash, a hang, which is killed, or a failed start).
    void ask(const QStringList &cliArgs, const std::function<void(const QByteArray &)> &done,
             const std::function<void()> &failed = {});

    QString m_program, m_root, m_lastError;
    QStringList m_features;
    int m_timeoutMs = 30000;
};
