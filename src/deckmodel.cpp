#include "deckmodel.h"

#include <algorithm>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QSaveFile>
#include <QJsonArray>
#include <QJsonValue>
#include <QStandardPaths>
#include <QUrl>

#include "animationimport.h"
#include "appcatalog.h"
#include "driver.h"
#include "keyclipboard.h"
#include "padlayout.h"

namespace {
using PadLayout::ControlBase;
constexpr int ScreenCount = PadLayout::GridCount + PadLayout::StripCount;
constexpr int ControlCount = sizeof(PadLayout::Controls) / sizeof(PadLayout::Controls[0]);
constexpr int PreviewDebounceMs = 250;
constexpr int MaxRenders = 4;
constexpr qint64 MaxKeptImageBytes = ImageKeeper::MaxPictureBytes;
// An animation's bytes are held up to this; a bigger one is copied again
// from the file it was imported from (ImageKeeper::rememberSource).
constexpr qint64 MaxKeptAnimationBytes = ImageKeeper::MaxAnimationBytes;
// Undo and redo each keep this many steps; older ones go.
constexpr int MaxUndoSteps = 200;
const QString SetPrefix = QStringLiteral("set:");
const QString FolderPrefix = QStringLiteral("folder:");
// agent:<machine label>:<title glob>, a jump to an agent by its pane's title.
const QString AgentPrefix = QStringLiteral("agent:");
// What a key shows, then everything it shows and does (emptied by a clear).
const char *const FaceFields[] = {"animation", "image", "icon", "icon_image", "live", "label", "color"};
const char *const Contents[] = {"animation", "image", "icon",    "icon_image", "live",
                                "label", "color",   "command",    "action", "timer_seconds",
                                "hold_command", "hold_action", "agent_slot", "toggle_file"};
// The live screens every service that draws live screens draws (a set
// entry's `live`); "timer", "agents", "agent" and "agent_warnings" need
// their feature listed.
const QStringList LiveKinds{"volume", "media", "clock", "system"};
// A timer's length (`timer_seconds`): the service's default and range.
constexpr int DefaultTimerSeconds = 1500;
constexpr int MinTimerSeconds = 60;
constexpr int MaxTimerSeconds = 24 * 60 * 60;
// The press an agents key gets when it does nothing else.
const QString AgentsNext = QStringLiteral("agents:next");
// The press only an agent key takes: Yes/No when its agent asks.
const QString AgentsAnswer = QStringLiteral("agents:answer");
// The agent screen shows one agent: the slot (1 to 15) it follows.
constexpr int MinAgentSlot = 1;
constexpr int MaxAgentSlot = 15;

// The slot an agent entry follows, read as the service reads it: a whole
// number 1 to 15 as written; missing or anything else means 1.
int agentSlotOf(const QJsonObject &entry)
{
    const int slot = entry.value("agent_slot").toInt(0);
    return slot >= MinAgentSlot && slot <= MaxAgentSlot ? slot : MinAgentSlot;
}

// The lowest slot no `live: agent` entry anywhere in `set` (every page, and
// the controls) uses; the last slot when all are taken.
int freeAgentSlot(const QJsonObject &set)
{
    QSet<int> used;
    auto scan = [&used](const QJsonArray &list) {
        for (const QJsonValue &value : list) {
            const QJsonObject entry = value.toObject();
            if (entry.value("live").toString() == "agent")
                used.insert(agentSlotOf(entry));
        }
    };
    for (const QJsonValue &page : set.value("pages").toArray())
        scan(page.toObject().value("keys").toArray());
    scan(set.value("controls").toArray());
    for (int slot = MinAgentSlot; slot <= MaxAgentSlot; ++slot)
        if (!used.contains(slot))
            return slot;
    return MaxAgentSlot;
}

bool isScreen(int index) { return index >= 0 && index < ScreenCount; }
bool isControl(int index) { return index >= ControlBase && index < ControlBase + ControlCount; }
bool isKey(int index) { return index >= 0 && index < PadLayout::GridCount; }
bool isStrip(int index) { return index >= PadLayout::GridCount && index < ScreenCount; }

QJsonArray keysOf(const QJsonObject &set, int page)
{
    return set.value("pages").toArray().at(page).toObject().value("keys").toArray();
}

bool hasKeyAt(const QJsonArray &keys, int position)
{
    return std::any_of(keys.begin(), keys.end(),
                       [position](const QJsonValue &k) { return k.toObject().value("position") == position; });
}

// The folder page named `name` (the first, as the service finds it), or -1.
// The main page is never one.
int folderPage(const QJsonObject &set, const QString &name)
{
    const QJsonArray pages = set.value("pages").toArray();
    for (int i = 1; i < pages.size(); ++i)
        if (pages[i].toObject().value("name").toString() == name)
            return i;
    return -1;
}

// The folder a key's action (or, with `field` "hold_action", its hold)
// opens ("folder:<name>"), or "".
QString folderTarget(const QJsonObject &key, const char *field = "action")
{
    const QString action = key.value(QLatin1String(field)).toString();
    return action.startsWith(FolderPrefix) ? action.mid(FolderPrefix.size()).trimmed() : QString();
}

// The pages a press can reach from the main page through folder keys (a
// folder's position 0 is its back key, so a key there does not count).
QSet<int> reachablePages(const QJsonObject &set)
{
    QSet<int> seen{0};
    QList<int> queue{0};
    while (!queue.isEmpty()) {
        const int page = queue.takeFirst();
        for (const QJsonValue &value : keysOf(set, page)) {
            const QJsonObject key = value.toObject();
            if (page != 0 && key.value("position").toInt() == 0)
                continue;
            // A timer key's press is the timer: its action never runs.
            if (key.value("live").toString() == "timer")
                continue;
            // A press, or a hold, can open a folder.
            for (const char *field : {"action", "hold_action"}) {
                const int target = folderPage(set, folderTarget(key, field));
                if (target > 0 && !seen.contains(target)) {
                    seen.insert(target);
                    queue.append(target);
                }
            }
        }
    }
    return seen;
}

// The folder pages `before` reaches that `after` still holds but no longer
// reaches: an edit would leave them behind, unreachable on the pad.
QStringList strandedFolders(const QJsonObject &before, const QJsonObject &after)
{
    const QJsonArray pages = before.value("pages").toArray();
    const QSet<int> reachedBefore = reachablePages(before), reachedAfter = reachablePages(after);
    QStringList stranded;
    for (int page : reachedBefore) {
        const QString name = pages.at(page).toObject().value("name").toString();
        const int now = folderPage(after, name);
        if (page > 0 && now > 0 && !reachedAfter.contains(now))
            stranded << name;
    }
    return stranded;
}

// The page screen `index` lives on when page `page` is shown: a strip screen
// the folder has no entry for is the main page's, as the pad shows it. -1
// (a folder missing from the set) has no keys of its own.
int screenPage(const QJsonObject &set, int index, int page)
{
    if (isStrip(index) && page != 0 && (page < 0 || !hasKeyAt(keysOf(set, page), index)))
        return 0;
    return page;
}

// Where an index lives: a control matched by name, or a key matched by position.
struct Slot {
    bool control;
    QString matchKey;
    QJsonValue matchValue;
};

Slot slotFor(int index)
{
    if (isControl(index))
        return {true, "name", QString::fromLatin1(PadLayout::Controls[index - ControlBase].id)};
    return {false, "position", index};
}

// The key/control JSON for an index on page `page` (see screenPage), or an
// empty object when there is none.
QJsonObject itemAt(const QJsonObject &set, int index, int page = 0)
{
    const Slot slot = slotFor(index);
    if (!slot.control) {
        page = screenPage(set, index, page);
        if (page < 0)
            return {};
    }
    const QJsonArray list = slot.control ? set.value("controls").toArray() : keysOf(set, page);
    for (const QJsonValue &value : list)
        if (value.toObject().value(slot.matchKey) == slot.matchValue)
            return value.toObject();
    return {};
}

QJsonObject withItem(QJsonObject set, int index, const QJsonObject &item, int page = 0)
{
    const Slot slot = slotFor(index);
    if (!slot.control) {
        page = screenPage(set, index, page);
        if (page < 0)
            return set;
    }
    QJsonObject pageObject;
    QJsonArray pages;
    QJsonArray list;
    if (slot.control) {
        list = set.value("controls").toArray();
    } else {
        pages = set.value("pages").toArray();
        if (pages.isEmpty())
            pages.append(QJsonObject{{"name", "main"}, {"keys", QJsonArray()}});
        pageObject = pages.at(page).toObject();
        list = pageObject.value("keys").toArray();
    }

    // Only the identity left means the item is empty: drop it.
    const bool empty = item.size() <= 1;
    bool replaced = false;
    for (int i = 0; i < list.size(); ++i) {
        if (list[i].toObject().value(slot.matchKey) != slot.matchValue)
            continue;
        if (empty)
            list.removeAt(i);
        else
            list[i] = item;
        replaced = true;
        break;
    }
    if (!replaced && !empty)
        list.append(item);

    if (slot.control) {
        set.insert("controls", list);
    } else {
        pageObject.insert("keys", list);
        pages[page] = pageObject;
        set.insert("pages", pages);
    }
    return set;
}

void put(QJsonObject &object, const QString &key, const QString &value);

// Each choice replaces whatever action the item had, also one Berth does
// not edit itself (the inspector shows that one before it goes).
// `hold` writes the hold_* fields instead.
void putAction(QJsonObject &json, const QString &kind, const QString &value, bool hold = false)
{
    const QString commandField = hold ? "hold_command" : "command", actionField = hold ? "hold_action" : "action";
    if (kind == "command") {
        put(json, commandField, value);
        json.remove(actionField);
    } else if (kind == "set") {
        json.insert(actionField, SetPrefix + value);
        json.remove(commandField);
    } else if (kind == "agent") {
        // "<machine>:<title glob>", kept as typed so far (maybe empty).
        json.insert(actionField, AgentPrefix + value);
        json.remove(commandField);
    } else if (kind == "action") {
        // A built-in service action ("pad:brighter").
        put(json, actionField, value);
        json.remove(commandField);
    } else if (kind == "none") {
        json.remove(commandField);
        json.remove(actionField);
    }
}

void put(QJsonObject &object, const QString &key, const QString &value)
{
    if (value.isEmpty())
        object.remove(key);
    else
        object.insert(key, value);
}

// Every set-relative file path a set names, on any page or control: the
// pictures ("images/<file>"), the app icons ("icons/<file>") and the
// animations ("animations/<file>"). Only those plain paths count: nothing
// else is ever written.
QStringList imagePaths(const QJsonObject &set)
{
    QStringList paths;
    auto take = [&paths](const QJsonArray &items) {
        for (const QJsonValue &value : items) {
            for (const auto &[field, folder] : {std::pair{"image", "images"}, std::pair{"icon_image", "icons"},
                                                std::pair{"animation", "animations"}}) {
                const QString image = value.toObject().value(QLatin1String(field)).toString();
                const QStringList parts = image.split('/');
                if (parts.size() == 2 && parts[0] == QLatin1String(folder) && !parts[1].isEmpty() && parts[1] != "."
                    && parts[1] != ".." && !paths.contains(image))
                    paths << image;
            }
        }
    };
    for (const QJsonValue &page : set.value("pages").toArray())
        take(page.toObject().value("keys").toArray());
    take(set.value("controls").toArray());
    return paths;
}

QJsonObject baseItem(int index)
{
    const Slot slot = slotFor(index);
    return QJsonObject{{slot.matchKey, slot.matchValue}};
}

int controlIndex(const char *id)
{
    for (int i = 0; i < ControlCount; ++i)
        if (qstrcmp(PadLayout::Controls[i].id, id) == 0)
            return ControlBase + i;
    return -1;
}
// The knob's moves in the order a preset lists them: knob_ccw (the hand's
// turn right, see PadLayout), knob_cw (turn left), knob_press.
const int KnobMoves[3] = {controlIndex("knob_ccw"), controlIndex("knob_cw"), controlIndex("knob_press")};

// What "Knob does" offers. Each move is a putAction kind and value; knob_ccw
// raises, as the knob always has.
struct KnobPreset {
    const char *name;
    struct Move {
        QString kind, value;
    } moves[3];
};
const KnobPreset KnobPresets[] = {
    {"volume", {{"command", "omarchy-audio-output-volume raise"}, {"command", "omarchy-audio-output-volume lower"},
                {"command", "omarchy-audio-output-volume mute-toggle"}}},
    {"screen", {{"command", "omarchy-brightness-display +5%"}, {"command", "omarchy-brightness-display 5%-"},
                {"none", ""}}},
    {"pad", {{"action", "pad:brighter"}, {"action", "pad:dimmer"}, {"none", ""}}},
};

// What copy, paste and move treat as one thing: "key" for a key, "round"
// for a round button (or its strip screen), "knob" for any of the knob's
// moves (or its strip screen); "" for anything else.
QString clipKind(int index)
{
    const int pair = PadLayout::pairOf(index);
    if (isKey(pair))
        return QStringLiteral("key");
    if (pair == ControlBase || pair == ControlBase + 1)
        return QStringLiteral("round");
    if (pair == ControlBase + 2)
        return QStringLiteral("knob");
    return {};
}

// The set entries that thing covers, and their roles on the clipboard, in step.
QList<int> clipSlots(int index)
{
    const int pair = PadLayout::pairOf(index);
    if (isKey(pair))
        return {pair};
    if (pair == ControlBase || pair == ControlBase + 1)
        return {pair, PadLayout::stripForControl(pair)};
    if (pair == ControlBase + 2)
        return {ControlBase + 2, ControlBase + 3, ControlBase + 4, PadLayout::stripForControl(pair)};
    return {};
}
QStringList clipRoles(const QString &kind)
{
    if (kind == "key")
        return {"key"};
    if (kind == "round")
        return {"control", "strip"};
    if (kind == "knob")
        return {"knob_press", "knob_ccw", "knob_cw", "strip"};
    return {};
}

// `json` as the item at `index`: its own position or name, every other field.
QJsonObject reidentified(QJsonObject json, int index)
{
    json.remove("position");
    json.remove("name");
    const QJsonObject base = baseItem(index);
    for (auto it = base.begin(); it != base.end(); ++it)
        json.insert(it.key(), it.value());
    return json;
}

// A set-relative path of the one plain form ever written: "<folder>/<file>",
// the folder one of `folders`.
bool plainPath(const QString &path, std::initializer_list<const char *> folders)
{
    const QStringList parts = path.split('/');
    return parts.size() == 2
        && std::any_of(folders.begin(), folders.end(), [&](const char *f) { return parts[0] == QLatin1String(f); })
        && !parts[1].isEmpty() && parts[1] != "." && parts[1] != "..";
}
// A picture ("images/<file>", "icons/<file>") or an animation
// ("animations/<file>") a set names.
bool plainPicture(const QString &path) { return plainPath(path, {"images", "icons", "animations"}); }
bool plainAnimation(const QString &path) { return plainPath(path, {"animations"}); }
// The files a key names that a copy carries with it.
const char *const PictureFields[] = {"image", "icon_image", "animation"};
// How big a file a copy or paste carries: an animation as big as the
// service plays.
qint64 maxCarried(const QString &path)
{
    return plainAnimation(path) ? AnimationImport::MaxBytes : MaxKeptImageBytes;
}
}  // namespace

