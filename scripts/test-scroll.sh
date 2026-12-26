#!/usr/bin/env bash
# Real wheels arrive mixed with tiny pointer movements and fractional deltas.
# Neither may pull a highlight or a list back against the scroll direction.
set -euo pipefail
app=$(realpath "${1:-./build/workbench}")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir "$tmp/files"
touch "$tmp/files"/file-{001..300}
export WORKBENCH_CONFIG="$tmp/settings.json" SDL_AUDIO_DRIVER=dummy
export SDL_VIDEO_DRIVER=${SDL_VIDEO_DRIVER:-dummy}

run() { # name, jq check. The script comes from stdin.
    { printf 'cd %s\nwait\n' "$tmp/files"; cat; echo quit; } | "$app" --script - > "$tmp/out"
    if jq -es "$2" "$tmp/out" > /dev/null; then echo "ok   $1"
    else echo "FAIL $1"; jq -c '[.mode,.choice,(.choices|length),.panes[0].offset]' "$tmp/out"; failed=1; fi
}
# Enough places to overflow the popup.
jq -n '{places: [range(40) | {name: "Place \(.)", path: "/tmp/\(.)"}]}' > "$WORKBENCH_CONFIG"
failed=0
rising='[.[].choice] | . == sort and .[-1] > .[0]'
falling='[.[].choice] | . == (sort | reverse) and .[-1] < .[0]'

# At the default window size the palette rows start at y=104, 32 px apart.
jitter() { # delta, count
    for ((i = 0; i < $2; i++)); do
        printf 'wheel 500 250 %s\nstate\nmotion %d 250\nstate\n' "$1" $((500 + i % 2 + 1))
    done
}
run "palette down with pointer jitter" "$rising" < <(printf 'palette\nwait\nmotion 500 250\n'; jitter -1 12)
run "palette up with pointer jitter" "$falling" < <(printf 'palette\nwait\nmotion 500 250\nwheel 500 250 -15\n'; jitter 1 12)
run "palette stops at both ends" '.[0].choice > .[1].choice and .[1].choice < 10 and (.[0] | .choice >= (.choices|length) - 10)' < <(
    printf 'palette\nwait\n'; for _ in {1..90}; do echo 'wheel 500 250 -1'; done; echo state
    for _ in {1..90}; do echo 'wheel 500 250 1'; done; echo state)
run "fractional wheel adds up and ignores rebound" '.[1].choice == .[0].choice + 1 and .[2].choice == .[1].choice' < <(
    printf 'palette\nwait\nwheel 500 250 -1\nstate\n'; for _ in {1..4}; do echo 'wheel 500 250 -0.25'; done
    printf 'state\nwheel 500 250 0.1\nstate\n')
run "keyboard selection survives pointer jitter" '.[0].choice == 16 and .[1].choice == 16' < <(
    printf 'palette\nwait\nmotion 500 250\n'; for _ in {1..12}; do echo 'key Down'; done
    printf 'motion 501 250\nstate\nmotion 502 251\nstate\n')
run "hover still selects a new row" '.[1].choice == .[0].choice + 1' < <(
    printf 'palette\nwait\nmotion 500 250\nstate\nmotion 500 282\nstate\n')
run "places down with pointer jitter" "$rising" < <(
    printf 'places\nwait\nmotion 100 250\n'
    for i in {1..12}; do printf 'wheel 100 250 -1\nstate\nmotion %d 250\nstate\n' $((100 + i % 2 + 1)); done)
run "context menu wheel stops at its last row" "$rising" < <(
    printf 'select file-001\ncontext\nwait\nstate\n'; for _ in {1..15}; do printf 'wheel 1 700 -1\nstate\n'; done)
run "file list keeps its position while the selection is elsewhere" '.[0].panes[0].offset > 0 and .[0].panes[0].offset == .[1].panes[0].offset' < <(
    printf 'select file-010\nwait\nscroll 100\nwait\nstate\nsort name\nwait\nstate\n')
exit "$failed"
