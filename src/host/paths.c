#include "mime_host.h"

#include <mime/abi.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

/* the name mime's directories had before, which in the data directory is the shared mime-info database's. */
#define LEGACY_NAME "mime"

static_assert(MIME_VERSION_MAJOR < 1, "1.0.0 no longer moves the directories of the old name, remove migrate_legacy");

static bool migrate_legacy(const MimePaths *paths, bool required);

/* resolves an XDG base directory: env var if absolute, else $HOME/<fallback>. */
static void xdg_dir(char *out, size_t size, const char *env, const char *fallback, const char *name)
{
    const char *value = getenv(env);
    if (value && value[0] == '/') {
        snprintf(out, size, "%s/%s", value, name);
        return;
    }
    const char *home = getenv("HOME");
    if (!home || !home[0])
        home = "/tmp";
    snprintf(out, size, "%s/%s/%s", home, fallback, name);
}

/*
 * XDG requires runtime directory semantics when XDG_RUNTIME_DIR is unset. macOS TMPDIR is private to the
 * user and cleared on reboot, so it qualifies.
 */
static void runtime_dir(char *out, size_t size, const char *name)
{
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (runtime && runtime[0] == '/') {
        size_t len = strlen(runtime);
        while (len > 1 && runtime[len - 1] == '/')
            len--;
        snprintf(out, size, "%.*s/%s", (int)len, runtime, name);
        return;
    }
    const char *tmp = getenv("TMPDIR");
    if (!tmp || tmp[0] != '/')
        tmp = "/tmp";
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/')
        len--;
    snprintf(out, size, "%.*s/%s-%u", (int)len, tmp, name, (unsigned)getuid());
}

/*
 * the lock lives beside the machine's socket, so machines started with different XDG directories run side by side
 * while two starts on the same directories still meet on the same lock.
 */
static void lock_path(char *out, size_t size, const char *runtime)
{
    snprintf(out, size, "%s/mime.lock", runtime);
}

bool mime_paths_init(MimePaths *paths)
{
    memset(paths, 0, sizeof(*paths));
    xdg_dir(paths->config, sizeof(paths->config), "XDG_CONFIG_HOME", ".config", MIME_APP_ID);
    xdg_dir(paths->data, sizeof(paths->data), "XDG_DATA_HOME", ".local/share", MIME_APP_ID);
    xdg_dir(paths->state, sizeof(paths->state), "XDG_STATE_HOME", ".local/state", MIME_APP_ID);
    xdg_dir(paths->cache, sizeof(paths->cache), "XDG_CACHE_HOME", ".cache", MIME_APP_ID);
    runtime_dir(paths->runtime, sizeof(paths->runtime), MIME_APP_ID);

    snprintf(paths->drive_c, sizeof(paths->drive_c), "%s/drive_c", paths->data);
    snprintf(paths->socket, sizeof(paths->socket), "%s/mime.sock", paths->runtime);
    snprintf(paths->pidfile, sizeof(paths->pidfile), "%s/mime.pid", paths->runtime);
    lock_path(paths->lockfile, sizeof(paths->lockfile), paths->runtime);
    snprintf(paths->logfile, sizeof(paths->logfile), "%s/vmm.log", paths->state);

    char exe[MIME_PATH_MAX];
    char resolved[MIME_PATH_MAX];
#ifdef __APPLE__
    uint32_t exe_size = sizeof(exe);
    bool found = _NSGetExecutablePath(exe, &exe_size) == 0;
#else
    mime_strlcpy(exe, "/proc/self/exe", sizeof(exe));
    bool found = true;
#endif
    if (found && realpath(exe, resolved)) {
        char *slash = strrchr(resolved, '/');
        if (slash)
            *slash = 0;
        mime_strlcpy(paths->exe_dir, resolved, sizeof(paths->exe_dir));
    } else {
        mime_strlcpy(paths->exe_dir, ".", sizeof(paths->exe_dir));
    }

    if (strlen(paths->socket) >= 100) {
        mime_error("socket path too long: %s", paths->socket);
        return false;
    }
    /* root would own what it made, so up moves them once it runs as the user, in mime_paths_ensure. */
    if (geteuid() != 0)
        migrate_legacy(paths, false);
    return true;
}

