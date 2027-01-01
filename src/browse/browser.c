#include "internal.h"
#include "wb_core.h"
#include <stdlib.h>
#include <string.h>

// A session belongs to a single directory. Switching paths retires it without
// joining a thread which may be blocked in the kernel on a slow volume. Only
// requests and one pending result pass through the mutex, never filesystem I/O.
typedef struct {
    atomic_int refs, revision, viewport;
    SDL_Mutex *mutex;
    SDL_Condition *wake;
    char *path, *query, *skip; // skip is set for a nested search
    Ordering key;
    int first, count;
    bool busy, changed, started;
    uint64_t queued;
    View *pending;
    const char *error;
} Session;

struct Browser {
    Session *session;
    View *front;
    bool waiting, replace; // replace rows of an earlier query at once
    const char *error;
};

typedef struct {
    Session *session;
    Reader *reader;
    View *base, *rows, *sample;
    Ordering key, sample_key;
    int revision, viewport;
} Worker;

static atomic_int workers;

static void session_release(Session *s) {
    if (atomic_fetch_sub(&s->refs, 1) != 1) return;
    view_release(s->pending);
    SDL_DestroyCondition(s->wake);
    SDL_DestroyMutex(s->mutex);
    SDL_free(s->path);
    SDL_free(s->query);
    SDL_free(s->skip);
    free(s);
}

static void retire(Session *s) {
    if (!s) return;
    SDL_LockMutex(s->mutex);
    atomic_store(&s->revision, -1);
    SDL_SignalCondition(s->wake);
    SDL_UnlockMutex(s->mutex);
    session_release(s);
}

static bool same_order(Ordering a, Ordering b) {
    return a.sort == b.sort && a.descending == b.descending && a.hidden == b.hidden;
}

static void deliver(Worker *w, View *rows, Revision token) {
    Session *s = w->session;
    SDL_LockMutex(s->mutex);
    if (stale(token)) {
        SDL_UnlockMutex(s->mutex);
        view_release(rows);
        return;
    }
    View *old = s->pending;
    atomic_fetch_add(&rows->refs, 1);
    s->pending = rows;
    s->busy = true;
    w->revision = token.revision;
    w->viewport = -1;
    SDL_UnlockMutex(s->mutex);
    view_release(old);
    view_release(w->rows);
    w->rows = rows;
}

static bool publish(Worker *w, Directory *d, bool done) {
    Session *s = w->session;
    SDL_LockMutex(s->mutex);
    Revision token = {&s->revision, atomic_load(&s->revision)};
    char *query = SDL_strdup(s->query);
    Ordering key = s->key;
    SDL_UnlockMutex(s->mutex);
    if (!query) return false;
    if (token.revision < 0) {
        SDL_free(query);
        return true;
    }

    // Keep the last streamed batch for immediate feedback when ranking a very
    // large directory. Only the full rank is marked done, and only a populated
    // sample can replace the loading state.
    if (done && *query && d->count >= 65536 && w->sample && same_order(w->sample_key, key)) {
        View *early = order_matches(w->sample, query, token);
        if (early && early->count) deliver(w, early, token);
        else view_release(early);
    }
    if (!w->base || w->base->directory != d || !same_order(key, w->key)) {
        view_release(w->base);
        w->base = order_directory(w->reader, d, key, token);
        if (w->base) w->base->done = done;
        w->key = key;
    }
    if (!done && w->base && d->count == 8192 && !w->sample) {
        atomic_fetch_add(&w->base->refs, 1);
        w->sample = w->base;
        w->sample_key = key;
    }
    View *rows = w->base ? order_matches(w->base, query, token) : NULL;
    SDL_free(query);
    if (!rows) return stale(token);

    deliver(w, rows, token);
    return true;
}

