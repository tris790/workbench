#include "internal.h"

void board_refresh_selection(Canvas *c) {
    bool live = c->action == MARQUEE;
    if (!live)
        c->restyle = true;
    if (!c->picked)
        return;
    Point lo = {INFINITY, INFINITY}, hi = {-INFINITY, -INFINITY};
    bool has_fill = false, filled = true;
    for (int i = 0; i < c->picked; ++i) {
        const Shape *item = c->items + c->picks[i];
        Box b = shape_box(item);
        lo.x = fmin(lo.x, b.x);
        lo.y = fmin(lo.y, b.y);
        hi.x = fmax(hi.x, b.x + b.w);
        hi.y = fmax(hi.y, b.y + b.h);
        if (item->kind == BOX || item->kind == OVAL) {
            has_fill = true;
            filled &= item->filled;
        }
        if (!live) {
            if (item->kind != PHOTO)
                c->ink = item->color;
            c->clear = item->clear;
        }
    }
    c->frame = between(lo, hi);
    if (live)
        return;
    if (has_fill)
        c->filled = filled;
}

void board_pick(Canvas *c, int at) {
    c->picked = at >= 0;
    if (c->picked)
        c->picks[0] = at;
    board_refresh_selection(c);
}

void board_select_all(Canvas *c) {
    c->tool = SELECT;
    c->picked = c->count;
    for (int i = 0; i < c->count; ++i)
        c->picks[i] = i;
    board_refresh_selection(c);
}

static bool is_line(const Shape *s) {
    return s->kind == SEGMENT || s->kind == ARROW;
}

static Point box_corner(Box b, int corner) {
    return (Point){corner & LEFT ? b.x : b.x + b.w, corner & TOP ? b.y : b.y + b.h};
}

// Lines have a handle on each end. A selection too small for four separate
// handles keeps only the bottom-right one so the rest can still be dragged.
bool board_has_corner(const Canvas *c, int corner) {
    const Shape *s = c->items + c->picks[0];
    if (c->picked == 1 && is_line(s) && corner != 0 && corner != (LEFT | TOP))
        return false;
    return !corner || (c->picked == 1 && s->kind == ARROW) || fmax(c->frame.w, c->frame.h) * c->zoom >= 32;
}

// Scale about the corner opposite the dragged handle.
static Point scaled(const Canvas *c, Point p) {
    Point fixed = box_corner(c->frame, c->corner ^ (LEFT | TOP));
    return (Point){fixed.x + (p.x - fixed.x) * c->ratio, fixed.y + (p.y - fixed.y) * c->ratio};
}

Box board_frame(const Canvas *c) {
    Box b = c->frame;
    if (c->action == MOVE) {
        b.x += c->end.x - c->start.x;
        b.y += c->end.y - c->start.y;
    } else if (c->action == RESIZE)
        b = between(scaled(c, (Point){b.x, b.y}), scaled(c, (Point){b.x + b.w, b.y + b.h}));
    return b;
}

// Follow live transforms so painting and hit tests agree.
Point board_corner(const Canvas *c, int corner) {
    if (c->picked == 1) {
        Shape s = board_transformed(c, c->picks[0]);
        if (is_line(&s))
            return corner ? s.a : s.b;
        return box_corner(shape_box(&s), corner);
    }
    Box b = board_frame(c);
    double gap = 7 / c->zoom;
    return box_corner((Box){b.x - gap, b.y - gap, b.w + gap * 2, b.h + gap * 2}, corner);
}

// Return the nearest corner within reach, or -1.
int board_handle(const Canvas *c, Point w) {
    if (!c->picked)
        return -1;
    int found = -1;
    double best = INFINITY, reach = 8 / c->zoom;
    for (int corner = 0; corner < 4; ++corner) {
        if (!board_has_corner(c, corner))
            continue;
        Point p = board_corner(c, corner);
        double dx = fabs(p.x - w.x), dy = fabs(p.y - w.y), distance = hypot(dx, dy);
        if (dx <= reach && dy <= reach && distance < best) {
            found = corner;
            best = distance;
        }
    }
    return found;
}

int board_handle_cursor(const Canvas *c, int corner) {
    if (c->picked == 1 && is_line(c->items + c->picks[0]))
        return 6;
    return corner == LEFT || corner == TOP ? 9 : 8;
}

void board_select_down(Canvas *c, Point w, int at, bool extend) {
    c->start = c->end = w;
    c->ratio = 1;
    c->free_resize = false;
    int corner = extend ? -1 : board_handle(c, w);
    if (corner >= 0) {
        c->action = RESIZE;
        c->corner = corner;
    } else if (at < 0) {
        c->action = MARQUEE;
        c->prior = c->picked;
        if (c->prior)
            memcpy(c->picks + c->capacity, c->picks, c->prior * sizeof(int));
        c->extend = extend;
        if (!extend)
            c->picked = 0;
        return;
    } else {
        int i = 0;
        while (i < c->picked && c->picks[i] < at)
            ++i;
        bool present = i < c->picked && c->picks[i] == at;
        if (extend) {
            if (present) {
                --c->picked;
                memmove(c->picks + i, c->picks + i + 1, (c->picked - i) * sizeof(int));
            } else {
                memmove(c->picks + i + 1, c->picks + i, (c->picked - i) * sizeof(int));
                c->picks[i] = at;
                ++c->picked;
            }
            board_refresh_selection(c);
            return;
        }
        if (!present)
            board_pick(c, at);
        c->action = MOVE;
    }
    board_prepare_transform(c);
    c->redraw = c->draft_dirty = true;
}

