#include <cstdarg>
#include <functional>
// Offscreen harness for the Berth window: drives the real Main.qml against
// tests/fake-streamdock and a scratch live folder, and saves screenshots.
// Usage: harness <scenario> <outdir>
#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTest>
#include <QTimer>

#include "actionlibrary.h"
#include "animationimport.h"
#include "appcatalog.h"
#include "berth_version.h"
#include "apprules.h"
#include "deckmodel.h"
#include "driver.h"
#include "filepicker.h"
#include "iconcatalog.h"
#include "imageimport.h"
#include "keyclipboard.h"
#include "liveview.h"
#include "padinfo.h"
#include "padsettings.h"
#include "setlist.h"
#include "status.h"
#include "theme.h"
#include "translator.h"
#include "wiring.h"

static int g_warnings = 0;

static void handler(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    const char *kind = type == QtDebugMsg ? "debug" : type == QtInfoMsg ? "info" : type == QtWarningMsg ? "WARNING"
                     : type == QtCriticalMsg ? "CRITICAL" : "FATAL";
    if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg)
        ++g_warnings;
    fprintf(stderr, "[%s] %s: %s\n", kind, ctx.category ? ctx.category : "", qPrintable(msg));
}

class FakePicker : public FilePicker {
public:
    QString path, animationPath;
    void openImage() override
    {
        QTimer::singleShot(50, this, [this] { emit picked(path); });
    }
    void openAnimation() override
    {
        QTimer::singleShot(50, this, [this] { emit animationPicked(animationPath); });
    }
};

static const char *Names[] = {"Term", "Web", "Files", "Prev", "Play", "Next", "Night", "Bell", "Rec",
                              "Cut", "Shot", "Lock", "Mail", "Chat", "Code", "Vol", "Clock", "CPU"};

static void keyImage(const QString &path, int i, QColor bg = {}, bool plain = false)
{
    QImage img(128, 128, QImage::Format_ARGB32);
    img.fill(QColor("#101014"));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    const QColor colors[] = {"#4cc9f0", "#f72585", "#7209b7", "#3a86ff", "#06d6a0", "#ffbe0b", "#fb5607", "#8338ec"};
    QColor c = bg.isValid() ? bg : colors[i % 8];
    if (plain) {
        img.fill(c);
    } else {
        p.setBrush(c);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QRectF(34, 18, 60, 60));
        p.setPen(Qt::white);
        QFont f;
        f.setPixelSize(20);
        f.setBold(true);
        p.setFont(f);
        p.drawText(QRectF(0, 84, 128, 30), Qt::AlignCenter, Names[i % 18]);
    }
    p.end();
    img.save(path, "PNG");
}

// A stand-in for the service's icon preview: a white glyph on the slate
// style's near-black face, as `streamdock render-key` draws one.
static QImage iconPicture(const QString &name)
{
    QImage img(128, 128, QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#0b0b0d"));
    p.drawRoundedRect(QRectF(0, 0, 128, 128), 20, 20);
    QPen pen(Qt::white, 9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    auto tri = [&](qreal x, qreal w) {
        p.setBrush(Qt::white);
        p.drawPolygon(QPolygonF{{x, 40}, {x + w, 64}, {x, 88}});
        p.setBrush(Qt::NoBrush);
    };
    if (name == "terminal") {
        p.drawPolyline(QPolygonF{{34, 44}, {56, 64}, {34, 84}});
        p.drawLine(QPointF(64, 86), QPointF(94, 86));
    } else if (name == "globe") {
        p.drawEllipse(QPointF(64, 64), 32, 32);
        p.drawEllipse(QPointF(64, 64), 13, 32);
        p.drawLine(QPointF(32, 64), QPointF(96, 64));
    } else if (name == "folder") {
        p.drawPolygon(QPolygonF{{30, 42}, {54, 42}, {62, 50}, {98, 50}, {98, 88}, {30, 88}});
    } else if (name == "play") {
        tri(48, 38);
    } else if (name == "next") {
        tri(38, 34);
        p.drawLine(QPointF(86, 42), QPointF(86, 86));
    } else if (name == "prev") {
        p.setBrush(Qt::white);
        p.drawPolygon(QPolygonF{{90, 40}, {56, 64}, {90, 88}});
        p.drawLine(QPointF(42, 42), QPointF(42, 86));
    } else if (name == "plus" || name == "minus") {
        p.drawLine(QPointF(40, 64), QPointF(88, 64));
        if (name == "plus")
            p.drawLine(QPointF(64, 40), QPointF(64, 88));
    } else if (name == "mute") {
        p.setBrush(Qt::white);
        p.drawPolygon(QPolygonF{{32, 54}, {46, 54}, {62, 40}, {62, 88}, {46, 74}, {32, 74}});
        p.drawLine(QPointF(76, 52), QPointF(96, 76));
        p.drawLine(QPointF(96, 52), QPointF(76, 76));
    } else if (name == "bell") {
        p.drawArc(QRectF(42, 36, 44, 44), 0, 180 * 16);
        p.drawPolyline(QPolygonF{{42, 58}, {40, 80}, {88, 80}, {86, 58}});
        p.drawPoint(QPointF(64, 92));
    } else if (name == "moon") {
        QPainterPath moon;
        moon.addEllipse(QPointF(64, 64), 30, 30);
        QPainterPath bite;
        bite.addEllipse(QPointF(80, 52), 26, 26);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawPath(moon.subtracted(bite));
    } else if (name == "lock") {
        p.drawArc(QRectF(46, 32, 36, 40), 0, 180 * 16);
        p.drawLine(QPointF(46, 52), QPointF(46, 58));
        p.drawLine(QPointF(82, 52), QPointF(82, 58));
        p.setBrush(Qt::white);
        p.drawRoundedRect(QRectF(38, 58, 52, 36), 6, 6);
    } else if (name == "record") {
        p.drawEllipse(QPointF(64, 64), 30, 30);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(64, 64), 15, 15);
    } else if (name == "crop") {
        p.drawPolyline(QPolygonF{{44, 30}, {44, 84}, {98, 84}});
        p.drawPolyline(QPolygonF{{30, 44}, {84, 44}, {84, 98}});
    } else if (name == "menu") {
        for (int y : {46, 64, 82})
            p.drawLine(QPointF(38, y), QPointF(90, y));
    } else if (name == "cycle") {
        p.drawArc(QRectF(36, 36, 56, 56), 30 * 16, 280 * 16);
        p.setBrush(Qt::white);
        p.drawPolygon(QPolygonF{{96, 40}, {98, 60}, {78, 56}});
    } else {
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(64, 64), 14, 14);
    }
    p.end();
    return img;
}

static void iconImage(const QString &path, const QString &name)
{
    iconPicture(name).save(path, "PNG");
}

// A key face as the service draws one for an icon and a label: the glyph in
// the palette colour over the label, on the slate style's near-black face.
static void faceImage(const QString &path, const QString &icon, const QString &label, const QColor &color)
{
    // The glyph alone: the icon picture's white strokes, recoloured.
    const QImage glyph = iconPicture(icon);
    QImage tinted(128, 128, QImage::Format_ARGB32);
    tinted.fill(Qt::transparent);
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) {
            const QColor c = glyph.pixelColor(x, y);
            const int alpha = qBound(0, (c.lightness() - 20) * 255 / 235, 255) * c.alpha() / 255;
            QColor t = color;
            t.setAlpha(alpha);
            tinted.setPixelColor(x, y, t);
        }
    QImage img(128, 128, QImage::Format_ARGB32);
    img.fill(QColor("#0b0b0d"));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage(QRectF(16, 0, 96, 96), tinted);
    p.setPen(QColor("#e6e2d6"));
    QFont f;
    f.setPixelSize(label.size() > 6 ? 21 : 24);
    f.setBold(true);
    p.setFont(f);
    p.drawText(QRectF(2, 86, 124, 34), Qt::AlignCenter, label);
    p.end();
    img.save(path, "PNG");
}

// An installed app's icon, as themes draw them: a rounded square in the
// app's colour with a white glyph (its initial).
static void appIconPng(const QString &path, const QColor &color, const QString &glyph, int size = 256)
{
    QImage img(size, size, QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient g(0, 0, 0, size);
    g.setColorAt(0, color.lighter(125));
    g.setColorAt(1, color);
    p.setPen(Qt::NoPen);
    p.setBrush(g);
    p.drawRoundedRect(QRectF(size * 0.06, size * 0.06, size * 0.88, size * 0.88), size * 0.2, size * 0.2);
    p.setPen(Qt::white);
    QFont f;
    f.setPixelSize(size / 2);
    f.setBold(true);
    p.setFont(f);
    p.drawText(QRectF(0, 0, size, size), Qt::AlignCenter, glyph);
    p.end();
    img.save(path, "PNG");
}

// A live screen as `render-key --live` draws one with its sample values:
// a big value over a small caption, on the slate style's near-black face.
static void liveImage(const QString &path, const QString &kind)
{
    struct Sample { const char *kind, *value, *caption, *color; int fill; };
    static const Sample samples[] = {{"volume", "45", "VOL", "#83c092", 45},
                                     {"media", "Song", "ARTIST", "#d699b6", 60},
                                     {"clock", "14:05", "FRI 4", "#dbbc7f", -1},
                                     {"system", "23%", "CPU", "#7fbbb3", 23},
                                     {"timer", "25:00", "TIMER", "#e67e80", 100},
                                     {"timer-600", "10:00", "TIMER", "#e67e80", 100},
                                     {"agents", "1", "2 WORKING", "#a7c080", -1},
                                     {"agent", "Fix", "WORKING", "#a7c080", -1},
                                     {"agent-3", "Docs", "BLOCKED", "#e67e80", -1},
                                     {"agent_warnings", "2", "WARNINGS", "#dbbc7f", -1}};
    const Sample *s = nullptr;
    for (const Sample &sample : samples)
        if (kind == sample.kind)
            s = &sample;
    if (!s)
        return;
    QImage img(128, 128, QImage::Format_ARGB32);
    img.fill(QColor("#0b0b0d"));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QColor("#e6e2d6"));
    QFont f;
    f.setPixelSize(QString(s->value).size() > 4 ? 34 : 40);
    f.setBold(true);
    p.setFont(f);
    p.drawText(QRectF(0, 22, 128, 50), Qt::AlignCenter, s->value);
    f.setPixelSize(16);
    p.setFont(f);
    p.setPen(QColor(s->color));
    p.drawText(QRectF(0, 72, 128, 22), Qt::AlignCenter, s->caption);
    if (s->fill >= 0) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#2a2a2e"));
        p.drawRoundedRect(QRectF(20, 102, 88, 6), 3, 3);
        p.setBrush(QColor(s->color));
        p.drawRoundedRect(QRectF(20, 102, 88 * s->fill / 100.0, 6), 3, 3);
    }
    p.end();
    img.save(path, "PNG");
}

static QQuickItem *findItem(QQuickItem *item, const QString &name)
{
    if (item->objectName() == name)
        return item;
    for (QQuickItem *child : item->childItems())
        if (QQuickItem *found = findItem(child, name))
            return found;
    return nullptr;
}

static QQuickItem *findText(QQuickItem *item, const QString &text)
{
    if (item->isVisible() && item->property("text").toString() == text && item->inherits("QQuickAbstractButton"))
        return item;
    for (QQuickItem *child : item->childItems())
        if (QQuickItem *found = findText(child, text))
            return found;
    return nullptr;
}

static void writeFile(const QString &path, const QByteArray &data)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;
    f.write(data);
}

static QString readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

static void writeState(const QString &dir, bool connected, bool asleep, const QString &warning = {},
                       const QString &error = {}, const QJsonObject &input = {}, const QString &page = {})
{
    QJsonObject o{{"connected", connected}, {"asleep", asleep}, {"set", "daily"}, {"set_name", "Daily"}};
    if (!page.isEmpty())
        o["page"] = page;
    if (!input.isEmpty())
        o["input"] = input;
    if (!warning.isEmpty())
        o["warning"] = warning;
    if (!error.isEmpty())
        o["error"] = error;
    writeFile(dir + "/state.json.tmp", QJsonDocument(o).toJson());
    QFile::remove(dir + "/state.json");
    QFile::rename(dir + "/state.json.tmp", dir + "/state.json");
}

// Scenario output. A line that says FAILED fails the run.
static int g_failed = 0;

