// Keep runtime DLLs off PATH. Forward the Unicode command line and inherited
// working directory, including a WSL UNC directory, without going through cmd.
#include <windows.h>
#include <stdio.h>

int main(void) {
    wchar_t exe[32768];
    DWORD size = sizeof exe;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Environment", L"WORKBENCH2_EXE", RRF_RT_REG_SZ, NULL, exe, &size) !=
            ERROR_SUCCESS ||
        !*exe) {
        fputs("Workbench is not registered. Run install.cmd again.\n", stderr);
        return 1;
    }
    STARTUPINFOW info = {.cb = sizeof info};
    PROCESS_INFORMATION process;
    wchar_t *args = _wcsdup(GetCommandLineW());
    if (!args || !CreateProcessW(exe, args, NULL, NULL, TRUE, 0, NULL, NULL, &info, &process)) {
        fprintf(stderr, "Cannot start Workbench (Windows error %lu).\n", GetLastError());
        free(args);
        return 1;
    }
    free(args);
    CloseHandle(process.hThread);
    DWORD status = 1;
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &status);
    CloseHandle(process.hProcess);
    return (int)status;
}
