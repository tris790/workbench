#pragma once
#include "draw.h"

enum { FONT_SIZE = 16, ADVANCE = 10 };

bool needs_shaping(const char *s, size_t n, const Uint8 *cells, int style);
void unicode_shutdown(void);
bool draw_unicode(const char *text, size_t length, const Uint8 *cells, int columns, float x, float y,
                  float height, int style, Uint32 color, const Uint32 *marks, unsigned hits, bool active);
