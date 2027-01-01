#include "bridge.h"
#include "platform/drag.h"
#include "preview/preview.h"
#include "wb_core.h"
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

SDL_Window *window;
SDL_Renderer *renderer;
float scale = 1;
const char *startup_dir;
char *event_text;
bool scripting;
static SDL_Cursor *cursors[10];
static Uint64 started, first, useful, event_ts, samples[2048];
static unsigned sample_count;
static float mouse_scale = 1;
static Input stroke_points[1024];
static int point_count;

int take_stroke_points(const Input **points) {
    *points = stroke_points;
    int n = point_count;
    point_count = 0;
    return n;
}

void center_window(int width, int height) {
    // Use the requested dimensions, since the resize can still be in flight.
    SDL_Rect area;
    if (strcmp(SDL_GetCurrentVideoDriver(), "wayland") &&
        SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(window), &area))
        SDL_SetWindowPosition(window, area.x + SDL_max(0, (area.w - width) / 2),
                              area.y + SDL_max(0, (area.h - height) / 2));
}

uint64_t host_now(void) {
    return SDL_GetTicks();
}
int host_width(void) {
    int w;
    SDL_GetRenderOutputSize(renderer, &w, NULL);
    return (int)roundf(w / scale);
}
int host_height(void) {
    int h;
    SDL_GetRenderOutputSize(renderer, NULL, &h);
    return (int)roundf(h / scale);
}
static bool density(void) {
    float s = SDL_clamp(SDL_GetWindowDisplayScale(window), 1.f, 4.f);
    mouse_scale = SDL_GetWindowPixelDensity(window) / s;
    if (scale == s)
        return true;
    scale = s;
    return draw_init(renderer, s);
}
void host_cursor(int shape) {
    static int last = -1;
    if (shape == last || shape < 0 || shape >= (int)SDL_arraysize(cursors))
        return;
    static const SDL_SystemCursor kinds[] = {SDL_SYSTEM_CURSOR_DEFAULT,   SDL_SYSTEM_CURSOR_TEXT,
                                             SDL_SYSTEM_CURSOR_EW_RESIZE, SDL_SYSTEM_CURSOR_NS_RESIZE,
                                             SDL_SYSTEM_CURSOR_POINTER,   SDL_SYSTEM_CURSOR_MOVE,
                                             SDL_SYSTEM_CURSOR_CROSSHAIR, SDL_SYSTEM_CURSOR_MOVE,
                                             SDL_SYSTEM_CURSOR_NWSE_RESIZE, SDL_SYSTEM_CURSOR_NESW_RESIZE};
    if (!cursors[shape])
        cursors[shape] = SDL_CreateSystemCursor(kinds[shape]);
    SDL_SetCursor(cursors[shape]);
    last = shape;
}
void host_ime(const Rect *b) {
    SDL_Rect area = {(int)(b->x / mouse_scale), (int)(b->y / mouse_scale), 1, (int)(b->h / mouse_scale)};
    SDL_SetTextInputArea(window, &area, 0);
}
void mark_command(void) {
    point_count = 0;
    event_ts = SDL_GetTicksNS();
}
void record_frame(bool rows) {
    Uint64 now = SDL_GetTicksNS();
    if (!first)
        first = now - started;
    if (rows && !useful)
        useful = now - started;
    if (event_ts && event_ts < now)
        samples[sample_count++ % SDL_arraysize(samples)] = now - event_ts;
    event_ts = 0;
}
static int compare_times(const void *a, const void *b) {
    Uint64 x = *(const Uint64 *)a, y = *(const Uint64 *)b;
    return (x > y) - (x < y);
}
const char *metrics(void) {
    static char buf[512];
    Uint64 copy[SDL_arraysize(samples)];
    size_t n = SDL_min(sample_count, SDL_arraysize(samples));
    memcpy(copy, samples, n * sizeof(*copy));
    SDL_qsort(copy, n, sizeof(*copy), compare_times);
    SDL_snprintf(buf, sizeof buf,
                 "{\"driver\":\"%s\",\"renderer\":\"%s\",\"paintMs\":%.3f,\"rowsMs\":%.3f,\"inputFrames\":%u,"
                 "\"p95Ms\":%.3f}",
                 SDL_GetCurrentVideoDriver(), SDL_GetRendererName(renderer), first / 1e6, useful / 1e6,
                 sample_count, n ? copy[(n - 1) * 95 / 100] / 1e6 : 0);
    return buf;
}
static int modifiers(SDL_Keymod m) {
    return ((m & SDL_KMOD_SHIFT) ? 1 : 0) | ((m & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) ? 2 : 0) |
           ((m & SDL_KMOD_ALT) ? 4 : 0);
}
static const char *key_name(SDL_Keycode code) {
    switch (code) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        return "Enter";
    case SDLK_PAGEUP:
        return "PageUp";
    case SDLK_PAGEDOWN:
        return "PageDown";
    case SDLK_KP_PLUS:
        return "+";
    case SDLK_KP_MINUS:
        return "-";
    default:
        return SDL_GetKeyName(code);
    }
}
static int event_string(int type, const char *s) {
    SDL_free(event_text);
    event_text = SDL_strdup(s ? s : "");
    return type;
}
// Hit testing uses whole pixels. The remainder keeps pen strokes smooth.
static void locate(Input *out, float x, float y) {
    double px = (double)x * mouse_scale, py = (double)y * mouse_scale;
    out->x = (int)px;
    out->y = (int)py;
    out->fx = px - out->x;
    out->fy = py - out->y;
}
// Coalesce only adjacent samples. A click, wheel event, key, or any other
// event is a barrier. Relative movement still sums to the full pan distance.
static void coalesce(SDL_Event *event) {
    SDL_Event batch[64];
    for (int chunk = 0; chunk < 16; ++chunk) {
        int n = SDL_PeepEvents(batch, SDL_arraysize(batch), SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST);
        int count = 0;
        while (count < n && batch[count].type == SDL_EVENT_MOUSE_MOTION &&
               batch[count].motion.windowID == event->motion.windowID)
            ++count;
        if (!count)
            break;
        n = SDL_PeepEvents(batch, count, SDL_GETEVENT, SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_MOTION);
        if (n <= 0)
            break;
        // Keep the curved path between frames for freehand input. All
        // other interactions still process just the final position.
        if (event->motion.state & SDL_BUTTON_LMASK) {
            for (int i = 0; i < n; ++i) {
                const SDL_MouseMotionEvent *m = i ? &batch[i - 1].motion : &event->motion;
                locate(&stroke_points[point_count++], m->x, m->y);
            }
        }
        float dx = event->motion.xrel, dy = event->motion.yrel;
        for (int i = 0; i < n; i++) {
            dx += batch[i].motion.xrel;
            dy += batch[i].motion.yrel;
        }
        *event = batch[n - 1];
        event->motion.xrel = dx;
        event->motion.yrel = dy;
        if (n < (int)SDL_arraysize(batch))
            break;
    }
}
int host_poll(Input *out, int delay) {
    SDL_Event e;
    static bool redraw, completed;
    point_count = 0;
    if (completed) {
        drop_reset();
        completed = false;
    }
    if (redraw) {
        redraw = false;
        return 1;
    }
    redraw = preview_tick();
    if (!SDL_WaitEventTimeout(&e, redraw ? 0 : delay)) {
        drag_poll(NULL);
        if (redraw) {
            redraw = false;
            return 1;
        }
        return 0;
    }
    drag_poll(&e);
    out->mods = modifiers(SDL_GetModState());
    if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_MOUSE_WHEEL ||
        e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_TEXT_INPUT)
        event_ts = e.common.timestamp;
    switch (e.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        return 2;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        if (!density())
            return 2;
        return 1;
    case SDL_EVENT_WINDOW_RESIZED:
        if (e.window.windowID == SDL_GetWindowID(window) &&
            !(SDL_GetWindowFlags(window) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED | SDL_WINDOW_FULLSCREEN))) {
            out->x = e.window.data1;
            out->y = e.window.data2;
            return 19;
        }
        return 1;
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        return 1;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        return 13;
    case SDL_EVENT_CLIPBOARD_UPDATE:
        clipboard_changed();
        return 0;
    case SDL_EVENT_KEY_UP:
        return e.key.key == SDLK_SPACE ? event_string(23, "Space") : 0;
    case SDL_EVENT_KEY_DOWN: {
        // Require a deliberate press for confirmations, undo/redo and new documents.
        if (e.key.repeat && (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER ||
            ((e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) && (e.key.key == SDLK_Z || e.key.key == SDLK_Y ||
              e.key.key == SDLK_G || e.key.key == SDLK_M))))
            return 0;
        out->mods = modifiers(e.key.mod);
        char key[96];
        const char *name = key_name(e.key.key);
        if ((e.key.mod & SDL_KMOD_MODE) || !name || !*name)
            return 0;
        SDL_snprintf(key, sizeof key, "%s%s%s%s", (out->mods & 2) ? "Ctrl+" : "",
                     (out->mods & 4) ? "Alt+" : "", (out->mods & 1) ? "Shift+" : "", name);
        return event_string(3, key);
    }
    case SDL_EVENT_TEXT_INPUT:
        return event_string(4, e.text.text);
    case SDL_EVENT_TEXT_EDITING:
        return event_string(5, e.edit.text);
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        out->x = out->y = -1;
        return 6;
    case SDL_EVENT_MOUSE_MOTION:
        coalesce(&e);
        event_ts = e.common.timestamp;
        locate(out, e.motion.x, e.motion.y);
        out->dx = (int)roundf(e.motion.xrel * mouse_scale);
        out->dy = (int)roundf(e.motion.yrel * mouse_scale);
        return 6;
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        locate(out, e.button.x, e.button.y);
        out->clicks = e.button.clicks;
        if (e.button.button == SDL_BUTTON_MIDDLE)
            return e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? 20 : 21;
        if (e.type == SDL_EVENT_MOUSE_BUTTON_UP)
            return e.button.button == SDL_BUTTON_LEFT ? 8 : 0;
        if (e.button.button == SDL_BUTTON_X1)
            return event_string(3, "Alt+Left");
        if (e.button.button == SDL_BUTTON_X2)
            return event_string(3, "Alt+Right");
        if (e.button.button == SDL_BUTTON_RIGHT)
            return 9;
        return e.button.button == SDL_BUTTON_LEFT ? 7 : 0;
    case SDL_EVENT_MOUSE_WHEEL:
        out->x = (int)(e.wheel.mouse_x * mouse_scale);
        out->y = (int)(e.wheel.mouse_y * mouse_scale);
        out->wheel = (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1) * e.wheel.y;
        return 10;
    case SDL_EVENT_DROP_BEGIN:
    case SDL_EVENT_DROP_POSITION:
    case SDL_EVENT_DROP_FILE:
    case SDL_EVENT_DROP_COMPLETE:
        if (e.drop.windowID != SDL_GetWindowID(window))
            return 0;
        completed = e.type == SDL_EVENT_DROP_COMPLETE;
        return drop_event(&e.drop, out, mouse_scale);
    default:
        return service_event(&e);
    }
}
double host_preview(SLICE(op), double v, int x, int y) {
    if (IS(op, "busy"))
        return preview_busy();
    if (IS(op, "play"))
        preview_toggle_play();
    if (IS(op, "seek"))
        preview_seek(v);
    if (IS(op, "seek-hit"))
        return preview_seek_hit(x, y);
    if (IS(op, "seek-at"))
        preview_seek_at(x);
    if (IS(op, "zoom"))
        preview_zoom(v, x, y);
    if (IS(op, "pan"))
        preview_pan(x, y);
    if (IS(op, "wheel")) {
        if (!strcmp(preview_status(), "image"))
            preview_zoom(pow(1.2, v), x, y);
        else
            preview_scroll((int)(v > 0 ? floor(-v * 3) : ceil(-v * 3)));
    }
    return preview_scale();
}

