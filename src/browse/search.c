#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "internal.h"
#include "wb_core.h"
#include <glib.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include "platform/native.h"
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// Everything below a folder, kept as a tree: an entry costs its own name plus
// 13 bytes, and full paths exist only in the scratch buffer being ranked.
// Entries never move, so the ranker reads below `count` without a lock while
// the walkers append. Scanning the entries in order visits shallow folders
// first and doubles as the queue of folders still to read.
enum {
    BLOCK = 4096,
    MAX_ENTRIES = 4 * 1024 * 1024,
    TEXT = 1 << 20,
    MAX_TEXT = 128,
    MAX_NAME = 2048,
    MAX_PATH_BYTES = 8192,
    FOUND = 4096, // entries collected before taking the lock
    BATCH = 1024,
    TOP = 4096,
#ifdef _WIN32
    // Opening a folder passes through antivirus filters, which is mostly
    // waiting. NTFS reads the folders themselves in parallel.
    MAX_WALKERS = 8,
    ENTRIES = 64 * 1024, // the most a network share accepts
#else
    MAX_WALKERS = 4,
#endif
    MAX_RANKERS = 8,
    SERIAL = 32768, // entries one thread ranks faster than it can start others
};

enum { FOLDER = 1, LINK = 2, SPLIT = 4, SKIP = 8 };

typedef struct {
    uint32_t parent[BLOCK];
    uint32_t mask[BLOCK]; // characters in the whole relative path
    uint32_t name[BLOCK];
    uint8_t flags[BLOCK];
    uint64_t alive[BLOCK / 64]; // ranker only: may still match `query`
} Block;

struct Search {
    char *root, *skip;
    bool hidden;
    SDL_Mutex *mutex;
    SDL_Condition *more;
    SDL_Thread *walkers[MAX_WALKERS];
    Block *blocks[MAX_ENTRIES / BLOCK];
    char *text[MAX_TEXT];
    atomic_uint count;
    atomic_bool stop, done, full;
    uint32_t used, cursor;
    int active, waiting;

    // Owned by the session worker.
    char *query;
    uint32_t ranked;
    int found;
    bool unseen, complete;
    uint64_t top[TOP];
};

// A cheap superset test. Case folding can map a letter outside ASCII to one
// inside it, so such names match any mask and such letters ask for nothing.
static uint32_t char_mask(const char *s, bool query) {
    uint32_t mask = 0;
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c >= 128) {
            if (!query) return UINT32_MAX;
        } else if (g_ascii_isalpha(c)) mask |= 1u << ((c | 32) - 'a');
        else if (g_ascii_isdigit(c)) mask |= 1u << (26 + (c - '0') % 6);
    }
    return mask;
}

static inline const char *entry_label(const Search *s, uint32_t id) {
    uint32_t at = s->blocks[id / BLOCK]->name[id % BLOCK];
    return s->text[at / TEXT] + at % TEXT;
}

// Writes the relative path at the end of a buffer of MAX_PATH_BYTES.
static char *entry_path(const Search *s, uint32_t id, bool exact, char *buffer) {
    char *at = buffer + MAX_PATH_BYTES - 1;
    *at = 0;
    while (id) {
        const Block *b = s->blocks[id / BLOCK];
        const char *name = entry_label(s, id);
        size_t n = strlen(name);
        if (exact && b->flags[id % BLOCK] & SPLIT) {
            name += n + 1;
            n = strlen(name);
        }
        if ((size_t)(at - buffer) < n + 1) return NULL;
        if (*at) *--at = '/';
        at -= n;
        memcpy(at, name, n);
        id = b->parent[id % BLOCK];
    }
    return at;
}

typedef struct {
    char *text;
    size_t bytes, reserved;
    int count;
    uint8_t flags[FOUND];
#ifdef _WIN32
    void *entries; // reused for every folder a walker reads
#endif
} Found;

static bool skipped(const Search *s, uint32_t parent, const char *name) {
#ifdef __linux__
    // Kernel interfaces are endless and change while being read.
    if (!parent && !strcmp(s->root, "/") && (!strcmp(name, "proc") || !strcmp(name, "sys"))) return true;
#else
    (void)parent;
#endif
    size_t n = strlen(name);
    for (const char *item = s->skip; *item;) {
        size_t length = strcspn(item, "\n");
        if (length == n && !memcmp(item, name, n)) return true;
        item += length + (item[length] == '\n');
    }
    return false;
}

