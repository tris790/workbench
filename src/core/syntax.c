#include "syntax.h"
#include "filetypes.h"
#include <glib.h>

enum {
    TICKS = 1 << 0,       // Backticks span lines
    ESCAPED = 1 << 1,     // and support backslash escapes
    TRIPLE = 1 << 2,      // """ spans lines
    TRIPLE_ONE = 1 << 3,  // ''' spans lines
    REGEX = 1 << 4,
    DIRECTIVES = 1 << 5,  // #include and #region
    VERBATIM = 1 << 6,    // @"C:\path"
    CPP = 1 << 7,         // R"(raw)"
    RUST = 1 << 8,
    NOCASE = 1 << 9,
    CAPITALS = 1 << 10,   // Capitalized names are types
    WORDS = 1 << 11,      // # and ' only count between words
    KEYS = 1 << 12,       // "name": is a key
    FIELDS = 1 << 13,     // name: or name= starts a line
    VARIABLES = 1 << 14,  // $name
    MARKUP = 1 << 15,
    STYLE = 1 << 16
};

// The low five bits of a state. The rest name the language inside HTML.
enum { NORMAL, BLOCK, TICK, TRIPLE_D, TRIPLE_S, AT_STRING, CPP_RAW, LONG_STRING, TAG, ATTR_D, ATTR_S, RUST_RAW };
enum { MODE = 31, SCRIPT = 1, SHEET = 2, MAX_HASHES = MODE - RUST_RAW };

typedef struct {
    const char *names, *line, *open, *close, *keywords, *types;
    unsigned flags;
} Syntax;

#define C_WORDS \
    "auto break case const continue default do else enum extern for goto if inline register restrict " \
    "return sizeof static struct switch typedef typeof union volatile while "
#define C_TYPES \
    "bool char double float int long short signed unsigned void size_t ssize_t ptrdiff_t wchar_t int8_t " \
    "int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t intptr_t uintptr_t FILE "
#define JS_WORDS \
    "as async await break case catch class const continue debugger default delete do else export extends " \
    "finally for from function get if import in instanceof let new of return set static super switch throw " \
    "try typeof var void while with yield "
#define CONSTANTS "true false null undefined nil None True False NULL nullptr NaN this"

