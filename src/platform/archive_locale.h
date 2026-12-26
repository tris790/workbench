#pragma once
#include <glib.h>
#include <locale.h>
#ifdef __APPLE__
#include <xlocale.h>
#endif

// libarchive converts headers through LC_CTYPE even when requesting UTF-8.
// Change only the calling worker, for the lifetime of its archive handles.
#ifdef _WIN32
typedef struct {
    int mode;
    char *ctype;
} ArchiveLocale;
static inline ArchiveLocale archive_locale(void) {
    ArchiveLocale previous = {_configthreadlocale(_ENABLE_PER_THREAD_LOCALE), NULL};
    previous.ctype = g_strdup(setlocale(LC_CTYPE, NULL));
    setlocale(LC_CTYPE, ".UTF8");
    return previous;
}
static inline void restore_locale(ArchiveLocale *scope) {
    setlocale(LC_CTYPE, scope->ctype);
    g_free(scope->ctype);
    _configthreadlocale(scope->mode);
}
#else
typedef struct {
    locale_t current, previous;
} ArchiveLocale;
static inline ArchiveLocale archive_locale(void) {
    locale_t utf8 = newlocale(LC_CTYPE_MASK, "C.UTF-8", (locale_t)0);
    if (!utf8)
        utf8 = newlocale(LC_CTYPE_MASK, "en_US.UTF-8", (locale_t)0);
    if (!utf8)
        utf8 = newlocale(LC_CTYPE_MASK, "", (locale_t)0);
    return (ArchiveLocale){utf8, utf8 ? uselocale(utf8) : (locale_t)0};
}
static inline void restore_locale(ArchiveLocale *scope) {
    if (scope->current) {
        uselocale(scope->previous);
        freelocale(scope->current);
    }
}
#endif
G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC(ArchiveLocale, restore_locale)
