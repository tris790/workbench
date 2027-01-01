#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum { SORT_NAME, SORT_SIZE, SORT_DATE, SORT_KIND } Sort;

typedef struct {
    const char *name;  // Exact name for addressing the entry.
    const char *label; // NFC for display and matching only.
    bool directory, symlink;
} Entry;

typedef struct {
    int64_t modified;
    uint64_t size; // UINT64_MAX while pending or unavailable
#ifdef _WIN32
    uint64_t write_ticks; // full FILETIME for preview invalidation
#endif
} Metadata;

typedef struct Browser Browser;

Browser *browser_create(void);
void browser_destroy(Browser *browser);
void browser_shutdown(void);

// Lightweight, read-only handle that keeps the current rows alive across requests.
// May be read by a worker. The owner releases it exactly once with browser_destroy.
Browser *browser_clone(Browser *browser);

// Except for cloned rows the API belongs to the UI thread. Use UTF-8 absolute
// paths and a basename-only query. Changing query/sort reuses the directory.
// A nested request searches every folder below the path. Entry names are then
// relative paths, best match first, and the sort is ignored.
void browser_request(Browser *, const char *path, const char *query, Sort sort, bool descending,
                     bool hidden, bool nested, bool refresh);
// Newline-separated folder names that later nested searches list without entering.
void browser_skip(const char *names);
bool browser_poll(Browser *);
void browser_visible(Browser *, int first, int count);
bool browser_busy(Browser *);
bool browser_done(Browser *);
bool browser_fresh(Browser *); // rows answer the latest request
const char *browser_error(Browser *);
int browser_count(Browser *);
bool browser_nested(Browser *); // names are relative paths
const char *browser_kind(const char *name);

// Entry names are valid until the next poll, request or destroy.
Entry browser_entry(Browser *, int position);
Metadata browser_metadata(Browser *, int position);
int browser_index(Browser *, const char *name);
