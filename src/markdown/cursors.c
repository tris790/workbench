// The caret the view follows lives in Markdown. Any others sit in `extra`,
// sorted and disjoint, so drawing finds the visible ones by binary search.
#include "internal.h"

static int low(Cursor c) {
    return MIN(c.caret, c.anchor);
}
static int high(Cursor c) {
    return MAX(c.caret, c.anchor);
}

int md_cursor_from(const GArray *cursors, int pos) {
    int a = 0, b = cursors->len;
    while (a < b) {
        int mid = (a + b) / 2;
        if (high(cursor_at(cursors, mid)) < pos)
            a = mid + 1;
        else
            b = mid;
    }
    return a;
}

// Add a cursor in document order and return its index.
static int add(GArray *cursors, Cursor c) {
    int a = 0, b = cursors->len;
    while (a < b) {
        int mid = (a + b) / 2;
        if (low(cursor_at(cursors, mid)) <= low(c))
            a = mid + 1;
        else
            b = mid;
    }
    g_array_insert_val(cursors, a, c);
    return a;
}

GArray *md_cursors(Markdown *m, int *main) {
    GArray *all = g_array_sized_new(FALSE, FALSE, sizeof(Cursor), m->extra->len + 1);
    g_array_append_vals(all, m->extra->data, m->extra->len);
    *main = add(all, (Cursor){m->caret, m->anchor, m->goal_x});
    return all;
}

static int compare(const void *a, const void *b) {
    return low(*(const Cursor *)a) - low(*(const Cursor *)b);
}

// Takes ownership. Cursors that meet or overlap become one. Selections that
// only touch stay apart, like neighboring matches.
void md_set_cursors(Markdown *m, GArray *all, int main) {
    Cursor *c = (Cursor *)all->data;
    Cursor chosen = c[main];
    for (guint i = 1; i < all->len; ++i)
        if (low(c[i]) < low(c[i - 1])) {
            g_array_sort(all, compare);
            for (main = 0; c[main].caret != chosen.caret || c[main].anchor != chosen.anchor;)
                ++main;
            break;
        }
    int count = 0, pick = 0;
    for (int i = 0; i < (int)all->len; ++i) {
        Cursor next = c[i], *prev = c + count - 1;
        bool meets =
            count && (low(next) < high(*prev) || (low(next) == high(*prev) && (next.caret == next.anchor ||
                                                                               prev->caret == prev->anchor)));
        if (meets) {
            Cursor kept = prev->caret == prev->anchor ? next : *prev;
            int a = MIN(low(*prev), low(next)), b = MAX(high(*prev), high(next));
            bool back = kept.caret < kept.anchor;
            *prev = (Cursor){back ? a : b, back ? b : a, prev->goal};
        } else
            c[count++] = next;
        if (i == main)
            pick = count - 1;
    }
    m->caret = c[pick].caret;
    m->anchor = c[pick].anchor;
    m->goal_x = c[pick].goal;
    g_array_set_size(all, count);
    g_array_remove_index(all, pick);
    g_array_free(m->extra, TRUE);
    m->extra = all;
}

// Grow from a position over neighbors of one kind: space, word or punctuation.
static bool run_at(Markdown *m, int at, int kind, int *a, int *b) {
    int i = md_line(m, at), start = start_of(m, i), end = end_of(m, i);
    const char *text = m->text->str;
    *a = *b = at;
    while (*b < end && md_group(text + *b) == kind)
        *b = md_move(m, *b, 1, false);
    while (*a > start) {
        int prev = md_move(m, *a, -1, false);
        if (md_group(text + prev) != kind)
            break;
        *a = prev;
    }
    return *a < *b;
}

static bool word_at(Markdown *m, int at, int *a, int *b) {
    return run_at(m, at, 1, a, b);
}

