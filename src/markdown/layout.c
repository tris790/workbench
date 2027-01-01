#include "internal.h"

static void clear(Layout *l) {
    if (!l->text)
        return;
    for (guint i = 0; i < l->rows->len; i++)
        g_free(row_at(l, i)->image);
    g_array_free(l->rows, TRUE);
    g_byte_array_free(l->styles, TRUE);
    g_string_free(l->text, TRUE);
    g_free(l->cells);
    *l = (Layout){0};
}

void md_invalidate(View *v, int first, int last) {
    if (last - first < CACHE) {
        for (int i = first; i <= last; i++)
            if (v->cache[i % CACHE].index == i)
                clear(&v->cache[i % CACHE]);
        return;
    }
    for (int i = 0; i < CACHE; i++) {
        Layout *l = v->cache + i;
        if (l->index >= first && l->index <= last)
            clear(l);
    }
}

static void emit(Layout *l, const char *text, int n, Uint8 style) {
    if (!n)
        return;
    g_string_append_len(l->text, text, n);
    g_byte_array_set_size(l->styles, l->text->len);
    memset(l->styles->data + l->text->len - n, style, n);
}

// Rendered code expands tabs. The source keeps them as single cells so that
// hit tests still map to file offsets.
static void code_text(Layout *l, const char *s, int n) {
    int column = 0;
    for (int i = 0; i < n; ++i) {
        if (s[i] == '\t') {
            int spaces = 4 - column % 4;
            g_string_append_len(l->text, "    ", spaces);
            column += spaces;
        } else {
            g_string_append_c(l->text, g_ascii_iscntrl(s[i]) ? ' ' : s[i]);
            column += (s[i] & 0xc0) != 0x80;
        }
    }
    g_byte_array_set_size(l->styles, l->text->len);
    if (l->text->len)
        memset(l->styles->data, BODY, l->text->len);
}

static const char *link_end(const char *begin, const char *limit) {
    int depth = 1;
    for (const char *p = begin; p < limit; p++) {
        if (*p == '(')
            ++depth;
        else if (*p == ')' && --depth == 0)
            return p;
    }
    return NULL;
}

// Transform just this visible line. Keep image destinations separate from
// the alt text so paths never occupy space in the rendered paragraph.
static void inline_text(Markdown *m, Layout *l, const char *s, int n, Uint8 base, GPtrArray *paths) {
    const char *end = s + n, *start = s, *close_bracket = NULL;
    while (s < end) {
        bool image = *s == '!' && s + 1 < end && s[1] == '[';
        if (image || *s == '[') {
            const char *name = s + 1 + image;
            const char *limit = name + MIN(16384, end - name);
            // Runs of unmatched '[' must not repeatedly scan the rest of a
            // paragraph. Only advance the cached delimiter as we pass it.
            if (!close_bracket || close_bracket < name) {
                close_bracket = memchr(name, ']', end - name);
                if (!close_bracket)
                    close_bracket = end;
            }
            const char *close = close_bracket;
            if (limit - close >= 2 && close[1] == '(') {
                const char *last = link_end(close + 2, limit);
                if (last) {
                    emit(l, start, s - start, base);
                    if (image && paths->len < 256) {
                        g_autofree char *dest = g_strndup(close + 2, last - close - 2);
                        char *path = md_image_path(m, dest);
                        g_ptr_array_add(paths, path ? path : g_strdup(""));
                        emit(l, "\n", 1, MARKER);
                        emit(l, name, close - name, MARKER);
                        emit(l, "\n", 1, MARKER);
                    } else
                        emit(l, name, close - name, LINK);
                    start = s = last + 1;
                    continue;
                }
                s = close;
            }
        } else if (*s == '`' || *s == '*' || (*s == '_' && (s == start || !g_ascii_isalnum(s[-1])))) {
            int count = (s + 1 < end && s[1] == *s) ? 2 : 1;
            const char *body = s + count;
            const char *close = memchr(body, *s, end - body);
            if (close && close > body && (count == 1 || (close + 1 < end && close[1] == *s))) {
                emit(l, start, s - start, base);
                emit(l, body, close - body, *s == '`' ? INLINE : count == 1 ? EMPHASIS : STRONG);
                start = s = close + count;
                continue;
            }
        } else if (*s == '\\' && s + 1 < end && g_ascii_ispunct(s[1])) {
            emit(l, start, s - start, base);
            start = s + 1;
            s += 2;
            continue;
        }
        s++;
    }
    emit(l, start, end - start, base);
}

