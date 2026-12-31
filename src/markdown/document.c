#include "internal.h"
#include "core/filetypes.h"

enum { MAX_BYTES = 16 << 20, MAX_LINES = 1000000, HISTORY = 512 };
typedef struct {
    int at, caret, anchor;
    GString *removed, *added;
    Uint64 before, after;
} Edit;

static size_t edit_size(Edit *edit) {
    return edit->removed->len + edit->added->len;
}

static void release(gpointer data) {
    Edit *edit = data;
    g_string_free(edit->removed, TRUE);
    g_string_free(edit->added, TRUE);
    g_free(edit);
}

int md_line(Markdown *m, int pos) {
    int lo = 0, hi = line_count(m);
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (start_of(m, mid) <= pos)
            lo = mid;
        else
            hi = mid;
    }
    return lo;
}

// Info strings may carry more than a name, such as rust,ignore or js{1,3}.
static int language(const char *s, int n) {
    while (n && g_ascii_isspace(*s)) {
        s++;
        n--;
    }
    int end = 0;
    while (end < n && !g_ascii_isspace(s[end]) && !strchr(",{:", s[end]))
        end++;
    int found = syntax_find(s, end);
    return found < 0 ? SYNTAX_GENERIC : found;
}

// The signed fence length tracks both kinds of delimiters. A change to a
// fence can affect later lines, but prose edits normally stop on this line.
static void find_fence(Markdown *m, int i) {
    Line *line = line_at(m, i);
    if (m->code) {
        line->block = CODE;
        line->language = m->syntax;
        return;
    }
    Line prev = i ? *line_at(m, i - 1) : (Line){0};
    int fence = prev.fence;
    line->language = fence ? prev.language : SYNTAX_GENERIC;
    line->block = fence ? CODE : PLAIN;
    line->fence = fence;
    const char *p = m->text->str + line->start, *end = m->text->str + end_of(m, i);
    for (int j = 0; j < 3 && p < end && *p == ' '; ++j)
        p++;
    if (end - p < 3 || (*p != '`' && *p != '~'))
        return;
    int n = 1;
    while (p + n < end && p[n] == *p)
        n++;
    if (n < 3)
        return;
    int marker = *p == '~' ? -n : n;
    p += n;
    if (!fence) {
        line->block = OPEN;
        line->fence = marker;
        line->language = language(p, (int)(end - p));
    } else if ((fence > 0 && marker >= fence) || (fence < 0 && marker <= fence)) {
        while (p < end && g_ascii_isspace(*p))
            ++p;
        if (p == end) {
            line->block = CLOSE;
            line->fence = 0;
        }
    }
}

// Code also carries an unfinished comment or string from line to line.
static void classify(Markdown *m, int i) {
    find_fence(m, i);
    Line *line = line_at(m, i);
    line->enter = line->leave = 0;
    if (line->block == CODE) {
        line->enter = i ? line_at(m, i - 1)->leave : 0;
        line->leave = syntax_line(line->language, line->enter, m->text->str + line->start,
                                  end_of(m, i) - line->start, NULL);
    }
}

static int breaks(const char *s, int n) {
    int count = 0;
    const char *end = s + n;
    while ((s = memchr(s, '\n', end - s))) {
        count++;
        s++;
    }
    return count;
}

// A compact sorted line-start index gives binary-search navigation. Update
// offsets in place and retain cached layouts beyond the edit where possible.
static void splice(Markdown *m, int a, int b, const char *s, int n, int added) {
    int first = md_line(m, a), last = md_line(m, b);
    int delta = n - (b - a), rows = added - (last - first);
    g_string_erase(m->text, a, b - a);
    g_string_insert_len(m->text, a, s, n);
    if (rows < 0)
        g_array_remove_range(m->lines, first + 1, -rows);
    if (rows > 0) {
        int count = line_count(m);
        g_array_set_size(m->lines, count + rows);
        if (last + 1 < count)
            memmove(line_at(m, last + 1 + rows), line_at(m, last + 1), (count - last - 1) * sizeof(Line));
    }
    int through = first;
    for (int j = 0; j < n; j++)
        if (s[j] == '\n')
            line_at(m, ++through)->start = a + j + 1;
    if (delta)
        for (int i = through + 1; i < line_count(m); i++)
            line_at(m, i)->start += delta;

    for (int i = first; i < line_count(m); i++) {
        Line old = *line_at(m, i);
        classify(m, i);
        Line *now = line_at(m, i);
        if (i > through && old.fence == now->fence && old.block == now->block &&
            old.language == now->language && old.enter == now->enter && old.leave == now->leave)
            break;
        through = MAX(through, i);
    }
    for (int view = 0; view < 2; view++) {
        View *v = m->views + view;
        md_invalidate(v, first, rows ? MAX_LINES : through);
        if (v->line > last)
            v->line += rows;
        else if (v->line > first)
            v->line = first;
    }
}

