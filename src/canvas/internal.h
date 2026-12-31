#pragma once
#include "canvas.h"
#include <cairo.h>
#include <math.h>
#include <string.h>

enum {
    MAX_OBJECTS = 100000,
    MAX_LABEL = 4096,
    MAX_POINTS = 1000000,
    MAX_DOTS = 512,
    MAX_BYTES = 256 << 20,
    MAX_PIXELS = 64000000,
    N_COLORS = 8,
    N_WIDTHS = 4,
    DEFAULT_WIDTH = 2,
    N_LEVELS = 4
};

enum { INDIVIDUAL_OUTLINES = 2048 };

// Marks an optional color as set. Zero means none.
#define OPAQUE 0xff000000u

// Resize corners combine these bits. Zero is the bottom-right corner, or the
// head of a line. Both bits are the top-left corner, or the tail of a line.
enum { LEFT = 1, TOP = 2 };

// These tool numbers also identify records on disk.
enum {
    SELECT,
    PEN,
    BOX,
    OVAL,
    SEGMENT,
    ARROW,
    LABEL,
    HAND,
    PHOTO,
    FILL,
    WEIGHT,
    OPACITY,
    UNDO,
    REDO,
    CUT,
    INK,
    PAPER,
    SWATCH,
    MINUS = SWATCH + N_COLORS,
    FIT,
    PLUS
};

typedef struct {
    double x, y;
} Point;
typedef struct {
    double x, y, w, h;
} Box;

// Payload is immutable once an edit has been committed. Transforming or
// styling a large image or pen stroke only copies the small Shape record.
typedef struct {
    int refs;
    Point *points;
    unsigned count, capacity;
    Box bounds;
    Box caret;
    char *text;
    cairo_path_t *path;
    cairo_surface_t *image;
    void *png;
    size_t bytes;
} Payload;

typedef struct {
    int kind;
    Uint32 color;
    bool filled;
    Uint8 label_swatch;
    // A label color outside the palette, or zero to use the swatch.
    Uint32 label_ink;
    // Percentage of the whole object that shows through. Zero is opaque.
    Uint8 clear;
    double weight, label_scale;
    Point a, b;
    Payload *data;
    // Zero means unbound. Each endpoint stores a target ID and a side.
    Uint64 id, from, to;
} Shape;

typedef struct {
    int at;
    Shape alternate;
} EditEntry;

typedef struct {
    enum { INSERT_ITEMS, REMOVE_ITEMS, REPLACE_ITEMS, SET_PAPER } kind;
    Uint32 paper;
    EditEntry *entries;
    int count;
    size_t cost;
    Uint64 revision;
    // Undone and redone together with the change before it.
    bool joined;
} Change;

// A corner of the cut shape. The order tells which one was placed last.
typedef struct {
    Point at;
    Uint32 order;
} Dot;

typedef struct Import Import;
typedef struct {
    char *text;
    Uint32 color;
    Uint8 swatch;
    Uint32 ink;
    bool selected;
} LabelEdit;
// Eases between hidden and shown. Reversing midway continues from there.
typedef struct {
    bool on, moving;
    float from;
    Uint64 at;
} Motion;
typedef struct {
    int width, height;
    double zoom;
    Point center;
} View;

struct Canvas {
    Shape *items;
    int count, capacity;
    // The second half stores the prior marquee selection or the moving layer.
    int *picks, picked, prior;
    int moving, bound;
    Uint64 next_id;
    bool flexible;
    int corner;
    int candidate;
    Uint64 snap;
    bool extend;
    Box frame;
    Point end;
    double ratio;
    bool free_resize;
    size_t bytes, pixels, paths;
    Change history[128];
    int edits, applied;
    Uint64 revision, saved, serial;

    int tool, weight, clear;
    // The backdrop is transparent when paper is zero.
    Uint32 ink, paper;
    bool filled, space;
    Point center, start, origin;
    double zoom;
    enum { IDLE, PAN, DRAW, MOVE, RESIZE, WRITE, MARQUEE, PLOT } action;
    Shape draft;
    int replacing;
    bool changed, text_selected;
    LabelEdit labels[64];
    int label_count, label_applied;
    Uint64 typing_until;
    char composition[256];

