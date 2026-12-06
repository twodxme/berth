#include "padinfo.h"

#include <QClipboard>
#include <QDateTime>
#include <QGuiApplication>
#include <QLocale>

#include "driver.h"

namespace {
// A row; an empty `value` reads "Not available".
QVariantMap row(const QString &name, const QString &label, const QString &value, const QString &detail = {})
{
    return {{"name", name},
            {"label", label},
            {"value", value.isEmpty() ? PadInfo::tr("Not available") : value},
            {"detail", value.isEmpty() ? QString() : detail},
            {"missing", value.isEmpty()}};
}

// A field as text; "" when it is missing, null or empty.
QString field(const QJsonObject &object, const QString &key)
{
    const QJsonValue value = object.value(key);
    if (value.isString())
        return value.toString().trimmed();
    if (value.isDouble())
        return QString::number(value.toDouble());
    return {};
}

// A number and its unit stay on one line: "2 h 14 min" never wraps.
const QChar nbsp(0x00A0);
QString unbroken(QString text) { return text.replace(' ', nbsp); }
// A count's number stays with its first word: "3 small" never wraps apart.
QString countText(QString text)
{
    const int space = text.indexOf(' ');
    if (space >= 0)
        text[space] = nbsp;
    return text;
}

QString localTime(double epoch)
{
    return QLocale().toString(QDateTime::fromSecsSinceEpoch(qint64(epoch)), QLocale::ShortFormat);
}
}  // namespace

PadInfo::PadInfo(Driver *driver, QString berthVersion, QObject *parent)
    : QObject(parent), m_driver(driver), m_berthVersion(std::move(berthVersion))
{
    if (m_driver) {
        connect(m_driver, &Driver::finished, this, &PadInfo::onFinished);
        connect(m_driver, &Driver::failed, this, &PadInfo::onFailed);
    }
}

void PadInfo::refresh()
{
    if (!m_driver || m_busy)
        return;
    m_busy = true;
    m_driver->info();
}

void PadInfo::setInfo(const QJsonObject &info)
{
    m_info = info;
    m_loaded = true;
    m_error.clear();
    ++m_revision;
    emit changed();
}

void PadInfo::setServiceRunning(bool running)
{
    if (running == m_serviceRunning)
        return;
    m_serviceRunning = running;
    ++m_revision;
    emit changed();
}

void PadInfo::onFinished(const QString &op, const QJsonValue &result)
{
    if (op != "info")
        return;
    m_busy = false;
    setInfo(result.toObject());
}

void PadInfo::onFailed(const QString &op, const QString &message)
{
    if (op != "info")
        return;
    m_busy = false;
    m_error = message;
    ++m_revision;
    emit changed();
}

QString PadInfo::formatDuration(qint64 seconds)
{
    seconds = qMax<qint64>(0, seconds);
    const qint64 days = seconds / 86400, hours = seconds % 86400 / 3600, minutes = seconds % 3600 / 60;
    if (days > 0)
        return unbroken(hours > 0 ? tr("%1 d %2 h").arg(days).arg(hours) : tr("%1 d").arg(days));
    if (hours > 0)
        return unbroken(minutes > 0 ? tr("%1 h %2 min").arg(hours).arg(minutes) : tr("%1 h").arg(hours));
    if (minutes > 0)
        return unbroken(tr("%1 min").arg(minutes));
    return unbroken(tr("%1 s").arg(seconds));
}

