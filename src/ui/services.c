#include "bridge.h"
#include "platform/system.h"
#include "preview/preview.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

// Background workers only publish immutable results. SDL events wake an idle
// window. Script commands use a one-slot mailbox with backpressure on stdin.
enum { CONFIG, DEVICES, COMMAND, NOTICE, FAILURE };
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

static bool write_new(const char *path, const void *data, size_t size) {
#ifdef _WIN32
    wchar_t *wide = (wchar_t *)SDL_iconv_string("WCHAR_T", "UTF-8", path, strlen(path) + 1);
    FILE *file = wide ? _wfopen(wide, L"wbx") : NULL;
    SDL_free(wide);
#else
    FILE *file = fopen(path, "wbx");
#endif
    if (!file)
        return false;
    bool ok = fwrite(data, 1, size, file) == size;
    return fclose(file) == 0 && ok;
}
static Uint32 message;
static SDL_AtomicInt closing;
static SDL_Semaphore *ack;
static char *settings, *config, *line, *home, *cwd, *clipboard;
static bool config_ready;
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
static int SDLCALL monitor(void *unused) {
    (void)unused;
    // Resolve redirected/localized folders off the UI thread, before the first config event.
    downloads = SDL_GetUserFolder(SDL_FOLDER_DOWNLOADS);
    pictures = SDL_GetUserFolder(SDL_FOLDER_PICTURES);
    documents = SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS);
    SDL_PathInfo prior = {0};
    bool first = true;
    while (!SDL_GetAtomicInt(&closing)) {
        SDL_PathInfo info = {0};
        bool found = SDL_GetPathInfo(config_path, &info);
        if (first || info.modify_time != prior.modify_time || info.size != prior.size) {
            char *data = NULL;
            if (!found)
                data = SDL_strdup("{}");
            else if (info.type == SDL_PATHTYPE_FILE && info.size < 262144) {
                size_t n;
                data = SDL_LoadFile(config_path, &n);
                if (data && memchr(data, 0, n)) {
                    SDL_free(data);
                    data = NULL;
                }
            }
            publish(CONFIG, data ? data : SDL_strdup("!"));
            prior = info;
            first = false;
        }
        SDL_Delay(280);
    }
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
                ok = write_new(capture, data, (size_t)length);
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
    while (fgets(buf, sizeof buf, f)) {
        size_t n = strcspn(buf, "\r\n");
        buf[n] = 0;
        if (!n || *buf == '#')
            continue;
        if (n >= sizeof(buf) - 1) {
            fprintf(stderr, "Command too long\n");
            break;
        }
        publish(COMMAND, SDL_strdup(buf));
        // The controller can keep stdin open until the process exits. Another
        // fgets after quit would hold the stream lock during libc shutdown.
        if (!strcmp(buf, "quit") || !strncmp(buf, "quit ", 5)) {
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
    const char *override = SDL_getenv("WORKBENCH_CONFIG");
    if (override && *override)
        config = SDL_strdup(override);
    else {
#ifdef _WIN32
        const char *base = SDL_getenv("APPDATA");
#elif defined(__APPLE__)
        const char *base = NULL;
#else
        const char *base = SDL_getenv("XDG_CONFIG_HOME");
#endif
        char *fallback = joined(home, ".config");
        char *folder = joined(base && *base ? base : fallback, "workbench2");
        config = joined(folder, "config.json");
        SDL_free(fallback);
        SDL_free(folder);
    }
    config_path = config;
    start(monitor, "settings", NULL);
}
void services_stop(void) {
    SDL_SetAtomicInt(&closing, 1);
    SDL_free(mounted);
    SDL_free(settings);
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
static void open_config(void);
typedef struct {
    char *exe, **args;
    int n;
    bool default_app, config;
} Launch;
static Launch pending;
static int SDLCALL run_app(void *data) {
    Launch *cmd = data;
    if (cmd->config)
        open_config();
    char error[1024] = {0};
    bool ok = cmd->default_app ? open_default(cmd->exe, error, sizeof error)
                               : launch(cmd->exe, (const char **)cmd->args, cmd->n, error, sizeof error);
    if (!ok)
        publish(NOTICE, SDL_strdup(*error ? error : "Could not open application"));
    for (int i = 0; i < cmd->n; i++)
        SDL_free(cmd->args[i]);
    SDL_free(cmd->args);
    SDL_free(cmd->exe);
    SDL_free(cmd);
    return 0;
}
static void open_config(void) {
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(config_path, &info)) {
        char *parent = SDL_strdup(config_path);
        char *slash = SDL_strrchr(parent, '/');
        if (slash) {
            *slash = 0;
            SDL_CreateDirectory(parent);
        }
        SDL_free(parent);
        char *path = joined(SDL_GetBasePath(), "config.example.json");
        size_t size;
        char *data = SDL_LoadFile(path, &size);
        if (data)
            write_new(config_path, data, size);
        SDL_free(data);
        SDL_free(path);
    }
}
uint64_t host_read(SLICE(key), uint64_t id, int index, uint8_t *out, size_t capacity) {
    const char *v = "";
    char space[32];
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
    else if (IS(key, "windows"))
        v = "yes";
#endif
    else if (IS(key, "event"))
        v = event_text;
    else if (IS(key, "selected"))
        v = selection_path(id, index);
    else if (IS(key, "name"))
        v = browser_entry(listings[id].browser, index).name;
    else if (IS(key, "error"))
        v = browser_error(listings[id].browser);
    else if (IS(key, "status"))
        v = preview_status();
    else if (IS(key, "progress"))
        v = task_message();
    else if (IS(key, "settings"))
        v = settings;
    else if (IS(key, "config"))
        v = config_path;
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
    if (IS(key, "clipboard"))
        ok = SDL_SetClipboardText(s);
    else if (IS(key, "preview"))
        preview_select(s);
    else if (IS(key, "capture")) {
        queue_capture(s);
        return true;
    } else if (IS(key, "arg")) {
        pending.args = SDL_realloc(pending.args, (pending.n + 1) * sizeof(char *));
        pending.args[pending.n++] = s;
        return true;
    } else if (IS(key, "open") || IS(key, "launch") || IS(key, "config")) {
        Launch *cmd = SDL_malloc(sizeof(*cmd));
        *cmd = pending;
        pending = (Launch){0};
        cmd->default_app = !IS(key, "launch");
        if (IS(key, "config")) {
            cmd->config = true;
            SDL_free(s);
            s = SDL_strdup(config_path);
        }
        cmd->exe = s;
        start(run_app, "launch", cmd);
        return true;
    } else
        ok = false;
    SDL_free(s);
    return ok;
}
