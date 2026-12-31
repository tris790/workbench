#include "internal.h"
#include "ui/bridge.h"
#include <pango/pangocairo.h>

static void color(cairo_t *cr, Uint32 rgb, double opacity) {
    cairo_set_source_rgba(cr, (rgb >> 16) / 255., ((rgb >> 8) & 255) / 255., (rgb & 255) / 255., opacity);
}

// Shape a label just once. Cached outlines, unlike scaled font textures,
// stay sharp as the camera moves, including when exported on a worker.
void board_label(Payload *d, bool center) {
    cairo_surface_t *surface = cairo_recording_surface_create(CAIRO_CONTENT_ALPHA, NULL);
    cairo_t *cr = cairo_create(surface);
    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *font = pango_font_description_from_string("Sans Semi-Bold 20px");
    pango_layout_set_font_description(layout, font);
    if (center)
        pango_layout_set_alignment(layout, PANGO_ALIGN_CENTER);
    pango_layout_set_text(layout, d->text, -1);
    int w, h;
    pango_layout_get_pixel_size(layout, &w, &h);
    d->bounds = (Box){0, 0, SDL_max(w, 1), SDL_max(h, 1)};
    PangoRectangle caret;
    pango_layout_get_cursor_pos(layout, (int)strlen(d->text), &caret, NULL);
    d->caret = (Box){(double)caret.x / PANGO_SCALE, (double)caret.y / PANGO_SCALE, 1,
                     (double)caret.height / PANGO_SCALE};
    pango_cairo_layout_path(cr, layout);
    if (d->path)
        cairo_path_destroy(d->path);
    d->path = cairo_copy_path(cr);
    pango_font_description_free(font);
    g_object_unref(layout);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
}

// Use the same placement for the cached glyphs, selection and input caret.
// The natural text size stays fixed in board space and shrinks to fit.
static Box label_rect(const Shape *s, View v) {
    Point a = project(v, s->a), b = project(v, s->b);
    if (s->kind == LABEL)
        return (Box){a.x, a.y, b.x - a.x, b.y - a.y};
    Box bounds = s->data->bounds;
    bool oval = s->kind == OVAL;
    double w = fmax(0, fabs(b.x - a.x) - s->weight * v.zoom) * (oval ? .78 : .88);
    double h = fmax(0, fabs(b.y - a.y) - s->weight * v.zoom) * (oval ? .58 : .8);
    double factor = fmin(s->label_scale * v.zoom, fmin(w / bounds.w, h / bounds.h));
    w = bounds.w * factor;
    h = bounds.h * factor;
    return (Box){(a.x + b.x - w) * .5, (a.y + b.y - h) * .5, w, h};
}

static double padding(const Shape *s) {
    if (s->kind == PHOTO)
        return 0;
    if (s->kind == LABEL)
        return s->weight * 2;
    return (s->kind == ARROW ? 5.5 : .5) * s->weight;
}

Box board_bounds(const Canvas *c) {
    if (!c->count)
        return (Box){0};
    Point lo = {INFINITY, INFINITY}, hi = {-INFINITY, -INFINITY};
    for (int i = 0; i < c->count; ++i) {
        Shape *s = c->items + i;
        Box b = shape_box(s);
        double pad = padding(s);
        lo.x = fmin(lo.x, b.x - pad);
        lo.y = fmin(lo.y, b.y - pad);
        hi.x = fmax(hi.x, b.x + b.w + pad);
        hi.y = fmax(hi.y, b.y + b.h + pad);
    }
    return (Box){lo.x, lo.y, fmax(hi.x - lo.x, 1e-12), fmax(hi.y - lo.y, 1e-12)};
}

// Shown behind transparent boards and in their opaque exports.
enum { BACKDROP = 0x191b29 };

static void background(cairo_t *cr, View v, bool grid, Uint32 paper) {
    Uint32 rgb = paper ? paper & 0xffffff : BACKDROP;
    color(cr, rgb, 1);
    cairo_paint(cr);
    if (!grid)
        return;
    double step = 24 * exp2(log2(v.zoom) - floor(log2(v.zoom)));
    double x = fmod(v.width * .5 - fmod(v.center.x, step / v.zoom) * v.zoom, step);
    double y = fmod(v.height * .5 - fmod(v.center.y, step / v.zoom) * v.zoom, step);
    // Keep the dots visible but quiet on any background.
    double light = (.3 * (rgb >> 16) + .59 * (rgb >> 8 & 255) + .11 * (rgb & 255)) / 255;
    if (!paper)
        color(cr, 0x414760, .82);
    else
        color(cr, light > .5 ? 0 : 0xffffff, .2);
    for (double j = y; j < v.height; j += step)
        for (double i = x; i < v.width; i += step)
            cairo_rectangle(cr, round(i) - .5, round(j) - .5, 1.5, 1.5);
    cairo_fill(cr);
}