DeckModel::DeckModel(Driver *driver, QObject *parent) : QObject(parent), m_driver(driver)
{
    connect(driver, &Driver::finished, this, &DeckModel::onFinished);
    connect(driver, &Driver::failed, this, &DeckModel::onFailed);
    connect(driver, &Driver::featuresChanged, this, &DeckModel::featuresChanged);
}

void DeckModel::checkService()
{
    if (m_serviceAsked)
        return;
    m_serviceAsked = true;
    connect(m_driver, &Driver::liveScreensProbed, this, [this](bool supported) {
        if (supported == m_liveScreens)
            return;
        m_liveScreens = supported;
        emit liveScreensChanged();
        // Previews asked for before now may have used options it lacks.
        rerenderPreviews();
    }, Qt::SingleShotConnection);
    m_driver->probeFeatures();
}

QStringList DeckModel::features() const { return m_driver->features(); }
bool DeckModel::hasFeature(const QString &name) const { return m_driver->hasFeature(name); }

QString DeckModel::knobPreset() const
{
    for (const KnobPreset &preset : KnobPresets) {
        bool same = true;
        for (int move = 0; move < 3 && same; ++move) {
            const QJsonObject json = itemAt(m_set, KnobMoves[move]);
            QJsonObject wanted;
            putAction(wanted, preset.moves[move].kind, preset.moves[move].value);
            same = json.value("command").toString().simplified() == wanted.value("command").toString()
                && json.value("action").toString().trimmed() == wanted.value("action").toString();
        }
        if (same)
            return preset.name;
    }
    return QStringLiteral("custom");
}

