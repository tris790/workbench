// Multiple cursors in notes, run by make check-documents. Random edits compare
// the incremental line index and undo history with a freshly loaded note.
#include "markdown/internal.h"
#include "preview/internal.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

SDL_Renderer *renderer;
float scale = 1;
static Rect area = {0, 0, 900, 600};

void host_ime(const Rect *cursor) {
    (void)cursor;
}
void host_fill(const Rect *b, Uint32 c) {
    (void)b;
    (void)c;
}
void host_text(SLICE(s), int x, int y, int w, int style, Uint32 c) {
    (void)s, (void)s_len, (void)x, (void)y, (void)w, (void)style, (void)c;
}
PreviewContent preview_decode(const PreviewRequest *request) {
    (void)request;
    return (PreviewContent){0};
}
int text_width(const char *s, int style) {
    (void)style;
    return strlen(s) * ADVANCE;
}
// Enough of the real segmentation for accents: U+0300 to U+036F combine.
unsigned text_cells(const char *s, size_t n, Uint8 *out) {
    unsigned count = 0;
    for (size_t i = 0; i < n; ++i) {
        Uint8 c = s[i];
        bool joins = (c & 0xc0) == 0x80 || (i && (c == 0xcc || (c == 0xcd && (Uint8)s[i + 1] < 0xb0)));
        if (out)
            out[i] = !joins;
        count += !joins;
    }
    return count;
}
int host_caret(SLICE(s), uint64_t caret, uint64_t anchor, const Rect *box) {
    (void)s_len, (void)anchor, (void)box;
    return text_cells((const char *)s, caret, NULL) * ADVANCE;
}
uint64_t host_hit(SLICE(s), int x) {
    g_autofree Uint8 *cells = g_malloc(s_len + 1);
    text_cells((const char *)s, s_len, cells);
    size_t i = 0;
    for (; i < s_len && x >= ADVANCE / 2; x -= ADVANCE)
        do
            ++i;
        while (i < s_len && !cells[i]);
    return i;
}

static void send(Markdown *m, int type, const char *text) {
    markdown_event(m, area, type, &(Input){0}, text);
}
static void keys(Markdown *m, const char *names) {
    g_auto(GStrv) list = g_strsplit(names, " ", 0);
    for (char **name = list; *name; ++name)
        send(m, 3, *name);
}
static Markdown *note(const char *text) {
    Markdown *m = markdown_new();
    assert(markdown_load(m, text, strlen(text)));
    return m;
}
static void expect(Markdown *m, const char *text, guint cursors) {
    if (strcmp(m->text->str, text) || m->extra->len + 1 != cursors) {
        fprintf(stderr, "Expected %u cursors in:\n%s\nGot %u in:\n%s\n", cursors, text, m->extra->len + 1,
                m->text->str);
        abort();
    }
}
#define NOTE(m, text) for (Markdown *m = note(text); m; markdown_free(m), m = NULL)

