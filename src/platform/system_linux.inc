#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <gio/gdesktopappinfo.h>
#include <gio/gunixmounts.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

static char process_state(int pid) {
    g_autofree char *path = g_strdup_printf("/proc/%d/stat", pid);
    g_autofree char *line = NULL;
    if (!g_file_get_contents(path, &line, NULL, NULL)) return 'X';
    const char *name_end = strrchr(line, ')');
    return name_end && name_end[1] ? name_end[2] : 'X';
}

// Stop a new app before looking for children, so that it cannot add more. The
// signal is asynchronous. A fork in progress can still finish until it lands.
static void pause_tree(int pid, GArray *pids) {
    if (pids->len >= 256 || strchr("ZX", process_state(pid)) || kill(pid, SIGSTOP)) return;
    g_array_append_val(pids, pid);
    for (int i = 0; i < 100 && !strchr("TtZX", process_state(pid)); i++) g_usleep(100);
    g_autofree char *tasks = g_strdup_printf("/proc/%d/task", pid);
    g_autoptr(GDir) dir = g_dir_open(tasks, 0, NULL);
    const char *task;
    while (dir && (task = g_dir_read_name(dir))) {
        g_autofree char *path = g_build_filename(tasks, task, "children", NULL);
        g_autofree char *children = NULL;
        if (!g_file_get_contents(path, &children, NULL, NULL)) continue;
        char *next = children;
        for (int child; (child = (int)strtol(next, &next, 10)) > 0;) pause_tree(child, pids);
    }
}

// Systemd and desktop task managers account for apps by unit. A child stays
// in Workbench's unit by default, so its memory and CPU, and those of anything
// started from a terminal, would count as Workbench even after it exits. Give
// each app its own scope. Without systemd the call fails and nothing changes.
// The move takes around 10 ms. Pause the app meanwhile and include children it
// already has, or the real program behind a wrapper script could stay behind.
static void move_to_scope(const char *app_id, int pid) {
    if (!app_id || pid <= 0) return;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return;
    // GIO otherwise ends this process if the session bus goes away.
    g_dbus_connection_set_exit_on_close(bus, FALSE);
    // Naming follows app[-launcher]-ApplicationID-RANDOM.scope. Dashes separate
    // the fields, so escape them and anything else systemd rejects in the ID.
    g_autoptr(GString) unit = g_string_new("app-workbench2-");
    for (const char *c = app_id; *c; c++) {
        if (g_ascii_isalnum(*c) || *c == '_' || *c == '.') g_string_append_c(unit, *c);
        else g_string_append_printf(unit, "\\x%02x", (unsigned char)*c);
    }
    g_string_append_printf(unit, "-%d.scope", pid);
    g_autoptr(GArray) pids = g_array_new(FALSE, FALSE, sizeof(int));
    pause_tree(pid, pids);
    GVariantBuilder props;
    g_variant_builder_init(&props, G_VARIANT_TYPE("a(sv)"));
    g_variant_builder_add(&props, "(sv)", "PIDs",
        g_variant_new_fixed_array(G_VARIANT_TYPE_UINT32, pids->data, pids->len, sizeof(int)));
    g_variant_builder_add(&props, "(sv)", "Slice", g_variant_new_string("app.slice"));
    g_variant_builder_add(&props, "(sv)", "CollectMode", g_variant_new_string("inactive-or-failed"));
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(bus, "org.freedesktop.systemd1",
        "/org/freedesktop/systemd1", "org.freedesktop.systemd1.Manager", "StartTransientUnit",
        g_variant_new("(ssa(sv)a(sa(sv)))", unit->str, "fail", &props, NULL),
        G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NO_AUTO_START, 500, NULL, NULL);
    // Resume children first, so that no parent notices a stopped child.
    for (int i = (int)pids->len - 1, tries = 0; i >= 0; i--) {
        int member = g_array_index(pids, int, i);
        g_autofree char *status = g_strdup_printf("/proc/%d/cgroup", member);
        for (; reply && tries < 250; tries++) {
            g_autofree char *group = NULL;
            if (!g_file_get_contents(status, &group, NULL, NULL) || strstr(group, unit->str)) break;
            g_usleep(1000);
        }
        kill(member, SIGCONT);
    }
}

static char *desktop_id(GAppInfo *app) {
    const char *id = app ? g_app_info_get_id(app) : NULL;
    if (!id) return NULL;
    return g_strndup(id, strlen(id) - (g_str_has_suffix(id, ".desktop") ? strlen(".desktop") : 0));
}