void DeckModel::setKnobPreset(const QString &preset)
{
    const auto found = std::find_if(std::cbegin(KnobPresets), std::cend(KnobPresets),
                                    [&](const KnobPreset &p) { return preset == p.name; });
    if (found == std::cend(KnobPresets) || (preset == "pad" && !hasFeature("pad-actions")))
        return;
    editMany({KnobMoves[0], KnobMoves[1], KnobMoves[2]}, [&](int index, QJsonObject &json) {
        const int move = int(std::find(std::cbegin(KnobMoves), std::cend(KnobMoves), index) - std::cbegin(KnobMoves));
        putAction(json, found->moves[move].kind, found->moves[move].value);
    });
}

void DeckModel::setSetsRoot(const QString &root)
{
    m_setsRoot = root;
    emit changed();
}

QString DeckModel::setPath() const
{
    return setPathOf(m_folder);
}

QString DeckModel::setPathOf(const QString &folder) const
{
    if (folder.isEmpty() || folder.contains('/') || folder == "." || folder == "..")
        return {};
    const QString root = !m_setsRoot.isEmpty()
        ? m_setsRoot
        : QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/streamdock";
    return QDir(root).filePath("sets/" + folder);
}

int DeckModel::gridColumns() const { return PadLayout::GridCols; }
int DeckModel::gridCount() const { return PadLayout::GridCount; }
int DeckModel::stripCount() const { return PadLayout::StripCount; }
int DeckModel::controlCount() const { return ControlCount; }
int DeckModel::controlBase() const { return ControlBase; }
int DeckModel::padIndex() const { return PadLayout::PadIndex; }

QString DeckModel::controlLabel(int index) const
{
    if (!isControl(index))
        return {};
    return QCoreApplication::translate("PadLayout", PadLayout::Controls[index - ControlBase].label);
}

QString DeckModel::name() const
{
    return m_set.value("settings").toObject().value("name").toString();
}

QString DeckModel::pageName() const
{
    if (!m_path.isEmpty())
        return m_path.last();
    // As the service names it: an unnamed first page is "page1", no pages "main".
    const QJsonArray pages = m_set.value("pages").toArray();
    if (pages.isEmpty())
        return "main";
    const QString name = pages.at(0).toObject().value("name").toString().trimmed();
    return name.isEmpty() ? "page1" : name;
}

int DeckModel::pairOf(int index) const { return PadLayout::pairOf(index); }

int DeckModel::unsavedCount() const
{
    int count = 0;
    for (int index = ControlBase; index < ControlBase + ControlCount; ++index)
        count += itemAt(m_set, index) != itemAt(m_saved, index);
    // Every page by name (the main page by place): each screen that differs,
    // and each folder made or deleted.
    const QJsonArray pages = m_set.value("pages").toArray(), savedPages = m_saved.value("pages").toArray();
    auto savedPage = [&](int page) {
        return page == 0 ? (savedPages.isEmpty() ? -1 : 0)
                         : folderPage(m_saved, pages[page].toObject().value("name").toString());
    };
    for (int page = 0; page < pages.size(); ++page) {
        const int saved = savedPage(page);
        if (saved < 0) {
            ++count;
            continue;
        }
        const QJsonArray keys = keysOf(m_set, page), savedKeys = keysOf(m_saved, saved);
        for (int index = 0; index < ScreenCount; ++index) {
            auto at = [index](const QJsonArray &list) {
                for (const QJsonValue &k : list)
                    if (k.toObject().value("position") == index)
                        return k.toObject();
                return QJsonObject();
            };
            count += at(keys) != at(savedKeys);
        }
    }
    for (int page = 1; page < savedPages.size(); ++page)
        count += folderPage(m_set, savedPages[page].toObject().value("name").toString()) < 0;
    return count;
}

int DeckModel::pageIn(const QJsonObject &set) const
{
    return m_path.isEmpty() ? 0 : folderPage(set, m_path.last());
}

QJsonObject DeckModel::current(const QJsonObject &set, int index) const
{
    return itemAt(set, index, pageIn(set));
}

bool DeckModel::trimPath()
{
    for (int i = 0; i < m_path.size(); ++i)
        if (folderPage(m_set, m_path[i]) < 0) {
            m_path = m_path.mid(0, i);
            return true;
        }
    return false;
}

void DeckModel::refreshAll()
{
    // The old page's renders and timers must not leak into the new one.
    for (QTimer *timer : std::as_const(m_timers))
        timer->stop();
    m_pendingRenders.clear();
    m_latestPath.clear();
    m_renderQueue.clear();
    m_previewUrl.clear();
    if (isBackKey(m_selected))
        m_selected = -1;
    for (int index = 0; index < ScreenCount; ++index) {
        schedulePreview(index);
        emit itemChanged(index);
    }
    for (int index = ControlBase; index < ControlBase + ControlCount; ++index)
        emit itemChanged(index);
    emit changed();
}

QString DeckModel::folderOf(int keyIndex) const
{
    if (!isKey(keyIndex) || isBackKey(keyIndex))
        return {};
    const QString name = folderTarget(current(m_set, keyIndex));
    return folderPage(m_set, name) > 0 ? name : QString();
}

void DeckModel::openFolder(int keyIndex)
{
    const QString name = folderOf(keyIndex);
    // A folder already open further out would loop.
    if (!hasFeature("folders") || name.isEmpty() || m_path.contains(name))
        return;
    m_path.append(name);
    m_selected = -1;
    refreshAll();
}

void DeckModel::closeFolder()
{
    if (m_path.isEmpty())
        return;
    const QString closed = m_path.takeLast();
    m_selected = -1;
    for (int index = isBackKey(0) ? 1 : 0; index < PadLayout::GridCount; ++index)
        if (folderTarget(current(m_set, index)) == closed) {
            m_selected = index;
            break;
        }
    refreshAll();
}

QString DeckModel::makeFolder(int keyIndex)
{
    return makeFolderWith(keyIndex, QStringLiteral("folder"), QString());
}

QString DeckModel::makeFolderWith(int keyIndex, const QString &icon, const QString &color)
{
    if (!hasFeature("folders") || !isKey(keyIndex) || isBackKey(keyIndex))
        return {};
    if (const QString open = folderOf(keyIndex); !open.isEmpty())
        return open;
    QJsonObject key = current(m_set, keyIndex);
    if (key.isEmpty())
        key = baseItem(keyIndex);
    const QString label = key.value("label").toString().simplified();
    const QString base = label.isEmpty() ? tr("Folder") : label;
    // Unique among every page name, ignoring case, so no two read alike.
    QStringList taken;
    for (const QJsonValue &page : m_set.value("pages").toArray())
        taken << page.toObject().value("name").toString().toLower();
    QString name = base;
    for (int n = 2; taken.contains(name.toLower()); ++n)
        name = QStringLiteral("%1 %2").arg(base).arg(n);

    putAction(key, "action", FolderPrefix + name);
    // A blank key gets a face to press.
    if (std::none_of(std::cbegin(FaceFields), std::cend(FaceFields),
                     [&key](const char *field) { return key.contains(QLatin1String(field)); })) {
        put(key, "icon", icon);
        put(key, "label", name);
        put(key, "color", color);
    }
    QJsonObject next = withItem(m_set, keyIndex, key, pageIn(m_set));
    QJsonArray pages = next.value("pages").toArray();
    pages.append(QJsonObject{{"name", name}, {"keys", QJsonArray()}});
    next.insert("pages", pages);
    commit(next);
    return name;
}

