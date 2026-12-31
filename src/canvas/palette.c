#include "internal.h"
#include "ui/bridge.h"
#include <glib.h>

// The menus below the toolbar's stroke width, opacity, color and background.
// Both color menus show the same palette, and their last cell opens a mixer.
enum { CELL = 26, EDGE = 7, GAP = 8, BAR = 12, FOOT = 18, SHADE_HEIGHT = 120, DURATION = 190 };

static float progress(const Motion *m) {
    float end = m->on ? 1 : 0;
    if (!m->moving)
        return end;
    float left = 1 - SDL_min(1.f, (SDL_GetTicks() - m->at) / (float)DURATION);
    return end + (m->from - end) * left * left * left;
}

static void show(Motion *m, bool on) {
    if (m->on != on)
        *m = (Motion){.on = on, .moving = true, .from = progress(m), .at = SDL_GetTicks()};
}

// Report one more change after the end so the final state is always painted.
static bool advance(Motion *m) {
    if (!m->moving)
        return false;
    m->moving = SDL_GetTicks() - m->at < DURATION;
    return true;
}

bool board_menu_tick(Canvas *c) {
    bool menu = advance(&c->menu), mixer = advance(&c->mixer);
    return menu || mixer;
}

// Resting positions. Hit tests use these from the first frame of an opening,
// so a quick click never has to wait for the animation.
typedef struct {
    Rect panel, shade, hue, foot;
    int cells, columns, folded;
} Layout;

static Layout layout(const Canvas *c, Rect area) {
    Rect button = board_target(area, c->menu_for);
    Layout l = {.cells = c->menu_for == WEIGHT    ? N_WIDTHS
                         : c->menu_for == OPACITY ? N_LEVELS
                         : c->menu_for == PAPER   ? N_COLORS + 2
                                                  : N_COLORS + 1};
    l.columns = SDL_clamp((area.w - 2 * EDGE - 8) / CELL, 1, l.cells);
    l.folded = (l.cells + l.columns - 1) / l.columns * CELL + 2 * EDGE;
    int w = l.columns * CELL + 2 * EDGE;
    int x = SDL_max(area.x + 4, SDL_min(button.x + (button.w - w) / 2, area.x + area.w - w - 4));
    int y = button.y + button.h + 3;
    int room = area.y + area.h - y - l.folded - 2 * GAP - BAR - FOOT - EDGE;
    int height = SDL_clamp(room, 24, SHADE_HEIGHT);
    l.shade = (Rect){x + EDGE + 3, y + l.folded, w - 2 * EDGE - 6, height};
    l.hue = (Rect){l.shade.x, l.shade.y + height + GAP, l.shade.w, BAR};
    l.foot = (Rect){l.shade.x, l.hue.y + BAR + GAP, l.shade.w, FOOT};
    l.panel = (Rect){x, y, w, l.foot.y + FOOT + EDGE - y};
    return l;
}

