#include "internal.h"
#include <glib.h>

const Uint32 board_colors[N_COLORS] = {0xe9edf9, 0x8bb4ff, 0x5bd6cf, 0x9bda91,
                                       0xffcf70, 0xff906b, 0xff8bae, 0xb69bf5};
const double board_widths[N_WIDTHS] = {1.25, 2.5, 5, 10};
Style board_style = {DEFAULT_WIDTH, 0xe9edf9, 0};
static const double min_zoom = 1e-6, max_zoom = 1e9;

Canvas *canvas_new(void) {
    Canvas *c = SDL_calloc(1, sizeof *c);
    if (c)
        *c = (Canvas){.tool = PEN,
                      .weight = DEFAULT_WIDTH,
                      .ink = board_colors[0],
                      .zoom = 1,
                      .hover = -1,
                      .candidate = -1,
                      .replacing = -1,
                      .bytes = 8,
                      .redraw = true,
                      .restyle = true};
    return c;
}

void canvas_style(char *out, size_t capacity) {
    char paper[16] = "transparent";
    if (board_style.paper)
        SDL_snprintf(paper, sizeof paper, "#%06X", board_style.paper & 0xffffff);
    SDL_snprintf(out, capacity, "%d #%06X %s", board_style.weight + 1, board_style.ink, paper);
}

static bool read_color(const char *s, Uint32 *rgb) {
    if (*s != '#' || strlen(s) != 7 || strspn(s + 1, "0123456789abcdefABCDEF") != 6)
        return false;
    *rgb = SDL_strtoul(s + 1, NULL, 16);
    return true;
}

bool canvas_set_style(const char *text) {
    int width;
    char ink[8], paper[12], extra;
    Style s = {0};
    if (SDL_sscanf(text, "%d %7s %11s %c", &width, ink, paper, &extra) != 3 || width < 1 ||
        width > N_WIDTHS || !read_color(ink, &s.ink))
        return false;
    if (strcmp(paper, "transparent")) {
        if (!read_color(paper, &s.paper))
            return false;
        s.paper |= OPAQUE;
    }
    s.weight = width - 1;
    board_style = s;
    return true;
}

void canvas_use_pen(Canvas *c) {
    c->weight = board_style.weight;
    c->ink = board_style.ink;
    c->restyle = true;
}

// The starting background is not an edit, so an untouched board stays clean.
void canvas_use_paper(Canvas *c) {
    c->bytes = c->bytes - (c->paper ? 4 : 0) + (board_style.paper ? 4 : 0);
    c->paper = board_style.paper;
    c->redraw = c->restyle = true;
}

static Shape share(Shape s) {
    if (s.data)
        ++s.data->refs;
    return s;
}

static void release_payload(Payload *d) {
    if (d && !--d->refs) {
        if (d->path)
            cairo_path_destroy(d->path);
        if (d->image)
            cairo_surface_destroy(d->image);
        SDL_free(d->text);
        SDL_free(d->points);
        SDL_free(d->png);
        SDL_free(d);
    }
}

void board_release(Shape *s) {
    release_payload(s->data);
    *s = (Shape){0};
}

static void trim_labels(Canvas *c, int keep) {
    while (c->label_count > keep)
        SDL_free(c->labels[--c->label_count].text);
    c->label_applied = keep;
    c->typing_until = 0;
    c->restyle = true;
}

void canvas_free(Canvas *c) {
    if (!c)
        return;
    board_cancel_imports(c);
    for (int i = 0; i < c->count; ++i)
        board_release(c->items + i);
    board_clear_history(c);
    trim_labels(c, 0);
    SDL_free(c->picks);
    board_release(&c->draft);
    SDL_free(c->items);
    if (c->scene)
        SDL_DestroyTexture(c->scene);
    if (c->tools)
        SDL_DestroyTexture(c->tools);
    if (c->overlay)
        SDL_DestroyTexture(c->overlay);
    if (c->palette)
        SDL_DestroyTexture(c->palette);
    SDL_free(c);
}

bool canvas_dirty(Canvas *c) {
    return c->revision != c->saved || c->changed;
}
void canvas_saved(Canvas *c) {
    c->saved = c->revision;
}
bool canvas_busy(Canvas *c) {
    return c->imports != NULL;
}
bool canvas_inking(Canvas *c) {
    return c->action == DRAW && c->draft.kind == PEN;
}
bool canvas_writing(Canvas *c) {
    return c->action == WRITE;
}
const char *canvas_status(Canvas *c) {
    return c->status ? c->status : "";
}

