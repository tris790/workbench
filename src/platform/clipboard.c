#include "clipboard.h"
#ifdef _WIN32
#include <windows.h>

bool clipboard_add_bitmap(const uint32_t *pixels, int width, int height, int stride) {
    // 24-bit rows avoid apps disagreeing about the meaning of a fourth byte.
    size_t row = ((size_t)width * 3 + 3) & ~(size_t)3, bytes = row * height;
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(BITMAPINFOHEADER) + bytes);
    BITMAPINFOHEADER *header = block ? GlobalLock(block) : NULL;
    if (!header) {
        GlobalFree(block);
        return false;
    }
    *header = (BITMAPINFOHEADER){.biSize = sizeof *header,
                                 .biWidth = width,
                                 .biHeight = height,
                                 .biPlanes = 1,
                                 .biBitCount = 24,
                                 .biCompression = BI_RGB,
                                 .biSizeImage = (DWORD)bytes};
    for (int y = 0; y < height; ++y) {
        const uint32_t *from = (const uint32_t *)((const BYTE *)pixels + (size_t)y * stride);
        BYTE *to = (BYTE *)(header + 1) + (size_t)(height - 1 - y) * row;
        for (int x = 0; x < width; ++x, to += 3) {
            to[0] = (BYTE)from[x];
            to[1] = (BYTE)(from[x] >> 8);
            to[2] = (BYTE)(from[x] >> 16);
        }
    }
    GlobalUnlock(block);
    // The system owns the block once this succeeds.
    if (SetClipboardData(CF_DIB, block))
        return true;
    GlobalFree(block);
    return false;
}
#endif
