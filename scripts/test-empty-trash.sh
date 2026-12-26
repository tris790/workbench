#!/usr/bin/env bash
# Linux only. Never connect to the desktop's real trash service.
set -euo pipefail
[[ $(uname) == Linux ]]
app=$(realpath "${1:-./build/workbench}")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
export HOME="$tmp" XDG_DATA_HOME="$tmp/data" GIO_USE_VFS=local
export DBUS_SESSION_BUS_ADDRESS=unix:path="$tmp/no-bus"
export WORKBENCH_CONFIG="$tmp/settings.json" SDL_AUDIO_DRIVER=dummy SDL_VIDEO_DRIVER=${SDL_VIDEO_DRIVER:-dummy}
trash="$XDG_DATA_HOME/Trash"
mkdir -p "$trash/files/folder" "$trash/info" "$tmp/pane"
touch "$tmp/pane/keep" "$trash/files/folder/file" "$trash/info/folder.trashinfo"
ln -s "$tmp/pane" "$trash/files/link"
cd "$tmp/pane"
"$app" --script - <<ACTIONS > "$tmp/states"
wait
key F1
text empty trash
key Enter
state
key Escape
wait
state
quit
ACTIONS
jq -es '.[0].mode=="empty-trash" and .[1].mode==""' "$tmp/states"
test -f "$trash/files/folder/file"
"$app" --script - <<ACTIONS > "$tmp/states"
wait
empty-trash
confirm
wait
state
empty-trash
key Enter
wait
state
quit
ACTIONS
jq -es 'length==2 and all(.error=="" and .mode=="" and (.working|not))' "$tmp/states"
test -f "$tmp/pane/keep"
test -z "$(find "$trash/files" "$trash/info" -mindepth 1 -print -quit)"