static void fill_viewport(Worker *w) {
    Session *s = w->session;
    SDL_LockMutex(s->mutex);
    int viewport = atomic_load(&s->viewport);
    int first = SDL_min(s->first, w->rows->count);
    int end = first + SDL_min(s->count, w->rows->count - first);
    SDL_UnlockMutex(s->mutex);

    Directory *d = w->rows->directory;
    bool changed = false;
    uint64_t last = SDL_GetTicks();
    for (int i = first; i < end; ++i) {
        if (w->revision != atomic_load(&s->revision) ||
            viewport != atomic_load(&s->viewport)) break;
        int id = w->rows->order[i];
        if (atomic_load(&d->items[id].ready) || !w->reader) continue;
        reader_metadata(w->reader, d, id);
        changed = true;
        if (!w->rows->done && SDL_GetTicks() - last >= 2) break;
        if (SDL_GetTicks() - last >= 32) {
            SDL_LockMutex(s->mutex);
            s->changed = true;
            SDL_UnlockMutex(s->mutex);
            last = SDL_GetTicks();
        }
    }
    SDL_LockMutex(s->mutex);
    w->viewport = viewport;
    if (w->revision == atomic_load(&s->revision) && viewport == atomic_load(&s->viewport)) {
        s->changed |= changed;
        s->busy = !w->rows->done;
    }
    SDL_UnlockMutex(s->mutex);
}

// Final and intermediate views have independent backing storage. No reallocation
// or sorting can invalidate a row still displayed or held by a selection.
static bool scan(Worker *w, Directory *d, bool initial) {
    Session *s = w->session;
    if (!strncmp(s->path, "mtp:/", 5)) {
        directory_mtp(d, s->path, &s->revision);
        return true;
    }
    w->reader = reader_open(s->path, d);
    if (!w->reader) return false;
    if (initial) {
        const int limits[] = {96, 1024, 8192};
        for (size_t i = 0; i < SDL_arraysize(limits); ++i) {
            if (!reader_batch(w->reader, d, limits[i], &s->revision)) return true;
            Directory *snapshot = directory_snapshot(d);
            if (snapshot) {
                bool ok = publish(w, snapshot, false);
                directory_release(snapshot);
                if (!ok) return false;
                if (w->rows) fill_viewport(w);
            }
        }
    }
    // Stay responsive to typing while readdir is still filling the backing
    // store. A query change never restarts enumeration.
    while (reader_batch(w->reader, d, d->count + 8192, &s->revision)) {
        if (w->sample && w->revision != atomic_load(&s->revision) &&
            !publish(w, w->sample->directory, false)) return false;
    }
    return true;
}

static bool serve(Worker *w, Directory *d) {
    Session *s = w->session;
    w->revision = -1;
    uint64_t last_check = SDL_GetTicks();
    for (;;) {
        SDL_LockMutex(s->mutex);
        int revision = atomic_load(&s->revision);
        int viewport = atomic_load(&s->viewport);
        if (revision < 0) {
            SDL_UnlockMutex(s->mutex);
            return true;
        }
        if (revision != w->revision) {
            SDL_UnlockMutex(s->mutex);
            if (!publish(w, d, true)) return false;
        } else if (viewport != w->viewport) {
            SDL_UnlockMutex(s->mutex);
            fill_viewport(w);
        } else {
            SDL_WaitConditionTimeout(s->wake, s->mutex, 180);
            SDL_UnlockMutex(s->mutex);
            // Object stores lack a POSIX directory watch. Re-enumerate on a
            // slow cadence to pick up unplug, unlock and permission changes.
            if (!w->reader && SDL_GetTicks() - last_check >= 5000) return true;
            if (w->reader && SDL_GetTicks() - last_check >= 175) {
                last_check = SDL_GetTicks();
                if (reader_changed(w->reader)) return true;
            }
        }
    }
}

// Results replace each other while the walk runs, so look up the visible
// dates and sizes first instead of blanking both columns on each update.
static void prefill(Worker *w, View *rows) {
    Session *s = w->session;
    SDL_LockMutex(s->mutex);
    int first = SDL_min(s->first, rows->count);
    int end = first + SDL_min(s->count, rows->count - first);
    SDL_UnlockMutex(s->mutex);
    uint64_t deadline = SDL_GetTicks() + 8;
    for (int i = first; i < end && SDL_GetTicks() < deadline; ++i)
        reader_metadata(w->reader, rows->directory, rows->order[i]);
}

