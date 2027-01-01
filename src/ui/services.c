#include "bridge.h"
#include "canvas/canvas.h"
#include "core/filetypes.h"
#include "platform/system.h"
#include "preview/preview.h"
#include <glib.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

// Background workers only publish immutable results. SDL events wake an idle
// window. Script commands use a one-slot mailbox with backpressure on stdin.
enum { CONFIG, DEVICES, COMMAND, NOTICE, FAILURE, EDITOR_STARTED };
// Only the main thread touches SDL rendering. The script worker consumes
// these replies after ack, before posting the next command.
static char *reply, *capture, *queued;
static SDL_Surface *pixels;
void queue_capture(char *path) {
    queued = path;
}
void capture_frame(void) {
    if (queued) {
        capture = queued;
        queued = NULL;
        pixels = SDL_RenderReadPixels(renderer, NULL);
    }
}

static bool write_new(const char *path, const void *data, size_t size, bool private_file) {
#ifdef _WIN32
    (void)private_file;
    wchar_t *wide = (wchar_t *)SDL_iconv_string("WCHAR_T", "UTF-8", path, strlen(path) + 1);
    FILE *file = wide ? _wfopen(wide, L"wbx") : NULL;
    SDL_free(wide);
#else
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, private_file ? 0600 : 0666);
    if (fd < 0)
        return false;
    FILE *file = fdopen(fd, "wb");
    if (!file)
        close(fd);
#endif
    if (!file)
        return false;
    bool ok = fwrite(data, 1, size, file) == size;
    ok = fclose(file) == 0 && ok;
    if (!ok)
        SDL_RemovePath(path);
    return ok;
}
static Uint32 message;
static SDL_AtomicInt closing;
static SDL_Semaphore *ack, *stop_monitor;
static SDL_Thread *monitor_thread;
static char *layout_path, *initial_layout;
static void *pending_layout;
static char *settings, *defaults, *config_path, *line, *home, *cwd, *clipboard;
static bool config_ready, opening_editor;
static const char *downloads, *pictures, *documents;
typedef struct {
    Device entries[128];
    int count;
} Devices;
static Devices *mounted;
static SDL_AtomicInt device_scan;
static void publish(int code, void *data) {
    SDL_Event e = {.type = message};
    e.user.code = code;
    e.user.data1 = data;
    if (SDL_GetAtomicInt(&closing) || !SDL_PushEvent(&e))
        SDL_free(data);
}

static char *settings_path(char **layout) {
    const char *override = SDL_getenv("WORKBENCH_CONFIG");
    if (override && *override) {
#ifdef _WIN32
        if (override[0] == '\\' || override[1] == ':')
            return SDL_strdup(override);
#endif
        return override[0] == '/' ? SDL_strdup(override) : joined(cwd, override);
    }
#ifdef _WIN32
    const char *base = SDL_getenv("APPDATA");
    char *root = base && *base ? SDL_strdup(base) : joined(home, "AppData/Roaming");
#elif defined(__APPLE__)
    char *root = joined(home, "Library/Application Support");
#else
    const char *base = SDL_getenv("XDG_CONFIG_HOME");
    char *root = base && *base == '/' ? SDL_strdup(base) : joined(home, ".config");
#endif
    *layout = joined(root, "workbench2/layout.json");
    char *path = joined(root, "workbench2/config.json");
    SDL_free(root);
    return path;
}

// Run on a worker both at first launch and when reopening a deleted config.
// Exclusive creation protects existing edits even when two instances start together.
static bool ensure_config(void) {
    SDL_PathInfo info;
    if (SDL_GetPathInfo(config_path, &info))
        return info.type == SDL_PATHTYPE_FILE;
    char *parent = SDL_strdup(config_path);
    if (!parent)
        return false;
#ifdef _WIN32
    for (char *p = parent; *p; ++p)
        if (*p == '\\') *p = '/';
#endif
    char *slash = SDL_strrchr(parent, '/');
    if (slash && slash != parent) {
        *slash = 0;
        SDL_CreateDirectory(parent);
    }
    SDL_free(parent);
    char *path = joined(SDL_GetBasePath(), "config.example.json");
    size_t size;
    char *data = SDL_LoadFile(path, &size);
    bool ok = data && size && write_new(config_path, data, size, true);
    SDL_free(data);
    SDL_free(path);
    return ok || (SDL_GetPathInfo(config_path, &info) && info.type == SDL_PATHTYPE_FILE);
}