static void report(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void report(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    const QString line = QString::vasprintf(format, args);
    va_end(args);
    if (line.contains("FAILED"))
        ++g_failed;
    fputs(qPrintable(line), stderr);
}

int main(int argc, char *argv[])
{
    qInstallMessageHandler(handler);
    QGuiApplication app(argc, argv);
    const QString scenario = argc > 1 ? argv[1] : "a";
    const QString out = argc > 2 ? argv[2] : ".";
    QDir().mkpath(out);

    // Scratch folders sit beside the binary, out of the source tree.
    const QString base = QCoreApplication::applicationDirPath() + "/run-" + scenario;
    const QString root = QDir::cleanPath(base);
    QDir(root).removeRecursively();
    const QString liveDir = root + "/live", setsRoot = root + "/streamdock", showDir = root + "/show";
    for (const QString &d : {liveDir, setsRoot + "/sets/daily", setsRoot + "/sets/work", showDir, root + "/theme",
                             root + "/lang"})
        QDir().mkpath(d);

    for (int i = 0; i < 18; ++i)
        keyImage(QString("%1/slot-%2.png").arg(liveDir).arg(i + 1, 2, 10, QChar('0')), i);
    const bool connected = !(scenario == "f" || scenario == "status-unplugged"),
               asleep = scenario == "g" || scenario == "status-asleep";
    const bool manyBanners = scenario.endsWith("banners-many");
    writeState(liveDir, connected, asleep,
               manyBanners ? "Hyprland is not answering: away and app rules are paused" : QString(),
               scenario == "h" || scenario == "error-banner" || manyBanners ? "set.yaml line 4: unknown colour 'teal'"
                                                                            : QString());

    // toolbar-long-name: Work has a 30-character name.
    const QString workName = scenario == "toolbar-long-name" ? "Evening edit and streaming kit" : "Work";
    // The set the fake CLI shows.
    QJsonArray keys;
    for (int i = 0; i < 15; ++i) {
        QJsonObject k{{"position", i}, {"label", Names[i]}, {"icon", "dot"}, {"color", "muted"}};
        if (i % 3 == 0)
            k["command"] = QString("omarchy-launch-%1").arg(QString(Names[i]).toLower());
        keys.append(k);
    }
    for (int i = 15; i < 18; ++i)
        keys.append(QJsonObject{{"position", i}, {"label", Names[i]}});
    QJsonArray controls{QJsonObject{{"name", "circle_1"}, {"command", "omarchy-cmd-screenshot"}},
                        QJsonObject{{"name", "circle_2"}, {"action", "set:work"}},
                        QJsonObject{{"name", "knob_press"}, {"command", "pamixer -t"}},
                        QJsonObject{{"name", "knob_ccw"}, {"command", "pamixer -i 5"}},
                        QJsonObject{{"name", "knob_cw"}, {"command", "pamixer -d 5"}}};
    if (scenario == "screenshot") {
        // The README picture: a made-up everyday set built from the library,
        // every screen drawn as the service draws an icon and a label.
        struct Face { const char *icon, *label, *color, *command; };
        static const Face faces[] = {
            {"terminal", "Terminal", "green", "omarchy-launch-terminal"},
            {"globe", "Browser", "green", "omarchy-launch-browser"},
            {"folder", "Files", "green", "nautilus"},
            {"prev", "Previous", "magenta", "omarchy-shell media previous"},
            {"play", "Play", "magenta", "omarchy-shell media playPause"},
            {"next", "Next", "magenta", "omarchy-shell media next"},
            {"minus", "Quieter", "cyan", "omarchy-audio-output-volume lower"},
            {"mute", "Mute", "cyan", "omarchy-audio-output-volume mute-toggle"},
            {"plus", "Louder", "cyan", "omarchy-audio-output-volume raise"},
            {"crop", "Capture", "yellow", "omarchy-capture-region"},
            {"record", "Record", "yellow", "omarchy capture screenrecording"},
            {"moon", "Night", "yellow", "omarchy toggle nightlight"},
            {"bell", "Quiet", "yellow", "omarchy toggle notification silencing"},
            {"lock", "Lock", "red", "omarchy system lock"},
            {"menu", "Menu", "yellow", "omarchy-menu toggle"},
            // The strip: each control's label.
            {"crop", "Shot", "yellow", nullptr},
            {"cycle", "Work", "blue", nullptr},
            {"plus", "Volume", "cyan", nullptr},
        };
        // The window's swatch samples (src/palette.js) for these names.
        const QHash<QString, QString> samples{{"red", "#e67e80"}, {"yellow", "#dbbc7f"}, {"green", "#a7c080"},
                                              {"cyan", "#83c092"}, {"blue", "#7fbbb3"}, {"magenta", "#d699b6"}};
        keys = QJsonArray();
        for (int i = 0; i < 18; ++i) {
            const Face &f = faces[i];
            QJsonObject k{{"position", i}, {"label", f.label}, {"icon", f.icon}, {"color", f.color}};
            if (f.command)
                k["command"] = f.command;
            keys.append(k);
            faceImage(QString("%1/slot-%2.png").arg(liveDir).arg(i + 1, 2, 10, QChar('0')), f.icon, f.label,
                      QColor(samples.value(f.color)));
        }
        controls = QJsonArray{QJsonObject{{"name", "circle_1"}, {"command", "omarchy-capture-region"}},
                              QJsonObject{{"name", "circle_2"}, {"action", "set:work"}},
                              QJsonObject{{"name", "knob_press"}, {"command", "omarchy-audio-output-volume mute-toggle"}},
                              QJsonObject{{"name", "knob_ccw"}, {"command", "omarchy-audio-output-volume raise"}},
                              QJsonObject{{"name", "knob_cw"}, {"command", "omarchy-audio-output-volume lower"}}};
    }
    QJsonArray pages{QJsonObject{{"name", "main"}, {"keys", keys}}};
    // folder-edit and folder-small: key 4 opens the folder Tools, which
    // holds a position 0 of its own (the service draws Back there) and two keys.
    if (scenario == "folder-edit" || scenario == "folder-small") {
        QJsonObject tools = keys[3].toObject();
        tools.remove("command");
        tools["label"] = "Tools";
        tools["action"] = "folder:Tools";
        keys[3] = tools;
        pages = QJsonArray{QJsonObject{{"name", "main"}, {"keys", keys}},
                           QJsonObject{{"name", "Tools"},
                                       {"keys", QJsonArray{QJsonObject{{"position", 0}, {"label", "Ignored"}},
                                                           QJsonObject{{"position", 1}, {"label", "Saw"}, {"icon", "dot"}},
                                                           QJsonObject{{"position", 4}, {"label", "Drill"}, {"icon", "dot"}}}}}};
    }
    QJsonObject set{{"settings", QJsonObject{{"name", "Daily"}}},
                    {"controls", controls},
                    {"pages", pages}};
    writeFile(showDir + "/daily.json", QJsonDocument(set).toJson(QJsonDocument::Compact));
    // Work: a few keys, one with an action Berth does not edit.
    {
        QJsonArray wkeys;
        for (int i = 0; i < 9; ++i) {
            QJsonObject k{{"position", i}, {"label", Names[i + 6]}, {"icon", "dot"}};
            if (i == 4)
                k["action"] = "sleep";
            else
                k["command"] = QString("work-%1").arg(i);
            wkeys.append(k);
        }
        QJsonObject work{{"settings", QJsonObject{{"name", workName}}},
                         {"controls", QJsonArray{QJsonObject{{"name", "knob_press"}, {"action", "page:next"}}}},
                         {"pages", QJsonArray{QJsonObject{{"name", "main"}, {"keys", wkeys}}}}};
        writeFile(showDir + "/work.json", QJsonDocument(work).toJson(QJsonDocument::Compact));
    }

    const QString preview = root + "/preview.png";
    keyImage(preview, 0, QColor("#ff7a00"));
    const QString photo = root + "/photo.png";
    {
        QImage img(640, 400, QImage::Format_RGB32);
        QPainter p(&img);
        QLinearGradient g(0, 0, 640, 400);
        g.setColorAt(0, QColor("#1d3557"));
        g.setColorAt(1, QColor("#e76f51"));
        p.fillRect(img.rect(), g);
        p.setBrush(QColor("#f1faee"));
        p.drawEllipse(QPointF(320, 200), 90, 90);
        p.end();
        img.save(photo);
    }

    // Animations to choose: a made-up three-frame GIF (red, blue, green), a
    // "video" that is no video at all, and a file one byte over the 64 MiB
    // cap (sparse: nothing is really written). The service's first frame of
    // any animation is a plain green key.
    const QString animGif = root + "/spin.gif", animVideo = root + "/wave.mp4", animHuge = root + "/huge.mp4",
                  animFrame = root + "/first-frame.png";
    if (scenario.contains("key-animation")) {
        writeFile(animGif, QByteArray::fromBase64(
            "R0lGODlhIAAgAIEAAOY5RgAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQADAAAACwAAAAAIAAgAAAINQABCBxIsKDBgwgTKlzI"
            "sKHDhxAjSpxIsaLFixgzatzIsaPHjyBDihxJsqTJkyhTqlzJUmRAACH5BAEMAAEALAAAAAAgACAAgUV7nQAAAAAAAAAAAAg1AAEIHEiw"
            "oMGDCBMqXMiwocOHECNKnEixosWLGDNq3Mixo8ePIEOKHEmypMmTKFOqXMlSZEAAIfkEAQwAAQAsAAAAACAAIACBKp2PAAAAAAAAAAAA"
            "CDUAAQgcSLCgwYMIEypcyLChw4cQI0qcSLGixYsYM2rcyLGjx48gQ4ocSbKkyZMoU6pcyVJkQAA7"));
        writeFile(animVideo, "not really a video, only made-up bytes\n");
        // 60 MiB (sparse), so its copy into the set takes a moment.
        if (QFile video(animVideo); video.open(QIODevice::ReadWrite))
            video.resize(60LL * 1024 * 1024);
        QFile huge(animHuge);
        if (huge.open(QIODevice::WriteOnly))
            huge.resize(AnimationImport::MaxBytes + 1);
        keyImage(animFrame, 0, QColor("#2a9d8f"), true);
        qputenv("FAKE_ANIMATION_FRAME", animFrame.toUtf8());
        // key-animation-video's "video" is meant not to open: Qt
        // Multimedia's own complaint about it is expected, not a fault.
        if (scenario == "key-animation-video")
            QLoggingCategory::setFilterRules("qt.multimedia.ffmpeg.mediadataholder.warning=false");
        // key-animation-old-service's service plays none.
        qputenv("FAKE_FEATURES", scenario == "key-animation-old-service"
                                     ? "timer,agents,folders,pad-actions,toggles,info,hold"
                                     : "timer,agents,folders,pad-actions,toggles,info,hold,animation");
    }

    qputenv("FAKE_SETS", QString(R"([{"folder":"daily","name":"Daily","live":true},{"folder":"work","name":"%1","live":false},{"folder":"travel","name":"Travel","live":false}])").arg(workName).toUtf8());
    qputenv("FAKE_SHOW_DIR", showDir.toUtf8());
    qputenv("FAKE_RENDER_IMAGE", preview.toUtf8());
    // render-key --live KIND draws the live screen's sample face.
    QDir().mkpath(root + "/livefaces");
    for (const char *kind : {"volume", "media", "clock", "system", "timer", "timer-600", "agents", "agent", "agent-3",
                             "agent_warnings"})
        liveImage(root + "/livefaces/" + kind + ".png", kind);
    qputenv("FAKE_LIVE_DIR", (root + "/livefaces").toUtf8());
    if (scenario == "h")
        qputenv("FAKE_WRITE_FAIL", "1");
    // save-conflict*: daily has its set.yaml, which the fake rewrites on
    // every save, as the service does; the scenario changes it behind
    // the window's back.
    if (scenario.contains("save-conflict")) {
        writeFile(setsRoot + "/sets/daily/set.yaml", "settings:\n  name: Daily\n");
        qputenv("FAKE_WRITE_YAML", "1");
    }
    // A pad service from before live screens and app icons.
    if (scenario == "key-live-oldservice")
        qputenv("FAKE_NO_LIVE", "1");
    // A pad service that lists its features, the pad's own brightness
    // actions among them; knob-preset-small's service predates the list.
    if (scenario == "knob-preset" || scenario.startsWith("folder-") || scenario.startsWith("key-timer")
        || scenario == "key-agents" || scenario == "about-pad" || scenario == "about-pad-small"
        || scenario == "about-pad-stopped")
        qputenv("FAKE_FEATURES", "timer,agents,folders,pad-actions,toggles,info");
    // One agent per key: a service that lists "agent-slots" (key-agent-old-service's does not).
    if (scenario == "key-agent" || scenario == "key-agent-small" || scenario == "strip-agent" || scenario == "strip-agent-small"
        || scenario == "key-agent-old-service")
        qputenv("FAKE_FEATURES", scenario == "key-agent-old-service" ? "timer,agents,folders,pad-actions,toggles,info,hold"
                                                                     : "timer,agents,folders,pad-actions,toggles,info,hold,agent-slots");
    // The agents' warnings: a service that lists "agent-warnings" (and
    // "toggle-file"); key-shows-warnings-old-service's lists neither.
    if (scenario.contains("key-shows-warnings"))
        qputenv("FAKE_FEATURES", scenario == "key-shows-warnings-old-service"
                                     ? "timer,agents,folders,pad-actions,toggles,info,hold,agent-slots"
                                     : "timer,agents,folders,pad-actions,toggles,info,hold,agent-slots,agent-warnings,toggle-file");
    // When held: a service that lists "hold"; key-hold-old-service's does not.
    if (scenario.startsWith("key-hold") || scenario.startsWith("control-hold"))
        qputenv("FAKE_FEATURES", scenario == "key-hold-old-service" ? "timer,agents,folders,pad-actions,toggles,info"
                                                                    : "timer,agents,folders,pad-actions,toggles,info,hold,agent-slots");
    // about-pad-old: a service that lists its features, `info` not among them.
    if (scenario == "about-pad-old")
        qputenv("FAKE_FEATURES", "timer,agents,folders,pad-actions,toggles");
    // A streamdock that predates `sets`: every call fails as too old.
    if (scenario == "status-tooold" || scenario == "pad-tooold" || scenario.endsWith("first-start-tooold")
        || scenario == "about-berth-tooold")
        qputenv("FAKE_OLD", "1");
    // first-start-tooold's says which version it is.
    if (scenario.endsWith("first-start-tooold") || scenario == "about-berth-tooold")
        qputenv("FAKE_VERSION", "0.1.0");
    // Everything the pad program 0.6.0 lists: the knob's direction and the
    // new agent actions among it.
    if (scenario == "pad-knob-reverse" || scenario.startsWith("key-agent-jump") || scenario == "de-key-agent-jump")
        qputenv("FAKE_FEATURES", scenario == "key-agent-jump-old-service"
                                     ? "timer,agents,folders,pad-actions,toggles,info,hold" : "all");
    // Answer agents: all of 0.7.0, or a service from before it (0.6.0).
    if (scenario.contains("answer-agents"))
        qputenv("FAKE_FEATURES", scenario == "answer-agents-old-service"
                                     ? "timer,agents,folders,pad-actions,toggles,info,hold,agent-slots,agents_peek,agent_jump_by_title"
                                     : "all");
    // The pad's own settings, kept by the fake between calls.
    const QString padFile = root + "/pad.json";
    writeFile(padFile, QString(R"({"brightness": %1, "style": "slate", "keepalive_seconds": 2.0, "clear_on_exit": true%2})")
                           .arg(scenario == "pad-brightness" ? 100 : 80)
                           .arg(scenario.endsWith("pad-desktop") ? R"(, "night_dim": true)" : "")
                           .toUtf8() + "\n");
    qputenv("FAKE_PAD_FILE", padFile.toUtf8());
    // The app rules, kept by the fake between calls, and the open windows.
    qputenv("FAKE_RULES_FILE", (root + "/rules").toUtf8());
    if (scenario == "rules-remove" || scenario == "rules-refused")
        writeFile(root + "/rules", "code work\nfirefox travel\n");
    // rules-refused: the service turns every new rule down.
    if (scenario == "rules-refused")
        qputenv("FAKE_RULES_ADD_FAIL", "1");
    // A rule whose set is gone: the service ignores it, Berth marks it.
    if (scenario == "rules-missing" || scenario.endsWith("pad-small-more"))
        writeFile(root + "/rules", "code work\norg.gnome.nautilus gone\n");
    qputenv("FAKE_APPS", "berth,code,firefox");
    // pill-startup: every CLI answer takes 3 s, so the open set arrives late.
    if (scenario == "pill-startup")
        qputenv("FAKE_SLEEP", "3");
    // pill-noset: the pad names no set and no set is live, so none opens.
    if (scenario == "pill-noset") {
        qputenv("FAKE_SETS", R"([{"folder":"work","name":"Work","live":false}])");
        writeFile(liveDir + "/state.json", R"({"connected":true,"asleep":false})");
    }
    // no-sets: the service made no set yet, so the list is empty and none is live.
    if (scenario.startsWith("no-sets")) {
        qputenv("FAKE_SETS", "[]");
        qputenv("FAKE_FOLDER", "evening");
        writeFile(liveDir + "/state.json", R"({"connected":true,"asleep":false})");
    }
    qputenv("FAKE_LOG", (root + "/cli.log").toUtf8());
    // Every icon the library uses, already rendered: the window lists the
    // icons at startup and has nothing left to render, so no render is still
    // running when a short scenario ends.
    {
        const QStringList iconNames{"bell", "crop", "cycle", "folder", "globe", "lock", "menu", "minus", "moon",
                                    "mute", "next", "play", "plus", "prev", "record", "terminal"};
        QDir().mkpath(root + "/icons");
        for (const QString &name : iconNames)
            iconImage(root + "/icons/" + name + ".png", name);
        qputenv("FAKE_ICONS", iconNames.join('\n').toUtf8());
    }
    // The installed apps: .desktop files and a hicolor theme of their own,
    // never the system's. apps-noicon adds one whose icon is nowhere and one
    // whose SVG is not an SVG.
    const QString appsDir = root + "/data/applications", iconsDir = root + "/data/icons";
    {
        for (const char *d : {"/hicolor/scalable/apps", "/hicolor/256x256/apps", "/hicolor/48x48/apps"})
            QDir().mkpath(iconsDir + d);
        QDir().mkpath(appsDir);
        auto desktop = [&](const QString &id, const QString &name, const QString &icon, const QString &extra = {}) {
            writeFile(appsDir + "/" + id, QString("[Desktop Entry]\nType=Application\nName=%1\nExec=%2\nIcon=%3\n%4")
                                             .arg(name, id.section('.', -2, -2).toLower(), icon, extra).toUtf8());
        };
        // Files has a vector icon: a folder.
        writeFile(iconsDir + "/hicolor/scalable/apps/org.gnome.Nautilus.svg",
                  "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
                  "<rect x='4' y='4' width='56' height='56' rx='12' fill='#3584e4'/>"
                  "<path d='M16 22h12l4 4h16v18H16z' fill='#ffffff'/></svg>");
        desktop("org.gnome.Nautilus.desktop", "Files", "org.gnome.Nautilus");
        struct App { const char *id, *name, *glyph, *color; };
        static const App apps[] = {
            {"firefox.desktop", "Firefox", "F", "#e66000"},
            {"org.gnome.Calculator.desktop", "Calculator", "=", "#5e5c64"},
            {"spotify.desktop", "Spotify", "S", "#1db954"},
            {"signal.desktop", "Signal", "s", "#3a76f0"},
            {"obsidian.desktop", "Obsidian", "O", "#7c3aed"},
            {"code.desktop", "Code", "C", "#0078d4"},
            {"org.gimp.GIMP.desktop", "GNU Image Manipulation Program", "G", "#7d6b5a"},
            {"steam.desktop", "Steam", "St", "#1b2838"},
        };
        for (const App &a : apps) {
            const QString icon = QString(a.id).chopped(8).toLower();
            appIconPng(iconsDir + "/hicolor/256x256/apps/" + icon + ".png", QColor(a.color), a.glyph);
            desktop(a.id, a.name, icon);
        }
        // Never listed: a helper that hides itself.
        desktop("helper.desktop", "Hidden helper", "firefox", "NoDisplay=true\n");
        if (scenario == "apps-noicon") {
            desktop("ghost.desktop", "Ghost", "no-such-icon");
            writeFile(iconsDir + "/hicolor/scalable/apps/broken.svg", "this is not an svg <<<");
            desktop("broken.desktop", "Broken", "broken");
        }
    }
    qputenv("FAKE_OUT", (root + "/written.json").toUtf8());
    if (scenario == "m" || scenario == "set-menu-open")
        qputenv("FAKE_FOLDER", "evening");
    if (scenario == "n")
        qputenv("FAKE_DELETE_FAIL", "1");

    QQuickStyle::setStyle("Material");
    // Language: English unless the scenario starts with "de".
    // key-live-small and knob-preset-small are German too: the longest words
    // at the smallest window.
    writeFile(root + "/lang/language", scenario.startsWith("de") || scenario == "key-live-small" || scenario == "knob-preset-small"
                                                   || scenario == "folder-small" || scenario == "key-timer-small"
                                                   || scenario == "about-pad-small" || scenario == "key-context-menu"
                                                   || scenario == "de-shortcuts-small" || scenario == "key-hold-small"
                                                   || scenario == "control-hold-small" || scenario == "no-sets-small" || scenario == "key-agent-small" || scenario == "strip-agent-small"
                                             ? "de\n" : "en\n");
    // The catalogs the app ships, compiled in.
    Translator translator(root + "/lang/language");
    app.installTranslator(&translator);
    Theme theme(root + "/theme");

    // k: the CLI is missing, as before the service cut-over (and on a first
    // start without the pad program).
    const QString program = scenario == "k" || scenario == "status-missing" || scenario.endsWith("first-start-missing")
                                        || scenario == "about-berth-missing"
                                ? root + "/no-such-streamdock"
                                            : QString(HARNESS_DIR) + "/../fake-streamdock";
    // l: the service is down and its live folder is gone.
    if (scenario == "l")
        QDir(liveDir).removeRecursively();
    Driver deckDriver(program, setsRoot), setsDriver(program, setsRoot), iconDriver(program, setsRoot);
    DeckModel deck(&deckDriver);
    deck.setSetsRoot(setsRoot);
    SetList sets(&setsDriver);
    ActionLibrary library(&sets);
    IconCatalog icons(&iconDriver, root + "/icons");
    AppCatalog appCatalog({appsDir}, {iconsDir}, "hicolor", root + "/appicons");
    library.setApps(&appCatalog);
    deck.setAppCatalog(&appCatalog);
    KeyClipboard keyClipboard;
    deck.setClipboard(&keyClipboard);
    // What the service can do (live screens, app icons, its features), asked once.
    wireFeatures(deck, library);
    deck.checkService();
    StatusHelper statusHelper;
    LiveView::Commands commands;
    commands.isActive = QStringList{scenario == "c" || scenario == "l" || scenario == "status-stopped"
                                            || scenario == "pad-stopped" || scenario == "de-pad-small"
                                            || scenario == "about-pad-stopped" ? "false" : "true"};
    // v: the first service check takes 3 s and then says "not running".
    if (scenario == "v")
        commands.isActive = QStringList{"/bin/sh", "-c", "sleep 3; exit 3"};
    commands.start = QStringList{"true"};
    LiveView live(liveDir, commands, 200);
    ImageImport images;
    AnimationImport animations;
    FakePicker picker;
    picker.path = photo;
    picker.animationPath = scenario == "key-animation-video" ? animVideo
                         : scenario == "key-animation-big" ? animHuge : animGif;
    wireBerth(live, deck, sets);
    Driver padDriver(program, setsRoot);
    PadSettings padSettings(&padDriver, setsRoot);
    QObject::connect(&padSettings, &PadSettings::styleApplied, &deck, &DeckModel::rerenderPreviews);
    padSettings.refresh();
    Driver rulesDriver(program, setsRoot);
    AppRules appRules(&rulesDriver, &sets, setsRoot);
    appRules.refresh();
    Driver infoDriver(program, setsRoot);
    PadInfo padInfo(&infoDriver, BERTH_VERSION);
    wirePadInfo(live, padInfo);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &library, &ActionLibrary::retranslate);
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    QQmlContext *context = engine.rootContext();
    context->setContextProperty("translator", &translator);
    context->setContextProperty("theme", &theme);
    context->setContextProperty("statusHelper", &statusHelper);
    context->setContextProperty("library", &library);
    context->setContextProperty("icons", &icons);
    context->setContextProperty("appCatalog", &appCatalog);
    context->setContextProperty("live", &live);
    context->setContextProperty("deck", &deck);
    context->setContextProperty("keyClipboard", &keyClipboard);
    context->setContextProperty("sets", &sets);
    context->setContextProperty("images", &images);
    context->setContextProperty("animations", &animations);
    context->setContextProperty("picker", &picker);
    context->setContextProperty("padSettings", &padSettings);
    context->setContextProperty("appRules", &appRules);
    context->setContextProperty("padInfo", &padInfo);
    // The README picture is 1280 x 800 from the start: offscreen, a window
    // that grows after it is shown keeps drawing at its first size.
    if (scenario == "screenshot")
        engine.setInitialProperties({{"width", 1280}, {"height", 800}});
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    window->show();
    QTest::qWait(1500);

    // A grab can come back blank (white) while a popup is still animating in
    // on the GL backend; wait, check, and grab again rather than save it.
    auto blank = [](const QImage &img) {
        int white = 0, total = 0;
        for (int y = 0; y < img.height(); y += 16)
            for (int x = 0; x < img.width(); x += 16, ++total)
                if (img.pixelColor(x, y).lightness() > 240)
                    ++white;
        return total == 0 || white * 2 > total;
    };
    auto grab = [&](const QString &name) {
        QImage img;
        for (int attempt = 0; attempt < 10; ++attempt) {
            QTest::qWait(attempt == 0 ? 600 : 300);
            img = window->grabWindow();
            if (!blank(img))
                break;
            report("grab %s blank, retrying\n", qPrintable(name));
        }
        if (blank(img))
            report("GRAB FAILED %s: still blank\n", qPrintable(name));
        img.save(out + "/" + name + ".png");
        report("saved %s\n", qPrintable(name));
    };
    auto key = [&](Qt::Key k, Qt::KeyboardModifiers m = Qt::NoModifier) {
        QTest::keyClick(window, k, m);
        QTest::qWait(60);
    };
    auto centerPixel = [&](const QString &objectName) {
        auto *item = findItem(window->contentItem(), objectName);
        if (!item) {
            report("no item %s\n", qPrintable(objectName));
            return QColor();
        }
        const QPointF c = item->mapToScene(QPointF(item->width() / 2, item->height() / 4));
        QImage img = window->grabWindow();
        return img.pixelColor(int(c.x() * img.devicePixelRatio()), int(c.y() * img.devicePixelRatio()));
    };

    std::function<bool(QQuickItem *, const QString &)> showsText = [&](QQuickItem *it, const QString &text) {
        if (!it->isVisible())
            return false;
        if (it->property("text").toString() == text)
            return true;
        for (QQuickItem *c : it->childItems())
            if (showsText(c, text))
                return true;
        return false;
    };
    auto focusName = [&] {
        QQuickItem *f = window->activeFocusItem();
        return f ? QString("%1 '%2'").arg(f->metaObject()->className(), f->property("text").toString())
                 : QString("none");
    };
    auto written = [&] {
        QFile f(root + "/written.json");
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    auto cliLog = [&] {
        QFile f(root + "/cli.log");
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    };
    auto clickItem = [&](QQuickItem *item) {
        const QPointF c = item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
    };
    auto openSetList = [&] {
        QQuickItem *button = findItem(window->contentItem(), "setMenuButton");
        if (!button)
            return false;
        clickItem(button);
        QTest::qWait(500);
        return true;
    };
    // The status pill's words, or "" while it is hidden.
    auto statusText = [&] {
        auto *pill = findItem(window->contentItem(), "statusPill");
        auto *text = findItem(window->contentItem(), "statusText");
        return pill && text && pill->isVisible() && pill->opacity() > 0.99 ? text->property("text").toString()
                                                                           : QString();
    };
    auto statusAction = [&] {
        auto *action = findItem(window->contentItem(), "statusAction");
        return action && action->isVisible() ? action->property("text").toString() : QString();
    };

    // The pad's settings as the fake keeps them.
    auto padState = [&] {
        QFile f(padFile);
        return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
    };
    auto item = [&](const QString &name) { return findItem(window->contentItem(), name); };
    // Drags the slider's handle to `value` in a few steps, as a hand would.
    auto dragSlider = [&](QQuickItem *slider, int from, int to) {
        auto *handle = slider->property("handle").value<QQuickItem *>();
        const qreal hw = handle ? handle->width() : 0;
        const qreal left = slider->property("leftPadding").toReal(), extent = slider->property("availableWidth").toReal() - hw;
        auto at = [&](qreal v) {
            return slider->mapToScene(QPointF(left + v / 100 * extent + hw / 2, slider->height() / 2)).toPoint();
        };
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, at(from));
        for (int step = 1; step <= 12; ++step) {
            QTest::mouseMove(window, at(from + (to - from) * step / 12.0));
            QTest::qWait(16);
        }
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, at(to));
    };
    // The rule editor's card (a Dialog is no item; its background is).
    auto rulesDialog = [&]() -> QQuickItem * {
        QObject *dialog = engine.rootObjects().first()->findChild<QObject *>("appRulesDialog");
        return dialog ? dialog->property("background").value<QQuickItem *>() : nullptr;
    };
    // Every control of Pad settings lies inside the inspector, none cut short.
    auto padSettingsFit = [&] {
        auto *area = item("inspectorArea");
        if (!area)
            return QString("no inspector");
        const QRectF box = area->mapRectToScene(QRectF(0, 0, area->width(), area->height()));
        QStringList bad;
        for (const QString &name : {QString("padBrightness"), QString("padBrightnessValue"), QString("padStyle-slate"),
                                    QString("padStyle-neon"), QString("padStyle-vivid"), QString("padClearOnExit"),
                                    QString("padClearOnExitText"), QString("padSettingsNote"),
                                    QString("padSettingsTitle"), QString("padAwayOff"), QString("padAwayOffText"),
                                    QString("padNightDim"), QString("padNightDimText"), QString("padNightNote"),
                                    QString("padNightBrightness"), QString("padNightBrightnessValue"),
                                    QString("padAppRules"), QString("padAppRulesText"), QString("padAbout")}) {
            auto *it = item(name);
            if (!it) {
                bad << name + " missing";
                continue;
            }
            if (!it->isVisible())
                continue;
            const QRectF r = it->mapRectToScene(QRectF(0, 0, it->width(), it->height()));
            if (!box.contains(r))
                bad << name + " outside";
            if (it->property("truncated").toBool())
                bad << name + " truncated";
            if (r.width() < 1 || r.height() < 1)
                bad << name + " empty";
        }
        return bad.join(", ");
    };

    if (scenario == "q") {
        // A set that is not live: its previews on every screen, and the pill says so.
        deck.load("work");
        QTest::qWait(1500);
        report("q: status='%s' %s\n", qPrintable(statusText()),
               statusText() == "Not live, just editing" ? "OK" : "FAILED");
        int previews = 0, live = 0, empty = 0;
        for (int i = 0; i < 18; ++i) {
            auto *sc = findItem(window->contentItem(), QString("screen%1").arg(i));
            const QString src = sc ? sc->property("source").toString() : QString();
            if (src.isEmpty())
                ++empty;
            else if (src.contains("preview-"))
                ++previews;
            else
                ++live;
        }
        report("q: previews=%d live=%d empty=%d %s\n", previews, live, empty,
                previews == 9 && live == 0 && empty == 9 ? "OK" : "FAILED");
        // Key 5 sleeps: shown as Other, kept.
        deck.setSelected(4);
        QTest::qWait(300);
        report("q: other shown=%d\n", showsText(window->contentItem(), "Other: sleep (kept)"));
        grab("q-not-live");
        // The live set again: live pictures, and the pill says live.
        deck.load("daily");
        QTest::qWait(1200);
        auto *sc0 = findItem(window->contentItem(), "screen0");
        report("q: back on live: status='%s' screen0=%s %s\n", qPrintable(statusText()),
               sc0 ? qPrintable(sc0->property("source").toString().section('/', -1)) : "?",
               statusText() == "Live on your pad" ? "OK" : "FAILED");
    } else if (scenario == "r") {
        // Typed, not applied, then Ctrl+S: the save has it.
        key(Qt::Key_Down);   // key 1
        key(Qt::Key_Up);     // the pair above it: circle_1, which runs a command
        report("r: selected=%d\n", deck.selected());
        auto *chip = findItem(window->contentItem(), "actionChip-100");
        if (chip)
            QMetaObject::invokeMethod(chip, "focusCommand");
        QTest::qWait(100);
        auto *field = findItem(window->contentItem(), "commandField-100");
        if (!field) {
            report("r: no command field FAILED\n");
        } else {
            QMetaObject::invokeMethod(field, "forceActiveFocus");
            QTest::qWait(100);
            QTest::keyClick(window, Qt::Key_End);
            for (QChar ch : QString(" --typed"))
                QTest::keyClick(window, ch.toLatin1());
            QTest::qWait(100);
            report("r: dirty=%d unsaved=%d saveEnabled=%d focus=%s\n", deck.dirty(),
                    window->property("unsaved").toBool(), findText(window->contentItem(), "Save to pad")
                        ? findText(window->contentItem(), "Save to pad")->isEnabled() : -1, qPrintable(focusName()));
            key(Qt::Key_S, Qt::ControlModifier);
            QTest::qWait(800);
            report("r: after Ctrl+S dirty=%d written has it=%d %s\n", deck.dirty(),
                    written().contains("omarchy-cmd-screenshot --typed"),
                    written().contains("omarchy-cmd-screenshot --typed") ? "OK" : "FAILED");
            // Typed again, then the window is closed: it asks first.
            for (QChar ch : QString(" again"))
                QTest::keyClick(window, ch.toLatin1());
            QTest::qWait(100);
            window->close();
            QTest::qWait(300);
            report("r: after close: visible=%d dialogOpen=%d dirty=%d %s\n", window->isVisible(),
                    window->property("dialogOpen").toBool(), deck.dirty(),
                    window->isVisible() && window->property("dialogOpen").toBool() ? "OK" : "FAILED");
            grab("r-close-confirm");
            key(Qt::Key_Escape);
        }
    } else if (scenario == "s") {
        // Another set from the list with unsaved edits: the question keeps
        // the keyboard, and Return saves, then opens the set.
        deck.setFace(2, "x", "Edit", "");
        QTest::qWait(400);
        if (!openSetList()) {
            report("s: no set menu FAILED\n");
        } else {
            key(Qt::Key_Down);   // Daily
            key(Qt::Key_Down);   // Work
            key(Qt::Key_Return);
            QTest::qWait(1000);
            report("s: dialogOpen=%d focus=%s\n", window->property("dialogOpen").toBool(),
                    qPrintable(focusName()));
            grab("s-switch-confirm");
            key(Qt::Key_Return);
            QTest::qWait(1500);
            const QString log = cliLog();
            report("s: folder=%s dirty=%d wrote daily=%d %s\n", qPrintable(deck.folder()), deck.dirty(),
                    log.contains("sets write daily"),
                    deck.folder() == "work" && log.contains("sets write daily") ? "OK" : "FAILED");
        }
    } else if (scenario == "t") {
        QStringList redo;
        for (const QKeySequence &k : QKeySequence::keyBindings(QKeySequence::Redo))
            redo << k.toString();
        report("t: Redo keys=%s\n", qPrintable(redo.join(", ")));
        deck.setFace(2, "x", "Edit", "");
        QTest::qWait(200);
        key(Qt::Key_Z, Qt::ControlModifier);
        report("t: after Ctrl+Z dirty=%d %s\n", deck.dirty(), !deck.dirty() ? "OK" : "FAILED");
        key(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        report("t: after Ctrl+Shift+Z dirty=%d %s\n", deck.dirty(), deck.dirty() ? "OK" : "FAILED");
        // Let the preview the redo asked for finish before the window closes.
        QTest::qWait(500);
    } else if (scenario == "v") {
        // 1.5 s in, the check has not answered: nothing about the service.
        report("v: before check: checked=%d status='%s' %s\n", live.checked(), qPrintable(statusText()),
                statusText().isEmpty() ? "OK" : "FAILED");
        grab("v-before-check");
        QTest::qWait(2500);
        report("v: after check: status='%s' %s\n", qPrintable(statusText()),
                statusText() == "Pad service stopped" ? "OK" : "FAILED");
    } else if (scenario == "a") {
        grab("a-live");
        // Cache busting: replace slot-01 with solid green and see the screen follow.
        const QColor before = centerPixel("screen0");
        keyImage(liveDir + "/slot-01.png.tmp", 0, QColor("#00ff00"), true);
        QFile::remove(liveDir + "/slot-01.png");
        QFile::rename(liveDir + "/slot-01.png.tmp", liveDir + "/slot-01.png");
        QTest::qWait(1200);
        const QColor after = centerPixel("screen0");
        report("rev=%d url=%s\n", live.revision(), qPrintable(live.slotUrl(0).toString()));
        if (auto *sc = findItem(window->contentItem(), "screen0"))
            report("qml source=%s empty=%d\n", qPrintable(sc->property("source").toString()), sc->property("empty").toBool());
        report("CACHEBUST before=%s after=%s %s\n", qPrintable(before.name()), qPrintable(after.name()),
                after == QColor("#00ff00") ? "OK" : "FAILED");
        // And a same-size rewrite in place (no rename), as a second check.
        keyImage(liveDir + "/slot-01.png", 0, QColor("#0000ff"), true);
        QTest::qWait(1200);
        const QColor again = centerPixel("screen0");
        report("CACHEBUST2 after=%s %s\n", qPrintable(again.name()),
                again == QColor("#0000ff") ? "OK" : "FAILED");
    } else if (scenario == "b" || scenario == "de") {
        key(Qt::Key_Down);   // selects key 1
        key(Qt::Key_Right);
        key(Qt::Key_Right);
        key(Qt::Key_Down);   // key 6? no: row 1 col 2 = position 5
        key(Qt::Key_Left);
        key(Qt::Key_Left);   // position 3 = Key 4
        report("selected=%d\n", deck.selected());
        key(Qt::Key_O, Qt::ControlModifier);
        QTest::qWait(500);
        grab(scenario == "de" ? "de-crop" : "b-crop");
        key(Qt::Key_Minus);
        key(Qt::Key_Left);
        key(Qt::Key_Return);
        QTest::qWait(1200);
        report("edited3=%d image=%s\n", deck.isEdited(3),
                qPrintable(deck.item(3).value("image").toString()));
        grab(scenario == "de" ? "de-edited" : "b-edited");
    } else if (scenario == "c") {
        deck.setFace(4, "star", "New", "red");
        QTest::qWait(1000);
        key(Qt::Key_Down);
        grab("c-service-down");
    } else if (scenario == "d" || scenario == "de-d") {
        key(Qt::Key_Question, Qt::ShiftModifier);
        grab(scenario == "d" ? "d-shortcuts" : "de-shortcuts");
        key(Qt::Key_Escape);
        QTest::qWait(300);
        report("overlay closed by Esc: grabbing\n");
        grab(scenario == "d" ? "d-after-esc" : "de-after-esc");
    } else if (scenario == "e" || scenario == "de-e") {
        deck.setAction(100, "command", "notify-send hello");
        deck.setFace(7, "moon", "Sleep", "blue");
        QTest::qWait(800);
        key(Qt::Key_Q);
        grab(scenario == "e" ? "e-quit-confirm" : "de-quit-confirm");
        key(Qt::Key_Escape);
        QTest::qWait(300);
        report("after Esc: dirty=%d window visible=%d\n", deck.dirty(), window->isVisible());
    } else if (scenario == "m" || scenario == "n") {
        auto click = [&](const QString &text) {
            QQuickItem *b = findText(window->contentItem(), text);
            if (!b) {
                report("no button %s\n", qPrintable(text));
                return;
            }
            const QPointF c = b->mapToScene(QPointF(b->width() / 2, b->height() / 2));
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, c.toPoint());
            QTest::qWait(400);
        };
        if (scenario == "m") {
            deck.setFace(5, "x", "Unsaved", "");
            QTest::qWait(300);
            openSetList();
            click("Save as…");
            grab("m-save-as-prompt");
            for (QChar ch : QString("Evening"))
                QTest::keyClick(window, ch.toLatin1());
            key(Qt::Key_Return);
            QTest::qWait(1000);
            report("m: folder=%s dirty=%d name=%s\n", qPrintable(deck.folder()), deck.dirty(), qPrintable(deck.name()));
        } else {
            // The live set: only Cancel, and Return cancels.
            openSetList();
            click("Delete…");
            report("n: Delete button shown=%d focus=%s\n",
                    findText(window->contentItem(), "Delete") && showsText(window->contentItem(), "Cancel")
                        && findText(window->contentItem(), "Delete") != nullptr,
                    qPrintable(focusName()));
            grab("n-delete-confirm");
            key(Qt::Key_Return);
            QTest::qWait(800);
            report("n: after Return: dialogOpen=%d deleted=%d %s\n", window->property("dialogOpen").toBool(),
                    cliLog().contains("sets delete"),
                    !cliLog().contains("sets delete") && !window->property("dialogOpen").toBool() ? "OK" : "FAILED");
        }
        QFile log(root + "/cli.log");
        if (log.open(QIODevice::ReadOnly))
            report("CLI LOG:\n%s", log.readAll().constData());
    } else if (scenario == "o") {
        // Space on the live set does nothing; on another set it asks about
        // edits, then makes it live; typing a space in a field does neither.
        key(Qt::Key_Space);
        deck.load("work");
        QTest::qWait(800);
        deck.setFace(1, "x", "Edit", "");
        QTest::qWait(300);
        key(Qt::Key_Down);
        key(Qt::Key_Right);    // key 2, now an icon-and-label key
        key(Qt::Key_Return);   // Enter: into the inspector
        QTest::qWait(300);
        report("o: focus after Enter=%s\n", window->activeFocusItem()
                ? window->activeFocusItem()->metaObject()->className() : "none");
        key(Qt::Key_Space);    // in a field: must not make live
        QTest::qWait(300);
        report("o: dialog after Space in field=%d field text='%s'\n", window->property("dialogOpen").toBool(),
                window->activeFocusItem() ? qPrintable(window->activeFocusItem()->property("text").toString()) : "");
        key(Qt::Key_Escape);   // back to the pad
        key(Qt::Key_Space);
        QTest::qWait(400);
        grab("o-space-make-live-confirm");
        key(Qt::Key_Return);   // Save, then activate
        QTest::qWait(1200);
        QFile log(root + "/cli.log");
        if (log.open(QIODevice::ReadOnly))
            for (const QByteArray &line : log.readAll().split('\n'))
                if (line.startsWith("sets activate") || line.startsWith("sets write"))
                    report("o: %s\n", line.left(24).constData());
    } else if (scenario == "p") {
        // An open set list owns the arrow keys; the pad selection stays put.
        key(Qt::Key_Down);
        const int before = deck.selected();
        if (openSetList()) {
            report("p: dialogOpen=%d\n", window->property("dialogOpen").toBool());
            key(Qt::Key_Down);
            key(Qt::Key_Right);
            report("p: selected before=%d after=%d %s\n", before, deck.selected(),
                    before == deck.selected() ? "OK" : "FAILED");
            grab("p-set-list-open");
            key(Qt::Key_Escape);
            QTest::qWait(500);
            report("p: after Esc dialogOpen=%d padKeys=%d focus=%s\n", window->property("dialogOpen").toBool(),
                    window->property("padKeys").toBool(), window->activeFocusItem()
                    ? window->activeFocusItem()->metaObject()->className() : "none");
            key(Qt::Key_Right);
            report("p: after closing, Right moves: selected=%d %s\n", deck.selected(),
                    deck.selected() == before + 1 ? "OK" : "FAILED");
        } else {
            report("p: no set menu FAILED\n");
        }
    } else if (scenario == "k") {
        key(Qt::Key_Down);
        key(Qt::Key_O, Qt::ControlModifier);
        QTest::qWait(300);
        report("k: folder='%s' crop open=%d\n", qPrintable(deck.folder()), window->property("dialogOpen").toBool());
        grab("k-cli-missing");
    } else if (scenario == "l") {
        grab("l-no-live-dir");
    } else if (scenario == "de-min") {
        window->resize(window->minimumSize());
        QTest::qWait(300);
        key(Qt::Key_Down);
        key(Qt::Key_Up);
        deck.setFace(2, "x", "Edit", "");
        window->setProperty("problem", "Speichern fehlgeschlagen: bad set: pages (ein recht langer Fehlertext, der umbrechen muss)");
        grab("de-min-size");
    } else if (scenario == "f") {
        grab("f-not-connected");
    } else if (scenario == "g") {
        grab("g-asleep");
    } else if (scenario == "h") {
        deck.setFace(2, "x", "Edit", "");
        QTest::qWait(500);
        key(Qt::Key_S, Qt::ControlModifier);
        QTest::qWait(800);
        report("after failed save dirty=%d\n", deck.dirty());
        grab("h-save-failed");
    } else if (scenario == "i") {
        // Up from the grid selects the pair above (control and strip cell);
        // Down comes back to the grid.
        key(Qt::Key_Down);
        key(Qt::Key_Up);
        key(Qt::Key_Right);
        report("i: selected=%d %s\n", deck.selected(), deck.selected() == 101 ? "OK" : "FAILED");
        grab("i-control");
        key(Qt::Key_Down);
        report("i: back down selected=%d %s\n", deck.selected(), deck.selected() == 1 ? "OK" : "FAILED");
        grab("i-grid");
    } else if (scenario == "j") {
        // Quit with edits: Save, then the window closes once the save lands.
        deck.setFace(1, "x", "Edit", "");
        QTest::qWait(400);
        key(Qt::Key_Q);
        QTest::qWait(300);
        report("dialogOpen=%d focus=%s\n", window->property("dialogOpen").toBool(),
                window->activeFocusItem() ? window->activeFocusItem()->metaObject()->className() : "none");
        key(Qt::Key_Return);
        QTest::qWait(1000);
        report("after Save+quit: dirty=%d visible=%d\n", deck.dirty(), window->isVisible());
    } else if (scenario == "pad") {
        // The default demo set, nothing selected. Then a press on the pad:
        // key 5 flashes white and comes back, and the drawing notices.
        grab("pad");
        auto *key5 = findItem(window->contentItem(), "padKey4");
        keyImage(liveDir + "/slot-05.png.tmp", 4, QColor("#ffffff"), true);
        QFile::remove(liveDir + "/slot-05.png");
        QFile::rename(liveDir + "/slot-05.png.tmp", liveDir + "/slot-05.png");
        QTest::qWait(700);
        keyImage(liveDir + "/slot-05.png.tmp", 4);
        QFile::remove(liveDir + "/slot-05.png");
        QFile::rename(liveDir + "/slot-05.png.tmp", liveDir + "/slot-05.png");
        QTest::qWait(700);
        const int presses = key5 ? key5->property("presses").toInt() : -1;
        report("pad: key 5 presses=%d %s\n", presses, presses == 1 ? "OK" : "FAILED");
    } else if (scenario == "pad-key") {
        deck.setFace(6, "moon", "Sleep", "blue");
        deck.setSelected(6);
        QTest::qWait(800);
        report("pad-key: selected=%d edited=%d %s\n", deck.selected(), deck.isEdited(6),
                deck.selected() == 6 && deck.isEdited(6) ? "OK" : "FAILED");
        grab("pad-key");
    } else if (scenario == "pad-knob") {
        deck.setSelected(17);   // strip cell 3: selects the knob pair
        QTest::qWait(300);
        report("pad-knob: selected=%d %s\n", deck.selected(), deck.selected() == 102 ? "OK" : "FAILED");
        grab("pad-knob");
    } else if (scenario == "pad-drop") {
        // What the library will drag (Task 8), made by hand: hover key 5
        // (index 4), take a shot, then drop.
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            Item {
                width: 2; height: 2
                Drag.keys: ["berth/action"]
                Drag.hotSpot.x: 1; Drag.hotSpot.y: 1
                property var entry: ({title: "Terminal", icon: "terminal", color: "green",
                                      kind: "command", value: "omarchy-launch-terminal"})
                function start() { Drag.active = true }
                function finish() { return Drag.drop() }
            })", QUrl());
        auto *drag = qobject_cast<QQuickItem *>(component.create(engine.rootContext()));
        auto *target = findItem(window->contentItem(), "padKey4");
        if (!drag || !target) {
            report("pad-drop: no drag item or key FAILED %s\n", qPrintable(component.errorString()));
        } else {
            drag->setParentItem(window->contentItem());
            const QPointF c = target->mapToScene(QPointF(target->width() / 2, target->height() / 2));
            drag->setPosition(c - QPointF(1, 1) - QPointF(20, 0));
            QMetaObject::invokeMethod(drag, "start");
            QTest::qWait(50);
            drag->setPosition(c - QPointF(1, 1));
            QTest::qWait(300);
            report("pad-drop: hovering dragOver=%d\n", target->property("dragOver").toBool());
            grab("pad-drop");
            QVariant action;
            QMetaObject::invokeMethod(drag, "finish", Q_RETURN_ARG(QVariant, action));
            QTest::qWait(400);
            const QString command = deck.item(4).value("command").toString();
            report("pad-drop: drop action=%d item(4).command=%s selected=%d %s\n", action.toInt(),
                    qPrintable(command), deck.selected(),
                    command == "omarchy-launch-terminal" && deck.selected() == 4 ? "OK" : "FAILED");
            grab("pad-drop-settled");
            delete drag;
        }
    } else if (scenario == "knob-burst") {
        // Ten turns 20 ms apart. LiveView reads the file on change and on its
        // poll, so writes may merge; each signal seen is one detent.
        int seen = 0;
        QObject::connect(&live, &LiveView::input, [&seen](const QString &id) {
            if (id == "knob_ccw")
                ++seen;
        });
        for (int i = 1; i <= 10; ++i) {
            writeState(liveDir, true, false, {}, {}, QJsonObject{{"id", "knob_ccw"}, {"at", 1000.0 + i * 0.02}});
            QTest::qWait(20);
        }
        QTest::qWait(150);
        auto *knob = findItem(window->contentItem(), "padKnob");
        const double angle = knob ? knob->property("angle").toDouble() : -1;
        const double shown = knob ? knob->property("shownAngle").toDouble() : -1;
        const bool turning = knob && knob->property("turning").toBool();
        window->grabWindow().save(out + "/knob-burst.png");
        report("saved knob-burst\n");
        report("knob-burst: signals=%d angle=%g shown=%g turning=%d %s\n", seen, angle, shown, turning,
                seen > 0 && angle == 15.0 * seen && shown == angle && !turning ? "OK" : "FAILED");
    } else if (scenario == "pad-small") {
        window->resize(900, 640);
        QTest::qWait(300);
        report("pad-small: window %dx%d\n", window->width(), window->height());
        deck.setSelected(100);
        // The round buttons' captions are short and fit their column.
        for (int c : {100, 101}) {
            auto *caption = findItem(window->contentItem(), QString("padCaption%1").arg(c));
            const bool fits = caption && caption->isVisible() && !caption->property("truncated").toBool();
            report("pad-small: caption %d='%s' fits=%d %s\n", c,
                   caption ? qPrintable(caption->property("text").toString()) : "?", fits, fits ? "OK" : "FAILED");
        }
        grab("pad-small");
        // Pad settings at the smallest window: every control fits.
        deck.setSelected(deck.padIndex());
        QTest::qWait(400);
        const QString bad = padSettingsFit();
        report("pad-small: pad settings problems=[%s] %s\n", qPrintable(bad), bad.isEmpty() ? "OK" : "FAILED");
        grab("pad-small-settings");
    } else if (scenario == "de-pad-small") {
        // German at the smallest window, the service stopped: the longest
        // words and the note all fit.
        window->resize(900, 640);
        QTest::qWait(300);
        deck.setSelected(deck.padIndex());
        QTest::qWait(1200);
        auto *note = item("padSettingsNote");
        const QString bad = padSettingsFit();
        report("de-pad-small: note='%s' problems=[%s] %s\n", note ? qPrintable(note->property("text").toString()) : "?",
               qPrintable(bad), note && note->isVisible() && note->property("text").toString().startsWith("Pad-Dienst gestoppt")
                       && bad.isEmpty() ? "OK" : "FAILED");
        grab("de-pad-small");
    } else if (scenario == "pad-select") {
        // A click on the case, clear of every key, screen and control,
        // selects the pad; a key's click still selects the key.
        auto *body = item("padBody");
        auto *padInspector = item("padInspector");
        if (!body || !padInspector) {
            report("pad-select: no pad body or inspector FAILED\n");
        } else {
            const QPoint beside = body->mapToScene(QPointF(body->width() * 0.06, body->height() * 0.7)).toPoint();
            QTest::mouseMove(window, beside);
            QTest::qWait(200);
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, beside);
            QTest::qWait(400);
            report("pad-select: case click selected=%d padIndex=%d inspector visible=%d opacity=%g %s\n",
                   deck.selected(), deck.padIndex(), padInspector->isVisible(), padInspector->opacity(),
                   deck.selected() == deck.padIndex() && padInspector->isVisible() && padInspector->opacity() == 1
                       ? "OK" : "FAILED");
            grab("pad-select");
            // The corner outside the rounded slab is not the case.
            deck.setSelected(-1);
            QTest::qWait(100);
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, body->mapToScene(QPointF(1, body->height() - 1)).toPoint());
            QTest::qWait(100);
            report("pad-select: corner click selected=%d %s\n", deck.selected(), deck.selected() == -1 ? "OK" : "FAILED");
            // Between two strip screens: a near miss, the selection stays.
            deck.setSelected(deck.padIndex());
            auto *cell0 = item("screen15"), *cell1 = item("screen16");
            if (cell0 && cell1) {
                const QPointF a = cell0->mapToScene(QPointF(cell0->width(), cell0->height() / 2));
                const QPointF b = cell1->mapToScene(QPointF(0, cell1->height() / 2));
                QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, ((a + b) / 2).toPoint());
                QTest::qWait(100);
            }
            report("pad-select: strip gap click selected=%d %s\n", deck.selected(),
                   cell0 && cell1 && deck.selected() == deck.padIndex() ? "OK" : "FAILED");
            // Between two keys: also a near miss, the selection stays.
            deck.setSelected(deck.padIndex());
            auto *k0 = item("padKey0"), *k1 = item("padKey1");
            if (k0 && k1) {
                const QPointF a = k0->mapToScene(QPointF(k0->width(), k0->height() / 2));
                const QPointF b = k1->mapToScene(QPointF(0, k1->height() / 2));
                QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, ((a + b) / 2).toPoint());
                QTest::qWait(100);
            }
            report("pad-select: key gap click selected=%d %s\n", deck.selected(),
                   k0 && k1 && deck.selected() == deck.padIndex() ? "OK" : "FAILED");
            // Keys and the knob keep their own clicks.
            if (auto *key4 = item("padKey4"))
                clickItem(key4);
            QTest::qWait(400);
            auto *keyInspector = item("keyInspector");
            report("pad-select: key click selected=%d key editor=%d pad editor visible=%d %s\n", deck.selected(),
                   keyInspector && keyInspector->isVisible() && keyInspector->opacity() == 1, padInspector->isVisible(),
                   deck.selected() == 4 && keyInspector && keyInspector->opacity() == 1 && !padInspector->isVisible()
                       ? "OK" : "FAILED");
            if (auto *knob = item("padKnob"))
                clickItem(knob);
            QTest::qWait(200);
            report("pad-select: knob click selected=%d %s\n", deck.selected(), deck.selected() == 102 ? "OK" : "FAILED");
        }
    } else if (scenario == "pad-brightness" || scenario == "pad-stopped") {
        // Dragged from 100 (80 when stopped) to 40: the pad gets 40, and it is
        // not a set edit. With the service stopped the change still lands and
        // the note says when it shows.
        deck.setSelected(deck.padIndex());
        QTest::qWait(600);
        auto *slider = item("padBrightness");
        const int from = scenario == "pad-brightness" ? 100 : 80;
        if (!slider) {
            report("%s: no slider FAILED\n", qPrintable(scenario));
        } else {
            report("%s: before value=%g enabled=%d %s\n", qPrintable(scenario), slider->property("value").toReal(),
                   slider->isEnabled(), slider->property("value").toInt() == from && slider->isEnabled() ? "OK" : "FAILED");
            QFile::remove(root + "/cli.log");
            dragSlider(slider, from, 40);
            QTest::qWait(800);
            const QStringList writes = cliLog().split('\n').filter("sets pad --brightness");
            auto *save = item("saveButton");
            report("%s: fake=%d property=%d slider=%g writes=%lld unsaved=%d save enabled=%d %s\n", qPrintable(scenario),
                   padState().value("brightness").toInt(), padSettings.brightness(), slider->property("value").toReal(),
                   qint64(writes.size()), deck.unsavedCount(), save ? save->isEnabled() : -1,
                   padState().value("brightness").toInt() == 40 && padSettings.brightness() == 40
                       && slider->property("value").toInt() == 40 && writes.size() <= 6 && deck.unsavedCount() == 0
                       && save && !save->isEnabled() ? "OK" : "FAILED");
            if (scenario == "pad-stopped") {
                auto *note = item("padSettingsNote");
                const QString text = note ? note->property("text").toString() : QString();
                report("pad-stopped: note='%s' %s\n", qPrintable(text),
                       note && note->isVisible() && text.contains("stopped") ? "OK" : "FAILED");
                grab("pad-stopped");
            }
        }
    } else if (scenario == "pad-style") {
        deck.setSelected(deck.padIndex());
        QTest::qWait(600);
        auto *neon = item("padStyle-neon");
        auto *neonLabel = item("padStyleLabel-neon"), *slateLabel = item("padStyleLabel-slate");
        if (!neon || !neonLabel || !slateLabel) {
            report("pad-style: no segments FAILED\n");
        } else {
            report("pad-style: before slate selected=%d %s\n", item("padStyle-slate")->property("selected").toBool(),
                   item("padStyle-slate")->property("selected").toBool() ? "OK" : "FAILED");
            clickItem(neon);
            QTest::qWait(800);
            const QColor accent(theme.property("accent").toString());
            const QColor shown = neonLabel->property("color").value<QColor>();
            const QColor other = slateLabel->property("color").value<QColor>();
            report("pad-style: fake=%s selected=%d label=%s accent=%s slate label=%s unsaved=%d %s\n",
                   qPrintable(padState().value("style").toString()), neon->property("selected").toBool(),
                   qPrintable(shown.name()), qPrintable(accent.name()), qPrintable(other.name()), deck.unsavedCount(),
                   padState().value("style") == "neon" && neon->property("selected").toBool() && shown == accent
                       && other != accent && deck.unsavedCount() == 0 ? "OK" : "FAILED");
            grab("pad-style");
            // The segments are radio buttons: Left and Right move and apply the choice.
            QMetaObject::invokeMethod(neon, "forceActiveFocus");
            QTest::qWait(100);
            key(Qt::Key_Left);
            QTest::qWait(500);
            const bool left = padState().value("style") == "slate" && item("padStyle-slate")->property("selected").toBool()
                              && item("padStyle-slate")->hasActiveFocus();
            key(Qt::Key_Right);
            key(Qt::Key_Right);
            QTest::qWait(500);
            const bool right = padState().value("style") == "vivid" && item("padStyle-vivid")->property("selected").toBool();
            key(Qt::Key_Right);   // at the end: stays
            QTest::qWait(300);
            report("pad-style: Left -> slate=%d, Right Right -> vivid=%d, end stays=%d %s\n", left, right,
                   padState().value("style") == "vivid", left && right && padState().value("style") == "vivid" ? "OK" : "FAILED");
        }
    } else if (scenario == "pad-follow") {
        // pad.yaml changed elsewhere (the Appearance panel): the slider and
        // the style follow within a second, and nothing is written back.
        deck.setSelected(deck.padIndex());
        QTest::qWait(600);
        QFile::remove(root + "/cli.log");
        writeFile(padFile, R"({"brightness": 35, "style": "vivid", "keepalive_seconds": 2.0, "clear_on_exit": false})" "\n");
        writeFile(setsRoot + "/pad.yaml", "brightness: 35\nstyle: vivid\nclear_on_exit: false\n");
        auto *slider = item("padBrightness");
        QElapsedTimer waited;
        waited.start();
        while (waited.elapsed() < 1000 && !(slider && slider->property("value").toInt() == 35))
            QTest::qWait(20);
        const qint64 ms = waited.elapsed();
        QTest::qWait(300);
        auto *vivid = item("padStyle-vivid");
        auto *check = item("padClearOnExit");
        const QString log = cliLog();
        const bool wrote = log.contains("--brightness") || log.contains("--style") || log.contains("clear-on-exit");
        report("pad-follow: slider=%g after %lld ms vivid=%d checked=%d wrote=%d %s\n",
               slider ? slider->property("value").toReal() : -1, ms, vivid && vivid->property("selected").toBool(),
               check && check->property("checked").toBool(), wrote,
               slider && slider->property("value").toInt() == 35 && ms < 1000 && vivid
                       && vivid->property("selected").toBool() && check && !check->property("checked").toBool() && !wrote
                   ? "OK" : "FAILED");
    } else if (scenario == "pad-tooold") {
        // A service without `sets pad`: the controls are off and say why.
        deck.setSelected(deck.padIndex());
        QTest::qWait(800);
        QStringList on;
        for (const QString &name : {QString("padBrightness"), QString("padStyle-neon"), QString("padClearOnExit")})
            if (!item(name) || item(name)->isEnabled())
                on << name;
        auto *note = item("padSettingsNote");
        const QString text = note ? note->property("text").toString() : QString();
        report("pad-tooold: enabled=[%s] note='%s' %s\n", qPrintable(on.join(", ")), qPrintable(text),
               on.isEmpty() && note && note->isVisible() && text == Driver::tooOldMessage() ? "OK" : "FAILED");
        grab("pad-tooold");
    } else if (scenario == "pad-keys") {
        // Esc then P selects the pad; Enter and the arrows reach its slider;
        // Delete, Ctrl+O and Space do nothing to the set; Down goes to key 0.
        // Opened on a set that is not live, where Space would otherwise activate.
        deck.load("work");
        QTest::qWait(1200);
        deck.setSelected(0);
        QTest::qWait(200);
        key(Qt::Key_Escape);
        key(Qt::Key_P);
        QTest::qWait(300);
        report("pad-keys: Esc, P selected=%d %s\n", deck.selected(), deck.selected() == deck.padIndex() ? "OK" : "FAILED");
        key(Qt::Key_Return);
        auto *slider = item("padBrightness");
        const bool sliderFocus = slider && slider->hasActiveFocus();
        key(Qt::Key_Right);
        QTest::qWait(400);
        report("pad-keys: Enter focus slider=%d, Right -> brightness=%d fake=%d selected=%d %s\n", sliderFocus,
               padSettings.brightness(), padState().value("brightness").toInt(), deck.selected(),
               sliderFocus && padSettings.brightness() == 81 && padState().value("brightness").toInt() == 81
                       && deck.selected() == deck.padIndex() ? "OK" : "FAILED");
        key(Qt::Key_Escape);
        QTest::qWait(100);
        QFile::remove(root + "/cli.log");
        const QVariantMap key0 = deck.item(0), knob = deck.item(102);
        key(Qt::Key_Delete);
        key(Qt::Key_O, Qt::ControlModifier);
        key(Qt::Key_Space);
        QTest::qWait(500);
        const QString log = cliLog();
        report("pad-keys: Delete, Ctrl+O, Space: padKeys=%d dirty=%d canUndo=%d dialogOpen=%d key0 same=%d knob same=%d "
               "log='%s' selected=%d %s\n", window->property("padKeys").toBool(), deck.dirty(), deck.canUndo(),
               window->property("dialogOpen").toBool(), deck.item(0) == key0, deck.item(102) == knob,
               qPrintable(log.trimmed()), deck.selected(),
               window->property("padKeys").toBool() && !deck.dirty() && !deck.canUndo()
                       && !window->property("dialogOpen").toBool() && deck.item(0) == key0 && deck.item(102) == knob
                       && !log.contains("sets write") && !log.contains("sets activate") && !log.contains("sets pad")
                       && deck.selected() == deck.padIndex() ? "OK" : "FAILED");
        key(Qt::Key_Down);
        report("pad-keys: Down selected=%d %s\n", deck.selected(), deck.selected() == 0 ? "OK" : "FAILED");
        // Typed into the search, "p" is text and the selection stays.
        if (auto *panel = item("actionLibrary"))
            QMetaObject::invokeMethod(panel, "focusSearch");
        QTest::qWait(100);
        QTest::keyClick(window, 'p');
        QTest::qWait(100);
        auto *search = item("librarySearch");
        report("pad-keys: p in search='%s' selected=%d %s\n", search ? qPrintable(search->property("text").toString()) : "?",
               deck.selected(), search && search->property("text").toString() == "p" && deck.selected() == 0
                   ? "OK" : "FAILED");
    } else if (scenario == "pad-away") {
        // Off while away: one click, and the pad has it. Not a set edit.
        deck.setSelected(deck.padIndex());
        QTest::qWait(600);
        auto *away = item("padAwayOff");
        if (!away) {
            report("pad-away: no checkbox FAILED\n");
        } else {
            report("pad-away: before checked=%d fake=%d %s\n", away->property("checked").toBool(),
                   padState().value("away_off").toBool(),
                   !away->property("checked").toBool() && !padState().value("away_off").toBool() ? "OK" : "FAILED");
            clickItem(away);
            QTest::qWait(800);
            report("pad-away: after checked=%d fake=%d property=%d unsaved=%d %s\n", away->property("checked").toBool(),
                   padState().value("away_off").toBool(), padSettings.awayOff(), deck.unsavedCount(),
                   away->property("checked").toBool() && padState().value("away_off").toBool() && padSettings.awayOff()
                       && deck.unsavedCount() == 0 ? "OK" : "FAILED");
            grab("pad-away");
        }
    } else if (scenario == "pad-night") {
        // The night slider only moves once Dim at night is ticked; dragged to
        // 30, the pad has 30. Not a set edit.
        deck.setSelected(deck.padIndex());
        QTest::qWait(600);
        auto *dim = item("padNightDim");
        auto *slider = item("padNightBrightness");
        if (!dim || !slider) {
            report("pad-night: no checkbox or slider FAILED\n");
        } else {
            report("pad-night: before slider enabled=%d value=%g %s\n", slider->isEnabled(),
                   slider->property("value").toReal(),
                   !slider->isEnabled() && slider->property("value").toInt() == 25 ? "OK" : "FAILED");
            grab("pad-night-off");
            // A drag on the slider while it is off changes nothing.
            QFile::remove(root + "/cli.log");
            dragSlider(slider, 25, 60);
            QTest::qWait(400);
            report("pad-night: drag while off writes=%lld value=%g %s\n",
                   qint64(cliLog().split('\n').filter("--night-brightness").size()), slider->property("value").toReal(),
                   cliLog().split('\n').filter("--night-brightness").isEmpty() && slider->property("value").toInt() == 25
                       ? "OK" : "FAILED");
            clickItem(dim);
            QTest::qWait(800);
            report("pad-night: ticked fake night_dim=%d slider enabled=%d %s\n", padState().value("night_dim").toBool(),
                   slider->isEnabled(), padState().value("night_dim").toBool() && slider->isEnabled() ? "OK" : "FAILED");
            dragSlider(slider, 25, 30);
            QTest::qWait(800);
            auto *value = item("padNightBrightnessValue");
            report("pad-night: fake=%d property=%d slider=%g shown='%s' unsaved=%d %s\n",
                   padState().value("night_brightness").toInt(), padSettings.nightBrightness(),
                   slider->property("value").toReal(), value ? qPrintable(value->property("text").toString()) : "?",
                   deck.unsavedCount(),
                   padState().value("night_brightness").toInt() == 30 && padSettings.nightBrightness() == 30
                       && value && value->property("text").toString() == "30%" && deck.unsavedCount() == 0
                       ? "OK" : "FAILED");
            grab("pad-night");
        }
    } else if (scenario.startsWith("rules-")) {
        // The rule editor, opened from Pad settings.
        deck.setSelected(deck.padIndex());
        QTest::qWait(600);
        auto *button = item("padAppRules");
        auto *buttonText = item("padAppRulesText");
        const int before = scenario == "rules-add" ? 0 : 2;
        report("%s: row says '%s' %s\n", qPrintable(scenario),
               buttonText ? qPrintable(buttonText->property("text").toString()) : "?",
               buttonText && buttonText->property("text").toString() == QString("%1 rules").arg(before) ? "OK" : "FAILED");
        if (button)
            clickItem(button);
        QTest::qWait(600);
        auto *dialog = rulesDialog();
        const bool open = dialog && dialog->isVisible() && dialog->opacity() > 0.99;
        report("%s: editor open=%d %s\n", qPrintable(scenario), open, open ? "OK" : "FAILED");
        auto rulesFile = [&] {
            QFile f(root + "/rules");
            return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
        };
        if (scenario == "rules-add") {
            auto *empty = item("appRulesEmpty");
            report("rules-add: empty word shown=%d %s\n", empty && empty->isVisible(),
                   empty && empty->isVisible() ? "OK" : "FAILED");
            // The app picker lists the open apps, Berth left out.
            auto *appPicker = item("appRuleApp");
            if (appPicker)
                clickItem(appPicker->property("indicator").value<QQuickItem *>());
            QTest::qWait(500);
            auto *code = findText(window->contentItem(), "Code");
            const bool berth = findText(window->contentItem(), "Berth") != nullptr;
            const bool firefox = findText(window->contentItem(), "Firefox") != nullptr;
            report("rules-add: apps listed code=%d firefox=%d berth=%d %s\n", code != nullptr, firefox, berth,
                   code && firefox && !berth ? "OK" : "FAILED");
            grab("rules-add-apps");
            if (code)
                clickItem(code);
            QTest::qWait(400);
            // The set picker: Work.
            auto *setPicker = item("appRuleSet");
            if (setPicker)
                clickItem(setPicker);
            QTest::qWait(500);
            if (auto *work = findText(window->contentItem(), "Work"))
                clickItem(work);
            QTest::qWait(400);
            report("rules-add: app='%s' set='%s' %s\n",
                   appPicker ? qPrintable(appPicker->property("editText").toString()) : "?",
                   setPicker ? qPrintable(setPicker->property("currentValue").toString()) : "?",
                   appPicker && appPicker->property("editText") == "code" && setPicker
                           && setPicker->property("currentValue") == "work" ? "OK" : "FAILED");
            if (auto *add = item("appRuleAdd"))
                clickItem(add);
            QTest::qWait(1000);
            auto *row = item("appRuleRow-code");
            report("rules-add: fake rules='%s' row=%d app field='%s' %s\n", qPrintable(rulesFile()), row != nullptr,
                   appPicker ? qPrintable(appPicker->property("editText").toString()) : "?",
                   rulesFile() == "code work" && row && appPicker && appPicker->property("editText").toString().isEmpty()
                       ? "OK" : "FAILED");
            // A typed window class works too, and Return adds it.
            if (appPicker) {
                QMetaObject::invokeMethod(appPicker, "takeFocus");
                for (char c : QByteArray("Kitty"))
                    QTest::keyClick(window, c, c >= 'A' && c <= 'Z' ? Qt::ShiftModifier : Qt::NoModifier);
                QTest::qWait(100);
                report("rules-add: typed '%s' focus=%s\n", qPrintable(appPicker->property("editText").toString()),
                       qPrintable(focusName()));
                key(Qt::Key_Return);
            }
            QTest::qWait(1000);
            report("rules-add: typed rules='%s' %s\n", qPrintable(rulesFile().replace('\n', '|')),
                   rulesFile() == "code work\nkitty work" && item("appRuleRow-kitty") ? "OK" : "FAILED");
            grab("rules-add");
            // Changing a rule's set in place replaces it.
            if (auto *rowSet = item("appRuleRowSet-code")) {
                clickItem(rowSet);
                QTest::qWait(500);
                if (auto *travel = findText(window->contentItem(), "Travel"))
                    clickItem(travel);
            }
            QTest::qWait(1000);
            report("rules-add: changed rules='%s' %s\n", qPrintable(rulesFile().replace('\n', '|')),
                   rulesFile() == "kitty work\ncode travel" ? "OK" : "FAILED");
            key(Qt::Key_Escape);
            QTest::qWait(500);
            report("rules-add: closed=%d row says '%s' unsaved=%d %s\n", !dialog->isVisible(),
                   buttonText ? qPrintable(buttonText->property("text").toString()) : "?", deck.unsavedCount(),
                   !dialog->isVisible() && buttonText && buttonText->property("text") == "2 rules"
                       && deck.unsavedCount() == 0 ? "OK" : "FAILED");
        } else if (scenario == "rules-remove") {
            auto *remove = item("appRuleRemove-code");
            if (remove)
                clickItem(remove);
            QTest::qWait(1000);
            report("rules-remove: fake rules='%s' code row=%d firefox row=%d %s\n", qPrintable(rulesFile()),
                   item("appRuleRow-code") != nullptr, item("appRuleRow-firefox") != nullptr,
                   remove && rulesFile() == "firefox travel" && !item("appRuleRow-code") && item("appRuleRow-firefox")
                       ? "OK" : "FAILED");
            grab("rules-remove");
        } else if (scenario == "rules-refused") {
            // A refused change leaves the row showing the set it still has.
            auto *rowSet = item("appRuleRowSet-code");
            if (rowSet) {
                clickItem(rowSet);
                QTest::qWait(500);
                if (auto *travel = findText(window->contentItem(), "Travel"))
                    clickItem(travel);
            }
            QTest::qWait(1000);
            report("rules-refused: fake rules='%s' row shows '%s' value='%s' error='%s' %s\n",
                   qPrintable(rulesFile().replace('\n', '|')),
                   rowSet ? qPrintable(rowSet->property("displayText").toString()) : "?",
                   rowSet ? qPrintable(rowSet->property("currentValue").toString()) : "?",
                   qPrintable(appRules.error()),
                   rowSet && rulesFile() == "code work\nfirefox travel" && rowSet->property("displayText") == "Work"
                           && rowSet->property("currentValue") == "work" && !appRules.error().isEmpty()
                       ? "OK" : "FAILED");
            grab("rules-refused");
        } else if (scenario == "rules-missing") {
            auto *missing = item("appRuleMissing-org.gnome.nautilus");
            auto *fine = item("appRuleMissing-code");
            auto *picker = item("appRuleRowSet-org.gnome.nautilus");
            report("rules-missing: marked=%d text='%s' shows='%s' other marked=%d %s\n", missing && missing->isVisible(),
                   missing ? qPrintable(missing->property("text").toString()) : "?",
                   picker ? qPrintable(picker->property("displayText").toString()) : "?", fine && fine->isVisible(),
                   missing && missing->isVisible() && missing->property("text") == "Set is missing" && picker
                           && picker->property("displayText") == "gone" && fine && !fine->isVisible()
                       ? "OK" : "FAILED");
            grab("rules-missing");
        }
    } else if (scenario == "live-by-app") {
        // An app rule puts Work on the pad while Daily is picked: the pill
        // names Work and Code, and the editor keeps Daily, edits and all.
        auto byApp = [&](const char *set, const char *setName, const char *app) {
            QJsonObject o{{"connected", true}, {"asleep", false}, {"set", set}, {"set_name", setName},
                          {"picked", "daily"}, {"by_app", app ? QJsonValue(app) : QJsonValue()}};
            writeFile(liveDir + "/state.json.tmp", QJsonDocument(o).toJson());
            QFile::remove(liveDir + "/state.json");
            QFile::rename(liveDir + "/state.json.tmp", liveDir + "/state.json");
        };
        QTest::qWait(400);
        report("live-by-app: before folder='%s' status='%s' %s\n", qPrintable(deck.folder()), qPrintable(statusText()),
               deck.folder() == "daily" && statusText() == "Live on your pad" ? "OK" : "FAILED");
        // Clean: still no reload.
        byApp("work", "Work", "code");
        QTest::qWait(1200);
        report("live-by-app: clean folder='%s' status='%s' action='%s' %s\n", qPrintable(deck.folder()),
               qPrintable(statusText()), qPrintable(statusAction()),
               deck.folder() == "daily" && statusText() == "On your pad: Work, for Code" && statusAction().isEmpty()
                   ? "OK" : "FAILED");
        // Space has nothing to do: the open set is the picked one.
        QFile::remove(root + "/cli.log");
        key(Qt::Key_Space);
        QTest::qWait(400);
        report("live-by-app: space activated=%d %s\n", cliLog().contains("activate"),
               !cliLog().contains("activate") ? "OK" : "FAILED");
        // Back to Daily, an edit made, then another app switch.
        byApp("daily", "Daily", nullptr);
        QTest::qWait(1000);
        deck.setFace(3, "star", "Edited", "");
        QTest::qWait(300);
        byApp("work", "Work", "code");
        QTest::qWait(1200);
        auto *count = item("unsavedCount");
        report("live-by-app: edited folder='%s' unsaved=%d label='%s' count shown=%d status='%s' %s\n",
               qPrintable(deck.folder()), deck.unsavedCount(), qPrintable(deck.item(3).value("label").toString()),
               count && count->isVisible(), qPrintable(statusText()),
               deck.folder() == "daily" && deck.unsavedCount() == 1 && deck.item(3).value("label") == "Edited" && count
                       && count->isVisible() && statusText() == "On your pad: Work, for Code" ? "OK" : "FAILED");
        // There is room: the words are whole.
        auto *words = item("statusText");
        report("live-by-app: pill words cut=%d %s\n", words && words->property("truncated").toBool(),
               words && !words->property("truncated").toBool() ? "OK" : "FAILED");
        grab("live-by-app");
        // With Work open, the pill goes green: the open set is on the pad.
        deck.revert();
        deck.load("work");
        QTest::qWait(1200);
        auto *pill = item("statusPill");
        const QColor tone = pill ? pill->property("tone").value<QColor>() : QColor();
        report("live-by-app: work open status='%s' action='%s' tone=%s %s\n", qPrintable(statusText()),
               qPrintable(statusAction()), qPrintable(tone.name()),
               statusText() == "On your pad: Work, for Code" && statusAction() == "Make live"
                       && tone == QColor("#32d74b") ? "OK" : "FAILED");
        grab("live-by-app-work");
        // The app leaves the front: the pill is as before.
        byApp("daily", "Daily", nullptr);
        QTest::qWait(1000);
        report("live-by-app: after status='%s' folder='%s' %s\n", qPrintable(statusText()), qPrintable(deck.folder()),
               statusText() == "Not live, just editing" && deck.folder() == "work" ? "OK" : "FAILED");
    } else if (scenario.endsWith("pad-desktop")) {
        // What the service sees of the desktop, at the smallest window: night
        // light on says the pad is dimmed now; no Hyprland says what needs it.
        const bool de = scenario.startsWith("de");
        auto desktop = [&](bool night, const char *available) {
            QJsonObject o{{"connected", true}, {"asleep", false}, {"set", "daily"}, {"set_name", "Daily"},
                          {"night", night}, {"desktop", available}};
            writeFile(liveDir + "/state.json.tmp", QJsonDocument(o).toJson());
            QFile::remove(liveDir + "/state.json");
            QFile::rename(liveDir + "/state.json.tmp", liveDir + "/state.json");
        };
        auto text = [&](const char *name) {
            auto *it = item(name);
            return it && it->isVisible() ? it->property("text").toString() : QString();
        };
        window->resize(900, 640);
        desktop(true, "ok");
        QTest::qWait(300);
        deck.setSelected(deck.padIndex());
        QTest::qWait(1200);
        const QString nightOn = de ? "Das Nachtlicht ist an, also nutzt das Pad jetzt die Nachthelligkeit."
                                   : "Night light is on, so the pad uses night brightness now.";
        QString bad = padSettingsFit();
        report("%s: night note='%s' settings note='%s' problems=[%s] %s\n", qPrintable(scenario),
               qPrintable(text("padNightNote")), qPrintable(text("padSettingsNote")), qPrintable(bad),
               text("padNightNote") == nightOn && text("padSettingsNote").isEmpty() && bad.isEmpty() ? "OK" : "FAILED");
        grab(scenario + "-night");
        // Night light off: the plain hint again.
        desktop(false, "ok");
        QTest::qWait(1200);
        report("%s: day note='%s' %s\n", qPrintable(scenario), qPrintable(text("padNightNote")),
               text("padNightNote") != nightOn && !text("padNightNote").isEmpty() ? "OK" : "FAILED");
        // No Hyprland while night dimming is on: the note says what needs it.
        desktop(false, "unavailable");
        QTest::qWait(1200);
        const QString hypr = de ? "Abwesenheit, Nacht und App-Regeln brauchen Hyprland."
                                : "Away, night and app rules need Hyprland.";
        bad = padSettingsFit();
        report("%s: no Hyprland note='%s' problems=[%s] %s\n", qPrintable(scenario), qPrintable(text("padSettingsNote")),
               qPrintable(bad), text("padSettingsNote") == hypr && bad.isEmpty() ? "OK" : "FAILED");
        grab(scenario + "-nohyprland");
        // Nothing that needs Hyprland is on: no note.
        padSettings.setNightDim(false);
        QTest::qWait(1200);
        report("%s: nothing on, settings note='%s' %s\n", qPrintable(scenario), qPrintable(text("padSettingsNote")),
               text("padSettingsNote").isEmpty() ? "OK" : "FAILED");
    } else if (scenario.endsWith("pad-small-more")) {
        // The smallest window: every pad setting fits, and so does the rule
        // editor, in English and in German.
        const bool de = scenario.startsWith("de");
        window->resize(900, 640);
        QTest::qWait(300);
        deck.setSelected(deck.padIndex());
        QTest::qWait(1000);
        const QString bad = padSettingsFit();
        auto *body = item("padBody");
        const QRectF padBox = body ? body->mapRectToScene(QRectF(0, 0, body->width(), body->height())) : QRectF();
        auto *area = item("inspectorArea");
        const qreal top = area ? area->mapToScene(QPointF(0, 0)).y() : 0;
        report("%s: problems=[%s] pad bottom=%g inspector top=%g %s\n", qPrintable(scenario), qPrintable(bad),
               padBox.bottom(), top, bad.isEmpty() && body && padBox.bottom() <= top ? "OK" : "FAILED");
        grab(scenario + "-settings");
        if (auto *button = item("padAppRules"))
            clickItem(button);
        QTest::qWait(800);
        QStringList clipped;
        auto *dialog = rulesDialog();
        const QRectF win(0, 0, window->width(), window->height());
        const QRectF box = dialog ? dialog->mapRectToScene(QRectF(0, 0, dialog->width(), dialog->height())) : QRectF();
        if (!dialog || !dialog->isVisible())
            clipped << "dialog not open";
        else if (!win.contains(box))
            clipped << "dialog outside window";
        for (const QString &name : {QString("appRuleRow-code"), QString("appRuleRow-org.gnome.nautilus"),
                                    QString("appRuleMissing-org.gnome.nautilus"), QString("appRuleRowSet-code"),
                                    QString("appRuleRemove-code"), QString("appRuleApp"), QString("appRuleSet"),
                                    QString("appRuleAdd"), QString("appRuleName-code")}) {
            auto *it = item(name);
            if (!it) {
                clipped << name + " missing";
                continue;
            }
            const QRectF r = it->mapRectToScene(QRectF(0, 0, it->width(), it->height()));
            if (!box.contains(r))
                clipped << name + " outside";
            if (it->property("truncated").toBool())
                clipped << name + " truncated";
            if (auto *label = it->property("contentItem").value<QQuickItem *>())
                if (label->property("truncated").toBool())
                    clipped << name + " label truncated";
        }
        auto *missing = item("appRuleMissing-org.gnome.nautilus");
        const QString missingText = missing ? missing->property("text").toString() : QString();
        report("%s: editor problems=[%s] missing='%s' %s\n", qPrintable(scenario), qPrintable(clipped.join(", ")),
               qPrintable(missingText),
               clipped.isEmpty() && missingText == (de ? "Satz fehlt" : "Set is missing") ? "OK" : "FAILED");
        grab(scenario + "-rules");
    } else if (scenario == "no-sets" || scenario == "no-sets-small") {
        // An empty list: "No sets yet" and a New set button take the pad's
        // place; the button makes a set and the editor appears.
        const bool small = scenario == "no-sets-small";
        if (small)
            window->resize(900, 640);
        QTest::qWait(1200);
        auto shown = [&](QQuickItem *it) { return it && it->isVisible() && it->opacity() > 0.99; };
        QQuickItem *empty = item("emptyState"), *button = item("emptyNewSet");
        const QString want = small ? "Noch keine Sätze" : "No sets yet";
        const bool texts = empty && showsText(empty, want);
        QStringList bad;
        const QRectF win(0, 0, window->width(), window->height());
        for (QQuickItem *it : {empty, button}) {
            if (!shown(it)) {
                bad << "missing";
                continue;
            }
            if (!win.contains(it->mapRectToScene(QRectF(0, 0, it->width(), it->height()))))
                bad << "outside";
            for (QQuickItem *t : {it, it->property("contentItem").value<QQuickItem *>()})
                if (t && t->property("truncated").toBool())
                    bad << "truncated";
        }
        const QString buttonText = button ? button->property("text").toString() : QString();
        report("%s: empty shown=%d text=%d button='%s' problems=[%s] folder='%s' %s\n", qPrintable(scenario),
               shown(empty), texts, qPrintable(buttonText), qPrintable(bad.join(", ")), qPrintable(deck.folder()),
               shown(empty) && texts && buttonText == (small ? "Neuer Satz" : "New set") && bad.isEmpty()
                       && deck.folder().isEmpty() ? "OK" : "FAILED");
        report("%s: version %s %s\n", qPrintable(scenario), BERTH_VERSION,
               QString(BERTH_VERSION) == "0.10.0" ? "OK" : "FAILED");
        grab(scenario + "-empty");
        if (button)
            clickItem(button);
        QTest::qWait(500);
        for (QChar ch : QString("Evening"))
            QTest::keyClick(window, ch.toLatin1());
        key(Qt::Key_Return);
        QTest::qWait(1500);
        const QString log = cliLog();
        const bool created = log.contains("sets create Evening --root") && !log.contains("--from");
        report("%s: created=%d folder='%s' empty shown=%d %s\n", qPrintable(scenario), created,
               qPrintable(deck.folder()), shown(item("emptyState")),
               created && deck.folder() == "evening" && !shown(item("emptyState")) ? "OK" : "FAILED");
        grab(scenario + "-created");
    } else if (scenario == "pill-startup" || scenario == "pill-noset") {
        // No set open yet (or none at all): the pill says nothing rather than
        // "Not live" with a Make live that cannot work, and keeps its room.
        auto *pill = findItem(window->contentItem(), "statusPill");
        const bool hidden = pill && pill->opacity() == 0 && !pill->isEnabled() && pill->width() > 0;
        report("%s: folder='%s' checked=%d status='%s' hidden=%d width=%g %s\n", qPrintable(scenario),
               qPrintable(deck.folder()), live.checked(), qPrintable(statusText()), hidden, pill ? pill->width() : -1,
               deck.folder().isEmpty() && live.checked() && statusText().isEmpty() && hidden ? "OK" : "FAILED");
        grab(scenario + "-noset");
        if (scenario == "pill-startup") {
            // The open set arrives: the pill shows.
            for (int i = 0; i < 40 && deck.folder() != "daily"; ++i)
                QTest::qWait(200);
            QTest::qWait(400);
            report("pill-startup: after load folder='%s' status='%s' %s\n", qPrintable(deck.folder()),
                   qPrintable(statusText()), statusText() == "Live on your pad" ? "OK" : "FAILED");
            grab("pill-startup-loaded");
            // Calls from now on answer at once; let the slow ones still
            // running (renders, the icon list) finish before the window goes.
            qunsetenv("FAKE_SLEEP");
            QTest::qWait(7000);
        }
    } else if (scenario.startsWith("status-")) {
        // The pill for each state, with its words and its button.
        struct Expect { const char *text, *action; };
        const QHash<QString, Expect> expected{
            {"status-live", {"Live on your pad", ""}},
            {"status-notlive", {"Not live, just editing", "Make live"}},
            {"status-stopped", {"Pad service stopped", "Start"}},
            {"status-unplugged", {"Pad unplugged", ""}},
            {"status-asleep", {"Pad asleep", ""}},
            {"status-tooold", {"Too old", ""}},
            {"status-missing", {"Not installed", ""}},
        };
        if (scenario == "status-notlive") {
            deck.load("work");
            QTest::qWait(1200);
        }
        if (scenario == "status-live") {
            // Two edits: the count shows, and Save says where it goes.
            deck.setFace(2, "x", "Edit", "");
            deck.setFace(4, "x", "Edit", "");
            QTest::qWait(400);
            auto *save = findItem(window->contentItem(), "saveButton");
            auto *count = findItem(window->contentItem(), "unsavedCount");
            report("status-live: unsaved=%d count shown=%d save='%s' enabled=%d %s\n", deck.unsavedCount(),
                   count && count->isVisible(), save ? qPrintable(save->property("text").toString()) : "?",
                   save && save->isEnabled(),
                   count && count->isVisible() && save && save->isEnabled()
                       && save->property("text").toString() == "Save to pad" ? "OK" : "FAILED");
        }
        const Expect e = expected.value(scenario, {"?", "?"});
        report("%s: status='%s' action='%s' %s\n", qPrintable(scenario), qPrintable(statusText()),
               qPrintable(statusAction()),
               statusText() == e.text && statusAction() == e.action ? "OK" : "FAILED");
        // "Save to pad" only while the pad is live with this set.
        auto *saveButton = findItem(window->contentItem(), "saveButton");
        const QString saveText = saveButton ? saveButton->property("text").toString() : QString();
        report("%s: save='%s' %s\n", qPrintable(scenario), qPrintable(saveText),
               saveText == (scenario == "status-live" ? "Save to pad" : "Save") ? "OK" : "FAILED");
        grab(scenario);
    } else if (scenario == "toolbar-long-name") {
        // A 30-character name at the smallest size, not live and with edits:
        // the widest the toolbar gets. Nothing may overlap.
        window->resize(900, 640);
        deck.load("work");
        QTest::qWait(1200);
        deck.setFace(1, "x", "Edit", "");
        deck.setFace(2, "x", "Edit", "");
        QTest::qWait(400);
        QStringList parts{"setMenuButton", "statusPill", "unsavedCount", "saveButton", "shortcutsButton"};
        double right = 0;
        bool ok = deck.name().size() == 30;
        for (const QString &name : parts) {
            auto *it = findItem(window->contentItem(), name);
            if (!it || !it->isVisible()) {
                report("toolbar-long-name: %s missing FAILED\n", qPrintable(name));
                ok = false;
                continue;
            }
            const QRectF r = it->mapRectToScene(QRectF(0, 0, it->width(), it->height()));
            report("toolbar-long-name: %s x=%g..%g\n", qPrintable(name), r.left(), r.right());
            if (r.left() < right || r.right() > window->width())
                ok = false;
            right = r.right();
        }
        auto *label = findItem(window->contentItem(), "setName");
        const bool elided = label && label->property("truncated").toBool();
        report("toolbar-long-name: window=%dx%d name='%s' elided=%d %s\n", window->width(), window->height(),
               qPrintable(deck.name()), elided, ok ? "OK" : "FAILED");
        grab("toolbar-long-name");
    } else if (scenario == "set-menu-open") {
        openSetList();
        // The menu's rows sit in the popup layer.
        QQuickItem *entry = findItem(window->contentItem(), "setEntry-work");
        if (entry && !entry->isVisible())
            entry = nullptr;
        report("set-menu-open: dialogOpen=%d work entry shown=%d 'Make live' shown=%d %s\n",
               window->property("dialogOpen").toBool(), entry != nullptr, findText(window->contentItem(), "Make live") != nullptr,
               window->property("dialogOpen").toBool() && entry && !findText(window->contentItem(), "Make live")
                   ? "OK" : "FAILED");
        grab("set-menu-open");
        key(Qt::Key_Escape);
        QTest::qWait(400);
        report("set-menu-open: after Esc dialogOpen=%d %s\n", window->property("dialogOpen").toBool(),
               !window->property("dialogOpen").toBool() ? "OK" : "FAILED");
        // New set: an empty set is created and opened.
        openSetList();
        if (QQuickItem *item = findText(window->contentItem(), "New set…"))
            clickItem(item);
        QTest::qWait(400);
        for (QChar ch : QString("Evening"))
            QTest::keyClick(window, ch.toLatin1());
        key(Qt::Key_Return);
        QTest::qWait(1000);
        const QString log = cliLog();
        const bool created = log.contains("sets create Evening --root") && !log.contains("--from");
        report("set-menu-open: new set created=%d opened=%d %s\n", created, log.contains("sets show evening"),
               created && log.contains("sets show evening") ? "OK" : "FAILED");
    } else if (scenario.endsWith("first-start-missing") || scenario.endsWith("first-start-tooold")) {
        // No pad program, or one too old: the canvas says what is missing
        // and where to get it; nothing can be edited; the pill says so; no
        // banner blames the icons.
        const bool de = scenario.startsWith("de-"), old = scenario.endsWith("tooold");
        QTest::qWait(800);
        auto shown = [&](QQuickItem *it) { return it && it->isVisible() && it->opacity() > 0.99; };
        QQuickItem *state = item("serviceState"), *title = item("serviceStateTitle"), *source = item("serviceStateSource");
        const QString titleText = title ? title->property("text").toString() : QString();
        const QString wantTitle = old ? QString(de ? "Berth braucht streamdock %1 oder neuer, installiert ist 0.1.0."
                                                   : "Berth needs streamdock %1 or newer, this is 0.1.0.")
                                            .arg(Driver::minimumServiceVersion())
                                      : de ? "Berth braucht das Pad-Programm streamdock"
                                           : "Berth needs the streamdock pad program";
        const QString wantPill = old ? (de ? "Zu alt" : "Too old") : (de ? "Nicht installiert" : "Not installed");
        auto *inspectorArea = item("inspectorArea"), *libraryArea = item("libraryArea"), *pad = item("padView");
        QStringList banners;
        for (const char *name : {"serviceErrorBanner", "serviceWarningBanner", "problemBanner"})
            if (auto *b = item(name); b && b->property("shown").toBool())
                banners << b->property("text").toString();
        const QRectF win(0, 0, window->width(), window->height());
        const bool inside = title && win.contains(title->mapRectToScene(QRectF(0, 0, title->width(), title->height())));
        report("%s: state shown=%d title='%s' source='%s' inside=%d %s\n", qPrintable(scenario), shown(state),
               qPrintable(titleText), source ? qPrintable(source->property("text").toString()) : "?", inside,
               shown(state) && titleText == wantTitle && inside && source
                       && source->property("text").toString().startsWith("https://") ? "OK" : "FAILED");
        report("%s: pad shown=%d inspector enabled=%d library enabled=%d %s\n", qPrintable(scenario),
               pad && pad->isVisible(), inspectorArea && inspectorArea->isEnabled(),
               libraryArea && libraryArea->isEnabled(),
               pad && !pad->isVisible() && inspectorArea && !inspectorArea->isEnabled() && libraryArea
                       && !libraryArea->isEnabled() ? "OK" : "FAILED");
        report("%s: pill='%s' banners=[%s] %s\n", qPrintable(scenario), qPrintable(statusText()),
               qPrintable(banners.join(" | ")), statusText() == wantPill && banners.isEmpty() ? "OK" : "FAILED");
        grab(scenario);
    } else if (scenario == "blocked-keys") {
        // The pad program turns out too old after the set is open (with an
        // edit): the window is blocked, and Delete, Ctrl+S, Ctrl+Z and Space
        // do nothing to the hidden set; ? still opens the shortcuts.
        deck.setFace(2, "x", "Edit", "");
        deck.setSelected(2);
        QTest::qWait(300);
        qputenv("FAKE_OLD", "1");
        sets.refresh();
        QTest::qWait(800);
        const bool blocked = window->property("serviceBlocked").toBool();
        const int writesBefore = cliLog().count("sets write"), activatesBefore = cliLog().count("sets activate");
        const QVariantMap before = deck.item(2);
        if (auto *pv = item("padView"))
            pv->forceActiveFocus();
        key(Qt::Key_Delete);
        key(Qt::Key_S, Qt::ControlModifier);
        key(Qt::Key_Z, Qt::ControlModifier);
        key(Qt::Key_Space);
        // Nor do the set shortcuts: nothing opens.
        key(Qt::Key_P, Qt::ControlModifier);
        key(Qt::Key_N, Qt::ControlModifier);
        key(Qt::Key_F2);
        key(Qt::Key_Delete, Qt::ControlModifier | Qt::ShiftModifier);
        key(Qt::Key_R, Qt::ControlModifier);
        QTest::qWait(800);
        {
            QObject *root = engine.rootObjects().first();
            QStringList opened;
            for (const char *name : {"setMenu", "setNamePrompt", "deleteSetConfirm", "revertConfirm"})
                if (QObject *o = root->findChild<QObject *>(name); o && o->property("visible").toBool())
                    opened << name;
            report("blocked-keys: set shortcuts opened=[%s] %s\n", qPrintable(opened.join(", ")),
                   opened.isEmpty() ? "OK" : "FAILED");
        }
        const bool same = deck.item(2) == before && deck.dirty();
        const int writes = cliLog().count("sets write") - writesBefore,
                  activates = cliLog().count("sets activate") - activatesBefore;
        report("blocked-keys: blocked=%d unchanged=%d writes=%d activates=%d %s\n", blocked, same, writes,
               activates, blocked && same && writes == 0 && activates == 0 ? "OK" : "FAILED");
        key(Qt::Key_Question, Qt::ShiftModifier);
        QTest::qWait(400);
        auto *overlay = engine.rootObjects().first()->findChild<QObject *>("shortcutsOverlay");
        report("blocked-keys: help opens=%d %s\n", overlay && overlay->property("visible").toBool(),
               overlay && overlay->property("visible").toBool() ? "OK" : "FAILED");
        grab("blocked-keys");
    } else if (scenario.endsWith("banners-many")) {
        // The service's error and warning and the window's own problem: one
        // banner says the first and how many more; Show all unfolds them.
        // Either way they sit above the pad, which moves down, never under.
        const bool de = scenario.startsWith("de-");
        window->setProperty("problem", "Could not save: the set folder is read-only");
        QTest::qWait(800);
        auto *pad = item("padView"), *stack = item("bannerStack");
        auto sceneRect = [](QQuickItem *it) { return it->mapRectToScene(QRectF(0, 0, it->width(), it->height())); };
        auto visibleBanners = [&] {
            QStringList out;
            for (const char *name : {"serviceErrorBanner", "serviceWarningBanner", "problemBanner"})
                if (auto *b = item(name); b && b->isVisible() && b->height() > 0)
                    out << name;
            return out;
        };
        // The pad's own drawing too: its body inside the view.
        auto overlaps = [&] {
            if (!pad || !stack)
                return true;
            const QRectF banners = sceneRect(stack);
            if (banners.intersects(sceneRect(pad)))
                return true;
            for (const char *name : {"padBody", "padKey0", "padButton100", "padKnob"})
                if (auto *it = item(name); it && banners.intersects(sceneRect(it)))
                    return true;
            return false;
        };
        auto *first = item("serviceErrorBanner");
        auto *text = first ? findItem(first, "bannerText") : nullptr;
        const QString folded = text ? text->property("text").toString() : QString();
        const QString wantFolded = de ? "set.yaml line 4: unknown colour 'teal' (+2 weitere)"
                                      : "set.yaml line 4: unknown colour 'teal' (+2 more)";
        report("%s: folded visible=[%s] text='%s' overlap=%d %s\n", qPrintable(scenario),
               qPrintable(visibleBanners().join(", ")), qPrintable(folded), overlaps(),
               visibleBanners() == QStringList{"serviceErrorBanner"} && folded == wantFolded && !overlaps()
                   ? "OK" : "FAILED");
        grab(scenario);
        if (auto *more = first ? findItem(first, "bannerMore") : nullptr)
            clickItem(more);
        QTest::qWait(600);
        report("%s: unfolded visible=[%s] overlap=%d %s\n", qPrintable(scenario),
               qPrintable(visibleBanners().join(", ")), overlaps(),
               visibleBanners().size() == 3 && !overlaps() ? "OK" : "FAILED");
        grab(scenario + "-all");
        // Closing the window's own leaves two, folded again behind the first.
        if (auto *close = item("problemBanner") ? findItem(item("problemBanner"), "bannerClose") : nullptr)
            clickItem(close);
        QTest::qWait(600);
        if (auto *less = findItem(first, "bannerMore"); less && less->isVisible() && first->property("expanded").toBool())
            clickItem(less);
        QTest::qWait(600);
        const QString two = text ? text->property("text").toString() : QString();
        report("%s: after closing one visible=[%s] text='%s' overlap=%d %s\n", qPrintable(scenario),
               qPrintable(visibleBanners().join(", ")), qPrintable(two), overlaps(),
               visibleBanners() == QStringList{"serviceErrorBanner"} && two.endsWith(de ? "(+1 weitere)" : "(+1 more)")
                       && !overlaps() ? "OK" : "FAILED");
    } else if (scenario == "pad-knob-reverse") {
        // Pad settings: Reverse knob turn, on a service that lists it; a
        // click writes knob_reverse at once.
        deck.setSelected(deck.padIndex());
        QTest::qWait(800);
        auto *check = item("padKnobReverse");
        const bool shownBefore = check && check->isVisible();
        if (check)
            clickItem(check);
        QTest::qWait(800);
        report("pad-knob-reverse: shown=%d checked=%d written=%d %s\n", shownBefore,
               check && check->property("checked").toBool(), padState().value("knob_reverse").toBool(),
               shownBefore && check->property("checked").toBool() && padState().value("knob_reverse").toBool()
                   ? "OK" : "FAILED");
        grab("pad-knob-reverse");
    } else if (scenario == "pad-knob-reverse-old") {
        deck.setSelected(deck.padIndex());
        QTest::qWait(800);
        auto *check = item("padKnobReverse");
        report("pad-knob-reverse-old: shown=%d %s\n", check && check->isVisible(),
               check && !check->isVisible() ? "OK" : "FAILED");
    } else if (scenario.endsWith("key-agent-jump") || scenario == "key-agent-jump-old-service") {
        // The library's new agent actions, only where the service has them.
        // Jump to agent by title goes on a key; its machine and title are
        // typed under the chip and saved as agent:<machine>:<title>.
        const bool de = scenario.startsWith("de-"), old = scenario == "key-agent-jump-old-service";
        auto titles = [&] {
            QStringList out;
            for (int row = 0; row < library.rowCount(); ++row)
                out << library.data(library.index(row), ActionLibrary::TitleRole).toString();
            return out;
        };
        const QString peek = de ? "Agent kurz ansehen" : "Peek at agent",
                      jump = de ? "Zum Agenten nach Titel springen" : "Jump to agent by title";
        const QStringList all = titles();
        report("%s: library peek=%d jump=%d %s\n", qPrintable(scenario), all.contains(peek), all.contains(jump),
               all.contains(peek) == !old && all.contains(jump) == !old ? "OK" : "FAILED");
        if (old) {
            grab(scenario);
        } else {
            deck.setSelected(4);
            QTest::qWait(300);
            int row = -1;
            for (int r = 0; r < library.rowCount(); ++r)
                if (library.data(library.index(r), ActionLibrary::KindRole).toString() == "agent")
                    row = r;
            QMetaObject::invokeMethod(item("actionLibrary"), "apply", Q_ARG(QVariant, row));
            QTest::qWait(500);
            const QString focused = window->activeFocusItem() ? window->activeFocusItem()->objectName() : QString();
            for (QChar ch : QString("box"))
                QTest::keyClick(window, ch.toLatin1());
            key(Qt::Key_Tab);
            for (QChar ch : QString("claude*"))
                QTest::keyClick(window, ch.toLatin1());
            key(Qt::Key_Tab);
            QTest::qWait(300);
            const QVariantMap info = deck.item(4);
            report("%s: focus='%s' action='%s' machine='%s' title='%s' %s\n", qPrintable(scenario),
                   qPrintable(focused), qPrintable(info.value("action").toString()),
                   qPrintable(info.value("machine").toString()), qPrintable(info.value("title").toString()),
                   focused == "agentMachine" && info.value("action") == "agent" && info.value("machine") == "box"
                           && info.value("title") == "claude*" ? "OK" : "FAILED");
            auto *chipTitle = item("actionChip-4");
            report("%s: chip='%s' %s\n", qPrintable(scenario),
                   chipTitle ? qPrintable(chipTitle->property("title").toString()) : "?",
                   chipTitle && chipTitle->property("title").toString() == jump ? "OK" : "FAILED");
            grab(scenario);
            key(Qt::Key_S, Qt::ControlModifier);
            QTest::qWait(1000);
            report("%s: saved=%d %s\n", qPrintable(scenario), written().contains("\"agent:box:claude*\""),
                   written().contains("\"agent:box:claude*\"") ? "OK" : "FAILED");
        }
    } else if (scenario.contains("answer-agents")) {
        // Answer agents is offered on a key that shows one agent, with its
        // help line; saved as agents:answer. Not offered on any other key,
        // nor by a service from before it: a key holding it says so.
        // de-answer-agents-action-small: German at the smallest window.
        const bool de = scenario.startsWith("de-"), old = scenario == "answer-agents-old-service";
        const QString answer = de ? "Agenten beantworten" : "Answer agents",
                      help = de ? "Zeigt Ja/Nein auf dem Pad, wenn dieser Agent um Erlaubnis fragt. Sonst springt es zu ihm."
                                : "Shows Yes/No on the pad when this agent asks permission. Otherwise jumps to it.",
                      newer = de ? "Agenten beantworten (braucht ein neueres Pad-Programm)"
                                 : "Answer agents (needs a newer pad program)";
        if (scenario.endsWith("-small")) {
            window->resize(900, 640);
            QTest::qWait(300);
        }
        auto titles = [&] {
            QStringList out;
            for (int row = 0; row < library.rowCount(); ++row)
                out << library.data(library.index(row), ActionLibrary::TitleRole).toString();
            return out;
        };
        deck.setSelected(5);
        QTest::qWait(300);
        const bool onPlainKey = titles().contains(answer);
        deck.setSelected(4);
        deck.setLive(4, "agent");
        QTest::qWait(500);
        const bool onAgentKey = titles().contains(answer);
        report("%s: plain key offers=%d agent key offers=%d %s\n", qPrintable(scenario), onPlainKey, onAgentKey,
               !onPlainKey && onAgentKey == !old ? "OK" : "FAILED");
        if (old) {
            deck.setAction(4, "action", "agents:answer");
            QTest::qWait(500);
        } else {
            int row = -1;
            for (int r = 0; r < library.rowCount(); ++r)
                if (library.data(library.index(r), ActionLibrary::TitleRole).toString() == answer)
                    row = r;
            QMetaObject::invokeMethod(item("actionLibrary"), "apply", Q_ARG(QVariant, row));
            QTest::qWait(500);
        }
        auto *chip = item("actionChip-4");
        auto *helpLine = chip ? findItem(chip, "actionHelp") : nullptr;
        const QString chipTitle = chip ? chip->property("title").toString() : QString();
        const QString helpText = helpLine && helpLine->isVisible() ? helpLine->property("text").toString() : QString();
        report("%s: chip='%s' help='%s' %s\n", qPrintable(scenario), qPrintable(chipTitle), qPrintable(helpText),
               old ? (chipTitle == newer && helpText.isEmpty() ? "OK" : "FAILED")
                   : (chipTitle == answer && helpText == help ? "OK" : "FAILED"));
        // Inside the window, not clipped by it.
        if (helpLine && helpLine->isVisible()) {
            const QRectF r = helpLine->mapRectToScene(QRectF(0, 0, helpLine->width(), helpLine->height()));
            report("%s: help at %g,%g %gx%g inside=%d %s\n", qPrintable(scenario), r.x(), r.y(), r.width(), r.height(),
                   int(QRectF(0, 0, window->width(), window->height()).contains(r)),
                   QRectF(0, 0, window->width(), window->height()).contains(r) ? "OK" : "FAILED");
        }
        grab(scenario);
        deck.save();
        QTest::qWait(1000);
        report("%s: saved=%d %s\n", qPrintable(scenario), written().contains("\"agents:answer\""),
               written().contains("\"agents:answer\"") ? "OK" : "FAILED");
    } else if (scenario == "error-banner") {
        // The service's error slides in under the toolbar; closing it hides it.
        auto *banner = findItem(window->contentItem(), "serviceErrorBanner");
        report("error-banner: shown=%d height=%g %s\n", banner && banner->property("shown").toBool(),
               banner ? banner->height() : -1, banner && banner->property("shown").toBool() && banner->height() > 0
                   ? "OK" : "FAILED");
        window->setProperty("problem", "Could not save: the set folder is read-only");
        grab("error-banner");
        auto *close = banner ? findItem(banner, "bannerClose") : nullptr;
        if (close)
            clickItem(close);
        QTest::qWait(400);
        report("error-banner: after close shown=%d height=%g %s\n", banner && banner->property("shown").toBool(),
               banner ? banner->height() : -1, banner && !banner->property("shown").toBool() && banner->height() == 0
                   ? "OK" : "FAILED");
        grab("error-banner-closed");
    } else if (scenario.startsWith("apps-") || scenario.endsWith("icon-picker-apps")) {
        // Installed apps: in the library (searched, applied to a key, with
        // and without an icon), and as icons in the key inspector's picker.
        auto *panel = findItem(window->contentItem(), "actionLibrary");
        auto *list = findItem(window->contentItem(), "libraryList");
        auto typeText = [&](const QString &text) {
            for (QChar ch : text)
                QTest::keyClick(window, ch.toLatin1());
            QTest::qWait(200);
        };
        auto categories = [&] {
            QStringList out;
            for (int i = 0; i < library.rowCount(); ++i)
                out << library.entry(i).value("category").toString() + "/" + library.entry(i).value("title").toString();
            return out;
        };
        const QString setFolder = setsRoot + "/sets/daily";
        // Applies the highlighted library row (after a search) to `index`.
        auto applySearched = [&](int index, const QString &query, int row) {
            deck.setSelected(index);
            QMetaObject::invokeMethod(panel, "focusSearch");
            QTest::qWait(100);
            typeText(query);
            for (int i = 0; i < row; ++i)
                key(Qt::Key_Down);
            key(Qt::Key_Return);
            QTest::qWait(400);
        };
        const bool loaded = !appCatalog.loading() && appCatalog.rowCount() > 0;
        if (!panel || !list || !loaded) {
            report("%s: library=%d loaded=%d FAILED\n", qPrintable(scenario), panel && list, loaded);
        } else if (scenario == "apps-library") {
            // The section sits last, after the bundled categories.
            const QStringList all = categories();
            report("apps-library: rows=%d apps=%d last='%s' hidden helper listed=%d %s\n", library.rowCount(),
                   appCatalog.rowCount(), qPrintable(all.value(all.size() - 1)),
                   int(all.contains("Installed apps/Hidden helper")),
                   appCatalog.rowCount() == 9 && all.endsWith("Installed apps/Steam") && all.contains("Installed apps/Files")
                           && !all.contains("Installed apps/Hidden helper")
                       ? "OK" : "FAILED");
            QMetaObject::invokeMethod(list, "positionViewAtEnd");
            QTest::qWait(300);
            grab("apps-library-section");
            // "files": the bundled Files and the installed one.
            applySearched(4, "files", 1);
            const QStringList found = categories();
            const QVariantMap item = deck.item(4);
            const QString iconFile = setFolder + "/icons/org.gnome.Nautilus.desktop.png";
            report("apps-library: search files -> [%s] key 5 command='%s' label=%s icon=%s iconImage=%s %s\n",
                   qPrintable(found.join(", ")), qPrintable(item.value("command").toString()),
                   qPrintable(item.value("label").toString()), qPrintable(item.value("icon").toString()),
                   qPrintable(item.value("iconImage").toString()),
                   found == QStringList{"Apps/Files", "Installed apps/Files"}
                           && item.value("command") == "uwsm-app -- org.gnome.Nautilus.desktop"
                           && item.value("label") == "Files" && item.value("iconImage") == "icons/org.gnome.Nautilus.desktop.png"
                           && QImage(iconFile).size() == QSize(128, 128)
                       ? "OK" : "FAILED");
            // The preview is drawn with the app's icon, which the key then shows.
            QTest::qWait(800);
            const bool passed = cliLog().contains("--icon-image " + iconFile);
            const QString previewUrl = deck.item(4).value("previewUrl").toString();
            const QImage shownPreview(QUrl(previewUrl).toLocalFile());
            report("apps-library: render-key --icon-image passed=%d preview is the icon=%d %s\n", passed,
                   int(!shownPreview.isNull() && shownPreview == QImage(iconFile)),
                   passed && !shownPreview.isNull() && shownPreview == QImage(iconFile) ? "OK" : "FAILED");
            // The key's action reads as the app.
            auto *chip = findItem(window->contentItem(), "actionChip-4");
            report("apps-library: chip title='%s' %s\n", chip ? qPrintable(chip->property("title").toString()) : "?",
                   chip && chip->property("title") == "Files" ? "OK" : "FAILED");
            grab("apps-library");
            // Saved: icon_image goes to the service with the key.
            deck.save();
            QTest::qWait(800);
            const QJsonArray savedKeys = QJsonDocument::fromJson(written()).object().value("pages").toArray()
                                             .at(0).toObject().value("keys").toArray();
            QString savedIcon;
            for (const QJsonValue &k : savedKeys)
                if (k.toObject().value("position").toInt() == 4)
                    savedIcon = k.toObject().value("icon_image").toString();
            report("apps-library: saved icon_image=%s %s\n", qPrintable(savedIcon),
                   savedIcon == "icons/org.gnome.Nautilus.desktop.png" ? "OK" : "FAILED");
        } else if (scenario == "apps-noicon") {
            // No icon anywhere, or an SVG that is not one: the key still gets
            // the app's command and name, with the built-in icon.
            applySearched(5, "ghost", 0);
            const QVariantMap ghost = deck.item(5);
            library.setQuery("");
            applySearched(6, "broken", 0);
            const QVariantMap broken = deck.item(6);
            report("apps-noicon: ghost command='%s' label=%s icon=%s iconImage='%s'; broken command='%s' label=%s "
                   "icon=%s iconImage='%s' %s\n",
                   qPrintable(ghost.value("command").toString()), qPrintable(ghost.value("label").toString()),
                   qPrintable(ghost.value("icon").toString()), qPrintable(ghost.value("iconImage").toString()),
                   qPrintable(broken.value("command").toString()), qPrintable(broken.value("label").toString()),
                   qPrintable(broken.value("icon").toString()), qPrintable(broken.value("iconImage").toString()),
                   ghost.value("command") == "uwsm-app -- ghost.desktop" && ghost.value("label") == "Ghost"
                           && ghost.value("icon") == "monitor" && ghost.value("iconImage").toString().isEmpty()
                           && broken.value("command") == "uwsm-app -- broken.desktop" && broken.value("label") == "Broken"
                           && broken.value("icon") == "monitor" && broken.value("iconImage").toString().isEmpty()
                           && !QFile::exists(setFolder + "/icons/ghost.desktop.png")
                           && !QFile::exists(setFolder + "/icons/broken.desktop.png")
                       ? "OK" : "FAILED");
            QTest::qWait(800);
            report("apps-noicon: no --icon-image passed=%d %s\n", int(!cliLog().contains("--icon-image")),
                   !cliLog().contains("--icon-image") ? "OK" : "FAILED");
            grab("apps-noicon");
            // Neither is offered as an app icon.
            QStringList offered;
            for (const QVariant &v : appCatalog.appsWithIcons())
                offered << v.toMap().value("desktopId").toString();
            report("apps-noicon: picker offers ghost=%d broken=%d %s\n", int(offered.contains("ghost.desktop")),
                   int(offered.contains("broken.desktop")),
                   !offered.contains("ghost.desktop") && !offered.contains("broken.desktop") && offered.size() == 9
                       ? "OK" : "FAILED");
        } else {
            // The icon picker's App icons: key 7 (Night) takes Firefox's icon,
            // keeping its title and command; a built-in icon replaces it again.
            const bool german = scenario.startsWith("de");
            const QVariantMap before = deck.item(6);
            deck.setSelected(6);
            QTest::qWait(400);
            auto *button = findItem(window->contentItem(), "appIconsButton");
            if (!button) {
                report("%s: no App icons button FAILED\n", qPrintable(scenario));
            } else {
                clickItem(button);
                QTest::qWait(400);
                auto *popup = findItem(window->contentItem()->parentItem() ? window->contentItem()->parentItem()
                                                                           : window->contentItem(), "appIconGrid");
                const int cells = popup ? popup->property("count").toInt() : -1;
                QQuickItem *focus = window->activeFocusItem();
                report("%s: popup open cells=%d focus=%s %s\n", qPrintable(scenario), cells,
                       focus ? qPrintable(focus->objectName()) : "none",
                       cells == 9 && focus && focus->objectName() == "appIconSearch" ? "OK" : "FAILED");
                grab(scenario + "-open");
                if (!german) {
                    typeText("fire");
                    report("icon-picker-apps: search fire cells=%d %s\n", popup ? popup->property("count").toInt() : -1,
                           popup && popup->property("count").toInt() == 1 ? "OK" : "FAILED");
                    key(Qt::Key_Return);
                    QTest::qWait(500);
                    const QVariantMap after = deck.item(6);
                    report("icon-picker-apps: iconImage=%s icon=%s label=%s command='%s' popup closed=%d selected=%d %s\n",
                           qPrintable(after.value("iconImage").toString()), qPrintable(after.value("icon").toString()),
                           qPrintable(after.value("label").toString()), qPrintable(after.value("command").toString()),
                           int(!popup || !popup->isVisible()), deck.selected(),
                           after.value("iconImage") == "icons/firefox.desktop.png" && after.value("label") == before.value("label")
                                   && after.value("command") == before.value("command") && after.value("icon") == before.value("icon")
                                   && QImage(setFolder + "/icons/firefox.desktop.png").size() == QSize(128, 128)
                                   && (!popup || !popup->isVisible()) && deck.selected() == 6
                               ? "OK" : "FAILED");
                    QTest::qWait(600);
                    grab("icon-picker-apps");
                    // Escape closes the picker and nothing else.
                    clickItem(button);
                    QTest::qWait(400);
                    key(Qt::Key_Escape);
                    QTest::qWait(300);
                    report("icon-picker-apps: Esc closed=%d selected=%d iconImage=%s %s\n",
                           int(!popup || !popup->isVisible()), deck.selected(),
                           qPrintable(deck.item(6).value("iconImage").toString()),
                           (!popup || !popup->isVisible()) && deck.selected() == 6
                                   && deck.item(6).value("iconImage") == "icons/firefox.desktop.png"
                               ? "OK" : "FAILED");
                    // A built-in icon replaces the app's icon.
                    if (auto *moon = findItem(window->contentItem(), "icon-moon"))
                        clickItem(moon);
                    QTest::qWait(300);
                    report("icon-picker-apps: built-in moon -> icon=%s iconImage='%s' %s\n",
                           qPrintable(deck.item(6).value("icon").toString()),
                           qPrintable(deck.item(6).value("iconImage").toString()),
                           deck.item(6).value("icon") == "moon" && deck.item(6).value("iconImage").toString().isEmpty()
                               ? "OK" : "FAILED");
                }
                // The smallest window: the button and the picker still fit.
                if (popup && popup->isVisible())
                    key(Qt::Key_Escape);
                deck.setSelected(6);
                window->resize(900, 640);
                QTest::qWait(400);
                if (!german) {
                    deck.setFace(6, "moon", before.value("label").toString(), "", "icons/firefox.desktop.png");
                    QTest::qWait(300);
                }
                const QRectF b = button->mapRectToScene(QRectF(0, 0, button->width(), button->height()));
                report("%s: small window button=%gx%g at %g,%g inside=%d %s\n", qPrintable(scenario), b.width(), b.height(),
                       b.x(), b.y(), int(QRectF(0, 0, 900, 640).contains(b)),
                       QRectF(0, 0, 900, 640).contains(b) && button->isVisible() ? "OK" : "FAILED");
                clickItem(button);
                QTest::qWait(400);
                grab(scenario + "-small");
                key(Qt::Key_Escape);
            }
        }
    } else if (scenario.startsWith("library")) {
        auto *panel = findItem(window->contentItem(), "actionLibrary");
        auto *list = findItem(window->contentItem(), "libraryList");
        if (!panel || !list) {
            report("%s: no library panel FAILED\n", qPrintable(scenario));
        } else {
            auto typeText = [&](const QString &text) {
                for (QChar ch : text)
                    QTest::keyClick(window, ch.toLatin1());
                QTest::qWait(200);
            };
            auto titles = [&] {
                QStringList out;
                for (int i = 0; i < library.rowCount(); ++i)
                    out << library.entry(i).value("title").toString();
                return out;
            };
            if (scenario == "library") {
                const QStringList all = titles();
                const bool ok = all.contains("Terminal") && all.contains("Run a command") && all.contains("Switch to Work");
                report("library: rows=%d shown=%d first='%s' %s\n", library.rowCount(),
                       int(list->property("count").toInt()), all.value(0).toUtf8().constData(),
                       ok && list->property("count").toInt() == library.rowCount() ? "OK" : "FAILED");
                grab("library");
            } else if (scenario == "library-search") {
                QMetaObject::invokeMethod(panel, "focusSearch");
                QTest::qWait(100);
                typeText("vol");
                const QStringList shown = titles();
                bool ok = library.query() == "vol" && !shown.isEmpty();
                for (int i = 0; i < library.rowCount(); ++i) {
                    const QVariantMap e = library.entry(i);
                    if (!e.value("title").toString().contains("vol", Qt::CaseInsensitive)
                        && !e.value("category").toString().contains("vol", Qt::CaseInsensitive))
                        ok = false;
                }
                report("library-search: query='%s' rows=%s %s\n", qPrintable(library.query()),
                       qPrintable(shown.join(", ")), ok ? "OK" : "FAILED");
                grab("library-search");
                typeText("zzz");
                report("library-search: no match rows=%d %s\n", library.rowCount(), library.rowCount() == 0 ? "OK" : "FAILED");
                grab("library-search-empty");
                if (auto *clear = findItem(window->contentItem(), "librarySearchClear"))
                    clickItem(clear);
                QTest::qWait(300);
                auto *field = findItem(window->contentItem(), "librarySearch");
                const QString fieldText = field ? field->property("text").toString() : "?";
                report("library-search: after clear query='%s' field='%s' rows=%d %s\n", qPrintable(library.query()),
                       qPrintable(fieldText), library.rowCount(),
                       library.query().isEmpty() && fieldText.isEmpty() && library.rowCount() > 3 ? "OK" : "FAILED");
            } else if (scenario == "library-drag-drop") {
                auto *row = findItem(window->contentItem(), "actionRow-Terminal");
                auto *target = findItem(window->contentItem(), "padKey4");
                if (!row || !target) {
                    report("library-drag-drop: no row or key FAILED\n");
                } else {
                    const QPointF from = row->mapToScene(QPointF(row->width() / 2, row->height() / 2));
                    const QPointF to = target->mapToScene(QPointF(target->width() / 2, target->height() / 2));
                    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, from.toPoint());
                    for (int step = 1; step <= 20; ++step) {
                        QTest::mouseMove(window, (from + (to - from) * step / 20.0).toPoint());
                        QTest::qWait(16);
                    }
                    QTest::qWait(300);
                    report("library-drag-drop: hovering dragOver=%d %s\n", target->property("dragOver").toBool(),
                           target->property("dragOver").toBool() ? "OK" : "FAILED");
                    grab("library-drag");
                    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, to.toPoint());
                    QTest::qWait(400);
                    const QString command = deck.item(4).value("command").toString();
                    report("library-drag-drop: item(4).command=%s label=%s selected=%d %s\n", qPrintable(command),
                           qPrintable(deck.item(4).value("label").toString()), deck.selected(),
                           command == "omarchy-launch-terminal" && deck.selected() == 4 ? "OK" : "FAILED");
                    // The pad has the keyboard straight after the drop: an arrow moves on.
                    const bool padKeys = window->property("padKeys").toBool();
                    key(Qt::Key_Right);
                    report("library-drag-drop: after drop padKeys=%d, Right -> selected=%d %s\n", padKeys,
                           deck.selected(), padKeys && deck.selected() == 5 ? "OK" : "FAILED");
                    key(Qt::Key_Left);
                    grab("library-drag-drop");
                }
            } else if (scenario == "library-enter") {
                // Nothing selected: Enter says to select a key.
                deck.setSelected(-1);
                QMetaObject::invokeMethod(panel, "focusSearch");
                QTest::qWait(100);
                typeText("next");
                key(Qt::Key_Return);
                QTest::qWait(300);
                const QString problem = window->property("problem").toString();
                report("library-enter: nothing selected problem='%s' %s\n", qPrintable(problem),
                       problem == "Select a key first" ? "OK" : "FAILED");
                grab("library-enter-unselected");
                window->setProperty("problem", "");
                // Key 4 selected: Up and Down move the highlight; Enter applies it.
                deck.setSelected(4);
                QMetaObject::invokeMethod(panel, "focusSearch");
                QTest::qWait(100);
                key(Qt::Key_Down);
                key(Qt::Key_Up);
                const int current = list->property("currentIndex").toInt();
                grab("library-enter");
                key(Qt::Key_Return);
                QTest::qWait(400);
                const QString command = deck.item(4).value("command").toString();
                report("library-enter: current=%d selected=%d item(4).command=%s %s\n", current, deck.selected(),
                       qPrintable(command),
                       current == 0 && deck.selected() == 4 && command == "omarchy-shell media next" ? "OK" : "FAILED");
                // Up and Down stayed in the library: the pad's selection did not move.
                grab("library-enter-applied");
            }
        }
    } else if (scenario.startsWith("inspector")) {
        // The bottom inspector: nothing, a key, a key's picture, the knob,
        // a round button, and a library row dropped on a knob row.
        auto shown = [&](const QString &name) {
            QQuickItem *it = findItem(window->contentItem(), name);
            for (QQuickItem *p = it; p; p = p->parentItem())
                if (!p->isVisible() || p->opacity() < 0.99)
                    return false;
            return it != nullptr;
        };
        auto clickName = [&](const QString &name) {
            QQuickItem *it = findItem(window->contentItem(), name);
            if (!it) {
                report("%s: no %s FAILED\n", qPrintable(scenario), qPrintable(name));
                return;
            }
            clickItem(it);
            QTest::qWait(300);
        };
        auto typeText = [&](const QString &text) {
            for (QChar ch : text)
                QTest::keyClick(window, ch.toLatin1());
            QTest::qWait(100);
        };
        if (scenario == "inspector-empty") {
            deck.setSelected(-1);
            QTest::qWait(400);
            auto *line = findItem(window->contentItem(), "inspectorEmpty");
            const QString text = line ? line->property("text").toString() : QString();
            report("inspector-empty: line shown=%d key=%d control=%d %s\n", shown("inspectorEmpty"),
                   shown("keyInspector"), shown("controlInspector"),
                   shown("inspectorEmpty") && !shown("keyInspector") && !shown("controlInspector")
                       && text == "Click a key or control to edit it. Drag an action from the right onto any key."
                       ? "OK" : "FAILED");
            grab("inspector-empty");
        } else if (scenario == "inspector-key-icon") {
            // Key 7: pick an icon and a colour, type a title, then Return.
            deck.setSelected(6);
            QTest::qWait(400);
            report("inspector-key-icon: key editor shown=%d chip='%s' %s\n", shown("keyInspector"),
                   qPrintable(findItem(window->contentItem(), "actionChip-6")
                                  ? findItem(window->contentItem(), "actionChip-6")->property("title").toString() : "?"),
                   shown("keyInspector") && shown("titleField") && shown("swatch-blue") ? "OK" : "FAILED");
            clickName("icon-moon");
            clickName("swatch-blue");
            clickName("titleField");
            QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
            typeText("Sleep");
            report("inspector-key-icon: typed, uncommitted=%d\n", window->property("unsaved").toBool());
            key(Qt::Key_Return);
            QTest::qWait(400);
            const QVariantMap item = deck.item(6);
            report("inspector-key-icon: icon=%s color=%s label=%s %s\n", qPrintable(item.value("icon").toString()),
                   qPrintable(item.value("color").toString()), qPrintable(item.value("label").toString()),
                   item.value("icon") == "moon" && item.value("color") == "blue" && item.value("label") == "Sleep"
                       ? "OK" : "FAILED");
            // A command typed, then a swatch clicked: the swatch takes no
            // focus, yet the command is applied, not wiped.
            if (auto *chip = findItem(window->contentItem(), "actionChip-6"))
                QMetaObject::invokeMethod(chip, "focusCommand");
            QTest::qWait(100);
            typeText("echo typed");
            clickName("swatch-red");
            QTest::qWait(500);
            auto *commandField = findItem(window->contentItem(), "commandField-6");
            report("inspector-key-icon: command then swatch: command=%s color=%s field='%s' %s\n",
                   qPrintable(deck.item(6).value("command").toString()), qPrintable(deck.item(6).value("color").toString()),
                   commandField ? qPrintable(commandField->property("text").toString()) : "?",
                   deck.item(6).value("command") == "echo typed" && deck.item(6).value("color") == "red"
                       && commandField && commandField->property("text") == "echo typed" ? "OK" : "FAILED");
            // A title typed while a preview renders: the finished render
            // announces the key, and the typing stays.
            clickName("titleField");
            QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
            typeText("Sl");
            clickName("swatch-green");
            typeText("eep");
            QTest::qWait(1000);
            // However the render's timing falls, announce the key once more, as a
            // finished preview does.
            QMetaObject::invokeMethod(&deck, "itemChanged", Q_ARG(int, 6));
            QTest::qWait(100);
            auto *titleField = findItem(window->contentItem(), "titleField");
            const QString titleText = titleField ? titleField->property("text").toString() : QString();
            key(Qt::Key_Return);
            QTest::qWait(300);
            report("inspector-key-icon: title during render field='%s' label=%s color=%s %s\n", qPrintable(titleText),
                   qPrintable(deck.item(6).value("label").toString()), qPrintable(deck.item(6).value("color").toString()),
                   titleText == "Sleep" && deck.item(6).value("label") == "Sleep" && deck.item(6).value("color") == "green"
                       ? "OK" : "FAILED");
            key(Qt::Key_Escape);
            grab("inspector-key-icon");
            // The smallest window: everything still fits.
            window->resize(900, 640);
            QTest::qWait(300);
            grab("inspector-key-small");
            // "Run a command" from the library: the key's command field takes the keyboard.
            if (auto *panel = findItem(window->contentItem(), "actionLibrary"))
                QMetaObject::invokeMethod(panel, "focusSearch");
            QTest::qWait(100);
            typeText("Run a command");
            key(Qt::Key_Return);
            QTest::qWait(300);
            QQuickItem *focused = window->activeFocusItem();
            const QString focusedName = focused ? focused->objectName() : QString();
            report("inspector-key-icon: after Run a command focus=%s action=%s %s\n", qPrintable(focusedName),
                   qPrintable(deck.item(6).value("action").toString()),
                   focusedName == "commandField-6" ? "OK" : "FAILED");
            library.setQuery("");
        } else if (scenario == "inspector-icon-keys") {
            // Key 7 shows the moon. The keyboard picking the moon again keeps
            // it; only a click on the current icon clears it.
            deck.setFace(6, "moon", "Night", "");
            deck.setSelected(6);
            QTest::qWait(400);
            auto icon = [&] { return deck.item(6).value("icon").toString(); };
            clickName("iconSearch");
            typeText("moon");
            key(Qt::Key_Return);
            QTest::qWait(200);
            const QString afterSearch = icon();
            key(Qt::Key_Down);
            key(Qt::Key_Space);
            QTest::qWait(200);
            const QString afterSpace = icon();
            key(Qt::Key_Return);
            QTest::qWait(200);
            const QString afterReturn = icon();
            report("inspector-icon-keys: search Return=%s grid Space=%s grid Return=%s %s\n", qPrintable(afterSearch),
                   qPrintable(afterSpace), qPrintable(afterReturn),
                   afterSearch == "moon" && afterSpace == "moon" && afterReturn == "moon" ? "OK" : "FAILED");
            grab("inspector-icon-keys");
            clickName("icon-moon");
            const QString afterClick = icon();
            clickName("icon-moon");
            report("inspector-icon-keys: click current=%s click again=%s %s\n", qPrintable(afterClick),
                   qPrintable(icon()), afterClick.isEmpty() && icon() == "moon" ? "OK" : "FAILED");
            key(Qt::Key_Escape);
        } else if (scenario == "inspector-revert") {
            // Two edits and a title typed, not applied; Revert, then Ctrl+Z
            // brings all of it back and Ctrl+Shift+Z reverts again.
            deck.setFace(2, "moon", "Edit", "");
            deck.setSelected(6);
            QTest::qWait(400);
            clickName("titleField");
            QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
            typeText("Typed");
            const int before = deck.unsavedCount();
            if (QQuickItem *revert = findText(window->contentItem(), "Revert"))
                clickItem(revert);
            QTest::qWait(400);
            auto *titleField = findItem(window->contentItem(), "titleField");
            auto fieldText = [&] { return titleField ? titleField->property("text").toString() : QString(); };
            const QString revertedField = fieldText();
            report("inspector-revert: before=%d after revert unsaved=%d dirty=%d field='%s' canUndo=%d %s\n", before,
                   deck.unsavedCount(), deck.dirty(), qPrintable(revertedField), deck.canUndo(),
                   before == 1 && deck.unsavedCount() == 0 && !deck.dirty() && revertedField == "Night"
                       && deck.canUndo() ? "OK" : "FAILED");
            grab("inspector-revert");
            key(Qt::Key_Escape);
            key(Qt::Key_Z, Qt::ControlModifier);
            QTest::qWait(300);
            report("inspector-revert: after undo unsaved=%d label(2)=%s label(6)=%s field='%s' %s\n",
                   deck.unsavedCount(), qPrintable(deck.item(2).value("label").toString()),
                   qPrintable(deck.item(6).value("label").toString()), qPrintable(fieldText()),
                   deck.unsavedCount() == 2 && deck.item(2).value("label") == "Edit"
                       && deck.item(6).value("label") == "Typed" && fieldText() == "Typed" ? "OK" : "FAILED");
            grab("inspector-revert-undone");
            key(Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
            QTest::qWait(300);
            report("inspector-revert: after redo unsaved=%d dirty=%d %s\n", deck.unsavedCount(), deck.dirty(),
                   deck.unsavedCount() == 0 && !deck.dirty() ? "OK" : "FAILED");
        } else if (scenario == "inspector-follow-live") {
            // A title typed, not applied, when a set: key on the pad makes
            // Work live: the typing becomes an edit and Daily stays open.
            deck.setSelected(6);
            QTest::qWait(400);
            clickName("titleField");
            QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
            typeText("Typed");
            writeFile(liveDir + "/state.json.tmp",
                      R"({"connected":true,"asleep":false,"set":"work","set_name":"Work"})");
            QFile::remove(liveDir + "/state.json");
            QFile::rename(liveDir + "/state.json.tmp", liveDir + "/state.json");
            QTest::qWait(1500);
            auto *titleField = findItem(window->contentItem(), "titleField");
            const QString field = titleField ? titleField->property("text").toString() : QString();
            report("inspector-follow-live: live=%s folder=%s dirty=%d label=%s field='%s' %s\n",
                   qPrintable(live.setFolder()), qPrintable(deck.folder()), deck.dirty(),
                   qPrintable(deck.item(6).value("label").toString()), qPrintable(field),
                   live.setFolder() == "work" && deck.folder() == "daily" && deck.dirty()
                       && deck.item(6).value("label") == "Typed" && field == "Typed" ? "OK" : "FAILED");
            grab("inspector-follow-live");
        } else if (scenario == "inspector-key-picture") {
            // Key 4: the Picture tab, Choose…, the crop dialog, Return.
            deck.setSelected(3);
            QTest::qWait(400);
            if (QQuickItem *tab = findText(window->contentItem(), "Picture"))
                clickItem(tab);
            QTest::qWait(400);
            report("inspector-key-picture: drop zone shown=%d %s\n", shown("pictureDropZone"),
                   shown("pictureDropZone") ? "OK" : "FAILED");
            grab("inspector-key-picture-empty");
            clickName("choosePicture");
            QTest::qWait(500);
            report("inspector-key-picture: crop open=%d %s\n", window->property("dialogOpen").toBool(),
                   window->property("dialogOpen").toBool() ? "OK" : "FAILED");
            key(Qt::Key_Return);
            QTest::qWait(1200);
            const QString image = deck.item(3).value("image").toString();
            report("inspector-key-picture: image=%s still on picture=%d %s\n", qPrintable(image),
                   shown("pictureDropZone"), image.startsWith("images/") && shown("pictureDropZone") ? "OK" : "FAILED");
            grab("inspector-key-picture");
        } else if (scenario == "inspector-knob" || scenario == "inspector-button") {
            const bool knob = scenario == "inspector-knob";
            deck.setSelected(knob ? 102 : 100);
            QTest::qWait(400);
            const bool rows = knob ? shown("controlRow-103") && shown("controlRow-104") && shown("controlRow-102")
                                   : shown("controlRow-100") && !findItem(window->contentItem(), "controlRow-103");
            auto *inspector = findItem(window->contentItem(), "inspectorArea");
            QQuickItem *editor = findItem(window->contentItem(), "controlInspector");
            const int target = editor ? editor->property("targetIndex").toInt() : -1;
            report("%s: rows=%d label row=%d target=%d %s\n", qPrintable(scenario), rows, shown("labelPictureRow"),
                   target, rows && shown("labelPictureRow") && target == (knob ? 102 : 100) && inspector ? "OK" : "FAILED");
            grab(scenario);
            window->resize(900, 640);
            QTest::qWait(300);
            grab(scenario + "-small");
            window->resize(1080, 860);
            QTest::qWait(300);
            if (knob) {
                // Enter in the library fills the row that last had the keyboard.
                clickName("actionChip-104");
                if (auto *panel = findItem(window->contentItem(), "actionLibrary"))
                    QMetaObject::invokeMethod(panel, "focusSearch");
                QTest::qWait(100);
                typeText("Volume down");
                key(Qt::Key_Return);
                QTest::qWait(400);
                const QString command = deck.item(104).value("command").toString();
                report("inspector-knob: Enter filled 104=%s press=%s %s\n", qPrintable(command),
                       qPrintable(deck.item(102).value("command").toString()),
                       command == "omarchy-audio-output-volume lower" ? "OK" : "FAILED");
                library.setQuery("");
                // The label picture opens the strip cell's editor.
                clickName("labelPictureRow");
                QTest::qWait(300);
                report("inspector-knob: label editor shown=%d %s\n", shown("labelInspector"),
                       shown("labelInspector") ? "OK" : "FAILED");
                grab("inspector-knob-label");
            } else {
                // A command typed in the row applies when the field is left.
                clickName("actionChip-100");
                QQuickItem *chip = findItem(window->contentItem(), "actionChip-100");
                if (QQuickItem *toggle = chip ? findItem(chip, "commandToggle") : nullptr)
                    clickItem(toggle);
                QTest::qWait(300);
                QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
                typeText("notify-send hi");
                grab("inspector-button-command");
                key(Qt::Key_Return);
                QTest::qWait(300);
                const QString command = deck.item(100).value("command").toString();
                report("inspector-button: typed command=%s %s\n", qPrintable(command),
                       command == "notify-send hi" ? "OK" : "FAILED");
                // Return stayed in the field: the library search did not take it.
                QQuickItem *focused = window->activeFocusItem();
                const QString focusedName = focused ? focused->objectName() : QString();
                report("inspector-button: focus after Return=%s %s\n", qPrintable(focusedName),
                       focusedName == "commandField-100" ? "OK" : "FAILED");
            }
        } else if (scenario == "inspector-row-drop") {
            deck.setSelected(102);
            QTest::qWait(400);
            auto *row = findItem(window->contentItem(), "actionRow-Volume up");
            auto *target = findItem(window->contentItem(), "actionChip-103");
            if (!row || !target) {
                report("inspector-row-drop: no row or chip FAILED\n");
            } else {
                const QPointF from = row->mapToScene(QPointF(row->width() / 2, row->height() / 2));
                const QPointF to = target->mapToScene(QPointF(target->width() / 3, target->height() / 2));
                QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, from.toPoint());
                for (int step = 1; step <= 20; ++step) {
                    QTest::mouseMove(window, (from + (to - from) * step / 20.0).toPoint());
                    QTest::qWait(16);
                }
                QTest::qWait(300);
                grab("inspector-row-drag");
                QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, to.toPoint());
                QTest::qWait(400);
                const QString command = deck.item(103).value("command").toString();
                report("inspector-row-drop: deck.item(103).command == \"%s\" press=%s selected=%d %s\n",
                       qPrintable(command), qPrintable(deck.item(102).value("command").toString()), deck.selected(),
                       command == "omarchy-audio-output-volume raise" && deck.item(102).value("command") == "pamixer -t"
                           && deck.selected() == 102 ? "OK" : "FAILED");
                grab("inspector-row-drop");
                // A drop on a row whose command field has text typed in it: the
                // drop takes no focus, and when the field is left later the
                // dropped action stays (the stale text is not written over it).
                if (auto *chip = findItem(window->contentItem(), "actionChip-104"))
                    QMetaObject::invokeMethod(chip, "focusCommand");
                QTest::qWait(100);
                QTest::keyClick(window, Qt::Key_End);
                typeText(" stale");
                QQmlComponent component(&engine);
                component.setData(R"(
                    import QtQuick
                    Item {
                        width: 2; height: 2
                        Drag.keys: ["berth/action"]
                        Drag.hotSpot.x: 1; Drag.hotSpot.y: 1
                        property var entry: ({title: "Mute", icon: "mute", color: "cyan", kind: "command",
                                              value: "omarchy-audio-output-volume mute-toggle"})
                        function start() { Drag.active = true }
                        function finish() { return Drag.drop() }
                    })", QUrl());
                auto *drag = qobject_cast<QQuickItem *>(component.create(engine.rootContext()));
                auto *row104 = findItem(window->contentItem(), "actionChip-104");
                if (!drag || !row104) {
                    report("inspector-row-drop: no drag item or row FAILED %s\n", qPrintable(component.errorString()));
                } else {
                    drag->setParentItem(window->contentItem());
                    const QPointF c = row104->mapToScene(QPointF(row104->width() / 4, row104->height() / 4));
                    drag->setPosition(c - QPointF(21, 1));
                    QMetaObject::invokeMethod(drag, "start");
                    QTest::qWait(50);
                    drag->setPosition(c - QPointF(1, 1));
                    QTest::qWait(200);
                    QVariant action;
                    QMetaObject::invokeMethod(drag, "finish", Q_RETURN_ARG(QVariant, action));
                    QTest::qWait(200);
                    // The keyboard leaves the inspector for the pad.
                    key(Qt::Key_Escape);
                    QTest::qWait(300);
                    const QString after = deck.item(104).value("command").toString();
                    report("inspector-row-drop: typed then dropped: item(104).command=%s %s\n", qPrintable(after),
                           after == "omarchy-audio-output-volume mute-toggle" ? "OK" : "FAILED");
                    delete drag;
                }
            }
        }
    } else if (scenario.startsWith("key-hold") || scenario.startsWith("control-hold")) {
        // When held: the section under When pressed on a key, a row under
        // Press on a round button and the knob press. Dragging a library
        // entry onto it sets the hold; "Open folder" is not taken; a timer key,
        // a knob turn and a service without "hold" show none.
        auto shown = [&](QQuickItem *it) {
            if (!it || !it->isVisible())
                return false;
            for (QQuickItem *p = it->parentItem(); p; p = p->parentItem())
                if (!p->isVisible() || p->opacity() < 0.99)
                    return false;
            return true;
        };
        // Drags the library row `row` onto `target` with the mouse, as a hand would.
        auto dragRow = [&](const QString &row, QQuickItem *target) {
            auto *from = item("actionRow-" + row);
            if (!from || !target) {
                report("%s: no row %s or target FAILED\n", qPrintable(scenario), qPrintable(row));
                return false;
            }
            const QPointF a = from->mapToScene(QPointF(from->width() / 2, from->height() / 2));
            const QPointF b = target->mapToScene(QPointF(target->width() / 3, target->height() / 2));
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, a.toPoint());
            for (int step = 1; step <= 20; ++step) {
                QTest::mouseMove(window, (a + (b - a) * step / 20.0).toPoint());
                QTest::qWait(16);
            }
            QTest::qWait(200);
            QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, b.toPoint());
            QTest::qWait(400);
            return true;
        };
        // The library's title (in the scenario's language) of its entry of `kind`
        // with `value` ("" for any value).
        auto titleOf = [&](const QString &kind, const QString &value) {
            for (int i = 0; i < library.rowCount(); ++i) {
                const QVariantMap e = library.entry(i);
                if (e.value("kind") == kind && (value.isEmpty() || e.value("value") == value))
                    return e.value("title").toString();
            }
            return QString();
        };
        // Named items shown whole inside the inspector: not missing, cut off or outside.
        auto fits = [&](const QStringList &names) {
            QStringList bad;
            QQuickItem *area = item("inspectorArea");
            const QRectF box = area ? area->mapRectToScene(QRectF(0, 0, area->width(), area->height())) : QRectF();
            for (const QString &name : names) {
                QQuickItem *it = item(name);
                if (!it || !shown(it)) {
                    bad << name + " missing";
                    continue;
                }
                const QRectF r = it->mapRectToScene(QRectF(0, 0, it->width(), it->height()));
                if (!box.contains(r))
                    bad << name + " outside";
                QQuickItem *text = it->property("contentItem").value<QQuickItem *>();
                for (QQuickItem *t : {it, text})
                    if (t && t->property("truncated").toBool())
                        bad << name + " truncated";
            }
            return bad.join(", ");
        };
        auto savedKey = [&](int position) {
            for (const QJsonValue &k : QJsonDocument::fromJson(written()).object().value("pages").toArray()
                                           .at(0).toObject().value("keys").toArray())
                if (k.toObject().value("position").toInt() == position)
                    return k.toObject();
            return QJsonObject();
        };
        auto savedControl = [&](const QString &name) {
            for (const QJsonValue &c : QJsonDocument::fromJson(written()).object().value("controls").toArray())
                if (c.toObject().value("name").toString() == name)
                    return c.toObject();
            return QJsonObject();
        };
        const bool small = scenario.endsWith("-small");
        // Before any hold mode leaves it out.
        const QString folderTitle = titleOf("folder", {});
        if (small) {
            window->resize(900, 640);
            QTest::qWait(300);
        }
        if (scenario.startsWith("key-hold") && scenario != "key-hold-timer-hidden" && scenario != "key-hold-old-service"
            && scenario != "key-hold-command") {
            // Key 2 (index 1): a press is set first, then the hold.
            deck.setSelected(1);
            QTest::qWait(400);
            deck.setAction(1, "command", "echo tap");
            QTest::qWait(300);
            QQuickItem *section = item("keyHold");
            QQuickItem *chip = item("holdChip-1");
            report("key-hold: section shown=%d caption='%s' chip shown=%d %s\n", shown(section),
                   item("keyHoldCaption") ? qPrintable(item("keyHoldCaption")->property("text").toString()) : "",
                   shown(chip), shown(section) && shown(chip) ? "OK" : "FAILED");
            const QString bad0 = fits({"keyHold", "keyHoldCaption", "holdChip-1", "actionChip-1", "titleField"});
            report("key-hold: empty problems=[%s] %s\n", qPrintable(bad0), bad0.isEmpty() ? "OK" : "FAILED");
            // "Open folder" is not offered to a hold: not in the list while
            // Change… fills it, and a drop of it changes nothing.
            if (QQuickItem *change = item("holdChange")) {
                clickItem(change);
                QTest::qWait(400);
                library.setQuery(folderTitle);
                QTest::qWait(400);
                const bool hidden = !item("actionRow-" + folderTitle);
                report("key-hold: Change... hold mode, Open folder listed=%d %s\n", !hidden, hidden ? "OK" : "FAILED");
                grab(small ? "key-hold-library-small" : "key-hold-library");
                key(Qt::Key_Escape);
                QTest::qWait(300);
                library.setQuery("");
                QTest::qWait(300);
            } else {
                report("key-hold: no Change... FAILED\n");
            }
            // A drag of the press chip's own kind: Terminal on the hold.
            dragRow("Terminal", item("holdChip-1"));
            const QVariantMap hold = deck.holdItem(1);
            report("key-hold: dropped Terminal hold=%s command='%s' press='%s' face='%s' %s\n",
                   qPrintable(hold.value("action").toString()), qPrintable(hold.value("command").toString()),
                   qPrintable(deck.item(1).value("command").toString()), qPrintable(deck.item(1).value("label").toString()),
                   hold.value("action") == "command" && hold.value("command") == "omarchy-launch-terminal"
                           && deck.item(1).value("command") == "echo tap" && deck.item(1).value("label") == "Web"
                       ? "OK" : "FAILED");
            // "Open folder" dragged to the hold: refused (found by search).
            // The press chip is the one used now, so the list offers Open folder again.
            if (QQuickItem *pc = item("actionChip-1")) {
                const QPointF pp = pc->mapToScene(QPointF(pc->width() / 6, pc->height() / 2));
                QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, pp.toPoint());
                QTest::qWait(200);
            }
            library.setQuery(folderTitle);
            QTest::qWait(400);
            const int pages = deck.folderPath().size();
            dragRow(folderTitle, item("holdChip-1"));
            report("key-hold: Open folder dropped hold stays '%s' %s\n",
                   qPrintable(deck.holdItem(1).value("command").toString()),
                   deck.holdItem(1).value("command") == "omarchy-launch-terminal" && deck.item(1).value("action") == "command"
                           && deck.folderPath().size() == pages
                       ? "OK" : "FAILED");
            library.setQuery("");
            QTest::qWait(300);
            // The pad's key wears the corner mark.
            QQuickItem *padKey = item("padKey1");
            QQuickItem *mark = padKey ? findItem(padKey, "holdMark") : nullptr;
            QQuickItem *plain = item("padKey2") ? findItem(item("padKey2"), "holdMark") : nullptr;
            report("key-hold: corner mark shown=%d, plain key's=%d %s\n", shown(mark), shown(plain),
                   shown(mark) && !shown(plain) ? "OK" : "FAILED");
            const QString bad = fits({"keyHold", "keyHoldCaption", "holdChip-1", "actionChip-1", "titleField"});
            report("key-hold: problems=[%s] %s\n", qPrintable(bad), bad.isEmpty() ? "OK" : "FAILED");
            grab(small ? "key-hold-small" : "key-hold");
            deck.save();
            QTest::qWait(800);
            const QJsonObject saved = savedKey(1);
            report("key-hold: saved %s %s\n", QJsonDocument(saved).toJson(QJsonDocument::Compact).constData(),
                   saved.value("hold_command") == "omarchy-launch-terminal" && saved.value("command") == "echo tap"
                           && !saved.contains("hold_action")
                       ? "OK" : "FAILED");
            // A set hold on the service's other form: an action.
            deck.setHoldAction(1, "set", "daily");
            QTest::qWait(300);
            deck.save();
            QTest::qWait(800);
            const QJsonObject again = savedKey(1);
            report("key-hold: saved set hold %s %s\n", QJsonDocument(again).toJson(QJsonDocument::Compact).constData(),
                   again.value("hold_action") == "set:daily" && !again.contains("hold_command") ? "OK" : "FAILED");
            // Clear takes the hold too.
            deck.clearItem(1);
            QTest::qWait(300);
            report("key-hold: cleared hold=%s mark=%d %s\n", qPrintable(deck.holdItem(1).value("action").toString()),
                   int(deck.item(1).value("hasHold").toBool()),
                   deck.holdItem(1).value("action") == "none" && !deck.item(1).value("hasHold").toBool() ? "OK" : "FAILED");
        } else if (scenario == "key-hold-command") {
            // "Run a command" dragged onto a chip opens that chip's own field;
            // Enter in the library fills the chip last used.
            QString runTitle;
            for (int i = 0; i < library.rowCount(); ++i)
                if (library.entry(i).value("kind") == "command" && library.entry(i).value("value").toString().isEmpty())
                    runTitle = library.entry(i).value("title").toString();
            auto fieldFocused = [&](const QString &name) {
                QQuickItem *f = item(name);
                return f && f->hasActiveFocus();
            };
            deck.setSelected(1);
            QTest::qWait(400);
            deck.setAction(1, "command", "echo tap");
            QTest::qWait(300);
            library.setQuery(runTitle);
            QTest::qWait(400);
            dragRow(runTitle, item("holdChip-1"));
            const bool holdField = fieldFocused("holdCommandField-1"), pressField = fieldFocused("commandField-1");
            for (char ch : QByteArray("echo held")) QTest::keyClick(window, ch);
            key(Qt::Key_Return);
            QTest::qWait(300);
            report("key-hold-command: drop on hold: hold field focused=%d press field focused=%d hold='%s' press='%s' %s\n",
                   holdField, pressField, qPrintable(deck.holdItem(1).value("command").toString()),
                   qPrintable(deck.item(1).value("command").toString()),
                   holdField && !pressField && deck.holdItem(1).value("command") == "echo held"
                           && deck.item(1).value("command") == "echo tap"
                       ? "OK" : "FAILED");
            grab("key-hold-command");
            // The hold was the last used; a drop on the press still opens the press field.
            dragRow(runTitle, item("actionChip-1"));
            const bool pressField2 = fieldFocused("commandField-1"), holdField2 = fieldFocused("holdCommandField-1");
            for (char ch : QByteArray("echo press")) QTest::keyClick(window, ch);
            key(Qt::Key_Return);
            QTest::qWait(300);
            report("key-hold-command: drop on press: press field focused=%d hold field focused=%d press='%s' hold='%s' %s\n",
                   pressField2, holdField2, qPrintable(deck.item(1).value("command").toString()),
                   qPrintable(deck.holdItem(1).value("command").toString()),
                   pressField2 && !holdField2 && deck.item(1).value("command") == "echo press"
                           && deck.holdItem(1).value("command") == "echo held"
                       ? "OK" : "FAILED");
            // Enter fills the chip last used: click the hold chip, then Enter in the library.
            QQuickItem *hold = item("holdChip-1");
            const QPointF at = hold->mapToScene(QPointF(hold->width() / 6, hold->height() / 2));
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, at.toPoint());
            QTest::qWait(200);
            library.setQuery("Terminal");
            QTest::qWait(300);
            QMetaObject::invokeMethod(item("actionLibrary"), "focusSearch");
            QTest::qWait(200);
            key(Qt::Key_Return);
            QTest::qWait(300);
            report("key-hold-command: Enter with hold chip used: hold='%s' press='%s' %s\n",
                   qPrintable(deck.holdItem(1).value("command").toString()),
                   qPrintable(deck.item(1).value("command").toString()),
                   deck.holdItem(1).value("command") == "omarchy-launch-terminal"
                           && deck.item(1).value("command") == "echo press"
                       ? "OK" : "FAILED");
            // And the press chip, once it is the one used.
            QQuickItem *press = item("actionChip-1");
            const QPointF at2 = press->mapToScene(QPointF(press->width() / 6, press->height() / 2));
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, at2.toPoint());
            QTest::qWait(200);
            library.setQuery("Browser");
            QMetaObject::invokeMethod(item("actionLibrary"), "focusSearch");
            QTest::qWait(300);
            key(Qt::Key_Return);
            QTest::qWait(300);
            report("key-hold-command: Enter with press chip used: press='%s' hold='%s' %s\n",
                   qPrintable(deck.item(1).value("command").toString()),
                   qPrintable(deck.holdItem(1).value("command").toString()),
                   deck.item(1).value("command") != "echo press" && deck.holdItem(1).value("command") == "omarchy-launch-terminal"
                       ? "OK" : "FAILED");
        } else if (scenario == "key-hold-timer-hidden") {
            deck.setSelected(5);
            QTest::qWait(400);
            const bool plainShown = shown(item("keyHold"));
            deck.setLive(5, "timer");
            QTest::qWait(500);
            const bool timerShown = shown(item("keyHold"));
            report("key-hold-timer-hidden: plain key shows section=%d, as a timer=%d, minutes field shown=%d %s\n",
                   plainShown, timerShown, shown(item("timerMinutes")),
                   plainShown && !timerShown && shown(item("timerMinutes")) ? "OK" : "FAILED");
            grab("key-hold-timer-hidden");
            // Becoming a timer dropped the hold it had.
            deck.setLive(5, "");
            QTest::qWait(300);
            deck.setHoldAction(5, "command", "echo held");
            deck.setLive(5, "timer");
            QTest::qWait(300);
            report("key-hold-timer-hidden: hold on a timer='%s' %s\n", qPrintable(deck.holdItem(5).value("command").toString()),
                   deck.holdItem(5).value("action") == "none" ? "OK" : "FAILED");
        } else if (scenario == "key-hold-old-service") {
            deck.setSelected(5);
            QTest::qWait(400);
            report("key-hold-old-service: hold offered=%d section shown=%d press chip compact=%d %s\n",
                   int(deck.hasFeature("hold")), shown(item("keyHold")),
                   int(item("actionChip-5") && item("actionChip-5")->property("compact").toBool()),
                   !deck.hasFeature("hold") && !shown(item("keyHold")) && item("actionChip-5")
                           && !item("actionChip-5")->property("compact").toBool()
                       ? "OK" : "FAILED");
            deck.setSelected(102);
            QTest::qWait(500);
            report("key-hold-old-service: knob hold row shown=%d %s\n", shown(item("controlHoldRow")),
                   !shown(item("controlHoldRow")) ? "OK" : "FAILED");
            grab("key-hold-old-service");
        } else if (scenario.startsWith("control-hold")) {
            // The knob press: Press, then When held under it, none for the turns.
            deck.setSelected(102);
            QTest::qWait(500);
            QQuickItem *row = item("controlHoldRow");
            const QString bad0 = fits({"controlHoldRow", "holdChip-102", "actionChip-102", "actionChip-103",
                                       "actionChip-104", "labelPictureRow"});
            report("control-hold: knob row shown=%d turn chips hold=%d/%d problems=[%s] %s\n", shown(row),
                   item("holdChip-103") != nullptr, item("holdChip-104") != nullptr, qPrintable(bad0),
                   shown(row) && !item("holdChip-103") && !item("holdChip-104") && bad0.isEmpty() ? "OK" : "FAILED");
            dragRow(titleOf("command", "omarchy-audio-output-volume raise"), item("holdChip-102"));
            const QVariantMap hold = deck.holdItem(102);
            report("control-hold: dropped hold='%s' press='%s' turn='%s' %s\n",
                   qPrintable(hold.value("command").toString()), qPrintable(deck.item(102).value("command").toString()),
                   qPrintable(deck.holdItem(103).value("action").toString()),
                   hold.value("command") == "omarchy-audio-output-volume raise"
                           && deck.item(102).value("command") == "pamixer -t"
                           && deck.holdItem(103).value("action") == "none"
                       ? "OK" : "FAILED");
            // The hold chip is the one target: only it is highlighted, and Enter in
            // the library fills it.
            QQuickItem *holdChipItem = item("holdChip-102");
            const QPointF hp = holdChipItem->mapToScene(QPointF(holdChipItem->width() / 6, holdChipItem->height() / 2));
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, hp.toPoint());
            QTest::qWait(300);
            const bool holdTarget = item("holdChip-102")->property("target").toBool();
            const bool pressTarget = item("actionChip-102")->property("target").toBool();
            report("control-hold: hold chip used: hold highlighted=%d press highlighted=%d %s\n", holdTarget, pressTarget,
                   holdTarget && !pressTarget ? "OK" : "FAILED");
            grab(small ? "control-hold-small" : "control-hold-knob-press");
            library.setQuery(titleOf("command", "omarchy-audio-output-volume mute-toggle"));
            QMetaObject::invokeMethod(item("actionLibrary"), "focusSearch");
            QTest::qWait(300);
            key(Qt::Key_Return);
            QTest::qWait(300);
            report("control-hold: Enter fills hold='%s' press='%s' %s\n",
                   qPrintable(deck.holdItem(102).value("command").toString()),
                   qPrintable(deck.item(102).value("command").toString()),
                   deck.holdItem(102).value("command") == "omarchy-audio-output-volume mute-toggle"
                           && deck.item(102).value("command") == "pamixer -t"
                       ? "OK" : "FAILED");
            library.setQuery("");
            QTest::qWait(200);
            deck.save();
            QTest::qWait(800);
            const QJsonObject saved = savedControl("knob_press");
            report("control-hold: saved %s %s\n", QJsonDocument(saved).toJson(QJsonDocument::Compact).constData(),
                   saved.value("hold_command") == "omarchy-audio-output-volume mute-toggle" && saved.value("command") == "pamixer -t"
                       ? "OK" : "FAILED");
            // A round button gets the same row.
            deck.setSelected(100);
            QTest::qWait(500);
            const QString bad1 = fits({"controlHoldRow", "holdChip-100", "actionChip-100", "labelPictureRow"});
            report("control-hold: round button row problems=[%s] %s\n", qPrintable(bad1), bad1.isEmpty() ? "OK" : "FAILED");
            grab(small ? "control-hold-button-small" : "control-hold-button");
        }
    } else if (scenario.startsWith("key-live") || scenario.startsWith("key-timer") || scenario == "key-agents"
               || scenario == "key-agent" || scenario == "key-agent-small" || scenario == "strip-agent" || scenario == "strip-agent-small"
               || scenario == "key-agent-old-service" || scenario.contains("key-shows-warnings")
               || scenario.contains("key-animation")) {
        // Shows: a strip cell and a key become live screens, previewed with
        // the sample values and saved as `live`; back to their own picture.
        // Shown: drawn, under no fading editor (a waiting control is dimmed).
        auto shown = [&](QQuickItem *it) {
            if (!it || !it->isVisible())
                return false;
            for (QQuickItem *p = it->parentItem(); p; p = p->parentItem())
                if (!p->isVisible() || p->opacity() < 0.99)
                    return false;
            return true;
        };
        auto overlay = [&] {
            return window->contentItem()->parentItem() ? window->contentItem()->parentItem() : window->contentItem();
        };
        // Opens the Shows list in `editor` and picks `kind` ("own" for its own picture).
        auto choose = [&](QQuickItem *editor, const QString &kind, const QString &shot = {}) {
            QQuickItem *box = editor ? findItem(editor, "keyShows") : nullptr;
            if (!box) {
                report("%s: no Shows list FAILED\n", qPrintable(scenario));
                return false;
            }
            clickItem(box);
            QTest::qWait(400);
            QQuickItem *entry = findItem(overlay(), "keyShows-" + kind);
            if (!entry || !shown(entry)) {
                report("%s: no Shows entry %s FAILED\n", qPrintable(scenario), qPrintable(kind));
                return false;
            }
            if (!shot.isEmpty())
                grab(shot);
            clickItem(entry);
            QTest::qWait(400);
            return true;
        };
        auto savedEntry = [&](int position) {
            const QJsonArray savedKeys = QJsonDocument::fromJson(written()).object().value("pages").toArray()
                                             .at(0).toObject().value("keys").toArray();
            for (const QJsonValue &k : savedKeys)
                if (k.toObject().value("position").toInt() == position)
                    return k.toObject();
            return QJsonObject();
        };
        // The latest preview of `index` is the sample face of `kind`.
        auto previewIs = [&](int index, const QString &kind) {
            const QImage preview(QUrl(deck.item(index).value("previewUrl").toString()).toLocalFile());
            return !preview.isNull() && preview == QImage(root + "/livefaces/" + kind + ".png");
        };
        auto *keyEditor = item("keyInspector");
        auto *labelEditor = item("labelInspector");
        auto enabledIn = [&](QQuickItem *editor, const QString &name) {
            QQuickItem *it = editor ? findItem(editor, name) : nullptr;
            return it && it->isEnabled();
        };
        // What is wrong with the named items in `editor`: missing, outside it,
        // cut short, overflowing or overlapping each other; "" when nothing.
        auto problems = [&](QQuickItem *editor, const QStringList &names) {
            QStringList bad;
            if (!editor)
                return QString("no editor");
            const QRectF box = editor->mapRectToScene(QRectF(0, 0, editor->width(), editor->height()));
            QList<QPair<QString, QRectF>> rects;
            for (const QString &name : names) {
                QQuickItem *it = findItem(editor, name);
                if (!it || !shown(it)) {
                    bad << name + " missing";
                    continue;
                }
                const QRectF r = it->mapRectToScene(QRectF(0, 0, it->width(), it->height()));
                if (!box.contains(r))
                    bad << name + " outside";
                if (r.width() < 1 || r.height() < 1)
                    bad << name + " empty";
                // Text cut short: its own, or its content's.
                QQuickItem *text = it->property("contentItem").value<QQuickItem *>();
                for (QQuickItem *t : {it, text})
                    if (t && t->property("truncated").toBool())
                        bad << name + " truncated";
                // Wrapped text taller than the room it sits in.
                if (it->property("wrapMode").isValid() && it->parentItem() && it->height() > it->parentItem()->height())
                    bad << name + " overflows";
                for (const auto &[other, o] : rects)
                    if (r.intersects(o))
                        bad << name + " overlaps " + other;
                rects.append({name, r});
            }
            return bad.join(", ");
        };
        if (scenario == "key-live") {
            // Strip cell 16 (under round button 1) shows the clock.
            deck.setSelected(15);
            QTest::qWait(400);
            if (auto *row = item("labelPictureRow"))
                clickItem(row);
            QTest::qWait(400);
            report("key-live: label editor shown=%d %s\n", shown(labelEditor), shown(labelEditor) ? "OK" : "FAILED");
            choose(labelEditor, "clock", "key-live-menu");
            const QVariantMap cell = deck.item(15);
            QTest::qWait(800);
            QQuickItem *note = labelEditor ? findItem(labelEditor, "keyLiveNote") : nullptr;
            const QString noteText = note && shown(note) ? note->property("text").toString() : QString();
            report("key-live: live=%s label kept=%s unsaved=%d note='%s' %s\n", qPrintable(cell.value("live").toString()),
                   qPrintable(cell.value("label").toString()), deck.unsavedCount(), qPrintable(noteText),
                   cell.value("live") == "clock" && cell.value("label") == "Vol" && deck.unsavedCount() == 1
                           && noteText == "This screen shows the clock live." ? "OK" : "FAILED");
            report("key-live: render-key --live clock=%d preview is the clock=%d %s\n",
                   int(cliLog().contains("--live clock")), int(previewIs(15, "clock")),
                   cliLog().contains("--live clock") && previewIs(15, "clock") ? "OK" : "FAILED");
            // Label, icon and picture wait; the colour still applies.
            const bool title = enabledIn(labelEditor, "titleField"), apps = enabledIn(labelEditor, "appIconsButton"),
                       face = labelEditor && shown(findItem(labelEditor, "faceSwitch")),
                       icons = labelEditor && shown(findItem(labelEditor, "iconSearch")),
                       swatch = enabledIn(labelEditor, "swatch-blue");
            report("key-live: enabled title=%d app icons=%d; shown face switch=%d icons=%d; swatch enabled=%d %s\n",
                   title, apps, face, icons, swatch, !title && !apps && !face && !icons && swatch ? "OK" : "FAILED");
            if (labelEditor)
                if (QQuickItem *blue = findItem(labelEditor, "swatch-blue"))
                    clickItem(blue);
            QTest::qWait(400);
            report("key-live: colour=%s live=%s %s\n", qPrintable(deck.item(15).value("color").toString()),
                   qPrintable(deck.item(15).value("live").toString()),
                   deck.item(15).value("color") == "blue" && deck.item(15).value("live") == "clock" ? "OK" : "FAILED");
            grab("key-live");
            // A key: Key 7 shows CPU and memory, its action untouched.
            deck.setSelected(6);
            QTest::qWait(400);
            choose(keyEditor, "system");
            QTest::qWait(800);
            QQuickItem *chip = item("actionChip-6");
            report("key-live: key 7 live=%s chip enabled=%d preview is system=%d %s\n",
                   qPrintable(deck.item(6).value("live").toString()), chip && chip->isEnabled(),
                   int(previewIs(6, "system")),
                   deck.item(6).value("live") == "system" && chip && chip->isEnabled() && previewIs(6, "system")
                       ? "OK" : "FAILED");
            grab("key-live-key");
            // Saved: `live` goes to the service with each screen, the rest as it was.
            deck.save();
            QTest::qWait(800);
            const QJsonObject strip = savedEntry(15), key7 = savedEntry(6);
            report("key-live: saved 16=%s 7=%s %s\n", QJsonDocument(strip).toJson(QJsonDocument::Compact).constData(),
                   QJsonDocument(key7).toJson(QJsonDocument::Compact).constData(),
                   strip == QJsonObject{{"position", 15}, {"label", "Vol"}, {"live", "clock"}, {"color", "blue"}}
                           && key7 == QJsonObject{{"position", 6}, {"label", "Night"}, {"icon", "dot"},
                                                  {"color", "muted"}, {"command", "omarchy-launch-night"},
                                                  {"live", "system"}}
                       ? "OK" : "FAILED");
        } else if (scenario == "key-live-off") {
            // Key 7 shows the song playing; back to its own picture.
            deck.setLive(6, "media");
            deck.setSelected(6);
            QTest::qWait(1000);
            grab("key-live-off-before");
            choose(keyEditor, "own");
            QTest::qWait(800);
            const QVariantMap key7 = deck.item(6);
            QQuickItem *grid = keyEditor ? findItem(keyEditor, "iconSearch") : nullptr;
            report("key-live-off: live='%s' label=%s icons shown=%d title enabled=%d unsaved=%d %s\n",
                   qPrintable(key7.value("live").toString()), qPrintable(key7.value("label").toString()),
                   shown(grid), enabledIn(keyEditor, "titleField"), deck.unsavedCount(),
                   key7.value("live").toString().isEmpty() && key7.value("label") == "Night" && shown(grid)
                           && enabledIn(keyEditor, "titleField") && deck.unsavedCount() == 0
                       ? "OK" : "FAILED");
            grab("key-live-off");
            // Ctrl+Z (the keyboard back on the pad) brings the live screen back.
            key(Qt::Key_Escape);
            key(Qt::Key_Z, Qt::ControlModifier);
            QTest::qWait(300);
            report("key-live-off: undo live=%s %s\n", qPrintable(deck.item(6).value("live").toString()),
                   deck.item(6).value("live") == "media" ? "OK" : "FAILED");
        } else if (scenario == "key-live-oldservice") {
            // The pad service predates live screens and app icons: Shows and
            // App icons are off, a note says why, and an installed app comes
            // without its icon; nothing asks the service for either option.
            deck.setSelected(4);
            QTest::qWait(600);
            QQuickItem *note = keyEditor ? findItem(keyEditor, "liveScreensNote") : nullptr;
            const bool showsOn = enabledIn(keyEditor, "keyShows"), appsOn = enabledIn(keyEditor, "appIconsButton");
            const QString noteText = note && shown(note) ? note->property("text").toString() : QString();
            const QString bad = problems(keyEditor, {"keyShows", "faceSwitch", "iconSearch", "titleField",
                                                     "swatch-foreground", "appIconsButton", "liveScreensNote",
                                                     "actionChip-4"});
            report("key-live-oldservice: live screens=%d shows enabled=%d app icons enabled=%d note='%s' problems=[%s] %s\n",
                   deck.liveScreens(), showsOn, appsOn, qPrintable(noteText), qPrintable(bad),
                   !deck.liveScreens() && !showsOn && !appsOn
                           && noteText == "Update the pad service to use live screens and app icons." && bad.isEmpty()
                       ? "OK" : "FAILED");
            // The installed Files app from the library: its command, name and
            // the built-in icon, no icon file.
            auto *panel = item("actionLibrary");
            if (panel)
                QMetaObject::invokeMethod(panel, "focusSearch");
            QTest::qWait(100);
            for (QChar ch : QString("files"))
                QTest::keyClick(window, ch.toLatin1());
            QTest::qWait(200);
            key(Qt::Key_Down);
            key(Qt::Key_Return);
            QTest::qWait(1000);
            const QVariantMap files = deck.item(4);
            report("key-live-oldservice: key 5 command='%s' label=%s icon=%s iconImage='%s' icon file=%d %s\n",
                   qPrintable(files.value("command").toString()), qPrintable(files.value("label").toString()),
                   qPrintable(files.value("icon").toString()), qPrintable(files.value("iconImage").toString()),
                   int(QFile::exists(setsRoot + "/sets/daily/icons/org.gnome.Nautilus.desktop.png")),
                   files.value("command") == "uwsm-app -- org.gnome.Nautilus.desktop" && files.value("label") == "Files"
                           && files.value("icon") == "monitor" && files.value("iconImage").toString().isEmpty()
                           && !QFile::exists(setsRoot + "/sets/daily/icons/org.gnome.Nautilus.desktop.png")
                       ? "OK" : "FAILED");
            key(Qt::Key_Escape);
            QTest::qWait(300);
            grab("key-live-oldservice");
            // German at the smallest window: the note still fits on its line.
            writeFile(root + "/lang/language", "de\n");
            window->resize(900, 640);
            QTest::qWait(1200);
            const QString smallText = note && shown(note) ? note->property("text").toString() : QString();
            const QString smallBad = problems(keyEditor, {"keyShows", "faceSwitch", "iconSearch", "titleField",
                                                          "swatch-foreground", "appIconsButton", "liveScreensNote",
                                                          "actionChip-4"});
            report("key-live-oldservice: small German note='%s' problems=[%s] %s\n", qPrintable(smallText),
                   qPrintable(smallBad),
                   smallText == "Aktualisiere den Pad-Dienst für Live-Bildschirme und App-Symbole." && smallBad.isEmpty()
                       ? "OK" : "FAILED");
            grab("key-live-oldservice-small");
            const QString log = cliLog();
            auto *banner = item("problemBanner");
            const bool bannerShown = banner && !banner->property("text").toString().isEmpty();
            report("key-live-oldservice: probes=%d --live=%d --icon-image=%d error banner=%d %s\n",
                   int(log.count("render-key --help")), int(log.contains("--live")), int(log.contains("--icon-image")),
                   bannerShown,
                   log.count("render-key --help") == 1 && !log.contains("--live") && !log.contains("--icon-image")
                           && !bannerShown
                       ? "OK" : "FAILED");
        } else if (scenario == "key-timer") {
            // Key 7 (Night, which runs a command) becomes a 25-minute timer:
            // "When pressed" gives way to Minutes and a note; 10 minutes is
            // previewed and saved as timer_seconds 600.
            deck.setSelected(6);
            QTest::qWait(400);
            choose(keyEditor, "timer", "key-timer-menu");
            QTest::qWait(800);
            QQuickItem *chip = item("actionChip-6");
            QQuickItem *minutes = keyEditor ? findItem(keyEditor, "timerMinutes") : nullptr;
            QQuickItem *note = keyEditor ? findItem(keyEditor, "timerNote") : nullptr;
            const QVariantMap key7 = deck.item(6);
            report("key-timer: live=%s seconds=%d unsaved=%d chip shown=%d minutes='%s' note='%s' preview 25:00=%d %s\n",
                   qPrintable(key7.value("live").toString()), key7.value("timerSeconds").toInt(), deck.unsavedCount(),
                   shown(chip), minutes ? qPrintable(minutes->property("text").toString()) : "?",
                   note && shown(note) ? qPrintable(note->property("text").toString()) : "", int(previewIs(6, "timer")),
                   key7.value("live") == "timer" && key7.value("timerSeconds") == 1500 && deck.unsavedCount() == 1
                           && !shown(chip) && minutes && shown(minutes) && minutes->property("text") == "25" && note
                           && shown(note) && note->property("text") == "Tap starts or pauses it; holding resets it."
                           && previewIs(6, "timer")
                       ? "OK" : "FAILED");
            const QString bad = problems(keyEditor, {"keyShows", "keyLiveNote", "titleField", "swatch-foreground",
                                                     "appIconsButton", "timerMinutes", "timerNote"});
            report("key-timer: problems=[%s] %s\n", qPrintable(bad), bad.isEmpty() ? "OK" : "FAILED");
            grab("key-timer");
            // Ten minutes, typed.
            if (minutes) {
                clickItem(minutes);
                QTest::qWait(100);
                key(Qt::Key_A, Qt::ControlModifier);
                for (char ch : QByteArray("10"))
                    QTest::keyClick(window, ch);
                key(Qt::Key_Return);
            }
            QTest::qWait(800);
            report("key-timer: 10 minutes seconds=%d preview 10:00=%d render asked=%d %s\n",
                   deck.item(6).value("timerSeconds").toInt(), int(previewIs(6, "timer-600")),
                   int(cliLog().contains("\"timer_seconds\":600")),
                   deck.item(6).value("timerSeconds") == 600 && previewIs(6, "timer-600")
                           && cliLog().contains("\"timer_seconds\":600")
                       ? "OK" : "FAILED");
            grab("key-timer-minutes");
            // Out of range: back to what it had.
            if (minutes) {
                clickItem(minutes);
                QTest::qWait(100);
                key(Qt::Key_A, Qt::ControlModifier);
                for (char ch : QByteArray("0"))
                    QTest::keyClick(window, ch);
                key(Qt::Key_Return);
            }
            QTest::qWait(300);
            report("key-timer: 0 minutes refused seconds=%d field='%s' %s\n", deck.item(6).value("timerSeconds").toInt(),
                   minutes ? qPrintable(minutes->property("text").toString()) : "?",
                   deck.item(6).value("timerSeconds") == 600 && minutes && minutes->property("text") == "10"
                       ? "OK" : "FAILED");
            // Typed: 1440 is the most (24 hours).
            auto typeMinutes = [&](const QByteArray &text, bool enter) {
                if (!minutes)
                    return;
                clickItem(minutes);
                QTest::qWait(100);
                key(Qt::Key_A, Qt::ControlModifier);
                for (char ch : text)
                    QTest::keyClick(window, ch);
                if (enter)
                    key(Qt::Key_Return);
                QTest::qWait(300);
            };
            typeMinutes("1440", true);
            report("key-timer: 1440 minutes seconds=%d %s\n", deck.item(6).value("timerSeconds").toInt(),
                   deck.item(6).value("timerSeconds") == 86400 ? "OK" : "FAILED");
            // 0, then Tab out of the field (the title is off while live): no
            // write, the real minutes back.
            typeMinutes("0", false);
            key(Qt::Key_Tab);
            QTest::qWait(300);
            report("key-timer: 0 then left seconds=%d field='%s' focus left=%d %s\n", deck.item(6).value("timerSeconds").toInt(),
                   minutes ? qPrintable(minutes->property("text").toString()) : "?", minutes && !minutes->hasActiveFocus(),
                   deck.item(6).value("timerSeconds") == 86400 && minutes && minutes->property("text") == "1440"
                           && !minutes->hasActiveFocus()
                       ? "OK" : "FAILED");
            // Emptied, then left: the same.
            typeMinutes("", false);
            key(Qt::Key_Tab);
            QTest::qWait(300);
            report("key-timer: empty then left field='%s' %s\n",
                   minutes ? qPrintable(minutes->property("text").toString()) : "?",
                   minutes && minutes->property("text") == "1440" ? "OK" : "FAILED");
            // A length in seconds set by hand: shown rounded with a hint;
            // typing the rounded minutes writes them.
            deck.setTimerSeconds(6, 90);
            QTest::qWait(300);
            QQuickItem *exact = keyEditor ? findItem(keyEditor, "timerExact") : nullptr;
            report("key-timer: 90 s field='%s' hint='%s' %s\n",
                   minutes ? qPrintable(minutes->property("text").toString()) : "?",
                   exact && shown(exact) ? qPrintable(exact->property("text").toString()) : "",
                   minutes && minutes->property("text") == "2" && exact && shown(exact)
                           && exact->property("text") == "Now 90 s"
                       ? "OK" : "FAILED");
            grab("key-timer-exact");
            typeMinutes("2", true);
            report("key-timer: typed 2 seconds=%d hint shown=%d %s\n", deck.item(6).value("timerSeconds").toInt(),
                   shown(exact), deck.item(6).value("timerSeconds") == 120 && !shown(exact) ? "OK" : "FAILED");
            typeMinutes("10", true);
            // A library entry dropped on the timer changes nothing hidden.
            {
                const QVariantMap before = deck.item(6);
                if (auto *panel = item("actionLibrary"))
                    QMetaObject::invokeMethod(panel, "focusSearch");
                QTest::qWait(100);
                for (QChar ch : QString("terminal"))
                    QTest::keyClick(window, ch.toLatin1());
                QTest::qWait(200);
                key(Qt::Key_Down);
                key(Qt::Key_Return);
                QTest::qWait(400);
                report("key-timer: library Enter on the timer unchanged=%d %s\n", deck.item(6) == before,
                       deck.item(6) == before ? "OK" : "FAILED");
                key(Qt::Key_Escape);
                QTest::qWait(200);
            }
            // One undo step back is 25 minutes again (each length was one step).
            key(Qt::Key_Escape);
            for (int i = 0; i < 5; ++i)
                deck.undo();
            QTest::qWait(300);
            report("key-timer: undo seconds=%d field='%s' %s\n", deck.item(6).value("timerSeconds").toInt(),
                   minutes ? qPrintable(minutes->property("text").toString()) : "?",
                   deck.item(6).value("timerSeconds") == 1500 && minutes && minutes->property("text") == "25"
                       ? "OK" : "FAILED");
            for (int i = 0; i < 5; ++i)
                deck.redo();
            QTest::qWait(300);
            // A strip cell's Shows has agents but no timer.
            deck.setSelected(15);
            QTest::qWait(400);
            if (auto *row = item("labelPictureRow"))
                clickItem(row);
            QTest::qWait(400);
            QQuickItem *box = labelEditor ? findItem(labelEditor, "keyShows") : nullptr;
            if (box)
                clickItem(box);
            QTest::qWait(400);
            QQuickItem *timerEntry = findItem(overlay(), "keyShows-timer"),
                       *agentsEntry = findItem(overlay(), "keyShows-agents");
            report("key-timer: strip list timer=%d agents=%d %s\n", shown(timerEntry), shown(agentsEntry),
                   box && !shown(timerEntry) && shown(agentsEntry) ? "OK" : "FAILED");
            grab("key-timer-strip-menu");
            key(Qt::Key_Escape);
            QTest::qWait(300);
            // Saved as the service reads it; the command stays underneath.
            deck.save();
            QTest::qWait(800);
            const QJsonObject saved = savedEntry(6);
            report("key-timer: saved 7=%s %s\n", QJsonDocument(saved).toJson(QJsonDocument::Compact).constData(),
                   saved == QJsonObject{{"position", 6}, {"label", "Night"}, {"icon", "dot"}, {"color", "muted"},
                                        {"command", "omarchy-launch-night"}, {"live", "timer"}, {"timer_seconds", 600}}
                       ? "OK" : "FAILED");
            // Back to its own picture: the length goes, the press is back.
            deck.setSelected(6);
            QTest::qWait(400);
            choose(keyEditor, "own");
            QTest::qWait(400);
            report("key-timer: own picture live='%s' seconds=%d chip shown=%d %s\n",
                   qPrintable(deck.item(6).value("live").toString()), deck.item(6).value("timerSeconds").toInt(),
                   shown(item("actionChip-6")),
                   deck.item(6).value("live").toString().isEmpty() && deck.item(6).value("timerSeconds") == 0
                           && shown(item("actionChip-6"))
                       ? "OK" : "FAILED");
        } else if (scenario == "key-agents") {
            // Key 8 does nothing: as the agents screen it jumps to the waiting
            // agent, which the chip names; back to its own picture, nothing.
            deck.setSelected(7);
            QTest::qWait(400);
            choose(keyEditor, "agents", "key-agents-menu");
            QTest::qWait(800);
            QQuickItem *chip = item("actionChip-7");
            QQuickItem *note = keyEditor ? findItem(keyEditor, "keyLiveNote") : nullptr;
            const QVariantMap key8 = deck.item(7);
            const QString title = chip ? chip->property("title").toString() : QString();
            report("key-agents: live=%s action=%s chip='%s' note='%s' preview=%d %s\n",
                   qPrintable(key8.value("live").toString()), qPrintable(key8.value("other").toString()),
                   qPrintable(title), note && shown(note) ? qPrintable(note->property("text").toString()) : "",
                   int(previewIs(7, "agents")),
                   key8.value("live") == "agents" && key8.value("other") == "agents:next" && shown(chip)
                           && title == "Next agent" && note && shown(note)
                           && note->property("text") == "This screen shows your agents live." && previewIs(7, "agents")
                       ? "OK" : "FAILED");
            const QString bad = problems(keyEditor, {"keyShows", "keyLiveNote", "titleField", "swatch-foreground",
                                                     "appIconsButton", "actionChip-7"});
            report("key-agents: problems=[%s] %s\n", qPrintable(bad), bad.isEmpty() ? "OK" : "FAILED");
            grab("key-agents");
            deck.save();
            QTest::qWait(800);
            const QJsonObject saved = savedEntry(7);
            report("key-agents: saved 8=%s %s\n", QJsonDocument(saved).toJson(QJsonDocument::Compact).constData(),
                   saved == QJsonObject{{"position", 7}, {"label", Names[7]}, {"icon", "dot"}, {"color", "muted"},
                                        {"live", "agents"}, {"action", "agents:next"}}
                       ? "OK" : "FAILED");
            choose(keyEditor, "own");
            QTest::qWait(400);
            report("key-agents: own picture live='%s' action=%s %s\n", qPrintable(deck.item(7).value("live").toString()),
                   qPrintable(deck.item(7).value("action").toString()),
                   deck.item(7).value("live").toString().isEmpty() && deck.item(7).value("action") == "none"
                       ? "OK" : "FAILED");
        } else if (scenario == "key-agent" || scenario == "key-agent-small") {
            // Key 8 shows one agent: the lowest free slot (1), previewed as a
            // sample agent; its Agent number field applies on Enter and on
            // leaving, within 1 to 15, and the slot is saved. German at the
            // smallest window (key-agent-small) must not clip anything.
            if (scenario == "key-agent-small") {
                window->resize(900, 640);
                QTest::qWait(300);
            }
            deck.setSelected(7);
            QTest::qWait(400);
            choose(keyEditor, "agent", "key-agent-menu");
            QTest::qWait(800);
            QQuickItem *field = keyEditor ? findItem(keyEditor, "keyAgentSlot") : nullptr;
            QQuickItem *chip = item("actionChip-7");
            const QVariantMap key8 = deck.item(7);
            report("key-agent: live=%s slot=%d field='%s' chip shown=%d preview=%d render asked=%d %s\n",
                   qPrintable(key8.value("live").toString()), key8.value("agentSlot").toInt(),
                   field ? qPrintable(field->property("text").toString()) : "?", shown(chip), int(previewIs(7, "agent")),
                   int(cliLog().contains("--live agent") && cliLog().contains("\"agent_slot\":1")),
                   key8.value("live") == "agent" && key8.value("agentSlot") == 1 && field && shown(field)
                           && field->property("text") == "1" && shown(chip) && previewIs(7, "agent")
                           && cliLog().contains("--live agent") && cliLog().contains("\"agent_slot\":1")
                       ? "OK" : "FAILED");
            const QString bad = problems(keyEditor, {"keyShows", "keyLiveNote", "titleField", "swatch-foreground",
                                                     "appIconsButton", "keyAgentCaption", "keyAgentSlot", "actionChip-7"});
            report("key-agent: problems=[%s] %s\n", qPrintable(bad), bad.isEmpty() ? "OK" : "FAILED");
            // Shows names it "One agent" (German "Ein Agent"); the field's
            // hint is "1–15" with an en dash.
            {
                const bool de = scenario == "key-agent-small";
                QQuickItem *shows = keyEditor ? findItem(keyEditor, "keyShows") : nullptr;
                const QString shownText = shows ? shows->property("displayText").toString() : QString();
                const QString hint = field ? field->property("placeholderText").toString() : QString();
                report("key-agent: shows='%s' hint='%s' %s\n", qPrintable(shownText), qPrintable(hint),
                       shownText == (de ? QStringLiteral("Ein Agent") : QStringLiteral("One agent"))
                               && hint == QStringLiteral("1–15")
                           ? "OK" : "FAILED");
            }
            grab(scenario);
            auto typeSlot = [&](const QByteArray &text, bool enter) {
                if (!field)
                    return;
                clickItem(field);
                QTest::qWait(100);
                key(Qt::Key_A, Qt::ControlModifier);
                for (char ch : text)
                    QTest::keyClick(window, ch);
                if (enter)
                    key(Qt::Key_Return);
                QTest::qWait(300);
            };
            // 3, with Enter: the key follows agent 3 and the preview says so.
            typeSlot("3", true);
            report("key-agent: typed 3 slot=%d preview agent-3=%d %s\n", deck.item(7).value("agentSlot").toInt(),
                   int(previewIs(7, "agent-3")),
                   deck.item(7).value("agentSlot") == 3 && previewIs(7, "agent-3") ? "OK" : "FAILED");
            // 20, then left: kept within 15. 0: within 1.
            typeSlot("20", false);
            key(Qt::Key_Tab);
            QTest::qWait(300);
            report("key-agent: 20 then left slot=%d field='%s' %s\n", deck.item(7).value("agentSlot").toInt(),
                   field ? qPrintable(field->property("text").toString()) : "?",
                   deck.item(7).value("agentSlot") == 15 && field && field->property("text") == "15" ? "OK" : "FAILED");
            typeSlot("0", true);
            report("key-agent: 0 slot=%d %s\n", deck.item(7).value("agentSlot").toInt(),
                   deck.item(7).value("agentSlot") == 1 ? "OK" : "FAILED");
            // Letters never get in; emptied and left puts the slot back.
            typeSlot("x", false);
            const bool noLetters = field && field->property("text").toString() == "1";
            key(Qt::Key_Backspace);
            QTest::qWait(100);
            key(Qt::Key_Backspace);
            QTest::qWait(100);
            key(Qt::Key_Tab);
            QTest::qWait(300);
            report("key-agent: empty then left slot=%d field='%s' letters refused=%d %s\n",
                   deck.item(7).value("agentSlot").toInt(), field ? qPrintable(field->property("text").toString()) : "?",
                   int(noLetters),
                   deck.item(7).value("agentSlot") == 1 && field && field->property("text") == "1" && noLetters
                       ? "OK" : "FAILED");
            typeSlot("7", true);
            deck.save();
            QTest::qWait(800);
            const QJsonObject saved = savedEntry(7);
            report("key-agent: saved 8=%s %s\n", QJsonDocument(saved).toJson(QJsonDocument::Compact).constData(),
                   saved == QJsonObject{{"position", 7}, {"label", Names[7]}, {"icon", "dot"}, {"color", "muted"},
                                        {"live", "agent"}, {"agent_slot", 7}}
                       ? "OK" : "FAILED");
            // Back to its own picture: the slot goes.
            choose(keyEditor, "own");
            QTest::qWait(400);
            report("key-agent: own picture live='%s' slot=%d field shown=%d %s\n",
                   qPrintable(deck.item(7).value("live").toString()), deck.item(7).value("agentSlot").toInt(),
                   int(shown(findItem(keyEditor, "keyAgentSlot"))),
                   deck.item(7).value("live").toString().isEmpty() && deck.item(7).value("agentSlot") == 0
                           && !shown(findItem(keyEditor, "keyAgentSlot"))
                       ? "OK" : "FAILED");
        } else if (scenario == "strip-agent" || scenario == "strip-agent-small") {
            // A strip screen shows an agent too: the label editor gets the
            // Agent number field, the slot is the lowest free (1), saved.
            // strip-agent-small: German at the smallest window.
            if (scenario == "strip-agent-small") {
                window->resize(900, 640);
                QTest::qWait(300);
            }
            deck.setSelected(15);
            QTest::qWait(400);
            if (auto *row = item("labelPictureRow"))
                clickItem(row);
            QTest::qWait(400);
            choose(labelEditor, "agent", "strip-agent-menu");
            QTest::qWait(800);
            QQuickItem *field = labelEditor ? findItem(labelEditor, "keyAgentSlot") : nullptr;
            QQuickItem *chip = labelEditor ? findItem(labelEditor, "actionChip-15") : nullptr;
            const QVariantMap cell = deck.item(15);
            report("strip-agent: live=%s slot=%d field='%s' chip shown=%d preview=%d %s\n",
                   qPrintable(cell.value("live").toString()), cell.value("agentSlot").toInt(),
                   field ? qPrintable(field->property("text").toString()) : "?", shown(chip), int(previewIs(15, "agent")),
                   cell.value("live") == "agent" && cell.value("agentSlot") == 1 && field && shown(field)
                           && field->property("text") == "1" && !shown(chip) && previewIs(15, "agent")
                       ? "OK" : "FAILED");
            const QString bad = problems(labelEditor, {"keyShows", "keyLiveNote", "keyAgentCaption", "keyAgentSlot"});
            report("strip-agent: problems=[%s] %s\n", qPrintable(bad), bad.isEmpty() ? "OK" : "FAILED");
            grab(scenario);
            if (field) {
                clickItem(field);
                QTest::qWait(100);
                key(Qt::Key_A, Qt::ControlModifier);
                QTest::keyClick(window, '4');
                key(Qt::Key_Return);
                QTest::qWait(300);
            }
            deck.save();
            QTest::qWait(800);
            const QJsonObject saved = savedEntry(15);
            report("strip-agent: saved 16=%s %s\n", QJsonDocument(saved).toJson(QJsonDocument::Compact).constData(),
                   saved.value("live") == "agent" && saved.value("agent_slot") == 4 ? "OK" : "FAILED");
        } else if (scenario == "key-agent-old-service") {
            // A service without "agent-slots": Shows offers no Agent (Agents
            // stays), and an agent key from a newer set shows its face editor.
            deck.setSelected(7);
            QTest::qWait(400);
            QQuickItem *box = keyEditor ? findItem(keyEditor, "keyShows") : nullptr;
            if (box)
                clickItem(box);
            QTest::qWait(400);
            QQuickItem *agentEntry = findItem(overlay(), "keyShows-agent"), *agentsEntry = findItem(overlay(), "keyShows-agents");
            report("key-agent-old-service: Agent entry=%d Agents entry=%d slot field shown=%d %s\n", shown(agentEntry),
                   shown(agentsEntry), int(shown(findItem(keyEditor, "keyAgentSlot"))),
                   box && !shown(agentEntry) && shown(agentsEntry) && !shown(findItem(keyEditor, "keyAgentSlot"))
                       ? "OK" : "FAILED");
            grab("key-agent-old-service");
            key(Qt::Key_Escape);
            QTest::qWait(300);
            deck.setLive(7, "agent");
            report("key-agent-old-service: setLive agent live='%s' %s\n", qPrintable(deck.item(7).value("live").toString()),
                   deck.item(7).value("live").toString().isEmpty() ? "OK" : "FAILED");
        } else if (scenario == "key-shows-warnings" || scenario == "de-key-shows-warnings") {
            // Key 8 shows the agents' warnings: "Warnings" (German
            // "Warnungen") in Shows, previewed by the service's sample face
            // and saved as `live: agent_warnings`. Both at the smallest window.
            const bool de = scenario.startsWith("de");
            window->resize(900, 640);
            QTest::qWait(300);
            deck.setSelected(7);
            QTest::qWait(400);
            if (QQuickItem *box = keyEditor ? findItem(keyEditor, "keyShows") : nullptr)
                clickItem(box);
            QTest::qWait(400);
            QQuickItem *entry = findItem(overlay(), "keyShows-agent_warnings");
            const QString entryText = entry ? entry->property("modelData").toMap().value("text").toString() : QString();
            const QString want = de ? QStringLiteral("Warnungen") : QStringLiteral("Warnings");
            report("%s: entry shown=%d text='%s' %s\n", qPrintable(scenario), shown(entry), qPrintable(entryText),
                   shown(entry) && entryText == want ? "OK" : "FAILED");
            grab(scenario + "-menu");
            if (entry)
                clickItem(entry);
            QTest::qWait(800);
            const QVariantMap key8 = deck.item(7);
            QQuickItem *shows = keyEditor ? findItem(keyEditor, "keyShows") : nullptr;
            const QString shownText = shows ? shows->property("displayText").toString() : QString();
            QQuickItem *note = keyEditor ? findItem(keyEditor, "keyLiveNote") : nullptr;
            const QString noteText = note && shown(note) ? note->property("text").toString() : QString();
            const QString wantNote = de ? QStringLiteral("Dieser Bildschirm zeigt die Warnungen deiner Agenten live.")
                                        : QStringLiteral("This screen shows your agents' warnings live.");
            report("%s: live=%s shows='%s' note='%s' render asked=%d preview=%d %s\n", qPrintable(scenario),
                   qPrintable(key8.value("live").toString()), qPrintable(shownText), qPrintable(noteText),
                   int(cliLog().contains("--live agent_warnings")), int(previewIs(7, "agent_warnings")),
                   key8.value("live") == "agent_warnings" && shownText == want && noteText == wantNote
                           && cliLog().contains("--live agent_warnings") && previewIs(7, "agent_warnings")
                       ? "OK" : "FAILED");
            const QString bad = problems(keyEditor, {"keyShows", "keyLiveNote", "titleField", "swatch-foreground",
                                                     "appIconsButton", "actionChip-7"});
            report("%s: problems=[%s] %s\n", qPrintable(scenario), qPrintable(bad), bad.isEmpty() ? "OK" : "FAILED");
            grab(scenario);
            deck.save();
            QTest::qWait(800);
            const QJsonObject saved = savedEntry(7);
            report("%s: saved 8=%s %s\n", qPrintable(scenario), QJsonDocument(saved).toJson(QJsonDocument::Compact).constData(),
                   saved == QJsonObject{{"position", 7}, {"label", Names[7]}, {"icon", "dot"}, {"color", "muted"},
                                        {"live", "agent_warnings"}}
                       ? "OK" : "FAILED");
        } else if (scenario == "key-animation" || scenario == "de-key-animation") {
            // Key 4: the third face choice, Animation (German too, at the
            // smallest window); Choose animation… copies the GIF into the
            // set, the preview moves, and the save names it alone.
            const bool de = scenario.startsWith("de");
            if (de) {
                window->resize(900, 640);
                QTest::qWait(300);
            }
            deck.setSelected(3);
            QTest::qWait(400);
            QQuickItem *faceSwitch = keyEditor ? findItem(keyEditor, "faceSwitch") : nullptr;
            const QStringList labels = faceSwitch ? faceSwitch->property("labels").toStringList() : QStringList();
            // German at the smallest window: shorter words where the full
            // ones do not fit beside Shows.
            const QStringList want = de ? QStringList{"Symbol", "Bild", "Animation"}
                                        : QStringList{"Icon & label", "Picture", "Animation"};
            report("%s: choices=[%s] %s\n", qPrintable(scenario), qPrintable(labels.join(", ")),
                   labels == want ? "OK" : "FAILED");
            if (QQuickItem *tab = findText(keyEditor, "Animation"))
                clickItem(tab);
            QTest::qWait(400);
            QQuickItem *zone = keyEditor ? findItem(keyEditor, "animationDropZone") : nullptr;
            QQuickItem *choose = keyEditor ? findItem(keyEditor, "chooseAnimation") : nullptr;
            const QString chooseText = choose ? choose->property("text").toString() : QString();
            report("%s: zone shown=%d button='%s' %s\n", qPrintable(scenario), shown(zone), qPrintable(chooseText),
                   shown(zone) && chooseText == (de ? "Animation wählen…" : "Choose animation…") ? "OK" : "FAILED");
            grab(scenario + "-empty");
            QByteArray original;
            if (QFile f(animGif); f.open(QIODevice::ReadOnly))
                original = f.readAll();
            if (choose)
                clickItem(choose);
            QTest::qWait(1200);
            const QVariantMap key4 = deck.item(3);
            const QString animation = key4.value("animation").toString();
            QFile copy(setsRoot + "/sets/daily/" + animation);
            const bool copied = copy.open(QIODevice::ReadOnly) && copy.readAll() == original;
            QFile again(animGif);
            const bool untouched = again.open(QIODevice::ReadOnly) && again.readAll() == original && !original.isEmpty();
            report("%s: kind=%s animation=%s copied=%d original untouched=%d label kept=%s %s\n", qPrintable(scenario),
                   qPrintable(key4.value("kind").toString()), qPrintable(animation), int(copied), int(untouched),
                   qPrintable(key4.value("label").toString()),
                   key4.value("kind") == "animation" && animation.startsWith("animations/") && animation.endsWith(".gif")
                           && copied && untouched && key4.value("label") == Names[3]
                       ? "OK" : "FAILED");
            // The preview moves: three frames, playing.
            QQuickItem *moving = keyEditor ? findItem(keyEditor, "animationMoving") : nullptr;
            const int frames = moving ? moving->property("frameCount").toInt() : -1;
            const int first = moving ? moving->property("currentFrame").toInt() : -1;
            QTest::qWait(250);
            const int later = moving ? moving->property("currentFrame").toInt() : -1;
            report("%s: preview shown=%d frames=%d playing=%d frame %d -> %d %s\n", qPrintable(scenario), shown(moving),
                   frames, moving ? int(moving->property("playing").toBool()) : -1, first, later,
                   shown(moving) && frames == 3 && moving->property("playing").toBool() && first != later ? "OK" : "FAILED");
            const QString bad = problems(keyEditor, {"keyShows", "faceSwitch", "animationDropZone", "actionChip-3"})
                              + problems(keyEditor, {"animationPreview", "chooseAnimation", "animationHint"});
            report("%s: problems=[%s] %s\n", qPrintable(scenario), qPrintable(bad), bad.isEmpty() ? "OK" : "FAILED");
            QTest::qWait(600);
            grab(scenario);
            // The pad canvas shows its first frame, as the service draws it.
            const QImage preview(QUrl(deck.item(3).value("previewUrl").toString()).toLocalFile());
            report("%s: canvas preview is the first frame=%d %s\n", qPrintable(scenario),
                   int(!preview.isNull() && preview == QImage(animFrame)),
                   !preview.isNull() && preview == QImage(animFrame) ? "OK" : "FAILED");
            deck.save();
            QTest::qWait(800);
            const QJsonObject saved = savedEntry(3);
            report("%s: saved 4=%s %s\n", qPrintable(scenario), QJsonDocument(saved).toJson(QJsonDocument::Compact).constData(),
                   saved.value("animation") == animation && !saved.contains("image") && saved.value("label") == Names[3]
                       ? "OK" : "FAILED");
            if (!de) {
                // Back to Icon & label: a colour makes it a face, and no
                // animation is left behind.
                if (QQuickItem *tab = findText(keyEditor, "Icon & label"))
                    clickItem(tab);
                QTest::qWait(300);
                if (QQuickItem *swatch = findItem(keyEditor, "swatch-red"))
                    clickItem(swatch);
                QTest::qWait(400);
                report("%s: face after animation kind=%s animation='%s' %s\n", qPrintable(scenario),
                       qPrintable(deck.item(3).value("kind").toString()),
                       qPrintable(deck.item(3).value("animation").toString()),
                       deck.item(3).value("kind") == "face" && deck.item(3).value("animation").toString().isEmpty()
                           ? "OK" : "FAILED");
                deck.undo();
                QTest::qWait(300);
                // Clear key takes it off too.
                if (QQuickItem *clear = findItem(keyEditor, "clearItem"))
                    clickItem(clear);
                QTest::qWait(400);
                report("%s: cleared kind=%s animation='%s' %s\n", qPrintable(scenario),
                       qPrintable(deck.item(3).value("kind").toString()),
                       qPrintable(deck.item(3).value("animation").toString()),
                       deck.item(3).value("kind") == "empty" && deck.item(3).value("animation").toString().isEmpty()
                           ? "OK" : "FAILED");
                deck.save();
                QTest::qWait(800);
                report("%s: saved after clear has animation=%d %s\n", qPrintable(scenario),
                       int(savedEntry(3).contains("animation")), !savedEntry(3).contains("animation") ? "OK" : "FAILED");
            }
        } else if (scenario == "key-animation-video") {
            // A "video" Qt cannot play: the preview shows the first frame
            // the service draws instead.
            deck.setSelected(3);
            QTest::qWait(400);
            if (QQuickItem *tab = findText(keyEditor, "Animation"))
                clickItem(tab);
            QTest::qWait(300);
            QQuickItem *choose = findItem(keyEditor, "chooseAnimation");
            if (choose)
                clickItem(choose);
            // The copy runs in the background: the window says so, keeps
            // drawing, and the key takes the animation once it is there.
            QQuickItem *copying = findItem(keyEditor, "animationCopying");
            const bool sawCopying = QTest::qWaitFor([&] { return shown(copying); }, 3000);
            const bool chooseOff = choose && !choose->isEnabled();
            const QString during = deck.item(3).value("animation").toString();
            grab(scenario + "-copying");
            const bool done = QTest::qWaitFor([&] { return !animations.busy(); }, 10000);
            report("%s: copying shown=%d choose off=%d animation while copying='%s' done=%d copying hidden=%d %s\n",
                   qPrintable(scenario), int(sawCopying), int(chooseOff), qPrintable(during), int(done),
                   int(!shown(copying)),
                   sawCopying && chooseOff && during.isEmpty() && done && !shown(copying) ? "OK" : "FAILED");
            QTest::qWait(2000);
            const QString animation = deck.item(3).value("animation").toString();
            QQuickItem *still = findItem(keyEditor, "animationStill");
            const QImage shownStill(QUrl(still ? still->property("source").toUrl() : QUrl()).toLocalFile());
            report("%s: animation=%s still shown=%d still is the first frame=%d %s\n", qPrintable(scenario),
                   qPrintable(animation), shown(still), int(!shownStill.isNull() && shownStill == QImage(animFrame)),
                   animation.startsWith("animations/") && animation.endsWith(".mp4") && shown(still)
                           && !shownStill.isNull() && shownStill == QImage(animFrame)
                       ? "OK" : "FAILED");
            grab(scenario);
        } else if (scenario == "key-animation-big") {
            // Over 64 MiB: refused with a message the window shows; nothing
            // is copied and the key stays as it was.
            deck.setSelected(3);
            QTest::qWait(400);
            if (QQuickItem *tab = findText(keyEditor, "Animation"))
                clickItem(tab);
            QTest::qWait(300);
            if (QQuickItem *choose = findItem(keyEditor, "chooseAnimation"))
                clickItem(choose);
            QTest::qWait(800);
            const QString problem = window->property("problem").toString();
            report("%s: problem='%s' animation='%s' copied=%d unsaved=%d %s\n", qPrintable(scenario), qPrintable(problem),
                   qPrintable(deck.item(3).value("animation").toString()),
                   int(QFileInfo::exists(setsRoot + "/sets/daily/animations")), deck.unsavedCount(),
                   problem == "huge.mp4 is too big for a key: animations can be up to 64 MiB."
                           && deck.item(3).value("animation").toString().isEmpty()
                           && !QFileInfo::exists(setsRoot + "/sets/daily/animations") && deck.unsavedCount() == 0
                       ? "OK" : "FAILED");
            grab(scenario);
        } else if (scenario == "key-animation-old-service") {
            // A service that plays no animations: no Animation choice, and
            // nothing can set one.
            deck.setSelected(3);
            QTest::qWait(400);
            QQuickItem *faceSwitch = keyEditor ? findItem(keyEditor, "faceSwitch") : nullptr;
            const QStringList labels = faceSwitch ? faceSwitch->property("labels").toStringList() : QStringList();
            report("%s: choices=[%s] zone=%d %s\n", qPrintable(scenario), qPrintable(labels.join(", ")),
                   int(shown(findItem(keyEditor, "animationDropZone"))),
                   labels == QStringList{"Icon & label", "Picture"} && !shown(findItem(keyEditor, "animationDropZone"))
                       ? "OK" : "FAILED");
            grab(scenario);
            deck.setAnimation(3, "animations/spin.gif");
            report("%s: setAnimation animation='%s' unsaved=%d %s\n", qPrintable(scenario),
                   qPrintable(deck.item(3).value("animation").toString()), deck.unsavedCount(),
                   deck.item(3).value("animation").toString().isEmpty() && deck.unsavedCount() == 0 ? "OK" : "FAILED");
        } else if (scenario == "key-shows-warnings-old-service") {
            // A service without "agent-warnings": Shows offers no Warnings,
            // and nothing can set the warnings screen.
            deck.setSelected(7);
            QTest::qWait(400);
            QQuickItem *box = keyEditor ? findItem(keyEditor, "keyShows") : nullptr;
            if (box)
                clickItem(box);
            QTest::qWait(400);
            QQuickItem *warnings = findItem(overlay(), "keyShows-agent_warnings"),
                       *agent = findItem(overlay(), "keyShows-agent");
            report("%s: Warnings entry=%d One agent entry=%d %s\n", qPrintable(scenario), shown(warnings), shown(agent),
                   box && !shown(warnings) && shown(agent) ? "OK" : "FAILED");
            grab(scenario);
            key(Qt::Key_Escape);
            QTest::qWait(300);
            deck.setLive(7, "agent_warnings");
            report("%s: setLive agent_warnings live='%s' %s\n", qPrintable(scenario),
                   qPrintable(deck.item(7).value("live").toString()),
                   deck.item(7).value("live").toString().isEmpty() ? "OK" : "FAILED");
        } else if (scenario == "key-timer-small") {
            // German at the smallest window: the timer's Minutes and note fit
            // beside the face; the list with Timer and Agents fits too.
            window->resize(900, 640);
            QTest::qWait(300);
            deck.setSelected(6);
            QTest::qWait(400);
            choose(keyEditor, "timer", "key-timer-small-menu");
            QTest::qWait(800);
            QQuickItem *box = keyEditor ? findItem(keyEditor, "keyShows") : nullptr;
            const QString shownText = box ? box->property("displayText").toString() : QString();
            QQuickItem *note = keyEditor ? findItem(keyEditor, "timerNote") : nullptr;
            const QString bad = problems(keyEditor, {"keyShows", "keyLiveNote", "titleField", "swatch-foreground",
                                                     "appIconsButton", "timerMinutes", "timerNote"});
            report("key-timer-small: shows='%s' note='%s' problems=[%s] %s\n", qPrintable(shownText),
                   note ? qPrintable(note->property("text").toString()) : "?", qPrintable(bad),
                   shownText == "Timer" && note
                           && note->property("text") == "Tippen startet oder pausiert, Halten setzt zurück."
                           && bad.isEmpty()
                       ? "OK" : "FAILED");
            grab("key-timer-small");
            // German group separators are no digits: "1.000" is 1000 minutes,
            // "2.000" is too long and changes nothing.
            if (QQuickItem *minutes = keyEditor ? findItem(keyEditor, "timerMinutes") : nullptr) {
                auto typeMinutes = [&](const QByteArray &text) {
                    clickItem(minutes);
                    QTest::qWait(100);
                    key(Qt::Key_A, Qt::ControlModifier);
                    for (char ch : text)
                        QTest::keyClick(window, ch);
                    key(Qt::Key_Return);
                    QTest::qWait(300);
                };
                typeMinutes("1.000");
                const int thousand = deck.item(6).value("timerSeconds").toInt();
                const QString thousandText = minutes->property("text").toString();
                typeMinutes("2.000");
                report("key-timer-small: '1.000' seconds=%d field='%s'; '2.000' seconds=%d field='%s' %s\n", thousand,
                       qPrintable(thousandText), deck.item(6).value("timerSeconds").toInt(),
                       qPrintable(minutes->property("text").toString()),
                       thousand == 60000 && thousandText == "1000" && deck.item(6).value("timerSeconds") == 60000
                               && minutes->property("text") == "1000"
                           ? "OK" : "FAILED");
                key(Qt::Key_Escape);
                QTest::qWait(200);
            }
            if (box)
                clickItem(box);
            QTest::qWait(400);
            QStringList listBad;
            const QRectF win(0, 0, window->width(), window->height());
            for (const QString &kind : {QString("own"), QString("volume"), QString("media"), QString("clock"),
                                        QString("system"), QString("timer"), QString("agents")}) {
                QQuickItem *entry = findItem(overlay(), "keyShows-" + kind);
                if (!entry || !shown(entry)) {
                    listBad << kind + " missing";
                    continue;
                }
                if (!win.contains(entry->mapRectToScene(QRectF(0, 0, entry->width(), entry->height()))))
                    listBad << kind + " outside";
                QQuickItem *row = entry->property("contentItem").value<QQuickItem *>();
                for (QQuickItem *t : row ? row->childItems() : QList<QQuickItem *>())
                    if (t->property("truncated").toBool())
                        listBad << kind + " truncated";
            }
            report("key-timer-small: list problems=[%s] %s\n", qPrintable(listBad.join(", ")),
                   listBad.isEmpty() ? "OK" : "FAILED");
            grab("key-timer-small-list");
            key(Qt::Key_Escape);
        } else {
            // German at the smallest window: Shows, the face switch, the note
            // and the action all fit, nothing cut short; the list too.
            window->resize(900, 640);
            QTest::qWait(300);
            deck.setSelected(6);
            QTest::qWait(400);
            // Its own picture first: Shows and the face switch side by side.
            // German at 900 px: the caption gives way and titles the list.
            QQuickItem *caption = keyEditor ? findItem(keyEditor, "keyShowsCaption") : nullptr;
            report("key-live-small: own picture caption shown=%d\n", caption && caption->isVisible());
            const QString ownBad = problems(keyEditor, {"keyShows", "faceSwitch", "iconSearch",
                                                        "titleField", "swatch-foreground", "appIconsButton",
                                                        "actionChip-6"});
            report("key-live-small: own picture problems=[%s] %s\n", qPrintable(ownBad), ownBad.isEmpty() ? "OK" : "FAILED");
            grab("key-live-small-own");
            choose(keyEditor, "system", "key-live-small-menu");
            QTest::qWait(800);
            QQuickItem *note = keyEditor ? findItem(keyEditor, "keyLiveNote") : nullptr;
            QQuickItem *box = keyEditor ? findItem(keyEditor, "keyShows") : nullptr;
            const QString shownText = box ? box->property("displayText").toString() : QString();
            const QString bad = problems(keyEditor, {"keyShowsCaption", "keyShows", "keyLiveNote", "titleField",
                                                     "swatch-foreground", "appIconsButton", "actionChip-6"});
            report("key-live-small: shows='%s' note='%s' problems=[%s] %s\n", qPrintable(shownText),
                   note ? qPrintable(note->property("text").toString()) : "?", qPrintable(bad),
                   shownText == "CPU und Speicher" && note
                           && note->property("text") == "Dieser Bildschirm zeigt CPU und Speicher live." && bad.isEmpty()
                       ? "OK" : "FAILED");
            grab("key-live-small");
            // The list, open: every choice inside the window, none cut short.
            if (box)
                clickItem(box);
            QTest::qWait(400);
            QStringList listBad;
            const QRectF win(0, 0, window->width(), window->height());
            for (const QString &kind : {QString("own"), QString("volume"), QString("media"), QString("clock"), QString("system")}) {
                QQuickItem *entry = findItem(overlay(), "keyShows-" + kind);
                if (!entry || !shown(entry)) {
                    listBad << kind + " missing";
                    continue;
                }
                if (!win.contains(entry->mapRectToScene(QRectF(0, 0, entry->width(), entry->height()))))
                    listBad << kind + " outside";
                QQuickItem *row = entry->property("contentItem").value<QQuickItem *>();
                for (QQuickItem *t : row ? row->childItems() : QList<QQuickItem *>())
                    if (t->property("truncated").toBool())
                        listBad << kind + " truncated";
            }
            report("key-live-small: list problems=[%s] %s\n", qPrintable(listBad.join(", ")),
                   listBad.isEmpty() ? "OK" : "FAILED");
            key(Qt::Key_Escape);
            QTest::qWait(300);
            // The strip cell's editor, live, at the same size.
            deck.setSelected(16);
            QTest::qWait(400);
            if (auto *row = item("labelPictureRow"))
                clickItem(row);
            QTest::qWait(400);
            choose(labelEditor, "volume");
            QTest::qWait(800);
            const QString stripBad = problems(labelEditor, {"keyShowsCaption", "keyShows", "keyLiveNote", "titleField",
                                                            "swatch-foreground", "appIconsButton"});
            report("key-live-small: strip live=%s problems=[%s] %s\n", qPrintable(deck.item(16).value("live").toString()),
                   qPrintable(stripBad), deck.item(16).value("live") == "volume" && stripBad.isEmpty() ? "OK" : "FAILED");
            grab("key-live-small-strip");
        }
    } else if (scenario.startsWith("knob-preset")) {
        // "Knob does" on the knob: Daily's knob (pamixer) is Custom; Screen
        // brightness fills all three moves, and Save writes them. knob-preset-small:
        // German at the smallest window, on a service without "pad-actions",
        // so Pad brightness is not offered.
        const bool small = scenario == "knob-preset-small";
        if (small)
            window->resize(900, 640);
        auto shown = [&](QQuickItem *it) {
            for (QQuickItem *p = it; p; p = p->parentItem())
                if (!p->isVisible() || p->opacity() < 0.99)
                    return false;
            return it != nullptr;
        };
        auto overlay = [&] {
            return window->contentItem()->parentItem() ? window->contentItem()->parentItem() : window->contentItem();
        };
        auto rectOf = [](QQuickItem *it) { return it->mapRectToScene(QRectF(0, 0, it->width(), it->height())); };
        deck.setSelected(102);
        QTest::qWait(600);
        QQuickItem *editor = findItem(window->contentItem(), "controlInspector");
        QQuickItem *picker = editor ? findItem(editor, "knobDoes") : nullptr;
        const QString shownText = picker ? picker->property("displayText").toString() : QString();
        const QString custom = small ? "Eigene" : "Custom";
        report("%s: knob does shown=%d says='%s' preset=%s %s\n", qPrintable(scenario), shown(picker),
               qPrintable(shownText), qPrintable(deck.knobPreset()),
               shown(picker) && shownText == custom && deck.knobPreset() == "custom" ? "OK" : "FAILED");
        // Nothing in the knob's editor cut short, outside it or overlapping.
        QStringList bad;
        if (editor) {
            const QRectF box = rectOf(editor);
            QList<QPair<QString, QRectF>> rects;
            for (const QString &name : {QString("knobDoes"), QString("controlRow-103"), QString("controlRow-104"),
                                        QString("controlRow-102"), QString("labelPictureRow"), QString("clearItem")}) {
                QQuickItem *it = findItem(editor, name);
                if (!shown(it)) {
                    bad << name + " missing";
                    continue;
                }
                const QRectF r = rectOf(it);
                if (!box.contains(r))
                    bad << name + " outside";
                QQuickItem *text = it->property("contentItem").value<QQuickItem *>();
                for (QQuickItem *t : {it, text})
                    if (t && t->property("truncated").toBool())
                        bad << name + " truncated";
                for (const auto &[other, o] : rects)
                    if (r.intersects(o))
                        bad << name + " overlaps " + other;
                rects.append({name, r});
            }
        } else {
            bad << "no editor";
        }
        report("%s: layout problems=[%s] %s\n", qPrintable(scenario), qPrintable(bad.join(", ")),
               bad.isEmpty() ? "OK" : "FAILED");
        // The list: Pad brightness only where the service has pad actions;
        // every entry inside the window, none cut short.
        if (picker)
            clickItem(picker);
        QTest::qWait(400);
        QStringList offered, listBad;
        const QRectF win(0, 0, window->width(), window->height());
        for (const QString &kind : {QString("volume"), QString("screen"), QString("pad"), QString("custom")}) {
            QQuickItem *entry = findItem(overlay(), "knobDoes-" + kind);
            if (!shown(entry))
                continue;
            offered << kind;
            if (!win.contains(rectOf(entry)))
                listBad << kind + " outside";
            QQuickItem *row = entry->property("contentItem").value<QQuickItem *>();
            for (QQuickItem *t : row ? row->childItems() : QList<QQuickItem *>())
                if (t->property("truncated").toBool())
                    listBad << kind + " truncated";
        }
        const QStringList expected = small ? QStringList{"volume", "screen", "custom"}
                                           : QStringList{"volume", "screen", "pad", "custom"};
        report("%s: offered=[%s] problems=[%s] %s\n", qPrintable(scenario), qPrintable(offered.join(", ")),
               qPrintable(listBad.join(", ")), offered == expected && listBad.isEmpty() ? "OK" : "FAILED");
        grab(scenario + "-menu");
        if (QQuickItem *screen = findItem(overlay(), "knobDoes-screen"))
            clickItem(screen);
        QTest::qWait(600);
        const QString after = picker ? picker->property("displayText").toString() : QString();
        auto commandOf = [&](int index) { return deck.item(index).value("command").toString(); };
        report("%s: chose screen: says='%s' preset=%s right='%s' left='%s' press='%s' %s\n", qPrintable(scenario),
               qPrintable(after), qPrintable(deck.knobPreset()), qPrintable(commandOf(103)), qPrintable(commandOf(104)),
               qPrintable(commandOf(102)),
               after == (small ? "Bildschirmhelligkeit" : "Screen brightness") && deck.knobPreset() == "screen"
                       && commandOf(103) == "omarchy-brightness-display +5%"
                       && commandOf(104) == "omarchy-brightness-display 5%-" && commandOf(102).isEmpty()
                   ? "OK" : "FAILED");
        grab(scenario);
        // Saved: the knob's three entries, exactly.
        deck.save();
        QTest::qWait(800);
        QMap<QString, QJsonObject> saved;
        for (const QJsonValue &c : QJsonDocument::fromJson(written()).object().value("controls").toArray())
            saved.insert(c.toObject().value("name").toString(), c.toObject());
        const QJsonObject right = saved.value("knob_ccw"), left = saved.value("knob_cw");
        report("%s: saved knob_ccw=%s knob_cw=%s knob_press=%d %s\n", qPrintable(scenario),
               QJsonDocument(right).toJson(QJsonDocument::Compact).constData(),
               QJsonDocument(left).toJson(QJsonDocument::Compact).constData(), int(saved.contains("knob_press")),
               right == QJsonObject{{"name", "knob_ccw"}, {"command", "omarchy-brightness-display +5%"}}
                       && left == QJsonObject{{"name", "knob_cw"}, {"command", "omarchy-brightness-display 5%-"}}
                       && !saved.contains("knob_press") && !deck.dirty()
                   ? "OK" : "FAILED");
        // One Ctrl+Z (the keyboard on the pad) brings all three moves back.
        key(Qt::Key_Escape);
        key(Qt::Key_Z, Qt::ControlModifier);
        QTest::qWait(300);
        report("%s: undo preset=%s right='%s' left='%s' press='%s' %s\n", qPrintable(scenario),
               qPrintable(deck.knobPreset()), qPrintable(commandOf(103)), qPrintable(commandOf(104)),
               qPrintable(commandOf(102)),
               deck.knobPreset() == "custom" && commandOf(103) == "pamixer -i 5" && commandOf(104) == "pamixer -d 5"
                       && commandOf(102) == "pamixer -t"
                   ? "OK" : "FAILED");
    } else if (scenario == "keys-nav") {
        // Up from the top row goes to the pair above that column; Down comes back.
        deck.setSelected(0);
        QTest::qWait(200);
        key(Qt::Key_Up);
        const int up = deck.selected();
        key(Qt::Key_Down);
        const int down = deck.selected();
        report("keys-nav: 0 -> Up -> %d -> Down -> %d %s\n", up, down, up == 100 && down == 0 ? "OK" : "FAILED");
        deck.setSelected(2);
        QTest::qWait(100);
        key(Qt::Key_Up);
        const int knobUp = deck.selected();
        key(Qt::Key_Left);
        const int left = deck.selected();
        key(Qt::Key_Down);
        const int back = deck.selected();
        report("keys-nav: 2 -> Up -> %d -> Left -> %d -> Down -> %d %s\n", knobUp, left, back,
               knobUp == 102 && left == 101 && back == 1 ? "OK" : "FAILED");
    } else if (scenario == "keys-delete") {
        // Key 4 has an action; Delete empties it.
        deck.setAction(4, "command", "omarchy-launch-terminal");
        deck.setFace(4, "terminal", "Term", "green");
        deck.setSelected(4);
        QTest::qWait(300);
        const QString before = deck.item(4).value("command").toString();
        key(Qt::Key_Delete);
        QTest::qWait(200);
        const QVariantMap after = deck.item(4);
        report("keys-delete: before='%s' after command='%s' label='%s' %s\n", qPrintable(before),
               qPrintable(after.value("command").toString()), qPrintable(after.value("label").toString()),
               before == "omarchy-launch-terminal" && after.value("command").toString().isEmpty()
                       && after.value("label").toString().isEmpty() ? "OK" : "FAILED");
        // Typing in a field: Delete edits the text, never the key.
        deck.setAction(4, "command", "echo kept");
        if (auto *panel = findItem(window->contentItem(), "actionLibrary"))
            QMetaObject::invokeMethod(panel, "focusSearch");
        QTest::qWait(100);
        QTest::keyClick(window, 'x');
        key(Qt::Key_Home);
        key(Qt::Key_Delete);
        auto *field = findItem(window->contentItem(), "librarySearch");
        const QString command = deck.item(4).value("command").toString();
        report("keys-delete: in search: command='%s' field='%s' %s\n", qPrintable(command),
               qPrintable(field ? field->property("text").toString() : "?"),
               command == "echo kept" && field && field->property("text").toString().isEmpty() ? "OK" : "FAILED");
    } else if (scenario == "keys-esc") {
        deck.setSelected(4);
        QTest::qWait(200);
        // An open overlay takes the first Esc; the selection stays.
        key(Qt::Key_Question, Qt::ShiftModifier);
        QTest::qWait(300);
        key(Qt::Key_Escape);
        QTest::qWait(400);
        const bool closed = !window->property("dialogOpen").toBool();
        report("keys-esc: overlay closed=%d selected=%d %s\n", closed, deck.selected(),
               closed && deck.selected() == 4 ? "OK" : "FAILED");
        // `/` goes to the library search; Esc there hands the keyboard back to the pad.
        key(Qt::Key_Slash);
        QTest::qWait(100);
        auto *field = findItem(window->contentItem(), "librarySearch");
        const bool inSearch = field && field->hasActiveFocus();
        key(Qt::Key_Escape);
        QTest::qWait(100);
        const bool padKeys = window->property("padKeys").toBool();
        report("keys-esc: / focused search=%d, Esc -> padKeys=%d selected=%d %s\n", inSearch, padKeys,
               deck.selected(), inSearch && padKeys && deck.selected() == 4 ? "OK" : "FAILED");
        // On the pad, Esc clears the selection.
        key(Qt::Key_Escape);
        report("keys-esc: Esc on the pad selected=%d %s\n", deck.selected(), deck.selected() == -1 ? "OK" : "FAILED");
        grab("keys-esc");
    } else if (scenario == "keys-slash") {
        // "/" typed into a text field is text: the search keeps it, and the
        // command field keeps it without the search taking the keyboard.
        auto *search = findItem(window->contentItem(), "librarySearch");
        if (auto *panel = findItem(window->contentItem(), "actionLibrary"))
            QMetaObject::invokeMethod(panel, "focusSearch");
        QTest::qWait(100);
        for (char ch : QByteArray("a/b"))
            QTest::keyClick(window, ch);
        QTest::qWait(200);
        const QString searchText = search ? search->property("text").toString() : "?";
        report("keys-slash: search='%s' focused=%d %s\n", qPrintable(searchText), search && search->hasActiveFocus(),
               searchText == "a/b" && search && search->hasActiveFocus() ? "OK" : "FAILED");
        key(Qt::Key_Escape);
        deck.setSelected(0);
        QTest::qWait(300);
        if (auto *chip = findItem(window->contentItem(), "actionChip-0"))
            QMetaObject::invokeMethod(chip, "focusCommand");
        QTest::qWait(100);
        for (char ch : QByteArray("ls /tmp"))
            QTest::keyClick(window, ch);
        QTest::qWait(200);
        auto *field = findItem(window->contentItem(), "commandField-0");
        const QString fieldText = field ? field->property("text").toString() : "?";
        const bool fieldFocus = field && field->hasActiveFocus();
        report("keys-slash: command field='%s' focused=%d search='%s' %s\n", qPrintable(fieldText), fieldFocus,
               qPrintable(search ? search->property("text").toString() : "?"),
               fieldText == "ls /tmp" && fieldFocus ? "OK" : "FAILED");
    } else if (scenario == "shortcuts") {
        key(Qt::Key_Question, Qt::ShiftModifier);
        QTest::qWait(300);
        // The overlay lives on the window's popup layer, beside the content.
        QQuickItem *top = window->contentItem()->parentItem() ? window->contentItem()->parentItem()
                                                               : window->contentItem();
        QStringList missing;
        for (const QString &k : {QString("/"), QString("Delete"), QString("Esc"), QString("P"), QString("Ctrl+P"),
                                 QString("Ctrl+N"), QString("F2"), QString("Ctrl+Shift+Delete"), QString("Ctrl+R"),
                                 QString("F1")})
            if (!showsText(top, k))
                missing << k;
        report("shortcuts: missing=[%s] %s\n", qPrintable(missing.join(", ")), missing.isEmpty() ? "OK" : "FAILED");
        grab("shortcuts");
    } else if (scenario.startsWith("folder-")) {
        // Folders. folder-make: "Open folder" from the library makes one on
        // key 8, the inspector's Open folder enters it (breadcrumb, greyed
        // back key) and Back leaves. folder-edit: Ctrl+click enters Tools,
        // an edit there saves to Tools only, the back key leaves, and Delete
        // on the folder key, or a library action dropped on it, asks first:
        // Delete folder or Cancel, never a folder left behind unreachable.
        // folder-small: German at the smallest window, nothing cut short.
        const bool small = scenario == "folder-small";
        if (small)
            window->resize(900, 640);
        QTest::qWait(400);
        auto shown = [&](QQuickItem *it) {
            for (QQuickItem *p = it; p; p = p->parentItem())
                if (!p->isVisible() || p->opacity() < 0.99)
                    return false;
            return it != nullptr;
        };
        auto rectOf = [](QQuickItem *it) { return it->mapRectToScene(QRectF(0, 0, it->width(), it->height())); };
        auto overlay = [&] {
            return window->contentItem()->parentItem() ? window->contentItem()->parentItem() : window->contentItem();
        };
        auto padKey = [&](int i) { return item(QString("padKey%1").arg(i)); };
        // The mouse off the pad, as a hand would pass: a tooltip left over
        // from the last key goes (a jump straight onto another keeps it).
        // Frames are drawn, so its closing animation ends offscreen too.
        auto restMouse = [&] {
            QTest::mouseMove(window, QPoint(4, window->height() / 2));
            for (int frame = 0; frame < 4; ++frame) {
                window->grabWindow();
                QTest::qWait(100);
            }
        };
        auto clickKey = [&](int i, Qt::KeyboardModifiers m = Qt::NoModifier) {
            QQuickItem *k = padKey(i);
            if (!k)
                return;
            const QPoint at = k->mapToScene(QPointF(k->width() / 2, k->height() / 2)).toPoint();
            restMouse();
            QTest::mouseMove(window, at);
            QTest::qWait(100);
            QTest::mouseClick(window, Qt::LeftButton, m, at);
            QTest::qWait(400);
        };
        // The breadcrumb: shown, above the pad and inside the canvas, its
        // words whole; and position 0 drawn as the back key.
        auto checkInside = [&](const QString &where, const QStringList &crumbs) {
            QStringList bad;
            QQuickItem *crumb = item("breadcrumb"), *body = item("padBody"), *canvas = item("canvas");
            if (!shown(crumb) || !body || !canvas) {
                bad << "breadcrumb missing";
            } else {
                const QRectF r = rectOf(crumb);
                if (!rectOf(canvas).contains(r))
                    bad << "outside canvas";
                if (r.intersects(rectOf(body)))
                    bad << "over the pad";
                for (int i = 0; i < crumbs.size(); ++i) {
                    QQuickItem *t = item(QString("crumb-%1").arg(i));
                    if (!shown(t) || t->property("text").toString() != crumbs[i])
                        bad << QString("crumb %1 says '%2'").arg(i).arg(t ? t->property("text").toString() : "");
                    else if (t->property("truncated").toBool())
                        bad << QString("crumb %1 truncated").arg(i);
                }
                QQuickItem *back = item("folderBack");
                QQuickItem *text = back ? back->property("contentItem").value<QQuickItem *>() : nullptr;
                if (!shown(back) || (text && text->property("truncated").toBool()))
                    bad << "Back button";
            }
            QQuickItem *k0 = padKey(0);
            QQuickItem *backKey = k0 ? findItem(k0, "backKey") : nullptr;
            QQuickItem *screen0 = item("screen0");
            if (!backKey || !backKey->isVisible() || !screen0 || !screen0->property("source").toString().isEmpty())
                bad << "key 1 is not the back key";
            report("%s: %s path=[%s] problems=[%s] %s\n", qPrintable(scenario), qPrintable(where),
                   qPrintable(deck.folderPath().join(", ")), qPrintable(bad.join(", ")), bad.isEmpty() ? "OK" : "FAILED");
        };
        const QString mainWord = small ? "Hauptseite" : "Main";

        if (scenario == "folder-make") {
            QVariantMap folderEntry;
            for (int i = 0; i < library.rowCount(); ++i)
                if (library.entry(i).value("kind") == "folder")
                    folderEntry = library.entry(i);
            deck.setSelected(7);
            deck.applyAction(7, folderEntry);
            QTest::qWait(600);
            const QVariantMap made = deck.item(7);
            QQuickItem *open = item("openFolder");
            report("folder-make: entry='%s' action=%s target='%s' open button=%d %s\n",
                   qPrintable(folderEntry.value("title").toString()), qPrintable(made.value("action").toString()),
                   qPrintable(made.value("target").toString()), shown(open),
                   folderEntry.value("title") == "Open folder" && made.value("action") == "folder"
                           && made.value("target") == "Bell" && shown(open) ? "OK" : "FAILED");
            if (open)
                clickItem(open);
            QTest::qWait(800);
            checkInside("inside", {mainWord, "Bell"});
            grab("folder-make");
            if (QQuickItem *back = item("folderBack"))
                clickItem(back);
            QTest::qWait(500);
            report("folder-make: back: path=[%s] selected=%d breadcrumb=%d %s\n",
                   qPrintable(deck.folderPath().join(", ")), deck.selected(), shown(item("breadcrumb")),
                   deck.folderPath().isEmpty() && deck.selected() == 7 && !shown(item("breadcrumb")) ? "OK" : "FAILED");
        } else {
            if (small) {
                // The inspector's Open folder, whole and inside it.
                deck.setSelected(3);
                QTest::qWait(600);
                QQuickItem *open = item("openFolder"), *area = item("inspectorArea");
                QQuickItem *text = open ? open->property("contentItem").value<QQuickItem *>() : nullptr;
                const bool fits = shown(open) && area && rectOf(area).contains(rectOf(open))
                    && !(text && text->property("truncated").toBool());
                report("folder-small: open button says='%s' fits=%d %s\n",
                       qPrintable(open ? open->property("text").toString() : QString()), fits,
                       fits && open->property("text") == "Ordner öffnen" ? "OK" : "FAILED");
                grab("folder-small-inspector");
            }
            clickKey(3, Qt::ControlModifier);
            restMouse();
            checkInside("ctrl+click", {mainWord, "Tools"});
            if (small) {
                grab("folder-small");
            } else {
                // The live pictures only where the pad shows the page being
                // edited: inside Tools, previews while the pad is on main.
                QQuickItem *padView = item("padView");
                auto mirror = [&](const QString &page, bool wantPreviews, const char *where) {
                    writeState(liveDir, true, false, {}, {}, {}, page);
                    QTest::qWait(1500);
                    QQuickItem *k1 = padKey(1);
                    const bool previews = padView && padView->property("previewsOnly").toBool();
                    const bool keyPreview = k1 && k1->property("preview").toBool();
                    report("folder-edit: pad on '%s', %s: previews=%d key2 preview=%d %s\n", qPrintable(page), where,
                           previews, keyPreview,
                           padView && previews == wantPreviews && keyPreview == wantPreviews ? "OK" : "FAILED");
                };
                mirror("main", true, "editing Tools");
                mirror("Tools", false, "editing Tools");
                grab("folder-live-page");
                // The back key is never selected; key 2 is Saw, from Tools.
                const int before = deck.selected();
                clickKey(1);
                const QString saw = deck.item(1).value("label").toString();
                deck.applyAction(2, library.entryFor("command", "omarchy-launch-terminal"));
                QTest::qWait(800);
                report("folder-edit: selected before=%d after=%d label='%s' key3='%s' %s\n", before, deck.selected(),
                       qPrintable(saw), qPrintable(deck.item(2).value("label").toString()),
                       before == -1 && deck.selected() == 1 && saw == "Saw" && deck.item(2).value("label") == "Terminal"
                           ? "OK" : "FAILED");
                grab("folder-edit");
                deck.save();
                QTest::qWait(800);
                const QJsonArray savedPages = QJsonDocument::fromJson(written()).object().value("pages").toArray();
                const QJsonArray origPages = set.value("pages").toArray();
                bool terminal = false;
                for (const QJsonValue &k : savedPages.at(1).toObject().value("keys").toArray())
                    terminal |= k.toObject().value("position").toInt() == 2
                        && k.toObject().value("command").toString() == "omarchy-launch-terminal";
                report("folder-edit: saved pages=%d main same=%d tools has terminal=%d %s\n", int(savedPages.size()),
                       savedPages.at(0) == origPages.at(0), terminal,
                       savedPages.size() == 2 && savedPages.at(0) == origPages.at(0) && terminal ? "OK" : "FAILED");
                // The back key goes back up, to the folder key.
                clickKey(0);
                report("folder-edit: back key: path=[%s] selected=%d %s\n", qPrintable(deck.folderPath().join(", ")),
                       deck.selected(), deck.folderPath().isEmpty() && deck.selected() == 3 ? "OK" : "FAILED");
                mirror("Tools", true, "editing main");
                mirror("main", false, "editing main");
                // Delete on the folder key asks: Delete folder or Cancel,
                // no Keep folder (that would leave Tools unreachable).
                auto pagesNow = [&] { return int(QJsonDocument::fromJson(written()).object().value("pages").toArray().size()); };
                key(Qt::Key_Delete);
                QTest::qWait(500);
                QQuickItem *cancel = findText(overlay(), "Cancel");
                report("folder-edit: delete asks: keep=%d delete=%d cancel=%d %s\n",
                       findText(overlay(), "Keep folder") != nullptr, findText(overlay(), "Delete folder") != nullptr,
                       cancel != nullptr,
                       !findText(overlay(), "Keep folder") && findText(overlay(), "Delete folder") && cancel
                           ? "OK" : "FAILED");
                grab("folder-delete");
                if (cancel)
                    clickItem(cancel);
                QTest::qWait(500);
                report("folder-edit: cancel keeps: key4=%s folder='%s' dirty=%d %s\n",
                       qPrintable(deck.item(3).value("action").toString()), qPrintable(deck.folderOf(3)), deck.dirty(),
                       deck.folderOf(3) == "Tools" && !deck.dirty() ? "OK" : "FAILED");
                // A library action dropped on the folder key asks the same.
                const QVariantMap terminalEntry = library.entryFor("command", "omarchy-launch-terminal");
                deck.applyAction(3, terminalEntry);
                QTest::qWait(500);
                QQuickItem *del = findText(overlay(), "Delete folder");
                report("folder-edit: action on folder key asks: delete=%d unchanged=%d %s\n", del != nullptr,
                       deck.folderOf(3) == "Tools", del && deck.folderOf(3) == "Tools" ? "OK" : "FAILED");
                if (del)
                    clickItem(del);
                QTest::qWait(500);
                deck.save();
                QTest::qWait(800);
                const int afterDelete = pagesNow();
                const QString command = deck.item(3).value("command").toString();
                // One undo brings the key and its folder back together.
                deck.undo();
                QTest::qWait(300);
                report("folder-edit: delete folder: command='%s' pages=%d undo folder='%s' %s\n", qPrintable(command),
                       afterDelete, qPrintable(deck.folderOf(3)),
                       command == "omarchy-launch-terminal" && afterDelete == 1 && deck.folderOf(3) == "Tools"
                           ? "OK" : "FAILED");
            }
        }
    } else if (scenario.startsWith("about-pad")) {
        // About this pad, opened from Pad settings.
        const bool small = scenario == "about-pad-small", old = scenario == "about-pad-old",
                   stopped = scenario == "about-pad-stopped";
        if (small) {
            window->resize(900, 640);
            QTest::qWait(300);
        }
        deck.setSelected(deck.padIndex());
        QTest::qWait(600);
        auto infoCalls = [&] { return int(cliLog().split('\n').filter(QRegularExpression("^info ")).size()); };
        const int callsBefore = infoCalls();
        if (QQuickItem *button = item("padAbout"))
            clickItem(button);
        QTest::qWait(800);
        QObject *dialogObject = engine.rootObjects().first()->findChild<QObject *>("aboutPadDialog");
        QQuickItem *card = dialogObject ? dialogObject->property("background").value<QQuickItem *>() : nullptr;
        const bool open = card && card->isVisible() && card->opacity() > 0.99;
        report("%s: dialog open=%d info calls=%d %s\n", qPrintable(scenario), open, infoCalls() - callsBefore,
               open && infoCalls() - callsBefore == (old ? 0 : 1) ? "OK" : "FAILED");
        auto text = [&](const QString &name) {
            QQuickItem *it = item(name);
            return it && it->isVisible() ? it->property("text").toString() : QString("<hidden>");
        };
        // Every row inside the card, its words whole.
        auto fit = [&] {
            QStringList bad;
            if (!card)
                return QString("no dialog");
            const QRectF box = card->mapRectToScene(QRectF(0, 0, card->width(), card->height()));
            if (!QRectF(0, 0, window->width(), window->height()).contains(box))
                bad << "dialog outside the window";
            int rows = 0;
            std::function<void(QQuickItem *)> walk = [&](QQuickItem *it) {
                const QString name = it->objectName();
                if (it->isVisible() && (name.startsWith("aboutLabel-") || name.startsWith("aboutValue-")
                                        || name.startsWith("aboutDetail-") || name.startsWith("aboutSection-")
                                        || name.startsWith("aboutNote-") || name == "aboutOldNote"
                                        || name == "aboutCopySerial")) {
                    ++rows;
                    const QRectF r = it->mapRectToScene(QRectF(0, 0, it->width(), it->height()));
                    if (!box.contains(r))
                        bad << name + " outside";
                    if (r.width() < 1 || r.height() < 1)
                        bad << name + " empty";
                    if (it->property("truncated").toBool())
                        bad << name + " truncated";
                    if (it->property("contentWidth").isValid() && it->property("contentWidth").toReal() > it->width() + 1)
                        bad << name + " too wide";
                }
                for (QQuickItem *c : it->childItems())
                    walk(c);
            };
            walk(card->parentItem());
            if (rows == 0)
                bad << "no rows";
            return bad.join(", ");
        };
        if (old) {
            QQuickItem *copy = item("aboutCopy");
            const QString note = text("aboutOldNote");
            const QString bad = fit();
            report("about-pad-old: note='%s' copy enabled=%d rows=%d problems=[%s] %s\n", qPrintable(note),
                   copy && copy->isEnabled(), item("aboutValue-serial") != nullptr, qPrintable(bad),
                   note.startsWith("This pad service cannot tell") && copy && !copy->isEnabled()
                           && !item("aboutValue-serial") && bad.isEmpty() ? "OK" : "FAILED");
            grab("about-pad-old");
        } else if (stopped) {
            // The service is stopped; its last state.json (and so info) still
            // says connected and started, which About must not believe.
            const QString bad = fit();
            const QString connected = text("aboutValue-connected"), started = text("aboutValue-started");
            const QString startedFor = text("aboutDetail-started");
            report("about-pad-stopped: connected='%s' started='%s' detail='%s' problems=[%s] %s\n",
                   qPrintable(connected), qPrintable(started), qPrintable(startedFor), qPrintable(bad),
                   connected == "No" && started == "Not running" && startedFor == "<hidden>" && bad.isEmpty()
                       ? "OK" : "FAILED");
            grab(scenario);
        } else {
            const QString bad = fit();
            const QString serial = text("aboutValue-serial");
            // No-break spaces keep numbers with their units; compared as spaces.
            const QString since = text("aboutDetail-connectedSince").replace(QChar(0x00A0), ' ');
            const QString layout = text("aboutValue-layout").replace(QChar(0x00A0), ' ');
            const QString page = text("aboutValue-page");
            const QString wantSince = small ? "Seit 2 Std. 14 Min. verbunden" : "Connected for 2 h 14 min";
            const QString wantLayout = small ? "15 Tasten, 3 kleine Bildschirme, 2 runde Tasten, Drehknopf"
                                             : "15 keys, 3 small screens, 2 buttons, knob";
            report("%s: serial='%s' since='%s' layout='%s' page='%s' problems=[%s] %s\n", qPrintable(scenario),
                   qPrintable(serial), qPrintable(since), qPrintable(layout), qPrintable(page), qPrintable(bad),
                   serial == "TESTSERIAL01" && since == wantSince && layout == wantLayout
                           && page == (small ? "Hauptseite" : "Main") && bad.isEmpty()
                       ? "OK" : "FAILED");
            grab(scenario);
        }
        if (scenario == "about-pad") {
            // Copy: every row as "Label: value", and the button says so.
            QGuiApplication::clipboard()->clear();
            if (QQuickItem *copy = item("aboutCopy"))
                clickItem(copy);
            QTest::qWait(300);
            const QStringList lines = QGuiApplication::clipboard()->text().split('\n');
            report("about-pad: copied %d lines, button '%s' %s\n", int(lines.size()), qPrintable(text("aboutCopy")),
                   lines.size() == 18 && lines.contains("Serial number: TESTSERIAL01")
                           && lines.contains("Berth version: " BERTH_VERSION) && text("aboutCopy") == "Copied"
                       ? "OK" : "FAILED");
            // The serial number alone.
            if (QQuickItem *copySerial = item("aboutCopySerial"))
                clickItem(copySerial);
            QTest::qWait(300);
            report("about-pad: serial copied='%s' %s\n", qPrintable(QGuiApplication::clipboard()->text()),
                   QGuiApplication::clipboard()->text() == "TESTSERIAL01" ? "OK" : "FAILED");
            // Asked again every 10 s while open, never while closed.
            QTest::qWait(10200);
            const int whileOpen = infoCalls() - callsBefore;
            key(Qt::Key_Escape);
            QTest::qWait(10500);
            const int afterClose = infoCalls() - callsBefore;
            report("about-pad: info calls while open=%d after close=%d open=%d %s\n", whileOpen, afterClose,
                   card && card->isVisible(), whileOpen == 2 && afterClose == 2 && !(card && card->isVisible())
                       ? "OK" : "FAILED");
            // From the "?" too.
            if (QQuickItem *help = item("shortcutsButton"))
                clickItem(help);
            QTest::qWait(500);
            if (QQuickItem *entry = item("shortcutsAbout"))
                clickItem(entry);
            QTest::qWait(800);
            QQuickItem *shortcuts = nullptr;
            if (QObject *o = engine.rootObjects().first()->findChild<QObject *>("shortcutsOverlay"))
                shortcuts = o->property("background").value<QQuickItem *>();
            report("about-pad: from ? open=%d shortcuts closed=%d %s\n", card && card->isVisible(),
                   !(shortcuts && shortcuts->isVisible()),
                   card && card->isVisible() && !(shortcuts && shortcuts->isVisible()) ? "OK" : "FAILED");
        }
    } else if (scenario.startsWith("about-berth") || scenario == "de-about-berth-small") {
        // About Berth: from Shift+F1, from the toolbar's entry and from the
        // "?"; the same card while the pad program is missing or too old.
        const bool de = scenario.startsWith("de-"), small = scenario.endsWith("small");
        const bool missing = scenario == "about-berth-missing", old = scenario == "about-berth-tooold";
        if (small) {
            window->resize(900, 640);
            QTest::qWait(300);
        }
        QTest::qWait(800);
        QObject *root = engine.rootObjects().first();
        auto cardOf = [&]() -> QQuickItem * {
            QObject *o = root->findChild<QObject *>("aboutBerthDialog");
            return o ? o->property("background").value<QQuickItem *>() : nullptr;
        };
        auto isOpen = [&] {
            QQuickItem *card = cardOf();
            return card && card->isVisible() && card->opacity() > 0.99;
        };
        auto text = [&](const QString &name) {
            QQuickItem *it = item(name);
            return it && it->isVisible() ? it->property("text").toString() : QString("<hidden>");
        };
        // Links never start a browser here: the dialog only says which it opened.
        QObject *aboutBerthObject = root->findChild<QObject *>("aboutBerthDialog");
        aboutBerthObject->setProperty("dryRun", true);
        key(Qt::Key_F1, Qt::ShiftModifier);
        QTest::qWait(700);
        const bool openByKey = isOpen();
        QQuickItem *card = cardOf();
        const QString padProgram = text("aboutBerthPadProgram");
        const QString wantPad = missing ? (de ? "streamdock: nicht installiert" : "streamdock: not installed")
                                        : old ? (de ? "streamdock 0.1.0: zu alt" : "streamdock 0.1.0: too old")
                                              : "streamdock 0.6.0";
        // The version is the constant `berth --version` prints.
        const QString wantVersion = QString("Version ") + BERTH_VERSION;
        const QString wantTagline = de ? "Bearbeite, was dein Stream Dock N1 zeigt." : "Edit what your Stream Dock N1 shows.";
        const QString wantAuthor = de ? "Von Tim Steuer" : "Made by Tim Steuer";
        const QString wantLicense = de ? "MIT-Lizenz" : "MIT License";
        const QString wantPadCredit = de ? "Pad-Programm: streamdock, basierend auf stevemurr/streamdock von Steve Murr"
                                         : "Pad program: streamdock, based on stevemurr/streamdock by Steve Murr";
        QStringList bad;
        if (text("aboutBerthName") != "Berth")
            bad << "name";
        if (text("aboutBerthVersion") != wantVersion)
            bad << "version";
        if (text("aboutBerthTagline") != wantTagline)
            bad << "tagline";
        if (text("aboutBerthAuthor") != wantAuthor)
            bad << "author";
        if (!text("aboutBerthGithub").contains("github.com/twodxme/berth")
            || !text("aboutBerthWebsite").contains("twodxme.com/berth"))
            bad << "links";
        if (text("aboutBerthLicense") != wantLicense)
            bad << "license";
        if (text("aboutBerthCreditPad") != wantPadCredit)
            bad << "pad credit";
        if (text("aboutBerthCreditQt") != (de ? "Gebaut mit Qt 6" : "Built with Qt 6"))
            bad << "qt credit";
        if (text("aboutBerthCreditOmarchy") != (de ? "Gemacht für Omarchy" : "Made for Omarchy"))
            bad << "omarchy credit";
        if (padProgram != wantPad)
            bad << QString("pad program '%1'").arg(padProgram);
        QQuickItem *icon = item("aboutBerthIcon");
        if (!icon || icon->property("status").toInt() != 1 /* Image.Ready */ || icon->width() < 90)
            bad << "icon";
        // Everything inside the card, the card inside the window, nothing scrolling.
        if (card) {
            const QRectF box = card->mapRectToScene(QRectF(0, 0, card->width(), card->height()));
            if (!QRectF(0, 0, window->width(), window->height()).contains(box))
                bad << "card outside the window";
            for (const char *name : {"aboutBerthName", "aboutBerthVersion", "aboutBerthTagline", "aboutBerthAuthor",
                                     "aboutBerthGithub", "aboutBerthWebsite", "aboutBerthLicense", "aboutBerthCreditPad",
                                     "aboutBerthCreditQt", "aboutBerthCreditOmarchy", "aboutBerthPadProgram",
                                     "aboutBerthClose"})
                if (QQuickItem *it = item(name))
                    if (!box.contains(it->mapRectToScene(QRectF(0, 0, it->width(), it->height()))))
                        bad << QString("%1 outside").arg(name);
        }
        QQuickItem *closeButton = item("aboutBerthClose");
        if (!closeButton || !closeButton->hasActiveFocus())
            bad << "Close has no focus";
        else if (!closeButton->property("visualFocus").toBool())
            bad << "Close shows no focus ring";
        // An open dialog counts: the window's own keys are off (Q does not quit).
        const bool counted = root->property("dialogOpen").toBool();
        report("%s: Shift+F1 open=%d dialogOpen=%d problems=[%s] %s\n", qPrintable(scenario), openByKey, counted,
               qPrintable(bad.join(", ")), openByKey && counted && bad.isEmpty() ? "OK" : "FAILED");
        grab(scenario);
        // Keyboard: Close has focus; Shift+Tab reaches the links (website,
        // then GitHub); Enter opens one, Space the other; Tab comes back to Close.
        QStringList kb;
        key(Qt::Key_Backtab);
        QTest::qWait(150);
        if (!item("aboutBerthWebsite") || !item("aboutBerthWebsite")->hasActiveFocus())
            kb << "website not reached";
        key(Qt::Key_Return);
        QTest::qWait(150);
        if (aboutBerthObject->property("lastLink").toString() != "https://twodxme.com/berth")
            kb << "Enter on website";
        key(Qt::Key_Backtab);
        QTest::qWait(150);
        if (!item("aboutBerthGithub") || !item("aboutBerthGithub")->hasActiveFocus())
            kb << "github not reached";
        grab(scenario + "-link-focus");
        key(Qt::Key_Space);
        QTest::qWait(150);
        if (aboutBerthObject->property("lastLink").toString() != "https://github.com/twodxme/berth")
            kb << "Space on github";
        key(Qt::Key_Tab);
        key(Qt::Key_Tab);
        QTest::qWait(150);
        if (!closeButton || !closeButton->hasActiveFocus())
            kb << "Tab back to Close";
        report("%s: keyboard links problems=[%s] %s\n", qPrintable(scenario), qPrintable(kb.join(", ")),
               kb.isEmpty() ? "OK" : "FAILED");
        // Esc closes it.
        key(Qt::Key_Escape);
        QTest::qWait(500);
        const bool closedByEsc = !isOpen();
        // The toolbar's entry opens it; its Close button closes it.
        if (QQuickItem *entry = item("aboutBerthButton"))
            clickItem(entry);
        QTest::qWait(600);
        const bool openByButton = isOpen();
        if (QQuickItem *close = item("aboutBerthClose"))
            clickItem(close);
        QTest::qWait(500);
        const bool closedByButton = !isOpen();
        // The "?" has its entry, which replaces the list with About Berth.
        if (QQuickItem *help = item("shortcutsButton"))
            clickItem(help);
        QTest::qWait(500);
        if (QQuickItem *entry = item("shortcutsAboutBerth"))
            clickItem(entry);
        QTest::qWait(700);
        const bool openByHelp = isOpen();
        QObject *shortcuts = root->findChild<QObject *>("shortcutsOverlay");
        QQuickItem *list = shortcuts ? shortcuts->property("background").value<QQuickItem *>() : nullptr;
        const bool listClosed = !(list && list->isVisible());
        key(Qt::Key_Escape);
        QTest::qWait(500);
        report("%s: Esc closes=%d toolbar entry opens=%d Close closes=%d from ? opens=%d list closed=%d %s\n",
               qPrintable(scenario), closedByEsc, openByButton, closedByButton, openByHelp, listClosed,
               closedByEsc && openByButton && closedByButton && openByHelp && listClosed && !isOpen() ? "OK" : "FAILED");
        // While blocked, the edit keys stay off but this card opened all the same.
        if (missing || old) {
            const bool blocked = root->property("serviceBlocked").toBool();
            report("%s: serviceBlocked=%d %s\n", qPrintable(scenario), blocked, blocked ? "OK" : "FAILED");
        }
    } else if (scenario == "de-shortcuts-small") {
        // German at the smallest window: the shortcuts card fits inside the
        // window, its list scrolls, and About this pad stays in view.
        window->resize(900, 640);
        QTest::qWait(400);
        key(Qt::Key_Question, Qt::ShiftModifier);
        QTest::qWait(500);
        QObject *dialog = engine.rootObjects().first()->findChild<QObject *>("shortcutsOverlay");
        QQuickItem *card = dialog ? dialog->property("background").value<QQuickItem *>() : nullptr;
        QQuickItem *top = window->contentItem()->parentItem() ? window->contentItem()->parentItem()
                                                               : window->contentItem();
        QQuickItem *list = findItem(top, "shortcutsList"), *about = findItem(top, "shortcutsAbout");
        const QRectF win(0, 0, window->width(), window->height());
        auto rect = [](QQuickItem *it) { return it->mapRectToScene(QRectF(0, 0, it->width(), it->height())); };
        QStringList bad;
        if (!card || !list || !about) {
            bad << "card, list or About missing";
        } else {
            if (!win.contains(rect(card)))
                bad << "card outside the window";
            if (!rect(card).contains(rect(about)))
                bad << "About outside the card";
            if (!rect(card).contains(rect(list)))
                bad << "list outside the card";
        }
        report("de-shortcuts-small: card=%s scrolls=%d problems=[%s] %s\n",
               card ? qPrintable(QString("%1x%2 at %3,%4").arg(card->width()).arg(card->height()).arg(rect(card).x()).arg(rect(card).y())) : "none",
               list && list->property("scrolls").toBool(), qPrintable(bad.join(", ")), bad.isEmpty() ? "OK" : "FAILED");
        grab("de-shortcuts-small");
        // Scrolled to the end, the last row shows.
        if (list) {
            list->setProperty("contentY", list->property("contentHeight").toReal() - list->height());
            QTest::qWait(200);
            // The bottom row (Quit) lies wholly inside the list.
            QQuickItem *content = list->property("contentItem").value<QQuickItem *>();
            QQuickItem *rows = content && !content->childItems().isEmpty() ? content->childItems().first() : nullptr;
            QQuickItem *last = nullptr;
            for (QQuickItem *row : rows ? rows->childItems() : QList<QQuickItem *>())
                if (row->height() > 0 && (!last || row->y() > last->y()))
                    last = row;
            const bool inside = last && rect(list).adjusted(0, -1, 0, 1).contains(rect(last));
            report("de-shortcuts-small: scrolled contentY=%.0f last row inside=%d %s\n",
                   list->property("contentY").toReal(), inside,
                   inside && list->property("contentY").toReal() > 0 ? "OK" : "FAILED");
            grab("de-shortcuts-small-end");
        }
        key(Qt::Key_Escape);
    } else if (scenario == "key-drag-swap" || scenario == "key-copy-paste" || scenario == "key-paste-other-set"
               || scenario == "key-context-menu") {
        // Move, swap, cut, copy and paste. key-drag-swap: key 3 dragged onto
        // key 7 trades places, a plain click still selects. key-copy-paste:
        // Ctrl+C, select, Ctrl+V, and Save writes both; in a text field the
        // keys stay the field's. key-paste-other-set: a key with an app icon
        // copied into Work, whose folder already has another picture of that
        // name. key-context-menu: German at the smallest window, the
        // right-click menu whole and inside the window.
        auto padKey = [&](int i) { return item(QString("padKey%1").arg(i)); };
        auto centre = [&](QQuickItem *it) { return it->mapToScene(QPointF(it->width() / 2, it->height() / 2)).toPoint(); };
        auto clickKey = [&](int i, Qt::MouseButton button = Qt::LeftButton) {
            if (QQuickItem *k = padKey(i)) {
                QTest::mouseMove(window, centre(k));
                QTest::qWait(60);
                QTest::mouseClick(window, button, Qt::NoModifier, centre(k));
                QTest::qWait(300);
            }
        };
        auto label = [&](int i) { return deck.item(i).value("label").toString(); };
        if (scenario == "key-drag-swap") {
            QQuickItem *from = padKey(2), *to = padKey(6);
            if (!from || !to) {
                report("key-drag-swap: no keys FAILED\n");
            } else {
                const QPoint a = centre(from), b = centre(to);
                QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, a);
                for (int step = 1; step <= 20; ++step) {
                    QTest::mouseMove(window, a + (b - a) * step / 20.0);
                    QTest::qWait(16);
                }
                QTest::qWait(300);
                report("key-drag-swap: hovering dragOver=%d %s\n", to->property("dragOver").toBool(),
                       to->property("dragOver").toBool() ? "OK" : "FAILED");
                grab("key-drag-swap-hover");
                QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, b);
                QTest::qWait(400);
                report("key-drag-swap: key3='%s' key7='%s' selected=%d unsaved=%d %s\n", qPrintable(label(2)),
                       qPrintable(label(6)), deck.selected(), deck.unsavedCount(),
                       label(2) == "Night" && label(6) == "Files" && deck.selected() == 6 && deck.unsavedCount() == 2
                           ? "OK" : "FAILED");
                grab("key-drag-swap");
                // A plain click still selects, and moves nothing.
                clickKey(4);
                report("key-drag-swap: click selected=%d key5='%s' %s\n", deck.selected(), qPrintable(label(4)),
                       deck.selected() == 4 && label(4) == "Play" ? "OK" : "FAILED");
                // One Ctrl+Z puts both back.
                key(Qt::Key_Z, Qt::ControlModifier);
                QTest::qWait(200);
                report("key-drag-swap: undo key3='%s' key7='%s' dirty=%d %s\n", qPrintable(label(2)),
                       qPrintable(label(6)), deck.dirty(),
                       label(2) == "Files" && label(6) == "Night" && !deck.dirty() ? "OK" : "FAILED");
            }
        } else if (scenario == "key-copy-paste") {
            clickKey(3);
            key(Qt::Key_C, Qt::ControlModifier);
            clickKey(13);
            key(Qt::Key_V, Qt::ControlModifier);
            QTest::qWait(300);
            report("key-copy-paste: key14='%s' command='%s' selected=%d %s\n", qPrintable(label(13)),
                   qPrintable(deck.item(13).value("command").toString()), deck.selected(),
                   label(13) == "Prev" && deck.item(13).value("command") == "omarchy-launch-prev"
                           && deck.selected() == 13 ? "OK" : "FAILED");
            grab("key-copy-paste");
            // Typing in the search: Ctrl+V pastes text there, never the key.
            clickKey(9);
            if (auto *panel = item("actionLibrary"))
                QMetaObject::invokeMethod(panel, "focusSearch");
            QTest::qWait(100);
            key(Qt::Key_V, Qt::ControlModifier);
            key(Qt::Key_X, Qt::ControlModifier);
            report("key-copy-paste: in search key10='%s' unsaved=%d %s\n", qPrintable(label(9)), deck.unsavedCount(),
                   label(9) == "Cut" && deck.unsavedCount() == 1 ? "OK" : "FAILED");
            key(Qt::Key_Escape);
            key(Qt::Key_S, Qt::ControlModifier);
            QTest::qWait(1200);
            const QJsonObject set = QJsonDocument::fromJson(written()).object();
            QJsonObject k1, k13;
            for (const QJsonValue &v : set.value("pages").toArray().at(0).toObject().value("keys").toArray()) {
                if (v.toObject().value("position").toInt() == 3)
                    k1 = v.toObject();
                if (v.toObject().value("position").toInt() == 13)
                    k13 = v.toObject();
            }
            k1.remove("position");
            k13.remove("position");
            report("key-copy-paste: saved key4=%s key14=%s %s\n",
                   QJsonDocument(k1).toJson(QJsonDocument::Compact).constData(),
                   QJsonDocument(k13).toJson(QJsonDocument::Compact).constData(),
                   !k1.isEmpty() && k1 == k13 && !deck.dirty() ? "OK" : "FAILED");
        } else if (scenario == "key-paste-other-set") {
            const QString daily = setsRoot + "/sets/daily", work = setsRoot + "/sets/work";
            QDir().mkpath(daily + "/icons");
            QDir().mkpath(work + "/icons");
            appIconPng(daily + "/icons/app.png", QColor("#e66000"), "F", 128);
            appIconPng(work + "/icons/app.png", QColor("#1db954"), "S", 128);
            auto bytes = [](const QString &path) {
                QFile f(path);
                return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
            };
            const QByteArray ours = bytes(daily + "/icons/app.png"), theirs = bytes(work + "/icons/app.png");
            deck.setFace(5, "", "App", "", "icons/app.png");
            clickKey(5);
            key(Qt::Key_C, Qt::ControlModifier);
            deck.load("work");
            QTest::qWait(1500);
            clickKey(10);
            key(Qt::Key_V, Qt::ControlModifier);
            QTest::qWait(800);
            const QString icon = deck.item(10).value("iconImage").toString();
            report("key-paste-other-set: set=%s key11='%s' icon=%s copied=%d theirs kept=%d %s\n",
                   qPrintable(deck.folder()), qPrintable(label(10)), qPrintable(icon),
                   bytes(work + "/icons/app-2.png") == ours, bytes(work + "/icons/app.png") == theirs,
                   deck.folder() == "work" && label(10) == "App" && icon == "icons/app-2.png"
                           && bytes(work + "/icons/app-2.png") == ours && bytes(work + "/icons/app.png") == theirs
                       ? "OK" : "FAILED");
            grab("key-paste-other-set");
        } else {
            window->resize(900, 640);
            QTest::qWait(400);
            QQuickItem *top = window->contentItem()->parentItem() ? window->contentItem()->parentItem()
                                                                   : window->contentItem();
            const QRectF win(0, 0, window->width(), window->height());
            auto menuFits = [&](const QString &where) {
                QStringList bad;
                for (const QString &name : {QString("itemMenuCut"), QString("itemMenuCopy"), QString("itemMenuPaste"),
                                            QString("itemMenuClear")}) {
                    QQuickItem *entry = findItem(top, name);
                    if (!entry || !entry->isVisible()) {
                        bad << name + " missing";
                        continue;
                    }
                    const QRectF r = entry->mapRectToScene(QRectF(0, 0, entry->width(), entry->height()));
                    if (!win.contains(r))
                        bad << name + " outside";
                    QQuickItem *content = entry->property("contentItem").value<QQuickItem *>();
                    for (QQuickItem *text : content ? content->childItems() : QList<QQuickItem *>())
                        if (text->isVisible() && text->property("implicitWidth").toReal() > text->width() + 0.5)
                            bad << name + " cut short";
                }
                report("key-context-menu: %s problems=[%s] %s\n", qPrintable(where), qPrintable(bad.join(", ")),
                       bad.isEmpty() ? "OK" : "FAILED");
            };
            auto entryEnabled = [&](const QString &name) {
                QQuickItem *entry = findItem(top, name);
                return entry && entry->property("enabled").toBool();
            };
            // The bottom-right key: the menu stays inside the window.
            clickKey(14, Qt::RightButton);
            QTest::qWait(400);
            report("key-context-menu: selected=%d paste enabled=%d %s\n", deck.selected(),
                   entryEnabled("itemMenuPaste"), deck.selected() == 14 && !entryEnabled("itemMenuPaste") ? "OK" : "FAILED");
            menuFits("key 15");
            grab("key-context-menu");
            if (QQuickItem *copy = findItem(top, "itemMenuCopy"))
                clickItem(copy);
            QTest::qWait(400);
            // On another key Paste is there now, and puts key 15 there.
            clickKey(12, Qt::RightButton);
            QTest::qWait(400);
            menuFits("key 13");
            const bool pasteOn = entryEnabled("itemMenuPaste");
            if (QQuickItem *paste = findItem(top, "itemMenuPaste"))
                clickItem(paste);
            QTest::qWait(400);
            report("key-context-menu: paste enabled=%d key13='%s' %s\n", pasteOn, qPrintable(label(12)),
                   pasteOn && label(12) == "Code" ? "OK" : "FAILED");
            // The knob's menu too.
            if (QQuickItem *knob = item("padKnob")) {
                QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, centre(knob));
                QTest::qWait(400);
                menuFits("knob");
                grab("key-context-menu-knob");
                key(Qt::Key_Escape);
            }
        }
    } else if (scenario.contains("save-conflict")) {
        // The set's file changes (or goes) behind the window's back: Ctrl+S
        // asks instead of writing. save-conflict: Cancel writes nothing,
        // Reload drops the edits, Overwrite writes them. -deleted: Save
        // as a new set makes it again (create) and writes the edits into
        // it. de-save-conflict-small: the German
        // question fits the smallest window.
        const bool deleted = scenario.endsWith("deleted");
        if (scenario.endsWith("small")) {
            window->resize(900, 640);
            QTest::qWait(400);
        }
        QObject *dialog = engine.rootObjects().first()->findChild<QObject *>("saveConflict");
        QQuickItem *top = window->contentItem()->parentItem() ? window->contentItem()->parentItem()
                                                               : window->contentItem();
        auto shown = [&] { return dialog && dialog->property("visible").toBool(); };
        auto writes = [&] { return int(cliLog().count("sets write")); };
        auto edit = [&](const QString &label) {
            deck.setFace(2, "x", label, "");
            if (auto *pv = item("padView"))
                pv->forceActiveFocus();
            QTest::qWait(200);
        };
        int elsewhere = 0;
        auto changeElsewhere = [&] {
            // Deleted as the service deletes a set: the whole folder.
            // Changed: other bytes every time, so it is a change again
            // after a reload.
            if (deleted)
                QDir(setsRoot + "/sets/daily").removeRecursively();
            else
                writeFile(setsRoot + "/sets/daily/set.yaml",
                          QByteArray("settings:\n  name: Changed by an agent ") + QByteArray::number(++elsewhere) + "\n");
        };
        edit("Mine");
        changeElsewhere();
        key(Qt::Key_S, Qt::ControlModifier);
        QTest::qWait(500);
        const QString wantTitle = scenario.startsWith("de") ? (deleted ? "Dieser Satz wurde anderswo gelöscht"
                                                                       : "Dieser Satz wurde anderswo geändert")
                                  : deleted ? "This set was deleted somewhere else" : "This set was changed somewhere else";
        const QString title = dialog ? dialog->property("title").toString() : QString();
        report("%s: asks=%d title='%s' writes=%d %s\n", qPrintable(scenario), shown(), qPrintable(title), writes(),
               shown() && title == wantTitle && writes() == 0 ? "OK" : "FAILED");
        if (scenario.endsWith("small")) {
            QQuickItem *card = dialog ? dialog->property("background").value<QQuickItem *>() : nullptr;
            const QRectF win(0, 0, window->width(), window->height());
            QStringList bad;
            if (!card)
                bad << "no card";
            else if (!win.contains(card->mapRectToScene(QRectF(0, 0, card->width(), card->height()))))
                bad << "card outside the window";
            for (const QString &b : {QString("Abbrechen"), QString("Neu laden"), QString("Überschreiben")}) {
                QQuickItem *button = findText(top, b);
                if (!button)
                    bad << b + " missing";
                else if (card && !card->mapRectToScene(QRectF(0, 0, card->width(), card->height()))
                                      .contains(button->mapRectToScene(QRectF(0, 0, button->width(), button->height()))))
                    bad << b + " outside the card";
            }
            report("%s: fits problems=[%s] %s\n", qPrintable(scenario), qPrintable(bad.join(", ")),
                   bad.isEmpty() ? "OK" : "FAILED");
        }
        grab(scenario);
        // The rest is the choices, once, in English.
        if (!scenario.endsWith("small")) {
        // Cancel (Esc): nothing written, the edit stays.
        key(Qt::Key_Escape);
        QTest::qWait(400);
        report("%s: cancel closes=%d writes=%d dirty=%d %s\n", qPrintable(scenario), !shown(), writes(), deck.dirty(),
               !shown() && writes() == 0 && deck.dirty() ? "OK" : "FAILED");
        if (!deleted) {
            // Reload: the edits go, the set is read again, nothing written.
            key(Qt::Key_S, Qt::ControlModifier);
            QTest::qWait(400);
            QQuickItem *reload = findText(top, "Reload");
            if (reload)
                clickItem(reload);
            QTest::qWait(1000);
            report("%s: reload shown=%d dirty=%d label='%s' writes=%d %s\n", qPrintable(scenario), reload != nullptr,
                   deck.dirty(), qPrintable(deck.item(2).value("label").toString()), writes(),
                   reload && !deck.dirty() && deck.item(2).value("label") != "Mine" && writes() == 0 ? "OK" : "FAILED");
            edit("Again");
            changeElsewhere();
        }
        if (!deleted) {
            // Return never overwrites: the keyboard starts on Cancel, so the
            // dialog closes, nothing is written and the outside edit stays.
            key(Qt::Key_S, Qt::ControlModifier);
            QTest::qWait(400);
            const bool asked = shown();
            key(Qt::Key_Return);
            QTest::qWait(800);
            const QString onDisk = readFile(setsRoot + "/sets/daily/set.yaml");
            const bool untouched = onDisk.contains("Changed by an agent");
            report("%s: return asked=%d closes=%d writes=%d dirty=%d untouched=%d %s\n", qPrintable(scenario), asked,
                   !shown(), writes(), deck.dirty(), untouched,
                   asked && !shown() && writes() == 0 && deck.dirty() && untouched ? "OK" : "FAILED");
        }
        // Overwrite takes a click; Save as a new set (nothing to lose) takes
        // Return on the main answer.
        key(Qt::Key_S, Qt::ControlModifier);
        QTest::qWait(400);
        const QString accept = dialog ? dialog->property("acceptText").toString() : QString();
        if (deleted) {
            key(Qt::Key_Return);
        } else if (QQuickItem *overwrite = findText(top, "Overwrite")) {
            clickItem(overwrite);
        }
        QTest::qWait(1200);
        const bool back = QFile::exists(setsRoot + "/sets/daily/set.yaml");
        const int creates = int(cliLog().count("sets create"));
        report("%s: '%s' creates=%d writes=%d dirty=%d file=%d folder=%s %s\n", qPrintable(scenario),
               qPrintable(accept), creates, writes(), deck.dirty(), back, qPrintable(deck.folder()),
               accept == (deleted ? "Save as a new set" : "Overwrite") && creates == (deleted ? 1 : 0)
                       && writes() == 1 && !deck.dirty() && back && deck.folder() == "daily" ? "OK" : "FAILED");
        // Berth's own save is no change elsewhere: the next one just saves.
        edit("Third");
        key(Qt::Key_S, Qt::ControlModifier);
        QTest::qWait(1200);
        report("%s: own save asks=%d writes=%d %s\n", qPrintable(scenario), shown(), writes(),
               !shown() && writes() == 2 ? "OK" : "FAILED");
        }
    } else if (scenario == "set-shortcuts") {
        // Set management from the keyboard: Ctrl+P, Ctrl+N, F2,
        // Ctrl+Shift+Delete, Ctrl+R (asking only with unsaved edits) and F1
        // each open what they say; Esc closes it again.
        QObject *root = engine.rootObjects().first();
        auto visible = [&](const char *name) {
            QObject *o = root->findChild<QObject *>(name);
            return o && o->property("visible").toBool();
        };
        auto focusPad = [&] {
            if (auto *pv = item("padView"))
                pv->forceActiveFocus();
            QTest::qWait(150);
        };
        QStringList bad;
        auto check = [&](const QString &what, bool ok) {
            if (!ok)
                bad << what;
        };
        focusPad();
        key(Qt::Key_P, Qt::ControlModifier);
        QTest::qWait(400);
        check("Ctrl+P menu", visible("setMenu"));
        grab("set-shortcuts-menu");
        key(Qt::Key_Escape);
        QTest::qWait(400);
        focusPad();
        key(Qt::Key_N, Qt::ControlModifier);
        QTest::qWait(400);
        QObject *prompt = root->findChild<QObject *>("setNamePrompt");
        check("Ctrl+N prompt", visible("setNamePrompt") && prompt->property("purpose") == "new");
        key(Qt::Key_Escape);
        QTest::qWait(400);
        focusPad();
        key(Qt::Key_F2);
        QTest::qWait(400);
        check("F2 prompt", visible("setNamePrompt") && prompt->property("purpose") == "rename");
        grab("set-shortcuts-rename");
        key(Qt::Key_Escape);
        QTest::qWait(400);
        focusPad();
        key(Qt::Key_Delete, Qt::ControlModifier | Qt::ShiftModifier);
        QTest::qWait(400);
        check("Ctrl+Shift+Delete asks", visible("deleteSetConfirm"));
        key(Qt::Key_Escape);
        QTest::qWait(400);
        check("delete cancelled", cliLog().count("sets delete") == 0);
        focusPad();
        // Nothing unsaved: Ctrl+R has nothing to ask about.
        key(Qt::Key_R, Qt::ControlModifier);
        QTest::qWait(400);
        check("Ctrl+R silent when saved", !visible("revertConfirm"));
        deck.setFace(2, "x", "Edit", "");
        focusPad();
        key(Qt::Key_R, Qt::ControlModifier);
        QTest::qWait(400);
        check("Ctrl+R asks", visible("revertConfirm"));
        grab("set-shortcuts-revert");
        key(Qt::Key_Return);
        QTest::qWait(400);
        check("Ctrl+R reverts", !deck.dirty() && !visible("revertConfirm"));
        focusPad();
        key(Qt::Key_F1);
        QTest::qWait(600);
        check("F1 about", visible("aboutPadDialog"));
        key(Qt::Key_Escape);
        QTest::qWait(400);
        // The Clear button looks like a button: filled, not bare text.
        deck.setSelected(1);
        QTest::qWait(400);
        auto *clear = item("clearItem");
        auto *clearBg = clear ? clear->property("background").value<QQuickItem *>() : nullptr;
        check("Clear is a button", clear && !clear->property("flat").toBool() && clearBg
                                       && clearBg->property("color").value<QColor>().alpha() > 0);
        report("set-shortcuts: problems=[%s] %s\n", qPrintable(bad.join(", ")), bad.isEmpty() ? "OK" : "FAILED");
        grab("set-shortcuts-clear");
    } else if (scenario == "screenshot") {
        // The README picture: the demo set, the default accent, and the
        // Play key selected, its face, icon, colour and action agreeing.
        deck.setSelected(4);
        QTest::qWait(1200);
        const QString accent = theme.property("accent").toString();
        const QVariantMap play = deck.item(4);
        report("screenshot: size=%dx%d accent=%s selected=%d icon=%s color=%s command='%s' %s\n", window->width(),
               window->height(), qPrintable(accent), deck.selected(), qPrintable(play.value("icon").toString()),
               qPrintable(play.value("color").toString()), qPrintable(play.value("command").toString()),
               window->width() == 1280 && window->height() == 800 && accent.compare("#FFD60A", Qt::CaseInsensitive) == 0
                       && deck.selected() == 4 && play.value("icon") == "play" && play.value("color") == "magenta"
                       && play.value("command") == "omarchy-shell media playPause" ? "OK" : "FAILED");
        grab("screenshot");
    }

    QTest::qWait(200);
    report("WARNINGS=%d failures=%d\n", g_warnings, g_failed);
    return g_failed ? 2 : g_warnings ? 3 : 0;
}