static void app_launched(GAppLaunchContext *context, GAppInfo *app, GVariant *data, void *unused) {
    (void)context;
    (void)unused;
    gint32 pid = 0;
    // D-Bus activated apps have no PID here and already run in their own unit.
    if (!data || !g_variant_lookup(data, "pid", "i", &pid)) return;
    g_autofree char *id = desktop_id(app);
    move_to_scope(id ? id : "app", pid);
}

static GAppLaunchContext *launch_context(void) {
    GAppLaunchContext *context = g_app_launch_context_new();
    g_signal_connect(context, "launched", G_CALLBACK(app_launched), NULL);
    return context;
}

bool open_default(const char *path, char *error, int capacity) {
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_autofree char *uri = g_file_get_uri(file);
    g_autoptr(GAppLaunchContext) context = launch_context();
    g_autoptr(GError) err = NULL;
    bool ok = g_app_info_launch_default_for_uri(uri, context, &err);
    if (!ok) SDL_SetError("%s", err->message);
    return result(ok, error, capacity);
}

static bool text_handler(GAppInfo *app) {
    if (!app) return false;
    const char *categories = G_IS_DESKTOP_APP_INFO(app)
        ? g_desktop_app_info_get_categories(G_DESKTOP_APP_INFO(app)) : NULL;
    if (categories && strstr(categories, "WebBrowser;")) return false;
    const char *const *types = g_app_info_get_supported_types(app);
    return !types || !g_strv_contains(types, "x-scheme-handler/http");
}

static GAppInfo *text_editor(void) {
    // Select by plain text first. Passing the URI to the default launcher would
    // ask the desktop to choose again based on the .json extension.
    g_autoptr(GAppInfo) app = g_app_info_get_default_for_type("text/plain", FALSE);
    if (!text_handler(app)) {
        g_clear_object(&app);
        GList *handlers = g_app_info_get_all_for_type("text/plain");
        for (GList *it = handlers; it && !app; it = it->next)
            if (text_handler(it->data)) app = g_object_ref(it->data);
        g_list_free_full(handlers, g_object_unref);
    }
    return g_steal_pointer(&app);
}

bool open_text_editor(const char *path, char *error, int capacity) {
    g_autoptr(GAppInfo) app = text_editor();
    if (!app)
        return result(SDL_SetError("No text editor found. Set editor in config.json."), error, capacity);
    g_autoptr(GFile) file = g_file_new_for_path(path);
    GList files = {.data = file};
    g_autoptr(GAppLaunchContext) context = launch_context();
    g_autoptr(GError) err = NULL;
    bool ok = g_app_info_launch(app, &files, context, &err);
    if (!ok) SDL_SetError("%s", err->message);
    return result(ok, error, capacity);
}

#include "app_icons_linux.inc"

