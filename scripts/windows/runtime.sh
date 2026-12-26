#!/usr/bin/env bash
# Make a personal installation that can start without the toolchain on PATH.
set -euo pipefail
build=${1:?Expected the Windows build directory}
prefix=${MINGW_PREFIX:-/ucrt64}
[[ -d "$prefix/bin" ]] || { echo "Missing UCRT64 runtime under $prefix" >&2; exit 1; }
if [[ ${2:-} == runtime ]]; then
    destination="$build"
else
    stage=$(mktemp -d "$build/package.XXXXXXXX")
    trap 'rm -rf -- "$stage"' EXIT
    destination="$stage/Workbench"
    mkdir -p "$destination"
    cp -R "$build/workbench.exe" "$build/workbench2.exe" "$build/assets" "$build/config.example.json" docs/windows.md "$destination/"
    llvm-strip "$destination/workbench.exe" "$destination/workbench2.exe"
fi

# Walk the PE import tables. Resolve only from the selected SDK. Never copy
# system files or libraries from the working directory or arbitrary PATH.
declare -A seen=() libraries=()
for path in "$prefix"/bin/*.[dD][lL][lL]; do
    name=${path##*/}
    libraries[${name,,}]=$path
done
queue=("$build/workbench.exe" "$build/workbench2.exe")
for ((i=0; i<${#queue[@]}; ++i)); do
    imports=$(llvm-readobj --coff-imports "${queue[i]}" | awk '$1 == "Name:" {sub(/\r$/, "", $2); print $2}')
    while IFS= read -r name; do
        [[ $name =~ ^[a-zA-Z0-9_+.-]+\.[dD][lL][lL]$ ]] || continue
        key=${name,,}
        [[ -z ${seen[$key]:-} ]] || continue
        seen[$key]=1
        file=${libraries[$key]:-}
        if [[ -n $file ]]; then
            cp -u "$file" "$destination/"
            queue+=("$file")
        elif [[ $key == msys-*.dll || $key == cygwin1.dll ]]; then
            echo "Unexpected POSIX runtime $name imported by ${queue[i]}" >&2
            exit 1
        elif [[ -n ${WINDIR:-} && ! -f "$WINDIR/System32/$name" && $key != api-ms-* && $key != ext-ms-* ]]; then
            echo "Missing dependency $name imported by ${queue[i]}" >&2
            exit 1
        fi
    done <<<"$imports"
done
if [[ ${2:-} == runtime ]]; then exit 0; fi
if [[ ${MSYSTEM:-} == UCRT64 ]]; then
    mkdir -p "$destination/licenses"
    packages=$(pacman -Qoq "${queue[@]:2}" | sort -u)
    pacman -Q $packages >"$destination/licenses/Packages.txt"
    pacman -Qlq $packages | while IFS= read -r path; do
        if [[ $path == "$prefix/share/licenses/"* && -f $path ]]; then
            out="$destination/licenses/${path#"$prefix/share/licenses/"}"
            mkdir -p "$(dirname "$out")"
            cp "$path" "$out"
        fi
    done
elif [[ -d "$prefix/share/licenses" ]]; then
    cp -R "$prefix/share/licenses" "$destination/licenses"
fi
(cd "$destination" && find . -type f -print0 | sort -z | xargs -0 sha256sum >../SHA256SUMS)
mv "$stage/SHA256SUMS" "$destination/"
cp scripts/windows/{package,install}.ps1 "$destination/"
cp scripts/windows/package.cmd "$destination/install.cmd"
(cd "$stage" && zip -qr workbench-windows-x64.zip Workbench)
mv "$stage/workbench-windows-x64.zip" "$build/"
echo "Bundled $((${#queue[@]} - 2)) runtime libraries in $build/workbench-windows-x64.zip"
