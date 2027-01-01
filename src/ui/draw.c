#include "bridge.h"
#include "unicode.h"
#include "preview/preview.h"
#include "wb_core.h"
#include <SDL3_ttf/SDL_ttf.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <stdio.h>

enum { REGULAR, SEMIBOLD, FONT_COUNT };
enum { COLUMN_GAP = 12 };
static TTF_Font *fonts[FONT_COUNT];
static float font_height;
static SDL_Texture *atlas;
static bool rows_drawn;
static int cell, columns;
typedef struct {
    Uint32 ch;
    int style;
    SDL_FRect src;
} Glyph;
static Glyph cache[4096];
static unsigned capacity;

void draw_shutdown(void) {
    for (int i = 0; i < FONT_COUNT; i++) {
        TTF_CloseFont(fonts[i]);
        fonts[i] = NULL;
    }
    unicode_shutdown();
    SDL_DestroyTexture(atlas);
    atlas = NULL;
    memset(cache, 0, sizeof cache);
}

bool draw_init(SDL_Renderer *r, float s) {
    if (atlas)
        draw_shutdown();
    for (int i = 0; i < FONT_COUNT; i++) {
        char *path = NULL;
        SDL_asprintf(&path, "%sassets/JetBrainsMono-%s.ttf", SDL_GetBasePath(),
                     i == SEMIBOLD ? "SemiBold" : "Regular");
        fonts[i] = TTF_OpenFont(path, FONT_SIZE * s);
        SDL_free(path);
        if (!fonts[i])
            return false;
        TTF_SetFontHinting(fonts[i], TTF_HINTING_NORMAL);
        TTF_SetFontKerning(fonts[i], false);
    }
    font_height = TTF_GetFontHeight(fonts[REGULAR]) / s;
    cell = (int)ceilf(24 * s);
    columns = 2048 / cell;
    capacity = SDL_min(SDL_arraysize(cache), (unsigned)(columns * columns));
    atlas = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, 2048, 2048);
    SDL_SetTextureBlendMode(atlas, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(atlas, SDL_SCALEMODE_NEAREST);
    return atlas != NULL;
}

static Glyph *glyph(Uint32 ch, int style) {
    if (ch < 32)
        ch = 0xfffd;
    // Keep the common text and shortcut glyphs resident at every display scale.
    enum { ASCII_COUNT = 95, RESERVED = FONT_COUNT * ASCII_COUNT };
    unsigned k = ch < 127 ? style * ASCII_COUNT + ch - 32
                          : RESERVED + (ch * 2654435761u + (unsigned)style * 40503u) % (capacity - RESERVED);
    Glyph *g = &cache[k];
    if (g->ch == ch && g->style == style)
        return g;
    TTF_Font *f = fonts[style];
    SDL_Surface *v = TTF_RenderGlyph_Blended(f, ch, (SDL_Color){255, 255, 255, 255});
    *g = (Glyph){.style = style, .ch = ch};
    if (v) {
        SDL_Surface *a = SDL_ConvertSurface(v, SDL_PIXELFORMAT_RGBA32);
        if (a) {
            SDL_Rect rect = {(int)k % columns * cell, (int)k / columns * cell, SDL_min(cell, a->w),
                             SDL_min(cell, a->h)};
            SDL_UpdateTexture(atlas, &rect, a->pixels, a->pitch);
            SDL_RectToFRect(&rect, &g->src);
            SDL_DestroySurface(a);
        }
        SDL_DestroySurface(v);
    }
    return g;
}
static void color(uint32_t c) {
    SDL_SetRenderDrawColor(renderer, c >> 16, c >> 8, c, (c >> 24) ? (c >> 24) : 255);
}
static void ink(uint32_t c) {
    SDL_SetTextureColorMod(atlas, c >> 16, c >> 8, c);
}
static void fill(float x, float y, float w, float h, uint32_t c) {
    if (w <= 0 || h <= 0)
        return;
    color(c);
    SDL_RenderFillRect(renderer, &(SDL_FRect){x, y, w, h});
}
void host_begin(void) {
    rows_drawn = false;
    SDL_SetRenderScale(renderer, scale, scale);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    color(0x1d1e2a);
    SDL_RenderClear(renderer);
}
void host_present(void) {
    capture_frame();
    SDL_RenderPresent(renderer);
    record_frame(rows_drawn);
}
void host_fill(const Rect *b, uint32_t c) {
    fill(b->x, b->y, b->w, b->h, c);
}
void host_clip(const Rect *b) {
    SDL_Rect r = {b->x, b->y, b->w, b->h};
    SDL_SetRenderClipRect(renderer, b->w || b->h ? &r : NULL);
}
void host_panel(const Rect *b) {
    for (int i = 7; i >= 0; i--)
        fill(b->x - i, b->y + 3 - i, b->w + i * 2, b->h + i * 2, 0x10060614);
    for (int i = 0; i < 2; i++) {
        int x = b->x + i, y = b->y + i, w = b->w - i * 2, h = b->h - i * 2;
        uint32_t c = i ? 0x242537 : 0x484d65;
        fill(x + 3, y, w - 6, h, c);
        fill(x + 1, y + 1, w - 2, h - 2, c);
        fill(x, y + 3, w, h - 6, c);
    }
}

