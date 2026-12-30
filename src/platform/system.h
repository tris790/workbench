#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char label[256], detail[256], path[4096];
    const char *kind; // Drive, USB, Phone or Network. Static storage.
    uint64_t free_bytes, total_bytes; // Zero total means capacity unavailable.
    bool read_only;
} Device;

// Return freed heap pages to the OS. Call on a worker after large allocations.
void release_free_memory(void);

// Call on background threads. An empty path means no mounted filesystem.
int devices(Device *out, int max_count);
bool launch(const char *executable, const char **args, int count, char *error, int capacity);
#ifdef _WIN32
bool open_with(const char *path, char *error, int capacity);
bool wsl_executable(char *out, int capacity);
#endif
bool open_default(const char *path, char *error, int capacity);
// Worker returns either an owned surface or an SDL-allocated path for the image decoder.
struct SDL_Surface *application_icon(bool terminal, const char *editor, char **file);
bool open_terminal(const char *path, char *error, int capacity);
bool open_text_editor(const char *path, char *error, int capacity);

typedef bool (*MtpEmit)(void *ctx, const char *name, bool directory, uint64_t size, int64_t modified);
bool mtp_list(const char *path, MtpEmit emit, void *ctx, char *error, int capacity);
