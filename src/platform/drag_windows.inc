#include "native.h"
#include <shlobj.h>

// Give the Shell a double-NUL-terminated, wide CF_HDROP. The Shell supplies
// IDropSource, cursor feedback and the OLE drag loop (including Escape).
static HGLOBAL file_list(int count, void *selection, NextPath next) {
    size_t used = sizeof(DROPFILES), capacity = 4096;
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, capacity);
    if (!block)
        return NULL;
    for (int i = 0; i < count; ++i) {
        const char *path = next(selection);
        wchar_t *name = path ? native_path(path) : NULL;
        if (!name)
            goto failed;
        size_t size = (wcslen(name) + 1) * sizeof(wchar_t);
        size_t needed = used + size + sizeof(wchar_t);
        if (needed > 64 * 1024 * 1024) {
            free(name);
            goto failed;
        }
        if (needed > capacity) {
            capacity = SDL_min(64 * 1024 * 1024, SDL_max(capacity * 2, needed));
            HGLOBAL larger = GlobalReAlloc(block, capacity, GMEM_MOVEABLE);
            if (!larger) {
                free(name);
                goto failed;
            }
            block = larger;
        }
        BYTE *buf = GlobalLock(block);
        if (!buf) {
            free(name);
            goto failed;
        }
        memcpy(buf + used, name, size);
        free(name);
        used += size;
        GlobalUnlock(block);
    }
    DROPFILES *header = GlobalLock(block);
    if (!header)
        goto failed;
    *header = (DROPFILES){.pFiles = sizeof(DROPFILES), .fWide = TRUE};
    memset((BYTE *)header + used, 0, capacity - used);
    GlobalUnlock(block);
    return block;
failed:
    GlobalFree(block);
    return NULL;
}

static bool start_native(int count, void *selection, NextPath next) {
    if (FAILED(OleInitialize(NULL)))
        return SDL_SetError("Cannot initialize Windows drag and drop");
    IDataObject *data = NULL;
    HRESULT hr = SHCreateDataObject(NULL, 0, NULL, NULL, &IID_IDataObject, (void **)&data);
    if (SUCCEEDED(hr)) {
        FORMATETC format = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium = {.tymed = TYMED_HGLOBAL, .hGlobal = file_list(count, selection, next)};
        hr = medium.hGlobal ? IDataObject_SetData(data, &format, &medium, TRUE) : E_OUTOFMEMORY;
        if (SUCCEEDED(hr)) {
            HWND hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(origin),
                                               SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
            DWORD effect;
            ReleaseCapture();
            hr = SHDoDragDrop(hwnd, data, NULL, DROPEFFECT_COPY, &effect);
        } else if (medium.hGlobal)
            GlobalFree(medium.hGlobal);
        IDataObject_Release(data);
    }
    OleUninitialize();
    return SUCCEEDED(hr) || SDL_SetError("Cannot drag these files (0x%08lx)", (unsigned long)hr);
}