void md_reveal(Markdown *m) {
    m->goal_x = -1;
    m->reveal = m->blink = true;
    m->blink_at = SDL_GetTicks() + 600;
    m->last_type = 0;
}

// An edit can join a combining mark, regional indicator or ZWJ sequence
// across the splice. Keep the next selection outside that new grapheme.
static int boundary(Markdown *m, int at) {
    int i = md_line(m, at), start = start_of(m, i), end = end_of(m, i);
    if (at > end)
        return start_of(m, i + 1);
    if (at > start && at < end && ((Uint8)m->text->str[at] >= 128 || (Uint8)m->text->str[at - 1] >= 128)) {
        Layout *l = md_layout(m, SOURCE, i);
        while (at < end && !l->cells[at - start])
            ++at;
    }
    return at;
}

bool md_replace(Markdown *m, int a, int b, const char *s, int n, bool typing) {
    if (a == b && !n)
        return false;
    int added = breaks(s, n);
    if ((int)m->text->len - (b - a) + n + (m->bom ? 3 : 0) > MAX_BYTES ||
        line_count(m) + added - (md_line(m, b) - md_line(m, a)) > MAX_LINES) {
        SDL_strlcpy(m->notice, "Note limit reached", sizeof m->notice);
        m->notice_until = SDL_GetTicks() + 2500;
        return false;
    }
    Uint64 now = SDL_GetTicks();
    Edit *edit = g_queue_peek_tail(&m->undo);
    if (typing && a == b && edit && m->last_type && now - m->last_type < 800 &&
        edit->at + (int)edit->added->len == a && !added && edit->added->len < 1024 && !g_ascii_isspace(*s)) {
        g_string_append_len(edit->added, s, n);
        m->undo_bytes += n;
    } else {
        edit = g_new0(Edit, 1);
        edit->before = m->current;
        edit->at = a;
        edit->caret = m->caret;
        edit->anchor = m->anchor;
        edit->added = g_string_new_len(s, n);
        edit->removed = g_string_new_len(m->text->str + a, b - a);
        g_queue_push_tail(&m->undo, edit);
        m->undo_bytes += edit_size(edit);
    }
    m->current = edit->after = ++m->serial;
    g_queue_clear_full(&m->redo, release);
    while (m->undo.length > 1 && (m->undo.length > HISTORY || m->undo_bytes > MAX_BYTES)) {
        Edit *old = g_queue_pop_head(&m->undo);
        m->undo_bytes -= edit_size(old);
        release(old);
    }
    splice(m, a, b, s, n, added);
    m->caret = m->anchor = boundary(m, a + n);
    md_reveal(m);
    if (typing)
        m->last_type = now;
    return true;
}

void md_history(Markdown *m, bool redo) {
    Edit *edit = g_queue_pop_tail(redo ? &m->redo : &m->undo);
    if (!edit)
        return;
    GString *from = redo ? edit->removed : edit->added;
    GString *to = redo ? edit->added : edit->removed;
    splice(m, edit->at, edit->at + from->len, to->str, to->len, breaks(to->str, to->len));
    g_queue_push_tail(redo ? &m->undo : &m->redo, edit);
    if (redo)
        m->undo_bytes += edit_size(edit);
    else
        m->undo_bytes -= edit_size(edit);
    m->current = redo ? edit->after : edit->before;
    m->caret = redo ? boundary(m, edit->at + (int)to->len) : edit->caret;
    m->anchor = redo ? m->caret : edit->anchor;
    md_reveal(m);
}

static int group(const char *p) {
    gunichar c = g_utf8_get_char(p);
    return g_unichar_isspace(c) ? 0 : (g_unichar_isalnum(c) || c == '_') ? 1 : 2;
}

