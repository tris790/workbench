#pragma once
#include <SDL3/SDL.h>

// Main thread only. Paths are copied. An empty path cancels the current load.
void preview_init(SDL_Renderer *renderer);
void preview_shutdown(void);
void preview_select(const char *path);
void preview_refresh(void);
bool preview_tick(void);
bool preview_busy(void);
const char *preview_status(void);
void preview_toggle_play(void);
void preview_seek(double seconds);
bool preview_seek_hit(float x, float y);
void preview_seek_at(float x);
void preview_scroll(int lines);
void preview_draw(SDL_FRect area, SDL_FPoint pointer, bool scrubbing);

// Borrowed until eviction. A pending or unsupported image returns NULL.
SDL_Texture *preview_app_icon(bool terminal, const char *program);
SDL_Texture *preview_thumbnail(const char *path);

// 0 fits, a positive factor zooms around the cursor, -1 is actual size.
void preview_zoom(double factor, float mouse_x, float mouse_y);
void preview_pan(float dx, float dy);
double preview_scale(void);