static bool inside(Rect r, int x, int y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

static int cell_id(const Canvas *c, int i) {
    if (c->menu_for == WEIGHT)
        return WIDTH + i;
    if (c->menu_for == OPACITY)
        return LEVEL + i;
    if (c->menu_for == PAPER && !i--)
        return NO_PAPER;
    return i < N_COLORS ? SWATCH + i : CUSTOM;
}

int board_menu_button(const Canvas *c, Rect area, int x, int y) {
    if (!c->menu.on)
        return -1;
    Layout l = layout(c, area);
    if (!c->mixer.on)
        l.panel.h = l.folded;
    if (!inside(l.panel, x, y))
        return -1;
    int col = x - l.panel.x - EDGE, row = y - l.panel.y - EDGE;
    if (col >= 0 && row >= 0 && col < l.columns * CELL && row < l.folded - 2 * EDGE) {
        int i = row / CELL * l.columns + col / CELL;
        return i < l.cells ? cell_id(c, i) : PANEL;
    }
    if (c->mixer.on && inside(l.shade, x, y))
        return SHADE;
    // Accept clicks slightly above and below the thin bar.
    if (c->mixer.on && inside((Rect){l.hue.x, l.hue.y - 3, l.hue.w, BAR + 6}, x, y))
        return HUE;
    return PANEL;
}

static Uint32 from_hsv(double h, double s, double v) {
    Uint32 rgb = 0;
    for (int i = 5; i > 0; i -= 2) {
        double k = fmod(i + h * 6, 6);
        double part = v - v * s * SDL_clamp(fmin(k, 4 - k), 0., 1.);
        rgb = rgb << 8 | (Uint32)lround(part * 255);
    }
    return rgb;
}

// Grays keep the previous hue, so the mixer does not jump back to red.
static void to_hsv(Canvas *c, Uint32 rgb) {
    double r = (rgb >> 16 & 255) / 255., g = (rgb >> 8 & 255) / 255., b = (rgb & 255) / 255.;
    double high = fmax(r, fmax(g, b)), span = high - fmin(r, fmin(g, b));
    c->value = high;
    c->saturation = high > 0 ? span / high : 0;
    if (span <= 0)
        return;
    double h = high == r ? (g - b) / span : high == g ? 2 + (b - r) / span : 4 + (r - g) / span;
    c->hue = (h < 0 ? h + 6 : h) / 6;
}

void board_menu_toggle(Canvas *c, int id) {
    c->restyle = true;
    if (c->menu.on && c->menu_for == id) {
        board_menu_close(c);
        return;
    }
    if (c->menu_for != id)
        c->menu = (Motion){0};
    c->menu_for = id;
    c->mixer = (Motion){0};
    show(&c->menu, true);
}

// Closing without a release discards the color being mixed.
void board_menu_close(Canvas *c) {
    if (c->grab && c->menu_for == PAPER) {
        c->paper = c->paper_before;
        c->redraw = true;
    }
    c->grab = 0;
    c->restyle = true;
    show(&c->menu, false);
}

void board_menu_press(Canvas *c, Rect area, int id, const Input *e) {
    bool paper = c->menu_for == PAPER;
    if (id == PANEL)
        return;
    if (id == CUSTOM) {
        if (!c->mixer.on)
            to_hsv(c, paper ? (c->paper ? c->paper & 0xffffff : 0xffffff) : board_ink(c));
        show(&c->mixer, !c->mixer.on);
        return;
    }
    if (id == SHADE || id == HUE) {
        c->grab = id;
        c->paper_before = c->paper;
        board_menu_drag(c, area, e);
        return;
    }
    if (id >= WIDTH) {
        board_finish(c);
        if (id >= LEVEL)
            c->clear = (id - LEVEL) * 25;
        else
            c->weight = board_style.weight = id - WIDTH;
        board_edit_picked(c, c->menu_for);
    } else if (id == NO_PAPER)
        board_set_paper(c, 0);
    else if (paper)
        board_set_paper(c, OPAQUE | board_colors[id - SWATCH]);
    else
        board_set_ink(c, board_colors[id - SWATCH], e->mods & 1);
    board_menu_close(c);
}

void board_menu_drag(Canvas *c, Rect area, const Input *e) {
    Layout l = layout(c, area);
    double x = SDL_clamp((e->x - l.shade.x) / (l.shade.w - 1.), 0., 1.);
    if (c->grab == HUE)
        c->hue = x;
    else {
        c->saturation = x;
        c->value = 1 - SDL_clamp((e->y - l.shade.y) / (l.shade.h - 1.), 0., 1.);
    }
    c->mix = from_hsv(c->hue, c->saturation, c->value);
    c->restyle = true;
    if (c->menu_for == PAPER) {
        c->paper = OPAQUE | c->mix;
        c->redraw = true;
    }
}

void board_menu_release(Canvas *c, bool text) {
    if (!c->grab)
        return;
    c->grab = 0;
    if (c->menu_for == PAPER) {
        // Record the whole drag as a single change.
        Uint32 paper = c->paper;
        c->paper = c->paper_before;
        board_set_paper(c, paper);
        c->redraw = c->restyle = true;
    } else
        board_set_ink(c, c->mix, text);
}

static void color(cairo_t *cr, Uint32 rgb) {
    cairo_set_source_rgb(cr, (rgb >> 16 & 255) / 255., (rgb >> 8 & 255) / 255., (rgb & 255) / 255.);
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
}

void board_paint_width(cairo_t *cr, int weight) {
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, 1.5 * (1 + weight));
    cairo_move_to(cr, -6, 0);
    cairo_line_to(cr, 6, 0);
    cairo_stroke(cr);
}

// A droplet filled as strongly as the objects it stands for.
void board_paint_drop(cairo_t *cr, int clear) {
    cairo_save(cr);
    cairo_set_line_width(cr, 1.7);
    cairo_move_to(cr, 0, -8);
    cairo_curve_to(cr, 3, -4, 5.5, -1, 5.5, 2);
    cairo_arc(cr, 0, 2, 5.5, 0, G_PI);
    cairo_curve_to(cr, -5.5, -1, -3, -4, 0, -8);
    cairo_close_path(cr);
    cairo_stroke_preserve(cr);
    cairo_clip(cr);
    cairo_paint_with_alpha(cr, 1 - clear / 100.);
    cairo_restore(cr);
}

