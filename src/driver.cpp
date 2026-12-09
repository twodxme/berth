#include "driver.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <memory>

namespace {
// What a failed call's stderr says, in one line: the last line with text in
// it, without the box drawing that typer puts around its errors.
QString lastLine(const QString &err)
{
    const QStringList lines = err.split('\n');
    for (auto line = lines.crbegin(); line != lines.crend(); ++line) {
        QString text;
        for (const QChar ch : *line)
            if (ch.unicode() < 0x2500 || ch.unicode() > 0x257F)
                text += ch;
        text = text.trimmed();
        if (!text.isEmpty())
            return text;
    }
    return {};
}
}  // namespace

Driver::Driver(QString program, QString root, QObject *parent)
    : QObject(parent), m_program(std::move(program)), m_root(std::move(root))
{
}

void Driver::listSets() { setsCall("list", "list", {}); }
void Driver::showSet(const QString &folder) { setsCall("show", "show", {folder}); }
void Driver::activate(const QString &folder) { setsCall("activate", "activate", {folder}); }
void Driver::remove(const QString &folder) { setsCall("remove", "delete", {folder}); }

void Driver::pad(const QJsonObject &changes)
{
    QStringList flags;
    if (changes.contains("brightness"))
        flags << "--brightness" << QString::number(changes.value("brightness").toInt());
    if (changes.contains("style"))
        flags << "--style" << changes.value("style").toString();
    if (changes.contains("clearOnExit"))
        flags << (changes.value("clearOnExit").toBool() ? "--clear-on-exit" : "--no-clear-on-exit");
    if (changes.contains("awayOff"))
        flags << (changes.value("awayOff").toBool() ? "--away-off" : "--no-away-off");
    if (changes.contains("nightDim"))
        flags << (changes.value("nightDim").toBool() ? "--night-dim" : "--no-night-dim");
    if (changes.contains("nightBrightness"))
        flags << "--night-brightness" << QString::number(changes.value("nightBrightness").toInt());
    if (changes.contains("knobReverse"))
        flags << (changes.value("knobReverse").toBool() ? "--knob-reverse" : "--no-knob-reverse");
    setsCall("pad", "pad", flags);
}

void Driver::rules(const QJsonObject &change)
{
    QStringList flags;
    if (change.contains("add"))
        flags << "--add" << change.value("add").toString() << "--to" << change.value("to").toString();
    if (change.contains("remove"))
        flags << "--remove" << change.value("remove").toString();
    setsCall("rules", "rules", flags);
}

// Not setsCall: `sets apps` reads Hyprland, not the sets root, and refuses --root.
void Driver::apps() { run("apps", {"sets", "apps", "--json"}); }

void Driver::info()
{
    QStringList args{"info"};
    if (!m_root.isEmpty())
        args << "--root" << m_root;
    args << "--json";
    run("info", args);
}

void Driver::writeSet(const QString &folder, const QJsonObject &set)
{
    // The set travels on stdin: it can be large and must not hit argv limits.
    setsCall("write", "write", {folder}, QJsonDocument(set).toJson(QJsonDocument::Compact));
}

void Driver::create(const QString &name, const QString &fromFolder)
{
    QStringList positional{name};
    if (!fromFolder.isEmpty())
        positional << "--from" << fromFolder;
    setsCall("create", "create", positional);
}

void Driver::rename(const QString &folder, const QString &name) { setsCall("rename", "rename", {folder, name}); }
void Driver::duplicate(const QString &folder, const QString &name) { setsCall("duplicate", "duplicate", {folder, name}); }

void Driver::renderKey(const QJsonObject &key, const QString &folder, const QString &outPath, const QString &iconImage,
                       const QString &live)
{
    // Here --json carries the key itself rather than switching output mode.
    QStringList args{"render-key", "--json", QString::fromUtf8(QJsonDocument(key).toJson(QJsonDocument::Compact)),
                     "--out", outPath};
    if (!m_root.isEmpty())
        args << "--sets" << m_root;
    if (!folder.isEmpty())
        args << "--set" << folder;
    if (!iconImage.isEmpty())
        args << "--icon-image" << iconImage;
    if (!live.isEmpty())
        args << "--live" << live;
    run("renderKey", args);
}

void Driver::probeLiveScreens()
{
    ask({"render-key", "--help"}, [this](const QByteArray &out) {
        const QString help = QString::fromUtf8(out);
        emit liveScreensProbed(help.contains("--live") && help.contains("--icon-image"));
    });
}

void Driver::probeFeatures()
{
    auto fallBack = [this] { probeLiveScreens(); };
    ask({"features", "--json"}, [this, fallBack](const QByteArray &out) {
        const QJsonDocument doc = QJsonDocument::fromJson(out);
        const QJsonValue list = doc.isObject() ? doc.object().value("features")
                              : doc.isArray()  ? QJsonValue(doc.array())
                                               : QJsonValue();
        if (!list.isArray())
            return fallBack();
        QStringList names;
        for (const QJsonValue &name : list.toArray())
            if (name.isString() && !names.contains(name.toString()))
                names << name.toString();
        if (names != m_features) {
            m_features = names;
            emit featuresChanged();
        }
        emit liveScreensProbed(true);
    }, fallBack);
}