enum { JS = SYNTAX_PLAIN + 1, CSS };
static const Syntax languages[] = {
    [SYNTAX_GENERIC] = {"blood kt kts kotlin swift php dart zig scala groovy proto", "//", "/*", "*/",
        "let const var if else elif then end do for while in of match switch case break continue return def "
        "function fn func fun class enum struct type interface async await yield import export from as pub "
        "priv private public protected static mut new try catch throw throws except finally with pass not and "
        "or package use impl mod go select where test assert needs is when val override abstract",
        "void int str float string bool char", TRIPLE | KEYS},
    [SYNTAX_PLAIN] = {"text txt plaintext plain", NULL, NULL, NULL, "", "", 0},
    [JS] = {"js javascript mjs cjs jsx node", "//", "/*", "*/", JS_WORDS, "", TICKS | ESCAPED | REGEX | CAPITALS},
    [CSS] = {"css", NULL, "/*", "*/", "", "", STYLE},
    {"ts typescript mts cts tsx", "//", "/*", "*/",
        JS_WORDS "abstract asserts declare enum implements infer interface is keyof module namespace override "
        "private protected public readonly satisfies type unique",
        "any bigint boolean never number object string symbol unknown",
        TICKS | ESCAPED | REGEX | CAPITALS},
    {"cs csharp c# csx", "//", "/*", "*/",
        "abstract add as async await base break case catch checked class const continue default delegate do "
        "else enum event explicit extern finally fixed for foreach get goto if implicit in init interface "
        "internal is lock namespace new not operator or and out override params partial private protected "
        "public readonly record ref remove required return sealed set sizeof stackalloc static struct switch "
        "throw try typeof unchecked unsafe using virtual volatile when where while with yield",
        "bool byte char decimal double dynamic float int long nint nuint object sbyte short string uint ulong "
        "ushort var void", TRIPLE | DIRECTIVES | VERBATIM | CAPITALS},
    {"go golang", "//", "/*", "*/",
        "break case chan const continue default defer else fallthrough for func go goto if import interface "
        "map package range return select struct switch type var",
        "any bool byte comparable complex128 complex64 error float32 float64 int int16 int32 int64 int8 rune "
        "iota string uint uint16 uint32 uint64 uint8 uintptr", TICKS},
    {"c", "//", "/*", "*/", C_WORDS, C_TYPES, DIRECTIVES},
    {"cpp c++ cc cxx h hpp hh hxx ino objc", "//", "/*", "*/",
        C_WORDS "alignas alignof and catch class co_await co_return co_yield concept consteval constexpr "
        "constinit const_cast decltype delete dynamic_cast explicit export final friend mutable namespace new "
        "noexcept not operator or override private protected public reinterpret_cast requires static_assert "
        "static_cast template thread_local throw try typeid typename using virtual",
        C_TYPES "char8_t char16_t char32_t string string_view vector", DIRECTIVES | CPP | CAPITALS},
    {"rs rust", "//", "/*", "*/",
        "as async await break const continue crate dyn else enum extern fn for if impl in let loop match mod "
        "move mut pub ref return static struct super trait type union unsafe use where while",
        "bool char f32 f64 i8 i16 i32 i64 i128 isize str u8 u16 u32 u64 u128 usize self Self super", RUST | CAPITALS},
    {"html htm xhtml xml xaml csproj vue svelte svg", NULL, "<!--", "-->", "", "", MARKUP},
    {"scss less sass", "//", "/*", "*/", "", "", STYLE},
    {"json jsonc json5", "//", "/*", "*/", "", "", KEYS},
    {"java", "//", "/*", "*/",
        "abstract assert break case catch class continue default do else enum extends final finally for if "
        "implements import instanceof interface native new package permits private protected public record "
        "return sealed static super switch synchronized throw throws transient try volatile while yield",
        "boolean byte char double float int long short var void", TRIPLE | CAPITALS},
    {"py python pyi pyw", "#", NULL, NULL,
        "and as assert async await break case class continue def del elif else except finally for from global "
        "if import in is lambda match nonlocal not or pass raise return try while with yield",
        "bool bytes dict float int list object self set str tuple", TRIPLE | TRIPLE_ONE | KEYS},
    {"rb ruby pl perl r", "#", NULL, NULL,
        "alias and begin break case class def do else elsif end ensure for foreach function if in module my "
        "next not or our package redo require rescue return sub then unless until use when while yield", "",
        VARIABLES | WORDS},
    {"sh bash shell zsh fish ps1 powershell console", "#", NULL, NULL,
        "break case continue declare do done elif else end esac eval exec exit export fi for function if in "
        "local readonly return select set shift source then trap unset until while", "",
        VARIABLES | WORDS | FIELDS},
    {"yaml yml toml ini cfg conf", "#", NULL, NULL, "", "", TRIPLE | TRIPLE_ONE | WORDS | KEYS | FIELDS},
    {"sql", "--", "/*", "*/",
        "add all alter and as asc begin between by case check commit constraint create default delete desc "
        "distinct drop else end exists foreign from full group having if in index inner insert into is join key "
        "left like limit not offset on or order outer primary references returning right rollback select set "
        "table then union unique update using values view when where with",
        "bigint blob boolean char date decimal float int integer numeric real serial text timestamp uuid varchar",
        NOCASE},
    {"lua", "--", "--[[", "]]",
        "and break do else elseif end for function goto if in local not or repeat return then until while", "", 0},
    {"hs haskell", "--", "{-", "-}",
        "case class data deriving do else forall if import in infix infixl infixr instance let module newtype "
        "of then type where", "", CAPITALS},
};

int syntax_find(const char *name, int n) {
    char key[24];
    if (n <= 0 || n >= (int)sizeof key) return -1;
    memcpy(key, name, n);
    key[n] = 0;
    for (int i = 0; i < (int)G_N_ELEMENTS(languages); ++i)
        if (extension_in(key, languages[i].names)) return i;
    return -1;
}

static bool has_word(const char *s, int n, const char *words, bool nocase) {
    for (const char *p = words; *p;) {
        int len = (int)strcspn(p, " ");
        if (len == n && !(nocase ? g_ascii_strncasecmp(p, s, n) : strncmp(p, s, n))) return true;
        p += len;
        while (*p == ' ') ++p;
    }
    return false;
}