// A square of background color, checkered when transparent.
void board_paint_paper(cairo_t *cr, Uint32 paper, double half) {
    cairo_save(cr);
    rounded(cr, -half, -half, 2 * half, 2 * half, 3);
    cairo_clip(cr);
    color(cr, paper ? paper & 0xffffff : 0xe4e8f4);
    cairo_paint(cr);
    if (!paper) {
        color(cr, 0x8c94ab);
        double step = half / 2;
        for (int i = 0; i < 16; ++i)
            if ((i + i / 4) % 2)
                cairo_rectangle(cr, i % 4 * step - half, i / 4 * step - half, step, step);
        cairo_fill(cr);
    }
    cairo_restore(cr);
    rounded(cr, .5 - half, .5 - half, 2 * half - 1, 2 * half - 1, 2.5);
    cairo_set_source_rgba(cr, 1, 1, 1, .3);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

// A ring of every hue around the current custom color, or a plus sign.
static void custom_cell(cairo_t *cr, Uint32 rgb, bool current) {
    enum { WEDGES = 24 };
    for (int i = 0; i < WEDGES; ++i) {
        color(cr, from_hsv(i / (double)WEDGES, .72, 1));
        cairo_move_to(cr, 0, 0);
        // Overlap the next wedge to hide the seam.
        cairo_arc(cr, 0, 0, 7.5, 2 * G_PI * i / WEDGES, 2 * G_PI * (i + 1.3) / WEDGES);
        cairo_fill(cr);
    }
    color(cr, current ? rgb : 0x25293b);
    cairo_arc(cr, 0, 0, 5, 0, 2 * G_PI);
    cairo_fill(cr);
    if (current)
        return;
    color(cr, 0xd0daf5);
    cairo_set_line_width(cr, 1.3);
    cairo_move_to(cr, -2.5, 0);
    cairo_line_to(cr, 2.5, 0);
    cairo_move_to(cr, 0, -2.5);
    cairo_line_to(cr, 0, 2.5);
    cairo_stroke(cr);
}

static void cell(const Canvas *c, cairo_t *cr, int id) {
    if (id >= WIDTH) {
        bool current = id >= LEVEL ? (id - LEVEL) * 25 == c->clear : id - WIDTH == c->weight;
        if (current || id == c->hover) {
            color(cr, current ? 0x8bb4ff : 0x383f58);
            rounded(cr, -12, -12, 24, 24, 5);
            cairo_fill(cr);
        }
        color(cr, current ? 0x152543 : 0xc4cce1);
        if (id >= LEVEL)
            board_paint_drop(cr, (id - LEVEL) * 25);
        else
            board_paint_width(cr, id - WIDTH);
        return;
    }
    bool paper = c->menu_for == PAPER, none = paper && !c->paper;
    Uint32 rgb = paper ? c->paper & 0xffffff : c->grab ? c->mix : board_ink(c);
    bool custom = !none && palette_index(rgb) < 0;
    bool current = id == NO_PAPER ? none : id == CUSTOM ? custom : !none && board_colors[id - SWATCH] == rgb;
    if (current || id == c->hover) {
        color(cr, current ? 0xe9edf9 : 0x717a99);
        cairo_set_line_width(cr, current ? 1.8 : 1.2);
        if (paper && id != CUSTOM)
            rounded(cr, -10, -10, 20, 20, 5);
        else {
            cairo_new_sub_path(cr);
            cairo_arc(cr, 0, 0, 10, 0, 2 * G_PI);
        }
        cairo_stroke(cr);
    }
    if (id == CUSTOM)
        custom_cell(cr, rgb, custom);
    else if (paper)
        board_paint_paper(cr, id == NO_PAPER ? 0 : OPAQUE | board_colors[id - SWATCH], 7);
    else {
        color(cr, board_colors[id - SWATCH]);
        cairo_arc(cr, 0, 0, 7.5, 0, 2 * G_PI);
        cairo_fill(cr);
    }
}

static void gradient(cairo_t *cr, cairo_pattern_t *p, Rect r) {
    rounded(cr, r.x, r.y, r.w, r.h, 4);
    cairo_set_source(cr, p);
    cairo_fill(cr);
    cairo_pattern_destroy(p);
}

static void knob(cairo_t *cr, double x, double y, Uint32 rgb) {
    cairo_arc(cr, x, y, 6, 0, 2 * G_PI);
    color(cr, rgb);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, .5);
    cairo_set_line_width(cr, 3.5);
    cairo_stroke_preserve(cr);
    color(cr, 0xffffff);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
}

