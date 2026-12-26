// Distribution discovery must not start a VM or require wsl.exe on PATH.
// Read the current user's registrations only when refreshing Devices.
static void wsl_devices(Devices *dev) {
    HKEY root;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Lxss", 0,
                      KEY_ENUMERATE_SUB_KEYS, &root) != ERROR_SUCCESS)
        return;
    for (DWORD i = 0; dev->count < dev->limit; ++i) {
        wchar_t key[256], name[256];
        DWORD length = SDL_arraysize(key), bytes = sizeof name;
        if (RegEnumKeyExW(root, i, key, &length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (RegGetValueW(root, key, L"DistributionName", RRF_RT_REG_SZ, NULL, name, &bytes) != ERROR_SUCCESS)
            continue;
        char distro[1024], label[1040], path[1056];
        if (!utf8(name, distro, sizeof distro) || !safe_name(distro) || *distro == '-' ||
            strpbrk(distro, "\":\r\n"))
            continue;
        SDL_snprintf(path, sizeof path, "//wsl.localhost/%s", distro);
        SDL_snprintf(label, sizeof label, "WSL · %s", distro);
        add_device(dev, "Network", label, path, path, false);
    }
    RegCloseKey(root);
}

// Return the trusted system path without probing or starting a distribution.
bool wsl_executable(char *out, int capacity) {
    wchar_t exe[MAX_PATH];
    UINT n = GetSystemDirectoryW(exe, SDL_arraysize(exe));
    if (!n || n + SDL_arraysize(L"\\wsl.exe") > SDL_arraysize(exe))
        return false;
    wcscpy(exe + n, L"\\wsl.exe");
    return utf8(exe, out, capacity);
}
