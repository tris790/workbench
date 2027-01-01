#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "internal.h"
#include "platform/system.h"
#include <errno.h>
#include <glib.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include "platform/native.h"
#include "platform/windows_paths.h"
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/inotify.h>
#endif
#endif

Directory *directory_create(void) {
    Directory *d = calloc(1, sizeof(*d));
    if (d) atomic_init(&d->refs, 1);
    return d;
}

void directory_release(Directory *d) {
    if (!d || atomic_fetch_sub(&d->refs, 1) != 1) return;
    free(d->items);
    free(d->offsets);
    free(d->names);
    free(d);
}

static bool reserve(Directory *d, int count, size_t bytes) {
    // Leave space for the sorted index, match buffers and the previous view
    // while a watched directory is being replaced.
    if (count > 4 * 1024 * 1024 || bytes > 128 * 1024 * 1024) {
        SDL_strlcpy(d->error, "Directory too large. Showing a partial listing.", sizeof d->error);
        return false;
    }
    if (count > d->capacity) {
        int capacity = SDL_max(256, SDL_max(count, d->capacity * 2));
        Item *items = realloc(d->items, capacity * sizeof(*items));
        if (!items) goto failed;
        d->items = items;
        uint32_t *offsets = realloc(d->offsets, (capacity + 1) * sizeof(*offsets));
        if (!offsets) goto failed;
        d->offsets = offsets;
        d->capacity = capacity;
    }
    if (bytes > d->reserved) {
        size_t reserved = SDL_max(4096u, SDL_max(bytes, d->reserved * 2));
        char *names = realloc(d->names, reserved);
        if (!names) goto failed;
        d->names = names;
        d->reserved = reserved;
    }
    return true;
failed:
    SDL_strlcpy(d->error, "Not enough memory to list this directory", sizeof d->error);
    return false;
}

Directory *directory_snapshot(const Directory *src) {
    Directory *d = directory_create();
    if (!d || !reserve(d, src->count, src->bytes)) {
        directory_release(d);
        return NULL;
    }
    SDL_strlcpy(d->error, src->error, sizeof d->error);
    if (src->count) {
        d->bytes = src->bytes;
        d->count = src->count;
        memcpy(d->names, src->names, d->bytes);
        memcpy(d->offsets, src->offsets, (d->count + 1) * sizeof(*d->offsets));
        memcpy(d->items, src->items, d->count * sizeof(*d->items));
    }
    return d;
}

bool directory_add(Directory *d, const char *name, Item item) {
    // Blood paths are UTF-8. Never publish a lossy replacement string that
    // could resolve to a different, valid file on the same POSIX volume.
    const char *end;
    if (!g_utf8_validate(name, -1, &end)) {
        SDL_strlcpy(d->error, "Skipped a name that cannot be represented in UTF-8", sizeof d->error);
        return true;
    }
    g_autofree char *nfc = g_str_is_ascii(name) ? NULL : g_utf8_normalize(name, -1, G_NORMALIZE_NFC);
    item.separate_name = nfc && strcmp(nfc, name);
    size_t extra = item.separate_name ? strlen(nfc) + 1 : 0;
    size_t bytes = (size_t)(end - name) + 1 + extra;
    if (!reserve(d, d->count + 1, d->bytes + bytes)) return false;
    d->items[d->count] = item;
    if (extra) memcpy(d->names + d->bytes, nfc, extra);
    memcpy(d->names + d->bytes + extra, name, bytes - extra);
    d->offsets[d->count++] = (uint32_t)d->bytes;
    d->bytes += bytes;
    d->offsets[d->count] = (uint32_t)d->bytes;
    return true;
}

typedef struct {
    Directory *directory;
    atomic_int *revision;
} MtpContext;

static bool mtp_item(void *opaque, const char *name, bool directory, uint64_t size, int64_t modified) {
    MtpContext *ctx = opaque;
    if (atomic_load(ctx->revision) < 0) return false;
    if (!name || !*name || !strcmp(name, ".") || !strcmp(name, "..") ||
        strchr(name, '/') || strchr(name, '\\')) return true;
    Item item = {.metadata = {.modified = modified, .size = size}, .ready = 1,
                 .directory = directory, .hidden = name[0] == '.'};
    return directory_add(ctx->directory, name, item);
}