// Cairo paths use fixed-point device coordinates. Subdivide curves that
// straddle the visible region before emitting them at extreme magnification.
// Preserve winding at clipped edges so fills remain solid at any zoom.
typedef struct {
    cairo_t *cr;
    double clip;
    Point last;
    double radius;
    Point center;
    double reach;
    bool covered;
    unsigned subdivisions;
} Path;

// A stroke wider than the viewport can exceed Cairo's fixed-point range.
// Intersect its strip and round caps with the viewport in doubles first.
// This keeps a pen mark solid even billions of pixels from its centerline.
static void cover(Path *p) {
    cairo_paint(p->cr);
    p->covered = true;
}

static void cap(Path *p, Point a) {
    double r = p->radius, k = p->reach;
    double x = a.x - p->center.x, y = a.y - p->center.y, d = hypot(x, y);
    if (p->covered || d > r + k)
        return;
    if (d + k < r) {
        cover(p);
        return;
    }
    cairo_t *cr = p->cr;
    if (r < 2 * k || r < 32768) {
        cairo_arc(cr, a.x, a.y, r, 0, 2 * G_PI);
        cairo_fill(cr);
        return;
    }
    // Only a small arc of the circle intersects the screen. Approximate
    // that arc to subpixel accuracy in a local tangent frame.
    cairo_save(cr);
    cairo_translate(cr, p->center.x, p->center.y);
    cairo_rotate(cr, atan2(y, x));
    cairo_move_to(cr, k, -k);
    int n = SDL_max(1, (int)ceil(4 * k / sqrt(r)));
    for (int i = 0; i <= n; ++i) {
        double t = k * (2. * i / n - 1);
        cairo_line_to(cr, d - sqrt(r * r - t * t), t);
    }
    cairo_line_to(cr, k, k);
    cairo_fill(cr);
    cairo_restore(cr);
}

static void wide_line(Path *p, Point a, Point b) {
    if (p->covered)
        return;
    double dx = b.x - a.x, dy = b.y - a.y, len = hypot(dx, dy), k = p->reach;
    if (len > 0) {
        dx /= len;
        dy /= len;
        double x = a.x - p->center.x, y = a.y - p->center.y;
        double along = x * dx + y * dy, across = y * dx - x * dy;
        double x0 = fmax(-k, along), x1 = fmin(k, along + len);
        double y0 = fmax(-k, across - p->radius), y1 = fmin(k, across + p->radius);
        if (x0 < x1 && y0 < y1) {
            if (x0 == -k && x1 == k && y0 == -k && y1 == k) {
                cover(p);
                return;
            }
            cairo_t *cr = p->cr;
            cairo_save(cr);
            cairo_translate(cr, p->center.x, p->center.y);
            cairo_rotate(cr, atan2(dy, dx));
            cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
            cairo_fill(cr);
            cairo_restore(cr);
        }
    }
    cap(p, a);
    if (len)
        cap(p, b);
}

