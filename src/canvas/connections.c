#include "internal.h"

// Runtime IDs increase in stacking order. Deleting a shape leaves its arrows
// at the last endpoint, and undo can reattach them without reusing the ID.
static bool has_ports(const Shape *s) {
    return s->kind == BOX || s->kind == OVAL || s->kind == PHOTO || s->kind == LABEL;
}

Point board_port(const Shape *s, int side) {
    Box b = shape_box(s);
    switch (side) {
    case 0:
        return (Point){b.x + b.w * .5, b.y};
    case 1:
        return (Point){b.x + b.w, b.y + b.h * .5};
    case 2:
        return (Point){b.x + b.w * .5, b.y + b.h};
    default:
        return (Point){b.x, b.y + b.h * .5};
    }
}

void board_find_port(Canvas *c, Point w) {
    // Keep targets the same apparent size at every zoom level.
    double radius = 13 / c->zoom, reach = 24 / c->zoom;
    double best = radius * radius;
    c->candidate = -1;
    c->snap = 0;
    for (int i = c->count - 1; i >= 0; --i) {
        const Shape *s = c->items + i;
        if (!has_ports(s))
            continue;
        Box b = shape_box(s);
        if (w.x < b.x - reach || w.x > b.x + b.w + reach || w.y < b.y - reach || w.y > b.y + b.h + reach)
            continue;
        if (c->candidate < 0)
            c->candidate = i;
        for (int side = 0; side < 4; ++side) {
            Point p = board_port(s, side);
            double dx = p.x - w.x, dy = p.y - w.y;
            double distance = dx * dx + dy * dy;
            if (distance < best) {
                c->candidate = i;
                c->snap = (s->id << 2) | side;
                best = distance;
            }
        }
        if (!best)
            break;
    }
}

Uint64 board_snap_point(const Canvas *c, Point *p) {
    if (c->snap)
        *p = board_port(c->items + c->candidate, c->snap & 3);
    return c->snap;
}

// Search either the entire board or an ordered subset. Files, clipboard
// payloads, and duplicates each use their own consecutive range of IDs.
static int find_target(const Shape *items, const int *indices, int count, Uint64 link) {
    if (!link)
        return -1;
    Uint64 id = link >> 2;
    int lo = 0, hi = count;
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        Uint64 current = items[indices ? indices[mid] : mid].id;
        if (current == id)
            return mid;
        if (current < id)
            lo = mid + 1;
        else
            hi = mid;
    }
    return -1;
}

Uint64 board_local_link(const Shape *items, const int *indices, int count, Uint64 link, Uint64 base) {
    int i = find_target(items, indices, count, link);
    return i < 0 ? 0 : ((base + i + 1) << 2) | (link & 3);
}

static bool resolve(const Canvas *c, Uint64 link, Point *p) {
    if (!link)
        return true;
    int i = find_target(c->items, NULL, c->count, link);
    if (i < 0 || !has_ports(c->items + i))
        return false;
    *p = board_port(c->items + i, link & 3);
    return true;
}

bool board_resolve_links(Canvas *c, bool loading) {
    if (!c->bound)
        return true;
    for (int i = 0; i < c->count; ++i) {
        Shape *s = c->items + i;
        if (!connected(s))
            continue;
        bool start = resolve(c, s->from, &s->a);
        bool end = resolve(c, s->to, &s->b);
        if (loading && (!start || !end))
            return false;
    }
    return true;
}

static int picked_target(const Canvas *c, Uint64 link) {
    int index = find_target(c->items, c->picks, c->picked, link);
    return index < 0 ? -1 : c->picks[index];
}

// Include dependent arrows on the moving layer without selecting them.
// Build this list once at pointer-down, outside the per-frame drawing loop.
void board_prepare_transform(Canvas *c) {
    int *moving = moving_items(c);
    c->flexible = false;
    if (!c->bound) {
        memcpy(moving, c->picks, c->picked * sizeof(int));
        c->moving = c->picked;
        return;
    }
    int next = 0;
    c->moving = 0;
    for (int i = 0; i < c->count; ++i) {
        bool selected = next < c->picked && c->picks[next] == i;
        if (selected)
            ++next;
        const Shape *s = c->items + i;
        if (connected(s)) {
            bool start = picked_target(c, s->from) >= 0;
            bool end = picked_target(c, s->to) >= 0;
            if (!selected && !start && !end)
                continue;
            if (!selected || (c->picked > 1 && ((s->from && !start) || (s->to && !end))))
                c->flexible = true;
        } else if (!selected)
            continue;
        moving[c->moving++] = i;
    }
}

static void follow(const Canvas *c, Uint64 link, Point *p) {
    if (!link)
        return;
    int at = picked_target(c, link);
    if (at < 0)
        resolve(c, link, p);
    else {
        Shape target = board_geometry(c, at);
        *p = board_port(&target, link & 3);
    }
}

Shape board_transformed(const Canvas *c, int index) {
    Shape s = c->items[index];
    if (!transforming(c))
        return s;
    if (s.kind != ARROW)
        return board_geometry(c, index);
    if (c->picked == 1 && c->picks[0] == index) {
        if (!c->changed)
            return s;
        if (c->action == MOVE) {
            s = board_geometry(c, index);
            s.from = s.to = 0;
        } else if (c->drag_tail) {
            s.a = c->end;
            s.from = board_snap_point(c, &s.a);
        } else {
            s.b = c->end;
            s.to = board_snap_point(c, &s.b);
        }
        return s;
    }
    if (picked_target(c, s.id << 2) >= 0)
        s = board_geometry(c, index);
    follow(c, s.from, &s.a);
    follow(c, s.to, &s.b);
    return s;
}
