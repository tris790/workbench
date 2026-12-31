// Standalone native checks run by make check-documents.
#include "canvas/internal.h"
#include "preview/internal.h"
#include "ui/bridge.h"
#include <assert.h>
#include <stdio.h>
#include <glib.h>

SDL_Renderer *renderer;
float scale = 1;
static Rect area = {0, 0, 960, 600};

// Isolate the board from the host font atlas and video player.
void host_ime(const Rect *cursor) {
    (void)cursor;
}
void host_fill(const Rect *b, Uint32 c) {
    (void)b;
    (void)c;
}
void host_text(SLICE(s), int x, int y, int w, int style, Uint32 c) {
    (void)s;
    (void)s_len;
    (void)x;
    (void)y;
    (void)w;
    (void)style;
    (void)c;
}
void draw_text(const char *s, float x, float y, float w, int style, Uint32 c) {
    (void)s;
    (void)x;
    (void)y;
    (void)w;
    (void)style;
    (void)c;
}
int text_width(const char *s, int style) {
    (void)style;
    return strlen(s) * 10;
}
unsigned text_cells(const char *s, size_t n, Uint8 *out) {
    (void)s;
    if (out)
        memset(out, 1, n);
    return n;
}
bool preview_publish(const PreviewRequest *req, PreviewContent data) {
    (void)req;
    discard_content(&data);
    return false;
}

static void input(Canvas *c, int type, int x, int y, const char *text) {
    assert(canvas_event(c, area, type, &(Input){.x = x, .y = y, .clicks = 1}, text));
}
static void key(Canvas *c, const char *text) {
    input(c, 3, 0, 0, text);
}
static void double_click(Canvas *c, int x, int y) {
    input(c, 7, x, y, "");
    input(c, 8, x, y, "");
    Input e = {.x = x, .y = y, .clicks = 2};
    assert(canvas_event(c, area, 7, &e, ""));
    assert(canvas_event(c, area, 8, &e, ""));
}
static void paint(Canvas *c) {
    canvas_draw(c, area, true);
    SDL_RenderPresent(renderer);
}
static void zoom(Canvas *c, int x, int y, double amount) {
    assert(canvas_event(c, area, 10, &(Input){.x = x, .y = y, .wheel = amount}, ""));
    paint(c);
}

static void loaded(Canvas *c) {
    Uint64 deadline = SDL_GetTicks() + 5000;
    while (canvas_busy(c) && SDL_GetTicks() < deadline) {
        canvas_tick(c);
        SDL_Delay(1);
    }
    assert(!canvas_busy(c));
}

static void round_trip(Canvas *c) {
    size_t n, m;
    Canvas *snap = canvas_snapshot(c);
    void *bytes = canvas_save(snap, &n);
    assert(bytes && n >= 8);
    Canvas *other = canvas_new();
    assert(!canvas_load(other, bytes, n - 1));
    assert(canvas_load(other, bytes, n) && !canvas_dirty(other));
    assert(other->tool == PEN);
    assert(other->count == c->count);
    void *saved = canvas_save(other, &m);
    assert(saved && n == m && !memcmp(saved, bytes, n));
    SDL_Surface *preview = canvas_preview(bytes, n);
    assert(preview && preview->w <= 1600 && preview->h <= 1600);
    SDL_DestroySurface(preview);
    SDL_free(bytes);
    SDL_free(saved);
    if (c->count) {
        void *png = canvas_png(other, false, &m);
        assert(png && m > 24 && !memcmp(png, "\211PNG\r\n\032\n", 8));
        SDL_free(png);
    }
    canvas_free(other);
    canvas_free(snap);
}

static const void *SDLCALL offer_png(void *userdata, const char *mime, size_t *size) {
    Payload *d = userdata;
    if (!mime || strcmp(mime, "image/png"))
        return NULL;
    *size = d->bytes;
    return d->png;
}

static void repeat_tools(void) {
    Canvas *c = canvas_new();
    const char *keys[] = {"R", "O", "L", "A", "T"};
    const int kinds[] = {BOX, OVAL, SEGMENT, ARROW, LABEL};
    for (size_t i = 0; i < SDL_arraysize(keys); ++i) {
        key(c, keys[i]);
        int start = c->count;
        for (int j = 0; j < 2; ++j) {
            int x = 100 + j * 120;
            input(c, 7, x, 150, "");
            input(c, 8, x + 80, 210, "");
            if (kinds[i] == LABEL) {
                input(c, 4, 0, 0, "Label");
                key(c, "Enter");
            }
            assert(c->count == start + j + 1 && c->items[start + j].kind == kinds[i]);
            assert(c->tool == kinds[i] && !c->picked);
        }
        key(c, "Ctrl+Z");
        assert(c->count == start + 1 && c->tool == kinds[i]);
        key(c, "Ctrl+Y");
        assert(c->count == start + 2 && c->tool == kinds[i] && !c->picked);
    }
    key(c, "Escape");
    assert(c->tool == SELECT);
    canvas_free(c);
}

static void modified_down(Canvas *c, int x, int y, int mods) {
    assert(canvas_event(c, area, 7, &(Input){.x = x, .y = y, .clicks = 1, .mods = mods}, ""));
}

static void press_modified(Canvas *c, int button, int mods) {
    int x = 0;
    while (x < area.w && board_button(area, x, 18) != button)
        ++x;
    assert(x < area.w);
    modified_down(c, x, 18, mods);
    input(c, 8, x, 18, "");
}
static void press(Canvas *c, int button) {
    press_modified(c, button, 0);
}
static Point menu_at(Canvas *c, int id) {
    for (int y = area.y; y < area.y + area.h; ++y)
        for (int x = area.x; x < area.x + area.w; ++x)
            if (board_menu_button(c, area, x, y) == id)
                return (Point){x, y};
    assert(!"menu target is reachable");
    return (Point){0};
}
static void choose(Canvas *c, int menu, int id, int mods) {
    press(c, menu);
    assert(c->menu.on && c->menu_for == menu);
    Point p = menu_at(c, id);
    modified_down(c, p.x, p.y, mods);
    input(c, 8, p.x, p.y, "");
}
static void swatch(Canvas *c, int index, bool shift) {
    choose(c, INK, SWATCH + index, shift);
    assert(!c->menu.on);
}

