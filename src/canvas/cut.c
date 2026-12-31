#include "internal.h"
#include "ui/bridge.h"
#include <zlib.h>

// The cut tool. Clicks place dots around an area and the dots always form a
// closed shape. Acting on that shape splits the images below it in two and
// picks the parts inside, along with any other object that is wholly inside.

static double cross(Point a, Point b, Point p) {
    return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
}

static Point dot_at(const Canvas *c, int i) {
    return c->dots[i % c->dot_count].at;
}

static bool inside(const Canvas *c, Point p) {
    int winding = 0;
    for (int i = 0; i < c->dot_count; ++i) {
        Point a = dot_at(c, i), b = dot_at(c, i + 1);
        if ((a.y <= p.y) != (b.y <= p.y) && (cross(a, b, p) > 0) == (b.y > a.y))
            winding += b.y > a.y ? 1 : -1;
    }
    return winding != 0;
}

// Segments that only share an end do not cross.
static bool crosses(const Canvas *c, Point p, Point q) {
    for (int i = 0; i < c->dot_count; ++i) {
        Point a = dot_at(c, i), b = dot_at(c, i + 1);
        if (cross(a, b, p) * cross(a, b, q) < 0 && cross(p, q, a) * cross(p, q, b) < 0)
            return true;
    }
    return false;
}

static int near_dot(const Canvas *c, Point p) {
    int found = -1;
    double best = 7 / c->zoom;
    for (int i = 0; i < c->dot_count; ++i) {
        double d = hypot(p.x - c->dots[i].at.x, p.y - c->dots[i].at.y);
        if (d < best) {
            best = d;
            found = i;
        }
    }
    return found;
}

// Where a new dot lands on or beside an existing edge, or -1. The reach is
// zero to accept any edge the dot can stretch without tangling the shape.
static int near_edge(const Canvas *c, Point p, double reach) {
    int found = -1;
    double best = reach ? reach : INFINITY;
    for (int i = 0; i < c->dot_count; ++i) {
        Point a = dot_at(c, i), b = dot_at(c, i + 1);
        double dx = b.x - a.x, dy = b.y - a.y, len = hypot(dx, dy);
        double along = len ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / len : -1;
        double d = len ? fabs(cross(a, b, p)) / len : INFINITY;
        if (along <= 0 || along >= len || d >= best)
            continue;
        if (!reach && (d >= len || crosses(c, a, p) || crosses(c, p, b)))
            continue;
        best = d;
        found = i + 1;
    }
    return found;
}

// Dots normally follow one another. A dot that would tangle the shape, such
// as one beyond a finished side, stretches the nearest side instead.
static int slot(const Canvas *c, Point p) {
    int n = c->dot_count;
    if (n < 3)
        return n;
    int at = near_edge(c, p, 6 / c->zoom);
    if (at < 0 && (crosses(c, dot_at(c, n - 1), p) || crosses(c, p, dot_at(c, 0))))
        at = near_edge(c, p, 0);
    return at < 0 ? n : at;
}

static int add_dot(Canvas *c, Point p) {
    if (c->dot_count == MAX_DOTS) {
        board_message(c, "Too many dots");
        return -1;
    }
    int at = slot(c, p);
    memmove(c->dots + at + 1, c->dots + at, (c->dot_count - at) * sizeof(Dot));
    c->dots[at] = (Dot){p, ++c->dot_order};
    ++c->dot_count;
    return at;
}

static void remove_newest(Canvas *c) {
    int at = 0;
    for (int i = 1; i < c->dot_count; ++i)
        if (c->dots[i].order > c->dots[at].order)
            at = i;
    --c->dot_count;
    memmove(c->dots + at, c->dots + at + 1, (c->dot_count - at) * sizeof(Dot));
}

// Cairo encodes on one thread, which takes seconds for a large photo. Deflate
// strips in parallel and join them, each in an IDAT chunk of its own.
typedef struct {
    cairo_surface_t *image;
    int first, last;
    bool final, ok;
    Uint8 *out;
    size_t size, raw;
    uLong adler;
} Strip;

static void straight_row(const Uint32 *in, Uint8 *out, int w) {
    for (int x = 0; x < w; ++x, out += 4) {
        Uint32 p = in[x], a = p >> 24;
        Uint32 half = a / 2;
        out[0] = a ? ((p >> 16 & 255) * 255 + half) / a : 0;
        out[1] = a ? ((p >> 8 & 255) * 255 + half) / a : 0;
        out[2] = a ? ((p & 255) * 255 + half) / a : 0;
        out[3] = a;
    }
}

