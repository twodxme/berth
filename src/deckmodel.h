#pragma once

#include <functional>

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QObject>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariantMap>

#include "imagekeeper.h"
#include "setfilestamp.h"

class AppCatalog;
class Driver;
class KeyClipboard;

// The set being edited. Indices: 0-17 are screens (the key at that position of
// the page being edited), 100+i is the control PadLayout::Controls[i]. A
// missing key or control is "empty". The first page is the main one; every
// later page is a folder, opened by a key whose action is "folder:<name>".
// Editing happens on the current page (main until a folder is opened);
// every other page and every field this class does not model round-trips
// untouched on save. Inside a folder, position 0 is the back key the service
// draws: never selected or edited here; a strip screen the folder has no
// entry for shows (and edits) the main page's, as the pad shows it.
class DeckModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString folder READ folder NOTIFY changed)
    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(bool dirty READ dirty NOTIFY changed)
    // How many items (keys, strips, controls) differ from what is saved.
    Q_PROPERTY(int unsavedCount READ unsavedCount NOTIFY changed)
    Q_PROPERTY(int selected READ selected WRITE setSelected NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY changed)
    // Where the open set lives on disk, for importing pictures into it.
    Q_PROPERTY(QString setPath READ setPath NOTIFY changed)
    // The folders open for editing, outermost first: empty on the main page.
    Q_PROPERTY(QStringList folderPath READ folderPath NOTIFY changed)
    // The name the pad service gives the page being edited (its state.json
    // `page`): the open folder's, else the main page's.
    Q_PROPERTY(QString pageName READ pageName NOTIFY changed)
    // The pad's shape, from PadLayout, so the QML never repeats it.
    Q_PROPERTY(int gridColumns READ gridColumns CONSTANT)
    Q_PROPERTY(int gridCount READ gridCount CONSTANT)
    Q_PROPERTY(int stripCount READ stripCount CONSTANT)
    Q_PROPERTY(int controlCount READ controlCount CONSTANT)
    Q_PROPERTY(int controlBase READ controlBase CONSTANT)
    // `selected` when the pad itself is selected (its settings, not a set item).
    Q_PROPERTY(int padIndex READ padIndex CONSTANT)
    // The pad service draws live screens and app icons (icon_image). An
    // older one drops both fields when a set is written, so then Berth
    // offers neither. True until checkService() learns otherwise.
    Q_PROPERTY(bool liveScreens READ liveScreens NOTIFY liveScreensChanged)
    // What the pad service can do beyond that (Driver::features): Berth
    // offers each feature only when it is listed.
    Q_PROPERTY(QStringList features READ features NOTIFY featuresChanged)
    // What the knob's three moves do together: "volume", "screen", "pad"
    // (see setKnobPreset), or "custom" for anything else.
    Q_PROPERTY(QString knobPreset READ knobPreset NOTIFY changed)

