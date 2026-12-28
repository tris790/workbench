// Runs on the file job worker. Only regular files and directories are portable
// between the ZIP writer and the extractor. Never follow archived links.
#include "core/filetypes.h"
#include "archive_locale.h"
#include <archive.h>
#include <archive_entry.h>
#include <glib.h>

static bool archive_error(struct archive *a) {
    const char *why = archive_error_string(a);
    return SDL_SetError("%s", why ? why : "Archive operation failed");
}

static bool stream_entry(struct archive *reader, struct archive *writer, struct archive_entry *entry) {
    if (archive_write_header(writer, entry) != ARCHIVE_OK)
        return archive_error(writer);
    while (!stopped()) {
        la_ssize_t n = archive_read_data(reader, data[0], CHUNK);
        if (n < 0)
            return archive_error(reader);
        if (!n) {
            if (archive_write_finish_entry(writer) != ARCHIVE_OK)
                return archive_error(writer);
            state.files++;
            return true;
        }
        if (archive_write_data(writer, data[0], n) != n)
            return archive_error(writer);
        state.bytes += n;
    }
    return false;
}

static bool portable_entry(struct archive_entry *entry) {
    int type = archive_entry_filetype(entry);
    return ((type == AE_IFDIR || type == AE_IFREG) && !archive_entry_hardlink(entry) &&
            !archive_entry_symlink(entry)) ||
           SDL_SetError("Links and special files are unsupported");
}

static bool add_tree(struct archive *zip, const char *path) {
    size_t prefix = filename(path) - path;
    if (!path[prefix] || remote(path))
        return SDL_SetError("Select a local file or folder");
    struct archive *disk = archive_read_disk_new();
    archive_read_disk_set_symlink_physical(disk);
    archive_read_disk_set_behavior(disk, ARCHIVE_READDISK_NO_XATTR | ARCHIVE_READDISK_NO_ACL);
#ifdef _WIN32
    wchar_t *wide = native_path(path);
    int status = wide ? archive_read_disk_open_w(disk, wide) : ARCHIVE_FATAL;
    free(wide);
#else
    int status = archive_read_disk_open(disk, path);
#endif
    struct archive_entry *entry;
    while (status == ARCHIVE_OK && !stopped()) {
        status = archive_read_next_header(disk, &entry);
        if (status != ARCHIVE_OK)
            break;
        if (archive_read_disk_can_descend(disk)) {
            status = archive_read_disk_descend(disk);
            if (status != ARCHIVE_OK)
                break;
        }
#ifdef _WIN32
        const wchar_t *native = archive_entry_pathname_w(entry);
        g_autofree char *full = native ? g_utf16_to_utf8((const gunichar2 *)native, -1, NULL, NULL, NULL) : NULL;
        if (full && !windows_drop_path(full)) {
            SDL_SetError("Unsupported archive path");
            break;
        }
#else
        const char *full = archive_entry_pathname(entry);
#endif
        if (!full || !g_utf8_validate(full, -1, NULL) || strncmp(full, path, prefix) ||
            strchr(full + prefix, '\\')) {
            SDL_SetError("Unsupported archive path");
            break;
        }
#ifdef _WIN32
        g_autofree gunichar2 *relative = g_utf8_to_utf16(full + prefix, -1, NULL, NULL, NULL);
        archive_entry_copy_pathname_w(entry, (const wchar_t *)relative);
#else
        g_autofree char *relative = g_strdup(full + prefix);
        archive_entry_copy_pathname(entry, relative);
#endif
        if (!portable_entry(entry) || !stream_entry(disk, zip, entry))
            break;
    }
    if (status < ARCHIVE_OK)
        archive_error(disk);
    archive_read_free(disk);
    return status == ARCHIVE_EOF;
}

static bool compress_selection(Job *job, const char *first, const char *output) {
    struct archive *zip = archive_write_new();
    bool ok = archive_write_set_format_zip(zip) == ARCHIVE_OK;
#ifdef _WIN32
    // Encode wide entry names as UTF-8 independently of the Windows code page.
    ok = ok && archive_write_set_format_option(zip, "zip", "hdrcharset", "UTF-8") == ARCHIVE_OK;
    wchar_t *wide = native_path(output);
    ok = ok && wide && archive_write_open_filename_w(zip, wide) == ARCHIVE_OK;
    free(wide);
#else
    // A UTF-8 LC_CTYPE sets ZIP bit 11 without running the name through
    // another charset conversion that can rewrite decomposed spellings.
    ok = ok && archive_write_open_filename(zip, output) == ARCHIVE_OK;
#endif
    if (!ok)
        archive_error(zip);
    for (int i = 0; ok && i < job->count; i++) {
        const char *path = !i ? first : job->next ? job->next(job->ctx) : job->sources[i];
        if (!path) {
            ok = SDL_SetError("Selection changed");
            break;
        }
        SDL_snprintf(state.message, sizeof state.message, "Compressing %s", filename(path));
        ok = add_tree(zip, path);
        if (ok) state.completed++;
    }
    if (archive_write_close(zip) != ARCHIVE_OK && ok)
        ok = archive_error(zip);
    archive_write_free(zip);
    return ok;
}

