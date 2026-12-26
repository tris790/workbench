// Portable Devices uses transient object IDs, not drive letters. Resolve
// components in the current COM session, retaining no stale object pointers.
typedef struct {
    IPortableDevice *device;
    IPortableDeviceContent *content;
    IPortableDeviceProperties *properties;
} Phone;

static void close_phone(Phone *phone) {
    if (phone->properties) IPortableDeviceProperties_Release(phone->properties);
    if (phone->content) IPortableDeviceContent_Release(phone->content);
    if (phone->device) {
        IPortableDevice_Close(phone->device);
        IPortableDevice_Release(phone->device);
    }
}

static HRESULT values_new(IPortableDeviceValues **out) {
    return CoCreateInstance(&CLSID_PortableDeviceValues, NULL, CLSCTX_INPROC_SERVER,
                            &IID_IPortableDeviceValues, (void **)out);
}

static HRESULT open_phone(Phone *phone, const wchar_t *id, bool write) {
    IPortableDeviceValues *client = NULL;
    HRESULT hr = values_new(&client);
    if (SUCCEEDED(hr)) hr = IPortableDeviceValues_SetStringValue(client, &WPD_CLIENT_NAME, L"Workbench");
    if (SUCCEEDED(hr))
        hr = IPortableDeviceValues_SetUnsignedIntegerValue(client, &WPD_CLIENT_DESIRED_ACCESS,
                                                           GENERIC_READ | (write ? GENERIC_WRITE : 0));
    if (SUCCEEDED(hr))
        hr = CoCreateInstance(&CLSID_PortableDeviceFTM, NULL, CLSCTX_INPROC_SERVER, &IID_IPortableDevice,
                              (void **)&phone->device);
    if (SUCCEEDED(hr)) hr = IPortableDevice_Open(phone->device, id, client);
    if (SUCCEEDED(hr)) hr = IPortableDevice_Content(phone->device, &phone->content);
    if (SUCCEEDED(hr)) hr = IPortableDeviceContent_Properties(phone->content, &phone->properties);
    if (client) IPortableDeviceValues_Release(client);
    return hr;
}

static bool find_phone(Phone *phone, const char *wanted, bool write, MtpEmit emit, void *ctx) {
    IPortableDeviceManager *mgr = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_PortableDeviceManager, NULL, CLSCTX_INPROC_SERVER,
                                  &IID_IPortableDeviceManager, (void **)&mgr);
    if (FAILED(hr)) return check_hr(hr, "Portable Devices unavailable");
    DWORD count = 0;
    hr = IPortableDeviceManager_GetDevices(mgr, NULL, &count);
    DWORD allocated = count;
    wchar_t **ids = NULL;
    if (SUCCEEDED(hr) && count) {
        ids = calloc(count, sizeof(*ids));
        hr = ids ? IPortableDeviceManager_GetDevices(mgr, ids, &count) : E_OUTOFMEMORY;
    }
    if (count > allocated) hr = HRESULT_FROM_WIN32(ERROR_MORE_DATA);
    if (SUCCEEDED(hr)) {
        for (DWORD i = 0; i < count && ids[i]; ++i) {
            wchar_t friendly[256];
            DWORD cap = 256;
            char title[3 * SDL_arraysize(friendly)] = "Phone", name[sizeof title + 12];
            if (SUCCEEDED(IPortableDeviceManager_GetDeviceFriendlyName(mgr, ids[i], friendly, &cap)) &&
                *friendly)
                utf8(friendly, title, sizeof(title));
            for (char *p = title; *p; ++p)
                if (*p == '/' || *p == '\\') *p = '_';
            uint32_t tag = 0;
            for (wchar_t *p = ids[i]; *p; ++p)
                tag = tag * 31 + (uint32_t)*p;
            SDL_snprintf(name, sizeof(name), "%s [%08x]", title, tag);
            if (!wanted && emit) {
                if (!emit(ctx, name, true, 0, 0)) break;
            } else if (wanted && !strcmp(name, wanted)) {
                hr = open_phone(phone, ids[i], write);
                break;
            }
        }
    }
    if (ids)
        for (DWORD i = 0; i < allocated; ++i)
            CoTaskMemFree(ids[i]);
    free(ids);
    IPortableDeviceManager_Release(mgr);
    return check_hr(hr, "Cannot open device") &&
           (!wanted || phone->content || SDL_SetError("Device disconnected"));
}