unsigned text_cells(const char *s, size_t n, Uint8 *cells) {
    for (size_t i = 0; i < n; ++i) {
        if ((Uint8)s[i] >= 128 || s[i] == '\r')
            return wb_cells((const uint8_t *)s, n, cells, cells ? n : 0);
    }
    if (cells)
        memset(cells, 1, n);
    return (unsigned)n;
}

int host_measure(SLICE(s), int style) {
    (void)style;
    return (int)text_cells((const char *)s, s_len, NULL) * ADVANCE;
}
int text_width(const char *s, int style) {
    return host_measure((const uint8_t *)s, strlen(s), style);
}

static void draw_glyph(Uint32 ch, int style, float x, float y) {
    if (ch == ' ')
        return;
    Glyph *g = glyph(ch, style);
    if (g->src.w) {
        SDL_FRect dest = {roundf(x * scale) / scale, roundf(y * scale) / scale, g->src.w / scale,
                          g->src.h / scale};
        SDL_RenderTexture(renderer, atlas, &g->src, &dest);
    }
}

// The atlas handles simple glyphs in the bundled fonts. Anything needing
// composition, a wider advance or another font is shaped in context.
bool needs_shaping(const char *s, size_t n, const Uint8 *cells, int style) {
    const char *p = s;
    while (n) {
        size_t at = (size_t)(p - s);
        if (cells[at] != 1)
            return true;
        if ((Uint8)*p < 128) {
            ++p;
            --n;
        } else if (!TTF_FontHasGlyph(fonts[style], SDL_StepUTF8(&p, &n))) {
            return true;
        }
    }
    return false;
}

// Returns whether the text was cut short with an ellipsis.
static bool label(const char *s, size_t n, float x, float y, float width, int style, uint32_t c,
                  const uint32_t *marks, uint32_t hits, const Rect *active) {
    int room = (int)((width + 0.5f) / ADVANCE);
    if (room <= 0 || !n)
        return n > 0;
    Uint8 local[512], *cells = n <= sizeof local ? local : SDL_malloc(n);
    if (!cells)
        return false;
    int count = (int)text_cells(s, n, cells);
    bool cut = count > room;
    if (cut) {
        size_t end = 0;
        count = 0;
        while (end < n && count + cells[end] < room)
            count += cells[end++];
        n = end;
        ink(c);
        draw_glyph(0x2026, style, x + count * ADVANCE, y);
    }
    if (count && !(needs_shaping(s, n, cells, style) &&
                   draw_unicode(s, n, cells, count, x, y, font_height, style, c, marks, hits, active != NULL))) {
        ink(c);
        bool emph = false;
        const char *t = s;
        while (n) {
            size_t offset = (size_t)(t - s);
            Uint32 ch = SDL_StepUTF8(&t, &n);
            while (hits && *marks < offset) {
                hits--;
                marks++;
            }
            bool marked = hits && *marks == offset;
            if (marked != emph) {
                emph = marked;
                ink(emph ? (active ? 0x101f3e : 0xb0d2ff) : c);
            }
            draw_glyph(ch, marked ? SEMIBOLD : style, x, y);
            if (marked && active)
                fill(x, SDL_min(y + font_height - 1, active->y + active->h - 1), ADVANCE, 1, c);
            x += cells[offset] * ADVANCE;
        }
    }
    if (cells != local)
        SDL_free(cells);
    return cut;
}
void host_text(SLICE(s), int x, int y, int w, int style, uint32_t rgb) {
    label((const char *)s, s_len, x, y - font_height * 0.5f, w, style, rgb, NULL, 0, NULL);
}
void draw_text(const char *s, float x, float y, float w, int style, uint32_t rgb) {
    label(s, strlen(s), x, y, w, style, rgb, NULL, 0, NULL);
}