// Double-click: the word touching the pointer without the space after it, or
// else the run of spaces or punctuation there.
void md_select_word(Markdown *m, int at) {
    int a, b, line = md_line(m, at);
    if (!word_at(m, at, &a, &b) && start_of(m, line) < end_of(m, line)) {
        int on = at < end_of(m, line) ? at : md_move(m, at, -1, false);
        run_at(m, at, md_group(m->text->str + on), &a, &b);
    }
    m->anchor = a;
    m->caret = b;
}

// Find a match inside [from, limit) that never splits a grapheme.
static int find(Markdown *m, const char *s, int n, int from, int limit) {
    const char *text = m->text->str, *p = text + from, *end = text + limit - n + 1;
    while (p < end && (p = memchr(p, *s, end - p))) {
        int a = (int)(p - text), b = a + n;
        if (!memcmp(p, s, n) && md_edge(m, a) && md_edge(m, b) &&
            (!m->whole ||
             ((!a || md_group(text + md_move(m, a, -1, false)) != 1) && md_group(text + b) != 1)))
            return a;
        ++p;
    }
    return -1;
}

static bool full(Markdown *m, int count) {
    if (count < MAX_CURSORS)
        return false;
    md_notice(m, "Stopped at 10,000 cursors");
    return true;
}

// The first press selects the word under each caret. Each further press adds
// the next match after the newest one and wraps around the document.
void md_next_match(Markdown *m) {
    int main;
    GArray *all = md_cursors(m, &main);
    bool expanded = false, whole = m->whole;
    for (guint i = 0; i < all->len; ++i) {
        Cursor *c = &cursor_at(all, i);
        int a, b;
        if (c->caret == c->anchor) {
            expanded = true;
            if (word_at(m, c->caret, &a, &b))
                *c = (Cursor){b, a, -1};
        }
    }
    if (expanded)
        whole = true;
    else if (!full(m, all->len)) {
        int a = MIN(m->caret, m->anchor), n = abs(m->caret - m->anchor);
        int at = a + n, limit = m->text->len;
        for (;;) {
            at = find(m, m->text->str + a, n, at, limit);
            if (at < 0) {
                if (limit == a)
                    break;
                at = 0;
                limit = a;
                continue;
            }
            int near = md_cursor_from(all, at + 1);
            if (near == (int)all->len || low(cursor_at(all, near)) >= at + n) {
                main = add(all, (Cursor){at + n, at, -1});
                break;
            }
            at = high(cursor_at(all, near));
        }
    }
    md_set_cursors(m, all, main);
    md_reveal(m);
    m->whole = whole;
}

void md_all_matches(Markdown *m) {
    int a = MIN(m->caret, m->anchor), b = MAX(m->caret, m->anchor);
    if (a == b) {
        if (!word_at(m, a, &a, &b))
            return;
        m->whole = true;
    }
    bool whole = m->whole;
    const char *s = m->text->str + a;
    int n = b - a, main = 0;
    GArray *all = g_array_new(FALSE, FALSE, sizeof(Cursor));
    // Search around the current match so that overlapping ones yield to it.
    for (int side = 0; side < 2; ++side) {
        int at = side ? b : 0, limit = side ? (int)m->text->len : a;
        while ((at = find(m, s, n, at, limit)) >= 0) {
            if (full(m, all->len + !side))
                break;
            Cursor c = {at + n, at, -1};
            g_array_append_val(all, c);
            at += n;
        }
        if (!side) {
            main = all->len;
            g_array_append_val(all, ((Cursor){b, a, -1}));
        }
    }
    md_set_cursors(m, all, main);
    md_reveal(m);
    m->whole = whole;
}

// Select whole lines including their break. Repeating takes in one more.
void md_select_lines(Markdown *m) {
    int main;
    GArray *all = md_cursors(m, &main);
    for (guint i = 0; i < all->len; ++i) {
        Cursor *c = &cursor_at(all, i);
        int next = md_line(m, high(*c)) + 1;
        *c = (Cursor){next < line_count(m) ? start_of(m, next) : (int)m->text->len,
                      start_of(m, md_line(m, low(*c))), -1};
    }
    md_set_cursors(m, all, main);
    md_reveal(m);
}
