#pragma once
#include "ui/draw.h"

typedef struct Markdown Markdown;
Markdown *markdown_new(void);
void markdown_free(Markdown *m);
bool markdown_load(Markdown *m, const void *data, size_t size);
void *markdown_save(Markdown *m, size_t *size);
void markdown_path(Markdown *m, const char *path);
void markdown_draw(Markdown *m, Rect area, bool focused);
bool markdown_event(Markdown *m, Rect area, int type, const Input *e, const char *text);
int markdown_cursor(Markdown *m, Rect area, const Input *e);
bool markdown_dirty(Markdown *m);
void markdown_saved(Markdown *m);
bool markdown_busy(Markdown *m);
bool markdown_tick(Markdown *m);
const char *markdown_status(Markdown *m);
Uint64 markdown_revision(Markdown *m);
void markdown_saved_revision(Markdown *m, Uint64 rev);

// Read-only rendering for the preview pane. Returns NULL when the extension
// is neither Markdown nor a known language.
Markdown *markdown_viewer(const char *path, const char *text);
void markdown_view(Markdown *m, Rect area);
void markdown_scroll(Markdown *m, int lines);

// Wait for image decoders abandoned by closed documents.
void markdown_shutdown(void);