static Point clipped(Path *path, Point p) {
    return (Point){SDL_clamp(p.x, -path->clip, path->clip), SDL_clamp(p.y, -path->clip, path->clip)};
}
static void move(Path *path, Point p) {
    path->last = p;
    if (path->radius)
        return;
    p = clipped(path, p);
    cairo_move_to(path->cr, p.x, p.y);
}
static Point mid(Point p, Point q) {
    return (Point){(p.x + q.x) * .5, (p.y + q.y) * .5};
}
static void curve(Path *path, Point b, Point c, Point d, int depth) {
    Point a = path->last;
    double k = path->clip;
    double x0 = fmin(fmin(a.x, b.x), fmin(c.x, d.x)), x1 = fmax(fmax(a.x, b.x), fmax(c.x, d.x));
    double y0 = fmin(fmin(a.y, b.y), fmin(c.y, d.y)), y1 = fmax(fmax(a.y, b.y), fmax(c.y, d.y));
    if (path->radius) {
        if (path->covered)
            return;
        double r = path->radius, reach = path->reach;
        double x = path->center.x, y = path->center.y;
        double near = hypot(fmax(0, fmax(x0 - x, x - x1)), fmax(0, fmax(y0 - y, y - y1)));
        double far = hypot(fmax(x1 - x, x - x0), fmax(y1 - y, y - y0));
        if (far + reach < r)
            cover(path);
        else if (near <= r + reach) {
            double error = fmax(hypot(2 * a.x / 3 + d.x / 3 - b.x, 2 * a.y / 3 + d.y / 3 - b.y),
                                hypot(a.x / 3 + 2 * d.x / 3 - c.x, a.y / 3 + 2 * d.y / 3 - c.y));
            if (depth >= 40 || error < .125 || ++path->subdivisions > 8192)
                wide_line(path, a, d);
            else {
                Point ab = mid(a, b), bc = mid(b, c), cd = mid(c, d);
                Point l = mid(ab, bc), r = mid(bc, cd);
                curve(path, ab, l, mid(l, r), depth + 1);
                curve(path, r, cd, d, depth + 1);
            }
        }
    } else if (x0 > k || x1 < -k || y0 > k || y1 < -k) {
        Point p = clipped(path, d);
        cairo_line_to(path->cr, p.x, p.y);
    } else if (x0 >= -k && x1 <= k && y0 >= -k && y1 <= k)
        cairo_curve_to(path->cr, b.x, b.y, c.x, c.y, d.x, d.y);
    else if (depth >= 48 || (x1 - x0 < 1 && y1 - y0 < 1)) {
        Point p = clipped(path, d);
        cairo_line_to(path->cr, p.x, p.y);
    } else {
        Point ab = mid(a, b), bc = mid(b, c), cd = mid(c, d);
        Point l = mid(ab, bc), r = mid(bc, cd);
        curve(path, ab, l, mid(l, r), depth + 1);
        curve(path, r, cd, d, depth + 1);
    }
    path->last = d;
}
static void line(Path *path, Point p) {
    Point a = path->last;
    double k = path->clip;
    if (path->radius) {
        wide_line(path, a, p);
        path->last = p;
        return;
    }
    if (fabs(a.x) <= k && fabs(a.y) <= k && fabs(p.x) <= k && fabs(p.y) <= k) {
        cairo_line_to(path->cr, p.x, p.y);
        path->last = p;
    } else
        curve(path, a, p, p, 0);
}

static void outline(Path *path, const Shape *s, Point a, Point b) {
    cairo_path_t *glyphs = s->data->path;
    double sx = (b.x - a.x) / s->data->bounds.w, sy = (b.y - a.y) / s->data->bounds.h;
    if (!glyphs || sx <= 0 || sy <= 0)
        return;
    if (fabs(a.x) + fabs(a.y) + fabs(b.x) + fabs(b.y) < path->clip) {
        cairo_save(path->cr);
        cairo_translate(path->cr, a.x, a.y);
        cairo_scale(path->cr, sx, sy);
        cairo_append_path(path->cr, glyphs);
        cairo_restore(path->cr);
    } else {
        Point first = {0};
        for (int i = 0; i < glyphs->num_data;) {
            cairo_path_data_t *op = glyphs->data + i;
            Point p[3];
            for (int j = 1; j < op->header.length; ++j)
                p[j - 1] = (Point){a.x + op[j].point.x * sx, a.y + op[j].point.y * sy};
            switch (op->header.type) {
            case CAIRO_PATH_MOVE_TO:
                first = p[0];
                move(path, p[0]);
                break;
            case CAIRO_PATH_LINE_TO:
                line(path, p[0]);
                break;
            case CAIRO_PATH_CURVE_TO:
                curve(path, p[0], p[1], p[2], 0);
                break;
            case CAIRO_PATH_CLOSE_PATH:
                line(path, first);
                cairo_close_path(path->cr);
                break;
            }
            i += op->header.length;
        }
    }
    cairo_fill(path->cr);
}

static void ellipse(Path *path, Point a, Point b) {
    Point m = mid(a, b);
    double sx = .552284749831 * (b.x - m.x), sy = .552284749831 * (b.y - m.y);
    move(path, (Point){a.x, m.y});
    curve(path, (Point){a.x, m.y - sy}, (Point){m.x - sx, a.y}, (Point){m.x, a.y}, 0);
    curve(path, (Point){m.x + sx, a.y}, (Point){b.x, m.y - sy}, (Point){b.x, m.y}, 0);
    curve(path, (Point){b.x, m.y + sy}, (Point){m.x + sx, b.y}, (Point){m.x, b.y}, 0);
    curve(path, (Point){m.x - sx, b.y}, (Point){a.x, m.y + sy}, (Point){a.x, m.y}, 0);
    cairo_close_path(path->cr);
}