/* what mime kept in the data directory it shared with the mime-info database, the rest is the database's. */
static bool legacy_data_entry(const char *name)
{
    if (!strcmp(name, "drive_c") || !strcmp(name, "machine.ini") || !strcmp(name, "drives.ini"))
        return true;
    unsigned index;
    char tail[8];
    return !strcmp(name, "pagefile.sys") || (sscanf(name, "pagefile%u%7s", &index, tail) == 2 && !strcmp(tail, ".sys"));
}

/* a directory of the old name that holds nothing but mime's moves whole, a link or a mount with it. */
static bool only_mime(const char *from, bool data)
{
    if (!data)
        return true;
    DIR *dir = opendir(from);
    if (!dir)
        return false;
    bool only = true;
    for (struct dirent *e; only && (e = readdir(dir));)
        only = !strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || legacy_data_entry(e->d_name);
    closedir(dir);
    return only;
}

/*
 * moves what a directory of the old name holds into the new one, and the old one goes once empty. what cannot move,
 * as it lies on another disk, is linked from the new place so the drive is never left behind.
 */
static void move_legacy(const char *from, const char *to, bool data)
{
    struct stat st;
    if (lstat(to, &st) != 0 && only_mime(from, data) && rename(from, to) == 0)
        return;
    DIR *dir = opendir(from);
    if (!dir)
        return;
    if (!mime_mkdir_p(to, 0755)) {
        closedir(dir);
        return;
    }
    for (struct dirent *e; (e = readdir(dir));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || (data && !legacy_data_entry(e->d_name)))
            continue;
        char source[MIME_PATH_MAX * 2], target[MIME_PATH_MAX * 2];
        snprintf(source, sizeof(source), "%s/%s", from, e->d_name);
        snprintf(target, sizeof(target), "%s/%s", to, e->d_name);
        if (lstat(target, &st) == 0) {
            mime_warn("%s stays where it is, %s is there already", source, target);
            continue;
        }
        if (rename(source, target) == 0)
            continue;
        char *real = errno == EXDEV ? realpath(source, nullptr) : nullptr;
        if (!real || symlink(real, target) != 0)
            mime_warn("cannot move %s to %s: %s", source, target, strerror(errno));
        free(real);
    }
    closedir(dir);
    rmdir(from);
}

/*
 * the directories were named mime, and the data directory was the shared mime-info database's: desktops look through
 * all of it for changes, so every file the guest wrote rebuilt their caches. a machine of a build from before still
 * runs on them and keeps them.
 */