static bool collect(const Search *s, Found *f, uint32_t parent, const char *name, uint8_t flags) {
    // The same rule as a folder listing: never offer a lossy spelling.
    bool ascii = g_str_is_ascii(name);
    if (!ascii && !g_utf8_validate(name, -1, NULL)) return true;
    g_autofree char *nfc = ascii ? NULL : g_utf8_normalize(name, -1, G_NORMALIZE_NFC);
    bool split = nfc && strcmp(nfc, name);
    size_t first = split ? strlen(nfc) + 1 : 0, second = strlen(name) + 1;
    if (first + second > MAX_NAME) return true;
    if (f->bytes + first + second > f->reserved) {
        size_t reserved = SDL_max(16384u, f->reserved * 2);
        char *text = realloc(f->text, reserved);
        if (!text) return false;
        f->text = text;
        f->reserved = reserved;
    }
    if (split) memcpy(f->text + f->bytes, nfc, first);
    memcpy(f->text + f->bytes + first, name, second);
    f->bytes += first + second;
    if (flags & FOLDER && !(flags & LINK) && skipped(s, parent, name)) flags |= SKIP;
    f->flags[f->count++] = flags | (split ? SPLIT : 0);
    return true;
}

// Called with the mutex held. Publishes the entries with the final store.
static bool append(Search *s, uint32_t parent, Found *f) {
    uint32_t count = atomic_load_explicit(&s->count, memory_order_relaxed);
    uint32_t base = s->blocks[parent / BLOCK]->mask[parent % BLOCK];
    const char *name = f->text;
    bool folders = false;
    for (int i = 0; i < f->count; ++i, ++count) {
        size_t first = strlen(name) + 1;
        size_t bytes = first + (f->flags[i] & SPLIT ? strlen(name + first) + 1 : 0);
        if (s->used % TEXT + bytes > TEXT) s->used = (s->used / TEXT + 1) * TEXT;
        if (count >= MAX_ENTRIES || s->used / TEXT >= MAX_TEXT) goto full;
        char **text = &s->text[s->used / TEXT];
        if (!*text && !(*text = malloc(TEXT))) goto full;
        Block **block = &s->blocks[count / BLOCK];
        if (!*block) {
            if (!(*block = malloc(sizeof(Block)))) goto full;
            memset((*block)->alive, 0xff, sizeof (*block)->alive);
        }
        memcpy(*text + s->used % TEXT, name, bytes);
        (*block)->parent[count % BLOCK] = parent;
        (*block)->mask[count % BLOCK] = base | char_mask(name, false);
        (*block)->name[count % BLOCK] = s->used;
        (*block)->flags[count % BLOCK] = f->flags[i];
        folders |= (f->flags[i] & (FOLDER | LINK | SKIP)) == FOLDER;
        s->used += (uint32_t)bytes;
        name += bytes;
    }
    atomic_store_explicit(&s->count, count, memory_order_release);
    f->count = 0;
    f->bytes = 0;
    if (folders && s->waiting) SDL_BroadcastCondition(s->more);
    return true;
full:
    atomic_store_explicit(&s->count, count, memory_order_release);
    atomic_store(&s->full, true);
    atomic_store(&s->stop, true);
    SDL_BroadcastCondition(s->more);
    return false;
}

static bool flush(Search *s, uint32_t parent, Found *f) {
    if (!f->count) return true;
    SDL_LockMutex(s->mutex);
    bool ok = append(s, parent, f);
    SDL_UnlockMutex(s->mutex);
    return ok;
}

#ifdef _WIN32
static bool take(Search *s, uint32_t id, Found *f, const wchar_t *wide, int length, DWORD bits, DWORD tag) {
    char name[4 * MAX_PATH];
    int n = 0;
    for (; n < length && n < (int)sizeof name - 1 && wide[n] < 128; ++n) name[n] = (char)wide[n];
    if (n < length) n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, length, name,
                                            sizeof name - 1, NULL, NULL);
    if (n <= 0) return true;
    name[n] = 0;
    if (!strcmp(name, ".") || !strcmp(name, "..")) return true;
    if (!s->hidden && (name[0] == '.' || bits & FILE_ATTRIBUTE_HIDDEN)) return true;
    // Cloud and deduplicated folders are reparse points too, but only name
    // surrogates such as junctions lead somewhere else.
    bool link = bits & FILE_ATTRIBUTE_REPARSE_POINT && IsReparseTagNameSurrogate(tag);
    uint8_t flags = (bits & FILE_ATTRIBUTE_DIRECTORY ? FOLDER : 0) | (link ? LINK : 0);
    return collect(s, f, id, name, flags) && (f->count < FOUND || flush(s, id, f));
}