void board_message(Canvas *c, const char *message) {
    c->status = message;
    c->until = SDL_GetTicks() + 2200;
}

bool canvas_tick(Canvas *c) {
    bool changed = board_import_tick(c);
    changed |= board_menu_tick(c);
    if (c->status && SDL_GetTicks() >= c->until) {
        c->status = NULL;
        changed = true;
    }
    return changed;
}

static void cancel(Canvas *c) {
    c->candidate = -1;
    c->snap = 0;
    if (c->action == MARQUEE) {
        board_end_marquee(c, true);
        return;
    }
    if (c->action == WRITE)
        trim_labels(c, 0);
    board_release(&c->draft);
    c->changed = false;
    c->text_selected = false;
    c->replacing = -1;
    c->action = IDLE;
    c->composition[0] = 0;
    c->redraw = true;
    if (c->cut)
        board_revert_cut(c);
}

void board_finish(Canvas *c) {
    board_menu_release(c, false);
    if (c->action == MARQUEE) {
        board_end_marquee(c, false);
        return;
    }
    if (c->changed && transforming(c))
        board_edit_picked(c, TRANSFORM_PICKED);
    else if (c->changed) {
        Shape s = c->draft;
        c->draft = (Shape){0};
        if (s.kind == PEN)
            board_smooth(&s, c->zoom);
        if (s.kind == LABEL && !*s.data->text)
            board_release(&s);
        else if (label_container(&s) && s.data && !s.data->bytes) {
            release_payload(s.data);
            s.data = NULL;
            s.label_scale = 0;
            s.label_swatch = 0;
            s.label_ink = 0;
        }
        if (s.kind || c->replacing >= 0)
            board_edit(c, c->replacing, s);
    }
    c->cut = false;
    if (c->action != IDLE)
        cancel(c);
}

static Point world(Canvas *c, Point p) {
    return (Point){c->center.x + (p.x - c->width * .5) / c->zoom,
                   c->center.y + (p.y - c->height * .5) / c->zoom};
}

static void zoom_at(Canvas *c, Point p, double z) {
    Point before = world(c, p);
    c->zoom = SDL_clamp(z, min_zoom, max_zoom);
    Point after = world(c, p);
    c->center.x += before.x - after.x;
    c->center.y += before.y - after.y;
    c->redraw = true;
}

void board_fit(Canvas *c) {
    Box b = board_bounds(c);
    c->zoom = 1;
    c->center = (Point){b.x + b.w * .5, b.y + b.h * .5};
    if (c->count)
        c->zoom = SDL_clamp(fmin(fmax(16, c->width - 64) / b.w, fmax(16, c->height - 90) / b.h), min_zoom,
                            max_zoom);
    c->redraw = true;
}

static double distance_to(Point p, Point a, Point b) {
    double dx = b.x - a.x, dy = b.y - a.y;
    double len = dx * dx + dy * dy;
    double t = len ? SDL_clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len, 0., 1.) : 0;
    return hypot(p.x - a.x - t * dx, p.y - a.y - t * dy);
}

static int hit(Canvas *c, Point p) {
    int interior = -1;
    for (int i = c->count - 1; i >= 0; --i) {
        Shape *s = c->items + i;
        Box b = shape_box(s);
        double pad = 5 / c->zoom + s->weight * .5;
        double dx = fabs((p.x - b.x) - b.w * .5), dy = fabs((p.y - b.y) - b.h * .5);
        if (dx > b.w * .5 + pad || dy > b.h * .5 + pad)
            continue;
        if (s->kind == PEN) {
            Point a = ink_point(s, 0);
            for (unsigned j = 0; j < s->data->count; ++j) {
                Point q = ink_point(s, j);
                if (distance_to(p, a, q) <= pad)
                    return i;
                a = q;
            }
        } else if (s->kind == SEGMENT || s->kind == ARROW) {
            if (distance_to(p, s->a, s->b) <= pad)
                return i;
        } else {
            if (s->kind == OVAL) {
                if (hypot(dx / (b.w * .5 + pad), dy / (b.h * .5 + pad)) > 1)
                    continue;
                if (b.w <= 2 * pad || b.h <= 2 * pad ||
                    hypot(dx / (b.w * .5 - pad), dy / (b.h * .5 - pad)) >= 1)
                    return i;
            }
            if (s->filled || s->kind == LABEL || s->kind == PHOTO || dx >= b.w * .5 - pad ||
                dy >= b.h * .5 - pad)
                return i;
            if (interior < 0)
                interior = i;
        }
    }
    return interior;
}

