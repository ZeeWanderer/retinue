#!/usr/bin/env bash
set -euo pipefail

client=$(realpath "$1")
session=$(mktemp -d)
trap 'rm -rf -- "$session"' EXIT
unset WAYLAND_DISPLAY WAYLAND_SOCKET DISPLAY SESSION_MANAGER XDG_ACTIVATION_TOKEN KDE_FULL_SESSION QT_QPA_PLATFORM
export HOME="$session" XDG_RUNTIME_DIR="$session"
export XDG_CONFIG_HOME="$session/config" XDG_CONFIG_DIRS="$session/system-config" XDG_CACHE_HOME="$session/cache"
export XDG_DATA_HOME="$session/data" XDG_STATE_HOME="$session/state"

for role in desktop overlay; do
    args=
    if [[ $role == overlay ]]; then args=' --overlay'; fi
    output=$(timeout 15s dbus-run-session -- kwin_wayland --virtual --width 960 --height 540 \
        --no-lockscreen --no-global-shortcuts --no-kactivities \
        --exit-with-session "\"$client\"$args")
    printf '%s\n' "$output"
    # KWin can exit successfully even when its session command failed.
    [[ $output == *"Wayland $role: 6 updates "*"remapped and revoked"* ]]
done