static void behavior(void) {
    // From a bare caret, Ctrl+D selects the word and then adds whole words.
    NOTE(m, "cat concat cat\nCat cat") {
        keys(m, "Ctrl+D");
        expect(m, "cat concat cat\nCat cat", 1);
        assert(m->anchor == 0 && m->caret == 3);
        keys(m, "Ctrl+D Ctrl+D");
        assert(m->caret == 22 && m->extra->len == 2);
        keys(m, "Ctrl+D");
        assert(m->extra->len == 2);
        send(m, 4, "d");
        send(m, 4, "og");
        expect(m, "dog concat dog\nCat dog", 3);
        keys(m, "Ctrl+Z");
        expect(m, "cat concat cat\nCat cat", 3);
        assert(m->caret == 22 && m->anchor == 19);
        keys(m, "Ctrl+Y Backspace");
        expect(m, "do concat do\nCat do", 3);
        keys(m, "Escape");
        expect(m, "do concat do\nCat do", 1);
    }
    // An explicit selection also matches inside words, and wraps around.
    NOTE(m, "cat concat cat") {
        keys(m, "Ctrl+End Shift+Left Shift+Left Shift+Left Ctrl+D Ctrl+D Ctrl+D");
        send(m, 4, "x");
        expect(m, "x conx x", 3);
    }
    NOTE(m, "aaaa") {
        keys(m, "Right Shift+Right Shift+Right Ctrl+Shift+L");
        expect(m, "aaaa", 1);
    }
    NOTE(m, "one two\none\none") {
        keys(m, "Ctrl+Shift+L");
        expect(m, "one two\none\none", 3);
        assert(m->caret == 3);
        // Ctrl+L grows by a line each time, and overlapping lines merge.
        keys(m, "Ctrl+L");
        assert(m->extra->len == 2 && m->anchor == 0 && m->caret == 8);
        keys(m, "Ctrl+L");
        assert(!m->extra->len && m->anchor == 0 && m->caret == 15);
    }
    NOTE(m, "a\nb\nc") {
        keys(m, "Ctrl+L Ctrl+L");
        assert(m->anchor == 0 && m->caret == 4);
        keys(m, "Delete");
        expect(m, "c", 1);
    }
    // Movement, line breaks, indentation and formatting reach every cursor.
    NOTE(m, "  x = 1;\n  x = 2;") {
        keys(m, "Ctrl+Right Ctrl+Shift+L End Enter");
        expect(m, "  x = 1;\n  \n  x = 2;\n  ", 2);
        send(m, 4, "y");
        keys(m, "Home Tab");
        expect(m, "  x = 1;\n      y\n  x = 2;\n      y", 2);
        keys(m, "Shift+Tab Shift+Tab Ctrl+Shift+Right Ctrl+B");
        expect(m, "  x = 1;\n**y**\n  x = 2;\n**y**", 2);
        send(m, 4, "z");
        expect(m, "  x = 1;\n**z**\n  x = 2;\n**z**", 2);
    }
    NOTE(m, "ab ab ab") {
        keys(m, "Ctrl+Shift+L Right Tab");
        expect(m, "ab   ab  ab ", 3);
        keys(m, "Ctrl+Backspace");
        keys(m, "Ctrl+Home");
        assert(!m->extra->len);
    }
    // Carets in one word delete it once. Meeting carets become one.
    NOTE(m, "aXbXc") {
        keys(m, "Shift+Right Right Shift+Right Ctrl+D Right Ctrl+Backspace");
        expect(m, "c", 1);
    }
    // A copy from several cursors pastes back one piece per cursor.
    NOTE(m, "- one\r\n- two\r\n") {
        keys(m, "Shift+Right Shift+Right Ctrl+Shift+L Right Ctrl+Shift+Right Ctrl+X");
        g_autofree char *clip = SDL_GetClipboardText();
        assert(!strcmp(clip, "one\r\ntwo"));
        expect(m, "- \r\n- \r\n", 2);
        send(m, 4, "<");
        keys(m, "Ctrl+V");
        expect(m, "- <one\r\n- <two\r\n", 2);
        keys(m, "Ctrl+A");
        assert(!m->extra->len);
    }
    // Matches never split an accented letter.
    NOTE(m, "e e\xcc\x81 e") {
        keys(m, "Shift+Right Ctrl+Shift+L");
        expect(m, "e e\xcc\x81 e", 2);
    }
    // Double-clicking takes the word alone, from either half of a letter.
    NOTE(m, "a po  (( x\n\npo") {
        static const int cases[][4] = {{20, 0, 2, 4},   {28, 0, 2, 4},  {38, 0, 2, 4},
                                       {51, 0, 4, 6},   {62, 0, 6, 8},  {98, 0, 9, 10},
                                       {400, 0, 9, 10}, {5, 1, 11, 11}, {400, 2, 12, 14}};
        for (size_t i = 0; i < G_N_ELEMENTS(cases); ++i) {
            send(m, 1, "");
            View *v = m->views + SOURCE;
            Input e = {.x = v->box.x + v->gutter + cases[i][0],
                       .y = v->box.y + PAD + cases[i][1] * ROW + 5,
                       .clicks = 2};
            markdown_event(m, area, 7, &e, "");
            assert(m->anchor == cases[i][2] && m->caret == cases[i][3]);
        }
    }
    NOTE(m, "") {
        keys(m, "Ctrl+D Ctrl+Shift+L Ctrl+L Backspace Delete Escape");
        expect(m, "", 1);
    }
    g_autoptr(GString) many = g_string_new(NULL);
    for (int i = 0; i < MAX_CURSORS + 5; ++i)
        g_string_append(many, "x\n");
    NOTE(m, many->str) {
        keys(m, "Ctrl+Shift+L");
        assert(m->extra->len + 1 == MAX_CURSORS && m->notice_until);
        keys(m, "Ctrl+D");
        assert(m->extra->len + 1 == MAX_CURSORS);
    }
}