QVariantList PadInfo::sections(double now) const
{
    if (!m_loaded)
        return {};
    const QJsonValue deviceValue = m_info.value("device");
    const QJsonObject device = deviceValue.toObject();
    const QJsonObject service = m_info.value("service").toObject();
    const QJsonObject pad = m_info.value("pad").toObject();
    const bool attached = deviceValue.isObject();
    const bool connected = m_serviceRunning && attached && device.value("connected").toBool();

    // Device: what is on USB.
    QVariantList deviceRows;
    QString deviceNote;
    if (!attached) {
        deviceNote = tr("No pad attached");
    } else {
        const QString speed = field(device, "speed_mbps");
        deviceRows << row("name", tr("Name"), field(device, "product"))
                   << row("maker", tr("Maker"), field(device, "manufacturer"))
                   << row("usbId", tr("USB id"), field(device, "vid_pid"))
                   << row("serial", tr("Serial number"), field(device, "serial"))
                   << row("firmware", tr("Firmware"), field(device, "firmware"))
                   << row("port", tr("USB port"), field(device, "port"))
                   << row("speed", tr("Speed"), speed.isEmpty() ? QString() : tr("%1 Mbit/s").arg(speed));
        const int count = device.value("count").toInt(1);
        if (count > 1)
            deviceNote = tr("%1 pads are attached. These details are for one of them.").arg(count);
    }

    // Connection: since when, and which programs. A duration reads from
    // `now`, so it moves on without asking the service again.
    auto since = [&](const QString &name, const QString &label, const QJsonValue &epoch, const QString &forText) {
        if (!epoch.isDouble())
            return row(name, label, {});
        return row(name, label, localTime(epoch.toDouble()),
                   forText.arg(formatDuration(qint64(now - epoch.toDouble()))));
    };
    QVariantList connectionRows;
    connectionRows << row("connected", tr("Connected"), connected ? tr("Yes") : tr("No"))
                   << since("connectedSince", tr("Connected since"),
                            connected ? device.value("connected_since") : QJsonValue(), tr("Connected for %1"))
                   << (m_serviceRunning ? since("started", tr("Pad program started"), service.value("started"),
                                                tr("Pad program running for %1"))
                                        : row("started", tr("Pad program started"), tr("Not running")))
                   << row("berthVersion", tr("Berth version"), m_berthVersion)
                   << row("serviceVersion", tr("Pad program version"), field(service, "version"));

    // Pad: how it is laid out and set up.
    QStringList layout;
    if (pad.value("keys").isDouble())
        layout << countText(tr("%n keys", "", pad.value("keys").toInt()));
    if (pad.value("screens").isDouble())
        layout << countText(tr("%n small screens", "", pad.value("screens").toInt()));
    if (pad.value("buttons").isDouble())
        layout << countText(tr("%n buttons", "", pad.value("buttons").toInt()));
    if (pad.value("knob").toBool())
        layout << tr("knob");
    const QString keyPx = field(pad, "key_px");
    QString brightness;
    if (pad.value("brightness").isDouble()) {
        const int set = pad.value("brightness").toInt();
        const QJsonValue effective = pad.value("effective_brightness");
        brightness = tr("%1%").arg(set);
        // Off only means away while there is a pad to be off.
        if (connected && effective.isNull())
            brightness += " " + tr("(off while away)");
        else if (effective.isDouble() && effective.toInt() != set)
            brightness += " " + tr("(now %1%)").arg(effective.toInt());
    }
    // The main page has the breadcrumb's name for it.
    const QString page = field(pad, "page");
    const QString style = field(pad, "style");
    const QString styleName = style == "slate" ? tr("Slate")
                            : style == "neon"  ? tr("Neon")
                            : style == "vivid" ? tr("Vivid")
                                               : style;
    QVariantList padRows;
    padRows << row("layout", tr("Layout"), layout.join(", "))
            << row("keyPicture", tr("Key picture"), keyPx.isEmpty() ? QString() : tr("%1 px").arg(keyPx))
            << row("set", tr("Set"), field(pad, "set"))
            << row("page", tr("Page"), page == "main" ? tr("Main") : page)
            << row("brightness", tr("Brightness"), brightness)
            << row("style", tr("Key style"), styleName);

    auto section = [](const QString &title, const QVariantList &rows, const QString &note = {}) {
        return QVariantMap{{"title", title}, {"rows", rows}, {"note", note}};
    };
    return {section(tr("Device"), deviceRows, deviceNote), section(tr("Connection"), connectionRows),
            section(tr("Pad"), padRows)};
}

QString PadInfo::text(double now) const
{
    QStringList lines;
    for (const QVariant &s : sections(now)) {
        const QVariantMap section = s.toMap();
        for (const QVariant &r : section.value("rows").toList()) {
            const QVariantMap item = r.toMap();
            const QString detail = item.value("detail").toString();
            lines << item.value("label").toString() + ": " + item.value("value").toString()
                         + (detail.isEmpty() ? QString() : " (" + detail + ")");
        }
        if (!section.value("note").toString().isEmpty())
            lines << section.value("note").toString();
    }
    // Plain spaces on the clipboard.
    return lines.join('\n').replace(nbsp, ' ');
}

void PadInfo::copy(double now) const
{
    if (QClipboard *clipboard = QGuiApplication::clipboard())
        clipboard->setText(text(now));
}

bool PadInfo::copySerial() const
{
    const QString serial = m_info.value("device").toObject().value("serial").toString().trimmed();
    QClipboard *clipboard = QGuiApplication::clipboard();
    if (serial.isEmpty() || !clipboard)
        return false;
    clipboard->setText(serial);
    return true;
}
