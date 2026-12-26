// Contextual shaping and system font fallback for text the SDL atlas cannot
// draw one glyph at a time. Only visible, clipped lines become SDL textures.
#include "unicode.h"
#include "bridge.h"
#include <pango/pangocairo.h>
#include <math.h>
#include <string.h>

static PangoContext *context;
static PangoFontDescription *faces[2];

typedef struct {
    SDL_Texture *texture;
    char *text;
    Uint32 *marks;
    size_t length;
    unsigned hits;
    bool active;
    Uint64 used;
    int style, start, width;
    Uint32 color;
} Line;

static Line cache[128];
static Uint64 clock_tick;
static size_t pixels;
enum { MAX_PIXELS = 4 * 1024 * 1024 };

static void release(Line *line) {
    if (line->texture) {
        pixels -= line->texture->w * line->texture->h;
        SDL_DestroyTexture(line->texture);
    }
    SDL_free(line->text);
    SDL_free(line->marks);
    *line = (Line){0};
}

void unicode_shutdown(void) {
    for (size_t i = 0; i < SDL_arraysize(cache); ++i)
        release(cache + i);
    for (int i = 0; i < 2; ++i)
        g_clear_pointer(&faces[i], pango_font_description_free);
    g_clear_object(&context);
}

static void init_fonts(void) {
    PangoFontMap *map = pango_cairo_font_map_new();
    for (int i = 0; i < 2; ++i) {
#if PANGO_VERSION_CHECK(1, 56, 0)
        char *path = NULL;
        SDL_asprintf(&path, "%sassets/JetBrainsMono-%s.ttf", SDL_GetBasePath(), i ? "SemiBold" : "Regular");
        if (path)
            pango_font_map_add_font_file(map, path, NULL);
        SDL_free(path);
#endif
        faces[i] = pango_font_description_new();
        pango_font_description_set_family(faces[i], "JetBrains Mono,Noto Sans Arabic,monospace");
        pango_font_description_set_absolute_size(faces[i], FONT_SIZE * scale * PANGO_SCALE);
        pango_font_description_set_weight(faces[i], i ? PANGO_WEIGHT_SEMIBOLD : PANGO_WEIGHT_NORMAL);
    }
    context = pango_font_map_create_context(map);
    pango_context_set_base_dir(context, PANGO_DIRECTION_LTR);
    g_object_unref(map);
}

static int span_width(const Uint8 *cells, int start, int end) {
    int columns = 0;
    for (int i = start; i < end; ++i)
        columns += cells[i];
    return columns * ADVANCE;
}

static PangoLayout *shape(const char *text, size_t length, const Uint8 *cells, int style) {
    if (!context)
        init_fonts();
    PangoLayout *layout = pango_layout_new(context);
    pango_layout_set_font_description(layout, faces[style]);
    pango_layout_set_single_paragraph_mode(layout, TRUE);
    pango_layout_set_auto_dir(layout, FALSE);
    PangoAttrList *attributes = pango_attr_list_new();
    pango_attr_list_insert(attributes, pango_attr_font_features_new("liga=0,clig=0,calt=0,kern=0"));
    pango_layout_set_attributes(layout, attributes);
    pango_attr_list_unref(attributes);
    pango_layout_set_text(layout, text, (int)length);

    // Center full-width glyphs in two cells, without stretching ideographs
    // or disturbing the relative positions of combining accents.
    PangoLayoutLine *line = pango_layout_get_line(layout, 0);
    for (GSList *node = line->runs; node; node = node->next) {
        PangoGlyphItem *run = node->data;
        PangoGlyphString *glyphs = run->glyphs;
        for (int i = 0; i < glyphs->num_glyphs; ++i) {
            int offset = run->item->offset + glyphs->log_clusters[i];
            PangoGlyphGeometry *g = &glyphs->glyphs[i].geometry;
            int target = (int)(2 * ADVANCE * scale * PANGO_SCALE);
            if (cells[offset] == 2 && g->width > 0 && g->width < target) {
                g->x_offset += (target - g->width) / 2;
                g->width = target;
            }
        }
    }
    return layout;
}

// Pango supplies visual order and byte-to-glyph positions. Fit connected
// scripts as a unit, so their letters stay joined on the fixed grid.
typedef struct {
    PangoGlyphItem *shaped;
    int start, end, left, width, advance;
} Run;

static Run next_run(GSList *node, const Uint8 *cells, int *x) {
    PangoGlyphItem *item = node->data;
    int start = item->item->offset, end = start + item->item->length;
    Run r = {item, start, end, *x, span_width(cells, start, end), pango_glyph_string_get_width(item->glyphs)};
    *x += r.width;
    return r;
}

