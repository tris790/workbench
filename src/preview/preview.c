#include "preview.h"
#include "platform/system.h"
#include "internal.h"
#include "ui/draw.h"
#include "markdown/markdown.h"
#include <math.h>
#include <libavutil/log.h>

enum { THUMBNAILS = 512 };
typedef enum { FILE_ICON, EDITOR_ICON, TERMINAL_ICON } IconKind;
typedef struct {
    char *path;
    SDL_AtomicU32 generation;
    Uint64 last_use;
    Uint32 hash;
    IconKind kind;
    bool pending;
    SDL_Surface *ready;
    SDL_Texture *texture;
} Thumbnail;

// One replaceable mailbox per direction. The tiny row icons have their own
// worker and cache so that a video or PDF cannot block the visible file list.
static struct {
    SDL_Mutex *lock;
    SDL_Condition *changed;
    SDL_Thread *loader, *icons;
    SDL_AtomicU32 generation;
    bool stopping;
    PreviewRequest pending;
    PreviewContent ready;
    Thumbnail cache[THUMBNAILS];
    Uint64 access;
    bool uploads;
} work;

// Only the UI owns textures, the displayed content and the viewport.
typedef struct {
    SDL_Renderer *renderer;
    SDL_Texture *texture, *detail_texture;
    SDL_Rect detail_crop;
    PreviewContent shown;
    Markdown *document; // Rendered Markdown or highlighted code
    char *path;
    bool busy, play_on_ready, detail;
    int page, line, max_line, wrap_columns, rows;
    Uint32 *starts;
    char *wrapped;
    SDL_FRect area;
    double scale;
    float offset_x, offset_y;
    Uint64 hint_until;
} View;
static View view;

bool preview_publish(const PreviewRequest *request, PreviewContent content) {
    SDL_LockMutex(work.lock);
    bool accepted = !obsolete(request);
    if (accepted) {
        if (!content.bitmap && !content.text) {
            content.bitmap = work.ready.bitmap;
            work.ready.bitmap = NULL;
        }
        PreviewContent old = work.ready;
        work.ready = content;
        content = old;
    }
    SDL_UnlockMutex(work.lock);
    discard_content(&content);
    return accepted;
}

static int SDLCALL load_preview(void *unused) {
    (void)unused;
    bool trimmed = true;
    for (;;) {
        SDL_LockMutex(work.lock);
        while (!work.stopping && !work.pending.path) {
            if (trimmed) {
                SDL_WaitCondition(work.changed, work.lock);
            } else if (!SDL_WaitConditionTimeout(work.changed, work.lock, 1000)) {
                // Decoders leave tens of megabytes in per-thread heaps. Give
                // it back once browsing pauses, without slowing the next file.
                SDL_UnlockMutex(work.lock);
                release_free_memory();
                SDL_LockMutex(work.lock);
                trimmed = true;
            }
        }
        trimmed = false;
        if (work.stopping) { SDL_UnlockMutex(work.lock); return 0; }
        PreviewRequest request = work.pending;
        work.pending = (PreviewRequest){0};
        SDL_UnlockMutex(work.lock);
        preview_publish(&request, preview_decode(&request));
        SDL_free(request.path);
    }
}

