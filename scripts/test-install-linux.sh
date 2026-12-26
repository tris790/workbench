#!/usr/bin/env bash
# Run after make. Exercise only disposable per-user registrations.
set -euo pipefail
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
export HOME="$tmp/test user" XDG_DATA_HOME="$tmp/data" XDG_CONFIG_HOME="$tmp/config"
unset WORKBENCH_CONFIG
# Observe refresh requests without reaching the real desktop session.
mkdir "$tmp/bin"
cat > "$tmp/bin/gdbus" <<'EOF'
#!/usr/bin/env bash
echo "$*" >> "$XDG_DATA_HOME/refresh"
EOF
chmod +x "$tmp/bin/gdbus"
export PATH="$tmp/bin:$PATH" XDG_CURRENT_DESKTOP=KDE DBUS_SESSION_BUS_ADDRESS="unix:path=$tmp/bus"
old="$HOME/.local/share"
bus=org.freedesktop.impl.portal.desktop.workbench
portal="$XDG_DATA_HOME/xdg-desktop-portal/portals/workbench.portal"
service="$XDG_DATA_HOME/dbus-1/services/$bus.service"
prefs="$XDG_CONFIG_HOME/xdg-desktop-portal/portals.conf"
config="$XDG_CONFIG_HOME/workbench2/config.json"
mkdir -p "$old/applications" "$old/icons" "$(dirname "$portal")" "$(dirname "$service")" "$(dirname "$prefs")"
printf 'Icon=workbench_icon\nComment=A modern development workbench and file manager\n' > "$old/applications/workbench.desktop"
touch "$old/icons/workbench_icon.png"
echo "DBusName=$bus" > "$portal"
printf 'Name=%s\nExec=/old/build/wb --portal\n' "$bus" > "$service"
printf '[preferred]\ndefault=kde\norg.freedesktop.impl.portal.FileChooser=workbench\n' > "$prefs"
bash scripts/install-linux.sh build ''
[[ ! -e $old/applications/workbench.desktop && ! -e $old/icons/workbench_icon.png ]]
[[ ! -e $portal && ! -e $service && $(cat "$prefs") == $'[preferred]\ndefault=kde' ]]
[[ -x $HOME/.local/bin/workbench2 ]]
cmp config.example.json "$config"
id=io.github.tris790.workbench2
cmp "assets/packaging/$id.svg" "$XDG_DATA_HOME/icons/hicolor/scalable/apps/$id.svg"
desktop-file-validate "$XDG_DATA_HOME/applications/$id.desktop"
grep -Fxq "Icon=$id" "$XDG_DATA_HOME/applications/$id.desktop"
echo '{"layout":1}' > "$config"
echo 'Name=Other Workbench' > "$old/applications/workbench.desktop"
bash scripts/install-linux.sh build ''
[[ $(cat "$config") == '{"layout":1}' && -f $old/applications/workbench.desktop ]]
# Reinstall must clear a stale in-memory icon even if the SVG is already current.
refresh='emit --session --object-path /KIconLoader --signal org.kde.KIconLoader.iconChanged 0'
printf '%s\n' "$refresh" "$refresh" | cmp - "$XDG_DATA_HOME/refresh"
unset DBUS_SESSION_BUS_ADDRESS
rm "$XDG_DATA_HOME/refresh"

bin="$HOME/.local/bin/workbench2"
desktop="$XDG_DATA_HOME/applications/$id.desktop"
grep -Fxq "Exec=\"$bin\" %f" "$desktop"
[[ -L $bin && $bin -ef build/workbench ]]
# Replacing the executable and rebuilding after clean must keep both entry points live.
fixture="$tmp/linked build"
mkdir "$fixture"
cp build/config.example.json "$fixture/"
install -m755 /bin/true "$fixture/workbench"
bash scripts/install-linux.sh "$fixture" ''
[[ ! -e $XDG_DATA_HOME/refresh ]]
"$bin"
rm -r "$fixture"
mkdir "$fixture"
install -m755 /bin/false "$fixture/workbench"
[[ $bin -ef "$fixture/workbench" ]]
if "$bin"; then exit 1; fi