static int run_x(const Run *r, const char *text, int index) {
    PangoItem *item = r->shaped->item;
    bool rtl = item->analysis.level & 1;
    if (index <= r->start || !r->advance)
        return r->left + (rtl ? r->width : 0);
    if (index >= r->end)
        return r->left + (rtl ? 0 : r->width);
    int x;
    pango_glyph_string_index_to_x(r->shaped->glyphs, text + r->start, item->length, &item->analysis,
                                  index - r->start, FALSE, &x);
    return r->left + (int)round((double)x * r->width / r->advance);
}

// Share visual hit testing and selection geometry with the renderer. The
// editor retains logical UTF-8 offsets, even across bidirectional runs.
static int edit_position(const char *text, int length, int caret, int anchor, const Rect *box, int hit) {
    g_autofree Uint8 *cells = g_malloc(length + 1);
    int width = text_cells(text, length, cells) * ADVANCE;
    if (hit >= width)
        return length;
    int lo = SDL_min(caret, anchor), hi = SDL_max(caret, anchor);
    if (!needs_shaping(text, length, cells, 0)) {
        if (hit >= 0) {
            int i = 0;
            while (i < length && hit >= ADVANCE / 2) {
                do {
                    ++i;
                } while (i < length && !cells[i]);
                hit -= ADVANCE;
            }
            return i;
        }
        if (lo != hi)
            host_fill(&(Rect){box->x + span_width(cells, 0, lo), box->y, span_width(cells, lo, hi), box->h},
                      0x476397);
        return span_width(cells, 0, caret);
    }
    g_autoptr(PangoLayout) layout = shape(text, length, cells, 0);
    PangoLayoutLine *line = pango_layout_get_line_readonly(layout, 0);
    int x = 0, position = width;
    for (GSList *node = line->runs; node; node = node->next) {
        Run r = next_run(node, cells, &x);
        if (hit >= r.left && hit < x) {
            // Pango hit tests scalars. Snap to the nearer edge of the
            // entire grapheme, even for sequences split across fonts.
            PangoItem *item = r.shaped->item;
            int index = 0, trailing;
            if (r.advance)
                pango_glyph_string_x_to_index(r.shaped->glyphs, text + r.start, item->length, &item->analysis,
                                              (int)((double)(hit - r.left) * r.advance / r.width), &index,
                                              &trailing);
            int at = SDL_clamp(r.start + index, r.start, r.end - 1);
            while (at > 0 && !cells[at])
                --at;
            int next = at + 1;
            while (next < length && !cells[next])
                ++next;
            int a = run_x(&r, text, at), b = run_x(&r, text, next);
            return abs(hit - a) < abs(hit - b) ? at : next;
        }
        if (caret >= r.start && (caret < r.end || (caret == length && r.end == length)))
            position = run_x(&r, text, caret);
        if (lo != hi && lo < r.end && hi > r.start) {
            int a = run_x(&r, text, lo), b = run_x(&r, text, hi);
            host_fill(&(Rect){box->x + SDL_min(a, b), box->y, abs(b - a), box->h}, 0x476397);
        }
    }
    return hit >= 0 ? length : position;
}

int host_caret(SLICE(text), uint64_t caret, uint64_t anchor, const Rect *box) {
    return edit_position((const char *)text, (int)text_len, (int)caret, (int)anchor, box, -1);
}

uint64_t host_hit(SLICE(text), int x) {
    return edit_position((const char *)text, (int)text_len, 0, 0, NULL, SDL_max(0, x));
}

static void ink(cairo_t *cr, Uint32 color) {
    cairo_set_source_rgb(cr, (color >> 16 & 255) / 255., (color >> 8 & 255) / 255., (color & 255) / 255.);
}

static void paint_run(cairo_t *cr, const Run *r, float height, Uint32 color) {
    PangoGlyphItem *run = r->shaped;
    PangoRectangle extents;
    pango_glyph_string_extents(run->glyphs, run->item->analysis.font, &extents, NULL);
    if (!r->width || !r->advance || !extents.height)
        return;
    double sx = r->width * scale * PANGO_SCALE / r->advance;
    double sy = fmin(1., height * scale * PANGO_SCALE / extents.height);
    double top = -sy * extents.y / PANGO_SCALE;
    double bottom = height * scale - sy * (extents.y + extents.height) / PANGO_SCALE;
    double baseline = SDL_clamp((height + FONT_SIZE * .65) * .5 * scale, top, bottom);
    cairo_save(cr);
    cairo_translate(cr, r->left * scale, round(baseline));
    cairo_scale(cr, sx, sy);
    ink(cr, color);
    cairo_move_to(cr, 0, 0);
    pango_cairo_show_glyph_string(cr, run->item->analysis.font, run->glyphs);
    cairo_restore(cr);
}

