#pragma once
#include <SDL3/SDL.h>

typedef enum {
    EMPTY, TEXT, FOLDER, ARCHIVE, PDF, IMAGE, AUDIO, VIDEO, BINARY, FAILED
} PreviewKind;

// Each worker owns its copy of the request. The UI replaces the generation
// instead of waiting for slow I/O or a decoder to finish.
typedef struct {
    char *path;
    SDL_AtomicU32 *generation;
    Uint32 id;
    bool thumbnail, play, detail;
    int page;
    double position;
} PreviewRequest;

typedef struct {
    PreviewKind kind;
    char *text;
    SDL_Surface *bitmap;
    int width, height, pages;
    double position, duration;
    bool playing, contents; // Text taken from the file, not a message
    char audio_info[72];
} PreviewContent;

static inline bool obsolete(const PreviewRequest *request) {
    return SDL_GetAtomicU32(request->generation) != request->id;
}

static inline void discard_content(PreviewContent *content) {
    SDL_free(content->text);
    SDL_DestroySurface(content->bitmap);
    *content = (PreviewContent){0};
}

bool preview_publish(const PreviewRequest *request, PreviewContent content);
PreviewContent preview_decode(const PreviewRequest *request);
PreviewContent preview_media(const PreviewRequest *request, bool image);
