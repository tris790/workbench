#pragma once

#include <SDL3/SDL.h>
#include <string.h>

// Browser paths use forward slashes. Shell drops can use either separator
// and can include the extended UNC or drive prefix.
static inline bool wsl_share(const char *path) {
    return !SDL_strncasecmp(path, "//wsl.localhost/", sizeof("//wsl.localhost/") - 1) ||
           !SDL_strncasecmp(path, "//wsl$/", sizeof("//wsl$/") - 1);
}

static inline bool windows_drop_path(char *path) {
    for (char *p = path; *p; ++p)
        if (*p == '\\')
            *p = '/';
    if (!SDL_strncasecmp(path, "//?/UNC/", 8))
        memmove(path + 2, path + 8, strlen(path + 8) + 1);
    else if (!strncmp(path, "//?/", 4))
        memmove(path, path + 4, strlen(path + 4) + 1);

    char *start = path;
    int parts = 0, required = 1;
    if (!strncmp(path, "//", 2)) {
        start += 2;
        required = 3; // server, share (or distro), and at least one entry
    } else if (SDL_isalpha(path[0]) && path[1] == ':' && path[2] == '/') {
        start += 3;
    } else
        return false;
    while (*start) {
        size_t len = strcspn(start, "/");
        if (!len || (len == 1 && *start == '.') || (len == 2 && !strncmp(start, "..", 2)))
            return false;
        ++parts;
        start += len;
        if (*start)
            ++start;
    }
    return parts >= required;
}
