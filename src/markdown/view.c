#include "internal.h"

static const char *buttons[] = {"Edit", "Split", "Read"};
static const char *tips[] = {
    "Editor only", "Live preview", "Read · Ctrl+Shift+V", "Bold · Ctrl+B", "Italic · Ctrl+I",
    "Heading",     "List",         "Inline code",         "Code block",    "Link · Ctrl+K",
    "Image"};
static const Uint32 colors[] = {
    [BODY] = 0xd5daef,     [STRONG] = 0xf4f7ff,  [EMPHASIS] = 0xc9b5fa, [INLINE] = 0xeebc93,
    [LINK] = 0x8fbaff,     [MARKER] = 0x91a4ca,  [KEYWORD] = 0xc6a0ff,  [NUMBER] = 0xf0b081,
    [STRING] = 0x97d5aa,   [COMMENT] = 0x8494af, [CALL] = 0x8fc4ff,     [TITLE] = 0xa8c9ff,
    [SUBTITLE] = 0x9addd8, [TYPE] = 0x86d5dc,
};

static void fill(int x, int y, int w, int h, Uint32 color) {
    host_fill(&(Rect){x, y, w, h}, color);
}

static void label(const char *s, int x, int center, int width, int style, Uint32 color) {
    host_text((const Uint8 *)s, strlen(s), x, center, width, style, color);
}

static void clip(Rect box) {
    SDL_SetRenderClipRect(renderer, &(SDL_Rect){box.x, box.y, box.w, box.h});
}

static Rect button(Rect a, int i) {
    int step = MIN(64, MAX(20, (a.w - 12) / 3));
    int x = a.x + 6 + MIN(i, 3) * step;
    int w = step;
    if (i >= BOLD) {
        x += 12 + (i - BOLD) * 32;
        w = 32;
    }
    if (x + w > a.x + a.w)
        return (Rect){0};
    return (Rect){x, a.y + 4, w - 2, TOOLBAR - 9};
}

int md_tool_at(Markdown *m, Rect area, int x, int y) {
    int n = m->mode == READ ? BOLD : TOOL_COUNT;
    for (int i = 0; i < n; ++i)
        if (within(button(area, i), x, y))
            return i;
    return -1;
}

static void stroke(int x, int y, SDL_FPoint *points, int n) {
    for (int i = 0; i < n; ++i) {
        points[i].x += x;
        points[i].y += y;
    }
    SDL_RenderLines(renderer, points, n);
}

static void glyph(int tool, int x, int y, Uint32 color) {
    SDL_SetRenderDrawColor(renderer, color >> 16, color >> 8, color, 255);
    switch (tool) {
    case BOLD:
        label("B", x + 3, y + 8, 10, 1, color);
        label("B", x + 4, y + 8, 10, 1, color);
        break;
    case ITALIC:
        fill(x + 7, y + 2, 7, 1, color);
        fill(x + 2, y + 13, 7, 1, color);
        SDL_RenderLine(renderer, x + 5, y + 13, x + 10, y + 2);
        SDL_RenderLine(renderer, x + 6, y + 13, x + 11, y + 2);
        break;
    case HEADING:
        fill(x + 3, y + 2, 2, 12, color);
        fill(x + 11, y + 2, 2, 12, color);
        fill(x + 4, y + 7, 8, 2, color);
        break;
    case LIST:
        for (int i = 0; i <= 2; i++) {
            fill(x + 1, y + i * 5 + 2, 2, 2, color);
            fill(x + 6, y + i * 5 + 2, 9, 1, color);
        }
        break;
    case SNIPPET:
        stroke(x, y, (SDL_FPoint[]){{5, 3}, {0, 8}, {5, 13}}, 3);
        stroke(x, y, (SDL_FPoint[]){{11, 3}, {16, 8}, {11, 13}}, 3);
        SDL_RenderLine(renderer, x + 6, y + 14, x + 10, y + 2);
        break;
    case FENCE:
        SDL_RenderRect(renderer, &(SDL_FRect){x, y + 1, 17, 14});
        stroke(x, y, (SDL_FPoint[]){{3, 5}, {6, 8}, {3, 11}}, 3);
        fill(x + 8, y + 11, 5, 1, color);
        break;
    case HYPERLINK:
        stroke(x, y, (SDL_FPoint[]){{7, 5}, {11, 1}, {14, 1}, {15, 2}, {15, 5}, {11, 9}}, 6);
        stroke(x, y, (SDL_FPoint[]){{5, 7}, {1, 11}, {1, 14}, {2, 15}, {5, 15}, {9, 11}}, 6);
        SDL_RenderLine(renderer, x + 5, y + 11, x + 11, y + 5);
        break;
    case IMAGE_LINK:
        SDL_RenderRect(renderer, &(SDL_FRect){x + 1, y + 1, 15, 14});
        fill(x + 4, y + 4, 3, 3, color);
        stroke(x, y, (SDL_FPoint[]){{2, 12}, {5, 9}, {7, 11}, {11, 7}, {15, 11}}, 5);
        break;
    }
}

