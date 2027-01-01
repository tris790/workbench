#include "internal.h"

enum { SELECTING = 1, DRAG_SOURCE, DRAG_PREVIEW };

// Walk the selections in document order while building one change for all.
#define EACH(all, i, a, b)                                                                                   \
    for (int i = 0, a, b;                                                                                    \
         i < (int)(all)->len && (a = MIN(cursor_at(all, i).caret, cursor_at(all, i).anchor),                 \
                                b = MAX(cursor_at(all, i).caret, cursor_at(all, i).anchor), true);           \
         ++i)

static bool insert(Markdown *m, const char *s, bool typing) {
    size_t n = strlen(s);
    if (n * (m->extra->len + 1) > 16u << 20) {
        md_notice(m, "Note limit reached");
        return false;
    }
    if (!g_utf8_validate(s, n, NULL))
        return false;
    int main;
    g_autoptr(GArray) all = md_cursors(m, &main);
    Change c = md_change();
    EACH(all, i, a, b) {
        md_change_add(&c, a, b, s, n);
    }
    return md_apply(m, c, main, typing);
}

// A clipboard with one line per cursor, such as a copy from as many cursors,
// gives each its own line. Anything else goes to every cursor.
static bool paste(Markdown *m, const char *s) {
    guint lines = 1;
    size_t n = strlen(s);
    if (n && s[n - 1] == '\n')
        --n;
    for (const char *p = s; (p = memchr(p, '\n', s + n - p)); ++p)
        ++lines;
    if (lines == 1 || lines != m->extra->len + 1 || !g_utf8_validate(s, n, NULL))
        return insert(m, s, false);
    int main;
    g_autoptr(GArray) all = md_cursors(m, &main);
    Change c = md_change();
    const char *limit = s + n;
    EACH(all, i, a, b) {
        const char *end = memchr(s, '\n', limit - s);
        end = end ? end : limit;
        md_change_add(&c, a, b, s, end - s - (end > s && end[-1] == '\r'));
        s = MIN(end + 1, limit);
    }
    return md_apply(m, c, main, false);
}

static bool copy(Markdown *m) {
    int main;
    g_autoptr(GArray) all = md_cursors(m, &main);
    g_autoptr(GString) text = g_string_new(NULL);
    bool any = false;
    EACH(all, i, a, b) {
        if (a == b)
            continue;
        if (any)
            g_string_append(text, m->crlf ? "\r\n" : "\n");
        g_string_append_len(text, m->text->str + a, b - a);
        any = true;
    }
    return any && SDL_SetClipboardText(text->str);
}

static bool erase(Markdown *m, int direction, bool word) {
    int main;
    g_autoptr(GArray) all = md_cursors(m, &main);
    Change c = md_change();
    EACH(all, i, a, b) {
        int other = a == b ? md_move(m, a, direction, word) : a;
        md_change_add(&c, MIN(a, other), MAX(b, other), "", 0);
    }
    return md_apply(m, c, main, false);
}

static bool newline(Markdown *m) {
    int main;
    g_autoptr(GArray) all = md_cursors(m, &main);
    g_autoptr(GString) text = g_string_new(NULL);
    Change c = md_change();
    EACH(all, i, a, b) {
        int start = start_of(m, md_line(m, a)), end = start;
        while (end < a && (m->text->str[end] == ' ' || m->text->str[end] == '\t'))
            end++;
        g_string_assign(text, m->crlf ? "\r\n" : "\n");
        g_string_append_len(text, m->text->str + start, end - start);
        md_change_add(&c, a, b, text->str, text->len);
    }
    return md_apply(m, c, main, false);
}

// Carets sharing a line continue from the previous one's column, which also
// avoids measuring a long line again for each.
static bool indent(Markdown *m) {
    int main, line = -1, column = 0, from = 0;
    g_autoptr(GArray) all = md_cursors(m, &main);
    Change c = md_change();
    EACH(all, i, a, b) {
        int next = md_line(m, a);
        if (next != line) {
            line = next;
            column = 0;
            from = start_of(m, line);
        }
        column += text_cells(m->text->str + from, a - from, NULL);
        int n = 4 - column % 4;
        md_change_add(&c, a, b, "    ", n);
        column += n;
        from = b;
    }
    return md_apply(m, c, main, false);
}

static void switch_mode(Markdown *m, int mode) {
    if (m->mode != READ)
        m->previous = m->mode;
    m->mode = mode;
    m->hot = -1;
    if (mode != READ)
        md_reveal(m);
}

// Apply a change that keeps its own selections instead of trailing carets.
static void apply_keeping(Markdown *m, Change c, GArray *all, int main) {
    if (!md_apply(m, c, main, false)) {
        g_array_free(all, TRUE);
        return;
    }
    for (guint i = 0; i < all->len; ++i) {
        Cursor *k = &cursor_at(all, i);
        *k = (Cursor){md_snap(m, k->caret), md_snap(m, k->anchor), -1};
    }
    md_set_cursors(m, all, main);
}