static int SDLCALL load_icons(void *unused) {
    (void)unused;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    for (;;) {
        SDL_LockMutex(work.lock);
        Thumbnail *slot = NULL;
        while (!work.stopping) {
            for (size_t i = 0; i < THUMBNAILS; ++i) {
                Thumbnail *t = &work.cache[i];
                if (t->pending && (!slot || t->last_use > slot->last_use)) slot = t;
            }
            if (slot) break;
            SDL_WaitCondition(work.changed, work.lock);
        }
        if (work.stopping) { SDL_UnlockMutex(work.lock); return 0; }
        IconKind kind = slot->kind;
        slot->pending = false;
        PreviewRequest request = {.path = SDL_strdup(slot->path), .thumbnail = true,
            .generation = &slot->generation, .id = SDL_GetAtomicU32(&slot->generation)};
        SDL_UnlockMutex(work.lock);
        if (!request.path) continue;
        PreviewContent icon = {0};
        if (kind == FILE_ICON) {
            icon = preview_decode(&request);
        } else {
            char *file = NULL;
            icon.bitmap = application_icon(kind == TERMINAL_ICON, request.path, &file);
            if (file) {
                SDL_free(request.path);
                request.path = file;
                icon = preview_decode(&request);
            }
        }
        SDL_free(request.path);
        SDL_LockMutex(work.lock);
        if (!obsolete(&request) && icon.bitmap) {
            slot->ready = icon.bitmap;
            icon.bitmap = NULL;
            work.uploads = true;
        }
        SDL_UnlockMutex(work.lock);
        discard_content(&icon);
    }
}

void preview_init(SDL_Renderer *renderer) {
    view.renderer = renderer;
    // Cancelled probes are normal while scrolling through media.
    av_log_set_level(AV_LOG_FATAL);
    work.lock = SDL_CreateMutex();
    work.changed = SDL_CreateCondition();
    if (work.lock && work.changed) {
        work.loader = SDL_CreateThread(load_preview, "preview", NULL);
        work.icons = SDL_CreateThread(load_icons, "icons", NULL);
    }
}

static void invalidate(Thumbnail *slot) {
    SDL_AddAtomicU32(&slot->generation, 1);
    SDL_free(slot->path);
    SDL_DestroySurface(slot->ready);
    SDL_DestroyTexture(slot->texture);
    slot->path = NULL;
    slot->ready = NULL;
    slot->texture = NULL;
    slot->last_use = 0;
    slot->pending = false;
}

static void request_load(bool load) {
    SDL_LockMutex(work.lock);
    Uint32 id = SDL_AddAtomicU32(&work.generation, 1) + 1;
    SDL_free(work.pending.path);
    discard_content(&work.ready);
    work.pending = (PreviewRequest){.path = load && work.loader ? SDL_strdup(view.path) : NULL,
        .generation = &work.generation, .id = id, .play = view.shown.playing,
        .position = view.shown.position, .page = view.page, .detail = view.detail};
    view.busy = work.pending.path != NULL;
    if (view.busy) SDL_BroadcastCondition(work.changed);
    else if (load) view.shown.kind = FAILED;
    SDL_UnlockMutex(work.lock);
}

static void discard_shown(void) {
    SDL_free(view.starts);
    SDL_free(view.wrapped);
    view.starts = NULL;
    view.wrapped = NULL;
    view.wrap_columns = view.rows = 0;
    markdown_free(view.document);
    view.document = NULL;
    discard_content(&view.shown);
}

static void select_path(const char *path) {
    SDL_free(view.path);
    SDL_DestroyTexture(view.texture);
    SDL_DestroyTexture(view.detail_texture);
    discard_shown();
    view = (View){.renderer = view.renderer, .area = view.area,
                          .path = path && *path ? SDL_strdup(path) : NULL};
    request_load(view.path != NULL);
}

void preview_select(const char *path) {
    if (view.path ? path && SDL_strcmp(view.path, path) == 0 : !path || !*path) return;
    select_path(path);
}

void preview_refresh(void) {
    SDL_LockMutex(work.lock);
    for (size_t i = 0; i < THUMBNAILS; ++i) invalidate(&work.cache[i]);
    SDL_UnlockMutex(work.lock);
    char *path = view.path ? SDL_strdup(view.path) : NULL;
    select_path(path);
    SDL_free(path);
}

void preview_shutdown(void) {
    select_path(NULL);
    SDL_LockMutex(work.lock);
    work.stopping = true;
    for (size_t i = 0; i < THUMBNAILS; ++i) invalidate(&work.cache[i]);
    SDL_BroadcastCondition(work.changed);
    SDL_UnlockMutex(work.lock);
    if (work.loader) SDL_WaitThread(work.loader, NULL);
    if (work.icons) SDL_WaitThread(work.icons, NULL);
    markdown_shutdown();
    SDL_DestroyCondition(work.changed);
    SDL_DestroyMutex(work.lock);
    SDL_zero(work);
    SDL_zero(view);
}

