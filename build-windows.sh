#!/usr/bin/env bash
# Build the Windows app from WSL or Linux. Nothing is installed on Windows.
set -euo pipefail
cd "$(dirname "$0")"
[[ $(uname -s) == Linux ]] || { echo 'Run this inside WSL or Linux.' >&2; exit 1; }
[[ $(uname -m) == x86_64 ]] || { echo 'Building needs an x86-64 machine.' >&2; exit 1; }

tools=(clang lld llvm-ar llvm-rc llvm-readobj llvm-strip git make pkg-config curl tar zstd zip)
ready() {
    local tool
    for tool in "${tools[@]}"; do command -v "$tool" >/dev/null || return 1; done
}
if ! ready; then
    echo 'Installing build tools. This may ask for your Linux password.'
    root=(sudo)
    [[ $EUID != 0 ]] || root=()
    if command -v apt-get >/dev/null; then
        "${root[@]}" apt-get update
        "${root[@]}" apt-get install -y clang lld llvm git make pkg-config curl ca-certificates tar zstd zip
    elif command -v pacman >/dev/null; then
        "${root[@]}" pacman -S --needed clang lld llvm git make pkgconf curl tar zstd zip
    elif command -v dnf >/dev/null; then
        "${root[@]}" dnf install -y clang lld llvm git make pkgconf-pkg-config curl tar zstd zip
    fi
fi
ready || { echo "Install these tools and retry: ${tools[*]}" >&2; exit 1; }
version=$(clang -dumpversion)
if ((${version%%.*} < 16)); then
    echo "Clang 16 or newer is needed, found $version. Ubuntu 24.04 or newer has it." >&2
    exit 1
fi

# Keep downloads on the Linux filesystem. It is much faster than /mnt/c, and
# the compiler flags cannot contain spaces from a Windows user name.
cache=${XDG_CACHE_HOME:-$HOME/.cache}/workbench2-build
[[ $cache != *[[:space:]]* ]] || { echo "The cache path cannot contain spaces: $cache" >&2; exit 1; }
mkdir -p "$cache"
tmp=$(mktemp -d "$cache/download.XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT

if [[ $(blood --version 2>/dev/null || true) != 'blood 0.0.23 '* ]]; then
    blood=$cache/blood-0.0.23
    if [[ ! -d $blood ]]; then
        echo 'Downloading Blood 0.0.23'
        curl -fL --retry 2 https://github.com/anomalyco/blood/releases/download/v0.0.23/blood-0.0.23-linux-x86_64.tar.gz -o "$tmp/blood.tar.gz"
        echo "22bc7b4896607dfc0d69dab91db54416b94367b81646e77d12054f682866ec9a  $tmp/blood.tar.gz" | sha256sum -c -
        mkdir "$tmp/blood"
        tar -xzf "$tmp/blood.tar.gz" -C "$tmp/blood"
        mv "$tmp/blood" "$blood"
    fi
    export PATH="$blood/bin:$blood:$PATH"
fi

# Windows headers and libraries, pinned by hash. A changed lock gets a new SDK.
lock=$PWD/scripts/windows/sdk.lock
sdk=$cache/sdk-$(sha256sum "$lock" | cut -c1-16)
if [[ ! -d $sdk ]]; then
    echo "Downloading $(wc -l <"$lock") Windows library packages"
    mkdir "$tmp/packages" "$tmp/sdk"
    (
        cd "$tmp/packages"
        awk '{print "url = \"https://repo.msys2.org/mingw/ucrt64/" $2 "\"\nremote-name"}' "$lock" |
            curl -fL --retry 3 --parallel --parallel-max 8 --config -
        sha256sum --quiet -c "$lock"
        for package in *.pkg.tar.zst; do
            zstd -dcq "$package" | tar -xf - -C "$tmp/sdk" --exclude='*.exe' --exclude='.[A-Z]*' \
                --exclude='ucrt64/share/doc' --exclude='ucrt64/share/man' --exclude='ucrt64/share/locale'
        done
    )
    mv "$tmp/sdk" "$sdk"
fi

export MINGW_PREFIX=$sdk/ucrt64
export PKG_CONFIG_LIBDIR=$MINGW_PREFIX/lib/pkgconfig:$MINGW_PREFIX/share/pkgconfig
export PKG_CONFIG_SYSROOT_DIR=$sdk
unset PKG_CONFIG_PATH
# Pair the local Clang's own headers with the SDK's Windows runtime library.
runtime=("$MINGW_PREFIX"/lib/clang/*/lib)
mkdir "$tmp/clang"
ln -s "$(clang -print-resource-dir)/include" "$tmp/clang/include"
ln -s "${runtime[0]}" "$tmp/clang/lib"
blood pkg fetch
make -j"$(nproc)" WINDOWS=1 BUILD=build-windows \
    CC="clang --target=x86_64-w64-mingw32 --sysroot=$MINGW_PREFIX" \
    LDFLAGS="-rtlib=compiler-rt -unwindlib=none -resource-dir=$tmp/clang" portable
bash scripts/windows/runtime.sh build-windows runtime
echo
echo 'Done. Run build-windows/workbench.exe, or share build-windows/workbench-windows-x64.zip'