// Toggle a mark or remove indentation once per line, however many carets it
// has. Selections keep covering the same text.
static void edit_lines(Markdown *m, int tool) {
    int main, previous = -1, shift = 0, done = 0;
    const char *mark = tool == LIST ? "- " : tool == HEADING ? "# " : NULL;
    bool remove = true;
    GArray *all = md_cursors(m, &main);
    Change c = md_change();
    EACH(all, i, a, b) {
        int line = md_line(m, a), start = start_of(m, line), end = start;
        if (line == previous)
            continue;
        const char *s = m->text->str;
        if (mark) {
            bool marked = g_str_has_prefix(s + start, mark);
            if (previous < 0)
                remove = marked;
            if (marked == remove)
                md_change_add(&c, start, start + (marked ? 2 : 0), mark, marked ? 0 : 2);
        } else {
            int limit = MIN(end_of(m, line), start + 4);
            while (end < limit && s[end] == ' ')
                ++end;
            if (end == start && s[start] == '\t')
                ++end;
            if (end > start)
                md_change_add(&c, start, end, "", 0);
        }
        previous = line;
    }
    EACH(all, i, a, b) {
        int ends[] = {a, b};
        for (int k = 0; k < 2; ++k) {
            Part *p = NULL;
            for (; done < (int)c.parts->len; ++done) {
                p = &g_array_index(c.parts, Part, done);
                if (ends[k] < p->at + p->removed)
                    break;
                shift += p->added - p->removed;
                p = NULL;
            }
            ends[k] = (p ? MIN(ends[k], p->at) : ends[k]) + shift;
        }
        cursor_at(all, i) = (Cursor){ends[1], ends[0], -1};
    }
    apply_keeping(m, c, all, main);
}

// Insert a ready-to-fill Markdown construct, preserving a selection inside
// it. With no selection the caret lands in the first editable field.
static void format(Markdown *m, int tool) {
    if (tool <= READ) {
        switch_mode(m, tool);
        return;
    }
    if (tool == LIST || tool == HEADING) {
        edit_lines(m, tool);
        return;
    }
    const char *before = "", *after = "";
    switch (tool) {
    case BOLD:
        before = after = "**";
        break;
    case ITALIC:
        before = after = "*";
        break;
    case SNIPPET:
        before = after = "`";
        break;
    case FENCE:
        before = m->crlf ? "```\r\n" : "```\n";
        after = m->crlf ? "\r\n```" : "\n```";
        break;
    case HYPERLINK:
        before = "[";
        after = "]()";
        break;
    case IMAGE_LINK:
        before = "![";
        after = "]()";
        break;
    default:
        return;
    }
    int main, shift = 0;
    GArray *all = md_cursors(m, &main);
    g_autoptr(GString) text = g_string_new(NULL);
    const char *line_break = m->crlf ? "\r\n" : "\n";
    Change c = md_change();
    EACH(all, i, a, b) {
        g_string_truncate(text, 0);
        if (tool == FENCE && a > start_of(m, md_line(m, a)))
            g_string_append(text, line_break);
        g_string_append(text, before);
        int body = a + shift + (int)text->len;
        g_string_append_len(text, m->text->str + a, b - a);
        g_string_append(text, after);
        if (tool == FENCE && b < end_of(m, md_line(m, b)))
            g_string_append(text, line_break);
        md_change_add(&c, a, b, text->str, text->len);
        int field = a + shift + (int)text->len - 1;
        cursor_at(all, i) = tool == HYPERLINK || tool == IMAGE_LINK ? (Cursor){field, field, -1}
                                                                    : (Cursor){body + b - a, body, -1};
        shift += (int)text->len - (b - a);
    }
    apply_keeping(m, c, all, main);
}

static bool drop(Markdown *m, const char *path) {
    g_autofree char *file = g_strdup(path);
#ifdef _WIN32
    g_strdelimit(file, "\\", '/');
#endif
    g_autofree char *folder = g_path_get_dirname(file);
    g_autofree char *name = g_path_get_basename(file);
    const char *dest = g_strcmp0(m->dir, folder) == 0 ? name : file;
    g_autofree char *uri = g_uri_escape_string(dest, "/:", TRUE);
    g_autofree char *check = md_image_path(m, uri);
    if (!check) {
        md_notice(m, "Choose a local image");
        return true;
    }
    g_strdelimit(name, "[]\r\n\\", '_');
    g_autofree char *text = g_strdup_printf("![%s](%s)", name, uri);
    if (m->mode != SPLIT)
        switch_mode(m, SPLIT);
    return insert(m, text, false);
}