static int SDLCALL deflate_strip(void *user) {
    Strip *s = user;
    int w = cairo_image_surface_get_width(s->image), pitch = cairo_image_surface_get_stride(s->image);
    const Uint8 *pixels = cairo_image_surface_get_data(s->image);
    size_t n = (size_t)w * 4;
    s->raw = (n + 1) * (s->last - s->first);
    s->adler = adler32(0, NULL, 0);
    z_stream z = {0};
    if (deflateInit2(&z, 2, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return 0;
    size_t room = deflateBound(&z, s->raw) + 64;
    Uint8 *rows = SDL_calloc(4, n + 1);
    s->out = SDL_malloc(room);
    s->ok = rows && s->out;
    if (s->ok) {
        Uint8 *row = rows, *above = rows + n + 1, *sub = above + n + 1, *up = sub + n + 1;
        if (s->first)
            straight_row((const Uint32 *)(pixels + (size_t)(s->first - 1) * pitch), above + 1, w);
        sub[0] = 1;
        up[0] = 2;
        z.next_out = s->out;
        z.avail_out = (uInt)room;
        for (int y = s->first; y < s->last; ++y) {
            row[0] = 0;
            straight_row((const Uint32 *)(pixels + (size_t)y * pitch), row + 1, w);
            Uint64 plain = 0, left = 0, over = 0;
            for (size_t i = 1; i <= n; ++i) {
                sub[i] = row[i] - (i > 4 ? row[i - 4] : 0);
                up[i] = row[i] - above[i];
                plain += row[i] < 128 ? row[i] : 256 - row[i];
                left += sub[i] < 128 ? sub[i] : 256 - sub[i];
                over += up[i] < 128 ? up[i] : 256 - up[i];
            }
            Uint8 *best = over <= left && over <= plain ? up : left <= plain ? sub : row;
            z.next_in = best;
            z.avail_in = (uInt)(n + 1);
            s->adler = adler32(s->adler, best, (uInt)(n + 1));
            int flush = y + 1 < s->last ? Z_NO_FLUSH : s->final ? Z_FINISH : Z_SYNC_FLUSH;
            int status = deflate(&z, flush);
            s->ok &= status == (flush == Z_FINISH ? Z_STREAM_END : Z_OK) && !z.avail_in;
            Uint8 *swap = row;
            row = above;
            above = swap;
        }
        s->size = room - z.avail_out;
    }
    deflateEnd(&z);
    SDL_free(rows);
    return 0;
}

static Uint8 *put_word(Uint8 *out, Uint32 n) {
    for (int shift = 24; shift >= 0; shift -= 8)
        *out++ = n >> shift;
    return out;
}
static Uint8 *put_chunk(Uint8 *out, const char *name, const void *data, size_t size) {
    Uint8 *start = put_word(out, (Uint32)size);
    memcpy(start, name, 4);
    if (size)
        memcpy(start + 4, data, size);
    return put_word(start + 4 + size, (Uint32)crc32(0, start, (uInt)size + 4));
}

static void *encode(cairo_surface_t *image, size_t *size) {
    enum { MOST = 16 };
    int w = cairo_image_surface_get_width(image), h = cairo_image_surface_get_height(image);
    int count = SDL_min((int)((Sint64)w * h / 65536) + 1, SDL_min(SDL_GetNumLogicalCPUCores(), MOST));
    count = SDL_clamp(count, 1, h);
    Strip strips[MOST] = {0};
    SDL_Thread *threads[MOST] = {0};
    for (int i = 0; i < count; ++i) {
        strips[i] = (Strip){.image = image,
                            .first = (int)((Sint64)h * i / count),
                            .last = (int)((Sint64)h * (i + 1) / count),
                            .final = i + 1 == count};
        if (i + 1 < count)
            threads[i] = SDL_CreateThread(deflate_strip, "canvas-cut", strips + i);
        if (!threads[i])
            deflate_strip(strips + i);
    }
    bool ok = true;
    size_t total = 128;
    for (int i = 0; i < count; ++i) {
        if (threads[i])
            SDL_WaitThread(threads[i], NULL);
        ok &= strips[i].ok;
        total += strips[i].size + 12;
    }
    Uint8 *png = ok ? SDL_malloc(total) : NULL;
    if (png) {
        Uint8 *out = png, header[13] = {[8] = 8, [9] = 6}, check[4];
        put_word(put_word(header, w), h);
        memcpy(out, "\211PNG\r\n\032\n", 8);
        out = put_chunk(out + 8, "IHDR", header, sizeof header);
        out = put_chunk(out, "IDAT", "\x78\x01", 2);
        uLong adler = adler32(0, NULL, 0);
        for (int i = 0; i < count; ++i) {
            out = put_chunk(out, "IDAT", strips[i].out, strips[i].size);
            adler = adler32_combine(adler, strips[i].adler, (z_off_t)strips[i].raw);
        }
        put_word(check, (Uint32)adler);
        out = put_chunk(out, "IDAT", check, 4);
        out = put_chunk(out, "IEND", NULL, 0);
        *size = out - png;
    }
    for (int i = 0; i < count; ++i)
        SDL_free(strips[i].out);
    return png;
}

// Coverage of the shape over an image, limited to the pixels it can touch.
typedef struct {
    cairo_surface_t *surface;
    const Uint8 *data;
    int x, y, w, h, pitch;
} Mask;
// Inclusive pixel bounds. Empty when x1 < x0.
typedef struct {
    int x0, y0, x1, y1;
} Extent;

static inline Uint32 coverage(const Mask *m, const Uint8 *row, int x) {
    return row && x >= m->x && x < m->x + m->w ? row[x - m->x] : 0;
}
static const Uint8 *mask_row(const Mask *m, int y) {
    return y >= m->y && y < m->y + m->h ? m->data + (size_t)(y - m->y) * m->pitch : NULL;
}

static bool make_mask(const Canvas *c, const Shape *s, Mask *m) {
    int w = cairo_image_surface_get_width(s->data->image), h = cairo_image_surface_get_height(s->data->image);
    double sx = w / (s->b.x - s->a.x), sy = h / (s->b.y - s->a.y);
    double x0 = w, y0 = h, x1 = 0, y1 = 0;
    for (int i = 0; i < c->dot_count; ++i) {
        Point p = c->dots[i].at;
        x0 = fmin(x0, (p.x - s->a.x) * sx);
        x1 = fmax(x1, (p.x - s->a.x) * sx);
        y0 = fmin(y0, (p.y - s->a.y) * sy);
        y1 = fmax(y1, (p.y - s->a.y) * sy);
    }
    m->x = (int)floor(fmax(0, x0));
    m->y = (int)floor(fmax(0, y0));
    m->w = (int)ceil(fmin(w, x1)) - m->x;
    m->h = (int)ceil(fmin(h, y1)) - m->y;
    if (m->w <= 0 || m->h <= 0)
        return false;
    m->surface = cairo_image_surface_create(CAIRO_FORMAT_A8, m->w, m->h);
    cairo_t *cr = cairo_create(m->surface);
    for (int i = 0; i < c->dot_count; ++i) {
        // Stay inside Cairo's fixed-point range for images far below a pixel.
        Point p = c->dots[i].at;
        cairo_line_to(cr, SDL_clamp((p.x - s->a.x) * sx - m->x, -4e6, 4e6),
                      SDL_clamp((p.y - s->a.y) * sy - m->y, -4e6, 4e6));
    }
    cairo_fill(cr);
    bool ok = !cairo_status(cr);
    cairo_destroy(cr);
    cairo_surface_flush(m->surface);
    m->data = cairo_image_surface_get_data(m->surface);
    m->pitch = cairo_image_surface_get_stride(m->surface);
    return ok && m->data;
}

static void include(Extent *e, int x, int y) {
    e->x0 = SDL_min(e->x0, x);
    e->x1 = SDL_max(e->x1, x);
    e->y0 = SDL_min(e->y0, y);
    e->y1 = SDL_max(e->y1, y);
}

// Copy one side of the cut, trimmed to what is visible. The inside has smooth
// edges. The outside keeps partly covered pixels whole, so that the two parts
// look exactly like the original until one of them moves.
static bool extract(const Shape *s, const Mask *m, Extent e, bool piece, Shape *out) {
    int w = e.x1 - e.x0 + 1, h = e.y1 - e.y0 + 1;
    cairo_surface_t *source = s->data->image;
    int from_pitch = cairo_image_surface_get_stride(source);
    const Uint8 *from = cairo_image_surface_get_data(source);
    Uint32 solid = cairo_image_surface_get_format(source) == CAIRO_FORMAT_RGB24 ? OPAQUE : 0;
    cairo_surface_t *image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    Uint8 *to = cairo_image_surface_get_data(image);
    int pitch = cairo_image_surface_get_stride(image);
    Payload *d = to ? SDL_calloc(1, sizeof(Payload)) : NULL;
    if (!d) {
        cairo_surface_destroy(image);
        return false;
    }
    for (int y = 0; y < h; ++y) {
        const Uint32 *in = (const Uint32 *)(from + (size_t)(y + e.y0) * from_pitch) + e.x0;
        Uint32 *pixels = (Uint32 *)(to + (size_t)y * pitch);
        const Uint8 *row = mask_row(m, y + e.y0);
        for (int x = 0; x < w; ++x) {
            Uint32 p = in[x] | solid, k = coverage(m, row, x + e.x0);
            if (!piece)
                pixels[x] = k == 255 ? 0 : p;
            else if (k == 255)
                pixels[x] = p;
            else if (k) {
                Uint32 q = 0;
                for (int shift = 0; shift < 32; shift += 8)
                    q |= ((p >> shift & 255) * k + 127) / 255 << shift;
                pixels[x] = q;
            }
        }
    }
    cairo_surface_mark_dirty(image);
    *d = (Payload){.refs = 1, .image = image};
    d->png = encode(image, &d->bytes);
    double sx = (s->b.x - s->a.x) / cairo_image_surface_get_width(source);
    double sy = (s->b.y - s->a.y) / cairo_image_surface_get_height(source);
    *out = *s;
    out->data = d;
    out->a = (Point){s->a.x + e.x0 * sx, s->a.y + e.y0 * sy};
    out->b = (Point){s->a.x + (e.x1 + 1) * sx, s->a.y + (e.y1 + 1) * sy};
    if (d->png)
        return true;
    board_release(out);
    return false;
}

typedef enum { OUTSIDE, WHOLE, SPLIT, FAILED } Part;

static Part split_photo(const Canvas *c, const Shape *s, Shape *rest, Shape *piece) {
    Mask m = {0};
    if (!make_mask(c, s, &m)) {
        cairo_surface_destroy(m.surface);
        return m.surface ? FAILED : OUTSIDE;
    }
    cairo_surface_t *image = s->data->image;
    int w = cairo_image_surface_get_width(image), h = cairo_image_surface_get_height(image);
    int pitch = cairo_image_surface_get_stride(image);
    const Uint8 *pixels = cairo_image_surface_get_data(image);
    Uint32 solid = cairo_image_surface_get_format(image) == CAIRO_FORMAT_RGB24 ? OPAQUE : 0;
    Extent in = {w, h, -1, -1}, out = in;
    for (int y = 0; y < h; ++y) {
        const Uint32 *p = (const Uint32 *)(pixels + (size_t)y * pitch);
        const Uint8 *row = mask_row(&m, y);
        for (int x = 0; x < w; ++x) {
            if (!((p[x] | solid) >> 24))
                continue;
            Uint32 k = coverage(&m, row, x);
            if (k)
                include(&in, x, y);
            if (k < 255)
                include(&out, x, y);
        }
    }
    Part part = in.x1 < 0 ? OUTSIDE : out.x1 < 0 ? WHOLE : SPLIT;
    if (part == SPLIT) {
        if (!extract(s, &m, in, true, piece))
            part = FAILED;
        else if (rest && !extract(s, &m, out, false, rest)) {
            board_release(piece);
            part = FAILED;
        }
    }
    cairo_surface_destroy(m.surface);
    return part;
}

// Vector objects stay in one piece, so take only those wholly inside.
static bool contains(const Canvas *c, const Shape *s) {
    enum { ROUND = 32 };
    Box b = shape_box(s);
    bool line = s->kind == SEGMENT || s->kind == ARROW;
    unsigned n = s->kind == PEN ? s->data->count : line ? 2 : s->kind == OVAL ? ROUND + 1 : 5;
    Point last = {0};
    for (unsigned i = 0; i < n; ++i) {
        Point p;
        if (s->kind == PEN)
            p = ink_point(s, i);
        else if (line)
            p = i ? s->b : s->a;
        else if (s->kind == OVAL) {
            double angle = 2 * SDL_PI_D * i / ROUND;
            p = (Point){b.x + b.w * (.5 + .5 * cos(angle)), b.y + b.h * (.5 + .5 * sin(angle))};
        } else
            p = (Point){b.x + (i % 4 == 1 || i % 4 == 2 ? b.w : 0), b.y + (i % 4 >= 2 ? b.h : 0)};
        if (!inside(c, p) || (i && crosses(c, last, p)))
            return false;
        last = p;
    }
    return true;
}

// Split what the shape covers and pick the parts inside. The document stays
// untouched when copying. Returns false when there is nothing to take.
static bool cut(Canvas *c, bool copy) {
    if (c->dot_count < 3) {
        board_message(c, "Place at least three dots");
        return false;
    }
    Point lo = c->dots[0].at, hi = lo;
    for (int i = 1; i < c->dot_count; ++i) {
        Point p = c->dots[i].at;
        lo = (Point){fmin(lo.x, p.x), fmin(lo.y, p.y)};
        hi = (Point){fmax(hi.x, p.x), fmax(hi.y, p.y)};
    }
    int *found = SDL_malloc(SDL_max(1, c->count) * sizeof(int));
    int near = 0, photos = 0;
    for (int i = 0; found && i < c->count; ++i) {
        Box b = shape_box(c->items + i);
        bool photo = c->items[i].kind == PHOTO;
        if (photo ? b.x < hi.x && b.x + b.w > lo.x && b.y < hi.y && b.y + b.h > lo.y
                  : b.x >= lo.x && b.x + b.w <= hi.x && b.y >= lo.y && b.y + b.h <= hi.y) {
            found[near++] = i;
            photos += photo;
        }
    }
    EditEntry *rest = SDL_calloc(photos + 1, sizeof(EditEntry));
    EditEntry *pieces = SDL_calloc(photos + 1, sizeof(EditEntry));
    Shape *taken = SDL_malloc((near + 1) * sizeof(Shape));
    bool ok = found && rest && pieces && taken;
    int count = 0, splits = 0;
    for (int i = 0; ok && i < near; ++i) {
        int at = found[i];
        const Shape *s = c->items + at;
        Shape *piece = &pieces[splits].alternate;
        Part part = s->kind == PHOTO ? split_photo(c, s, copy ? NULL : &rest[splits].alternate, piece)
                    : contains(c, s) ? WHOLE
                                     : OUTSIDE;
        ok = part != FAILED;
        if (part != WHOLE && part != SPLIT)
            continue;
        taken[count] = part == SPLIT ? *piece : *s;
        // Each earlier split adds one object below this one.
        if (part == SPLIT) {
            rest[splits].at = at;
            pieces[splits].at = at + splits + 1;
            found[count++] = at + ++splits;
        } else
            found[count++] = at + splits;
    }
    if (!ok)
        board_message(c, "Out of memory");
    else if (!count)
        board_message(c, "Nothing inside the dots");
    ok = ok && count;
    if (ok && copy) {
        Canvas *board = canvas_new();
        ok = board && board_insert(board, taken, count) && board_copy(board);
        canvas_free(board);
        board_message(c, ok ? "Copied selection" : "Could not copy selection");
    } else if (ok) {
        c->tool = SELECT;
        if (splits) {
            // This takes ownership of both lists.
            ok = board_split(c, rest, pieces, splits);
            rest = pieces = NULL;
            splits = 0;
        }
        if (ok) {
            c->picked = count;
            memcpy(c->picks, found, count * sizeof(int));
            board_refresh_selection(c);
        } else
            c->tool = CUT;
    }
    for (int i = 0; i < splits; ++i) {
        board_release(&rest[i].alternate);
        board_release(&pieces[i].alternate);
    }
    SDL_free(rest);
    SDL_free(pieces);
    SDL_free(taken);
    SDL_free(found);
    return ok;
}

void board_plot_down(Canvas *c, Point w) {
    c->start = c->aim = w;
    c->pulled = false;
    c->dot = near_dot(c, w);
    // Wait for a press inside to become either a click or a drag.
    if (c->dot < 0 && (c->dot_count < 3 || !inside(c, w) || near_edge(c, w, 6 / c->zoom) >= 0)) {
        c->dot = add_dot(c, w);
        if (c->dot < 0)
            return;
    }
    c->action = PLOT;
}

void board_plot_drag(Canvas *c, Point w) {
    c->aim = w;
    if (!c->pulled && hypot(w.x - c->start.x, w.y - c->start.y) * c->zoom < 4)
        return;
    c->pulled = true;
    if (c->dot >= 0) {
        c->dots[c->dot].at = w;
        return;
    }
    c->action = IDLE;
    if (!cut(c, false))
        return;
    // Carry on as an ordinary move from where the pointer went down.
    c->action = MOVE;
    c->ratio = 1;
    c->free_resize = false;
    c->end = c->start;
    board_prepare_transform(c);
    c->redraw = c->draft_dirty = true;
    board_select_drag(c, w, false);
}

void board_plot_up(Canvas *c) {
    c->action = IDLE;
    if (c->pulled)
        return;
    if (c->dot < 0)
        add_dot(c, c->start);
    else if (!c->dot && c->dot_count >= 3) {
        cut(c, false);
        c->cut = false;
    }
}

bool board_plot_key(Canvas *c, const char *k) {
    if (c->tool != CUT || !c->dot_count)
        return false;
    bool remove = !strcmp(k, "Delete") || !strcmp(k, "Ctrl+Delete");
    bool take = !strcmp(k, "Ctrl+X"), twin = !strcmp(k, "Ctrl+D");
    if (!strcmp(k, "Escape"))
        c->dot_count = 0;
    else if (!strcmp(k, "Backspace") || !strcmp(k, "Ctrl+Z"))
        remove_newest(c);
    else if (!strcmp(k, "Ctrl+C"))
        cut(c, true);
    else if (remove || take || twin || !strcmp(k, "Enter")) {
        if (cut(c, false)) {
            if (take && !board_copy(c))
                board_message(c, "Could not copy selection");
            else if (remove || take)
                board_edit_picked(c, REMOVE_PICKED);
            else if (twin)
                board_edit_picked(c, DUPLICATE_PICKED);
        }
        c->cut = false;
    } else
        return false;
    return true;
}

bool board_plot_over(const Canvas *c, Point w) {
    return near_dot(c, w) >= 0;
}

// Trim to the view first. Coordinates can be enormous when zoomed in.
static void edge(const Canvas *c, Rect b, Point p, Point q, Uint8 alpha) {
    View v = viewport(c);
    p = project(v, p);
    q = project(v, q);
    double dx = q.x - p.x, dy = q.y - p.y, from = 0, to = 1;
    double toward[] = {-dx, dx, -dy, dy}, room[] = {p.x + 4, b.w + 4 - p.x, p.y + 4, b.h + 4 - p.y};
    for (int i = 0; i < 4; ++i) {
        if (toward[i] < 0)
            from = fmax(from, room[i] / toward[i]);
        else if (toward[i] > 0)
            to = fmin(to, room[i] / toward[i]);
        else if (room[i] < 0)
            return;
    }
    if (from >= to)
        return;
    double x0 = b.x + p.x + dx * from, y0 = b.y + p.y + dy * from;
    double x1 = b.x + p.x + dx * to, y1 = b.y + p.y + dy * to;
    // A dark companion keeps the line visible on bright images.
    int side = fabs(dx) > fabs(dy) ? 0 : 1;
    SDL_SetRenderDrawColor(renderer, 23, 27, 43, alpha);
    SDL_RenderLine(renderer, x0 + side, y0 + 1 - side, x1 + side, y1 + 1 - side);
    SDL_SetRenderDrawColor(renderer, 139, 180, 255, alpha);
    SDL_RenderLine(renderer, x0, y0, x1, y1);
}

void board_plot_draw(const Canvas *c, Rect b) {
    int n = c->dot_count;
    if (c->tool != CUT || !n)
        return;
    // Show the sides that a click would add, in place of the one it replaces.
    int next = -1;
    if (c->action == IDLE && c->aiming && !c->space && near_dot(c, c->aim) < 0)
        next = slot(c, c->aim);
    for (int i = 0; i < n; ++i)
        if (i + 1 < n || n > 2)
            edge(c, b, dot_at(c, i), dot_at(c, i + 1), next == i + 1 ? 70 : 255);
    if (next >= 0) {
        edge(c, b, dot_at(c, next - 1), c->aim, 160);
        if (n > 1)
            edge(c, b, c->aim, dot_at(c, next), 160);
    }
    int hot = c->action == PLOT ? c->dot : c->aiming ? near_dot(c, c->aim) : -1;
    for (int i = 0; i < n; ++i) {
        Point p = project(viewport(c), c->dots[i].at);
        if (p.x < -8 || p.y < -8 || p.x > b.w + 8 || p.y > b.h + 8)
            continue;
        // The first dot is larger, as clicking it finishes the cut.
        int r = (i ? 2 : 4) + (i == hot);
        int x = b.x + (int)round(p.x), y = b.y + (int)round(p.y);
        host_fill(&(Rect){x - r - 1, y - r - 1, 2 * r + 3, 2 * r + 3}, 0x171b2b);
        host_fill(&(Rect){x - r, y - r, 2 * r + 1, 2 * r + 1}, i == hot ? 0xe9edf9 : 0x8bb4ff);
    }
}