// Only the settings worker writes layouts. Coalesce intermediate sizes and
// replace the last complete file only after the new file closes successfully.
static void flush_layout(void) {
    char *data = SDL_SetAtomicPointer(&pending_layout, NULL);
    if (!data)
        return;
    char *tmp = NULL;
    SDL_asprintf(&tmp, "%s.%" SDL_PRIu64 ".tmp", layout_path, SDL_GetTicksNS());
    bool ok = tmp && write_new(tmp, data, SDL_strlen(data), true);
    if (ok && !SDL_RenamePath(tmp, layout_path)) {
        SDL_RemovePath(tmp);
        ok = false;
    }
    if (!ok) {
        SDL_Log("Could not save layout to %s", layout_path);
        publish(NOTICE, SDL_strdup("Could not save pane layout"));
    }
    SDL_free(tmp);
    SDL_free(data);
}

static const char *skip_bom(const char *text) {
    return g_str_has_prefix(text, "\xef\xbb\xbf") ? text + 3 : text;
}

static char *load_json(const char *path) {
    size_t n;
    char *data = SDL_LoadFile(path, &n);
    if (!data) return NULL;
    // Reject malformed UTF-8 and embedded NULs before any paths are decoded.
    if (!g_utf8_validate(data, n, NULL)) {
        SDL_free(data);
        return NULL;
    }
    if (skip_bom(data) != data) memmove(data, data + 3, n - 3 + 1);
    return data;
}

