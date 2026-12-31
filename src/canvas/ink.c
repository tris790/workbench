#include "internal.h"

// Pointers report whole pixels or mouse counts, which leaves a staircase that
// shows once the board is zoomed in. When a stroke ends, replace its samples
// with a smoothing spline: the curve that bends least while staying close to
// what was drawn. Distances are in screen pixels at the zoom used for drawing.
#define TOLERANCE .75
#define STEP 4.
// Undulations shorter than about 2 pi times this length are smoothed away.
#define RADIUS 12.
enum { MAX_PASSES = 16 };

typedef struct {
    Point sample;
    double weight;
    // Distance to the next node.
    double gap;
    // Upper bands of the symmetric system, then its factors.
    double diagonal, first, second;
    Point fit;
} Node;

// Minimize the weighted squared distance to the samples plus the squared
// second derivative. The system has five bands, so this takes linear time.
static void solve(Node *q, int n) {
    double stiffness = RADIUS * RADIUS * RADIUS * RADIUS;
    for (int i = 0; i < n; ++i) {
        q[i].diagonal = q[i].weight;
        q[i].first = q[i].second = 0;
        q[i].fit = (Point){q[i].weight * q[i].sample.x, q[i].weight * q[i].sample.y};
    }
    for (int i = 0; i + 2 < n; ++i) {
        double a = 1 / q[i].gap, c = 1 / q[i + 1].gap, b = -a - c;
        double k = 2 * stiffness / (q[i].gap + q[i + 1].gap);
        q[i].diagonal += k * a * a;
        q[i].first += k * a * b;
        q[i].second += k * a * c;
        q[i + 1].diagonal += k * b * b;
        q[i + 1].first += k * b * c;
        q[i + 2].diagonal += k * c * c;
    }
    for (int i = 0; i < n; ++i) {
        double d = q[i].diagonal, u = q[i].first, v = q[i].second;
        q[i].first = u / d;
        q[i].second = v / d;
        if (i + 1 < n) {
            q[i + 1].diagonal -= u * u / d;
            q[i + 1].first -= u * v / d;
            q[i + 1].fit.x -= q[i].first * q[i].fit.x;
            q[i + 1].fit.y -= q[i].first * q[i].fit.y;
        }
        if (i + 2 < n) {
            q[i + 2].diagonal -= v * v / d;
            q[i + 2].fit.x -= q[i].second * q[i].fit.x;
            q[i + 2].fit.y -= q[i].second * q[i].fit.y;
        }
        q[i].fit.x /= d;
        q[i].fit.y /= d;
    }
    for (int i = n - 2; i >= 0; --i) {
        q[i].fit.x -= q[i].first * q[i + 1].fit.x;
        q[i].fit.y -= q[i].first * q[i + 1].fit.y;
        if (i + 2 < n) {
            q[i].fit.x -= q[i].second * q[i + 2].fit.x;
            q[i].fit.y -= q[i].second * q[i + 2].fit.y;
        }
    }
}

static int steps(Point a, Point b, Point c) {
    double len = hypot(b.x - a.x, b.y - a.y) + hypot(c.x - b.x, c.y - b.y);
    return (int)SDL_clamp(ceil(len / STEP), 1., MAX_POINTS + 1.);
}

// Follow the curve shown while drawing, so nothing jumps when the pen lifts
// and fast, sparse strokes keep their shape. Counts the nodes without 'q'.
static int trace(const Payload *d, double zoom, Node *q) {
    Point origin = d->points[0], control = {0}, start = {0};
    int n = 1;
    if (q)
        q[0].sample = start;
    for (unsigned i = 1; i <= d->count && n <= MAX_POINTS; ++i) {
        // Quadratic segments join halfway between samples, as in draw_shape.
        Point next = control;
        if (i < d->count)
            next = (Point){(d->points[i].x - origin.x) * zoom, (d->points[i].y - origin.y) * zoom};
        Point end = {(control.x + next.x) * .5, (control.y + next.y) * .5};
        int count = steps(start, control, end);
        for (int k = 1; q && k <= count; ++k) {
            double t = (double)k / count, u = 1 - t;
            q[n + k - 1].sample = (Point){u * u * start.x + 2 * u * t * control.x + t * t * end.x,
                                          u * u * start.y + 2 * u * t * control.y + t * t * end.y};
        }
        n += count;
        start = end;
        control = next;
    }
    return n;
}

// Keeps the original samples if memory runs out.
void board_smooth(Shape *s, double zoom) {
    Payload *d = s->data;
    if (d->count < 3)
        return;
    Point origin = d->points[0];
    int n = trace(d, zoom, NULL);
    if (n > MAX_POINTS)
        return;
    Node *q = SDL_calloc(n, sizeof(Node));
    Point *points = q ? SDL_malloc(n * sizeof(Point)) : NULL;
    if (!points) {
        SDL_free(q);
        return;
    }
    trace(d, zoom, q);
    for (int i = 0; i + 1 < n; ++i) {
        Point a = q[i].sample, b = q[i + 1].sample;
        q[i].gap = fmax(hypot(b.x - a.x, b.y - a.y), .05);
        q[i].weight += q[i].gap * .5;
        q[i + 1].weight = q[i].gap * .5;
    }
    // Hold both ends in place.
    q[0].weight *= 1e4;
    q[n - 1].weight *= 1e4;
    // Pull harder wherever the curve strays. Corners and small letters
    // stay crisp while the rest of the stroke remains smooth.
    for (int pass = 0; pass < MAX_PASSES; ++pass) {
        solve(q, n);
        bool close = true;
        for (int i = 0; i < n; ++i) {
            double off = hypot(q[i].fit.x - q[i].sample.x, q[i].fit.y - q[i].sample.y) / TOLERANCE;
            if (off > 1.05) {
                q[i].weight *= SDL_min(off * off, 100);
                close = false;
            }
        }
        if (close)
            break;
    }
    Point lo = {INFINITY, INFINITY}, hi = {-INFINITY, -INFINITY};
    for (int i = 0; i < n; ++i) {
        Point p = points[i] = (Point){origin.x + q[i].fit.x / zoom, origin.y + q[i].fit.y / zoom};
        lo = (Point){fmin(lo.x, p.x), fmin(lo.y, p.y)};
        hi = (Point){fmax(hi.x, p.x), fmax(hi.y, p.y)};
    }
    SDL_free(q);
    SDL_free(d->points);
    d->points = points;
    d->count = d->capacity = n;
    d->bytes = n * sizeof(Point);
    s->a = lo;
    s->b = hi;
    d->bounds = shape_box(s);
}
