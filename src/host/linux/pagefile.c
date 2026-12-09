#include "../pagefile.h"
#include "../invoker.h"
#include "../vmm/vmm.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/swap.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* linux swaps on a file at the size it had, so the page file grows by more files beside the first. */
#define MAX_FILES 8
#define MIN_SIZE (256ull << 20)
#define DISK_LEFT_MIN (4ull << 30)
#define RESTART_GRACE_S 5
#define POLL_NS 250000000ull
#define RETRY_NS 10000000000ull

/* the header mkswap writes, version 1, in the first page. */
typedef struct SwapHeader {
    uint8_t boot[1024];
    uint32_t version, last_page, bad_pages;
    uint8_t uuid[16];
    char label[16];
} SwapHeader;

typedef struct Meminfo {
    uint64_t total, avail, swap_total, swap_free;
} Meminfo;

typedef struct PageFiles {
    int dir;
    unsigned count;
    int fd[MAX_FILES];
    char name[MAX_FILES][24];
    uint64_t size, limit, retry_ns;
} PageFiles;

static bool read_meminfo(Meminfo *m)
{
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f)
        return false;
    char line[128];
    unsigned long long v;
    *m = (Meminfo){};
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "MemTotal: %llu kB", &v) == 1)
            m->total = (uint64_t)v << 10;
        else if (sscanf(line, "MemAvailable: %llu kB", &v) == 1)
            m->avail = (uint64_t)v << 10;
        else if (sscanf(line, "SwapTotal: %llu kB", &v) == 1)
            m->swap_total = (uint64_t)v << 10;
        else if (sscanf(line, "SwapFree: %llu kB", &v) == 1)
            m->swap_free = (uint64_t)v << 10;
    }
    fclose(f);
    return m->total != 0;
}

static void file_name(unsigned index, char *out, size_t size)
{
    if (index)
        snprintf(out, size, "pagefile%u.sys", index);
    else
        snprintf(out, size, "pagefile.sys");
}

/* windows starts a page file it manages at an eighth of the memory, at most 32 GiB. */
static uint64_t initial_size(uint64_t ram) { return MIME_MIN(ram / 8, 32ull << 30); }

/* and grows it up to 3 times the memory or 4 GiB, no more than an eighth of its volume. */
static uint64_t maximum_size(int dir, uint64_t ram)
{
    struct statvfs fs;
    if (fstatvfs(dir, &fs) != 0)
        return 0;
    return MIME_MIN(MIME_MAX(3 * ram, 4ull << 30), (uint64_t)fs.f_blocks * fs.f_frsize / 8);
}

static uint64_t disk_room(int dir)
{
    struct statvfs fs;
    if (fstatvfs(dir, &fs) != 0)
        return 0;
    uint64_t free = (uint64_t)fs.f_bavail * fs.f_frsize;
    return free > DISK_LEFT_MIN ? free - DISK_LEFT_MIN : 0;
}

/* the machine's files belong to the user, so a first start makes them as the user. */
static bool ensure_paths(const MimePaths *paths)
{
    if (mime_dir_exists(paths->data))
        return true;
    pid_t pid = fork();
    if (pid == 0)
        _exit(mime_invoker_drop() && mime_paths_ensure(paths) ? 0 : 1);
    int status = 0;
    return pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status);
}

static void fd_path(int fd, char *out, size_t size) { snprintf(out, size, "/proc/self/fd/%d", fd); }

/* a file of root alone, linked once: what the user's directory may hold under the name is never trusted. */
static bool ours(int fd)
{
    struct stat st;
    return fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == 0 && st.st_nlink == 1 &&
           !(st.st_mode & (S_IRWXG | S_IRWXO));
}

static bool still_named(int dir, const char *name, int fd)
{
    struct stat a, b;
    return fstat(fd, &a) == 0 && fstatat(dir, name, &b, AT_SYMLINK_NOFOLLOW) == 0 && a.st_dev == b.st_dev &&
           a.st_ino == b.st_ino;
}

static void remove_file(int dir, const char *name, int fd)
{
    if (still_named(dir, name, fd))
        unlinkat(dir, name, 0);
}

/* a page file still holding pages the host cannot take back stays, and a later start takes it away. */
static void drop_file(int dir, const char *name, int fd)
{
    char path[64];
    fd_path(fd, path, sizeof(path));
    if (swapoff(path) == 0 || errno == EINVAL)
        remove_file(dir, name, fd);
}