void board_end_marquee(Canvas *c, bool restore) {
    if (restore) {
        c->picked = c->prior;
        if (c->picked)
            memcpy(c->picks, c->picks + c->capacity, c->picked * sizeof(int));
    }
    c->action = IDLE;
    board_refresh_selection(c);
}

// Test a segment against both axes and the segment normal. This avoids
// selecting a long diagonal just because its bounding box crosses the drag.
static bool crosses(Box r, Point a, Point b) {
    double dx = b.x - a.x, dy = b.y - a.y;
    double x = a.x + b.x - (2 * r.x + r.w), y = a.y + b.y - (2 * r.y + r.h);
    return fabs(x) <= r.w + fabs(dx) && fabs(y) <= r.h + fabs(dy) &&
           fabs(dx * y - dy * x) <= r.h * fabs(dx) + r.w * fabs(dy);
}

static bool intersects(const Shape *s, Box r) {
    Box b = shape_box(s);
    double pad = s->kind == PHOTO || s->kind == LABEL ? 0 : s->weight * .5;
    r = (Box){r.x - pad, r.y - pad, r.w + pad * 2, r.h + pad * 2};
    if (b.x > r.x + r.w || b.x + b.w < r.x || b.y > r.y + r.h || b.y + b.h < r.y)
        return false;
    if (b.x >= r.x && b.y >= r.y && b.x + b.w <= r.x + r.w && b.y + b.h <= r.y + r.h)
        return true;
    if (s->kind == SEGMENT || s->kind == ARROW)
        return crosses(r, s->a, s->b);
    if (s->kind == PEN) {
        Point prev = ink_point(s, 0);
        for (unsigned i = 0; i < s->data->count; ++i) {
            Point next = ink_point(s, i);
            if (crosses(r, prev, next))
                return true;
            prev = next;
        }
        return false;
    }
    if (s->kind == OVAL && b.w && b.h) {
        double x = fabs((r.x - b.x) * 2 + r.w - b.w), y = fabs((r.y - b.y) * 2 + r.h - b.h);
        return hypot(fmax(0, x - r.w) / b.w, fmax(0, y - r.h) / b.h) <= 1 &&
               (s->filled || hypot((x + r.w) / b.w, (y + r.h) / b.h) >= 1);
    }
    return s->kind != BOX || s->filled || r.x <= b.x || r.y <= b.y || r.x + r.w >= b.x + b.w ||
           r.y + r.h >= b.y + b.h;
}

void board_select_drag(Canvas *c, Point w, bool shift) {
    c->end = w;
    if (c->action == MARQUEE) {
        Box r = between(c->start, w);
        c->picked = 0;
        int prev = 0;
        bool moved = (r.w + r.h) * c->zoom >= 2;
        for (int i = 0; i < c->count; ++i) {
            bool keep = c->extend && prev < c->prior && c->picks[c->capacity + prev] == i;
            if (keep)
                ++prev;
            if (keep || (moved && intersects(c->items + i, r)))
                c->picks[c->picked++] = i;
        }
        if (c->picked > INDIVIDUAL_OUTLINES)
            board_refresh_selection(c);
        return;
    }
    double dx = w.x - c->start.x, dy = w.y - c->start.y;
    c->changed = dx != 0 || dy != 0;
    c->draft_dirty = true;
    if (c->action != RESIZE)
        return;
    if (c->picked == 1 && c->items[c->picks[0]].kind == ARROW) {
        board_find_port(c, w);
        return;
    }
    Box b = c->frame;
    c->free_resize = shift;
    double length2 = b.w * b.w + b.h * b.h;
    if (c->corner & LEFT)
        dx = -dx;
    if (c->corner & TOP)
        dy = -dy;
    c->ratio = length2 ? fmax(.001, 1 + (dx * b.w + dy * b.h) / length2) : 1;
}

// Preview and commit use the same transform of the immutable original.
Shape board_geometry(const Canvas *c, int index) {
    Shape s = c->items[index];
    double dx = c->end.x - c->start.x, dy = c->end.y - c->start.y;
    if (c->action == MOVE)
        translate_shape(&s, dx, dy);
    else if (c->action == RESIZE) {
        if (c->picked > 1 || s.kind == LABEL || (s.kind == PHOTO && !c->free_resize)) {
            s.a = scaled(c, s.a);
            s.b = scaled(c, s.b);
            if (s.kind != PHOTO)
                s.weight *= c->ratio;
            if (label_container(&s) && s.data)
                s.label_scale *= c->ratio;
        } else if (is_line(&s)) {
            Point *p = c->corner ? &s.a : &s.b;
            p->x += dx;
            p->y += dy;
        } else {
            double least = .25 / c->zoom;
            if (c->corner & LEFT)
                s.a.x = fmin(s.b.x - least, s.a.x + dx);
            else
                s.b.x = fmax(s.a.x + least, s.b.x + dx);
            if (c->corner & TOP)
                s.a.y = fmin(s.b.y - least, s.a.y + dy);
            else
                s.b.y = fmax(s.a.y + least, s.b.y + dy);
        }
    }
    return s;
}
