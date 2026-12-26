// Run on any build host with SDL3.
#include "platform/windows_paths.h"
#include <assert.h>

int main(void) {
    char legacy[] = "\\\\wsl$\\Debian\\home\\A & B.txt";
    char modern[] = "\\\\?\\UNC\\WSL.localhost\\Dev Linux\\home\\資料";
    char drive[] = "\\\\?\\C:\\test dir\\file";
    assert(windows_drop_path(legacy) && wsl_share(legacy));
    assert(windows_drop_path(modern) && wsl_share(modern));
    assert(!strcmp(modern, "//WSL.localhost/Dev Linux/home/資料"));
    assert(windows_drop_path(drive) && !strcmp(drive, "C:/test dir/file"));
    assert(!wsl_share("//wsl.localhost.test/share/file"));
    char roots[][64] = {"C:/",
                        "//wsl$/Debian",
                        "//?/UNC/wsl.localhost/Ubuntu/",
                        "//nas/share",
                        "//nas/share/..",
                        "//./C:/file",
                        "//?/GLOBALROOT/Device",
                        "relative"};
    for (size_t i = 0; i < SDL_arraysize(roots); ++i)
        assert(!windows_drop_path(roots[i]));
}
