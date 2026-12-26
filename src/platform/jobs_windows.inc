#include "windows_paths.h"

// Hold traversed directories open without FILE_SHARE_DELETE. This prevents
// replacing a checked directory with a junction during a recursive job.
struct Directory {
    wchar_t *path;
    HANDLE handle;
    HANDLE search;
    char *name;
};
typedef struct {
    Kind kind;
    BY_HANDLE_FILE_INFORMATION info;
} Meta;

static bool windows_error(void) {
    DWORD code = GetLastError();
    if (code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS)
        return SDL_SetError("Destination already exists");
    if (code == ERROR_ACCESS_DENIED) return SDL_SetError("Access denied");
    return SDL_SetError("File operation failed (Windows error %lu)", (unsigned long)code);
}

static const char *filename(const char *path) {
    const char *last = path;
    for (; *path; ++path)
        if (*path == '/' || *path == '\\') last = path + 1;
    return last;
}

static wchar_t *path_for(Node n) {
    if (!n.parent) return native_path(n.name);
    size_t len = wcslen(n.parent->path);
    int extra = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, n.name, -1, NULL, 0);
    if (!extra) {
        windows_error();
        return NULL;
    }
    wchar_t *path = calloc(len + 1 + extra, sizeof(*path));
    if (!path) {
        SDL_OutOfMemory();
        return NULL;
    }
    memcpy(path, n.parent->path, len * sizeof(*path));
    if (len && path[len - 1] != L'\\') path[len++] = L'\\';
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, n.name, -1, path + len, extra);
    return path;
}