// Hand-pixelled lettering stays legible inside the 16 px menu icon.
static void archive_button(float x, float y, bool extract) {
    static const char *zip[] = {"### ### ###", "  #  #  # #", " #   #  ###", "#    #  #  ", "### ### #  "};
    static const char *un[] = {"# # #  #", "# # ## #", "# # # ##", "# # #  #", "### #  #"};
    int top = extract ? 2 : 5;
    fill(x, y + 1, 8, 5, 0xd89342);
    fill(x, y + 3, 16, 12, 0xd89342);
    fill(x, y + top, 16, 15 - top, 0xffce6c);
    for (int row = 0; row < 5; row++) {
        for (int col = 0; zip[row][col]; col++)
            if (zip[row][col] == '#') fill(x + 3 + col, y + (extract ? 9 : 7) + row, 1, 1, 0x242537);
        if (extract)
            for (int col = 0; un[row][col]; col++)
                if (un[row][col] == '#') fill(x + 4 + col, y + 3 + row, 1, 1, 0x242537);
    }
}

static void icon(const char *name, const char *file, float x, float y, bool active) {
    bool terminal = !strcmp(name, "Terminal");
    bool app = terminal || !strcmp(name, "Editor");
    if (app || (file && *file)) {
        SDL_Texture *tex = app ? preview_app_icon(terminal, file) : preview_thumbnail(file);
        if (tex) {
            float size = app ? 16 : 15;
            SDL_RenderTexture(renderer, tex, NULL, &(SDL_FRect){x, y, size, size});
            return;
        }
    }
    if (!strcmp(name, "Folder")) {
        fill(x + 1, y + 2, 6, 3, 0xd99c42);
        fill(x, y + 3, 7, 9, 0xd99c42);
        fill(x + 1, y + 4, 13, 9, 0xffe4a4);
        fill(x, y + 6, 15, 6, 0xffcb70);
        fill(x + 1, y + 12, 13, 1, 0xe7af56);
        return;
    }
    uint32_t c = 0x8fb9fa;
    if (!strcmp(name, "Markdown"))
        c = 0x93d7c5;
    if (*name == 'P')
        c = 0xff858a;
    if (*name == 'A')
        c = name[1] == 'u' ? 0xe28dcc : 0xefb877;
    if (*name == 'C' || *name == 'V')
        c = 0xb69bf5;
    if (!strcmp(name, "Canvas"))
        c = 0x9dd6ff;
    if (active)
        c = 0x21304a;
    color(c);
    if (!strcmp(name, "Terminal")) {
        SDL_RenderRect(renderer, &(SDL_FRect){x, y + 1, 16, 13});
        SDL_RenderLines(renderer, (SDL_FPoint[]){{x + 3, y + 4}, {x + 6, y + 7}, {x + 3, y + 10}}, 3);
        fill(x + 8, y + 10, 5, 1, c);
    } else if (!strcmp(name, "Editor") || !strcmp(name, "Canvas")) {
        SDL_RenderLines(renderer,
                        (SDL_FPoint[]){{x + 1, y + 14},
                                       {x + 2, y + 10},
                                       {x + 11, y + 1},
                                       {x + 14, y + 4},
                                       {x + 5, y + 13},
                                       {x + 1, y + 14}},
                        6);
        SDL_RenderLine(renderer, x + 9, y + 3, x + 12, y + 6);
        fill(x + 8, y + 14, 7, 1, c);
    } else if (!strcmp(name, "Compress") || !strcmp(name, "Extract")) {
        archive_button(x, y, !strcmp(name, "Extract"));
    } else if (!strcmp(name, "Markdown")) {
        SDL_RenderRect(renderer, &(SDL_FRect){x, y + 2, 15, 11});
        SDL_RenderLines(renderer, (SDL_FPoint[]){{x + 3, y + 9}, {x + 3, y + 5}, {x + 5, y + 7},
                                                 {x + 7, y + 5}, {x + 7, y + 9}}, 5);
        SDL_RenderLine(renderer, x + 10, y + 5, x + 10, y + 9);
        SDL_RenderLines(renderer, (SDL_FPoint[]){{x + 9, y + 8}, {x + 10, y + 9}, {x + 11, y + 8}}, 3);
    } else if (!strcmp(name, "Code")) {
        SDL_RenderLines(renderer, (SDL_FPoint[]){{x + 4, y + 4}, {x + 1, y + 7}, {x + 4, y + 10}}, 3);
        SDL_RenderLines(renderer, (SDL_FPoint[]){{x + 10, y + 4}, {x + 13, y + 7}, {x + 10, y + 10}}, 3);
        SDL_RenderLine(renderer, x + 8, y + 2, x + 6, y + 12);
    } else if (!strcmp(name, "Audio")) {
        fill(x + 4, y + 3, 1, 9, c);
        fill(x + 11, y + 2, 1, 9, c);
        SDL_RenderLine(renderer, x + 4, y + 3, x + 11, y + 2);
        SDL_RenderLine(renderer, x + 4, y + 5, x + 11, y + 4);
        fill(x + 1, y + 10, 4, 3, c);
        fill(x + 8, y + 9, 4, 3, c);
    } else if (!strcmp(name, "Archive")) {
        SDL_RenderRect(renderer, &(SDL_FRect){x + 2, y + 4, 11, 9});
        SDL_RenderRect(renderer, &(SDL_FRect){x + 1, y + 2, 13, 4});
        fill(x + 6, y + 8, 3, 1, c);
    } else if (!strcmp(name, "Image") || !strcmp(name, "Video")) {
        SDL_RenderRect(renderer, &(SDL_FRect){x + 1, y + 2, 13, 11});
        if (*name == 'V')
            SDL_RenderLines(
                renderer, (SDL_FPoint[]){{x + 6, y + 5}, {x + 9, y + 7}, {x + 6, y + 9}, {x + 6, y + 5}}, 4);
        else
            SDL_RenderLines(
                renderer,
                (SDL_FPoint[]){
                    {x + 2, y + 11}, {x + 6, y + 7}, {x + 9, y + 10}, {x + 11, y + 8}, {x + 13, y + 10}},
                5);
    } else if (!strcmp(name, "Search")) {
        SDL_RenderLines(renderer,
                        (SDL_FPoint[]){{x + 4, y + 2},
                                       {x + 8, y + 2},
                                       {x + 10, y + 4},
                                       {x + 10, y + 8},
                                       {x + 8, y + 10},
                                       {x + 4, y + 10},
                                       {x + 2, y + 8},
                                       {x + 2, y + 4},
                                       {x + 4, y + 2}},
                        9);
        SDL_RenderLine(renderer, x + 9, y + 9, x + 13, y + 13);
    } else {
        SDL_RenderLines(renderer,
                        (SDL_FPoint[]){{x + 3, y + 1},
                                       {x + 9, y + 1},
                                       {x + 12, y + 4},
                                       {x + 12, y + 13},
                                       {x + 3, y + 13},
                                       {x + 3, y + 1}},
                        6);
        fill(x + 9, y + 2, 1, 3, c);
        fill(x + 9, y + 4, 3, 1, c);
        fill(x + 5, y + 7, 5, 1, c);
        fill(x + 5, y + 10, 4, 1, c);
    }
}
// Paths use a 15px grid relative to the icon's top left.
static void stroke(float x, float y, SDL_FPoint *path, int count) {
    for (int i = 0; i < count; i++) {
        path[i].x += x;
        path[i].y += y;
    }
    SDL_RenderLines(renderer, path, count);
}

