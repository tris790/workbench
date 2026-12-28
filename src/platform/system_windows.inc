#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <winioctl.h>
#ifdef __MINGW32__
#include <initguid.h>
#endif
#include <portabledeviceapi.h>
#include <portabledevice.h>

static wchar_t *wide(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (!n) {
        SDL_SetError("Invalid Unicode path");
        return NULL;
    }
    wchar_t *out = malloc((size_t)n * sizeof(*out));
    if (!out) {
        SDL_OutOfMemory();
        return NULL;
    }
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, out, n);
    return out;
}

wchar_t *native_path(const char *s) {
    wchar_t *p = wide(s);
    if (!p) return NULL;
    for (wchar_t *c = p; *c; ++c)
        if (*c == L'/') *c = L'\\';
    size_t length = wcslen(p);
    bool network = !wcsncmp(p, L"\\\\", 2);
    if (length < 240 || !wcsncmp(p, L"\\\\?\\", 4) || (!network && p[1] != L':')) return p;
    wchar_t *extended = calloc(length + 9, sizeof(wchar_t));
    if (extended) {
        wcscpy(extended, network ? L"\\\\?\\UNC\\" : L"\\\\?\\");
        wcscat(extended, network ? p + 2 : p);
    } else
        SDL_OutOfMemory();
    free(p);
    return extended;
}

static bool utf8(const wchar_t *s, char *out, int capacity) {
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s, -1, out, capacity, NULL, NULL) > 0;
}

static bool check_hr(HRESULT hr, const char *action) {
    return SUCCEEDED(hr) || SDL_SetError("%s (0x%08lx)", action, (unsigned long)hr);
}

#include "wsl_windows.inc"

// Resolve the two packaged shortcuts without searching the current directory.
// A full path in the user's settings always wins, including portable installs.
static const char *windows_program(const char *name, char *path, size_t size) {
    if (!SDL_strcasecmp(name, "wt.exe")) {
        const char *local = SDL_getenv("LOCALAPPDATA");
        if (local && SDL_snprintf(path, size, "%s\\Microsoft\\WindowsApps\\wt.exe", local) < (int)size)
            return path;
        SDL_SetError("Cannot locate Windows Terminal. Set its path in quickActions.");
        return NULL;
    }
    if (SDL_strcasecmp(name, "Code.exe")) return name;
    const char *roots[] = {"LOCALAPPDATA", "ProgramFiles", "ProgramFiles(x86)"};
    for (size_t i = 0; i < SDL_arraysize(roots); i++) {
        const char *root = SDL_getenv(roots[i]);
        if (!root || SDL_snprintf(path, size, "%s%s\\Microsoft VS Code\\Code.exe", root,
                                  i ? "" : "\\Programs") >= (int)size) continue;
        SDL_PathInfo info;
        if (SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE) return path;
    }
    SDL_SetError("Install VS Code on Windows or set the full Code.exe path in config.json");
    return NULL;
}

bool open_terminal(const char *path, char *error, int capacity) {
    // Terminal treats semicolons as command separators, even in path arguments.
    if (!strchr(path, ';') && launch("wt.exe", (const char *[]){"-d", path}, 2, error, capacity))
        return true;
    // Windows PowerShell is available without the optional Terminal package.
    // Set the working directory through Win32, never interpolate it into code.
    wchar_t exe[MAX_PATH];
    static const wchar_t suffix[] = L"\\WindowsPowerShell\\v1.0\\powershell.exe";
    UINT n = GetSystemDirectoryW(exe, SDL_arraysize(exe));
    if (!n || n + SDL_arraysize(suffix) > SDL_arraysize(exe))
        return result(SDL_SetError("Cannot find PowerShell"), error, capacity);
    wcscpy(exe + n, suffix);
    wchar_t *folder = native_path(path);
    STARTUPINFOW startup = {.cb = sizeof startup};
    PROCESS_INFORMATION process;
    bool ok = folder && CreateProcessW(exe, NULL, NULL, NULL, FALSE, CREATE_NEW_CONSOLE,
                                       NULL, folder, &startup, &process);
    free(folder);
    if (ok) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    } else SDL_SetError("Could not open a terminal here");
    return result(ok, error, capacity);
}

bool open_with(const char *path, char *error, int capacity) {
    HRESULT init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    wchar_t *file = native_path(path);
    OPENASINFO info = {.pcszFile = file, .oaifInFlags = OAIF_EXEC};
    HRESULT hr = file ? SHOpenWithDialog(NULL, &info) : E_INVALIDARG;
    free(file);
    if (SUCCEEDED(init)) CoUninitialize();
    return result(hr == HRESULT_FROM_WIN32(ERROR_CANCELLED) || check_hr(hr, "Cannot choose application"),
                  error, capacity);
}