// For file systems which cannot list a folder through its handle.
static void find_files(Search *s, uint32_t id, const char *path, Found *f) {
    g_autofree char *pattern = g_strconcat(path, g_str_has_suffix(path, "/") ? "*" : "/*", NULL);
    wchar_t *wide = native_path(pattern);
    WIN32_FIND_DATAW data;
    HANDLE search = wide ? FindFirstFileExW(wide, FindExInfoBasic, &data, FindExSearchNameMatch, NULL, 0)
                         : INVALID_HANDLE_VALUE;
    free(wide);
    if (search == INVALID_HANDLE_VALUE) return;
    while (take(s, id, f, data.cFileName, (int)wcslen(data.cFileName), data.dwFileAttributes, data.dwReserved0) &&
           !atomic_load(&s->stop) && FindNextFileW(search, &data)) {}
    FindClose(search);
}
#endif

// Unreadable folders are left out without stopping the search.
static void read_folder(Search *s, uint32_t id, const char *relative, Found *f) {
    size_t n = strlen(s->root);
    g_autofree char *path = g_strconcat(s->root, n && s->root[n - 1] == '/' ? "" : "/", relative, NULL);
#ifdef _WIN32
    if (!f->entries && !(f->entries = malloc(ENTRIES))) return;
    wchar_t *wide = native_path(path);
    // Never follow a folder that was replaced by a link after it was listed.
    HANDLE dir = wide ? CreateFileW(wide, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    NULL, OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS | (id ? FILE_FLAG_OPEN_REPARSE_POINT : 0), NULL)
                      : INVALID_HANDLE_VALUE;
    free(wide);
    if (dir == INVALID_HANDLE_VALUE) return;
    bool any = false, more = true;
    while (more && !atomic_load(&s->stop)) {
        if (!GetFileInformationByHandleEx(dir, FileFullDirectoryInfo, f->entries, ENTRIES)) {
            DWORD code = GetLastError();
            if (!any && (code == ERROR_INVALID_PARAMETER || code == ERROR_NOT_SUPPORTED ||
                         code == ERROR_INVALID_FUNCTION)) find_files(s, id, path, f);
            break;
        }
        any = true;
        const char *at = f->entries;
        for (;;) {
            const FILE_FULL_DIR_INFO *e = (const void *)at;
            // The EA size of a reparse point holds its tag.
            more = take(s, id, f, e->FileName, (int)(e->FileNameLength / sizeof(wchar_t)), e->FileAttributes, e->EaSize);
            if (!more || !e->NextEntryOffset) break;
            at += e->NextEntryOffset;
        }
    }
    CloseHandle(dir);
#else
    // Following a folder replaced by a link could leave the tree or loop.
    int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | (id ? O_NOFOLLOW : 0));
    DIR *dir = fd < 0 ? NULL : fdopendir(fd);
    if (!dir) {
        if (fd >= 0) close(fd);
        return;
    }
    struct dirent *e;
    while (!atomic_load(&s->stop) && (e = readdir(dir))) {
        const char *name = e->d_name;
        if (name[0] == '.' && (!s->hidden || !name[1] || (name[1] == '.' && !name[2]))) continue;
        uint8_t flags = e->d_type == DT_DIR ? FOLDER : e->d_type == DT_LNK ? LINK : 0;
        struct stat info;
        if (e->d_type == DT_UNKNOWN && fstatat(fd, name, &info, AT_SYMLINK_NOFOLLOW) == 0)
            flags = S_ISDIR(info.st_mode) ? FOLDER : S_ISLNK(info.st_mode) ? LINK : 0;
        if (flags == LINK && fstatat(fd, name, &info, 0) == 0 && S_ISDIR(info.st_mode)) flags |= FOLDER;
        if (!collect(s, f, id, name, flags) || (f->count == FOUND && !flush(s, id, f))) break;
    }
    closedir(dir);
#endif
}