static void photo(cairo_t *cr, const Shape *s, Point a, Point b, double opacity) {
    cairo_surface_t *image = s->data->image;
    double w = b.x - a.x, h = b.y - a.y;
    if (w < .25 || h < .25)
        return;
    double sx = cairo_image_surface_get_width(image) / w, sy = cairo_image_surface_get_height(image) / h;
    // The PNG worker and renderer can use the same immutable pixel storage.
    // Give each Cairo context its own surface (and mutable sampling cache).
    cairo_surface_t *source = cairo_image_surface_create_for_data(
        cairo_image_surface_get_data(image), cairo_image_surface_get_format(image),
        cairo_image_surface_get_width(image), cairo_image_surface_get_height(image),
        cairo_image_surface_get_stride(image));
    cairo_pattern_t *pattern = cairo_pattern_create_for_surface(source);
    cairo_surface_destroy(source);
    cairo_matrix_t m;
    cairo_matrix_init(&m, sx, 0, 0, sy, -a.x * sx, -a.y * sy);
    cairo_pattern_set_matrix(pattern, &m);
    cairo_pattern_set_filter(pattern, CAIRO_FILTER_BILINEAR);
    cairo_pattern_set_extend(pattern, CAIRO_EXTEND_PAD);
    cairo_set_source(cr, pattern);
    cairo_pattern_destroy(pattern);
    double x = fmax(a.x, -1), y = fmax(a.y, -1);
    cairo_rectangle(cr, x, y, fmin(b.x, 50000) - x, fmin(b.y, 50000) - y);
    if (opacity == 1) {
        cairo_fill(cr);
        return;
    }
    cairo_save(cr);
    cairo_clip(cr);
    cairo_paint_with_alpha(cr, opacity);
    cairo_restore(cr);
}

// Strokes beyond this width are composed from several fills.
enum { WIDE_STROKE = 8192 };

static void draw_shape(cairo_t *cr, View v, const Shape *s, double opacity) {
    Point a = project(v, s->a), b = project(v, s->b);
    double width = fmax(s->weight * v.zoom, .65);
    Path path = {.cr = cr,
                 .clip = 65536,
                 .center = {v.width * .5, v.height * .5},
                 .reach = hypot(v.width, v.height) * .5 + 2};
    color(cr, s->color, opacity);
    if (s->kind == PHOTO) {
        photo(cr, s, a, b, opacity);
        return;
    }
    if (s->kind == LABEL) {
        outline(&path, s, a, b);
        return;
    }
    if (width > WIDE_STROKE)
        path.radius = width * .5;
    else
        cairo_set_line_width(cr, width);
    if (label_container(s)) {
        if (!path.radius || s->filled) {
            Path fill = path;
            fill.radius = 0;
            if (s->kind == BOX) {
                Point lo = clipped(&fill, a), hi = clipped(&fill, b);
                cairo_rectangle(cr, lo.x, lo.y, hi.x - lo.x, hi.y - lo.y);
            } else
                ellipse(&fill, a, b);
            if (s->filled) {
                color(cr, s->color, .27 * opacity);
                if (path.radius)
                    cairo_fill(cr);
                else
                    cairo_fill_preserve(cr);
                color(cr, s->color, opacity);
            }
        }
        if (path.radius) {
            if (s->kind == OVAL)
                ellipse(&path, a, b);
            else {
                Point u = {a.x, b.y}, w = {b.x, a.y};
                wide_line(&path, a, u);
                wide_line(&path, u, b);
                wide_line(&path, b, w);
                wide_line(&path, w, a);
            }
        }
    } else if (s->kind == PEN) {
        Point previous = project(v, ink_point(s, 0));
        move(&path, previous);
        for (unsigned i = 1; i < s->data->count && !path.covered; ++i) {
            Point p = project(v, ink_point(s, i));
            Point end = mid(previous, p);
            Point start = path.last;
            if (fabs(end.x - start.x) + fabs(end.y - start.y) < .25 && i + 1 < s->data->count)
                continue;
            curve(&path, (Point){(start.x + 2 * previous.x) / 3, (start.y + 2 * previous.y) / 3},
                  (Point){(end.x + 2 * previous.x) / 3, (end.y + 2 * previous.y) / 3}, end, 0);
            previous = p;
        }
        line(&path, previous);
    } else {
        move(&path, a);
        line(&path, b);
        if (s->kind == ARROW) {
            double dx = b.x - a.x, dy = b.y - a.y, len = hypot(dx, dy);
            if (len) {
                double r = fmin(width * 4.5, len * .4) / len;
                for (int i = -1; i <= 1; i += 2) {
                    move(&path, b);
                    line(&path, (Point){b.x - r * (dx + i * dy * .55), b.y - r * (dy - i * dx * .55)});
                }
            }
        }
    }
    cairo_stroke(cr);
    if (label_container(s) && s->data && s->data->bytes) {
        Box text = label_rect(s, v);
        if (text.w < .25 || text.h < .25)
            return;
        color(cr, text_color(s), opacity);
        Path glyphs = {.cr = cr, .clip = path.clip};
        outline(&glyphs, s, (Point){text.x, text.y}, (Point){text.x + text.w, text.y + text.h});
    }
}

