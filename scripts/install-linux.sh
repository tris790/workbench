#!/usr/bin/env bash
set -euo pipefail
build=$1
prefix=${2:-"$HOME/.local"}
data="$prefix/share"
if [[ -z ${2:-} && ${XDG_DATA_HOME:-} == /* ]]; then data=$XDG_DATA_HOME; fi
config=${XDG_CONFIG_HOME:-}
[[ $config == /* ]] || config="$HOME/.config"
settings=${WORKBENCH_CONFIG:-"$config/workbench2/config.json"}
id=io.github.tris790.workbench2
app=$(realpath -- "$build")
bin="$prefix/bin/workbench2"
[[ $prefix == /* ]] || { echo "Use an absolute PREFIX" >&2; exit 1; }
install -d "$prefix/bin" "$data/applications" "$data/icons/hicolor/scalable/apps"
test -x "$app/workbench"
ln -sfnT "$app/workbench" "$bin"
install -m644 "assets/packaging/$id.svg" "$data/icons/hicolor/scalable/apps/"
touch "$data/icons/hicolor"
# Plasma keeps the old pixmap under the same icon name, even on reinstall.
# Notify KIconLoader's Desktop group before the launcher reloads the entry.
if [[ :${XDG_CURRENT_DESKTOP:-}: == *:KDE:* && -n ${DBUS_SESSION_BUS_ADDRESS:-} ]] && command -v gdbus >/dev/null; then
    gdbus emit --session --object-path /KIconLoader --signal org.kde.KIconLoader.iconChanged 0 ||
        echo "Could not refresh the KDE launcher icon in this session." >&2
fi
if [[ ! -e $settings && ! -L $settings ]]; then
    install -Dm600 "$app/config.example.json" "$settings"
fi

# Desktop files have both string escaping and Exec argument quoting.
exec_path=${bin//%/%%}
for char in '\' '"' '$' '`'; do exec_path=${exec_path//"$char"/\\"$char"}; done
exec_path=${exec_path//\\/\\\\}
while IFS= read -r line; do
    if [[ $line == Exec=* ]]; then printf 'Exec="%s" %%f\n' "$exec_path"
    else printf '%s\n' "$line"; fi
done < "assets/packaging/$id.desktop" > "$data/applications/$id.desktop"

# The old app ran directly from its checkout and self-installed into ~/.local.
if [[ -z ${2:-} || $prefix == "$HOME/.local" ]]; then
    legacy="$HOME/.local/share/applications/workbench.desktop"
    if [[ -f $legacy ]] && grep -Fxq 'Icon=workbench_icon' "$legacy" &&
        grep -Fxq 'Comment=A modern development workbench and file manager' "$legacy"; then
        rm -f -- "$legacy" "$HOME/.local/share/icons/workbench_icon.png"
        echo "Removed legacy Workbench launcher and icon"
    fi
    bus=org.freedesktop.impl.portal.desktop.workbench
    portal="$data/xdg-desktop-portal/portals/workbench.portal"
    service="$data/dbus-1/services/$bus.service"
    prefs="$config/xdg-desktop-portal/portals.conf"
    if [[ -f $portal && -f $service ]] && grep -Fxq "DBusName=$bus" "$portal" &&
        grep -Fxq "Name=$bus" "$service" && grep -Eq '^Exec=.+ --portal$' "$service"; then
        if [[ -f $prefs ]] && grep -Fxq 'org.freedesktop.impl.portal.FileChooser=workbench' "$prefs"; then
            # An empty override would still mask the desktop's portal defaults.
            if [[ ! -L $prefs && $(cat "$prefs") == $'[preferred]\norg.freedesktop.impl.portal.FileChooser=workbench' ]]; then
                rm -- "$prefs"
            else
                sed -i --follow-symlinks '/^org\.freedesktop\.impl\.portal\.FileChooser=workbench$/d' "$prefs"
            fi
        fi
        rm -f -- "$portal" "$service"
        echo "Removed legacy file chooser registration. Sign out and back in to refresh portals."
    fi
fi
echo "Installed Workbench at $bin"
echo "Settings in $settings"