static SDL_Texture *cached_icon(IconKind kind, const char *path) {
    if (!path || !work.icons) return NULL;
    Uint32 hash = SDL_murmur3_32(path, SDL_strlen(path), 0);
    SDL_LockMutex(work.lock);
    Thumbnail *slot = &work.cache[0];
    for (size_t i = 0; i < THUMBNAILS; ++i) {
        Thumbnail *t = &work.cache[i];
        if (!t->path || (t->kind == kind && t->hash == hash && SDL_strcmp(t->path, path) == 0)) { slot = t; break; }
        if (t->last_use < slot->last_use) slot = t;
    }
    if (!slot->path || slot->kind != kind || SDL_strcmp(slot->path, path) != 0) {
        invalidate(slot);
        slot->path = SDL_strdup(path);
        slot->kind = kind;
        slot->hash = hash;
        slot->pending = slot->path != NULL;
        SDL_BroadcastCondition(work.changed);
    }
    slot->last_use = ++work.access;
    SDL_UnlockMutex(work.lock);
    return slot->texture;
}

SDL_Texture *preview_thumbnail(const char *path) {
    return path && *path ? cached_icon(FILE_ICON, path) : NULL;
}

SDL_Texture *preview_app_icon(bool terminal, const char *program) {
    return cached_icon(terminal ? TERMINAL_ICON : EDITOR_ICON, program ? program : "");
}

static bool upload_icons(void) {
    // Upload in small batches, never hold the lock across renderer calls.
    int count = 0;
    SDL_LockMutex(work.lock);
    if (work.uploads) {
        work.uploads = false;
        for (size_t i = 0; i < THUMBNAILS; ++i) {
            Thumbnail *slot = &work.cache[i];
            if (!slot->ready) continue;
            if (++count > 16) { work.uploads = true; break; }
            SDL_Surface *ready = slot->ready;
            slot->ready = NULL;
            SDL_UnlockMutex(work.lock);
            slot->texture = SDL_CreateTextureFromSurface(view.renderer, ready);
            SDL_DestroySurface(ready);
            SDL_LockMutex(work.lock);
        }
    }
    SDL_UnlockMutex(work.lock);
    return count != 0;
}

static bool playable(void) { return view.shown.kind == AUDIO || view.shown.kind == VIDEO; }

bool preview_tick(void) {
    bool changed = upload_icons();
    if (view.hint_until && SDL_GetTicks() >= view.hint_until) {
        view.hint_until = 0;
        changed = true;
    }
    if (view.document && markdown_tick(view.document)) changed = true;
    SDL_LockMutex(work.lock);
    PreviewContent next = work.ready;
    work.ready = (PreviewContent){0};
    SDL_UnlockMutex(work.lock);
    if (!next.kind) return changed;
    view.busy = false;
    if (view.detail && view.shown.kind == IMAGE && view.texture) {
        // Keep the fitted texture while zooming. A full camera frame can be
        // tens of megabytes, so only its visible region goes to the GPU.
        if (next.kind == IMAGE && next.bitmap) {
            SDL_DestroySurface(view.shown.bitmap);
            view.shown.bitmap = next.bitmap;
            next.bitmap = NULL;
        }
        discard_content(&next);
        return true;
    }
    if (next.bitmap) {
        SDL_Surface *surface = next.bitmap;
        if (!view.texture || view.texture->w != surface->w || view.texture->h != surface->h ||
            view.texture->format != surface->format) {
            SDL_DestroyTexture(view.texture);
            view.texture = SDL_CreateTexture(view.renderer, surface->format, SDL_TEXTUREACCESS_STREAMING,
                                             surface->w, surface->h);
        }
        if (!view.texture || !SDL_UpdateTexture(view.texture, NULL, surface->pixels, surface->pitch)) {
            SDL_DestroyTexture(view.texture);
            view.texture = NULL;
            next.kind = FAILED;
            next.text = SDL_strdup("Cannot display picture");
        }
        SDL_DestroySurface(surface);
        next.bitmap = NULL;
    }
    discard_shown();
    view.shown = next;
    if (next.contents) view.document = markdown_viewer(view.path, next.text);
    if (view.play_on_ready && playable()) preview_toggle_play();
    view.play_on_ready = false;
    return true;
}