static void shape(cairo_t *cr, View v, const Shape *s) {
    Point a = project(v, s->a), b = project(v, s->b);
    double pad = padding(s) * v.zoom + 2;
    double x0 = fmin(a.x, b.x) - pad, x1 = fmax(a.x, b.x) + pad;
    double y0 = fmin(a.y, b.y) - pad, y1 = fmax(a.y, b.y) + pad;
    if (x1 < 0 || y1 < 0 || x0 > v.width || y0 > v.height)
        return;
    double opacity = 1 - s->clear / 100.;
    bool layered = s->kind != PHOTO && s->kind != LABEL &&
                   ((label_container(s) && (s->filled || s->data)) || s->weight * v.zoom > WIDE_STROKE);
    if (!s->clear || !layered) {
        draw_shape(cr, v, s, opacity);
        return;
    }
    // Fade overlapping fills, outlines and text as one object. The clip
    // keeps the intermediate layer no larger than its visible part.
    x0 = fmax(-2, floor(x0));
    y0 = fmax(-2, floor(y0));
    x1 = fmin(v.width + 2, ceil(x1));
    y1 = fmin(v.height + 2, ceil(y1));
    cairo_save(cr);
    cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
    cairo_clip(cr);
    cairo_push_group(cr);
    draw_shape(cr, v, s, 1);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, opacity);
    cairo_restore(cr);
}

typedef enum { GRID, PLAIN, TRANSPARENT } Backdrop;

static bool render(Canvas *c, cairo_surface_t *image, View v, double density, Backdrop backdrop) {
    cairo_t *cr = cairo_create(image);
    cairo_scale(cr, density, density);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    if (backdrop != TRANSPARENT)
        background(cr, v, backdrop == GRID, c->paper);
    int skip = 0;
    for (int i = 0; i < c->count; ++i) {
        if (transforming(c) && skip < c->moving && moving_items(c)[skip] == i) {
            ++skip;
            continue;
        }
        if (c->replacing != i)
            shape(cr, v, c->items + i);
    }
    bool ok = !cairo_status(cr);
    cairo_destroy(cr);
    cairo_surface_flush(image);
    return ok;
}

static View content_view(const Canvas *c, int limit) {
    if (!c->count)
        return (View){1024, 640, 1, {0}};
    Box b = board_bounds(c);
    double edge = fmax(b.w, b.h);
    double z = SDL_clamp(2 * edge, 1024., limit - 64.) / edge;
    return (View){SDL_min(limit, (int)ceil(b.w * z) + 64),
                  SDL_min(limit, (int)ceil(b.h * z) + 64),
                  z,
                  {b.x + b.w * .5, b.y + b.h * .5}};
}

void *board_png(Canvas *c, int limit, bool transparent, size_t *size) {
    *size = 0;
    board_finish(c);
    if (!c->count) {
        SDL_SetError("Draw something before exporting");
        return NULL;
    }
    View v = content_view(c, limit);
    // A new surface starts fully transparent.
    cairo_surface_t *image =
        cairo_image_surface_create(transparent ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, v.width, v.height);
    void *png = NULL;
    if (render(c, image, v, 1, transparent ? TRANSPARENT : PLAIN))
        png = board_encode(image, size);
    else
        SDL_SetError("Could not render canvas");
    cairo_surface_destroy(image);
    return png;
}
void *canvas_png(Canvas *c, bool transparent, size_t *size) {
    return board_png(c, 4160, transparent, size);
}

SDL_Surface *canvas_preview(const void *data, size_t size) {
    Canvas *c = canvas_new();
    if (!c)
        return NULL;
    SDL_Surface *bitmap = NULL;
    if (canvas_load(c, data, size)) {
        View v = content_view(c, 1600);
        bitmap = SDL_CreateSurface(v.width, v.height, SDL_PIXELFORMAT_ARGB8888);
        if (bitmap) {
            cairo_surface_t *image = cairo_image_surface_create_for_data(bitmap->pixels, CAIRO_FORMAT_ARGB32,
                                                                         v.width, v.height, bitmap->pitch);
            bool ok = render(c, image, v, 1, PLAIN);
            cairo_surface_destroy(image);
            if (!ok) {
                SDL_DestroySurface(bitmap);
                bitmap = NULL;
            }
        }
    }
    canvas_free(c);
    return bitmap;
}

