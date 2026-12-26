#ifdef _WIN32
#include <shellapi.h>

static bool empty_trash(void) {
    if (stopped()) return false;
    SHQUERYRBINFO info = {.cbSize = sizeof(info)};
    if (SUCCEEDED(SHQueryRecycleBinW(NULL, &info)) && !info.i64NumItems) return true;
    HRESULT hr = SHEmptyRecycleBinW(NULL, NULL, SHERB_NOCONFIRMATION | SHERB_NOSOUND);
    return SUCCEEDED(hr) || SDL_SetError("Cannot empty Recycle Bin (0x%08lx)", (unsigned long)hr);
}
#else
#include <gio/gio.h>

static bool open_trash_dir(Node node, Directory *dir) {
    struct stat st;
    if (fstatat(base(node), node.name, &st, AT_SYMLINK_NOFOLLOW))
        return errno == ENOENT || io_error();
    return open_dir(node, dir, false);
}

// Keep the trash directories themselves. Open each component below the
// user's data directory without following symlinks, including the info dir.
static bool empty_local_trash(void) {
#ifdef __APPLE__
    g_autofree char *path = g_build_filename(g_get_home_dir(), ".Trash", NULL);
#else
    g_autofree char *path = g_build_filename(g_get_user_data_dir(), "Trash", NULL);
#endif
    Directory root = {0};
    if (!g_path_is_absolute(path)) return SDL_SetError("Invalid Trash path");
    if (!open_trash_dir((Node){NULL, path}, &root)) return false;
    if (!root.stream) return true;
    bool ok = true;
#ifdef __APPLE__
    Directory files = root;
#else
    Directory files = {0}, info = {0};
    ok = open_trash_dir((Node){&root, "files"}, &files);
    if (!ok || !files.stream) {
        close_dir(&root);
        return ok;
    }
    ok = open_trash_dir((Node){&root, "info"}, &info);
#endif
    const char *name;
    while (ok && (ok = next_name(&files, &name)) && name) {
        ok = visit((Node){&files, name}, (Node){0}, ERASE, 0);
#ifndef __APPLE__
        if (ok && info.stream) {
            g_autofree char *record = g_strconcat(name, ".trashinfo", NULL);
            if (unlinkat(dirfd(info.stream), record, 0) && errno != ENOENT) ok = io_error();
        }
#endif
    }
#ifndef __APPLE__
    if (info.stream) close_dir(&info);
    close_dir(&files);
#endif
    close_dir(&root);
    return ok;
}

static bool empty_trash(void) {
    // GVfs aggregates Trash across mounted volumes. Minimal desktops may
    // provide only local GIO, which still implements moving files to Trash.
    g_autoptr(GFile) root = g_file_new_for_uri("trash:///");
    g_autoptr(GError) error = NULL;
    g_autoptr(GFileEnumerator) items = g_file_enumerate_children(
        root, G_FILE_ATTRIBUTE_STANDARD_NAME, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, &error);
    if (!items && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))
        return empty_local_trash();
    while (items && !stopped()) {
        GFile *child = NULL;
        if (!g_file_enumerator_iterate(items, NULL, &child, NULL, &error) || !child) break;
        if (!g_file_delete(child, NULL, &error)) break;
        state.files++;
    }
    return !error || SDL_SetError("%s", error->message);
}
#endif