static inline char peek(const char *s, int n, int i) { return i < n ? s[i] : 0; }
static inline bool starts(const char *s, int n, int i, const char *text) {
    int len = text ? (int)strlen(text) : 0;
    return len && n - i >= len && !memcmp(s + i, text, len);
}
static inline bool letter(char c) { return g_ascii_isalpha(c) || c == '_' || (uint8_t)c >= 128; }
static inline bool wordy(char c) { return letter(c) || g_ascii_isdigit(c); }
static inline void mark(uint8_t *styles, int from, int to, uint8_t color) {
    if (styles && to > from) memset(styles + from, color, to - from);
}
static int past(const char *s, int n, int i, const char *text) {
    const char *end = i < n ? g_strstr_len(s + i, n - i, text) : NULL;
    return end ? (int)(end - s) + (int)strlen(text) : -1;
}
static int quoted(const char *s, int n, int i, char quote, bool escapes, bool *closed) {
    while (i < n) {
        char c = s[i++];
        if (c == quote) { *closed = true; return i; }
        if (escapes && c == '\\' && i < n) ++i;
    }
    *closed = false;
    return n;
}

// Finish the multiline token that contains position i.
static int resume(const Syntax *x, int *mode, const char *s, int n, int i) {
    int end = -1;
    bool closed;
    if (*mode == BLOCK) {
        end = past(s, n, i, x->close);
    } else if (*mode == TRIPLE_D || *mode == TRIPLE_S) {
        end = past(s, n, i, *mode == TRIPLE_D ? "\"\"\"" : "'''");
    } else if (*mode == TICK || *mode == LONG_STRING) {
        end = quoted(s, n, i, *mode == TICK ? '`' : '"', *mode == LONG_STRING || x->flags & ESCAPED, &closed);
        if (!closed) end = -1;
    } else if (*mode == AT_STRING) {
        do end = quoted(s, n, end < 0 ? i : end + 1, '"', false, &closed);
        while (closed && peek(s, n, end) == '"');
        if (!closed) end = -1;
    } else if (*mode == CPP_RAW) {
        // The delimiter is not part of the state. Accept any plausible one.
        for (; i < n && end < 0; ++i) {
            if (s[i] != ')') continue;
            int j = i + 1;
            while (j < n && j - i <= 16 && wordy(s[j])) ++j;
            if (peek(s, n, j) == '"') end = j + 1;
        }
    } else {
        int hashes = *mode - RUST_RAW;
        for (; i < n && end < 0; ++i) {
            if (s[i] != '"') continue;
            int j = i + 1;
            while (j < n && j - i <= hashes && s[j] == '#') ++j;
            if (j - i - 1 == hashes) end = j;
        }
    }
    if (end < 0) return n;
    *mode = NORMAL;
    return end;
}

static int number(const char *s, int n, int i) {
    bool hex = s[i] == '0' && (peek(s, n, i + 1) | 32) == 'x';
    for (++i; i < n; ++i) {
        char next = peek(s, n, i + 1);
        if (g_ascii_isalnum(s[i]) || s[i] == '_') continue;
        if (s[i] == '.' && g_ascii_isdigit(next)) continue;
        if (s[i] == '\'' && g_ascii_isalnum(next) && g_ascii_isdigit(s[i - 1])) continue;
        if ((s[i] == '+' || s[i] == '-') && !hex && (s[i - 1] | 32) == 'e' && g_ascii_isdigit(next)) continue;
        break;
    }
    return i;
}

static int regex(const char *s, int n, int i) {
    bool set = false;
    for (++i; i < n; ++i) {
        if (s[i] == '\\') ++i;
        else if (s[i] == '[') set = true;
        else if (s[i] == ']') set = false;
        else if (s[i] == '/' && !set) {
            for (++i; i < n && g_ascii_isalpha(s[i]); ++i) {}
            return i;
        }
    }
    return -1;
}

static uint8_t word_color(const Syntax *x, const char *s, int n, int from, int to) {
    const char *word = s + from;
    int len = to - from;
    char next = peek(s, n, to);
    if (x->flags & NOCASE ? has_word(word, len, "true false null", true) : has_word(word, len, CONSTANTS, false))
        return NUMBER;
    if (has_word(word, len, x->keywords, x->flags & NOCASE)) return KEYWORD;
    if (has_word(word, len, x->types, x->flags & NOCASE)) return TYPE;
    if (next == '(' || (x->flags & RUST && next == '!' && peek(s, n, to + 1) != '=')) return CALL;
    if (x->flags & CAPITALS && g_ascii_isupper(*word)) {
        if (len == 1) return TYPE;
        for (int i = 1; i < len; ++i)
            if (g_ascii_islower(word[i])) return TYPE;
    }
    return BODY;
}