public:
    explicit DeckModel(Driver *driver, QObject *parent = nullptr);

    // The streamdock root (the folder holding sets/); empty means
    // ~/.config/streamdock, the CLI's own default.
    void setSetsRoot(const QString &root);
    // Where an installed app's icon comes from when its library entry
    // (one with a `desktopId`) is applied; without it the key keeps the
    // entry's built-in icon only.
    void setAppCatalog(AppCatalog *apps) { m_apps = apps; }
    // Where copy, cut and paste keep what they took; without one they do
    // nothing. It outlives any set, so a paste can land in another one.
    void setClipboard(KeyClipboard *clipboard) { m_clipboard = clipboard; }

    bool liveScreens() const { return m_liveScreens; }
    QStringList features() const;
    Q_INVOKABLE bool hasFeature(const QString &name) const;
    // Ask the service once what it can do (its features, and whether it
    // draws live screens and app icons); later calls do nothing.
    void checkService();

    QString knobPreset() const;
    // One undo step: give the knob's three moves (knob_ccw, which is the
    // hand's turn right, then knob_cw and knob_press) a ready-made meaning:
    //   "volume": omarchy-audio-output-volume raise / lower / mute-toggle;
    //   "screen": omarchy-brightness-display +5% / 5%- / nothing;
    //   "pad":    action pad:brighter / pad:dimmer / nothing (only on a
    //             service listing "pad-actions").
    // Anything else ("custom" included) changes nothing.
    Q_INVOKABLE void setKnobPreset(const QString &preset);

    QString folder() const { return m_folder; }
    QString name() const;
    bool dirty() const { return m_set != m_saved; }
    int unsavedCount() const;
    int selected() const { return m_selected; }
    void setSelected(int index);
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    QString setPath() const;
    QStringList folderPath() const { return m_path; }
    QString pageName() const;
    int gridColumns() const;
    int gridCount() const;
    int stripCount() const;
    int controlCount() const;
    int controlBase() const;
    int padIndex() const;

    Q_INVOKABLE void load(const QString &folder);
    // A save while one is running queues one more, run when it lands.
    // When the set's file was changed or deleted elsewhere since Berth
    // last read or wrote it, nothing is written: saveConflict asks first.
    Q_INVOKABLE void save();
    // The answer to saveConflict: "reload" drops the edits and reads the
    // set again, "overwrite" writes them over a changed set, anything else
    // ("cancel") leaves everything as it is. A deleted set is not written
    // ("overwrite" asks again): the window saves the edits as a new set
    // (create, then saveTo) instead.
    Q_INVOKABLE void resolveConflict(const QString &choice);
    // Pictures and animations are still being read in the background.
    bool readingImages() const;
    // Save the edits into another (just created) set folder under `name` and
    // keep editing that one: "Save as" without losing what is not saved yet.
    // Refused (false) while another save is still running. Before every
    // write, any picture the set names that is missing from the target
    // folder's images/ is put back from what this model has seen.
    Q_INVOKABLE bool saveTo(const QString &folder, const QString &name);
    // Back to what is saved, as one undo step.
    Q_INVOKABLE void revert();
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();

    Q_INVOKABLE QVariantMap item(int index) const;
    Q_INVOKABLE bool isEdited(int index) const;
    // The whole face: `iconImage` is the set-relative picture drawn as the
    // icon (an app's icon), or "" for the built-in `icon` alone.
    Q_INVOKABLE void setFace(int index, const QString &icon, const QString &label, const QString &color,
                             const QString &iconImage = {});
    Q_INVOKABLE void setImage(int index, const QString &relativePath);
    // One undo step, on a service that lists "animation": the screen plays
    // `relativePath` ("animations/<file>" in the set folder; anything else
    // changes nothing). It wins over the picture and a live screen, which
    // go (with a timer's length and an agent's slot); the icon, title and
    // colour stay underneath as the still the pad shows until the frames are
    // ready. "" takes the animation off. setImage, setFace and a live screen
    // drop it; so does a clear.
    Q_INVOKABLE void setAnimation(int index, const QString &relativePath);
    // Where an edit is made: the open set and the folder page in it. A key
    // number means another key once either changes.
    Q_INVOKABLE QString editPlace() const;
    // setAnimation, but only while `place` (editPlace when it was chosen)
    // is still open; true when the key plays it then. `sourcePath`, the file
    // it was imported from, is remembered: a save can copy it again if the
    // service pruned it and it is too big to hold.
    Q_INVOKABLE bool setAnimationAt(const QString &place, int index, const QString &relativePath,
                                    const QString &sourcePath = {});
    // What a screen shows: `kind` is a live screen ("volume", "media",
    // "clock" or "system"; "timer" on a key, "agent", "agents" and
    // "agent_warnings" where the service lists them) drawn by the service
    // over its colour, or "" for its own face again (kept underneath meanwhile). A picture would hide a live
    // screen, so choosing one drops the picture. A timer starts at 25
    // minutes (timer_seconds 1500); a key that does nothing gets the jump to
    // the waiting agent (action agents:next) with agents. Leaving a timer
    // drops its length; leaving agents drops that jump if it is still the
    // press. Each is one undo step. Any other kind, an index without a
    // screen, or a live screen on a service without them (see liveScreens),
    // changes nothing.
    Q_INVOKABLE void setLive(int index, const QString &kind);
    // One undo step: a timer key's length, kept within 1 minute to 24 hours.
    // Anything but a timer key changes nothing.
    Q_INVOKABLE void setTimerSeconds(int index, int seconds);
    // One undo step: which agent an agent screen follows, kept within 1 to
    // 15. Choosing "agent" (see setLive) picks the lowest slot no other agent
    // screen in the set uses. Anything but an agent screen changes nothing.
    Q_INVOKABLE void setAgentSlot(int index, int slot);
    // One undo step: what `index` does when pressed. `kind` is "command"
    // (value: the command), "set" (a set folder), "action" (a built-in
    // service action), "agent" (value "<machine>:<title glob>", on a service
    // that lists "agent_jump_by_title") or "none". item() describes it back.
    Q_INVOKABLE void setAction(int index, const QString &kind, const QString &value);
    // What an item does when held, in the shape of item()'s action fields:
    // {action, command, target, other, machine, title}. The same forms as a
    // press.
    Q_INVOKABLE QVariantMap holdItem(int index) const;
    // A key (not a timer key or a folder's back key), a round button or the
    // knob press takes a hold, on a service that lists "hold".
    Q_INVOKABLE bool holds(int index) const;
    // One undo step, as setAction but for the hold. Kind "folder", an item
    // that takes no hold, or a service without the feature: nothing changes.
    Q_INVOKABLE void setHoldAction(int index, const QString &kind, const QString &value);
    // The library entry's action as the hold; the face stays. "Open folder"
    // is refused. A strip index means its round button.
    Q_INVOKABLE void applyHoldAction(int index, const QVariantMap &entry);
    // A timer key (see setLive) takes no library entry: nothing changes.
    // One undo step: give `index` the library entry's action ({title, icon,
    // color, kind, value}) and, where there is a screen (a key, or the strip
    // beside a round button or knob), its face too, unless it shows a picture.
    // A strip index means its paired control. An installed app's entry (with
    // `desktopId`) also puts the app's icon into the set folder, as the
    // face's icon_image, where the service draws app icons (liveScreens).
    Q_INVOKABLE void applyAction(int index, const QVariantMap &entry);
    // One undo step: empty a key or strip, or clear a control's action and
    // the strip it labels (the knob's three controls go together).
    Q_INVOKABLE void clearItem(int index);
    // One undo step: `from` and `to` trade everything they hold (every
    // field, also those Berth does not model), or `from` moves when `to` is
    // empty. Keys move among keys on the open page, a round button with its
    // strip screen to the other one (a strip index means its button).
    // Refused (false): different kinds, the same item, the knob, or a
    // folder's back key.
    Q_INVOKABLE bool moveItem(int from, int to);
    // Put the key, round button (with its strip screen) or knob (its three
    // moves and its strip screen) at `index` on the clipboard, with the
    // pictures it shows. Not an edit. False when it holds nothing, or there
    // is no clipboard.
    Q_INVOKABLE bool copyItem(int index);
    // copyItem would take something (the clipboard aside).
    Q_INVOKABLE bool canCopy(int index) const;
    // copyItem, then empty it whole, as one undo step.
    Q_INVOKABLE bool cutItem(int index);
    // One undo step: what the clipboard holds replaces the item at `index`,
    // which must be of the same kind. From another set, its pictures are
    // written into this set's folder (the same path when free or holding the
    // same bytes, else "name-2.ext", "name-3.ext", ...) and a folder key
    // loses its folder. Returns "" or a sentence for the banner saying what
    // was refused or left out.
    Q_INVOKABLE QString pasteItem(int index);
    // The index selecting `index` stores: see PadLayout::pairOf.
    Q_INVOKABLE int pairOf(int index) const;
    // Folders (only on a service listing "folders"). The folder page key
    // `keyIndex` opens, when that page exists, else "".
    Q_INVOKABLE QString folderOf(int keyIndex) const;
    // Edit the folder key `keyIndex` opens; closeFolder goes back up one
    // level and selects the key that opened it. Not an edit.
    Q_INVOKABLE void openFolder(int keyIndex);
    Q_INVOKABLE void closeFolder();
    // One undo step: a new, empty folder page named from the key's label
    // ("Folder" without one), made unique among all page names ("Apps 2"),
    // and the key opens it. A blank key gets a folder face. A key already
    // opening a folder keeps it. Returns the folder's name, or "" when
    // refused (not a key, the back key, or no "folders" service).
    Q_INVOKABLE QString makeFolder(int keyIndex);
    // One undo step: empty the key and delete its folder page, with every
    // folder only it led to. A key opening no folder just empties.
    Q_INVOKABLE void clearItemWithFolder(int keyIndex);
    // Any edit that would leave a folder page unreachable (its key cleared,
    // given another action, made a timer) is held back and asked about
    // with folderLossAsked. resolveFolderLoss(true) makes it, deleting
    // every folder it would strand, as one undo step; false drops it.
    Q_INVOKABLE void resolveFolderLoss(bool deleteFolder);
    // Draw again every screen that has a preview (the pad's key style
    // changed). Not an edit: nothing becomes unsaved.
    void rerenderPreviews();
    // The translated name of a control index (100+i), as the hand knows it.
    Q_INVOKABLE QString controlLabel(int index) const;

