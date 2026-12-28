#include "bridge.h"
#include "platform/jobs.h"
#include <string.h>
#ifdef _WIN32
#include "platform/windows_paths.h"
#endif

// SDL owns the event strings. Accumulate one bounded, NUL-separated batch.
// Hand the storage to the worker only after the entire drop arrived.
typedef struct {
    size_t offset;
    char paths[];
} Paths;

static struct {
    Paths *list;
    size_t used, capacity;
    int count;
    const char *error;
} drop;

void drop_reset(void) {
    SDL_free(drop.list);
    SDL_zero(drop);
}

static bool separator(char c) {
#ifdef _WIN32
    if (c == '\\')
        return true;
#endif
    return c == '/';
}

static bool absolute(const char *path) {
#ifdef _WIN32
    return (SDL_isalpha(path[0]) && path[1] == ':' && separator(path[2])) ||
           (separator(path[0]) && separator(path[1]));
#else
    return path[0] == '/';
#endif
}

static void append(const char *path) {
    if (drop.error)
        return;
    if (!path || !absolute(path)) {
        drop.error = "Drop local files or folders";
        return;
    }
    size_t len = strlen(path);
    while (len && separator(path[len - 1]))
        --len;
#ifdef _WIN32
    if (len == 2 && path[1] == ':')
        len = 0;
#endif
    if (!len) {
        drop.error = "Cannot copy a filesystem root";
        return;
    }
    if (len >= 64 * 1024 * 1024 - drop.used) {
        drop.error = "Too many files in one drop";
        return;
    }
    if (drop.used + len + 1 > drop.capacity) {
        size_t capacity = SDL_min(64 * 1024 * 1024, SDL_max(drop.used + len + 1, drop.capacity * 2));
        Paths *list = SDL_realloc(drop.list, sizeof(Paths) + capacity);
        if (!list) {
            drop.error = "Cannot allocate file list";
            return;
        }
        drop.list = list;
        drop.capacity = capacity;
    }
    char *entry = drop.list->paths + drop.used;
    memcpy(entry, path, len);
    entry[len] = 0;
#ifdef _WIN32
    if (!windows_drop_path(entry)) {
        drop.error = "Drop files or folders below a drive or share root";
        return;
    }
    len = strlen(entry);
#endif
    drop.used += len + 1;
    ++drop.count;
}

int drop_event(const SDL_DropEvent *event, Input *out, float mouse_scale) {
    out->x = (int)(event->x * mouse_scale);
    out->y = (int)(event->y * mouse_scale);
    switch (event->type) {
    case SDL_EVENT_DROP_BEGIN:
        drop_reset();
        break;
    case SDL_EVENT_DROP_POSITION:
        return 14;
    case SDL_EVENT_DROP_FILE:
        append(event->data);
        break;
    case SDL_EVENT_DROP_COMPLETE:
        return drop.count || drop.error ? 17 : 18;
    default:
        break;
    }
    return 0;
}

static const char *next_path(void *ctx) {
    Paths *list = ctx;
    const char *path = list->paths + list->offset;
    list->offset += strlen(path) + 1;
    return path;
}

const char *drop_first(void) {
    return !drop.error && drop.count == 1 ? drop.list->paths : NULL;
}

bool drop_copy(const char *destination) {
    if (drop.error)
        return SDL_SetError("%s", drop.error);
    if (!drop.list)
        return SDL_SetError("No files to drop");
    drop.list->offset = 0;
    if (!jobs_start_stream(OP_COPY, drop.list, next_path, SDL_free, drop.count, destination))
        return false;
    SDL_zero(drop);
    return true;
}