static void outline_box(Rect b, Point a, Point z, double gap, bool tint) {
    double x0 = fmax(-2, floor(fmin(a.x, z.x) - gap));
    double y0 = fmax(-2, floor(fmin(a.y, z.y) - gap));
    double x1 = fmin(b.w + 2, ceil(fmax(a.x, z.x) + gap));
    double y1 = fmin(b.h + 2, ceil(fmax(a.y, z.y) + gap));
    if (x1 < x0 || y1 < y0)
        return;
    SDL_FRect r = {b.x + x0, b.y + y0, x1 - x0 + 1, y1 - y0 + 1};
    if (tint) {
        SDL_SetRenderDrawColor(renderer, 118, 170, 255, 48);
        SDL_RenderFillRect(renderer, &r);
        SDL_SetRenderDrawColor(renderer, 139, 180, 255, 255);
    }
    SDL_RenderRect(renderer, &r);
}

// Draw connection affordances in logical pixels so they remain legible at
// every zoom. They live outside the cached scene and exported image.
static void disc(float x, float y, int radius, Uint32 color, Uint8 alpha) {
    SDL_SetRenderDrawColor(renderer, color >> 16, color >> 8, color, alpha);
    for (int dy = -radius; dy <= radius; ++dy) {
        int dx = (int)sqrt(radius * radius - dy * dy);
        SDL_RenderFillRect(renderer, &(SDL_FRect){x - dx, y + dy, dx * 2 + 1, 1});
    }
}

static void port_dot(Rect b, Point p, bool bound, bool hot) {
    if (p.x < -12 || p.x > b.w + 12 || p.y < -12 || p.y > b.h + 12)
        return;
    float x = b.x + round(p.x), y = b.y + round(p.y);
    Uint32 color = bound ? 0x5bd6cf : 0x9cc2ff;
    if (hot)
        disc(x, y, 11, color, 74);
    disc(x, y, hot ? 7 : 5, 0x171b2b, 255);
    disc(x, y, hot ? 6 : 4, color, 255);
    disc(x, y, 2, bound ? 0xf2fffc : 0x20283c, 255);
}

static void ports(const Canvas *c, Rect b) {
    bool drawing = c->tool == ARROW && (c->action == IDLE || c->action == DRAW);
    bool reconnect = c->action == RESIZE && c->picked == 1 && c->items[c->picks[0]].kind == ARROW;
    if ((!drawing && !reconnect) || c->space)
        return;
    View v = viewport(c);
    if (c->action == DRAW && c->draft.from)
        port_dot(b, project(v, c->draft.a), true, false);
    if (c->candidate < 0 || c->candidate >= c->count)
        return;
    const Shape *target = c->items + c->candidate;
    for (int side = 0; side < 4; ++side) {
        if (c->snap && (int)(c->snap & 3) == side)
            continue;
        port_dot(b, project(v, board_port(target, side)), false, false);
    }
    if (c->snap)
        port_dot(b, project(v, board_port(target, c->snap & 3)), true, true);
}

