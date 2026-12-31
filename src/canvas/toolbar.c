#include "internal.h"
#include "ui/bridge.h"
#include <glib.h>

// Layout is shared between painting, hit tests and the cursor. Keep tools
// reachable in narrow split panes by wrapping appearance controls as a group.
enum { ROW = 36 };
static int rows(Rect area) {
    return area.w >= 350 || area.h < 104 ? 1 : 2;
}

Rect board_area(Rect area) {
    int height = SDL_min(area.h, rows(area) * ROW);
    return (Rect){area.x, area.y + height, area.w, area.h - height};
}

static bool shown(int id) {
    return id <= LABEL || (id >= FILL && id <= OPACITY) || (id >= CUT && id <= PAPER) || id >= MINUS;
}

Rect board_target(Rect a, int id) {
    if (id >= MINUS) {
        if (a.w < 124 || board_area(a).h < 58)
            return (Rect){0};
        int x = a.x + a.w - 124, y = a.y + a.h - 41;
        return (Rect){x + (id == MINUS ? 0 : id == FIT ? 28 : 86), y, id == FIT ? 58 : 28, 30};
    }
    bool wrap = rows(a) == 2;
    bool lower = wrap && id >= FILL && id != CUT;
    int cells = SDL_min(30, (a.w - 12) / (wrap ? 8 : 13));
    int n = !wrap ? 13 : lower ? 5 : 8;
    int gap = (a.w - n * cells >= 20) ? 8 : 3;
    int extra = wrap ? 0 : gap;
    int left = a.x + (a.w - n * cells - extra) / 2;
    // The cut tool sits beside the selection tool.
    int col = id == SELECT    ? 0
              : id == CUT     ? 1
              : id <= LABEL   ? id + 1
              : id == WEIGHT  ? 8
              : id == FILL    ? 9
              : id == OPACITY ? 10
                              : 11 + id - INK;
    if (lower)
        col -= 8;
    int x = left + cells * col;
    if (!wrap && col >= 8)
        x += gap;
    return (Rect){x, a.y + (lower ? ROW : 0), cells, ROW};
}

int board_button(Rect a, int x, int y) {
    for (int i = SELECT; i <= PLUS; ++i) {
        if (!shown(i))
            continue;
        Rect r = board_target(a, i);
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
            return i;
    }
    return -1;
}

static void color(cairo_t *cr, Uint32 rgb) {
    cairo_set_source_rgb(cr, (rgb >> 16) / 255., ((rgb >> 8) & 255) / 255., (rgb & 255) / 255.);
}
static void tile(cairo_t *cr, double half) {
    cairo_arc(cr, half - 5, half - 5, 5, 0, G_PI_2);
    cairo_arc(cr, 5 - half, half - 5, 5, G_PI_2, G_PI);
    cairo_arc(cr, 5 - half, 5 - half, 5, G_PI, 3 * G_PI_2);
    cairo_arc(cr, half - 5, 5 - half, 5, 3 * G_PI_2, 2 * G_PI);
    cairo_fill(cr);
}
static void stroke(cairo_t *cr, const double *coords, int n) {
    cairo_move_to(cr, coords[0], coords[1]);
    for (int i = 2; i < n; i += 2)
        cairo_line_to(cr, coords[i], coords[i + 1]);
    cairo_stroke(cr);
}
#define STROKE(...) stroke(cr, (double[]){__VA_ARGS__}, SDL_arraysize(((double[]){__VA_ARGS__})))

