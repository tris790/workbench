#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
case ${MSYSTEM:-$(uname -s)} in
    UCRT64)
        deps=(make git unzip mingw-w64-ucrt-x86_64-{clang,lld,llvm-tools,pkgconf,sdl3,sdl3-ttf,ffmpeg,poppler,pango,libarchive,librsvg})
        pacman -T "${deps[@]}" >/dev/null || pacman -Sy --needed --noconfirm "${deps[@]}"
        platform=windows-x86_64
        export PATH="$PATH:$(cygpath -u "$LOCALAPPDATA")/Programs/Blood/bin"
        ;;
    Linux)
        platform=linux-$(uname -m)
        modules=(sdl3 sdl3-ttf libavcodec libavformat libavutil libswresample libswscale poppler-glib cairo pangocairo gio-unix-2.0 libarchive wayland-client xcb)
        ready() {
            local tool
            for tool in clang make curl pkg-config; do command -v "$tool" >/dev/null || return 1; done
                pkg-config --exists 'sdl3 >= 3.4' "${modules[@]}"
        }
        if ! ready; then
            if command -v pacman >/dev/null; then
                sudo pacman -S --needed clang make pkgconf sdl3 sdl3_ttf ffmpeg poppler-glib cairo pango glib2 libarchive librsvg wayland libxcb curl
            elif command -v apt-get >/dev/null; then
                sudo apt-get update
                sudo apt-get install clang make curl pkg-config libsdl3-dev libsdl3-ttf-dev libavcodec-dev libavformat-dev \
                    libavutil-dev libswresample-dev libswscale-dev libpoppler-glib-dev libcairo2-dev libpango1.0-dev libglib2.0-dev libarchive-dev librsvg2-dev libwayland-dev libxcb1-dev
            elif command -v dnf >/dev/null; then
                deps=(clang make curl pkgconf-pkg-config)
                for module in "${modules[@]}" librsvg-2.0; do deps+=("pkgconfig($module)"); done
                sudo dnf install "${deps[@]}"
            fi
        fi
        if ! ready; then
            echo 'Install the Linux build dependencies listed in README.md.' >&2
            exit 1
        fi
        ;;
    *) echo 'Run from Linux or MSYS2 UCRT64.' >&2; exit 1 ;;
esac

# Keep the pinned compiler local to this checkout.
if [[ $(blood --version 2>/dev/null || true) != 'blood 0.0.23 '* ]]; then
    case $platform in
        linux-x86_64) hash=22bc7b4896607dfc0d69dab91db54416b94367b81646e77d12054f682866ec9a ;;
        linux-aarch64|linux-arm64) platform=linux-arm64; hash=d91624e00ac7560d213b17b6e0e44bd147710971a15a4fbd6985bf6efb506d7e ;;
        windows-x86_64) hash=5db3eb5c56217271f373b0000e5e6f8943a2eb22bf043af9d9da8aa95a2869dc ;;
        *) echo "Install Blood 0.0.23 for $platform" >&2; exit 1 ;;
    esac
    dir="$PWD/build-tools/blood-0.0.23-$platform"
    if [[ ! -d $dir ]]; then
        mkdir -p build-tools
        tmp=$(mktemp -d build-tools/download.XXXXXXXX)
        trap 'rm -rf -- "$tmp"' EXIT
        ext=tar.gz
        [[ $platform != windows-* ]] || ext=zip
        curl -fL --retry 2 "https://github.com/anomalyco/blood/releases/download/v0.0.23/blood-0.0.23-$platform.$ext" -o "$tmp/archive.$ext"
        echo "$hash  $tmp/archive.$ext" | sha256sum -c -
        mkdir "$tmp/compiler"
        if [[ $ext == zip ]]; then unzip -q "$tmp/archive.zip" -d "$tmp/compiler"
        else tar -xzf "$tmp/archive.tar.gz" -C "$tmp/compiler"; fi
        mv "$tmp/compiler" "$dir"
    fi
    export PATH="$dir/bin:$dir:$PATH"
fi
blood pkg fetch
make -j8 install
