#include "berth_version.h"
#include <QDir>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QScopeGuard>
#include <QPainter>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSignalSpy>
#include <QRegularExpression>
#include <QSet>

#include <unistd.h>
#include <memory>
#include <QClipboard>
#include <QGuiApplication>
#include <QtTest>
#include <QProcess>
#include <cmath>

#include "actionlibrary.h"
#include "animationimport.h"
#include "appcatalog.h"
#include "apprules.h"
#include "cli.h"
#include "deckmodel.h"
#include "driver.h"
#include "iconcatalog.h"
#include "imageimport.h"
#include "imagekeeper.h"
#include "keyclipboard.h"
#include "liveview.h"
#include "padlayout.h"
#include "padinfo.h"
#include "padsettings.h"
#include "setlist.h"
#include "singleinstance.h"
#include "status.h"
#include "theme.h"
#include "translator.h"
#include "wiring.h"

namespace {
static bool imageSizeValid(const QSizeF &s) { return s.isValid(); }
static void writeAtomic(const QString &path, const QByteArray &data)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        qFatal("cannot write %s", qPrintable(path));
}

// Sets env vars for one test and removes them again even when a check fails
// and returns early, so later tests never inherit them.
struct FakeEnv {
    QByteArrayList names;
    void set(const char *name, const QByteArray &value)
    {
        qputenv(name, value);
        names << name;
    }
    ~FakeEnv()
    {
        for (const QByteArray &n : names)
            qunsetenv(n.constData());
    }
};

static LiveView::Commands activeService() { return {{"/bin/sh", "-c", "echo active"}, {"true"}}; }
// Active while `marker` exists, so a test can flip the service off.
static LiveView::Commands serviceWhileMarker(const QString &marker, QStringList start = {"true"})
{
    return {{"/bin/sh", "-c", "test -e '" + marker + "' && echo active || { echo inactive; exit 3; }"}, start};
}
static LiveView::Commands inactiveService() { return {{"/bin/sh", "-c", "echo inactive; exit 3"}, {"true"}}; }
}  // namespace

class BerthTests : public QObject {
    Q_OBJECT

private slots:
    // The command line talks to the fake through the same env override the
    // window uses, and runCli is called directly so no process is needed.
    void cliSetListJson()
    {
        FakeEnv env;
        const QByteArray list = R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false}])";
        env.set("BERTH_STREAMDOCK", fake().toUtf8());
        env.set("FAKE_SETS", list);
        QString outText, errText;
        QTextStream out(&outText), err(&errText);
        QCOMPARE(runCli({"set", "list", "--json"}, out, err), 0);
        out.flush();
        QCOMPARE(QJsonDocument::fromJson(outText.toUtf8()).array(), QJsonDocument::fromJson(list).array());
        QVERIFY(!outText.trimmed().contains('\n'));
        QVERIFY(errText.isEmpty());
    }

    void cliSetListPlain()
    {
        FakeEnv env;
        env.set("BERTH_STREAMDOCK", fake().toUtf8());
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false}])");
        QString outText, errText;
        QTextStream out(&outText), err(&errText);
        QCOMPARE(runCli({"set", "list"}, out, err), 0);
        out.flush();
        QCOMPARE(outText, QString("* Daily (daily)\n  Work (work)\n"));
        QVERIFY(errText.isEmpty());
    }

    void cliActivateUnknownFails()
    {
        FakeEnv env;
        env.set("BERTH_STREAMDOCK", fake().toUtf8());
        env.set("FAKE_ACTIVATE_FAIL", "1");
        QString outText, errText;
        QTextStream out(&outText), err(&errText);
        QCOMPARE(runCli({"set", "activate", "nope"}, out, err), 1);
        err.flush();
        QVERIFY2(errText.contains("no such set: nope"), qPrintable(errText));
        QVERIFY(outText.isEmpty());
    }

    void cliActivateSucceeds()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("BERTH_STREAMDOCK", fake().toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        QString outText, errText;
        QTextStream out(&outText), err(&errText);
        QCOMPARE(runCli({"set", "activate", "work"}, out, err), 0);
        QVERIFY(errText.isEmpty());
        QVERIFY(readLines(dir.filePath("log")).join("\n").contains("sets activate work"));
    }

    void cliUnknownCommandFails()
    {
        QString outText, errText;
        QTextStream out(&outText), err(&errText);
        QCOMPARE(runCli({"frobnicate"}, out, err), 1);
        QCOMPARE(runCli({"set", "activate"}, out, err), 1);
        err.flush();
        QVERIFY(errText.contains("Usage:"));
        QVERIFY(outText.isEmpty());
        outText.clear();
        QCOMPARE(runCli({"help"}, out, err), 0);
        out.flush();
        QVERIFY(outText.contains("Usage:"));
    }

    void libraryLoadsBundledEntries()
    {
        FakeEnv env;
        Driver driver(fake());
        SetList list(&driver);
        ActionLibrary lib(&list);
        QVERIFY(lib.rowCount() >= 16);
        const QVariantMap first = lib.entry(0);
        QCOMPARE(first.value("title").toString(), QString("Terminal"));
        QCOMPARE(first.value("kind").toString(), QString("command"));
        QCOMPARE(first.value("value").toString(), QString("omarchy-launch-terminal"));
    }

    void libraryIconsAreServiceIcons()
    {
        FakeEnv env;
        Driver driver(fake());
        SetList list(&driver);
        ActionLibrary lib(&list);
        const QStringList allowed = {"power", "sun", "moon", "bulb", "monitor", "droplet", "meter", "brightness", "contrast", "refresh", "cycle", "plus", "minus", "play", "lock", "gear", "dot", "terminal", "globe", "folder", "next", "prev", "pause", "mute", "volume", "camera", "crop", "menu", "bell", "record"};
        for (int i = 0; i < lib.rowCount(); ++i)
            QVERIFY2(allowed.contains(lib.entry(i).value("icon").toString()), qPrintable(lib.entry(i).value("title").toString()));
    }

    void libraryFiltersByQuery()
    {
        FakeEnv env;
        Driver driver(fake());
        SetList list(&driver);
        ActionLibrary lib(&list);
        const int all = lib.rowCount();
        lib.setQuery("VOL");
        QCOMPARE(lib.rowCount(), 3);
        for (int i = 0; i < lib.rowCount(); ++i) {
            const QVariantMap e = lib.entry(i);
            QVERIFY(e.value("title").toString().contains("vol", Qt::CaseInsensitive) || e.value("category").toString().contains("vol", Qt::CaseInsensitive));
        }
        lib.setQuery("");
        QCOMPARE(lib.rowCount(), all);
    }

    void libraryMatchesActionsWhateverTheQuery()
    {
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"work","name":"Work","live":false}])");
        Driver driver(fake());
        SetList list(&driver);
        ActionLibrary lib(&list);
        list.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(list.rowCount(), 1, 5000);
        lib.setQuery("zzz");  // the search hides every row; matching still sees them
        QCOMPARE(lib.rowCount(), 0);
        QCOMPARE(lib.entryFor("command", "omarchy-shell media playPause").value("title").toString(), QString("Play / Pause"));
        QCOMPARE(lib.entryFor("command", "omarchy-shell media playPause").value("icon").toString(), QString("play"));
        QCOMPARE(lib.entryFor("set", "work").value("title").toString(), QString("Switch to Work"));
        QVERIFY(lib.entryFor("command", "my-own-script").isEmpty());
        // "Run a command" has no value: an empty command matches nothing.
        QVERIFY(lib.entryFor("command", "").isEmpty());
    }

    void libraryFollowsLanguageChanges()
    {
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true}])");
        Driver driver(fake());
        SetList list(&driver);
        ActionLibrary lib(&list);
        list.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(list.rowCount(), 1, 5000);
        QTemporaryDir dir;
        write(dir.path() + "/language", "da\n");
        write(dir.path() + "/da.json", R"({"Terminal": "Terminalen", "Apps": "Programmer", "Switch to %1": "Skift til %1"})");
        Translator translator(dir.path() + "/language", dir.path());
        QCoreApplication::installTranslator(&translator);
        auto remove = qScopeGuard([&] { QCoreApplication::removeTranslator(&translator); });
        lib.retranslate();
        QCOMPARE(lib.entry(0).value("title").toString(), QString("Terminalen"));
        QCOMPARE(lib.entry(0).value("category").toString(), QString("Programmer"));
        lib.setQuery("programmer");  // filters on the translated category
        QCOMPARE(lib.rowCount(), 3);
        lib.setQuery("skift");
        QCOMPARE(lib.rowCount(), 1);
        QCOMPARE(lib.entry(0).value("value").toString(), QString("daily"));
        QCOMPARE(lib.entry(0).value("category").toString(), QString("Deck"));
    }

    void libraryListsSetSwitches()
    {
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false}])");
        Driver driver(fake());
        SetList list(&driver);
        ActionLibrary lib(&list);
        list.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(list.rowCount(), 2, 5000);
        QStringList titles, values;
        for (int i = 0; i < lib.rowCount(); ++i)
            if (lib.entry(i).value("kind").toString() == "set") {
                titles << lib.entry(i).value("title").toString();
                values << lib.entry(i).value("value").toString();
            }
        QCOMPARE(values, QStringList({"daily", "work"}));
        QCOMPARE(titles, QStringList({"Switch to Daily", "Switch to Work"}));
    }

    void libraryFollowsSetRenames()
    {
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false}])");
        Driver driver(fake());
        SetList list(&driver);
        ActionLibrary lib(&list);
        list.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(list.rowCount(), 2, 5000);
        env.set("FAKE_SETS", R"([{"folder":"work","name":"Office","live":false}])");
        list.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(list.rowCount(), 1, 5000);
        QStringList titles, values;
        for (int i = 0; i < lib.rowCount(); ++i)
            if (lib.entry(i).value("kind").toString() == "set") {
                titles << lib.entry(i).value("title").toString();
                values << lib.entry(i).value("value").toString();
            }
        QCOMPARE(titles, QStringList({"Switch to Office"}));
        QCOMPARE(values, QStringList({"work"}));
    }

    void setListShowsLive()
    {
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false}])");
        Driver driver(fake());
        SetList list(&driver);
        list.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(list.rowCount(), 2, 5000);
        QCOMPARE(list.count(), 2);
        QCOMPARE(list.index(0).data(SetList::FolderRole).toString(), QString("daily"));
        QCOMPARE(list.index(0).data(SetList::NameRole).toString(), QString("Daily"));
        QCOMPARE(list.index(0).data(SetList::LiveRole).toBool(), true);
        QCOMPARE(list.index(1).data(SetList::LiveRole).toBool(), false);
        QCOMPARE(list.nameOf("work"), QString("Work"));
        QCOMPARE(list.nameOf("nope"), QString());
    }

    void setListLiveFolderOverridesListFlag()
    {
        FakeEnv env;
        QTemporaryDir dir;
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false}])");
        Driver driver(fake());
        SetList list(&driver);
        list.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(list.rowCount(), 2, 5000);
        list.setLiveFolder("work");  // switched from the pad
        QTRY_COMPARE_WITH_TIMEOUT(callsLogged(dir.filePath("log")).count("sets list --json"), 2, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(list.index(1).data(SetList::LiveRole).toBool(), 5000);
        QCOMPARE(list.index(0).data(SetList::LiveRole).toBool(), false);
        list.setLiveFolder("work");  // unchanged: no extra refresh
        list.setLiveFolder({});      // unknown: the list's own flag again
        QTRY_VERIFY_WITH_TIMEOUT(list.index(0).data(SetList::LiveRole).toBool(), 5000);
        QVERIFY(!list.index(1).data(SetList::LiveRole).toBool());
        // Three lists in all: the first, and one per changed live folder.
        QTRY_COMPARE_WITH_TIMEOUT(callsLogged(dir.filePath("log")).count("sets list --json"), 3, 5000);
    }

    void setListRenameRefreshes()
    {
        FakeEnv env;
        QTemporaryDir dir;
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake());
        SetList list(&driver);
        list.rename("daily", "Work");
        QTRY_COMPARE_WITH_TIMEOUT(callsLogged(dir.filePath("log")).count("sets list --json"), 1, 5000);
        const QStringList calls = callsLogged(dir.filePath("log"));
        QCOMPARE(calls.value(0), QString("sets rename daily Work --json"));
    }

    void setListSaveAsReportsNewFolder()
    {
        FakeEnv env;
        env.set("FAKE_FOLDER", "fresh");
        Driver driver(fake());
        SetList list(&driver);
        QSignalSpy created(&list, &SetList::created);
        list.saveAs("Fresh", "daily");
        QTRY_COMPARE_WITH_TIMEOUT(created.count(), 1, 5000);
        QCOMPARE(created.first().first().toString(), QString("fresh"));
        QTRY_COMPARE_WITH_TIMEOUT(list.rowCount(), 1, 5000);  // refreshed
    }

    void setListRemoveLiveRefused()
    {
        FakeEnv env;
        Driver driver(fake());
        SetList list(&driver);
        list.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(list.rowCount(), 1, 5000);
        env.set("FAKE_DELETE_FAIL", "1");
        QSignalSpy error(&list, &SetList::error);
        list.remove("daily");
        QTRY_COMPARE_WITH_TIMEOUT(error.count(), 1, 5000);
        QCOMPARE(error.first().first().toString(), QString("cannot delete the live set"));
        QCOMPARE(driver.lastError(), QString("cannot delete the live set"));
        QCOMPARE(list.lastError(), QString("cannot delete the live set"));
        QCOMPARE(list.rowCount(), 1);
    }

    void setListReportsRenamedDuplicatedRemoved()
    {
        FakeEnv env;
        env.set("FAKE_FOLDER", "fresh");
        Driver driver(fake());
        SetList list(&driver);
        QSignalSpy renamed(&list, &SetList::renamed), duplicated(&list, &SetList::duplicated),
            removed(&list, &SetList::removed), created(&list, &SetList::created);
        list.rename("daily", "Fresh");
        QTRY_COMPARE_WITH_TIMEOUT(renamed.count(), 1, 5000);
        QCOMPARE(renamed.first().first().toString(), QString("fresh"));
        list.duplicate("daily", "Fresh");
        QTRY_COMPARE_WITH_TIMEOUT(duplicated.count(), 1, 5000);
        QCOMPARE(duplicated.first().first().toString(), QString("fresh"));
        list.remove("work");
        QTRY_COMPARE_WITH_TIMEOUT(removed.count(), 1, 5000);
        QCOMPARE(removed.first().first().toString(), QString("work"));
        QCOMPARE(created.count(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(list.liveFolder(), QString("daily"), 5000);
    }

    void setListRefusedRemoveIsNotRemoved()
    {
        FakeEnv env;
        env.set("FAKE_DELETE_FAIL", "1");
        Driver driver(fake());
        SetList list(&driver);
        QSignalSpy removed(&list, &SetList::removed), error(&list, &SetList::error);
        list.remove("daily");
        QTRY_COMPARE_WITH_TIMEOUT(error.count(), 1, 5000);
        QCOMPARE(removed.count(), 0);
    }

    void setListIgnoresOtherComponentsReplies()
    {
        Driver driver(fake());
        SetList list(&driver);
        QSignalSpy created(&list, &SetList::created);
        driver.create("Other");  // not issued by the list
        QTest::qWait(300);
        QCOMPARE(created.count(), 0);
        QCOMPARE(list.rowCount(), 0);
    }

    void padLayoutNumbersTheUnit()
    {
        QCOMPARE(PadLayout::GridCount, 15);
        QCOMPARE(PadLayout::StripCount, 3);
        QCOMPARE(PadLayout::slotFor(0), 1);
        QCOMPARE(PadLayout::slotFor(17), 18);
        QCOMPARE(QString(PadLayout::Controls[3].id), QString("knob_ccw"));
        QCOMPARE(QString(PadLayout::Controls[3].label), QString("Turn right"));
    }

    void themeFallsBack()
    {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QString("black"));
    }

    void themeReadsAccent()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("theme");
        QFile colors(dir.path() + "/theme/colors.toml");
        QVERIFY(colors.open(QIODevice::WriteOnly));
        colors.write("accent = \"#112233\"\n");
        colors.close();

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QString("#112233"));
        QCOMPARE(theme.accentForeground(), QString("white"));
    }

    void themeFollowsHyprlandRounding()
    {
        QTemporaryDir dir;
        const QString response = dir.filePath("response.json"), command = dir.filePath("hyprctl");
        auto write = [](const QString &path, const QByteArray &data) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
        };
        QVERIFY(write(command, "#!/bin/sh\ncat '" + response.toUtf8() + "'\n"));
        QVERIFY(QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        QVERIFY(write(response, "{\"int\":0}"));

        Theme theme(dir.path(), nullptr, command);
        QCOMPARE(theme.radius(), 0);
        QVERIFY(write(response, "{\"int\":6}"));
        QTRY_COMPARE(theme.radius(), 6);
    }

    void translatorFallsBackToEnglish()
    {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile()
    {
        QTemporaryDir dir;
        write(dir.path() + "/language", "pt-BR\n");
        write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})");
        write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})");

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorPicksPluralForms()
    {
        QTemporaryDir dir;
        write(dir.path() + "/language", "ru\n");
        write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"}})");
        write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})");

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        QCOMPARE(Translator::pluralCategory("ar", 11), QString("many"));
        QCOMPARE(Translator::pluralCategory("ja", 1), QString("other"));
    }

    void driverListParsesSets()
    {
        Driver driver(fake());
        QSignalSpy finished(&driver, &Driver::finished), failed(&driver, &Driver::failed);
        driver.listSets();
        QVERIFY(finished.wait(5000));
        QCOMPARE(failed.count(), 0);
        QCOMPARE(finished.at(0).at(0).toString(), QString("list"));
        const QJsonArray sets = finished.at(0).at(1).toJsonValue().toArray();
        QCOMPARE(sets.size(), 1);
        QCOMPARE(sets[0].toObject().value("folder").toString(), QString("daily"));
        QCOMPARE(sets[0].toObject().value("name").toString(), QString("Daily"));
        QVERIFY(sets[0].toObject().value("live").toBool());
    }

    void driverWritePassesJsonOnStdin()
    {
        QTemporaryDir dir;
        qputenv("FAKE_OUT", dir.filePath("out.json").toUtf8());
        const QJsonObject set{{"settings", QJsonObject{{"name", "Daily"}}},
                              {"pages", QJsonArray{QJsonObject{{"name", "main"}, {"keys", QJsonArray()}}}}};
        Driver driver(fake());
        QSignalSpy finished(&driver, &Driver::finished);
        driver.writeSet("daily", set);
        QVERIFY(finished.wait(5000));
        QCOMPARE(finished.at(0).at(0).toString(), QString("write"));
        QFile out(dir.filePath("out.json"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(out.readAll()).object(), set);
        qunsetenv("FAKE_OUT");
    }

    void driverReportsCliError()
    {
        Driver driver(fake());
        QSignalSpy failed(&driver, &Driver::failed), finished(&driver, &Driver::finished);
        QSignalSpy lastError(&driver, &Driver::lastErrorChanged);
        driver.writeSet("broken", QJsonObject{{"pages", 1}});
        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.at(0).at(0).toString(), QString("write"));
        QCOMPARE(failed.at(0).at(1).toString(), QString("bad set: pages"));
        QCOMPARE(driver.lastError(), QString("bad set: pages"));
        QCOMPARE(lastError.count(), 1);
        QCOMPARE(finished.count(), 0);
    }

    void driverMissingProgram()
    {
        Driver driver("/nonexistent/streamdock");
        QSignalSpy failed(&driver, &Driver::failed), finished(&driver, &Driver::finished);
        driver.listSets();
        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.at(0).at(0).toString(), QString("list"));
        QCOMPARE(failed.at(0).at(1).toString(), QString("streamdock is not installed or not runnable"));
        QTest::qWait(100); // a stray second signal would land here
        QCOMPARE(failed.count(), 1);
        QCOMPARE(finished.count(), 0);
    }

    void driverRenderKeySucceedsOnQuietExit()
    {
        QTemporaryDir dir;
        qputenv("FAKE_ARGS", dir.filePath("args").toUtf8());
        Driver driver(fake(), "/some/root");
        QSignalSpy finished(&driver, &Driver::finished), failed(&driver, &Driver::failed);
        driver.renderKey(QJsonObject{{"title", "Hi"}}, "daily", "/tmp/out.png");
        QVERIFY(finished.wait(5000));
        QCOMPARE(failed.count(), 0);
        QCOMPARE(finished.at(0).at(0).toString(), QString("renderKey"));
        QCOMPARE(finished.at(0).at(1).toJsonValue().toString(), QString("/tmp/out.png"));
        QCOMPARE(readLines(dir.filePath("args")),
                 (QStringList{"render-key", "--json", "{\"title\":\"Hi\"}", "--out", "/tmp/out.png", "--sets",
                              "/some/root", "--set", "daily"}));
        qunsetenv("FAKE_ARGS");
    }

    void driverRenderKeyFailureUsesStderr()
    {
        qputenv("FAKE_RENDER_FAIL", "1");
        Driver driver(fake());
        QSignalSpy failed(&driver, &Driver::failed);
        driver.renderKey(QJsonObject(), "daily", "/tmp/out.png");
        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.at(0).at(1).toString(), QString("cannot render key"));
        qunsetenv("FAKE_RENDER_FAIL");
    }

    void driverOldCliSaysUpdate()
    {
        FakeEnv env;
        env.set("FAKE_OLD", "1");
        Driver driver(fake());
        QSignalSpy failed(&driver, &Driver::failed);
        driver.listSets();
        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.at(0).at(1).toString(),
                 QString("This streamdock is too old for Berth. Update the pad service."));
    }

    void driverOldCliOptionSaysUpdate()
    {
        FakeEnv env;
        env.set("FAKE_NO_CLEAR_OPTION", "1");
        Driver driver(fake());
        QSignalSpy failed(&driver, &Driver::failed);
        driver.pad(QJsonObject{{"clearOnExit", false}});
        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.at(0).at(1).toString(), Driver::tooOldMessage());
    }

    void driverReportsLastStderrLine()
    {
        FakeEnv env;
        env.set("FAKE_RENDER_FAIL", "2");
        Driver driver(fake());
        QSignalSpy failed(&driver, &Driver::failed);
        driver.renderKey(QJsonObject(), "daily", "/tmp/out.png");
        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.at(0).at(1).toString(), QString("ValueError: bad colour teal"));
        // A boxed error: the box drawing goes, the message stays.
        qputenv("FAKE_RENDER_FAIL", "3");
        driver.renderKey(QJsonObject(), "daily", "/tmp/out.png");
        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.at(1).at(1).toString(), QString("Missing option '--out'."));
    }

    void driverTimesOut()
    {
        FakeEnv env;
        env.set("FAKE_SLEEP", "3");
        Driver driver(fake());
        driver.setTimeout(200);
        QSignalSpy failed(&driver, &Driver::failed), finished(&driver, &Driver::finished);
        QElapsedTimer clock;
        clock.start();
        driver.listSets();
        QVERIFY(failed.wait(2000));
        QVERIFY(clock.elapsed() < 2000);
        QCOMPARE(failed.at(0).at(0).toString(), QString("list"));
        QCOMPARE(failed.at(0).at(1).toString(), QString("streamdock did not answer"));
        QTest::qWait(300);
        QCOMPARE(failed.count(), 1);
        QCOMPARE(finished.count(), 0);
    }

    void driverOmitsRootWhenEmptyAndMapsRemoveToDelete()
    {
        QTemporaryDir dir;
        qputenv("FAKE_ARGS", dir.filePath("args").toUtf8());
        Driver driver(fake());
        QSignalSpy finished(&driver, &Driver::finished);
        driver.remove("daily");
        QVERIFY(finished.wait(5000));
        QCOMPARE(finished.at(0).at(0).toString(), QString("remove"));
        QCOMPARE(readLines(dir.filePath("args")), (QStringList{"sets", "delete", "daily", "--json"}));

        driver.create("New", "daily");
        QVERIFY(finished.wait(5000));
        QCOMPARE(readLines(dir.filePath("args")),
                 (QStringList{"sets", "create", "New", "--from", "daily", "--json"}));
        qunsetenv("FAKE_ARGS");
    }

    void driverCallsMayOverlap()
    {
        Driver driver(fake());
        QSignalSpy finished(&driver, &Driver::finished);
        driver.listSets();
        driver.pad();
        driver.showSet("daily");
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 3, 5000);
    }

    void modelLoadsItemsAndControls()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        QCOMPARE(model.name(), QString("Deck"));
        QCOMPARE(model.item(14).value("icon").toString(), QString("lock"));
        QCOMPARE(model.item(14).value("kind").toString(), QString("face"));
        QCOMPARE(model.item(14).value("action").toString(), QString("command"));
        QCOMPARE(model.item(0).value("action").toString(), QString("other"));
        QCOMPARE(model.item(5).value("kind").toString(), QString("empty"));
        QCOMPARE(model.item(102).value("command").toString(), QString("omarchy-audio-output-volume mute-toggle"));
        QVERIFY(!model.dirty());
        QVERIFY(!model.canUndo());
    }

    void modelEditMarksDirtyAndUndoes()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setFace(3, "star", "Star", "#ff0000");
        QVERIFY(model.dirty());
        QVERIFY(model.isEdited(3));
        QVERIFY(model.item(3).value("edited").toBool());
        QVERIFY(!model.isEdited(14));
        QVERIFY(model.canUndo());
        model.undo();
        QVERIFY(!model.dirty());
        QVERIFY(!model.isEdited(3));
        QVERIFY(model.canRedo());
        model.redo();
        QVERIFY(model.dirty());
        QCOMPARE(model.item(3).value("label").toString(), QString("Star"));
        QVERIFY(!model.canRedo());
    }

    void modelRevertIsOneUndoStep()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setFace(3, "star", "Star", "");
        model.setFace(4, "bell", "Bell", "");
        QCOMPARE(model.unsavedCount(), 2);
        model.revert();
        QVERIFY(!model.dirty());
        QCOMPARE(model.unsavedCount(), 0);
        QCOMPARE(model.item(3).value("kind").toString(), QString("empty"));
        // The edits come back with one undo, and redo reverts again.
        QVERIFY(model.canUndo());
        model.undo();
        QVERIFY(model.dirty());
        QCOMPARE(model.unsavedCount(), 2);
        QCOMPARE(model.item(3).value("label").toString(), QString("Star"));
        QCOMPARE(model.item(4).value("label").toString(), QString("Bell"));
        // The step before the revert is still there.
        model.undo();
        QCOMPARE(model.unsavedCount(), 1);
        model.redo();
        model.redo();
        QVERIFY(!model.dirty());
        QCOMPARE(model.unsavedCount(), 0);
        QVERIFY(!model.canRedo());
        // A clean set has nothing to revert: no extra undo step.
        QSignalSpy changed(&model, &DeckModel::changed);
        changed.clear();
        model.revert();
        QCOMPARE(changed.count(), 0);
        model.undo();
        QCOMPARE(model.unsavedCount(), 2);
    }

    static QVariantMap terminalEntry()
    {
        return {{"title", "Terminal"}, {"icon", "terminal"}, {"color", "green"},
                {"kind", "command"}, {"value", "omarchy-launch-terminal"}};
    }

    void deckApplyActionToIconKeySetsFaceAndAction()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setFace(4, "star", "Star", "");
        model.applyAction(4, terminalEntry());
        const QVariantMap item = model.item(4);
        QCOMPARE(item.value("icon").toString(), QString("terminal"));
        QCOMPARE(item.value("label").toString(), QString("Terminal"));
        QCOMPARE(item.value("color").toString(), QString("green"));
        QCOMPARE(item.value("action").toString(), QString("command"));
        QCOMPARE(item.value("command").toString(), QString("omarchy-launch-terminal"));
    }

    void deckApplyActionKeepsPicture()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setImage(4, "images/a.png");
        model.applyAction(4, terminalEntry());
        QCOMPARE(model.item(4).value("image").toString(), QString("images/a.png"));
        QCOMPARE(model.item(4).value("command").toString(), QString("omarchy-launch-terminal"));
        QCOMPARE(model.item(4).value("icon").toString(), QString());
    }

    void deckApplyActionIsOneUndoStep()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.applyAction(4, terminalEntry());
        model.undo();
        QCOMPARE(model.item(4).value("kind").toString(), QString("empty"));
        QCOMPARE(model.item(4).value("command").toString(), QString());
        QVERIFY(!model.canUndo());
        model.redo();
        QCOMPARE(model.item(4).value("icon").toString(), QString("terminal"));
        QCOMPARE(model.item(4).value("command").toString(), QString("omarchy-launch-terminal"));
    }

    void deckApplyActionToRoundButtonLabelsItsStrip()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.applyAction(16, terminalEntry());
        QCOMPARE(model.item(101).value("command").toString(), QString("omarchy-launch-terminal"));
        QCOMPARE(model.item(16).value("icon").toString(), QString("terminal"));
        QCOMPARE(model.item(16).value("label").toString(), QString("Terminal"));
        model.undo();
        QVERIFY(!model.canUndo());
        QCOMPARE(model.item(101).value("command").toString(), QString());
        QCOMPARE(model.item(16).value("kind").toString(), QString("empty"));
    }

    void deckApplyActionToKnobSetsPressOnly()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.applyAction(17, terminalEntry());
        QCOMPARE(model.item(102).value("command").toString(), QString("omarchy-launch-terminal"));
        QCOMPARE(model.item(103).value("action").toString(), QString("none"));
        QCOMPARE(model.item(104).value("action").toString(), QString("none"));
        QCOMPARE(model.item(17).value("icon").toString(), QString("terminal"));
    }

    void deckClearKnobClearsAllThreeAndStrip()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setAction(102, "command", "a");
        model.setAction(103, "command", "b");
        model.setAction(104, "command", "c");
        model.setFace(17, "star", "Knob", "");
        model.clearItem(103);
        for (int index : {102, 103, 104}) {
            QCOMPARE(model.item(index).value("action").toString(), QString("none"));
            QCOMPARE(model.item(index).value("label").toString(), QString());
        }
        QCOMPARE(model.item(17).value("kind").toString(), QString("empty"));
        model.undo();
        QCOMPARE(model.item(102).value("command").toString(), QString("a"));
        QCOMPARE(model.item(103).value("command").toString(), QString("b"));
        QCOMPARE(model.item(104).value("command").toString(), QString("c"));
        QCOMPARE(model.item(17).value("icon").toString(), QString("star"));
    }

    void deckSelectingStripSelectsControl()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        model.setSelected(15);
        QCOMPARE(model.selected(), 100);
        model.setSelected(17);
        QCOMPARE(model.selected(), 102);
        model.setSelected(104);
        QCOMPARE(model.selected(), 102);
        model.setSelected(3);
        QCOMPARE(model.selected(), 3);
        QCOMPARE(model.pairOf(16), 101);
    }

    void deckSelectsPad()
    {
        // The pad itself is a selection of its own; it is nothing to clear.
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        QCOMPARE(model.padIndex(), PadLayout::PadIndex);
        model.setSelected(PadLayout::PadIndex);
        QCOMPARE(model.selected(), PadLayout::PadIndex);
        model.clearItem(PadLayout::PadIndex);
        QVERIFY(!model.dirty());
        QVERIFY(!model.canUndo());
        model.setSelected(PadLayout::PadIndex + 1);
        QCOMPARE(model.selected(), -1);
    }

    void deckUnsavedCountCountsItems()
    {
        QTemporaryDir dir;
        qputenv("FAKE_OUT", dir.filePath("out.json").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        QCOMPARE(model.unsavedCount(), 0);
        model.setFace(1, "star", "Star", "");
        model.setAction(100, "command", "x");
        QCOMPARE(model.unsavedCount(), 2);
        model.save();
        QTRY_COMPARE_WITH_TIMEOUT(model.unsavedCount(), 0, 5000);
        qunsetenv("FAKE_OUT");
    }

    void modelSaveWritesSetJson()
    {
        QTemporaryDir dir;
        qputenv("FAKE_OUT", dir.filePath("out.json").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setFace(3, "star", "Star", "");
        model.save();
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        QVERIFY(!model.isEdited(3));
        QFile out(dir.filePath("out.json"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        const QJsonObject set = QJsonDocument::fromJson(out.readAll()).object();
        const QJsonArray pages = set.value("pages").toArray();
        QCOMPARE(pages.size(), 2);
        bool found = false;
        for (const QJsonValue &key : pages[0].toObject().value("keys").toArray())
            if (key.toObject().value("position").toInt() == 3) {
                found = true;
                QCOMPARE(key.toObject().value("icon").toString(), QString("star"));
                QVERIFY(!key.toObject().contains("color"));
            }
        QVERIFY(found);
        qunsetenv("FAKE_OUT");
    }

    void modelSaveToWritesEditsUnderTheNewName()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setFace(3, "star", "Star", "");
        QSignalSpy saved(&model, &DeckModel::saved);
        model.saveTo("copy", "Copy");
        QTRY_COMPARE_WITH_TIMEOUT(saved.count(), 1, 5000);
        QCOMPARE(model.folder(), QString("copy"));
        QCOMPARE(model.name(), QString("Copy"));
        QVERIFY(!model.dirty());
        QVERIFY(callsLogged(dir.filePath("log")).contains("sets write copy --json"));
        QFile out(dir.filePath("out.json"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        const QJsonObject set = QJsonDocument::fromJson(out.readAll()).object();
        QCOMPARE(set.value("settings").toObject().value("name").toString(), QString("Copy"));
        // An undo after the copy keeps the copy's name.
        model.undo();
        QCOMPARE(model.name(), QString("Copy"));
    }

    void modelSaveToRefusedWhileSaving()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setFace(3, "star", "Star", "");
        model.save();
        QVERIFY(!model.saveTo("copy", "Copy"));
        QCOMPARE(model.folder(), QString("deck"));
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        QCOMPARE(model.controlBase(), PadLayout::ControlBase);
    }

    void importAcceptsOnlyLocalPictureFiles()
    {
        ImageImport images;
        QCOMPARE(images.localPicturePath(QUrl::fromLocalFile("/tmp/a b#c.png")), QString("/tmp/a b#c.png"));
        QCOMPARE(images.localPicturePath(QUrl::fromLocalFile("/tmp/photo.JPG")), QString("/tmp/photo.JPG"));
        QCOMPARE(images.localPicturePath(QUrl::fromLocalFile("/tmp/notes.txt")), QString());
        QCOMPARE(images.localPicturePath(QUrl::fromLocalFile("/tmp/noext")), QString());
        QCOMPARE(images.localPicturePath(QUrl("https://example.com/a.png")), QString());
    }

    void modelReportsFailuresWithTheirOp()
    {
        FakeEnv env;
        env.set("FAKE_WRITE_FAIL", "1");
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setFace(3, "star", "Star", "");
        QSignalSpy failed(&model, &DeckModel::failed), saved(&model, &DeckModel::saved);
        model.save();
        QTRY_COMPARE_WITH_TIMEOUT(failed.count(), 1, 5000);
        QCOMPARE(failed.first().at(0).toString(), QString("write"));
        QCOMPARE(failed.first().at(1).toString(), QString("bad set: pages"));
        QCOMPARE(saved.count(), 0);
        QVERIFY(model.dirty());
    }

    void modelFolderPathAndLayout()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        QCOMPARE(model.setPath(), QString());
        model.setSetsRoot("/tmp/root");
        loadDeck(model);
        QCOMPARE(model.setPath(), QString("/tmp/root/sets/deck"));
        QCOMPARE(model.gridColumns(), 3);
        QCOMPARE(model.gridCount(), 15);
        QCOMPARE(model.stripCount(), 3);
        QCOMPARE(model.controlCount(), 5);
        // Labels follow the hand; the crossed ids stay in PadLayout.
        QCOMPARE(model.controlLabel(103), QString("Turn right"));
        QCOMPARE(model.controlLabel(104), QString("Turn left"));
        QCOMPARE(model.controlLabel(5), QString());
    }

    void modelSaveRoundTripsUnknownFieldsAndOtherPages()
    {
        QTemporaryDir dir;
        qputenv("FAKE_OUT", dir.filePath("out.json").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setFace(0, "home", "Start", "muted");
        model.save();
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        QFile out(dir.filePath("out.json"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        const QJsonObject set = QJsonDocument::fromJson(out.readAll()).object();
        QCOMPARE(set.value("settings").toObject().value("style").toString(), QString("slate"));
        const QJsonObject second = set.value("pages").toArray()[1].toObject();
        QCOMPARE(second.value("name").toString(), QString("second"));
        QVERIFY(second.value("extra").toBool());
        QCOMPARE(second.value("keys").toArray().size(), 1);
        const QJsonObject home = set.value("pages").toArray()[0].toObject().value("keys").toArray()[0].toObject();
        QCOMPARE(home.value("label").toString(), QString("Start"));
        QCOMPARE(home.value("app").toString(), QString("firefox"));
        QCOMPARE(home.value("level").toInt(), 3);
        QCOMPARE(home.value("action").toString(), QString("mystery:1"));
        qunsetenv("FAKE_OUT");
    }

    void modelSaveFailureKeepsEdits()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setFace(3, "star", "Star", "");
        qputenv("FAKE_WRITE_FAIL", "1");
        QSignalSpy failed(&driver, &Driver::failed);
        model.save();
        QVERIFY(failed.wait(5000));
        qunsetenv("FAKE_WRITE_FAIL");
        QVERIFY(model.dirty());
        QVERIFY(model.isEdited(3));
        QVERIFY(!driver.lastError().isEmpty());
    }

    void modelStripHasNoAction()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setAction(16, "command", "x");
        QCOMPARE(model.item(16).value("action").toString(), QString("none"));
        QVERIFY(!model.dirty());
    }

    void modelSetActionWritesSetPrefix()
    {
        QTemporaryDir dir;
        qputenv("FAKE_OUT", dir.filePath("out.json").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setAction(5, "set", "streaming");
        QCOMPARE(model.item(5).value("action").toString(), QString("set"));
        QCOMPARE(model.item(5).value("target").toString(), QString("streaming"));
        model.save();
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        QFile out(dir.filePath("out.json"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        const QJsonArray keys =
            QJsonDocument::fromJson(out.readAll()).object().value("pages").toArray()[0].toObject().value("keys").toArray();
        bool found = false;
        for (const QJsonValue &key : keys)
            if (key.toObject().value("position").toInt() == 5) {
                found = true;
                QCOMPARE(key.toObject().value("action").toString(), QString("set:streaming"));
                QVERIFY(!key.toObject().contains("command"));
            }
        QVERIFY(found);
        qunsetenv("FAKE_OUT");
    }

    void modelKnobLabelsCrossed()
    {
        QTemporaryDir dir;
        qputenv("FAKE_OUT", dir.filePath("out.json").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        QCOMPARE(QString(PadLayout::Controls[3].label), QString("Turn right"));
        model.setAction(103, "command", "right-cmd");
        QCOMPARE(model.item(103).value("command").toString(), QString("right-cmd"));
        QVERIFY(model.dirty());
        // Controls have no screen: face edits are ignored.
        model.setFace(103, "x", "y", "z");
        QCOMPARE(model.item(103).value("kind").toString(), QString("empty"));
        // "Turn right" (index 103) is stored under knob_ccw.
        model.save();
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        QFile out(dir.filePath("out.json"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        QStringList names;
        for (const QJsonValue &control : QJsonDocument::fromJson(out.readAll()).object().value("controls").toArray())
            names << control.toObject().value("name").toString();
        QVERIFY(names.contains("knob_ccw"));
        QVERIFY(!names.contains("knob_cw"));
        qunsetenv("FAKE_OUT");
    }

    void modelShowsOtherActionsAndReplacesThem()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        // "mystery:1" is neither a command nor a set switch: shown, kept.
        QCOMPARE(model.item(0).value("action").toString(), QString("other"));
        QCOMPARE(model.item(0).value("other").toString(), QString("mystery:1"));
        QCOMPARE(model.item(14).value("other").toString(), QString());
        model.setFace(0, "home", "Start", "muted");
        QCOMPARE(model.item(0).value("other").toString(), QString("mystery:1"));
        model.revert();
        // Choosing a command, a set or nothing replaces it.
        model.setAction(0, "command", "ls");
        QCOMPARE(model.item(0).value("action").toString(), QString("command"));
        QCOMPARE(model.item(0).value("other").toString(), QString());
        model.undo();
        model.setAction(0, "set", "work");
        QCOMPARE(model.item(0).value("action").toString(), QString("set"));
        QCOMPARE(model.item(0).value("target").toString(), QString("work"));
        model.undo();
        model.setAction(0, "none", QString());
        QCOMPARE(model.item(0).value("action").toString(), QString("none"));
        QVERIFY(model.dirty());
    }

    void modelSaveDuringSaveQueuesAnother()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        QSignalSpy saved(&model, &DeckModel::saved);
        model.setFace(3, "star", "Star", "");
        model.save();
        model.setFace(4, "moon", "Moon", "");
        model.save();  // the first is still running: this one waits its turn
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(callsLogged(dir.filePath("log")).filter("sets write deck").size(), 2, 5000);
        QFile out(dir.filePath("out.json"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        QStringList labels;
        for (const QJsonValue &key : QJsonDocument::fromJson(out.readAll()).object().value("pages").toArray()[0]
                                         .toObject().value("keys").toArray())
            labels << key.toObject().value("label").toString();
        QVERIFY2(labels.contains("Moon") && labels.contains("Star"), qPrintable(labels.join(",")));
        QTRY_VERIFY_WITH_TIMEOUT(saved.count() >= 1, 5000);
    }

    void modelRendersAtMostFourAtOnce()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath("running"));
        QDir().mkpath(dir.filePath("show"));
        QJsonArray keys;
        for (int i = 0; i < 18; ++i)
            keys.append(QJsonObject{{"position", i}, {"label", QString::number(i)}});
        const QJsonObject set{{"settings", QJsonObject{{"name", "Full"}}},
                              {"pages", QJsonArray{QJsonObject{{"name", "main"}, {"keys", keys}}}}};
        write(dir.filePath("show/full.json"), QJsonDocument(set).toJson());
        FakeEnv env;
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        env.set("FAKE_RENDER_COUNT", dir.filePath("running").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        QSignalSpy ready(&model, &DeckModel::previewReady);
        model.load("full");
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 18, 15000);
        int most = 0;
        for (const QString &line : readLines(dir.filePath("running.log")))
            most = qMax(most, line.toInt());
        QVERIFY2(most >= 1 && most <= 4, qPrintable(QString::number(most)));
        for (int i = 0; i < 18; ++i)
            QVERIFY(model.item(i).value("previewUrl").toString().startsWith("file://"));
    }

    void modelSaveAsKeepsTheImagesItUses()
    {
        QTemporaryDir dir;
        picturesSet(dir);
        FakeEnv env;
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        env.set("FAKE_PRUNE", "1");
        env.set("FAKE_FOLDER", "copy");
        const QString root = dir.filePath("root");
        Driver driver(fake(), root), setsDriver(fake(), root);
        DeckModel model(&driver);
        model.setSetsRoot(root);
        model.load("pics");
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "pics", 5000);
        // B was imported into pics but is not saved yet.
        model.setImage(1, "images/bbbb.png");
        // Save as: create --from copies the saved set, which does not use B.
        QSignalSpy created(&setsDriver, &Driver::finished);
        setsDriver.create("Copy", "pics");
        QVERIFY(created.wait(5000));
        QVERIFY(QFile::exists(dir.filePath("root/sets/copy/images/aaaa.png")));
        QVERIFY(!QFile::exists(dir.filePath("root/sets/copy/images/bbbb.png")));
        QSignalSpy saved(&model, &DeckModel::saved);
        QVERIFY(model.saveTo("copy", "Copy"));
        QVERIFY(saved.wait(5000));
        QFile b(dir.filePath("root/sets/copy/images/bbbb.png"));
        QVERIFY(b.open(QIODevice::ReadOnly));
        QCOMPARE(b.readAll(), QByteArray("picture B"));
        QVERIFY(QFile::exists(dir.filePath("root/sets/copy/images/aaaa.png")));
    }

    void modelUndoPastSaveBringsImagesBack()
    {
        QTemporaryDir dir;
        picturesSet(dir);
        FakeEnv env;
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        env.set("FAKE_PRUNE", "1");
        const QString root = dir.filePath("root");
        Driver driver(fake(), root);
        DeckModel model(&driver);
        model.setSetsRoot(root);
        model.load("pics");
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "pics", 5000);
        QSignalSpy saved(&model, &DeckModel::saved);
        model.setImage(0, "images/bbbb.png");
        model.save();
        QVERIFY(saved.wait(5000));
        // The service pruned A: nothing uses it any more.
        QVERIFY(!QFile::exists(dir.filePath("root/sets/pics/images/aaaa.png")));
        model.undo();
        model.save();
        QVERIFY(saved.wait(5000));
        QFile a(dir.filePath("root/sets/pics/images/aaaa.png"));
        QVERIFY(a.open(QIODevice::ReadOnly));
        QCOMPARE(a.readAll(), QByteArray("picture A"));
        // Only images/ is ever written.
        QCOMPARE(QDir(dir.filePath("root/sets/pics")).entryList(QDir::Files), QStringList());
    }

    void modelPreviewsRenderAfterEdit()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        QSignalSpy ready(&model, &DeckModel::previewReady);
        loadDeck(model);
        QTRY_VERIFY_WITH_TIMEOUT(ready.count() >= 2, 5000);
        QVERIFY(model.item(14).value("previewUrl").toString().startsWith("file://"));
        QVERIFY(model.item(5).value("previewUrl").toString().isEmpty());
        ready.clear();
        model.setFace(5, "star", "S", "");
        model.setFace(5, "star", "S2", "");  // debounced into one render
        QTRY_VERIFY_WITH_TIMEOUT(ready.count() >= 1, 5000);
        QCOMPARE(ready.at(0).at(0).toInt(), 5);
        QVERIFY(model.item(5).value("previewUrl").toString().startsWith("file://"));
        model.clearItem(5);
        QVERIFY(model.item(5).value("previewUrl").toString().isEmpty());
    }

    // --- PadSettings ---

    void padSettingsLoads()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        writePadState(dir.filePath("pad.json"), 42, "vivid", false);
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        QVERIFY(!pad.loaded());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QCOMPARE(pad.brightness(), 42);
        QCOMPARE(pad.style(), QString("vivid"));
        QCOMPARE(pad.clearOnExit(), false);
        QCOMPARE(pad.styles(), (QStringList{"slate", "neon", "vivid"}));
        QVERIFY(pad.error().isEmpty());
    }

    void padSettingsThrottlesBrightness()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QFile::remove(dir.filePath("log"));
        QElapsedTimer dragging;
        dragging.start();
        for (int value = 1; value <= 20; ++value) {
            pad.setBrightness(value);
            QCOMPARE(pad.brightness(), value);
            QTest::qWait(5);
        }
        // At most one call per ThrottleMs while dragging, plus the trailing one;
        // measured, so a slow machine's longer drag is allowed its extra calls.
        const qint64 dragMs = dragging.elapsed();
        const int allowed = int((dragMs + PadSettings::ThrottleMs - 1) / PadSettings::ThrottleMs) + 1;
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("brightness").toInt(), 20, 5000);
        QTest::qWait(400);
        const QStringList calls = callsLogged(dir.filePath("log")).filter("sets pad");
        QVERIFY2(calls.size() >= 1 && calls.size() <= allowed,
                 qPrintable(QString("%1 calls in %2 ms, allowed %3:\n%4")
                                .arg(calls.size()).arg(dragMs).arg(allowed).arg(calls.join("\n"))));
        QVERIFY2(calls.last().contains("--brightness 20"), qPrintable(calls.last()));
        QCOMPARE(pad.brightness(), 20);
        QCOMPARE(padState(dir.filePath("pad.json")).value("brightness").toInt(), 20);
    }

    void padSettingsChangesClearOnExit()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QVERIFY(pad.clearOnExit());
        pad.setClearOnExit(false);
        QVERIFY(!pad.clearOnExit());
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("clear_on_exit").toBool(), false, 5000);
        QVERIFY(callsLogged(dir.filePath("log")).last().contains("--no-clear-on-exit"));
        pad.setClearOnExit(true);
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("clear_on_exit").toBool(), true, 5000);
        QVERIFY(callsLogged(dir.filePath("log")).last().contains(" --clear-on-exit"));
    }

    void padSettingsFollowsFile()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        writeAtomic(dir.filePath("pad.yaml"), "brightness: 80\n");
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QCOMPARE(pad.brightness(), 80);

        // The Appearance panel replaces the file; the CLI now reads 30.
        writePadState(dir.filePath("pad.json"), 30, "slate", true);
        writeAtomic(dir.filePath("pad.yaml"), "brightness: 30\n");
        QTRY_COMPARE_WITH_TIMEOUT(pad.brightness(), 30, 1000);
        // Again, so the watch survived the first replace.
        writePadState(dir.filePath("pad.json"), 55, "neon", true);
        writeAtomic(dir.filePath("pad.yaml"), "brightness: 55\nstyle: neon\n");
        QTRY_COMPARE_WITH_TIMEOUT(pad.brightness(), 55, 1000);
        QCOMPARE(pad.style(), QString("neon"));
        QTest::qWait(300);
        for (const QString &call : callsLogged(dir.filePath("log")))
            QVERIFY2(!call.contains("--brightness") && !call.contains("--style") && !call.contains("clear-on-exit"),
                     qPrintable(call));
    }

    void padSettingsStyleRerendersPreviews()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver deckDriver(fake(), dir.path()), padDriver(fake(), dir.path());
        DeckModel model(&deckDriver);
        model.setSetsRoot(dir.path());
        PadSettings pad(&padDriver, dir.path());
        connect(&pad, &PadSettings::styleApplied, &model, &DeckModel::rerenderPreviews);
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QSignalSpy ready(&model, &DeckModel::previewReady);
        model.load("daily");  // no keys
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "daily", 5000);
        model.setFace(5, "star", "S", "");
        QVERIFY(ready.wait(5000));
        QTest::qWait(100);
        QFile::remove(dir.filePath("log"));
        ready.clear();

        pad.setStyle("neon");
        QCOMPARE(pad.style(), QString("neon"));
        QVERIFY(ready.wait(5000));
        QCOMPARE(ready.at(0).at(0).toInt(), 5);
        QTest::qWait(400);
        const QStringList calls = callsLogged(dir.filePath("log"));
        QCOMPARE(calls.filter("render-key").size(), 1);
        // Rendered after the style reached pad.yaml, so the preview shows it.
        const int write = calls.indexOf(QRegularExpression("^sets pad --style neon.*"));
        QVERIFY2(write >= 0 && write < calls.indexOf(QRegularExpression("^render-key.*")), qPrintable(calls.join("\n")));
    }

    void padSettingsOwnWriteCausesNoRead()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_PAD_YAML", "1");
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        writeAtomic(dir.filePath("pad.yaml"), "brightness: 80\n");
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QFile::remove(dir.filePath("log"));
        pad.setBrightness(33);
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("brightness").toInt(), 33, 5000);
        QTest::qWait(1000);
        QCOMPARE(callsLogged(dir.filePath("log")).filter("sets pad").size(), 1);
        QCOMPARE(pad.brightness(), 33);
    }

    void testPadSaveKeepsAgentMachines()
    {
        // pad.yaml holds keys Berth knows nothing of (the service's
        // agent_machines list among them). Changing a pad setting goes out as
        // that one flag to `streamdock sets pad`; Berth never rewrites
        // pad.yaml itself, so every other key stays exactly as written.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        const QByteArray yaml = "brightness: 80\nstyle: slate\nagent_machines: [local, box-a=a]\n"
                                "some_future_key:\n  nested: 1\n";
        writeAtomic(dir.filePath("pad.yaml"), yaml);
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QFile::remove(dir.filePath("log"));
        pad.setBrightness(33);
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("brightness").toInt(), 33, 5000);
        QTest::qWait(500);
        const QStringList calls = callsLogged(dir.filePath("log"));
        QCOMPARE(calls.size(), 1);
        QVERIFY2(calls.at(0).startsWith("sets pad") && calls.at(0).contains("--brightness 33"), qPrintable(calls.at(0)));
        for (const char *flag : {"--style", "--clear-on-exit", "--no-clear-on-exit", "--away-off", "--night-dim"})
            QVERIFY2(!calls.at(0).contains(flag), qPrintable(calls.at(0)));
        QFile file(dir.filePath("pad.yaml"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), yaml);
    }

    void padSettingsReportsTooOld()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_OLD", "1");
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(pad.error(), Driver::tooOldMessage(), 5000);
        QVERIFY(!pad.loaded());
    }

    void padSettingsKeepsRefusalError()
    {
        // A refused change snaps the controls back with a read; the reason
        // stays shown through that read, until a change lands or the user
        // asks to read again.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QCOMPARE(pad.brightness(), 80);
        QFile::remove(dir.filePath("log"));
        env.set("FAKE_PAD_WRITE_FAIL", "1");
        pad.setBrightness(30);
        QTRY_COMPARE_WITH_TIMEOUT(callsLogged(dir.filePath("log")).filter(QRegularExpression("^sets pad --root")).size(), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(pad.brightness(), 80, 5000);
        QTest::qWait(200);
        QCOMPARE(pad.error(), QString("pad.yaml is read-only"));
        // Asked again by the user: the read clears it.
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.error().isEmpty(), 5000);
        // Refused again, then a change that lands clears it.
        pad.setStyle("neon");
        QTRY_COMPARE_WITH_TIMEOUT(pad.error(), QString("pad.yaml is read-only"), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(pad.style(), QString("slate"), 5000);
        qunsetenv("FAKE_PAD_WRITE_FAIL");
        pad.setBrightness(31);
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("brightness").toInt(), 31, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(pad.error().isEmpty(), 5000);
    }

    void padSettingsRejectsUnknownStyle()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QFile::remove(dir.filePath("log"));
        QSignalSpy styleChanged(&pad, &PadSettings::styleChanged);
        pad.setStyle("pink");
        QTest::qWait(300);
        QCOMPARE(pad.style(), QString("slate"));
        QCOMPARE(styleChanged.count(), 0);
        QVERIFY(callsLogged(dir.filePath("log")).isEmpty());
    }

    void padSettingsNewFields()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        writeAtomic(dir.filePath("pad.json"),
                    R"({"brightness": 60, "style": "slate", "keepalive_seconds": 2.0, "clear_on_exit": true, )"
                    R"("away_off": true, "night_dim": false, "night_brightness": 40})");
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QCOMPARE(pad.awayOff(), true);
        QCOMPARE(pad.nightDim(), false);
        QCOMPARE(pad.nightBrightness(), 40);

        QSignalSpy awayChanged(&pad, &PadSettings::awayOffChanged);
        pad.setAwayOff(false);
        QCOMPARE(pad.awayOff(), false);
        QCOMPARE(awayChanged.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("away_off").toBool(), false, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(callsLogged(dir.filePath("log")).last().contains("--no-away-off"), 5000);
        pad.setNightDim(true);
        QCOMPARE(pad.nightDim(), true);
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("night_dim").toBool(), true, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(callsLogged(dir.filePath("log")).last().contains(" --night-dim"), 5000);
        pad.setNightBrightness(130);  // clamped
        QCOMPARE(pad.nightBrightness(), 100);
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("night_brightness").toInt(), 100, 5000);
        pad.setNightBrightness(10);
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("night_brightness").toInt(), 10, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(callsLogged(dir.filePath("log")).last().contains("--night-brightness 10"), 5000);
        QTest::qWait(200);
        QCOMPARE(pad.awayOff(), false);
        QCOMPARE(pad.nightDim(), true);
        QCOMPARE(pad.nightBrightness(), 10);
        QCOMPARE(pad.brightness(), 60);
        QVERIFY(pad.error().isEmpty());
    }

    void padSettingsNewFieldsDefault()
    {
        // A pad.yaml without the new keys reads as their defaults.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        writePadState(dir.filePath("pad.json"), 50, "neon", true);
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QCOMPARE(pad.awayOff(), false);
        QCOMPARE(pad.nightDim(), false);
        QCOMPARE(pad.nightBrightness(), 25);
    }

    void padSettingsThrottlesNightBrightness()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QFile::remove(dir.filePath("log"));
        QElapsedTimer dragging;
        dragging.start();
        for (int value = 1; value <= 20; ++value) {
            pad.setNightBrightness(value);
            QCOMPARE(pad.nightBrightness(), value);
            QTest::qWait(5);
        }
        const qint64 dragMs = dragging.elapsed();
        const int allowed = int((dragMs + PadSettings::ThrottleMs - 1) / PadSettings::ThrottleMs) + 1;
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("night_brightness").toInt(), 20, 5000);
        QTest::qWait(400);
        const QStringList calls = callsLogged(dir.filePath("log")).filter("sets pad");
        QVERIFY2(calls.size() >= 1 && calls.size() <= allowed,
                 qPrintable(QString("%1 calls in %2 ms, allowed %3:\n%4")
                                .arg(calls.size()).arg(dragMs).arg(allowed).arg(calls.join("\n"))));
        QVERIFY2(calls.last().contains("--night-brightness 20"), qPrintable(calls.last()));
        QCOMPARE(pad.nightBrightness(), 20);
    }

    void padSettingsNewFieldsTooOld()
    {
        // A service that knows brightness but not the night settings refuses
        // the new flag as an unknown option: the window says to update.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_NO_RULES", "1");
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        pad.setNightDim(true);
        QTRY_COMPARE_WITH_TIMEOUT(pad.error(), Driver::tooOldMessage(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(pad.nightDim(), false, 5000);
    }

    // --- AppRules ---

    static QVariant ruleData(const AppRules &rules, int row, const char *role)
    {
        const QHash<int, QByteArray> names = rules.roleNames();
        return rules.data(rules.index(row), names.key(role));
    }

    void appRulesAddReplaceRemove()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false},{"folder":"travel","name":"Travel","live":false}])");
        env.set("FAKE_RULES_FILE", dir.filePath("rules").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver setsDriver(fake(), dir.path()), rulesDriver(fake(), dir.path());
        SetList sets(&setsDriver);
        AppRules rules(&rulesDriver, &sets, dir.path());
        sets.refresh();
        rules.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(sets.count(), 3, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(callsLogged(dir.filePath("log")).filter("sets rules").size() >= 1, 5000);
        QTest::qWait(200);
        QCOMPARE(rules.rowCount(), 0);

        rules.add("Code", "work");
        QTRY_COMPARE_WITH_TIMEOUT(rules.rowCount(), 1, 5000);
        QCOMPARE(ruleData(rules, 0, "app").toString(), QString("code"));
        QCOMPARE(ruleData(rules, 0, "set").toString(), QString("work"));
        QCOMPARE(ruleData(rules, 0, "setMissing").toBool(), false);
        QVERIFY(callsLogged(dir.filePath("log")).filter(QRegularExpression("^sets rules --add Code --to work --root .* --json$")).size() == 1);

        // Same app again: its rule is replaced, not added.
        rules.add("code", "travel");
        QTRY_COMPARE_WITH_TIMEOUT(ruleData(rules, 0, "set").toString(), QString("travel"), 5000);
        QCOMPARE(rules.rowCount(), 1);
        rules.add("firefox", "daily");
        QTRY_COMPARE_WITH_TIMEOUT(rules.rowCount(), 2, 5000);
        rules.remove("code");
        QTRY_COMPARE_WITH_TIMEOUT(rules.rowCount(), 1, 5000);
        QCOMPARE(ruleData(rules, 0, "app").toString(), QString("firefox"));
        QVERIFY(rules.error().isEmpty());

        // A folder the service does not know is refused; the rules stay.
        rules.add("mpv", "nope");
        QTRY_COMPARE_WITH_TIMEOUT(rules.error(), QString("no such set: nope"), 5000);
        QCOMPARE(rules.rowCount(), 1);
        // The next change that lands clears the message.
        rules.add("mpv", "work");
        QTRY_COMPARE_WITH_TIMEOUT(rules.rowCount(), 2, 5000);
        QVERIFY(rules.error().isEmpty());
    }

    void appRulesMarksMissingSet()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false}])");
        env.set("FAKE_RULES_FILE", dir.filePath("rules").toUtf8());
        writeAtomic(dir.filePath("rules"), "code work\nfirefox gone\n");
        Driver setsDriver(fake(), dir.path()), rulesDriver(fake(), dir.path());
        SetList sets(&setsDriver);
        AppRules rules(&rulesDriver, &sets, dir.path());
        rules.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(rules.rowCount(), 2, 5000);
        // Not known as missing before the set list has been read.
        QCOMPARE(ruleData(rules, 1, "setMissing").toBool(), false);
        QSignalSpy changed(&rules, &QAbstractItemModel::dataChanged);
        sets.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(ruleData(rules, 1, "setMissing").toBool(), true, 5000);
        QCOMPARE(ruleData(rules, 1, "set").toString(), QString("gone"));
        QCOMPARE(ruleData(rules, 0, "setMissing").toBool(), false);
        QVERIFY(changed.count() >= 1);

        // The set comes back (made again, or renamed to that folder).
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"gone","name":"Gone","live":false}])");
        sets.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(ruleData(rules, 1, "setMissing").toBool(), false, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(ruleData(rules, 0, "setMissing").toBool(), true, 5000);
    }

    void appRulesIgnoresLiveSwitch()
    {
        // The pad switching set (by hand or by app) makes SetList read the
        // list again; the folders are the same, so the rules are not read.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false}])");
        env.set("FAKE_RULES_FILE", dir.filePath("rules").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        writeAtomic(dir.filePath("rules"), "code work\n");
        Driver setsDriver(fake(), dir.path()), rulesDriver(fake(), dir.path());
        SetList sets(&setsDriver);
        AppRules rules(&rulesDriver, &sets, dir.path());
        QSignalSpy reset(&sets, &QAbstractItemModel::modelReset);
        sets.refresh();
        rules.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(reset.count(), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(rules.rowCount(), 1, 5000);
        QTest::qWait(200);
        QFile::remove(dir.filePath("log"));
        sets.setLiveFolder("work");
        QTRY_COMPARE_WITH_TIMEOUT(reset.count(), 2, 5000);
        sets.setLiveFolder("daily");
        QTRY_COMPARE_WITH_TIMEOUT(reset.count(), 3, 5000);
        QTest::qWait(300);
        const QStringList calls = callsLogged(dir.filePath("log"));
        QCOMPARE(calls.filter("sets list").size(), 2);
        QVERIFY2(calls.filter("sets rules").isEmpty(), qPrintable(calls.join("\n")));
        QCOMPARE(ruleData(rules, 0, "setMissing").toBool(), false);

        // A folder going away does read them again.
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true}])");
        sets.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(ruleData(rules, 0, "setMissing").toBool(), true, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(callsLogged(dir.filePath("log")).filter("sets rules").size(), 1, 5000);
    }

    void appRulesKnowsSetsReadBeforeIt()
    {
        // The set list was read before AppRules was made: its folders count.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true}])");
        env.set("FAKE_RULES_FILE", dir.filePath("rules").toUtf8());
        writeAtomic(dir.filePath("rules"), "code daily\nmpv gone\n");
        Driver setsDriver(fake(), dir.path()), rulesDriver(fake(), dir.path());
        SetList sets(&setsDriver);
        sets.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(sets.count(), 1, 5000);
        AppRules rules(&rulesDriver, &sets, dir.path());
        rules.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(rules.rowCount(), 2, 5000);
        QCOMPARE(ruleData(rules, 0, "setMissing").toBool(), false);
        QCOMPARE(ruleData(rules, 1, "setMissing").toBool(), true);
    }

    void appRulesOpenApps()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_APPS", "code,firefox");
        Driver driver(fake(), dir.path());
        SetList sets(&driver);
        Driver rulesDriver(fake(), dir.path());
        AppRules rules(&rulesDriver, &sets, dir.path());
        QSignalSpy spy(&rules, &AppRules::openAppsChanged);
        QVERIFY(rules.openApps().isEmpty());
        rules.refreshApps();
        QTRY_COMPARE_WITH_TIMEOUT(rules.openApps(), (QStringList{"code", "firefox"}), 5000);
        QCOMPARE(spy.count(), 1);
        QVERIFY(rules.error().isEmpty());
        // Berth itself is always open: no rule for it is offered.
        env.set("FAKE_APPS", "berth,code,mpv");
        rules.refreshApps();
        QTRY_COMPARE_WITH_TIMEOUT(rules.openApps(), (QStringList{"code", "mpv"}), 5000);
    }

    void appRulesFollowsFile()
    {
        // pad.yaml changed elsewhere: the rules are read again. A change of
        // our own is not read twice.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false}])");
        env.set("FAKE_RULES_FILE", dir.filePath("rules").toUtf8());
        env.set("FAKE_PAD_YAML", "1");
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        writeAtomic(dir.filePath("pad.yaml"), "brightness: 80\n");
        Driver setsDriver(fake(), dir.path()), rulesDriver(fake(), dir.path());
        SetList sets(&setsDriver);
        AppRules rules(&rulesDriver, &sets, dir.path());
        rules.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(callsLogged(dir.filePath("log")).filter("sets rules").size() == 1, 5000);
        QTest::qWait(200);
        QCOMPARE(rules.rowCount(), 0);

        writeAtomic(dir.filePath("rules"), "code work\n");
        writeAtomic(dir.filePath("pad.yaml"), "app_rules: [{app: code, set: work}]\n");
        QTRY_COMPARE_WITH_TIMEOUT(rules.rowCount(), 1, 2000);

        QFile::remove(dir.filePath("log"));
        rules.add("firefox", "daily");
        QTRY_COMPARE_WITH_TIMEOUT(rules.rowCount(), 2, 5000);
        QTest::qWait(600);
        QCOMPARE(callsLogged(dir.filePath("log")).filter("sets rules").size(), 1);
    }

    void appRulesReportsTooOld()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_APPS", "code");
        env.set("FAKE_NO_RULES", "1");  // has `sets`, lacks `sets rules` and `sets apps`
        Driver setsDriver(fake(), dir.path()), rulesDriver(fake(), dir.path());
        SetList sets(&setsDriver);
        AppRules rules(&rulesDriver, &sets, dir.path());
        rules.refresh();
        QTRY_COMPARE_WITH_TIMEOUT(rules.error(), Driver::tooOldMessage(), 5000);
        QCOMPARE(rules.rowCount(), 0);
        rules.refreshApps();
        rules.add("code", "daily");
        QTest::qWait(500);
        QCOMPARE(rules.error(), Driver::tooOldMessage());
        QVERIFY(rules.openApps().isEmpty());
        QCOMPARE(rules.rowCount(), 0);

        // Older still: no `sets` at all.
        env.set("FAKE_OLD", "1");
        Driver olderDriver(fake(), dir.path());
        AppRules older(&olderDriver, &sets, dir.path());
        older.refreshApps();
        QTRY_COMPARE_WITH_TIMEOUT(older.error(), Driver::tooOldMessage(), 5000);
        QVERIFY(older.openApps().isEmpty());
    }

