#include "internal.h"
#include "core/filetypes.h"
#include "preview/internal.h"
#include <math.h>

// Only resolve local image destinations. Never pass URLs, playlists, UNC
// shares, or arbitrary file types to a decoder when opening a note.
char *md_image_path(Markdown *m, const char *link) {
    if (!*link || strlen(link) > 16384)
        return NULL;
    g_autofree char *dest = g_strdup(link);
    g_strstrip(dest);
    char *title = strstr(dest, " \"");
    if (title && g_str_has_suffix(dest, "\""))
        *title = 0;
    char *p = dest;
    if (*p == '<' && g_str_has_suffix(p, ">")) {
        p[strlen(p) - 1] = 0;
        ++p;
    }
    if (g_str_has_prefix(p, "file:///"))
        p += 7;
    g_autofree char *decoded = g_uri_unescape_string(p, NULL);
    if (!decoded || !*decoded || !g_utf8_validate(decoded, -1, NULL))
        return NULL;
#ifdef _WIN32
    g_strdelimit(decoded, "\\", '/');
    if (decoded[0] == '/' && g_ascii_isalpha(decoded[1]) && decoded[2] == ':')
        memmove(decoded, decoded + 1, strlen(decoded));
    const char *base = g_ascii_isalpha(*decoded) && decoded[1] == ':' ? decoded + 2 : decoded;
#else
    const char *base = decoded;
#endif
    if (strchr(base, ':') || g_str_has_prefix(base, "//") ||
        (m->dir && (g_str_has_prefix(m->dir, "//") || g_str_has_prefix(m->dir, "\\\\"))))
        return NULL;
    const char *ext = strrchr(decoded, '.');
    if (!ext || !extension_in(ext + 1, WB_IMAGES))
        return NULL;
    if (g_path_is_absolute(decoded))
        return g_strdup(decoded);
    return m->dir ? g_build_filename(m->dir, decoded, NULL) : NULL;
}

typedef struct {
    char *path;
    SDL_AtomicU32 generation;
    Uint64 used;
    SDL_Texture *texture;
    SDL_Surface *surface;
    bool queued, loading, ready;
} Slot;

struct Images {
    SDL_Thread *worker;
    SDL_Condition *wake;
    SDL_Mutex *lock;
    Uint64 use;
    bool stop;
    Slot slots[32];
};

// Closing a document must not wait for a large photo. Its worker cancels,
// then releases everything except the textures, which belong to the UI.
static SDL_AtomicInt workers;

static void release(Images *cache) {
    for (size_t i = 0; i < SDL_arraysize(cache->slots); ++i) {
        SDL_DestroySurface(cache->slots[i].surface);
        g_free(cache->slots[i].path);
    }
    SDL_DestroyMutex(cache->lock);
    SDL_DestroyCondition(cache->wake);
    g_free(cache);
}

void markdown_shutdown(void) {
    while (SDL_GetAtomicInt(&workers))
        SDL_Delay(1);
}

static SDL_Surface *decode(PreviewRequest *r) {
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(r->path, &info) || info.type != SDL_PATHTYPE_FILE || obsolete(r))
        return NULL;
    PreviewContent c = preview_decode(r);
    SDL_Surface *s = c.bitmap;
    SDL_free(c.text);
    // Limit the total texture budget even when many large photos are linked.
    if (s && s->w * (double)s->h > 524288) {
        double ratio = sqrt(524288.0 / s->w / s->h);
        SDL_Surface *small = SDL_ScaleSurface(s, SDL_max(1, (int)(s->w * ratio)),
                                              SDL_max(1, (int)(s->h * ratio)), SDL_SCALEMODE_LINEAR);
        SDL_DestroySurface(s);
        s = small;
    }
    return s;
}

static int SDLCALL worker(void *data) {
    Images *cache = data;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    SDL_LockMutex(cache->lock);
    while (!cache->stop) {
        Slot *next = NULL;
        for (size_t i = 0; i < SDL_arraysize(cache->slots); ++i) {
            Slot *s = cache->slots + i;
            if (s->queued && (!next || s->used > next->used))
                next = s;
        }
        if (!next) {
            SDL_WaitCondition(cache->wake, cache->lock);
            continue;
        }
        next->queued = false;
        PreviewRequest r = {.path = g_strdup(next->path),
                            .generation = &next->generation,
                            .id = SDL_GetAtomicU32(&next->generation)};
        SDL_UnlockMutex(cache->lock);
        SDL_Surface *surface = decode(&r);
        g_free(r.path);
        SDL_LockMutex(cache->lock);
        if (obsolete(&r))
            SDL_DestroySurface(surface);
        else {
            next->surface = surface;
            next->ready = true;
        }
    }
    SDL_UnlockMutex(cache->lock);
    release(cache);
    SDL_AddAtomicInt(&workers, -1);
    return 0;
}

