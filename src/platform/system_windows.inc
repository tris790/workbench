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

// Match a bare program name with or without its extension.
static bool is_program(const char *name, const char *program) {
    size_t n = strlen(program);
    return !SDL_strncasecmp(name, program, n) && (!name[n] || !SDL_strcasecmp(name + n, ".exe"));
}

static bool is_file(const char *path) {
    SDL_PathInfo info;
    return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_FILE;
}

static bool find_vscode(char *path, size_t size) {
    const char *roots[] = {"LOCALAPPDATA", "ProgramFiles", "ProgramFiles(x86)"};
    for (size_t i = 0; i < SDL_arraysize(roots); i++) {
        const char *root = SDL_getenv(roots[i]);
        if (root && SDL_snprintf(path, size, "%s%s\\Microsoft VS Code\\Code.exe", root,
                                 i ? "" : "\\Programs") < (int)size && is_file(path)) return true;
    }
    // Custom installs add their bin folder, which holds only a script, to PATH.
    for (const char *at = SDL_getenv("PATH"); at && *at;) {
        size_t n = strcspn(at, ";"), used = n;
        while (used && (at[used - 1] == '\\' || at[used - 1] == '/')) used--;
        if (used > 6 && at[1] == ':' && !SDL_strncasecmp(at + used - 4, "\\bin", 4) &&
            SDL_snprintf(path, size, "%.*s\\Code.exe", (int)(used - 4), at) < (int)size && is_file(path))
            return true;
        at += n + (at[n] == ';');
    }
    return false;
}

// Resolve the two packaged shortcuts without searching the current directory.
// A full path in the user's settings always wins, including portable installs.
static const char *windows_program(const char *name, char *path, size_t size) {
    if (is_program(name, "wt")) {
        const char *local = SDL_getenv("LOCALAPPDATA");
        if (local && SDL_snprintf(path, size, "%s\\Microsoft\\WindowsApps\\wt.exe", local) < (int)size)
            return path;
        SDL_SetError("Cannot locate Windows Terminal. Set its path in config.json.");
        return NULL;
    }
    if (!is_program(name, "code")) return name;
    if (find_vscode(path, size)) return path;
    SDL_SetError("Install VS Code on Windows or set the full Code.exe path in config.json");
    return NULL;
}

// Quote for the standard Windows argument parser. Backslashes are literal
// except before a quote, including the closing one.
static wchar_t *quote(wchar_t *out, const wchar_t *s) {
    size_t slashes = 0;
    *out++ = L'"';
    for (; *s; s++) {
        if (*s == L'"')
            for (size_t i = 0; i <= slashes; i++) *out++ = L'\\';
        slashes = *s == L'\\' ? slashes + 1 : 0;
        *out++ = *s;
    }
    while (slashes--) *out++ = L'\\';
    *out++ = L'"';
    return out;
}

static wchar_t *command_line(const char *program, const char **args, int count) {
    size_t size = 2 * strlen(program) + 4;
    for (int i = 0; i < count; i++) size += 2 * strlen(args[i]) + 4;
    wchar_t *line = calloc(size, sizeof(*line)), *out = line;
    if (!line) SDL_OutOfMemory();
    for (int i = -1; line && i < count; i++) {
        wchar_t *arg = wide(i < 0 ? program : args[i]);
        if (!arg) {
            free(line);
            return NULL;
        }
        if (i < 0) {
            for (wchar_t *c = arg; *c; c++) if (*c == L'/') *c = L'\\';
        } else *out++ = L' ';
        out = quote(out, arg);
        free(arg);
    }
    return line;
}

// Shells need their own console window. Set the working directory through
// Win32, never interpolate it into code.
static bool open_console(const char *program, const char **args, int count, const char *path) {
    wchar_t *folder = native_path(path);
    wchar_t *line = folder ? command_line(program, args, count) : NULL;
    STARTUPINFOW startup = {.cb = sizeof startup};
    PROCESS_INFORMATION process;
    bool ok = line && CreateProcessW(NULL, line, NULL, NULL, FALSE, CREATE_NEW_CONSOLE,
                                     NULL, folder, &startup, &process);
    if (ok) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    } else if (line) SDL_SetError("Could not open %s here (%lu)", program, GetLastError());
    free(line);
    free(folder);
    return ok;
}

