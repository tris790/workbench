#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreServices/CoreServices.h>
#include <sys/mount.h>

TrashResult native_trash(const char *path, char **recycled) {
    char *dest = NULL;
    OSStatus status = FSPathMoveObjectToTrashSync(path, &dest, 0);
    if (status == noErr) {
        *recycled = dest;
        return TRASH_DONE;
    }
    SDL_SetError("Trash unavailable (%d)", (int)status);
    return TRASH_FAILED;
}

bool open_default(const char *path, char *error, int capacity) {
    CFURLRef url =
        CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
    OSStatus status = url ? LSOpenCFURLRef(url, NULL) : paramErr;
    if (url) CFRelease(url);
    return result(status == noErr || SDL_SetError("Cannot open file (%d)", (int)status), error, capacity);
}

bool open_terminal(const char *path, const char *program, const char **args, int count, bool custom,
                   char *error, int capacity) {
    if (custom) return launch_in(path, program, args, count, error, capacity);
    const char *open[] = {"-a", *program ? program : "Terminal", path, "--args"};
    return launch_with(NULL, "/usr/bin/open", open, count ? 4 : 3, args, count, error, capacity);
}

SDL_Surface *application_icon(bool terminal, const char *program, char **file) {
    (void)file;
    CFURLRef url = NULL;
    if (*program) {
        char *path = realpath(program, NULL);
        if (!path) return NULL;
        char *end = strstr(path, ".app/");
        if (end) end[4] = 0;
        url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, strlen(path), true);
        free(path);
    } else {
        CFStringRef identifier = terminal ? CFSTR("com.apple.Terminal") : CFSTR("com.apple.TextEdit");
        CFArrayRef apps = LSCopyApplicationURLsForBundleIdentifier(identifier, NULL);
        if (apps && CFArrayGetCount(apps)) url = CFRetain(CFArrayGetValueAtIndex(apps, 0));
        if (apps) CFRelease(apps);
    }
    if (!url) return NULL;
    FSRef ref;
    IconRef icon = NULL;
    SInt16 label = 0;
    if (CFURLGetFSRef(url, &ref))
        GetIconRefFromFileInfo(&ref, 0, NULL, kFSCatInfoNone, NULL, kIconServicesNormalUsageFlag, &icon, &label);
    CFRelease(url);
    if (!icon) return NULL;
    SDL_Surface *surface = SDL_CreateSurface(32, 32, SDL_PIXELFORMAT_RGBA32);
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = surface ? CGBitmapContextCreate(surface->pixels, 32, 32, 8, surface->pitch,
                                                       space, kCGImageAlphaPremultipliedLast) : NULL;
    CGRect bounds = CGRectMake(0, 0, 32, 32);
    if (!ctx || PlotIconRefInContext(ctx, &bounds, kAlignNone, kTransformNone, NULL,
                                    kPlotIconRefNormalFlags, icon) != noErr) {
        SDL_DestroySurface(surface);
        surface = NULL;
    }
    if (ctx) CGContextRelease(ctx);
    CGColorSpaceRelease(space);
    ReleaseIconRef(icon);
    return surface;
}

bool open_text_editor(const char *path, char *error, int capacity) {
    CFURLRef file = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, strlen(path), false);
    CFArrayRef apps = LSCopyApplicationURLsForBundleIdentifier(CFSTR("com.apple.TextEdit"), NULL);
    CFArrayRef files = file ? CFArrayCreate(NULL, (const void **)&file, 1, &kCFTypeArrayCallBacks) : NULL;
    OSStatus status = paramErr;
    if (files && apps && CFArrayGetCount(apps)) {
        LSLaunchURLSpec spec = {.appURL = CFArrayGetValueAtIndex(apps, 0), .itemURLs = files,
                                .launchFlags = kLSLaunchDefaults};
        status = LSOpenFromURLSpec(&spec, NULL);
    }
    if (files) CFRelease(files);
    if (apps) CFRelease(apps);
    if (file) CFRelease(file);
    return result(status == noErr || SDL_SetError("Cannot open TextEdit (%d)", (int)status), error, capacity);
}

static bool removable(const char *path) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path,
                                                           (CFIndex)strlen(path), true);
    if (!url) return false;
    CFBooleanRef value = NULL;
    bool yes = CFURLCopyResourcePropertyForKey(url, kCFURLVolumeIsRemovableKey, &value, NULL) &&
               value && CFBooleanGetValue(value);
    if (value) CFRelease(value);
    CFRelease(url);
    return yes;
}

static void mounted(Devices *dev) {
    Device *root = add_device(dev, "Drive", "System", "/", "/", false);
    int count = getfsstat(NULL, 0, MNT_NOWAIT);
    if (count <= 0) return;
    struct statfs *volumes = calloc((size_t)count, sizeof(*volumes));
    if (!volumes) return;
    count = getfsstat(volumes, (int)(sizeof(*volumes) * (size_t)count), MNT_NOWAIT);
    for (int i = 0; i < count; i++) {
        const struct statfs *fs = &volumes[i];
        const char *path = fs->f_mntonname;
        bool local = (fs->f_flags & MNT_LOCAL) != 0;
        bool ro = (fs->f_flags & MNT_RDONLY) != 0;
        Device *d = NULL;
        if (root && !strcmp(path, "/")) {
            d = root;
            d->read_only = ro;
        } else if (!strncmp(path, "/Volumes/", 9)) {
            const char *kind = !local ? "Network" : removable(path) ? "USB" : "Drive";
            d = add_device(dev, kind, path + 9, path, path, ro);
        }
        if (local && d) capacity(d, fs->f_blocks, fs->f_bavail, fs->f_bsize);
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