void Driver::probeVersion()
{
    // "0.6.0", or a name before it: the last word that looks like a version.
    auto answer = [this](const QString &text) { emit versionProbed(text); };
    ask({"--version"}, [answer](const QByteArray &out) {
        static const QRegularExpression version(QStringLiteral("(\\d+(?:\\.\\d+)+)\\s*$"));
        const QString line = QString::fromUtf8(out).section('\n', 0, 0).trimmed();
        answer(version.match(line).captured(1));
    }, [answer] { answer({}); });
}

void Driver::ask(const QStringList &cliArgs, const std::function<void(const QByteArray &)> &done,
                 const std::function<void()> &failed)
{
    auto *process = new QProcess(this);
    // Exactly one end is heard, whichever comes first.
    auto over = std::make_shared<bool>(false);
    auto fail = [over, failed] {
        if (*over)
            return;
        *over = true;
        if (failed)
            failed();
    };
    // Killed when it hangs; reaped and deleted once it is really gone.
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, [this, process, fail] {
        process->disconnect(this);
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        process->kill();
        fail();
    });
    timer->start(m_timeoutMs);
    connect(process, &QProcess::errorOccurred, this, [process, fail](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        process->deleteLater();
        fail();
    });
    connect(process, &QProcess::finished, this,
            [process, over, done, fail](int exitCode, QProcess::ExitStatus status) {
        process->deleteLater();
        if (status != QProcess::NormalExit || exitCode != 0)
            return fail();
        if (*over)
            return;
        *over = true;
        done(process->readAllStandardOutput());
    });
    // Plain text, unwrapped: no colour codes or line breaks inside an option.
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove("FORCE_COLOR");
    env.insert("NO_COLOR", "1");
    env.insert("COLUMNS", "200");
    process->setProcessEnvironment(env);
    process->start(m_program, cliArgs);
    process->closeWriteChannel();
}

void Driver::setsCall(const QString &op, const QString &cliOp, const QStringList &positional, const QByteArray &input)
{
    QStringList args{"sets", cliOp};
    args << positional;
    if (!m_root.isEmpty())
        args << "--root" << m_root;
    args << "--json";
    run(op, args, input);
}

QString Driver::tooOldMessage() { return tr("This streamdock is too old for Berth. Update the pad service."); }

bool Driver::isTooOld(const QString &message) { return message == tooOldMessage(); }

QString Driver::notInstalledMessage() { return tr("streamdock is not installed or not runnable"); }

bool Driver::isNotInstalled(const QString &message) { return message == notInstalledMessage(); }

bool Driver::isServiceProblem(const QString &message) { return isTooOld(message) || isNotInstalled(message); }

// The first pad program release with `sets`, which is what isTooOld()
// detects missing: every older one fails Berth's first call.
QString Driver::minimumServiceVersion() { return QStringLiteral("0.2.0"); }

void Driver::fail(const QString &op, const QString &message)
{
    if (message != m_lastError) {
        m_lastError = message;
        emit lastErrorChanged();
    }
    emit failed(op, message);
}

void Driver::run(const QString &op, QStringList cliArgs, const QByteArray &input)
{
    const QString notInstalled = notInstalledMessage();
    const QString tooOld = tooOldMessage();
    const QString noAnswer = tr("streamdock did not answer");
    auto *process = new QProcess(this);
    // A start failure may or may not be followed by finished(); this makes
    // sure the caller hears exactly once either way.
    auto done = std::make_shared<bool>(false);
    const bool isRender = op == "renderKey";
    const QString outPath = isRender ? cliArgs.value(cliArgs.indexOf("--out") + 1) : QString();

    // A hung call is killed, so the window never waits for ever.
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, [=] {
        if (*done)
            return;
        *done = true;
        process->disconnect(this);
        process->kill();
        // Reaped and deleted once it is really gone.
        connect(process, &QProcess::finished, process, &QObject::deleteLater);
        fail(op, noAnswer);
    });
    timer->start(m_timeoutMs);

    connect(process, &QProcess::errorOccurred, this, [=](QProcess::ProcessError error) {
        // Only a failed start is final here; a crash is followed by finished().
        if (error != QProcess::FailedToStart || *done)
            return;
        *done = true;
        fail(op, notInstalled);
        process->deleteLater();
    });

    connect(process, &QProcess::finished, this, [=](int exitCode, QProcess::ExitStatus status) {
        if (*done)
            return;
        *done = true;
        const QByteArray out = process->readAllStandardOutput();
        const QString err = QString::fromUtf8(process->readAllStandardError()).trimmed();
        process->deleteLater();

        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(out, &parseError);
        const QString cliError = doc.isObject() ? doc.object().value("error").toString() : QString();
        auto message = [&] {
            if (!cliError.isEmpty())
                return cliError;
            if (err.contains("No such command") || err.contains("No such option"))
                return tooOld;
            const QString line = lastLine(err);
            return !line.isEmpty() ? line : notInstalled;
        };

        if (status != QProcess::NormalExit || exitCode != 0 || !cliError.isEmpty())
            return fail(op, message());
        if (isRender) // success prints nothing
            return emit finished(op, QJsonValue(outPath));
        if (parseError.error != QJsonParseError::NoError || doc.isNull())
            return fail(op, message());
        emit finished(op, doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array()));
    });

    process->start(m_program, cliArgs);
    if (!input.isEmpty())
        process->write(input);
    process->closeWriteChannel();
}
