#pragma once
#include "ui/draw.h"

typedef struct Canvas Canvas;

Canvas *canvas_new(void);
void canvas_free(Canvas *c);
// The last chosen stroke width, color and background, shared by all boards.
// Only the UI thread may use these. Parsing rejects damaged text.
void canvas_style(char *out, size_t capacity);
bool canvas_set_style(const char *text);
void canvas_use_pen(Canvas *c);
// Only for a new board. The background is part of a saved document.
void canvas_use_paper(Canvas *c);
bool canvas_dirty(Canvas *c);
void canvas_saved(Canvas *c);
Canvas *canvas_snapshot(Canvas *c);
void canvas_saved_snapshot(Canvas *c, Canvas *snapshot);
bool canvas_busy(Canvas *c);
bool canvas_inking(Canvas *c);
bool canvas_writing(Canvas *c);
bool canvas_tick(Canvas *c);
const char *canvas_status(Canvas *c);

void canvas_draw(Canvas *c, Rect area, bool focused);
int canvas_cursor(Canvas *c, Rect area, const Input *e);
bool canvas_event(Canvas *c, Rect area, int type, const Input *e, const char *text);

// A worker may call these with exclusive access. Load into a fresh canvas.
// On success, the owner should SDL_free the returned buffer.
bool canvas_load(Canvas *c, const void *data, size_t size);
void *canvas_save(Canvas *c, size_t *size);
void *canvas_png(Canvas *c, bool transparent, size_t *size);
SDL_Surface *canvas_preview(const void *data, size_t size);