typedef struct {
    wchar_t *id;
    bool directory;
    ULONGLONG size;
} Object;

static bool children(Phone *p, const wchar_t *parent, const char *wanted, Object *found, MtpEmit emit,
                     void *ctx) {
    IEnumPortableDeviceObjectIDs *iter = NULL;
    HRESULT hr = IPortableDeviceContent_EnumObjects(p->content, 0, parent, NULL, &iter);
    if (FAILED(hr)) return check_hr(hr, "Unavailable phone folder");
    int seen = 0;
    for (;;) {
        wchar_t *id = NULL;
        ULONG count = 0;
        hr = IEnumPortableDeviceObjectIDs_Next(iter, 1, &id, &count);
        if (FAILED(hr) || !count) break;
        IPortableDeviceValues *v = NULL;
        hr = IPortableDeviceProperties_GetValues(p->properties, id, NULL, &v);
        if (FAILED(hr)) {
            CoTaskMemFree(id);
            break;
        }
        GUID kind = {0}, category = {0};
        wchar_t *label = NULL;
        ULONGLONG size = 0;
        IPortableDeviceValues_GetGuidValue(v, &WPD_OBJECT_CONTENT_TYPE, &kind);
        IPortableDeviceValues_GetGuidValue(v, &WPD_FUNCTIONAL_OBJECT_CATEGORY, &category);
        bool functional = IsEqualGUID(&kind, &WPD_CONTENT_TYPE_FUNCTIONAL_OBJECT);
        bool storage = functional && IsEqualGUID(&category, &WPD_FUNCTIONAL_CATEGORY_STORAGE);
        bool folder = storage || IsEqualGUID(&kind, &WPD_CONTENT_TYPE_FOLDER);
        if (FAILED(IPortableDeviceValues_GetStringValue(v, &WPD_OBJECT_ORIGINAL_FILE_NAME, &label)))
            IPortableDeviceValues_GetStringValue(v, &WPD_OBJECT_NAME, &label);
        if (FAILED(IPortableDeviceValues_GetUnsignedLargeIntegerValue(v, &WPD_OBJECT_SIZE, &size)))
            size = UINT64_MAX;
        char name[1024];
        bool keep = true;
        if ((!functional || storage) && label && utf8(label, name, sizeof(name)) && safe_name(name)) {
            seen++;
            if (!wanted && emit)
                keep = emit(ctx, name, folder, size == UINT64_MAX ? 0 : size, 0);
            else if (wanted && !SDL_strcasecmp(name, wanted)) {
                if (found->id) {
                    hr = E_INVALIDARG;
                    keep = false;
                } else {
                    *found = (Object){id, folder, size};
                    id = NULL;
                }
            }
        }
        CoTaskMemFree(id);
        CoTaskMemFree(label);
        IPortableDeviceValues_Release(v);
        if (!keep) break;
    }
    IEnumPortableDeviceObjectIDs_Release(iter);
    if (!seen && !wcscmp(parent, WPD_DEVICE_OBJECT_ID))
        return SDL_SetError("Unlock the phone and enable file transfer");
    return check_hr(hr, "Unable to resolve phone item");
}