static void selection(Canvas *c, Rect b, bool focused) {
    if (!focused)
        return;
    View v = viewport(c);
    if (c->action == WRITE) {
        const Shape *s = &c->draft;
        Box text = label_rect(s, v);
        Point a = {text.x, text.y};
        Box caret = s->data->caret;
        double factor = text.h / s->data->bounds.h;
        if (c->text_selected)
            outline_box(b, a, (Point){a.x + text.w, a.y + text.h}, 1, true);
        double x = a.x + caret.x * factor;
        double top = a.y + caret.y * factor, bottom = top + caret.h * factor;
        if (x >= 0 && x <= b.w && bottom >= 0 && top <= b.h) {
            top = fmax(0, top);
            Rect cursor = {b.x + x, b.y + top, 2, fmin(b.h, bottom) - top};
            host_fill(&cursor, 0x8bb4ff);
            host_ime(&cursor);
            if (c->composition[0])
                draw_text(c->composition, b.x + x + 2, b.y + top, b.w - x, 0, 0xb2c8ea);
        }
        return;
    }
    bool marquee = c->action == MARQUEE;
    if (marquee)
        outline_box(b, project(v, c->start), project(v, c->end), 0, true);
    if (!c->picked)
        return;
    SDL_SetRenderDrawColor(renderer, 146, 190, 255, marquee || c->picked == 1 ? 235 : 140);
    // Bound draw calls on dense boards. The group frame still spans every item.
    if (c->picked <= INDIVIDUAL_OUTLINES) {
        for (int i = 0; i < c->picked; ++i) {
            Shape s = board_transformed(c, c->picks[i]);
            double gap = fmin(20, padding(&s) * c->zoom + (c->picked == 1 ? 4 : 2));
            outline_box(b, project(v, s.a), project(v, s.b), gap, false);
        }
    }
    if (marquee && c->picked <= INDIVIDUAL_OUTLINES)
        return;
    if (c->picked == 1) {
        Shape s = board_transformed(c, c->picks[0]);
        if (s.kind == ARROW) {
            port_dot(b, project(v, s.a), board_local_link(c->items, NULL, c->count, s.from, 0) != 0, false);
            port_dot(b, project(v, s.b), board_local_link(c->items, NULL, c->count, s.to, 0) != 0, false);
            return;
        }
    } else {
        Box frame = board_frame(c);
        SDL_SetRenderDrawColor(renderer, 139, 180, 255, 245);
        outline_box(b, project(v, (Point){frame.x, frame.y}),
                    project(v, (Point){frame.x + frame.w, frame.y + frame.h}), 7, false);
    }
    if (marquee)
        return;
    for (int corner = 0; corner < 4; ++corner) {
        if (!board_has_corner(c, corner))
            continue;
        Point z = project(v, board_corner(c, corner));
        if (z.x >= -5 && z.x <= b.w + 5 && z.y >= -5 && z.y <= b.h + 5) {
            host_fill(&(Rect){b.x + z.x - 5, b.y + z.y - 5, 10, 10}, 0x8bb4ff);
            host_fill(&(Rect){b.x + z.x - 3, b.y + z.y - 3, 6, 6}, 0x191b29);
        }
    }
}

// Keep committed objects in a single texture. While dragging, upload only
// the temporary object's bounding box. A growing stroke changes only from
// the midpoint of the final two previous samples through the new samples.
static SDL_Rect pixels_for(Point a, Point b, double pad, int w, int h) {
    int left = SDL_clamp(floor((fmin(a.x, b.x) - pad) * scale), 0., (double)w);
    int top = SDL_clamp(floor((fmin(a.y, b.y) - pad) * scale), 0., (double)h);
    int right = SDL_clamp(ceil((fmax(a.x, b.x) + pad) * scale), 0., (double)w);
    int bottom = SDL_clamp(ceil((fmax(a.y, b.y) + pad) * scale), 0., (double)h);
    return (SDL_Rect){left, top, right - left, bottom - top};
}

static void draw_overlay(Canvas *c, Rect b, SDL_Rect r, double dx, double dy) {
    SDL_FRect src = {r.x, r.y, r.w, r.h};
    SDL_FRect dst = {b.x + r.x / scale + dx, b.y + r.y / scale + dy, r.w / scale, r.h / scale};
    SDL_RenderTexture(renderer, c->overlay, &src, &dst);
}