signals:
    void changed();
    void liveScreensChanged();
    void featuresChanged();
    void itemChanged(int index);
    void previewReady(int index);
    // A save reached the disk.
    void saved();
    // save() found the set's file "changed" or "deleted" elsewhere: answer
    // with resolveConflict.
    void saveConflict(const QString &kind);
    // A driver call failed; `op` is the Driver's op name. Edits are kept.
    void failed(const QString &op, const QString &message);
    // Before the set is swapped for another on its own (the live set changed
    // on the pad): whoever holds typed text not applied yet applies it now,
    // in the handler, so dirty() counts it.
    void commitRequested();
    // An edit to key `keyIndex` (-1 when it is not on the open page) would
    // strand the folder `folder`: answer with resolveFolderLoss.
    void folderLossAsked(int keyIndex, const QString &folder);

private:
    // The page being edited in `set` (by the open folder's name): 0 for
    // main, -1 when that folder is missing from `set`.
    int pageIn(const QJsonObject &set) const;
    // The item at `index` on the page being edited in `set`.
    QJsonObject current(const QJsonObject &set, int index) const;
    // The service draws live screen `kind` on screen `index`.
    bool drawsLive(int index, const QString &kind) const;
    // `index` is a key the service draws as a timer (no action of its own).
    bool isTimerKey(int index) const;
    // `index` shows an agent screen (live "agent", no picture over it).
    bool isAgentKey(int index) const;
    // Inside a folder, position 0 is the service's back key.
    bool isBackKey(int index) const { return !m_path.isEmpty() && index == 0; }
    // Drop open folders `m_set` no longer has; true when any went.
    bool trimPath();
    // The page changed (or the set did): every screen is new.
    void refreshAll();
    QString makeFolderWith(int keyIndex, const QString &icon, const QString &color);
    // `next` becomes the set, as one undo step. A folder key losing its
    // folder asks first, unless `askFolderLoss` is false (a cut: the key is
    // on the clipboard, and its folder stays for the paste).
    void commit(const QJsonObject &next, bool askFolderLoss = true);
    void edit(int index, const std::function<void(QJsonObject &)> &change);
    // Several items, one undo step.
    void editMany(const QList<int> &indices, const std::function<void(int, QJsonObject &)> &change,
                  bool askFolderLoss = true);
    // The folder of set `folder` under the sets root.
    QString setPathOf(const QString &folder) const;
    void step(QList<QJsonObject> &from, QList<QJsonObject> &to);
    void announce(const QJsonObject &before);
    void schedulePreview(int index);
    void renderPreview(int index);
    void startRenders();
    void startSave();
    // A jump to an agent missing its machine or title: says so (failed
    // "write") and returns true; nothing may be written then.
    bool blockedByHalfAgentJump();
    // The entry plays an animation (it names one, and the service plays them).
    bool plays(const QJsonObject &json) const;
    // A picture or a played animation hides the face and any live screen.
    bool covered(const QJsonObject &json) const;
    // Remember, read in the background, the bytes of every picture, app
    // icon and animation `set` names that exists in `dir` (an animation up
    // to 16 MiB).
    void keepImages(const QJsonObject &set, const QString &dir);
    // The open set's file (set.yaml), or "" without a set.
    QString setFilePath() const;
    // `m_set` becomes one more undo step back, the oldest going past the cap.
    void pushUndo();
    // Write `bytes` into the open set's folder at `path`, or the first
    // "name-N.ext" beside it that is free or already holds them; the path used.
    QString placePicture(const QString &path, const QByteArray &bytes);
    void onFinished(const QString &op, const QJsonValue &result);
    void onFailed(const QString &op, const QString &message);

    Driver *m_driver;
    AppCatalog *m_apps = nullptr;
    KeyClipboard *m_clipboard = nullptr;
    bool m_liveScreens = true;
    bool m_serviceAsked = false;
    QString m_folder, m_setsRoot;
    QJsonObject m_set, m_saved;
    // The open folders' page names, outermost first.
    QStringList m_path;
    QList<QJsonObject> m_undo, m_redo;
    // The edit waiting on folderLossAsked's answer, and the set it was made on.
    QJsonObject m_folderLoss, m_folderLossBase;
    int m_selected = -1;

    int m_showsInFlight = 0;
    QString m_loadingFolder;
    bool m_saving = false;
    // save() during a save: one more save once this one lands.
    bool m_saveQueued = false;
    QJsonObject m_savingSnapshot;
    // Which save the background restore before a write belongs to: a
    // load in between drops the write.
    int m_saveToken = 0;
    // The set's file as Berth last read or wrote it; a save that finds it
    // changed asks first (saveConflict).
    SetFileStamp m_fileStamp;
    // Pictures and animations the open set (and its undo) names, by their
    // set-relative path, so a save can put back what the service pruned;
    // also the file each animation was imported from this session (named
    // by its bytes, so that holds in any set and across loads).
    ImageKeeper m_keeper;

    QTemporaryDir m_tmp;
    int m_renderCounter = 0;
    QMap<int, QTimer *> m_timers;
    QMap<QString, int> m_pendingRenders;  // out path -> index
    QMap<int, QString> m_latestPath;      // index -> path of the newest request
    QMap<int, QString> m_previewUrl;      // index -> newest finished render
    // Renders waiting for a free slot (out path, index); at most
    // MaxRenders run at once.
    struct RenderRequest {
        QString path;
        int index;
        QJsonObject key;
        QString folder;
        QString iconImage;  // full path, or ""
        QString live;       // the live kind, or ""
    };
    QList<RenderRequest> m_renderQueue;
    int m_rendersRunning = 0;
};