static void multi_select(SDL_Surface *screen) {
    Canvas *c = canvas_new();
    key(c, "R");
    for (int i = 0; i < 6; ++i) {
        int x = 100 + (i / 2) * 120, y = i % 2 ? 320 : 140;
        input(c, 7, x, y, "");
        input(c, 8, x + 80, y + 60, "");
    }
    canvas_saved(c);
    key(c, "V");
    input(c, 7, 445, 230, "");
    input(c, 6, 225, 100, "");
    assert(c->picked == 2 && c->picks[0] == 2 && c->picks[1] == 4);
    paint(c);
    Uint8 r, g, b, a;
    assert(SDL_ReadSurfacePixel(screen, 225, 115, &r, &g, &b, &a) && b > 220);
    input(c, 6, 80, 100, "");
    assert(c->picked == 3);
    input(c, 8, 80, 100, "");
    assert(c->picked == 3 && c->picks[0] == 0 && c->picks[1] == 2 && c->picks[2] == 4);
    assert(!canvas_dirty(c));
    paint(c);
    assert(SDL_ReadSurfacePixel(screen, 225, 115, &r, &g, &b, &a) && b < 150);
    input(c, 7, 30, 250, "");
    input(c, 6, 300, 400, "");
    assert(c->picked == 2 && c->picks[0] == 1);
    key(c, "Escape");
    assert(c->picked == 3 && c->picks[0] == 0 && c->picks[2] == 4);
    modified_down(c, 80, 300, 1);
    input(c, 8, 190, 400, "");
    assert(c->picked == 4 && c->picks[1] == 1);
    modified_down(c, 100, 320, 2);
    input(c, 8, 100, 320, "");
    assert(c->picked == 3 && c->picks[1] == 2);
    key(c, "F");
    assert(c->items[0].filled && !c->items[1].filled && c->items[4].filled);
    key(c, "Ctrl+Z");
    assert(!canvas_dirty(c) && !c->filled && !c->items[0].filled && !c->items[4].filled);
    Point origin = c->items[0].a;
    input(c, 7, 220, 140, "");
    paint(c);
    assert(c->move_region.w > 0);
    input(c, 6, 260, 170, "");
    paint(c);
    assert(SDL_ReadSurfacePixel(screen, 140, 185, &r, &g, &b, &a) && r > 180);
    input(c, 8, 260, 170, "");
    assert(c->picked == 3 && c->items[0].a.x == origin.x + 40 && c->items[4].a.y == origin.y + 30);
    assert(c->items[1].a.x == origin.x);
    key(c, "Ctrl+Z");
    assert(!canvas_dirty(c) && c->items[0].a.x == origin.x && c->items[4].a.y == origin.y);
    input(c, 7, 420, 200, "");
    input(c, 6, 740, 260, "");
    paint(c);
    input(c, 8, 740, 260, "");
    assert(c->picked == 3 && c->frame.w == 640 && c->items[0].a.x == origin.x);
    assert(c->items[4].a.x == origin.x + 480 && c->items[0].weight == 10);
    key(c, "Ctrl+Z");
    assert(!canvas_dirty(c) && c->frame.w == 320);
    key(c, "Ctrl+D");
    assert(c->count == 9 && c->picked == 3 && c->items[8].a.x == c->items[4].a.x + 18);
    key(c, "Ctrl+Z");
    assert(c->count == 6 && !canvas_dirty(c));
    input(c, 7, 75, 120, "");
    input(c, 8, 450, 220, "");
    key(c, "Ctrl+X");
    assert(c->count == 3 && !c->picked && c->items[0].a.y == origin.y + 180);
    key(c, "Ctrl+Z");
    assert(c->picked == 3 && c->count == 6 && !canvas_dirty(c));
    for (int i = 0; i < 6; ++i) {
        assert(c->items[i].a.x == origin.x + (i / 2) * 120);
        assert(c->items[i].a.y == origin.y + (i % 2) * 180);
    }
    key(c, "Ctrl+Y");
    assert(c->count == 3 && !c->picked);
    key(c, "Ctrl+V");
    loaded(c);
    assert(c->count == 6 && c->picked == 3 && c->items[5].a.x == c->items[3].a.x + 240);
    key(c, "Ctrl+A");
    key(c, "Delete");
    assert(!c->count && !c->picked && c->bytes == 8);
    key(c, "Ctrl+Z");
    assert(c->count == 6 && c->picked == 6);
    round_trip(c);
    assert(SDL_ClearClipboardData());
    canvas_free(c);
}

static void at_point(Point p, double x, double y) {
    assert(fabs(p.x - x) < .001 && fabs(p.y - y) < .001);
}

// Drag each corner by a fixed amount. The opposite one must stay in place.
static void corner_resize(void) {
    Canvas *c = canvas_new();
    key(c, "R");
    input(c, 7, 200, 200, "");
    input(c, 8, 400, 300, "");
    key(c, "V");
    input(c, 7, 300, 250, "");
    input(c, 8, 300, 250, "");
    canvas_saved(c);
    Shape old = c->items[0];
    for (int corner = 0; corner < 4; ++corner) {
        bool left = corner & LEFT, top = corner & TOP;
        int x = left ? 200 : 400, y = top ? 200 : 300;
        assert(canvas_cursor(c, area, &(Input){.x = x, .y = y}) == (left == top ? 8 : 9));
        input(c, 7, x, y, "");
        input(c, 6, x + 20, y - 30, "");
        paint(c);
        input(c, 8, x + 20, y - 30, "");
        Shape s = c->items[0];
        at_point(s.a, old.a.x + (left ? 20 : 0), old.a.y - (top ? 30 : 0));
        at_point(s.b, old.b.x + (left ? 0 : 20), old.b.y - (top ? 0 : 30));
        key(c, "Ctrl+Z");
        assert(!canvas_dirty(c));
    }
    // Dragging past the opposite corner stops instead of flipping.
    input(c, 7, 200, 200, "");
    input(c, 8, 600, 500, "");
    at_point(c->items[0].b, old.b.x, old.b.y);
    assert(c->items[0].a.x < old.b.x && c->items[0].a.y < old.b.y);
    key(c, "Ctrl+Z");

    // Groups scale evenly about the opposite corner.
    key(c, "Ctrl+D");
    key(c, "Ctrl+A");
    Box frame = c->frame;
    for (int corner = 0; corner < 4; ++corner) {
        bool left = corner & LEFT, top = corner & TOP;
        int x = left ? 193 : 425, y = top ? 193 : 325;
        input(c, 7, x, y, "");
        input(c, 6, x + (left ? -218 : 218), y + (top ? -118 : 118), "");
        paint(c);
        input(c, 8, x + (left ? -218 : 218), y + (top ? -118 : 118), "");
        assert(fabs(c->frame.w - 2 * frame.w) < .001 && fabs(c->frame.h - 2 * frame.h) < .001);
        at_point((Point){c->frame.x, c->frame.y}, frame.x - (left ? frame.w : 0), frame.y - (top ? frame.h : 0));
        key(c, "Ctrl+Z");
    }
    key(c, "Delete");

    // Either end of a line moves alone.
    key(c, "L");
    input(c, 7, 200, 400, "");
    input(c, 8, 400, 300, "");
    key(c, "V");
    input(c, 7, 300, 350, "");
    input(c, 8, 300, 350, "");
    old = c->items[0];
    input(c, 7, 200, 400, "");
    input(c, 8, 230, 410, "");
    at_point(c->items[0].a, old.a.x + 30, old.a.y + 10);
    at_point(c->items[0].b, old.b.x, old.b.y);
    key(c, "Delete");

    // A tiny shape can still be moved by its top-left corner.
    key(c, "R");
    input(c, 7, 300, 300, "");
    input(c, 8, 312, 312, "");
    key(c, "V");
    input(c, 7, 300, 300, "");
    input(c, 8, 300, 300, "");
    old = c->items[0];
    input(c, 7, 300, 300, "");
    input(c, 8, 340, 320, "");
    at_point(c->items[0].a, old.a.x + 40, old.a.y + 20);
    at_point(c->items[0].b, old.b.x + 40, old.b.y + 20);
    canvas_free(c);
}

