#pragma once

#include "browser.h"
#include <stdatomic.h>
#include <SDL3/SDL.h>

typedef struct {
    Metadata metadata;
    atomic_int ready;
    bool directory, symlink, hidden;
    unsigned char kind; // Worker-only sort key.
} Item;

// Names are packed once per scan. Offsets include a sentinel after the last
// terminator, so the matcher can borrow arbitrary batches without copying.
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
    bool done;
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

static inline const char *filename(const Directory *d, int id) {
    return d->names + d->offsets[id];
}

typedef struct Reader Reader;

Directory *directory_create(void);
void directory_mtp(Directory *, const char *path, atomic_int *revision);
Directory *directory_snapshot(const Directory *);
void directory_release(Directory *);
Reader *reader_open(const char *path, Directory *);
void reader_close(Reader *);
bool reader_batch(Reader *, Directory *, int limit, atomic_int *revision);
void reader_metadata(Reader *, Directory *, int id);
bool reader_changed(Reader *);

View *order_directory(Reader *, Directory *, Ordering, Revision);
View *order_matches(View *, const char *query, Revision);
int view_index(const View *, const char *name);
void view_release(View *);
