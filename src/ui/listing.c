#include "bridge.h"
#include <stdatomic.h>
#include "platform/drag.h"
#include "platform/jobs.h"
#include <string.h>

// Keep all native pointers on this side of the Blood interface.
Listing listings[PANES];
static SDL_Thread *text_worker;

void host_request(uint64_t id, SLICE(path), SLICE(query), int32_t sort, bool descending, bool hidden,
                  bool nested, bool refresh) {
    if (id >= PANES)
        return;
    Listing *l = &listings[id];
    if (!l->browser)
        l->browser = browser_create();
    char *folder = copy_str(path, path_len);
    char *filter = copy_str(query, query_len);
    if (!folder || !filter) {
        SDL_free(folder);
        SDL_free(filter);
        return;
    }
    SDL_free(l->path);
    SDL_free(l->query);
    l->path = folder;
    l->query = filter;
    l->nested = nested;
    browser_request(l->browser, folder, filter, (Sort)sort, descending, hidden, nested, refresh);
}

bool host_update(uint64_t id) {
    return id < PANES && browser_poll(listings[id].browser);
}

int32_t host_count(uint64_t id) {
    return id < PANES ? browser_count(listings[id].browser) : 0;
}

bool host_done(uint64_t id) {
    return id < PANES && browser_done(listings[id].browser);
}

bool host_fresh(uint64_t id) {
    return id < PANES && browser_fresh(listings[id].browser);
}

bool host_busy(uint64_t id) {
    return id < PANES && (text_worker || browser_busy(listings[id].browser));
}

void host_visible(uint64_t id, int32_t first, int32_t count) {
    if (id < PANES)
        browser_visible(listings[id].browser, first, count);
}

int32_t host_index(uint64_t id, SLICE(name)) {
    if (id >= PANES)
        return -1;
    char *s = copy_str(name, name_len);
    int row = browser_index(listings[id].browser, s);
    SDL_free(s);
    return row;
}

bool host_folder(uint64_t id, int32_t position) {
    return id < PANES && browser_entry(listings[id].browser, position).directory;
}

// A range is two offsets into an immutable snapshot, even for Select All.
// Sparse Ctrl-clicks flip membership by filename and survive reordered rows.
static void clear(Selection *s) {
    browser_destroy(s->view);
    for (int i = 0; i < s->changes; ++i)
        SDL_free(s->toggles[i]);
    SDL_free(s->toggles);
    *s = (Selection){0};
}

static bool in_range(const Selection *s, const char *name) {
    int i = browser_index(s->view, name);
    return i >= s->start && i <= s->end;
}

