// Berth edits what a Stream Dock N1 macro pad shows.

#include <QCoreApplication>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QQuickStyle>
#include <QUrl>

#include "actionlibrary.h"
#include "animationimport.h"
#include "appcatalog.h"
#include "berth_version.h"
#include "apprules.h"
#include "cli.h"
#include "deckmodel.h"
#include "driver.h"
#include "iconcatalog.h"
#include "imageimport.h"
#include "keyclipboard.h"
#include "liveview.h"
#include "padinfo.h"
#include "padsettings.h"
#include "portalfilepicker.h"
#include "setlist.h"
#include "singleinstance.h"
#include "status.h"
#include "theme.h"
#include "translator.h"
#include "wiring.h"

int main(int argc, char *argv[]) {
    // The commands need no display: pick the offscreen platform before any
    // application object exists, so they also work over ssh or in a script.
    // A plain QCoreApplication is enough, since they never draw anything.
    if (argc > 1 && isCliCommand(QString::fromLocal8Bit(argv[1]))) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        QCoreApplication cli(argc, argv);
        QCoreApplication::setApplicationName("berth");
        QStringList args = QCoreApplication::arguments();
        args.removeFirst();
        QTextStream out(stdout), err(stderr);
        const int code = runCli(args, out, err);
        out.flush();
        err.flush();
        return code;
    }

    // Anything else but `open` is a mistake, caught before a window appears.
    if (argc > 1 && QString::fromLocal8Bit(argv[1]) != "open") {
        QTextStream out(stdout), err(stderr);
        return runCli({QString::fromLocal8Bit(argv[1])}, out, err);
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("berth");
    app.setApplicationVersion(BERTH_VERSION);

    // One window per user: a Berth already open is raised instead, with
    // the launcher's activation token so the compositor lets it take focus.
    // Should listening fail, this one still opens; it just cannot be raised.
    SingleInstance instance;
    const QString token = qEnvironmentVariable("XDG_ACTIVATION_TOKEN");
    if (instance.handOff(token))
        return 0;
    if (!instance.listen() && instance.handOff(token))
        return 0;

    // Matches the window to berth.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon.
    app.setDesktopFileName("berth");
    app.setWindowIcon(QIcon::fromTheme("berth"));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    StatusHelper statusHelper;

    // Overrides for trying the window against a fake CLI and a scratch live
    // folder; unset, everything uses the real service's defaults.
    const QString program = qEnvironmentVariable("BERTH_STREAMDOCK", "streamdock");
    const QString setsRoot = qEnvironmentVariable("BERTH_SETS_ROOT");
    const QString liveDir = qEnvironmentVariable("BERTH_LIVE_DIR");

    // One Driver each: replies carry no request id, so a shared one would let
    // the list and the editor misread each other's answers.
    Driver deckDriver(program, setsRoot), setsDriver(program, setsRoot);
    Driver iconDriver(program, setsRoot), padDriver(program, setsRoot), rulesDriver(program, setsRoot);
    DeckModel deck(&deckDriver);
    deck.setSetsRoot(setsRoot);
    SetList sets(&setsDriver);
    ActionLibrary library(&sets);
    // The installed apps, listed (with their icons drawn) once the window is up.
    AppCatalog apps;
    library.setApps(&apps);
    deck.setAppCatalog(&apps);
    // Copy and paste, kept across sets for the session.
    KeyClipboard keyClipboard;
    deck.setClipboard(&keyClipboard);
    // What the service can do (live screens, app icons, its features), asked once.
    wireFeatures(deck, library);
    deck.checkService();
    IconCatalog icons(&iconDriver);
    LiveView live(liveDir);
    ImageImport::liftReaderLimit();
    ImageImport images;
    AnimationImport animations;
    PortalFilePicker picker;
    wireBerth(live, deck, sets);
    PadSettings padSettings(&padDriver, setsRoot);
    // Previews are drawn by the CLI from pad.yaml, so they are redrawn once
    // the new style is there, not as soon as it is picked.
    QObject::connect(&padSettings, &PadSettings::styleApplied, &deck, &DeckModel::rerenderPreviews);
    padSettings.refresh();
    AppRules appRules(&rulesDriver, &sets, setsRoot);
    appRules.refresh();
    // About this pad: asked only while its dialog is open.
    Driver infoDriver(program, setsRoot);
    PadInfo padInfo(&infoDriver, QCoreApplication::applicationVersion());
    wirePadInfo(live, padInfo);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &library, &ActionLibrary::retranslate);
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    QQmlContext *context = engine.rootContext();
    context->setContextProperty("translator", &translator);
    context->setContextProperty("theme", &theme);
    context->setContextProperty("statusHelper", &statusHelper);
    context->setContextProperty("live", &live);
    context->setContextProperty("deck", &deck);
    context->setContextProperty("keyClipboard", &keyClipboard);
    context->setContextProperty("sets", &sets);
    context->setContextProperty("library", &library);
    context->setContextProperty("icons", &icons);
    context->setContextProperty("appCatalog", &apps);
    context->setContextProperty("images", &images);
    context->setContextProperty("animations", &animations);
    context->setContextProperty("picker", &picker);
    context->setContextProperty("padSettings", &padSettings);
    context->setContextProperty("appRules", &appRules);
    context->setContextProperty("padInfo", &padInfo);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QObject::connect(&instance, &SingleInstance::raiseRequested, window, [window](const QString &token) {
        // Qt's Wayland plugin takes the token from the environment on
        // requestActivate and clears it again.
        if (!token.isEmpty())
            qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8());
        if (window->visibility() == QWindow::Minimized)
            window->showNormal();
        window->show();
        window->raise();
        window->requestActivate();
    });

    return app.exec();
}