int canvas_cursor(Canvas *c, Rect area, const Input *e) {
    int menu = c->grab ? c->grab : board_menu_button(c, area, e->x, e->y);
    if (menu >= 0)
        return menu == PANEL ? 0 : menu == SHADE ? 6 : 4;
    if (c->action == PAN || c->action == MOVE)
        return 5;
    if (c->action == RESIZE)
        return board_handle_cursor(c, c->corner);
    if (c->action == MARQUEE)
        return 6;
    if (board_button(area, e->x, e->y) >= 0)
        return 4;
    if (c->space || c->tool == HAND)
        return 7;
    if (c->tool == LABEL || c->action == WRITE)
        return 1;
    Rect b = board_area(area);
    Point p = world(c, (Point){e->x - b.x, e->y - b.y});
    if (c->tool == CUT && board_plot_over(c, p))
        return 4;
    if (c->tool != SELECT)
        return 6;
    int corner = board_handle(c, p);
    if (corner >= 0)
        return board_handle_cursor(c, corner);
    return hit(c, p) < 0 ? 6 : 5;
}

static void ink(Shape *s, Point p, double zoom) {
    Payload *d = s->data;
    if (d->count >= MAX_POINTS)
        return;
    if (d->count) {
        Point last = d->points[d->count - 1];
        if (hypot(p.x - last.x, p.y - last.y) * zoom < .75)
            return;
    }
    if (d->count == d->capacity) {
        unsigned n = SDL_max(64u, d->capacity * 2);
        Point *points = SDL_realloc(d->points, n * sizeof(Point));
        if (!points)
            return;
        d->points = points;
        d->capacity = n;
    }
    d->points[d->count++] = p;
    d->bytes = d->count * sizeof(Point);
    s->a.x = fmin(s->a.x, p.x);
    s->a.y = fmin(s->a.y, p.y);
    s->b.x = fmax(s->b.x, p.x);
    s->b.y = fmax(s->b.y, p.y);
    d->bounds = shape_box(s);
}

static void update_label(Canvas *c) {
    const Shape *before = c->replacing < 0 ? NULL : c->items + c->replacing;
    const Shape *s = &c->draft;
    c->changed = before && before->data
                     ? text_color(before) != text_color(s) || strcmp(before->data->text, s->data->text) != 0
                     : s->data->bytes != 0;
    c->draft_dirty = true;
}

// While typing, edits belong to this draft alone. Enter still commits one
// board edit and Escape discards the draft and its local history.
static LabelEdit current_label(Canvas *c) {
    return (LabelEdit){c->draft.data->text, c->draft.color, c->draft.label_swatch,
                       c->draft.label_ink, c->text_selected};
}

static bool remember_label(Canvas *c, bool letter) {
    Uint64 now = SDL_GetTicks();
    if (letter && !c->text_selected && c->typing_until && now <= c->typing_until) {
        c->typing_until = now + 750;
        return true;
    }
    LabelEdit old = current_label(c);
    old.text = SDL_malloc(MAX_LABEL + 1);
    if (!old.text) {
        board_message(c, "Out of memory");
        return false;
    }
    SDL_strlcpy(old.text, c->draft.data->text, MAX_LABEL + 1);
    trim_labels(c, c->label_applied);
    if (c->label_count == SDL_arraysize(c->labels)) {
        SDL_free(c->labels[0].text);
        memmove(c->labels, c->labels + 1, --c->label_count * sizeof(LabelEdit));
    }
    c->labels[c->label_count++] = old;
    c->label_applied = c->label_count;
    c->typing_until = letter ? now + 750 : 0;
    return true;
}

static void layout_label(Canvas *c) {
    Shape *s = &c->draft;
    Payload *d = s->data;
    d->bytes = strlen(d->text);
    board_label(d, label_container(s));
    if (s->kind == LABEL)
        s->b = (Point){s->a.x + d->bounds.w * s->weight, s->a.y + d->bounds.h * s->weight};
    c->composition[0] = 0;
    update_label(c);
}