static int create_file(int dir, const char *name, uint64_t size)
{
    int fd = openat(dir, name, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    /* btrfs swaps only to a file it does not copy on write, which must be set while the file is empty. */
    int flags = 0;
    if (ioctl(fd, FS_IOC_GETFLAGS, &flags) == 0) {
        flags |= FS_NOCOW_FL;
        ioctl(fd, FS_IOC_SETFLAGS, &flags);
    }
    long page = sysconf(_SC_PAGESIZE);
    SwapHeader header = {.version = 1, .last_page = (uint32_t)(size / (uint64_t)page - 1)};
    memcpy(header.label, "mime", 4);
    uint8_t *first = calloc(1, (size_t)page);
    bool made = first && fallocate(fd, 0, 0, (off_t)size) == 0 && getrandom(header.uuid, sizeof(header.uuid), 0) > 0;
    if (made) {
        memcpy(first, &header, sizeof(header));
        memcpy(first + page - 10, "SWAPSPACE2", 10);
        made = pwrite(fd, first, (size_t)page, 0) == page && fsync(fd) == 0;
    }
    if (made) {
        char path[64];
        fd_path(fd, path, sizeof(path));
        made = swapon(path, 0) == 0;
    }
    free(first);
    if (!made) {
        int err = errno;
        remove_file(dir, name, fd);
        close(fd);
        errno = err;
        return -1;
    }
    return fd;
}

/* one more file of up to size bytes, swapped on. ENOSPC when the disk keeps no room for it. */
static bool add_file(PageFiles *p, uint64_t size)
{
    size = MIME_ALIGN_DOWN(MIME_MIN(size, disk_room(p->dir)), 1ull << 20);
    if (size < MIN_SIZE || p->count == MAX_FILES) {
        errno = ENOSPC;
        return false;
    }
    for (unsigned i = 0; i < MAX_FILES; i++) {
        char name[sizeof(p->name[0])];
        file_name(i, name, sizeof(name));
        int fd = create_file(p->dir, name, size);
        if (fd < 0 && errno == EEXIST)
            continue;
        if (fd < 0)
            return false;
        p->fd[p->count] = fd;
        memcpy(p->name[p->count++], name, sizeof(name));
        p->size += size;
        return true;
    }
    errno = ENOSPC;
    return false;
}

/* the files a process killed before it took them away left behind. */
static void drop_stale(int dir)
{
    for (unsigned i = 0; i < MAX_FILES; i++) {
        char name[24];
        file_name(i, name, sizeof(name));
        int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0)
            continue;
        if (ours(fd))
            drop_file(dir, name, fd);
        close(fd);
    }
}

/*
 * windows grows its page file once the commit charge passes 90% of the commit limit. the machine's commit limit is
 * what its grants count: the host's memory past the desktop's floor and half of the swap.
 */
static void grow(PageFiles *p)
{
    Meminfo m;
    uint64_t now = mime_now_ns();
    if (now < p->retry_ns || p->size >= p->limit || !read_meminfo(&m))
        return;
    uint64_t floor = mime_memory_floor(m.total);
    uint64_t limit = m.total + m.swap_total / 2, room = m.avail + m.swap_free / 2;
    if (limit <= floor || room >= floor + (limit - floor) / 10)
        return;
    uint64_t step = MIME_MAX(p->size, initial_size(m.total));
    if (!add_file(p, MIME_MIN(step, p->limit - p->size)))
        p->retry_ns = now + RETRY_NS;
}

/* a machine runs while its lock is held. the lock file is not made here, root would own it. */
static bool machine_running(const MimePaths *paths)
{
    int fd = open(paths->lockfile, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return false;
    bool running = flock(fd, LOCK_SH | LOCK_NB) != 0 && errno == EWOULDBLOCK;
    close(fd);
    return running;
}

/* the process left behind: once told the machine runs, it grows the page file while it does, then takes it away. */
[[noreturn]] static void keeper(const MimePaths *paths, PageFiles *p, int control)
{
    setsid();
    /* whoever reads the output of mime up waits for it to close. */
    int null = open("/dev/null", O_RDWR | O_CLOEXEC);
    for (int i = 0; null >= 0 && i < 3; i++)
        dup2(null, i);
    char started = 0;
    /* mime up restarts a machine of another build, so a machine back within a moment keeps the files. */
    for (bool wait = read(control, &started, 1) == 1 && started; wait; wait = machine_running(paths)) {
        while (machine_running(paths)) {
            grow(p);
            nanosleep(&(struct timespec){.tv_nsec = POLL_NS}, nullptr);
        }
        sleep(RESTART_GRACE_S);
    }
    for (unsigned i = 0; i < p->count; i++)
        drop_file(p->dir, p->name[i], p->fd[i]);
    _exit(0);
}

int mime_pagefile_prepare(const MimePaths *paths)
{
    if (geteuid() != 0 || !ensure_paths(paths))
        return -1;
    int dir = open(paths->data, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0)
        return -1;
    /*
     * the process that keeps the files holds the directory's lock. while its machine runs it goes on with the next
     * one, after it the files are on their way out.
     */
    if (flock(dir, LOCK_EX | LOCK_NB) != 0) {
        if (machine_running(paths)) {
            close(dir);
            return -1;
        }
        while (flock(dir, LOCK_EX) != 0 && errno == EINTR)
            ;
    }
    drop_stale(dir);
    Meminfo m;
    if (!read_meminfo(&m)) {
        close(dir);
        return -1;
    }
    PageFiles p = {.dir = dir, .limit = maximum_size(dir, m.total)};
    /* the host's own swap counts as a page file already there. */
    uint64_t want = initial_size(m.total);
    want = want > m.swap_total ? want - m.swap_total : 0;
    if (want >= MIN_SIZE && !add_file(&p, MIME_MIN(want, p.limit))) {
        if (errno == ENOSPC)
            mime_warn("the disk of %s has no room for a page file, the machine's memory stops at the host's",
                      paths->data);
        else
            mime_warn("cannot make a page file in %s: %s", paths->data, strerror(errno));
    }
    int control[2] = {-1, -1};
    pid_t pid = pipe2(control, O_CLOEXEC) == 0 ? fork() : -1;
    if (pid == 0) {
        close(control[1]);
        keeper(paths, &p, control[0]);
    }
    if (pid < 0)
        for (unsigned i = 0; i < p.count; i++)
            drop_file(dir, p.name[i], p.fd[i]);
    for (unsigned i = 0; i < p.count; i++)
        close(p.fd[i]);
    close(dir);
    if (control[0] >= 0)
        close(control[0]);
    if (pid < 0) {
        if (control[1] >= 0)
            close(control[1]);
        return -1;
    }
    return control[1];
}

void mime_pagefile_release(int fd, bool started)
{
    if (fd < 0)
        return;
    char byte = started;
    if (write(fd, &byte, 1) != 1)
        mime_warn("the page file's keeper did not hear the machine started: %s", strerror(errno));
    close(fd);
}
