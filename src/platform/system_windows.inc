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

bool native_trash(const char *path) {
    HRESULT init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (!check_hr(init, "Cannot access Recycle Bin")) return false;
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
    return check_hr(hr, "Recycle Bin unavailable") && (!aborted || SDL_SetError("Recycling cancelled"));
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
}

#include "mtp_windows.inc"