static void label_history(Canvas *c, bool undo) {
    c->typing_until = 0;
    if (undo ? !c->label_applied : c->label_applied == c->label_count)
        return;
    int at = undo ? --c->label_applied : c->label_applied++;
    LabelEdit next = c->labels[at];
    c->labels[at] = current_label(c);
    c->draft.data->text = next.text;
    c->draft.color = next.color;
    c->draft.label_swatch = next.swatch;
    c->draft.label_ink = next.ink;
    c->text_selected = next.selected;
    c->restyle = true;
    layout_label(c);
}

Uint32 board_ink(const Canvas *c) {
    return c->action == WRITE ? text_color(&c->draft) : c->ink;
}

// Color the label being typed, text in the selection, or the selection and
// whatever is drawn next.
void board_set_ink(Canvas *c, Uint32 rgb, bool text) {
    c->restyle = true;
    c->mix = rgb;
    if (c->action == WRITE) {
        if (text_color(&c->draft) == rgb || !remember_label(c, false))
            return;
        set_text_color(&c->draft, rgb);
        update_label(c);
    } else if (text && c->picked)
        board_edit_picked(c, TEXT_INK);
    else {
        c->ink = board_style.ink = rgb;
        board_edit_picked(c, INK);
    }
}

static void write_text(Canvas *c, const char *text, bool erase, bool typed) {
    Payload *d = c->draft.data;
    size_t n = strlen(d->text), add = strlen(text);
    if (c->text_selected)
        n = 0;
    else if (erase) {
        if (!n)
            return;
        Uint8 cells[MAX_LABEL];
        text_cells(d->text, n, cells);
        do
            --n;
        while (n && !cells[n]);
    }
    if (n + add > MAX_LABEL || !g_utf8_validate(text, -1, NULL)) {
        board_message(c, "Label too long or invalid");
        return;
    }
    if (strcmp(d->text + n, text) &&
        !remember_label(c, typed && add && !*g_utf8_next_char(text)))
        return;
    memcpy(d->text + n, text, add + 1);
    c->text_selected = false;
    layout_label(c);
}

static void begin_label(Canvas *c, Shape s, int at) {
    c->draft = s;
    c->draft.data = SDL_calloc(1, sizeof(Payload));
    if (!c->draft.data) {
        c->draft = (Shape){0};
        return;
    }
    c->draft.data->refs = 1;
    c->draft.data->text = SDL_calloc(1, MAX_LABEL + 1);
    if (!c->draft.data->text) {
        board_release(&c->draft);
        return;
    }
    c->action = WRITE;
    c->space = false;
    c->replacing = at;
    if (at >= 0)
        c->redraw = true;
    if (at < 0)
        c->draft.weight = 1 / c->zoom;
    if (label_container(&s) && !s.data)
        c->draft.label_scale = 1 / c->zoom;
    if (s.data)
        SDL_strlcpy(c->draft.data->text, s.data->text, MAX_LABEL + 1);
    layout_label(c);
    c->restyle = true;
    board_pick(c, -1);
}

static void button(Canvas *c, int op) {
    board_finish(c);
    c->candidate = -1;
    c->snap = 0;
    c->restyle = true;
    if (op <= HAND || op == CUT) {
        c->tool = op;
        c->dot_count = 0;
        board_pick(c, -1);
    } else if (op == UNDO || op == REDO) {
        board_history(c, op == UNDO);
    } else if (op == FIT)
        board_fit(c);
    else if (op == MINUS || op == PLUS)
        zoom_at(c, (Point){c->width * .5, c->height * .5}, c->zoom * (op == PLUS ? 1.25 : .8));
    else {
        if (op == FILL)
            c->filled = !c->filled;
        if (op == OPACITY) {
            static const char *levels[] = {"Opacity 100%", "Opacity 75%", "Opacity 50%", "Opacity 25%"};
            int level = (c->clear / 25 + 1) % (int)SDL_arraysize(levels);
            c->clear = level * 25;
            board_message(c, levels[level]);
        }
        board_edit_picked(c, op);
    }
}