static bool extract_archive(const char *path, const char *dir) {
    const char *dot = strrchr(filename(path), '.');
    const char *ext = dot ? dot + 1 : "";
    int filter = extension_in(ext, "gz tgz")         ? ARCHIVE_FILTER_GZIP
                 : extension_in(ext, "bz2 tbz tbz2") ? ARCHIVE_FILTER_BZIP2
                 : extension_in(ext, "xz txz")       ? ARCHIVE_FILTER_XZ
                 : extension_in(ext, "zst")          ? ARCHIVE_FILTER_ZSTD
                                                     : ARCHIVE_FILTER_NONE;
    struct archive *in = archive_read_new(), *out = archive_write_disk_new();
    archive_write_disk_set_options(out, ARCHIVE_EXTRACT_SECURE_SYMLINKS | ARCHIVE_EXTRACT_SECURE_NODOTDOT |
                                            ARCHIVE_EXTRACT_NO_OVERWRITE);
    archive_read_support_format_all(in);
    if (filter != ARCHIVE_FILTER_NONE)
        archive_read_support_format_raw(in);
    // A warning can indicate an external decompressor. Only allow built-in filters.
    bool ok = archive_read_support_filter_by_code(in, filter) == ARCHIVE_OK;
#ifdef _WIN32
    wchar_t *wide = native_path(path);
    ok = ok && wide && archive_read_open_filename_w(in, wide, CHUNK) == ARCHIVE_OK;
    free(wide);
#else
    ok = ok && archive_read_open_filename(in, path, CHUNK) == ARCHIVE_OK;
#endif
    if (!ok)
        archive_error(in);
    if (ok)
        ok = make_dir((Node){NULL, dir}, true);
    while (ok && !stopped()) {
        struct archive_entry *entry;
        int status = archive_read_next_header(in, &entry);
        if (status == ARCHIVE_EOF)
            break;
        if (status != ARCHIVE_OK) {
            ok = archive_error(in);
            break;
        }
        const char *name = archive_entry_pathname_utf8(entry);
        if (!name || !g_utf8_validate(name, -1, NULL) || !*name || *name == '/' ||
            strchr(name, '\\') || strchr(name, ':') ||
            !strcmp(name, "..") || !strncmp(name, "../", 3) || strstr(name, "/../") ||
            g_str_has_suffix(name, "/..")) {
            ok = SDL_SetError("Unsafe archive path");
            break;
        }
        if (!portable_entry(entry)) {
            ok = false;
            break;
        }
        if (archive_format(in) == ARCHIVE_FORMAT_RAW) {
            if (archive_filter_code(in, 0) != filter) {
                ok = SDL_SetError("Invalid compressed file");
                break;
            }
            name = "data";
        }
        g_autofree char *dest = g_build_filename(dir, name, NULL);
        // The archive reader or volume may normalize two spellings to the
        // same name. NO_OVERWRITE can silently skip an empty second file.
        if (archive_entry_filetype(entry) == AE_IFREG && g_file_test(dest, G_FILE_TEST_EXISTS)) {
            ok = SDL_SetError("Archive contains conflicting filenames: %s", name);
            break;
        }
#ifdef _WIN32
        wchar_t *target = native_path(dest);
        if (!target) {
            ok = false;
            break;
        }
        archive_entry_copy_pathname_w(entry, target);
        free(target);
#else
        archive_entry_copy_pathname(entry, dest);
#endif
        archive_entry_set_perm(entry, archive_entry_filetype(entry) == AE_IFDIR ? 0700 : 0600);
        ok = stream_entry(in, out, entry);
    }
    if (archive_write_close(out) != ARCHIVE_OK && ok)
        ok = archive_error(out);
    archive_write_free(out);
    archive_read_free(in);
    return ok && !state.cancelled;
}

// Build privately beside the destination and publish only a complete result.
static bool archive_job(Job *job, char **published) {
    g_auto(ArchiveLocale) locale = archive_locale();
    const char *first = job->next ? job->next(job->ctx) : job->sources[0];
    if (!first || !*filename(first) || remote(first))
        return SDL_SetError("Select a local file or folder");
    bool extract = job->op == OP_DECOMPRESS;
    SDL_snprintf(state.message, sizeof state.message, "%s %s", extract ? "Decompressing" : "Compressing",
                 filename(first));
    g_autofree char *name = job->count == 1 ? g_strconcat(first, extract ? ".extracted" : ".zip", NULL)
                                            : g_build_filename(job->destination, "Archive.zip", NULL);
    Node to = {NULL, name};
    if (!available(to))
        return false;
    g_autofree char *parent = g_path_get_dirname(name);
    g_autofree char *temp = g_build_filename(parent, ".workbench2-XXXXXX", NULL);
    if (!g_mkdtemp(temp))
        return SDL_SetError("Cannot create archive staging folder");
    Node stage = {NULL, temp};
    Directory scratch;
    Meta created;
    if (!inspect(stage, &created) || !open_dir(stage, &scratch, false)) {
        remove_empty(stage);
        return false;
    }
    if (!is_open(&scratch, &created)) {
        close_dir(&scratch);
        return SDL_SetError("Staging directory replaced");
    }
    g_autofree char *output = g_build_filename(temp, "item", NULL);
    Node payload = {&scratch, "item"};
    bool ok = extract ? extract_archive(first, output) : compress_selection(job, first, output);
    ok = ok && !stopped() && rename_exclusive(payload, to) == MOVED;
    char reason[1024];
    SDL_strlcpy(reason, SDL_GetError(), sizeof reason);
    if (!ok && !available(payload))
        visit(payload, (Node){0}, DISCARD, 0);
    close_dir(&scratch);
    if (!erase_node(stage, &created, true))
        return SDL_SetError("Partial archive left in %s", temp);
    if (ok) *published = g_steal_pointer(&name);
    return ok || SDL_SetError("%s", reason);
}