static int SDLCALL monitor(void *unused) {
    (void)unused;
    char *example = joined(SDL_GetBasePath(), "config.example.json");
    defaults = example ? load_json(example) : NULL;
    SDL_free(example);
    if (!ensure_config())
        publish(NOTICE, SDL_strdup("Could not create config.json · check the configuration folder"));
    SDL_PathInfo layout_info;
    if (SDL_GetPathInfo(layout_path, &layout_info) && layout_info.type == SDL_PATHTYPE_FILE &&
        layout_info.size <= 262144)
        initial_layout = load_json(layout_path);
    // Resolve redirected/localized folders off the UI thread, before the first config event.
    downloads = SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS);
    pictures = SDL_GetUserFolder(SDL_FOLDER_PICTURES);
    documents = SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS);
    SDL_PathInfo prior = {0};
    bool first = true;
    while (!SDL_GetAtomicInt(&closing)) {
        SDL_PathInfo info = {0};
        bool found = SDL_GetPathInfo(config_path, &info);
        if (first || (found && (info.modify_time != prior.modify_time || info.size != prior.size))) {
            char *data = NULL;
            if (!found)
                data = SDL_strdup("{}");
            else if (info.type == SDL_PATHTYPE_FILE && info.size < 262144)
                data = load_json(config_path);
            publish(CONFIG, data ? data : SDL_strdup("!"));
            prior = info;
            first = false;
        }
        flush_layout();
        SDL_WaitSemaphoreTimeout(stop_monitor, 280);
    }
    flush_layout();
    return 0;
}
static int SDLCALL scan_devices(void *unused) {
    (void)unused;
    Devices *d = SDL_calloc(1, sizeof(*d));
    if (d)
        d->count = devices(d->entries, SDL_arraysize(d->entries));
    publish(DEVICES, d);
    return 0;
}
static void deliver_reply(void) {
    if (reply) {
        fputs(reply, stdout);
        fputc('\n', stdout);
        fflush(stdout);
        SDL_free(reply);
        reply = NULL;
    }
    if (capture) {
        SDL_IOStream *png = SDL_IOFromDynamicMem();
        bool ok = false;
        if (png && pixels && SDL_SavePNG_IO(pixels, png, false)) {
            const void *data = SDL_GetPointerProperty(SDL_GetIOProperties(png),
                                                      SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, NULL);
            Sint64 length = SDL_GetIOSize(png);
            if (data && length > 0)
                ok = write_new(capture, data, (size_t)length, false);
        }
        if (!ok)
            publish(FAILURE, SDL_strdup("Could not save capture · choose a new writable path"));
        if (png)
            SDL_CloseIO(png);
        SDL_DestroySurface(pixels);
        pixels = NULL;
        SDL_free(capture);
        capture = NULL;
    }
}
static int SDLCALL commands(void *stream) {
    FILE *f = stream;
    char buf[65536];
    bool first = true;
    while (fgets(buf, sizeof buf, f)) {
        size_t n = strcspn(buf, "\r\n");
        buf[n] = 0;
        const char *command = first ? skip_bom(buf) : buf;
        first = false;
        if (!*command || *command == '#')
            continue;
        if (n >= sizeof(buf) - 1) {
            fprintf(stderr, "Command too long\n");
            break;
        }
        if (!g_utf8_validate(command, -1, NULL)) {
            publish(FAILURE, SDL_strdup("Invalid UTF-8 in script command"));
            continue;
        }
        publish(COMMAND, SDL_strdup(command));
        // The controller can keep stdin open until the process exits. Another
        // fgets after quit would hold the stream lock during libc shutdown.
        if (!strcmp(command, "quit") || !strncmp(command, "quit ", 5)) {
            if (f != stdin)
                fclose(f);
            return 0;
        }
        SDL_WaitSemaphore(ack);
        if (SDL_GetAtomicInt(&closing))
            return 0;
        deliver_reply();
    }
    if (f != stdin)
        fclose(f);
    else
        publish(COMMAND, SDL_strdup("quit"));
    return 0;
}
static bool start(SDL_ThreadFunction fn, const char *name, void *data) {
    SDL_Thread *t = SDL_CreateThread(fn, name, data);
    if (t)
        SDL_DetachThread(t);
    else
        SDL_Log("Cannot start %s: %s", name, SDL_GetError());
    return t != NULL;
}
void read_script(void *file) {
    start(commands, "commands", file);
}
int host_devices(void) {
    return mounted ? mounted->count : 0;
}
int host_disk_usage(int index) {
    if (index < 0 || index >= host_devices())
        return -1;
    Device *d = &mounted->entries[index];
    if (!d->total_bytes)
        return -1;
    return (int)SDL_round(1000.0 * (1.0 - (double)SDL_min(d->free_bytes, d->total_bytes) / d->total_bytes));
}
void services_start(void) {
    message = SDL_RegisterEvents(1);
    ack = SDL_CreateSemaphore(0);
    const char *dir = SDL_GetUserFolder(SDL_FOLDER_HOME);
    home = SDL_strdup(dir ? dir : "/");
    cwd = SDL_GetCurrentDirectory();
    config_path = settings_path(&layout_path);
    if (!layout_path) // A custom config gets its own adjacent state file.
        SDL_asprintf(&layout_path, "%s.layout.json", config_path);
    stop_monitor = SDL_CreateSemaphore(0);
    monitor_thread = SDL_CreateThread(monitor, "settings", NULL);
    if (!monitor_thread)
        SDL_Log("Cannot start settings: %s", SDL_GetError());
}
void services_stop(void) {
    SDL_SetAtomicInt(&closing, 1);
    SDL_SignalSemaphore(stop_monitor);
    SDL_WaitThread(monitor_thread, NULL);
    SDL_DestroySemaphore(stop_monitor);
    SDL_free(initial_layout);
    SDL_free(layout_path);
    SDL_free(mounted);
    SDL_free(settings);
    SDL_free(defaults);
    SDL_free(line);
    SDL_free(clipboard);
    SDL_free(cwd);
    SDL_free(home);
}
int service_event(SDL_Event *e) {
    if (e->type != message)
        return 0;
    void *data = e->user.data1;
    switch (e->user.code) {
    case CONFIG:
        SDL_free(settings);
        settings = data;
        config_ready = true;
        return 11;
    case DEVICES:
        SDL_free(mounted);
        mounted = data;
        SDL_SetAtomicInt(&device_scan, 0);
        return 12;
    case COMMAND:
        SDL_free(line);
        line = data;
        return 0;
    case EDITOR_STARTED:
        opening_editor = false;
        if (!data)
            return 0;
        // Fall through to report a launch error to the UI and script.
    case FAILURE:
        SDL_free(event_text);
        event_text = data;
        return 16;
    case NOTICE:
        SDL_free(event_text);
        event_text = data;
        return 15;
    }
    return 0;
}
typedef struct {
    char *exe, *program, **args; // The program applies to terminals.
    int n;
    enum { PROGRAM, DEFAULT_APP, TERMINAL, EDIT_FILE, PICKER } kind;
    bool custom, failed;
} Launch;
static Launch pending;
static void clear_launch(Launch *cmd) {
    for (int i = 0; i < cmd->n; i++)
        SDL_free(cmd->args[i]);
    SDL_free(cmd->args);
    SDL_free(cmd->exe);
    SDL_free(cmd->program);
    *cmd = (Launch){0};
}

