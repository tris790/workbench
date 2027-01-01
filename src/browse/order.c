#include "internal.h"
#include "core/filetypes.h"
#include "wb_core.h"
#include <limits.h>
#include <glib.h>
#include <stdlib.h>
#include <string.h>

static View *new_view(Directory *directory) {
    View *view = calloc(1, sizeof(*view));
    if (view) {
        atomic_init(&view->refs, 1);
        atomic_fetch_add(&directory->refs, 1);
        view->directory = directory;
    }
    return view;
}

void view_release(View *view) {
    if (!view || atomic_fetch_sub(&view->refs, 1) != 1) return;
    directory_release(view->directory);
    free(view->order);
    free(view->lookup);
    free(view);
}

static unsigned hash_name(const char *s) {
    unsigned hash = 2166136261u;
    while (*s) hash = (hash ^ (unsigned char)*s++) * 16777619u;
    return hash ^ (hash >> 16);
}

// Store row positions plus one, leaving zero as the empty slot. The index is
// built off-thread so selection restoration and membership don't scan rows.
static bool build_index(View *view, Revision token) {
    if (!view->count) return true;
    unsigned capacity = 2;
    while (capacity < (unsigned)view->count * 2) capacity *= 2;
    view->lookup = calloc(capacity, sizeof(unsigned));
    if (!view->lookup) return false;
    view->mask = capacity - 1;
    for (int i = 0; i < view->count; ++i) {
        if (!(i & 4095) && stale(token)) return false;
        unsigned slot = hash_name(filename(view->directory, view->order[i])) & view->mask;
        while (view->lookup[slot]) slot = (slot + 1) & view->mask;
        view->lookup[slot] = (unsigned)i + 1;
    }
    return true;
}

int view_index(const View *view, const char *name) {
    if (!view || !view->count || !name) return -1;
    unsigned slot = hash_name(name) & view->mask;
    while (view->lookup[slot]) {
        int row = (int)view->lookup[slot] - 1;
        if (!strcmp(filename(view->directory, view->order[row]), name)) return row;
        slot = (slot + 1) & view->mask;
    }
    return -1;
}

enum { ARCHIVE, AUDIO, CANVAS, CODE, GENERIC, IMAGE, MARKDOWN, PDF, VIDEO };

static unsigned char kind_index(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name) return GENERIC;
    const char *ext = dot + 1;
    if (extension_in(ext, WB_IMAGES)) return IMAGE;
    if (extension_in(ext, "wbc")) return CANVAS;
    if (extension_in(ext, "md markdown mdown")) return MARKDOWN;
    if (extension_in(ext, WB_VIDEO)) return VIDEO;
    if (extension_in(ext, WB_AUDIO)) return AUDIO;
    if (extension_in(ext, WB_ARCHIVES)) return ARCHIVE;
    if (extension_in(ext, "pdf")) return PDF;
    if (extension_in(ext, WB_CODE)) return CODE;
    return GENERIC;
}

const char *browser_kind(const char *name) {
    static const char *const labels[] = {"Archive", "Audio", "Canvas", "Code", "File", "Image",
                                          "Markdown", "PDF", "Video"};
    return labels[kind_index(name)];
}

