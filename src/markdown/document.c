#include "internal.h"
#include "core/filetypes.h"

enum { MAX_BYTES = 16 << 20, MAX_LINES = 1000000, HISTORY = 512 };
typedef struct {
    Change change;
    GString *removed;
    GArray *cursors;
    int main;
    Uint64 before, after;
} Edit;

static Part *part_at(const GArray *parts, int i) {
    return &g_array_index(parts, Part, i);
}

Change md_change(void) {
    return (Change){g_array_new(FALSE, FALSE, sizeof(Part)), g_string_new(NULL)};
}

static void drop_change(Change c) {
    g_array_free(c.parts, TRUE);
    g_string_free(c.added, TRUE);
}

// Ranges arrive in order. One that reaches into the previous range, as when
// two carets delete the same word, keeps only the remainder.
void md_change_add(Change *c, int a, int b, const char *s, int n) {
    if (c->parts->len) {
        Part *last = part_at(c->parts, c->parts->len - 1);
        a = MAX(a, last->at + last->removed);
        b = MAX(a, b);
    }
    Part part = {a, b - a, n};
    g_array_append_val(c->parts, part);
    g_string_append_len(c->added, s, n);
}

static size_t edit_size(Edit *edit) {
    return edit->removed->len + edit->change.added->len + edit->change.parts->len * sizeof(Part) +
           edit->cursors->len * sizeof(Cursor);
}

static void release(gpointer data) {
    Edit *edit = data;
    drop_change(edit->change);
    g_string_free(edit->removed, TRUE);
    g_array_free(edit->cursors, TRUE);
    g_free(edit);
}