static void mixer(const Canvas *c, cairo_t *cr, const Layout *l) {
    Rect r = l->shade;
    Uint32 rgb = from_hsv(c->hue, c->saturation, c->value);
    color(cr, from_hsv(c->hue, 1, 1));
    rounded(cr, r.x, r.y, r.w, r.h, 4);
    cairo_fill(cr);
    cairo_pattern_t *p = cairo_pattern_create_linear(r.x, 0, r.x + r.w, 0);
    cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 1);
    cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, 0);
    gradient(cr, p, r);
    p = cairo_pattern_create_linear(0, r.y, 0, r.y + r.h);
    cairo_pattern_add_color_stop_rgba(p, 0, 0, 0, 0, 0);
    cairo_pattern_add_color_stop_rgba(p, 1, 0, 0, 0, 1);
    gradient(cr, p, r);
    knob(cr, r.x + c->saturation * r.w, r.y + (1 - c->value) * r.h, rgb);
    r = l->hue;
    p = cairo_pattern_create_linear(r.x, 0, r.x + r.w, 0);
    for (int i = 0; i <= 6; ++i) {
        Uint32 stop = from_hsv(i / 6., 1, 1);
        cairo_pattern_add_color_stop_rgb(p, i / 6., (stop >> 16) / 255., (stop >> 8 & 255) / 255.,
                                         (stop & 255) / 255.);
    }
    gradient(cr, p, r);
    knob(cr, r.x + c->hue * r.w, r.y + r.h * .5, from_hsv(c->hue, 1, 1));
    r = l->foot;
    color(cr, rgb);
    rounded(cr, r.x, r.y + 1, 28, r.h - 2, 4);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, .3);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

static double mix(double a, double b, double t) {
    return a + (b - a) * t;
}

void board_menu_draw(Canvas *c, Rect area) {
    double open = progress(&c->menu), mixing = progress(&c->mixer);
    if (open < .01)
        return;
    Layout l = layout(c, area);
    int w = (int)ceil(l.panel.w * scale), h = (int)ceil(l.panel.h * scale);
    if (!c->palette || c->palette->w != w || c->palette->h != h) {
        if (c->palette)
            SDL_DestroyTexture(c->palette);
        c->palette =
            SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!c->palette)
            return;
        SDL_SetTextureBlendMode(c->palette, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
    }
    void *pixels;
    int pitch;
    if (!SDL_LockTexture(c->palette, NULL, &pixels, &pitch))
        return;
    cairo_surface_t *image = cairo_image_surface_create_for_data(pixels, CAIRO_FORMAT_ARGB32, w, h, pitch);
    cairo_t *cr = cairo_create(image);
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_scale(cr, scale, scale);
    cairo_translate(cr, -l.panel.x, -l.panel.y);
    // Grow out of the button, with the dots fanning out from it.
    Rect button = board_target(area, c->menu_for);
    double from = button.x + button.w * .5;
    double left = mix(from - 13, l.panel.x, open), right = mix(from + 13, l.panel.x + l.panel.w, open);
    double height = mix(12, mix(l.folded, l.panel.h, mixing), open);
    cairo_push_group(cr);
    rounded(cr, left + .5, l.panel.y + .5, right - left - 1, height - 1, 8);
    color(cr, 0x25293b);
    cairo_fill_preserve(cr);
    color(cr, 0x414961);
    cairo_set_line_width(cr, 1);
    cairo_stroke_preserve(cr);
    cairo_clip(cr);
    if (mixing > 0)
        mixer(c, cr, &l);
    // Draw the last cells first so the leading dots stay on top.
    for (int i = l.cells - 1; i >= 0; --i) {
        double x = l.panel.x + EDGE + (i % l.columns + .5) * CELL;
        double y = l.panel.y + EDGE + (i / l.columns + .5) * CELL;
        cairo_save(cr);
        cairo_translate(cr, mix(from, x, open), mix(l.panel.y, y, open));
        cairo_scale(cr, mix(.4, 1, open), mix(.4, 1, open));
        cell(c, cr, cell_id(c, i));
        cairo_restore(cr);
    }
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, fmin(1, open * 1.6));
    cairo_destroy(cr);
    cairo_surface_destroy(image);
    SDL_UnlockTexture(c->palette);
    SDL_RenderTexture(renderer, c->palette, NULL, &(SDL_FRect){l.panel.x, l.panel.y, l.panel.w, l.panel.h});
    if (c->mixer.on && mixing > .9 && open > .9) {
        char hex[8];
        SDL_snprintf(hex, sizeof hex, "#%06X", from_hsv(c->hue, c->saturation, c->value));
        board_title(hex, (Rect){l.foot.x + 36, l.foot.y, SDL_min(72, l.foot.w - 36), FOOT}, 0xd0daf5);
    }
}
