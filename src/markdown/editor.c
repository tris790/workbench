#include "internal.h"

enum { SELECTING = 1, DRAG_SOURCE, DRAG_PREVIEW };

static bool insert(Markdown *m, const char *s, bool typing) {
    size_t n = strlen(s);
    if (n > 16u << 20 || !g_utf8_validate(s, n, NULL))
        return false;
    return md_replace(m, MIN(m->caret, m->anchor), MAX(m->caret, m->anchor), s, n, typing);
}

static void switch_mode(Markdown *m, int mode) {
    if (m->mode != READ)
        m->previous = m->mode;
    m->mode = mode;
    m->hot = -1;
    if (mode != READ)
        md_reveal(m);
}

// Insert a ready-to-fill Markdown construct, preserving a selection inside
// it. With no selection the caret lands in the first editable field.
static void format(Markdown *m, int tool) {
    if (tool <= READ) {
        switch_mode(m, tool);
        return;
    }
    int a = MIN(m->anchor, m->caret), b = MAX(m->anchor, m->caret);
    if (tool == LIST || tool == HEADING) {
        int line = md_line(m, a), start = start_of(m, line);
        const char *mark = tool == LIST ? "- " : "# ";
        bool remove = g_str_has_prefix(m->text->str + start, mark);
        if (md_replace(m, start, start + (remove ? 2 : 0), mark, remove ? 0 : 2, false)) {
            int delta = remove ? -2 : 2;
            m->anchor = MAX(start, a + delta);
            m->caret = MAX(start, b + delta);
        }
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
    g_autoptr(GString) text = g_string_new(NULL);
    const char *newline = m->crlf ? "\r\n" : "\n";
    if (tool == FENCE && a > start_of(m, md_line(m, a)))
        g_string_append(text, newline);
    g_string_append(text, before);
    int body = a + (int)text->len;
    g_string_append_len(text, m->text->str + a, b - a);
    g_string_append(text, after);
    if (tool == FENCE && b < end_of(m, md_line(m, b)))
        g_string_append(text, newline);
    if (!insert(m, text->str, false))
        return;
    if (tool == HYPERLINK || tool == IMAGE_LINK)
        m->anchor = m->caret = a + (int)text->len - 1;
    else {
        m->anchor = body;
        m->caret = m->anchor + b - a;
    }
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
        SDL_strlcpy(m->notice, "Choose a local image", sizeof m->notice);
        m->notice_until = SDL_GetTicks() + 2400;
        return true;
    }
    g_strdelimit(name, "[]\r\n\\", '_');
    g_autofree char *text = g_strdup_printf("![%s](%s)", name, uri);
    if (m->mode != SPLIT)
        switch_mode(m, SPLIT);
    return insert(m, text, false);
}

static bool move_key(Markdown *m, const char *key, bool ctrl, bool shift) {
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
    } else if (!strcmp(key, "Up") || !strcmp(key, "Down") || !strcmp(key, "PageUp") ||
               !strcmp(key, "PageDown")) {
        int lines = key[0] == 'P' ? MAX(1, m->views[SOURCE].box.h / ROW - 2) : 1;
        pos = md_vertical(m, g_str_has_suffix(key, "Up") ? -lines : lines);
        goal = m->goal_x;
    } else
        return false;
    m->caret = pos;
    if (!shift)
        m->anchor = pos;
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
    int a = MIN(m->caret, m->anchor), b = MAX(m->caret, m->anchor);
    if (!strcmp(key, "Backspace") || !strcmp(key, "Delete")) {
        if (a == b) {
            if (key[0] == 'B')
                a = md_move(m, a, -1, ctrl);
            else
                b = md_move(m, b, 1, ctrl);
        }
        return md_replace(m, a, b, "", 0, false);
    }
    if (!strcmp(name, "Ctrl+A")) {
        m->anchor = 0;
        m->caret = m->text->len;
        md_reveal(m);
    } else if (!strcmp(name, "Ctrl+C") || !strcmp(name, "Ctrl+X")) {
        if (a == b)
            return false;
        g_autofree char *selection = g_strndup(m->text->str + a, b - a);
        if (SDL_SetClipboardText(selection) && !strcmp(name, "Ctrl+X"))
            return insert(m, "", false);
    } else if (!strcmp(name, "Ctrl+V")) {
        char *clipboard = SDL_GetClipboardText();
        bool pasted = clipboard && *clipboard && insert(m, clipboard, false);
        SDL_free(clipboard);
        return pasted;
    } else if (!strcmp(name, "Ctrl+Z") || !strcmp(name, "Ctrl+Y") || !strcmp(name, "Ctrl+Shift+Z"))
        md_history(m, strcmp(name, "Ctrl+Z") != 0);
    else if (!strcmp(name, "Ctrl+B") || !strcmp(name, "Ctrl+I") || !strcmp(name, "Ctrl+K"))
        format(m, *key == 'B' ? BOLD : *key == 'I' ? ITALIC : HYPERLINK);
    else if (!strcmp(key, "Enter")) {
        int start = start_of(m, md_line(m, a)), end = start;
        while (end < a && (m->text->str[end] == ' ' || m->text->str[end] == '\t'))
            end++;
        g_autoptr(GString) text = g_string_new(m->crlf ? "\r\n" : "\n");
        g_string_append_len(text, m->text->str + start, end - start);
        return insert(m, text->str, false);
    } else if (!strcmp(key, "Tab")) {
        int start = start_of(m, md_line(m, a));
        if (shift) {
            int end = start;
            while (end < end_of(m, md_line(m, a)) && end - start < 4 && m->text->str[end] == ' ')
                ++end;
            if (end == start && m->text->str[start] == '\t')
                ++end;
            if (md_replace(m, start, end, "", 0, false)) {
                m->caret = MAX(start, b - (end - start));
                m->anchor = MAX(start, a - (end - start));
            }
        } else {
            int n = 4 - text_cells(m->text->str + start, a - start, NULL) % 4;
            return md_replace(m, a, b, "    ", n, false);
        }
    } else if (!strcmp(key, "Escape")) {
        m->drag = 0;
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
    m->caret = pos;
    if (!(e->mods & 1))
        m->anchor = pos;
    if (e->clicks >= 3 || (v->gutter > PAD && e->x < v->box.x + v->gutter - 5)) {
        int line = md_line(m, pos);
        m->anchor = start_of(m, line);
        m->caret = line + 1 < line_count(m) ? start_of(m, line + 1) : end_of(m, line);
    } else if (e->clicks == 2) {
        int line = md_line(m, pos);
        if (pos == end_of(m, line) && pos > start_of(m, line))
            pos = md_move(m, pos, -1, false);
        if (pos < end_of(m, line)) {
            m->caret = md_move(m, pos, 1, true);
            m->anchor = md_move(m, m->caret, -1, true);
        }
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