static int SDLCALL edit_config(void *data) {
    Launch *cmd = data;
    char error[1024] = {0};
    bool ok = false;
    if (!ensure_config())
        SDL_snprintf(error, sizeof error, "Could not create %s", config_path);
    else if (*cmd->exe)
        ok = launch(cmd->exe, (const char **)cmd->args, cmd->n, error, sizeof error);
    else
        ok = open_text_editor(config_path, error, sizeof error);
    clear_launch(cmd);
    SDL_free(cmd);
    publish(EDITOR_STARTED, ok ? NULL : SDL_strdup(*error ? error : "Could not open text editor"));
    return 0;
}

static bool launch_app(Launch *cmd, char *error, int capacity) {
    switch (cmd->kind) {
    case PROGRAM:
        return launch(cmd->exe, (const char **)cmd->args, cmd->n, error, capacity);
    case DEFAULT_APP:
        return open_default(cmd->exe, error, capacity);
    case TERMINAL:
        return open_terminal(cmd->exe, cmd->program ? cmd->program : "", (const char **)cmd->args, cmd->n,
                             cmd->custom, error, capacity);
    case EDIT_FILE:
        return open_text_editor(cmd->exe, error, capacity);
#ifdef _WIN32
    case PICKER:
        return open_with(cmd->exe, error, capacity);
#endif
    default:
        return false;
    }
}

static int SDLCALL run_app(void *data) {
    Launch *cmd = data;
    char error[1024] = {0};
    if (!launch_app(cmd, error, sizeof error))
        publish(NOTICE, SDL_strdup(*error ? error : "Could not open application"));
    clear_launch(cmd);
    SDL_free(cmd);
    return 0;
}

uint64_t host_nfc(SLICE(s), uint8_t *out, size_t capacity) {
    g_autofree char *normalized = g_utf8_normalize((const char *)s, s_len, G_NORMALIZE_NFC);
    if (!normalized) return 0;
    size_t length = strlen(normalized);
    if (length <= capacity)
        memcpy(out, normalized, length);
    return length;
}