static void toolbar(Markdown *m, Rect a) {
    fill(a.x, a.y, a.w, TOOLBAR, 0x212333);
    fill(a.x, a.y + TOOLBAR - 1, a.w, 1, 0x303449);
    int right = a.x, center = a.y + TOOLBAR / 2;
    for (int i = 0; i < (m->mode == READ ? BOLD : TOOL_COUNT); ++i) {
        Rect b = button(a, i);
        if (!b.w)
            continue;
        if (i == BOLD)
            fill(b.x - 8, center - 8, 1, 16, 0x424961);
        bool active = m->mode == i;
        if (active || m->hot == i) {
            Uint32 bg = active ? 0x34486e : 0x303850;
            fill(b.x, b.y + 2, b.w, b.h - 4, bg);
            fill(b.x + 1, b.y + 1, b.w - 2, b.h - 2, bg);
            fill(b.x + 2, b.y, b.w - 4, b.h, bg);
        }
        Uint32 color = active ? 0xc3dbff : i == m->hot ? 0xf0f5ff : 0xadb8d2;
        if (i < BOLD) {
            const char *name = buttons[i];
            int w = text_width(name, 0);
            if (w > b.w) {
                name = i == EDIT ? "E" : i == SPLIT ? "S" : "R";
                w = ADVANCE;
            }
            label(name, b.x + (b.w - w) / 2, center, w, active, color);
        } else
            glyph(i, b.x + b.w / 2 - 8, center - 8, color);
        right = b.x + b.w;
    }
    if (m->hot >= 0 && a.x + a.w - right > 100)
        label(tips[m->hot], right + 10, center, a.x + a.w - right - 16, 0, 0x9dafd1);
}

void md_prepare(Markdown *m, Rect area) {
    Rect s = {area.x, area.y + TOOLBAR, area.w, MAX(0, area.h - TOOLBAR)}, p = s;
    if (m->mode == SPLIT) {
        if (s.w >= 780 || (s.h < 280 && s.w > 400)) {
            s.w = (s.w - 1) / 2;
            p.x += s.w + 1;
            p.w -= s.w + 1;
        } else {
            s.h = MAX(0, (s.h - 1) / 2);
            p.y += s.h + 1;
            p.h = MAX(0, p.h - s.h - 1);
        }
    }
    int digits = 1;
    for (int n = line_count(m); n >= 10; n /= 10)
        digits++;
    m->views[SOURCE].box = s;
    m->views[SOURCE].gutter = s.w < 200 ? PAD : 22 + MAX(2, digits) * ADVANCE;
    m->views[PREVIEW].box = p;
    m->views[PREVIEW].gutter = 18;
}

// Scroll positions are anchored to logical lines plus a sub-line pixel
// offset. Resizing, a late image decode or a long wrapped paragraph only
// reflows the visible neighborhood, never all the lines before it.
static void normalize(Markdown *m, int side) {
    View *v = m->views + side;
    int last = line_count(m) - 1;
    while (v->line > 0 && v->offset < 0) {
        --v->line;
        v->offset += md_layout(m, side, v->line)->height;
    }
    while (v->line < last) {
        int h = md_layout(m, side, v->line)->height;
        if (v->offset < h)
            break;
        v->offset -= h;
        ++v->line;
    }
    v->offset = MAX(0, v->offset);
    int room = MAX(ROW, v->box.h - 2 * PAD);
    double used = -v->offset;
    for (int i = v->line; i <= last && used < room; ++i)
        used += md_layout(m, side, i)->height;
    if (used < room) {
        v->offset -= room - used;
        while (v->line > 0 && v->offset < 0) {
            --v->line;
            v->offset += md_layout(m, side, v->line)->height;
        }
        v->offset = MAX(0, v->offset);
    }
}