bool preview_busy(void) { return view.busy || (view.document && markdown_busy(view.document)); }

const char *preview_status(void) {
    static const char *names[] = {"empty","text","folder","archive","pdf","image","audio",
                                  "video","binary","error"};
    if (view.busy && view.shown.kind != IMAGE) return "loading";
    if (view.shown.playing) return "playing";
    return names[view.shown.kind];
}

void preview_toggle_play(void) {
    if (!playable()) {
        if (view.busy) view.play_on_ready = !view.play_on_ready;
        return;
    }
    view.shown.playing = !view.shown.playing;
    if (view.shown.playing && !SDL_WasInit(SDL_INIT_AUDIO)) SDL_InitSubSystem(SDL_INIT_AUDIO);
    request_load(view.shown.playing);
}

enum { LINE_HEIGHT = 22, MEDIA_FOOTER = LINE_HEIGHT + 24 };

static SDL_FRect seek_track(void) {
    SDL_FRect a = view.area;
    return (SDL_FRect){a.x + 14, a.y + a.h - MEDIA_FOOTER, a.w - 28, 2};
}

static bool seekable(SDL_FRect track) {
    return playable() && view.shown.duration > 0 && track.w > 0 && track.y >= view.area.y;
}

bool preview_seek_hit(float x, float y) {
    SDL_FRect track = seek_track();
    // Leave room for the handle at both ends, even while the rail is thin.
    return seekable(track) && x >= track.x - 6 && x <= track.x + track.w + 6 &&
           y >= track.y - 10 && y < track.y + track.h + 10;
}

static double seek_position(double seconds) {
    // Stay just inside EOF without losing the last tenth of a short clip.
    double duration = view.shown.duration;
    double end = duration > 0 ? duration - fmin(.1, duration * .001) : 86400;
    return SDL_clamp(seconds, 0, end);
}

static double track_time(SDL_FRect track, float x) {
    return seek_position(view.shown.duration * (x - track.x) / track.w);
}

void preview_seek_at(float x) {
    SDL_FRect track = seek_track();
    if (!seekable(track)) return;
    view.shown.position = track_time(track, x);
    request_load(true);
}

void preview_seek(double seconds) {
    if (!playable() || !isfinite(seconds)) return;
    view.shown.position = seek_position(view.shown.position + seconds);
    request_load(true);
}

void preview_scroll(int lines) {
    if (!lines) return;
    if (view.shown.kind == PDF && view.shown.pages > 0) {
        int next = SDL_clamp(view.page + (lines > 0 ? 1 : -1), 0, view.shown.pages - 1);
        if (next != view.page) { view.page = next; request_load(true); }
    } else if (playable()) {
        preview_seek(lines > 0 ? 5 : -5);
    } else if (view.document) {
        markdown_scroll(view.document, lines);
    } else {
        view.line = (int)SDL_clamp((Sint64)view.line + lines, 0, view.max_line);
    }
}

static double native_width(void) { return view.shown.width ? view.shown.width : view.texture->w; }
static double native_height(void) { return view.shown.height ? view.shown.height : view.texture->h; }

static double pixel_density(void) {
    float x = 1, y = 1;
    SDL_GetRenderScale(view.renderer, &x, &y);
    return x > 0 ? x : 1;
}