void DeckModel::clearItemWithFolder(int keyIndex)
{
    if (folderOf(keyIndex).isEmpty()) {
        clearItem(keyIndex);
        return;
    }
    QJsonObject key = current(m_set, keyIndex);
    for (const char *field : Contents)
        key.remove(QLatin1String(field));
    QJsonObject next = withItem(m_set, keyIndex, key, pageIn(m_set));
    // The folders only this key led to: reached before, not after. One
    // another key still opens stays, as does one nothing reached.
    const QSet<int> before = reachablePages(m_set), after = reachablePages(next);
    QJsonArray pages = next.value("pages").toArray();
    for (int page = pages.size() - 1; page > 0; --page)
        if (before.contains(page) && !after.contains(page))
            pages.removeAt(page);
    next.insert("pages", pages);
    commit(next);
}

void DeckModel::resolveFolderLoss(bool deleteFolder)
{
    if (m_folderLoss.isEmpty())
        return;
    QJsonObject next = m_folderLoss;
    m_folderLoss = {};
    // The set changed meanwhile (another set opened): the edit is stale.
    if (!deleteFolder || m_set != m_folderLossBase) {
        // Whoever showed the edit (a typed command) shows the set again.
        for (int index = 0; index < ScreenCount; ++index)
            emit itemChanged(index);
        for (int index = ControlBase; index < ControlBase + ControlCount; ++index)
            emit itemChanged(index);
        return;
    }
    // The edit and the folders it strands, as one undo step.
    const QStringList stranded = strandedFolders(m_set, next);
    QJsonArray pages = next.value("pages").toArray();
    for (int page = pages.size() - 1; page > 0; --page)
        if (stranded.contains(pages.at(page).toObject().value("name").toString()))
            pages.removeAt(page);
    next.insert("pages", pages);
    commit(next);
}

void DeckModel::setSelected(int index)
{
    if (index != -1 && index != PadLayout::PadIndex && !isScreen(index) && !isControl(index))
        index = -1;
    // The back key is the service's, not the set's.
    if (isBackKey(index))
        return;
    index = PadLayout::pairOf(index);
    if (index == m_selected)
        return;
    m_selected = index;
    emit changed();
}

// What a command and an action make: `into` gets "action" ("none",
// "command", "set", "folder", "agent" or "other"), and its "target" or
// "other". A jump to an agent by title (only where `agentJump`: the service
// has it) gets its "machine" and its title glob, "title".
static void describeAction(QVariantMap &into, const QString &command, const QString &action, bool agentJump)
{
    into.insert("machine", QString());
    into.insert("title", QString());
    if (agentJump && action.startsWith(AgentPrefix)) {
        const QString rest = action.mid(AgentPrefix.size());
        into["action"] = "agent";
        into["target"] = rest;
        into["machine"] = rest.section(':', 0, 0);
        into["title"] = rest.section(':', 1);
    } else if (action.startsWith(SetPrefix)) {
        into["action"] = "set";
        into["target"] = action.mid(SetPrefix.size());
    } else if (action.startsWith(FolderPrefix)) {
        into["action"] = "folder";
        into["target"] = action.mid(FolderPrefix.size()).trimmed();
    } else if (!action.isEmpty()) {
        // An action Berth does not edit ("sleep", "page:..."): shown, kept.
        into["action"] = "other";
        into["other"] = action;
    } else if (!command.isEmpty()) {
        into["action"] = "command";
    }
}

QVariantMap DeckModel::holdItem(int index) const
{
    QVariantMap result{{"action", "none"}, {"command", QString()}, {"target", QString()}, {"other", QString()}};
    if (!isKey(index) && !isControl(index))
        return result;
    const QJsonObject json = current(m_set, index);
    result["command"] = json.value("hold_command").toString();
    describeAction(result, result["command"].toString(), json.value("hold_action").toString(),
                   hasFeature("agent_jump_by_title"));
    return result;
}

bool DeckModel::holds(int index) const
{
    if (!hasFeature("hold"))
        return false;
    // A timer key keeps its own hold (it resets); the knob's turns never
    // hold: only the keys, the round buttons and the knob press do.
    if (isKey(index))
        return !isBackKey(index) && !isTimerKey(index);
    return index >= ControlBase && index <= ControlBase + 2;
}

void DeckModel::setHoldAction(int index, const QString &kind, const QString &value)
{
    // Never a folder: "Open folder" would make one behind the key.
    // Nor Answer agents: the pad program takes it on an agent key's press only.
    if (!holds(index) || kind == "folder" || (kind == "agent" && !hasFeature("agent_jump_by_title"))
        || (kind == "action" && value == AgentsAnswer))
        return;
    edit(index, [&](QJsonObject &json) { putAction(json, kind, value, true); });
}

void DeckModel::applyHoldAction(int index, const QVariantMap &entry)
{
    if (const int control = PadLayout::controlForStrip(index); control != -1)
        index = control;
    // Only the action: the face stays as it is.
    setHoldAction(index, entry.value("kind").toString(), entry.value("value").toString());
}

QVariantMap DeckModel::item(int index) const
{
    QVariantMap result{{"kind", "empty"}, {"animation", QString()}, {"animationUrl", QString()},
                       {"image", QString()}, {"icon", QString()}, {"iconImage", QString()},
                       {"iconImageUrl", QString()}, {"live", QString()}, {"label", QString()},
                       {"color", QString()}, {"action", "none"}, {"command", QString()}, {"target", QString()},
                       {"other", QString()}, {"timerSeconds", 0}, {"agentSlot", 0}, {"hasHold", false}, {"edited", false},
                       {"previewUrl", QString()}};
    if (!isScreen(index) && !isControl(index))
        return result;

    const QJsonObject json = current(m_set, index);
    const QString image = json.value("image").toString(), icon = json.value("icon").toString(),
                  label = json.value("label").toString(), color = json.value("color").toString(),
                  command = json.value("command").toString(), action = json.value("action").toString(),
                  iconImage = json.value("icon_image").toString(), live = json.value("live").toString();
    // Controls have no screen, so their face fields never make them "face".
    // A live screen is a face the service draws. An animation wins over
    // all, where the service plays them (else it draws what is underneath).
    const bool screen = isScreen(index);
    const QString animation = json.value("animation").toString();
    result["kind"] = !screen ? "empty" : plays(json) ? "animation" : !image.isEmpty() ? "image"
                     : (!icon.isEmpty() || !iconImage.isEmpty() || !label.isEmpty() || !color.isEmpty()
                        || !live.isEmpty()) ? "face" : "empty";
    result["animation"] = animation;
    if (plainAnimation(animation) && !setPath().isEmpty())
        result["animationUrl"] = QUrl::fromLocalFile(QDir(setPath()).filePath(animation)).toString();
    result["image"] = image;
    result["icon"] = icon;
    result["iconImage"] = iconImage;
    result["live"] = live;
    // A timer's length; 0 for anything else.
    if (live == "timer")
        result["timerSeconds"] = std::clamp(json.value("timer_seconds").toInt(DefaultTimerSeconds), MinTimerSeconds,
                                            MaxTimerSeconds);
    // An agent screen's slot; 0 for anything else.
    if (live == "agent")
        result["agentSlot"] = agentSlotOf(json);
    if (!iconImage.isEmpty() && !setPath().isEmpty())
        result["iconImageUrl"] = QUrl::fromLocalFile(QDir(setPath()).filePath(iconImage)).toString();
    result["label"] = label;
    result["color"] = color;
    result["command"] = command;
    describeAction(result, command, action, hasFeature("agent_jump_by_title"));
    // A hold is set (a timer key takes none: its own hold resets it).
    result["hasHold"] = live != "timer"
        && (!json.value("hold_command").toString().isEmpty() || !json.value("hold_action").toString().isEmpty());
    result["edited"] = isEdited(index);
    if (screen && result["kind"] != "empty")
        result["previewUrl"] = m_previewUrl.value(index);
    return result;
}

