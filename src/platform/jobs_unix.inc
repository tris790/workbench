// POSIX operations stay relative to opened directory descriptors. Renaming
// an ancestor or swapping a nested directory for a symlink cannot redirect
// recursive actions into another tree.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <copyfile.h>
#else
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/xattr.h>
#endif

struct Directory {
    DIR *stream;
    dev_t volume;
    ino_t inode;
#ifdef __linux__
    uint64_t mount;
#endif
};
typedef struct {
    Kind kind;
    struct stat info;
} Meta;

static const char *filename(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static int base(Node n) {
    return n.parent ? dirfd(n.parent->stream) : AT_FDCWD;
}
static bool io_error(void) {
    return SDL_SetError("%s", strerror(errno));
}

#ifdef __linux__
static uint64_t mount_of(int dir, const char *path) {
    struct statx info;
    int flags = AT_SYMLINK_NOFOLLOW | (*path ? 0 : AT_EMPTY_PATH);
    return statx(dir, path, flags, STATX_MNT_ID, &info) ? 0 : info.stx_mnt_id;
}
#endif

static bool may_remove_tree(Node n) {
    struct stat st, parent;
    if (fstatat(base(n), n.name, &st, AT_SYMLINK_NOFOLLOW)) return io_error();
    if (!S_ISDIR(st.st_mode)) return true;
    int fd = openat(base(n), n.name, O_DIRECTORY | O_NOFOLLOW | O_RDONLY | O_CLOEXEC);
    if (fd < 0) return io_error();
    bool ok = fstatat(fd, "..", &parent, 0) == 0 && st.st_dev == parent.st_dev && st.st_ino != parent.st_ino;
#ifdef __linux__
    ok = ok && mount_of(fd, "") == mount_of(fd, "..");
#endif
    close(fd);
    return ok || SDL_SetError("Cannot remove a filesystem root or mount point");
}

static bool inspect(Node n, Meta *m) {
    if (fstatat(base(n), n.name, &m->info, AT_SYMLINK_NOFOLLOW)) return io_error();
    mode_t mode = m->info.st_mode;
    m->kind = S_ISREG(mode) ? REGULAR : S_ISDIR(mode) ? DIRECTORY : S_ISLNK(mode) ? LINK : OTHER;
    if (n.parent && n.parent->volume != m->info.st_dev)
        return SDL_SetError("Refusing to cross a nested mount point");
    return true;
}

static bool available(Node n) {
    struct stat s;
    if (fstatat(base(n), n.name, &s, AT_SYMLINK_NOFOLLOW) == 0)
        return SDL_SetError("Destination already exists");
    return errno == ENOENT || io_error();
}

static bool make_file(Node n) {
    int fd = openat(base(n), n.name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (fd < 0) return io_error();
    return close(fd) == 0 || io_error();
}

static bool make_dir(Node n, bool staging) {
    return mkdirat(base(n), n.name, staging ? 0700 : 0777) == 0 || io_error();
}

static bool remove_empty(Node n) {
    return unlinkat(base(n), n.name, AT_REMOVEDIR) == 0 || io_error();
}

static bool same(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static bool unchanged(const struct stat *a, const struct stat *b) {
#ifdef __APPLE__
    struct timespec x = a->st_ctimespec, y = b->st_ctimespec;
#else
    struct timespec x = a->st_ctim, y = b->st_ctim;
#endif
    return same(a, b) && a->st_size == b->st_size && x.tv_sec == y.tv_sec && x.tv_nsec == y.tv_nsec;
}

static bool erase_node(Node n, const Meta *m, bool cleanup) {
    (void)cleanup;
    Meta current;
    if (!inspect(n, &current)) return false;
    if (m->kind == DIRECTORY) {
        if (!same(&current.info, &m->info)) return SDL_SetError("Directory changed");
        return remove_empty(n);
    }
    if (!unchanged(&current.info, &m->info)) return SDL_SetError("Source changed");
    return unlinkat(base(n), n.name, 0) == 0 || io_error();
}

static bool open_dir(Node node, Directory *d, bool follow) {
    int fd = openat(base(node), node.name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | (follow ? 0 : O_NOFOLLOW));
    if (fd < 0) return io_error();
    struct stat st;
    if (fstat(fd, &st) || !(d->stream = fdopendir(fd))) {
        io_error();
        close(fd);
        return false;
    }
    d->volume = st.st_dev;
    d->inode = st.st_ino;
#ifdef __linux__
    d->mount = mount_of(fd, "");
    if (node.parent && d->mount != node.parent->mount) {
        closedir(d->stream);
        return SDL_SetError("Refusing to cross a nested mount point");
    }
#endif
    return true;
}

static void prepare_cleanup(Directory *d) {
    // A failed publish may have already applied a read-only directory mode.
    fchmod(dirfd(d->stream), 0700);
}

static bool is_open(Directory *d, const Meta *m) {
    return d->volume == m->info.st_dev && d->inode == m->info.st_ino;
}

static bool next_name(Directory *d, const char **name) {
    for (;;) {
        errno = 0;
        struct dirent *e = readdir(d->stream);
        if (!e && errno) return io_error();
        if (e && (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))) continue;
        *name = e ? e->d_name : NULL;
        return true;
    }
}
static void close_dir(Directory *d) {
    closedir(d->stream);
}

static bool outside_tree(const Meta *source, Directory *d) {
    // Walk handles, not strings, so a destination alias cannot evade this check.
    int cur = fcntl(dirfd(d->stream), F_DUPFD_CLOEXEC, 0);
    if (cur < 0) return io_error();
    bool ok = false;
    struct stat st, parent;
    for (;;) {
        if (fstat(cur, &st)) {
            io_error();
            break;
        }
        if (same(&source->info, &st)) {
            SDL_SetError("Cannot copy into itself");
            break;
        }
        int up = openat(cur, "..", O_RDONLY | O_CLOEXEC | O_DIRECTORY);
        if (up < 0) {
            io_error();
            break;
        }
        close(cur);
        cur = up;
        if (fstat(cur, &parent)) {
            io_error();
            break;
        }
        if (same(&st, &parent)) {
            ok = true;
            break;
        }
    }
    close(cur);
    return ok;
}

static RenameResult rename_exclusive(Node from, Node to) {
#ifdef __APPLE__
    int result = renameatx_np(base(from), from.name, base(to), to.name, RENAME_EXCL);
#else
    int result = renameat2(base(from), from.name, base(to), to.name, RENAME_NOREPLACE);
#endif
    if (!result) return MOVED;
    int code = errno;
    io_error();
    return code == EXDEV ? CROSS_VOLUME : FAILED;
}

static bool metadata(int out, const struct stat *s) {
#ifdef __APPLE__
    struct timespec times[] = {s->st_atimespec, s->st_mtimespec};
#else
    struct timespec times[] = {s->st_atim, s->st_mtim};
#endif
    // Never restore set-id bits or device types from an untrusted volume.
    if (fchmod(out, s->st_mode & 0777) && errno != ENOTSUP && errno != EPERM) return io_error();
    if (futimens(out, times) && errno != ENOTSUP && errno != EPERM) return io_error();
    return true;
}

static bool copy_attributes(int src, int dst) {
#ifdef __APPLE__
    return fcopyfile(src, dst, NULL, COPYFILE_XATTR | COPYFILE_ACL) == 0 || io_error();
#else
    // Preserve user data and ACLs. Don't propagate capabilities or security
    // labels from untrusted volumes. A lossy move must leave its source intact.
    char *keys = (char *)data[0];
    ssize_t bytes = flistxattr(src, keys, CHUNK);
    if (bytes < 0) return errno == ENOTSUP || io_error();
    for (char *key = keys; key < keys + bytes; key += strlen(key) + 1) {
        if (strncmp(key, "user.", 5) && strncmp(key, "system.posix_acl_", 17)) continue;
        ssize_t n = fgetxattr(src, key, data[1], CHUNK);
        if (n < 0 || fsetxattr(dst, key, data[1], (size_t)n, 0)) return io_error();
    }
    return true;
#endif
}

static bool finish_dir(Node to, const Meta *m, Directory *source) {
    int out = openat(base(to), to.name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (out < 0) return io_error();
    bool ok = metadata(out, &m->info) && copy_attributes(dirfd(source->stream), out);
    close(out);
    return ok;
}

static bool copy_link(Node from, Node to, bool verify) {
    ssize_t n = readlinkat(base(from), from.name, (char *)data[0], CHUNK - 1);
    if (n < 0) return io_error();
    if (n == CHUNK - 1) return SDL_SetError("Link too long");
    data[0][n] = 0;
    if (!verify) return symlinkat((char *)data[0], base(to), to.name) == 0 || io_error();
    ssize_t k = readlinkat(base(to), to.name, (char *)data[1], CHUNK);
    if (k < 0) return io_error();
    return (k == n && !memcmp(data[0], data[1], (size_t)n)) || SDL_SetError("Link verification failed");
}

static bool contents(int src, int dst, bool verify) {
#ifdef __linux__
    if (!verify && !ioctl(dst, FICLONE, src)) {
        struct stat copied;
        if (fstat(dst, &copied)) return io_error();
        state.bytes += (uint64_t)copied.st_size;
        return true;
    }
#endif
    for (;;) {
        if (stopped()) return false;
        ssize_t n = read(src, data[0], CHUNK);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return io_error();
        if (!n) return true;
        for (ssize_t offset = 0; offset < n;) {
            size_t left = (size_t)(n - offset);
            ssize_t k = verify ? read(dst, data[1], left) : write(dst, data[0] + offset, left);
            if (k < 0 && errno == EINTR) continue;
            if (k < 0) return io_error();
            if (!k || (verify && memcmp(data[0] + offset, data[1], (size_t)k)))
                return SDL_SetError(verify ? "Verification failed" : "Incomplete write");
            offset += k;
        }
        if (!verify) state.bytes += (uint64_t)n;
    }
}

static bool transfer(Node from, Node to, const Meta *m, bool verify) {
    if (m->kind == LINK) return copy_link(from, to, verify);
    int flags = O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
    int src = openat(base(from), from.name, O_RDONLY | flags);
    if (src < 0) return io_error();
    int dst = openat(base(to), to.name, flags | (verify ? O_RDONLY : O_WRONLY | O_CREAT | O_EXCL), 0600);
    bool ok = dst >= 0 || io_error();
    struct stat st, target;
    if (ok && (fstat(dst, &target) || !S_ISREG(target.st_mode) ||
               (verify && target.st_size != m->info.st_size) || fstat(src, &st) || !unchanged(&st, &m->info)))
        ok = SDL_SetError("File changed");
    if (ok) ok = contents(src, dst, verify);
    if (ok && (fstat(src, &st) || !unchanged(&st, &m->info)))
        ok = SDL_SetError("Source changed while copying");
    if (ok && !verify) ok = metadata(dst, &m->info) && copy_attributes(src, dst);
    if (ok && (fstatat(base(to), to.name, &st, AT_SYMLINK_NOFOLLOW) || !same(&target, &st) ||
               m->info.st_size != st.st_size || (verify && !unchanged(&target, &st))))
        ok = SDL_SetError("Destination changed during copy");
    if (ok && verify && fsync(dst)) ok = io_error();
    if (dst >= 0 && close(dst) && ok) ok = io_error();
    close(src);
    return ok;
}
