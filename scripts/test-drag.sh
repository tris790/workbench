#!/usr/bin/env bash
# Run after make. Exercise pointer dispatch and file jobs in a disposable two-pane layout.
set -euo pipefail
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
export WORKBENCH_CONFIG="$tmp/settings.json" SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy
mkdir -p "$tmp/from/Folder" "$tmp/to" "$tmp/cancel" "$tmp/saved"
printf 'nested\n' >"$tmp/from/Folder/data"
printf 'file\n' >"$tmp/from/Hello # ß.txt"
printf 'saved\n' >"$tmp/from/other"

"${1:-./build/workbench}" --script - <<ACTIONS
cd $tmp/from
focus 2
cd $tmp/cancel
focus 1
wait
select other
copy
all
toggle other
down 70 65
motion 820 160
key Escape
up 820 160
wait
down 10 65
motion 820 160
up 820 160
wait
focus 2
cd $tmp/to
focus 1
wait
all
toggle other
down 70 65
motion 820 66
up 820 66
wait
focus 2
cd $tmp/saved
wait
paste
wait
focus 1
all
click 70 65
down 70 65
motion 900 140
up 900 140
wait
quit
ACTIONS

[[ -z $(ls -A "$tmp/cancel") ]]
cmp "$tmp/from/Folder/data" "$tmp/to/Folder/data"
cmp "$tmp/from/Hello # ß.txt" "$tmp/to/Hello # ß.txt"
[[ ! -e "$tmp/to/other" ]]
cmp "$tmp/from/other" "$tmp/saved/other"
cmp "$tmp/from/Folder/data" "$tmp/saved/Folder/data"
[[ ! -e "$tmp/saved/Hello # ß.txt" ]]