static void draft_layer(Canvas *c, Rect b, int w, int h) {
    Shape *s = &c->draft;
    bool transform = transforming(c);
    if (!s->kind && !transform)
        return;
    // A translation changes only the texture destination. Reuse the pixels
    // when the whole selection was rendered, including its outer strokes.
    if (c->action == MOVE && c->move_region.w) {
        double dx = (c->end.x - c->move_anchor.x) * c->zoom;
        double dy = (c->end.y - c->move_anchor.y) * c->zoom;
        draw_overlay(c, b, c->move_region, dx, dy);
        return;
    }
    if (!c->overlay || c->overlay->w != w || c->overlay->h != h) {
        if (c->overlay)
            SDL_DestroyTexture(c->overlay);
        c->overlay = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!c->overlay)
            return;
        SDL_SetTextureScaleMode(c->overlay, SDL_SCALEMODE_NEAREST);
        SDL_SetTextureBlendMode(c->overlay, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
        c->draft_dirty = true;
        c->ink_end = 0;
    }
    View v = viewport(c);
    double pad = padding(s) * c->zoom + 3;
    SDL_Rect box = {0};
    bool cache_move = c->action == MOVE && !c->flexible;
    if (transform) {
        for (int i = 0; i < c->moving; ++i) {
            Shape item = board_transformed(c, moving_items(c)[i]);
            Point a = project(v, item.a), z = project(v, item.b);
            double margin = padding(&item) * v.zoom + 3;
            if (fmin(a.x, z.x) < margin || fmin(a.y, z.y) < margin || fmax(a.x, z.x) + margin > b.w ||
                fmax(a.y, z.y) + margin > b.h)
                cache_move = false;
            SDL_Rect r = pixels_for(a, z, margin, w, h);
            if (r.w > 0 && r.h > 0)
                SDL_GetRectUnion(&box, &r, &box);
        }
    } else
        box = pixels_for(project(v, s->a), project(v, s->b), pad, w, h);
    if (box.w < 1 || box.h < 1)
        return;
    bool ink = c->action == DRAW && s->kind == PEN;
    if (c->draft_dirty) {
        SDL_Rect damage = box;
        if (ink && !c->ink_end) {
            // Unused pixels must start clear as the stroke can grow in any direction.
            damage = (SDL_Rect){0, 0, w, h};
        } else if (ink) {
            unsigned first = c->ink_end > 2 ? c->ink_end - 2 : 0;
            Point lo = s->data->points[first], hi = lo;
            for (unsigned i = first + 1; i < s->data->count; ++i) {
                Point p = s->data->points[i];
                lo.x = fmin(lo.x, p.x);
                lo.y = fmin(lo.y, p.y);
                hi.x = fmax(hi.x, p.x);
                hi.y = fmax(hi.y, p.y);
            }
            damage = pixels_for(project(v, lo), project(v, hi), pad, w, h);
        }
        void *pixels;
        int pitch;
        if (damage.w && damage.h && SDL_LockTexture(c->overlay, &damage, &pixels, &pitch)) {
            cairo_surface_t *surface =
                cairo_image_surface_create_for_data(pixels, CAIRO_FORMAT_ARGB32, damage.w, damage.h, pitch);
            cairo_t *cr = cairo_create(surface);
            cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
            cairo_paint(cr);
            cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
            cairo_translate(cr, -damage.x, -damage.y);
            cairo_scale(cr, scale, scale);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            if (transform) {
                for (int i = 0; i < c->moving; ++i) {
                    Shape item = board_transformed(c, moving_items(c)[i]);
                    shape(cr, v, &item);
                }
            } else
                shape(cr, v, s);
            cairo_destroy(cr);
            cairo_surface_destroy(surface);
            SDL_UnlockTexture(c->overlay);
            if (cache_move) {
                c->move_region = box;
                c->move_anchor = c->end;
            }
            if (ink)
                c->ink_end = s->data->count;
            c->draft_dirty = false;
        }
    }
    draw_overlay(c, b, box, 0, 0);
}

void canvas_draw(Canvas *c, Rect area, bool focused) {
    Rect b = board_area(area);
    if (b.w < 1 || b.h < 1)
        return;
    int w = (int)ceil(b.w * scale), h = (int)ceil(b.h * scale);
    if (!c->scene || c->scene->w != w || c->scene->h != h || c->density != scale) {
        if (c->scene)
            SDL_DestroyTexture(c->scene);
        c->scene = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!c->scene)
            return;
        SDL_SetTextureBlendMode(c->scene, SDL_BLENDMODE_NONE);
        SDL_SetTextureScaleMode(c->scene, SDL_SCALEMODE_NEAREST);
        c->redraw = c->restyle = true;
        c->density = scale;
    }
    c->width = b.w;
    c->height = b.h;
    if (c->fit_on_open) {
        board_fit(c);
        c->fit_on_open = false;
    }
    if (c->redraw) {
        c->move_region.w = 0;
        c->draft_dirty = true;
        c->ink_end = 0;
        void *pixels;
        int pitch;
        if (SDL_LockTexture(c->scene, NULL, &pixels, &pitch)) {
            cairo_surface_t *image =
                cairo_image_surface_create_for_data(pixels, CAIRO_FORMAT_RGB24, w, h, pitch);
            c->redraw = !render(c, image, viewport(c), scale, GRID);
            cairo_surface_destroy(image);
            SDL_UnlockTexture(c->scene);
        }
    }
    bool clipped_before = SDL_RenderClipEnabled(renderer);
    SDL_Rect old;
    SDL_GetRenderClipRect(renderer, &old);
    SDL_SetRenderClipRect(renderer, &(SDL_Rect){b.x, b.y, b.w, b.h});
    SDL_RenderTexture(renderer, c->scene, NULL, &(SDL_FRect){b.x, b.y, b.w, b.h});
    draft_layer(c, b, w, h);
    selection(c, b, focused);
    if (focused)
        board_plot_draw(c, b);
    if (focused)
        ports(c, b);
    SDL_SetRenderClipRect(renderer, &(SDL_Rect){area.x, area.y, area.w, area.h});
    board_controls(c, area);
    board_menu_draw(c, area);
    SDL_SetRenderClipRect(renderer, clipped_before ? &old : NULL);
}