private:
    // The fake CLI's pad state (FAKE_PAD_FILE), as `sets pad --json` prints it.
    static void writePadState(const QString &path, int brightness, const QString &style, bool clearOnExit)
    {
        writeAtomic(path, QJsonDocument(QJsonObject{{"brightness", brightness},
                                                    {"style", style},
                                                    {"keepalive_seconds", 2.0},
                                                    {"clear_on_exit", clearOnExit}})
                              .toJson(QJsonDocument::Compact));
    }
    static QJsonObject padState(const QString &path)
    {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
    }
    // A set whose key 0 uses images/aaaa.png, in a sets root on disk.
    static void picturesSet(QTemporaryDir &dir)
    {
        QDir().mkpath(dir.filePath("root/sets/pics/images"));
        QDir().mkpath(dir.filePath("show"));
        write(dir.filePath("root/sets/pics/images/aaaa.png"), "picture A");
        write(dir.filePath("root/sets/pics/images/bbbb.png"), "picture B");
        const QJsonObject set{
            {"settings", QJsonObject{{"name", "Pics"}}},
            {"pages", QJsonArray{QJsonObject{
                          {"name", "main"},
                          {"keys", QJsonArray{QJsonObject{{"position", 0}, {"image", "images/aaaa.png"}}}}}}}};
        write(dir.filePath("show/pics.json"), QJsonDocument(set).toJson());
    }

    static void loadDeck(DeckModel &model)
    {
        QSignalSpy changed(&model, &DeckModel::changed);
        model.load("deck");
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "deck", 5000);
    }
    static QStringList callsLogged(const QString &path)
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            return {};
        QStringList out;
        for (const QByteArray &line : f.readAll().split('\n'))
            if (!line.isEmpty())
                out << QString::fromUtf8(line);
        return out;
    }

    static QString fake()
    {
        const QString path = QFINDTESTDATA("fake-streamdock");
        Q_ASSERT(!path.isEmpty());
        return path;
    }

    static QStringList readLines(const QString &path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts)
                                              : QStringList();
    }

    static void write(const QString &path, const QByteArray &contents)
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(contents);
    }

    // A set with folders: main (key 3 opens Tools, key 5 opens Shared, key 6
    // and key 7 are labelled Apps, key 8 is blank but for a command, key 9 is
    // labelled main, strip 15 labelled Shot), then Tools (its own position
    // 0, key 1, key 2 opening Deep, key 4 opening Shared), Deep, Shared and
    // Orphan (reached from nowhere).
    static QJsonObject folderSet()
    {
        auto key = [](int position, const QString &label, const QString &action = {}) {
            QJsonObject k{{"position", position}, {"label", label}, {"icon", "dot"}};
            if (!action.isEmpty())
                k.insert("action", action);
            return k;
        };
        return QJsonObject{
            {"settings", QJsonObject{{"name", "Folders"}}},
            {"controls", QJsonArray{QJsonObject{{"name", "knob_press"}, {"command", "pamixer -t"}}}},
            {"pages",
             QJsonArray{
                 QJsonObject{{"name", "main"},
                             {"keys", QJsonArray{key(0, "Home"), key(3, "Tools", "folder:Tools"),
                                                 key(5, "Shared", "folder:Shared"), key(6, "Apps"), key(7, "Apps"),
                                                 QJsonObject{{"position", 8}, {"command", "true"}}, key(9, "main"),
                                                 key(15, "Shot")}}},
                 QJsonObject{{"name", "Tools"},
                             {"extra", true},
                             {"keys", QJsonArray{key(0, "Ignored"), key(1, "Saw"), key(2, "Deep", "folder:Deep"),
                                                 key(4, "Shared", "folder:Shared")}}},
                 QJsonObject{{"name", "Deep"}, {"keys", QJsonArray{key(1, "Bottom")}}},
                 QJsonObject{{"name", "Shared"}, {"keys", QJsonArray{key(1, "Both")}}},
                 QJsonObject{{"name", "Orphan"}, {"keys", QJsonArray{key(1, "Lost")}}}}}};
    }
    // Loads folderSet() as "folders" on a service with `features`.
    static void loadFolders(QTemporaryDir &dir, FakeEnv &env, Driver *&driver, DeckModel *&model,
                            const QByteArray &features = "folders,pad-actions")
    {
        env.set("FAKE_FEATURES", features);
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        QDir().mkpath(dir.filePath("show"));
        write(dir.filePath("show/folders.json"), QJsonDocument(folderSet()).toJson());
        driver = new Driver(fake());
        model = new DeckModel(driver, driver);
        model->checkService();
        QTRY_VERIFY_WITH_TIMEOUT(!model->features().isEmpty(), 5000);
        model->load("folders");
        QTRY_VERIFY_WITH_TIMEOUT(model->folder() == "folders", 5000);
    }
    static QStringList pageNames(const QJsonObject &set)
    {
        QStringList names;
        for (const QJsonValue &page : set.value("pages").toArray())
            names << page.toObject().value("name").toString();
        return names;
    }
    static QJsonObject savedSet(DeckModel &model, QTemporaryDir &dir)
    {
        QSignalSpy saved(&model, &DeckModel::saved);
        model.save();
        [&] { QTRY_COMPARE_WITH_TIMEOUT(saved.count(), 1, 5000); }();
        QFile out(dir.filePath("out.json"));
        if (!out.open(QIODevice::ReadOnly))
            return {};
        return QJsonDocument::fromJson(out.readAll()).object();
    }