static void outline(float x, float y, float w, float h) {
    stroke(x, y, (SDL_FPoint[]){{1, 0}, {w - 2, 0}, {w - 1, 1}, {w - 1, h - 2}, {w - 2, h - 1},
                                {1, h - 1}, {0, h - 2}, {0, 1}, {1, 0}}, 9);
}

static bool navigation_icon(SLICE(name), float x, float y) {
    bool active = IS(name, "PlacesActive");
    bool nested = IS(name, "Nested");
    color(active ? 0x8bb4fa : nested ? 0xffcf5c : 0xabb7d2);
    if (nested) {
        // A lens beside a folder branching into two levels.
        outline(x + 1, y + 1, 9, 9);
        SDL_RenderLine(renderer, x + 9, y + 9, x + 13, y + 13);
        fill(x + 20, y + 1, 5, 3, 0xffcf5c);
        stroke(x + 20, y, (SDL_FPoint[]){{2, 4}, {2, 12}, {6, 12}}, 3);
        SDL_RenderLine(renderer, x + 22, y + 7, x + 26, y + 7);
        fill(x + 27, y + 6, 5, 3, 0xffcf5c);
        fill(x + 27, y + 11, 5, 3, 0xffcf5c);
    } else if (active || IS(name, "Places")) {
        if (active)
            outline(x - 4, y - 4, 24, 23);
        outline(x + 1, y + 1, 13, 13);
        SDL_RenderLine(renderer, x + 5, y + 2, x + 5, y + 12);
    } else if (IS(name, "Expand") || IS(name, "Restore")) {
        int d = IS(name, "Expand") ? 1 : -1;
        for (int i = -1; i <= 1; i += 2)
            for (int j = -1; j <= 1; j += 2) {
                float u = x + 7 + i * (4 + d * 2), v = y + 7 + j * (4 + d * 2);
                SDL_RenderLine(renderer, u, v, u - i * d * 4, v);
                SDL_RenderLine(renderer, u, v, u, v - j * d * 4);
            }
    } else if (IS(name, "Home")) {
        stroke(x, y, (SDL_FPoint[]){{1, 6}, {7, 1}, {13, 6}, {13, 13}, {9, 13}, {9, 8},
                                    {5, 8}, {5, 13}, {1, 13}, {1, 6}}, 10);
    } else if (IS(name, "Downloads")) {
        SDL_RenderLine(renderer, x + 7, y + 1, x + 7, y + 9);
        stroke(x, y, (SDL_FPoint[]){{3, 5}, {7, 9}, {11, 5}}, 3);
        stroke(x, y, (SDL_FPoint[]){{1, 9}, {1, 12}, {13, 12}, {13, 9}}, 4);
    } else if (IS(name, "Pictures")) {
        outline(x + 1, y + 2, 13, 11);
        SDL_RenderPoint(renderer, x + 5, y + 5);
        stroke(x, y, (SDL_FPoint[]){{1, 11}, {5, 7}, {8, 10}, {11, 7}, {13, 9}}, 5);
    } else if (IS(name, "Documents")) {
        stroke(x, y, (SDL_FPoint[]){{9, 1}, {3, 1}, {3, 13}, {12, 13}, {12, 4},
                                    {9, 1}, {9, 4}, {12, 4}}, 8);
        SDL_RenderLine(renderer, x + 5, y + 7, x + 10, y + 7);
        SDL_RenderLine(renderer, x + 5, y + 10, x + 9, y + 10);
    } else if (IS(name, "PlaceFolder")) {
        stroke(x, y, (SDL_FPoint[]){{1, 6}, {1, 3}, {2, 2}, {5, 2}, {7, 4}, {12, 4}, {13, 5},
                                    {13, 11}, {12, 12}, {2, 12}, {1, 11}, {1, 6}, {13, 6}}, 13);
    } else if (IS(name, "Drive")) {
        stroke(x, y, (SDL_FPoint[]){{1, 8}, {3, 2}, {11, 2}, {13, 8}, {13, 12},
                                    {1, 12}, {1, 8}, {13, 8}}, 8);
        SDL_RenderPoint(renderer, x + 3, y + 10);
        SDL_RenderPoint(renderer, x + 5, y + 10);
    } else if (IS(name, "USB")) {
        stroke(x, y, (SDL_FPoint[]){{4, 6}, {4, 1}, {10, 1}, {10, 6}}, 4);
        SDL_RenderPoint(renderer, x + 6, y + 3);
        SDL_RenderPoint(renderer, x + 8, y + 3);
        SDL_RenderRect(renderer, &(SDL_FRect){x + 3, y + 6, 9, 8});
    } else if (IS(name, "Phone")) {
        outline(x + 3, y, 9, 15);
        SDL_RenderLine(renderer, x + 6, y + 12, x + 8, y + 12);
    } else if (IS(name, "Network")) {
        SDL_RenderRect(renderer, &(SDL_FRect){x + 5, y + 1, 5, 4});
        SDL_RenderLine(renderer, x + 7, y + 4, x + 7, y + 7);
        stroke(x, y, (SDL_FPoint[]){{3, 10}, {3, 7}, {11, 7}, {11, 10}}, 4);
        SDL_RenderRect(renderer, &(SDL_FRect){x + 1, y + 10, 5, 4});
        SDL_RenderRect(renderer, &(SDL_FRect){x + 9, y + 10, 5, 4});
    } else if (IS(name, "Lock")) {
        stroke(x, y, (SDL_FPoint[]){{4, 6}, {4, 3}, {6, 1}, {8, 1}, {10, 3}, {10, 6}}, 6);
        outline(x + 2, y + 6, 11, 8);
        SDL_RenderLine(renderer, x + 7, y + 9, x + 7, y + 10);
    } else {
        return false;
    }
    return true;
}