static int SDLCALL walk(void *data) {
    Search *s = data;
    Found found = {0};
    char buffer[MAX_PATH_BYTES];
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    SDL_LockMutex(s->mutex);
    while (!atomic_load(&s->stop)) {
        uint32_t count = atomic_load(&s->count), id = s->cursor;
        while (id < count && (s->blocks[id / BLOCK]->flags[id % BLOCK] & (FOLDER | LINK | SKIP)) != FOLDER) ++id;
        s->cursor = id;
        if (id == count) {
            if (!s->active) break;
            ++s->waiting;
            SDL_WaitCondition(s->more, s->mutex);
            --s->waiting;
            continue;
        }
        ++s->cursor;
        ++s->active;
        SDL_UnlockMutex(s->mutex);
        const char *path = entry_path(s, id, true, buffer);
        if (path) read_folder(s, id, path, &found);
        SDL_LockMutex(s->mutex);
        if (found.count) append(s, id, &found);
        --s->active;
    }
    // The last folder is read, so nobody can add another one.
    atomic_store(&s->done, true);
    SDL_BroadcastCondition(s->more);
    SDL_UnlockMutex(s->mutex);
#ifdef _WIN32
    free(found.entries);
#endif
    free(found.text);
    return 0;
}

Search *search_open(const char *root, bool hidden, const char *skip) {
    Search *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->root = strdup(root);
    s->skip = strdup(skip);
    s->hidden = hidden;
    s->mutex = SDL_CreateMutex();
    s->more = SDL_CreateCondition();
    Found top = {.text = strdup(""), .bytes = 1, .count = 1, .flags = {FOLDER}};
    // Entry zero is the folder itself and its own parent.
    s->blocks[0] = calloc(1, sizeof(Block));
    bool ok = s->root && s->skip && s->mutex && s->more && top.text && s->blocks[0];
    if (ok) {
        memset(s->blocks[0]->alive, 0xff, sizeof s->blocks[0]->alive);
        ok = append(s, 0, &top);
        s->ranked = 1;
    }
    free(top.text);
    int walkers = SDL_clamp(SDL_GetNumLogicalCPUCores() / 2, 1, MAX_WALKERS);
    for (int i = 0; ok && i < walkers; ++i) s->walkers[i] = SDL_CreateThread(walk, "nested-search", s);
    if (ok && s->walkers[0]) return s;
    search_close(s);
    return NULL;
}

void search_close(Search *s) {
    if (!s) return;
    atomic_store(&s->stop, true);
    if (s->mutex && s->more) {
        SDL_LockMutex(s->mutex);
        SDL_BroadcastCondition(s->more);
        SDL_UnlockMutex(s->mutex);
    }
    for (int i = 0; i < MAX_WALKERS; ++i) SDL_WaitThread(s->walkers[i], NULL);
    for (int i = 0; i < MAX_ENTRIES / BLOCK && s->blocks[i]; ++i) free(s->blocks[i]);
    for (int i = 0; i < MAX_TEXT && s->text[i]; ++i) free(s->text[i]);
    SDL_DestroyCondition(s->more);
    SDL_DestroyMutex(s->mutex);
    free(s->root);
    free(s->skip);
    free(s->query);
    free(s);
}

bool search_done(Search *s) {
    return atomic_load(&s->done);
}

// Best first: score, then the shorter path, then discovery order.
static uint64_t rank_key(int score, size_t length, uint32_t id) {
    uint64_t points = (uint64_t)SDL_clamp(score + (1 << 20), 0, (1 << 24) - 1);
    return points << 40 | (uint64_t)(0xffff - SDL_min(length, 0xffffu)) << 24 | (0xffffff - id);
}

static uint32_t key_id(uint64_t key) { return 0xffffff - (uint32_t)(key & 0xffffff); }

typedef struct {
    Search *search;
    const char *query;
    Revision token;
    uint32_t mask, from, to;
    atomic_uint *next;
    bool failed;
    int count, pending;
    size_t bytes, prefix;
    uint32_t parent;
    uint64_t best[TOP]; // min-heap
    uint32_t ids[BATCH], offsets[BATCH + 1], leaves[BATCH];
    int32_t scores[BATCH];
    char folder[MAX_PATH_BYTES], text[BATCH * 128 + 2 * MAX_PATH_BYTES];
} Ranker;