static int code_line(const Syntax *x, int mode, const char *s, int n, uint8_t *styles) {
    unsigned flags = x->flags;
    int i = 0;
    char last = 0; // Previous significant character, to tell / from a regex
    if (mode) {
        uint8_t color = mode == BLOCK ? COMMENT : STRING;
        i = resume(x, &mode, s, n, 0);
        mark(styles, 0, i, color);
        last = '"';
    } else {
        while (i < n && (g_ascii_isspace(s[i]) || (flags & FIELDS && s[i] == '-' && peek(s, n, i + 1) == ' '))) ++i;
        if (flags & DIRECTIVES && peek(s, n, i) == '#') {
            int from = i++;
            while (i < n && g_ascii_isspace(s[i])) ++i;
            int name = i;
            while (i < n && wordy(s[i])) ++i;
            mark(styles, from, i, KEYWORD);
            if (has_word(s + name, i - name, "include include_next import embed", false)) {
                const char *open = memchr(s + i, '<', n - i);
                int end = open ? past(s, n, (int)(open - s), ">") : -1;
                if (end > 0) { mark(styles, (int)(open - s), end, STRING); i = end; }
            }
        } else if (flags & FIELDS) {
            int end = i;
            while (end < n && (wordy(s[end]) || strchr("-./", s[end]))) ++end;
            int next = end;
            while (next < n && s[next] == ' ') ++next;
            char c = peek(s, n, next);
            if (end > i && ((c == ':' && (next + 1 == n || s[next + 1] == ' ')) || c == '=')) {
                mark(styles, i, end, CALL);
                i = end;
            } else if (peek(s, n, i) == '[') {
                const char *close = memchr(s + i, ']', n - i);
                if (close && !*x->keywords) {
                    mark(styles, i, (int)(close - s) + 1, KEYWORD);
                    i = (int)(close - s) + 1;
                }
            }
        }
    }
    while (i < n) {
        int from = i;
        char c = s[i], next = peek(s, n, i + 1);
        uint8_t color = BODY;
        bool joined = flags & WORDS && i && !g_ascii_isspace(s[i - 1]);
        if (starts(s, n, i, x->open)) {
            mode = BLOCK;
            i = resume(x, &mode, s, n, i + (int)strlen(x->open));
            mark(styles, from, i, COMMENT);
            continue;
        }
        if (starts(s, n, i, x->line) && !joined) {
            mark(styles, i, n, COMMENT);
            break;
        }
        if (g_ascii_isspace(c)) { ++i; continue; }
        int open = 0; // Length of an opening delimiter that can span lines
        if (flags & TRIPLE && starts(s, n, i, "\"\"\"")) { mode = TRIPLE_D; open = 3; }
        else if (flags & TRIPLE_ONE && starts(s, n, i, "'''")) { mode = TRIPLE_S; open = 3; }
        else if (flags & TICKS && c == '`') { mode = TICK; open = 1; }
        else if (flags & VERBATIM && c == '@' && next == '"') { mode = AT_STRING; open = 2; }
        else if (flags & VERBATIM && (starts(s, n, i, "$@\"") || starts(s, n, i, "@$\""))) { mode = AT_STRING; open = 3; }
        else if (flags & RUST && c == '"') { mode = LONG_STRING; open = 1; }
        else if (flags & RUST && (c == 'r' || (c == 'b' && next == 'r'))) {
            int j = i + (c == 'b') + 1, hashes = 0;
            while (peek(s, n, j + hashes) == '#') ++hashes;
            if (peek(s, n, j + hashes) == '"') {
                mode = RUST_RAW + MIN(hashes, MAX_HASHES);
                open = j + hashes + 1 - i;
            }
        }
        if (open) {
            i = resume(x, &mode, s, n, i + open);
            color = STRING;
        } else if (flags & RUST && c == '\'' && next != '\\' &&
                   (i + 1 >= n || peek(s, n, i + 1 + g_utf8_skip[(uint8_t)next]) != '\'')) {
            ++i;
            while (i < n && wordy(s[i])) ++i;
            color = TYPE; // A lifetime
        } else if ((c == '"' || c == '\'' || c == '`') && !(joined && c == '\'' && wordy(s[i - 1]))) {
            bool closed;
            i = quoted(s, n, i + 1, c, !(flags & WORDS && c == '\''), &closed);
            color = flags & KEYS && peek(s, n, i) == ':' ? CALL : STRING;
        } else if (g_ascii_isdigit(c)) {
            i = number(s, n, i);
            color = NUMBER;
        } else if (c == '/' && flags & REGEX && (!last || strchr("(,=:[!&|?{;+", last)) && regex(s, n, i) > 0) {
            i = regex(s, n, i);
            color = STRING;
        } else if (flags & VARIABLES && c == '$' && (wordy(next) || next == '{')) {
            i += 2;
            while (i < n && (next == '{' ? s[i - 1] != '}' : wordy(s[i]))) ++i;
            color = TYPE;
        } else if (c == '@' && letter(next)) {
            for (++i; i < n && wordy(s[i]); ++i) {}
            color = CALL;
        } else if (letter(c) || (c == '$' && flags & REGEX)) {
            while (i < n && (wordy(s[i]) || (s[i] == '$' && flags & REGEX))) ++i;
            if (flags & CPP && peek(s, n, i) == '"' && has_word(s + from, i - from, "R LR uR UR u8R", false)) {
                mode = CPP_RAW;
                i = resume(x, &mode, s, n, i + 1);
                color = STRING;
            } else {
                // This scan may run for state only. A keyword such as return
                // affects a following regex, so check it in both cases.
                if (styles) color = word_color(x, s, n, from, i);
                int tag = from - (from && s[from - 1] == '/'); // JSX
                if (flags & REGEX && tag && s[tag - 1] == '<' && (tag < 2 || tag < from || !wordy(s[tag - 2])))
                    color = KEYWORD;
                mark(styles, from, i, color);
                last = flags & REGEX && has_word(s + from, i - from,
                           "return case typeof in of delete void throw else do yield await", false) ? '(' : 'a';
                continue;
            }
        } else {
            ++i;
        }
        mark(styles, from, i, color);
        last = color == BODY ? c : 'a';
    }
    return mode;
}