static void down(Canvas *c, Point p, int clicks, bool extend) {
    Point w = world(c, p);
    Shape s = {.kind = c->tool,
               .a = w,
               .b = w,
               .color = c->ink,
               .weight = board_widths[c->weight] / c->zoom,
               .filled = c->filled,
               .clear = c->clear};
    c->start = w;
    if (c->tool == CUT) {
        board_plot_down(c, w);
        return;
    }
    if (c->tool == SELECT || c->tool == LABEL) {
        bool edit = !extend && clicks >= 2 && board_handle(c, w) < 0;
        int at = c->tool == SELECT || edit ? hit(c, w) : -1;
        if (edit && at >= 0 && (c->items[at].kind == LABEL || label_container(c->items + at))) {
            begin_label(c, c->items[at], at);
            c->text_selected = c->action == WRITE && c->draft.data->bytes != 0;
        } else if (c->tool == SELECT)
            board_select_down(c, w, at, extend);
        else
            begin_label(c, s, -1);
        return;
    } else {
        if (s.kind == ARROW) {
            board_find_port(c, w);
            s.from = board_snap_point(c, &s.a);
            s.b = s.a;
        }
        if (s.kind == PEN) {
            s.data = SDL_calloc(1, sizeof(Payload));
            if (!s.data)
                return;
            s.data->refs = 1;
            ink(&s, w, c->zoom);
            if (!s.data->count) {
                board_release(&s);
                return;
            }
            c->changed = true;
        }
        c->draft = s;
        c->action = DRAW;
    }
    c->draft_dirty = true;
    c->ink_end = 0;
}

static void drag(Canvas *c, Point p, bool shift) {
    if (c->action == PAN) {
        c->center =
            (Point){c->origin.x - (p.x - c->start.x) / c->zoom, c->origin.y - (p.y - c->start.y) / c->zoom};
        c->redraw = true;
        return;
    }
    if (c->action == IDLE || c->action == WRITE)
        return;
    Shape *s = &c->draft;
    Point w = world(c, p);
    double dx = w.x - c->start.x, dy = w.y - c->start.y;
    if (c->action == PLOT) {
        board_plot_drag(c, w);
        return;
    }
    if (transforming(c) || c->action == MARQUEE) {
        board_select_drag(c, w, shift);
        return;
    }
    if (s->kind == PEN) {
        ink(s, w, c->zoom);
    } else {
        bool line = s->kind == ARROW || s->kind == SEGMENT;
        if (shift) {
            double extent = fmax(fabs(dx), fabs(dy));
            w.x = c->start.x + (line && fabs(dx) < extent * .5 ? 0 : copysign(extent, dx));
            w.y = c->start.y + (line && fabs(dy) < extent * .5 ? 0 : copysign(extent, dy));
        }
        if (s->kind == ARROW) {
            board_find_port(c, w);
            s->to = board_snap_point(c, &w);
        }
        if (!line) {
            s->a = (Point){fmin(c->start.x, w.x), fmin(c->start.y, w.y)};
            s->b = (Point){fmax(c->start.x, w.x), fmax(c->start.y, w.y)};
        } else
            s->b = w;
    }
    c->changed = s->kind == PEN || dx != 0 || dy != 0;
    if (s->kind == ARROW && s->a.x == s->b.x && s->a.y == s->b.y)
        c->changed = false;
    c->draft_dirty = true;
}

Canvas *canvas_snapshot(Canvas *c) {
    board_finish(c);
    Canvas *snap = canvas_new();
    if (!snap)
        return NULL;
    if (c->count) {
        snap->items = SDL_malloc(c->count * sizeof(Shape));
        if (!snap->items) {
            canvas_free(snap);
            return NULL;
        }
        for (int i = 0; i < c->count; ++i)
            snap->items[i] = share(c->items[i]);
    }
    snap->capacity = snap->count = c->count;
    snap->bytes = c->bytes;
    snap->pixels = c->pixels;
    snap->paths = c->paths;
    snap->revision = c->revision;
    snap->paper = c->paper;
    return snap;
}

// Share the selected payloads, in drawing order, without any history or links.
Canvas *board_selection(const Canvas *c) {
    Canvas *copy = canvas_new();
    if (!copy || !c->picked)
        return copy;
    copy->paper = c->paper;
    copy->items = SDL_malloc(c->picked * sizeof(Shape));
    if (!copy->items) {
        canvas_free(copy);
        return NULL;
    }
    for (int i = 0; i < c->picked; ++i) {
        copy->items[i] = share(c->items[c->picks[i]]);
        copy->items[i].from = copy->items[i].to = 0;
    }
    copy->capacity = copy->count = c->picked;
    return copy;
}

