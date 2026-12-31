#pragma once
#include <stdbool.h>
#include <string.h>

// Shared dispatch vocabulary for the column, icons, sorting and preview.
#define WB_IMAGES "png jpg jpeg jpe jfif gif webp bmp ico tif tiff avif heic heif jxl tga psd ppm pgm pbm svg"
#define WB_AUDIO "mp3 aac flac opus ogg wav m4a m4b aiff aif wma alac oga caf"
#define WB_VIDEO "mp4 mkv webm mov m4v avi mpg mpeg ogv m2ts mts 3gp flv wmv"
#define WB_ARCHIVES "zip jar epub tar tgz gz bz2 tbz tbz2 txz xz zst 7z rar cpio apk docx xlsx pptx"
#define WB_NOTES "md markdown mdown mkd"
#define WB_CODE "c h cpp hpp json toml yaml yml js jsx ts tsx rs go py css sh html blood java lua cs"

static inline bool extension_in(const char *ext, const char *options) {
    if (!ext || !*ext) return false;
    char key[24];
    size_t n = 0;
    for (; *ext; ++ext) {
        if (n == sizeof(key) - 1 || *ext == ' ') return false;
        key[n++] = (*ext >= 'A' && *ext <= 'Z') ? (char)(*ext + 'a' - 'A') : *ext;
    }
    key[n] = 0;
    for (const char *p = options; (p = strstr(p, key)); ++p) {
        if ((p == options || p[-1] == ' ') && (!p[n] || p[n] == ' ')) return true;
    }
    return false;
}