// A block follows a selector. Anything else before ; or } is a declaration.
static bool selector(const char *s, int n, int i, int *until) {
    char last = 0;
    int limit = MIN(n, i + 512);
    for (; i < limit; ++i) {
        if (s[i] == '{' || s[i] == ';' || s[i] == '}') break;
        if (!g_ascii_isspace(s[i])) last = s[i];
    }
    *until = i;
    return i < limit ? s[i] == '{' : last == ',';
}

static int style_line(const Syntax *x, int mode, const char *s, int n, uint8_t *styles) {
    int i = 0, until = -1;
    bool select = false;
    if (mode) {
        i = resume(x, &mode, s, n, 0);
        mark(styles, 0, i, COMMENT);
    }
    while (i < n) {
        int from = i;
        char c = s[i], next = peek(s, n, i + 1);
        uint8_t color = BODY;
        if (starts(s, n, i, x->open)) {
            mode = BLOCK;
            i = resume(x, &mode, s, n, i + 2);
            mark(styles, from, i, COMMENT);
            continue;
        }
        if (starts(s, n, i, x->line) && !(i && s[i - 1] == ':')) {
            mark(styles, i, n, COMMENT);
            break;
        }
        if (styles && i > until) select = selector(s, n, i, &until);
        bool name = letter(c) || (c == '-' && (letter(next) || next == '-'));
        if (c == '"' || c == '\'') {
            bool closed;
            i = quoted(s, n, i + 1, c, true, &closed);
            color = STRING;
        } else if (name || ((c == '@' || c == '#' || c == '.' || c == '$' || c == '!') && (letter(next) || next == '-')) ||
                   (c == '#' && g_ascii_isdigit(next))) {
            for (++i; i < n && (wordy(s[i]) || s[i] == '-'); ++i) {}
            int after = i;
            while (after < n && s[after] == ' ') ++after;
            if (c == '@' || c == '!') color = KEYWORD;
            else if (c == '.') color = TYPE;
            else if (c == '#') color = select ? TYPE : NUMBER;
            else if (peek(s, n, i) == '(' || c == '$') color = CALL;
            else if (select) color = from && s[from - 1] == ':' ? CALL : KEYWORD;
            else if (peek(s, n, after) == ':') color = CALL;
        } else if (g_ascii_isdigit(c) || (c == '.' && g_ascii_isdigit(next))) {
            i = number(s, n, i);
            if (peek(s, n, i) == '%') ++i;
            color = NUMBER;
        } else {
            ++i;
        }
        mark(styles, from, i, color);
        if (i - from == 3 && starts(s, n, from, "url") && peek(s, n, i) == '(' && !strchr("\"' ", peek(s, n, i + 1))) {
            from = ++i;
            while (i < n && s[i] != ')') ++i;
            mark(styles, from, i, STRING);
        }
    }
    return mode;
}

