#pragma once
#include "browse/browser.h"
#include "draw.h"
#define PANES 32
typedef struct {
    Browser *view;
    int start, end, count;
    char **toggles;
    int changes;
} Selection;
typedef struct {
    Browser *browser;
    char *path, *query;
    bool nested;
    Selection selection, saved;
} Listing;
extern Listing listings[PANES];
extern SDL_Window *window;
void center_window(int width, int height);
extern SDL_Renderer *renderer;
extern float scale;
extern const char *startup_dir;
extern char *event_text;
extern bool scripting;
#define SLICE(x) const uint8_t *x, size_t x##_len
#define IS(x, literal) (x##_len == sizeof(literal) - 1 && !memcmp(x, literal, sizeof(literal) - 1))
static inline char *copy_str(const uint8_t *s, size_t n) {
    char *v = SDL_malloc(n + 1);
    if (!v)
        SDL_OutOfMemory();
    else {
        if (n)
            SDL_memcpy(v, s, n);
        v[n] = 0;
    }
    return v;
}
static inline char *joined(const char *dir, const char *name) {
    char *out = NULL;
    SDL_asprintf(&out, "%s%s%s", dir, dir[0] && dir[SDL_strlen(dir) - 1] == '/' ? "" : "/", name);
    return out;
}
void host_cursor(int shape);
void host_ime(const Rect *box);
void host_text(SLICE(text), int x, int y, int w, int style, uint32_t rgb);
int host_caret(SLICE(text), uint64_t caret, uint64_t anchor, const Rect *box);
uint64_t host_hit(SLICE(text), int x);
bool host_picked(uint64_t id, int i);
void drop_reset(void);
int drop_event(const SDL_DropEvent *event, Input *out, float mouse_scale);
const char *drop_first(void);
const char *clipboard_file(void);
void clipboard_changed(void);
void documents_shutdown(void);
const char *document_info(uint64_t id, bool error);
bool drop_copy(const char *destination);
void services_start(void);
void services_stop(void);
int service_event(SDL_Event *event);
void read_script(void *file);
void record_frame(bool rows);
const char *task_message(void);
const char *task_restored(void);
void task_cancel(void);
void listings_shutdown(void);
void queue_capture(char *path);
void capture_frame(void);
const char *metrics(void);
const char *selection_path(uint64_t id, int index);
void mark_command(void);
int take_stroke_points(const Input **points);