void md_scroll(Markdown *m, int side, double amount) {
    View *v = m->views + side;
    v->offset += amount;
    normalize(m, side);
    if (side == SOURCE && m->mode == SPLIT) {
        View *p = m->views + PREVIEW;
        p->line = v->line;
        p->offset =
            v->offset * md_layout(m, PREVIEW, p->line)->height / md_layout(m, SOURCE, v->line)->height;
        normalize(m, PREVIEW);
    }
}

static void follow(Markdown *m, int side) {
    View *v = m->views + side;
    int index = md_line(m, m->caret);
    int room = MAX(ROW, v->box.h - 2 * PAD);
    Layout *source = md_layout(m, SOURCE, index);
    int r = md_row(source, m->caret - start_of(m, index));
    int row_y = row_at(source, r)->y;
    if (side == PREVIEW) {
        Layout *preview = md_layout(m, side, index);
        row_y = (int)((double)row_y * preview->height / source->height);
    }
    if (index < v->line) {
        v->line = index;
        v->offset = row_y;
    } else {
        double y = row_y - v->offset;
        for (int i = v->line; i < index && y < room; ++i)
            y += md_layout(m, side, i)->height;
        if (y < 0 || y + ROW > room) {
            v->line = index;
            v->offset = y < 0 ? row_y : row_y + ROW - room;
        }
    }
    normalize(m, side);
}

static int byte_at(Layout *l, Row *row, int x) {
    int at = row->start + host_hit((const Uint8 *)l->text->str + row->start, row->end - row->start, x);
    // A wrap boundary belongs to the following visual row.
    if (at == row->end && at < (int)l->text->len && at > row->start) {
        do
            --at;
        while (at > row->start && !l->cells[at]);
    }
    return at;
}

static int visual_row(Layout *l, int y) {
    int a = 0, b = l->rows->len;
    while (b - a > 1) {
        int mid = (a + b) / 2;
        if (row_at(l, mid)->y <= y)
            a = mid;
        else
            b = mid;
    }
    return a;
}

int md_hit(Markdown *m, int x, int y) {
    View *v = m->views + SOURCE;
    int dy = y - v->box.y - PAD + (int)v->offset;
    for (int i = v->line; i < line_count(m); ++i) {
        Layout *l = md_layout(m, SOURCE, i);
        if (dy < l->height) {
            Row *row = row_at(l, visual_row(l, dy));
            return start_of(m, i) + byte_at(l, row, x - v->box.x - v->gutter);
        }
        dy -= l->height;
    }
    return m->text->len;
}

int md_vertical(Markdown *m, int direction) {
    int i = md_line(m, m->caret);
    Layout *l = md_layout(m, SOURCE, i);
    int r = md_row(l, m->caret - start_of(m, i));
    Row *row = row_at(l, r);
    int caret = m->caret - start_of(m, i) - row->start;
    if (m->goal_x < 0)
        m->goal_x = host_caret((const Uint8 *)l->text->str + row->start, row->end - row->start, caret, caret,
                               &(Rect){0});
    r += direction;
    while (r < 0 || r >= (int)l->rows->len) {
        if (r < 0) {
            if (i == 0)
                return 0;
            l = md_layout(m, SOURCE, --i);
            r += l->rows->len;
        } else {
            if (i + 1 == line_count(m))
                return m->text->len;
            r -= l->rows->len;
            l = md_layout(m, SOURCE, ++i);
        }
    }
    return start_of(m, i) + byte_at(l, row_at(l, r), m->goal_x);
}

static void render_image(Markdown *m, Layout *l, Row *row, int x, int y) {
    bool pending;
    SDL_Texture *texture = *row->image ? md_image(m, row->image, &pending) : NULL;
    if (texture) {
        double ratio = MIN(1., MIN((double)l->width / texture->w, (double)(row->h - 16) / texture->h));
        float w = texture->w * ratio, h = texture->h * ratio;
        SDL_FRect dest = {x, y + (row->h - h) / 2, w, h};
        SDL_RenderTexture(renderer, texture, NULL, &dest);
        return;
    }
    fill(x, y + 6, l->width, row->h - 12, 0x272a3d);
    const char *hint = !*row->image ? "Local images only" : pending ? "Loading image…" : "Image unavailable";
    label(hint, x + 10, y + row->h / 2 - (row->start < row->end ? 11 : 0), l->width - 20, 0, 0x9aadd3);
    host_text((const Uint8 *)l->text->str + row->start, row->end - row->start, x + 10, y + row->h / 2 + 11,
              l->width - 20, 0, 0xc7d3ed);
}