bool DeckModel::isEdited(int index) const
{
    if (!isScreen(index) && !isControl(index))
        return false;
    return current(m_set, index) != current(m_saved, index);
}

void DeckModel::edit(int index, const std::function<void(QJsonObject &)> &change)
{
    editMany({index}, [&](int, QJsonObject &json) { change(json); });
}

void DeckModel::editMany(const QList<int> &indices, const std::function<void(int, QJsonObject &)> &change,
                         bool askFolderLoss)
{
    if (std::any_of(indices.cbegin(), indices.cend(), [this](int index) { return isBackKey(index); }))
        return;
    QJsonObject next = m_set;
    const int page = pageIn(m_set);
    for (int index : indices) {
        QJsonObject json = itemAt(next, index, page);
        if (json.isEmpty())
            json = baseItem(index);
        change(index, json);
        next = withItem(next, index, json, page);
    }
    commit(next, askFolderLoss);
}

void DeckModel::commit(const QJsonObject &next, bool askFolderLoss)
{
    if (next == m_set)
        return;
    // A folder key losing its folder (a library action, Change..., a timer,
    // clearing): ask first, and keep the edit until answered.
    if (askFolderLoss && hasFeature("folders")) {
        const QStringList stranded = strandedFolders(m_set, next);
        if (!stranded.isEmpty()) {
            int key = -1;
            QString folder = stranded.first();
            const int page = pageIn(m_set);
            for (int index = 0; index < PadLayout::GridCount && key == -1; ++index) {
                const QJsonObject before = itemAt(m_set, index, page);
                QString was = folderTarget(before);
                if (!stranded.contains(was))
                    was = folderTarget(before, "hold_action");
                if (!isBackKey(index) && stranded.contains(was)
                    && itemAt(next, index, page) != itemAt(m_set, index, page)) {
                    key = index;
                    folder = was;
                }
            }
            m_folderLoss = next;
            m_folderLossBase = m_set;
            emit folderLossAsked(key, folder);
            return;
        }
    }
    pushUndo();
    m_redo.clear();
    const QJsonObject before = m_set;
    m_set = next;
    announce(before);
}

void DeckModel::setFace(int index, const QString &icon, const QString &label, const QString &color,
                        const QString &iconImage)
{
    if (!isScreen(index))
        return;
    if (!iconImage.isEmpty())
        keepImages(QJsonObject{{"controls", QJsonArray{QJsonObject{{"icon_image", iconImage}}}}}, setPath());
    edit(index, [&](QJsonObject &json) {
        put(json, "icon", icon);
        put(json, "icon_image", iconImage);
        put(json, "label", label);
        put(json, "color", color);
        json.remove("image");
        json.remove("animation");
    });
}

void DeckModel::setImage(int index, const QString &relativePath)
{
    if (!isScreen(index))
        return;
    keepImages(QJsonObject{{"controls", QJsonArray{QJsonObject{{"image", relativePath}}}}}, setPath());
    edit(index, [&](QJsonObject &json) {
        put(json, "image", relativePath);
        json.remove("animation");
        json.remove("icon");
        json.remove("icon_image");
        json.remove("color");
        json.remove("live");
        json.remove("timer_seconds");
        json.remove("agent_slot");
    });
}

bool DeckModel::plays(const QJsonObject &json) const
{
    return !json.value("animation").toString().isEmpty() && hasFeature("animation");
}

bool DeckModel::covered(const QJsonObject &json) const
{
    return !json.value("image").toString().isEmpty() || plays(json);
}

void DeckModel::setAnimation(int index, const QString &relativePath)
{
    if (!isScreen(index) || !hasFeature("animation") || !(relativePath.isEmpty() || plainAnimation(relativePath)))
        return;
    edit(index, [&](QJsonObject &json) {
        put(json, "animation", relativePath);
        if (relativePath.isEmpty())
            return;
        // It hides the picture and any live screen; the icon, title and
        // colour stay as the still the pad shows meanwhile.
        json.remove("image");
        json.remove("live");
        json.remove("timer_seconds");
        json.remove("agent_slot");
    });
    // A save puts it back if the service prunes it (an undo past that save).
    if (!relativePath.isEmpty())
        keepImages(QJsonObject{{"controls", QJsonArray{QJsonObject{{"animation", relativePath}}}}}, setPath());
}

QString DeckModel::editPlace() const
{
    if (m_folder.isEmpty())
        return {};
    return QStringList(QStringList{m_folder} + m_path).join(QLatin1Char('\n'));
}

bool DeckModel::setAnimationAt(const QString &place, int index, const QString &relativePath,
                               const QString &sourcePath)
{
    if (place.isEmpty() || place != editPlace())
        return false;
    setAnimation(index, relativePath);
    if (item(index).value("animation").toString() != relativePath)
        return false;
    if (!sourcePath.isEmpty() && plainAnimation(relativePath))
        m_keeper.rememberSource(relativePath, sourcePath);
    return true;
}

bool DeckModel::drawsLive(int index, const QString &kind) const
{
    if (!isScreen(index) || !m_liveScreens)
        return false;
    if (kind == "timer")
        // A strip screen cannot be pressed: the service draws no timer there.
        return isKey(index) && hasFeature("timer");
    if (kind == "agents")
        return hasFeature("agents");
    if (kind == "agent")
        return hasFeature("agent-slots");
    if (kind == "agent_warnings")
        return hasFeature("agent-warnings");
    return LiveKinds.contains(kind);
}

void DeckModel::setLive(int index, const QString &kind)
{
    if (!isScreen(index) || !(kind.isEmpty() || drawsLive(index, kind)))
        return;
    // A new agent screen follows the lowest slot nothing else in the set does.
    const int freeSlot = freeAgentSlot(m_set);
    edit(index, [&](QJsonObject &json) {
        const QString was = json.value("live").toString();
        put(json, "live", kind);
        // A slot belongs to the agent screen only.
        if (kind != "agent")
            json.remove("agent_slot");
        else if (was != "agent" || !json.contains("agent_slot"))
            json.insert("agent_slot", freeSlot);
        if (!kind.isEmpty()) {
            json.remove("image");
            json.remove("animation");
        }
        // What the old screen brought goes with it: a timer's length, and
        // the agents' jump unless the press was changed meanwhile.
        if (was == "timer" && kind != "timer")
            json.remove("timer_seconds");
        if (was == "agents" && kind != "agents" && json.value("action").toString() == AgentsNext)
            json.remove("action");
        if (was == "agent" && kind != "agent" && json.value("action").toString() == AgentsAnswer)
            json.remove("action");
        // A timer's press is the timer: a folder it opened would be lost.
        if (kind == "timer" && !folderTarget(json).isEmpty())
            json.remove("action");
        // Nor does a timer take a hold: it resets on its own.
        if (kind == "timer") {
            json.remove("hold_command");
            json.remove("hold_action");
        }
        if (kind == "timer") {
            const int seconds = json.value("timer_seconds").toInt();
            if (seconds < MinTimerSeconds || seconds > MaxTimerSeconds)
                json.insert("timer_seconds", DefaultTimerSeconds);
        }
        // A key that does nothing yet jumps to the waiting agent.
        if (kind == "agents" && isKey(index) && json.value("command").toString().isEmpty()
            && json.value("action").toString().isEmpty())
            json.insert("action", AgentsNext);
    });
}

