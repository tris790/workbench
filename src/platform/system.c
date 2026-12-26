#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifdef _WIN32
#define COBJMACROS
#endif
#include "system.h"
#include "native.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool result(bool ok, char *error, int capacity) {
    if (capacity > 0) SDL_strlcpy(error, ok ? "" : SDL_GetError(), (size_t)capacity);
    return ok;
}

bool launch(const char *executable, const char **args, int count, char *error, int capacity) {
    if (!executable || !*executable || count < 0)
        return result(SDL_SetError("Invalid launch command"), error, capacity);
    const char **argv = calloc((size_t)count + 2, sizeof(*argv));
    if (!argv) return result(SDL_OutOfMemory(), error, capacity);
    argv[0] = executable;
    for (int i = 0; i < count; ++i)
        argv[i + 1] = args[i];
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_Process *p = NULL;
    if (props && SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv) &&
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true))
        p = SDL_CreateProcessWithProperties(props);
    bool ok = p != NULL;
    if (p) SDL_DestroyProcess(p);
    SDL_DestroyProperties(props);
    free(argv);
    return result(ok, error, capacity);
}

typedef struct {
    Device *out;
    int count, limit;
} Devices;

static void add_device(Devices *dev, const char *label, const char *detail, const char *path, bool readonly) {
    if (dev->count >= dev->limit || strlen(path) >= sizeof(dev->out->path)) return;
    for (int i = 0; *path && i < dev->count; i++) {
        if (!strcmp(dev->out[i].path, path)) return;
    }
    Device *d = &dev->out[dev->count++];
    SDL_utf8strlcpy(d->label, label, sizeof(d->label));
    SDL_utf8strlcpy(d->detail, detail, sizeof(d->detail));
    SDL_strlcpy(d->path, path, sizeof(d->path));
    d->read_only = readonly;
}

static bool local_device(void *ctx, const char *name, bool directory, uint64_t size, int64_t modified) {
    (void)directory;
    (void)size;
    (void)modified;
    char path[1024];
    SDL_snprintf(path, sizeof(path), "mtp:/%s", name);
    add_device(ctx, name, "Phone · MTP", path, false);
    return true;
}

#ifndef __APPLE__
static bool safe_name(const char *s) {
    return s && *s && strcmp(s, ".") && strcmp(s, "..") && !strpbrk(s, "/\\");
}
#endif

#ifdef _WIN32
#include "system_windows.inc"
#elif defined(__APPLE__)
#include "system_apple.inc"
#else
#include "system_linux.inc"
#endif

int devices(Device *out, int max_count) {
    Devices dev = {out, 0, max_count};
    mounted(&dev);
    mtp_list("mtp:/", local_device, &dev, NULL, 0);
    return dev.count;
}