// Begin reading both folders before waiting on graphics driver startup.
static bool graphics_ready;
bool host_graphics(void) {
    renderer = SDL_CreateRenderer(window, NULL);
    if (!renderer)
        renderer = SDL_CreateRenderer(window, "software");
    if (!renderer)
        return false;
    scale = SDL_clamp(SDL_GetWindowDisplayScale(window), 1.f, 4.f);
    if (!draw_init(renderer, scale) || !density())
        return false;
    SDL_StartTextInput(window);
    preview_init(renderer);
    graphics_ready = true;
    return true;
}

int main(int argc, char **argv) {
    started = SDL_GetTicksNS();
    const char *script = NULL;
    if (argc == 3 && !strcmp(argv[1], "--script"))
        script = argv[2];
    else if (argc == 2 && argv[1][0] != '-')
        startup_dir = argv[1];
    else if (argc != 1) {
        fprintf(stderr, "Usage: workbench [directory | --script FILE|-]\n");
        return 2;
    }
    scripting = script != NULL;
    if (scripting)
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    SDL_SetAppMetadata("Workbench", "0.1.0", "io.github.tris790.workbench2");
    if (!SDL_Init(SDL_INIT_VIDEO) || !TTF_Init())
        goto fail;
    window = SDL_CreateWindow("Workbench", 1120, 720, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window)
        goto fail;
    SDL_SetWindowMinimumSize(window, 380, 200);
    center_window(1120, 720);
    drag_init(window);
    services_start();
    if (script) {
        FILE *stream = stdin;
        if (strcmp(script, "-")) {
#ifdef _WIN32
            wchar_t *wide = (wchar_t *)SDL_iconv_string("WCHAR_T", "UTF-8", script, SDL_strlen(script) + 1);
            stream = wide ? _wfopen(wide, L"rb") : NULL;
            SDL_free(wide);
#else
            stream = fopen(script, "r");
#endif
        }
        if (!stream) {
            perror("Script");
            return 2;
        }
        read_script(stream);
    }
    int code = wb_main();
    if (blood_last_trap_code()) {
        fprintf(stderr, "Blood: %s\n", blood_last_trap_msg());
        code = 1;
    }
    drag_shutdown();
    drop_reset();
    services_stop();
    documents_shutdown();
    listings_shutdown();
    if (graphics_ready)
        preview_shutdown();
    else
        fprintf(stderr, "Graphics initialization failed: %s\n", SDL_GetError());
    draw_shutdown();
    for (size_t i = 0; i < SDL_arraysize(cursors); i++)
        SDL_DestroyCursor(cursors[i]);
    SDL_free(event_text);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    TTF_Quit();
    SDL_Quit();
    return code;
fail:
    fprintf(stderr, "Workbench: %s\n", SDL_GetError());
    return 1;
}