static void keep(Ranker *r, uint64_t key) {
    int i;
    if (r->count < TOP) {
        for (i = r->count++; i && r->best[(i - 1) / 2] > key; i = (i - 1) / 2) r->best[i] = r->best[(i - 1) / 2];
    } else {
        if (key <= r->best[0]) return;
        for (i = 0;;) {
            int child = 2 * i + 1;
            if (child >= TOP) break;
            if (child + 1 < TOP && r->best[child + 1] < r->best[child]) ++child;
            if (r->best[child] >= key) break;
            r->best[i] = r->best[child];
            i = child;
        }
    }
    r->best[i] = key;
}

static bool score_batch(Ranker *r) {
    int n = r->pending;
    if (!n) return true;
    r->offsets[n] = (uint32_t)r->bytes;
    if (stale(r->token) ||
        !wb_rank((const uint8_t *)r->text, r->bytes, r->offsets, n + 1, r->leaves, n,
                 (const uint8_t *)r->query, strlen(r->query), r->scores, n)) return false;
    for (int i = 0; i < n; ++i) {
        uint32_t id = r->ids[i];
        if (r->scores[i] != INT32_MIN) keep(r, rank_key(r->scores[i], r->offsets[i + 1] - r->offsets[i], id));
        else r->search->blocks[id / BLOCK]->alive[id % BLOCK / 64] &= ~(1ull << id % 64);
    }
    r->pending = 0;
    r->bytes = 0;
    return true;
}

static bool add_candidate(Ranker *r, uint32_t id) {
    Search *s = r->search;
    uint32_t parent = s->blocks[id / BLOCK]->parent[id % BLOCK];
    if (parent != r->parent) {
        // Neighbors nearly always share their folder.
        const char *path = entry_path(s, parent, false, r->folder);
        r->parent = parent;
        r->prefix = path ? strlen(path) : SIZE_MAX;
        if (path) memmove(r->folder, path, r->prefix);
        if (path && r->prefix) r->folder[r->prefix++] = '/';
    }
    if (r->prefix == SIZE_MAX) return true;
    const char *name = entry_label(s, id);
    size_t n = strlen(name);
    r->ids[r->pending] = id;
    r->offsets[r->pending] = (uint32_t)r->bytes;
    memcpy(r->text + r->bytes, r->folder, r->prefix);
    r->leaves[r->pending++] = (uint32_t)(r->bytes += r->prefix);
    memcpy(r->text + r->bytes, name, n);
    r->bytes += n;
    return (r->pending < BATCH && r->bytes + MAX_PATH_BYTES + MAX_NAME < sizeof r->text) || score_batch(r);
}

// Each ranker owns whole blocks, so the bitmaps need no synchronization.
static int SDLCALL rank_blocks(void *data) {
    Ranker *r = data;
    for (;;) {
        uint32_t at = atomic_fetch_add(r->next, 1);
        uint32_t lo = SDL_max(at * BLOCK, r->from), hi = SDL_min((at + 1) * BLOCK, r->to);
        if (at > MAX_ENTRIES / BLOCK || at * BLOCK >= r->to) break;
        Block *b = r->search->blocks[at];
        while (lo < hi) {
            uint32_t word = lo % BLOCK / 64, stop = SDL_min(hi, (lo / 64 + 1) * 64);
            uint64_t match = 0, range = 0;
            for (uint32_t id = lo; id < stop; ++id) {
                uint64_t bit = 1ull << id % 64;
                range |= bit;
                if ((b->mask[id % BLOCK] & r->mask) == r->mask) match |= bit;
            }
            uint32_t base = lo / 64 * 64;
            b->alive[word] &= match | ~range;
            for (uint64_t bits = b->alive[word] & range; bits; bits &= bits - 1) {
                if (!add_candidate(r, base + (uint32_t)__builtin_ctzll(bits))) goto failed;
            }
            lo = stop;
        }
    }
    if (score_batch(r)) return 0;
failed:
    r->failed = true;
    return 0;
}

static int SDLCALL rank_thread(void *data) {
    blood_thread_enter();
    rank_blocks(data);
    blood_thread_leave();
    return 0;
}

static int best_first(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? 1 : x > y ? -1 : 0;
}