bool DeckModel::isTimerKey(int index) const
{
    const QJsonObject key = current(m_set, index);
    return key.value("live").toString() == "timer" && !covered(key) && drawsLive(index, "timer");
}

void DeckModel::setTimerSeconds(int index, int seconds)
{
    if (!isTimerKey(index))
        return;
    edit(index, [&](QJsonObject &json) {
        json.insert("timer_seconds", std::clamp(seconds, MinTimerSeconds, MaxTimerSeconds));
    });
}

bool DeckModel::isAgentKey(int index) const
{
    const QJsonObject entry = current(m_set, index);
    return entry.value("live").toString() == "agent" && !covered(entry) && drawsLive(index, "agent");
}

void DeckModel::setAgentSlot(int index, int slot)
{
    if (!isAgentKey(index))
        return;
    edit(index, [&](QJsonObject &json) {
        json.insert("agent_slot", std::clamp(slot, MinAgentSlot, MaxAgentSlot));
    });
}

void DeckModel::setAction(int index, const QString &kind, const QString &value)
{
    // The strip screens have no action yet.
    if (index >= PadLayout::GridCount && index < ScreenCount)
        return;
    if (!isScreen(index) && !isControl(index))
        return;
    if (kind == "agent" && !hasFeature("agent_jump_by_title"))
        return;
    // Answer agents works on an agent key's press only: elsewhere a dead key.
    if (kind == "action" && value == AgentsAnswer && !isAgentKey(index))
        return;
    edit(index, [&](QJsonObject &json) { putAction(json, kind, value); });
}

void DeckModel::applyAction(int index, const QVariantMap &entry)
{
    if (const int control = PadLayout::controlForStrip(index); control != -1)
        index = control;
    const QString kind = entry.value("kind").toString(), value = entry.value("value").toString();
    // A timer key runs no action: nothing dropped on it would show or run.
    if (isTimerKey(index))
        return;
    if (kind == "agent" && !hasFeature("agent_jump_by_title"))
        return;
    // Answer agents works on an agent key's press only: elsewhere a dead key.
    if (kind == "action" && value == AgentsAnswer && !isAgentKey(index))
        return;
    // "Open folder": a new folder behind the key (keys only).
    if (kind == "folder") {
        makeFolderWith(index, entry.value("icon").toString(), entry.value("color").toString());
        return;
    }
    const bool key = isScreen(index);
    if (!key && !isControl(index))
        return;
    const int strip = key ? -1 : PadLayout::stripForControl(index);
    // Only the round buttons label their strip; a knob turn is just an action.
    const bool labelsStrip = strip != -1 && index <= ControlBase + 2;
    QList<int> indices{index};
    if (labelsStrip)
        indices << strip;
    // An installed app brings its own icon, written into the set folder now
    // (the save keeps it, as it keeps pictures) when a face will show it;
    // without one the entry's built-in icon stands in.
    const bool takesFace = std::any_of(indices.cbegin(), indices.cend(), [this](int at) {
        return isScreen(at) && !covered(current(m_set, at));
    });
    QString iconImage;
    const QString desktopId = entry.value("desktopId").toString();
    if (m_apps && m_liveScreens && !desktopId.isEmpty() && takesFace) {
        iconImage = m_apps->exportIcon(desktopId, setPath());
        if (!iconImage.isEmpty())
            keepImages(QJsonObject{{"controls", QJsonArray{QJsonObject{{"icon_image", iconImage}}}}}, setPath());
    }
    editMany(indices, [&](int at, QJsonObject &json) {
        if (at == index)
            putAction(json, kind, value);
        if (!isScreen(at) || covered(json))
            return;
        put(json, "icon", entry.value("icon").toString());
        put(json, "icon_image", iconImage);
        put(json, "label", entry.value("title").toString());
        put(json, "color", entry.value("color").toString());
    });
}

void DeckModel::clearItem(int index)
{
    QList<int> indices{index};
    if (isControl(index)) {
        const int strip = PadLayout::stripForControl(index);
        if (index >= ControlBase + 2)
            indices = {ControlBase + 2, ControlBase + 3, ControlBase + 4};
        indices << strip;
    } else if (!isScreen(index)) {
        return;
    }
    editMany(indices, [](int, QJsonObject &json) {
        for (const char *field : Contents)
            json.remove(QLatin1String(field));
    });
}

// Tell the world what differs between `before` and the current set.
void DeckModel::announce(const QJsonObject &before)
{
    // The open folder went (an undo, a delete): back out to what is left.
    if (trimPath()) {
        refreshAll();
        return;
    }
    for (int index = 0; index < ScreenCount; ++index)
        if (current(before, index) != current(m_set, index)) {
            schedulePreview(index);
            emit itemChanged(index);
        }
    for (int index = ControlBase; index < ControlBase + ControlCount; ++index)
        if (current(before, index) != current(m_set, index))
            emit itemChanged(index);
    emit changed();
}

void DeckModel::step(QList<QJsonObject> &from, QList<QJsonObject> &to)
{
    if (from.isEmpty())
        return;
    const QJsonObject before = m_set;
    to.append(m_set);
    while (to.size() > MaxUndoSteps)
        to.removeFirst();
    m_set = from.takeLast();
    announce(before);
}

void DeckModel::pushUndo()
{
    m_undo.append(m_set);
    while (m_undo.size() > MaxUndoSteps)
        m_undo.removeFirst();
}

void DeckModel::undo() { step(m_undo, m_redo); }
void DeckModel::redo() { step(m_redo, m_undo); }

// One undo step back to what is saved: Ctrl+Z brings the edits back.
void DeckModel::revert()
{
    if (!dirty())
        return;
    pushUndo();
    m_redo.clear();
    const QJsonObject before = m_set;
    m_set = m_saved;
    announce(before);
}

void DeckModel::load(const QString &folder)
{
    ++m_showsInFlight;
    m_loadingFolder = folder;
    m_driver->showSet(folder);
}

// True when some key or control, on any page, holds a jump to an agent by
// title still missing its machine or its title ("agent:", "agent:vps:"):
// the service could not use it, so it is never written.
static bool hasHalfAgentJump(const QJsonValue &value)
{
    if (value.isArray()) {
        for (const QJsonValue &each : value.toArray())
            if (hasHalfAgentJump(each))
                return true;
        return false;
    }
    if (!value.isObject())
        return false;
    const QJsonObject object = value.toObject();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if ((it.key() == QLatin1String("action") || it.key() == QLatin1String("hold_action")) && it->isString()) {
            const QString action = it->toString();
            if (!action.startsWith(AgentPrefix))
                continue;
            const QString rest = action.mid(AgentPrefix.size());
            if (rest.section(':', 0, 0).trimmed().isEmpty() || rest.section(':', 1).trimmed().isEmpty())
                return true;
        } else if (hasHalfAgentJump(it.value())) {
            return true;
        }
    }
    return false;
}

bool DeckModel::blockedByHalfAgentJump()
{
    if (!hasHalfAgentJump(m_set))
        return false;
    emit failed(QStringLiteral("write"),
                tr("A “Jump to agent by title” needs both a machine and a title. Fill in both, then save again."));
    return true;
}

void DeckModel::save()
{
    if (m_folder.isEmpty())
        return;
    // One write at a time: the driver's replies carry no request id. A save
    // asked for meanwhile runs once this one lands, with the newest edits.
    if (m_saving) {
        m_saveQueued = true;
        return;
    }
    // Never written half-filled: the edits stay and the window says why.
    if (blockedByHalfAgentJump())
        return;
    // Changed or deleted elsewhere since Berth read or wrote it: ask.
    const QString change = m_fileStamp.changeTo(SetFileStamp::of(setFilePath()));
    if (!change.isEmpty()) {
        emit saveConflict(change);
        return;
    }
    startSave();
}