void directory_mtp(Directory *d, const char *path, atomic_int *revision) {
    MtpContext ctx = {d, revision};
    if (!mtp_list(path, mtp_item, &ctx, d->error, sizeof d->error) && !d->error[0])
        SDL_strlcpy(d->error, "Phone storage is unavailable", sizeof d->error);
}

static bool dot_entry(const char *name) {
    return name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]));
}

#ifdef _WIN32

struct Reader {
    HANDLE search, watch;
    WIN32_FIND_DATAW data;
    wchar_t *path;
    WIN32_FILE_ATTRIBUTE_DATA initial;
    bool exists, first, wsl;
    uint64_t started, rescan;
    uint64_t checked;
};

static void windows_error(Directory *d, DWORD code) {
    wchar_t message[256];
    if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code,
                       0, message, 256, NULL)) {
        message[wcscspn(message, L"\r\n")] = L'\0';
        if (WideCharToMultiByte(CP_UTF8, 0, message, -1, d->error, sizeof d->error, NULL, NULL))
            return;
    }
    SDL_snprintf(d->error, sizeof d->error, "Windows error %lu", (unsigned long)code);
}

Reader *reader_open(const char *path, Directory *d) {
    Reader *r = calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->search = r->watch = INVALID_HANDLE_VALUE;
    r->started = SDL_GetTicks();
    r->wsl = wsl_share(path);
    r->path = native_path(path);
    if (!r->path) {
        SDL_strlcpy(d->error, "Invalid directory path", sizeof d->error);
        return r;
    }
    r->exists = GetFileAttributesExW(r->path, GetFileExInfoStandard, &r->initial);
    // A UNC share root can reject attribute queries even when share\* is
    // readable. Let enumeration report the actual error for network paths.
    if (!r->exists && strncmp(path, "//", 2) != 0) {
        windows_error(d, GetLastError());
        return r;
    }
    if (r->exists && !(r->initial.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        windows_error(d, ERROR_DIRECTORY);
        return r;
    }
    r->watch = FindFirstChangeNotificationW(r->path, FALSE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_ATTRIBUTES |
        FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_SECURITY);
    size_t n = wcslen(r->path);
    wchar_t *pattern = malloc((n + 3) * sizeof(*pattern));
    if (!pattern) {
        reader_close(r);
        return NULL;
    }
    memcpy(pattern, r->path, n * sizeof(*pattern));
    if (n && pattern[n-1] != L'\\' && pattern[n-1] != L'/') pattern[n++] = L'\\';
    pattern[n++] = L'*';
    pattern[n] = 0;
    r->search = FindFirstFileExW(pattern, FindExInfoBasic, &r->data, FindExSearchNameMatch,
                                 NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (r->search == INVALID_HANDLE_VALUE && (GetLastError() == ERROR_INVALID_PARAMETER ||
                                               GetLastError() == ERROR_NOT_SUPPORTED))
        r->search = FindFirstFileExW(pattern, FindExInfoBasic, &r->data, FindExSearchNameMatch, NULL, 0);
    if (r->search == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_NOT_FOUND)
        windows_error(d, GetLastError());
    free(pattern);
    r->first = true;
    return r;
}

bool reader_batch(Reader *r, Directory *d, int limit, atomic_int *revision) {
    if (r->search == INVALID_HANDLE_VALUE) return false;
    while (d->count < limit) {
        if (atomic_load(revision) < 0) return false;
        if (!r->first && !FindNextFileW(r->search, &r->data)) {
            DWORD code = GetLastError();
            if (code != ERROR_NO_MORE_FILES) windows_error(d, code);
            FindClose(r->search);
            r->search = INVALID_HANDLE_VALUE;
            return false;
        }
        r->first = false;
        WIN32_FIND_DATAW *f = &r->data;
        char name[4 * MAX_PATH];
        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, f->cFileName, -1, name,
                                 sizeof name, NULL, NULL)) {
            SDL_strlcpy(d->error, "Skipped a name that cannot be represented in UTF-8", sizeof d->error);
            continue;
        }
        if (dot_entry(name)) continue;
        DWORD flags = f->dwFileAttributes;
        uint64_t ticks = ((uint64_t)f->ftLastWriteTime.dwHighDateTime << 32)
                      | f->ftLastWriteTime.dwLowDateTime;
        Item item = {.directory = (flags & FILE_ATTRIBUTE_DIRECTORY) != 0,
                     .symlink = (flags & FILE_ATTRIBUTE_REPARSE_POINT) != 0,
                     .hidden = name[0] == '.' || (flags & FILE_ATTRIBUTE_HIDDEN) != 0,
                     .ready = 1,
                     .metadata = {(int64_t)(ticks / 10000000) - 11644473600LL,
                                  ((uint64_t)f->nFileSizeHigh << 32) | f->nFileSizeLow, ticks}};
        if (!directory_add(d, name, item)) return false;
    }
    return true;
}

