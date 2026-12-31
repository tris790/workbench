#!/usr/bin/env bash
# Launched apps must not stay in Workbench's systemd unit. Task managers would
# count their memory and CPU, and those of their children, as Workbench.
# Uses fake windowless apps. Needs jq and a systemd user session.
set -euo pipefail
app=$(realpath "${1:-./build/workbench}")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir -p "$tmp/bin" "$tmp/files" "$tmp/data/applications" "$tmp/config"
export WORKBENCH_CONFIG="$tmp/settings.json" SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy
export XDG_DATA_HOME="$tmp/data" XDG_CONFIG_HOME="$tmp/config" TERMINAL=foot PATH="$tmp/bin:$PATH" LAUNCH_TEST="$tmp"
# Record where a child started right away ends up, like the program behind a wrapper.
for name in foot tool opener; do
    cat > "$tmp/bin/$name" <<'APP'
#!/usr/bin/env bash
out="$LAUNCH_TEST/${0##*/}"
(sleep 1; read -r unit < /proc/self/cgroup; echo "$unit" > "$out")
:
APP
    chmod +x "$tmp/bin/$name"
done
printf '[Desktop Entry]\nType=Application\nName=Opener\nExec=%s %%f\nMimeType=text/plain;\n' "$tmp/bin/opener" \
    > "$tmp/data/applications/org.example.open-er.desktop"
printf '[Default Applications]\ntext/plain=org.example.open-er.desktop\n' > "$tmp/config/mimeapps.list"
echo text > "$tmp/files/note.txt"
jq -n --arg exe "$tmp/bin/tool" '{quickActions: [{name: "Terminal", command: "terminal"}, {name: "Tool", executable: $exe, arguments: ["{path}"]}]}' > "$WORKBENCH_CONFIG"
printf 'cd %s\nwait\nselect note.txt\nterminal\nquick 1\nopen\nwait 2500\nstate\nquit\n' "$tmp/files" |
    "$app" --script - > "$tmp/out" || { jq -c .error "$tmp/out"; exit 1; }
failed=0
check() { # recorded file, application ID in the unit name
    if grep -qE "/app\.slice/app-workbench2-$2-[0-9]+\.scope$" "$tmp/$1" 2> /dev/null; then echo "ok   $1"
    else echo "FAIL $1: $(cat "$tmp/$1" 2>&1)"; failed=1; fi
}
check foot '[A-Za-z0-9_.\\]+'
check tool tool
# The terminal and editor settings, with extra arguments and with placeholders.
cat > "$tmp/bin/record" <<'APP'
#!/usr/bin/env bash
{ printf '%s|' "${PWD}" "$@"; echo; } >> "$LAUNCH_TEST/args"
APP
chmod +x "$tmp/bin/record"
ln -s record "$tmp/bin/kitty"
run() { # config, action
    jq -n "$1" > "$WORKBENCH_CONFIG"
    printf 'cd %s\nwait\nselect note.txt\n%s\nwait\nwait 500\nquit\n' "$tmp/files" "$2" | "$app" --script - > "$tmp/out"
}
run '{terminal: "kitty", terminalArguments: ["--title", "a b"]}' terminal
run '{terminal: "record", terminalArguments: ["-x"]}' terminal
run '{terminal: "record", terminalArguments: ["--in={path}"]}' terminal
run '{editor: "record", editorArguments: ["--new"]}' edit-file
run '{editor: "record", editorArguments: ["{path}", "--wait"]}' edit-file
run '{editor: "record", editorArguments: ["--new"]}' config
files="$tmp/files" here=$PWD
if diff - "$tmp/args" <<EXPECTED
$files|--directory|$files|--title|a b|
$files|-x|
$files|--in=$files|
$here|--new|$files/note.txt|
$here|$files/note.txt|--wait|
$here|--new|$WORKBENCH_CONFIG|
EXPECTED
then echo "ok   terminal and editor arguments"; else echo "FAIL terminal and editor arguments"; failed=1; fi
check opener 'org\.example\.open\\x2der'
exit "$failed"