double preview_scale(void) {
    if (view.scale) return view.scale;
    if (!view.texture || view.shown.kind != IMAGE) return 1;
    double fit = pixel_density() * fmin((view.area.w-18) / native_width(), (view.area.h-18) / native_height());
    return SDL_clamp(fit, .01, 20.);
}

void preview_pan(float dx, float dy) {
    if (view.shown.kind != IMAGE || !view.texture) return;
    double scale = preview_scale() / pixel_density();
    float x = (float)fmax(0, (scale * native_width() - view.area.w) * .5);
    float y = (float)fmax(0, (scale * native_height() - view.area.h) * .5);
    view.offset_x = SDL_clamp(view.offset_x + dx, -x, x);
    view.offset_y = SDL_clamp(view.offset_y + dy, -y, y);
}

void preview_zoom(double factor, float mouse_x, float mouse_y) {
    if (view.shown.kind != IMAGE || !view.texture || !isfinite(factor)) return;
    double old = preview_scale();
    view.scale = factor == 0 ? 0 : SDL_clamp(factor < 0 ? -factor : old * factor, .01, 20.);
    if (factor <= 0) {
        view.offset_x = view.offset_y = 0;
    } else {
        float x = mouse_x - view.area.x - view.area.w * .5f;
        float y = mouse_y - view.area.y - view.area.h * .5f;
        float ratio = (float)(view.scale / old);
        preview_pan((x - view.offset_x) * (1-ratio), (y - view.offset_y) * (1-ratio));
    }
    if (!view.detail && native_width() > view.texture->w && view.scale * native_width() > view.texture->w) {
        view.detail = true;
        request_load(true);
    }
    view.hint_until = SDL_GetTicks() + 1200;
}

static void box(float x, float y, float w, float h, Uint32 rgb) {
    SDL_FRect rect = {x, y, w, h};
    SDL_SetRenderDrawColor(view.renderer, (Uint8)(rgb >> 16), (Uint8)(rgb >> 8), (Uint8)rgb, 255);
    SDL_RenderFillRect(view.renderer, &rect);
}

static void center_text(const char *text, float y, int style, Uint32 color) {
    float w = (float)text_width(text, style);
    draw_text(text, view.area.x + fmaxf(8, (view.area.w-w)/2), y, view.area.w-16, style, color);
}

static void seek_dot(float x, float y, int r, Uint32 color) {
    for (int i = 0; i < r; ++i) {
        float w = roundf(sqrtf(r*r - (i+.5f)*(i+.5f)));
        box(x-w, y-i-1, w*2, 1, color);
        box(x-w, y+i, w*2, 1, color);
    }
}

static void media_time(char *text, size_t size, double seconds) {
    // At the end of the track, display the endpoint despite the decoder's EOF margin.
    if (view.shown.duration > 0 && seconds >= seek_position(view.shown.duration))
        seconds = view.shown.duration;
    int t = (int)fmin(seconds, 1e9);
    if (view.shown.duration > 0 && view.shown.duration < 10)
        SDL_snprintf(text, size, "0:%02d.%d", t, (int)(seconds*10) % 10);
    else if (view.shown.duration >= 3600)
        SDL_snprintf(text, size, "%d:%02d:%02d", t/3600, t/60%60, t%60);
    else
        SDL_snprintf(text, size, "%d:%02d", t/60, t%60);
}

// Return false when the timestamp needs to use the timer row in a short split.
static bool seek_hint(SDL_FRect track, float head, float x, bool scrubbing, const char *hint) {
    SDL_FRect a = view.area;
    float target = SDL_clamp(x, track.x, track.x + track.w);
    float center = track.y + track.h/2;
    box(fminf(head, target), center-2, fabsf(target-head), 4, 0x657faf);
    seek_dot(head, center, 4, 0x92b9ff);
    seek_dot(target, center, scrubbing ? 9 : 7, scrubbing ? 0x465a80 : 0x1d1e2a);
    seek_dot(target, center, scrubbing ? 6 : 5, 0xeff5ff);

    int width = text_width(hint, 1) + 18;
    if (width > a.w-12 || center-44 < a.y) return false;
    int left = (int)SDL_clamp(target - width/2, a.x+6, a.x+a.w-6-width);
    host_panel(&(Rect){left, (int)center-44, width, 30});
    draw_text(hint, left+9, center-40, width-18, 1, 0xeff5ff);
    return true;
}

