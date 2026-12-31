#pragma once
#include <stdint.h>

// Token classes shared by the Markdown editor, its fences and code previews.
enum { BODY, KEYWORD, NUMBER, STRING, COMMENT, CALL, TYPE, TOKENS };
enum { SYNTAX_GENERIC, SYNTAX_PLAIN };

// Look up a fence name or file extension. Returns -1 when it is unknown.
int syntax_find(const char *name, int n);

// Lex one line without its line break. The state carries comments, multiline
// strings and embedded HTML scripts to the next line. Zero starts a file.
// Token classes are written over zeroed styles, which may be NULL.
uint8_t syntax_line(int language, uint8_t state, const char *s, int n, uint8_t *styles);
