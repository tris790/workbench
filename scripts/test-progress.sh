#!/usr/bin/env bash
# Linux integration test. Delay only the fixture's unlinkat calls in this process.
set -euo pipefail
app=$(realpath "${1:-./build/workbench}")
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir "$tmp/files"
touch "$tmp/files"/slow-delete-{001..200}
clang -shared -fPIC -x c - -o "$tmp/delay.so" -ldl <<'C'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <string.h>
#include <unistd.h>
int unlinkat(int fd, const char *path, int flags) {
    int (*original)(int, const char *, int) = dlsym(RTLD_NEXT, "unlinkat");
    if (!flags && strstr(path, "slow-delete-")) usleep(50000);
    return original(fd, path, flags);
}
C
export WORKBENCH_CONFIG="$tmp/settings.json" SDL_AUDIO_DRIVER=dummy
export SDL_VIDEO_DRIVER=${SDL_VIDEO_DRIVER:-dummy}
(
cd "$tmp/files"
LD_PRELOAD="$tmp/delay.so" "$app" --script - <<ACTIONS
cd $tmp/files
wait
all
delete
confirm
wait 1700
state
wait 600
state
wait 3500
state
wait
state
quit
ACTIONS
) > "$tmp/states"
jq -es '
  length == 4 and
  (.[0] | .working and .progress == -2) and
  (.[1:3] | all(.working and .progress > 0 and .progress < 100 and
    (.message | test("^[0-9]+/200 · Deleting slow-delete-")))) and
  .[1].progress < .[2].progress and
  (.[3] | (.working | not) and .progress == -2 and .error == "" and .panes[.focus-1].rows == 0)
' "$tmp/states" || { cat "$tmp/states"; exit 1; }
test -z "$(ls -A "$tmp/files")"