static void connections(SDL_Surface *screen) {
    Canvas *c = canvas_new();
    key(c, "R");
    input(c, 7, 100, 140, "");
    input(c, 8, 260, 240, "");
    key(c, "O");
    input(c, 7, 560, 140, "");
    input(c, 8, 720, 240, "");
    key(c, "A");
    input(c, 6, 264, 193, "");
    assert(c->candidate == 0 && c->snap);
    input(c, 7, 264, 193, "");
    input(c, 6, 553, 189, "");
    assert(c->candidate == 1 && c->snap && c->draft.from && c->draft.to);
    paint(c);
    Uint8 r, g, b, alpha;
    assert(SDL_ReadSurfacePixel(screen, 560, 190, &r, &g, &b, &alpha) && g > 220);
    input(c, 8, 553, 189, "");
    assert(c->count == 3 && c->bound == 1);
    Shape arrow = c->items[2];
    assert(arrow.kind == ARROW && arrow.from >> 2 == c->items[0].id && arrow.to >> 2 == c->items[1].id);
    assert(arrow.a.x == c->items[0].b.x && arrow.b.x == c->items[1].a.x && arrow.a.y == arrow.b.y);
    round_trip(c);

    // Both live feedback and the committed arrow follow just the moved side.
    key(c, "V");
    input(c, 7, 145, 170, "");
    input(c, 6, 185, 200, "");
    assert(c->picked == 1 && c->moving == 2 && c->flexible);
    Shape preview = board_transformed(c, 2);
    assert(preview.a.x == arrow.a.x + 40 && preview.a.y == arrow.a.y + 30 && preview.b.x == arrow.b.x);
    paint(c);
    assert(!c->move_region.w);
    input(c, 8, 185, 200, "");
    assert(c->items[2].a.x == preview.a.x && c->items[2].a.y == preview.a.y);
    input(c, 7, 300, 270, "");
    input(c, 8, 330, 290, "");
    assert(c->items[2].a.x == arrow.a.x + 70 && c->items[2].a.y == arrow.a.y + 40);
    key(c, "Ctrl+Z");
    key(c, "Ctrl+Z");
    assert(c->items[2].a.x == arrow.a.x && c->items[2].a.y == arrow.a.y);

    // Reselect the tail on another port and detach the head.
    input(c, 7, 400, 190, "");
    input(c, 8, 400, 190, "");
    input(c, 7, 260, 190, "");
    input(c, 8, 182, 147, "");
    assert(c->items[2].from && c->items[2].a.y == c->items[0].a.y && c->items[2].to == arrow.to);
    input(c, 7, 560, 190, "");
    input(c, 8, 470, 320, "");
    assert(c->items[2].from && !c->items[2].to);
    key(c, "Ctrl+Z");
    key(c, "Ctrl+Z");
    assert(c->items[2].from == arrow.from && c->items[2].to == arrow.to);

    // An external target stays put even if the arrow is picked with the source.
    modified_down(c, 160, 150, 1);
    input(c, 8, 160, 150, "");
    assert(c->picked == 2);
    input(c, 7, 150, 160, "");
    input(c, 8, 190, 180, "");
    assert(c->items[2].a.x == arrow.a.x + 40 && c->items[2].b.x == arrow.b.x);
    key(c, "Ctrl+Z");
    key(c, "Ctrl+D");
    assert(c->count == 5 && c->items[4].from >> 2 == c->items[3].id && !c->items[4].to);
    key(c, "Ctrl+Z");
    key(c, "Ctrl+A");
    key(c, "Ctrl+C");
    key(c, "Ctrl+V");
    loaded(c);
    assert(c->count == 6 && c->bound == 2);
    assert(c->items[5].from >> 2 == c->items[3].id && c->items[5].to >> 2 == c->items[4].id);
    assert(c->items[5].from != arrow.from && c->items[5].to != arrow.to);
    round_trip(c);
    key(c, "Ctrl+Z");
    assert(SDL_ClearClipboardData());

    // Deleted targets never rebind to a different shape in the same slot.
    input(c, 7, 140, 170, "");
    input(c, 8, 140, 170, "");
    key(c, "Delete");
    assert(c->count == 2 && c->items[1].a.x == arrow.a.x);
    size_t bytes;
    void *saved = canvas_save(c, &bytes);
    Canvas *copy = canvas_new();
    assert(saved && canvas_load(copy, saved, bytes));
    assert(!copy->items[1].from && copy->items[1].to >> 2 == copy->items[0].id);
    key(copy, "V");
    input(copy, 7, 640, 190, "");
    input(copy, 8, 650, 230, "");
    assert(copy->items[1].a.x == arrow.a.x && copy->items[1].b.y == arrow.b.y + 40);
    canvas_free(copy);
    // Reject a link that refers to the arrow itself.
    ((Uint8 *)saved)[bytes - 4] = 8;
    copy = canvas_new();
    assert(!canvas_load(copy, saved, bytes));
    canvas_free(copy);
    SDL_free(saved);
    key(c, "Ctrl+Z");
    assert(c->count == 3 && c->bound == 1);
    input(c, 7, 140, 170, "");
    input(c, 8, 150, 185, "");
    assert(c->items[2].a.y == arrow.a.y + 15);
    canvas_free(c);
}

// Measure bright text inside the shape, excluding the outline and handles.
static void centered_text(SDL_Surface *screen, int x, int y) {
    int left = 960, top = 600, right = 0, bottom = 0;
    int rose = 0;
    for (int j = y - 35; j <= y + 35; ++j) {
        for (int i = x - 65; i <= x + 65; ++i) {
            Uint8 r, g, b, a;
            assert(SDL_ReadSurfacePixel(screen, i, j, &r, &g, &b, &a));
            if (r < 160)
                continue;
            if (r > 240 && g < 150 && b > 155 && b < 190)
                ++rose;
            left = SDL_min(left, i);
            right = SDL_max(right, i);
            top = SDL_min(top, j);
            bottom = SDL_max(bottom, j);
        }
    }
    assert(rose > 10 && right - left > 20 && bottom - top > 5);
    assert(abs(left + right - 2 * x) <= 8 && abs(top + bottom - 2 * y) <= 8);
}

static void shape_text(SDL_Surface *screen) {
    for (int kind = BOX; kind <= OVAL; ++kind) {
        Canvas *c = canvas_new();
        key(c, kind == BOX ? "R" : "O");
        input(c, 7, 100, 100, "");
        input(c, 8, 340, 240, "");
        key(c, "V");
        input(c, 7, 220, 170, "");
        input(c, 8, 220, 170, "");
        Shape original = c->items[0];
        canvas_saved(c);
        // SDL sends key-down before committed text, including for tool keys.
        key(c, "A");
        input(c, 4, 0, 0, "API");
        assert(canvas_writing(c) && c->tool == SELECT);
        paint(c);
        swatch(c, 6, false);
        assert(canvas_writing(c) && c->draft.color == original.color && c->ink == board_colors[0]);
        key(c, "Ctrl+Z");
        assert(canvas_writing(c) && text_color(&c->draft) == board_colors[0]);
        key(c, "Ctrl+Y");
        assert(text_color(&c->draft) == board_colors[6]);
        paint(c);
        centered_text(screen, 220, 170);
        key(c, "Shift+Enter");
        input(c, 4, 0, 0, "Cache");
        paint(c);
        centered_text(screen, 220, 170);
        key(c, "Enter");
        assert(c->count == 1 && c->picked == 1 && c->items[0].id == original.id);
        assert(c->items[0].kind == kind && !strcmp(c->items[0].data->text, "API\nCache"));
        assert(c->items[0].b.x == original.b.x && c->items[0].b.y == original.b.y);
        assert(c->paths && c->paths == path_bytes(c->items));
        key(c, "Ctrl+Z");
        assert(!canvas_dirty(c) && !c->items[0].data && !c->paths);
        key(c, "Ctrl+Y");
        canvas_saved(c);
        key(c, "Enter");
        assert(canvas_writing(c) && !c->text_selected);
        swatch(c, 2, false);
        assert(canvas_dirty(c));
        swatch(c, 6, false);
        assert(!canvas_dirty(c));
        swatch(c, 2, false);
        key(c, "Enter");
        assert(c->items[0].color == original.color && text_color(c->items) == board_colors[2]);
        key(c, "Ctrl+Z");
        assert(!canvas_dirty(c) && text_color(c->items) == board_colors[6]);
        input(c, 7, 220, 170, "");
        input(c, 6, 350, 250, "");
        paint(c);
        centered_text(screen, 350, 250);
        input(c, 8, 350, 250, "");
        input(c, 7, 470, 320, "");
        input(c, 8, 550, 400, "");
        paint(c);
        centered_text(screen, 390, 290);
        round_trip(c);
        key(c, "Ctrl+D");
        assert(text_color(c->items + 1) == board_colors[6]);
        key(c, "Enter");
        key(c, "Ctrl+A");
        swatch(c, 3, false);
        assert(c->text_selected);
        input(c, 4, 0, 0, "New");
        key(c, "Enter");
        assert(!strcmp(c->items[0].data->text, "API\nCache"));
        assert(!strcmp(c->items[1].data->text, "New"));
        input(c, 4, 0, 0, " change");
        swatch(c, 7, false);
        key(c, "Escape");
        assert(!strcmp(c->items[1].data->text, "New") && text_color(c->items + 1) == board_colors[3]);
        double_click(c, 408, 308);
        assert(canvas_writing(c) && c->text_selected);
        key(c, "Delete");
        key(c, "Enter");
        assert(c->count == 2 && c->items[1].kind == kind && !c->items[1].data);
        assert(!c->items[1].label_swatch);
        double_click(c, 408, 308);
        assert(canvas_writing(c) && !c->text_selected);
        key(c, "Escape");
        key(c, "Ctrl+Z");
        assert(!strcmp(c->items[1].data->text, "New"));
        key(c, "Ctrl+C");
        key(c, "Ctrl+V");
        loaded(c);
        assert(c->count == 3 && !strcmp(c->items[2].data->text, "New"));
        assert(text_color(c->items + 2) == board_colors[3]);
        assert(SDL_ClearClipboardData());
        canvas_free(c);
    }
}