static void controls(SDL_FPoint pointer, bool scrubbing) {
    SDL_FRect track = seek_track();
    if (track.w <= 0) return;
    double duration = view.shown.duration, elapsed = view.shown.position;
    float fraction = duration > 0 ? (float)SDL_clamp(elapsed / duration, 0., 1.) : 0;
    float played = roundf(track.w * fraction);
    bool aim = scrubbing ? seekable(track) : preview_seek_hit(pointer.x, pointer.y);
    float y = track.y, h = aim ? 4 : track.h;
    box(track.x, y + (track.h-h)/2, track.w, h, 0x3b4056);
    box(track.x, y + (track.h-h)/2, played, h, 0x8bb4fa);
    draw_text(view.shown.playing ? "Pause" : "Play", track.x, y+12, track.w, 1, 0x92b9ff);
    float available = track.w - text_width("Pause", 1) - 10;
    if (aim) {
        char hint[32];
        media_time(hint, sizeof hint, track_time(track, pointer.x));
        if (!seek_hint(track, track.x + played, pointer.x, scrubbing, hint)) {
            float tw = (float)text_width(hint, 1);
            if (tw <= available) draw_text(hint, track.x+track.w-tw, y+12, tw, 1, 0xeff5ff);
            return;
        }
    }
    char pos[32], total[32], timer[80];
    media_time(pos, sizeof pos, elapsed);
    media_time(total, sizeof total, duration);
    SDL_snprintf(timer, sizeof timer, "%s / %s", pos, total);
    const char *label = text_width(timer, 0) <= available ? timer : pos;
    float tw = (float)text_width(label, 0);
    if (tw <= available) draw_text(label, track.x+track.w-tw, y+12, tw, 0, 0xa8b1cb);
}

// Reflow only when the width changes. A tab expands to at most four
// spaces. No fixed-size row buffer can cut off a long grapheme sequence.
static void wrap_excerpt(int columns) {
    const char *text = view.shown.text;
    size_t length = SDL_strlen(text);
    if (!view.starts) view.starts = SDL_malloc((length + 1) * sizeof(*view.starts));
    if (!view.wrapped) view.wrapped = SDL_malloc(5 * length + 1);
    Uint8 *cells = SDL_malloc(length + 1);
    if (!view.starts || !view.wrapped || !cells || (length && !text_cells(text, length, cells))) {
        SDL_free(cells);
        view.rows = 0;
        return;
    }
    view.rows = 0;
    view.wrap_columns = columns;
    char *out = view.wrapped;
    for (size_t i = 0; i < length;) {
        view.starts[view.rows++] = (Uint32)(out - view.wrapped);
        int col = 0;
        while (i < length) {
            size_t next = i + 1;
            while (next < length && !cells[next]) ++next;
            const char *start = text + i;
            Uint32 ch = (Uint8)*start;
            if (ch >= 128) ch = SDL_StepUTF8(&start, NULL);
            if (ch == '\n' || ch == '\r' || ch == '\f' || ch == 0x85 || ch == 0x2028 || ch == 0x2029) {
                i = next;
                break;
            }
            if (col && col >= columns) break;
            if (ch == '\t') {
                do { *out++ = ' '; } while (++col % 4 && col < columns);
            } else {
                if (col && col + cells[i] > columns) break;
                SDL_memcpy(out, text + i, next - i);
                out += next - i;
                col += cells[i];
            }
            i = next;
        }
        *out++ = 0;
    }
    SDL_free(cells);
}