static bool explore(Worker *w, Directory *d) {
    Session *s = w->session;
    w->reader = reader_open(s->path, d);
    if (!w->reader) return false;
    w->revision = -1;
    if (d->error[0]) return serve(w, d);
    Search *search = search_open(s->path, s->key.hidden, s->skip);
    if (!search) return false;
    bool ok = true, complete = false;
    int ranked = -1, delay = 1;
    while (ok) {
        SDL_LockMutex(s->mutex);
        // Follow the walk closely at first, then settle down. A finished
        // search sleeps until the query or the visible rows change.
        int revision = atomic_load(&s->revision);
        bool scrolled = w->revision == revision && w->viewport != atomic_load(&s->viewport);
        if (revision == ranked && !scrolled) {
            if (complete) SDL_WaitCondition(s->wake, s->mutex);
            else SDL_WaitConditionTimeout(s->wake, s->mutex, delay);
            delay = SDL_min(delay * 2, 64);
        }
        Revision token = {&s->revision, atomic_load(&s->revision)};
        char *query = token.revision >= 0 && !(complete && token.revision == ranked) ? SDL_strdup(s->query) : NULL;
        SDL_UnlockMutex(s->mutex);
        if (token.revision < 0) break;
        if (query) {
            bool failed;
            View *rows = search_rank(search, query, token.revision != ranked, token, &failed);
            SDL_free(query);
            ok = !failed;
            if (token.revision != ranked) complete = false;
            if (!stale(token)) ranked = token.revision;
            if (rows) {
                complete = rows->done;
                prefill(w, rows);
                deliver(w, rows, token);
            }
        }
        if (w->revision == atomic_load(&s->revision) && w->viewport != atomic_load(&s->viewport))
            fill_viewport(w);
    }
    search_close(search);
    return ok;
}

static int SDLCALL run(void *data) {
    Session *s = data;
    bool initial = true;
    blood_thread_enter();
    while (atomic_load(&s->revision) >= 0) {
        Worker w = {.session = s};
        Directory *d = directory_create();
        bool ok = d && (s->skip ? explore(&w, d) : scan(&w, d, initial) && serve(&w, d));
        initial = false;
        if (w.reader) reader_close(w.reader);
        directory_release(d);
        view_release(w.rows);
        view_release(w.sample);
        view_release(w.base);
        if (!ok) {
            SDL_LockMutex(s->mutex);
            s->error = "Unable to build directory listing";
            s->busy = false;
            s->changed = true;
            SDL_UnlockMutex(s->mutex);
            break;
        }
    }
    blood_thread_leave();
    session_release(s);
    atomic_fetch_add(&workers, -1);
    return 0;
}

void browser_shutdown(void) {
    uint64_t deadline = SDL_GetTicks() + 250;
    while (atomic_load(&workers) && SDL_GetTicks() < deadline) SDL_Delay(1);
}

Browser *browser_create(void) {
    return calloc(1, sizeof(Browser));
}

Browser *browser_clone(Browser *b) {
    Browser *clone = browser_create();
    if (clone && b && b->front) {
        clone->front = b->front;
        atomic_fetch_add(&clone->front->refs, 1);
    }
    return clone;
}

void browser_destroy(Browser *b) {
    if (!b) return;
    retire(b->session);
    view_release(b->front);
    free(b);
}

// Retired workers can be waiting for a disconnected device. Defer only the
// latest request while at capacity, keeping thread count and memory bounded.
static void try_start(Session *s) {
    if (atomic_load(&workers) >= 64) {
        if (SDL_GetTicks() - s->queued < 2000) return;
        s->error = "Too many busy folders. Refresh to retry.";
    } else {
        atomic_fetch_add(&s->refs, 1);
        atomic_fetch_add(&workers, 1);
        SDL_Thread *thread = SDL_CreateThread(run, "directory", s);
        if (thread) {
            SDL_DetachThread(thread);
            s->started = true;
            return;
        }
        atomic_fetch_sub(&workers, 1);
        session_release(s);
        s->error = "Unable to start directory reader";
    }
    s->busy = false;
    s->changed = true;
}

static char *skip_names;

void browser_skip(const char *names) {
    SDL_free(skip_names);
    skip_names = SDL_strdup(names);
}