static void format(Markdown *m, Layout *l, GPtrArray *paths, bool preview) {
    int index = l->index;
    Line *line = line_at(m, index);
    const char *p = m->text->str + line->start;
    int n = end_of(m, index) - line->start;
    if (line->block != PLAIN) {
        if (preview) {
            l->inset = m->code ? 0 : 12;
            if (line->block == OPEN) {
                while (n && (*p == ' ' || *p == '`' || *p == '~'))
                    ++p, --n;
                if (!n) {
                    p = "code";
                    n = 4;
                }
            } else if (line->block == CLOSE)
                return;
        }
        if (line->block == CODE) {
            if (preview)
                code_text(l, p, n);
            else
                emit(l, p, n, BODY);
            syntax_line(line->language, line->enter, l->text->str, l->text->len, l->styles->data);
        } else
            emit(l, p, n, MARKER);
        return;
    }

    Uint8 style = BODY;
    int prefix = 0, lead = 0;
    while (preview && lead < n && p[lead] == ' ')
        lead++;
    if (lead && n - lead >= 2 && strchr("-*+", p[lead]) && p[lead + 1] == ' ') {
        // Keep the indentation of nested lists.
        emit(l, p, lead, BODY);
        p += lead;
        n -= lead;
    }
    if (n > 1 && *p == '#') {
        int depth = 0;
        while (depth < n && p[depth] == '#')
            depth++;
        if (depth <= 6 && depth < n && p[depth] == ' ') {
            prefix = depth + 1;
            style = depth == 1 ? TITLE : SUBTITLE;
            l->title = preview && depth == 1;
        }
    } else if (n >= 2 && p[0] == '>' && p[1] == ' ') {
        prefix = 2;
        l->quote = preview;
        style = EMPHASIS;
        l->inset = preview ? 14 : 0;
    } else if (n >= 2 && strchr("-*+", *p) && p[1] == ' ') {
        prefix = 2;
        bool task = n >= 5 && p[2] == '[' && strchr(" xX", p[3]) && p[4] == ']';
        if (task)
            prefix = n >= 6 && p[5] == ' ' ? 6 : 5;
        if (preview) {
            const char *symbol = task ? (p[3] == ' ' ? "□ " : "✓ ") : "• ";
            emit(l, symbol, strlen(symbol), task && p[3] != ' ' ? STRING : CALL);
        }
    } else if (preview && n == 3 && (!memcmp(p, "---", 3) || !memcmp(p, "***", 3))) {
        l->rule = true;
        return;
    }
    if (preview)
        inline_text(m, l, p + prefix, n - prefix, style, paths);
    else {
        emit(l, p, prefix, MARKER);
        emit(l, p + prefix, n - prefix, style);
    }
}

static void append(Layout *l, int a, int b, int h, char *image) {
    Row row = {a, b, l->height, h, image};
    g_array_append_val(l->rows, row);
    l->height += h;
}

static void wrap(Markdown *m, Layout *l, bool preview, GPtrArray *paths) {
    int width = MAX(2, (l->width - l->inset * 2) / ADVANCE);
    int n = l->text->len;
    char *s = l->text->str;
    // Tabs remain single bytes in the source so hit tests map to the
    // original file. New indentation uses spaces aligned to four cells.
    for (int i = 0; i < n; ++i)
        if (s[i] == '\t')
            s[i] = ' ';
    l->cells = g_new0(Uint8, n + 1);
    text_cells(s, n, l->cells);
    int image = 0;
    for (int a = 0; a < n;) {
        if (s[a] == '\n') {
            int end = (int)(strchr(s + a + 1, '\n') - s);
            char *path = g_ptr_array_index(paths, image++);
            SDL_Texture *tex = md_image(m, path, NULL);
            int height = tex ? MIN(400, (int)((double)tex->h * MIN(l->width, tex->w) / tex->w)) : 56;
            append(l, a + 1, end, MAX(56, height) + 16, path);
            a = end + 1;
            continue;
        }
        int b = a, last_space = a, count = 0;
        while (b < n && s[b] != '\n' && count + l->cells[b] <= width) {
            count += l->cells[b];
            if (s[b++] == ' ')
                last_space = b;
        }
        if (b < n && s[b] != '\n' && last_space > a && l->cells[last_space])
            b = last_space;
        append(l, a, b, ROW, NULL);
        a = b;
    }
    if (!n)
        append(l, 0, 0, preview && line_at(m, l->index)->block == CLOSE ? 8 : ROW, NULL);
    if (l->title)
        l->height += 10;
}

Layout *md_layout(Markdown *m, int view, int i) {
    View *v = m->views + view;
    Layout *l = &v->cache[i % CACHE];
    int width = MAX(2 * ADVANCE, v->box.w - v->gutter - PAD);
    if (l->text && l->index == i && l->width == width)
        return l;
    clear(l);
    l->index = i;
    l->width = width;
    l->text = g_string_new(NULL);
    l->styles = g_byte_array_new();
    l->rows = g_array_new(FALSE, FALSE, sizeof(Row));
    g_autoptr(GPtrArray) paths = g_ptr_array_new();
    format(m, l, paths, view == PREVIEW);
    wrap(m, l, view == PREVIEW, paths);
    return l;
}

int md_row(Layout *l, int byte) {
    int lo = 0, hi = l->rows->len;
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (row_at(l, mid)->start <= byte)
            lo = mid;
        else
            hi = mid;
    }
    return lo;
}