TrashResult native_trash(const char *path, char **recycled) {
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_autoptr(GError) err = NULL;
    // Follow the exact directory entry across GIO's rename, even when Trash
    // already contains several items with this name. Never guess by basename.
    int fd = open(path, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    bool ok = g_file_trash(file, NULL, &err);
    if (fd >= 0) {
        if (ok) {
            char link[64];
            SDL_snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
            g_autofree char *dest = g_file_read_link(link, NULL);
            if (dest && strcmp(dest, path)) *recycled = strdup(dest);
        }
        close(fd);
    }
    if (ok) return TRASH_DONE;
    if (g_error_matches(err, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)) return TRASH_UNSUPPORTED;
    SDL_SetError("%s", err->message);
    return TRASH_FAILED;
}

// Look up the block device, never the mountpoint, until we know the
// filesystem is local. Even access() can wait on a disconnected network share.
static void volume_info(Device *d, const char *source, const char *type) {
    if (!d) return;
    struct stat st;
    if (g_str_has_prefix(source, "/dev/") && stat(source, &st) == 0 && S_ISBLK(st.st_mode)) {
        char node[80];
        SDL_snprintf(node, sizeof node, "/sys/dev/block/%u:%u", major(st.st_rdev), minor(st.st_rdev));
        g_autofree char *link = g_file_read_link(node, NULL);
        // USB mass storage can report itself as a fixed drive.
        if (link && strstr(link, "/usb")) d->kind = "USB";
    } else if (strcmp(type, "zfs") && strcmp(type, "overlay") && strcmp(type, "tmpfs")) {
        if (strchr(source, ':') || g_str_has_prefix(source, "//") ||
            g_str_has_prefix(type, "nfs") || !strcmp(type, "cifs") || !strcmp(type, "smb3"))
            d->kind = "Network";
        return;
    }
    struct statvfs fs;
    if (statvfs(d->path, &fs) == 0)
        capacity(d, fs.f_blocks, fs.f_bavail, fs.f_frsize ? fs.f_frsize : fs.f_bsize);
}

static void mounted(Devices *dev) {
    Device *root = add_device(dev, "Drive", "System", "/", "/", false);
#if GLIB_CHECK_VERSION(2, 84, 0)
    GList *mounts = g_unix_mount_entries_get(NULL);
    for (GList *it = mounts; it; it = it->next) {
        GUnixMountEntry *mount = it->data;
        const char *path = g_unix_mount_entry_get_mount_path(mount);
        const char *source = g_unix_mount_entry_get_device_path(mount);
        const char *type = g_unix_mount_entry_get_fs_type(mount);
        bool skip = g_unix_mount_entry_is_system_internal(mount);
        bool ro = g_unix_mount_entry_is_readonly(mount);
#else
    GList *mounts = g_unix_mounts_get(NULL);
    for (GList *it = mounts; it; it = it->next) {
        GUnixMountEntry *mount = it->data;
        const char *path = g_unix_mount_get_mount_path(mount);
        const char *source = g_unix_mount_get_device_path(mount);
        const char *type = g_unix_mount_get_fs_type(mount);
        bool skip = g_unix_mount_is_system_internal(mount);
        bool ro = g_unix_mount_is_readonly(mount);
#endif
        if (root && !strcmp(path, "/")) {
            root->read_only = ro;
            volume_info(root, source, type);
        } else if (!skip && !g_str_has_prefix(path, "/run/user/")) {
            g_autofree char *label = g_path_get_basename(path);
            volume_info(add_device(dev, "Drive", label, path, path, ro), source, type);
        }
    }
#if GLIB_CHECK_VERSION(2, 84, 0)
    g_list_free_full(mounts, (GDestroyNotify)g_unix_mount_entry_free);
#else
    g_list_free_full(mounts, (GDestroyNotify)g_unix_mount_free);
#endif
    g_autofree char *fuse = g_build_filename(g_get_user_runtime_dir(), "gvfs", NULL);
    g_autoptr(GDir) dir = g_dir_open(fuse, 0, NULL);
    if (!dir) return;
    const char *name;
    while ((name = g_dir_read_name(dir))) {
        g_autofree char *path = g_build_filename(fuse, name, NULL);
        bool phone = g_str_has_prefix(name, "mtp:") || g_str_has_prefix(name, "gphoto2:") ||
                     g_str_has_prefix(name, "afc:");
        add_device(dev, phone ? "Phone" : "Network", name, phone ? "Phone · GVfs" : "GVfs", path, false);
    }
}

// KDE exposes phones as D-Bus objects, not POSIX mounts. Keep object handles
// within a request so a disconnect can never leave an open device in the UI.
#define SERVICE "org.kde.kmtpd5"
#define DEV "org.kde.kmtp.Device"
#define STORE "org.kde.kmtp.Storage"
static GVariant *call(GDBusConnection *bus, const char *path, const char *iface, const char *method,
                      GVariant *params, const char *reply) {
    g_autoptr(GError) err = NULL;
    GVariant *v = g_dbus_connection_call_sync(bus, SERVICE, path, iface, method, params,
                                              G_VARIANT_TYPE(reply), G_DBUS_CALL_FLAGS_NONE,
                                              !strcmp(method, "listDevices") ? 2000 : 15000, NULL, &err);
    if (!v) SDL_SetError("%s", err->message);
    return v;
}

static char *property(GDBusConnection *bus, const char *path, const char *iface, const char *key) {
    g_autoptr(GVariant) reply =
        call(bus, path, "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", iface, key), "(v)");
    if (!reply) return NULL;
    g_autoptr(GVariant) val = NULL;
    g_variant_get(reply, "(v)", &val);
    if (!g_variant_is_of_type(val, G_VARIANT_TYPE_STRING)) return NULL;
    return g_variant_dup_string(val, NULL);
}

static char *component(GDBusConnection *bus, const char *obj, bool phone) {
    g_autofree char *label = property(bus, obj, phone ? DEV : STORE, phone ? "friendlyName" : "description");
    if (label) g_strdelimit(label, "/\\", '_');
    if (!phone) return g_strdup(safe_name(label) ? label : strrchr(obj, '/') + 1);
    g_autofree char *udi = property(bus, obj, DEV, "udi");
    return g_strdup_printf("%s [%08x]", safe_name(label) ? label : "Phone",
                           g_str_hash(udi && *udi ? udi : obj));
}

static bool list_files(GDBusConnection *bus, const char *obj, const char *path, MtpEmit emit, void *ctx) {
    g_autoptr(GVariant) reply =
        call(bus, obj, STORE, "getFilesAndFolders", g_variant_new("(s)", path), "(a(uuustxs)i)");
    if (!reply) return false;
    gint status;
    g_variant_get_child(reply, 1, "i", &status);
    if (status) return SDL_SetError("Phone folder unavailable");
    g_autoptr(GVariant) files = g_variant_get_child_value(reply, 0);
    GVariantIter it;
    g_variant_iter_init(&it, files);
    const char *name, *mime;
    guint64 size;
    gint64 modified;
    while (g_variant_iter_next(&it, "(uuu&stx&s)", NULL, NULL, NULL, &name, &size, &modified, &mime)) {
        if (safe_name(name) && !emit(ctx, name, !strcmp(mime, "inode/directory"), size, modified)) break;
    }
    return true;
}

// Resolve each component against the service instead of turning untrusted
// path text into D-Bus object names or arbitrary GIO URIs.
static bool resolve(GDBusConnection *bus, const char *path, MtpEmit emit, void *ctx, char **storage,
                    const char **relative) {
    if (!g_str_has_prefix(path, "mtp:/") || !g_utf8_validate(path, -1, NULL))
        return SDL_SetError("Invalid MTP path");
    const char *part = path + 5;
    g_autofree char *obj = g_strdup("/modules/kmtpd");
    for (int level = 0; level < 2; level++) {
        g_autoptr(GVariant) reply = call(bus, obj, level ? DEV : "org.kde.kmtp.Daemon",
                                         level ? "listStorages" : "listDevices", NULL, "(ao)");
        if (!reply) return false;
        g_autoptr(GVariant) children = g_variant_get_child_value(reply, 0);
        const char *slash = strchr(part, '/');
        g_autofree char *wanted = g_strndup(part, slash ? (size_t)(slash - part) : strlen(part));
        GVariantIter iter;
        g_variant_iter_init(&iter, children);
        const char *child, *match = NULL;
        if (level && !g_variant_n_children(children))
            return SDL_SetError("Unlock the phone and enable file transfer");
        while (g_variant_iter_next(&iter, "&o", &child)) {
            g_autofree char *name = component(bus, child, !level);
            if (!*part && emit) {
                if (!emit(ctx, name, true, 0, 0)) break;
            } else if (!strcmp(name, wanted)) {
                if (match) return SDL_SetError("Ambiguous device or storage");
                match = child;
            }
        }
        if (!*part && emit) return true;
        if (!match) return SDL_SetError("Device unavailable or locked");
        g_free(obj);
        obj = g_strdup(match);
        if (level) {
            if (emit) return list_files(bus, obj, slash ? slash : "/", emit, ctx);
            *storage = g_steal_pointer(&obj);
            *relative = slash ? slash : "/";
            return true;
        }
        part = slash ? slash + 1 : "";
    }
    return false;
}

bool mtp_list(const char *path, MtpEmit emit, void *ctx, char *error, int capacity) {
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return result(SDL_SetError("No desktop session"), error, capacity);
    return result(resolve(bus, path, emit, ctx, NULL, NULL), error, capacity);
}

typedef struct {
    bool done, success;
    guint64 received;
    gint64 activity;
    bool (*progress)(uint64_t);
} Transfer;

static void copy_signal(GDBusConnection *bus, const char *sender, const char *obj, const char *iface,
                        const char *signal, GVariant *params, gpointer ptr) {
    (void)bus;
    (void)sender;
    (void)obj;
    (void)iface;
    Transfer *t = ptr;
    if (!strcmp(signal, "copyFinished")) {
        gint code;
        g_variant_get(params, "(i)", &code);
        t->success = code == 0;
        t->done = true;
    } else if (!strcmp(signal, "copyProgress")) {
        guint64 now;
        g_variant_get(params, "(tt)", &now, NULL);
        if (now > t->received) {
            t->progress(now - t->received);
            t->received = now;
            t->activity = g_get_monotonic_time();
        }
    }
}

// The service owns the descriptor until copyFinished. Its API only supports
// cancellation between files, never delete a phone object to fake a rollback.
static bool send_fd(GDBusConnection *bus, const char *storage, bool upload, int fd, const char *path,
                    bool (*progress)(uint64_t)) {
    g_autoptr(GUnixFDList) list = g_unix_fd_list_new();
    g_autoptr(GError) error = NULL;
    if (g_unix_fd_list_append(list, fd, &error) < 0) return SDL_SetError("%s", error->message);
    g_autoptr(GMainContext) loop = g_main_context_new();
    g_main_context_push_thread_default(loop);
    Transfer status = {.progress = progress, .activity = g_get_monotonic_time()};
    guint id = g_dbus_connection_signal_subscribe(bus, SERVICE, STORE, NULL, storage, NULL,
                                                  G_DBUS_SIGNAL_FLAGS_NONE, copy_signal, &status, NULL);
    g_autoptr(GVariant) reply = g_dbus_connection_call_with_unix_fd_list_sync(
        bus, SERVICE, storage, STORE, upload ? "sendFileFromFileDescriptor" : "getFileToFileDescriptor",
        g_variant_new("(hs)", 0, path), G_VARIANT_TYPE("(i)"), G_DBUS_CALL_FLAGS_NONE, 15000, list, NULL,
        NULL, &error);
    gint code = -1;
    if (reply) g_variant_get(reply, "(i)", &code);
    while (code == 0 && !status.done && g_get_monotonic_time() - status.activity < 30 * G_USEC_PER_SEC) {
        if (!g_main_context_iteration(loop, FALSE)) g_usleep(10000);
    }
    g_dbus_connection_signal_unsubscribe(bus, id);
    g_main_context_pop_thread_default(loop);
    return status.success ||
           SDL_SetError("%s", error ? error->message : "Phone transfer failed or timed out");
}

typedef struct {
    char *needle;
    int matches;
    uint64_t size;
    bool directory;
} Search;

static bool find_name(void *ctx, const char *name, bool dir, uint64_t size, int64_t modified) {
    (void)modified;
    Search *s = ctx;
    g_autofree char *folded = g_utf8_casefold(name, -1);
    if (!strcmp(s->needle, folded)) {
        ++s->matches;
        s->size = size;
        s->directory = dir;
    }
    return true;
}

bool native_mtp_copy(const char *source, const char *folder, bool (*progress)(uint64_t)) {
    bool upload = g_str_has_prefix(folder, "mtp:/");
    g_autofree char *leaf = g_path_get_basename(source);
    if (!safe_name(leaf) || !g_utf8_validate(leaf, -1, NULL)) return SDL_SetError("Invalid filename");
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return SDL_SetError("No desktop session");
    g_autofree char *parent = g_path_get_dirname(source);
    g_autofree char *storage = NULL;
    const char *relative;
    if (!resolve(bus, upload ? folder : parent, NULL, NULL, &storage, &relative)) return false;
    g_autofree char *folded = g_utf8_casefold(leaf, -1);
    Search found = {.needle = folded};
    if (!list_files(bus, storage, relative, find_name, &found)) return false;
    if (upload && found.matches) return SDL_SetError("Phone destination already exists");
    if (!upload && (found.matches != 1 || found.directory))
        return SDL_SetError("Select a single unambiguous file on the phone");
    g_autofree char *remote = g_build_filename(relative, leaf, NULL);
    g_autofree char *temporary = g_build_filename(folder, ".workbench2-XXXXXX", NULL);
    g_autofree char *target = g_build_filename(folder, leaf, NULL);
    int fd = upload ? open(source, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW)
                    : g_mkstemp_full(temporary, O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) return SDL_SetError("%s", strerror(errno));
    struct stat st;
    bool ok = (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) || SDL_SetError("Only regular files supported");
    if (ok) ok = progress(0) && send_fd(bus, storage, upload, fd, remote, progress);
    if (ok && !upload) {
        if (fstat(fd, &st) || (uint64_t)st.st_size != found.size || fsync(fd))
            ok = SDL_SetError("Incomplete phone download");
        else if (!progress(0))
            ok = false;
        else if (renameat2(AT_FDCWD, temporary, AT_FDCWD, target, RENAME_NOREPLACE))
            ok = SDL_SetError("%s", strerror(errno));
    }
    close(fd);
    if (!ok && !upload) unlink(temporary);
    return ok;
}