    // The cut shape stays in place while the CUT tool is active. A press holds
    // one dot, or none when it began inside. Until the edit that follows a
    // split completes, cut is set so both undo as one.
    Dot dots[MAX_DOTS];
    int dot_count, dot;
    Uint32 dot_order;
    Point aim;
    bool aiming, pulled, cut;

    Import *imports;
    const char *status;
    Uint64 until;
    int hover;
    // One menu opens at a time, below the WEIGHT, OPACITY, INK or PAPER button. While
    // the mixer is held, the document changes only once, on release.
    Motion menu, mixer;
    int menu_for, grab;
    double hue, saturation, value;
    Uint32 mix, paper_before;
    SDL_Texture *scene, *tools, *overlay, *palette;
    SDL_Rect move_region;
    Point move_anchor;
    bool redraw, restyle, fit_on_open;
    float density;
    int width, height;
    bool draft_dirty;
    unsigned ink_end;
};

static inline Box between(Point a, Point b) {
    return (Box){fmin(a.x, b.x), fmin(a.y, b.y), fabs(b.x - a.x), fabs(b.y - a.y)};
}
static inline Box shape_box(const Shape *s) {
    return between(s->a, s->b);
}
static inline bool transforming(const Canvas *c) {
    return c->action == MOVE || c->action == RESIZE;
}
static inline int *moving_items(const Canvas *c) {
    return c->picks + c->capacity;
}
static inline bool connected(const Shape *s) {
    return s->from || s->to;
}
static inline bool label_container(const Shape *s) {
    return s->kind == BOX || s->kind == OVAL;
}
static inline bool selected_container(const Canvas *c) {
    return c->action == IDLE && c->picked == 1 && label_container(c->items + c->picks[0]);
}
static inline void translate_shape(Shape *s, double dx, double dy) {
    s->a.x += dx;
    s->a.y += dy;
    s->b.x += dx;
    s->b.y += dy;
}
static inline Point project(View v, Point p) {
    return (Point){(p.x - v.center.x) * v.zoom + v.width * .5, (p.y - v.center.y) * v.zoom + v.height * .5};
}
static inline Point ink_point(const Shape *s, unsigned i) {
    Point p = s->data->points[i];
    Box base = s->data->bounds;
    double x = base.w ? (p.x - base.x) / base.w : 0;
    double y = base.h ? (p.y - base.y) / base.h : 0;
    return (Point){s->a.x + (s->b.x - s->a.x) * x, s->a.y + (s->b.y - s->a.y) * y};
}
static inline View viewport(const Canvas *c) {
    return (View){c->width, c->height, c->zoom, c->center};
}
static inline size_t image_pixels(const Shape *s) {
    if (s->kind != PHOTO)
        return 0;
    return (size_t)cairo_image_surface_get_width(s->data->image) *
           cairo_image_surface_get_height(s->data->image);
}
static inline size_t path_bytes(const Shape *s) {
    if (!s->data || !s->data->path)
        return 0;
    return (size_t)s->data->path->num_data * sizeof(cairo_path_data_t);
}
static inline size_t record_bytes(const Shape *s) {
    size_t bytes = s->data ? s->data->bytes : 0;
    if (connected(s) || (label_container(s) && s->data))
        bytes += 8;
    if (s->label_ink)
        bytes += 4;
    return 52 + bytes;
}

