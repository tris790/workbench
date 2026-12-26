#pragma once
#include <stdbool.h>
#include <stdint.h>

// Only a positive indication that trash is unsupported permits immediate removal.
typedef enum { TRASH_FAILED, TRASH_DONE, TRASH_UNSUPPORTED } TrashResult;
TrashResult native_trash(const char *path);
#ifdef _WIN32
#include <windows.h>
wchar_t *native_path(const char *utf8);
#endif

bool native_mtp_copy(const char *source, const char *folder, bool (*progress)(uint64_t bytes));