// Ranks the entries in [from, to) and merges them into the results so far.
static bool rank_range(Search *s, uint32_t to, Revision token) {
    atomic_uint next = s->ranked / BLOCK;
    int lanes = 1;
    if (to - s->ranked > SERIAL)
        lanes = SDL_clamp(SDL_min(SDL_GetNumLogicalCPUCores() / 2, (int)((to - s->ranked) / SERIAL) + 1), 1, MAX_RANKERS);
    Ranker *rankers = malloc(lanes * sizeof(Ranker));
    uint64_t *merged = malloc((lanes + 1) * TOP * sizeof(uint64_t));
    SDL_Thread *threads[MAX_RANKERS] = {0};
    bool ok = rankers && merged;
    if (!ok) goto done;
    for (int i = 0; i < lanes; ++i) {
        Ranker *r = rankers + i;
        r->search = s;
        r->query = s->query;
        r->token = token;
        r->mask = char_mask(s->query, true);
        r->from = s->ranked;
        r->to = to;
        r->next = &next;
        r->failed = false;
        r->count = r->pending = 0;
        r->bytes = r->prefix = 0;
        r->parent = 0;
    }
    // A thread that cannot start leaves its share to the others.
    for (int i = 1; i < lanes; ++i) threads[i] = SDL_CreateThread(rank_thread, "nested-rank", rankers + i);
    rank_blocks(rankers);
    for (int i = 1; i < lanes; ++i) SDL_WaitThread(threads[i], NULL);

    int total = s->found;
    memcpy(merged, s->top, total * sizeof(uint64_t));
    for (int i = 0; i < lanes; ++i) {
        ok &= !rankers[i].failed;
        memcpy(merged + total, rankers[i].best, rankers[i].count * sizeof(uint64_t));
        total += rankers[i].count;
    }
    if (!ok) goto done;
    s->ranked = to;
    if (total > s->found) {
        qsort(merged, total, sizeof(uint64_t), best_first);
        total = SDL_min(total, TOP);
        if (total != s->found || memcmp(merged, s->top, total * sizeof(uint64_t))) s->unseen = true;
        memcpy(s->top, merged, total * sizeof(uint64_t));
        s->found = total;
    }
done:
    free(merged);
    free(rankers);
    return ok;
}

// Only the best results become rows, so a pane costs the same for any tree.
static View *results(Search *s, bool done, Revision token) {
    Directory *d = directory_create();
    if (!d) return NULL;
    uint64_t *keys = malloc((s->found + 1) * sizeof(*keys));
    char buffer[MAX_PATH_BYTES];
    View *view = NULL;
    for (int i = 0; keys && i < s->found; ++i) {
        uint32_t id = key_id(s->top[i]);
        uint8_t flags = s->blocks[id / BLOCK]->flags[id % BLOCK];
        const char *path = entry_path(s, id, true, buffer);
        Item item = {.metadata = {.size = UINT64_MAX}, .directory = (flags & FOLDER) != 0,
                     .symlink = (flags & LINK) != 0};
        int count = d->count;
        if (path && !directory_add(d, path, item)) break;
        if (d->count > count) keys[count] = s->top[i] >> 24;
    }
    if (atomic_load(&s->full))
        SDL_strlcpy(d->error, "Too many files. Searching only part of this folder.", sizeof d->error);
    if (keys) view = order_ranked(d, keys, token);
    if (view) view->done = done;
    free(keys);
    directory_release(d);
    return view;
}

View *search_rank(Search *s, const char *query, bool request, Revision token, bool *failed) {
    // Read before the count: a finished walk has published everything.
    bool done = search_done(s);
    uint32_t count = atomic_load_explicit(&s->count, memory_order_acquire);
    *failed = true;
    if (!s->query || strcmp(s->query, query)) {
        // Extending a query can only drop matches. An interrupted ranking
        // still leaves a superset, so its bitmap remains usable as well. A
        // query without a term matches nothing and must not be extended.
        bool narrower = s->query && s->query[strspn(s->query, " ")] &&
                        !strncmp(query, s->query, strlen(s->query));
        char *copy = strdup(query);
        if (!copy) return NULL;
        free(s->query);
        s->query = copy;
        for (uint32_t i = 0; !narrower && i * BLOCK < count; ++i)
            memset(s->blocks[i]->alive, 0xff, sizeof s->blocks[i]->alive);
        s->ranked = 1;
        s->found = 0;
        s->unseen = false;
    }
    if (request) {
        s->unseen = s->found > 0;
        s->complete = false;
    }
    bool ok = count <= s->ranked || rank_range(s, count, token);
    *failed = !ok && !stale(token);
    if (!ok || (!s->unseen && (!done || s->complete))) return NULL;
    View *view = results(s, done, token);
    *failed = !view && !stale(token);
    if (view) {
        s->unseen = false;
        s->complete = done;
    }
    return view;
}