void reader_metadata(Reader *r, Directory *d, int id) {
    // A listing already has both columns from WIN32_FIND_DATAW. Only nested
    // results need a lookup.
    Item *item = d->items + id;
    if (!r->path || atomic_load(&item->ready)) return;
    wchar_t *name = g_utf8_to_utf16(filename(d, id), -1, NULL, NULL, NULL);
    size_t n = wcslen(r->path), length = name ? wcslen(name) : 0;
    wchar_t *path = malloc((n + length + 2) * sizeof(*path));
    WIN32_FILE_ATTRIBUTE_DATA info;
    if (name && path) {
        memcpy(path, r->path, n * sizeof(*path));
        if (n && path[n-1] != L'\\' && path[n-1] != L'/') path[n++] = L'\\';
        for (size_t i = 0; i <= length; ++i) path[n + i] = name[i] == L'/' ? L'\\' : name[i];
        if (GetFileAttributesExW(path, GetFileExInfoStandard, &info)) {
            uint64_t ticks = ((uint64_t)info.ftLastWriteTime.dwHighDateTime << 32)
                          | info.ftLastWriteTime.dwLowDateTime;
            item->metadata = (Metadata){(int64_t)(ticks / 10000000) - 11644473600LL,
                                        ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow, ticks};
        }
    }
    free(path);
    g_free(name);
    atomic_store(&item->ready, 1);
}

bool reader_changed(Reader *r) {
    if (r->watch != INVALID_HANDLE_VALUE && WaitForSingleObject(r->watch, 0) != WAIT_TIMEOUT)
        return true;
    // Linux writers can bypass Windows notifications. Overwriting a file
    // need not change its parent timestamp either. Back off after slow scans.
    if (r->wsl) {
        uint64_t now = SDL_GetTicks();
        if (!r->rescan) r->rescan = now + SDL_max(3000ULL, (now - r->started) * 4);
        if (now >= r->rescan) return true;
    } else if (r->watch != INVALID_HANDLE_VALUE) return false;
    uint64_t now = SDL_GetTicks();
    if (!r->path || now - r->checked < 1000) return false;
    r->checked = now;
    WIN32_FILE_ATTRIBUTE_DATA current;
    bool exists = GetFileAttributesExW(r->path, GetFileExInfoStandard, &current);
    return exists != r->exists || (exists && (
        current.dwFileAttributes != r->initial.dwFileAttributes ||
        CompareFileTime(&current.ftLastWriteTime, &r->initial.ftLastWriteTime) != 0));
}

void reader_close(Reader *r) {
    if (r->search != INVALID_HANDLE_VALUE) FindClose(r->search);
    if (r->watch != INVALID_HANDLE_VALUE) FindCloseChangeNotification(r->watch);
    free(r->path);
    free(r);
}

#else

struct Reader {
    DIR *dir;
    const char *path;
    struct stat initial;
    bool exists;
    int watch;
    uint64_t checked;
};