static int closing_tag(const char *s, int n, int i, int embed) {
    const char *name = embed == SCRIPT ? "</script" : "</style";
    int len = (int)strlen(name);
    for (; i + len <= n; ++i)
        if (s[i] == '<' && !g_ascii_strncasecmp(s + i, name, len)) return i;
    return n;
}

static uint8_t markup_line(const Syntax *x, uint8_t state, const char *s, int n, uint8_t *styles) {
    int mode = state & MODE, embed = state >> 5, i = 0;
    while (i < n) {
        int from = i;
        if (mode == ATTR_D || mode == ATTR_S) {
            bool closed;
            i = quoted(s, n, i, mode == ATTR_D ? '"' : '\'', false, &closed);
            mark(styles, from, i, STRING);
            if (closed) mode = TAG;
        } else if (mode == TAG) {
            char c = s[i++];
            if (c == '>') {
                mode = NORMAL;
                if (i > 1 && s[i - 2] == '/') embed = 0;
            } else if (c == '"' || c == '\'') {
                mode = c == '"' ? ATTR_D : ATTR_S;
                mark(styles, from, i, STRING);
            } else if (!g_ascii_isspace(c) && c != '=' && c != '/') {
                while (i < n && !g_ascii_isspace(s[i]) && !strchr("=>\"'/", s[i])) ++i;
                mark(styles, from, i, from && s[from - 1] == '=' ? STRING : CALL);
            }
        } else if (embed) {
            int end = closing_tag(s, n, i, embed);
            mode = (embed == SCRIPT ? code_line : style_line)(languages + (embed == SCRIPT ? JS : CSS), mode, s + i,
                                                              end - i, styles ? styles + i : NULL);
            i = end;
            if (i == n) break;
            mode = embed = 0;
        } else if (mode == BLOCK) {
            i = resume(x, &mode, s, n, i);
            mark(styles, from, i, COMMENT);
        } else if (starts(s, n, i, x->open)) {
            mode = BLOCK;
            i = resume(x, &mode, s, n, i + 4);
            mark(styles, from, i, COMMENT);
        } else if (s[i] == '<' && (letter(peek(s, n, i + 1)) || strchr("/!?", peek(s, n, i + 1) ? s[i + 1] : ' '))) {
            bool closing = s[i + 1] == '/';
            i += letter(s[i + 1]) ? 1 : 2;
            int name = i;
            while (i < n && (wordy(s[i]) || strchr("-:.", s[i]))) ++i;
            mark(styles, name, i, KEYWORD);
            if (!closing && i - name == 6 && !g_ascii_strncasecmp(s + name, "script", 6)) embed = SCRIPT;
            if (!closing && i - name == 5 && !g_ascii_strncasecmp(s + name, "style", 5)) embed = SHEET;
            mode = TAG;
        } else if (s[i] == '&') {
            for (++i; i < n && (g_ascii_isalnum(s[i]) || s[i] == '#'); ++i) {}
            if (peek(s, n, i) == ';') mark(styles, from, ++i, NUMBER);
        } else {
            ++i;
        }
    }
    return (uint8_t)(embed << 5 | mode);
}

uint8_t syntax_line(int language, uint8_t state, const char *s, int n, uint8_t *styles) {
    if (language < 0 || language >= (int)G_N_ELEMENTS(languages) || language == SYNTAX_PLAIN) return 0;
    const Syntax *x = languages + language;
    if (x->flags & MARKUP) return markup_line(x, state, s, n, styles);
    return (uint8_t)(x->flags & STYLE ? style_line : code_line)(x, state & MODE, s, n, styles);
}