void md_notice(Markdown *m, const char *text) {
    SDL_strlcpy(m->notice, text, sizeof m->notice);
    m->notice_until = SDL_GetTicks() + 2500;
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

// Follow a position through an edit. One inside a replaced range falls back
// to its start, which keeps the top of the view in place.
static int moved(const GArray *parts, int pos) {
    int shift = 0;
    for (guint i = 0; i < parts->len; ++i) {
        Part *p = part_at(parts, i);
        if (pos <= p->at)
            break;
        if (pos < p->at + p->removed)
            return p->at + shift;
        shift += p->added - p->removed;
    }
    return pos + shift;
}

typedef struct {
    int first, last;
} Run;

static void touch(GArray *runs, int line) {
    Run *last = runs->len ? &g_array_index(runs, Run, runs->len - 1) : NULL;
    if (last && line <= last->last + 1)
        last->last = MAX(last->last, line);
    else
        g_array_append_val(runs, ((Run){line, line}));
}

// Classify edited lines, then continue while the change carries over.
static void reclassify(Markdown *m, const GArray *runs, bool renumbered) {
    const Run *run = (Run *)runs->data, *end = run + runs->len;
    for (int view = 0; renumbered && view < 2; view++)
        md_invalidate(m->views + view, run->first, MAX_LINES);
    for (int i = 0; run < end && i < line_count(m);) {
        int first = run->first;
        for (i = first; i < line_count(m); i++) {
            while (run < end && run->last < i)
                run++;
            Line old = *line_at(m, i);
            classify(m, i);
            Line *now = line_at(m, i);
            if ((run == end || i < run->first) && old.fence == now->fence && old.block == now->block &&
                old.language == now->language && old.enter == now->enter && old.leave == now->leave)
                break;
        }
        for (int view = 0; !renumbered && view < 2; view++)
            md_invalidate(m->views + view, first, i - 1);
    }
}

// A compact sorted line-start index gives binary-search navigation. Any number
// of replacements cost one pass over the text and index from the first one on.
// Cached layouts beyond an edit survive where possible.
static void splice(Markdown *m, const GArray *parts, const char *added) {
    int count = parts->len, from = part_at(parts, 0)->at, shift = 0, born = 0, gone = 0, total = 0;
    int to = part_at(parts, count - 1)->at + part_at(parts, count - 1)->removed;
    int first = md_line(m, from), last = md_line(m, to), tops[2];
    for (int view = 0; view < 2; view++)
        tops[view] = moved(parts, start_of(m, m->views[view].line));
    for (int i = 0; i < count; i++) {
        Part *p = part_at(parts, i);
        gone += breaks(m->text->str + p->at, p->removed);
        total += p->added;
    }
    born = breaks(added, total);

    // Without line breaks to add or remove, starts are updated in place.
    bool renumbered = born || gone;
    Line *old = line_at(m, 0);
    Line *out = renumbered ? g_new(Line, last - first + 1 + born) : old + first;
    g_autofree char *buffer = count > 1 ? g_malloc(to - from + total) : NULL;
    g_autoptr(GArray) runs = g_array_new(FALSE, FALSE, sizeof(Run));
    const char *s = added;
    char *write = buffer;
    int lines = 0, line = first, copied = from;
    for (int i = 0; i < count; i++) {
        Part *p = part_at(parts, i);
        for (; line <= last && old[line].start <= p->at; line++) {
            Line next = old[line];
            next.start += shift;
            out[lines++] = next;
        }
        touch(runs, first + lines - 1);
        while (line <= last && old[line].start <= p->at + p->removed)
            line++;
        for (const char *q = s, *end = s + p->added; born && (q = memchr(q, '\n', end - q));) {
            ++q;
            out[lines++] = (Line){.start = p->at + shift + (int)(q - s)};
            touch(runs, first + lines - 1);
        }
        if (buffer) {
            memcpy(write, m->text->str + copied, p->at - copied);
            write += p->at - copied;
            memcpy(write, s, p->added);
            write += p->added;
            copied = p->at + p->removed;
        }
        s += p->added;
        shift += p->added - p->removed;
    }

    int length = m->text->len, size = to - from + shift;
    if (shift > 0)
        g_string_set_size(m->text, length + shift);
    memmove(m->text->str + to + shift, m->text->str + to, length - to);
    g_string_set_size(m->text, length + shift);
    memcpy(m->text->str + from, buffer ? buffer : added, size);

    if (renumbered) {
        int rows = born - gone, rest = line_count(m) - last - 1;
        if (rows > 0)
            g_array_set_size(m->lines, line_count(m) + rows);
        memmove(line_at(m, last + 1 + rows), line_at(m, last + 1), rest * sizeof(Line));
        g_array_set_size(m->lines, last + 1 + rows + rest);
        memcpy(line_at(m, first), out, lines * sizeof(Line));
        g_free(out);
    }
    if (shift)
        for (int i = first + lines; i < line_count(m); i++)
            line_at(m, i)->start += shift;
    reclassify(m, runs, renumbered);
    for (int view = 0; view < 2; view++)
        m->views[view].line = md_line(m, tops[view]);
}

void md_reveal(Markdown *m) {
    m->goal_x = -1;
    m->reveal = m->blink = true;
    m->blink_at = SDL_GetTicks() + 600;
    m->last_type = 0;
    m->whole = false;
}

// Whether a caret can rest here. Plain ASCII needs no look at the line, which
// keeps edits with thousands of carets from laying out every line they touch.
bool md_edge(Markdown *m, int at) {
    if (at <= 0 || at >= (int)m->text->len)
        return true;
    Uint8 a = m->text->str[at - 1], b = m->text->str[at];
    if (a < 128 && b < 128 && a != '\r' && b != '\r')
        return true;
    if ((b & 0xc0) == 0x80)
        return false;
    int i = md_line(m, at), start = start_of(m, i), end = end_of(m, i);
    return at == start || at == end || (at < end && md_layout(m, SOURCE, i)->cells[at - start]);
}

// An edit can join a combining mark, regional indicator or ZWJ sequence
// across the splice. Keep the next selection outside that new grapheme.
int md_snap(Markdown *m, int at) {
    while (!md_edge(m, at))
        ++at;
    return at;
}

// Leave a caret after each replacement.
static void land(Markdown *m, const GArray *parts, int main) {
    GArray *all = g_array_sized_new(FALSE, FALSE, sizeof(Cursor), parts->len);
    int shift = 0;
    for (guint i = 0; i < parts->len; ++i) {
        Part *p = part_at(parts, i);
        int at = md_snap(m, p->at + shift + p->added);
        g_array_append_val(all, ((Cursor){at, at, -1}));
        shift += p->added - p->removed;
    }
    md_set_cursors(m, all, MIN(main, (int)parts->len - 1));
}

// Typing extends the previous step when every caret continues where its last
// insertion ended.
static bool extend(Markdown *m, Edit *edit, Change c) {
    GArray *parts = edit->change.parts;
    if (!m->last_type || SDL_GetTicks() - m->last_type >= 800 || parts->len != c.parts->len ||
        part_at(parts, 0)->added >= 1024 || g_ascii_isspace(*c.added->str) ||
        memchr(c.added->str, '\n', c.added->len))
        return false;
    int shift = 0;
    for (guint i = 0; i < parts->len; ++i) {
        Part *p = part_at(parts, i), *next = part_at(c.parts, i);
        if (next->removed || next->at != p->at + shift + p->added)
            return false;
        shift += p->added - p->removed;
    }
    GString *joined = g_string_sized_new(edit->change.added->len + c.added->len);
    const char *before = edit->change.added->str, *after = c.added->str;
    for (guint i = 0; i < parts->len; ++i) {
        Part *p = part_at(parts, i), *next = part_at(c.parts, i);
        g_string_append_len(joined, before, p->added);
        g_string_append_len(joined, after, next->added);
        before += p->added;
        after += next->added;
        p->added += next->added;
    }
    g_string_free(edit->change.added, TRUE);
    edit->change.added = joined;
    m->undo_bytes += c.added->len;
    return true;
}

// Takes ownership of the change. `main` is the part whose caret to follow.
bool md_apply(Markdown *m, Change c, int main, bool typing) {
    int gone = 0, rows = breaks(c.added->str, c.added->len);
    for (guint i = 0; i < c.parts->len; ++i) {
        Part *p = part_at(c.parts, i);
        gone += p->removed;
        rows -= breaks(m->text->str + p->at, p->removed);
    }
    bool fits = (gint64)m->text->len - gone + (gint64)c.added->len + (m->bom ? 3 : 0) <= MAX_BYTES &&
                line_count(m) + rows <= MAX_LINES;
    if (!fits)
        md_notice(m, "Note limit reached");
    if (!fits || (!gone && !c.added->len)) {
        drop_change(c);
        return false;
    }
    Edit *edit = g_queue_peek_tail(&m->undo);
    bool extended = typing && edit && extend(m, edit, c);
    if (!extended) {
        edit = g_new0(Edit, 1);
        edit->before = m->current;
        edit->change = c;
        edit->cursors = md_cursors(m, &edit->main);
        edit->removed = g_string_sized_new(gone);
        for (guint i = 0; i < c.parts->len; ++i) {
            Part *p = part_at(c.parts, i);
            g_string_append_len(edit->removed, m->text->str + p->at, p->removed);
        }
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
    splice(m, c.parts, c.added->str);
    land(m, c.parts, main);
    if (extended)
        drop_change(c);
    md_reveal(m);
    if (typing)
        m->last_type = SDL_GetTicks();
    return true;
}

void md_history(Markdown *m, bool redo) {
    Edit *edit = g_queue_pop_tail(redo ? &m->redo : &m->undo);
    if (!edit)
        return;
    GArray *parts = edit->change.parts;
    if (redo) {
        splice(m, parts, edit->change.added->str);
        land(m, parts, edit->main);
        m->undo_bytes += edit_size(edit);
    } else {
        g_autoptr(GArray) inverse = g_array_sized_new(FALSE, FALSE, sizeof(Part), parts->len);
        int shift = 0;
        for (guint i = 0; i < parts->len; ++i) {
            Part *p = part_at(parts, i);
            g_array_append_val(inverse, ((Part){p->at + shift, p->added, p->removed}));
            shift += p->added - p->removed;
        }
        splice(m, inverse, edit->removed->str);
        md_set_cursors(m, g_array_copy(edit->cursors), edit->main);
        m->undo_bytes -= edit_size(edit);
    }
    g_queue_push_tail(redo ? &m->undo : &m->redo, edit);
    m->current = redo ? edit->after : edit->before;
    md_reveal(m);
}

int md_group(const char *p) {
    gunichar c = g_utf8_get_char(p);
    return g_unichar_isspace(c) ? 0 : (g_unichar_isalnum(c) || c == '_') ? 1 : 2;
}

int md_move(Markdown *m, int at, int direction, bool word) {
    int i = md_line(m, at), start = start_of(m, i), end = end_of(m, i);
    if (direction < 0 && at == start)
        return i ? end_of(m, i - 1) : 0;
    if (direction > 0 && at >= end)
        return i + 1 < line_count(m) ? start_of(m, i + 1) : end;
    int kind = direction > 0 ? md_group(m->text->str + at) : -1;
    for (;;) {
        int next = at + direction;
        while (next > start && next < end && !md_edge(m, next))
            next += direction;
        if (!word)
            return next;
        if (direction < 0) {
            int g = md_group(m->text->str + next);
            if (kind > 0 && g != kind)
                return at;
            kind = g;
        }
        at = next;
        if (at <= start || at >= end)
            return at;
        if (direction > 0) {
            int g = md_group(m->text->str + at);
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
    m->extra = g_array_new(FALSE, FALSE, sizeof(Cursor));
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
    g_array_free(m->extra, TRUE);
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
    Change all = md_change();
    g_array_append_val(all.parts, ((Part){0, m->text->len, size}));
    splice(m, all.parts, s);
    drop_change(all);
    g_array_set_size(m->extra, 0);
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
