#pragma once
#include <SDL3/SDL.h>

// Called on the UI thread. Only the platform payload survives drag_start.
// Each UTF-8 path is valid until the next call to next().
void drag_init(SDL_Window *window);
bool drag_start(int count, void *selection, const char *(*next)(void *));
void drag_poll(const SDL_Event *event);
void drag_shutdown(void);
