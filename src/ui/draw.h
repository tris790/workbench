#pragma once
#include <SDL3/SDL.h>
typedef struct {
    int x, y, w, h;
} Rect;
typedef struct {
    int x, y, dx, dy, mods, clicks;
    double wheel;
    // The part of x and y below a whole pixel.
    double fx, fy;
} Input;
bool draw_init(SDL_Renderer *renderer, float scale);
void draw_shutdown(void);
void draw_text(const char *text, float x, float y, float width, int style, uint32_t rgb);
int text_width(const char *text, int style);
unsigned text_cells(const char *text, size_t length, Uint8 *cells);
void format_bytes(char *out, size_t n, uint64_t bytes);
void host_fill(const Rect *box, uint32_t rgb);
void host_panel(const Rect *box);
void host_present(void);
