#pragma once

#include <memory>

#include <QObject>

#include "actionlibrary.h"
#include "deckmodel.h"
#include "liveview.h"
#include "padinfo.h"
#include "setlist.h"

// The set the user picked, which is the window's "live" set: the pad's own pick
// when the service reports one, else the set on the pad. While an app rule
// has switched the pad the two differ, and the pick is what counts.
inline QString pickedSet(const LiveView &live)
{
    return live.pickedFolder().isEmpty() ? live.setFolder() : live.pickedFolder();
}

// How the window's objects talk to each other, in one place so the app and
// the offscreen harness wire them the same way.
inline void wireBerth(LiveView &live, DeckModel &deck, SetList &sets)
{
    // The list marks the picked set, not the one `current` names, nor the
    // one an app rule put on the pad.
    QObject::connect(&live, &LiveView::changed, &sets, [&live, &sets] { sets.setLiveFolder(pickedSet(live)); });

    // Open the live set once at start: the pad's own word when the service
    // reported one, else the list's live row once the list arrives.
    auto opened = std::make_shared<bool>(false);
    auto openLive = [&live, &deck, &sets, opened] {
        if (*opened)
            return;
        QString folder = pickedSet(live);
        for (int row = 0; folder.isEmpty() && row < sets.rowCount(); ++row) {
            const QModelIndex index = sets.index(row);
            if (sets.data(index, SetList::LiveRole).toBool())
                folder = sets.data(index, SetList::FolderRole).toString();
        }
        if (folder.isEmpty())
            return;
        *opened = true;
        deck.load(folder);
    };
    QObject::connect(&sets, &QAbstractItemModel::modelReset, &deck, openLive);
    QObject::connect(&live, &LiveView::changed, &deck, openLive);

    // The live set changed under the window (a set: key on the pad, or the
    // command line): when the open set was the live one and has no unsaved
    // edits, open the new live set too. Text typed and not applied yet is
    // applied first, so it counts as an edit and is not lost. An app rule
    // switching the pad changes no pick, so the open set always stays then.
    auto lastLive = std::make_shared<QString>(pickedSet(live));
    QObject::connect(&live, &LiveView::changed, &deck, [&live, &deck, lastLive] {
        const QString now = pickedSet(live);
        if (now == *lastLive)
            return;
        const QString before = *lastLive;
        *lastLive = now;
        if (now.isEmpty() || before.isEmpty() || deck.folder() != before)
            return;
        emit deck.commitRequested();
        if (!deck.dirty())
            deck.load(now);
    });

    sets.setLiveFolder(pickedSet(live));
    sets.refresh();
    openLive();
}

// The library offers the service's built-in actions only where it has them.
inline void wireFeatures(DeckModel &deck, ActionLibrary &library)
{
    library.setFeatures(deck.features());
    QObject::connect(&deck, &DeckModel::featuresChanged, &library,
                     [&deck, &library] { library.setFeatures(deck.features()); });
}

// About this pad believes state.json only while the service runs. Until the
// first is-active check answers, what `info` says stands.
inline void wirePadInfo(LiveView &live, PadInfo &info)
{
    auto follow = [&live, &info] { info.setServiceRunning(!live.checked() || live.serviceRunning()); };
    QObject::connect(&live, &LiveView::changed, &info, follow);
    follow();
}
