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
        void *png = canvas_png(other, &m);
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

static void swatch(Canvas *c, int index, bool shift) {
    int x = 0;
    while (x < area.w && board_button(area, x, 18) != SWATCH + index)
        ++x;
    assert(x < area.w);
    modified_down(c, x, 18, shift);
    input(c, 8, x, 18, "");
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
    assert(c->items[4].a.x == origin.x + 480 && c->items[0].weight == 5);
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
        assert(canvas_writing(c) && c->draft.color == original.color && c->swatch == 0);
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
    assert(board_button(area, 548, 18) == FILL);
    input(c, 7, 548, 18, "");
    input(c, 8, 548, 18, "");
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
    assert(c->count == 4 && c->items[3].data->count == 4);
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
    assert(c->picked == 7 && c->items[10].data->count == 4);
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
    connections(screen);
    shape_text(screen);
    double_click_text();
    selection_text_color();
    basics(screen, file);
    copy_as_image();
    drawing_cost();
    assert(SDL_RemovePath(dir));
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(screen);
    SDL_Quit();
}