void canvas_saved_snapshot(Canvas *c, Canvas *snapshot) {
    c->saved = snapshot->revision;
}

static bool key(Canvas *c, const char *k) {
    if (!strcmp(k, "Escape")) {
        c->space = false;
        if (c->menu.on)
            board_menu_close(c);
        else if (c->action != IDLE)
            cancel(c);
        else if (!board_plot_key(c, k))
            button(c, SELECT);
        return true;
    }
    if (c->action == WRITE) {
        if (!strcmp(k, "Ctrl+Z") || !strcmp(k, "Ctrl+Y") || !strcmp(k, "Ctrl+Shift+Z")) {
            label_history(c, !strcmp(k, "Ctrl+Z"));
            return true;
        }
        if (!strcmp(k, "Ctrl+A"))
            c->text_selected = c->draft.data->bytes != 0;
        if (c->text_selected && (!strcmp(k, "Ctrl+C") || !strcmp(k, "Ctrl+X"))) {
            if (!SDL_SetClipboardText(c->draft.data->text))
                board_message(c, "Could not copy text");
            else if (!strcmp(k, "Ctrl+X"))
                write_text(c, "", true, false);
            return true;
        }
        if (!strcmp(k, "Backspace") ||
            (c->text_selected && (!strcmp(k, "Delete") || !strcmp(k, "Ctrl+Delete"))))
            write_text(c, "", true, false);
        if (!strcmp(k, "Shift+Enter"))
            write_text(c, "\n", false, false);
        if (!strcmp(k, "Enter"))
            board_finish(c);
        if (!strcmp(k, "Ctrl+V")) {
            char *s = SDL_GetClipboardText();
            if (s)
                write_text(c, s, false, false);
            SDL_free(s);
        }
        return true;
    }
    if (!strcmp(k, "Space")) {
        c->space = true;
        return true;
    }
    if (c->action != IDLE)
        return true;
    if (board_plot_key(c, k))
        return true;
    // Let SDL's text event deliver the first character, including tool keys,
    // in the user's keyboard layout. Modified shortcuts still work.
    if (selected_container(c) && strlen(k) == 1)
        return true;
    if (!SDL_strcasecmp(k, "S")) {
        button(c, CUT);
        return true;
    }
    static const char *shortcuts[] = {"V", "P", "R", "O", "L", "A", "T", "H"};
    for (int i = SELECT; i <= HAND; ++i)
        if (!SDL_strcasecmp(k, shortcuts[i])) {
            button(c, i);
            return true;
        }
    if (!strcmp(k, "Ctrl+Z"))
        button(c, UNDO);
    else if (!strcmp(k, "Ctrl+Y") || !strcmp(k, "Ctrl+Shift+Z"))
        button(c, REDO);
    else if (!strcmp(k, "Ctrl+0") || !strcmp(k, "0"))
        button(c, FIT);
    else if (!strcmp(k, "Ctrl+1") || !strcmp(k, "1"))
        zoom_at(c, (Point){c->width * .5, c->height * .5}, 1);
    else if (!strcmp(k, "Ctrl++") || !strcmp(k, "Ctrl+=") || !strcmp(k, "=") || !strcmp(k, "+"))
        button(c, PLUS);
    else if (!strcmp(k, "Ctrl+-") || !strcmp(k, "-"))
        button(c, MINUS);
    else if (!strcmp(k, "F"))
        button(c, FILL);
    else if (!strcmp(k, "D"))
        button(c, OPACITY);
    else if (!strcmp(k, "Ctrl+V"))
        return board_paste(c, NULL, c->center);
    else if (!strcmp(k, "Ctrl+A"))
        board_select_all(c);
    else if (c->picked) {
        int at = c->picks[0];
        if (!strcmp(k, "Delete") || !strcmp(k, "Ctrl+Delete") || !strcmp(k, "Backspace"))
            board_edit_picked(c, REMOVE_PICKED);
        else if (!strcmp(k, "Ctrl+C") || !strcmp(k, "Ctrl+X")) {
            if (!board_copy(c))
                board_message(c, "Could not copy selection");
            else if (!strcmp(k, "Ctrl+X"))
                board_edit_picked(c, REMOVE_PICKED);
            else
                board_message(c, "Copied selection");
        } else if (!strcmp(k, "Ctrl+D"))
            board_edit_picked(c, DUPLICATE_PICKED);
        else if (!strcmp(k, "Enter") && c->picked == 1 &&
                 (c->items[at].kind == LABEL || label_container(c->items + at)))
            begin_label(c, c->items[at], at);
        else
            return false;
    } else
        return false;
    return true;
}