static void verify(Markdown *m) {
    Markdown *fresh = note(m->text->str);
    assert(line_count(m) == line_count(fresh));
    for (int i = 0; i < line_count(m); ++i) {
        Line *a = line_at(m, i), *b = line_at(fresh, i);
        assert(a->start == b->start && a->fence == b->fence && a->block == b->block &&
               a->language == b->language && a->enter == b->enter && a->leave == b->leave);
    }
    // A stale cached layout would show old text.
    for (int view = 0; view < 2; ++view) {
        assert(m->views[view].line >= 0 && m->views[view].line < line_count(m));
        for (int i = 0; i < CACHE; ++i) {
            Layout *l = &m->views[view].cache[i];
            if (!l->text)
                continue;
            fresh->views[view].box = m->views[view].box;
            fresh->views[view].gutter = m->views[view].gutter;
            Layout *now = md_layout(fresh, view, l->index);
            assert(g_string_equal(l->text, now->text));
            assert(!l->styles->len || !memcmp(l->styles->data, now->styles->data, l->styles->len));
        }
    }
    int main;
    g_autoptr(GArray) all = md_cursors(m, &main);
    assert(cursor_at(all, main).caret == m->caret);
    for (int i = 0, end = -1; i < (int)all->len; ++i) {
        Cursor c = cursor_at(all, i);
        assert(MIN(c.caret, c.anchor) >= MAX(end, 0) && MAX(c.caret, c.anchor) <= (int)m->text->len);
        assert(md_edge(m, c.caret) && md_edge(m, c.anchor));
        end = MAX(c.caret, c.anchor) + (c.caret == c.anchor);
    }
    markdown_free(fresh);
}

static void fuzz(int seed) {
    static const char *const moves[] = {"Ctrl+D",
                                        "Ctrl+D",
                                        "Ctrl+D",
                                        "Ctrl+Shift+L",
                                        "Ctrl+L",
                                        "Left",
                                        "Right",
                                        "Up",
                                        "Down",
                                        "Home",
                                        "End",
                                        "Shift+Left",
                                        "Shift+Right",
                                        "Shift+Down",
                                        "Shift+Up",
                                        "Ctrl+Left",
                                        "Ctrl+Shift+Right",
                                        "Escape",
                                        "Ctrl+Home",
                                        "Ctrl+End"};
    static const char *const edits[] = {"Backspace", "Delete",    "Ctrl+Backspace", "Ctrl+Delete", "Enter",
                                        "Tab",       "Shift+Tab", "Ctrl+B",         "Ctrl+K",      "Ctrl+X",
                                        "Ctrl+V",    "Ctrl+Z",    "Ctrl+Y"};
    static const char *const words[] = {"a",    "ab",     " ",  "`",  "```",       "~~~c\n",
                                        "/*",   "*/",     "\n", "é",  "e\xcc\x81", "\xcc\x81",
                                        "日本", "x\ny\n", "\t", "# ", "- ",        "    "};
    g_autoptr(GRand) rand = g_rand_new_with_seed(seed);
    bool crlf = seed % 3 == 0;
    g_autoptr(GString) text = g_string_new(NULL);
    for (int i = g_rand_int_range(rand, 0, 60); i--;) {
        const char *word = words[g_rand_int_range(rand, 0, G_N_ELEMENTS(words))];
        g_string_append(text, strcmp(word, "\n") || !crlf ? word : "\r\n");
    }
    Markdown *m = note(text->str);
    for (int i = 0; i < 60; ++i) {
        int kind = g_rand_int_range(rand, 0, 10);
        if (kind < 5)
            keys(m, moves[g_rand_int_range(rand, 0, G_N_ELEMENTS(moves))]);
        else if (kind < 8)
            keys(m, edits[g_rand_int_range(rand, 0, G_N_ELEMENTS(edits))]);
        else {
            // Model: replace from the end, one cursor at a time.
            const char *s = words[g_rand_int_range(rand, 0, G_N_ELEMENTS(words))];
            int main;
            g_autoptr(GArray) all = md_cursors(m, &main);
            g_autoptr(GString) model = g_string_new(m->text->str);
            for (int k = all->len; k--;) {
                Cursor c = cursor_at(all, k);
                int a = MIN(c.caret, c.anchor);
                g_string_erase(model, a, abs(c.caret - c.anchor));
                g_string_insert(model, a, s);
            }
            send(m, 4, s);
            assert(g_string_equal(model, m->text));
        }
        if (m->text->len > 20000)
            break;
        verify(m);
        md_layout(m, PREVIEW, md_line(m, m->caret));
    }
    while (m->redo.length)
        keys(m, "Ctrl+Y");
    g_autofree char *final = g_strdup(m->text->str);
    while (m->undo.length) {
        keys(m, "Ctrl+Z");
        verify(m);
    }
    assert(!strcmp(m->text->str, text->str) && !markdown_dirty(m) && !m->undo_bytes);
    while (m->redo.length) {
        keys(m, "Ctrl+Y");
        verify(m);
    }
    assert(!strcmp(m->text->str, final));
    markdown_free(m);
}

int main(int argc, char **argv) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    assert(SDL_Init(SDL_INIT_VIDEO));
    behavior();
    // Optionally pass how many sessions to run and the first seed.
    int count = argc > 1 ? atoi(argv[1]) : 1500, first = argc > 2 ? atoi(argv[2]) : 0;
    for (int i = 0; i < count; ++i)
        fuzz(first + i);
    markdown_shutdown();
    SDL_Quit();
    return 0;
}