void DeckModel::resolveConflict(const QString &choice)
{
    if (m_folder.isEmpty())
        return;
    if (choice == QLatin1String("reload")) {
        load(m_folder);
    } else if (choice == QLatin1String("overwrite")) {
        // A deleted set cannot be written over: the service refuses a set
        // without its set.yaml, and nothing may be made in its folder
        // before it exists again. Asked again: the answer is Save as.
        if (!SetFileStamp::of(setFilePath()).exists()) {
            emit saveConflict(QStringLiteral("deleted"));
            return;
        }
        // The file as it is now is what the user chose to write over; an
        // edit landing after this is asked about again.
        m_fileStamp = SetFileStamp::of(setFilePath());
        if (m_saving)
            m_saveQueued = true;
        else if (!blockedByHalfAgentJump())
            startSave();
    }
}

bool DeckModel::readingImages() const { return m_keeper.busy(); }

QString DeckModel::setFilePath() const
{
    const QString dir = setPath();
    return dir.isEmpty() ? QString() : QDir(dir).filePath(QStringLiteral("set.yaml"));
}

void DeckModel::startSave()
{
    m_saving = true;
    m_savingSnapshot = m_set;
    const int token = ++m_saveToken;
    const QString folder = m_folder;
    // The service prunes pictures the written set does not name, and a copy
    // (Save as) holds only what the saved set named: put back what is
    // missing, in the background, once every read asked for is done. The
    // write waits for it.
    keepImages(m_set, setPath());
    m_keeper.restoreThen(imagePaths(m_set), setPath(), [this, token, folder] {
        // A load (another set, or this one read again) came in between.
        if (!m_saving || token != m_saveToken || folder != m_folder)
            return;
        // Checked again right before writing: the set may have been changed
        // elsewhere while the pictures were being put back.
        const QString change = m_fileStamp.changeTo(SetFileStamp::of(setFilePath()));
        if (!change.isEmpty()) {
            m_saving = false;
            m_saveQueued = false;
            emit saveConflict(change);
            return;
        }
        m_driver->writeSet(folder, m_savingSnapshot);
    });
}

void DeckModel::keepImages(const QJsonObject &set, const QString &dir)
{
    m_keeper.keep(imagePaths(set), dir);
}

bool DeckModel::saveTo(const QString &folder, const QString &name)
{
    if (m_saving || folder.isEmpty())
        return false;
    // The pictures the edits use live in the old folder until now.
    keepImages(m_set, setPath());
    // The copy keeps its new name, also when an undo steps back past this point.
    auto rename = [&name](QJsonObject &set) {
        QJsonObject settings = set.value("settings").toObject();
        settings.insert("name", name);
        set.insert("settings", settings);
    };
    rename(m_set);
    for (QJsonObject &set : m_undo)
        rename(set);
    for (QJsonObject &set : m_redo)
        rename(set);
    m_folder = folder;
    // The new folder was just made from this set by Berth: its file is the
    // base, not a change made elsewhere.
    m_fileStamp = SetFileStamp::of(setFilePath());
    emit changed();
    save();
    return true;
}

void DeckModel::onFinished(const QString &op, const QJsonValue &result)
{
    if (op == "show" && m_showsInFlight > 0) {
        // Overlapping loads cannot be told apart; only the last reply counts.
        if (--m_showsInFlight > 0)
            return;
        const QJsonObject set = result.toObject();
        if (set.isEmpty())
            return;
        // Another set starts on its main page; the same one, read again,
        // stays in the folder open, while it has it.
        if (m_loadingFolder != m_folder)
            m_path.clear();
        m_folder = m_loadingFolder;
        m_saved = set;
        m_saving = false;
        m_saveQueued = false;
        // A write still waiting for its pictures is for what came before.
        ++m_saveToken;
        // What a later save compares the file with.
        m_fileStamp = SetFileStamp::of(setFilePath());
        // The pictures kept belong to the set shown before (and its undo,
        // now gone): a copy here must never pick up another set's picture
        // under the same path.
        m_keeper.clear();
        keepImages(set, setPath());
        m_set = set;
        m_undo.clear();
        m_redo.clear();
        trimPath();
        // Everything is new: refresh every screen, not just the differences.
        refreshAll();
    } else if (op == "write" && m_saving) {
        m_saving = false;
        m_saved = m_savingSnapshot;
        // Berth's own write: the file as it is now is the new base.
        m_fileStamp = SetFileStamp::of(setFilePath());
        const bool queued = m_saveQueued;
        m_saveQueued = false;
        for (int index = 0; index < ScreenCount; ++index)
            emit itemChanged(index);
        for (int index = ControlBase; index < ControlBase + ControlCount; ++index)
            emit itemChanged(index);
        emit changed();
        emit saved();
        // A save asked for meanwhile goes through the same check as any
        // other: a change made elsewhere since this write is asked about.
        if (queued && !m_saving && dirty())
            save();
    } else if (op == "renderKey") {
        if (m_rendersRunning > 0)
            --m_rendersRunning;
        startRenders();
        const QString path = result.toString();
        const auto found = m_pendingRenders.find(path);
        if (found == m_pendingRenders.end())
            return;
        const int index = found.value();
        m_pendingRenders.erase(found);
        if (m_latestPath.value(index) != path || current(m_set, index).isEmpty())
            return;
        m_previewUrl[index] = QUrl::fromLocalFile(path).toString();
        emit previewReady(index);
        emit itemChanged(index);
    }
}

void DeckModel::onFailed(const QString &op, const QString &message)
{
    // The driver already holds the message in lastError; here only the
    // bookkeeping. A failed save keeps every edit and mark.
    if (op == "show" && m_showsInFlight > 0)
        --m_showsInFlight;
    else if (op == "write") {
        // The queued save would fail the same way; the edits stay.
        m_saving = false;
        m_saveQueued = false;
    } else if (op == "renderKey") {
        if (m_rendersRunning > 0)
            --m_rendersRunning;
        startRenders();
    }
    emit failed(op, message);
}

void DeckModel::schedulePreview(int index)
{
    QTimer *&timer = m_timers[index];
    if (!timer) {
        timer = new QTimer(this);
        timer->setSingleShot(true);
        timer->setInterval(PreviewDebounceMs);
        connect(timer, &QTimer::timeout, this, [this, index] { renderPreview(index); });
    }
    timer->start();
}

void DeckModel::rerenderPreviews()
{
    // Every screen with a preview, and those whose first render is still
    // running, has a newest request.
    const QList<int> indices = m_latestPath.keys();
    for (int index : indices)
        schedulePreview(index);
}

void DeckModel::renderPreview(int index)
{
    // The back key is drawn by the window, not from the set.
    const QJsonObject key = isBackKey(index) ? QJsonObject() : current(m_set, index);
    if (key.isEmpty()) {
        m_previewUrl.remove(index);
        m_latestPath.remove(index);
        return;
    }
    if (!m_tmp.isValid())
        return;
    const QString path = m_tmp.filePath(
        QStringLiteral("preview-%1-%2.png").arg(index, 2, 10, QLatin1Char('0')).arg(++m_renderCounter));
    m_pendingRenders.insert(path, index);
    m_latestPath[index] = path;
    // An older service knows neither option (and draws neither field).
    const QString iconImage = m_liveScreens ? key.value("icon_image").toString() : QString();
    m_renderQueue.append({path, index, key, m_folder,
                          iconImage.isEmpty() || setPath().isEmpty() ? QString() : QDir(setPath()).filePath(iconImage),
                          // Only a kind the service draws there; a picture hides it anyway.
                          !covered(key) && drawsLive(index, key.value("live").toString())
                              ? key.value("live").toString() : QString()});
    startRenders();
}

void DeckModel::startRenders()
{
    while (m_rendersRunning < MaxRenders && !m_renderQueue.isEmpty()) {
        const RenderRequest request = m_renderQueue.takeFirst();
        // A newer request for the same screen replaced this one.
        if (m_latestPath.value(request.index) != request.path) {
            m_pendingRenders.remove(request.path);
            continue;
        }
        ++m_rendersRunning;
        m_driver->renderKey(request.key, request.folder, request.path, request.iconImage, request.live);
    }
}