// Windows Terminal's execution alias need not contain any icon resources.
// Ask the shell for the packaged app first, then try the executable.
SDL_Surface *application_icon(bool terminal, const char *editor, char **file) {
    (void)file;
    HRESULT init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    SHFILEINFOW info = {0};
    if (terminal) {
        PIDLIST_ABSOLUTE pidl = NULL;
        if (SUCCEEDED(SHParseDisplayName(
                L"shell:AppsFolder\\Microsoft.WindowsTerminal_8wekyb3d8bbwe!App", NULL, &pidl, 0, NULL))) {
            SHGetFileInfoW((LPCWSTR)pidl, 0, &info, sizeof info, SHGFI_PIDL | SHGFI_ICON | SHGFI_SMALLICON);
            CoTaskMemFree(pidl);
        }
    }
    if (!info.hIcon) {
        char program[4096];
        const char *name = windows_program(terminal ? "wt.exe" : *editor ? editor : "notepad.exe",
                                           program, sizeof program);
        wchar_t *exe = name ? native_path(name) : NULL;
        wchar_t path[32768];
        DWORD n = exe ? SearchPathW(NULL, exe, L".exe", SDL_arraysize(path), path, NULL) : 0;
        if (n && n < SDL_arraysize(path))
            SHGetFileInfoW(path, 0, &info, sizeof info, SHGFI_ICON | SHGFI_SMALLICON);
        free(exe);
    }
    SDL_Surface *surface = NULL;
    if (info.hIcon) {
        BITMAPINFO bitmap = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER), .biWidth = 16,
            .biHeight = -16, .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB}};
        HDC dc = CreateCompatibleDC(NULL);
        void *pixels = NULL;
        HBITMAP dib = dc ? CreateDIBSection(dc, &bitmap, DIB_RGB_COLORS, &pixels, NULL, 0) : NULL;
        if (dib) {
            HGDIOBJ old = SelectObject(dc, dib);
            memset(pixels, 0, 16 * 16 * 4);
            if (DrawIconEx(dc, 0, 0, info.hIcon, 16, 16, 0, NULL, DI_NORMAL)) {
                GdiFlush();
                surface = SDL_CreateSurface(16, 16, SDL_PIXELFORMAT_BGRA32);
                if (surface) memcpy(surface->pixels, pixels, 16 * 16 * 4);
            }
            SelectObject(dc, old);
            DeleteObject(dib);
        }
        if (dc) DeleteDC(dc);
        DestroyIcon(info.hIcon);
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return surface;
}

bool open_text_editor(const char *path, char *error, int capacity) {
    if (!path || !*path) return result(SDL_SetError("Missing file to edit"), error, capacity);
    // Resolve the trusted system executable independently of PATH and file associations.
    static const wchar_t suffix[] = L"\\notepad.exe";
    wchar_t system[MAX_PATH + SDL_arraysize(suffix)];
    UINT n = GetSystemDirectoryW(system, MAX_PATH);
    if (!n || n >= MAX_PATH)
        return result(SDL_SetError("Cannot locate the Windows system directory"), error, capacity);
    memcpy(system + n, suffix, sizeof suffix);
    char editor[4 * SDL_arraysize(system)];
    if (!utf8(system, editor, sizeof editor))
        return result(SDL_SetError("Invalid Notepad path"), error, capacity);

    char *file = SDL_strdup(path);
    if (!file) return result(SDL_OutOfMemory(), error, capacity);
    for (char *p = file; *p; ++p)
        if (*p == '/') *p = '\\';
    const char *args[] = {file};
    bool ok = launch(editor, args, 1, error, capacity);
    SDL_free(file);
    return ok;
}

bool open_default(const char *path, char *error, int capacity) {
    HRESULT init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    wchar_t *file = native_path(path);
    SHELLEXECUTEINFOW open = {.cbSize = sizeof(open),
                              .fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC,
                              .lpVerb = L"open",
                              .lpFile = file,
                              .nShow = SW_SHOWNORMAL};
    bool ok = file && (ShellExecuteExW(&open) || SDL_SetError("Cannot open file (%lu)", GetLastError()));
    free(file);
    if (SUCCEEDED(init)) CoUninitialize();
    return result(ok, error, capacity);
}