static int lower_bound(const Selection *s, const char *name) {
    int lo = 0, hi = s->changes;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (strcmp(s->toggles[mid], name) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static bool flipped(const Selection *s, const char *name) {
    int i = lower_bound(s, name);
    return i < s->changes && !strcmp(s->toggles[i], name);
}

static bool chosen(const Selection *s, const char *name) {
    return in_range(s, name) != flipped(s, name);
}

static void toggle(Selection *s, const char *name) {
    int i = lower_bound(s, name);
    bool remove = i < s->changes && !strcmp(s->toggles[i], name);
    bool was_selected = in_range(s, name) != remove;
    if (remove) {
        SDL_free(s->toggles[i]);
        --s->changes;
        memmove(s->toggles + i, s->toggles + i + 1, (s->changes - i) * sizeof(char *));
    } else {
        char **names = SDL_realloc(s->toggles, (s->changes + 1) * sizeof(char *));
        if (!names)
            return;
        s->toggles = names;
        char *copy = SDL_strdup(name);
        if (!copy)
            return;
        memmove(names + i + 1, names + i, (s->changes - i) * sizeof(char *));
        names[i] = copy;
        ++s->changes;
    }
    s->count += was_selected ? -1 : 1;
    if (!s->count)
        clear(s);
}

void host_selection(uint64_t id, int32_t action, int32_t start, int32_t end) {
    if (id >= PANES)
        return;
    Listing *l = &listings[id];
    Selection *s = &l->selection;
    switch (action) {
    case 0:
        clear(s);
        break;
    case 1:
    case 2:
        if (end < 0 || end >= browser_count(l->browser))
            return;
        if (action == 2 && s->count) {
            toggle(s, browser_entry(l->browser, end).name);
            return;
        }
        if (action == 2 || start < 0 || start >= browser_count(l->browser))
            start = end;
        clear(s);
        s->view = browser_clone(l->browser);
        if (!s->view)
            return;
        s->start = SDL_min(start, end);
        s->end = SDL_max(start, end);
        s->count = s->end - s->start + 1;
        break;
    case 3:
        clear(&l->saved);
        l->saved = *s;
        *s = (Selection){0};
        break;
    case 4:
        clear(s);
        *s = l->saved;
        l->saved = (Selection){0};
        break;
    case 5:
        clear(s);
        clear(&l->saved);
        break;
    }
}

bool host_picked(uint64_t id, int position) {
    if (id >= PANES || position < 0 || position >= host_count(id))
        return false;
    Listing *l = &listings[id];
    const Selection *s = &l->selection;
    if (!s->count)
        return false;
    const char *name = browser_entry(l->browser, position).name;
    return chosen(s, name);
}

int32_t host_picks(uint64_t id) {
    return id < PANES ? listings[id].selection.count : 0;
}

// The clipboard and jobs each own their snapshots. Path construction happens
// lazily on the file worker, so even a million-row paste starts in constant time
// with respect to the contiguous range.
typedef struct {
    Selection selection;
    char *directory, *path;
    int row, extra;
    bool prune;
} Sources;

static void release_sources(void *ctx) {
    Sources *src = ctx;
    if (!src)
        return;
    clear(&src->selection);
    SDL_free(src->directory);
    SDL_free(src->path);
    SDL_free(src);
}

// Nested results can include a folder along with entries inside it. A file
// operation on the folder already covers those.
static bool covered(const Selection *s, const char *name) {
    const char *slash = strchr(name, '/');
    if (!slash) return false;
    char *folder = SDL_strdup(name);
    bool found = false;
    for (; folder && slash && !found; slash = strchr(slash + 1, '/')) {
        folder[slash - name] = 0;
        found = chosen(s, folder);
        folder[slash - name] = '/';
    }
    SDL_free(folder);
    return found;
}

static Sources *snapshot(const Selection *s, const char *directory, bool prune) {
    if (!s->count || !directory) {
        SDL_SetError("Select a file or folder first");
        return NULL;
    }
    Sources *src = SDL_calloc(1, sizeof(*src));
    if (!src)
        return NULL;
    src->directory = SDL_strdup(directory);
    src->row = s->start;
    Selection *out = &src->selection;
    out->view = browser_clone(s->view);
    out->start = s->start;
    out->end = s->end;
    out->count = s->count;
    if (!out->view || !src->directory)
        goto failed;
    if (s->changes) {
        out->toggles = SDL_malloc(s->changes * sizeof(char *));
        if (!out->toggles)
            goto failed;
        for (int i = 0; i < s->changes; ++i) {
            out->toggles[i] = SDL_strdup(s->toggles[i]);
            if (!out->toggles[i])
                goto failed;
            ++out->changes;
        }
    }
    if (prune && browser_nested(s->view)) {
        src->prune = true;
        out->count = 0;
        for (int i = s->start; i <= s->end; ++i) {
            const char *name = browser_entry(s->view, i).name;
            out->count += !flipped(s, name) && !covered(s, name);
        }
        for (int i = 0; i < s->changes; ++i)
            out->count += !in_range(s, s->toggles[i]) && !covered(s, s->toggles[i]);
    }
    return src;
failed:
    release_sources(src);
    SDL_OutOfMemory();
    return NULL;
}

static const char *next_source(void *ctx) {
    Sources *src = ctx;
    Selection *s = &src->selection;
    const char *name = NULL;
    while (src->row <= s->end) {
        const char *candidate = browser_entry(s->view, src->row++).name;
        if (!flipped(s, candidate) && !(src->prune && covered(s, candidate))) {
            name = candidate;
            break;
        }
    }
    while (!name && src->extra < s->changes) {
        const char *candidate = s->toggles[src->extra++];
        if (!in_range(s, candidate) && !(src->prune && covered(s, candidate)))
            name = candidate;
    }
    SDL_free(src->path);
    src->path = name ? joined(src->directory, name) : NULL;
    return src->path;
}

static Sources *clipboard, *args_source;
static bool cut, running, file_clipboard_current;

void clipboard_changed(void) {
    file_clipboard_current = false;
}

// A single file copied inside Workbench may be pasted as an embedded image.
// Keep this independent of the multi-file iterator used for file transfers.
const char *clipboard_file(void) {
    if (!file_clipboard_current || !clipboard || clipboard->selection.count != 1)
        return NULL;
    return clipboard->path ? clipboard->path : next_source(clipboard);
}
static char message[1536];
static Uint64 progress_after;
static const char *restored;
static int percent;

int32_t host_progress(void) {
    // -2 hides short jobs, -1 animates when no useful fraction is known.
    return (running || text_worker) && SDL_GetTicks() > progress_after ? percent : -2;
}
static atomic_int text_ready, cancel_text;
static char *text;

static int SDLCALL build_text(void *ctx) {
    Sources *src = ctx;
    size_t used = 0, capacity = 0;
    int ok = 0;
    for (int i = 0; i < src->selection.count; ++i) {
        if (atomic_load(&cancel_text))
            goto done;
        const char *path = next_source(src);
        if (!path)
            goto done;
        size_t bytes = strlen(path) + 1;
        if (used + bytes > 64 * 1024 * 1024)
            goto done;
        if (used + bytes > capacity) {
            capacity = SDL_max(capacity * 2, used + bytes);
            char *next = SDL_realloc(text, capacity);
            if (!next)
                goto done;
            text = next;
        }
        memcpy(text + used, path, bytes);
        used += bytes;
        if (i + 1 < src->selection.count)
            text[used - 1] = '\n';
    }
    ok = 1;
done:
    release_sources(src);
    atomic_store(&text_ready, 1);
    return ok;
}

static bool set_paths(char *paths) {
#ifdef _WIN32
    if (paths && strncmp(paths, "mtp:/", 5))
        for (char *p = paths; *p; ++p)
            if (*p == '/') *p = '\\';
#endif
    return paths && SDL_SetClipboardText(paths);
}

static bool finish_text(int ok) {
    bool copied = ok && !atomic_load(&cancel_text) && set_paths(text);
    SDL_free(text);
    text = NULL;
    if (!ok)
        SDL_SetError("Unable to prepare clipboard text (64 MiB maximum)");
    if (atomic_load(&cancel_text))
        SDL_SetError("Cancelled");
    return copied;
}

static bool copy_paths(Listing *l, char *target) {
    if (!l->selection.count)
        return set_paths(target);
    Sources *src = snapshot(&l->selection, l->path, false);
    if (!src)
        return false;
    atomic_store(&cancel_text, 0);
    atomic_store(&text_ready, 0);
    if (src->selection.count <= 64)
        return finish_text(build_text(src));
    text_worker = SDL_CreateThread(build_text, "copy-paths", src);
    if (!text_worker)
        release_sources(src);
    else
        SDL_strlcpy(message, "Preparing clipboard…", sizeof message);
    return text_worker != NULL;
}

static bool act(Listing *l, SLICE(op), char *destination) {
    if (IS(op, "drag-out")) {
        if (l->path && SDL_strncmp(l->path, "mtp:/", 5) == 0)
            return SDL_SetError("Copy phone files to a local folder before dragging to another app");
        Sources *src = snapshot(&l->selection, l->path, true);
        if (!src)
            return false;
        bool ok = drag_start(src->selection.count, src, next_source);
        release_sources(src);
        return ok;
    }
    if (running || text_worker)
        return SDL_SetError("Another operation is running");
    if (IS(op, "undo") || IS(op, "redo"))
        return running = jobs_start(IS(op, "undo") ? OP_UNDO : OP_REDO, NULL, 0, NULL);
    if (IS(op, "empty-trash"))
        return running = jobs_start(OP_EMPTY_TRASH, NULL, 0, NULL);
    if (IS(op, "receive"))
        return running = drop_copy(destination);
    if (IS(op, "copy-path"))
        return copy_paths(l, destination);
    if (IS(op, "copy") || IS(op, "cut")) {
        Sources *src = snapshot(&l->selection, l->path, true);
        if (!src)
            return false;
        release_sources(clipboard);
        clipboard = src;
        file_clipboard_current = true;
        cut = IS(op, "cut");
        return true;
    }
    if (IS(op, "new-file"))
        return running = jobs_start(OP_NEW_FILE, NULL, 0, destination);
    if (IS(op, "mkdir"))
        return running = jobs_start(OP_MKDIR, NULL, 0, destination);

    if (IS(op, "compress") && !l->selection.count)
        return running = jobs_start(OP_COMPRESS, (const char *[]){destination}, 1, destination);
    Operation operation;
    Sources *src;
    if (IS(op, "paste")) {
        if (!clipboard)
            return SDL_SetError("No files on the clipboard");
        operation = cut ? OP_MOVE : OP_COPY;
        src = snapshot(&clipboard->selection, clipboard->directory, true);
    } else {
        if (IS(op, "transfer"))
            operation = OP_COPY;
        else if (IS(op, "compress"))
            operation = OP_COMPRESS;
        else if (IS(op, "decompress"))
            operation = OP_DECOMPRESS;
        else if (IS(op, "rename"))
            operation = OP_RENAME;
        else if (IS(op, "trash"))
            operation = OP_TRASH;
        else if (IS(op, "delete"))
            operation = OP_DELETE;
        else
            return SDL_SetError("Unknown operation");
        src = snapshot(&l->selection, l->path, true);
    }
    if (!src)
        return false;
    running =
        jobs_start_stream(operation, src, next_source, release_sources, src->selection.count, destination);
    if (!running)
        release_sources(src);
    else if (operation == OP_MOVE) {
        release_sources(clipboard);
        clipboard = NULL;
    }
    return running;
}

bool host_act(uint64_t id, SLICE(op), SLICE(target)) {
    if (id >= PANES)
        return false;
    char *dest = copy_str(target, target_len);
    bool idle = !running && !text_worker;
    bool ok = dest && act(&listings[id], op, op_len, dest);
    SDL_free(dest);
    if (!ok)
        SDL_strlcpy(message, SDL_GetError(), sizeof message);
    else if (idle && (running || text_worker)) {
        progress_after = SDL_GetTicks() + 2000;
        percent = -1;
        if (running) SDL_strlcpy(message, "Starting…", sizeof message);
    }
    return ok;
}

int32_t host_task(void) {
    restored = NULL;
    if (text_worker) {
        if (!atomic_load(&text_ready))
            return 1;
        int status;
        SDL_WaitThread(text_worker, &status);
        text_worker = NULL;
        bool ok = finish_text(status);
        SDL_strlcpy(message, ok ? "Paths copied" : SDL_GetError(), sizeof message);
        return ok ? 2 : -1;
    }
    if (!running)
        return 0;
    Progress p = jobs_progress();
    if (p.busy) {
        if (p.total > 1) {
            percent = (int)(100LL * p.completed / p.total);
            SDL_snprintf(message, sizeof message, "%d/%d · %s", p.completed, p.total, p.message);
        } else {
            SDL_snprintf(message, sizeof message, "%llu items · %.1f MiB · %s",
                         (unsigned long long)p.files, (double)p.bytes / 1048576.0, p.message);
        }
        return 1;
    }
    running = false;
    restored = p.restored;
    if (*p.error)
        SDL_snprintf(message, sizeof message, "%s · %s", p.message, p.error);
    else
        SDL_strlcpy(message, p.message, sizeof message);
    return *p.error || p.cancelled ? -1 : 2;
}

const char *task_message(void) {
    return message;
}

const char *task_restored(void) {
    return restored;
}

void task_cancel(void) {
    if (text_worker)
        atomic_store(&cancel_text, 1);
    if (running)
        jobs_cancel();
}

void listings_shutdown(void) {
    task_cancel();
    for (int i = 0; i < PANES; ++i) {
        Listing *l = &listings[i];
        browser_destroy(l->browser);
        clear(&l->selection);
        clear(&l->saved);
        SDL_free(l->path);
        SDL_free(l->query);
        *l = (Listing){0};
    }
    release_sources(clipboard);
    clipboard = NULL;
    release_sources(args_source);
    if (text_worker) {
        SDL_WaitThread(text_worker, NULL);
        text_worker = NULL;
        SDL_free(text);
        text = NULL;
    }
    jobs_shutdown();
    browser_shutdown();
}

// Resolve a selected name independently of the keyboard cursor. The existing
// snapshot gives custom launch actions a bounded iterator even for huge folders.

const char *selection_path(uint64_t id, int index) {
    static int last = -1;
    if (index > 0 && index == last && args_source && args_source->path)
        return args_source->path;
    last = index;
    if (index == 0) {
        release_sources(args_source);
        args_source = snapshot(&listings[id].selection, listings[id].path, false);
    }
    if (!args_source)
        return "";
    const char *p = next_source(args_source);
    if (!p) {
        release_sources(args_source);
        args_source = NULL;
    }
    return p ? p : "";
}

int host_single(uint64_t id) {
    Listing *l = &listings[id];
    Selection *s = &l->selection;
    if (s->count != 1)
        return -1;
    for (int i = s->start; i <= s->end; i++) {
        const char *name = browser_entry(s->view, i).name;
        if (!flipped(s, name))
            return browser_index(l->browser, name);
    }
    for (int i = 0; i < s->changes; i++) {
        if (!in_range(s, s->toggles[i]))
            return browser_index(l->browser, s->toggles[i]);
    }
    return -1;
}