static void draw_excerpt(void) {
    SDL_FRect a = view.area;
    int rows = SDL_max(1, (int)((a.h - 18) / LINE_HEIGHT));
    int cell_width = text_width("0", 0);
    int columns = SDL_clamp((int)((a.w - 18) / SDL_max(1, cell_width)), 1, 512);
    if (columns != view.wrap_columns) wrap_excerpt(columns);
    if (!view.starts) return;
    view.max_line = SDL_max(0, view.rows - rows);
    view.line = SDL_min(view.max_line, view.line);
    for (int line = view.line; line < SDL_min(view.line + rows, view.rows); ++line) {
        const char *text = view.wrapped + view.starts[line];
        draw_text(text, a.x+9, a.y+9+(line-view.line)*LINE_HEIGHT, a.w-18, 0,
                  view.shown.kind == BINARY ? 0xa8b1cb : 0xc3cde9);
    }
    if (view.max_line) {
        float h = fmaxf(8, (a.h-8) * rows / view.rows);
        box(a.x+a.w-5, a.y+4+(a.h-8-h)*view.line/view.max_line, 3, h, 0x414459);
    }
}

// Retain a small margin around the visible source rectangle so that dragging
// across a large picture typically requires no pixel uploads.
static SDL_Texture *zoom_texture(SDL_FRect target, SDL_FRect visible, SDL_FRect *source) {
    SDL_Surface *detail = view.shown.bitmap;
    if (!detail || target.w * pixel_density() <= view.texture->w) return NULL;
    float sx = detail->w / target.w, sy = detail->h / target.h;
    SDL_FRect pixels = {(visible.x-target.x)*sx, (visible.y-target.y)*sy,
                        visible.w*sx, visible.h*sy};
    SDL_Rect needed = {(int)floorf(pixels.x), (int)floorf(pixels.y),
                       (int)ceilf(pixels.w)+1, (int)ceilf(pixels.h)+1};
    int width = SDL_min(1600, detail->w), height = SDL_min(1600, detail->h);
    needed.w = SDL_min(needed.w, detail->w-needed.x);
    needed.h = SDL_min(needed.h, detail->h-needed.y);
    if (needed.w > width || needed.h > height) return NULL;
    if (!view.detail_texture) {
        view.detail_texture = SDL_CreateTexture(view.renderer, detail->format,
                                                SDL_TEXTUREACCESS_STATIC, width, height);
        if (!view.detail_texture) return NULL;
    }
    SDL_Rect cached = view.detail_crop;
    if (needed.x < cached.x || needed.y < cached.y ||
        needed.x+needed.w > cached.x+cached.w || needed.y+needed.h > cached.y+cached.h) {
        int x = SDL_clamp(needed.x - (width-needed.w)/2, 0, detail->w - width);
        int y = SDL_clamp(needed.y - (height-needed.h)/2, 0, detail->h - height);
        Uint8 *data = (Uint8 *)detail->pixels + y * detail->pitch + x * 4;
        if (!SDL_UpdateTexture(view.detail_texture, NULL, data, detail->pitch)) return NULL;
        view.detail_crop = (SDL_Rect){x, y, width, height};
    }
    pixels.x -= view.detail_crop.x;
    pixels.y -= view.detail_crop.y;
    *source = pixels;
    return view.detail_texture;
}