static bool inspect(Node n, Meta *m) {
    wchar_t *path = path_for(n);
    if (!path) return false;
    HANDLE h = CreateFileW(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    bool ok = (h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(h, &m->info)) || windows_error();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    free(path);
    if (!ok) return false;
    DWORD bits = m->info.dwFileAttributes;
    m->kind = (bits & FILE_ATTRIBUTE_REPARSE_POINT) ? LINK
              : (bits & FILE_ATTRIBUTE_DIRECTORY)   ? DIRECTORY
                                                    : REGULAR;
    return true;
}

static bool may_remove_tree(Node n) {
    wchar_t *path = path_for(n);
    if (!path) return false;
    wchar_t root[MAX_PATH];
    bool ok = GetVolumePathNameW(path, root, MAX_PATH) && wcslen(path) >= wcslen(root);
    if (ok && !wcsncmp(path, L"\\\\", 2) && wcsncmp(path, L"\\\\?\\", 4)) {
        wchar_t *share = wcschr(path + 2, L'\\');
        ok = share && wcschr(share + 1, L'\\');
    }
    free(path);
    return ok || SDL_SetError("Cannot remove a filesystem root");
}

static bool make_file(Node n) {
    wchar_t *path = path_for(n);
    if (!path) return false;
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    bool ok = (file != INVALID_HANDLE_VALUE && CloseHandle(file)) || windows_error();
    free(path);
    return ok;
}

static bool make_dir(Node n, bool staging) {
    (void)staging;
    wchar_t *path = path_for(n);
    if (!path) return false;
    bool ok = CreateDirectoryW(path, NULL) || windows_error();
    free(path);
    return ok;
}

static bool remove_empty(Node n) {
    wchar_t *path = path_for(n);
    if (!path) return false;
    bool ok = RemoveDirectoryW(path) || windows_error();
    free(path);
    return ok;
}

static bool same(const BY_HANDLE_FILE_INFORMATION *a, const BY_HANDLE_FILE_INFORMATION *b) {
    return a->dwVolumeSerialNumber == b->dwVolumeSerialNumber && a->nFileIndexHigh == b->nFileIndexHigh &&
           a->nFileIndexLow == b->nFileIndexLow;
}

static void prepare_cleanup(Directory *d) {
    (void)d;
}

static bool is_open(Directory *d, const Meta *m) {
    BY_HANDLE_FILE_INFORMATION info;
    return GetFileInformationByHandle(d->handle, &info) && same(&info, &m->info);
}

static bool erase_node(Node n, const Meta *m, bool cleanup) {
    Meta current;
    if (!inspect(n, &current)) return false;
    if (!same(&current.info, &m->info) ||
        (m->kind == REGULAR && CompareFileTime(&current.info.ftLastWriteTime, &m->info.ftLastWriteTime)))
        return SDL_SetError("Source changed");
    if (m->info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return remove_empty(n);
    wchar_t *path = path_for(n);
    if (!path) return false;
    if (cleanup && m->kind == REGULAR && (m->info.dwFileAttributes & FILE_ATTRIBUTE_READONLY))
        SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
    bool ok = DeleteFileW(path) || windows_error();
    free(path);
    return ok;
}

static bool available(Node n) {
    wchar_t *path = path_for(n);
    if (!path) return false;
    DWORD bits = GetFileAttributesW(path);
    bool ok = bits != INVALID_FILE_ATTRIBUTES ? SDL_SetError("Destination already exists")
                                              : GetLastError() == ERROR_FILE_NOT_FOUND || windows_error();
    free(path);
    return ok;
}

static bool open_dir(Node n, Directory *dir, bool follow) {
    dir->path = path_for(n);
    if (!dir->path) return false;
    dir->name = NULL;
    dir->search = INVALID_HANDLE_VALUE;
    DWORD flags = FILE_FLAG_BACKUP_SEMANTICS | (follow ? 0 : FILE_FLAG_OPEN_REPARSE_POINT);
    dir->handle = CreateFileW(dir->path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, flags, NULL);
    BY_HANDLE_FILE_INFORMATION info;
    if (dir->handle != INVALID_HANDLE_VALUE && GetFileInformationByHandle(dir->handle, &info) &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
        (follow || !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))) {
        if (n.parent) return true;
        // Some network providers cannot normalize the whole path. Keep the
        // opened UNC spelling for WSL and check ancestry by file identity.
        DWORD mode = 0;
        DWORD len = GetFinalPathNameByHandleW(dir->handle, NULL, 0, mode);
        if (!len && wsl_share(n.name)) {
            mode = FILE_NAME_OPENED;
            len = GetFinalPathNameByHandleW(dir->handle, NULL, 0, mode);
        }
        wchar_t *canonical = len ? calloc(len, sizeof(wchar_t)) : NULL;
        DWORD used = canonical ? GetFinalPathNameByHandleW(dir->handle, canonical, len, mode) : 0;
        if (used && used < len) {
            free(dir->path);
            dir->path = canonical;
            return true;
        }
        free(canonical);
    }
    if (dir->handle != INVALID_HANDLE_VALUE) CloseHandle(dir->handle);
    free(dir->path);
    return SDL_SetError("Folder unavailable or reparse point");
}

static void close_dir(Directory *dir) {
    if (dir->search != INVALID_HANDLE_VALUE) FindClose(dir->search);
    CloseHandle(dir->handle);
    free(dir->name);
    free(dir->path);
}

static bool next_name(Directory *dir, const char **name) {
    for (;;) {
        WIN32_FIND_DATAW found;
        *name = NULL;
        if (dir->search == INVALID_HANDLE_VALUE) {
            wchar_t *pattern = path_for((Node){dir, "*"});
            if (!pattern) return false;
            dir->search = FindFirstFileW(pattern, &found);
            DWORD code = GetLastError();
            free(pattern);
            if (dir->search == INVALID_HANDLE_VALUE) return code == ERROR_FILE_NOT_FOUND || windows_error();
        } else if (!FindNextFileW(dir->search, &found))
            return GetLastError() == ERROR_NO_MORE_FILES || windows_error();
        if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L"..")) continue;
        if (!dir->name && !(dir->name = malloc(1024))) return SDL_OutOfMemory();
        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, found.cFileName, -1, dir->name, 1024, NULL,
                                 NULL))
            return windows_error();
        *name = dir->name;
        return true;
    }
}

static bool outside_tree(const Meta *m, Directory *dir) {
    wchar_t *cursor = _wcsdup(dir->path);
    if (!cursor) return SDL_OutOfMemory();
    bool ok = true;
    while (wcslen(cursor) > 6) {
        HANDLE h = CreateFileW(cursor, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            ok = windows_error();
            break;
        }
        BY_HANDLE_FILE_INFORMATION st;
        if (!GetFileInformationByHandle(h, &st))
            ok = windows_error();
        else if (same(&st, &m->info))
            ok = SDL_SetError("Cannot copy into itself");
        CloseHandle(h);
        wchar_t *slash = wcsrchr(cursor, L'\\');
        if (!ok || !slash || slash <= cursor + 6) break;
        *slash = 0;
        if (!wcsncmp(cursor, L"\\\\?\\UNC\\", 8) && !wcschr(cursor + 8, L'\\')) break;
    }
    free(cursor);
    return ok;
}