static void double_click_text(void) {
    Canvas *c = canvas_new();
    key(c, "T");
    input(c, 7, 140, 150, "");
    input(c, 8, 140, 150, "");
    input(c, 4, 0, 0, "First line");
    key(c, "Shift+Enter");
    input(c, 4, 0, 0, "Second line");
    key(c, "Enter");
    canvas_saved(c);
    double_click(c, 160, 160);
    assert(c->tool == LABEL && c->text_selected && !canvas_dirty(c));
    key(c, "Ctrl+C");
    char *text = SDL_GetClipboardText();
    assert(text && !strcmp(text, "First line\nSecond line"));
    SDL_free(text);
    input(c, 4, 0, 0, "Replacement");
    assert(!c->text_selected && !strcmp(c->draft.data->text, "Replacement"));
    key(c, "Ctrl+Z");
    assert(c->text_selected && canvas_writing(c) && !canvas_dirty(c));
    assert(!strcmp(c->draft.data->text, "First line\nSecond line"));
    key(c, "Ctrl+Shift+Z");
    assert(!c->text_selected && !strcmp(c->draft.data->text, "Replacement"));
    key(c, "Ctrl+Z");
    input(c, 4, 0, 0, "a");
    input(c, 4, 0, 0, "b");
    key(c, "Ctrl+Y");
    assert(!strcmp(c->draft.data->text, "ab"));
    key(c, "Ctrl+Z");
    assert(c->text_selected && !canvas_dirty(c));
    key(c, "Escape");
    assert(!canvas_dirty(c) && !strcmp(c->items[0].data->text, "First line\nSecond line"));
    key(c, "V");
    double_click(c, 160, 160);
    assert(c->text_selected && !canvas_dirty(c));
    key(c, "Ctrl+X");
    assert(!c->text_selected && !c->draft.data->bytes);
    key(c, "Ctrl+V");
    assert(!canvas_dirty(c));
    double_click(c, 160, 160);
    input(c, 4, 0, 0, "Final");
    key(c, "Enter");
    assert(c->count == 1 && !strcmp(c->items[0].data->text, "Final"));
    key(c, "Ctrl+Z");
    assert(!canvas_dirty(c) && !strcmp(c->items[0].data->text, "First line\nSecond line"));
    assert(SDL_ClearClipboardData());
    canvas_free(c);
}

static void selection_text_color(void) {
    Canvas *c = canvas_new();
    key(c, "R");
    key(c, "F");
    for (int x = 100; x <= 500; x += 200) {
        input(c, 7, x, 200, "");
        input(c, 8, x + 160, 300, "");
    }
    key(c, "V");
    input(c, 7, 160, 250, "");
    input(c, 8, 160, 250, "");
    input(c, 4, 0, 0, "Start");
    key(c, "Enter");
    swatch(c, 1, false);
    assert(c->items[0].color == board_colors[1] && !c->items[0].label_swatch);
    key(c, "Escape");
    key(c, "T");
    input(c, 7, 180, 400, "");
    input(c, 4, 0, 0, "Finish");
    swatch(c, 2, false);
    assert(canvas_writing(c));
    key(c, "Enter");
    key(c, "Ctrl+A");
    assert(c->picked == 4);
    canvas_saved(c);
    swatch(c, 7, true);
    assert(c->picked == 4 && c->items[0].color == board_colors[1] && c->items[0].filled);
    assert(text_color(c->items) == board_colors[7] && c->items[3].color == board_colors[7]);
    assert(c->items[1].color == board_colors[0] && !c->items[1].label_swatch);
    round_trip(c);
    key(c, "Ctrl+Z");
    assert(!canvas_dirty(c) && !c->items[0].label_swatch && c->items[3].color == board_colors[2]);
    key(c, "Ctrl+Y");
    assert(text_color(c->items) == board_colors[7] && c->items[3].color == board_colors[7]);
    canvas_free(c);
}