static void icon(Canvas *c, cairo_t *cr, int i) {
    bool active = i == c->tool || (i == FILL && c->filled);
    bool open = c->menu.on && c->menu_for == i;
    if (active || open || i == c->hover) {
        color(cr, active ? 0x8bb4ff : 0x383f58);
        tile(cr, 13);
    }
    color(cr, active ? 0x152543 : 0xc4cce1);
    cairo_set_line_width(cr, 1.7);
    switch (i) {
    case INK:
        color(cr, c->grab && open ? c->mix : board_ink(c));
        cairo_arc(cr, 0, 0, 7.5, 0, 2 * G_PI);
        cairo_fill_preserve(cr);
        // Outline dark colors against the bar.
        cairo_set_source_rgba(cr, 1, 1, 1, .3);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
        break;
    case PAPER:
        board_paint_paper(cr, c->paper, 7);
        break;
    case SELECT:
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
        cairo_set_dash(cr, (double[]){3, 2}, 2, 1.5);
        cairo_rectangle(cr, -7.5, -7.5, 15, 15);
        cairo_stroke(cr);
        break;
    case CUT: {
        static const double at[] = {-6, -5, 3, -7, 7, 1, 0, 7, -7, 3};
        for (int j = 0; j < 10; j += 2)
            cairo_line_to(cr, at[j], at[j + 1]);
        cairo_close_path(cr);
        cairo_set_line_width(cr, 1.2);
        cairo_stroke(cr);
        for (int j = 0; j < 10; j += 2) {
            cairo_arc(cr, at[j], at[j + 1], 2.2, 0, 2 * G_PI);
            cairo_fill(cr);
        }
        break;
    }
    case PEN:
        STROKE(-7, 7, -6, 3, 4, -7, 7, -4, -3, 6, -7, 7);
        STROKE(2, -5, 5, -2);
        break;
    case BOX:
        cairo_rectangle(cr, -7, -6, 14, 12);
        cairo_stroke(cr);
        break;
    case OVAL:
        cairo_arc(cr, 0, 0, 7, 0, 2 * G_PI);
        cairo_stroke(cr);
        break;
    case SEGMENT:
        STROKE(-6, 6, 6, -6);
        break;
    case ARROW:
        STROKE(-6, 6, 6, -6);
        STROKE(-2, -6, 6, -6, 6, 2);
        break;
    case LABEL:
        STROKE(-6, -4, -6, -7, 6, -7, 6, -4);
        STROKE(0, -7, 0, 7);
        STROKE(-3, 7, 3, 7);
        break;
    case FILL:
        STROKE(-7, 1, 0, -6, 7, 1, 0, 7, -7, 1);
        STROKE(-6, -8, -1, -2);
        cairo_move_to(cr, -6, 1);
        cairo_line_to(cr, 6, 1);
        cairo_line_to(cr, 0, 6);
        cairo_fill(cr);
        break;
    case WEIGHT:
        board_paint_width(cr, c->weight);
        break;
    case OPACITY:
        board_paint_drop(cr, c->clear);
        break;
    }
}
#undef STROKE

static void tools(Canvas *c, Rect area) {
    int height = rows(area) * ROW;
    int w = (int)ceil(area.w * scale), h = (int)ceil(height * scale);
    if (!c->tools || c->tools->w != w || c->tools->h != h) {
        if (c->tools)
            SDL_DestroyTexture(c->tools);
        c->tools = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!c->tools)
            return;
        SDL_SetTextureBlendMode(c->tools, SDL_BLENDMODE_NONE);
        c->restyle = true;
    }
    if (c->restyle) {
        void *pixels;
        int pitch;
        if (!SDL_LockTexture(c->tools, NULL, &pixels, &pitch))
            return;
        cairo_surface_t *img = cairo_image_surface_create_for_data(pixels, CAIRO_FORMAT_RGB24, w, h, pitch);
        cairo_t *cr = cairo_create(img);
        cairo_scale(cr, scale, scale);
        color(cr, 0x222535);
        cairo_paint(cr);
        color(cr, 0x363a50);
        cairo_rectangle(cr, 0, height - 1, area.w, 1);
        cairo_fill(cr);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        for (int i = SELECT; i < MINUS; ++i) {
            if (!shown(i))
                continue;
            Rect r = board_target(area, i);
            if (r.w < 3)
                continue;
            double factor = fmin(1, r.w / 27.);
            cairo_save(cr);
            cairo_translate(cr, r.x - area.x + r.w * .5, r.y - area.y + r.h * .5);
            cairo_scale(cr, factor, factor);
            icon(c, cr, i);
            cairo_restore(cr);
        }
        cairo_destroy(cr);
        cairo_surface_destroy(img);
        SDL_UnlockTexture(c->tools);
        c->restyle = false;
    }
    SDL_RenderTexture(renderer, c->tools, NULL, &(SDL_FRect){area.x, area.y, area.w, height});
}

void board_title(const char *s, Rect r, Uint32 color) {
    int w = SDL_min(r.w, text_width(s, 0));
    host_text((const Uint8 *)s, strlen(s), r.x + (r.w - w) / 2, r.y + r.h / 2, w, 0, color);
}