static RenameResult rename_exclusive(Node from, Node to) {
    wchar_t *a = path_for(from), *b = path_for(to);
    RenameResult result = FAILED;
    if (a && b) {
        if (MoveFileExW(a, b, MOVEFILE_WRITE_THROUGH))
            result = MOVED;
        else {
            if (GetLastError() == ERROR_NOT_SAME_DEVICE) result = CROSS_VOLUME;
            windows_error();
        }
    }
    free(a);
    free(b);
    return result;
}

static bool finish_dir(Node n, const Meta *m, Directory *source) {
    (void)source;
    wchar_t *path = path_for(n);
    if (!path) return false;
    HANDLE h = CreateFileW(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    free(path);
    if (h == INVALID_HANDLE_VALUE) return windows_error();
    // Linux filesystems can expose creation time as read-only.
    bool ok = SetFileTime(h, &m->info.ftCreationTime, NULL, &m->info.ftLastWriteTime) ||
              SetFileTime(h, NULL, NULL, &m->info.ftLastWriteTime) || windows_error();
    CloseHandle(h);
    return ok;
}

static DWORD CALLBACK update_copy(LARGE_INTEGER total, LARGE_INTEGER done, LARGE_INTEGER stream,
                                  LARGE_INTEGER stream_done, DWORD number, DWORD reason, HANDLE from,
                                  HANDLE to, LPVOID user) {
    (void)total;
    (void)stream;
    (void)stream_done;
    (void)number;
    (void)reason;
    (void)from;
    (void)to;
    state.bytes = *(uint64_t *)user + (uint64_t)done.QuadPart;
    return stopped() ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}

static bool compare_streams(const wchar_t *from, const wchar_t *to) {
    HANDLE a = CreateFileW(from, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (a == INVALID_HANDLE_VALUE) return windows_error();
    HANDLE b = CreateFileW(to, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    bool ok = b != INVALID_HANDLE_VALUE || windows_error();
    while (ok) {
        DWORD n, m;
        if (stopped()) {
            ok = false;
            break;
        }
        if (!ReadFile(a, data[0], CHUNK, &n, NULL) || !ReadFile(b, data[1], CHUNK, &m, NULL))
            ok = windows_error();
        else if (n != m || memcmp(data[0], data[1], n))
            ok = SDL_SetError("Verification failed");
        else if (!n)
            break;
    }
    if (b != INVALID_HANDLE_VALUE) CloseHandle(b);
    CloseHandle(a);
    return ok;
}

static bool compare_files(const wchar_t *from, const wchar_t *to) {
    if (!compare_streams(from, to)) return false;
    // Named streams (e.g. NTFS metadata) can be lost on other filesystems.
    // Retain the source if the destination cannot represent all of them.
    WIN32_FIND_STREAM_DATA stream;
    HANDLE search = FindFirstStreamW(from, FindStreamInfoStandard, &stream, 0);
    if (search == INVALID_HANDLE_VALUE) {
        DWORD code = GetLastError();
        return code == ERROR_HANDLE_EOF || code == ERROR_INVALID_FUNCTION || code == ERROR_NOT_SUPPORTED ||
               code == ERROR_INVALID_PARAMETER || windows_error();
    }
    bool ok = true;
    do {
        if (!wcscmp(stream.cStreamName, L"::$DATA")) continue;
        size_t n = wcslen(stream.cStreamName) + 1;
        wchar_t *left = calloc(wcslen(from) + n, sizeof(wchar_t));
        wchar_t *right = calloc(wcslen(to) + n, sizeof(wchar_t));
        if (left && right) {
            wcscat(wcscpy(left, from), stream.cStreamName);
            wcscat(wcscpy(right, to), stream.cStreamName);
            ok = compare_streams(left, right);
        } else
            ok = SDL_OutOfMemory();
        free(left);
        free(right);
    } while (ok && FindNextStreamW(search, &stream));
    if (ok && GetLastError() != ERROR_HANDLE_EOF) ok = windows_error();
    FindClose(search);
    return ok;
}

static bool transfer(Node from, Node to, const Meta *m, bool verify) {
    if (m->kind == LINK) return SDL_SetError("Copying Windows reparse points is unsupported");
    wchar_t *a = path_for(from), *b = path_for(to);
    uint64_t start = state.bytes;
    bool ok = a && b &&
              (verify ? compare_files(a, b)
                      : CopyFileExW(a, b, update_copy, &start, NULL,
                                    COPY_FILE_FAIL_IF_EXISTS | COPY_FILE_COPY_SYMLINK) ||
                            windows_error());
    free(a);
    free(b);
    return ok;
}