static void paint_line(cairo_t *cr, PangoLayout *layout, const Uint8 *cells, float height, Uint32 color,
                       const Uint32 *marks, unsigned hits, bool active) {
    PangoLayoutLine *line = pango_layout_get_line_readonly(layout, 0);
    const char *text = pango_layout_get_text(layout);
    int left = 0;
    for (GSList *node = line->runs; node; node = node->next) {
        Run r = next_run(node, cells, &left);
        paint_run(cr, &r, height, color);
        if (!hits)
            continue;

        // Highlight whole graphemes without breaking the shaping context.
        cairo_save(cr);
        for (unsigned i = 0; i < hits; ++i) {
            int at = (int)marks[i];
            if (at < r.start || at >= r.end)
                continue;
            while (at > r.start && !cells[at])
                --at;
            int next = at + 1;
            while (next < r.end && !cells[next])
                ++next;
            while (i + 1 < hits && (int)marks[i + 1] < next)
                ++i;
            int a = run_x(&r, text, at), b = run_x(&r, text, next);
            cairo_rectangle(cr, SDL_min(a, b) * scale, 0, abs(a - b) * scale, height * scale);
        }
        cairo_clip(cr);
        paint_run(cr, &r, height, active ? 0x101f3e : 0xb0d2ff);
        if (active) {
            ink(cr, color);
            cairo_rectangle(cr, 0, (height - 1) * scale, left * scale, scale);
            cairo_fill(cr);
        }
        cairo_restore(cr);
    }
}

static Line *oldest(void) {
    Line *slot = cache;
    for (size_t i = 1; i < SDL_arraysize(cache); ++i)
        if (cache[i].used && (!slot->used || cache[i].used < slot->used))
            slot = cache + i;
    return slot;
}

bool draw_unicode(const char *text, size_t length, const Uint8 *cells, int columns, float x, float y,
                  float height, int style, Uint32 color, const Uint32 *marks, unsigned hits, bool active) {
    int start = 0, width = columns * ADVANCE;
    if (SDL_RenderClipEnabled(renderer)) {
        SDL_Rect clip;
        SDL_GetRenderClipRect(renderer, &clip);
        start = SDL_max(0, (int)(clip.x - x));
        width = SDL_min(width, (int)ceilf(clip.x + clip.w - x)) - start;
        if (width <= 0)
            return true;
    }
    size_t mark_bytes = hits * sizeof(*marks);
    Line *slot = NULL, *vacant = NULL;
    for (size_t i = 0; i < SDL_arraysize(cache); ++i) {
        Line *l = cache + i;
        if (!l->texture)
            vacant = l;
        else if (l->color == color && l->style == style && l->width == width && l->start == start &&
                 l->length == length && l->hits == hits && !memcmp(l->text, text, length) &&
                 (!hits || (l->active == active && !memcmp(l->marks, marks, mark_bytes)))) {
            slot = l;
            break;
        }
    }
    if (!slot) {
        int w = (int)ceilf(width * scale), h = (int)ceilf(height * scale);
        SDL_Texture *texture =
            SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, w, h);
        if (!texture)
            return false;
        cairo_surface_t *image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
        cairo_t *cr = cairo_create(image);
        cairo_translate(cr, -start * scale, 0);
        PangoLayout *layout = shape(text, length, cells, style);
        paint_line(cr, layout, cells, height, color, marks, hits, active);
        g_object_unref(layout);
        cairo_destroy(cr);
        cairo_surface_flush(image);
        bool ok = cairo_surface_status(image) == CAIRO_STATUS_SUCCESS &&
                  SDL_UpdateTexture(texture, NULL, cairo_image_surface_get_data(image),
                                    cairo_image_surface_get_stride(image));
        cairo_surface_destroy(image);
        if (!ok) {
            SDL_DestroyTexture(texture);
            return false;
        }
        SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
        SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
        slot = vacant ? vacant : oldest();
        release(slot);
        *slot = (Line){.texture = texture,
                       .text = copy_str((const Uint8 *)text, length),
                       .marks = hits ? SDL_malloc(mark_bytes) : NULL,
                       .length = length,
                       .hits = hits,
                       .active = active,
                       .style = style,
                       .start = start,
                       .width = width,
                       .color = color};
        if (slot->marks)
            SDL_memcpy(slot->marks, marks, mark_bytes);
        pixels += w * h;
    }
    slot->used = ++clock_tick;
    SDL_FRect dest = {roundf((x + start) * scale) / scale, roundf(y * scale) / scale,
                      slot->texture->w / scale, slot->texture->h / scale};
    SDL_RenderTexture(renderer, slot->texture, NULL, &dest);
    if (!slot->text || (hits && !slot->marks))
        release(slot);
    while (pixels > MAX_PIXELS)
        release(oldest());
    return true;
}