void browser_request(Browser *b, const char *path, const char *query, Sort sort, bool descending,
                     bool hidden, bool nested, bool refresh) {
    if (!b || !path || !query) return;
    // Nested results only have one order.
    Ordering key = {nested ? SORT_NAME : sort, !nested && descending, hidden};
    Session *s = b->session;
    bool same = s && !strcmp(s->path, path) && !s->skip == !nested;
    bool changed = !same || strcmp(s->query, query);
    // A nested search starts from rows of the same folder. Keep them up until
    // the first results, so typing never flashes an empty list.
    if (changed && !nested) {
        view_release(b->front);
        b->front = NULL;
    }
    b->replace |= changed;
    b->error = NULL;
    if (same) {
        SDL_LockMutex(s->mutex);
        refresh |= s->error != NULL;
        SDL_UnlockMutex(s->mutex);
    }
    if (same && !refresh) {
        if (!changed && same_order(key, s->key)) return;
        b->waiting = true;
        char *copy = SDL_strdup(query);
        if (!copy) {
            b->error = "Not enough memory for filter";
            return;
        }
        SDL_LockMutex(s->mutex);
        SDL_free(s->query);
        s->query = copy;
        s->key = key;
        atomic_fetch_add(&s->revision, 1);
        s->busy = true;
        s->changed = false;
        View *old = s->pending;
        s->pending = NULL;
        SDL_SignalCondition(s->wake);
        SDL_UnlockMutex(s->mutex);
        view_release(old);
        return;
    }
    retire(s);
    b->waiting = true;
    b->session = NULL;
    s = calloc(1, sizeof(*s));
    if (s) {
        atomic_init(&s->refs, 1);
        atomic_init(&s->revision, 0);
        atomic_init(&s->viewport, 0);
        s->mutex = SDL_CreateMutex();
        s->wake = SDL_CreateCondition();
        s->path = SDL_strdup(path);
        s->query = SDL_strdup(query);
        s->skip = nested ? SDL_strdup(skip_names ? skip_names : "") : NULL;
        s->key = key;
        s->busy = true;
        s->count = 64;
        if (s->mutex && s->wake && s->path && s->query && !s->skip == !nested) {
            s->queued = SDL_GetTicks();
            b->session = s;
            try_start(s);
            return;
        }
        session_release(s);
    }
    b->error = "Unable to start directory reader";
}

bool browser_poll(Browser *b) {
    Session *s = b ? b->session : NULL;
    if (!s) return false;
    if (!s->started && !s->error) try_start(s);
    SDL_LockMutex(s->mutex);
    View *next = s->pending;
    s->pending = NULL;
    bool changed = s->changed;
    s->changed = false;
    b->error = s->error;
    SDL_UnlockMutex(s->mutex);
    if (next && b->waiting && !b->replace && b->front && b->front->done && !next->done) {
        // Keep a complete visible directory and its scroll range during F5.
        view_release(next);
        return changed;
    }
    if (next) {
        view_release(b->front);
        b->front = next;
        b->waiting = b->replace = false;
    }
    return next || changed;
}

void browser_visible(Browser *b, int first, int count) {
    if (!b || !b->session) return;
    Session *s = b->session;
    first = SDL_max(first, 0);
    count = SDL_max(count, 0);
    if (s->first == first && s->count == count) return;
    SDL_LockMutex(s->mutex);
    s->first = first;
    s->count = count;
    atomic_fetch_add(&s->viewport, 1);
    if (!s->error) s->busy = true;
    SDL_SignalCondition(s->wake);
    SDL_UnlockMutex(s->mutex);
}

bool browser_busy(Browser *b) {
    if (!b || !b->session) return false;
    Session *s = b->session;
    SDL_LockMutex(s->mutex);
    bool busy = s->busy || s->changed || s->pending;
    SDL_UnlockMutex(s->mutex);
    return busy;
}

bool browser_done(Browser *b) {
    return b && (b->error || (!b->waiting && b->front && b->front->done));
}

bool browser_fresh(Browser *b) {
    return b && !b->waiting;
}

const char *browser_error(Browser *b) {
    if (!b) return "Unable to allocate browser";
    if (b->error) return b->error;
    return b->front ? b->front->directory->error : "";
}

int browser_count(Browser *b) {
    return b && b->front ? b->front->count : 0;
}

bool browser_nested(Browser *b) {
    return b && b->front && b->front->nested;
}

Entry browser_entry(Browser *b, int position) {
    if (position < 0 || position >= browser_count(b)) return (Entry){.name = "", .label = ""};
    int id = b->front->order[position];
    Directory *d = b->front->directory;
    Item *item = d->items + id;
    return (Entry){filename(d, id), display_name(d, id), item->directory, item->symlink};
}

Metadata browser_metadata(Browser *b, int position) {
    if (position >= 0 && position < browser_count(b)) {
        int id = b->front->order[position];
        Item *item = b->front->directory->items + id;
        if (atomic_load(&item->ready)) return item->metadata;
    }
    return (Metadata){.size = UINT64_MAX};
}

int browser_index(Browser *b, const char *name) {
    return b ? view_index(b->front, name) : -1;
}
