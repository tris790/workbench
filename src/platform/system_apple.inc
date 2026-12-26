#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>
#include <sys/mount.h>

bool native_trash(const char *path) {
    OSStatus status = FSPathMoveObjectToTrashSync(path, NULL, 0);
    return status == noErr || SDL_SetError("Trash unavailable (%d)", (int)status);
}

bool open_default(const char *path, char *error, int capacity) {
    CFURLRef url =
        CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
    OSStatus status = url ? LSOpenCFURLRef(url, NULL) : paramErr;
    if (url) CFRelease(url);
    return result(status == noErr || SDL_SetError("Cannot open file (%d)", (int)status), error, capacity);
}

static void mounted(Devices *dev) {
    add_device(dev, "System", "/", "/", false);
    int count = getfsstat(NULL, 0, MNT_NOWAIT);
    if (count <= 0) return;
    struct statfs *volumes = calloc((size_t)count, sizeof(*volumes));
    if (!volumes) return;
    count = getfsstat(volumes, (int)(sizeof(*volumes) * (size_t)count), MNT_NOWAIT);
    for (int i = 0; i < count; i++) {
        const char *path = volumes[i].f_mntonname;
        if (!strncmp(path, "/Volumes/", 9))
            add_device(dev, path + 9, path, path, (volumes[i].f_flags & MNT_RDONLY) != 0);
    }
    free(volumes);
}

bool mtp_list(const char *path, MtpEmit emit, void *ctx, char *error, int capacity) {
    (void)emit;
    (void)ctx;
    return result(!strcmp(path, "mtp:/") || SDL_SetError("Mount the phone under /Volumes"), error, capacity);
}

bool native_mtp_copy(const char *source, const char *folder, bool (*progress)(uint64_t)) {
    (void)source;
    (void)folder;
    (void)progress;
    return SDL_SetError("Mount the phone under /Volumes");
}
