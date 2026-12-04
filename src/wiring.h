#pragma once

#include <memory>

#include <QObject>

#include "deckmodel.h"
#include "liveview.h"
#include "setlist.h"

// How the window's objects talk to each other, in one place so the app and
// the offscreen harness wire them the same way.
inline void wireBerth(LiveView &live, DeckModel &deck, SetList &sets)
{
    // The list marks the set the pad is showing, not the one `current` names.
    QObject::connect(&live, &LiveView::changed, &sets, [&live, &sets] { sets.setLiveFolder(live.setFolder()); });

    // Open the live set once at start: the pad's own word when the service
    // reported one, else the list's live row once the list arrives.
    auto opened = std::make_shared<bool>(false);
    auto openLive = [&live, &deck, &sets, opened] {
        if (*opened)
            return;
        QString folder = live.setFolder();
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
    // applied first, so it counts as an edit and is not lost.
    auto lastLive = std::make_shared<QString>(live.setFolder());
    QObject::connect(&live, &LiveView::changed, &deck, [&live, &deck, lastLive] {
        const QString now = live.setFolder();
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

    sets.setLiveFolder(live.setFolder());
    sets.refresh();
    openLive();
}