static void basics(SDL_Surface *screen, const char *file) {
    Canvas *c = canvas_new();
    round_trip(c);
    input(c, 7, 100, 150, "");
    assert(canvas_inking(c));
    input(c, 8, 140, 180, "");
    assert(c->count == 1 && c->items[0].kind == PEN && c->tool == PEN);
    key(c, "Ctrl+Z");
    assert(c->count == 0 && c->tool == PEN);
    key(c, "Ctrl+Shift+Z");
    assert(c->count == 1 && c->tool == PEN && !c->picked);
    key(c, "Ctrl+Z");
    key(c, "L");
    input(c, 7, 100, 300, "");
    input(c, 8, 800, 300, "");
    zoom(c, 400, 301, 100);
    zoom(c, 400, 301, 100);
    assert(c->zoom == 1e9);
    Uint8 r, g, b, a;
    assert(SDL_ReadSurfacePixel(screen, 400, 301, &r, &g, &b, &a));
    assert(r > 200 && g > 200 && b > 200);
    key(c, "1");
    key(c, "R");
    input(c, 7, 200, 150, "");
    input(c, 8, 350, 250, "");
    key(c, "V");
    input(c, 7, 200, 150, "");
    input(c, 8, 200, 150, "");
    press(c, FILL);
    assert(c->count == 2 && c->items[1].filled);
    input(c, 7, 350, 250, "");
    input(c, 6, 390, 260, "");
    paint(c);
    input(c, 8, 390, 260, "");
    assert(fabs(shape_box(&c->items[1]).w - 190) < .001);
    key(c, "Escape");
    key(c, "T");
    input(c, 7, 230, 190, "");
    input(c, 8, 230, 190, "");
    input(c, 4, 0, 0, "API → Québec");
    key(c, "Enter");
    assert(c->count == 3 && !strcmp(c->items[2].data->text, "API → Québec"));
    key(c, "V");
    input(c, 7, 232, 192, "");
    input(c, 8, 232, 192, "");
    assert(c->picked == 1 && c->picks[0] == 2);
    Canvas *snap = canvas_snapshot(c);
    key(c, "Ctrl+D");
    canvas_saved_snapshot(c, snap);
    assert(canvas_dirty(c) && c->count == 4);
    canvas_free(snap);
    key(c, "Ctrl+Z");
    assert(!canvas_dirty(c));
    key(c, "Ctrl+Shift+Z");
    assert(canvas_dirty(c));
    key(c, "Delete");
    assert(c->count == 3);
    key(c, "P");
    input(c, 7, 230, 320, "");
    input(c, 6, 250, 370, "");
    paint(c);
    input(c, 6, 270, 310, "");
    paint(c);
    input(c, 8, 290, 350, "");
    assert(c->count == 4 && c->items[3].data->count >= 4);
    unsigned samples = c->items[3].data->count;
    round_trip(c);
    SDL_Surface *tile = SDL_CreateSurface(30, 20, SDL_PIXELFORMAT_ARGB8888);
    assert(tile && SDL_FillSurfaceRect(tile, NULL, 0xffff4422));
    assert(SDL_SavePNG(tile, file));
    SDL_DestroySurface(tile);
    input(c, 22, 500, 300, file);
    loaded(c);
    assert(c->count == 5 && c->items[4].kind == PHOTO);
    key(c, "Ctrl+C");
    key(c, "Ctrl+V");
    loaded(c);
    assert(c->count == 6 && c->items[5].kind == PHOTO);
    const char *type = "image/png";
    assert(SDL_SetClipboardData(offer_png, NULL, c->items[5].data, &type, 1));
    key(c, "Ctrl+V");
    loaded(c);
    assert(c->count == 7 && c->items[6].kind == PHOTO);
    assert(SDL_ClearClipboardData());
    key(c, "Ctrl+A");
    key(c, "Ctrl+C");
    key(c, "Ctrl+V");
    loaded(c);
    assert(c->count == 14 && c->picked == 7 && c->items[9].kind == LABEL && c->items[13].kind == PHOTO);
    key(c, "Delete");
    key(c, "Ctrl+Z");
    assert(c->picked == 7 && c->items[10].data->count == samples);
    key(c, "Ctrl+Z");
    assert(c->count == 7);
    assert(SDL_ClearClipboardData());
    assert(SDL_RemovePath(file));
    round_trip(c);
    canvas_free(c);
}
static cairo_status_t read_bytes(void *io, unsigned char *out, unsigned n) {
    return SDL_ReadIO(io, out, n) == n ? CAIRO_STATUS_SUCCESS : CAIRO_STATUS_READ_ERROR;
}
static bool shows(cairo_surface_t *image, Uint32 rgb) {
    int w = cairo_image_surface_get_width(image), h = cairo_image_surface_get_height(image);
    for (int y = 0; y < h; ++y) {
        const Uint32 *row = (const Uint32 *)(cairo_image_surface_get_data(image) +
                                             (size_t)y * cairo_image_surface_get_stride(image));
        for (int x = 0; x < w; ++x)
            if ((row[x] & 0xffffff) == rgb)
                return true;
    }
    return false;
}
// Other apps receive only the selection as a picture. Canvases get objects.
static void copy_as_image(void) {
    Canvas *c = canvas_new();
    Shape shapes[] = {
        {.kind = BOX, .a = {0, 0}, .b = {200, 50}, .color = 0xff0000, .weight = 6},
        {.kind = BOX, .a = {50, 10}, .b = {90, 40}, .color = 0x00ff00, .weight = 6},
        {.kind = BOX, .a = {0, 80}, .b = {200, 100}, .color = 0x0000ff, .weight = 6},
    };
    assert(board_insert(c, shapes, 3));
    key(c, "V");
    board_pick(c, 0);
    c->picks[c->picked++] = 2;
    key(c, "Ctrl+X");
    assert(c->count == 1);
    // The offer outlives its board.
    canvas_free(c);
    size_t size;
    void *png = SDL_GetClipboardData("image/png", &size);
    assert(png);
    SDL_IOStream *io = SDL_IOFromConstMem(png, size);
    cairo_surface_t *image = cairo_image_surface_create_from_png_stream(read_bytes, io);
    assert(!cairo_surface_status(image));
    int w = cairo_image_surface_get_width(image), h = cairo_image_surface_get_height(image);
    assert(w == 1088 && h > 500 && h < 600);
    assert(shows(image, 0xff0000) && shows(image, 0x0000ff) && !shows(image, 0x00ff00));
    cairo_surface_destroy(image);
    SDL_CloseIO(io);
    SDL_free(png);
    c = canvas_new();
    key(c, "Ctrl+V");
    loaded(c);
    assert(c->count == 2 && c->items[0].kind == BOX && c->items[1].color == 0x0000ff);
    assert(SDL_ClearClipboardData());

    // The largest picture must not stall the interface when it is requested.
    key(c, "Ctrl+A");
    key(c, "Delete");
    for (int i = 0; i < 1000; ++i) {
        double x = i % 40 * 100, y = i / 40 * 160;
        assert(board_insert(c,
                            &(Shape){.kind = i % 2 ? BOX : OVAL,
                                     .a = {x, y},
                                     .b = {x + 70, y + 110},
                                     .color = 0x92bbed,
                                     .filled = i % 3 == 0,
                                     .weight = 2},
                            1));
    }
    key(c, "Ctrl+A");
    Uint64 start = SDL_GetTicksNS();
    key(c, "Ctrl+C");
    Uint64 copied = SDL_GetTicksNS();
    png = SDL_GetClipboardData("image/png", &size);
    assert(png);
    printf("Copy 1,000 shapes: %.3f ms, then %.1f ms for a %zu KiB PNG\n", (copied - start) / 1e6,
           (SDL_GetTicksNS() - copied) / 1e6, size / 1024);
    SDL_free(png);
    assert(SDL_ClearClipboardData());
    canvas_free(c);
}
static cairo_surface_t *exported(Canvas *c, bool transparent) {
    size_t size;
    void *png = canvas_png(c, transparent, &size);
    assert(png);
    SDL_IOStream *io = SDL_IOFromConstMem(png, size);
    cairo_surface_t *image = cairo_image_surface_create_from_png_stream(read_bytes, io);
    assert(!cairo_surface_status(image));
    SDL_CloseIO(io);
    SDL_free(png);
    return image;
}
// Read premultiplied ARGB, relative to the center of the picture.
static Uint32 pixel(cairo_surface_t *image, int dx, int dy) {
    int x = cairo_image_surface_get_width(image) / 2 + dx;
    int y = cairo_image_surface_get_height(image) / 2 + dy;
    const Uint8 *row = cairo_image_surface_get_data(image) + y * cairo_image_surface_get_stride(image);
    return ((const Uint32 *)row)[x];
}
static void near(Uint32 actual, Uint32 expected) {
    for (int i = 0; i < 32; i += 8)
        assert(abs((int)(actual >> i & 255) - (int)(expected >> i & 255)) <= 2);
}
static void transparency(SDL_Surface *screen) {
    Canvas *c = canvas_new();
    Shape box = {
        .kind = BOX, .a = {-100, -50}, .b = {100, 50}, .color = 0xff0000, .weight = 20, .filled = true};
    assert(board_insert(c, &box, 1));
    canvas_saved(c);
    choose(c, OPACITY, LEVEL + 1, 0);
    assert(c->items[0].clear == 25 && canvas_dirty(c));
    // A filled shape takes single keys as label text. Use the button there.
    choose(c, OPACITY, LEVEL + 2, 0);
    assert(c->items[0].clear == 50 && c->clear == 50);
    round_trip(c);

    // The canvas and its opaque export blend with the backdrop. The fill
    // and the inner half of the outline fade together rather than twice.
    c->zoom = 1;
    c->redraw = true;
    board_pick(c, -1);
    paint(c);
    Uint8 r, g, b, a;
    assert(SDL_ReadSurfacePixel(screen, 480 - 95, 36 + 282, &r, &g, &b, &a));
    near(r << 16 | g << 8 | b, 0x8c0d14);
    cairo_surface_t *image = exported(c, false);
    near(pixel(image, 0, 0) & 0xffffff, 0x381723);
    cairo_surface_destroy(image);
    image = exported(c, true);
    near(pixel(image, 0, 0), 0x22220000);
    double ratio = (cairo_image_surface_get_width(image) - 64) / 220.;
    near(pixel(image, -95 * ratio, 0), 0x80800000);
    near(pixel(image, -105 * ratio, 0), 0x80800000);
    assert(!pixel(image, -cairo_image_surface_get_width(image) / 2, 0));
    cairo_surface_destroy(image);

    key(c, "Ctrl+Z");
    key(c, "Ctrl+Z");
    assert(!c->items[0].clear && !canvas_dirty(c));
    // New objects take the current opacity, chosen here from the keyboard.
    press(c, PEN);
    key(c, "D");
    input(c, 7, 100, 150, "");
    input(c, 8, 140, 180, "");
    assert(c->items[1].kind == PEN && c->items[1].clear == 25);
    // Damaged transparency is rejected.
    size_t size;
    Uint8 *bytes = canvas_save(c, &size);
    bytes[8 + 1] = 100 << 4 & 255;
    bytes[8 + 2] = 100 >> 4;
    Canvas *other = canvas_new();
    assert(!canvas_load(other, bytes, size));
    canvas_free(other);
    SDL_free(bytes);
    canvas_free(c);
}
static void width_menu(void) {
    Canvas *c = canvas_new();
    Shape box = {.kind = BOX, .a = {-100, -50}, .b = {100, 50}, .color = 0xff0000, .weight = 4};
    assert(board_insert(c, &box, 1) && c->picked == 1);
    choose(c, WEIGHT, WIDTH + 3, 0);
    assert(!c->menu.on && c->weight == 3 && c->picked == 1);
    assert(c->items[0].weight == board_widths[3] / c->zoom);
    key(c, "Ctrl+Z");
    assert(c->items[0].weight == 4);
    key(c, "Escape");
    choose(c, WEIGHT, WIDTH, 0);
    key(c, "L");
    input(c, 7, 100, 400, "");
    input(c, 8, 200, 400, "");
    assert(c->count == 2 && c->items[1].weight == board_widths[0] / c->zoom);
    // Switching menus replaces the open one. Clicking its button closes it.
    press(c, WEIGHT);
    press(c, INK);
    assert(c->menu.on && c->menu_for == INK);
    press(c, WEIGHT);
    press(c, WEIGHT);
    assert(!c->menu.on);
    Rect full = area;
    int sizes[] = {132, 200, 325, 326, 420};
    for (unsigned i = 0; i < SDL_arraysize(sizes); ++i) {
        area = (Rect){30, 20, sizes[i], 420};
        Rect button = board_target(area, WEIGHT);
        assert(board_button(area, button.x + 2, button.y + 2) == WEIGHT);
        board_menu_toggle(c, WEIGHT);
        for (int n = 0; n < N_WIDTHS; ++n)
            menu_at(c, WIDTH + n);
        paint(c);
        board_menu_close(c);
        button = board_target(area, OPACITY);
        assert(board_button(area, button.x + 2, button.y + 2) == OPACITY);
        board_menu_toggle(c, OPACITY);
        for (int n = 0; n < N_LEVELS; ++n)
            menu_at(c, LEVEL + n);
        paint(c);
        board_menu_close(c);
    }
    area = full;
    canvas_free(c);
}
static void remembered_style(void) {
    char text[48];
    assert(canvas_set_style("3 #E9EDF9 transparent"));
    Canvas *c = canvas_new();
    assert(c->weight == 2);
    choose(c, WEIGHT, WIDTH + 3, 0);
    choose(c, INK, SWATCH + 1, 0);
    choose(c, PAPER, SWATCH + 3, 0);
    // Selecting an object shows its color without changing the remembered one.
    Shape box = {.kind = BOX, .a = {-9, -9}, .b = {9, 9}, .color = 0xff0000, .weight = 4};
    assert(board_insert(c, &box, 1) && c->ink == 0xff0000);
    canvas_free(c);
    canvas_style(text, sizeof text);
    assert(!strcmp(text, "4 #8BB4FF #9BDA91"));
    const char *bad[] = {"", "0 #8BB4FF transparent", "5 #8BB4FF transparent", "2 #8BB4F transparent",
                         "2 #8BB4FF clear", "2 #8BB4FF #12345G", "2 #8BB4FF #123456 1"};
    for (unsigned i = 0; i < SDL_arraysize(bad); ++i)
        assert(!canvas_set_style(bad[i]));
    c = canvas_new();
    canvas_use_pen(c);
    canvas_use_paper(c);
    assert(c->weight == 3 && c->ink == board_colors[1] && c->paper == (OPAQUE | board_colors[3]));
    assert(!canvas_dirty(c));
    round_trip(c);
    canvas_free(c);
}
static void color_menus(SDL_Surface *screen) {
    Canvas *c = canvas_new();
    assert(board_ink(c) == board_colors[0] && !c->paper);
    Shape box = {.kind = BOX, .a = {-100, -50}, .b = {100, 50}, .color = 0xff0000, .weight = 4};
    assert(board_insert(c, &box, 1));
    canvas_saved(c);

    // A held mixer previews without editing. Its release is one change.
    choose(c, INK, CUSTOM, 0);
    assert(c->menu.on && c->mixer.on && c->hue == 0);
    Point p = menu_at(c, SHADE), hue = menu_at(c, HUE);
    input(c, 7, hue.x + 110, hue.y + 4, "");
    input(c, 6, hue.x + 120, hue.y + 60, "");
    assert(c->grab == HUE && c->items[0].color == 0xff0000 && !canvas_dirty(c));
    input(c, 8, hue.x + 120, hue.y + 60, "");
    Uint32 custom = c->items[0].color;
    assert(custom != 0xff0000 && palette_index(custom) < 0 && c->ink == custom && c->edits == 2);
    paint(c);
    input(c, 7, p.x, p.y, "");
    key(c, "Escape");
    assert(!c->grab && !c->menu.on && c->picked == 1 && c->items[0].color == custom);

    // Label colors outside the palette survive saving.
    input(c, 4, 0, 0, "Hi");
    choose(c, INK, CUSTOM, 0);
    input(c, 7, p.x + 60, p.y + 40, "");
    input(c, 8, p.x + 60, p.y + 40, "");
    assert(canvas_writing(c) && c->draft.label_ink);
    Uint32 ink = text_color(&c->draft);
    key(c, "Escape");
    key(c, "Enter");
    assert(c->count == 1 && text_color(c->items) == ink && c->items[0].color == custom);
    round_trip(c);

    // The background is an undoable part of the document.
    canvas_saved(c);
    key(c, "Escape");
    choose(c, PAPER, SWATCH + 3, 0);
    assert(c->paper == (OPAQUE | board_colors[3]) && canvas_dirty(c) && c->count == 1);
    round_trip(c);
    paint(c);
    Uint8 r, g, b, a;
    assert(SDL_ReadSurfacePixel(screen, 20, 590, &r, &g, &b, &a));
    near(r << 16 | g << 8 | b, board_colors[3]);
    cairo_surface_t *image = exported(c, false);
    near(pixel(image, 0, -cairo_image_surface_get_height(image) / 2) & 0xffffff, board_colors[3]);
    cairo_surface_destroy(image);
    image = exported(c, true);
    assert(!pixel(image, 0, -cairo_image_surface_get_height(image) / 2));
    cairo_surface_destroy(image);
    size_t size;
    void *bytes = canvas_save(c, &size);
    Canvas *other = canvas_new();
    assert(canvas_load(other, bytes, size) && other->paper == c->paper && text_color(other->items) == ink);
    canvas_free(other);
    SDL_free(bytes);
    key(c, "Ctrl+Z");
    assert(!c->paper && !canvas_dirty(c));
    key(c, "Ctrl+Y");
    choose(c, PAPER, CUSTOM, 0);
    int edits = c->edits;
    p = menu_at(c, SHADE);
    for (int i = 0; i < 5; ++i)
        input(c, i ? 6 : 7, p.x + 20 * i, p.y + 10 * i, "");
    assert(c->edits == edits && c->paper != (OPAQUE | board_colors[3]));
    key(c, "Escape");
    assert(c->paper == (OPAQUE | board_colors[3]) && c->edits == edits);
    input(c, 8, p.x, p.y, "");
    choose(c, PAPER, NO_PAPER, 0);
    assert(!c->paper);
    round_trip(c);

    // Clicking the board closes the menu and draws as usual.
    key(c, "L");
    press(c, INK);
    input(c, 7, 100, 400, "");
    input(c, 8, 200, 400, "");
    assert(!c->menu.on && c->count == 2);

    // The menu animates, then stops asking for frames.
    press(c, INK);
    int frames = 0;
    while (canvas_tick(c)) {
        paint(c);
        ++frames;
        SDL_Delay(5);
    }
    assert(frames > 5 && !c->menu.moving && c->menu.on);

    // Every target stays reachable and inside narrow tiles.
    Rect full = area;
    int widths[] = {132, 200, 325, 326, 420};
    for (unsigned i = 0; i < SDL_arraysize(widths); ++i) {
        area = (Rect){30, 20, widths[i], 420};
        for (int id = INK; id <= PAPER; ++id) {
            Rect button = board_target(area, id);
            assert(button.x >= area.x && button.x + button.w <= area.x + area.w);
            assert(board_button(area, button.x + 2, button.y + 2) == id);
            board_menu_close(c);
            board_menu_toggle(c, id);
            for (int n = 0; n < N_COLORS; ++n)
                assert(menu_at(c, SWATCH + n).x >= area.x);
            Point at = menu_at(c, CUSTOM);
            input(c, 7, at.x, at.y, "");
            input(c, 8, at.x, at.y, "");
            menu_at(c, SHADE);
            menu_at(c, HUE);
            paint(c);
        }
    }
    area = full;
    canvas_free(c);
}
static Payload *solid_photo(int w, int h, Uint32 argb) {
    Payload *d = SDL_calloc(1, sizeof *d);
    d->refs = 1;
    d->image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    Uint32 *pixels = (Uint32 *)cairo_image_surface_get_data(d->image);
    for (int i = 0; i < w * h; ++i)
        pixels[i] = argb;
    cairo_surface_mark_dirty(d->image);
    d->png = board_encode(d->image, &d->bytes);
    assert(d->png);
    return d;
}
static void click(Canvas *c, int x, int y) {
    input(c, 7, x, y, "");
    input(c, 8, x, y, "");
}
static Uint32 photo_pixel(const Shape *s, double x, double y) {
    int w = cairo_image_surface_get_width(s->data->image), h = cairo_image_surface_get_height(s->data->image);
    int i = floor((x - s->a.x) * w / (s->b.x - s->a.x)), j = floor((y - s->a.y) * h / (s->b.y - s->a.y));
    if (i < 0 || j < 0 || i >= w || j >= h)
        return 0;
    Uint8 *row =
        cairo_image_surface_get_data(s->data->image) + j * cairo_image_surface_get_stride(s->data->image);
    return ((Uint32 *)row)[i];
}
// World coordinates start at the center of the paper below the toolbar.
static Point on_screen(double x, double y) {
    Rect paper = board_area(area);
    return (Point){paper.x + paper.w / 2 + x, paper.y + paper.h / 2 + y};
}
static void dot(Canvas *c, double x, double y) {
    Point p = on_screen(x, y);
    click(c, p.x, p.y);
}
static void cut_out(SDL_Surface *screen) {
    Canvas *c = canvas_new();
    Shape s = {.kind = PHOTO, .a = {-100, -100}, .b = {100, 100}, .weight = 1};
    s.data = solid_photo(200, 200, 0xffcc3366);
    assert(board_insert(c, &s, 1));
    board_release(&s);
    Shape box = {.kind = BOX, .a = {-10, -10}, .b = {10, 10}, .color = 0xffffff, .weight = 1};
    assert(board_insert(c, &box, 1));
    key(c, "Escape");
    paint(c);
    SDL_Surface *before = SDL_DuplicateSurface(screen);

    // Three dots make a triangle. Dots beyond its sides stretch it into a
    // square, whichever order they come in.
    key(c, "S");
    assert(c->tool == CUT);
    dot(c, -50, -50);
    dot(c, 50, -50);
    dot(c, 50, 50);
    assert(c->dot_count == 3);
    dot(c, 80, 0);
    assert(c->dot_count == 4 && c->dots[2].at.x == 80);
    dot(c, 0, -80);
    assert(c->dot_count == 5 && c->dots[1].at.y == -80);
    dot(c, -50, 50);
    assert(c->dots[5].at.x == -50);
    key(c, "Ctrl+Z");
    assert(c->dot_count == 5 && c->count == 2);
    key(c, "Backspace");
    key(c, "Backspace");
    assert(c->dot_count == 3 && c->dots[2].at.x == 50 && c->dots[1].at.x == 50);
    dot(c, -50, 50);
    // Pull a dot off a side, then put it back in line.
    Point p = on_screen(0, 50), q = on_screen(0, 20);
    input(c, 7, p.x, p.y, "");
    input(c, 6, q.x, q.y, "");
    input(c, 8, q.x, q.y, "");
    assert(c->dot_count == 5 && c->dots[3].at.y == 20 && c->count == 2);
    input(c, 6, q.x + 60, q.y + 60, "");
    paint(c);
    key(c, "Ctrl+Z");
    assert(c->dot_count == 4);

    // Copying takes the inside without touching the board.
    Uint64 revision = c->revision;
    key(c, "Ctrl+C");
    assert(c->count == 2 && c->revision == revision && c->dot_count == 4);
    Canvas *other = canvas_new();
    key(other, "Ctrl+V");
    loaded(other);
    assert(other->count == 2 && other->items[0].kind == PHOTO && other->items[1].kind == BOX);
    assert(fabs(other->items[0].b.x - other->items[0].a.x - 100) < 1e-9);
    canvas_free(other);

    // Splitting alone does not change how the board looks.
    key(c, "Enter");
    assert(c->count == 3 && c->tool == SELECT && c->picked == 2 && c->picks[0] == 1 && c->picks[1] == 2);
    assert(c->items[1].a.x == -50 && c->items[1].b.y == 50 && c->items[2].kind == BOX);
    assert(photo_pixel(c->items, 0, 0) == 0 && photo_pixel(c->items, 70, 0) == 0xffcc3366);
    assert(photo_pixel(c->items + 1, 0, 0) == 0xffcc3366);
    round_trip(c);
    board_pick(c, -1);
    paint(c);
    Rect paper = board_area(area);
    for (int y = paper.y; y < paper.y + paper.h - 50; ++y)
        assert(!memcmp((Uint8 *)before->pixels + y * before->pitch,
                       (Uint8 *)screen->pixels + y * screen->pitch, area.w * 4));
    SDL_DestroySurface(before);
    key(c, "Ctrl+Z");
    assert(c->count == 2 && c->revision == revision && photo_pixel(c->items, 0, 0) == 0xffcc3366);
    key(c, "Ctrl+Y");
    assert(c->count == 3);
    key(c, "Ctrl+Z");

    // Dragging the inside cuts and moves in one step. Escape brings it back.
    for (int pass = 0; pass < 2; ++pass) {
        key(c, "S");
        assert(!c->dot_count);
        dot(c, -50, -50);
        dot(c, 50, -50);
        dot(c, 0, 50);
        p = on_screen(0, 0);
        input(c, 7, p.x, p.y, "");
        input(c, 6, p.x + 100, p.y, "");
        assert(c->action == MOVE && c->count == 3 && c->picked == 2);
        paint(c);
        input(c, 6, p.x + 200, p.y + 10, "");
        if (!pass) {
            key(c, "Escape");
            assert(c->count == 2 && c->revision == revision && c->tool == CUT && c->dot_count == 3);
            input(c, 8, p.x + 200, p.y + 10, "");
            key(c, "Escape");
            assert(!c->dot_count && c->tool == CUT);
        } else
            input(c, 8, p.x + 200, p.y + 10, "");
    }
    // The corners of the triangle's own box stay clear and its edge is smooth.
    assert(c->count == 3 && c->items[1].a.x == 150 && c->items[2].a.x == 190);
    assert(photo_pixel(c->items + 1, 152, 50) == 0 && photo_pixel(c->items + 1, 200, 20) == 0xffcc3366);
    key(c, "Ctrl+Z");
    assert(c->count == 2 && c->revision == revision);
    key(c, "Ctrl+Shift+Z");
    assert(c->count == 3 && c->items[1].a.x == 150);
    key(c, "Ctrl+Z");

    // Deleting leaves a hole and undoes in one step. The first dot also closes.
    key(c, "S");
    dot(c, -50, -50);
    dot(c, 50, -50);
    dot(c, 0, 50);
    key(c, "Delete");
    assert(c->count == 1 && photo_pixel(c->items, 0, 0) == 0);
    key(c, "Ctrl+Z");
    assert(c->count == 2 && c->revision == revision);
    key(c, "S");
    dot(c, -120, -120);
    dot(c, 120, -120);
    dot(c, 120, 120);
    dot(c, -120, 120);
    dot(c, -120, -120);
    // An image wholly inside is picked without being split.
    assert(c->count == 2 && c->picked == 2 && c->revision == revision);
    key(c, "S");
    dot(c, -220, -120);
    dot(c, -200, -120);
    dot(c, -200, 0);
    key(c, "Enter");
    assert(c->count == 2 && c->tool == CUT && c->dot_count == 3);

    // Tracing a C keeps the dots in order even while its ends face each other.
    key(c, "S");
    Point trace[] = {{80, -40},  {40, -80},  {-40, -80}, {-80, -40}, {-80, 40}, {-40, 80},
                     {40, 80},   {80, 40},   {60, 25},   {30, 50},   {-30, 50}, {-50, 25},
                     {-50, -25}, {-30, -50}, {30, -50},  {60, -25}};
    for (int i = 0; i < (int)SDL_arraysize(trace); ++i) {
        dot(c, trace[i].x, trace[i].y);
        assert(c->dot_count == i + 1 && c->dots[i].at.x == trace[i].x && c->dots[i].at.y == trace[i].y);
    }
    canvas_free(c);

    // History trimming never leaves half of a cut behind.
    c = canvas_new();
    s.data = solid_photo(200, 200, 0xff336699);
    s.kind = PHOTO;
    s.a = (Point){-100, -100};
    s.b = (Point){100, 100};
    s.weight = 1;
    assert(board_insert(c, &s, 1));
    board_release(&s);
    for (int i = 0; i < 60; ++i) {
        key(c, "S");
        dot(c, -50, -50);
        dot(c, 50, -50);
        dot(c, 0, 50);
        key(c, "Delete");
        key(c, "Ctrl+Z");
        key(c, "Ctrl+Y");
        key(c, "Ctrl+A");
        key(c, "Ctrl+D");
        key(c, "Delete");
        for (int j = 0; j < 3; ++j)
            key(c, "Ctrl+Z");
        assert(c->count == 1 && photo_pixel(c->items, 0, 0) == 0xff336699);
        for (int j = 0; j < 5; ++j) {
            key(c, "Ctrl+A");
            key(c, "Ctrl+D");
            key(c, "Delete");
        }
        assert(!c->history[0].joined);
    }
    canvas_free(c);

    // A large noisy photo is the slowest to encode.
    c = canvas_new();
    int w = 3840, h = 2160;
    cairo_surface_t *image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    Uint32 *pixels = (Uint32 *)cairo_image_surface_get_data(image), noise = 1;
    for (int i = 0; i < w * h; ++i) {
        noise = noise * 1664525 + 1013904223;
        pixels[i] = OPAQUE | ((i % w / 16 + (noise >> 29)) & 255) << 16 |
                    ((i / w / 9 + (noise >> 26 & 7)) & 255) << 8 | (noise >> 23 & 7);
    }
    cairo_surface_mark_dirty(image);
    Uint32 sample = pixels[1000 * w + 1900];
    s.data = SDL_calloc(1, sizeof(Payload));
    *s.data = (Payload){.refs = 1, .image = image, .png = SDL_calloc(1, 8), .bytes = 8};
    s.kind = PHOTO;
    s.weight = 1;
    s.a = (Point){-384, -216};
    s.b = (Point){384, 216};
    assert(board_insert(c, &s, 1));
    board_release(&s);
    key(c, "S");
    dot(c, -200, -150);
    dot(c, 200, -150);
    dot(c, 200, 150);
    dot(c, -200, 150);
    Uint64 start = SDL_GetTicksNS();
    key(c, "Enter");
    printf("Cut a 4K photo: %.0f ms\n", (SDL_GetTicksNS() - start) / 1e6);
    assert(c->count == 2 && photo_pixel(c->items + 1, -384 + 380.1, -216 + 200.1) == sample);
    size_t n;
    void *bytes = canvas_save(c, &n);
    other = canvas_new();
    assert(canvas_load(other, bytes, n));
    assert(photo_pixel(other->items + 1, -384 + 380.1, -216 + 200.1) == sample);
    SDL_free(bytes);
    canvas_free(other);
    canvas_free(c);
}
// Whole-pixel pointer samples of an arc and a sharp corner.
static void smooth_ink(void) {
    Canvas *c = canvas_new();
    paint(c);
    double cx = 480, cy = 700, r = 400;
    for (int i = 0; i <= 300; ++i) {
        double t = -2.2 + i / 300. * 1.2;
        input(c, i ? 6 : 7, (int)(cx + r * cos(t)), (int)(cy + r * sin(t)), "");
    }
    input(c, 8, (int)(cx + r * cos(-1.)), (int)(cy + r * sin(-1.)), "");
    assert(c->count == 1);
    Payload *d = c->items[0].data;
    Rect b = board_area(area);
    double sharpest = 0;
    for (unsigned i = 0; i < d->count; ++i) {
        Point p = project(viewport(c), d->points[i]);
        // Truncation moves samples up to a pixel up and left.
        assert(fabs(hypot(p.x + b.x + .5 - cx, p.y + b.y + .5 - cy) - r) < 1.2);
        if (i > 1) {
            Point u = d->points[i - 2], v = d->points[i - 1], w = d->points[i];
            double turn = atan2((v.x - u.x) * (w.y - v.y) - (v.y - u.y) * (w.x - v.x),
                                (v.x - u.x) * (w.x - v.x) + (v.y - u.y) * (w.y - v.y));
            sharpest = fmax(sharpest, fabs(turn) / hypot(w.x - v.x, w.y - v.y));
        }
    }
    // The raw staircase turns by up to 45 degrees within a pixel or two.
    printf("Smoothed arc: tightest radius %.0f of 400 px\n", 1 / sharpest);
    assert(1 / sharpest > 60);
    round_trip(c);
    key(c, "Ctrl+Z");
    assert(!c->count);
    // Corners stay crisp at any zoom. The live curve passes within a pixel of
    // this one and smoothing may add its tolerance.
    c->zoom = 1e6;
    input(c, 7, 100, 200, "");
    for (int i = 1; i <= 100; ++i)
        input(c, 6, 100 + SDL_min(i, 50) * 2, 200 + SDL_max(i - 50, 0) * 2, "");
    input(c, 8, 200, 300, "");
    d = c->items[0].data;
    double nearest = INFINITY;
    for (unsigned i = 0; i < d->count; ++i) {
        Point p = project(viewport(c), d->points[i]);
        nearest = fmin(nearest, hypot(p.x + b.x - 200, p.y + b.y - 200));
    }
    assert(nearest < 1.8);
    // Positions between pixels are kept.
    Input e = {.x = 300, .y = 200, .fx = .25, .fy = .5, .clicks = 1};
    assert(canvas_event(c, area, 7, &e, ""));
    Point p = project(viewport(c), c->draft.a);
    assert(fabs(p.x + b.x - 300.25) < .01 && fabs(p.y + b.y - 200.5) < .01);
    canvas_free(c);
    // A long scribble must still finish instantly.
    c = canvas_new();
    paint(c);
    input(c, 7, 100, 100, "");
    for (int i = 1; i < 100000; ++i)
        input(c, 6, 480 + (int)(300 * sin(i * .013)), 300 + (int)(200 * sin(i * .031)), "");
    Uint64 start = SDL_GetTicksNS();
    board_finish(c);
    printf("%.1f ms to smooth 100,000 samples\n", (SDL_GetTicksNS() - start) / 1e6);
    canvas_free(c);
}
static void drawing_cost(void) {
    Canvas *c = canvas_new();
    for (int i = 0; i < 1000; ++i) {
        int x = i % 40 * 23, y = i / 40 * 20;
        assert(board_insert(c,
                            &(Shape){.kind = BOX,
                                     .a = {x - 460, y - 250},
                                     .b = {x - 445, y - 238},
                                     .color = 0x92bbed,
                                     .weight = 2},
                            1));
    }
    key(c, "Escape");
    key(c, "P");
    paint(c);
    input(c, 7, 30, 120, "");
    paint(c);
    Uint64 start = SDL_GetTicksNS();
    for (int i = 0; i < 240; ++i) {
        input(c, 6, 30 + i * 3, 130 + ((i / 10) % 2 ? i % 10 : 10 - i % 10) * 10, "");
        paint(c);
    }
    printf("Software renderer, 960x600, 1,000 rectangles: %.3f ms per ink sample + frame\n",
           (SDL_GetTicksNS() - start) / 240e6);
    input(c, 8, 780, 155, "");
    start = SDL_GetTicksNS();
    for (int i = 0; i < 60; ++i)
        zoom(c, 480, 300, i % 2 ? -.5 : .5);
    printf("%.3f ms per wheel event + frame\n", (SDL_GetTicksNS() - start) / 60e6);
    canvas_free(c);
}
int main(void) {
    assert(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
    assert(SDL_Init(SDL_INIT_VIDEO));
    SDL_Surface *screen = SDL_CreateSurface(area.w, area.h, SDL_PIXELFORMAT_ARGB8888);
    renderer = SDL_CreateSoftwareRenderer(screen);
    assert(renderer);
    g_autofree char *dir = g_dir_make_tmp("workbench-canvas-XXXXXX", NULL);
    assert(dir);
    g_autofree char *file = g_build_filename(dir, "photo.png", NULL);
    repeat_tools();
    multi_select(screen);
    corner_resize();
    connections(screen);
    shape_text(screen);
    double_click_text();
    selection_text_color();
    basics(screen, file);
    copy_as_image();
    transparency(screen);
    width_menu();
    remembered_style();
    color_menus(screen);
    cut_out(screen);
    smooth_ink();
    drawing_cost();
    assert(SDL_RemovePath(dir));
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(screen);
    SDL_Quit();
}