uint64_t host_read(SLICE(key), uint64_t id, int index, uint8_t *out, size_t capacity) {
    const char *v = "";
    char space[48];
    if (IS(key, "home"))
        v = home;
    else if (config_ready && IS(key, "Downloads"))
        v = downloads;
    else if (config_ready && IS(key, "Pictures"))
        v = pictures;
    else if (config_ready && IS(key, "Documents"))
        v = documents;
    else if (IS(key, "cwd"))
        v = cwd;
    else if (IS(key, "start"))
        v = startup_dir;
#ifdef _WIN32
    else if (IS(key, "version") && id < PANES) {
        Metadata m = browser_metadata(listings[id].browser, index);
        SDL_snprintf(space, sizeof space, "%" SDL_PRIu64 "/%" SDL_PRIu64, m.write_ticks, m.size);
        v = space;
    }
    else if (IS(key, "wsl-exe")) {
        static char exe[1024];
        if (wsl_executable(exe, sizeof exe)) v = exe;
    }
    else if (IS(key, "windows"))
        v = "yes";
#endif
    else if (IS(key, "event"))
        v = event_text;
    else if (IS(key, "doc-error") || IS(key, "doc-status"))
        v = document_info(id, IS(key, "doc-error"));
    else if (IS(key, "drop-path"))
        v = drop_first();
    else if (IS(key, "selected"))
        v = selection_path(id, index);
    else if (IS(key, "archive")) {
        const char *name = browser_entry(listings[id].browser, index).name;
        const char *dot = name ? strrchr(name, '.') : NULL;
        v = dot && extension_in(dot + 1, WB_ARCHIVES) ? "yes" : "";
    } else if (IS(key, "name"))
        v = browser_entry(listings[id].browser, index).name;
    else if (IS(key, "error"))
        v = browser_error(listings[id].browser);
    else if (IS(key, "status"))
        v = preview_status();
    else if (IS(key, "progress"))
        v = task_message();
    else if (IS(key, "restored"))
        v = task_restored();
    else if (IS(key, "layout") && config_ready)
        v = initial_layout;
    else if (IS(key, "canvas-style")) {
        canvas_style(space, sizeof space);
        v = space;
    } else if (IS(key, "defaults") && config_ready)
        v = defaults;
    else if (IS(key, "settings"))
        v = settings;
    else if (IS(key, "config"))
        v = config_path;
    else if (IS(key, "opening-editor"))
        v = opening_editor ? "yes" : "";
    else if (IS(key, "scripting"))
        v = scripting ? "yes" : "";
    else if (IS(key, "script"))
        v = config_ready ? line : NULL;
    else if (IS(key, "metrics"))
        v = metrics();
    else if (IS(key, "clipboard")) {
        SDL_free(clipboard);
        clipboard = SDL_GetClipboardText();
        v = clipboard;
    } else if (index >= 0 && index < host_devices()) {
        Device *d = &mounted->entries[index];
        if (IS(key, "device"))
            v = d->label;
        if (IS(key, "detail"))
            v = d->detail;
        if (IS(key, "mount"))
            v = d->path;
        if (IS(key, "device-kind"))
            v = d->kind;
        if (IS(key, "device-total") && d->total_bytes) {
            format_bytes(space, sizeof space, d->total_bytes);
            v = space;
        }
        if (IS(key, "device-free") && d->total_bytes) {
            format_bytes(space, sizeof space, d->free_bytes);
            v = space;
        }
    }
    size_t n = v ? strlen(v) : 0;
    if (n && n <= capacity)
        memcpy(out, v, n);
    return n;
}
bool host_send(SLICE(key), SLICE(value)) {
    if (IS(key, "measure")) {
        mark_command();
        return true;
    }
    if (IS(key, "ack")) {
        SDL_free(line);
        line = NULL;
        SDL_SignalSemaphore(ack);
        return true;
    }
    if (IS(key, "stdout")) {
        reply = copy_str(value, value_len);
        return reply != NULL;
    }
    if (IS(key, "devices")) {
        if (SDL_CompareAndSwapAtomicInt(&device_scan, 0, 1) && !start(scan_devices, "devices", NULL)) {
            SDL_SetAtomicInt(&device_scan, 0);
            return false;
        }
        return true;
    }
    if (IS(key, "cancel")) {
        task_cancel();
        return true;
    }
    if (IS(key, "refresh")) {
        preview_refresh();
        return true;
    }
    if (value_len && memchr(value, 0, value_len))
        return false;
    char *s = copy_str(value, value_len);
    bool ok = true;
    if (IS(key, "layout")) {
        if (!s)
            return false;
        SDL_free(SDL_SetAtomicPointer(&pending_layout, s));
        return true;
    }
    if (IS(key, "window-size")) {
        int w, h;
        ok = s && SDL_sscanf(s, "%d %d", &w, &h) == 2 && SDL_SetWindowSize(window, w, h);
        if (ok)
            center_window(w, h);
    } else if (IS(key, "canvas-style"))
        ok = s && canvas_set_style(s);
    else if (IS(key, "clipboard"))
        ok = SDL_SetClipboardText(s);
    else if (IS(key, "search-skip"))
        browser_skip(s ? s : "");
    else if (IS(key, "preview"))
        preview_select(s);
    else if (IS(key, "capture")) {
        queue_capture(s);
        return true;
    } else if (IS(key, "arg")) {
        char **args = s ? SDL_realloc(pending.args, (pending.n + 1) * sizeof(char *)) : NULL;
        if (!args) {
            pending.failed = true;
            SDL_free(s);
            return false;
        }
        pending.args = args;
        pending.args[pending.n++] = s;
        return true;
    } else if (IS(key, "program")) {
        SDL_free(pending.program);
        pending.program = s;
        if (!s) pending.failed = true;
        return s != NULL;
    } else if (IS(key, "config")) {
        pending.exe = s;
        Launch *cmd = !opening_editor && !pending.failed && s ? SDL_malloc(sizeof(*cmd)) : NULL;
        if (cmd) {
            *cmd = pending;
            pending = (Launch){0};
            opening_editor = start(edit_config, "editor", cmd);
            if (!opening_editor) {
                clear_launch(cmd);
                SDL_free(cmd);
            }
        } else clear_launch(&pending);
        return opening_editor;
    } else {
        if (IS(key, "open")) pending.kind = DEFAULT_APP;
        else if (IS(key, "terminal")) pending.kind = TERMINAL;
        else if (IS(key, "terminal-custom")) {
            pending.kind = TERMINAL;
            pending.custom = true;
        }
        else if (IS(key, "edit-file")) pending.kind = EDIT_FILE;
        else if (IS(key, "open-with")) pending.kind = PICKER;
        else if (IS(key, "launch")) pending.kind = PROGRAM;
        else {
            SDL_free(s);
            return false;
        }
        pending.exe = s;
        Launch *cmd = !pending.failed && s ? SDL_malloc(sizeof(*cmd)) : NULL;
        if (cmd) {
            *cmd = pending;
            pending = (Launch){0};
            if (start(run_app, "launch", cmd)) return true;
            clear_launch(cmd);
            SDL_free(cmd);
        } else clear_launch(&pending);
        publish(FAILURE, SDL_strdup("Unable to start application"));
        return false;
    }
    SDL_free(s);
    return ok;
}