bool canvas_event(Canvas *c, Rect area, int type, const Input *e, const char *text) {
    Rect paper = board_area(area);
    c->width = paper.w;
    c->height = paper.h;
    Point p = {e->x + e->fx - paper.x, e->y + e->fy - paper.y};
    if (type == 3)
        return key(c, text);
    if (type == 23) {
        if (SDL_strstr(text, "Space"))
            c->space = false;
        return true;
    }
    if (type == 4 || type == 5) {
        if (*text && !c->space && selected_container(c)) {
            int at = c->picks[0];
            begin_label(c, c->items[at], at);
        }
        if (c->action == WRITE) {
            if (type == 4)
                write_text(c, text, false, true);
            else
                SDL_utf8strlcpy(c->composition, text, sizeof c->composition);
        }
        return true;
    }
    if (type == 13) {
        c->space = false;
        c->hover = -1;
        c->candidate = -1;
        c->snap = 0;
        c->restyle = true;
        board_finish(c);
        board_menu_close(c);
        return true;
    }
    if (type == 22) {
        board_finish(c);
        return board_paste(
            c, text, (p.x < 0 || p.y < 0 || p.x >= paper.w || p.y >= paper.h) ? c->center : world(c, p));
    }
    if (type == 10) {
        if (board_menu_button(c, area, e->x, e->y) >= 0)
            return true;
        if (c->action == IDLE || c->action == WRITE)
            zoom_at(c, p, c->zoom * exp(SDL_clamp(e->wheel, -100., 100.) * .18));
        if (c->action == IDLE && c->tool == ARROW)
            board_find_port(c, world(c, p));
        return true;
    }
    if (type == 6) {
        if (c->grab) {
            board_menu_drag(c, area, e);
            return true;
        }
        int before = c->hover, hover = -1;
        if (c->action == IDLE || c->action == WRITE) {
            hover = board_menu_button(c, area, e->x, e->y);
            if (hover < 0)
                hover = board_button(area, e->x, e->y);
        }
        if (hover != c->hover) {
            c->hover = hover;
            c->restyle = true;
        }
        if (c->action == IDLE && c->tool == ARROW) {
            int old = c->candidate;
            Uint64 snap = c->snap;
            if (hover < 0 && p.x >= 0 && p.y >= 0 && p.x < paper.w && p.y < paper.h)
                board_find_port(c, world(c, p));
            else {
                c->candidate = -1;
                c->snap = 0;
            }
            return before != hover || old != c->candidate || snap != c->snap;
        }
        c->aiming = hover < 0 && p.x >= 0 && p.y >= 0 && p.x < paper.w && p.y < paper.h;
        if (e->x == -1 && e->y == -1)
            return true;
        c->aim = world(c, p);
        drag(c, p, e->mods & 1);
        return before != hover || c->action != IDLE || c->tool == SELECT || c->tool == CUT;
    }
    if (type == 7 || type == 20 || type == 9) {
        // Menus leave the selection alone. Colors also keep a label open.
        int item = board_menu_button(c, area, e->x, e->y);
        if (item >= 0) {
            if (type == 7)
                board_menu_press(c, area, item, e);
            return true;
        }
        int op = board_button(area, e->x, e->y);
        if (type == 7 && (op == WEIGHT || op == OPACITY || op == INK || op == PAPER)) {
            board_menu_toggle(c, op);
            return true;
        }
        board_finish(c);
        board_menu_close(c);
        if (type == 9)
            button(c, SELECT);
        else if (type == 7 && op >= 0)
            button(c, op);
        else if (type == 20 || c->space || c->tool == HAND) {
            c->action = PAN;
            c->start = p;
            c->origin = c->center;
        } else if (p.y >= 0)
            down(c, p, e->clicks, e->mods & 3);
        return true;
    }
    if (type == 8 || type == 21) {
        if (c->grab) {
            board_menu_release(c, e->mods & 1);
            return true;
        }
        if (c->action != WRITE) {
            drag(c, p, e->mods & 1);
            if (c->action == PLOT)
                board_plot_up(c);
            board_finish(c);
        }
        return true;
    }
    return false;
}