extern const Uint32 board_colors[N_COLORS];
extern const double board_widths[N_WIDTHS];
typedef struct {
    int weight;
    Uint32 ink, paper;
} Style;
extern Style board_style;
static inline Uint32 text_color(const Shape *s) {
    if (s->kind == LABEL)
        return s->color;
    return s->label_ink ? s->label_ink & 0xffffff : board_colors[s->label_swatch];
}
// The palette index of a color, or -1 for a custom one.
static inline int palette_index(Uint32 rgb) {
    for (int i = 0; i < N_COLORS; ++i)
        if (board_colors[i] == rgb)
            return i;
    return -1;
}
static inline void set_text_color(Shape *s, Uint32 rgb) {
    if (s->kind == LABEL)
        s->color = rgb;
    else if (label_container(s) && s->data) {
        int swatch = palette_index(rgb);
        s->label_swatch = SDL_max(swatch, 0);
        s->label_ink = swatch < 0 ? OPAQUE | rgb : 0;
    }
}
void board_release(Shape *s);
void board_finish(Canvas *c);
void board_message(Canvas *c, const char *message);
bool board_reserve(Canvas *c, int count);
void board_clear_history(Canvas *c);
void board_history(Canvas *c, bool undo);
void board_edit(Canvas *c, int at, Shape s);
bool board_insert(Canvas *c, const Shape *items, int count);
enum {
    REMOVE_PICKED = PLUS + 1,
    DUPLICATE_PICKED,
    TRANSFORM_PICKED,
    TEXT_INK,
    // Menu targets.
    CUSTOM,
    NO_PAPER,
    SHADE,
    HUE,
    WIDTH,
    // Opacity from 100% down in steps of 25.
    LEVEL = WIDTH + N_WIDTHS,
    PANEL = LEVEL + N_LEVELS
};
void board_edit_picked(Canvas *c, int op);
bool board_split(Canvas *c, EditEntry *rest, EditEntry *pieces, int count);
void board_revert_cut(Canvas *c);
void board_plot_down(Canvas *c, Point w);
void board_plot_drag(Canvas *c, Point w);
void board_plot_up(Canvas *c);
bool board_plot_key(Canvas *c, const char *k);
bool board_plot_over(const Canvas *c, Point w);
void board_plot_draw(const Canvas *c, Rect b);
void board_set_paper(Canvas *c, Uint32 paper);
void board_set_ink(Canvas *c, Uint32 rgb, bool text);
Uint32 board_ink(const Canvas *c);
void board_refresh_selection(Canvas *c);
void board_pick(Canvas *c, int at);
void board_select_all(Canvas *c);
void board_select_down(Canvas *c, Point w, int at, bool extend);
void board_select_drag(Canvas *c, Point w, bool shift);
void board_end_marquee(Canvas *c, bool restore);
int board_handle(const Canvas *c, Point w);
int board_handle_cursor(const Canvas *c, int corner);
bool board_has_corner(const Canvas *c, int corner);
Point board_corner(const Canvas *c, int corner);
Box board_frame(const Canvas *c);
Point board_port(const Shape *s, int side);
void board_find_port(Canvas *c, Point w);
Uint64 board_snap_point(const Canvas *c, Point *p);
Uint64 board_local_link(const Shape *items, const int *indices, int count, Uint64 link, Uint64 base);
bool board_resolve_links(Canvas *c, bool loading);
void board_prepare_transform(Canvas *c);
Shape board_geometry(const Canvas *c, int index);
Shape board_transformed(const Canvas *c, int index);
Canvas *board_selection(const Canvas *c);
bool board_copy(const Canvas *c);
bool board_paste(Canvas *c, const char *file, Point at);
bool board_import_tick(Canvas *c);
void board_cancel_imports(Canvas *c);
void *board_png(Canvas *c, int limit, bool transparent, size_t *size);
void *board_encode(cairo_surface_t *surface, size_t *size);
Box board_bounds(const Canvas *c);
void board_fit(Canvas *c);
void board_label(Payload *data, bool center);
void board_smooth(Shape *s, double zoom);
Rect board_area(Rect area);
Rect board_target(Rect area, int id);
int board_button(Rect area, int x, int y);
void board_paint_width(cairo_t *cr, int weight);
void board_paint_drop(cairo_t *cr, int clear);
void board_paint_paper(cairo_t *cr, Uint32 paper, double half);
void board_title(const char *s, Rect r, Uint32 color);
int board_menu_button(const Canvas *c, Rect area, int x, int y);
void board_menu_toggle(Canvas *c, int id);
void board_menu_close(Canvas *c);
void board_menu_press(Canvas *c, Rect area, int id, const Input *e);
void board_menu_drag(Canvas *c, Rect area, const Input *e);
void board_menu_release(Canvas *c, bool text);
bool board_menu_tick(Canvas *c);
void board_menu_draw(Canvas *c, Rect area);
void board_controls(Canvas *c, Rect area);
