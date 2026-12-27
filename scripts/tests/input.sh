#!/usr/bin/env bash
set -euo pipefail

client=$(realpath "$1")
session=$(mktemp -d)
trap 'rm -rf -- "$session"' EXIT
unset WAYLAND_DISPLAY WAYLAND_SOCKET DISPLAY SESSION_MANAGER XDG_ACTIVATION_TOKEN KDE_FULL_SESSION QT_QPA_PLATFORM
export HOME="$session" XDG_RUNTIME_DIR="$session"
export XDG_CONFIG_HOME="$session/config" XDG_CONFIG_DIRS="$session/system-config" XDG_CACHE_HOME="$session/cache"
export XDG_DATA_HOME="$session/data" XDG_STATE_HOME="$session/state"

# Register the test driver only for this isolated KWin instance.
install -Dm644 "$client.desktop" "$XDG_DATA_HOME/applications/interaction-check.desktop"
timeout 20s dbus-run-session -- kwin_wayland --virtual --socket retinue-interaction-test \
    --no-lockscreen --no-global-shortcuts --no-kactivities --width 960 --height 540 \
    --exit-with-session "\"$client\"" | tee "$session/result"
grep -qx verified "$session/result"