static void paint_text(Layout *l, Row *r, int x, int y) {
    for (int i = r->start; i < r->end;) {
        int style = l->styles->data[i];
        int end = i + 1, cols = l->cells[i];
        while (end < r->end && (l->styles->data[end] == style || !l->cells[end]))
            cols += l->cells[end++];
        int w = cols * ADVANCE;
        bool bold = style == STRONG || style == TITLE || style == SUBTITLE || style == KEYWORD;
        if (style == INLINE)
            fill(x, y + 1, w, ROW - 2, 0x343044);
        if (style == LINK)
            fill(x, y + ROW - 3, w, 1, 0x607db3);
        host_text((const Uint8 *)l->text->str + i, end - i, x, y + ROW / 2, w, bold, colors[style]);
        x += w;
        i = end;
    }
}

// Highlight the part of a selection on this row and return the caret position.
static int paint_selection(Layout *l, Row *r, int from, int to, bool last, Cursor c, int x, int y) {
    const char *text = l->text->str + r->start;
    int px = x + host_caret((const Uint8 *)text, to - from, CLAMP(c.caret, from, to) - from,
                            CLAMP(c.anchor, from, to) - from, &(Rect){x, y + 1, l->width, ROW - 2});
    if (last && MIN(c.anchor, c.caret) <= to && MAX(c.anchor, c.caret) > to)
        fill(x + text_cells(text, to - from, NULL) * ADVANCE, y + 1, ADVANCE, ROW - 2, 0x476397);
    return px;
}

static void paint_row(Markdown *m, Layout *l, int side, int row, int x, int y, bool active) {
    Row *r = row_at(l, row);
    if (r->image) {
        render_image(m, l, r, x, y);
        return;
    }
    if (side == PREVIEW) {
        paint_text(l, r, x + l->inset, y);
        return;
    }

    int index = l->index;
    int from = start_of(m, index) + r->start, to = start_of(m, index) + r->end;
    bool last = row + 1 == (int)l->rows->len;
    bool current = m->caret >= from && (m->caret < to || (last && m->caret == to));
    View *v = m->views + SOURCE;
    if (current && m->focused)
        fill(v->box.x, y, v->box.w, ROW, 0x262b40);
    if (!row && v->gutter > PAD) {
        char buf[16];
        int n = SDL_snprintf(buf, sizeof buf, "%d", index + 1);
        label(buf, x - 14 - n * ADVANCE, y + ROW / 2, n * ADVANCE, 0, active ? 0x94b2e8 : 0x6c7795);
    }
    int px = x, near = md_cursor_from(m->extra, from);
    for (int i = near; i < (int)m->extra->len; ++i) {
        Cursor c = cursor_at(m->extra, i);
        if (MIN(c.caret, c.anchor) > to)
            break;
        if (c.caret != c.anchor)
            paint_selection(l, r, from, to, last, c, x, y);
    }
    if (current ||
        (m->caret != m->anchor && MAX(m->caret, m->anchor) >= from && MIN(m->caret, m->anchor) <= to))
        px = paint_selection(l, r, from, to, last, (Cursor){m->caret, m->anchor, -1}, x, y);
    if (m->text->len == 0)
        label("Write Markdown…", x + 3, y + ROW / 2, l->width - 3, 0, 0x7986a3);
    paint_text(l, r, x, y);
    for (int i = near; m->focused && m->blink && i < (int)m->extra->len; ++i) {
        Cursor c = cursor_at(m->extra, i);
        if (MIN(c.caret, c.anchor) > to)
            break;
        if (c.caret >= from && (c.caret < to || (last && c.caret == to)))
            fill(paint_selection(l, r, from, to, false, (Cursor){c.caret, c.caret, -1}, x, y), y + 2, 2,
                 ROW - 4, 0xa6c7ff);
    }
    if (current && m->focused) {
        if (m->composition) {
            int w = MIN(text_width(m->composition, 0), v->box.x + v->box.w - px);
            fill(px, y, w, ROW, 0x354362);
            label(m->composition, px, y + ROW / 2, w, 0, 0xffffff);
            fill(px, y + ROW - 2, w, 1, 0xa6c7ff);
            px += w;
        }
        if (m->blink)
            fill(px, y + 2, 2, ROW - 4, 0xa6c7ff);
        host_ime(&(Rect){px, y, 1, ROW});
    }
}