private slots:
    // --- LiveView ---

    void wiringFollowsTheLiveSetWhenClean()
    {
        QTemporaryDir dir;
        auto state = [&](const char *folder) {
            writeAtomic(dir.filePath("state.json"),
                        "{\"connected\":true,\"asleep\":false,\"set\":\"" + QByteArray(folder) + "\"}");
        };
        state("daily");
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false},{"folder":"travel","name":"Travel","live":false}])");
        LiveView live(dir.path(), activeService(), 50);
        Driver deckDriver(fake()), setsDriver(fake());
        DeckModel deck(&deckDriver);
        SetList sets(&setsDriver);
        wireBerth(live, deck, sets);
        QTRY_COMPARE_WITH_TIMEOUT(deck.folder(), QString("daily"), 5000);
        // A set: key on the pad: the open set was live and clean, so follow.
        state("work");
        QTRY_COMPARE_WITH_TIMEOUT(deck.folder(), QString("work"), 5000);
        // With unsaved edits the open set stays.
        deck.setFace(3, "star", "Star", "");
        state("travel");
        QTRY_COMPARE_WITH_TIMEOUT(live.setFolder(), QString("travel"), 5000);
        QTest::qWait(300);
        QCOMPARE(deck.folder(), QString("work"));
        // A set that was not live stays open when the live set changes.
        deck.revert();
        deck.load("daily");
        QTRY_COMPARE_WITH_TIMEOUT(deck.folder(), QString("daily"), 5000);
        state("work");
        QTRY_COMPARE_WITH_TIMEOUT(live.setFolder(), QString("work"), 5000);
        QTest::qWait(300);
        QCOMPARE(deck.folder(), QString("daily"));
    }

    void wiringIgnoresAppDrivenSwitches()
    {
        QTemporaryDir dir;
        auto state = [&](const char *set, const char *picked, const char *byApp) {
            writeAtomic(dir.filePath("state.json"),
                        QString(R"({"connected":true,"asleep":false,"set":"%1","picked":"%2","by_app":%3})")
                            .arg(set, picked, byApp ? QString("\"%1\"").arg(byApp) : QString("null"))
                            .toUtf8());
        };
        state("daily", "daily", nullptr);
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false},{"folder":"travel","name":"Travel","live":false}])");
        LiveView live(dir.path(), activeService(), 50);
        Driver deckDriver(fake()), setsDriver(fake());
        DeckModel deck(&deckDriver);
        SetList sets(&setsDriver);
        wireBerth(live, deck, sets);
        QTRY_COMPARE_WITH_TIMEOUT(deck.folder(), QString("daily"), 5000);
        // An app rule puts Work on the pad: the open set, clean, stays, and
        // the picked set is still the live one.
        state("work", "daily", "code");
        QTRY_COMPARE_WITH_TIMEOUT(live.setFolder(), QString("work"), 5000);
        QTest::qWait(300);
        QCOMPARE(deck.folder(), QString("daily"));
        QCOMPARE(sets.liveFolder(), QString("daily"));
        // The app leaves the front: back to the pick, still nothing reloads.
        int loads = 0;
        QObject::connect(&deckDriver, &Driver::finished, &deck, [&](const QString &op) { loads += op == "show"; });
        state("daily", "daily", nullptr);
        QTRY_COMPARE_WITH_TIMEOUT(live.setFolder(), QString("daily"), 5000);
        QTest::qWait(300);
        QCOMPARE(deck.folder(), QString("daily"));
        QCOMPARE(loads, 0);
        // A set key pressed while the app is in front changes the pick: the
        // open set followed the pick, so it follows it now.
        state("work", "daily", "code");
        QTRY_COMPARE_WITH_TIMEOUT(live.setFolder(), QString("work"), 5000);
        state("work", "travel", "code");
        QTRY_COMPARE_WITH_TIMEOUT(deck.folder(), QString("travel"), 5000);
        QCOMPARE(sets.liveFolder(), QString("travel"));
    }

    void wiringCommitsTypedTextBeforeFollowing()
    {
        QTemporaryDir dir;
        auto state = [&](const char *folder) {
            writeAtomic(dir.filePath("state.json"),
                        "{\"connected\":true,\"asleep\":false,\"set\":\"" + QByteArray(folder) + "\"}");
        };
        state("daily");
        FakeEnv env;
        env.set("FAKE_SETS", R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"Work","live":false}])");
        LiveView live(dir.path(), activeService(), 50);
        Driver deckDriver(fake()), setsDriver(fake());
        DeckModel deck(&deckDriver);
        SetList sets(&setsDriver);
        wireBerth(live, deck, sets);
        QTRY_COMPARE_WITH_TIMEOUT(deck.folder(), QString("daily"), 5000);
        // Text typed in the inspector and not applied yet: asked for, it
        // becomes an edit, and the open set stays.
        int asked = 0;
        QObject::connect(&deck, &DeckModel::commitRequested, &deck, [&] {
            ++asked;
            deck.setFace(3, "star", "Typed", "");
        });
        state("work");
        QTRY_COMPARE_WITH_TIMEOUT(live.setFolder(), QString("work"), 5000);
        QTest::qWait(300);
        QCOMPARE(asked, 1);
        QCOMPARE(deck.folder(), QString("daily"));
        QCOMPARE(deck.item(3).value("label").toString(), QString("Typed"));
    }

    void liveCheckedAfterFirstServiceCheck()
    {
        QTemporaryDir dir;
        LiveView live(dir.path(), {{"/bin/sh", "-c", "sleep 0.3; exit 3"}, {"true"}}, 50);
        QSignalSpy changed(&live, &LiveView::changed);
        // Not known yet is not "not running".
        QVERIFY(!live.checked());
        QTRY_VERIFY_WITH_TIMEOUT(live.checked(), 3000);
        QVERIFY(!live.serviceRunning());
        QVERIFY(changed.count() >= 1);
        // A program that cannot start counts as checked too.
        LiveView missing(dir.path(), {{"/nonexistent/systemctl"}, {"true"}}, 50);
        QTRY_VERIFY_WITH_TIMEOUT(missing.checked(), 3000);
    }

    void liveReadsState()
    {
        QTemporaryDir dir;
        writeAtomic(dir.filePath("state.json"),
                    R"({"connected":true,"asleep":false,"set":"daily","set_name":"Daily","error":null,"warning":"hot","updated":1.5})");
        LiveView live(dir.path(), activeService(), 50);
        QTRY_VERIFY(live.serviceRunning());
        QVERIFY(live.connected());
        QVERIFY(!live.asleep());
        QCOMPARE(live.setFolder(), QString("daily"));
        QCOMPARE(live.setName(), QString("Daily"));
        QCOMPARE(live.error(), QString());
        QCOMPARE(live.warning(), QString("hot"));
        QCOMPARE(live.page(), QString());          // no `page`: unknown
        writeAtomic(dir.filePath("state.json"), R"({"connected":true,"set":"daily","page":"Apps"})");
        QTRY_COMPARE(live.page(), QString("Apps"));
    }

    void liveSlotUrlTracksFiles()
    {
        QTemporaryDir dir;
        LiveView live(dir.path(), activeService(), 50);
        QVERIFY(live.slotUrl(4).isEmpty());
        const int before = live.revision();
        QSignalSpy spy(&live, &LiveView::changed);
        writeAtomic(dir.filePath("slot-05.png"), "png");
        QTRY_VERIFY(live.revision() > before);
        QVERIFY(!live.slotUrl(4).isEmpty());
        QVERIFY(spy.count() > 0);
        QCOMPARE(live.slotUrl(4).path(), dir.filePath("slot-05.png"));
        QVERIFY(live.slotUrl(3).isEmpty());

        const int mid = live.revision();
        QFile::setPermissions(dir.filePath("slot-05.png"), QFile::ReadOwner | QFile::WriteOwner);
        QFile f(dir.filePath("slot-05.png"));
        QVERIFY(f.open(QIODevice::Append));
        f.write("more");
        f.close();
        QTRY_VERIFY(live.revision() > mid);

        QFile::remove(dir.filePath("slot-05.png"));
        QTRY_VERIFY(live.slotUrl(4).isEmpty());
    }

    void liveSlotUrlOutOfRangeIsEmpty()
    {
        QTemporaryDir dir;
        for (int slot = 1; slot <= 19; ++slot)
            writeAtomic(dir.filePath(QString("slot-%1.png").arg(slot, 2, 10, QChar('0'))), "png");
        LiveView live(dir.path(), activeService(), 50);
        QVERIFY(live.slotUrl(-1).isEmpty());
        QVERIFY(live.slotUrl(18).isEmpty());
        QVERIFY(!live.slotUrl(0).isEmpty());
        QVERIFY(!live.slotUrl(17).isEmpty());
        QVERIFY(live.slotUrl(0).path().endsWith("slot-01.png"));
        QVERIFY(live.slotUrl(17).path().endsWith("slot-18.png"));
    }

    void liveMissingDirIsNotRunning()
    {
        QTemporaryDir dir;
        const QString live_dir = dir.filePath("live"), marker = dir.filePath("active");
        QVERIFY(QDir().mkpath(live_dir));
        writeAtomic(marker, "");
        writeAtomic(live_dir + "/state.json", R"({"connected":true,"asleep":true,"set":"daily","set_name":"Daily"})");
        writeAtomic(live_dir + "/slot-01.png", "png");
        LiveView live(live_dir, serviceWhileMarker(marker), 50);
        QTRY_VERIFY(live.serviceRunning());
        QTRY_VERIFY(live.connected());
        QVERIFY(!live.slotUrl(0).isEmpty());

        QVERIFY(QDir(live_dir).removeRecursively());
        QVERIFY(QFile::remove(marker));
        QTRY_VERIFY(!live.serviceRunning());
        QVERIFY(!live.connected());
        QTRY_VERIFY(!live.asleep());
        QCOMPARE(live.setFolder(), QString());
        for (int i = 0; i < PadLayout::GridCount + PadLayout::StripCount; ++i)
            QVERIFY(live.slotUrl(i).isEmpty());
    }

    void liveInactiveServiceForcesDisconnected()
    {
        QTemporaryDir dir;
        const QString marker = dir.filePath("active");
        writeAtomic(marker, "");
        writeAtomic(dir.filePath("state.json"), R"({"connected":true,"set":"daily","set_name":"Daily"})");
        writeAtomic(dir.filePath("slot-01.png"), "png");
        LiveView live(dir.path(), serviceWhileMarker(marker), 50);
        QTRY_VERIFY(live.connected());

        QVERIFY(QFile::remove(marker));
        QTRY_VERIFY(!live.serviceRunning());
        QVERIFY(!live.connected());
        QCOMPARE(live.setName(), QString("Daily"));        // stale facts stay readable
        QVERIFY(!live.slotUrl(0).isEmpty());               // slotUrl follows files
    }

    void liveFailedStartShowsStderr()
    {
        QTemporaryDir dir;
        LiveView live(dir.path(), {inactiveService().isActive, {"/bin/sh", "-c", "echo nope >&2; exit 1"}}, 50);
        QSignalSpy spy(&live, &LiveView::changed);
        live.startService();
        QTRY_COMPARE(live.error(), QString("nope"));
        QVERIFY(spy.count() > 0);
        QVERIFY(!live.serviceRunning());
    }

    void liveMissingStartProgramShowsError()
    {
        QTemporaryDir dir;
        LiveView live(dir.path(), {inactiveService().isActive, {dir.filePath("no-such-systemctl"), "start"}}, 50);
        live.startService();
        QTRY_VERIFY(live.error().contains("no-such-systemctl"));
    }

    void liveStartRunsAndErrorClearsWhenRunning()
    {
        QTemporaryDir dir;
        const QString marker = dir.filePath("started"), active = dir.filePath("active");
        LiveView live(dir.path(), serviceWhileMarker(active, {"/bin/sh", "-c", "echo bad >&2; exit 1"}), 50);
        live.startService();
        QTRY_COMPARE(live.error(), QString("bad"));
        writeAtomic(active, "");  // the service comes up
        QTRY_VERIFY(live.serviceRunning());
        QCOMPARE(live.error(), QString());

        LiveView ok(dir.path(), {inactiveService().isActive, {"/usr/bin/touch", marker}}, 50);
        ok.startService();
        QTRY_VERIFY(QFile::exists(marker));
        QCOMPARE(ok.error(), QString());
    }

    void liveDirAppearingLater()
    {
        QTemporaryDir dir;
        const QString live_dir = dir.filePath("later/live");
        LiveView live(live_dir, activeService(), 50);
        QVERIFY(!live.connected());
        QVERIFY(QDir().mkpath(live_dir));
        writeAtomic(live_dir + "/state.json", R"({"connected":true,"set_name":"Late"})");
        QTRY_COMPARE(live.setName(), QString("Late"));
        QTRY_VERIFY(live.connected());
    }

    void liveBadStateKeepsPreviousValues()
    {
        QTemporaryDir dir;
        writeAtomic(dir.filePath("state.json"), R"({"connected":true,"set_name":"Daily"})");
        LiveView live(dir.path(), activeService(), 50);
        QTRY_COMPARE(live.setName(), QString("Daily"));
        writeAtomic(dir.filePath("state.json"), R"({"connected":tr)");
        QTest::qWait(150);
        QCOMPARE(live.setName(), QString("Daily"));
        QVERIFY(live.connected());
    }

    void liveReplacedFileIsSeen()
    {
        QTemporaryDir dir;
        writeAtomic(dir.filePath("state.json"), R"({"set_name":"One"})");
        // A long poll proves the file watcher itself, re-armed after each replacement.
        LiveView live(dir.path(), activeService(), 60000);
        QCOMPARE(live.setName(), QString("One"));
        writeAtomic(dir.filePath("state.json"), R"({"set_name":"Two"})");
        QTRY_COMPARE_WITH_TIMEOUT(live.setName(), QString("Two"), 3000);
        writeAtomic(dir.filePath("state.json"), R"({"set_name":"Three"})");
        QTRY_COMPARE_WITH_TIMEOUT(live.setName(), QString("Three"), 3000);
    }
    void statusPriority()
    {
        QCOMPARE(statusFor(false, true, false, false, false, false), QString("tooOld"));
        QCOMPARE(statusFor(false, false, false, true, false, true), QString("stopped"));
        QCOMPARE(statusFor(false, false, true, false, false, true), QString("unplugged"));
        QCOMPARE(statusFor(false, false, true, true, true, true), QString("asleep"));
        QCOMPARE(statusFor(false, false, true, true, false, false), QString("notLive"));
        QCOMPARE(statusFor(false, false, true, true, false, true), QString("live"));
        StatusHelper helper;
        QCOMPARE(helper.stateFor(false, false, true, true, false, true), QString("live"));
    }

    void setListFlagsTooOldService()
    {
        FakeEnv env;
        env.set("FAKE_OLD", "1");
        Driver driver(fake());
        SetList sets(&driver);
        QVERIFY(!sets.serviceTooOld());
        sets.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(sets.serviceTooOld(), 5000);
    }

    void liveViewIgnoresInputAtStartup()
    {
        QTemporaryDir dir;
        writeAtomic(dir.filePath("state.json"), R"({"input":{"id":"knob_cw","at":5}})");
        LiveView live(dir.path(), activeService(), 50);
        QSignalSpy spy(&live, &LiveView::input);
        QTest::qWait(300);
        QCOMPARE(spy.count(), 0);
    }

    void liveViewEmitsNewerInput()
    {
        QTemporaryDir dir;
        writeAtomic(dir.filePath("state.json"), R"({"input":{"id":"knob_cw","at":5}})");
        LiveView live(dir.path(), activeService(), 50);
        QSignalSpy spy(&live, &LiveView::input);
        writeAtomic(dir.filePath("state.json"), R"({"input":{"id":"circle_1","at":6.5}})");
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 3000);
        QCOMPARE(spy.at(0).at(0).toString(), QString("circle_1"));
        writeAtomic(dir.filePath("state.json"), R"({"input":{"id":"circle_1","at":6.5},"set_name":"X"})");
        QTRY_COMPARE_WITH_TIMEOUT(live.setName(), QString("X"), 3000);
        QTest::qWait(200);
        QCOMPARE(spy.count(), 1);
    }

    void liveViewWithoutInputFieldIsQuiet()
    {
        QTemporaryDir dir;
        writeAtomic(dir.filePath("state.json"), R"({"set_name":"One"})");
        LiveView live(dir.path(), activeService(), 50);
        QSignalSpy spy(&live, &LiveView::input);
        writeAtomic(dir.filePath("state.json"), R"({"set_name":"Two"})");
        QTRY_COMPARE_WITH_TIMEOUT(live.setName(), QString("Two"), 3000);
        QCOMPARE(spy.count(), 0);
    }

    void liveViewReadsByApp()
    {
        QTemporaryDir dir;
        writeAtomic(dir.filePath("state.json"), R"({"set":"work","set_name":"Work","picked":"default","by_app":"code"})");
        LiveView live(dir.path(), activeService(), 50);
        QTRY_COMPARE_WITH_TIMEOUT(live.byApp(), QString("code"), 3000);
        QCOMPARE(live.setFolder(), QString("work"));
        QCOMPARE(live.pickedFolder(), QString("default"));
        QSignalSpy spy(&live, &LiveView::changed);
        writeAtomic(dir.filePath("state.json"), R"({"set":"default","set_name":"Default","picked":"default","by_app":null})");
        QTRY_COMPARE_WITH_TIMEOUT(live.setFolder(), QString("default"), 3000);
        QCOMPARE(live.byApp(), QString());
        QCOMPARE(live.pickedFolder(), QString("default"));
        QVERIFY(spy.count() >= 1);
        // Only by_app changes: still noticed.
        writeAtomic(dir.filePath("state.json"), R"({"set":"default","set_name":"Default","picked":"default","by_app":"mpv"})");
        QTRY_COMPARE_WITH_TIMEOUT(live.byApp(), QString("mpv"), 3000);
        QFile::remove(dir.filePath("state.json"));
        QTRY_COMPARE_WITH_TIMEOUT(live.byApp(), QString(), 3000);
        QCOMPARE(live.pickedFolder(), QString());
    }

    void liveViewReadsNightAndDesktop()
    {
        QTemporaryDir dir;
        writeAtomic(dir.filePath("state.json"), R"({"set":"a","night":true,"desktop":"ok"})");
        LiveView live(dir.path(), activeService(), 50);
        QTRY_VERIFY_WITH_TIMEOUT(live.night(), 3000);
        QVERIFY(live.desktopAvailable());
        // Only these change: still noticed.
        writeAtomic(dir.filePath("state.json"), R"({"set":"a","night":false,"desktop":"unavailable"})");
        QTRY_VERIFY_WITH_TIMEOUT(!live.desktopAvailable(), 3000);
        QVERIFY(!live.night());
        // An older service without the fields: nothing to warn about.
        writeAtomic(dir.filePath("state.json"), R"({"set":"a"})");
        QTRY_VERIFY_WITH_TIMEOUT(live.desktopAvailable(), 3000);
        QVERIFY(!live.night());
        // A stopped service's leftover state.json says nothing about now.
        writeAtomic(dir.filePath("state.json"), R"({"set":"a","night":true,"desktop":"unavailable"})");
        LiveView stopped(dir.path(), inactiveService(), 50);
        QTRY_VERIFY_WITH_TIMEOUT(stopped.checked(), 3000);
        QTest::qWait(200);
        QVERIFY(!stopped.night());
        QVERIFY(stopped.desktopAvailable());
    }

    // --- ImageImport ---

    static QImage halves(int w, int h)
    {
        QImage img(w, h, QImage::Format_RGB32);
        img.fill(Qt::red);
        QPainter p(&img);
        p.fillRect(w / 2, 0, w - w / 2, h, Qt::blue);
        return img;
    }

    void importCropsToSquare128()
    {
        QTemporaryDir dir;
        const QString src = dir.filePath("wide.png");
        QVERIFY(halves(400, 200).save(src));
        QDir().mkpath(dir.filePath("set"));
        ImageImport imp;
        // right half: x 0.5..1, full height -> 200x200 square in the blue half
        const QString rel = imp.import(src, QRectF(0.5, 0, 0.5, 1), dir.filePath("set"));
        QVERIFY2(!rel.isEmpty(), qPrintable(imp.lastError()));
        QVERIFY(rel.startsWith("images/") && rel.endsWith(".png"));
        QCOMPARE(rel.size(), 7 + 16 + 4);
        QImage out(dir.filePath("set/" + rel));
        QCOMPARE(out.size(), QSize(PadLayout::KeyPx, PadLayout::KeyPx));
        QCOMPARE(out.pixelColor(64, 64), QColor(Qt::blue));
        // an empty rect means the largest centered square: red | blue split
        const QString mid = imp.import(src, QRectF(), dir.filePath("set"));
        QImage m(dir.filePath("set/" + mid));
        QCOMPARE(m.pixelColor(10, 64), QColor(Qt::red));
        QCOMPARE(m.pixelColor(118, 64), QColor(Qt::blue));
    }

    void importClampsCropOutsideImage()
    {
        QTemporaryDir dir;
        const QString src = dir.filePath("wide.png");
        QVERIFY(halves(400, 200).save(src));
        ImageImport imp;
        // a 0.5 x 1 rect hanging off the right edge: shifted back inside -> right 200x200
        const QString rel = imp.import(src, QRectF(0.8, -0.2, 0.5, 1.4), dir.path());
        QVERIFY2(!rel.isEmpty(), qPrintable(imp.lastError()));
        QImage out(dir.filePath(rel));
        QCOMPARE(out.size(), QSize(128, 128));
        QCOMPARE(out.pixelColor(4, 64), QColor(Qt::blue));
        QCOMPARE(out.pixelColor(124, 124), QColor(Qt::blue));
    }

    void importFlattensTransparency()
    {
        QTemporaryDir dir;
        QImage img(64, 64, QImage::Format_ARGB32);
        img.fill(Qt::transparent);
        const QString src = dir.filePath("clear.png");
        QVERIFY(img.save(src));
        ImageImport imp;
        const QString rel = imp.import(src, QRectF(), dir.path());
        QVERIFY2(!rel.isEmpty(), qPrintable(imp.lastError()));
        const QImage out(dir.filePath(rel));
        const QColor c = out.pixelColor(0, 0);
        QCOMPARE(c.alpha(), 255);
        QCOMPARE(c.rgb(), QColor(Qt::black).rgb());
    }

    void importSameImageSameName()
    {
        QTemporaryDir dir;
        const QString src = dir.filePath("a.png");
        QVERIFY(halves(300, 300).save(src));
        ImageImport imp;
        const QString a = imp.import(src, QRectF(), dir.path());
        const QString b = imp.import(src, QRectF(), dir.path());
        QVERIFY(!a.isEmpty());
        QCOMPARE(a, b);
        QCOMPARE(QDir(dir.filePath("images")).entryList(QDir::Files).size(), 1);
        QVERIFY(QDir(dir.filePath("images")).entryList({"*.tmp", "*.new"}, QDir::Files).isEmpty());
    }

    void importUnreadableFails()
    {
        QTemporaryDir dir;
        const QString src = dir.filePath("notes.txt");
        write(src, "not a picture");
        ImageImport imp;
        QVERIFY(imp.import(src, QRectF(), dir.path()).isEmpty());
        QVERIFY(imp.lastError().contains("notes.txt"));
        QVERIFY(!QDir(dir.filePath("images")).exists());
        QVERIFY(!imageSizeValid(imp.imageSize(src)));
    }

    void importRefusesMissingSetFolder()
    {
        QTemporaryDir dir;
        const QString src = dir.filePath("a.png");
        QVERIFY(halves(64, 64).save(src));
        ImageImport imp;
        QVERIFY(imp.import(src, QRectF(), "").isEmpty());
        QVERIFY(!imp.lastError().isEmpty());
        QVERIFY(imp.import(src, QRectF(), dir.filePath("nope")).isEmpty());
        QVERIFY(!QDir(dir.filePath("nope")).exists());
    }

    void importLeavesSourceUntouched()
    {
        QTemporaryDir dir;
        const QString src = dir.filePath("a.png");
        QVERIFY(halves(300, 200).save(src));
        QFile f(src);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray before = f.readAll();
        f.close();
        ImageImport imp;
        QVERIFY(!imp.import(src, QRectF(), dir.path()).isEmpty());
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), before);
    }

    void importAppliesExifRotation()
    {
        QTemporaryDir dir;
        const QString src = dir.filePath("rot.jpg");
        // stored 300x100; the Rotate90 tag displays it as 100x300
        QImageWriter w(src, "jpg");
        w.setTransformation(QImageIOHandler::TransformationRotate90);
        w.setQuality(100);
        if (!w.write(halves(300, 100)))
            QSKIP("this Qt build cannot write EXIF orientation");
        ImageImport imp;
        QCOMPARE(imp.imageSize(src), QSizeF(100, 300));
    }

    // Four coloured quadrants, so any crop or turn shows in the colours.
    static QImage quadrants(int w, int h)
    {
        QImage img(w, h, QImage::Format_RGB32);
        QPainter p(&img);
        p.fillRect(0, 0, w / 2, h / 2, Qt::red);
        p.fillRect(w / 2, 0, w - w / 2, h / 2, Qt::green);
        p.fillRect(0, h / 2, w / 2, h - h / 2, Qt::blue);
        p.fillRect(w / 2, h / 2, w - w / 2, h - h / 2, Qt::yellow);
        return img;
    }

    static bool near(const QColor &a, const QColor &b)
    {
        return qAbs(a.red() - b.red()) < 40 && qAbs(a.green() - b.green()) < 40 && qAbs(a.blue() - b.blue()) < 40;
    }

    void importReadsOnlyWhatTheCropNeeds()
    {
        // Below the reader's allocation limit for the crop, far above it for
        // the whole picture: only a reader that clips and scales gets it.
        // JPEG is the format that can (and the one big photos come in); PNG
        // is always read whole, see importLiftsTheReaderLimit.
        const int before = QImageReader::allocationLimit();
        QImageReader::setAllocationLimit(16);
        auto restore = qScopeGuard([before] { QImageReader::setAllocationLimit(before); });
        QTemporaryDir dir;
        const QImage big = quadrants(4000, 2000);
        for (const char *format : {"jpg"}) {
            const QString src = dir.filePath(QString("big.") + format);
            QVERIFY(big.save(src, format, 95));
            ImageImport imp;
            // A 1000 px square in the red quadrant.
            const QString small = imp.import(src, QRectF(0, 0, 0.25, 0.5), dir.path());
            QVERIFY2(!small.isEmpty(), qPrintable(format + QString(": ") + imp.lastError()));
            QImage out(dir.filePath(small));
            QCOMPARE(out.size(), QSize(128, 128));
            QVERIFY(near(out.pixelColor(64, 64), Qt::red));
            // The whole height (2000 px) across the middle: read scaled down.
            const QString wide = imp.import(src, QRectF(0.25, 0, 0.5, 1), dir.path());
            QVERIFY2(!wide.isEmpty(), qPrintable(format + QString(": ") + imp.lastError()));
            out = QImage(dir.filePath(wide));
            QCOMPARE(out.size(), QSize(128, 128));
            QVERIFY(near(out.pixelColor(10, 10), Qt::red));
            QVERIFY(near(out.pixelColor(118, 10), Qt::green));
            QVERIFY(near(out.pixelColor(10, 118), Qt::blue));
            QVERIFY(near(out.pixelColor(118, 118), Qt::yellow));
        }
    }

    void importLiftsTheReaderLimit()
    {
        const int before = QImageReader::allocationLimit();
        auto restore = qScopeGuard([before] { QImageReader::setAllocationLimit(before); });
        ImageImport::liftReaderLimit();
        // Qt's default of 256 MB stops at about 64 megapixels.
        QCOMPARE(QImageReader::allocationLimit(), 1024);
    }

    void importCropsTurnedPicturesAsShown()
    {
        // Every EXIF orientation: the crop is taken from the picture as it is
        // shown, the same as reading it whole and cropping that.
        QTemporaryDir dir;
        const QImage stored = quadrants(300, 200);
        int n = 0;
        for (int t = 0; t < 8; ++t) {
            const QString src = dir.filePath(QString("o%1.jpg").arg(t));
            QImageWriter w(src, "jpg");
            w.setTransformation(QImageIOHandler::Transformations(t));
            w.setQuality(100);
            if (!w.write(stored))
                QSKIP("this Qt build cannot write EXIF orientation");
            QImageReader shownReader(src);
            shownReader.setAutoTransform(true);
            const QImage shown = shownReader.read();
            QVERIFY(!shown.isNull());
            ImageImport imp;
            // The top-left square of the shown picture, a bit in from the edges.
            const double side = qMin(shown.width(), shown.height()) / 2.0;
            const QString rel = imp.import(src, QRectF(0, 0, side / shown.width(), side / shown.height()),
                                           dir.path());
            QVERIFY2(!rel.isEmpty(), qPrintable(imp.lastError()));
            const QImage out(dir.filePath(rel));
            const QColor expected = shown.pixelColor(int(side / 2), int(side / 2));
            QVERIFY2(near(out.pixelColor(64, 64), expected),
                     qPrintable(QString("orientation %1: got %2, shown %3").arg(t)
                                    .arg(out.pixelColor(64, 64).name(), expected.name())));
            ++n;
        }
        QCOMPARE(n, 8);
    }

    void iconCatalogListsNames()
    {
        FakeEnv env;
        QTemporaryDir dir, cache;
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(dir.filePath("img.png")));
        env.set("FAKE_ICONS", "play\nlock");
        env.set("FAKE_RENDER_IMAGE", dir.filePath("img.png").toUtf8());
        Driver driver(fake());
        IconCatalog catalog(&driver, cache.path());
        QSignalSpy changed(&catalog, &IconCatalog::changed), ready(&catalog, &IconCatalog::previewReady);
        QVERIFY(catalog.names().isEmpty());
        catalog.load();
        QVERIFY(changed.wait(5000));
        QCOMPARE(catalog.names(), (QStringList{"lock", "play"}));
        QVERIFY(catalog.previewUrl("nope").isEmpty());
        // Let the renders it started finish before the catalog goes away.
        QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, 5000);
    }

    void iconCatalogRendersMissingOnce()
    {
        FakeEnv env;
        QTemporaryDir dir, cache;
        QImage image(8, 8, QImage::Format_ARGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(dir.filePath("img.png")));
        env.set("FAKE_ICONS", "play\nlock");
        env.set("FAKE_RENDER_IMAGE", dir.filePath("img.png").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        {
            Driver driver(fake());
            IconCatalog catalog(&driver, cache.path());
            QSignalSpy ready(&catalog, &IconCatalog::previewReady);
            catalog.load();
            QTRY_COMPARE_WITH_TIMEOUT(ready.count(), 2, 5000);
            QStringList got{ready.at(0).at(0).toString(), ready.at(1).at(0).toString()};
            got.sort();
            QCOMPARE(got, (QStringList{"lock", "play"}));
            QVERIFY(QFile::exists(cache.filePath("play.png")));
            QVERIFY(QFile::exists(cache.filePath("lock.png")));
            QCOMPARE(catalog.previewUrl("play"), QUrl::fromLocalFile(cache.filePath("play.png")));
        }
        auto renderCalls = [&] {
            int n = 0;
            for (const QString &line : readLines(dir.filePath("log")))
                n += line.startsWith("render-key ");
            return n;
        };
        QCOMPARE(renderCalls(), 2);
        // A second catalog over the same cache lists again but renders nothing,
        // and already knows where the previews are.
        Driver driver(fake());
        IconCatalog again(&driver, cache.path());
        QSignalSpy changed(&again, &IconCatalog::changed);
        again.load();
        QVERIFY(changed.wait(5000));
        QTest::qWait(300);
        QCOMPARE(renderCalls(), 2);
        QVERIFY(!again.previewUrl("lock").isEmpty());
    }

    void iconCatalogReportsFailure()
    {
        FakeEnv env;
        env.set("FAKE_ICONS_FAIL", "1");
        QTemporaryDir cache;
        Driver driver(fake());
        IconCatalog catalog(&driver, cache.path());
        QSignalSpy failed(&catalog, &IconCatalog::failed);
        catalog.load();
        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.at(0).at(0).toString(), QString("icons unavailable"));
        QVERIFY(catalog.names().isEmpty());
    }

    void iconCatalogSaysTooOld()
    {
        // A streamdock that predates `icons` answers with a usage error: the
        // window says it is too old, as for every other call.
        FakeEnv env;
        env.set("FAKE_OLD", "1");
        QTemporaryDir cache;
        Driver driver(fake());
        IconCatalog catalog(&driver, cache.path());
        QSignalSpy failed(&catalog, &IconCatalog::failed);
        catalog.load();
        QVERIFY(failed.wait(5000));
        QVERIFY(Driver::isTooOld(failed.at(0).at(0).toString()));
    }
    // --- AppCatalog ---

    // A data folder with applications/ and an icon theme, as on a system:
    // Files (an SVG icon in hicolor), Firefox (PNGs at 48 and 256 px), a
    // NoDisplay entry, an app whose icon is nowhere, and one whose SVG is
    // not an SVG at all.
    static void appsFixture(const QTemporaryDir &dir)
    {
        const QString apps = dir.filePath("data/applications"), icons = dir.filePath("data/icons");
        QDir().mkpath(apps);
        QDir().mkpath(icons + "/hicolor/scalable/apps");
        QDir().mkpath(icons + "/hicolor/48x48/apps");
        QDir().mkpath(icons + "/hicolor/256x256/apps");
        auto entry = [](const QString &name, const QString &icon, const QString &extra = {}) {
            return QString("[Desktop Entry]\nType=Application\nName=%1\nExec=run %1\nIcon=%2\n%3"
                           "\n[Desktop Action other]\nName=Not this one\n")
                .arg(name, icon, extra)
                .toUtf8();
        };
        write(apps + "/org.gnome.Nautilus.desktop", entry("Files", "org.gnome.Nautilus"));
        write(apps + "/firefox.desktop", entry("Firefox", "firefox"));
        write(apps + "/hidden-helper.desktop", entry("Helper", "firefox", "NoDisplay=true\n"));
        write(apps + "/ghost.desktop", entry("Ghost", "no-such-icon"));
        write(apps + "/broken.desktop", entry("Broken", "broken"));
        // A wide red bar: the picture keeps its shape, centred.
        write(icons + "/hicolor/scalable/apps/org.gnome.Nautilus.svg",
              "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 32' width='64' height='32'>"
              "<rect width='64' height='32' fill='red'/></svg>");
        write(icons + "/hicolor/scalable/apps/broken.svg", "this is not an svg <<<");
        QImage small(48, 48, QImage::Format_ARGB32);
        small.fill(Qt::blue);
        QVERIFY(small.save(icons + "/hicolor/48x48/apps/firefox.png"));
        QImage big(256, 256, QImage::Format_ARGB32);
        big.fill(Qt::green);
        QVERIFY(big.save(icons + "/hicolor/256x256/apps/firefox.png"));
    }

    static void loadApps(AppCatalog &catalog)
    {
        catalog.load();
        QVERIFY(catalog.loading());
        QTRY_VERIFY_WITH_TIMEOUT(!catalog.loading(), 10000);
    }

    static QVariantMap appRow(const AppCatalog &catalog, const QString &desktopId)
    {
        const QHash<int, QByteArray> roles = catalog.roleNames();
        for (int row = 0; row < catalog.rowCount(); ++row) {
            const QModelIndex ix = catalog.index(row);
            if (ix.data(AppCatalog::DesktopIdRole).toString() != desktopId)
                continue;
            QVariantMap out;
            for (auto it = roles.cbegin(); it != roles.cend(); ++it)
                out.insert(QString::fromUtf8(it.value()), ix.data(it.key()));
            return out;
        }
        return {};
    }

    void appCatalogListsAppsWithIcons()
    {
        QTemporaryDir dir;
        appsFixture(dir);
        AppCatalog catalog({dir.filePath("data/applications")}, {dir.filePath("data/icons")}, "hicolor",
                           dir.filePath("cache"));
        QCOMPARE(catalog.rowCount(), 0);
        loadApps(catalog);
        QStringList names;
        for (int row = 0; row < catalog.rowCount(); ++row)
            names << catalog.index(row).data(AppCatalog::NameRole).toString();
        // Sorted by name; the NoDisplay entry is left out.
        QCOMPARE(names, (QStringList{"Broken", "Files", "Firefox", "Ghost"}));
        const QVariantMap files = appRow(catalog, "org.gnome.Nautilus.desktop");
        QCOMPARE(files.value("name").toString(), QString("Files"));
        const QUrl filesIcon = files.value("iconUrl").toUrl();
        QVERIFY2(filesIcon.isLocalFile() && QFile::exists(filesIcon.toLocalFile()), qPrintable(filesIcon.toString()));
        QVERIFY(filesIcon.toLocalFile().startsWith(dir.filePath("cache")));
        const QUrl firefoxIcon = appRow(catalog, "firefox.desktop").value("iconUrl").toUrl();
        QVERIFY(firefoxIcon.isLocalFile() && QFile::exists(firefoxIcon.toLocalFile()));
        // The largest picture wins: green, not the 48 px blue one.
        const QImage cached(firefoxIcon.toLocalFile());
        QCOMPARE(cached.size(), QSize(128, 128));
        QCOMPARE(cached.pixelColor(64, 64), QColor(Qt::green));
        // No icon anywhere, or an SVG that is not one: listed, without a picture.
        QVERIFY(appRow(catalog, "ghost.desktop").value("iconUrl").toUrl().isEmpty());
        QVERIFY(appRow(catalog, "broken.desktop").value("iconUrl").toUrl().isEmpty());
    }

    void appCatalogFollowsXdgOrder()
    {
        // The first folder is the user's: its entries win by desktop id, a
        // Hidden one there removes the system one, and entries in subfolders
        // get '-' joined ids. Only Type=Application counts.
        QTemporaryDir dir;
        const QString user = dir.filePath("user/applications"), system = dir.filePath("system/applications");
        QDir().mkpath(user);
        QDir().mkpath(system + "/kde");
        auto entry = [](const QString &name, const QString &extra = {}) {
            return QString("[Desktop Entry]\nType=Application\nName=%1\n%2").arg(name, extra).toUtf8();
        };
        write(user + "/firefox.desktop", entry("My Firefox"));
        write(system + "/firefox.desktop", entry("Firefox"));
        write(user + "/gone.desktop", entry("Gone", "Hidden=true\n"));
        write(system + "/gone.desktop", entry("Gone"));
        write(system + "/kde/dolphin.desktop", entry("Dolphin"));
        write(system + "/link.desktop", "[Desktop Entry]\nType=Link\nName=Link\nURL=https://example.org\n");
        write(system + "/notes.txt", entry("Not a desktop file"));
        AppCatalog catalog({user, system}, {dir.filePath("icons")}, "hicolor", dir.filePath("cache"));
        loadApps(catalog);
        QCOMPARE(catalog.rowCount(), 2);
        QCOMPARE(appRow(catalog, "firefox.desktop").value("name").toString(), QString("My Firefox"));
        QCOMPARE(appRow(catalog, "kde-dolphin.desktop").value("name").toString(), QString("Dolphin"));
        QVERIFY(appRow(catalog, "gone.desktop").isEmpty());
    }

    void appCatalogFindsThemeThenHicolorThenPixmaps()
    {
        // The current theme first (and what it inherits), then hicolor, then
        // pixmaps/ beside the icon folders; an Icon= path is used as it is.
        QTemporaryDir dir;
        const QString apps = dir.filePath("data/applications"), icons = dir.filePath("data/icons");
        QDir().mkpath(apps);
        QDir().mkpath(icons + "/Child");
        QDir().mkpath(icons + "/Parent/apps/64");
        QDir().mkpath(icons + "/hicolor/128x128/apps");
        QDir().mkpath(dir.filePath("data/pixmaps"));
        write(icons + "/Child/index.theme", "[Icon Theme]\nName=Child\nInherits=Parent\n");
        auto picture = [](const QString &path, const QColor &color) {
            QImage img(64, 64, QImage::Format_ARGB32);
            img.fill(color);
            QVERIFY(img.save(path));
        };
        picture(icons + "/Parent/apps/64/editor.png", Qt::red);
        picture(icons + "/hicolor/128x128/apps/editor.png", Qt::blue);
        picture(icons + "/hicolor/128x128/apps/viewer.png", Qt::blue);
        picture(dir.filePath("data/pixmaps/legacy.png"), Qt::yellow);
        picture(dir.filePath("own.png"), Qt::magenta);
        auto entry = [](const QString &name, const QString &icon) {
            return QString("[Desktop Entry]\nType=Application\nName=%1\nIcon=%2\n").arg(name, icon).toUtf8();
        };
        write(apps + "/editor.desktop", entry("Editor", "editor"));
        write(apps + "/viewer.desktop", entry("Viewer", "viewer"));
        write(apps + "/legacy.desktop", entry("Legacy", "legacy.png"));
        write(apps + "/own.desktop", entry("Own", dir.filePath("own.png")));
        AppCatalog catalog({apps}, {icons}, "Child", dir.filePath("cache"));
        loadApps(catalog);
        auto color = [&](const QString &id) {
            const QUrl url = appRow(catalog, id).value("iconUrl").toUrl();
            return url.isLocalFile() ? QImage(url.toLocalFile()).pixelColor(64, 64) : QColor();
        };
        QCOMPARE(color("editor.desktop"), QColor(Qt::red));
        QCOMPARE(color("viewer.desktop"), QColor(Qt::blue));
        QCOMPARE(color("legacy.desktop"), QColor(Qt::yellow));
        QCOMPARE(color("own.desktop"), QColor(Qt::magenta));
    }

    void appCatalogExportsIcons()
    {
        QTemporaryDir dir;
        appsFixture(dir);
        const QString setFolder = dir.filePath("root/sets/daily");
        QDir().mkpath(setFolder);
        AppCatalog catalog({dir.filePath("data/applications")}, {dir.filePath("data/icons")}, "hicolor",
                           dir.filePath("cache"));
        loadApps(catalog);
        // An SVG: drawn at 128 px, its shape kept, the rest transparent.
        QCOMPARE(catalog.exportIcon("org.gnome.Nautilus.desktop", setFolder),
                 QString("icons/org.gnome.Nautilus.desktop.png"));
        const QImage svg(setFolder + "/icons/org.gnome.Nautilus.desktop.png");
        QCOMPARE(svg.size(), QSize(128, 128));
        QCOMPARE(svg.pixelColor(64, 64), QColor(Qt::red));
        QCOMPARE(svg.pixelColor(64, 8).alpha(), 0);
        // A PNG.
        QCOMPARE(catalog.exportIcon("firefox.desktop", setFolder), QString("icons/firefox.desktop.png"));
        const QImage png(setFolder + "/icons/firefox.desktop.png");
        QCOMPARE(png.size(), QSize(128, 128));
        QCOMPARE(png.pixelColor(64, 64), QColor(Qt::green));
        // Without the cache (cleared meanwhile), the icon is drawn again.
        QDir(dir.filePath("cache")).removeRecursively();
        QFile::remove(setFolder + "/icons/firefox.desktop.png");
        QCOMPARE(catalog.exportIcon("firefox.desktop", setFolder), QString("icons/firefox.desktop.png"));
        QCOMPARE(QImage(setFolder + "/icons/firefox.desktop.png").size(), QSize(128, 128));
        // No icon, a broken SVG, an unknown app or no set folder: nothing.
        QCOMPARE(catalog.exportIcon("ghost.desktop", setFolder), QString());
        QCOMPARE(catalog.exportIcon("broken.desktop", setFolder), QString());
        QCOMPARE(catalog.exportIcon("../../evil.desktop", setFolder), QString());
        QCOMPARE(catalog.exportIcon("firefox.desktop", QString()), QString());
        QCOMPARE(catalog.exportIcon("firefox.desktop", dir.filePath("no/such/folder")), QString());
        QVERIFY(!QFile::exists(setFolder + "/icons/ghost.desktop.png"));
    }

    void libraryListsInstalledAppsLast()
    {
        QTemporaryDir dir;
        appsFixture(dir);
        AppCatalog catalog({dir.filePath("data/applications")}, {dir.filePath("data/icons")}, "hicolor",
                           dir.filePath("cache"));
        FakeEnv env;
        Driver driver(fake());
        SetList list(&driver);
        ActionLibrary lib(&list);
        lib.setApps(&catalog);
        const int bundled = lib.rowCount();
        loadApps(catalog);
        QCOMPARE(lib.rowCount(), bundled + 4);
        const QVariantMap files = lib.entry(bundled + 1);
        QCOMPARE(files.value("title").toString(), QString("Files"));
        QCOMPARE(files.value("category").toString(), QString("Installed apps"));
        QCOMPARE(files.value("kind").toString(), QString("command"));
        QCOMPARE(files.value("value").toString(), QString("uwsm-app -- org.gnome.Nautilus.desktop"));
        QCOMPARE(files.value("desktopId").toString(), QString("org.gnome.Nautilus.desktop"));
        QCOMPARE(files.value("icon").toString(), QString("monitor"));
        QVERIFY(files.value("iconUrl").toUrl().isLocalFile());
        // The search covers them, and the key's command finds its app again.
        lib.setQuery("files");
        QStringList categories;
        for (int i = 0; i < lib.rowCount(); ++i)
            categories << lib.entry(i).value("category").toString();
        QCOMPARE(categories, (QStringList{"Apps", "Installed apps"}));
        lib.setQuery("installed");
        QCOMPARE(lib.rowCount(), 4);
        QCOMPARE(lib.entryFor("command", "uwsm-app -- firefox.desktop").value("title").toString(), QString("Firefox"));
    }

    void appCommandQuotesOddDesktopIds()
    {
        // The service runs commands through a shell: a plain id stays bare,
        // anything else is single-quoted, its own quotes escaped.
        QCOMPARE(ActionLibrary::appCommand("org.gnome.Nautilus.desktop"),
                 QString("uwsm-app -- org.gnome.Nautilus.desktop"));
        QCOMPARE(ActionLibrary::appCommand("c++_tool-2.desktop"), QString("uwsm-app -- c++_tool-2.desktop"));
        QCOMPARE(ActionLibrary::appCommand("Google Maps.desktop"), QString("uwsm-app -- 'Google Maps.desktop'"));
        QCOMPARE(ActionLibrary::appCommand("Baldur's Gate 3.desktop"),
                 QString("uwsm-app -- 'Baldur'\\''s Gate 3.desktop'"));
        QCOMPARE(ActionLibrary::appCommand("a$(rm -rf x);b.desktop"), QString("uwsm-app -- 'a$(rm -rf x);b.desktop'"));
    }

    void libraryQuotesAppIdsWithSpaces()
    {
        // The library's app rows use the quoted command; the icon keeps the
        // id as its file name.
        QTemporaryDir dir;
        appsFixture(dir);
        write(dir.filePath("data/applications/Google Maps.desktop"),
              "[Desktop Entry]\nType=Application\nName=Maps\nExec=maps\nIcon=firefox\n");
        QDir().mkpath(dir.filePath("set"));
        AppCatalog catalog({dir.filePath("data/applications")}, {dir.filePath("data/icons")}, "hicolor",
                           dir.filePath("cache"));
        FakeEnv env;
        Driver driver(fake());
        SetList list(&driver);
        ActionLibrary lib(&list);
        lib.setApps(&catalog);
        loadApps(catalog);
        lib.setQuery("maps");
        QCOMPARE(lib.rowCount(), 1);
        QCOMPARE(lib.entry(0).value("value").toString(), QString("uwsm-app -- 'Google Maps.desktop'"));
        QCOMPARE(lib.entry(0).value("desktopId").toString(), QString("Google Maps.desktop"));
        QCOMPARE(catalog.exportIcon("Google Maps.desktop", dir.filePath("set")), QString("icons/Google Maps.desktop.png"));
    }

    void deckAppliesAnInstalledApp()
    {
        QTemporaryDir dir;
        appsFixture(dir);
        QDir().mkpath(dir.filePath("root/sets/deck"));
        AppCatalog catalog({dir.filePath("data/applications")}, {dir.filePath("data/icons")}, "hicolor",
                           dir.filePath("cache"));
        loadApps(catalog);
        FakeEnv env;
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake(), dir.filePath("root"));
        DeckModel model(&driver);
        model.setSetsRoot(dir.filePath("root"));
        model.setAppCatalog(&catalog);
        loadDeck(model);
        QSignalSpy ready(&model, &DeckModel::previewReady);
        const QVariantMap files{{"title", "Files"}, {"icon", "monitor"}, {"color", ""}, {"kind", "command"},
                                {"value", "uwsm-app -- org.gnome.Nautilus.desktop"},
                                {"desktopId", "org.gnome.Nautilus.desktop"}};
        model.setFace(4, "star", "Star", "red");
        model.applyAction(4, files);
        QVariantMap item = model.item(4);
        QCOMPARE(item.value("command").toString(), QString("uwsm-app -- org.gnome.Nautilus.desktop"));
        QCOMPARE(item.value("label").toString(), QString("Files"));
        QCOMPARE(item.value("icon").toString(), QString("monitor"));
        QCOMPARE(item.value("color").toString(), QString());
        QCOMPARE(item.value("iconImage").toString(), QString("icons/org.gnome.Nautilus.desktop.png"));
        QCOMPARE(item.value("kind").toString(), QString("face"));
        QVERIFY(QFile::exists(dir.filePath("root/sets/deck/icons/org.gnome.Nautilus.desktop.png")));
        // The preview is drawn with the icon's full path.
        QTRY_VERIFY_WITH_TIMEOUT(callsLogged(dir.filePath("log")).join('\n').contains(
                                     "--icon-image " + dir.filePath("root/sets/deck/icons/org.gnome.Nautilus.desktop.png")),
                                 5000);
        // An app without an icon: its command and name, the built-in icon only.
        model.applyAction(4, QVariantMap{{"title", "Ghost"}, {"icon", "monitor"}, {"kind", "command"},
                                         {"value", "uwsm-app -- ghost.desktop"}, {"desktopId", "ghost.desktop"}});
        item = model.item(4);
        QCOMPARE(item.value("command").toString(), QString("uwsm-app -- ghost.desktop"));
        QCOMPARE(item.value("label").toString(), QString("Ghost"));
        QCOMPARE(item.value("icon").toString(), QString("monitor"));
        QCOMPARE(item.value("iconImage").toString(), QString());
        // Any other action, or a built-in icon chosen, drops the app's icon.
        model.applyAction(4, files);
        QVERIFY(!model.item(4).value("iconImage").toString().isEmpty());
        model.applyAction(4, terminalEntry());
        QCOMPARE(model.item(4).value("iconImage").toString(), QString());
        model.applyAction(4, files);
        model.setFace(4, "bell", "Files", "");
        QCOMPARE(model.item(4).value("iconImage").toString(), QString());
        // The face kept with its app icon when only the title changes.
        model.applyAction(4, files);
        model.setFace(4, "monitor", "My files", "", "icons/org.gnome.Nautilus.desktop.png");
        QCOMPARE(model.item(4).value("iconImage").toString(), QString("icons/org.gnome.Nautilus.desktop.png"));
        model.clearItem(4);
        QCOMPARE(model.item(4).value("kind").toString(), QString("empty"));
        // A key showing a picture takes the command only: no icon is written.
        model.setImage(7, "images/photo.png");
        model.applyAction(7, QVariantMap{{"title", "Firefox"}, {"icon", "monitor"}, {"kind", "command"},
                                         {"value", "uwsm-app -- firefox.desktop"}, {"desktopId", "firefox.desktop"}});
        QCOMPARE(model.item(7).value("command").toString(), QString("uwsm-app -- firefox.desktop"));
        QCOMPARE(model.item(7).value("image").toString(), QString("images/photo.png"));
        QCOMPARE(model.item(7).value("iconImage").toString(), QString());
        QVERIFY(!QFile::exists(dir.filePath("root/sets/deck/icons/firefox.desktop.png")));
        QTRY_VERIFY_WITH_TIMEOUT(!ready.isEmpty(), 5000);
    }

    void modelSaveRoundTripsIconImage()
    {
        // A key with an app icon survives save and load; the fields Berth does
        // not edit, on that key and elsewhere, stay as they were.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        QDir().mkpath(dir.filePath("show"));
        const QJsonObject set{
            {"settings", QJsonObject{{"name", "Apps"}, {"style", "neon"}}},
            {"controls", QJsonArray{QJsonObject{{"name", "knob_press"}, {"command", "pamixer -t"}, {"mystery", 7}}}},
            {"pages", QJsonArray{QJsonObject{{"name", "main"},
                                             {"keys", QJsonArray{QJsonObject{{"position", 0},
                                                                             {"label", "Files"},
                                                                             {"icon", "monitor"},
                                                                             {"icon_image", "icons/org.gnome.Nautilus.desktop.png"},
                                                                             {"command", "uwsm-app -- org.gnome.Nautilus.desktop"},
                                                                             {"level", 2},
                                                                             {"app", "nautilus"}},
                                                                 QJsonObject{{"position", 1}, {"label", "Other"}}}}},
                                 QJsonObject{{"name", "second"}, {"keys", QJsonArray()}}}}};
        write(dir.filePath("show/apps.json"), QJsonDocument(set).toJson());
        Driver driver(fake());
        DeckModel model(&driver);
        model.load("apps");
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "apps", 5000);
        QCOMPARE(model.item(0).value("iconImage").toString(), QString("icons/org.gnome.Nautilus.desktop.png"));
        QCOMPARE(model.item(0).value("kind").toString(), QString("face"));
        // An unrelated edit, then save: the set written is the set read, but for it.
        model.setFace(1, "bell", "Bell", "");
        model.save();
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        QFile out(dir.filePath("out.json"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        QJsonObject written = QJsonDocument::fromJson(out.readAll()).object();
        QJsonObject expected = set;
        {
            QJsonArray pages = expected.value("pages").toArray();
            QJsonObject main = pages[0].toObject();
            QJsonArray keys = main.value("keys").toArray();
            keys[1] = QJsonObject{{"position", 1}, {"label", "Bell"}, {"icon", "bell"}};
            main.insert("keys", keys);
            pages[0] = main;
            expected.insert("pages", pages);
        }
        QCOMPARE(written, expected);
        // Read back: the same key, as written.
        write(dir.filePath("show/apps.json"), QJsonDocument(written).toJson());
        DeckModel again(&driver);
        again.load("apps");
        QTRY_VERIFY_WITH_TIMEOUT(again.folder() == "apps", 5000);
        QCOMPARE(again.item(0).value("iconImage").toString(), QString("icons/org.gnome.Nautilus.desktop.png"));
        QCOMPARE(again.item(0).value("command").toString(), QString("uwsm-app -- org.gnome.Nautilus.desktop"));
    }

    void modelSaveAsKeepsAppIcons()
    {
        // The app icon a key uses goes with the set into a Save-as copy.
        QTemporaryDir dir;
        appsFixture(dir);
        QDir().mkpath(dir.filePath("root/sets/deck"));
        QDir().mkpath(dir.filePath("root/sets/copy"));
        AppCatalog catalog({dir.filePath("data/applications")}, {dir.filePath("data/icons")}, "hicolor",
                           dir.filePath("cache"));
        loadApps(catalog);
        FakeEnv env;
        Driver driver(fake(), dir.filePath("root"));
        DeckModel model(&driver);
        model.setSetsRoot(dir.filePath("root"));
        model.setAppCatalog(&catalog);
        loadDeck(model);
        model.applyAction(3, QVariantMap{{"title", "Firefox"}, {"icon", "monitor"}, {"kind", "command"},
                                         {"value", "uwsm-app -- firefox.desktop"}, {"desktopId", "firefox.desktop"}});
        QVERIFY(model.saveTo("copy", "Copy"));
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        QCOMPARE(QImage(dir.filePath("root/sets/copy/icons/firefox.desktop.png")).size(), QSize(128, 128));
    }

    void driverRenderKeyPassesIconImage()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_ARGS", dir.filePath("args").toUtf8());
        Driver driver(fake(), "/some/root");
        QSignalSpy finished(&driver, &Driver::finished);
        driver.renderKey(QJsonObject{{"label", "Hi"}}, "daily", "/tmp/out.png", "/some/root/sets/daily/icons/a.png");
        QVERIFY(finished.wait(5000));
        QCOMPARE(readLines(dir.filePath("args")),
                 (QStringList{"render-key", "--json", "{\"label\":\"Hi\"}", "--out", "/tmp/out.png", "--sets",
                              "/some/root", "--set", "daily", "--icon-image", "/some/root/sets/daily/icons/a.png"}));
    }

    void modelSaveRoundTripsLive()
    {
        // A live key and a live strip cell survive save and load; the fields
        // Berth does not edit, on those screens and elsewhere, stay as they were.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        QDir().mkpath(dir.filePath("show"));
        const QJsonObject set{
            {"settings", QJsonObject{{"name", "Live"}, {"style", "neon"}}},
            {"controls", QJsonArray{QJsonObject{{"name", "knob_press"}, {"command", "pamixer -t"}, {"mystery", 7}}}},
            {"pages", QJsonArray{QJsonObject{{"name", "main"},
                                             {"keys", QJsonArray{QJsonObject{{"position", 0},
                                                                             {"label", "Vol"},
                                                                             {"icon", "plus"},
                                                                             {"color", "cyan"},
                                                                             {"live", "volume"},
                                                                             {"command", "pavucontrol"},
                                                                             {"level", 2}},
                                                                 QJsonObject{{"position", 1}, {"label", "Other"}},
                                                                 QJsonObject{{"position", 15}, {"live", "media"}}}}},
                                 QJsonObject{{"name", "second"}, {"keys", QJsonArray()}}}}};
        write(dir.filePath("show/live.json"), QJsonDocument(set).toJson());
        Driver driver(fake());
        DeckModel model(&driver);
        model.load("live");
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "live", 5000);
        QCOMPARE(model.item(0).value("live").toString(), QString("volume"));
        QCOMPARE(model.item(0).value("kind").toString(), QString("face"));
        // A live screen with nothing else on it is still drawn.
        QCOMPARE(model.item(15).value("live").toString(), QString("media"));
        QCOMPARE(model.item(15).value("kind").toString(), QString("face"));
        QCOMPARE(model.item(1).value("live").toString(), QString());
        // An unrelated edit, then save: the set written is the set read, but for it.
        model.setFace(1, "bell", "Bell", "");
        model.save();
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        QFile out(dir.filePath("out.json"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        const QJsonObject written = QJsonDocument::fromJson(out.readAll()).object();
        QJsonObject expected = set;
        {
            QJsonArray pages = expected.value("pages").toArray();
            QJsonObject main = pages[0].toObject();
            QJsonArray keys = main.value("keys").toArray();
            keys[1] = QJsonObject{{"position", 1}, {"label", "Bell"}, {"icon", "bell"}};
            main.insert("keys", keys);
            pages[0] = main;
            expected.insert("pages", pages);
        }
        QCOMPARE(written, expected);
        // Read back: the same screens, as written.
        write(dir.filePath("show/live.json"), QJsonDocument(written).toJson());
        DeckModel again(&driver);
        again.load("live");
        QTRY_VERIFY_WITH_TIMEOUT(again.folder() == "live", 5000);
        QCOMPARE(again.item(0).value("live").toString(), QString("volume"));
        QCOMPARE(again.item(0).value("command").toString(), QString("pavucontrol"));
        QCOMPARE(again.item(15).value("live").toString(), QString("media"));
    }

    void deckLiveEditsUndoAndPreview()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        auto live = [&](int index) { return model.item(index).value("live").toString(); };
        // The strip cell beside the knob shows the clock: one unsaved change,
        // one undo step.
        QCOMPARE(model.unsavedCount(), 0);
        model.setLive(17, "clock");
        QCOMPARE(live(17), QString("clock"));
        QCOMPARE(model.item(17).value("kind").toString(), QString("face"));
        QVERIFY(model.item(17).value("edited").toBool());
        QCOMPARE(model.unsavedCount(), 1);
        QVERIFY(model.canUndo());
        model.undo();
        QCOMPARE(live(17), QString());
        QCOMPARE(model.unsavedCount(), 0);
        model.redo();
        QCOMPARE(live(17), QString("clock"));
        QCOMPARE(model.unsavedCount(), 1);
        // The preview is drawn as the live screen.
        QTRY_VERIFY_WITH_TIMEOUT(callsLogged(dir.filePath("log")).join('\n').contains("--live clock"), 5000);
        // Only the four kinds; anything else changes nothing.
        model.setLive(17, "weather");
        QCOMPARE(live(17), QString("clock"));
        QCOMPARE(model.unsavedCount(), 1);
        // Back to its own picture: the face it had underneath is still there.
        model.setFace(3, "bell", "Bell", "red");
        model.setLive(3, "system");
        QCOMPARE(live(3), QString("system"));
        QCOMPARE(model.item(3).value("label").toString(), QString("Bell"));
        // Its colour still changes; the screen stays live.
        model.setFace(3, "bell", "Bell", "blue");
        QCOMPARE(live(3), QString("system"));
        QCOMPARE(model.item(3).value("color").toString(), QString("blue"));
        // An action dropped on it keeps it live too.
        model.applyAction(3, terminalEntry());
        QCOMPARE(live(3), QString("system"));
        model.setLive(3, "");
        QCOMPARE(live(3), QString());
        QCOMPARE(model.item(3).value("icon").toString(), QString("terminal"));
        // A picture would hide a live screen: choosing live drops it, and a
        // picture chosen later drops live.
        model.setImage(5, "images/photo.png");
        model.setLive(5, "media");
        QCOMPARE(model.item(5).value("image").toString(), QString());
        QCOMPARE(model.item(5).value("kind").toString(), QString("face"));
        model.undo();
        QCOMPARE(model.item(5).value("image").toString(), QString("images/photo.png"));
        model.redo();
        model.setImage(5, "images/photo.png");
        QCOMPARE(live(5), QString());
        // Clear empties it.
        model.setLive(6, "volume");
        model.clearItem(6);
        QCOMPARE(live(6), QString());
        QCOMPARE(model.item(6).value("kind").toString(), QString("empty"));
        // Controls have no screen.
        model.setLive(100, "clock");
        QCOMPARE(live(100), QString());
    }

    void driverRenderKeyPassesLive()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_ARGS", dir.filePath("args").toUtf8());
        Driver driver(fake(), "/some/root");
        QSignalSpy finished(&driver, &Driver::finished);
        driver.renderKey(QJsonObject{{"live", "clock"}}, "daily", "/tmp/out.png", {}, "clock");
        QVERIFY(finished.wait(5000));
        QCOMPARE(readLines(dir.filePath("args")),
                 (QStringList{"render-key", "--json", "{\"live\":\"clock\"}", "--out", "/tmp/out.png", "--sets",
                              "/some/root", "--set", "daily", "--live", "clock"}));
    }

    void driverProbesLiveScreens()
    {
        // render-key --help names --live and --icon-image on a service that
        // draws live screens and app icons; an older one does not.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_ARGS", dir.filePath("args").toUtf8());
        Driver driver(fake(), "/some/root");
        QSignalSpy probed(&driver, &Driver::liveScreensProbed);
        QSignalSpy finished(&driver, &Driver::finished), failed(&driver, &Driver::failed);
        driver.probeLiveScreens();
        QVERIFY(probed.wait(5000));
        QCOMPARE(probed.takeFirst().at(0).toBool(), true);
        QCOMPARE(readLines(dir.filePath("args")), (QStringList{"render-key", "--help"}));
        env.set("FAKE_NO_LIVE", "1");
        driver.probeLiveScreens();
        QVERIFY(probed.wait(5000));
        QCOMPARE(probed.takeFirst().at(0).toBool(), false);
        // A CLI that does not run says nothing either way.
        Driver missing(dir.filePath("no-such-streamdock"));
        QSignalSpy missingProbed(&missing, &Driver::liveScreensProbed);
        missing.probeLiveScreens();
        QTest::qWait(500);
        QCOMPARE(missingProbed.count(), 0);
        // The probe is not an op: no finished/failed, no lastError.
        QCOMPARE(finished.count() + failed.count(), 0);
        QCOMPARE(missing.lastError(), QString());
    }

    void driverProbesFeatures()
    {
        // `features --json` lists what the service can do; one that answers
        // draws live screens too, so render-key --help is not asked.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        env.set("FAKE_FEATURES", "timer,agents,folders,pad-actions,toggles,info");
        Driver driver(fake(), "/some/root");
        QSignalSpy changed(&driver, &Driver::featuresChanged), probed(&driver, &Driver::liveScreensProbed);
        QSignalSpy finished(&driver, &Driver::finished), failed(&driver, &Driver::failed);
        QCOMPARE(driver.features(), QStringList());
        QVERIFY(!driver.hasFeature("pad-actions"));
        driver.probeFeatures();
        QVERIFY(probed.wait(5000));
        QCOMPARE(probed.takeFirst().at(0).toBool(), true);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(driver.features(), (QStringList{"timer", "agents", "folders", "pad-actions", "toggles", "info"}));
        QVERIFY(driver.hasFeature("pad-actions"));
        QVERIFY(!driver.hasFeature("weather"));
        QCOMPARE(callsLogged(dir.filePath("log")), QStringList{"features --json"});
        // The same answer again changes nothing; a bare list is read too.
        driver.probeFeatures();
        QVERIFY(probed.wait(5000));
        QCOMPARE(changed.count(), 1);
        env.set("FAKE_FEATURES_RAW", R"(["folders"])");
        driver.probeFeatures();
        QVERIFY(probed.wait(5000));
        QCOMPARE(driver.features(), QStringList{"folders"});
        QCOMPARE(changed.count(), 2);
        // Not an op: no finished/failed, no lastError.
        QCOMPARE(finished.count() + failed.count(), 0);
        QCOMPARE(driver.lastError(), QString());
    }

    void driverFeaturesFallBackOnAnOlderService()
    {
        // No `features` command: the render-key probe answers instead, and
        // nothing new is listed.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake(), "/some/root");
        QSignalSpy changed(&driver, &Driver::featuresChanged), probed(&driver, &Driver::liveScreensProbed);
        QSignalSpy finished(&driver, &Driver::finished), failed(&driver, &Driver::failed);
        driver.probeFeatures();
        QVERIFY(probed.wait(5000));
        QCOMPARE(probed.takeFirst().at(0).toBool(), true);
        QCOMPARE(callsLogged(dir.filePath("log")), (QStringList{"features --json", "render-key --help"}));
        env.set("FAKE_NO_LIVE", "1");
        driver.probeFeatures();
        QVERIFY(probed.wait(5000));
        QCOMPARE(probed.takeFirst().at(0).toBool(), false);
        // An answer that is no list falls back too.
        env.set("FAKE_FEATURES_RAW", "nonsense");
        driver.probeFeatures();
        QVERIFY(probed.wait(5000));
        QCOMPARE(probed.takeFirst().at(0).toBool(), false);
        QCOMPARE(callsLogged(dir.filePath("log")).count("render-key --help"), 3);
        QCOMPARE(driver.features(), QStringList());
        QCOMPARE(changed.count(), 0);
        QCOMPARE(finished.count() + failed.count(), 0);
        QCOMPARE(driver.lastError(), QString());
        // A CLI that does not run says nothing at all.
        Driver missing(dir.filePath("no-such-streamdock"));
        QSignalSpy missingProbed(&missing, &Driver::liveScreensProbed);
        missing.probeFeatures();
        QTest::qWait(500);
        QCOMPARE(missingProbed.count(), 0);
        QCOMPARE(missing.features(), QStringList());
        QCOMPARE(missing.lastError(), QString());
    }

    void deckKnobPresets()
    {
        // Each preset writes all three knob moves exactly, as one undo step;
        // knobPreset() names the preset the moves match, else "custom".
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_FEATURES", "pad-actions");
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        QSignalSpy features(&model, &DeckModel::featuresChanged);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("pad-actions"), 5000);
        QCOMPARE(features.count(), 1);
        QCOMPARE(model.features(), QStringList{"pad-actions"});
        loadDeck(model);
        // The deck's knob only mutes on a press.
        QCOMPARE(model.knobPreset(), QString("custom"));
        auto moves = [&] {
            QStringList out;
            for (int index : {103, 104, 102}) {
                const QVariantMap item = model.item(index);
                out << item.value("action").toString() + ":" + item.value("command").toString()
                           + item.value("other").toString();
            }
            return out;
        };
        const QStringList before = moves();

        model.setKnobPreset("pad");
        QCOMPARE(moves(), (QStringList{"other:pad:brighter", "other:pad:dimmer", "none:"}));
        QCOMPARE(model.knobPreset(), QString("pad"));
        model.undo();
        QCOMPARE(moves(), before);
        QVERIFY(!model.canUndo());

        model.setKnobPreset("volume");
        QCOMPARE(moves(), (QStringList{"command:omarchy-audio-output-volume raise",
                                       "command:omarchy-audio-output-volume lower",
                                       "command:omarchy-audio-output-volume mute-toggle"}));
        QCOMPARE(model.knobPreset(), QString("volume"));
        model.setKnobPreset("screen");
        QCOMPARE(moves(), (QStringList{"command:omarchy-brightness-display +5%",
                                       "command:omarchy-brightness-display 5%-", "none:"}));
        QCOMPARE(model.knobPreset(), QString("screen"));
        // "custom" and unknown names change nothing.
        const QVariantMap screen = model.item(103);
        model.setKnobPreset("custom");
        model.setKnobPreset("lights");
        QCOMPARE(model.item(103), screen);
        model.undo();
        QCOMPARE(model.knobPreset(), QString("volume"));
        model.redo();
        // One move changed by hand: custom.
        model.setAction(102, "command", "notify-send hi");
        QCOMPARE(model.knobPreset(), QString("custom"));
        model.undo();
        QCOMPARE(model.knobPreset(), QString("screen"));

        // Saved as the service reads it: the knob's entries hold only those.
        model.setKnobPreset("pad");
        model.save();
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        QFile out(dir.filePath("out.json"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        QJsonArray controls = QJsonDocument::fromJson(out.readAll()).object().value("controls").toArray();
        QCOMPARE(controls, (QJsonArray{QJsonObject{{"name", "knob_press"}, {"label", "Mute"}},
                                       QJsonObject{{"name", "knob_ccw"}, {"action", "pad:brighter"}},
                                       QJsonObject{{"name", "knob_cw"}, {"action", "pad:dimmer"}}}));
    }

    void deckTimerNeedsTheTimerFeature()
    {
        // Before the service answers, and on one not listing "timer" (or
        // "agents"), neither live screen is taken.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_FEATURES", "folders");
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        model.setLive(3, "timer");
        model.setLive(4, "agents");
        QVERIFY(!model.canUndo());
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("folders"), 5000);
        model.setLive(3, "timer");
        model.setLive(4, "agents");
        model.setTimerSeconds(3, 600);
        QVERIFY(!model.canUndo());
        QCOMPARE(model.item(3).value("live").toString(), QString());
        QCOMPARE(model.item(4).value("live").toString(), QString());
    }

    void deckTimerKey()
    {
        // A timer key: live "timer" and 25 minutes, in one undo step; its
        // length changes as one step more; previews pass the length; leaving
        // the timer drops the length. Not on a strip screen.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_FEATURES", "timer,agents");
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("timer"), 5000);
        loadDeck(model);
        auto seconds = [&](int index) { return model.item(index).value("timerSeconds").toInt(); };
        model.setFace(3, "bell", "Focus", "red");
        model.setLive(3, "timer");
        QCOMPARE(model.item(3).value("live").toString(), QString("timer"));
        QCOMPARE(seconds(3), 1500);
        QCOMPARE(model.item(3).value("label").toString(), QString("Focus"));
        model.undo();
        QCOMPARE(model.item(3).value("live").toString(), QString());
        QCOMPARE(seconds(3), 0);
        QCOMPARE(model.item(3).value("label").toString(), QString("Focus"));
        model.redo();
        QCOMPARE(seconds(3), 1500);
        // Minutes 10.
        model.setTimerSeconds(3, 600);
        QCOMPARE(seconds(3), 600);
        model.undo();
        QCOMPARE(seconds(3), 1500);
        model.redo();
        // The service's range: 1 minute to 24 hours.
        model.setTimerSeconds(3, 30);
        QCOMPARE(seconds(3), 60);
        model.setTimerSeconds(3, 100000);
        QCOMPARE(seconds(3), 86400);
        model.setTimerSeconds(3, 600);
        // The preview draws the timer with that length.
        QTRY_VERIFY_WITH_TIMEOUT(callsLogged(dir.filePath("log")).filter("--live timer").join('\n')
                                     .contains("\"timer_seconds\":600"), 5000);
        // Only a timer key has a length.
        model.setTimerSeconds(4, 600);
        QCOMPARE(seconds(4), 0);
        QCOMPARE(model.item(4).value("kind").toString(), QString("empty"));
        // Saved as the service reads it.
        auto savedKey = [&](int position) {
            for (const QJsonValue &k : savedSet(model, dir).value("pages").toArray().at(0).toObject().value("keys").toArray())
                if (k.toObject().value("position") == position)
                    return k.toObject();
            return QJsonObject();
        };
        QCOMPARE(savedKey(3), (QJsonObject{{"position", 3}, {"icon", "bell"}, {"label", "Focus"}, {"color", "red"},
                                           {"live", "timer"}, {"timer_seconds", 600}}));
        // A timer runs no action: a library entry dropped on it changes nothing.
        const int undoable = model.unsavedCount();
        const QVariantMap timerKey = model.item(3);
        model.applyAction(3, terminalEntry());
        model.applyAction(3, QVariantMap{{"title", "Folder"}, {"icon", "folder"}, {"color", "blue"}, {"kind", "folder"},
                                         {"value", ""}});
        QCOMPARE(model.item(3), timerKey);
        QCOMPARE(model.unsavedCount(), undoable);
        // A length set by hand in seconds is kept as it is.
        model.setTimerSeconds(3, 90);
        QCOMPARE(seconds(3), 90);
        model.setTimerSeconds(3, 600);
        // Another live screen: the length goes with the timer.
        model.setLive(3, "clock");
        QCOMPARE(seconds(3), 0);
        QCOMPARE(savedKey(3), (QJsonObject{{"position", 3}, {"icon", "bell"}, {"label", "Focus"}, {"color", "red"},
                                           {"live", "clock"}}));
        model.setLive(3, "timer");
        model.setLive(3, "");
        QCOMPARE(seconds(3), 0);
        QCOMPARE(model.item(3).value("live").toString(), QString());
        // A strip screen cannot be pressed: no timer there.
        const int before = model.unsavedCount();
        model.setLive(16, "timer");
        QCOMPARE(model.item(16).value("live").toString(), QString());
        QCOMPARE(model.unsavedCount(), before);
        // Clear empties it, length too.
        model.setLive(5, "timer");
        model.clearItem(5);
        QCOMPARE(seconds(5), 0);
        QCOMPARE(model.item(5).value("kind").toString(), QString("empty"));
    }

    void deckAgentsKey()
    {
        // An agents key: an empty key gets the jump to the waiting agent as
        // its press, in the same undo step; a key that does something keeps
        // it. Leaving agents drops only that jump.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_FEATURES", "timer,agents");
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("agents"), 5000);
        loadDeck(model);
        model.setLive(3, "agents");
        QVariantMap key = model.item(3);
        QCOMPARE(key.value("live").toString(), QString("agents"));
        QCOMPARE(key.value("action").toString(), QString("other"));
        QCOMPARE(key.value("other").toString(), QString("agents:next"));
        model.undo();
        QCOMPARE(model.item(3).value("action").toString(), QString("none"));
        QCOMPARE(model.item(3).value("live").toString(), QString());
        QVERIFY(!model.canUndo());
        model.redo();
        QTRY_VERIFY_WITH_TIMEOUT(callsLogged(dir.filePath("log")).join('\n').contains("--live agents"), 5000);
        model.setLive(3, "clock");
        QCOMPARE(model.item(3).value("action").toString(), QString("none"));
        // Lock (key 14) keeps its command, and keeps it after.
        model.setLive(14, "agents");
        key = model.item(14);
        QCOMPARE(key.value("live").toString(), QString("agents"));
        QCOMPARE(key.value("action").toString(), QString("command"));
        QCOMPARE(key.value("command").toString(), QString("omarchy-lock-screen"));
        model.setLive(14, "");
        QCOMPARE(model.item(14).value("command").toString(), QString("omarchy-lock-screen"));
        // Home (key 0) keeps the action it has.
        model.setLive(0, "agents");
        QCOMPARE(model.item(0).value("other").toString(), QString("mystery:1"));
        model.setLive(0, "");
        QCOMPARE(model.item(0).value("other").toString(), QString("mystery:1"));
        // A jump replaced by a command meanwhile stays a command.
        model.setLive(5, "agents");
        model.setAction(5, "command", "notify-send hi");
        model.setLive(5, "");
        QCOMPARE(model.item(5).value("command").toString(), QString("notify-send hi"));
        // A strip screen shows agents too; it has no press.
        QSignalSpy ready(&model, &DeckModel::previewReady);
        model.setLive(16, "agents");
        QCOMPARE(model.item(16).value("live").toString(), QString("agents"));
        QCOMPARE(model.item(16).value("action").toString(), QString("none"));
        // Let the previews finish before the model goes away.
        QTRY_VERIFY_WITH_TIMEOUT(ready.contains(QVariantList{16}), 5000);
        QTest::qWait(300);
    }

    void deckAgentKey()
    {
        // The agent key: live "agent" takes the lowest slot (1-15) no other
        // agent entry in the set uses, on any page; the slot is clamped,
        // undoable, dropped by switching away and by Clear, and kept on save.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_FEATURES", "agents,agent-slots,folders");
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        QDir().mkpath(dir.filePath("show"));
        const QJsonObject set{
            {"settings", QJsonObject{{"name", "Work"}}},
            {"pages", QJsonArray{QJsonObject{{"name", "main"},
                                             {"keys", QJsonArray{QJsonObject{{"position", 0}, {"live", "agent"},
                                                                             {"agent_slot", 1}, {"glow", true}},
                                                                 QJsonObject{{"position", 5}, {"label", "Plain"}}}}},
                                 QJsonObject{{"name", "second"},
                                             {"extra", true},
                                             {"keys", QJsonArray{QJsonObject{{"position", 1}, {"live", "agent"},
                                                                             {"agent_slot", 2}}}}}}}};
        write(dir.filePath("show/work.json"), QJsonDocument(set).toJson());
        Driver driver(fake());
        DeckModel model(&driver);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("agent-slots"), 5000);
        model.load("work");
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "work", 5000);
        QCOMPARE(model.item(0).value("agentSlot").toInt(), 1);
        QCOMPARE(model.item(5).value("agentSlot").toInt(), 0);
        // Slots 1 and 2 are taken (one on another page): the next is 3.
        model.setLive(5, "agent");
        QCOMPARE(model.item(5).value("live").toString(), QString("agent"));
        QCOMPARE(model.item(5).value("agentSlot").toInt(), 3);
        model.undo();
        QCOMPARE(model.item(5).value("live").toString(), QString());
        QCOMPARE(model.item(5).value("agentSlot").toInt(), 0);
        QVERIFY(!model.canUndo());
        model.redo();
        // Another key and a strip screen take the next ones.
        model.setLive(6, "agent");
        QCOMPARE(model.item(6).value("agentSlot").toInt(), 4);
        model.setLive(16, "agent");
        QCOMPARE(model.item(16).value("agentSlot").toInt(), 5);
        // Clamped to 1-15, one undo step each.
        model.setAgentSlot(5, 0);
        QCOMPARE(model.item(5).value("agentSlot").toInt(), 1);
        model.setAgentSlot(5, 20);
        QCOMPARE(model.item(5).value("agentSlot").toInt(), 15);
        model.setAgentSlot(5, 7);
        QCOMPARE(model.item(5).value("agentSlot").toInt(), 7);
        model.undo();
        QCOMPARE(model.item(5).value("agentSlot").toInt(), 15);
        model.redo();
        // Only an agent key has a slot.
        model.setAgentSlot(7, 4);
        QCOMPARE(model.item(7).value("agentSlot").toInt(), 0);
        // Another Shows drops the slot; coming back picks the lowest free.
        model.setLive(0, "clock");
        QCOMPARE(model.item(0).value("agentSlot").toInt(), 0);
        model.setLive(0, "agent");
        QCOMPARE(model.item(0).value("agentSlot").toInt(), 1);
        // Clear drops the slot with the screen.
        model.clearItem(6);
        QCOMPARE(model.item(6).value("live").toString(), QString());
        QCOMPARE(model.item(6).value("agentSlot").toInt(), 0);
        const QJsonObject saved = savedSet(model, dir);
        int seen = 0;
        for (const QJsonValue &k : saved.value("pages").toArray().at(0).toObject().value("keys").toArray()) {
            const QJsonObject key = k.toObject();
            if (key.value("position") == 0) {
                QCOMPARE(key, (QJsonObject{{"position", 0}, {"live", "agent"}, {"agent_slot", 1}, {"glow", true}}));
                ++seen;
            }
            if (key.value("position") == 5) {
                QCOMPARE(key, (QJsonObject{{"position", 5}, {"label", "Plain"}, {"live", "agent"},
                                           {"agent_slot", 7}}));
                ++seen;
            }
            QVERIFY(key.value("position") != 6 || !key.contains("agent_slot"));
        }
        QCOMPARE(seen, 2);
        QTest::qWait(300);
    }

    void deckAgentNeedsTheAgentSlotsFeature()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_FEATURES", "timer,agents");
        Driver driver(fake());
        DeckModel model(&driver);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("agents"), 5000);
        loadDeck(model);
        model.setLive(3, "agent");
        QCOMPARE(model.item(3).value("live").toString(), QString());
        QVERIFY(!model.canUndo());
    }

    void testDeckWarningsNeedsTheFeature()
    {
        // The warnings screen ("agent_warnings") only where the service lists
        // "agent-warnings": a key and a strip screen take it, undoably, and
        // it saves as `live`; without the feature setLive changes nothing.
        {
            QTemporaryDir dir;
            FakeEnv env;
            env.set("FAKE_FEATURES", "timer,agents,agent-slots");
            Driver driver(fake());
            DeckModel model(&driver);
            model.checkService();
            QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("agents"), 5000);
            loadDeck(model);
            model.setLive(3, "agent_warnings");
            QCOMPARE(model.item(3).value("live").toString(), QString());
            QVERIFY(!model.canUndo());
        }
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_FEATURES", "agents,agent-slots,agent-warnings,toggle-file");
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        QDir().mkpath(dir.filePath("show"));
        const QJsonObject set{{"settings", QJsonObject{{"name", "Work"}}},
                              {"pages", QJsonArray{QJsonObject{{"name", "main"},
                                                               {"keys", QJsonArray{QJsonObject{{"position", 5},
                                                                                               {"label", "Plain"}}}}}}}};
        write(dir.filePath("show/work.json"), QJsonDocument(set).toJson());
        Driver driver(fake());
        DeckModel model(&driver);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("agent-warnings"), 5000);
        model.load("work");
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "work", 5000);
        model.setLive(5, "agent_warnings");
        QCOMPARE(model.item(5).value("live").toString(), QString("agent_warnings"));
        QCOMPARE(model.item(5).value("agentSlot").toInt(), 0);
        model.undo();
        QCOMPARE(model.item(5).value("live").toString(), QString());
        model.redo();
        model.setLive(16, "agent_warnings");
        QCOMPARE(model.item(16).value("live").toString(), QString("agent_warnings"));
        const QJsonObject saved = savedSet(model, dir);
        bool seen = false;
        for (const QJsonValue &k : saved.value("pages").toArray().at(0).toObject().value("keys").toArray())
            if (k.toObject().value("position") == 5) {
                QCOMPARE(k.toObject(), (QJsonObject{{"position", 5}, {"label", "Plain"}, {"live", "agent_warnings"}}));
                seen = true;
            }
        QVERIFY(seen);
        QTest::qWait(300);
    }

    void modelSaveRoundTripsTimerAndAgents()
    {
        // A timer key and an agents key survive save and load with the
        // fields Berth does not edit.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_FEATURES", "timer,agents");
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        QDir().mkpath(dir.filePath("show"));
        const QJsonObject set{
            {"settings", QJsonObject{{"name", "Focus"}}},
            {"pages", QJsonArray{QJsonObject{{"name", "main"},
                                             {"keys", QJsonArray{QJsonObject{{"position", 0},
                                                                             {"label", "Tea"},
                                                                             {"live", "timer"},
                                                                             {"timer_seconds", 240},
                                                                             {"command", "ignored"},
                                                                             {"mystery", 7}},
                                                                 QJsonObject{{"position", 1},
                                                                             {"live", "agents"},
                                                                             {"action", "agents:next"},
                                                                             {"glow", true}},
                                                                 QJsonObject{{"position", 2}, {"label", "Other"}}}}}}}};
        write(dir.filePath("show/focus.json"), QJsonDocument(set).toJson());
        Driver driver(fake());
        DeckModel model(&driver);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("timer"), 5000);
        model.load("focus");
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "focus", 5000);
        QCOMPARE(model.item(0).value("timerSeconds").toInt(), 240);
        QCOMPARE(model.item(1).value("other").toString(), QString("agents:next"));
        model.setFace(2, "bell", "Bell", "");
        QJsonObject expected = set;
        {
            QJsonArray pages = expected.value("pages").toArray();
            QJsonObject main = pages[0].toObject();
            QJsonArray keys = main.value("keys").toArray();
            keys[2] = QJsonObject{{"position", 2}, {"label", "Bell"}, {"icon", "bell"}};
            main.insert("keys", keys);
            pages[0] = main;
            expected.insert("pages", pages);
        }
        QCOMPARE(savedSet(model, dir), expected);
    }

    void deckPadPresetNeedsPadActions()
    {
        // A service without "pad-actions" gets no Pad brightness: the preset
        // changes nothing and the library hides the pad's own actions.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_FEATURES", "folders");
        Driver driver(fake());
        DeckModel model(&driver);
        SetList list(&driver);
        ActionLibrary lib(&list);
        wireFeatures(model, lib);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("folders"), 5000);
        loadDeck(model);
        model.setKnobPreset("pad");
        QCOMPARE(model.item(103).value("action").toString(), QString("none"));
        QVERIFY(!model.canUndo());
        QVERIFY(lib.entryFor("action", "pad:brighter").isEmpty());
        lib.setQuery("pad");
        QCOMPARE(lib.rowCount(), 0);
        // Once listed, they are offered (and named) like any other action.
        lib.setFeatures({"folders", "pad-actions"});
        QCOMPARE(lib.rowCount(), 2);
        QCOMPARE(lib.entryFor("action", "pad:brighter").value("title").toString(), QString("Pad brighter"));
        model.applyAction(103, lib.entryFor("action", "pad:dimmer"));
        QCOMPARE(model.item(103).value("other").toString(), QString("pad:dimmer"));
        QCOMPARE(model.item(103).value("command").toString(), QString());
    }

    void deckOnAnOlderService()
    {
        // The service predates live screens and app icons: an installed app
        // is applied without its icon, live screens are refused, and no
        // preview asks for --live or --icon-image. Asked once only.
        QTemporaryDir dir;
        appsFixture(dir);
        QDir().mkpath(dir.filePath("root/sets/deck"));
        AppCatalog catalog({dir.filePath("data/applications")}, {dir.filePath("data/icons")}, "hicolor",
                           dir.filePath("cache"));
        loadApps(catalog);
        FakeEnv env;
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        env.set("FAKE_NO_LIVE", "1");
        Driver driver(fake(), dir.filePath("root"));
        DeckModel model(&driver);
        model.setSetsRoot(dir.filePath("root"));
        model.setAppCatalog(&catalog);
        QVERIFY(model.liveScreens());
        QSignalSpy changed(&model, &DeckModel::liveScreensChanged);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(!model.liveScreens(), 5000);
        QCOMPARE(changed.count(), 1);
        model.checkService();
        loadDeck(model);
        QSignalSpy failed(&model, &DeckModel::failed);
        model.applyAction(4, QVariantMap{{"title", "Files"}, {"icon", "monitor"}, {"color", ""}, {"kind", "command"},
                                         {"value", "uwsm-app -- org.gnome.Nautilus.desktop"},
                                         {"desktopId", "org.gnome.Nautilus.desktop"}});
        const QVariantMap item = model.item(4);
        QCOMPARE(item.value("command").toString(), QString("uwsm-app -- org.gnome.Nautilus.desktop"));
        QCOMPARE(item.value("label").toString(), QString("Files"));
        QCOMPARE(item.value("icon").toString(), QString("monitor"));
        QCOMPARE(item.value("iconImage").toString(), QString());
        QVERIFY(!QFile::exists(dir.filePath("root/sets/deck/icons/org.gnome.Nautilus.desktop.png")));
        model.setLive(5, "clock");
        QCOMPARE(model.item(5).value("live").toString(), QString());
        QSignalSpy ready(&model, &DeckModel::previewReady);
        QTRY_VERIFY_WITH_TIMEOUT(!ready.isEmpty(), 5000);
        QTest::qWait(300);
        const QStringList calls = callsLogged(dir.filePath("log"));
        QCOMPARE(calls.filter("render-key --help").size(), 1);
        QVERIFY(!calls.join('\n').contains("--icon-image"));
        QVERIFY(!calls.join('\n').contains("--live"));
        QCOMPARE(failed.count(), 0);
    }

    void modelSaveKeepsAnUnknownLive()
    {
        // A hand-written live kind Berth does not know survives a save with
        // an unrelated edit: the set written is the set read, but for it.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        QDir().mkpath(dir.filePath("show"));
        const QJsonObject set{
            {"settings", QJsonObject{{"name", "Weather"}}},
            {"pages", QJsonArray{QJsonObject{{"name", "main"},
                                             {"keys", QJsonArray{QJsonObject{{"position", 0},
                                                                             {"label", "Sky"},
                                                                             {"icon", "globe"},
                                                                             {"live", "weather"}},
                                                                 QJsonObject{{"position", 1}, {"label", "Other"}}}}}}}};
        write(dir.filePath("show/weather.json"), QJsonDocument(set).toJson());
        Driver driver(fake());
        DeckModel model(&driver);
        model.load("weather");
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "weather", 5000);
        QCOMPARE(model.item(0).value("live").toString(), QString("weather"));
        model.setFace(1, "bell", "Bell", "");
        model.save();
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        QFile out(dir.filePath("out.json"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        QJsonObject expected = set;
        {
            QJsonArray pages = expected.value("pages").toArray();
            QJsonObject main = pages[0].toObject();
            QJsonArray keys = main.value("keys").toArray();
            keys[1] = QJsonObject{{"position", 1}, {"label", "Bell"}, {"icon", "bell"}};
            main.insert("keys", keys);
            pages[0] = main;
            expected.insert("pages", pages);
        }
        QCOMPARE(QJsonDocument::fromJson(out.readAll()).object(), expected);
    }

    // --- Folders ---
    void deckMakeFolderNamesAndLinks()
    {
        // The new page is named from the key's label, unique among every
        // page name (main's too), and the key opens it: one undo step.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QCOMPARE(model->makeFolder(6), QString("Apps"));
        QCOMPARE(model->item(6).value("action").toString(), QString("folder"));
        QCOMPARE(model->item(6).value("target").toString(), QString("Apps"));
        QCOMPARE(model->item(6).value("label").toString(), QString("Apps"));
        QCOMPARE(model->makeFolder(7), QString("Apps 2"));
        // A blank key gets "Folder", and a folder face to press.
        QCOMPARE(model->makeFolder(8), QString("Folder"));
        QCOMPARE(model->item(8).value("label").toString(), QString("Folder"));
        QCOMPARE(model->item(8).value("icon").toString(), QString("folder"));
        QCOMPARE(model->item(8).value("command").toString(), QString());
        QCOMPARE(model->makeFolder(9), QString("main 2"));
        // A key that opens a folder already keeps it.
        QCOMPARE(model->makeFolder(3), QString("Tools"));
        // No folder in place of the back key, or on a strip or control.
        QCOMPARE(model->makeFolder(15), QString());
        QCOMPARE(model->makeFolder(102), QString());
        // Every edit counted: four keys and four new pages.
        QCOMPARE(model->unsavedCount(), 8);
        const QJsonObject set = savedSet(*model, dir);
        QCOMPARE(pageNames(set), (QStringList{"main", "Tools", "Deep", "Shared", "Orphan", "Apps", "Apps 2",
                                              "Folder", "main 2"}));
        QCOMPARE(set.value("pages").toArray()[5].toObject(), (QJsonObject{{"name", "Apps"}, {"keys", QJsonArray()}}));
        bool linked = false;
        for (const QJsonValue &k : set.value("pages").toArray()[0].toObject().value("keys").toArray())
            if (k.toObject().value("position").toInt() == 7)
                linked = k.toObject().value("action").toString() == "folder:Apps 2";
        QVERIFY(linked);
    }

    void deckPageNameFollowsTheOpenFolder()
    {
        // What the pad's state.json calls the page being edited, so the
        // pad mirror can tell whether the live pictures are of it.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QSignalSpy changed(model, &DeckModel::changed);
        QCOMPARE(model->pageName(), QString("main"));
        model->openFolder(3);
        QCOMPARE(model->pageName(), QString("Tools"));
        model->openFolder(2);
        QCOMPARE(model->pageName(), QString("Deep"));
        model->closeFolder();
        model->closeFolder();
        QCOMPARE(model->pageName(), QString("main"));
        QVERIFY(changed.count() >= 4);
    }

    void deckAsksBeforeAnyEditStrandsAFolder()
    {
        // Clearing the Tools key, giving it another action (library or
        // typed) or making it a timer would leave Tools (and Deep, reached
        // only through it) unreachable: each is held back and asked about.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model, "folders,pad-actions,timer");
        QScopedPointer<Driver> owner(driver);
        QSignalSpy asked(model, &DeckModel::folderLossAsked);
        const QList<std::function<void()>> edits{
            [&] { model->clearItem(3); },
            [&] { model->applyAction(3, QVariantMap{{"title", "Term"}, {"kind", "command"}, {"value", "kitty"}}); },
            [&] { model->setAction(3, "command", "kitty"); },
            [&] { model->setLive(3, "timer"); },
        };
        for (const auto &edit : edits) {
            asked.clear();
            edit();
            QCOMPARE(asked.count(), 1);
            QCOMPARE(asked.first().at(0).toInt(), 3);
            QCOMPARE(asked.first().at(1).toString(), QString("Tools"));
            // Nothing changed while asked; Cancel keeps it that way.
            QVERIFY(!model->dirty());
            QCOMPARE(model->folderOf(3), QString("Tools"));
            model->resolveFolderLoss(false);
            QVERIFY(!model->dirty());
            QVERIFY(!model->canUndo());
        }
        // An answer with nothing asked does nothing.
        model->resolveFolderLoss(true);
        QVERIFY(!model->dirty());
        // A face edit keeps the folder: nothing to ask.
        asked.clear();
        model->setFace(3, "star", "Tools", "red");
        QCOMPARE(asked.count(), 0);
        QVERIFY(model->dirty());
        model->undo();
        // Shared is still opened from inside Tools: index 5 goes without a question.
        model->clearItem(5);
        QCOMPARE(asked.count(), 0);
        QCOMPARE(model->folderOf(5), QString());
        model->undo();
    }

    void deckDeleteFolderAnswerRemovesStrandedFoldersInOneStep()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QSignalSpy asked(model, &DeckModel::folderLossAsked);
        model->applyAction(3, QVariantMap{{"title", "Term"}, {"kind", "command"}, {"value", "kitty"}});
        QCOMPARE(asked.count(), 1);
        model->resolveFolderLoss(true);
        QCOMPARE(model->item(3).value("command").toString(), QString("kitty"));
        QCOMPARE(model->item(3).value("label").toString(), QString("Term"));
        // Tools and Deep (only through Tools) go; Shared (index 5) and Orphan
        // (never reached) stay.
        QCOMPARE(pageNames(savedSet(*model, dir)), (QStringList{"main", "Shared", "Orphan"}));
        model->undo();
        QCOMPARE(model->folderOf(3), QString("Tools"));
        QVERIFY(!model->canUndo());
        QCOMPARE(pageNames(savedSet(*model, dir)), (QStringList{"main", "Tools", "Deep", "Shared", "Orphan"}));
        // Inside Tools, the Deep key losing its folder asks about Deep.
        model->openFolder(3);
        asked.clear();
        model->clearItem(2);
        QCOMPARE(asked.count(), 1);
        QCOMPARE(asked.first().at(1).toString(), QString("Deep"));
        model->resolveFolderLoss(true);
        QCOMPARE(model->folderPath(), QStringList{"Tools"});
        QCOMPARE(pageNames(savedSet(*model, dir)), (QStringList{"main", "Tools", "Shared", "Orphan"}));
    }

    void deckTimerOnAFolderKeyDropsTheFolderAction()
    {
        // A timer's press is the timer: the folder goes with a Delete answer.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model, "folders,timer");
        QScopedPointer<Driver> owner(driver);
        model->setLive(3, "timer");
        model->resolveFolderLoss(true);
        QCOMPARE(model->item(3).value("live").toString(), QString("timer"));
        QCOMPARE(model->folderOf(3), QString());
        QCOMPARE(pageNames(savedSet(*model, dir)), (QStringList{"main", "Shared", "Orphan"}));
    }

    void deckMakeFolderUndoesPageAndLinkTogether()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        model->makeFolder(6);
        QCOMPARE(model->unsavedCount(), 2);
        model->undo();
        QVERIFY(!model->canUndo());
        QVERIFY(!model->dirty());
        QCOMPARE(model->item(6).value("action").toString(), QString("none"));
        QCOMPARE(model->unsavedCount(), 0);
        model->redo();
        QCOMPARE(model->item(6).value("target").toString(), QString("Apps"));
        model->openFolder(6);
        QCOMPARE(model->folderPath(), QStringList{"Apps"});
        // Inside the new folder: nothing of it edited but what is new.
        QVERIFY(!model->isEdited(1));
        QVERIFY(!model->isEdited(15));
        QVERIFY(!model->isEdited(102));
        QCOMPARE(model->item(102).value("command").toString(), QString("pamixer -t"));
        // Undone from inside it: the folder is gone, so the pad is back on main.
        model->undo();
        QCOMPARE(model->folderPath(), QStringList());
        QCOMPARE(pageNames(savedSet(*model, dir)), (QStringList{"main", "Tools", "Deep", "Shared", "Orphan"}));
    }

    void deckFolderEditsSaveToThatPageOnly()
    {
        // Inside a folder every edit lands on its page; main and the other
        // pages, and the folder's own unknown fields, are written as read.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        model->setSelected(3);
        model->openFolder(3);
        QCOMPARE(model->folderPath(), QStringList{"Tools"});
        QCOMPARE(model->selected(), -1);
        QCOMPARE(model->item(1).value("label").toString(), QString("Saw"));
        // Strip screens the folder has no entry for show main's, edited there.
        QCOMPARE(model->item(15).value("label").toString(), QString("Shot"));
        model->setFace(4, "star", "Star", "red");
        model->setFace(1, "lock", "Saw", "");
        QVERIFY(model->isEdited(4));
        QVERIFY(!model->isEdited(5));
        QCOMPARE(model->unsavedCount(), 2);
        // A nested folder, then back up one level at a time.
        model->openFolder(2);
        QCOMPARE(model->folderPath(), (QStringList{"Tools", "Deep"}));
        QCOMPARE(model->item(1).value("label").toString(), QString("Bottom"));
        model->closeFolder();
        QCOMPARE(model->folderPath(), QStringList{"Tools"});
        QCOMPARE(model->selected(), 2);
        QCOMPARE(model->item(4).value("label").toString(), QString("Star"));

        QJsonObject expected = folderSet();
        {
            QJsonArray pages = expected.value("pages").toArray();
            QJsonObject tools = pages[1].toObject();
            QJsonArray keys = tools.value("keys").toArray();
            keys[1] = QJsonObject{{"position", 1}, {"label", "Saw"}, {"icon", "lock"}};
            keys[3] = QJsonObject{{"position", 4}, {"label", "Star"}, {"icon", "star"}, {"color", "red"},
                                  {"action", "folder:Shared"}};
            tools.insert("keys", keys);
            pages[1] = tools;
            expected.insert("pages", pages);
        }
        QCOMPARE(savedSet(*model, dir), expected);
        model->closeFolder();
        QCOMPARE(model->folderPath(), QStringList());
        QCOMPARE(model->selected(), 3);
        QCOMPARE(model->item(4).value("kind").toString(), QString("empty"));
    }

    void deckFolderBackKeyIsNotEditable()
    {
        // Inside a folder position 0 is the service's back key: never
        // selected, never edited.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        model->openFolder(3);
        model->setSelected(1);
        model->setSelected(0);
        QCOMPARE(model->selected(), 1);
        model->setFace(0, "star", "Star", "");
        model->clearItem(0);
        model->applyAction(0, QVariantMap{{"title", "Lock"}, {"icon", "lock"}, {"kind", "command"}, {"value", "x"}});
        QVERIFY(!model->canUndo());
        QVERIFY(!model->isEdited(0));
        model->closeFolder();
        model->setSelected(0);
        QCOMPARE(model->selected(), 0);
    }

    void deckDeletingAFolderKey()
    {
        // With its folder: the page goes, and the folders only it reaches
        // (Deep), never one another key still opens (Shared) or one nothing
        // reached before (Orphan). Without: the page stays. One undo step.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QCOMPARE(model->folderOf(3), QString("Tools"));
        QCOMPARE(model->folderOf(6), QString());
        model->clearItemWithFolder(3);
        QCOMPARE(model->item(3).value("kind").toString(), QString("empty"));
        QCOMPARE(pageNames(savedSet(*model, dir)), (QStringList{"main", "Shared", "Orphan"}));
        model->undo();
        QCOMPARE(model->folderOf(3), QString("Tools"));
        QCOMPARE(pageNames(savedSet(*model, dir)), (QStringList{"main", "Tools", "Deep", "Shared", "Orphan"}));
        model->clearItem(3);
        QCOMPARE(pageNames(savedSet(*model, dir)), (QStringList{"main", "Tools", "Deep", "Shared", "Orphan"}));
        model->undo();
        // Shared is opened from Tools too: deleting key 5 with it keeps it.
        model->clearItemWithFolder(5);
        QCOMPARE(pageNames(savedSet(*model, dir)), (QStringList{"main", "Tools", "Deep", "Shared", "Orphan"}));
        // A key with no folder behind it just empties.
        model->clearItemWithFolder(6);
        QCOMPARE(model->item(6).value("kind").toString(), QString("empty"));
    }

    void deckFoldersNeedTheFeature()
    {
        // A service without "folders": no new folder, no entering one, no
        // library entry; an existing folder key still says what it does.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model, "pad-actions");
        QScopedPointer<Driver> owner(driver);
        SetList list(driver);
        ActionLibrary lib(&list);
        wireFeatures(*model, lib);
        QCOMPARE(model->makeFolder(6), QString());
        QVERIFY(!model->canUndo());
        model->openFolder(3);
        QCOMPARE(model->folderPath(), QStringList());
        QCOMPARE(model->item(3).value("action").toString(), QString("folder"));
        lib.setQuery("Open folder");
        QCOMPARE(lib.rowCount(), 0);
        lib.setFeatures({"folders"});
        QCOMPARE(lib.rowCount(), 1);
        const QVariantMap entry = lib.entry(0);
        QCOMPARE(entry.value("kind").toString(), QString("folder"));
    }

    void deckLibraryOpenFolderMakesAFolder()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        SetList list(driver);
        ActionLibrary lib(&list);
        wireFeatures(*model, lib);
        lib.setQuery("Open folder");
        QCOMPARE(lib.rowCount(), 1);
        // A labelled key keeps its face; a blank one gets the entry's.
        model->applyAction(6, lib.entry(0));
        QCOMPARE(model->item(6).value("target").toString(), QString("Apps"));
        QCOMPARE(model->item(6).value("icon").toString(), QString("dot"));
        model->applyAction(12, lib.entry(0));
        QCOMPARE(model->item(12).value("target").toString(), QString("Folder"));
        QCOMPARE(model->item(12).value("icon").toString(), QString("folder"));
        QCOMPARE(model->item(12).value("color").toString(), lib.entry(0).value("color").toString());
        model->undo();
        QCOMPARE(model->item(12).value("kind").toString(), QString("empty"));
        // Not on a control.
        model->applyAction(100, lib.entry(0));
        QCOMPARE(model->item(100).value("action").toString(), QString("none"));
    }

    // --- Move, swap, cut, copy, paste ---

    // The key at `position` on page `page` of a written set, or {}.
    static QJsonObject keyIn(const QJsonObject &set, int position, int page = 0)
    {
        for (const QJsonValue &k : set.value("pages").toArray().at(page).toObject().value("keys").toArray())
            if (k.toObject().value("position").toInt() == position)
                return k.toObject();
        return {};
    }
    static QJsonObject controlIn(const QJsonObject &set, const QString &name)
    {
        for (const QJsonValue &c : set.value("controls").toArray())
            if (c.toObject().value("name").toString() == name)
                return c.toObject();
        return {};
    }
    static QJsonObject without(QJsonObject json, const QString &field)
    {
        json.remove(field);
        return json;
    }
    // A set the fake shows as `folder`, with its folder under dir/root/sets.
    static void showSet(QTemporaryDir &dir, const QString &folder, const QJsonObject &set)
    {
        QDir().mkpath(dir.filePath("show"));
        QDir().mkpath(dir.filePath("root/sets/" + folder));
        write(dir.filePath("show/" + folder + ".json"), QJsonDocument(set).toJson());
    }
    static QByteArray readAll(const QString &path)
    {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }
    static bool loadInto(DeckModel &model, const QString &folder)
    {
        model.load(folder);
        return QTest::qWaitFor([&] { return model.folder() == folder; }, 5000);
    }
    // Two keys carrying everything a key can hold, also fields Berth does
    // not model (hold_*, agent_slot, a made-up one), plus both round buttons.
    static QJsonObject fullSet()
    {
        const QJsonObject a{{"position", 0},          {"label", "Timer"},       {"icon", "clock"},
                            {"color", "red"},         {"live", "timer"},        {"timer_seconds", 600},
                            {"command", "echo tap"},  {"hold_command", "echo hold"},
                            {"mystery", QJsonObject{{"deep", QJsonArray{1, 2}}}}};
        const QJsonObject b{{"position", 1},     {"label", "Agent"},           {"live", "agent"},
                            {"agent_slot", 3},   {"action", "page:next"},      {"hold_action", "set:work"},
                            {"icon_image", "icons/b.png"}};
        return QJsonObject{
            {"settings", QJsonObject{{"name", "Full"}}},
            {"controls", QJsonArray{QJsonObject{{"name", "circle_1"}, {"command", "one"}, {"hold_command", "h1"}},
                                    QJsonObject{{"name", "circle_2"}, {"action", "set:work"}},
                                    QJsonObject{{"name", "knob_press"}, {"command", "pamixer -t"}}}},
            {"pages", QJsonArray{QJsonObject{
                          {"name", "main"},
                          {"keys", QJsonArray{a, b, QJsonObject{{"position", 15}, {"label", "One"}}}}}}}};
    }
    static void loadFull(QTemporaryDir &dir, FakeEnv &env, Driver *&driver, DeckModel *&model)
    {
        env.set("FAKE_FEATURES", "folders,timer,agents");
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        showSet(dir, "full", fullSet());
        driver = new Driver(fake(), dir.filePath("root"));
        model = new DeckModel(driver, driver);
        model->setSetsRoot(dir.filePath("root"));
        model->checkService();
        QTRY_VERIFY_WITH_TIMEOUT(!model->features().isEmpty(), 5000);
        QVERIFY(loadInto(*model, "full"));
    }

    void deckSwapExchangesEveryFieldInOneStep()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFull(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        const QJsonObject before = fullSet();
        QVERIFY(model->moveItem(0, 1));
        QVERIFY(model->canUndo());
        QJsonObject saved = savedSet(*model, dir);
        QCOMPARE(without(keyIn(saved, 0), "position"), without(keyIn(before, 1), "position"));
        QCOMPARE(without(keyIn(saved, 1), "position"), without(keyIn(before, 0), "position"));
        // One undo puts both back exactly.
        model->undo();
        QVERIFY(!model->canUndo());
        saved = savedSet(*model, dir);
        QCOMPARE(keyIn(saved, 0), keyIn(before, 0));
        QCOMPARE(keyIn(saved, 1), keyIn(before, 1));
        // The two round buttons swap with their strip screens.
        QVERIFY(model->moveItem(101, 15));
        saved = savedSet(*model, dir);
        QCOMPARE(without(controlIn(saved, "circle_2"), "name"), without(controlIn(before, "circle_1"), "name"));
        QCOMPARE(without(controlIn(saved, "circle_1"), "name"), without(controlIn(before, "circle_2"), "name"));
        QCOMPARE(keyIn(saved, 16).value("label").toString(), QString("One"));
        QVERIFY(keyIn(saved, 15).isEmpty());
        // Mixed kinds, the knob with itself, and the same key: refused.
        QVERIFY(!model->moveItem(0, 100));
        QVERIFY(!model->moveItem(102, 103));
        QVERIFY(!model->moveItem(2, 2));
        QVERIFY(!model->moveItem(0, 15));
    }

    void deckMoveOntoEmptyClearsTheSource()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFull(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QVERIFY(model->moveItem(0, 7));
        QCOMPARE(model->item(0).value("kind").toString(), QString("empty"));
        QCOMPARE(model->item(7).value("label").toString(), QString("Timer"));
        const QJsonObject saved = savedSet(*model, dir);
        QVERIFY(keyIn(saved, 0).isEmpty());
        QCOMPARE(keyIn(saved, 7).value("hold_command").toString(), QString("echo hold"));
    }

    void deckSwapWithAFolderKeySurvivesFolderTripsAndUndo()
    {
        // Review Focus 4: the folder link moves with its key, and undo/redo
        // across opening and closing the folder restores both keys exactly.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QSignalSpy asked(model, &DeckModel::folderLossAsked);
        const QVariantMap tools = model->item(3), apps = model->item(6);
        QVERIFY(model->moveItem(3, 6));
        QCOMPARE(asked.count(), 0);
        QCOMPARE(model->folderOf(6), QString("Tools"));
        QCOMPARE(model->folderOf(3), QString());
        QCOMPARE(model->item(3).value("label").toString(), QString("Apps"));
        model->openFolder(6);
        QCOMPARE(model->folderPath(), QStringList{"Tools"});
        // Undo inside the folder: it is still reached (from key 3 again).
        model->undo();
        QCOMPARE(model->folderPath(), QStringList{"Tools"});
        model->closeFolder();
        QCOMPARE(model->selected(), 3);
        QCOMPARE(model->item(3).value("target").toString(), tools.value("target").toString());
        QCOMPARE(model->item(3).value("label").toString(), tools.value("label").toString());
        QCOMPARE(model->item(6).value("label").toString(), apps.value("label").toString());
        QCOMPARE(model->item(6).value("action").toString(), QString("none"));
        QVERIFY(!model->dirty());
        model->redo();
        model->openFolder(6);
        QCOMPARE(model->folderPath(), QStringList{"Tools"});
        model->closeFolder();
        QCOMPARE(model->selected(), 6);
        model->undo();
        QVERIFY(!model->dirty());
        QCOMPARE(model->folderOf(3), QString("Tools"));
        QCOMPARE(asked.count(), 0);
    }

    void deckMoveNeverTouchesTheBackKey()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        model->openFolder(3);
        QVERIFY(!model->moveItem(1, 0));
        QVERIFY(!model->moveItem(0, 1));
        QVERIFY(!model->canUndo());
        // Inside the folder, other keys move on the folder's page.
        QVERIFY(model->moveItem(1, 5));
        QCOMPARE(model->item(5).value("label").toString(), QString("Saw"));
        const QJsonObject saved = savedSet(*model, dir);
        QCOMPARE(keyIn(saved, 5, 1).value("label").toString(), QString("Saw"));
        QCOMPARE(keyIn(saved, 0, 1).value("label").toString(), QString("Ignored"));
    }

    void deckCopyPasteInTheSameSetDuplicates()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFull(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        KeyClipboard clip;
        model->setClipboard(&clip);
        QVERIFY(!clip.hasEntry());
        QVERIFY(!model->copyItem(9));  // nothing there to copy
        QVERIFY(model->copyItem(1));
        QVERIFY(clip.hasEntry());
        QCOMPARE(clip.kind(), QString("key"));
        QCOMPARE(clip.sourceSet(), QString("full"));
        QVERIFY(!model->canUndo());
        QCOMPARE(model->pasteItem(9), QString());
        const QJsonObject saved = savedSet(*model, dir);
        QCOMPARE(without(keyIn(saved, 9), "position"), without(keyIn(saved, 1), "position"));
        QCOMPARE(keyIn(saved, 9).value("agent_slot").toInt(), 3);
        // A strip screen copies as its round button, label and all.
        QVERIFY(model->copyItem(15));
        QCOMPARE(clip.kind(), QString("round"));
        QCOMPARE(model->pasteItem(101), QString());
        QCOMPARE(model->item(16).value("label").toString(), QString("One"));
        QCOMPARE(model->item(101).value("command").toString(), QString("one"));
    }

    void deckCutThenPasteIsTwoUndoSteps()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFull(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        KeyClipboard clip;
        model->setClipboard(&clip);
        QVERIFY(model->cutItem(0));
        QCOMPARE(model->item(0).value("kind").toString(), QString("empty"));
        QCOMPARE(model->pasteItem(4), QString());
        QCOMPARE(model->item(4).value("label").toString(), QString("Timer"));
        QJsonObject saved = savedSet(*model, dir);
        QVERIFY(keyIn(saved, 0).isEmpty());
        QCOMPARE(keyIn(saved, 4).value("hold_command").toString(), QString("echo hold"));
        model->undo();
        QCOMPARE(model->item(4).value("kind").toString(), QString("empty"));
        QCOMPARE(model->item(0).value("kind").toString(), QString("empty"));
        model->undo();
        QVERIFY(!model->canUndo());
        saved = savedSet(*model, dir);
        QCOMPARE(keyIn(saved, 0), keyIn(fullSet(), 0));
        QVERIFY(keyIn(saved, 4).isEmpty());
    }

    void deckPasteIntoAnotherSetCopiesPictures()
    {
        // Review Focus 3: a clash gets a numbered name and the picture
        // already there stays as it was; equal bytes reuse the path.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFull(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QDir().mkpath(dir.filePath("root/sets/full/icons"));
        write(dir.filePath("root/sets/full/icons/b.png"), "icon B");
        const QJsonObject empty{{"settings", QJsonObject{{"name", "Empty"}}}, {"pages", QJsonArray()}};
        showSet(dir, "fresh", empty);
        showSet(dir, "clash", empty);
        showSet(dir, "same", empty);
        QDir().mkpath(dir.filePath("root/sets/clash/icons"));
        write(dir.filePath("root/sets/clash/icons/b.png"), "another B");
        write(dir.filePath("root/sets/clash/icons/b-2.png"), "yet another B");
        QDir().mkpath(dir.filePath("root/sets/same/icons"));
        write(dir.filePath("root/sets/same/icons/b.png"), "icon B");
        KeyClipboard clip;
        model->setClipboard(&clip);
        QVERIFY(model->copyItem(1));
        // Later edits to the source never reach the paste.
        write(dir.filePath("root/sets/full/icons/b.png"), "changed");

        QVERIFY(loadInto(*model, "fresh"));
        QVERIFY(clip.hasEntry());
        QCOMPARE(model->pasteItem(2), QString());
        QCOMPARE(model->item(2).value("iconImage").toString(), QString("icons/b.png"));
        QCOMPARE(readAll(dir.filePath("root/sets/fresh/icons/b.png")), QByteArray("icon B"));

        QVERIFY(loadInto(*model, "clash"));
        QCOMPARE(model->pasteItem(2), QString());
        QCOMPARE(model->item(2).value("iconImage").toString(), QString("icons/b-3.png"));
        QCOMPARE(readAll(dir.filePath("root/sets/clash/icons/b-3.png")), QByteArray("icon B"));
        QCOMPARE(readAll(dir.filePath("root/sets/clash/icons/b.png")), QByteArray("another B"));
        QCOMPARE(readAll(dir.filePath("root/sets/clash/icons/b-2.png")), QByteArray("yet another B"));
        // The save names the new picture and keeps every other field.
        const QJsonObject saved = savedSet(*model, dir);
        QCOMPARE(keyIn(saved, 2).value("icon_image").toString(), QString("icons/b-3.png"));
        QCOMPARE(keyIn(saved, 2).value("hold_action").toString(), QString("set:work"));

        QVERIFY(loadInto(*model, "same"));
        QCOMPARE(model->pasteItem(2), QString());
        QCOMPARE(model->item(2).value("iconImage").toString(), QString("icons/b.png"));
        QVERIFY(!QFile::exists(dir.filePath("root/sets/same/icons/b-2.png")));
    }

    void deckFolderKeyPastedIntoAnotherSetDropsTheFolder()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        model->setSetsRoot(dir.filePath("root"));
        KeyClipboard clip;
        model->setClipboard(&clip);
        QVERIFY(model->copyItem(3));
        // The same set keeps the link: two keys open Tools.
        QCOMPARE(model->pasteItem(12), QString());
        QCOMPARE(model->folderOf(12), QString("Tools"));
        showSet(dir, "plain", QJsonObject{{"settings", QJsonObject{{"name", "Plain"}}}, {"pages", QJsonArray()}});
        QVERIFY(loadInto(*model, "plain"));
        QCOMPARE(model->pasteItem(1), QString("The folder stays in Folders; the key was pasted without it."));
        QCOMPARE(model->item(1).value("label").toString(), QString("Tools"));
        QCOMPARE(model->item(1).value("action").toString(), QString("none"));
    }

    void deckCutFolderKeyMovesItWithItsFolder()
    {
        // Ctrl+X on a folder key asks nothing and keeps the folder: pasted
        // inside another folder of the same set, it opens that folder again.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        KeyClipboard clip;
        model->setClipboard(&clip);
        QSignalSpy asked(model, &DeckModel::folderLossAsked);
        QVERIFY(model->cutItem(3));
        QCOMPARE(asked.count(), 0);
        QCOMPARE(model->item(3).value("kind").toString(), QString("empty"));
        QVERIFY(clip.hasEntry());
        QCOMPARE(pageNames(savedSet(*model, dir)), (QStringList{"main", "Tools", "Deep", "Shared", "Orphan"}));
        model->openFolder(5);
        QCOMPARE(model->folderPath(), QStringList{"Shared"});
        QCOMPARE(model->pasteItem(2), QString());
        QCOMPARE(model->folderOf(2), QString("Tools"));
        model->openFolder(2);
        QCOMPARE(model->folderPath(), (QStringList{"Shared", "Tools"}));
        QCOMPARE(model->item(1).value("label").toString(), QString("Saw"));
        model->closeFolder();
        QCOMPARE(keyIn(savedSet(*model, dir), 2, 3).value("action").toString(), QString("folder:Tools"));
        QCOMPARE(asked.count(), 0);
        // Undo the paste, then the cut: key 3 on main opens Tools again.
        model->undo();
        model->undo();
        QVERIFY(!model->canUndo());
        while (!model->folderPath().isEmpty())
            model->closeFolder();
        QCOMPARE(model->folderOf(3), QString("Tools"));
        const QJsonObject saved = savedSet(*model, dir);
        QCOMPARE(keyIn(saved, 3), keyIn(folderSet(), 3));
        QVERIFY(keyIn(saved, 2, 3).isEmpty());
    }

    void deckPasteSaysWhenTheFolderIsGone()
    {
        // A folder key pasted in its own set after its folder went: the key
        // arrives without it, and the banner says so (never silently).
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        KeyClipboard clip;
        model->setClipboard(&clip);
        QVERIFY(model->copyItem(3));
        QSignalSpy asked(model, &DeckModel::folderLossAsked);
        model->clearItem(3);
        QCOMPARE(asked.count(), 1);
        model->resolveFolderLoss(true);
        QCOMPARE(model->pasteItem(12),
                 QString("The folder this key opened is gone; the key was pasted without it."));
        QCOMPARE(model->item(12).value("label").toString(), QString("Tools"));
        QCOMPARE(model->item(12).value("action").toString(), QString("none"));
    }

    void deckPasteIntoAnotherSetReadsAMissingPictureFromItsSet()
    {
        // No bytes on the clipboard (too big or unreadable when copied): the
        // paste reads the picture from the set it came from; failing that the
        // key goes without it and the banner says so.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFull(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        const QJsonObject empty{{"settings", QJsonObject{{"name", "Empty"}}}, {"pages", QJsonArray()}};
        showSet(dir, "fresh", empty);
        showSet(dir, "bare", empty);
        KeyClipboard clip;
        model->setClipboard(&clip);
        QVERIFY(model->copyItem(1));
        QVERIFY(!clip.pictures().contains("icons/b.png"));
        QDir().mkpath(dir.filePath("root/sets/full/icons"));
        write(dir.filePath("root/sets/full/icons/b.png"), "late B");

        QVERIFY(loadInto(*model, "fresh"));
        QCOMPARE(model->pasteItem(2), QString());
        QCOMPARE(model->item(2).value("iconImage").toString(), QString("icons/b.png"));
        QCOMPARE(readAll(dir.filePath("root/sets/fresh/icons/b.png")), QByteArray("late B"));

        QVERIFY(QFile::remove(dir.filePath("root/sets/full/icons/b.png")));
        QVERIFY(loadInto(*model, "bare"));
        QCOMPARE(model->pasteItem(2), QString("A picture could not be copied; the key was pasted without it."));
        QCOMPARE(model->item(2).value("iconImage").toString(), QString());
        const QJsonObject saved = savedSet(*model, dir);
        QVERIFY(!keyIn(saved, 2).contains("icon_image"));
        QCOMPARE(keyIn(saved, 2).value("hold_action").toString(), QString("set:work"));
    }

    void deckCopyNeverTakesAnotherSetsPicture()
    {
        // The pictures kept for one set are dropped when another loads: a
        // key in set B naming the same path as set A's picture copies none.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        QDir().mkpath(dir.filePath("root/sets/full/icons"));
        write(dir.filePath("root/sets/full/icons/b.png"), "A's B");
        loadFull(dir, env, driver, model);  // keeps A's picture on load
        QScopedPointer<Driver> owner(driver);
        showSet(dir, "other",
                QJsonObject{{"settings", QJsonObject{{"name", "Other"}}},
                            {"pages", QJsonArray{QJsonObject{
                                          {"name", "main"},
                                          {"keys", QJsonArray{QJsonObject{{"position", 1},
                                                                          {"label", "Gone"},
                                                                          {"icon_image", "icons/b.png"}}}}}}}});
        showSet(dir, "third", QJsonObject{{"settings", QJsonObject{{"name", "Third"}}}, {"pages", QJsonArray()}});
        QVERIFY(loadInto(*model, "other"));
        KeyClipboard clip;
        model->setClipboard(&clip);
        QVERIFY(model->copyItem(1));
        QVERIFY(!clip.pictures().contains("icons/b.png"));
        QVERIFY(loadInto(*model, "third"));
        QCOMPARE(model->pasteItem(4), QString("A picture could not be copied; the key was pasted without it."));
        QCOMPARE(model->item(4).value("label").toString(), QString("Gone"));
        QVERIFY(!QFile::exists(dir.filePath("root/sets/third/icons/b.png")));
    }

    void deckAgentSlotReadsLikeTheService()
    {
        // A missing or out-of-range agent_slot reads as 1, as the service
        // treats it, and counts as slot 1 when a new agent screen picks one.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_FEATURES", "agents,agent-slots,folders");
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        QDir().mkpath(dir.filePath("show"));
        const QJsonObject set{
            {"settings", QJsonObject{{"name", "Work"}}},
            {"pages", QJsonArray{QJsonObject{
                          {"name", "main"},
                          {"keys", QJsonArray{QJsonObject{{"position", 0}, {"live", "agent"}},
                                              QJsonObject{{"position", 1}, {"live", "agent"}, {"agent_slot", 20}},
                                              QJsonObject{{"position", 2}, {"live", "agent"}, {"agent_slot", "x"}},
                                              QJsonObject{{"position", 5}, {"label", "Plain"}}}}}}}};
        write(dir.filePath("show/work.json"), QJsonDocument(set).toJson());
        Driver driver(fake());
        DeckModel model(&driver);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("agent-slots"), 5000);
        model.load("work");
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "work", 5000);
        QCOMPARE(model.item(0).value("agentSlot").toInt(), 1);
        QCOMPARE(model.item(1).value("agentSlot").toInt(), 1);
        QCOMPARE(model.item(2).value("agentSlot").toInt(), 1);
        model.setLive(5, "agent");
        QCOMPARE(model.item(5).value("agentSlot").toInt(), 2);
        // Typing stays clamped: 20 becomes 15.
        model.setAgentSlot(5, 20);
        QCOMPARE(model.item(5).value("agentSlot").toInt(), 15);
    }

    // --- When held ---

    static QJsonObject holdSet()
    {
        return QJsonObject{
            {"settings", QJsonObject{{"name", "Hold"}}},
            {"controls", QJsonArray{QJsonObject{{"name", "circle_1"}, {"command", "one"}, {"hold_command", "h1"}},
                                    QJsonObject{{"name", "circle_2"}, {"action", "set:work"}},
                                    QJsonObject{{"name", "knob_press"}, {"command", "pamixer -t"}},
                                    QJsonObject{{"name", "knob_cw"}, {"command", "up"}}}},
            {"pages", QJsonArray{QJsonObject{
                          {"name", "main"},
                          {"keys", QJsonArray{QJsonObject{{"position", 0}, {"label", "Tap"}, {"command", "echo tap"},
                                                          {"hold_command", "echo hold"}, {"mystery", 7},
                                                          {"toggle_file", "~/.cache/rec.flag"}},
                                              QJsonObject{{"position", 1}, {"label", "Timer"}, {"live", "timer"}},
                                              QJsonObject{{"position", 2}, {"label", "Plain"}, {"icon", "star"},
                                                          {"hold_action", "set:work"}}}}}}}};
    }
    static void loadHold(QTemporaryDir &dir, FakeEnv &env, Driver *&driver, DeckModel *&model,
                         const QByteArray &features = "folders,timer,hold")
    {
        env.set("FAKE_FEATURES", features);
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        showSet(dir, "hold", holdSet());
        driver = new Driver(fake(), dir.filePath("root"));
        model = new DeckModel(driver, driver);
        model->setSetsRoot(dir.filePath("root"));
        model->checkService();
        QTRY_VERIFY_WITH_TIMEOUT(!model->features().isEmpty(), 5000);
        QVERIFY(loadInto(*model, "hold"));
    }

    void deckHoldIsReadAndWrittenLikeAnAction()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadHold(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QVERIFY(model->hasFeature("hold"));
        QCOMPARE(model->holdItem(0).value("action").toString(), QString("command"));
        QCOMPARE(model->holdItem(0).value("command").toString(), QString("echo hold"));
        QCOMPARE(model->holdItem(2).value("action").toString(), QString("set"));
        QCOMPARE(model->holdItem(2).value("target").toString(), QString("work"));
        QCOMPARE(model->holdItem(100).value("command").toString(), QString("h1"));
        QCOMPARE(model->holdItem(101).value("action").toString(), QString("none"));
        // The press is not touched by the hold.
        QCOMPARE(model->item(0).value("command").toString(), QString("echo tap"));
        QVERIFY(!model->canUndo());

        model->setHoldAction(0, "set", "work");
        QCOMPARE(model->holdItem(0).value("action").toString(), QString("set"));
        QCOMPARE(model->item(0).value("command").toString(), QString("echo tap"));
        QCOMPARE(model->unsavedCount(), 1);
        model->setHoldAction(0, "command", "echo again");
        model->undo();
        QCOMPARE(model->holdItem(0).value("target").toString(), QString("work"));
        model->redo();
        QCOMPARE(model->holdItem(0).value("command").toString(), QString("echo again"));
        model->setHoldAction(2, "action", "pad:brighter");
        QCOMPARE(model->holdItem(2).value("action").toString(), QString("other"));
        QCOMPARE(model->holdItem(2).value("other").toString(), QString("pad:brighter"));
        model->setHoldAction(2, "none", "");
        QCOMPARE(model->holdItem(2).value("action").toString(), QString("none"));
        // Round buttons and the knob press hold; knob turns do not.
        model->setHoldAction(101, "command", "h2");
        model->setHoldAction(102, "command", "h3");
        model->setHoldAction(103, "command", "nope");
        model->setHoldAction(104, "command", "nope");
        QCOMPARE(model->holdItem(101).value("command").toString(), QString("h2"));
        QCOMPARE(model->holdItem(102).value("command").toString(), QString("h3"));
        QCOMPARE(model->holdItem(103).value("action").toString(), QString("none"));
        QCOMPARE(model->holdItem(104).value("action").toString(), QString("none"));
        // Strips and a timer key take none.
        model->setHoldAction(15, "command", "nope");
        model->setHoldAction(1, "command", "nope");
        QCOMPARE(model->holdItem(1).value("action").toString(), QString("none"));

        const QJsonObject saved = savedSet(*model, dir);
        QCOMPARE(keyIn(saved, 0).value("hold_command").toString(), QString("echo again"));
        QVERIFY(!keyIn(saved, 0).contains("hold_action"));
        QCOMPARE(keyIn(saved, 0).value("mystery").toInt(), 7);
        QCOMPARE(keyIn(saved, 0).value("command").toString(), QString("echo tap"));
        QVERIFY(!keyIn(saved, 2).contains("hold_action"));
        QVERIFY(!keyIn(saved, 2).contains("hold_command"));
        QVERIFY(!keyIn(saved, 1).contains("hold_command"));
        QCOMPARE(controlIn(saved, "circle_2").value("hold_command").toString(), QString("h2"));
        QCOMPARE(controlIn(saved, "circle_2").value("action").toString(), QString("set:work"));
        QCOMPARE(controlIn(saved, "knob_press").value("hold_command").toString(), QString("h3"));
        QVERIFY(!controlIn(saved, "knob_cw").contains("hold_command"));
    }

    void deckHoldTakesLibraryEntriesButNeverAFolder()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadHold(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        model->applyHoldAction(0, terminalEntry());
        QCOMPARE(model->holdItem(0).value("command").toString(), QString("omarchy-launch-terminal"));
        // The key keeps its face and its press.
        QCOMPARE(model->item(0).value("label").toString(), QString("Tap"));
        QCOMPARE(model->item(0).value("command").toString(), QString("echo tap"));
        model->applyHoldAction(2, QVariantMap{{"title", "Work"}, {"kind", "set"}, {"value", "work"}});
        QCOMPARE(model->holdItem(2).value("target").toString(), QString("work"));
        // A folder entry would create a folder: refused, nothing changes.
        const int steps = model->unsavedCount();
        model->applyHoldAction(2, QVariantMap{{"title", "Folder"}, {"icon", "folder"}, {"kind", "folder"}, {"value", ""}});
        model->setHoldAction(2, "folder", "Tools");
        QCOMPARE(model->unsavedCount(), steps);
        QCOMPARE(model->holdItem(2).value("target").toString(), QString("work"));
        // A timer key and a knob turn take none.
        model->applyHoldAction(1, terminalEntry());
        model->applyHoldAction(103, terminalEntry());
        QCOMPARE(model->unsavedCount(), steps);
        // A strip index means its button.
        model->applyHoldAction(16, terminalEntry());
        QCOMPARE(model->holdItem(101).value("command").toString(), QString("omarchy-launch-terminal"));
    }

    void deckHoldIsOfferedOnlyWhenTheServiceListsIt()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadHold(dir, env, driver, model, "folders,timer");
        QScopedPointer<Driver> owner(driver);
        QVERIFY(!model->hasFeature("hold"));
        model->setHoldAction(2, "command", "x");
        model->applyHoldAction(2, terminalEntry());
        QVERIFY(!model->canUndo());
        // What the file holds is still shown, and saved untouched.
        QCOMPARE(model->holdItem(0).value("command").toString(), QString("echo hold"));
        QCOMPARE(keyIn(savedSet(*model, dir), 0).value("hold_command").toString(), QString("echo hold"));
    }

    void deckTimerDropsTheHold()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadHold(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        model->setLive(0, "timer");
        QCOMPARE(model->holdItem(0).value("action").toString(), QString("none"));
        QVERIFY(!model->holds(0));
        model->undo();
        QVERIFY(model->holds(0));
        QCOMPARE(model->holdItem(0).value("command").toString(), QString("echo hold"));
    }

    void deckClearAndCutTakeTheHoldWithThem()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadHold(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        KeyClipboard clip;
        model->setClipboard(&clip);
        model->clearItem(0);
        QCOMPARE(model->holdItem(0).value("action").toString(), QString("none"));
        QCOMPARE(model->item(0).value("action").toString(), QString("none"));
        const QJsonObject saved = savedSet(*model, dir);
        QVERIFY(!keyIn(saved, 0).contains("hold_command"));
        QVERIFY(!keyIn(saved, 0).contains("hold_action"));
        QVERIFY(!keyIn(saved, 0).contains("toggle_file"));
        model->undo();
        QCOMPARE(model->holdItem(0).value("command").toString(), QString("echo hold"));
        // A round button clears its hold as well.
        model->clearItem(100);
        QCOMPARE(model->holdItem(100).value("action").toString(), QString("none"));
        model->undo();
        // Cut: the hold rides the clipboard and leaves the source.
        QVERIFY(model->cutItem(2));
        QCOMPARE(clip.entry().value("key").toMap().value("hold_action").toString(), QString("set:work"));
        QCOMPARE(model->holdItem(2).value("action").toString(), QString("none"));
        QCOMPARE(model->pasteItem(5), QString());
        QCOMPARE(model->holdItem(5).value("target").toString(), QString("work"));
    }

    void deckPasteRefusesAnotherKind()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFull(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        KeyClipboard clip;
        model->setClipboard(&clip);
        QVERIFY(model->copyItem(0));
        QCOMPARE(model->pasteItem(100), QString("A key can only be pasted onto a key."));
        QCOMPARE(model->pasteItem(16), QString("A key can only be pasted onto a key."));
        QVERIFY(model->copyItem(100));
        QCOMPARE(model->pasteItem(3), QString("A button can only be pasted onto a button."));
        QCOMPARE(model->pasteItem(102), QString("A button can only be pasted onto a button."));
        QVERIFY(model->copyItem(103));
        QCOMPARE(clip.kind(), QString("knob"));
        QCOMPARE(model->pasteItem(101), QString("The knob can only be pasted onto the knob."));
        QVERIFY(!model->canUndo());
        QVERIFY(!model->dirty());
    }
    // About this pad: `info --json` as the service prints it, made up.
    static QJsonObject padInfoFixture()
    {
        return QJsonDocument::fromJson(R"({
            "device": {"product": "Stream Dock N1", "usb_product": "Stream Dock N1", "manufacturer": "TESTMAKER",
                       "serial": "TESTSERIAL01", "vid_pid": "5548:1002", "port": "bus 1, port 4",
                       "speed_mbps": 480, "count": 1, "firmware": "V3.TEST.01", "connected": true,
                       "connected_since": 1000000.0},
            "service": {"version": "0.1.0", "started": 900000.0},
            "pad": {"keys": 15, "screens": 3, "buttons": 2, "knob": true, "key_px": 128, "set": "Daily",
                    "page": "main", "brightness": 80, "effective_brightness": 80, "style": "slate"}})")
            .object();
    }
    static QString nbspToSpace(QString text) { return text.replace(QChar(0x00A0), ' '); }
    // The rows of sections() as name -> "value" or "value | detail", no-break
    // spaces read as spaces.
    static QMap<QString, QString> padInfoRows(const QVariantList &sections)
    {
        QMap<QString, QString> rows;
        for (const QVariant &section : sections)
            for (const QVariant &row : section.toMap().value("rows").toList()) {
                const QVariantMap r = row.toMap();
                const QString detail = r.value("detail").toString();
                rows[r.value("name").toString()] =
                    nbspToSpace(r.value("value").toString() + (detail.isEmpty() ? "" : " | " + detail));
            }
        return rows;
    }

    void padInfoFormatsDurations()
    {
        // No-break spaces keep a duration on one line; here they read as spaces.
        const auto formatDuration = [](qint64 s) { return nbspToSpace(PadInfo::formatDuration(s)); };
        QVERIFY(PadInfo::formatDuration(2 * 3600 + 14 * 60).contains(QChar(0x00A0)));
        QVERIFY(!PadInfo::formatDuration(2 * 3600 + 14 * 60).contains(' '));
        QCOMPARE(formatDuration(45), QString("45 s"));
        QCOMPARE(formatDuration(0), QString("0 s"));
        QCOMPARE(formatDuration(-5), QString("0 s"));
        QCOMPARE(formatDuration(60), QString("1 min"));
        QCOMPARE(formatDuration(3 * 60 + 59), QString("3 min"));
        QCOMPARE(formatDuration(2 * 3600 + 14 * 60 + 30), QString("2 h 14 min"));
        QCOMPARE(formatDuration(3600), QString("1 h"));
        QCOMPARE(formatDuration(86400 + 3 * 3600 + 59), QString("1 d 3 h"));
        QCOMPARE(formatDuration(2 * 86400), QString("2 d"));
    }

    void driverReadsPadInfo()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake(), "/some/root");
        QSignalSpy finished(&driver, &Driver::finished), failed(&driver, &Driver::failed);
        driver.info();
        QVERIFY(finished.wait(5000));
        QCOMPARE(failed.count(), 0);
        QCOMPARE(finished.first().at(0).toString(), QString("info"));
        const QJsonObject info = finished.first().at(1).toJsonValue().toObject();
        QCOMPARE(info.value("device").toObject().value("serial").toString(), QString("TESTSERIAL01"));
        QCOMPARE(info.value("pad").toObject().value("keys").toInt(), 15);
        QCOMPARE(callsLogged(dir.filePath("log")), QStringList{"info --root /some/root --json"});
        // A service from before the command says it is too old.
        env.set("FAKE_NO_INFO", "1");
        driver.info();
        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.first().at(0).toString(), QString("info"));
        QCOMPARE(failed.first().at(1).toString(), Driver::tooOldMessage());
    }

    void aboutBerthShowsTheVersionOfBerthVersion()
    {
        // The dialog reads padInfo.berthVersion; the window and the harness
        // build PadInfo from BERTH_VERSION, the constant `berth --version`
        // prints. It is never typed twice.
        PadInfo info(nullptr, BERTH_VERSION);
        QCOMPARE(info.berthVersion(), QString(BERTH_VERSION));
        QString printed, errors;
        QTextStream o(&printed), e(&errors);
        QCOMPARE(runCli({"--version"}, o, e), 0);
        o.flush();
        QCOMPARE(printed.trimmed(), QString("berth ") + info.berthVersion());
        // The About Berth card shows that string, translated around it.
        QFile qml(QFINDTESTDATA("../src/AboutBerthDialog.qml"));
        QVERIFY(qml.open(QIODevice::ReadOnly));
        const QString source = QString::fromUtf8(qml.readAll());
        QVERIFY(source.contains("padInfo.berthVersion"));
        QVERIFY(!source.contains(BERTH_VERSION));
    }

    void padInfoShowsTheRows()
    {
        PadInfo info(nullptr, "9.9.9");
        QCOMPARE(info.sections(0), QVariantList());
        QSignalSpy changed(&info, &PadInfo::changed);
        info.setInfo(padInfoFixture());
        QCOMPARE(changed.count(), 1);
        QVERIFY(info.loaded());
        const double now = 1000000 + 2 * 3600 + 14 * 60;
        const QVariantList sections = info.sections(now);
        QCOMPARE(sections.size(), 3);
        QCOMPARE(sections.at(0).toMap().value("title").toString(), QString("Device"));
        QCOMPARE(sections.at(1).toMap().value("title").toString(), QString("Connection"));
        QCOMPARE(sections.at(2).toMap().value("title").toString(), QString("Pad"));
        QCOMPARE(sections.at(0).toMap().value("note").toString(), QString());
        const auto rows = padInfoRows(sections);
        QCOMPARE(rows.value("name"), QString("Stream Dock N1"));
        QCOMPARE(rows.value("maker"), QString("TESTMAKER"));
        QCOMPARE(rows.value("usbId"), QString("5548:1002"));
        QCOMPARE(rows.value("serial"), QString("TESTSERIAL01"));
        QCOMPARE(rows.value("firmware"), QString("V3.TEST.01"));
        QCOMPARE(rows.value("port"), QString("bus 1, port 4"));
        QCOMPARE(rows.value("speed"), QString("480 Mbit/s"));
        QCOMPARE(rows.value("connected"), QString("Yes"));
        QVERIFY(rows.value("connectedSince").endsWith(" | Connected for 2 h 14 min"));
        QVERIFY(rows.value("started").endsWith(" | Pad program running for 1 d 6 h"));
        QCOMPARE(rows.value("berthVersion"), QString("9.9.9"));
        QCOMPARE(rows.value("serviceVersion"), QString("0.1.0"));
        QCOMPARE(rows.value("layout"), QString("15 keys, 3 small screens, 2 buttons, knob"));
        QCOMPARE(rows.value("keyPicture"), QString("128 px"));
        QCOMPARE(rows.value("set"), QString("Daily"));
        // The main page by the breadcrumb's name; another page by its own.
        QCOMPARE(rows.value("page"), QString("Main"));
        QCOMPARE(rows.value("brightness"), QString("80%"));
        QCOMPARE(rows.value("style"), QString("Slate"));
        QJsonObject inFolder = padInfoFixture();
        QJsonObject folderPad = inFolder.value("pad").toObject();
        folderPad.insert("page", "Tools");
        inFolder.insert("pad", folderPad);
        PadInfo folder(nullptr, "9.9.9");
        folder.setInfo(inFolder);
        QCOMPARE(padInfoRows(folder.sections(now)).value("page"), QString("Tools"));
        // A second later the uptime moves on without asking again.
        QVERIFY(padInfoRows(info.sections(now + 60)).value("connectedSince").endsWith("Connected for 2 h 15 min"));
    }

    void padInfoDoesNotBelieveAStoppedService()
    {
        // state.json outlives a stopped or crashed service: while it does
        // not run, it is neither connected nor started, whatever info says.
        PadInfo info(nullptr, "9.9.9");
        info.setInfo(padInfoFixture());
        QSignalSpy changed(&info, &PadInfo::changed);
        const double now = 1000000 + 2 * 3600;
        info.setServiceRunning(false);
        QCOMPARE(changed.count(), 1);
        auto rows = padInfoRows(info.sections(now));
        QCOMPARE(rows.value("connected"), QString("No"));
        QCOMPARE(rows.value("started"), QString("Not running"));
        QVERIFY(!rows.value("connectedSince").contains("Connected for"));
        info.setServiceRunning(false);
        QCOMPARE(changed.count(), 1);
        info.setServiceRunning(true);
        rows = padInfoRows(info.sections(now));
        QCOMPARE(rows.value("connected"), QString("Yes"));
        QVERIFY(rows.value("started").contains("Pad program running for"));
    }

    void padInfoFollowsTheServiceWiring()
    {
        QTemporaryDir dir;
        PadInfo info(nullptr, "9.9.9");
        LiveView live(dir.path(), inactiveService(), 50);
        wirePadInfo(live, info);
        QTRY_VERIFY(live.checked());
        QVERIFY(!info.serviceRunning());
        LiveView running(dir.path(), activeService(), 50);
        PadInfo other(nullptr, "9.9.9");
        wirePadInfo(running, other);
        QTRY_VERIFY(running.checked());
        QVERIFY(other.serviceRunning());
    }

    void padInfoSaysWhatIsMissing()
    {
        PadInfo info(nullptr, "9.9.9");
        QJsonObject all = padInfoFixture();
        QJsonObject device = all.value("device").toObject();
        device.remove("firmware");
        device.insert("serial", QJsonValue::Null);
        device.insert("count", 2);
        all.insert("device", device);
        QJsonObject pad = all.value("pad").toObject();
        pad.insert("effective_brightness", 25);
        pad.remove("knob");
        all.insert("pad", pad);
        QJsonObject service = all.value("service").toObject();
        service.insert("started", QJsonValue::Null);
        all.insert("service", service);
        info.setInfo(all);
        QVariantList sections = info.sections(1000100);
        auto rows = padInfoRows(sections);
        QCOMPARE(rows.value("firmware"), QString("Not available"));
        QCOMPARE(rows.value("serial"), QString("Not available"));
        QCOMPARE(rows.value("started"), QString("Not available"));
        QCOMPARE(rows.value("brightness"), QString("80% (now 25%)"));
        QCOMPARE(rows.value("layout"), QString("15 keys, 3 small screens, 2 buttons"));
        bool missingFlag = false;
        for (const QVariant &row : sections.at(0).toMap().value("rows").toList())
            if (row.toMap().value("name") == "firmware")
                missingFlag = row.toMap().value("missing").toBool();
        QVERIFY(missingFlag);
        QCOMPARE(sections.at(0).toMap().value("note").toString(),
                 QString("2 pads are attached. These details are for one of them."));
        QVERIFY(!info.copySerial());

        // Away: the pad is off.
        pad.insert("effective_brightness", QJsonValue::Null);
        all.insert("pad", pad);
        info.setInfo(all);
        QCOMPARE(padInfoRows(info.sections(1000100)).value("brightness"), QString("80% (off while away)"));

        // No pad on USB: the device section says so, the connection says No.
        all.insert("device", QJsonValue::Null);
        info.setInfo(all);
        sections = info.sections(1000100);
        rows = padInfoRows(sections);
        QCOMPARE(sections.at(0).toMap().value("note").toString(), QString("No pad attached"));
        QCOMPARE(sections.at(0).toMap().value("rows").toList().size(), 0);
        QCOMPARE(rows.value("connected"), QString("No"));
        QCOMPARE(rows.value("connectedSince"), QString("Not available"));
        // Not off while away when there is no pad to be off.
        QCOMPARE(rows.value("brightness"), QString("80%"));

        // Nothing known at all.
        info.setInfo(QJsonObject());
        rows = padInfoRows(info.sections(1000100));
        QCOMPARE(rows.value("layout"), QString("Not available"));
        QCOMPARE(rows.value("brightness"), QString("Not available"));
        QCOMPARE(rows.value("serviceVersion"), QString("Not available"));
        QCOMPARE(rows.value("berthVersion"), QString("9.9.9"));
    }

    void padInfoCopiesEveryRow()
    {
        PadInfo info(nullptr, "9.9.9");
        info.setInfo(padInfoFixture());
        const double now = 1000000 + 3 * 60;
        info.copy(now);
        const QStringList lines = QGuiApplication::clipboard()->text().split('\n');
        QCOMPARE(lines, info.text(now).split('\n'));
        QCOMPARE(lines.size(), 18);
        QCOMPARE(lines.at(0), QString("Name: Stream Dock N1"));
        QCOMPARE(lines.at(3), QString("Serial number: TESTSERIAL01"));
        QCOMPARE(lines.at(6), QString("Speed: 480 Mbit/s"));
        QCOMPARE(lines.at(7), QString("Connected: Yes"));
        QVERIFY(lines.at(8).startsWith("Connected since: "));
        QVERIFY(lines.at(8).endsWith(" (Connected for 3 min)"));
        QCOMPARE(lines.at(12), QString("Layout: 15 keys, 3 small screens, 2 buttons, knob"));
        QCOMPARE(lines.at(17), QString("Key style: Slate"));
        QCOMPARE(lines.at(15), QString("Page: Main"));
        for (const QString &line : lines)
            QVERIFY2(line.contains(": "), qPrintable(line));
        QVERIFY(!QGuiApplication::clipboard()->text().contains(QChar(0x00A0)));
        // The serial number alone.
        QVERIFY(info.copySerial());
        QCOMPARE(QGuiApplication::clipboard()->text(), QString("TESTSERIAL01"));
        // No pad: its note is a line of its own.
        QJsonObject all = padInfoFixture();
        all.insert("device", QJsonValue::Null);
        info.setInfo(all);
        QVERIFY(info.text(now).split('\n').contains("No pad attached"));
    }

    void padInfoRefreshesFromTheService()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake());
        PadInfo info(&driver, "9.9.9");
        QSignalSpy changed(&info, &PadInfo::changed);
        QVERIFY(!info.loaded());
        info.refresh();
        info.refresh();  // still out: not asked twice
        QVERIFY(changed.wait(5000));
        QVERIFY(info.loaded());
        QCOMPARE(info.error(), QString());
        QCOMPARE(padInfoRows(info.sections(QDateTime::currentSecsSinceEpoch())).value("serial"),
                 QString("TESTSERIAL01"));
        QVERIFY(padInfoRows(info.sections(QDateTime::currentSecsSinceEpoch())).value("connectedSince")
                    .endsWith("Connected for 2 h 14 min"));
        QCOMPARE(callsLogged(dir.filePath("log")), QStringList{"info --json"});
        // A failure is told, and the last rows stay.
        env.set("FAKE_INFO_RAW", R"({"error": "cannot read sysfs"})");
        const int revision = info.revision();
        info.refresh();
        QVERIFY(changed.wait(5000));
        QCOMPARE(info.error(), QString("cannot read sysfs"));
        QVERIFY(info.revision() > revision);
        QCOMPARE(padInfoRows(info.sections(0)).value("serial"), QString("TESTSERIAL01"));
    }

    // --- Animations ---

    // A set with an animated key (0, still face "Spin" underneath), a
    // picture (1), a face (2), a timer (3) and a timer under an animation
    // (4), on a service with `features`.
    static QJsonObject animSet()
    {
        return QJsonObject{
            {"settings", QJsonObject{{"name", "Anim"}}},
            {"pages", QJsonArray{QJsonObject{
                          {"name", "main"},
                          {"keys", QJsonArray{QJsonObject{{"position", 0}, {"label", "Spin"}, {"icon", "star"},
                                                          {"animation", "animations/spin.gif"}, {"command", "echo spin"}},
                                              QJsonObject{{"position", 1}, {"image", "images/p.png"}},
                                              QJsonObject{{"position", 2}, {"label", "Face"}, {"icon", "dot"}},
                                              QJsonObject{{"position", 3}, {"live", "timer"}},
                                              QJsonObject{{"position", 4}, {"live", "timer"},
                                                          {"animation", "animations/spin.gif"}}}}}}}};
    }
    static void loadAnim(QTemporaryDir &dir, FakeEnv &env, Driver *&driver, DeckModel *&model,
                         const QByteArray &features = "folders,timer,hold,animation")
    {
        env.set("FAKE_FEATURES", features);
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        showSet(dir, "anim", animSet());
        driver = new Driver(fake(), dir.filePath("root"));
        model = new DeckModel(driver, driver);
        model->setSetsRoot(dir.filePath("root"));
        model->checkService();
        QTRY_VERIFY_WITH_TIMEOUT(!model->features().isEmpty(), 5000);
        QVERIFY(loadInto(*model, "anim"));
    }

    void deckAnimationIsShownSetAndUndone()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadAnim(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QVERIFY(model->hasFeature("animation"));
        const QVariantMap spin = model->item(0);
        QCOMPARE(spin.value("kind").toString(), QString("animation"));
        QCOMPARE(spin.value("animation").toString(), QString("animations/spin.gif"));
        QCOMPARE(spin.value("animationUrl").toString(),
                 QUrl::fromLocalFile(dir.filePath("root/sets/anim/animations/spin.gif")).toString());
        // The still face underneath is kept and shown.
        QCOMPARE(spin.value("label").toString(), QString("Spin"));
        QCOMPARE(model->item(2).value("animation").toString(), QString());

        model->setAnimation(2, "animations/wave.mp4");
        QCOMPARE(model->item(2).value("kind").toString(), QString("animation"));
        QCOMPARE(model->item(2).value("animation").toString(), QString("animations/wave.mp4"));
        QCOMPARE(model->item(2).value("label").toString(), QString("Face"));
        QVERIFY(model->isEdited(2));
        model->undo();
        QCOMPARE(model->item(2).value("kind").toString(), QString("face"));
        QCOMPARE(model->item(2).value("animation").toString(), QString());
        model->redo();
        QCOMPARE(model->item(2).value("animation").toString(), QString("animations/wave.mp4"));
        // An empty path takes it off again, as one step.
        model->setAnimation(2, "");
        QCOMPARE(model->item(2).value("kind").toString(), QString("face"));
        model->undo();
        // Only plain "animations/<file>" paths are taken.
        const int steps = model->unsavedCount();
        model->setAnimation(2, "../../etc/passwd");
        model->setAnimation(2, "/home/someone/clip.gif");
        model->setAnimation(2, "images/p.png");
        QCOMPARE(model->unsavedCount(), steps);
        // Controls have no screen.
        model->setAnimation(100, "animations/wave.mp4");
        QCOMPARE(model->item(100).value("kind").toString(), QString("empty"));

        const QJsonObject saved = savedSet(*model, dir);
        QCOMPARE(keyIn(saved, 2).value("animation").toString(), QString("animations/wave.mp4"));
        QCOMPARE(keyIn(saved, 0).value("animation").toString(), QString("animations/spin.gif"));
        QCOMPARE(keyIn(saved, 0).value("command").toString(), QString("echo spin"));
    }

    void deckClearRemovesTheAnimation()
    {
        // Review Focus 5.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadAnim(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        model->clearItem(0);
        QCOMPARE(model->item(0).value("kind").toString(), QString("empty"));
        QCOMPARE(model->item(0).value("animation").toString(), QString());
        QVERIFY(!keyIn(savedSet(*model, dir), 0).contains("animation"));
        model->undo();
        QCOMPARE(model->item(0).value("animation").toString(), QString("animations/spin.gif"));
    }

    void deckAnimationAndPictureOrFaceReplaceEachOther()
    {
        // Review Focus 5: no stale animation once a picture or a face is chosen.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadAnim(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        // Animation -> picture.
        model->setImage(0, "images/q.png");
        QCOMPARE(model->item(0).value("kind").toString(), QString("image"));
        QCOMPARE(model->item(0).value("animation").toString(), QString());
        model->undo();
        // Animation -> face.
        model->setFace(0, "bell", "Ring", "red");
        QCOMPARE(model->item(0).value("kind").toString(), QString("face"));
        QCOMPARE(model->item(0).value("animation").toString(), QString());
        model->undo();
        // Animation -> a live screen.
        model->setLive(0, "clock");
        QCOMPARE(model->item(0).value("animation").toString(), QString());
        QCOMPARE(model->item(0).value("live").toString(), QString("clock"));
        model->undo();
        QCOMPARE(model->item(0).value("animation").toString(), QString("animations/spin.gif"));
        // Picture -> animation: the picture goes.
        model->setAnimation(1, "animations/spin.gif");
        QCOMPARE(model->item(1).value("kind").toString(), QString("animation"));
        QCOMPARE(model->item(1).value("image").toString(), QString());
        const QJsonObject saved = savedSet(*model, dir);
        QVERIFY(!keyIn(saved, 1).contains("image"));
        QVERIFY(!keyIn(saved, 0).contains("live"));
        QCOMPARE(keyIn(saved, 0).value("animation").toString(), QString("animations/spin.gif"));
    }

    void deckAnimationHidesWhatItCovers()
    {
        // An animation wins over a timer: the key is no timer key then, and a
        // library entry dropped on it takes the action, not the face.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadAnim(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QTRY_VERIFY_WITH_TIMEOUT(model->liveScreens(), 5000);
        QVERIFY(!model->holds(3));
        // Chosen on a timer key: the timer goes, and the key takes a hold.
        model->setAnimation(3, "animations/spin.gif");
        QCOMPARE(model->item(3).value("live").toString(), QString());
        QVERIFY(model->holds(3));
        model->undo();
        // Written by hand with both (key 5), the animation covers the timer.
        QCOMPARE(model->item(4).value("kind").toString(), QString("animation"));
        QVERIFY(model->holds(4));
        model->applyAction(0, terminalEntry());
        QCOMPARE(model->item(0).value("command").toString(), QString("omarchy-launch-terminal"));
        QCOMPARE(model->item(0).value("label").toString(), QString("Spin"));
        QCOMPARE(model->item(0).value("animation").toString(), QString("animations/spin.gif"));
    }

    void deckAnimationPreviewAsksForNoLiveScreenUnderIt()
    {
        // Key 5's timer is hidden by its animation: its preview is the
        // animation's first frame, not a timer.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver *driver;
        DeckModel *model;
        loadAnim(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QTRY_VERIFY_WITH_TIMEOUT(model->liveScreens(), 5000);
        auto renders = [&](int position) {
            QStringList found;
            for (const QString &line : callsLogged(dir.filePath("log")))
                if (line.startsWith("render-key") && line.contains(QRegularExpression(QString("\"position\":%1[,}]").arg(position))))
                    found << line;
            return found;
        };
        QTRY_VERIFY_WITH_TIMEOUT(!renders(4).isEmpty() && !renders(3).isEmpty(), 5000);
        for (const QString &line : renders(4))
            QVERIFY2(!line.contains("--live"), qPrintable(line));
        QVERIFY(renders(3).last().contains("--live timer"));
    }

    void deckAnimationLandsOnlyWhereItWasChosen()
    {
        // A copy finishing after the page or the set changed must not land
        // on whatever key has that number now.
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadFolders(dir, env, driver, model, "folders,animation");
        QScopedPointer<Driver> owner(driver);
        const QString main = model->editPlace();
        QVERIFY(!main.isEmpty());
        const QVariantMap mainKey = model->item(1);
        model->openFolder(3);
        QCOMPARE(model->folderPath(), QStringList{"Tools"});
        const QString tools = model->editPlace();
        QVERIFY(tools != main);
        const QVariantMap toolsKey = model->item(1);
        // Chosen on main, landing while Tools is open: dropped.
        QVERIFY(!model->setAnimationAt(main, 1, "animations/spin.gif"));
        QCOMPARE(model->item(1), toolsKey);
        QVERIFY(!model->canUndo());
        model->closeFolder();
        QCOMPARE(model->item(1), mainKey);
        // Chosen in Tools, landing back on main: dropped too.
        QVERIFY(!model->setAnimationAt(tools, 1, "animations/spin.gif"));
        QCOMPARE(model->item(1), mainKey);
        QVERIFY(!model->canUndo());
        // Where it was chosen: it lands.
        QVERIFY(model->setAnimationAt(main, 1, "animations/spin.gif"));
        QCOMPARE(model->item(1).value("animation").toString(), QString("animations/spin.gif"));
        model->openFolder(3);
        QCOMPARE(model->item(1), toolsKey);
    }

    void deckAnimationNeedsTheFeature()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadAnim(dir, env, driver, model, "folders,timer,hold");
        QScopedPointer<Driver> owner(driver);
        QVERIFY(!model->hasFeature("animation"));
        // An older service draws the still face: so does Berth.
        QCOMPARE(model->item(0).value("kind").toString(), QString("face"));
        QCOMPARE(model->item(0).value("animation").toString(), QString("animations/spin.gif"));
        model->setAnimation(2, "animations/spin.gif");
        QVERIFY(!model->canUndo());
        // Kept as it is on save.
        QCOMPARE(keyIn(savedSet(*model, dir), 0).value("animation").toString(), QString("animations/spin.gif"));
    }

    void deckPasteIntoAnotherSetCopiesTheAnimation()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadAnim(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        QDir().mkpath(dir.filePath("root/sets/anim/animations"));
        write(dir.filePath("root/sets/anim/animations/spin.gif"), "GIF89a spin");
        const QJsonObject empty{{"settings", QJsonObject{{"name", "Empty"}}}, {"pages", QJsonArray()}};
        showSet(dir, "fresh", empty);
        KeyClipboard clip;
        model->setClipboard(&clip);
        QVERIFY(model->copyItem(0));
        QVERIFY(loadInto(*model, "fresh"));
        QCOMPARE(model->pasteItem(4), QString());
        QCOMPARE(model->item(4).value("animation").toString(), QString("animations/spin.gif"));
        QCOMPARE(readAll(dir.filePath("root/sets/fresh/animations/spin.gif")), QByteArray("GIF89a spin"));
    }

    // An animation chosen through the importer, from `source`, onto key 2,
    // in the anim set with FAKE_PRUNE on; its set-relative path.
    static QString chooseAnimation(QTemporaryDir &dir, DeckModel &model, const QString &source)
    {
        AnimationImport imp;
        const QString rel = imp.import(source, dir.filePath("root/sets/anim"));
        if (rel.isEmpty() || !model.setAnimationAt(model.editPlace(), 2, rel, source))
            return {};
        return rel;
    }
    static bool saveNow(DeckModel &model)
    {
        QSignalSpy saved(&model, &DeckModel::saved);
        model.save();
        return saved.wait(5000);
    }

    void deckUndoPastSaveBringsTheAnimationBack()
    {
        // The service prunes an animation no key names: an undo past that
        // save puts the file back on the next save.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PRUNE", "1");
        Driver *driver;
        DeckModel *model;
        loadAnim(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        write(dir.filePath("Made Up.gif"), "GIF89a made-up wave");
        const QString rel = chooseAnimation(dir, *model, dir.filePath("Made Up.gif"));
        QVERIFY(!rel.isEmpty());
        const QString file = dir.filePath("root/sets/anim/" + rel);
        QVERIFY(saveNow(*model));
        QVERIFY(QFile::exists(file));
        model->clearItem(2);
        QVERIFY(saveNow(*model));
        QVERIFY(!QFile::exists(file));
        model->undo();
        QCOMPARE(model->item(2).value("animation").toString(), rel);
        QVERIFY(saveNow(*model));
        QCOMPARE(readAll(file), QByteArray("GIF89a made-up wave"));
    }

    void deckRedoPastSaveBringsTheAnimationBack()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PRUNE", "1");
        Driver *driver;
        DeckModel *model;
        loadAnim(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        write(dir.filePath("Made Up.gif"), "GIF89a made-up wave");
        const QString rel = chooseAnimation(dir, *model, dir.filePath("Made Up.gif"));
        QVERIFY(!rel.isEmpty());
        const QString file = dir.filePath("root/sets/anim/" + rel);
        QVERIFY(saveNow(*model));
        model->undo();
        QVERIFY(saveNow(*model));
        QVERIFY(!QFile::exists(file));
        model->redo();
        QCOMPARE(model->item(2).value("animation").toString(), rel);
        QVERIFY(saveNow(*model));
        QCOMPARE(readAll(file), QByteArray("GIF89a made-up wave"));
    }

    void deckPasteAfterSaveStillCarriesTheAnimation()
    {
        // Pruned by a save, brought back by an undo: a copy then still
        // carries the file into another set.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PRUNE", "1");
        Driver *driver;
        DeckModel *model;
        loadAnim(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        write(dir.filePath("Made Up.gif"), "GIF89a made-up wave");
        const QString rel = chooseAnimation(dir, *model, dir.filePath("Made Up.gif"));
        QVERIFY(!rel.isEmpty());
        QVERIFY(saveNow(*model));
        model->clearItem(2);
        QVERIFY(saveNow(*model));
        QVERIFY(!QFile::exists(dir.filePath("root/sets/anim/" + rel)));
        model->undo();
        KeyClipboard clip;
        model->setClipboard(&clip);
        QVERIFY(model->copyItem(2));
        showSet(dir, "fresh", QJsonObject{{"settings", QJsonObject{{"name", "Fresh"}}}, {"pages", QJsonArray()}});
        QVERIFY(loadInto(*model, "fresh"));
        QCOMPARE(model->pasteItem(4), QString());
        QCOMPARE(model->item(4).value("animation").toString(), rel);
        QCOMPARE(readAll(dir.filePath("root/sets/fresh/" + rel)), QByteArray("GIF89a made-up wave"));
    }

    void deckBigAnimationComesBackFromItsSource()
    {
        // Over 16 MiB the bytes are not held: the file the user chose is
        // copied again, while it is still there and still the same.
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PRUNE", "1");
        Driver *driver;
        DeckModel *model;
        loadAnim(dir, env, driver, model);
        QScopedPointer<Driver> owner(driver);
        const QString source = dir.filePath("long.webm");
        write(source, QByteArray(16 * 1024 * 1024 + 5, 'w'));
        const QString rel = chooseAnimation(dir, *model, source);
        QVERIFY(!rel.isEmpty());
        const QString file = dir.filePath("root/sets/anim/" + rel);
        QVERIFY(saveNow(*model));
        model->clearItem(2);
        QVERIFY(saveNow(*model));
        QVERIFY(!QFile::exists(file));
        model->undo();
        QVERIFY(saveNow(*model));
        QCOMPARE(readAll(file), readAll(source));
        // No temp file is left beside it.
        QCOMPARE(QDir(dir.filePath("root/sets/anim/animations")).entryList(QDir::Files | QDir::Hidden),
                 QStringList{rel.mid(11)});
        // The source changed: it is not those bytes any more, so nothing
        // is put back (rather than the wrong animation).
        model->clearItem(2);
        QVERIFY(saveNow(*model));
        QVERIFY(!QFile::exists(file));
        write(source, QByteArray(16 * 1024 * 1024 + 5, 'x'));
        model->undo();
        QVERIFY(saveNow(*model));
        QVERIFY(!QFile::exists(file));
    }

    // --- AnimationImport ---

    void animationImportCopiesIntoTheSet()
    {
        QTemporaryDir dir;
        const QString src = dir.filePath("Clip One.GIF");
        write(src, "GIF89a made-up frames");
        QDir().mkpath(dir.filePath("set"));
        const QFileInfo before(src);
        AnimationImport imp;
        const QString rel = imp.import(src, dir.filePath("set"));
        QVERIFY2(!rel.isEmpty(), qPrintable(imp.lastError()));
        QVERIFY2(rel.startsWith("animations/") && rel.endsWith(".gif"), qPrintable(rel));
        QCOMPARE(rel.size(), 11 + 16 + 4);
        QCOMPARE(readAll(dir.filePath("set/" + rel)), QByteArray("GIF89a made-up frames"));
        // The original is untouched.
        QCOMPARE(readAll(src), QByteArray("GIF89a made-up frames"));
        QCOMPARE(QFileInfo(src).lastModified(), before.lastModified());
        // The same file again: the same path; another file: another path.
        QCOMPARE(imp.import(src, dir.filePath("set")), rel);
        const QString video = dir.filePath("wave.webm");
        write(video, "webm bytes");
        const QString other = imp.import(video, dir.filePath("set"));
        QVERIFY(other.startsWith("animations/") && other.endsWith(".webm"));
        QVERIFY(other != rel);
        // No temp files left beside them.
        QCOMPARE(QDir(dir.filePath("set/animations")).entryList(QDir::Files | QDir::Hidden).size(), 2);
    }

    void animationImportRefusesTooBigAndOddFiles()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath("set"));
        AnimationImport imp;
        QSignalSpy errors(&imp, &AnimationImport::lastErrorChanged);
        // One byte over 64 MiB (sparse: nothing is really written).
        const QString big = dir.filePath("huge.mp4");
        {
            QFile f(big);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QVERIFY(f.resize(AnimationImport::MaxBytes + 1));
        }
        QCOMPARE(imp.import(big, dir.filePath("set")), QString());
        QVERIFY2(imp.lastError().contains("64 MiB"), qPrintable(imp.lastError()));
        QVERIFY(imp.lastError().contains("huge.mp4"));
        QVERIFY(!QFileInfo::exists(dir.filePath("set/animations")));
        // Exactly 64 MiB is fine.
        {
            QFile f(big);
            QVERIFY(f.open(QIODevice::ReadWrite));
            QVERIFY(f.resize(AnimationImport::MaxBytes));
        }
        QVERIFY(!imp.import(big, dir.filePath("set")).isEmpty());
        QCOMPARE(imp.lastError(), QString());
        // Not a kind of animation, not a file, nothing there, no set folder.
        write(dir.filePath("notes.txt"), "text");
        QCOMPARE(imp.import(dir.filePath("notes.txt"), dir.filePath("set")), QString());
        QVERIFY(!imp.lastError().isEmpty());
        QDir().mkpath(dir.filePath("folder.gif"));
        QCOMPARE(imp.import(dir.filePath("folder.gif"), dir.filePath("set")), QString());
        QVERIFY(!imp.lastError().isEmpty());
        QCOMPARE(imp.import(dir.filePath("missing.gif"), dir.filePath("set")), QString());
        QVERIFY(!imp.lastError().isEmpty());
        write(dir.filePath("ok.gif"), "GIF89a");
        QCOMPARE(imp.import(dir.filePath("ok.gif"), dir.filePath("no-such-set")), QString());
        QVERIFY(!imp.lastError().isEmpty());
        QVERIFY(errors.count() > 0);
    }

    void animationImportCopiesOffTheWindowThread()
    {
        // start(): the copy runs in the background; imported or importFailed
        // says how it went, with the screen and the place it was for.
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath("set"));
        const QString src = dir.filePath("wave.webm");
        write(src, QByteArray(3 * 1024 * 1024 + 17, 'w'));
        AnimationImport imp;
        QSignalSpy imported(&imp, &AnimationImport::imported);
        QSignalSpy failed(&imp, &AnimationImport::importFailed);
        QSignalSpy busy(&imp, &AnimationImport::busyChanged);
        imp.start(src, dir.filePath("set"), 7, "set\nTools");
        QVERIFY(imp.busy());
        QCOMPARE(imported.count(), 0);
        QVERIFY(imported.wait(5000));
        QVERIFY(!imp.busy());
        QCOMPARE(busy.count(), 2);
        QCOMPARE(failed.count(), 0);
        QCOMPARE(imported.at(0).at(0).toInt(), 7);
        const QString rel = imported.at(0).at(1).toString();
        QVERIFY(rel.startsWith("animations/") && rel.endsWith(".webm"));
        QCOMPARE(imported.at(0).at(2).toString(), QString("set\nTools"));
        QCOMPARE(imported.at(0).at(3).toString(), src);
        QCOMPARE(readAll(dir.filePath("set/" + rel)), readAll(src));
        // The sync path names it the same; no temp file is left behind.
        QCOMPARE(imp.import(src, dir.filePath("set")), rel);
        QCOMPARE(QDir(dir.filePath("set/animations")).entryList(QDir::Files | QDir::Hidden), QStringList{rel.mid(11)});

        // Too big: refused in the background too, nothing copied.
        const QString big = dir.filePath("huge.mp4");
        {
            QFile f(big);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QVERIFY(f.resize(AnimationImport::MaxBytes + 1));
        }
        imp.start(big, dir.filePath("set"), 2, "set");
        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.at(0).at(0).toString(),
                 QString("huge.mp4 is too big for a key: animations can be up to 64 MiB."));
        QCOMPARE(imported.count(), 1);
        QCOMPARE(QDir(dir.filePath("set/animations")).entryList(QDir::Files | QDir::Hidden).size(), 1);
    }

    void animationImportKnowsItsKinds()
    {
        AnimationImport imp;
        for (const char *name : {"a.gif", "a.WEBP", "a.png", "a.apng", "a.mp4", "a.webm", "a.mov", "a.mkv", "a.m4v",
                                 "a.avi"})
            QVERIFY2(!imp.localAnimationPath(QUrl::fromLocalFile(QString("/x/") + name)).isEmpty(), name);
        QCOMPARE(imp.localAnimationPath(QUrl::fromLocalFile("/x/a.txt")), QString());
        QCOMPARE(imp.localAnimationPath(QUrl("https://example.com/a.gif")), QString());
        QVERIFY(imp.isVideo("animations/abc.mp4"));
        QVERIFY(imp.isVideo("animations/abc.MKV"));
        QVERIFY(!imp.isVideo("animations/abc.gif"));
        QVERIFY(!imp.isVideo("animations/abc.webp"));
    }

    // --- 0.9.0: German, first start, live polling, knob, new actions ---

    // German is compiled in: a Translator on the bundled catalogs speaks it.
    void germanShipsAndLoads()
    {
        QTemporaryDir dir;
        write(dir.filePath("language"), "de\n");
        Translator translator(dir.filePath("language"));
        QCOMPARE(translator.language(), QString("de"));
        QCOMPARE(translator.translate(nullptr, "Save"), QString("Speichern"));
        QVERIFY(QFile::exists(":/i18n/de.json"));
        // The launcher entry speaks it too.
        const QString desktop = QString::fromUtf8(readAll(QFINDTESTDATA("../pkgbuild/berth.desktop")));
        QVERIFY2(desktop.contains("\nName[de]=Berth\n"), qPrintable(desktop));
        QVERIFY2(desktop.contains("\nComment[de]="), qPrintable(desktop));
    }

    // Every string the source shows (qsTr, tr, the library's titles and
    // categories) has its German, so a new string cannot ship in English.
    void germanCoversEverySourceString()
    {
        QFile catalog(":/i18n/de.json");
        QVERIFY(catalog.open(QIODevice::ReadOnly));
        const QJsonObject de = QJsonDocument::fromJson(catalog.readAll()).object();
        const QDir src(QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath());
        QVERIFY(src.exists());
        QSet<QString> strings;
        // A string literal: "...", with \" and \\ inside.
        const QString literal = QStringLiteral("\"((?:[^\"\\\\]|\\\\.)*)\"");
        const QRegularExpression call(QStringLiteral("\\b(?:qsTr|tr)\\(\\s*") + literal),
            actions(QStringLiteral("translate\\(\\s*\"actions\",\\s*") + literal);
        for (const QString &name : src.entryList({"*.qml", "*.cpp", "*.js"}, QDir::Files)) {
            const QString text = QString::fromUtf8(readAll(src.filePath(name)));
            for (const auto *re : {&call, &actions})
                for (auto it = re->globalMatch(text); it.hasNext();)
                    strings << it.next().captured(1).replace("\\\"", "\"").replace("\\n", "\n");
        }
        const QJsonArray groups = QJsonDocument::fromJson(readAll(src.filePath("actions.json"))).array();
        for (const QJsonValue &group : groups) {
            strings << group.toObject().value("category").toString();
            for (const QJsonValue &entry : group.toObject().value("entries").toArray())
                strings << entry.toObject().value("title").toString() << entry.toObject().value("help").toString();
        }
        strings.remove(QString());
        QVERIFY(strings.size() > 300);
        QStringList missing;
        for (const QString &text : std::as_const(strings))
            if (!de.contains(text))
                missing << text;
        missing.sort();
        QVERIFY2(missing.isEmpty(), qPrintable(missing.join(" | ")));
    }

    void cliPrintsVersion()
    {
        QVERIFY(isCliCommand("--version"));
        QString outText, errText;
        QTextStream out(&outText), err(&errText);
        QCOMPARE(runCli({"--version"}, out, err), 0);
        out.flush();
        QCOMPARE(outText, QString("berth 0.10.0\n"));
        QVERIFY(errText.isEmpty());
    }

    // No streamdock at all: the list says so, as its own state, not as a
    // failed call the window shows in a banner.
    void setListKnowsTheServiceIsMissing()
    {
        QTemporaryDir dir;
        Driver driver(dir.filePath("no-such-streamdock"));
        SetList sets(&driver);
        sets.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(sets.serviceMissing(), 5000);
        QVERIFY(!sets.serviceTooOld());
        QVERIFY(Driver::isServiceProblem(sets.lastError()));
        QVERIFY(Driver::isNotInstalled(sets.lastError()));
        QVERIFY(!Driver::isServiceProblem("bad set: pages"));
    }

    // Too old: the list asks the service its version once, for the message,
    // which names the oldest service Berth works with.
    void setListAsksATooOldServiceItsVersion()
    {
        FakeEnv env;
        env.set("FAKE_OLD", "1");
        env.set("FAKE_VERSION", "0.1.0");
        Driver driver(fake());
        SetList sets(&driver);
        QSignalSpy versioned(&sets, &SetList::serviceVersionChanged);
        sets.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(sets.serviceTooOld(), 5000);
        QVERIFY(!sets.serviceMissing());
        QTRY_COMPARE_WITH_TIMEOUT(sets.serviceVersion(), QString("0.1.0"), 5000);
        QCOMPARE(sets.minimumServiceVersion(), Driver::minimumServiceVersion());
        QVERIFY(!Driver::minimumServiceVersion().isEmpty());
        // A second failure asks nothing more.
        sets.refresh();
        QTest::qWait(500);
        QCOMPARE(versioned.count(), 1);
    }

    // A probe that fails (the program went away) never blanks a known version.
    void setListKeepsAKnownVersionWhenAProbeFails()
    {
        FakeEnv env;
        env.set("FAKE_VERSION", "0.6.0");
        Driver driver(fake());
        SetList sets(&driver);
        sets.refreshServiceVersion();
        QTRY_COMPARE_WITH_TIMEOUT(sets.serviceVersion(), QString("0.6.0"), 5000);
        qunsetenv("FAKE_VERSION");
        env.set("FAKE_OLD", "1");
        sets.refreshServiceVersion();
        QTest::qWait(700);
        QCOMPARE(sets.serviceVersion(), QString("0.6.0"));
    }

    void setListTooOldWithoutVersion()
    {
        FakeEnv env;
        env.set("FAKE_OLD", "1");
        Driver driver(fake());
        SetList sets(&driver);
        sets.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(sets.serviceTooOld(), 5000);
        QTest::qWait(500);
        QCOMPARE(sets.serviceVersion(), QString());
    }

    void statusSaysNotInstalledFirst()
    {
        QCOMPARE(statusFor(true, true, false, false, false, false), QString("missing"));
        QCOMPARE(statusFor(false, true, true, true, false, true), QString("tooOld"));
        StatusHelper helper;
        QCOMPARE(helper.stateFor(true, false, true, true, false, true), QString("missing"));
        QVERIFY(helper.isServiceProblem(Driver::tooOldMessage()));
        QVERIFY(helper.isServiceProblem(Driver::notInstalledMessage()));
        QVERIFY(!helper.isServiceProblem("Could not save"));
    }

    // The real default: `systemctl --user is-active` on PATH. A fake one
    // counts its runs; in 5 s LiveView asks at most once (the first check).
    void liveViewDoesNotPollSystemctl()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath("bin"));
        QDir().mkpath(dir.filePath("live"));
        const QString count = dir.filePath("count");
        write(dir.filePath("bin/systemctl"), ("#!/bin/sh\necho \"$*\" >> '" + count + "'\necho active\n").toUtf8());
        QFile::setPermissions(dir.filePath("bin/systemctl"), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        FakeEnv env;
        env.set("PATH", (dir.filePath("bin") + ":" + qEnvironmentVariable("PATH")).toUtf8());
        const QByteArray oldPath = qgetenv("PATH");
        LiveView live(dir.filePath("live"));
        QTRY_VERIFY_WITH_TIMEOUT(live.checked(), 3000);
        QVERIFY(live.serviceRunning());
        // Files change meanwhile: the watcher reads them, no systemctl.
        writeAtomic(dir.filePath("live/state.json"), R"({"set_name":"One","connected":true})");
        QTRY_COMPARE_WITH_TIMEOUT(live.setName(), QString("One"), 2000);
        QTest::qWait(5000);
        const QStringList calls = readLines(count);
        QVERIFY2(calls.size() <= 1, qPrintable(calls.join(" | ")));
        QCOMPARE(calls.value(0), QString("--user is-active streamdock"));
        Q_UNUSED(oldPath);
    }

    // The live folder does not exist yet (the service has not started): its
    // parent is watched, so the folder is noticed when it comes, without a poll.
    void liveViewNoticesTheLiveFolderAppear()
    {
        QTemporaryDir dir;
        const QString liveDir = dir.filePath("streamdock/live");
        QDir().mkpath(dir.filePath("streamdock"));
        LiveView live(liveDir, activeService(), 60000);
        QTRY_VERIFY_WITH_TIMEOUT(live.checked(), 3000);
        QCOMPARE(live.setName(), QString());
        QDir().mkpath(liveDir);
        writeAtomic(liveDir + "/state.json", R"({"set_name":"Fresh"})");
        QTRY_COMPARE_WITH_TIMEOUT(live.setName(), QString("Fresh"), 3000);
        // And it goes away and comes back (a restart that removes it).
        QDir(liveDir).removeRecursively();
        QTRY_COMPARE_WITH_TIMEOUT(live.setName(), QString(), 3000);
        QDir().mkpath(liveDir);
        writeAtomic(liveDir + "/state.json", R"({"set_name":"Again"})");
        QTRY_COMPARE_WITH_TIMEOUT(live.setName(), QString("Again"), 3000);
    }

    // Even its parent is missing (no runtime folder for streamdock yet).
    void liveViewNoticesTheParentAppear()
    {
        QTemporaryDir dir;
        const QString liveDir = dir.filePath("streamdock/live");
        LiveView live(liveDir, activeService(), 60000);
        QTRY_VERIFY_WITH_TIMEOUT(live.checked(), 3000);
        QDir().mkpath(liveDir);
        writeAtomic(liveDir + "/state.json", R"({"set_name":"Late"})");
        QTRY_COMPARE_WITH_TIMEOUT(live.setName(), QString("Late"), 3000);
    }

    // Reverse knob turn: pad.yaml's knob_reverse, through `sets pad`.
    void padSettingsChangesKnobReverse()
    {
        QTemporaryDir dir;
        FakeEnv env;
        env.set("FAKE_PAD_FILE", dir.filePath("pad.json").toUtf8());
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(fake(), dir.path());
        PadSettings pad(&driver, dir.path());
        QSignalSpy changed(&pad, &PadSettings::knobReverseChanged);
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.loaded(), 5000);
        QVERIFY(!pad.knobReverse());
        pad.setKnobReverse(true);
        QVERIFY(pad.knobReverse());
        QCOMPARE(changed.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("knob_reverse").toBool(), true, 5000);
        QVERIFY(callsLogged(dir.filePath("log")).last().contains(" --knob-reverse"));
        pad.setKnobReverse(false);
        QTRY_COMPARE_WITH_TIMEOUT(padState(dir.filePath("pad.json")).value("knob_reverse").toBool(), false, 5000);
        QVERIFY(callsLogged(dir.filePath("log")).last().contains("--no-knob-reverse"));
        // Read back from a file that says so.
        write(dir.filePath("pad.json"), R"({"brightness": 80, "style": "slate", "keepalive_seconds": 2.0, "clear_on_exit": true, "knob_reverse": true})");
        pad.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(pad.knobReverse(), 5000);
    }

    // Peek and the jump by title are offered only where the service has them.
    void libraryOffersTheNewAgentActionsByFeature()
    {
        ActionLibrary lib(nullptr);
        lib.setFeatures({"agents"});
        QVERIFY(lib.entryFor("action", "agents:peek").isEmpty());
        QVERIFY(lib.entryFor("agent", "box:title").isEmpty());
        lib.setFeatures({"agents", "agents_peek", "agent_jump_by_title"});
        QCOMPARE(lib.entryFor("action", "agents:peek").value("title").toString(), QString("Peek at agent"));
        const QVariantMap jump = lib.entryFor("agent", "box:title");
        QCOMPARE(jump.value("title").toString(), QString("Jump to agent by title"));
        QCOMPARE(jump.value("kind").toString(), QString("agent"));
        lib.setQuery("by title");
        QCOMPARE(lib.rowCount(), 1);
    }

    // agent:<machine>:<title glob> is edited as its two parts, on a service
    // that has it; elsewhere it is an action kept as it is.
    void modelEditsTheAgentJumpByTitle()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver = nullptr;
        DeckModel *model = nullptr;
        loadFolders(dir, env, driver, model, "folders,agents,hold,agents_peek,agent_jump_by_title");
        std::unique_ptr<Driver> owner(driver);
        ActionLibrary lib(nullptr);
        lib.setFeatures(model->features());
        model->applyAction(1, lib.entryFor("agent", "x"));
        QVariantMap item = model->item(1);
        QCOMPARE(item.value("action").toString(), QString("agent"));
        QCOMPARE(item.value("machine").toString(), QString());
        QCOMPARE(item.value("title").toString(), QString());
        QCOMPARE(item.value("label").toString(), QString("Jump to agent by title"));
        model->setAction(1, "agent", "box:claude*");
        item = model->item(1);
        QCOMPARE(item.value("action").toString(), QString("agent"));
        QCOMPARE(item.value("machine").toString(), QString("box"));
        QCOMPARE(item.value("title").toString(), QString("claude*"));
        QCOMPARE(item.value("command").toString(), QString());
        // The title may hold colons; the machine is up to the first.
        model->setAction(1, "agent", "box:a:b");
        QCOMPARE(model->item(1).value("title").toString(), QString("a:b"));
        model->setHoldAction(1, "agent", "pi:*");
        QCOMPARE(model->holdItem(1).value("action").toString(), QString("agent"));
        QCOMPARE(model->holdItem(1).value("machine").toString(), QString("pi"));
        model->applyAction(2, lib.entryFor("action", "agents:peek"));
        QCOMPARE(model->item(2).value("other").toString(), QString("agents:peek"));
        model->save();
        QTRY_VERIFY_WITH_TIMEOUT(!model->dirty(), 5000);
        const QJsonObject set = QJsonDocument::fromJson(readAll(dir.filePath("out.json"))).object();
        QString action, hold;
        for (const QJsonValue &key : set.value("pages").toArray()[0].toObject().value("keys").toArray())
            if (key.toObject().value("position").toInt() == 1) {
                action = key.toObject().value("action").toString();
                hold = key.toObject().value("hold_action").toString();
            }
        QCOMPARE(action, QString("agent:box:a:b"));
        QCOMPARE(hold, QString("agent:pi:*"));
    }

    void modelKeepsTheAgentJumpOnAnOlderService()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver = nullptr;
        DeckModel *model = nullptr;
        loadFolders(dir, env, driver, model, "folders,agents");
        std::unique_ptr<Driver> owner(driver);
        model->setAction(1, "agent", "box:claude*");
        QCOMPARE(model->item(1).value("action").toString(), QString("none"));
        model->setAction(1, "action", "agent:box:claude*");
        QCOMPARE(model->item(1).value("action").toString(), QString("other"));
        QCOMPARE(model->item(1).value("other").toString(), QString("agent:box:claude*"));
    }

    // --- 0.10.0: Answer agents ---

    // "Answer agents" is offered on agent keys only, and only where the
    // service has agents_answer; its help line comes with the entry.
    void libraryOffersAnswerAgentsOnAgentKeysWithTheFeature()
    {
        ActionLibrary lib(nullptr);
        auto titles = [&lib] {
            QStringList out;
            for (int row = 0; row < lib.rowCount(); ++row)
                out << lib.data(lib.index(row), ActionLibrary::TitleRole).toString();
            return out;
        };
        lib.setFeatures({"agents", "agents_peek"});
        lib.setLiveKind("agent");
        QVERIFY(lib.entryFor("action", "agents:answer").isEmpty());
        QVERIFY(!titles().contains("Answer agents"));
        lib.setFeatures({"agents", "agents_peek", "agents_answer"});
        const QVariantMap entry = lib.entryFor("action", "agents:answer");
        QCOMPARE(entry.value("title").toString(), QString("Answer agents"));
        QCOMPARE(entry.value("help").toString(),
                 QString("Shows Yes/No on the pad when this agent asks permission. Otherwise jumps to it."));
        QVERIFY(titles().contains("Answer agents"));
        // Not on a key that shows something else, or on no live screen.
        for (const QString &kind : {QString(), QString("timer"), QString("agents")}) {
            lib.setLiveKind(kind);
            QVERIFY2(!titles().contains("Answer agents"), qPrintable(kind));
            // Still known by its value, so a key holding it keeps its name.
            QCOMPARE(lib.entryFor("action", "agents:answer").value("title").toString(), QString("Answer agents"));
        }
        lib.setLiveKind("agent");
        QVERIFY(titles().contains("Answer agents"));
        QVERIFY(titles().contains("Peek at agent"));
        // Not as a hold: the pad program takes it on the press only.
        lib.setForHold(true);
        QVERIFY(!titles().contains("Answer agents"));
        QVERIFY(titles().contains("Peek at agent"));
        lib.setForHold(false);
        QVERIFY(titles().contains("Answer agents"));
    }

    // Answer agents is never set as a hold; one already in a set stays in
    // the file untouched, shown as the kept action it is.
    void modelRefusesAnswerAgentsAsAHoldAndKeepsOne()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath("show"));
        const QJsonObject set{
            {"settings", QJsonObject{{"name", "Held"}}},
            {"pages", QJsonArray{QJsonObject{
                          {"name", "main"},
                          {"keys", QJsonArray{QJsonObject{{"position", 1}, {"live", "agent"}, {"agent_slot", 1},
                                                          {"hold_action", "agents:answer"}},
                                              QJsonObject{{"position", 2}, {"live", "agent"}, {"agent_slot", 2}}}}}}}};
        write(dir.filePath("show/held.json"), QJsonDocument(set).toJson());
        FakeEnv env;
        env.set("FAKE_FEATURES", "folders,agents,agent-slots,hold,agents_answer");
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("agents_answer"), 5000);
        QVERIFY(loadInto(model, "held"));
        QCOMPARE(model.holdItem(1).value("action").toString(), QString("other"));
        QCOMPARE(model.holdItem(1).value("other").toString(), QString("agents:answer"));
        model.setHoldAction(2, "action", "agents:answer");
        QCOMPARE(model.holdItem(2).value("action").toString(), QString("none"));
        ActionLibrary lib(nullptr);
        lib.setFeatures(model.features());
        model.applyHoldAction(2, lib.entryFor("action", "agents:answer"));
        QCOMPARE(model.holdItem(2).value("action").toString(), QString("none"));
        // An edit elsewhere on that key leaves the old hold in the file.
        model.setFace(1, "star", "Edited", "red");
        model.save();
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        const QJsonObject saved = QJsonDocument::fromJson(readAll(dir.filePath("out.json"))).object();
        QJsonObject first;
        for (const QJsonValue &k : saved.value("pages").toArray()[0].toObject().value("keys").toArray())
            if (k.toObject().value("position").toInt() == 1)
                first = k.toObject();
        QCOMPARE(first.value("hold_action").toString(), QString("agents:answer"));
        QCOMPARE(first.value("label").toString(), QString("Edited"));
    }

    // agents:answer on an agent key is kept as it is read, round-trips in
    // set.yaml, and leaves with the agent screen it belonged to.
    void modelRoundTripsAnswerAgents()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath("show"));
        const QJsonObject set{
            {"settings", QJsonObject{{"name", "Answer"}}},
            {"pages", QJsonArray{QJsonObject{
                          {"name", "main"},
                          {"keys", QJsonArray{QJsonObject{{"position", 1}, {"live", "agent"}, {"agent_slot", 1},
                                                          {"action", "agents:answer"}},
                                              QJsonObject{{"position", 2}, {"live", "agent"}, {"agent_slot", 2}},
                                              QJsonObject{{"position", 3}, {"live", "agent"}, {"agent_slot", 3},
                                                          {"action", "agents:answer"}}}}}}}};
        write(dir.filePath("show/answer.json"), QJsonDocument(set).toJson());
        FakeEnv env;
        env.set("FAKE_FEATURES", "folders,agents,agent-slots,agents_answer");
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("agents_answer"), 5000);
        QVERIFY(loadInto(model, "answer"));
        QCOMPARE(model.item(1).value("other").toString(), QString("agents:answer"));
        ActionLibrary lib(nullptr);
        lib.setFeatures(model.features());
        model.applyAction(2, lib.entryFor("action", "agents:answer"));
        QCOMPARE(model.item(2).value("other").toString(), QString("agents:answer"));
        // Position 3 stops showing an agent: the answer goes with it.
        model.setLive(3, "");
        QCOMPARE(model.item(3).value("action").toString(), QString("none"));
        model.save();
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        const QJsonObject saved = QJsonDocument::fromJson(readAll(dir.filePath("out.json"))).object();
        QMap<int, QJsonObject> keys;
        for (const QJsonValue &k : saved.value("pages").toArray()[0].toObject().value("keys").toArray())
            keys.insert(k.toObject().value("position").toInt(), k.toObject());
        QCOMPARE(keys[1].value("action").toString(), QString("agents:answer"));
        QCOMPARE(keys[1].value("live").toString(), QString("agent"));
        QCOMPARE(keys[2].value("action").toString(), QString("agents:answer"));
        QVERIFY(!keys[3].contains("action"));
    }

    // Answer agents dropped on a key that shows no agent, a round button or
    // the knob is refused (it would make a dead key); an agent key takes it.
    void modelRefusesAnswerAgentsOffAnAgentKey()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath("show"));
        const QJsonObject set{
            {"settings", QJsonObject{{"name", "Drop"}}},
            {"pages", QJsonArray{QJsonObject{
                          {"name", "main"},
                          {"keys", QJsonArray{QJsonObject{{"position", 1}, {"live", "agent"}, {"agent_slot", 1}},
                                              QJsonObject{{"position", 2}, {"label", "Plain"}},
                                              QJsonObject{{"position", 3}, {"live", "clock"}}}}}}}};
        write(dir.filePath("show/drop.json"), QJsonDocument(set).toJson());
        FakeEnv env;
        env.set("FAKE_FEATURES", "folders,agents,agent-slots,agents_answer");
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        model.checkService();
        QTRY_VERIFY_WITH_TIMEOUT(model.hasFeature("agents_answer"), 5000);
        QVERIFY(loadInto(model, "drop"));
        ActionLibrary lib(nullptr);
        lib.setFeatures(model.features());
        const QVariantMap entry = lib.entryFor("action", "agents:answer");
        QVERIFY(!entry.isEmpty());
        for (const int at : {2, 3, 5}) {
            model.applyAction(at, entry);
            model.setAction(at, "action", "agents:answer");
            QVERIFY2(model.item(at).value("other").toString() != "agents:answer", qPrintable(QString::number(at)));
        }
        for (int c = PadLayout::ControlBase; c <= PadLayout::ControlBase + 4; ++c) {
            model.applyAction(c, entry);
            model.setAction(c, "action", "agents:answer");
            QVERIFY2(model.item(c).value("other").toString() != "agents:answer", qPrintable(QString::number(c)));
        }
        // The knob's strip screen stands for the knob: refused there too.
        model.applyAction(PadLayout::GridCount + 2, entry);
        QVERIFY(model.item(PadLayout::ControlBase + 2).value("other").toString() != "agents:answer");
        QVERIFY(!model.dirty());
        model.setAction(1, "action", "agents:answer");
        QCOMPARE(model.item(1).value("other").toString(), QString("agents:answer"));
    }

    // Fields Berth does not edit (only_if_app, toggle_dim) come back from a
    // save exactly as they were read.
    void modelRoundTripsOnlyIfAppAndToggleDim()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath("show"));
        const QByteArray onlyIf = R"(["foot","com.example.Term","herdr-*"])";
        const QJsonObject key{{"position", 2}, {"label", "Send"}, {"command", "wtype -k Return"},
                              {"only_if_app", QJsonDocument::fromJson(onlyIf).array()},
                              {"toggle_dim", false}, {"toggle_file", "/tmp/x"}};
        const QJsonObject set{{"settings", QJsonObject{{"name", "Keep"}}},
                              {"pages", QJsonArray{QJsonObject{{"name", "main"},
                                                                {"keys", QJsonArray{key, QJsonObject{{"position", 5}, {"label", "Other"}}}}}}}};
        write(dir.filePath("show/keep.json"), QJsonDocument(set).toJson());
        FakeEnv env;
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        env.set("FAKE_OUT", dir.filePath("out.json").toUtf8());
        Driver driver(fake());
        DeckModel model(&driver);
        QVERIFY(loadInto(model, "keep"));
        // Edits elsewhere and on the key's own face.
        model.setFace(5, "star", "Changed", "red");
        model.setFace(2, "play", "Send!", "green");
        model.save();
        QTRY_VERIFY_WITH_TIMEOUT(!model.dirty(), 5000);
        const QJsonObject saved = QJsonDocument::fromJson(readAll(dir.filePath("out.json"))).object();
        QJsonObject back;
        for (const QJsonValue &k : saved.value("pages").toArray()[0].toObject().value("keys").toArray())
            if (k.toObject().value("position").toInt() == 2)
                back = k.toObject();
        QCOMPARE(QJsonDocument(back.value("only_if_app").toArray()).toJson(QJsonDocument::Compact), onlyIf);
        QVERIFY(back.value("toggle_dim").isBool());
        QCOMPARE(back.value("toggle_dim").toBool(), false);
        QCOMPARE(back.value("toggle_file").toString(), QString("/tmp/x"));
        QCOMPARE(back.value("label").toString(), QString("Send!"));
    }

    // A first start without the program asks again, so installing it while
    // the window is open needs no restart.
    void setListRetriesUntilTheProgramIsInstalled()
    {
        QTemporaryDir dir;
        const QString program = dir.filePath("streamdock");
        Driver driver(program);
        SetList sets(&driver);
        sets.setRetryIntervals(200, 200);
        sets.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(sets.serviceMissing(), 5000);
        QVERIFY(QFile::link(fake(), program));
        QTRY_VERIFY_WITH_TIMEOUT(!sets.serviceMissing(), 5000);
        QVERIFY(sets.loaded());
        QCOMPARE(sets.count(), 1);
    }

    // Once listed, a call that cannot start (the program being replaced)
    // is that call's failure: the window is not taken over, and the list
    // is asked again a little later.
    void setListMidSessionFailureDoesNotBlock()
    {
        QTemporaryDir dir;
        const QString program = dir.filePath("streamdock");
        QVERIFY(QFile::link(fake(), program));
        FakeEnv env;
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        Driver driver(program);
        SetList sets(&driver);
        sets.setRetryIntervals(200, 300);
        sets.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(sets.loaded(), 5000);
        QVERIFY(QFile::remove(program));
        QSignalSpy errors(&sets, &SetList::error);
        sets.activate("work");
        QVERIFY(errors.wait(5000));
        QVERIFY(Driver::isNotInstalled(errors.first().first().toString()));
        QVERIFY(!sets.serviceMissing());
        QVERIFY(QFile::link(fake(), program));
        QTRY_VERIFY_WITH_TIMEOUT(callsLogged(dir.filePath("log")).count("sets list --json") >= 2, 5000);
        QTest::qWait(500);
        QVERIFY(!sets.serviceMissing());
    }

    // --- Safe saves: a set changed or deleted elsewhere is asked about ---

    // Opens "daily" from a sets root whose set.yaml the fake rewrites on
    // every write, as the real service does; the shown set comes from
    // show/daily.json.
    static void loadDaily(QTemporaryDir &dir, FakeEnv &env, Driver *&driver, DeckModel *&model,
                          const QByteArray &label = "Mine")
    {
        QDir().mkpath(dir.filePath("root/sets/daily"));
        QDir().mkpath(dir.filePath("show"));
        const QJsonObject set{{"settings", QJsonObject{{"name", "Daily"}}},
                              {"pages", QJsonArray{QJsonObject{
                                            {"name", "main"},
                                            {"keys", QJsonArray{QJsonObject{{"position", 0},
                                                                            {"label", QString::fromUtf8(label)}}}}}}}};
        write(dir.filePath("show/daily.json"), QJsonDocument(set).toJson());
        write(dir.filePath("root/sets/daily/set.yaml"), "settings:\n  name: Daily\n");
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        env.set("FAKE_WRITE_YAML", "1");
        env.set("FAKE_LOG", dir.filePath("log").toUtf8());
        const QString root = dir.filePath("root");
        driver = new Driver(fake(), root);
        model = new DeckModel(driver, driver);
        model->setSetsRoot(root);
        model->load("daily");
        QTRY_VERIFY_WITH_TIMEOUT(model->folder() == "daily", 5000);
    }
    static int writesLogged(QTemporaryDir &dir) { return callsLogged(dir.filePath("log")).filter("sets write").size(); }

    void saveAsksWhenTheSetChangedElsewhere()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadDaily(dir, env, driver, model);
        std::unique_ptr<Driver> owner(driver);
        model->setFace(1, "x", "Edit", "");
        // An agent or another editor rewrote the set meanwhile.
        write(dir.filePath("root/sets/daily/set.yaml"), "settings:\n  name: Theirs\n");
        QSignalSpy conflict(model, &DeckModel::saveConflict);
        QSignalSpy saved(model, &DeckModel::saved);
        model->save();
        QCOMPARE(conflict.count(), 1);
        QCOMPARE(conflict.first().first().toString(), QString("changed"));
        QTest::qWait(300);
        QCOMPARE(saved.count(), 0);
        QCOMPARE(writesLogged(dir), 0);
        // Cancel: nothing is written, the edits stay, and the next save asks again.
        model->resolveConflict("cancel");
        QTest::qWait(300);
        QCOMPARE(writesLogged(dir), 0);
        QVERIFY(model->dirty());
        model->save();
        QCOMPARE(conflict.count(), 2);
        // Overwrite: the edits are written over theirs.
        model->resolveConflict("overwrite");
        QVERIFY(saved.wait(5000));
        QCOMPARE(writesLogged(dir), 1);
        QVERIFY(!model->dirty());
        QVERIFY(readAll(dir.filePath("root/sets/daily/set.yaml")).contains("Edit"));
    }

    void saveConflictReloadDropsMyEdits()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadDaily(dir, env, driver, model);
        std::unique_ptr<Driver> owner(driver);
        model->setFace(0, "x", "Edit", "");
        // Theirs: what the set holds now.
        const QJsonObject theirs{{"settings", QJsonObject{{"name", "Daily"}}},
                                 {"pages", QJsonArray{QJsonObject{
                                               {"name", "main"},
                                               {"keys", QJsonArray{QJsonObject{{"position", 0}, {"label", "Theirs"}}}}}}}};
        write(dir.filePath("show/daily.json"), QJsonDocument(theirs).toJson());
        write(dir.filePath("root/sets/daily/set.yaml"), "label: Theirs\n");
        QSignalSpy conflict(model, &DeckModel::saveConflict);
        model->save();
        QCOMPARE(conflict.count(), 1);
        model->resolveConflict("reload");
        QTRY_COMPARE_WITH_TIMEOUT(model->item(0).value("label").toString(), QString("Theirs"), 5000);
        QVERIFY(!model->dirty());
        QCOMPARE(writesLogged(dir), 0);
        // What was reloaded is the new base: the next save asks nothing.
        QSignalSpy saved(model, &DeckModel::saved);
        model->setFace(0, "x", "Again", "");
        model->save();
        QVERIFY(saved.wait(5000));
        QCOMPARE(conflict.count(), 1);
    }

    // Deleted elsewhere (the service removes the whole folder): a write
    // would fail ("no such set") and nothing may be made in its place, so
    // the edits go into a set made again under the same name, pictures
    // included.
    void saveAsksWhenTheSetWasDeletedElsewhere()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadDaily(dir, env, driver, model);
        std::unique_ptr<Driver> owner(driver);
        QDir().mkpath(dir.filePath("root/sets/daily/images"));
        write(dir.filePath("root/sets/daily/images/pic.png"), "picture");
        model->setImage(1, "images/pic.png");
        QTRY_VERIFY_WITH_TIMEOUT(!model->readingImages(), 5000);
        QVERIFY(QDir(dir.filePath("root/sets/daily")).removeRecursively());
        QSignalSpy conflict(model, &DeckModel::saveConflict);
        QSignalSpy saved(model, &DeckModel::saved);
        model->save();
        QCOMPARE(conflict.count(), 1);
        QCOMPARE(conflict.first().first().toString(), QString("deleted"));
        model->resolveConflict("cancel");
        // Writing over it is refused: asked again, nothing written or made.
        model->save();
        QCOMPARE(conflict.count(), 2);
        model->resolveConflict("overwrite");
        QTest::qWait(500);
        QCOMPARE(conflict.count(), 3);
        QCOMPARE(writesLogged(dir), 0);
        QVERIFY(!QFileInfo::exists(dir.filePath("root/sets/daily")));
        // Save as a new set: made by the service, then the edits go in.
        Driver setsDriver(fake(), dir.filePath("root"));
        QSignalSpy created(&setsDriver, &Driver::finished);
        setsDriver.create("Daily", "");
        QVERIFY(created.wait(5000));
        QVERIFY(model->saveTo("daily", "Daily"));
        QVERIFY(saved.wait(5000));
        QCOMPARE(conflict.count(), 3);
        QVERIFY(!model->dirty());
        QVERIFY(readAll(dir.filePath("root/sets/daily/set.yaml")).contains("images/pic.png"));
        QCOMPARE(readAll(dir.filePath("root/sets/daily/images/pic.png")), QByteArray("picture"));
    }

    // The write waits for the pictures to be put back; a change made
    // elsewhere in that time is asked about, never written over.
    void saveChecksTheFileAgainRightBeforeWriting()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadDaily(dir, env, driver, model);
        std::unique_ptr<Driver> owner(driver);
        QSignalSpy conflict(model, &DeckModel::saveConflict);
        QSignalSpy saved(model, &DeckModel::saved);
        model->setFace(0, "x", "Mine", "");
        model->save();
        QCOMPARE(conflict.count(), 0);   // unchanged when asked
        // Lands while the pictures are being read, before the write.
        write(dir.filePath("root/sets/daily/set.yaml"), "settings:\n  name: Theirs\n");
        QTRY_COMPARE_WITH_TIMEOUT(conflict.count(), 1, 5000);
        QCOMPARE(conflict.first().first().toString(), QString("changed"));
        QTest::qWait(300);
        QCOMPARE(saved.count(), 0);
        QCOMPARE(writesLogged(dir), 0);
        QVERIFY(readAll(dir.filePath("root/sets/daily/set.yaml")).contains("Theirs"));
        QVERIFY(model->dirty());
        // Overwrite still works, once chosen.
        model->resolveConflict("overwrite");
        QVERIFY(saved.wait(5000));
        QCOMPARE(conflict.count(), 1);
        QCOMPARE(writesLogged(dir), 1);
        QVERIFY(readAll(dir.filePath("root/sets/daily/set.yaml")).contains("Mine"));
    }

    // A save queued behind another goes through the same check: a change
    // made elsewhere after the first write is asked about.
    void queuedSaveChecksForChangesElsewhere()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadDaily(dir, env, driver, model);
        std::unique_ptr<Driver> owner(driver);
        QSignalSpy conflict(model, &DeckModel::saveConflict);
        QSignalSpy saved(model, &DeckModel::saved);
        model->setFace(0, "x", "One", "");
        model->save();
        model->setFace(0, "x", "Two", "");
        model->save();                   // queued behind the first
        // Right as the first write lands, someone else rewrites the set.
        bool once = false;
        QObject::connect(model, &DeckModel::saved, model, [&] {
            if (once)
                return;
            once = true;
            write(dir.filePath("root/sets/daily/set.yaml"), "settings:\n  name: Theirs\n");
        });
        QVERIFY(saved.wait(5000));
        QTRY_COMPARE_WITH_TIMEOUT(conflict.count(), 1, 5000);
        QCOMPARE(conflict.first().first().toString(), QString("changed"));
        QTest::qWait(500);
        QCOMPARE(saved.count(), 1);
        QCOMPARE(writesLogged(dir), 1);
        QVERIFY(readAll(dir.filePath("root/sets/daily/set.yaml")).contains("Theirs"));
        QVERIFY(model->dirty());
    }

    // A jump to an agent by title is never written half-filled: the save
    // says why and writes nothing until both machine and title are there.
    void halfFilledAgentJumpIsNeverSaved()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        env.set("FAKE_FEATURES", "agents,hold,agent_jump_by_title");
        loadDaily(dir, env, driver, model);
        std::unique_ptr<Driver> owner(driver);
        model->checkService();
        QTRY_VERIFY_WITH_TIMEOUT(!model->features().isEmpty(), 5000);
        QSignalSpy failed(model, &DeckModel::failed);
        QSignalSpy saved(model, &DeckModel::saved);
        for (const QString &half : {QString(""), QString("vps:"), QString(":fix*"), QString(" : ")}) {
            model->setAction(0, "agent", half);
            model->save();
            QCOMPARE(failed.count(), 1);
            QCOMPARE(failed.first().at(0).toString(), QString("write"));
            QVERIFY(failed.first().at(1).toString().contains("machine and a title"));
            failed.clear();
        }
        // The hold too.
        model->setAction(0, "agent", "vps:fix*");
        model->setHoldAction(0, "agent", "vps:");
        model->save();
        QCOMPARE(failed.count(), 1);
        QTest::qWait(300);
        QCOMPARE(saved.count(), 0);
        QCOMPARE(writesLogged(dir), 0);
        QVERIFY(model->dirty());
        // Both filled: saved.
        model->setHoldAction(0, "agent", "vps:review*");
        model->save();
        QVERIFY(saved.wait(5000));
        QCOMPARE(failed.count(), 1);
        QCOMPARE(writesLogged(dir), 1);
        const QByteArray yaml = readAll(dir.filePath("root/sets/daily/set.yaml"));
        QVERIFY2(yaml.contains("agent:vps:fix*") && yaml.contains("agent:vps:review*"), yaml.constData());
    }

    // Nothing is put back into a set folder that is gone: an images/ left
    // there would block the folder's name.
    void restoreNeverMakesAMissingSetFolder()
    {
        QTemporaryDir dir;
        ImageKeeper keeper;
        keeper.insert("images/pic.png", "picture");
        bool done = false;
        keeper.restoreThen({"images/pic.png"}, dir.filePath("gone"), [&] { done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
        QVERIFY(!QFileInfo::exists(dir.filePath("gone")));
    }

    // Berth's own save changes the file too: that is never "elsewhere".
    void ownSavesNeverConflict()
    {
        QTemporaryDir dir;
        FakeEnv env;
        Driver *driver;
        DeckModel *model;
        loadDaily(dir, env, driver, model);
        std::unique_ptr<Driver> owner(driver);
        QSignalSpy conflict(model, &DeckModel::saveConflict);
        QSignalSpy saved(model, &DeckModel::saved);
        for (const char *label : {"One", "Two", "Three"}) {
            model->setFace(0, "x", label, "");
            model->save();
            QVERIFY(saved.wait(5000));
        }
        QCOMPARE(conflict.count(), 0);
        QCOMPARE(writesLogged(dir), 3);
    }

    // --- Undo is capped ---

    void undoAndRedoKeepAtMost200Steps()
    {
        Driver driver(fake());
        DeckModel model(&driver);
        loadDeck(model);
        for (int i = 0; i < 250; ++i)
            model.setFace(1, "x", QString::number(i), "");
        int undos = 0;
        while (model.canUndo() && undos < 1000) {
            model.undo();
            ++undos;
        }
        QCOMPARE(undos, 200);
        QCOMPARE(model.item(1).value("label").toString(), QString("49"));
        int redos = 0;
        while (model.canRedo() && redos < 1000) {
            model.redo();
            ++redos;
        }
        QCOMPARE(redos, 200);
        QCOMPARE(model.item(1).value("label").toString(), QString("249"));
    }

    // --- Pictures and animations are read off the window's thread ---

    void bigAnimationsOpenWithoutBlocking()
    {
        QTemporaryDir dir;
        QDir().mkpath(dir.filePath("root/sets/anims/animations"));
        QDir().mkpath(dir.filePath("show"));
        // 20 animations of 16 MiB each (sparse: no disk or tmpfs space),
        // on the main page and in a folder.
        QJsonArray mainKeys, folderKeys;
        for (int i = 0; i < 20; ++i) {
            const QString name = QString("animations/%1.gif").arg(i, 16, 16, QChar('0'));
            QFile file(dir.filePath("root/sets/anims/" + name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.resize(16 * 1024 * 1024));
            file.close();
            (i < 15 ? mainKeys : folderKeys).append(QJsonObject{{"position", i < 15 ? i : i - 14}, {"animation", name}});
        }
        const QJsonObject set{{"settings", QJsonObject{{"name", "Anims"}}},
                              {"pages", QJsonArray{QJsonObject{{"name", "main"}, {"keys", mainKeys}},
                                                   QJsonObject{{"name", "More"}, {"keys", folderKeys}}}}};
        write(dir.filePath("show/anims.json"), QJsonDocument(set).toJson());
        FakeEnv env;
        env.set("FAKE_SHOW_DIR", dir.filePath("show").toUtf8());
        const QString root = dir.filePath("root");
        Driver driver(fake(), root);
        DeckModel model(&driver);
        model.setSetsRoot(root);
        // A probe ticking every 5 ms: the longest gap is how long the
        // window's thread was blocked.
        QElapsedTimer clock;
        qint64 last = 0, longest = 0;
        QTimer probe;
        probe.setInterval(5);
        QObject::connect(&probe, &QTimer::timeout, [&] {
            const qint64 now = clock.elapsed();
            longest = qMax(longest, now - last);
            last = now;
        });
        bool sawReading = false;
        clock.start();
        probe.start();
        model.load("anims");
        QTRY_VERIFY_WITH_TIMEOUT(model.folder() == "anims", 5000);
        sawReading = model.readingImages();
        QTRY_VERIFY_WITH_TIMEOUT(!model.readingImages(), 30000);
        probe.stop();
        QVERIFY2(longest < 100, qPrintable(QString("blocked for %1 ms").arg(longest)));
        Q_UNUSED(sawReading);
        // They were kept all the same: a pruned one comes back on save.
        const QString first = dir.filePath("root/sets/anims/animations/0000000000000000.gif");
        QVERIFY(QFile::remove(first));
        QSignalSpy saved(&model, &DeckModel::saved);
        model.setFace(16, "x", "Edit", "");
        model.save();
        QVERIFY(saved.wait(10000));
        QCOMPARE(QFileInfo(first).size(), qint64(16 * 1024 * 1024));
    }

    // --- One window: a second `berth open` raises the first ---

    void secondInstanceRaisesTheFirst()
    {
        const QString name = QString("berth-test-%1").arg(QCoreApplication::applicationPid());
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert("BERTH_INSTANCE_HELPER", name);
        env.insert("QT_QPA_PLATFORM", "offscreen");
        QProcess first;
        first.setProcessEnvironment(env);
        first.start(QCoreApplication::applicationFilePath(), {"first"});
        QVERIFY(first.waitForStarted(5000));
        QByteArray said;
        QTRY_VERIFY_WITH_TIMEOUT((said += first.readAllStandardOutput()).contains("listening"), 10000);
        env.insert("XDG_ACTIVATION_TOKEN", "token-42");
        QProcess second;
        second.setProcessEnvironment(env);
        second.start(QCoreApplication::applicationFilePath(), {"second"});
        QVERIFY(second.waitForFinished(10000));
        QCOMPARE(second.exitStatus(), QProcess::NormalExit);
        QCOMPARE(second.exitCode(), 0);
        // The first one was asked to raise its window, with the launcher's token.
        QVERIFY(first.waitForFinished(10000));
        QCOMPARE(first.exitCode(), 0);
        said += first.readAllStandardOutput();
        QVERIFY2(said.contains("raised token-42"), said.constData());
        // With nobody listening, `open` goes on to open a window of its own.
        QProcess alone;
        alone.setProcessEnvironment(env);
        alone.start(QCoreApplication::applicationFilePath(), {"second"});
        QVERIFY(alone.waitForFinished(10000));
        QCOMPARE(alone.exitCode(), 1);
    }

    // The socket lives in the runtime dir; a window pointed at another
    // streamdock or sets root (a dev build) has its own, so it never hands
    // off to the installed window.
    void instanceSocketIsInTheRuntimeDirAndKeyedByOverrides()
    {
        QTemporaryDir runtime;
        const QString uid = QString::number(getuid());
        const QString installed = SingleInstance::nameFor(runtime.path(), {}, {});
        QCOMPARE(installed, runtime.path() + "/berth-" + uid);
        // No runtime dir: the name as before, in Qt's own place.
        QCOMPARE(SingleInstance::nameFor({}, {}, {}), "berth-" + uid);
        QCOMPARE(SingleInstance::nameFor("relative/dir", {}, {}), "berth-" + uid);
        const QString devTool = SingleInstance::nameFor(runtime.path(), "/dev/streamdock", {});
        const QString devRoot = SingleInstance::nameFor(runtime.path(), {}, "/dev/sets");
        const QString both = SingleInstance::nameFor(runtime.path(), "/dev/streamdock", "/dev/sets");
        QVERIFY(devTool.startsWith(runtime.path() + "/berth-" + uid + "-"));
        QCOMPARE(QSet<QString>({installed, devTool, devRoot, both}).size(), 4);
        QCOMPARE(SingleInstance::nameFor(runtime.path(), "/dev/streamdock", {}), devTool);   // stable
        // The installed window listens at its path; the dev one finds nobody there.
        SingleInstance first(installed);
        QVERIFY(first.listen());
        QVERIFY(QFileInfo::exists(installed));
        SingleInstance dev(devTool);
        QVERIFY(!dev.handOff());
        QVERIFY(dev.listen());
        QVERIFY(QFileInfo::exists(devTool));
    }

    // --- Theme ---

    static QStringList qmlFiles()
    {
        const QDir src(QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath());
        QStringList files;
        for (const QString &name : src.entryList({"*.qml"}, QDir::Files))
            files << src.filePath(name);
        return files;
    }

    // Corners follow the theme's rounding: no radius is a bare number.
    void radiiFollowTheTheme()
    {
        const QRegularExpression fixed(QStringLiteral("^\\s*radius:\\s*[0-9.]+\\s*$"), QRegularExpression::MultilineOption);
        QStringList found;
        for (const QString &file : qmlFiles()) {
            const QString text = QString::fromUtf8(readAll(file));
            for (auto it = fixed.globalMatch(text); it.hasNext();)
                found << QFileInfo(file).fileName() + ": " + it.next().captured(0).trimmed();
        }
        QVERIFY2(found.isEmpty(), qPrintable(found.join(" | ")));
    }

    // The palette's greys, by name, from src/greys.js.
    static QHash<QString, QString> greys()
    {
        QHash<QString, QString> out;
        const QString text = QString::fromUtf8(readAll(QFINDTESTDATA("../src/greys.js")));
        const QRegularExpression entry(QStringLiteral("var\\s+(\\w+)\\s*=\\s*\"(#[0-9a-fA-F]{6,8})\""));
        for (auto it = entry.globalMatch(text); it.hasNext();) {
            const auto m = it.next();
            out.insert(m.captured(1), m.captured(2));
        }
        return out;
    }
    static double luminance(const QColor &c)
    {
        auto channel = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * channel(c.redF()) + 0.7152 * channel(c.greenF()) + 0.0722 * channel(c.blueF());
    }

    // Every grey the window draws comes from the one palette.
    void greysComeFromThePalette()
    {
        QVERIFY(greys().size() > 10);
        const QRegularExpression hex(QStringLiteral("\"#([0-9a-fA-F]{6}|[0-9a-fA-F]{8})\""));
        QStringList found;
        for (const QString &file : qmlFiles()) {
            const QString text = QString::fromUtf8(readAll(file));
            for (auto it = hex.globalMatch(text); it.hasNext();) {
                const QString value = it.next().captured(1);
                const QColor c("#" + value.right(6));
                if (qMax(c.red(), qMax(c.green(), c.blue())) - qMin(c.red(), qMin(c.green(), c.blue())) <= 12)
                    found << QFileInfo(file).fileName() + ": #" + value;
            }
        }
        QVERIFY2(found.isEmpty(), qPrintable(found.join(" | ")));
    }

    // Text greys read at 4.5:1 or better on the window's colour.
    void paletteTextHasContrast()
    {
        const auto palette = greys();
        QVERIFY(palette.contains("window"));
        const double window = luminance(QColor(palette.value("window")));
        QStringList low;
        int texts = 0;
        for (auto it = palette.cbegin(); it != palette.cend(); ++it) {
            if (!it.key().startsWith("text"))
                continue;
            ++texts;
            const double ratio = (luminance(QColor(it.value())) + 0.05) / (window + 0.05);
            if (ratio < 4.5)
                low << QString("%1 %2 %3:1").arg(it.key(), it.value()).arg(ratio, 0, 'f', 2);
        }
        QVERIFY(texts >= 4);
        QVERIFY2(low.isEmpty(), qPrintable(low.join(" | ")));
    }
};

// The single-instance test runs this binary twice more as a stand-in for
// `berth open`: "first" listens and reports a raise, "second" hands off.
static int instanceHelper(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    const QString name = qEnvironmentVariable("BERTH_INSTANCE_HELPER");
    const QString role = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    SingleInstance instance(name);
    QTextStream out(stdout);
    if (role == "second")
        return instance.handOff(qEnvironmentVariable("XDG_ACTIVATION_TOKEN")) ? 0 : 1;
    if (!instance.listen())
        return 2;
    QObject::connect(&instance, &SingleInstance::raiseRequested, &app, [&](const QString &token) {
        out << "raised " << token << "\n";
        out.flush();
        app.quit();
    });
    out << "listening\n";
    out.flush();
    QTimer::singleShot(15000, &app, [&] { app.exit(3); });
    return app.exec();
}

int main(int argc, char *argv[])
{
    if (qEnvironmentVariableIsSet("BERTH_INSTANCE_HELPER"))
        return instanceHelper(argc, argv);
    QGuiApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    BerthTests tests;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tests, argc, argv);
}
#include "berth_tests.moc"