int md_move(Markdown *m, int at, int direction, bool word) {
    int i = md_line(m, at), start = start_of(m, i), end = end_of(m, i);
    if (direction < 0 && at == start)
        return i ? end_of(m, i - 1) : 0;
    if (direction > 0 && at >= end)
        return i + 1 < line_count(m) ? start_of(m, i + 1) : end;
    Layout *l = md_layout(m, SOURCE, i);
    int kind = direction > 0 ? group(m->text->str + at) : -1;
    for (;;) {
        int next = at + direction;
        while (next > start && next < end && !l->cells[next - start])
            next += direction;
        if (!word)
            return next;
        if (direction < 0) {
            int g = group(m->text->str + next);
            if (kind > 0 && g != kind)
                return at;
            kind = g;
        }
        at = next;
        if (at <= start || at >= end)
            return at;
        if (direction > 0) {
            int g = group(m->text->str + at);
            if (g && g != kind)
                return at;
            kind = g;
        }
    }
}

Markdown *markdown_new(void) {
    Markdown *m = g_new0(Markdown, 1);
    m->text = g_string_new(NULL);
    m->lines = g_array_new(FALSE, TRUE, sizeof(Line));
    g_array_set_size(m->lines, 1);
    m->mode = m->previous = SPLIT;
    m->hot = -1;
    md_reveal(m);
    return m;
}

Markdown *markdown_viewer(const char *path, const char *text) {
    const char *name = strrchr(path, '.');
    name = name ? name + 1 : "";
    bool note = extension_in(name, WB_NOTES);
    int syntax = note ? SYNTAX_PLAIN : syntax_find(name, (int)strlen(name));
    if (!note && (syntax < 0 || syntax == SYNTAX_PLAIN))
        return NULL;
    Markdown *m = markdown_new();
    m->mode = READ;
    m->viewer = true;
    m->code = !note;
    m->syntax = syntax;
    markdown_path(m, path);
    if (!markdown_load(m, text, strlen(text)))
        g_clear_pointer(&m, markdown_free);
    return m;
}

void markdown_free(Markdown *m) {
    if (!m)
        return;
    md_images_free(m);
    for (int i = 0; i < 2; ++i)
        md_invalidate(&m->views[i], 0, MAX_LINES);
    g_string_free(m->text, TRUE);
    g_array_free(m->lines, TRUE);
    g_queue_clear_full(&m->undo, release);
    g_queue_clear_full(&m->redo, release);
    g_free(m->composition);
    g_free(m->dir);
    g_free(m);
}

bool markdown_load(Markdown *m, const void *data, size_t size) {
    if (size > MAX_BYTES)
        return SDL_SetError("Markdown files are limited to 16 MiB");
    if (size && (!data || !g_utf8_validate(data, size, NULL)))
        return SDL_SetError("Expected UTF-8 text");
    const char *s = size ? data : "";
    int added = breaks(s, (int)size);
    if (added >= MAX_LINES)
        return SDL_SetError("Markdown files are limited to one million lines");
    m->bom = size >= 3 && !memcmp(s, "\xef\xbb\xbf", 3);
    if (m->bom) {
        s += 3;
        size -= 3;
    }
    const char *first = memchr(s, '\n', size);
    m->crlf = first && first > s && first[-1] == '\r';
    splice(m, 0, m->text->len, s, size, added);
    g_queue_clear_full(&m->undo, release);
    g_queue_clear_full(&m->redo, release);
    m->undo_bytes = m->saved = m->current = 0;
    m->caret = m->anchor = 0;
    g_clear_pointer(&m->composition, g_free);
    for (int view = 0; view < 2; view++)
        m->views[view].line = m->views[view].offset = 0;
    md_reveal(m);
    return true;
}

void *markdown_save(Markdown *m, size_t *size) {
    int prefix = m->bom ? 3 : 0;
    *size = prefix + m->text->len;
    char *out = SDL_malloc(*size + 1);
    if (!out) {
        SDL_OutOfMemory();
        return NULL;
    }
    memcpy(out, "\xef\xbb\xbf", prefix);
    memcpy(out + prefix, m->text->str, m->text->len + 1);
    return out;
}

void markdown_path(Markdown *m, const char *path) {
    g_free(m->dir);
    m->dir = g_path_get_dirname(path ? path : ".");
    md_invalidate(&m->views[PREVIEW], 0, MAX_LINES);
}

bool markdown_dirty(Markdown *m) {
    return m->current != m->saved;
}
void markdown_saved(Markdown *m) {
    m->saved = m->current;
    m->last_type = 0;
}
Uint64 markdown_revision(Markdown *m) {
    m->last_type = 0;
    return m->current;
}
void markdown_saved_revision(Markdown *m, Uint64 rev) {
    m->saved = rev;
}