bool DeckModel::moveItem(int from, int to)
{
    if (isBackKey(from) || isBackKey(to))
        return false;
    const QString kind = clipKind(from);
    if (kind.isEmpty() || kind != clipKind(to) || PadLayout::pairOf(from) == PadLayout::pairOf(to))
        return false;
    const QList<int> source = clipSlots(from), target = clipSlots(to);
    const int page = pageIn(m_set);
    QList<QJsonObject> carried, displaced;
    for (int i = 0; i < source.size(); ++i) {
        carried << itemAt(m_set, source[i], page);
        displaced << itemAt(m_set, target[i], page);
    }
    QJsonObject next = m_set;
    for (int i = 0; i < source.size(); ++i) {
        next = withItem(next, source[i], reidentified(displaced[i], source[i]), page);
        next = withItem(next, target[i], reidentified(carried[i], target[i]), page);
    }
    if (next == m_set)
        return false;
    commit(next);
    return true;
}

bool DeckModel::canCopy(int index) const
{
    if (clipKind(index).isEmpty() || isBackKey(index) || m_folder.isEmpty())
        return false;
    const int page = pageIn(m_set);
    const QList<int> places = clipSlots(index);
    return std::any_of(places.cbegin(), places.cend(),
                       [&](int at) { return reidentified(itemAt(m_set, at, page), at).size() > 1; });
}

bool DeckModel::copyItem(int index)
{
    if (!m_clipboard || !canCopy(index))
        return false;
    const QString kind = clipKind(index);
    const QList<int> places = clipSlots(index);
    const QStringList roles = clipRoles(kind);
    const int page = pageIn(m_set);
    QVariantMap entry;
    QHash<QString, QByteArray> pictures;
    for (int i = 0; i < places.size(); ++i) {
        QJsonObject json = itemAt(m_set, places[i], page);
        json.remove("position");
        json.remove("name");
        entry.insert(roles[i], json.toVariantMap());
        // The pictures as they are now: later edits to the files never
        // reach the paste.
        for (const char *field : PictureFields) {
            const QString path = json.value(QLatin1String(field)).toString();
            if (!plainPicture(path) || pictures.contains(path))
                continue;
            QFile file(QDir(setPath()).filePath(path));
            if (!setPath().isEmpty() && file.size() <= MaxKeptImageBytes && file.open(QIODevice::ReadOnly))
                pictures.insert(path, file.readAll());
            else if (m_keeper.contains(path))
                pictures.insert(path, m_keeper.bytes(path));
        }
    }
    m_clipboard->hold(kind, entry, m_folder, name().isEmpty() ? m_folder : name(),
                      m_path.isEmpty() ? QString() : m_path.last(), pictures);
    return true;
}

bool DeckModel::cutItem(int index)
{
    if (!copyItem(index))
        return false;
    // Everything goes, also fields Berth does not model: they are on the
    // clipboard now. A folder key's folder stays, without asking: a paste in
    // this set links it again, and one never pasted is like any folder no
    // key opens (kept on save; Clear on a key opening it asks as usual).
    editMany(clipSlots(index), [](int at, QJsonObject &json) { json = baseItem(at); }, false);
    return true;
}

QString DeckModel::pasteItem(int index)
{
    if (!m_clipboard || !m_clipboard->hasEntry() || m_folder.isEmpty() || isBackKey(index))
        return {};
    const QString kind = m_clipboard->kind();
    if (clipKind(index) != kind) {
        if (kind == "round")
            return tr("A button can only be pasted onto a button.");
        if (kind == "knob")
            return tr("The knob can only be pasted onto the knob.");
        return tr("A key can only be pasted onto a key.");
    }
    const bool otherSet = m_clipboard->sourceSet() != m_folder;
    QHash<QString, QByteArray> pictures = m_clipboard->pictures();
    QHash<QString, QString> placed;
    QStringList messages;
    auto say = [&messages](const QString &text) {
        if (!messages.contains(text))
            messages << text;
    };
    const QList<int> places = clipSlots(index);
    const QStringList roles = clipRoles(kind);
    const QVariantMap entry = m_clipboard->entry();
    const int page = pageIn(m_set);
    QJsonObject next = m_set;
    for (int i = 0; i < places.size(); ++i) {
        QJsonObject json = QJsonObject::fromVariantMap(entry.value(roles[i]).toMap());
        for (const char *field : PictureFields) {
            const QString path = json.value(QLatin1String(field)).toString();
            if (!plainPicture(path) || setPath().isEmpty())
                continue;
            if (otherSet && !pictures.contains(path) && !placed.contains(path)) {
                // Not taken at copy time (too big, or unreadable then): read
                // it from the set it came from now. An animation, named by
                // its own bytes, is only read now when bigger than a picture.
                const QString source = setPathOf(m_clipboard->sourceSet());
                QFile file(QDir(source).filePath(path));
                if (!source.isEmpty() && file.size() <= maxCarried(path) && file.open(QIODevice::ReadOnly))
                    pictures.insert(path, file.readAll());
            }
            const auto bytes = pictures.constFind(path);
            if (bytes == pictures.constEnd()) {
                // Another set has no such picture: the key goes without it
                // rather than naming a file that is not there.
                if (otherSet) {
                    json.remove(QLatin1String(field));
                    say(tr("A picture could not be copied; the key was pasted without it."));
                }
                continue;
            }
            if (!placed.contains(path)) {
                if (otherSet) {
                    const QString used = placePicture(path, *bytes);
                    if (!QFileInfo::exists(QDir(setPath()).filePath(used))) {
                        json.remove(QLatin1String(field));
                        say(tr("A picture could not be copied; the key was pasted without it."));
                        continue;
                    }
                    placed.insert(path, used);
                } else {
                    // The same set: the picture is its own; only put it back
                    // when it went meanwhile.
                    if (!QFileInfo::exists(QDir(setPath()).filePath(path)))
                        placePicture(path, *bytes);
                    placed.insert(path, path);
                }
            }
            json.insert(QLatin1String(field), placed.value(path));
        }
        // A folder lives in its own set: elsewhere the key goes without it.
        // In the same set it keeps opening it while that folder is there.
        for (const char *field : {"action", "hold_action"}) {
            const QString action = json.value(QLatin1String(field)).toString();
            if (!action.startsWith(FolderPrefix))
                continue;
            if (otherSet) {
                json.remove(QLatin1String(field));
                say(tr("The folder stays in %1; the key was pasted without it.").arg(m_clipboard->sourceName()));
            } else if (folderPage(m_set, action.mid(FolderPrefix.size()).trimmed()) < 0) {
                json.remove(QLatin1String(field));
                say(tr("The folder this key opened is gone; the key was pasted without it."));
            }
        }
        next = withItem(next, places[i], reidentified(json, places[i]), page);
    }
    commit(next);
    return messages.join(' ');
}

QString DeckModel::placePicture(const QString &path, const QByteArray &bytes)
{
    const QDir dir(setPath());
    const QFileInfo info(path);
    const QString folder = path.section('/', 0, 0), base = info.completeBaseName(), suffix = info.suffix();
    for (int n = 1; n < 1000; ++n) {
        const QString candidate = n == 1 ? path
            : QStringLiteral("%1/%2-%3%4").arg(folder, base).arg(n).arg(suffix.isEmpty() ? QString() : "." + suffix);
        const QString target = dir.filePath(candidate);
        if (QFileInfo::exists(target)) {
            QFile file(target);
            if (file.size() == bytes.size() && file.open(QIODevice::ReadOnly) && file.readAll() == bytes)
                return candidate;
            continue;
        }
        if (!dir.mkpath(folder))
            return path;
        QSaveFile file(target);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            return path;
        // A save puts this back if the service prunes it: an animation
        // only up to MaxKeptAnimationBytes (a bigger one is not held).
        if (bytes.size() <= (plainAnimation(candidate) ? MaxKeptAnimationBytes : MaxKeptImageBytes))
            m_keeper.insert(candidate, bytes);
        return candidate;
    }
    return path;
}