static inline bool digit(unsigned c) { return c >= '0' && c <= '9'; }
static inline unsigned lower(unsigned c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

// Compare runs by magnitude without parsing potentially overflowing integers.
static int name_order(const char *a, const char *b) {
    const char *start_a = a, *start_b = b;
    while (*a && *b) {
        unsigned x = (unsigned char)*a, y = (unsigned char)*b;
        if (digit(x) && digit(y)) {
            while (*a == '0') ++a;
            while (*b == '0') ++b;
            const char *left = a, *right = b;
            while (digit((unsigned char)*a)) ++a;
            while (digit((unsigned char)*b)) ++b;
            if ((a-left) != (b-right)) return a-left < b-right ? -1 : 1;
            int cmp = memcmp(left, right, (size_t)(a-left));
            if (cmp) return cmp;
            continue;
        }
        if ((x | y) < 128) {
            if (lower(x) != lower(y)) return lower(x) < lower(y) ? -1 : 1;
            ++a;
            ++b;
        } else {
            x = g_unichar_tolower(g_utf8_get_char(a));
            y = g_unichar_tolower(g_utf8_get_char(b));
            if (x != y) return x < y ? -1 : 1;
            a = g_utf8_next_char(a);
            b = g_utf8_next_char(b);
        }
    }
    if (*a != *b) return *a ? 1 : -1;
    return strcmp(start_a, start_b);
}

static bool before(const Directory *d, Ordering key, int i, int j) {
    const Item *a = &d->items[i], *b = &d->items[j];
    if (a->directory != b->directory) return a->directory;
    const char *left = display_name(d, i), *right = display_name(d, j);
    int cmp = 0;
    switch (key.sort) {
    case SORT_SIZE:
        if (!a->directory && a->metadata.size != b->metadata.size)
            cmp = a->metadata.size < b->metadata.size ? -1 : 1;
        break;
    case SORT_DATE:
        if (a->metadata.modified != b->metadata.modified)
            cmp = a->metadata.modified < b->metadata.modified ? -1 : 1;
        break;
    case SORT_KIND:
        if (!a->directory) cmp = a->kind - b->kind;
        break;
    case SORT_NAME: break;
    }
    if (!cmp) cmp = name_order(left, right);
    if (!cmp) cmp = strcmp(filename(d, i), filename(d, j));
    return key.descending ? cmp > 0 : cmp < 0;
}

// Iterative merge sort sorts indices, avoids moving strings and checks for
// cancellation even during the final, longest merge.
static bool sort_rows(View *view, Ordering key, Revision token) {
    int count = view->count;
    if (count < 2) return true;
    int *scratch = malloc(count * sizeof(int));
    if (!scratch) return false;
    for (int width = 1; width < count; width *= 2) {
        int *src = view->order;
        for (int left = 0; left < count; left += width * 2) {
            int middle = SDL_min(left + width, count);
            int right = SDL_min(left + 2 * width, count);
            int i = left, j = middle;
            for (int out = left; out < right; ++out) {
                if (!(out & 4095) && stale(token)) {
                    free(scratch);
                    return false;
                }
                if (j == right || (i < middle && before(view->directory, key, src[i], src[j])))
                    scratch[out] = src[i++];
                else
                    scratch[out] = src[j++];
            }
        }
        view->order = scratch;
        scratch = src;
    }
    free(scratch);
    return true;
}

View *order_directory(Reader *reader, Directory *d, Ordering key, Revision token) {
    View *view = new_view(d);
    if (!view) return NULL;
    if (!d->count) return view;
    view->order = malloc(d->count * sizeof(int));
    if (!view->order) goto failed;
    bool stats = key.sort == SORT_DATE || key.sort == SORT_SIZE;
    for (int i = 0; i < d->count; ++i) {
        if (stale(token)) goto failed;
        if (!key.hidden && d->items[i].hidden) continue;
        if (stats && reader) reader_metadata(reader, d, i);
        if (key.sort == SORT_KIND) d->items[i].kind = kind_index(filename(d, i));
        view->order[view->count++] = i;
    }
    if (sort_rows(view, key, token) && build_index(view, token)) return view;
failed:
    view_release(view);
    return NULL;
}

typedef struct {
    uint64_t key;
    const char *name;
    int id;
} Ranked;

static int by_rank(const void *a, const void *b) {
    const Ranked *x = a, *y = b;
    if (x->key != y->key) return x->key < y->key ? 1 : -1;
    return strcmp(x->name, y->name);
}

View *order_ranked(Directory *d, const uint64_t *keys, Revision token) {
    View *view = new_view(d);
    if (view) view->nested = true;
    if (!view || !d->count) return view;
    Ranked *rows = malloc(d->count * sizeof(*rows));
    view->order = malloc(d->count * sizeof(int));
    bool ok = rows && view->order;
    if (ok) {
        for (int i = 0; i < d->count; ++i) rows[i] = (Ranked){keys[i], filename(d, i), i};
        qsort(rows, d->count, sizeof(*rows), by_rank);
        for (int i = 0; i < d->count; ++i) view->order[i] = rows[i].id;
        view->count = d->count;
        ok = build_index(view, token);
    }
    free(rows);
    if (ok) return view;
    view_release(view);
    return NULL;
}

View *order_matches(View *base, const char *query, Revision token) {
    if (!*query || !base->count) {
        atomic_fetch_add(&base->refs, 1);
        return base;
    }
    Directory *d = base->directory;
    View *view = new_view(d);
    if (!view) return NULL;
    view->done = base->done;
    int32_t *scores = malloc(d->count * sizeof(*scores));
    if (!scores) goto failed;
    size_t query_bytes = strlen(query);
    for (int start = 0; start < d->count; start += 2048) {
        int count = SDL_min(2048, d->count - start);
        if (stale(token) || !wb_score((const uint8_t *)d->names, d->bytes, d->offsets + start,
                count + 1, (const uint8_t *)query, query_bytes, scores + start, count))
            goto failed;
    }

    // Stable counting sort preserves the pane's selected ordering within a
    // score. Scoring is bounded by the length of a single filename.
    int low = INT_MAX, high = INT_MIN;
    for (int i = 0; i < base->count; ++i) {
        int score = scores[base->order[i]];
        if (score == INT32_MIN) continue;
        if (score < low) low = score;
        if (score > high) high = score;
        ++view->count;
    }
    if (view->count) {
        view->order = malloc(view->count * sizeof(int));
        if (!view->order || stale(token)) goto failed;
        int *bins = calloc((size_t)((int64_t)high - low + 1), sizeof(int));
        if (!bins) goto failed;
        for (int i = 0; i < base->count; ++i) {
            int score = scores[base->order[i]];
            if (score != INT32_MIN) ++bins[score-low];
        }
        int pos = 0;
        for (int i = high-low; i >= 0; --i) {
            int n = bins[i];
            bins[i] = pos;
            pos += n;
        }
        for (int i = 0; i < base->count; ++i) {
            int id = base->order[i], score = scores[id];
            if (score != INT32_MIN) view->order[bins[score-low]++] = id;
        }
        free(bins);
        if (!build_index(view, token)) goto failed;
    }
    free(scores);
    return view;
failed:
    free(scores);
    view_release(view);
    return NULL;
}
