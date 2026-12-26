#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#include <wayland-client.h>

static struct {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    uint32_t seat_name, serial;
    struct wl_data_device_manager *manager;
    struct wl_data_device *device;
    struct wl_data_offer *hover;
    struct wl_data_source *source;
    struct wl_event_queue *queue;
    SDL_Thread *worker;
    SDL_AtomicInt done;
    GBytes *uris;
} wl;

// Binding a data device can immediately enqueue a new clipboard offer.
// Releasing it in the same flush as start_drag leaves libwayland decoding
// new object IDs for a dead proxy. Keep it for the lifetime of the seat.
// SDL receives its own offers. Discard our duplicate clipboard offers, but
// keep drag offers until leave so we don't cancel a drag back to ourselves.
static void clear_hover(void) {
    if (wl.hover)
        wl_data_offer_destroy(wl.hover);
    wl.hover = NULL;
}

static void device_enter(void *data, struct wl_data_device *device, uint32_t serial,
                         struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y,
                         struct wl_data_offer *offer) {
    (void)data;
    (void)device;
    (void)serial;
    (void)surface;
    (void)x;
    (void)y;
    clear_hover();
    wl.hover = offer;
}

static void device_leave(void *data, struct wl_data_device *device) {
    (void)data;
    (void)device;
    clear_hover();
}

static void device_selection(void *data, struct wl_data_device *device, struct wl_data_offer *offer) {
    (void)data;
    (void)device;
    if (offer)
        wl_data_offer_destroy(offer);
}

static void device_offer(void *data, struct wl_data_device *device, struct wl_data_offer *offer) {
    (void)data;
    (void)device;
    (void)offer;
}

static void device_motion(void *data, struct wl_data_device *device, uint32_t time, wl_fixed_t x,
                          wl_fixed_t y) {
    (void)data;
    (void)device;
    (void)time;
    (void)x;
    (void)y;
}

static void device_drop(void *data, struct wl_data_device *device) {
    (void)data;
    (void)device;
}

static const struct wl_data_device_listener device_listener = {device_offer,  device_enter, device_leave,
                                                               device_motion, device_drop,  device_selection};

// SDL owns the window and the receiving data device. Listen on a second
// pointer for the button serial required by start_drag on that same surface.
static int observe(const void *data, void *object, uint32_t opcode, const struct wl_message *msg,
                   union wl_argument *args) {
    (void)data;
    (void)opcode;
    if (object == wl.seat && !strcmp(msg->name, "capabilities")) {
        if ((args[0].u & WL_SEAT_CAPABILITY_POINTER) && !wl.pointer) {
            wl.pointer = wl_seat_get_pointer(wl.seat);
            wl_proxy_add_dispatcher((struct wl_proxy *)wl.pointer, observe, NULL, NULL);
        } else if (!(args[0].u & WL_SEAT_CAPABILITY_POINTER) && wl.pointer) {
            wl_pointer_release(wl.pointer);
            wl.pointer = NULL;
            wl.serial = 0;
        }
    } else if (object == wl.pointer && !strcmp(msg->name, "button") && args[2].u == BTN_LEFT) {
        wl.serial = args[3].u == WL_POINTER_BUTTON_STATE_PRESSED ? args[0].u : 0;
    }
    return 0;
}

static void global_added(void *data, struct wl_registry *registry, uint32_t name, const char *type,
                         uint32_t version) {
    (void)data;
    if (!wl.seat && !strcmp(type, "wl_seat") && version >= 5) {
        wl.seat_name = name;
        wl.seat = wl_registry_bind(registry, name, &wl_seat_interface, 5);
        wl_proxy_add_dispatcher((struct wl_proxy *)wl.seat, observe, NULL, NULL);
    } else if (!wl.manager && !strcmp(type, "wl_data_device_manager") && version >= 3) {
        wl.manager = wl_registry_bind(registry, name, &wl_data_device_manager_interface, 3);
    }
    if (wl.seat && wl.manager && !wl.device) {
        wl.device = wl_data_device_manager_get_data_device(wl.manager, wl.seat);
        if (wl.device)
            wl_data_device_add_listener(wl.device, &device_listener, NULL);
    }
}

static void global_removed(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data;
    (void)registry;
    if (wl.seat && name == wl.seat_name) {
        clear_hover();
        if (wl.device)
            wl_data_device_release(wl.device);
        wl.device = NULL;
        if (wl.pointer)
            wl_pointer_release(wl.pointer);
        wl.pointer = NULL;
        wl_seat_release(wl.seat);
        wl.seat = NULL;
        wl.serial = 0;
        SDL_SetAtomicInt(&wl.done, 1);
    }
}