SDL_Texture *md_image(Markdown *m, const char *path, bool *pending) {
    // Measurement must never queue decodes for offscreen image rows.
    if (!pending) {
        if (m->images)
            for (size_t i = 0; i < SDL_arraysize(m->images->slots); i++) {
                Slot *s = m->images->slots + i;
                if (s->path && path && !strcmp(s->path, path))
                    return s->texture;
            }
        return NULL;
    }
    *pending = false;
    if (!path)
        return NULL;
    if (!m->images) {
        m->images = g_new0(Images, 1);
        m->images->lock = SDL_CreateMutex();
        m->images->wake = SDL_CreateCondition();
        if (m->images->lock && m->images->wake) {
            SDL_AddAtomicInt(&workers, 1);
            m->images->worker = SDL_CreateThread(worker, "markdown-images", m->images);
            if (!m->images->worker)
                SDL_AddAtomicInt(&workers, -1);
        }
    }
    Images *cache = m->images;
    if (!cache->worker)
        return NULL;
    SDL_LockMutex(cache->lock);
    Slot *slot = cache->slots;
    for (size_t i = 0; i < SDL_arraysize(cache->slots); ++i) {
        Slot *s = cache->slots + i;
        if (s->path && !strcmp(path, s->path)) {
            slot = s;
            break;
        }
        if (s->used < slot->used)
            slot = s;
    }
    if (!slot->path || strcmp(path, slot->path)) {
        SDL_AddAtomicU32(&slot->generation, 1);
        g_free(slot->path);
        SDL_DestroyTexture(slot->texture);
        SDL_DestroySurface(slot->surface);
        slot->path = g_strdup(path);
        slot->texture = NULL;
        slot->surface = NULL;
        slot->queued = slot->loading = true;
        slot->ready = false;
        SDL_SignalCondition(cache->wake);
    }
    slot->used = ++cache->use;
    *pending = slot->loading;
    SDL_UnlockMutex(cache->lock);
    return slot->texture;
}

bool md_images_tick(Markdown *m) {
    Images *cache = m->images;
    if (!cache || !cache->worker)
        return false;
    int count = 0;
    SDL_LockMutex(cache->lock);
    for (size_t i = 0; i < SDL_arraysize(cache->slots) && count < 2; ++i) {
        Slot *slot = &cache->slots[i];
        if (!slot->ready)
            continue;
        slot->ready = slot->loading = false;
        SDL_UnlockMutex(cache->lock);
        if (slot->surface) {
            slot->texture = SDL_CreateTextureFromSurface(renderer, slot->surface);
            SDL_DestroySurface(slot->surface);
            slot->surface = NULL;
        }
        ++count;
        SDL_LockMutex(cache->lock);
    }
    SDL_UnlockMutex(cache->lock);
    if (count)
        md_invalidate(&m->views[PREVIEW], 0, line_count(m));
    return count > 0;
}

bool markdown_busy(Markdown *m) {
    if (m->images)
        for (size_t i = 0; i < SDL_arraysize(m->images->slots); i++)
            if (m->images->slots[i].loading)
                return true;
    return false;
}

void md_images_free(Markdown *m) {
    Images *cache = m->images;
    if (!cache)
        return;
    m->images = NULL;
    for (size_t i = 0; i < SDL_arraysize(cache->slots); ++i)
        SDL_DestroyTexture(cache->slots[i].texture);
    if (!cache->worker) {
        release(cache);
        return;
    }
    SDL_DetachThread(cache->worker);
    SDL_LockMutex(cache->lock);
    cache->stop = true;
    for (size_t i = 0; i < SDL_arraysize(cache->slots); ++i)
        SDL_AddAtomicU32(&cache->slots[i].generation, 1);
    SDL_SignalCondition(cache->wake);
    SDL_UnlockMutex(cache->lock);
}
