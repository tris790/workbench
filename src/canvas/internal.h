#pragma once
#include "canvas.h"
#include <cairo.h>
#include <math.h>
#include <string.h>

enum {
    MAX_OBJECTS = 100000,
    MAX_LABEL = 4096,
    MAX_POINTS = 1000000,
    MAX_BYTES = 256 << 20,
    MAX_PIXELS = 64000000,
    N_COLORS = 8
};

enum { INDIVIDUAL_OUTLINES = 2048 };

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
    PASTE,
    UNDO,
    REDO,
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
    enum { INSERT_ITEMS, REMOVE_ITEMS, REPLACE_ITEMS } kind;
    EditEntry *entries;
    int count;
    size_t cost;
    Uint64 revision;
} Change;

typedef struct Import Import;
typedef struct {
    char *text;
    Uint32 color;
    Uint8 swatch;
    bool selected;
} LabelEdit;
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
    bool flexible, drag_tail;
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

    int tool, weight, swatch;
    bool filled, space;
    Point center, start, origin;
    double zoom;
    enum { IDLE, PAN, DRAW, MOVE, RESIZE, WRITE, MARQUEE } action;
    Shape draft;
    int replacing;
    bool changed, text_selected;
    LabelEdit labels[64];
    int label_count, label_applied;
    Uint64 typing_until;
    char composition[256];

    Import *imports;
    const char *status;
    Uint64 until;
    int hover;
    SDL_Texture *scene, *tools, *overlay;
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
    return 52 + bytes;
}

extern const double board_widths[4];
extern const Uint32 board_colors[N_COLORS];
static inline Uint32 text_color(const Shape *s) {
    return s->kind == LABEL ? s->color : board_colors[s->label_swatch];
}
static inline void set_text_color(Shape *s, int swatch) {
    if (s->kind == LABEL)
        s->color = board_colors[swatch];
    else if (label_container(s) && s->data)
        s->label_swatch = swatch;
}
void board_release(Shape *s);
void board_finish(Canvas *c);
void board_message(Canvas *c, const char *message);
bool board_reserve(Canvas *c, int count);
void board_clear_history(Canvas *c);
void board_history(Canvas *c, bool undo);
void board_edit(Canvas *c, int at, Shape s);
bool board_insert(Canvas *c, const Shape *items, int count);
enum { REMOVE_PICKED = PLUS + 1, DUPLICATE_PICKED, TRANSFORM_PICKED, TEXT_SWATCH };
void board_edit_picked(Canvas *c, int op);
void board_refresh_selection(Canvas *c);
void board_pick(Canvas *c, int at);
void board_select_all(Canvas *c);
void board_select_down(Canvas *c, Point w, int at, bool extend);
void board_select_drag(Canvas *c, Point w, bool shift);
void board_end_marquee(Canvas *c, bool restore);
bool board_handle(const Canvas *c, Point w);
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
void *board_png(Canvas *c, int limit, size_t *size);
void *board_encode(cairo_surface_t *surface, size_t *size);
Box board_bounds(const Canvas *c);
void board_fit(Canvas *c);
void board_label(Payload *data, bool center);
Rect board_area(Rect area);
int board_button(Rect area, int x, int y);
void board_controls(Canvas *c, Rect area);