static void wayland_init(void) {
    static const struct wl_registry_listener listener = {global_added, global_removed};
    wl.display = SDL_GetPointerProperty(SDL_GetWindowProperties(origin),
                                        SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, NULL);
    if (wl.display) {
        wl.registry = wl_display_get_registry(wl.display);
        wl_registry_add_listener(wl.registry, &listener, NULL);
    }
}

static void write_uris(int fd) {
    size_t remaining;
    const char *p = g_bytes_get_data(wl.uris, &remaining);
    if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0)
        return;
    Uint64 deadline = SDL_GetTicks() + 5000;
    while (remaining && !SDL_GetAtomicInt(&wl.done) && SDL_GetTicks() < deadline) {
        ssize_t n = write(fd, p, remaining);
        if (n > 0) {
            p += n;
            remaining -= n;
        } else if (n < 0 && errno == EAGAIN) {
            struct pollfd pipe = {fd, POLLOUT, 0};
            poll(&pipe, 1, 25);
        } else if (n == 0 || errno != EINTR)
            break;
    }
}

static int source_event(const void *data, void *object, uint32_t opcode, const struct wl_message *msg,
                        union wl_argument *args) {
    (void)data;
    (void)object;
    (void)opcode;
    if (!strcmp(msg->name, "send")) {
        if (!strcmp(args[0].s, "text/uri-list"))
            write_uris(args[1].h);
        close(args[1].h);
    } else if (!strcmp(msg->name, "cancelled") || !strcmp(msg->name, "dnd_finished"))
        SDL_SetAtomicInt(&wl.done, 1);
    return 0;
}

// A drag can re-enter this window. SDL waits synchronously for the data in
// the drop handler, so the source must be able to answer independently.
static int SDLCALL serve_drag(void *unused) {
    (void)unused;
    sigset_t blocked;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &blocked, NULL);
    struct pollfd display = {wl_display_get_fd(wl.display), POLLIN, 0};
    while (!SDL_GetAtomicInt(&wl.done)) {
        if (wl_display_prepare_read_queue(wl.display, wl.queue) == 0) {
            if (poll(&display, 1, 20) > 0) {
                if (wl_display_read_events(wl.display) < 0)
                    break;
            } else
                wl_display_cancel_read(wl.display);
        }
        if (wl_display_dispatch_queue_pending(wl.display, wl.queue) < 0)
            break;
    }
    SDL_SetAtomicInt(&wl.done, 1);
    return 0;
}

static void wayland_end(void) {
    SDL_SetAtomicInt(&wl.done, 1);
    if (wl.worker)
        SDL_WaitThread(wl.worker, NULL);
    if (wl.source)
        wl_data_source_destroy(wl.source);
    if (wl.queue)
        wl_event_queue_destroy(wl.queue);
    if (wl.uris)
        g_bytes_unref(wl.uris);
    wl.worker = NULL;
    wl.source = NULL;
    wl.queue = NULL;
    wl.uris = NULL;
}

static bool wayland_start(GBytes *uris) {
    struct wl_surface *surface = SDL_GetPointerProperty(SDL_GetWindowProperties(origin),
                                                        SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, NULL);
    if (!wl.serial || !wl.device || !surface)
        return SDL_SetError("No active Wayland pointer drag");
    wayland_end();
    wl.queue = wl_display_create_queue(wl.display);
    wl.source = wl_data_device_manager_create_data_source(wl.manager);
    if (!wl.source || !wl.queue) {
        wayland_end();
        return SDL_OutOfMemory();
    }
    wl_proxy_set_queue((struct wl_proxy *)wl.source, wl.queue);
    wl_proxy_add_dispatcher((struct wl_proxy *)wl.source, source_event, NULL, NULL);
    wl.uris = g_bytes_ref(uris);
    SDL_SetAtomicInt(&wl.done, 0);
    wl.worker = SDL_CreateThread(serve_drag, "wayland-drag", NULL);
    if (!wl.worker) {
        wayland_end();
        return false;
    }
    wl_data_source_offer(wl.source, "text/uri-list");
    wl_data_source_set_actions(wl.source, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
    wl_data_device_start_drag(wl.device, wl.source, surface, NULL, wl.serial);
    wl.serial = 0;
    wl_display_flush(wl.display);
    return true;
}

static void wayland_shutdown(void) {
    wayland_end();
    global_removed(NULL, wl.registry, wl.seat_name);
    if (wl.manager)
        wl_data_device_manager_destroy(wl.manager);
    if (wl.registry)
        wl_registry_destroy(wl.registry);
}