static bool resolve(Phone *p, const char *path, bool write, Object *item, MtpEmit emit, void *ctx) {
    if (strncmp(path, "mtp:/", 5)) return SDL_SetError("Invalid phone path");
    if (!path[5]) return emit ? find_phone(p, NULL, false, emit, ctx) : SDL_SetError("Choose a phone folder");
    char *parts = strdup(path + 5);
    if (!parts) return SDL_OutOfMemory();
    char *save = NULL;
    char *part = strtok_s(parts, "/", &save);
    bool ok = part && find_phone(p, part, write, NULL, NULL);
    while (ok && (part = strtok_s(NULL, "/", &save))) {
        Object next = {0};
        ok = children(p, item->id ? item->id : WPD_DEVICE_OBJECT_ID, part, &next, NULL, NULL);
        CoTaskMemFree(item->id);
        *item = next;
        if (ok && !item->id) ok = SDL_SetError("Phone item unavailable");
    }
    if (ok && emit) ok = children(p, item->id ? item->id : WPD_DEVICE_OBJECT_ID, NULL, NULL, emit, ctx);
    free(parts);
    return ok;
}

bool mtp_list(const char *path, MtpEmit emit, void *ctx, char *error, int capacity) {
    HRESULT init = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    Phone phone = {0};
    Object item = {0};
    bool ok = check_hr(init, "Windows Portable Devices unavailable") &&
              resolve(&phone, path, false, &item, emit, ctx);
    CoTaskMemFree(item.id);
    close_phone(&phone);
    if (SUCCEEDED(init)) CoUninitialize();
    return result(ok, error, capacity);
}

static HRESULT upload_stream(Phone *p, Object *folder, const wchar_t *name, ULONGLONG size,
                             IStream **stream) {
    IPortableDeviceValues *v = NULL;
    HRESULT hr = values_new(&v);
    if (SUCCEEDED(hr)) hr = IPortableDeviceValues_SetStringValue(v, &WPD_OBJECT_PARENT_ID, folder->id);
    if (SUCCEEDED(hr)) hr = IPortableDeviceValues_SetStringValue(v, &WPD_OBJECT_NAME, name);
    if (SUCCEEDED(hr)) hr = IPortableDeviceValues_SetStringValue(v, &WPD_OBJECT_ORIGINAL_FILE_NAME, name);
    if (SUCCEEDED(hr)) hr = IPortableDeviceValues_SetUnsignedLargeIntegerValue(v, &WPD_OBJECT_SIZE, size);
    if (SUCCEEDED(hr))
        hr = IPortableDeviceValues_SetGuidValue(v, &WPD_OBJECT_CONTENT_TYPE, &WPD_CONTENT_TYPE_GENERIC_FILE);
    if (SUCCEEDED(hr))
        hr = IPortableDeviceValues_SetGuidValue(v, &WPD_OBJECT_FORMAT, &WPD_OBJECT_FORMAT_UNSPECIFIED);
    DWORD optimal = 0;
    if (SUCCEEDED(hr))
        hr = IPortableDeviceContent_CreateObjectWithPropertiesAndData(p->content, v, stream, &optimal, NULL);
    if (v) IPortableDeviceValues_Release(v);
    return hr;
}

static HRESULT download_stream(Phone *p, Object *file, IStream **stream) {
    IPortableDeviceResources *r = NULL;
    DWORD optimal = 0;
    HRESULT hr = IPortableDeviceContent_Transfer(p->content, &r);
    if (SUCCEEDED(hr))
        hr = IPortableDeviceResources_GetStream(r, file->id, &WPD_RESOURCE_DEFAULT, STGM_READ, &optimal,
                                                stream);
    if (r) IPortableDeviceResources_Release(r);
    return hr;
}