static void paint_view(Markdown *m, int side) {
    View *v = m->views + side;
    Rect box = v->box;
    if (box.w <= 0 || box.h <= 0)
        return;
    bool preview = side == PREVIEW;
    // The preview pane sets its own clip and background.
    if (!m->viewer) {
        clip(box);
        host_fill(&box, preview ? 0x1b1d2b : 0x1d1e2a);
    }
    if (m->reveal)
        follow(m, side);
    else
        normalize(m, side);
    int x = box.x + v->gutter;
    int y = box.y + PAD - (int)v->offset;
    int bottom = box.y + box.h;
    int caret_line = md_line(m, m->caret);
    double end = v->line;
    for (int i = v->line; i < line_count(m) && y < bottom; ++i) {
        Layout *l = md_layout(m, side, i);
        int left = preview ? x : x - 4;
        if (!m->code && line_at(m, i)->block != PLAIN) {
            fill(left, y, l->width + x - left, l->height, 0x151824);
            if (preview)
                fill(left, y, 2, l->height, 0x53577d);
        }
        if (l->quote)
            fill(left, y + 1, 3, l->height - 2, 0x8273b3);
        if (l->rule || l->title)
            fill(left, y + (l->title ? l->height - 6 : ROW / 2), l->width, 1, 0x3f4d68);
        for (int r = visual_row(l, box.y - y); r < (int)l->rows->len; ++r) {
            int yy = y + row_at(l, r)->y;
            if (yy >= bottom)
                break;
            paint_row(m, l, side, r, x, yy, caret_line == i);
        }
        if (y < bottom - PAD)
            end = i + MIN(1., (double)(bottom - PAD - y) / l->height);
        y += l->height;
    }
    if (preview && !m->viewer && !m->text->len) {
        label("Live preview", x, box.y + PAD + ROW / 2, box.w - v->gutter - PAD, 1, 0x8193b7);
        if (box.w >= 340)
            label("Drop an image or type ![](path)", x, box.y + PAD + ROW + ROW / 2, box.w - v->gutter - PAD,
                  0, 0x717d98);
    }
    v->thumb = (Rect){0};
    double start = v->line + v->offset / md_layout(m, side, v->line)->height;
    double total = line_count(m);
    if (box.h > 28 && (start > 0 || end < total || y > bottom - PAD)) {
        int h = CLAMP((int)((end - start) / total * box.h), 20, box.h - 4);
        v->scroll_range = MAX(0.001, total - end + start);
        int top = (int)((box.h - h) * start / v->scroll_range);
        v->thumb = (Rect){box.x + box.w - 9, box.y + top, 9, h};
        fill(v->thumb.x + 2, v->thumb.y, 4, h, 0x515875);
    }
}

void markdown_draw(Markdown *m, Rect area, bool focused) {
    bool clipped = SDL_RenderClipEnabled(renderer);
    SDL_Rect prior;
    SDL_GetRenderClipRect(renderer, &prior);
    clip(area);
    host_fill(&area, 0x3b4058);
    md_prepare(m, area);
    m->focused = focused;
    toolbar(m, area);
    if (m->mode != READ)
        paint_view(m, SOURCE);
    if (m->mode != EDIT)
        paint_view(m, PREVIEW);
    m->reveal = false;
    SDL_SetRenderClipRect(renderer, clipped ? &prior : NULL);
}

void markdown_view(Markdown *m, Rect area) {
    View *v = &m->views[PREVIEW];
    v->box = area;
    v->gutter = m->code ? 9 : 18;
    paint_view(m, PREVIEW);
    m->reveal = false;
}

void markdown_scroll(Markdown *m, int lines) {
    if (m->views[PREVIEW].box.h > 0)
        md_scroll(m, PREVIEW, (double)lines * ROW);
}

bool markdown_tick(Markdown *m) {
    bool redraw = md_images_tick(m);
    Uint64 now = SDL_GetTicks();
    if (m->focused && m->mode != READ && now >= m->blink_at) {
        m->blink_at = now + 550;
        m->blink = !m->blink;
        redraw = true;
    }
    if (m->notice_until && m->notice_until <= now) {
        m->notice_until = 0;
        redraw = true;
    }
    return redraw;
}

const char *markdown_status(Markdown *m) {
    if (m->notice_until)
        return m->notice;
    if (m->extra->len) {
        SDL_snprintf(m->status, sizeof m->status, "%u cursors", m->extra->len + 1);
        return m->status;
    }

    int i = md_line(m, m->caret);
    int col = text_cells(m->text->str + start_of(m, i), m->caret - start_of(m, i), NULL);
    SDL_snprintf(m->status, sizeof m->status, "Ln %d, Col %d", i + 1, col + 1);
    return m->status;
}