static bool migrate_legacy(const MimePaths *paths, bool required)
{
    char runtime[MIME_PATH_MAX], lock[MIME_PATH_MAX + 16];
    runtime_dir(runtime, sizeof(runtime), LEGACY_NAME);
    lock_path(lock, sizeof(lock), runtime);
    int fd = open(lock, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    bool running = fd >= 0 && flock(fd, LOCK_SH | LOCK_NB) != 0 && errno == EWOULDBLOCK;
    if (fd >= 0)
        close(fd);
    if (running) {
        if (required)
            mime_error("a machine of an older mime still runs, bring it down with that build first");
        return false;
    }
    static const struct {
        size_t offset;
        const char *env, *fallback;
    } dirs[] = {{offsetof(MimePaths, config), "XDG_CONFIG_HOME", ".config"},
                {offsetof(MimePaths, data), "XDG_DATA_HOME", ".local/share"},
                {offsetof(MimePaths, state), "XDG_STATE_HOME", ".local/state"},
                {offsetof(MimePaths, cache), "XDG_CACHE_HOME", ".cache"}};
    for (size_t i = 0; i < MIME_ARRAY_COUNT(dirs); i++) {
        char legacy[MIME_PATH_MAX];
        xdg_dir(legacy, sizeof(legacy), dirs[i].env, dirs[i].fallback, LEGACY_NAME);
        if (mime_dir_exists(legacy))
            move_legacy(legacy, (const char *)paths + dirs[i].offset, dirs[i].offset == offsetof(MimePaths, data));
    }
    return true;
}

bool mime_paths_ensure(const MimePaths *paths)
{
    if (!migrate_legacy(paths, true))
        return false;
    const char *dirs[] = {paths->config, paths->data, paths->state, paths->cache};
    for (size_t i = 0; i < MIME_ARRAY_COUNT(dirs); i++) {
        if (!mime_mkdir_p(dirs[i], 0755)) {
            mime_error("cannot create %s: %s", dirs[i], strerror(errno));
            return false;
        }
    }
    if (!mime_mkdir_p(paths->runtime, 0700)) {
        mime_error("cannot create %s: %s", paths->runtime, strerror(errno));
        return false;
    }
    return true;
}

/* the rest of path below root, or null when it is not below it. */
static const char *below(const char *path, const char *root)
{
    size_t n = strlen(root);
    return n && !strncmp(path, root, n) && (path[n] == '/' || !path[n]) ? path + n : nullptr;
}

void mime_paths_to_guest(const MimePaths *paths, const char *host, char *out, size_t size)
{
    const char *rest = below(host, paths->drive_c);
    char drive;
    /* the callers resolve links in what they map, so a drive_c that is a link is also known by its target. */
    if (!rest) {
        char *target = realpath(paths->drive_c, nullptr);
        if (target) {
            rest = below(host, target);
            free(target);
        }
    }
    if (rest) {
        drive = 'C';
    } else {
        drive = 'Z';
        rest = host;
        MimeHostDrive *drives = mime_xcalloc(MIME_FS_MAX_DRIVES, sizeof(*drives));
        size_t count = mime_drives_scan(paths, false, drives, MIME_FS_MAX_DRIVES), best = 0;
        for (size_t i = 0; i < count; i++) {
            size_t n = strlen(drives[i].root);
            if (n > best && !strncmp(host, drives[i].root, n) && (host[n] == '/' || !host[n])) {
                best = n;
                drive = drives[i].letter;
                rest = host + n;
            }
        }
        free(drives);
    }
    size_t n = (size_t)snprintf(out, size, "%c:", drive);
    if (!*rest)
        rest = "/";
    for (const char *p = rest; *p && n + 1 < size; p++)
        out[n++] = *p == '/' ? '\\' : *p;
    out[n] = 0;
}

bool mime_paths_to_host(const MimePaths *paths, const char *guest, char *out, size_t size)
{
    char root[MIME_PATH_MAX];
    if (!guest[0] || guest[1] != ':' || !mime_paths_drive_root(paths, guest[0], root, sizeof(root)))
        return false;
    /* resolves dot components after the drive while keeping the path below its root. */
    char copy[MIME_PATH_MAX * 2];
    mime_strlcpy(copy, guest + 2, sizeof(copy));
    char *components[256];
    int depth = 0;
    char *save = nullptr;
    for (char *p = copy; *p; p++)
        if (*p == '\\')
            *p = '/';
    for (char *c = strtok_r(copy, "/", &save); c; c = strtok_r(nullptr, "/", &save)) {
        if (!strcmp(c, ".") || !*c)
            continue;
        if (!strcmp(c, "..")) {
            if (depth)
                depth--;
            continue;
        }
        if (depth == 256)
            return false;
        components[depth++] = c;
    }
    size_t n = (size_t)snprintf(out, size, "%s", root);
    if (n >= size)
        return false;
    for (int i = 0; i < depth; i++) {
        int w = snprintf(out + n, size - n, "/%s", components[i]);
        if (w < 0 || (size_t)w >= size - n)
            return false;
        n += (size_t)w;
    }
    if (!depth && n + 2 <= size) {
        out[n++] = '/';
        out[n] = 0;
    }
    return n < size;
}
