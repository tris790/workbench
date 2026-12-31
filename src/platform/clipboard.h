#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef _WIN32
// Add a standard bitmap to the clipboard that this thread has open. Pixels are
// 0xRRGGBB and the top byte is ignored.
bool clipboard_add_bitmap(const uint32_t *pixels, int width, int height, int stride);
#endif