static void draw_bitmap(void) {
    SDL_FRect a = view.area;
    if (view.shown.kind == IMAGE) preview_pan(0, 0);
    if (playable()) a.h -= MEDIA_FOOTER;
    if (view.shown.kind == PDF) a.h -= LINE_HEIGHT + 8;
    double scale = view.shown.kind == IMAGE ? preview_scale() / pixel_density() :
                   fmin((a.w-18) / native_width(), (a.h-18) / native_height());
    if (scale <= 0) return;
    float w = (float)(native_width() * scale), h = (float)(native_height() * scale);
    SDL_FRect target = {a.x+(a.w-w)*.5f+view.offset_x, a.y+(a.h-h)*.5f+view.offset_y, w, h};
    // The software renderer may allocate a temporary surface as large as the
    // *unclipped* destination. Crop in source space before applying large zoom.
    SDL_FRect visible;
    if (SDL_GetRectIntersectionFloat(&a, &target, &visible)) {
        SDL_FRect source;
        SDL_Texture *texture = zoom_texture(target, visible, &source);
        if (!texture) {
            texture = view.texture;
            float sx = texture->w / w, sy = texture->h / h;
            source = (SDL_FRect){(visible.x-target.x)*sx, (visible.y-target.y)*sy,
                                 visible.w*sx, visible.h*sy};
        }
        SDL_SetTextureScaleMode(texture, scale >= 3 ? SDL_SCALEMODE_NEAREST : SDL_SCALEMODE_LINEAR);
        SDL_RenderTexture(view.renderer, texture, &source, &visible);
    }
    if (view.shown.kind == PDF) {
        char pages[64];
        SDL_snprintf(pages, sizeof(pages), "Page %d / %d", view.page + 1, view.shown.pages);
        if (text_width(pages, 0) > a.w-16)
            SDL_snprintf(pages, sizeof(pages), "%d / %d", view.page + 1, view.shown.pages);
        center_text(pages, a.y+a.h, 0, 0xa8b1cb);
    } else if (view.hint_until) {
        char hint[80];
        SDL_snprintf(hint, sizeof(hint), "%d × %d", view.shown.width, view.shown.height);
        float width = fminf(a.w, text_width(hint, 0) + 16);
        float top = a.y+a.h-LINE_HEIGHT-18;
        box(a.x+(a.w-width)/2, top, width, LINE_HEIGHT+8, 0x242537);
        center_text(hint, top+4, 0, 0xc3cde9);
    }
}

void preview_draw(SDL_FRect area, SDL_FPoint pointer, bool scrubbing) {
    view.area = area;
    if (area.w < 20 || area.h < 20) return;
    SDL_Rect clip = {(int)area.x, (int)area.y, (int)area.w, (int)area.h}, previous;
    bool clipped = SDL_RenderClipEnabled(view.renderer);
    if (clipped) {
        SDL_GetRenderClipRect(view.renderer, &previous);
        if (!SDL_GetRectIntersection(&clip, &previous, &clip)) return;
    }
    SDL_SetRenderClipRect(view.renderer, &clip);
    float center = area.y + (area.h - LINE_HEIGHT)*.5f;
    if (view.shown.kind == FAILED) {
        center_text(view.shown.text ? view.shown.text : "Preview unavailable", center, 0, 0xa8b1cb);
    } else if (view.shown.kind == AUDIO) {
        char info[sizeof view.shown.audio_info];
        SDL_strlcpy(info, view.shown.audio_info, sizeof info);
        char *lines[3] = {info};
        int count = 1;
        while (count < 3 && text_width(lines[count-1], 0) > area.w-16) {
            char *separator = SDL_strstr(lines[count-1], "  ·  ");
            if (!separator) break;
            *separator = 0;
            lines[count++] = separator + SDL_strlen("  ·  ");
        }
        float top = center - (MEDIA_FOOTER + count*LINE_HEIGHT + 6)*.5f;
        center_text(view.shown.playing ? "Playing audio" : "Audio", top, 1, 0xd9ddef);
        for (int i = 0; i < count; ++i)
            center_text(lines[i], top+6+(i+1)*LINE_HEIGHT, 0, 0xa8b1cb);
    } else if (view.document) {
        markdown_view(view.document, (Rect){(int)area.x, (int)area.y, (int)area.w, (int)area.h});
    } else if (view.shown.text) {
        draw_excerpt();
    } else if (view.texture) {
        draw_bitmap();
    } else {
        center_text(view.busy ? "Loading…" : "Select a file", center, 0, 0x959eb8);
    }
    if (playable()) controls(pointer, scrubbing);
    SDL_SetRenderClipRect(view.renderer, clipped ? &previous : NULL);
}