bool open_terminal(const char *path, const char *program, const char **args, int count, bool custom,
                   char *error, int capacity) {
    const char *name = strrchr(program, '\\'), *slash = strrchr(program, '/');
    if (!name || (slash && slash > name)) name = slash;
    if (!*program || is_program(name ? name + 1 : program, "wt")) {
        const char *exe = *program ? program : "wt.exe";
        if (custom) return launch(exe, args, count, error, capacity);
        // Terminal treats semicolons as command separators, even in path arguments.
        char *folder = SDL_malloc(2 * strlen(path) + 1), *out = folder;
        if (!folder) return result(false, error, capacity);
        for (const char *p = path; *p; *out++ = *p++)
            if (*p == ';') *out++ = '\\';
        *out = 0;
        // Window 0 is the most recent one. Without it Terminal starts another
        // window by default. It creates the window when there is none.
        const char *tab[] = {"-w", "0", "new-tab", "-d", folder};
        bool ok = launch_with(NULL, exe, tab, SDL_arraysize(tab), args, count, error, capacity);
        SDL_free(folder);
        if (ok || *program) return ok;
        // Windows PowerShell is available without the optional Terminal package.
        wchar_t system[MAX_PATH];
        char shell[4 * MAX_PATH + 64];
        UINT n = GetSystemDirectoryW(system, SDL_arraysize(system));
        if (!n || n >= SDL_arraysize(system) || !utf8(system, shell, 4 * MAX_PATH))
            return result(SDL_SetError("Cannot find PowerShell"), error, capacity);
        SDL_strlcat(shell, "\\WindowsPowerShell\\v1.0\\powershell.exe", sizeof shell);
        return result(open_console(shell, NULL, 0, path), error, capacity);
    }
    return result(open_console(program, args, count, path), error, capacity);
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
SDL_Surface *application_icon(bool terminal, const char *program, char **file) {
    (void)file;
    HRESULT init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    SHFILEINFOW info = {0};
    if (terminal && (!*program || is_program(program, "wt"))) {
        PIDLIST_ABSOLUTE pidl = NULL;
        if (SUCCEEDED(SHParseDisplayName(
                L"shell:AppsFolder\\Microsoft.WindowsTerminal_8wekyb3d8bbwe!App", NULL, &pidl, 0, NULL))) {
            SHGetFileInfoW((LPCWSTR)pidl, 0, &info, sizeof info, SHGFI_PIDL | SHGFI_ICON | SHGFI_SMALLICON);
            CoTaskMemFree(pidl);
        }
    }
    if (!info.hIcon) {
        char found[4096];
        const char *name = *program ? program : terminal ? "wt.exe"
                         : find_vscode(found, sizeof found) ? found : "notepad.exe";
        if (name != found) name = windows_program(name, found, sizeof found);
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

// Resolve the trusted system executable independently of PATH and file associations.
static bool notepad(char *out, int size) {
    static const wchar_t suffix[] = L"\\notepad.exe";
    wchar_t system[MAX_PATH + SDL_arraysize(suffix)];
    UINT n = GetSystemDirectoryW(system, MAX_PATH);
    if (!n || n >= MAX_PATH) return SDL_SetError("Cannot locate the Windows system directory");
    memcpy(system + n, suffix, sizeof suffix);
    return utf8(system, out, size) || SDL_SetError("Invalid Notepad path");
}

// Prefer VS Code, which also opens folders. Notepad is always there.
bool open_text_editor(const char *path, char *error, int capacity) {
    if (!path || !*path) return result(SDL_SetError("Missing file to edit"), error, capacity);
    char *file = SDL_strdup(path);
    if (!file) return result(SDL_OutOfMemory(), error, capacity);
    for (char *p = file; *p; ++p)
        if (*p == '/') *p = '\\';
    const char *args[] = {file};
    char editor[4096];
    bool ok = find_vscode(editor, sizeof editor) && launch(editor, args, 1, error, capacity);
    if (!ok) ok = notepad(editor, sizeof editor) ? launch(editor, args, 1, error, capacity)
                                                 : result(false, error, capacity);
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