// Move the caret that Markdown currently holds.
static void move_caret(Markdown *m, const char *key, bool ctrl, bool shift) {
    int pos = m->caret;
    int goal = -1;
    if (!strcmp(key, "Home"))
        pos = ctrl ? 0 : start_of(m, md_line(m, pos));
    else if (!strcmp(key, "End"))
        pos = ctrl ? (int)m->text->len : end_of(m, md_line(m, pos));
    else if (!strcmp(key, "Left") || !strcmp(key, "Right")) {
        int dir = key[0] == 'L' ? -1 : 1;
        if (!shift && m->caret != m->anchor && !ctrl)
            pos = dir < 0 ? MIN(pos, m->anchor) : MAX(pos, m->anchor);
        else
            pos = md_move(m, pos, dir, ctrl);
    } else {
        int lines = key[0] == 'P' ? MAX(1, m->views[SOURCE].box.h / ROW - 2) : 1;
        pos = md_vertical(m, g_str_has_suffix(key, "Up") ? -lines : lines);
        goal = m->goal_x;
    }
    m->caret = pos;
    if (!shift)
        m->anchor = pos;
    m->goal_x = goal;
}

static bool move_key(Markdown *m, const char *key, bool ctrl, bool shift) {
    static const char *const keys[] = {"Home", "End",    "Left",     "Right", "Up",
                                       "Down", "PageUp", "PageDown", NULL};
    if (!g_strv_contains(keys, key))
        return false;
    int main;
    GArray *all = md_cursors(m, &main);
    for (guint i = 0; i < all->len; ++i) {
        Cursor *c = &cursor_at(all, i);
        m->caret = c->caret;
        m->anchor = c->anchor;
        m->goal_x = c->goal;
        move_caret(m, key, ctrl, shift);
        *c = (Cursor){m->caret, m->anchor, m->goal_x};
    }
    md_set_cursors(m, all, main);
    int goal = m->goal_x;
    md_reveal(m);
    m->goal_x = goal;
    return true;
}

static bool read_key(Markdown *m, const char *key) {
    View *v = &m->views[PREVIEW];
    if (!strcmp(key, "Home") || !strcmp(key, "End")) {
        v->line = key[0] == 'H' ? 0 : line_count(m) - 1;
        v->offset = key[0] == 'H' ? 0 : md_layout(m, PREVIEW, v->line)->height;
        md_scroll(m, PREVIEW, 0);
    } else if (!strcmp(key, "Up") || !strcmp(key, "Down"))
        md_scroll(m, PREVIEW, key[0] == 'U' ? -ROW : ROW);
    else if (!strcmp(key, "PageUp") || !strcmp(key, "PageDown") || !strcmp(key, "Space"))
        md_scroll(m, PREVIEW, !strcmp(key, "PageUp") ? -v->box.h : v->box.h);
    else if (!strcmp(key, "Escape"))
        switch_mode(m, m->previous);
    else
        return false;
    return true;
}

static bool on_key(Markdown *m, const char *name) {
    if (m->composition) {
        if (!strcmp(name, "Escape"))
            g_clear_pointer(&m->composition, g_free);
        return true;
    }
    if (!strcmp(name, "Ctrl+E") || !strcmp(name, "Ctrl+Shift+V")) {
        switch_mode(m, !strcmp(name, "Ctrl+E") ? (m->mode + 1) % 3 : (m->mode == READ ? m->previous : READ));
        return true;
    }
    bool ctrl = g_str_has_prefix(name, "Ctrl+");
    const char *key = name + (ctrl ? 5 : 0);
    bool shift = g_str_has_prefix(key, "Shift+");
    if (shift)
        key += 6;
    if (m->mode == READ)
        return read_key(m, key);
    if (move_key(m, key, ctrl, shift))
        return true;
    if (!strcmp(key, "Backspace") || !strcmp(key, "Delete"))
        return erase(m, key[0] == 'B' ? -1 : 1, ctrl);
    if (!strcmp(name, "Ctrl+A")) {
        g_array_set_size(m->extra, 0);
        m->anchor = 0;
        m->caret = m->text->len;
        md_reveal(m);
    } else if (!strcmp(name, "Ctrl+D"))
        md_next_match(m);
    else if (!strcmp(name, "Ctrl+Shift+L"))
        md_all_matches(m);
    else if (!strcmp(name, "Ctrl+L"))
        md_select_lines(m);
    else if (!strcmp(name, "Ctrl+C"))
        return copy(m);
    else if (!strcmp(name, "Ctrl+X"))
        return copy(m) && insert(m, "", false);
    else if (!strcmp(name, "Ctrl+V")) {
        char *clipboard = SDL_GetClipboardText();
        bool pasted = clipboard && *clipboard && paste(m, clipboard);
        SDL_free(clipboard);
        return pasted;
    } else if (!strcmp(name, "Ctrl+Z") || !strcmp(name, "Ctrl+Y") || !strcmp(name, "Ctrl+Shift+Z"))
        md_history(m, strcmp(name, "Ctrl+Z") != 0);
    else if (!strcmp(name, "Ctrl+B") || !strcmp(name, "Ctrl+I") || !strcmp(name, "Ctrl+K"))
        format(m, *key == 'B' ? BOLD : *key == 'I' ? ITALIC : HYPERLINK);
    else if (!strcmp(key, "Enter"))
        return newline(m);
    else if (!strcmp(key, "Tab")) {
        if (!shift)
            return indent(m);
        edit_lines(m, EDIT);
    } else if (!strcmp(key, "Escape")) {
        // Like VS Code, drop the other cursors before the selection.
        m->drag = 0;
        if (m->extra->len)
            g_array_set_size(m->extra, 0);
        else
            m->anchor = m->caret;
        md_reveal(m);
    } else
        return false;
    return true;
}