void host_icon(SLICE(name), SLICE(file), const Rect *b) {
    if (!file_len && navigation_icon(name, name_len, b->x, b->y))
        return;
    char *n = copy_str(name, name_len), *f = copy_str(file, file_len);
    icon(n, f, b->x, b->y, false);
    SDL_free(n);
    SDL_free(f);
}
// A nested result leads with its folder in a quieter color. When space runs
// out the start of that folder goes first, so the name stays readable.
static bool path_label(const char *s, size_t n, float x, float y, float width, uint32_t c, uint32_t folder_color,
                       const uint32_t *marks, uint32_t hits, const Rect *active) {
    const char *slash = strrchr(s, '/');
    size_t split = slash ? (size_t)(slash - s) + 1 : 0, start = 0;
    int room = (int)((width + 0.5f) / ADVANCE), total = (int)text_cells(s, n, NULL);
    bool cut = total > room;
    if (split && cut) {
        Uint8 local[512], *cells = split <= sizeof local ? local : SDL_malloc(split);
        int left = cells ? (int)text_cells(s, split, cells) : 0;
        int spare = room - 1 - (total - left);
        if (!cells)
            start = split;
        while (start < split && (left > spare || !cells[start]))
            left -= cells[start++];
        if (cells != local)
            SDL_free(cells);
        if (spare >= 0) {
            draw_text("…", x, y, ADVANCE, REGULAR, folder_color);
            x += ADVANCE;
            width -= ADVANCE;
        }
    }
    for (int part = 0; part < 2; ++part) {
        size_t from = part ? split : start, to = part ? n : split;
        if (from >= to)
            continue;
        uint32_t local[1024], count = 0;
        for (uint32_t i = 0; i < hits; ++i)
            if (marks[i] >= from && marks[i] < to)
                local[count++] = marks[i] - (uint32_t)from;
        label(s + from, to - from, x, y, width, REGULAR, part ? c : folder_color, local, count, active);
        int used = (int)text_cells(s + from, to - from, NULL) * ADVANCE;
        x += used;
        width -= used;
    }
    return cut;
}
void format_bytes(char *out, size_t n, uint64_t bytes) {
    double v = (double)bytes;
    const char *units[] = {"B", "KB", "MB", "GB", "TB", "PB", "EB"};
    int unit = 0;
    while (v >= 1024 && unit < 6) {
        v /= 1024;
        unit++;
    }
    SDL_snprintf(out, n, (unit && v < 100) ? "%.1f %s" : "%.0f %s", v, units[unit]);
}
static void right(const char *s, int *x, float y, int w, uint32_t c) {
    int n = SDL_min(w, text_width(s, REGULAR));
    draw_text(s, *x - n, y, n, REGULAR, c);
    *x -= w + COLUMN_GAP;
}
bool host_row(uint64_t id, int i, const Rect *b, int flags) {
    rows_drawn = true;
    Listing *l = &listings[id];
    Entry entry = browser_entry(l->browser, i);
    Metadata meta = browser_metadata(l->browser, i);
    bool selected = host_picked(id, i), active = selected && (flags & 1);
    if (selected || (flags & 2))
        host_fill(b, active ? 0x8bb4fa : selected ? 0x30354c : 0x2b2e40);
    int x = b->x + 5, y = b->y + (b->h - 16) / 2, r = b->x + b->w - 5;
    const char *type = entry.directory ? "Folder" : browser_kind(entry.name);
    char *file = NULL;
    if ((flags & 32) && !strcmp(type, "Image"))
        file = joined(l->path, entry.name);
    icon(type, file, x, y, active);
    SDL_free(file);
    if (entry.symlink)
        draw_text("↗", x + 7, y, 12, REGULAR, active ? 0x1d2232 : 0xeaf3ff);
    uint32_t sub = active ? 0x253b61 : 0x959eb8;
    char buf[64];
    float text_y = b->y + (b->h - font_height) * 0.5f;
    int name_x = x + 22;
    // Leave room for at least twelve filename characters in a narrow split.
    int budget = r - name_x - 12 * ADVANCE;
    int field = 7 * ADVANCE + COLUMN_GAP;
    bool size = (flags & 4) && budget >= field;
    if (size)
        budget -= field;
    bool kind = (flags & 16) && budget >= field;
    if (kind)
        budget -= field;
    if ((flags & 8) && budget >= 5 * ADVANCE + COLUMN_GAP) {
        bool full_date = budget >= 10 * ADVANCE + COLUMN_GAP;
        buf[0] = 0;
        if (meta.modified > 0) {
            time_t ts = meta.modified;
            struct tm t;
#ifdef _WIN32
            localtime_s(&t, &ts);
#else
            localtime_r(&ts, &t);
#endif
            strftime(buf, sizeof buf, full_date ? "%Y-%m-%d" : "%m-%d", &t);
        }
        right(buf, &r, text_y, (full_date ? 10 : 5) * ADVANCE, sub);
    }
    if (size) {
        buf[0] = 0;
        if (!entry.directory && meta.size != UINT64_MAX)
            format_bytes(buf, sizeof buf, meta.size);
        right(buf, &r, text_y, 7 * ADVANCE, sub);
    }
    if (kind)
        right(type, &r, text_y, 7 * ADVANCE, sub);
    uint32_t marks[1024], hits = 0;
    size_t n = strlen(entry.label);
    if (*l->query)
        hits = (l->nested ? wb_path_marks : wb_marks)((const uint8_t *)l->query, strlen(l->query),
                                                      (const uint8_t *)entry.label, n, marks,
                                                      SDL_arraysize(marks));
    if (l->nested)
        return path_label(entry.label, n, name_x, text_y, r - name_x, active ? 0x151e32 : 0xd9ddef, sub, marks,
                          hits, active ? b : NULL);
    return label(entry.label, n, name_x, text_y, r - name_x, REGULAR, active ? 0x151e32 : 0xd9ddef, marks,
                 hits, active ? b : NULL);
}
void host_visual(const Rect *b, const Input *mouse, bool scrubbing) {
    preview_draw((SDL_FRect){b->x, b->y, b->w, b->h}, (SDL_FPoint){mouse->x, mouse->y}, scrubbing);
}
