#pragma once
#include "markdown.h"
#include "core/syntax.h"
#include "ui/bridge.h"
#include "ui/unicode.h"
#include <glib.h>

enum { EDIT, SPLIT, READ };
enum { SOURCE, PREVIEW };
enum { PLAIN, OPEN, CODE, CLOSE };
enum {
    STRONG = TOKENS,
    EMPHASIS,
    INLINE,
    LINK,
    MARKER,
    TITLE,
    SUBTITLE
};
enum { ROW = 24, PAD = 12, CACHE = 128, TOOLBAR = 34, MAX_CURSORS = 10000 };

typedef struct {
    int caret, anchor, goal;
} Cursor;

// One undoable edit replaces any number of ranges, in document order. Offsets
// refer to the text before the edit. `added` joins all replacements.
typedef struct {
    int at, removed, added;
} Part;
typedef struct {
    GArray *parts;
    GString *added;
} Change;

typedef struct {
    int start, fence;
    Uint8 block, language, enter, leave;
} Line;

// Byte offsets refer to one logical line. Only visible lines and a small
// neighborhood keep their soft wraps, grapheme boundaries and color runs.
typedef struct {
    int start, end, y, h;
    char *image;
} Row;

typedef struct {
    int index, width, height, inset;
    bool quote, rule, title;
    GString *text;
    GByteArray *styles;
    Uint8 *cells;
    GArray *rows;
} Layout;

typedef struct {
    Rect box;
    int gutter, line;
    double offset, scroll_range;
    Rect thumb;
    Layout cache[CACHE];
} View;

typedef struct Images Images;
struct Markdown {
    GString *text;
    GArray *lines;
    char *dir, *composition;
    bool bom, crlf, viewer, code;
    Uint8 syntax;
    int caret, anchor, goal_x;
    GArray *extra;
    bool whole;
    GQueue undo, redo;
    size_t undo_bytes;
    Uint64 serial, current, saved, last_type;
    View views[2];
    int mode, previous, hot, drag, grab;
    bool reveal, blink, focused;
    Uint64 blink_at, notice_until;
    char status[96], notice[96];
    Images *images;
};

static inline int line_count(Markdown *m) {
    return (int)m->lines->len;
}
static inline Line *line_at(Markdown *m, int i) {
    return &g_array_index(m->lines, Line, i);
}
static inline int start_of(Markdown *m, int i) {
    return line_at(m, i)->start;
}
static inline int end_of(Markdown *m, int i) {
    if (i + 1 == line_count(m))
        return (int)m->text->len;
    int end = start_of(m, i + 1) - 1;
    return end && m->text->str[end - 1] == '\r' ? end - 1 : end;
}
#define cursor_at(cursors, i) g_array_index(cursors, Cursor, i)
static inline Row *row_at(Layout *l, int i) {
    return &g_array_index(l->rows, Row, i);
}

int md_line(Markdown *m, int pos);
int md_group(const char *p);
bool md_edge(Markdown *m, int at);
int md_snap(Markdown *m, int at);
Change md_change(void);
void md_change_add(Change *c, int a, int b, const char *s, int n);
bool md_apply(Markdown *m, Change c, int main, bool typing);
void md_notice(Markdown *m, const char *text);
void md_history(Markdown *m, bool redo);
int md_move(Markdown *m, int at, int direction, bool word);
void md_reveal(Markdown *m);
int md_cursor_from(const GArray *cursors, int pos);
GArray *md_cursors(Markdown *m, int *main);
void md_set_cursors(Markdown *m, GArray *all, int main);
void md_next_match(Markdown *m);
void md_all_matches(Markdown *m);
void md_select_lines(Markdown *m);
void md_select_word(Markdown *m, int at);
void md_invalidate(View *v, int first, int last);
Layout *md_layout(Markdown *m, int view, int i);
int md_row(Layout *l, int byte);
char *md_image_path(Markdown *m, const char *link);
SDL_Texture *md_image(Markdown *m, const char *path, bool *pending);
void md_images_free(Markdown *m);
bool md_images_tick(Markdown *m);

enum { BOLD = READ + 1, ITALIC, HEADING, LIST, SNIPPET, FENCE, HYPERLINK, IMAGE_LINK, TOOL_COUNT };
void md_prepare(Markdown *m, Rect area);
int md_tool_at(Markdown *m, Rect area, int x, int y);
void md_scroll(Markdown *m, int view, double amount);
int md_hit(Markdown *m, int x, int y);
int md_vertical(Markdown *m, int direction);
static inline bool within(Rect r, int x, int y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}
