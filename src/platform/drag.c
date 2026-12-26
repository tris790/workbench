// SDL delivers incoming files but has no API for initiating a desktop drag.
#ifdef _WIN32
#define COBJMACROS
#endif
#include "drag.h"
#include <stdlib.h>
#include <string.h>

typedef const char *(*NextPath)(void *);
static SDL_Window *origin;

#ifdef _WIN32
#include "drag_windows.inc"
#elif defined(__APPLE__)
#include "drag_apple.inc"
#else
#include <glib.h>
#include "drag_wayland.inc"
#include "drag_x11.inc"

static bool start_native(int count, void *selection, NextPath next) {
    const char *driver = SDL_GetCurrentVideoDriver();
    if (strcmp(driver, "wayland") && strcmp(driver, "x11"))
        return SDL_SetError("No desktop drag support on this video driver");
    GString *uris = g_string_new(NULL);
    for (int i = 0; i < count; ++i) {
        const char *path = next(selection);
        char *uri = path ? g_filename_to_uri(path, NULL, NULL) : NULL;
        if (!uri || uris->len + strlen(uri) + 2 > 64 * 1024 * 1024) {
            g_free(uri);
            g_string_free(uris, TRUE);
            return SDL_SetError("Cannot prepare file URLs for this selection");
        }
        g_string_append(uris, uri);
        g_string_append(uris, "\r\n");
        g_free(uri);
    }
    GBytes *bytes = g_string_free_to_bytes(uris);
    bool ok = !strcmp(driver, "wayland") ? wayland_start(bytes) : x11_start(bytes);
    g_bytes_unref(bytes);
    return ok;
}
#endif

void drag_init(SDL_Window *window) {
    origin = window;
#ifdef __linux__
    if (!strcmp(SDL_GetCurrentVideoDriver(), "wayland"))
        wayland_init();
#endif
}

bool drag_start(int count, void *selection, NextPath next) {
    if (!(SDL_GetMouseState(NULL, NULL) & SDL_BUTTON_LMASK))
        return true; // The button was already released while events were queued.
    return start_native(count, selection, next);
}

void drag_poll(const SDL_Event *event) {
#ifdef __linux__
    if (xdnd.connection)
        x11_poll(event);
    if (wl.worker && (SDL_GetAtomicInt(&wl.done) ||
                      (event && event->type == SDL_EVENT_KEY_DOWN && event->key.key == SDLK_ESCAPE)))
        wayland_end();
#else
    (void)event;
#endif
}

void drag_shutdown(void) {
#ifdef __linux__
    wayland_shutdown();
    x11_end();
#endif
}