TrashResult native_trash(const char *path, char **recycled) {
    (void)recycled;
    HRESULT init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (!check_hr(init, "Cannot access Recycle Bin")) return TRASH_FAILED;
    wchar_t *name = native_path(path);
    IShellItem *item = NULL;
    IFileOperation *op = NULL;
    HRESULT hr =
        name ? SHCreateItemFromParsingName(name, NULL, &IID_IShellItem, (void **)&item) : E_INVALIDARG;
    // Refuse non-recyclable volumes and preserve any shell confirmation.
    if (SUCCEEDED(hr)) {
        wchar_t volume[MAX_PATH];
        SHQUERYRBINFO info = {.cbSize = sizeof(info)};
        hr = GetVolumePathNameW(name, volume, MAX_PATH) ? SHQueryRecycleBinW(volume, &info) : E_FAIL;
    }
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(&CLSID_FileOperation, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOperation,
                              (void **)&op);
    if (SUCCEEDED(hr))
        hr = IFileOperation_SetOperationFlags(op, FOFX_RECYCLEONDELETE | FOF_ALLOWUNDO | FOF_SILENT |
                                                      FOF_NOERRORUI | FOFX_EARLYFAILURE);
    if (SUCCEEDED(hr)) hr = IFileOperation_DeleteItem(op, item, NULL);
    if (SUCCEEDED(hr)) hr = IFileOperation_PerformOperations(op);
    BOOL aborted = TRUE;
    if (SUCCEEDED(hr)) hr = IFileOperation_GetAnyOperationsAborted(op, &aborted);
    if (op) IFileOperation_Release(op);
    if (item) IShellItem_Release(item);
    free(name);
    CoUninitialize();
    if (!check_hr(hr, "Recycle Bin unavailable")) return TRASH_FAILED;
    if (!aborted) return TRASH_DONE;
    SDL_SetError("Recycling cancelled");
    return TRASH_FAILED;
}

// External SSDs often report DRIVE_FIXED. Ask the device for its bus
// without opening it for data access or requesting elevated privileges.
static bool usb_volume(wchar_t letter) {
    wchar_t volume[] = L"\\\\.\\A:";
    volume[4] = letter;
    HANDLE h = CreateFileW(volume, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    STORAGE_PROPERTY_QUERY query = {.PropertyId = StorageDeviceProperty, .QueryType = PropertyStandardQuery};
    union {
        STORAGE_DEVICE_DESCRIPTOR descriptor;
        BYTE data[1024];
    } response;
    DWORD bytes;
    bool usb = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof query, &response,
                               sizeof response, &bytes, NULL) &&
               bytes >= sizeof(response.descriptor) && response.descriptor.BusType == BusTypeUsb;
    CloseHandle(h);
    return usb;
}

static void mounted(Devices *dev) {
    DWORD mode;
    BOOL changed = SetThreadErrorMode(SEM_FAILCRITICALERRORS, &mode);
    DWORD bits = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(bits & (1u << i))) continue;
        wchar_t root[] = L"A:\\", volume[MAX_PATH] = {0};
        root[0] += (wchar_t)i;
        char path[] = "A:/", label[1024] = "";
        path[0] += (char)i;
        UINT type = GetDriveTypeW(root);
        if (type == DRIVE_REMOTE) {
            SDL_snprintf(label, sizeof label, "Network %c:", path[0]);
            add_device(dev, "Network", label, path, path, false);
            continue;
        }
        const char *kind = type == DRIVE_REMOVABLE || (type == DRIVE_FIXED && usb_volume(root[0]))
                               ? "USB" : "Drive";
        DWORD flags = 0;
        bool ok = type > DRIVE_NO_ROOT_DIR &&
                  GetVolumeInformationW(root, volume, MAX_PATH, NULL, NULL, &flags, NULL, 0);
        if (ok && *volume) utf8(volume, label, sizeof(label));
        if (!*label) SDL_snprintf(label, sizeof label, "%s %c:", kind, path[0]);
        Device *d = add_device(dev, kind, label, ok ? path : "Unavailable", ok ? path : "",
                               !ok || (flags & FILE_READ_ONLY_VOLUME));
        ULARGE_INTEGER available, total;
        if (d && ok && GetDiskFreeSpaceExW(root, &available, &total, NULL))
            capacity(d, total.QuadPart, available.QuadPart, 1);
    }
    if (changed) SetThreadErrorMode(mode, NULL);
    wsl_devices(dev);
}

#include "mtp_windows.inc"
