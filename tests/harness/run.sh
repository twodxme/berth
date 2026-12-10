#!/bin/sh
# Builds the offscreen harness and runs scenarios against the real Main.qml.
# Build output and each scenario's scratch folders live in
# ~/.cache/claude-builds/berth-harness (or $BERTH_HARNESS_BUILD); screenshots
# go to tests/harness/shots/.
# Usage: tests/harness/run.sh [scenario...]   (default: all)
H="$(cd "$(dirname "$0")" && pwd)"
B="${BERTH_HARNESS_BUILD:-$HOME/.cache/claude-builds/berth-harness}"
# A failed build stops the run, so a stale binary never runs.
mkdir -p "$B" && cd "$B" && qmake6 "$H/harness.pro" >/dev/null || exit 1
if ! make -j"$(nproc)" >"$B/build.log" 2>&1; then
    grep -E "error|warning:" "$B/build.log" || tail -n 20 "$B/build.log"
    echo "BUILD FAILED"
    exit 1
fi
grep -E "warning:" "$B/build.log"
failed=0
set -- ${@:-a b c d e f g h i j k l m n o p q r s t v de de-d de-e de-min pad pad-key pad-knob pad-drop knob-burst pad-small \
    pad-select pad-brightness pad-style pad-follow pad-tooold pad-keys pad-stopped de-pad-small \
    pad-away pad-night pad-desktop de-pad-desktop rules-add rules-remove rules-refused rules-missing live-by-app pad-small-more de-pad-small-more \
    status-live status-notlive status-stopped status-unplugged status-asleep status-tooold \
    toolbar-long-name set-menu-open error-banner library library-search library-drag-drop library-enter \
    inspector-empty inspector-key-icon inspector-key-picture inspector-knob inspector-button inspector-row-drop \
    inspector-icon-keys inspector-revert apps-library apps-noicon icon-picker-apps de-icon-picker-apps inspector-follow-live pill-startup pill-noset \
    key-live key-live-off key-live-small key-live-oldservice key-timer key-agents key-timer-small key-agent key-agent-small strip-agent strip-agent-small key-agent-old-service key-shows-warnings de-key-shows-warnings key-shows-warnings-old-service key-animation de-key-animation key-animation-video key-animation-big key-animation-old-service knob-preset knob-preset-small folder-make folder-edit folder-small \
    about-pad about-pad-small about-pad-old about-pad-stopped about-berth de-about-berth-small about-berth-missing about-berth-tooold \
    keys-nav keys-delete keys-esc keys-slash shortcuts key-drag-swap key-copy-paste key-paste-other-set key-context-menu de-shortcuts-small \
    key-hold key-hold-command key-hold-timer-hidden key-hold-old-service control-hold-knob-press key-hold-small control-hold-small no-sets no-sets-small \
    first-start-missing de-first-start-missing first-start-tooold de-first-start-tooold status-missing banners-many de-banners-many \
    blocked-keys set-shortcuts save-conflict save-conflict-deleted de-save-conflict-small pad-knob-reverse pad-knob-reverse-old key-agent-jump de-key-agent-jump key-agent-jump-old-service answer-agents-action de-answer-agents-action-small answer-agents-old-service screenshot}
for s in "$@"; do
    echo "=== $s"
    QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=rhi QSG_RENDER_LOOP=basic QT_FORCE_STDERR_LOGGING=1 \
        timeout 60 "$B/harness" "$s" "$H/shots" >"$B/$s.log" 2>&1
    code=$?
    grep -v "^\[debug\]" "$B/$s.log"
    echo "exit $code"
    [ "$code" -eq 0 ] || failed=1
done
exit $failed
