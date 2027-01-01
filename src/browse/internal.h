#pragma once

#include "browser.h"
#include <stdatomic.h>
#include <string.h>
#include <SDL3/SDL.h>

typedef struct {
    Metadata metadata;
    atomic_int ready;
    bool directory : 1, symlink : 1, hidden : 1, separate_name : 1;
    unsigned char kind; // Worker-only sort key.
} Item;

// Each packed record starts with the NFC label used by sort, score and
// highlighting. Only when it differs, the exact filesystem name follows
// its NUL terminator. The final offset is a sentinel for batch scoring.
typedef struct {
    atomic_int refs;
    int count, capacity;
    char *names;
    size_t bytes, reserved;
    uint32_t *offsets;
    Item *items;
    char error[256];
} Directory;

typedef struct {
    atomic_int refs;
    Directory *directory;
    int *order, count;
    unsigned *lookup, mask;
    bool done, nested;
} View;

typedef struct {
    Sort sort;
    bool descending, hidden;
} Ordering;

typedef struct {
    atomic_int *current;
    int revision;
} Revision;

static inline bool stale(Revision token) {
    return atomic_load(token.current) != token.revision;
}

static inline const char *display_name(const Directory *d, int id) {
    return d->names + d->offsets[id];
}

static inline const char *filename(const Directory *d, int id) {
    const char *label = display_name(d, id);
    return d->items[id].separate_name ? label + strlen(label) + 1 : label;
}

typedef struct Reader Reader;

Directory *directory_create(void);
void directory_mtp(Directory *, const char *path, atomic_int *revision);
Directory *directory_snapshot(const Directory *);
void directory_release(Directory *);
bool directory_add(Directory *, const char *name, Item);
Reader *reader_open(const char *path, Directory *);
void reader_close(Reader *);
bool reader_batch(Reader *, Directory *, int limit, atomic_int *revision);
void reader_metadata(Reader *, Directory *, int id);
bool reader_changed(Reader *);

View *order_directory(Reader *, Directory *, Ordering, Revision);
View *order_matches(View *, const char *query, Revision);
// Highest key first. Equal keys fall back to the name.
View *order_ranked(Directory *, const uint64_t *keys, Revision);
int view_index(const View *, const char *name);
void view_release(View *);

// A nested search owns its walkers. Opening, ranking and closing belong to
// one session worker. Closing waits for filesystem calls in progress.
typedef struct Search Search;

Search *search_open(const char *root, bool hidden, const char *skip);
bool search_done(Search *);
// New rows, or NULL while there is nothing to add to an already answered request.
View *search_rank(Search *, const char *query, bool request, Revision, bool *failed);
void search_close(Search *);
