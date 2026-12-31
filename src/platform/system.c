#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifdef _WIN32
#define COBJMACROS
#endif
#include "system.h"
#include "native.h"
#include <SDL3/SDL.h>
#ifdef __linux__
#include <glib.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool result(bool ok, char *error, int capacity) {
    if (capacity > 0) SDL_utf8strlcpy(error, ok ? "" : SDL_GetError(), (size_t)capacity);
    return ok;
}

void release_free_memory(void) {
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

#ifdef __linux__
static char *unit_app_id(const char *executable);
static void move_to_scope(const char *app_id, int pid);
#endif
#ifdef _WIN32
static bool is_program(const char *name, const char *program);
static const char *windows_program(const char *name, char *path, size_t size);
#endif

static bool launch_in(const char *folder, const char *executable, const char **args, int count,
                      char *error, int capacity) {
    if (!executable || !*executable || count < 0)
        return result(SDL_SetError("Invalid launch command"), error, capacity);
#ifdef _WIN32
    bool terminal = is_program(executable, "wt");
    char program[4096];
    executable = windows_program(executable, program, sizeof program);
    if (!executable) return result(false, error, capacity);
#endif
    const char **argv = calloc((size_t)count + 2, sizeof(*argv));
    if (!argv) return result(SDL_OutOfMemory(), error, capacity);
    argv[0] = executable;
    for (int i = 0; i < count; ++i)
        argv[i + 1] = args[i];
#ifdef __linux__
    // Look this up first to keep the time between launch and move short.
    g_autofree char *app_id = unit_app_id(executable);
#endif
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_Process *p = NULL;
    if (props && SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv) &&
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true) &&
        (!folder || SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, folder)))
        p = SDL_CreateProcessWithProperties(props);
    bool ok = p != NULL;
#ifdef __linux__
    if (p) move_to_scope(app_id, (int)SDL_GetNumberProperty(SDL_GetProcessProperties(p),
                                                            SDL_PROP_PROCESS_PID_NUMBER, 0));
#endif
    if (p) SDL_DestroyProcess(p);
    SDL_DestroyProperties(props);
    free(argv);
#ifdef _WIN32
    if (!ok && terminal) SDL_SetError("Check Windows Terminal and its wt.exe app execution alias");
#elif defined(__linux__)
    // SDL's background launcher can report a PID pipe error for a missing executable.
    if (!ok) {
        g_autofree char *program = g_find_program_in_path(executable);
        if (!program) SDL_SetError("Program not found or not executable: %s", executable);
    }
#endif
    return result(ok, error, capacity);
}

bool launch(const char *executable, const char **args, int count, char *error, int capacity) {
    return launch_in(NULL, executable, args, count, error, capacity);
}

// Launch with the built-in arguments followed by the user's.
static bool launch_with(const char *folder, const char *executable, const char **first, int n,
                        const char **args, int count, char *error, int capacity) {
    const char **all = calloc((size_t)(n + count) + 1, sizeof(*all));
    if (!all) return result(SDL_OutOfMemory(), error, capacity);
    for (int i = 0; i < n + count; i++) all[i] = i < n ? first[i] : args[i - n];
    bool ok = launch_in(folder, executable, all, n + count, error, capacity);
    free(all);
    return ok;
}

typedef struct {
    Device *out;
    int count, limit;
} Devices;

static Device *add_device(Devices *dev, const char *kind, const char *label, const char *detail,
                          const char *path, bool readonly) {
    if (dev->count >= dev->limit || strlen(path) >= sizeof(dev->out->path)) return NULL;
    for (int i = 0; *path && i < dev->count; i++) {
        if (!strcmp(dev->out[i].path, path)) return NULL;
    }
    Device *d = &dev->out[dev->count++];
    SDL_utf8strlcpy(d->label, label, sizeof(d->label));
    SDL_utf8strlcpy(d->detail, detail, sizeof(d->detail));
    SDL_strlcpy(d->path, path, sizeof(d->path));
    d->kind = kind;
    d->read_only = readonly;
    d->free_bytes = d->total_bytes = 0;
    return d;
}

static void capacity(Device *d, uint64_t blocks, uint64_t available, uint64_t unit) {
    if (!d || !unit || blocks > UINT64_MAX / unit) return;
    d->total_bytes = blocks * unit;
    d->free_bytes = available <= blocks ? available * unit : 0;
}

static bool phone_device(void *ctx, const char *name, bool directory, uint64_t size, int64_t modified) {
    (void)directory;
    (void)size;
    (void)modified;
    Devices *dev = ctx;
    char path[sizeof dev->out->path];
    if (SDL_snprintf(path, sizeof(path), "mtp:/%s", name) >= (int)sizeof path) return true;
    Device *phone = add_device(dev, "Phone", name, "Phone · MTP", path, false);
    if (!phone) return false;
    // The MTP path contains a stable device ID. Show the friendly name in the menu.
    char *tag = strrchr(phone->label, '[');
    if (tag && tag > phone->label && tag[-1] == ' ' && strlen(tag) == 10 && tag[9] == ']') {
        tag[-1] = '\0';
        // Disambiguate identical models without putting IDs on every phone.
        for (Device *other = dev->out; other < phone; other++) {
            if (strcmp(other->label, phone->label) || strncmp(other->path, "mtp:/", 5)) continue;
            const char *id = strrchr(other->path, '[');
            if (id) SDL_snprintf(other->detail, sizeof other->detail, "MTP · %s", id);
            SDL_snprintf(phone->detail, sizeof phone->detail, "MTP · %s", tag);
        }
    }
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
    if (!out || max_count < 1) return 0;
    Devices dev = {out, 0, max_count};
    mounted(&dev);
    if (dev.count < dev.limit) mtp_list("mtp:/", phone_device, &dev, NULL, 0);
    return dev.count;
}