static const char *hint(Canvas *c) {
    static const char *names[] = {"Rectangle select  V",
                                  "Pen  P",
                                  "Rectangle  R",
                                  "Ellipse  O",
                                  "Line  L",
                                  "Arrow  A",
                                  "Text  T",
                                  "",
                                  "",
                                  "Fill  F",
                                  "Stroke width",
                                  "Opacity",
                                  "",
                                  "",
                                  "Cut out  S",
                                  "Color",
                                  "Canvas background",
                                  "Cloud",
                                  "Blue",
                                  "Teal",
                                  "Green",
                                  "Gold",
                                  "Orange",
                                  "Rose",
                                  "Violet",
                                  "Zoom out",
                                  "Fit all  0",
                                  "Zoom in"};
    if (c->status)
        return c->status;
    if (c->imports)
        return "Importing image…";
    if (c->hover == OPACITY) {
        static char opacity[32];
        SDL_snprintf(opacity, sizeof opacity, "Opacity %d%%  D", 100 - c->clear);
        return opacity;
    }
    static const char *widths[N_WIDTHS] = {"Thin", "Medium", "Thick", "Extra thick"};
    static const char *levels[N_LEVELS] = {"Opacity 100%", "Opacity 75%", "Opacity 50%", "Opacity 25%"};
    if (c->hover >= LEVEL && c->hover < PANEL)
        return levels[c->hover - LEVEL];
    if (c->hover >= WIDTH && c->hover < LEVEL)
        return widths[c->hover - WIDTH];
    if (c->hover == CUSTOM)
        return "Custom color";
    if (c->hover == NO_PAPER)
        return "Transparent";
    if (c->hover >= 0 && c->hover <= PLUS)
        return names[c->hover];
    if (c->action == WRITE)
        return "Enter to finish";
    if (c->tool == CUT && c->dot_count >= 3)
        return "Drag inside to move · Enter to cut";
    return NULL;
}

void board_controls(Canvas *c, Rect area) {
    tools(c, area);
    Rect first = board_target(area, MINUS);
    if (first.w) {
        char zoom[24];
        double z = c->zoom;
        if (z >= 10e6)
            SDL_snprintf(zoom, sizeof zoom, "%.0fG%%", z / 10e6);
        else if (z >= 10e3)
            SDL_snprintf(zoom, sizeof zoom, "%.0fM%%", z / 10e3);
        else if (z >= 100)
            SDL_snprintf(zoom, sizeof zoom, "%.0fk%%", z / 10);
        else if (z >= .01)
            SDL_snprintf(zoom, sizeof zoom, "%.0f%%", z * 100);
        else
            SDL_snprintf(zoom, sizeof zoom, "1e%d", (int)round(log10(z)));
        host_fill(&(Rect){first.x - 1, first.y - 1, 116, 32}, 0x414961);
        for (int i = MINUS; i <= PLUS; ++i) {
            Rect r = board_target(area, i);
            host_fill(&r, i == c->hover ? 0x374462 : 0x25293b);
            board_title(i == MINUS ? "−" : i == PLUS ? "+" : zoom, r, 0xd0daf5);
        }
    }
    int room = first.w ? area.w - 148 : area.w - 24;
    const char *s = hint(c);
    if (!s || room < 20 || board_area(area).h < 58)
        return;
    char name[32];
    bool palette = (c->hover >= SWATCH && c->hover < MINUS) || c->hover == CUSTOM;
    if (palette && c->menu_for == INK && !c->status && !c->imports) {
        if (c->action == WRITE) {
            SDL_snprintf(name, sizeof name, "Text color · %s", s);
            s = name;
        } else if (c->picked > 1 || (selected_container(c) && c->items[c->picks[0]].data)) {
            SDL_snprintf(name, sizeof name, "%s · Shift for text", s);
            s = name;
        }
    } else if (c->hover >= 0 && !c->status && !c->imports && (selected_container(c) || c->action == WRITE)) {
        // A printable shortcut enters label text while a shape is selected.
        SDL_strlcpy(name, s, sizeof name);
        char *shortcut = strstr(name, "  ");
        if (shortcut && strlen(shortcut) == 3) {
            *shortcut = 0;
            s = name;
        }
    }
    int width = text_width(s, 0);
    int y = area.y + area.h - 41;
    if (width > room && first.w) {
        room = area.w - 24;
        y -= 34;
    }
    Rect r = {area.x + 10, y, SDL_min(width + 16, room), 30};
    host_fill(&r, 0xee25293b);
    board_title(s, r, 0xb2bcd6);
}