static int side_at(Markdown *m, int x, int y) {
    return m->mode == READ || (m->mode == SPLIT && within(m->views[PREVIEW].box, x, y)) ? PREVIEW : SOURCE;
}

int markdown_cursor(Markdown *m, Rect area, const Input *e) {
    md_prepare(m, area);
    if (md_tool_at(m, area, e->x, e->y) >= 0)
        return 4;
    int side = side_at(m, e->x, e->y);
    View *v = m->views + side;
    if (within(v->thumb, e->x, e->y))
        return 4;
    return side == SOURCE && within(v->box, e->x, e->y) ? 1 : 0;
}

static bool press(Markdown *m, Rect area, const Input *e) {
    int button = md_tool_at(m, area, e->x, e->y);
    if (button >= 0) {
        format(m, button);
        return true;
    }
    int side = side_at(m, e->x, e->y);
    View *v = m->views + side;
    if (!within(v->box, e->x, e->y))
        return false;
    if (within(v->thumb, e->x, e->y)) {
        m->drag = DRAG_SOURCE + side;
        m->grab = e->y - v->thumb.y;
        return true;
    }
    if (side == PREVIEW)
        return false;

    int pos = md_hit(m, e->x, e->y);
    g_array_set_size(m->extra, 0);
    m->caret = pos;
    if (!(e->mods & 1))
        m->anchor = pos;
    if (e->clicks >= 3 || (v->gutter > PAD && e->x < v->box.x + v->gutter - 5)) {
        int line = md_line(m, pos);
        m->anchor = start_of(m, line);
        m->caret = line + 1 < line_count(m) ? start_of(m, line + 1) : end_of(m, line);
    } else if (e->clicks == 2) {
        md_select_word(m, pos);
    } else
        m->drag = SELECTING;
    md_reveal(m);
    return true;
}

static bool motion(Markdown *m, Rect area, const Input *e) {
    if (m->drag == SELECTING) {
        Rect b = m->views[SOURCE].box;
        if (e->y < b.y || e->y >= b.y + b.h)
            md_scroll(m, SOURCE, e->y < b.y ? -ROW : ROW);
        m->caret = md_hit(m, e->x, CLAMP(e->y, b.y, b.y + b.h));
        return true;
    }
    if (m->drag >= DRAG_SOURCE) {
        int side = m->drag - DRAG_SOURCE;
        View *v = m->views + side;
        double ratio = (double)(e->y - m->grab - v->box.y) / MAX(1, v->box.h - v->thumb.h);
        double position = CLAMP(ratio, 0., 1.) * v->scroll_range;
        v->line = MIN(line_count(m) - 1, (int)position);
        v->offset = (position - v->line) * md_layout(m, side, v->line)->height;
        md_scroll(m, side, 0);
        return true;
    }
    int previous = m->hot;
    m->hot = md_tool_at(m, area, e->x, e->y);
    return previous != m->hot;
}

bool markdown_event(Markdown *m, Rect area, int type, const Input *e, const char *text) {
    md_prepare(m, area);
    switch (type) {
    case 3:
        return on_key(m, text);
    case 4:
        g_clear_pointer(&m->composition, g_free);
        return m->mode != READ && *text && insert(m, text, true);
    case 5:
        g_free(m->composition);
        m->composition = *text && m->mode != READ ? g_strdup(text) : NULL;
        md_reveal(m);
        return true;
    case 6:
        return motion(m, area, e);
    case 7:
        return press(m, area, e);
    case 8:
        m->drag = 0;
        return false;
    case 10:
        md_scroll(m, side_at(m, e->x, e->y), CLAMP(-e->wheel, -100., 100.) * ROW * 3);
        return true;
    case 13:
        m->drag = 0;
        m->hot = -1;
        g_clear_pointer(&m->composition, g_free);
        return true;
    case 22:
        return drop(m, text);
    default:
        return false;
    }
}