Reader *reader_open(const char *path, Directory *d) {
    Reader *r = calloc(1, sizeof(*r));
    if (!r) return NULL;
    r->path = path;
    r->watch = -1;
    r->exists = stat(path, &r->initial) == 0;
    r->dir = opendir(path);
    if (!r->dir) {
        SDL_strlcpy(d->error, strerror(errno), sizeof d->error);
        return r;
    }
#ifdef __linux__
    r->watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (r->watch >= 0 && inotify_add_watch(r->watch, path, IN_CREATE | IN_DELETE | IN_ATTRIB |
          IN_CLOSE_WRITE | IN_MOVE | IN_DELETE_SELF | IN_MOVE_SELF) < 0) {
        close(r->watch);
        r->watch = -1;
    }
#endif
    return r;
}

static void inspect(int fd, const char *name, Item *item, bool classify) {
    struct stat info;
    item->metadata = (Metadata){0, UINT64_MAX};
    if (fstatat(fd, name, &info, AT_SYMLINK_NOFOLLOW) == 0) {
        item->metadata = (Metadata){info.st_mtime, (uint64_t)info.st_size};
        if (classify) {
            item->symlink = S_ISLNK(info.st_mode);
            item->directory = S_ISDIR(info.st_mode) ||
                (item->symlink && fstatat(fd, name, &info, 0) == 0 && S_ISDIR(info.st_mode));
        }
    }
    atomic_store(&item->ready, 1);
}

bool reader_batch(Reader *r, Directory *d, int limit, atomic_int *revision) {
    if (!r->dir) return false;
    while (d->count < limit) {
        if (atomic_load(revision) < 0) return false;
        errno = 0;
        struct dirent *e = readdir(r->dir);
        if (!e) {
            if (errno) SDL_strlcpy(d->error, strerror(errno), sizeof d->error);
            return false;
        }
        if (dot_entry(e->d_name)) continue;
        Item item = {.directory = e->d_type == DT_DIR, .symlink = e->d_type == DT_LNK,
                     .hidden = e->d_name[0] == '.'};
        if (item.symlink || e->d_type == DT_UNKNOWN)
            inspect(dirfd(r->dir), e->d_name, &item, true);
        if (!directory_add(d, e->d_name, item)) return false;
    }
    return true;
}

void reader_metadata(Reader *r, Directory *d, int id) {
    Item *item = d->items + id;
    if (r->dir && !atomic_load(&item->ready))
        inspect(dirfd(r->dir), filename(d, id), item, false);
}

bool reader_changed(Reader *r) {
#ifdef __linux__
    if (r->watch >= 0) {
        char events[4096];
        if (read(r->watch, events, sizeof events) > 0) return true;
    }
#endif
    // Network and FUSE filesystems can accept local watches yet fail to
    // deliver remote events. Also detect a lost mount or permission change.
    uint64_t now = SDL_GetTicks();
    if (now - r->checked < (r->watch < 0 ? 1000u : 3000u)) return false;
    r->checked = now;
    struct stat st;
    bool exists = stat(r->path, &st) == 0;
    if (!exists || !r->exists) return exists != r->exists;
    if (st.st_ino != r->initial.st_ino || st.st_dev != r->initial.st_dev ||
        st.st_ctime != r->initial.st_ctime || st.st_mtime != r->initial.st_mtime ||
        st.st_mode != r->initial.st_mode) return true;
#ifdef __APPLE__
    return st.st_mtimespec.tv_nsec != r->initial.st_mtimespec.tv_nsec ||
           st.st_ctimespec.tv_nsec != r->initial.st_ctimespec.tv_nsec;
#else
    return st.st_mtim.tv_nsec != r->initial.st_mtim.tv_nsec ||
           st.st_ctim.tv_nsec != r->initial.st_ctim.tv_nsec;
#endif
}

void reader_close(Reader *r) {
    if (r->watch >= 0) close(r->watch);
    if (r->dir) closedir(r->dir);
    free(r);
}

#endif