static bool stream_data(Phone *p, Object *item, HANDLE file, const wchar_t *name, bool upload,
                        bool (*progress)(uint64_t)) {
    BY_HANDLE_FILE_INFORMATION local;
    if (!GetFileInformationByHandle(file, &local) ||
        (local.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return SDL_SetError("Select a regular file");
    ULONGLONG size = upload ? ((ULONGLONG)local.nFileSizeHigh << 32) | local.nFileSizeLow : item->size;
    if (!upload && size == UINT64_MAX) return SDL_SetError("Device did not provide a file size");
    IStream *stream = NULL;
    HRESULT hr = upload ? upload_stream(p, item, name, size, &stream) : download_stream(p, item, &stream);
    if (!check_hr(hr, "Unable to start phone copy")) return false;
    const DWORD chunk = 256 * 1024;
    unsigned char *buffer = malloc(chunk);
    ULONGLONG copied = 0;
    bool ok = buffer || SDL_OutOfMemory();
    while (ok && copied < size) {
        DWORD n = 0, m = 0;
        if (!progress(0)) {
            ok = false;
            break;
        }
        if (upload) {
            if (!ReadFile(file, buffer, chunk, &n, NULL) || FAILED(IStream_Write(stream, buffer, n, &m)))
                ok = SDL_SetError("Phone upload failed");
        } else {
            if (FAILED(IStream_Read(stream, buffer, chunk, &n)) || !WriteFile(file, buffer, n, &m, NULL))
                ok = SDL_SetError("Phone download failed");
        }
        copied += m;
        if (ok && (!n || n != m || copied > size)) ok = SDL_SetError("Incomplete transfer");
        if (ok) ok = progress(m);
    }
    free(buffer);
    if (ok && upload) ok = check_hr(IStream_Commit(stream, STGC_DEFAULT), "Phone commit failed");
    if (!ok && upload) IStream_Revert(stream);
    IStream_Release(stream);
    if (ok && !upload && !FlushFileBuffers(file)) ok = SDL_SetError("Cannot flush downloaded file");
    return ok;
}

static bool copy_object(Phone *p, Object *item, bool upload, const char *local, const char *leaf,
                        bool (*progress)(uint64_t)) {
    if (!item->id || upload != item->directory) return SDL_SetError("Select a file and storage folder");
    if (upload) {
        Object other = {0};
        bool found = children(p, item->id, leaf, &other, NULL, NULL);
        bool collision = other.id != NULL;
        CoTaskMemFree(other.id);
        if (!found || collision) return SDL_SetError("Destination unavailable or already exists");
    }
    wchar_t *filename = wide(leaf), *path = native_path(local);
    wchar_t *temp = NULL, *target = NULL;
    HANDLE h = INVALID_HANDLE_VALUE;
    if (path && filename) {
        if (upload)
            h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        else {
            size_t cap = wcslen(path) + wcslen(filename) + 80;
            temp = calloc(cap, sizeof(wchar_t));
            target = calloc(cap, sizeof(wchar_t));
            if (temp && target) {
                swprintf(temp, cap, L"%ls\\.workbench2-%016llx", path,
                         (unsigned long long)SDL_GetPerformanceCounter());
                swprintf(target, cap, L"%ls\\%ls", path, filename);
                h = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
            }
        }
    }
    bool ok = h != INVALID_HANDLE_VALUE || SDL_SetError("Local file unavailable");
    if (ok) {
        ok = stream_data(p, item, h, filename, upload, progress);
        CloseHandle(h);
        if (!upload) {
            if (ok && !MoveFileExW(temp, target, MOVEFILE_WRITE_THROUGH))
                ok = SDL_SetError("Destination unavailable or already exists");
            if (!ok) DeleteFileW(temp);
        }
    }
    free(temp);
    free(target);
    free(path);
    free(filename);
    return ok;
}

bool native_mtp_copy(const char *source, const char *folder, bool (*progress)(uint64_t)) {
    bool upload = !strncmp(folder, "mtp:/", 5);
    const char *leaf = source;
    for (const char *s = source; *s; ++s)
        if (*s == '/' || *s == '\\') leaf = s + 1;
    if (!safe_name(leaf) || strpbrk(leaf, "<>:\"|?*")) return SDL_SetError("Invalid file name");
    HRESULT init = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    Phone phone = {0};
    Object item = {0};
    bool ok = check_hr(init, "Windows Portable Devices unavailable") &&
              resolve(&phone, upload ? folder : source, upload, &item, NULL, NULL) &&
              copy_object(&phone, &item, upload, upload ? source : folder, leaf, progress);
    CoTaskMemFree(item.id);
    close_phone(&phone);
    if (SUCCEEDED(init)) CoUninitialize();
    return ok;
}
