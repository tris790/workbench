#pragma once
#include <stdbool.h>
#include <stdint.h>

// A failed trash request must never degrade into permanent deletion.
bool native_trash(const char *path);
#ifdef _WIN32
#include <windows.h>
wchar_t *native_path(const char *utf8);
#endif

bool native_mtp_copy(const char *source, const char *folder, bool (*progress)(uint64_t bytes));
