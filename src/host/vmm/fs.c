/* host filesystem device. guest volumes map to host directories; mimefs forwards IRPs here. */
#include "vmm.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#ifdef __APPLE__
#include <sys/mount.h>
#else
#include <sys/vfs.h>
#endif
#ifdef __linux__
#include <linux/fiemap.h>
#include <linux/openat2.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#ifndef FS_IOC_FIEMAP
#define FS_IOC_FIEMAP _IOWR('f', 11, struct fiemap)
#endif
#endif
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#define FILE_SUPERSEDED 0
#define FILE_OPENED 1
#define FILE_CREATED 2
#define FILE_OVERWRITTEN 3

#define FILE_ATTRIBUTE_READONLY 0x01
#define FILE_ATTRIBUTE_HIDDEN 0x02
#define FILE_ATTRIBUTE_SYSTEM 0x04
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define FILE_ATTRIBUTE_REPARSE_POINT 0x400
#define FILE_ATTRIBUTE_ARCHIVE 0x20

static uint64_t errno_status(int err)
{
    switch (err) {
    case ENOENT: return MIME_HC_STATUS_NOT_FOUND;
    case EACCES:
    case EPERM:
    case EROFS: return MIME_HC_STATUS_ACCESS_DENIED;
    case EEXIST: return MIME_HC_STATUS_EXISTS;
    case ENOTDIR: return MIME_HC_STATUS_NOT_DIRECTORY;
    case EISDIR: return MIME_HC_STATUS_IS_DIRECTORY;
    case ENOMEM: return MIME_HC_STATUS_NO_MEMORY;
    case ENOTEMPTY: return MIME_HC_STATUS_NOT_EMPTY;
    default: return MIME_HC_STATUS_IO_ERROR;
    }
}

uint64_t mime_fs_status_of(int err)
{
    return errno_status(err);
}

/* the data and size of a file are enough, but a directory has only metadata. */
static uint64_t flush_fd(int fd, bool directory)
{
    int result;
    do {
#ifdef __linux__
        result = directory ? fsync(fd) : fdatasync(fd);
#else
        result = fsync(fd);
#endif
    } while (result != 0 && errno == EINTR);
    return result == 0 ? MIME_HC_STATUS_OK : errno_status(errno);
}

static uint64_t flush_parent(const char *path)
{
    char parent[MIME_PATH_MAX];
    mime_strlcpy(parent, path, sizeof(parent));
    char *slash = strrchr(parent, '/');
    if (!slash)
        return MIME_HC_STATUS_INVALID;
    if (slash == parent)
        slash++;
    *slash = 0;
    int fd = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return errno_status(errno);
    uint64_t status = flush_fd(fd, true);
    close(fd);
    return status;
}

/*
 * avoid access-time updates, which can wait for journal commits during reads and directory scans. one
 * database flush stalled Helium startup file calls for 4 to 16 ms. only the file owner can use this flag;
 * other callers fall back to plain open.
 */
static int open_quiet(const char *path, int flags, mode_t mode)
{
#ifdef O_NOATIME
    int fd = open(path, flags | O_NOATIME, mode);
    if (fd >= 0 || errno != EPERM)
        return fd;
#endif
    return open(path, flags, mode);
}

static DIR *opendir_quiet(const char *path)
{
    int fd = open_quiet(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    DIR *dir = fd < 0 ? nullptr : fdopendir(fd);
    if (fd >= 0 && !dir)
        close(fd);
    return dir;
}

static struct timespec filetime_to_ts(uint64_t filetime)
{
    uint64_t ticks = filetime;
    /* a time before 1970 is the start of it. */
    if (ticks < 11644473600ull * 10000000ull)
        ticks = 11644473600ull * 10000000ull;
    ticks -= 11644473600ull * 10000000ull;
    return (struct timespec){.tv_sec = (time_t)(ticks / 10000000ull), .tv_nsec = (long)(ticks % 10000000ull) * 100};
}

/* names windows keeps both hidden and system, which no unix file mode says. */
static bool system_name(const char *path, const char *name)
{
    static const char *const names[] = {"$Recycle.Bin", "System Volume Information", "Documents and Settings",
                                        "pagefile.sys", "hiberfil.sys", "swapfile.sys", "DumpStack.log.tmp",
                                        "Application Data", "Local Settings", "My Documents", "My Music",
                                        "My Pictures", "My Videos", "NetHood", "PrintHood", "Recent", "SendTo",
                                        "Templates", "Start Menu", "Cookies", "All Users", "Default User", "Default"};
    static const char config[] = "Windows/System32/config";
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (!strcasecmp(name, names[i]))
            return true;
    /* the hive folder is hidden too, and only that one is called config. */
    size_t length = strlen(path), tail = sizeof(config) - 1;
    return length > tail && !strcasecmp(path + length - tail, config);
}

static void fill_info(const MimeFsStat *s, const char *path, int fd, const char *name, MimeFsInfo *info)
{
    const struct stat *st = &s->st;
    memset(info, 0, sizeof(*info));
    bool dir = S_ISDIR(st->st_mode);
    MimeFsTimes times;
    mime_fs_times(path, fd, s, &times);
    info->size = dir ? 0 : (uint64_t)st->st_size;
    info->allocation_size = dir ? 0 : (uint64_t)st->st_blocks * 512;
    info->creation_time = times.creation;
    info->access_time = times.access;
    info->write_time = times.write;
    info->change_time = times.change;
    uint64_t raw_ino = (uint64_t)st->st_ino;
    uint64_t fid_mix =
      (raw_ino ^ ((uint64_t)st->st_dev * 0xBF58476D1CE4E5B9ull)) *
      0x9E3779B97F4A7C15ull;
    uint64_t fid_seq = ((fid_mix >> 48) ^ (fid_mix >> 32)) & 0xFFFFull;
    if (!fid_seq) {
      fid_seq = 1;
    }
    info->file_id = (fid_seq << 48) | (raw_ino & 0x0000FFFFFFFFFFFFull);
    /* a directory is one name on ntfs, where the host counts the entries that point back to it. */
    info->links = dir ? 1 : (uint32_t)st->st_nlink;
    uint32_t attrs = dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
    if (S_ISLNK(st->st_mode)) {
        /* a link has no data of its own, and the permissions of a host link are not its own to give. */
        bool linked_dir = false;
        uint32_t tag = MIME_REPARSE_TAG_SYMLINK;
        mime_fs_link_kind(path, &tag, &linked_dir);
        info->size = info->allocation_size = 0;
        info->links = 1;
        info->reparse_tag = tag;
        attrs = FILE_ATTRIBUTE_REPARSE_POINT | (linked_dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE);
    } else if (!(st->st_mode & S_IWUSR)) {
        attrs |= FILE_ATTRIBUTE_READONLY;
    }
    /* what the guest set stands, and with it a file is archived only when the guest said so. */
    if (times.has_attributes && !S_ISLNK(st->st_mode))
        attrs = (attrs & ~(uint32_t)FILE_ATTRIBUTE_ARCHIVE) | (times.attributes & (dir ? ~0u : ~(uint32_t)FILE_ATTRIBUTE_READONLY));
    if (name && name[0] == '.' && strcmp(name, ".") != 0 && strcmp(name, "..") != 0)
        attrs |= FILE_ATTRIBUTE_HIDDEN;
    if (name && system_name(path, name))
        attrs |= FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
    info->attributes = attrs;
}

/*
 * resolve missing path components case-insensitively below the volume root. the first component with no
 * matching directory entry stays as written for creation.
 */
static void match_case(char *path, size_t root_length)
{
    struct stat st;
    if (lstat(path, &st) == 0)
        return;
    char *component = path + root_length;
    while (*component == '/')
        component++;
    while (*component) {
        char *end = strchr(component, '/');
        if (end)
            *end = 0;
        bool found = lstat(path, &st) == 0;
        if (!found) {
            char *dir_end = component - 1;
            *dir_end = 0;
            const char *dir_path = dir_end == path ? "/" : path;
            char spelling[256];
            bool known;
            found = strlen(component) < sizeof(spelling) && mime_dir_spelling(dir_path, component, spelling, &known);
            if (found) {
                memcpy(component, spelling, strlen(component));
            } else if (!known || strlen(component) >= sizeof(spelling)) {
                DIR *dir = opendir_quiet(dir_path);
                struct dirent *e;
                while (dir && (e = readdir(dir))) {
                    if (strlen(e->d_name) == strlen(component) && mime_names_same(e->d_name, component)) {
                        memcpy(component, e->d_name, strlen(component));
                        found = true;
                        break;
                    }
                }
                if (dir)
                    closedir(dir);
            }
            *dir_end = '/';
        }
        if (end)
            *end = '/';
        if (!found || !end)
            return;
        component = end + 1;
    }
}

void mime_fs_match_case(char *path, size_t root_length)
{
    match_case(path, root_length);
}

static bool build_host_path(MimeVm *vm, uint32_t volume, const uint16_t *path,
                            uint32_t chars, char *out, size_t out_size,
                            size_t *root_len_out, int *depth_out,
                            int *prefix_comps_out, bool *is_profile_out)
{
  char root[MIME_PATH_MAX];
  if (!mime_fs_volume_root(vm, volume, root, sizeof(root)))
    return false;
  if (prefix_comps_out)
    *prefix_comps_out = 0;
  if (is_profile_out)
    *is_profile_out = false;

  char utf8[MIME_PATH_MAX * 2];
  mime_utf16_to_utf8(utf8, sizeof(utf8), path, chars);

  char *components[256];
  int depth = 0;
  char *save = nullptr;
  for (char *p = utf8; *p; p++) {
    if (*p == '\\')
      *p = '/';
  }
  for (char *tok = strtok_r(utf8, "/", &save); tok;
       tok = strtok_r(nullptr, "/", &save)) {
    if (strcmp(tok, ".") == 0)
      continue;
    if (strcmp(tok, "..") == 0) {
      if (depth > 0)
        depth--;
      continue;
    }
    if (depth == 256)
      return false;
    components[depth++] = tok;
  }

  int start = 0;
  char home_leaf[256];
  if (volume == MIME_FS_VOLUME_SYSTEM && depth >= 2 &&
      !strcasecmp(components[0], "Users") && vm->boot->user_name[0] &&
      !strcasecmp(components[1], vm->boot->user_name) && vm->paths->home[0]) {
    if (depth == 2) {
      if (is_profile_out)
        *is_profile_out = true;
    }
    else if (!mime_paths_is_win_private(components[2])) {
      bool redirected = false;
      for (size_t i = 0; i < MIME_XDG_DIR_COUNT; i++) {
        const char *wname = mime_xdg_win_name(i);
        const char *xdg = vm->paths->xdg_dirs[i];
        if (wname && !strcasecmp(components[2], wname) && xdg[0] &&
            mime_dir_exists(xdg)) {
          mime_strlcpy(root, xdg, sizeof(root));
          start = 3;
          if (prefix_comps_out)
            *prefix_comps_out = 3;
          redirected = true;
          break;
        }
      }
      if (!redirected) {
        char probe[MIME_PATH_MAX];
        mime_path_join(probe, sizeof(probe), vm->paths->home, components[2]);
        struct stat st;
        if (lstat(probe, &st) == 0) {
          mime_strlcpy(root, vm->paths->home, sizeof(root));
          start = 2;
          if (prefix_comps_out)
            *prefix_comps_out = 2;
        }
        else if (mime_fs_find_entry(vm->paths->home, components[2], home_leaf,
                                    sizeof(home_leaf))) {
          mime_strlcpy(root, vm->paths->home, sizeof(root));
          components[2] = home_leaf;
          start = 2;
          if (prefix_comps_out)
            *prefix_comps_out = 2;
        }
      }
    }
  }

  size_t root_len = strlen(root);
  size_t n = (size_t)snprintf(out, out_size, "%s", root);
  for (int i = start; i < depth; i++) {
    n += (size_t)snprintf(out + n, n < out_size ? out_size - n : 0, "/%s",
                          components[i]);
    if (n >= out_size)
      return false;
  }
  if (n == 0)
    snprintf(out, out_size, "/");
  if (root_len_out)
    *root_len_out = root_len;
  if (depth_out)
    *depth_out = depth - start;
  return true;
}

static void sd_memory_forget(const struct stat *st);

static bool is_legacy_journal_name(const char *rel)
{
  return !strcasecmp(rel, "/Windows/System32/config/registry.journal") ||
         !strcasecmp(rel, "/Windows/System32/config/registry.journal.new");
}

static bool is_legacy_journal_path(MimeVm *vm, const char *path)
{
  size_t n = strlen(vm->paths->drive_c);
  if (!n || strncmp(path, vm->paths->drive_c, n) != 0)
    return false;
  return is_legacy_journal_name(path + n);
}

static bool is_private_registry(MimeVm *vm, const char *path)
{
  if (is_legacy_journal_path(vm, path))
    return true;
  size_t sn = strlen(vm->paths->state);
  if (!sn || strncmp(path, vm->paths->state, sn) != 0)
    return false;
  const char *name = path + sn;
  return !strcasecmp(name, "/registry.journal") ||
         !strcasecmp(name, "/registry.journal.new");
}

static void migrate_legacy_journal(MimeVm *vm, const char *state_path)
{
  struct stat st;
  if (lstat(state_path, &st) == 0) {
    char stale[MIME_PATH_MAX];
    snprintf(stale, sizeof(stale),
             "%s/Windows/System32/config/registry.journal",
             vm->paths->drive_c);
    match_case(stale, strlen(vm->paths->drive_c));
    unlink(stale);
    snprintf(stale, sizeof(stale),
             "%s/Windows/System32/config/registry.journal.new",
             vm->paths->drive_c);
    match_case(stale, strlen(vm->paths->drive_c));
    unlink(stale);
    return;
  }
  char legacy[MIME_PATH_MAX];
  snprintf(legacy, sizeof(legacy),
           "%s/Windows/System32/config/registry.journal",
           vm->paths->drive_c);
  match_case(legacy, strlen(vm->paths->drive_c));
  if (lstat(legacy, &st) != 0 || !S_ISREG(st.st_mode))
    return;
  if (rename(legacy, state_path) == 0)
    return;
  int src = open(legacy, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (src < 0)
    return;
  char tmp[MIME_PATH_MAX];
  snprintf(tmp, sizeof(tmp), "%s/registry.journal.mig", vm->paths->state);
  int dst = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC,
                 0600);
  if (dst < 0) {
    close(src);
    return;
  }
  bool ok = true;
  char buf[16384];
  ssize_t r;
  while ((r = read(src, buf, sizeof(buf))) > 0) {
    ssize_t off = 0;
    while (off < r) {
      ssize_t w = write(dst, buf + off, (size_t)(r - off));
      if (w <= 0) {
        ok = false;
        break;
      }
      off += w;
    }
    if (!ok)
      break;
  }
  if (r < 0 || fsync(dst) != 0)
    ok = false;
  close(dst);
  close(src);
  if (ok && rename(tmp, state_path) == 0)
    unlink(legacy);
  else
    unlink(tmp);
}

static bool redirect_private_registry(MimeVm *vm, uint32_t volume, char *path,
                                      size_t size, size_t *root_len, int *depth)
{
  if (volume != MIME_FS_VOLUME_SYSTEM || !vm->paths->state[0])
    return false;
  size_t n = strlen(vm->paths->drive_c);
  if (!n || strncmp(path, vm->paths->drive_c, n) != 0)
    return false;
  const char *rel = path + n;
  bool is_main = !strcasecmp(rel, "/Windows/System32/config/registry.journal");
  bool is_new =
    !strcasecmp(rel, "/Windows/System32/config/registry.journal.new");
  if (!is_main && !is_new)
    return false;
  char moved[MIME_PATH_MAX];
  snprintf(moved, sizeof(moved), "%s/%s", vm->paths->state,
           is_main ? "registry.journal" : "registry.journal.new");
  if (is_main)
    migrate_legacy_journal(vm, moved);
  mime_strlcpy(path, moved, size);
  *root_len = strlen(vm->paths->state);
  *depth = 1;
  return true;
}

/*
 * Linux file windows use a separate lock: mapping changes can wait a millisecond for all vCPUs, and must not
 * block other file calls. macOS fills windows on demand under the file lock.
 */
#ifdef __linux__
#define WINDOW_LOCK(vm) (&(vm)->window_lock)
#else
#define WINDOW_LOCK(vm) (&(vm)->fs_lock)
#endif

/*
 * vm->fs_lock protects handle lookup and updates, and windows. release it for slow host operations: a 13 ms
 * flush must not block unrelated guest requests. each handle has one active guest request and closes after its
 * final request.
 */
static MimeFsHandle *get_handle(MimeVm *vm, uint64_t h)
{
    MimeFsHandle *fh = nullptr;
    pthread_mutex_lock(&vm->fs_lock);
    if (h && h <= vm->fs_handle_slots)
        fh = *mime_fs_handle_slot(vm, (uint32_t)(h - 1));
    pthread_mutex_unlock(&vm->fs_lock);
    return fh;
}

/* a free slot after the last one taken, or a new chunk of them. 0 when a million files are open. */
static uint64_t alloc_handle(MimeVm *vm, MimeFsHandle *fh)
{
    uint64_t h = 0;
    pthread_mutex_lock(&vm->fs_lock);
    for (uint32_t n = 0; n < vm->fs_handle_slots; n++) {
        uint32_t i = (vm->fs_handle_next + n) % vm->fs_handle_slots;
        MimeFsHandle **slot = mime_fs_handle_slot(vm, i);
        if (!*slot) {
            *slot = fh;
            h = i + 1;
            break;
        }
    }
    if (!h && vm->fs_handle_slots < MIME_VMM_FS_CHUNK * MIME_VMM_FS_CHUNKS) {
        MimeFsHandle **chunk = calloc(MIME_VMM_FS_CHUNK, sizeof(*chunk));
        if (chunk) {
            vm->fs_handles[vm->fs_handle_slots / MIME_VMM_FS_CHUNK] = chunk;
            chunk[0] = fh;
            h = vm->fs_handle_slots + 1;
            vm->fs_handle_slots += MIME_VMM_FS_CHUNK;
        }
    }
    if (h)
        vm->fs_handle_next = (uint32_t)(h % vm->fs_handle_slots);
    pthread_mutex_unlock(&vm->fs_lock);
    return h;
}

static void free_handle(MimeVm *vm, uint64_t h)
{
    MimeFsHandle *fh = nullptr;
    pthread_mutex_lock(&vm->fs_lock);
    if (h && h <= vm->fs_handle_slots) {
        MimeFsHandle **slot = mime_fs_handle_slot(vm, (uint32_t)(h - 1));
        fh = *slot;
        *slot = nullptr;
    }
    pthread_mutex_unlock(&vm->fs_lock);
    if (!fh)
        return;
    if (fh->fd >= 0)
        close(fh->fd);
    if (fh->append_tried && fh->append_fd >= 0)
        close(fh->append_fd);
    if (fh->delete_on_close && fh->host_path) {
        MimeFsStat gone;
        MimeFsTimes times = {};
        bool known = (fh->is_link ? mime_fs_lstat(fh->host_path, &gone) : mime_fs_stat(fh->host_path, &gone)) == 0;
        if (known) {
            mime_fs_times(fh->host_path, -1, &gone, &times);
            sd_memory_forget(&gone.st);
        }
        mime_fswatch_self(fh->host_path, MIME_FSWATCH_REMOVE);
        if (fh->is_dir ? rmdir(fh->host_path) != 0 : unlink(fh->host_path) != 0) {
            mime_fswatch_self(fh->host_path, MIME_FSWATCH_UNDO_REMOVE);
        } else if (known) {
            mime_fs_tunnel_add(fh->host_path, times.creation);
            if (gone.st.st_nlink <= 1)
                mime_fs_times_forget(&gone.st);
        }
    }
    while (fh->old_paths) {
        MimeFsOldPath *old = fh->old_paths;
        fh->old_paths = old->next;
        free(old->path);
        free(old);
    }
    free(fh->host_path);
    free(fh->dir_entries);
    free(fh);
}

void mime_fs_handle_moved(MimeFsHandle *fh, const char *path)
{
  MimeFsOldPath *old = mime_xcalloc(1, sizeof(*old));

  old->path = fh->host_path;
  old->next = fh->old_paths;
  fh->old_paths = old;
  __atomic_store_n(&fh->host_path, mime_xstrdup(path), __ATOMIC_RELEASE);
}

/* windows refuses to mark a directory that still has entries for deletion. */
static bool is_internal_temp(const char *name)
{
  return strncmp(name, ".wintmp-", 8) == 0 ||
         strncmp(name, ".mimelink-", 10) == 0;
}

static bool dir_empty(const char *path)
{
  DIR *d = opendir(path);
  if (!d)
    return true;
  struct dirent *e;
  bool empty = true;
  while (empty && (e = readdir(d))) {
    empty = !strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") ||
            is_internal_temp(e->d_name);
  }
  closedir(d);
  return empty;
}

/*
 * a write through a handle that keeps a time leaves it as it was. the host moved the write time, and with it the
 * change time, so those are put back, or the change time is made now where only the write time was kept.
 */
static void times_after_write(MimeFsHandle *fh, const MimeFsStat *before, const MimeFsTimes *kept)
{
    if (fh->frozen & MIME_FS_TIME_WRITE) {
        struct timespec times[2] = {{.tv_nsec = UTIME_OMIT}, before->st.st_mtim};
        futimens(fh->fd, times);
    }
    if (fh->frozen & MIME_FS_TIME_CHANGE) {
        uint64_t change = kept->change;
        mime_fs_times_set(fh->host_path, fh->fd, nullptr, &change);
    } else if (fh->frozen & MIME_FS_TIME_WRITE) {
        mime_fs_times_changed(fh->host_path, fh->fd);
    }
}

/*
 * sets the times and the read only attribute of an open file the way NTFS does. a time that is set stops this
 * handle from updating it with its own writes, and so does a time given as -1 until it is given as -2. a change
 * to the file is a change time of now, unless the handle keeps that or the caller gave one.
 */
static uint64_t fs_set_basic(MimeVm *vm, MimeFsHandle *fh, uint64_t pa)
{
    const MimeFsBasic *basic = mime_vm_phys(vm, pa, sizeof(*basic));
    if (!basic || fh->fd < 0)
        return MIME_HC_STATUS_INVALID;
    MimeFsBasic b = *basic;
    if (fh->is_link) {
        /* a link keeps the times of the host's link and no attributes of its own. */
        struct timespec times[2] = {{.tv_nsec = UTIME_OMIT}, {.tv_nsec = UTIME_OMIT}};
        if (b.mask & MIME_FS_BASIC_ACCESS)
            times[0] = filetime_to_ts(b.access_time);
        if (b.mask & MIME_FS_BASIC_WRITE)
            times[1] = filetime_to_ts(b.write_time);
        if ((b.mask & (MIME_FS_BASIC_ACCESS | MIME_FS_BASIC_WRITE)) &&
            utimensat(AT_FDCWD, fh->host_path, times, AT_SYMLINK_NOFOLLOW) != 0)
            return errno_status(errno);
        return MIME_HC_STATUS_OK;
    }
    bool change_kept = (fh->frozen & MIME_FS_TIME_CHANGE) || (b.freeze & MIME_FS_TIME_CHANGE);
    bool changed = false;
    if (b.mask & MIME_FS_BASIC_TOUCH) {
        if (!fh->no_access_update)
            mime_fs_touch_access(fh, false);
        b.mask &= ~(uint32_t)MIME_FS_BASIC_TOUCH;
        if (!b.mask && !b.freeze && !b.thaw)
            return MIME_HC_STATUS_OK;
    }
    if (b.mask & (MIME_FS_BASIC_ACCESS | MIME_FS_BASIC_WRITE)) {
        struct timespec times[2] = {{.tv_nsec = UTIME_OMIT}, {.tv_nsec = UTIME_OMIT}};
        if (b.mask & MIME_FS_BASIC_ACCESS)
            times[0] = filetime_to_ts(b.access_time);
        if (b.mask & MIME_FS_BASIC_WRITE)
            times[1] = filetime_to_ts(b.write_time);
        if (futimens(fh->fd, times) != 0)
            return errno_status(errno);
        changed = true;
    }
    /* a directory without write permission cannot have files made in it, which is not what read only means for it. */
    if ((b.mask & MIME_FS_BASIC_READONLY) && !fh->is_dir) {
        struct stat st;
        if (fstat(fh->fd, &st) != 0)
            return errno_status(errno);
        mode_t mode = st.st_mode & 07777;
        if (b.attributes & FILE_ATTRIBUTE_READONLY)
            mode &= ~(mode_t)(S_IWUSR | S_IWGRP | S_IWOTH);
        else
            mode |= S_IWUSR;
        if (mode != (st.st_mode & 07777)) {
            if (fchmod(fh->fd, mode) != 0)
                return errno_status(errno);
            changed = true;
        }
    }
    /* the other attributes are kept beside the times, as the host has none of them. */
    if (b.mask & MIME_FS_BASIC_READONLY) {
        MimeFsStat before;
        MimeFsTimes kept;
        uint32_t wanted = b.attributes & MIME_FS_KEPT_ATTRIBUTES;
        if (!fh->is_dir)
            wanted &= ~(uint32_t)FILE_ATTRIBUTE_READONLY;
        bool known = mime_fs_fstat(fh->fd, &before) == 0;
        if (known)
            mime_fs_times(fh->host_path, fh->fd, &before, &kept);
        uint32_t current = known && kept.has_attributes ? kept.attributes : fh->is_dir ? 0 : FILE_ATTRIBUTE_ARCHIVE;
        if (current != wanted) {
            changed = true;
            mime_fs_attributes_set(fh->host_path, fh->fd, wanted);
        }
    }
    uint64_t creation = b.creation_time, change = b.change_time, now = mime_fs_now();
    if (b.mask & MIME_FS_BASIC_CREATION)
        changed = true;
    if (!(b.mask & MIME_FS_BASIC_CHANGE) && changed && !change_kept)
        change = now;
    bool set_change = (b.mask & MIME_FS_BASIC_CHANGE) || (changed && !change_kept);
    if ((b.mask & MIME_FS_BASIC_CREATION) || set_change)
        mime_fs_times_set(fh->host_path, fh->fd, (b.mask & MIME_FS_BASIC_CREATION) ? &creation : nullptr,
                          set_change ? &change : nullptr);
    fh->frozen = (uint8_t)((fh->frozen | b.freeze) & ~b.thaw);
    return MIME_HC_STATUS_OK;
}

/* the zeroes a range of a file gets written as, in pieces of a fixed buffer. */
static uint64_t write_zeroes(int fd, uint64_t start, uint64_t end)
{
    static const uint8_t zeroes[65536];
    while (start < end) {
        size_t n = end - start < sizeof(zeroes) ? (size_t)(end - start) : sizeof(zeroes);
        ssize_t done = pwrite(fd, zeroes, n, (off_t)start);
        if (done < 0) {
            if (errno == EINTR)
                continue;
            return errno_status(errno);
        }
        start += (uint64_t)done;
    }
    return MIME_HC_STATUS_OK;
}

/*
 * FSCTL_SET_SPARSE, FSCTL_SET_ZERO_DATA and FSCTL_QUERY_ALLOCATED_RANGES on the host file. a file that is not sparse is
 * whole on windows, so the guest fills the holes the host left when the attribute changes; a sparse file frees the
 * pieces a zeroed range covers whole and writes zeroes in the rest, which is what allocates a piece there on ntfs.
 */
static uint64_t fs_sparse(MimeVm *vm, MimeFsHandle *fh, uint64_t op, uint64_t start, uint64_t end, uint64_t pa,
                          uint64_t capacity, uint64_t *count)
{
    struct stat st;
    if (fh->is_dir || fh->is_link || fstat(fh->fd, &st) != 0)
        return MIME_HC_STATUS_INVALID;
    uint64_t size = (uint64_t)st.st_size;
    if (op == MIME_FS_SPARSE_FILL) {
#ifdef __linux__
        if (size && fallocate(fh->fd, FALLOC_FL_KEEP_SIZE, 0, (off_t)size) != 0 && errno != EOPNOTSUPP)
            return errno_status(errno);
#endif
        return MIME_HC_STATUS_OK;
    }
    if (op == MIME_FS_SPARSE_ZERO || op == MIME_FS_SPARSE_PUNCH) {
        if (end > size)
            end = size;
        if (start >= end)
            return MIME_HC_STATUS_OK;
        mime_fswatch_self(fh->host_path, MIME_FSWATCH_MODIFY);
        uint64_t first = (start + MIME_FS_SPARSE_UNIT - 1) & ~(MIME_FS_SPARSE_UNIT - 1);
        uint64_t last = end & ~(MIME_FS_SPARSE_UNIT - 1);
        uint64_t status = MIME_HC_STATUS_OK;
#ifdef __linux__
        if (op == MIME_FS_SPARSE_PUNCH && first < last &&
            fallocate(fh->fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, (off_t)first, (off_t)(last - first)) == 0) {
            status = write_zeroes(fh->fd, start, first);
            if (status == MIME_HC_STATUS_OK)
                status = write_zeroes(fh->fd, last, end);
        } else
#endif
            status = write_zeroes(fh->fd, start, end);
        mime_fswatch_self(fh->host_path, MIME_FSWATCH_MODIFY);
        return status;
    }
    if (op != MIME_FS_SPARSE_RANGES)
        return MIME_HC_STATUS_INVALID;
    MimeFsRange *out = capacity ? mime_vm_phys(vm, pa, capacity * sizeof(MimeFsRange)) : nullptr;
    if (capacity && !out)
        return MIME_HC_STATUS_INVALID;
    if (end > size)
        end = size;
    uint64_t n = 0, at = start;
#ifdef __linux__
    /* the extents the file has on the disk, preallocated ones too, which SEEK_DATA counts as holes. */
    enum { EXTENTS = 64 };
    struct {
        struct fiemap map;
        struct fiemap_extent extents[EXTENTS];
    } f;
    bool mapped = false;
    while (at < end) {
        memset(&f, 0, sizeof(f));
        f.map.fm_start = at;
        f.map.fm_length = end - at;
        f.map.fm_flags = FIEMAP_FLAG_SYNC;
        f.map.fm_extent_count = EXTENTS;
        if (ioctl(fh->fd, FS_IOC_FIEMAP, &f.map) != 0)
            break;
        mapped = true;
        if (!f.map.fm_mapped_extents)
            break;
        uint64_t stop = at;
        for (uint32_t i = 0; i < f.map.fm_mapped_extents; i++) {
            const struct fiemap_extent *e = &f.extents[i];
            uint64_t a = e->fe_logical < at ? at : e->fe_logical, b = e->fe_logical + e->fe_length;
            if (b > end)
                b = end;
            if (a < b) {
                if (n && n <= capacity && out[n - 1].offset + out[n - 1].length == a)
                    out[n - 1].length += b - a;
                else {
                    if (n < capacity)
                        out[n] = (MimeFsRange){a, b - a};
                    n++;
                }
            }
            stop = e->fe_logical + e->fe_length;
            if (e->fe_flags & FIEMAP_EXTENT_LAST)
                stop = end;
        }
        if (stop <= at)
            break;
        at = stop;
    }
    if (mapped) {
        *count = n;
        return MIME_HC_STATUS_OK;
    }
    at = start;
#endif
    while (at < end) {
        off_t data = lseek(fh->fd, (off_t)at, SEEK_DATA);
        if (data < 0) {
            if (errno == ENXIO)
                break;
            /* a host file system that cannot tell holes: all of it is data. */
            if (n < capacity)
                out[n] = (MimeFsRange){at, end - at};
            n++;
            break;
        }
        if ((uint64_t)data >= end)
            break;
        off_t hole = lseek(fh->fd, data, SEEK_HOLE);
        uint64_t stop = hole < 0 || (uint64_t)hole > end ? end : (uint64_t)hole;
        if (n < capacity)
            out[n] = (MimeFsRange){(uint64_t)data, stop - (uint64_t)data};
        n++;
        at = stop;
    }
    *count = n;
    return MIME_HC_STATUS_OK;
}

static void open_fill_sd(MimeVm *vm, MimeFsOpen *req, const char *path);

/* an open by id gives the name back, as the guest keeps names. */
static uint64_t fs_open_path(MimeVm *vm, MimeFsOpen *req, const char *path,
                             bool is_profile);

/* a link on the way: the guest gets the tag, where the link ends in its path and the names the link holds. */
static uint64_t fs_reparse_reply(MimeVm *vm, MimeFsOpen *req, const char *path, size_t through, int component)
{
    char link[MIME_PATH_MAX];
    memcpy(link, path, through);
    link[through] = 0;
    MimeFsReparse r;
    if (!mime_fs_link_read(vm, link, &r))
        return MIME_HC_STATUS_IO_ERROR;
    uint32_t prefix = mime_fs_guest_prefix(req->path, req->path_chars, component);
    uint32_t chars = r.substitute_chars + r.print_chars;
    if (!prefix || chars > MIME_ARRAY_COUNT(req->path))
        return MIME_HC_STATUS_INVALID;
    req->reparse_tag = r.tag;
    req->reparse_flags = r.flags;
    req->reparse_prefix = prefix;
    req->reparse_substitute = r.substitute_chars;
    memcpy(req->path, r.names, chars * sizeof(uint16_t));
    req->path_chars = chars;
    return MIME_HC_STATUS_REPARSE;
}

/* a link opened as itself: no data, the times and name of the link. */
static uint64_t fs_open_link(MimeVm *vm, MimeFsOpen *req, const char *path, const MimeFsStat *ls)
{
    uint32_t tag;
    bool directory;
    if (!mime_fs_link_kind(path, &tag, &directory))
        return MIME_HC_STATUS_NOT_FOUND;
    if (req->disposition == MIME_FS_DISP_CREATE)
        return MIME_HC_STATUS_EXISTS;
    if ((req->flags & MIME_FS_OPEN_DIRECTORY) && !directory)
        return MIME_HC_STATUS_NOT_DIRECTORY;
    if ((req->flags & MIME_FS_OPEN_NON_DIRECTORY) && directory)
        return MIME_HC_STATUS_IS_DIRECTORY;
    const char *leaf = strrchr(path, '/');
    leaf = leaf ? leaf + 1 : path;
    if (req->flags & MIME_FS_OPEN_STAT_ONLY) {
        fill_info(ls, path, -1, leaf, &req->info_out);
        req->handle_out = 0;
        req->action_out = FILE_OPENED;
        open_fill_sd(vm, req, path);
        return MIME_HC_STATUS_OK;
    }
    int fd = mime_fs_open_link(path);
    if (fd < 0)
        return errno_status(errno);
    MimeFsHandle *fh = mime_xcalloc(1, sizeof(*fh));
    fh->fd = fd;
    fh->is_link = true;
    fh->volume = req->volume;
    fh->host_path = mime_xstrdup(path);
    uint64_t h = alloc_handle(vm, fh);
    if (!h) {
        close(fd);
        free(fh->host_path);
        free(fh);
        return MIME_HC_STATUS_NO_MEMORY;
    }
    MimeFsStat ms;
    if (mime_fs_fstat(fd, &ms) != 0)
        ms = *ls;
    fill_info(&ms, path, fd, leaf, &req->info_out);
    req->handle_out = h;
    req->action_out = FILE_OPENED;
    open_fill_sd(vm, req, path);
    return MIME_HC_STATUS_OK;
}

#ifdef __linux__
static int openat2_quiet(const char *path, uint64_t flags)
{
#ifdef O_NOATIME
    struct open_how how = {.flags = flags | O_NOATIME, .resolve = RESOLVE_NO_SYMLINKS};
    int fd = (int)syscall(SYS_openat2, AT_FDCWD, path, &how, sizeof(how));
    if (fd >= 0 || errno != EPERM)
        return fd;
#endif
    struct open_how plain = {.flags = flags, .resolve = RESOLVE_NO_SYMLINKS};
    return (int)syscall(SYS_openat2, AT_FDCWD, path, &plain, sizeof(plain));
}
#endif

static bool path_is_user_profile(MimeVm *vm, uint32_t volume, const char *path)
{
  if (volume != MIME_FS_VOLUME_SYSTEM || !vm->boot->user_name[0])
    return false;
  char expected[MIME_PATH_MAX];
  snprintf(expected, sizeof(expected), "%s/Users/%s", vm->paths->drive_c,
           vm->boot->user_name);
  return !strcasecmp(path, expected);
}

static uint64_t fs_open(MimeVm *vm, MimeFsOpen *req)
{
    char path[MIME_PATH_MAX];
    if (req->path_chars > MIME_ARRAY_COUNT(req->path))
        return MIME_HC_STATUS_INVALID;
    if (req->flags & MIME_FS_OPEN_BY_ID) {
        if (!mime_fs_path_of_id(vm, req->volume, req->path, req->path_chars, path, sizeof(path))) {
            req->action_out = 0;
            return MIME_HC_STATUS_NOT_FOUND;
        }
        uint16_t name[MIME_ARRAY_COUNT(req->path)];
        uint32_t chars = mime_fs_guest_name(vm, req->volume, path, name, MIME_ARRAY_COUNT(name));
        if (!chars || chars >= MIME_ARRAY_COUNT(name))
            return MIME_HC_STATUS_INVALID;
        bool is_profile = path_is_user_profile(vm, req->volume, path);
        uint64_t status = fs_open_path(vm, req, path, is_profile);
        if (status == MIME_HC_STATUS_OK) {
            memcpy(req->path, name, chars * sizeof(uint16_t));
            req->path_chars = chars;
        }
        return status;
    }
    size_t root_len = 0;
    int depth = 0;
    int prefix_comps = 0;
    bool is_profile = false;
    if (!build_host_path(vm, req->volume, req->path, req->path_chars, path,
                         sizeof(path), &root_len, &depth, &prefix_comps,
                         &is_profile))
        return MIME_HC_STATUS_INVALID;
    redirect_private_registry(vm, req->volume, path, sizeof(path), &root_len,
                              &depth);
#ifdef __linux__
    /*
     * single-syscall fast path for exact-case, symlink-free existing opens and stat-only probes: RESOLVE_NO_SYMLINKS
     * rejects any symlink along the path, so success replaces match_case lstat, openat2 O_PATH, fstat, close and open.
     */
    if (req->disposition == MIME_FS_DISP_OPEN && !(req->flags & (MIME_FS_OPEN_REPARSE_POINT | MIME_FS_OPEN_WRITE))) {
        bool want_dir = (req->flags & MIME_FS_OPEN_DIRECTORY) != 0;
        bool want_file = (req->flags & MIME_FS_OPEN_NON_DIRECTORY) != 0;
        if (req->flags & MIME_FS_OPEN_STAT_ONLY) {
            struct open_how how = {.flags = O_PATH | O_NOFOLLOW | O_CLOEXEC, .resolve = RESOLVE_NO_SYMLINKS};
            int fd = (int)syscall(SYS_openat2, AT_FDCWD, path, &how, sizeof(how));
            if (fd >= 0) {
                MimeFsStat ms;
                int ok = mime_fs_fstat(fd, &ms);
                close(fd);
                if (ok == 0 && !S_ISLNK(ms.st.st_mode)) {
                    bool is_dir = S_ISDIR(ms.st.st_mode);
                    if (want_dir && !is_dir)
                        return MIME_HC_STATUS_NOT_DIRECTORY;
                    if (want_file && is_dir)
                        return MIME_HC_STATUS_IS_DIRECTORY;
                    const char *leaf = strrchr(path, '/');
                    fill_info(&ms, path, -1, leaf ? leaf + 1 : path, &req->info_out);
                    req->handle_out = 0;
                    req->action_out = FILE_OPENED;
                    open_fill_sd(vm, req, path);
                    return MIME_HC_STATUS_OK;
                }
            }
        } else if (!(req->volume == MIME_FS_VOLUME_SYSTEM && is_private_registry(vm, path))) {
            uint64_t oflags = O_RDONLY | O_NOFOLLOW | O_CLOEXEC | (want_dir ? (uint64_t)O_DIRECTORY : 0);
            int fd = openat2_quiet(path, oflags);
            if (fd >= 0) {
                MimeFsStat ms;
                if (mime_fs_fstat(fd, &ms) != 0) {
                    uint64_t status = errno_status(errno);
                    close(fd);
                    return status;
                }
                if (want_file && S_ISDIR(ms.st.st_mode)) {
                    close(fd);
                    return MIME_HC_STATUS_IS_DIRECTORY;
                }
                MimeFsHandle *fh = mime_xcalloc(1, sizeof(*fh));
                fh->fd = fd;
                fh->is_dir = S_ISDIR(ms.st.st_mode);
                fh->is_user_profile = is_profile && fh->is_dir;
                fh->volume = req->volume;
                fh->no_access_update = (req->flags & MIME_FS_OPEN_NO_ACCESS_TIME) != 0;
                fh->host_path = mime_xstrdup(path);
                uint64_t h = alloc_handle(vm, fh);
                if (!h) {
                    close(fd);
                    free(fh->host_path);
                    free(fh);
                    return MIME_HC_STATUS_NO_MEMORY;
                }
                const char *leaf = strrchr(path, '/');
                fill_info(&ms, path, fd, leaf ? leaf + 1 : path, &req->info_out);
                req->handle_out = h;
                req->action_out = FILE_OPENED;
                open_fill_sd(vm, req, path);
                return MIME_HC_STATUS_OK;
            }
        }
    }
#endif
    if (depth)
        match_case(path, root_len);
    /* a link in the path is for the guest to follow, which it does by opening the name its target gives. */
    size_t through;
    int component = mime_fs_find_link(
        path, root_len, (req->flags & MIME_FS_OPEN_REPARSE_POINT) != 0,
        &through);
    if (component)
      return fs_reparse_reply(vm, req, path, through,
                              component + prefix_comps);
    return fs_open_path(vm, req, path, is_profile);
}

static uint64_t fs_open_path(MimeVm *vm, MimeFsOpen *req, const char *path,
                             bool is_profile)
{
    MimeFsStat ms;
    struct stat st;
    bool want_dir = req->flags & MIME_FS_OPEN_DIRECTORY;
    bool want_file = req->flags & MIME_FS_OPEN_NON_DIRECTORY;
    bool write = req->flags & MIME_FS_OPEN_WRITE;
    bool private_registry = req->volume == MIME_FS_VOLUME_SYSTEM && is_private_registry(vm, path);
    int private_flags = private_registry ? O_NOFOLLOW : 0;
    uint32_t action = FILE_OPENED;
    int fd = -1;

    /* open existing read-only files directly so one fstat replaces separate stat and fstat calls. */
    if (!(req->flags & (MIME_FS_OPEN_STAT_ONLY | MIME_FS_OPEN_REPARSE_POINT)) && !write &&
        req->disposition == MIME_FS_DISP_OPEN) {
        int flags = O_RDONLY | private_flags | (want_dir ? O_DIRECTORY : 0);
        fd = open_quiet(path, flags, 0);
        if (fd >= 0) {
            if (mime_fs_fstat(fd, &ms) != 0 ||
                (private_registry && S_ISREG(ms.st.st_mode) && fchmod(fd, 0600) != 0)) {
                uint64_t status = errno_status(errno);
                close(fd);
                return status;
            }
            if (want_file && S_ISDIR(ms.st.st_mode)) {
                close(fd);
                return MIME_HC_STATUS_IS_DIRECTORY;
            }
            goto opened;
        }
        if (errno == ENOENT) {
            char parent[MIME_PATH_MAX];
            mime_strlcpy(parent, path, sizeof(parent));
            char *slash = strrchr(parent, '/');
            if (slash && slash != parent)
                *slash = 0;
            req->action_out = mime_dir_exists(parent) ? 0 : 1;
            return MIME_HC_STATUS_NOT_FOUND;
        }
        if (errno == ENOTDIR && want_dir)
            return MIME_HC_STATUS_NOT_DIRECTORY;
        return errno_status(errno);
    }

    bool exists;
    if (req->flags & MIME_FS_OPEN_REPARSE_POINT) {
        if (mime_fs_lstat(path, &ms) == 0) {
            if (S_ISLNK(ms.st.st_mode))
                return fs_open_link(vm, req, path, &ms);
            exists = true;
        } else {
            exists = false;
        }
    } else {
        exists = mime_fs_stat(path, &ms) == 0;
    }
    st = ms.st;
    if (req->flags & MIME_FS_OPEN_STAT_ONLY) {
        /* queries attributes without opening a handle. */
        if (!exists) {
            char parent[MIME_PATH_MAX];
            mime_strlcpy(parent, path, sizeof(parent));
            char *slash = strrchr(parent, '/');
            if (slash && slash != parent)
                *slash = 0;
            req->action_out = mime_dir_exists(parent) ? 0 : 1;
            return MIME_HC_STATUS_NOT_FOUND;
        }
        bool is_dir = S_ISDIR(st.st_mode);
        if (want_dir && !is_dir)
            return MIME_HC_STATUS_NOT_DIRECTORY;
        if (want_file && is_dir)
            return MIME_HC_STATUS_IS_DIRECTORY;
        const char *leaf = strrchr(path, '/');
        fill_info(&ms, path, -1, leaf ? leaf + 1 : path, &req->info_out);
        req->handle_out = 0;
        req->action_out = FILE_OPENED;
        open_fill_sd(vm, req, path);
        return MIME_HC_STATUS_OK;
    }

    if (exists) {
        bool is_dir = S_ISDIR(st.st_mode);
        if (req->disposition == MIME_FS_DISP_CREATE)
            return MIME_HC_STATUS_EXISTS;
        if (want_dir && !is_dir)
            return MIME_HC_STATUS_NOT_DIRECTORY;
        if (want_file && is_dir)
            return MIME_HC_STATUS_IS_DIRECTORY;
        if (is_dir) {
            fd = open_quiet(path, O_RDONLY | O_DIRECTORY, 0);
        } else {
            int flags = write ? O_RDWR : O_RDONLY;
            if (req->disposition == MIME_FS_DISP_OVERWRITE || req->disposition == MIME_FS_DISP_OVERWRITE_IF ||
                req->disposition == MIME_FS_DISP_SUPERSEDE) {
                flags = O_RDWR | O_TRUNC;
                action = req->disposition == MIME_FS_DISP_SUPERSEDE ? FILE_SUPERSEDED : FILE_OVERWRITTEN;
            }
            if (flags & O_TRUNC)
                mime_fswatch_self(path, MIME_FSWATCH_MODIFY);
            fd = open_quiet(path, flags | private_flags, 0);
            if (fd < 0 && errno == EACCES && !write)
                fd = open_quiet(path, O_RDONLY | private_flags, 0);
        }
    } else {
        if (req->disposition == MIME_FS_DISP_OPEN || req->disposition == MIME_FS_DISP_OVERWRITE) {
            char parent[MIME_PATH_MAX];
            mime_strlcpy(parent, path, sizeof(parent));
            char *slash = strrchr(parent, '/');
            if (slash && slash != parent)
                *slash = 0;
            req->action_out = mime_dir_exists(parent) ? 0 : 1; /* 1 means a parent directory is missing. */
            return MIME_HC_STATUS_NOT_FOUND;
        }
        /* record the guest-owned change before its notification can arrive. */
        mime_fswatch_self(path, MIME_FSWATCH_CREATE);
        if (want_dir) {
            if (mkdir(path, 0755) != 0) {
                int error = errno;
                mime_fswatch_self(path, MIME_FSWATCH_UNDO_CREATE);
                /* a parent that is not there makes the path missing, not the name. */
                req->action_out = error == ENOENT ? 1 : 0;
                return errno_status(error);
            }
            fd = open_quiet(path, O_RDONLY | O_DIRECTORY, 0);
        } else {
            fd = open(path, O_RDWR | O_CREAT | O_EXCL | private_flags, private_registry ? 0600 : 0644);
            if (fd < 0) {
                int error = errno;
                mime_fswatch_self(path, MIME_FSWATCH_UNDO_CREATE);
                /* another opener made the file between the look and the create, so the one that is there is opened. */
                if (error == EEXIST && req->disposition != MIME_FS_DISP_CREATE)
                  return fs_open_path(vm, req, path, is_profile);
                req->action_out = error == ENOENT ? 1 : 0;
                errno = error;
            }
        }
        action = FILE_CREATED;
    }
    if (fd < 0)
        return errno_status(errno);
    if (mime_fs_fstat(fd, &ms) != 0 || (private_registry && S_ISREG(ms.st.st_mode) && fchmod(fd, 0600) != 0)) {
        uint64_t status = errno_status(errno);
        close(fd);
        return status;
    }
opened:
    st = ms.st;
    if (action == FILE_CREATED) {
        /* a name that lost a file lately gives its creation time to the new one. */
        uint64_t tunneled;
        if (mime_fs_tunnel_take(path, &tunneled))
            mime_fs_times_set(path, fd, &tunneled, nullptr);
        else
            mime_fs_times_created(path, fd, &ms);
    } else if (action != FILE_OPENED && !S_ISDIR(st.st_mode)) {
        /* the file was emptied: that is a write, and a read as far as the access time goes. */
        struct timespec times[2] = {{.tv_nsec = UTIME_NOW}, {.tv_nsec = UTIME_OMIT}};
        clock_gettime(CLOCK_REALTIME, &times[0]);
        futimens(fd, times);
        mime_fs_fstat(fd, &ms);
    }
    if (private_registry && S_ISREG(st.st_mode) && (action == FILE_CREATED || st.st_size == 0)) {
        /* retry the directory sync until a record is in the journal, when the entry is known to be there. */
        uint64_t status = flush_parent(path);
        if (status != MIME_HC_STATUS_OK) {
            close(fd);
            return status;
        }
    }

    MimeFsHandle *fh = mime_xcalloc(1, sizeof(*fh));
    fh->fd = fd;
    fh->is_dir = S_ISDIR(st.st_mode);
    fh->is_user_profile = is_profile && fh->is_dir;
    fh->volume = req->volume;
    fh->no_access_update = (req->flags & MIME_FS_OPEN_NO_ACCESS_TIME) != 0;
    fh->host_path = mime_xstrdup(path);
    uint64_t h = alloc_handle(vm, fh);
    if (!h) {
        close(fd);
        free(fh->host_path);
        free(fh);
        return MIME_HC_STATUS_NO_MEMORY;
    }
    const char *leaf = strrchr(path, '/');
    fill_info(&ms, path, fd, leaf ? leaf + 1 : path, &req->info_out);
    req->handle_out = h;
    req->action_out = action;
    open_fill_sd(vm, req, path);
    return MIME_HC_STATUS_OK;
}

static int dirent_cmp(const void *a, const void *b)
{
    const MimeFsDirEntry *x = a, *y = b;
    uint32_t n = MIME_MIN(x->name_chars, y->name_chars);
    for (uint32_t i = 0; i < n; i++) {
        uint16_t cx = x->name[i], cy = y->name[i];
        if (cx >= 'a' && cx <= 'z')
            cx -= 32;
        if (cy >= 'a' && cy <= 'z')
            cy -= 32;
        if (cx != cy)
            return cx < cy ? -1 : 1;
    }
    return (int)x->name_chars - (int)y->name_chars;
}

static uint16_t ascii_upper(uint16_t c)
{
    return c >= 'a' && c <= 'z' ? (uint16_t)(c - 32) : c;
}

/* matches ASCII Windows directory patterns identically to mimefs.c name_matches. */
static bool host_name_matches(const uint16_t *pat, uint32_t plen, const uint16_t *name, uint32_t nlen)
{
    uint32_t p = 0, n = 0, star_p = UINT32_MAX, star_n = 0;
    while (n < nlen) {
        if (p < plen) {
            uint16_t c = pat[p];
            if (c == '*' || c == '<') {
                star_p = p++;
                star_n = n;
                continue;
            }
            if (c == '?' || c == '>' || (c == '"' && name[n] == '.') || ascii_upper(c) == ascii_upper(name[n])) {
                p++;
                n++;
                continue;
            }
        }
        if (star_p != UINT32_MAX) {
            p = star_p + 1;
            n = ++star_n;
            continue;
        }
        return false;
    }
    while (p < plen && (pat[p] == '*' || pat[p] == '<' || pat[p] == '>' || pat[p] == '"' ||
                        (pat[p] == '.' && p + 1 < plen && (pat[p + 1] == '*' || pat[p + 1] == '<'))))
        p++;
    return p == plen;
}

static bool has_dirent_name(const MimeFsDirEntry *entries, uint32_t count,
                            const uint16_t *wname, uint32_t wlen)
{
  for (uint32_t i = 0; i < count; i++) {
    if (entries[i].name_chars != wlen)
      continue;
    bool same = true;
    for (uint32_t j = 0; j < wlen; j++) {
      if (ascii_upper(entries[i].name[j]) != ascii_upper(wname[j])) {
        same = false;
        break;
      }
    }
    if (same)
      return true;
  }
  return false;
}

static void append_dirent(MimeFsDirEntry **entries, uint32_t *count,
                          uint32_t *capacity, const MimeFsStat *st,
                          const char *full, const char *name,
                          const uint16_t *wname, uint32_t wlen)
{
  if (*count == *capacity) {
    *capacity *= 2;
    *entries = mime_xrealloc(*entries, *capacity * sizeof(MimeFsDirEntry));
  }
  MimeFsDirEntry *de = &(*entries)[(*count)++];
  memset(de, 0, sizeof(*de));
  fill_info(st, full, -1, name, &de->info);
  de->name_chars = wlen;
  memcpy(de->name, wname, wlen * sizeof(uint16_t));
}

static const char *profile_xdg_dir(MimeVm *vm, const char *name,
                                   const char **win_name_out)
{
  for (size_t i = 0; i < MIME_XDG_DIR_COUNT; i++) {
    const char *wname = mime_xdg_win_name(i);
    const char *xdg = vm->paths->xdg_dirs[i];
    if (wname && !strcasecmp(name, wname) && xdg[0] && mime_dir_exists(xdg)) {
      if (win_name_out)
        *win_name_out = wname;
      return xdg;
    }
  }
  return nullptr;
}

static void load_dir(MimeVm *vm, MimeFsHandle *fh, const uint16_t *pat,
                     uint32_t plen)
{
  bool filter = false, literal = false;
  if (pat && plen) {
    bool ascii = true, wildcard = false;
    for (uint32_t i = 0; i < plen; i++) {
      uint16_t c = pat[i];
      if (c >= 0x80) {
        ascii = false;
        break;
      }
      if (c == '*' || c == '?' || c == '<' || c == '>' || c == '"')
        wildcard = true;
    }
    if (ascii) {
      bool all = (plen == 1 && pat[0] == '*') ||
                 (plen == 3 && pat[0] == '*' && pat[1] == '.' && pat[2] == '*');
      filter = !all;
      literal = !wildcard;
    }
  }

  if (literal) {
    char leaf[1024];
    mime_utf16_to_utf8(leaf, sizeof(leaf), pat, plen);
    if (!leaf[0] || strchr(leaf, '/') || !strcmp(leaf, ".") ||
        !strcmp(leaf, ".."))
      return;
    char full[MIME_PATH_MAX];
    const char *matched = leaf;
    char found[1024];
    MimeFsStat st;
    bool hit = false;
    if (fh->is_user_profile && vm->paths->home[0] &&
        !mime_paths_is_win_private(leaf)) {
      const char *wname = nullptr;
      const char *xdg = profile_xdg_dir(vm, leaf, &wname);
      if (xdg && mime_fs_stat(xdg, &st) == 0) {
        mime_strlcpy(full, xdg, sizeof(full));
        matched = wname;
        hit = true;
      }
      else {
        mime_path_join(full, sizeof(full), vm->paths->home, leaf);
        if (mime_fs_lstat(full, &st) == 0) {
          hit = true;
        }
        else if (mime_fs_find_entry(vm->paths->home, leaf, found,
                                    sizeof(found))) {
          mime_path_join(full, sizeof(full), vm->paths->home, found);
          if (mime_fs_lstat(full, &st) == 0) {
            matched = found;
            hit = true;
          }
        }
      }
    }
    if (!hit) {
      mime_path_join(full, sizeof(full), fh->host_path, leaf);
      if (mime_fs_lstat(full, &st) != 0) {
        if (!mime_fs_find_entry(fh->host_path, leaf, found, sizeof(found)))
          return;
        mime_path_join(full, sizeof(full), fh->host_path, found);
        if (mime_fs_lstat(full, &st) != 0)
          return;
        matched = found;
      }
    }
    MimeFsDirEntry *entries = mime_xcalloc(1, sizeof(MimeFsDirEntry));
    fill_info(&st, full, -1, matched, &entries[0].info);
    entries[0].name_chars = (uint32_t)mime_utf8_to_utf16(
        entries[0].name, MIME_ARRAY_COUNT(entries[0].name), matched);
    fh->dir_entries = entries;
    fh->dir_count = 1;
    return;
  }

  DIR *dir = opendir_quiet(fh->host_path);
  if (!dir)
    return;
  int dfd = dirfd(dir);
  uint32_t capacity = filter ? 32 : 64;
  MimeFsDirEntry *entries = mime_xmalloc(capacity * sizeof(MimeFsDirEntry));
  uint32_t count = 0;
  struct dirent *e;
  while ((e = readdir(dir))) {
    if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 ||
        is_internal_temp(e->d_name))
      continue;
    uint16_t wname[256];
    uint32_t wlen = (uint32_t)mime_utf8_to_utf16(
        wname, MIME_ARRAY_COUNT(wname), e->d_name);
    if (filter && !host_name_matches(pat, plen, wname, wlen))
      continue;
    MimeFsStat st;
    const char *xdg = (fh->is_user_profile && vm->paths->home[0])
                          ? profile_xdg_dir(vm, e->d_name, nullptr)
                          : nullptr;
    if (xdg && mime_fs_stat(xdg, &st) == 0) {
      append_dirent(&entries, &count, &capacity, &st, xdg, e->d_name, wname,
                    wlen);
      continue;
    }
    if (mime_fs_lstat_at(dfd, e->d_name, &st) != 0)
      continue;
    char full[MIME_PATH_MAX];
    mime_path_join(full, sizeof(full), fh->host_path, e->d_name);
    if (fh->volume == MIME_FS_VOLUME_SYSTEM && is_legacy_journal_path(vm, full))
      continue;
    append_dirent(&entries, &count, &capacity, &st, full, e->d_name, wname,
                  wlen);
  }
  closedir(dir);

  if (fh->is_user_profile && vm->paths->home[0]) {
    for (size_t i = 0; i < MIME_XDG_DIR_COUNT; i++) {
      const char *wname_utf8 = mime_xdg_win_name(i);
      const char *xdg = vm->paths->xdg_dirs[i];
      if (!wname_utf8 || !xdg[0] || !mime_dir_exists(xdg))
        continue;
      uint16_t wname[256];
      uint32_t wlen = (uint32_t)mime_utf8_to_utf16(
          wname, MIME_ARRAY_COUNT(wname), wname_utf8);
      if (filter && !host_name_matches(pat, plen, wname, wlen))
        continue;
      if (has_dirent_name(entries, count, wname, wlen))
        continue;
      MimeFsStat st;
      if (mime_fs_stat(xdg, &st) == 0)
        append_dirent(&entries, &count, &capacity, &st, xdg, wname_utf8, wname,
                      wlen);
    }
    DIR *hdir = opendir_quiet(vm->paths->home);
    if (hdir) {
      int hdfd = dirfd(hdir);
      while ((e = readdir(hdir))) {
        if (e->d_name[0] == '.' || mime_paths_is_win_private(e->d_name))
          continue;
        uint16_t wname[256];
        uint32_t wlen = (uint32_t)mime_utf8_to_utf16(
            wname, MIME_ARRAY_COUNT(wname), e->d_name);
        if (filter && !host_name_matches(pat, plen, wname, wlen))
          continue;
        if (has_dirent_name(entries, count, wname, wlen))
          continue;
        MimeFsStat st;
        if (mime_fs_lstat_at(hdfd, e->d_name, &st) != 0)
          continue;
        char full[MIME_PATH_MAX];
        mime_path_join(full, sizeof(full), vm->paths->home, e->d_name);
        append_dirent(&entries, &count, &capacity, &st, full, e->d_name, wname,
                      wlen);
      }
      closedir(hdir);
    }
  }

  if (count > 1)
    qsort(entries, count, sizeof(MimeFsDirEntry), dirent_cmp);
  fh->dir_entries = entries;
  fh->dir_count = count;
}

/*
 * store guest security descriptors in file extended attributes so they survive renames and restarts.
 * filesystems without attributes and host-owned files use a session-only table keyed by device and inode.
 */
#ifdef __APPLE__
#define SD_ATTRIBUTE "mime.security"
#define sd_get_attribute(path, buf, size) getxattr((path), SD_ATTRIBUTE, (buf), (size), 0, 0)
#define sd_set_attribute(path, buf, size) setxattr((path), SD_ATTRIBUTE, (buf), (size), 0, 0)
#define sd_remove_attribute(path) removexattr((path), SD_ATTRIBUTE, 0)
#else
#define SD_ATTRIBUTE "user.mime.security"
#define sd_get_attribute(path, buf, size) lgetxattr((path), SD_ATTRIBUTE, (buf), (size))
#define sd_set_attribute(path, buf, size) lsetxattr((path), SD_ATTRIBUTE, (buf), (size), 0)
#define sd_remove_attribute(path) lremovexattr((path), SD_ATTRIBUTE)
#endif

/* the object id ntfs keeps with a file, sixteen bytes, kept the same way. */
#ifdef __APPLE__
#define OBJECT_ID_ATTRIBUTE "mime.objectid"
#define object_id_get(path, buf) getxattr((path), OBJECT_ID_ATTRIBUTE, (buf), 16, 0, 0)
#define object_id_set(path, buf) setxattr((path), OBJECT_ID_ATTRIBUTE, (buf), 16, 0, 0)
#else
#define OBJECT_ID_ATTRIBUTE "user.mime.objectid"
#define object_id_get(path, buf) lgetxattr((path), OBJECT_ID_ATTRIBUTE, (buf), 16)
#define object_id_set(path, buf) lsetxattr((path), OBJECT_ID_ATTRIBUTE, (buf), 16, 0)
#endif

/* two requests must not both find no id and each store its own. */
static pthread_mutex_t g_object_id_lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t fs_object_id(MimeVm *vm, MimeFsHandle *fh, uint64_t pa, bool create)
{
    uint8_t *id = mime_vm_phys(vm, pa, 16);
    if (!id || !fh->host_path)
        return MIME_HC_STATUS_INVALID;
    uint8_t stored[16];
    if (object_id_get(fh->host_path, stored) == 16) {
        memcpy(id, stored, 16);
        return MIME_HC_STATUS_OK;
    }
    if (errno != ENODATA
#ifdef ENOATTR
        && errno != ENOATTR
#endif
    )
        return MIME_HC_STATUS_INVALID;
    if (!create)
        return MIME_HC_STATUS_NOT_FOUND;
    return object_id_set(fh->host_path, id) == 0 ? MIME_HC_STATUS_OK : MIME_HC_STATUS_INVALID;
}

#define SD_MAX_BYTES (64u << 10)

typedef struct SdMemory {
    dev_t dev;
    ino_t ino;
    uint32_t length;
    uint8_t *data;
} SdMemory;

/* guards the table, the empty paths and the generation, no host file call. */
static pthread_mutex_t g_sd_lock = PTHREAD_MUTEX_INITIALIZER;
static SdMemory *g_sd_memory;
static size_t g_sd_memory_count;

/* g_sd_lock held. */
static SdMemory *sd_memory_find(const struct stat *st)
{
    for (size_t i = 0; i < g_sd_memory_count; i++)
        if (g_sd_memory[i].dev == st->st_dev && g_sd_memory[i].ino == st->st_ino)
            return &g_sd_memory[i];
    return NULL;
}

static void sd_memory_forget(const struct stat *st)
{
    pthread_mutex_lock(&g_sd_lock);
    SdMemory *m = sd_memory_find(st);
    if (m) {
        free(m->data);
        *m = g_sd_memory[--g_sd_memory_count];
    }
    pthread_mutex_unlock(&g_sd_lock);
}

static void sd_memory_set(const struct stat *st, const void *data, uint32_t length)
{
    if (!length) {
        sd_memory_forget(st);
        return;
    }
    pthread_mutex_lock(&g_sd_lock);
    SdMemory *m = sd_memory_find(st);
    if (!m) {
        g_sd_memory = mime_xrealloc(g_sd_memory, (g_sd_memory_count + 1) * sizeof(*g_sd_memory));
        m = &g_sd_memory[g_sd_memory_count++];
        m->dev = st->st_dev;
        m->ino = st->st_ino;
        m->data = NULL;
    }
    m->data = mime_xrealloc(m->data, length);
    memcpy(m->data, data, length);
    m->length = length;
    pthread_mutex_unlock(&g_sd_lock);
}

/* returns the stored descriptor length, 0 if absent, and bytes if they fit. */
static ssize_t sd_read_path(const char *path, bool memory_only, void *buf, size_t capacity)
{
    if (!memory_only) {
        ssize_t n = sd_get_attribute(path, buf, capacity);
        if (n >= 0)
            return n;
        if (errno == ERANGE) {
            n = sd_get_attribute(path, NULL, 0);
            if (n >= 0)
                return n;
        }
    }
    /* only descriptors that could not be persisted need table entries. */
    pthread_mutex_lock(&g_sd_lock);
    bool any = g_sd_memory_count != 0;
    pthread_mutex_unlock(&g_sd_lock);
    struct stat st;
    if (!any || lstat(path, &st) != 0)
        return 0;
    pthread_mutex_lock(&g_sd_lock);
    SdMemory *m = sd_memory_find(&st);
    ssize_t length = m ? m->length : 0;
    if (m && m->length <= capacity)
        memcpy(buf, m->data, m->length);
    pthread_mutex_unlock(&g_sd_lock);
    return length;
}

/*
 * cache paths without descriptors, since most opens check parent directories that have none. guest descriptor
 * changes and renames invalidate the cache once they are done, so a path read before one of them is noted for
 * a generation that is over. host-side descriptor changes remain unseen until that invalidation.
 */
#define SD_NEGATIVE_SLOTS 4096
static struct {
    uint64_t hash;
    uint32_t generation;
} g_sd_negative[SD_NEGATIVE_SLOTS];
static uint32_t g_sd_generation = 1;

static uint64_t path_hash(const char *path, size_t length)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < length; i++)
        h = (h ^ (uint8_t)path[i]) * 1099511628211ull;
    return h | 1;
}

static void sd_changed(void)
{
  pthread_mutex_lock(&g_sd_lock);
  g_sd_generation++;
  pthread_mutex_unlock(&g_sd_lock);
}

static bool sd_known_empty(const char *path, size_t length,
                           uint32_t *generation)
{
  uint64_t h = path_hash(path, length);

  pthread_mutex_lock(&g_sd_lock);
  *generation = g_sd_generation;
  bool known = g_sd_negative[h % SD_NEGATIVE_SLOTS].hash == h &&
               g_sd_negative[h % SD_NEGATIVE_SLOTS].generation == *generation;
  pthread_mutex_unlock(&g_sd_lock);

  return known;
}

static void sd_note_empty(const char *path, size_t length, uint32_t generation)
{
  uint64_t h = path_hash(path, length);

  pthread_mutex_lock(&g_sd_lock);
  g_sd_negative[h % SD_NEGATIVE_SLOTS].hash = h;
  g_sd_negative[h % SD_NEGATIVE_SLOTS].generation = generation;
  pthread_mutex_unlock(&g_sd_lock);
}

/*
 * finds the closest descriptor from the file up to the volume root. the result packs ancestor distance in the
 * high half and descriptor length in the low half; length 0 means absent.
 */
static uint64_t sd_nearest(MimeVm *vm, uint32_t volume, const char *host_path, void *buf, uint64_t capacity, uint64_t up,
                           uint64_t *result)
{
    bool system = volume == MIME_FS_VOLUME_SYSTEM;
    char path[MIME_PATH_MAX];
    mime_strlcpy(path, host_path, sizeof(path));
    size_t root = system ? strlen(vm->paths->drive_c) : 0;
    uint64_t distance = 0;
    for (uint64_t i = 0; i < up; i++) {
        char *slash = strrchr(path, '/');
        if (!slash || (size_t)(slash - path) < root || !system)
            return MIME_HC_STATUS_NOT_FOUND;
        *slash = 0;
        if (!path[0])
            return MIME_HC_STATUS_NOT_FOUND;
    }
    uint8_t scratch[16];
    for (;;) {
        size_t length = strlen(path);
        /* cache absent file and directory descriptors until a descriptor or name changes. */
        uint32_t generation = 0;
        ssize_t n = 0;
        if (!system || !sd_known_empty(path, length, &generation))
            n = sd_read_path(path, !system, buf ? buf : scratch,
                             buf ? capacity : 0);
        if (n > 0) {
            *result = (distance << 32) | (uint64_t)n;
            return (uint64_t)n > capacity ? MIME_HC_STATUS_NO_MEMORY : MIME_HC_STATUS_OK;
        }
        if (system)
            sd_note_empty(path, length, generation);
        if (!system || length <= root)
            break;
        char *slash = strrchr(path, '/');
        if (!slash || (size_t)(slash - path) < root)
            break;
        *slash = 0;
        distance++;
    }
    *result = 0;
    return MIME_HC_STATUS_OK;
}

/* returns the nearest descriptor with open results to avoid a second guest exit. */
static void open_fill_sd(MimeVm *vm, MimeFsOpen *req, const char *path)
{
    req->sd_length = 0;
    req->sd_distance = 0;
    req->sd_status = MIME_HC_STATUS_OK;
    if (!(req->flags & MIME_FS_OPEN_WANT_SD))
        return;
    uint64_t result = 0;
    uint64_t status = sd_nearest(vm, req->volume, path, req->sd_data, sizeof(req->sd_data), 0, &result);
    req->sd_status = (uint32_t)status;
    req->sd_length = (uint32_t)result;
    req->sd_distance = (uint32_t)(result >> 32);
}

static uint64_t fs_get_sd(MimeVm *vm, MimeFsHandle *fh, uint64_t pa, uint64_t capacity, uint64_t up, uint64_t *result)
{
    void *buf = capacity ? mime_vm_phys(vm, pa, capacity) : NULL;
    if (capacity && !buf)
        return MIME_HC_STATUS_INVALID;
    return sd_nearest(vm, fh->volume, fh->host_path, buf, capacity, up, result);
}

static uint64_t fs_set_sd(MimeVm *vm, MimeFsHandle *fh, uint64_t pa, uint64_t length)
{
    const void *buf = length ? mime_vm_phys(vm, pa, length) : NULL;
    if (length > SD_MAX_BYTES || (length && !buf))
        return MIME_HC_STATUS_INVALID;
    struct stat st;
    if (lstat(fh->host_path, &st) != 0)
        return errno_status(errno);
    if (fh->volume == MIME_FS_VOLUME_SYSTEM) {
        if (!length) {
            sd_remove_attribute(fh->host_path);
            sd_memory_forget(&st);
            return MIME_HC_STATUS_OK;
        }
        if (sd_set_attribute(fh->host_path, buf, length) == 0) {
            sd_memory_forget(&st);
            return MIME_HC_STATUS_OK;
        }
    }
    sd_memory_set(&st, buf, (uint32_t)length);
    return MIME_HC_STATUS_OK;
}

/* the entry of a directory that has the name in other letters, with its spelling in found. */
bool mime_fs_find_entry(const char *dir, const char *leaf, char *found, size_t size)
{
    bool known;
    found[0] = 0;
    if (mime_dir_spelling(dir, leaf, found, &known))
        return true;
    if (known || strlen(leaf) >= size)
        return false;
    DIR *d = opendir_quiet(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (strlen(e->d_name) == strlen(leaf) && mime_names_same(e->d_name, leaf)) {
            mime_strlcpy(found, e->d_name, size);
            break;
        }
    }
    if (d)
        closedir(d);
    return found[0] != 0;
}

/* the handle with the number, for the code that works on two of them. */
MimeFsHandle *mime_fs_handle(MimeVm *vm, uint64_t h)
{
    return get_handle(vm, h);
}

/*
 * renames a file or directory relative to another handle. case-insensitive replacements use the existing
 * spelling; renaming the same entry uses the requested spelling to support case changes. update open handle
 * paths for the entry and its descendants.
 */
static uint64_t fs_rename(MimeVm *vm, const uint64_t a[8])
{
    MimeFsHandle *src = get_handle(vm, a[1]), *dir = a[2] ? get_handle(vm, a[2]) : nullptr;
    /* no directory handle is a new name in the file's own directory. */
    if (!src || !src->host_path || (a[2] && (!dir || !dir->is_dir || src->volume != dir->volume || !dir->host_path)))
        return MIME_HC_STATUS_INVALID;
    char own_dir[MIME_PATH_MAX];
    if (!dir) {
        mime_strlcpy(own_dir, src->host_path, sizeof(own_dir));
        char *slash = strrchr(own_dir, '/');
        if (!slash)
            return MIME_HC_STATUS_INVALID;
        if (slash == own_dir)
            slash++;
        *slash = 0;
    }
    const char *dir_path = dir ? dir->host_path : own_dir;
    const uint16_t *wide =
        a[4] && a[4] < 256 ? mime_vm_phys(vm, a[3], a[4] * 2) : nullptr;
    if (!wide)
      return MIME_HC_STATUS_INVALID;
    char leaf[1024];
    mime_utf16_to_utf8(leaf, sizeof(leaf), wide, a[4]);
    if (!leaf[0] || strchr(leaf, '/') || !strcmp(leaf, ".") ||
        !strcmp(leaf, ".."))
      return MIME_HC_STATUS_INVALID;
    if (dir && dir->is_user_profile && vm->paths->home[0] &&
        !mime_paths_is_win_private(leaf)) {
      size_t hlen = strlen(vm->paths->home);
      size_t clen = strlen(vm->paths->drive_c);
      bool in_home = !strncmp(src->host_path, vm->paths->home, hlen) &&
                     (src->host_path[hlen] == '/' || !src->host_path[hlen]);
      bool in_c = !strncmp(src->host_path, vm->paths->drive_c, clen) &&
                  (src->host_path[clen] == '/' || !src->host_path[clen]);
      if (in_home && !in_c)
        dir_path = vm->paths->home;
    }
    bool replace = (a[5] & MIME_FS_RENAME_REPLACE) != 0;

    struct stat from;
    if (lstat(src->host_path, &from) != 0)
        return errno_status(errno);
    char target[MIME_PATH_MAX], found[1024] = "";
    if (src->volume == MIME_FS_VOLUME_SYSTEM &&
        is_private_registry(vm, src->host_path) && vm->paths->state[0]) {
      dir_path = vm->paths->state;
    }
    mime_path_join(target, sizeof(target), dir_path, leaf);
    if (src->volume == MIME_FS_VOLUME_SYSTEM &&
        !is_private_registry(vm, src->host_path) &&
        is_legacy_journal_path(vm, target)) {
      return MIME_HC_STATUS_ACCESS_DENIED;
    }
    struct stat there;
    bool exists = lstat(target, &there) == 0;
    /* a case-insensitive host finds another file under the new spelling too, so its own is looked up. */
    if (!exists || !(there.st_dev == from.st_dev && there.st_ino == from.st_ino)) {
        mime_fs_find_entry(dir_path, leaf, found, sizeof(found));
        if (found[0]) {
            char twin[MIME_PATH_MAX];
            struct stat other;
            mime_path_join(twin, sizeof(twin), dir_path, found);
            if (lstat(twin, &other) == 0 && (!exists || (other.st_dev == there.st_dev && other.st_ino == there.st_ino))) {
                exists = true;
                there = other;
                if (!(there.st_dev == from.st_dev && there.st_ino == from.st_ino))
                    mime_strlcpy(target, twin, sizeof(target));
            }
        }
    }
    bool same = exists && there.st_dev == from.st_dev && there.st_ino == from.st_ino;
    if (exists && !same) {
        if (!replace)
            return MIME_HC_STATUS_EXISTS;
        /* a directory is never replaced, and neither is a file by a directory. */
        if (S_ISDIR(there.st_mode) || S_ISDIR(from.st_mode))
            return MIME_HC_STATUS_ACCESS_DENIED;
    }
    if (!strcmp(src->host_path, target))
        return MIME_HC_STATUS_OK;
    size_t from_length = strlen(src->host_path);
    if (S_ISDIR(from.st_mode) && !strncmp(target, src->host_path, from_length) && target[from_length] == '/')
        return MIME_HC_STATUS_INVALID;
    MimeFsTimes times = {};
    MimeFsStat known;
    if (src->fd >= 0 && mime_fs_fstat(src->fd, &known) == 0)
        mime_fs_times(src->host_path, src->fd, &known, &times);
    mime_fswatch_self(src->host_path, MIME_FSWATCH_MOVE_FROM);
    mime_fswatch_self(target, MIME_FSWATCH_MOVE_TO);
    if (rename(src->host_path, target) != 0) {
        mime_fswatch_self(src->host_path, MIME_FSWATCH_UNDO_MOVE);
        mime_fswatch_self(target, MIME_FSWATCH_UNDO_MOVE);
        return errno_status(errno);
    }
    if (exists && !same && there.st_nlink <= 1)
        mime_fs_times_forget(&there);
    /* the file keeps its creation time, and its change time is now. a name it takes that lost a file lately gets that file's. */
    if (src->fd >= 0) {
        uint64_t tunneled, now = mime_fs_now();
        if (times.creation)
            mime_fs_tunnel_add(src->host_path, times.creation);
        bool tunnel = !exists && mime_fs_tunnel_take(target, &tunneled);
        mime_fs_times_set(target, src->fd, tunnel ? &tunneled : nullptr, &now);
    }
    /* the journal takes its place for good only when the directory says so. */
    if (src->volume == MIME_FS_VOLUME_SYSTEM && is_private_registry(vm, target))
        flush_parent(target);

    char *old = mime_xstrdup(src->host_path);
    sd_changed();
    pthread_mutex_lock(&vm->fs_lock);
    for (uint32_t i = 0; i < vm->fs_handle_slots; i++) {
        MimeFsHandle *fh = *mime_fs_handle_slot(vm, i);
        if (!fh || !fh->host_path)
            continue;
        if (exists && !same && !strcmp(fh->host_path, target)) {
            /* the replaced file lost its name; delete-on-close must not remove its replacement. */
            fh->delete_on_close = false;
        } else if (!strncmp(fh->host_path, old, from_length) &&
                   (fh->host_path[from_length] == '/' || !fh->host_path[from_length])) {
            char moved[MIME_PATH_MAX];
            snprintf(moved, sizeof(moved), "%s%s", target, fh->host_path + from_length);
            mime_fs_handle_moved(fh, moved);
        }
    }
    pthread_mutex_unlock(&vm->fs_lock);
    free(old);
    return MIME_HC_STATUS_OK;
}

/*
 * appends are written through a second descriptor of the file opened with O_APPEND, so the kernel puts every write at
 * the end under the file's own lock: guest writers and host programs that append alike cannot get in each other's
 * way. the offset the data went to is where the descriptor's position ended up, less what was written.
 */
static pthread_mutex_t g_append_lock = PTHREAD_MUTEX_INITIALIZER;

static int open_append_fd(const MimeFsHandle *fh)
{
#ifdef __linux__
    char path[64];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fh->fd);
    return open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
#else
    char path[MIME_PATH_MAX];
    if (fcntl(fh->fd, F_GETPATH, path) < 0)
        return -1;
    return open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
#endif
}

/* the bytes written, or -1 with errno set. */
static ssize_t append_write(MimeFsHandle *fh, const void *buf, size_t length, uint64_t *start)
{
    ssize_t done = 0;
    pthread_mutex_lock(&g_append_lock);
    if (!fh->append_tried) {
        fh->append_tried = true;
        fh->append_fd = open_append_fd(fh);
    }
    if (fh->append_fd >= 0) {
        while ((size_t)done < length) {
            ssize_t part = write(fh->append_fd, (const char *)buf + done, length - (size_t)done);
            if (part < 0 && errno == EINTR)
                continue;
            if (part == 0)
                errno = ENOSPC;
            if (part <= 0) {
                if (done == 0)
                    done = -1;
                break;
            }
            done += part;
        }
        off_t end = done > 0 ? lseek(fh->append_fd, 0, SEEK_CUR) : 0;
        *start = end >= done && done > 0 ? (uint64_t)(end - done) : 0;
    } else {
        /* a file that cannot be opened again is appended to at the size it has, which guest writers still agree on. */
        struct stat st;
        if (fstat(fh->fd, &st) < 0) {
            done = -1;
        } else {
            *start = (uint64_t)st.st_size;
            while ((size_t)done < length) {
                ssize_t part = pwrite(fh->fd, (const char *)buf + done, length - (size_t)done,
                                      (off_t)(*start + (uint64_t)done));
                if (part < 0 && errno == EINTR)
                    continue;
                if (part == 0)
                    errno = ENOSPC;
                if (part <= 0) {
                    if (done == 0)
                        done = -1;
                    break;
                }
                done += part;
            }
        }
    }
    int saved = errno;
    pthread_mutex_unlock(&g_append_lock);
    errno = saved;
    return done;
}

uint64_t mime_fs_hcall(MimeVm *vm, uint64_t nr, uint64_t regs[8])
{
    uint64_t status = MIME_HC_STATUS_OK;
    uint64_t a[8]; /* arguments, regs[1] doubles as the result. */
    memcpy(a, regs, sizeof(a));
    regs[1] = 0;
    switch (nr) {
    case MIME_HC_FS_OPEN: {
        MimeFsOpen *req = mime_vm_phys(vm, a[1], sizeof(MimeFsOpen));
        status = req ? fs_open(vm, req) : MIME_HC_STATUS_INVALID;
        break;
    }
    case MIME_HC_GENUINE_OPEN: {
        /* microsoft's copy of a manifest entry, which the host keeps open, as a read-only handle the guest reads. */
        MimeFsInfo *info = mime_vm_phys(vm, a[2], sizeof(MimeFsInfo));
        char path[MIME_PATH_MAX];
        int fd = info ? mime_genuine_dup((uint32_t)a[1], path, sizeof(path)) : -1;
        if (fd < 0) {
            status = MIME_HC_STATUS_NOT_FOUND;
            break;
        }
        MimeFsStat ms;
        if (mime_fs_fstat(fd, &ms) != 0) {
            close(fd);
            status = MIME_HC_STATUS_NOT_FOUND;
            break;
        }
        MimeFsHandle *fh = mime_xcalloc(1, sizeof(*fh));
        fh->fd = fd;
        fh->volume = MIME_FS_VOLUME_GENUINE;
        fh->no_access_update = true;
        fh->host_path = mime_xstrdup(path);
        uint64_t h = alloc_handle(vm, fh);
        if (!h) {
            close(fd);
            free(fh->host_path);
            free(fh);
            status = MIME_HC_STATUS_NO_MEMORY;
            break;
        }
        const char *name = strrchr(path, '/');
        fill_info(&ms, path, fd, name ? name + 1 : path, info);
        regs[1] = h;
        break;
    }
    case MIME_HC_FS_CLOSE:
        free_handle(vm, a[1]);
        break;
    case MIME_HC_FS_FLUSH: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        if (!fh) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        if (fh->is_link)
            return MIME_HC_STATUS_OK;
        /* the flush takes milliseconds and the other files must not wait for it, so it runs on a duplicate. */
        int fd = dup(fh->fd);
        if (fd < 0) {
            status = errno_status(errno);
            break;
        }
        status = flush_fd(fd, fh->is_dir);
        close(fd);
        return status;
    }
    case MIME_HC_FS_READ:
    case MIME_HC_FS_APPEND:
    case MIME_HC_FS_WRITE: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        void *buf = mime_vm_phys(vm, a[3], a[4]);
        if (!fh || !buf) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        if (fh->is_link) {
            status = nr == MIME_HC_FS_WRITE ? MIME_HC_STATUS_ACCESS_DENIED : MIME_HC_STATUS_OK;
            break;
        }
        if (fh->is_dir) {
            status = MIME_HC_STATUS_IS_DIRECTORY;
            break;
        }
        if (nr != MIME_HC_FS_READ)
            mime_fswatch_self(fh->host_path, MIME_FSWATCH_MODIFY);
        MimeFsStat before = {};
        MimeFsTimes kept = {};
        bool keeping = nr != MIME_HC_FS_READ && (fh->frozen & (MIME_FS_TIME_WRITE | MIME_FS_TIME_CHANGE)) &&
                       mime_fs_fstat(fh->fd, &before) == 0;
        if (keeping)
            mime_fs_times(fh->host_path, fh->fd, &before, &kept);
        ssize_t n;
        if (nr == MIME_HC_FS_READ) {
            do {
                n = pread(fh->fd, buf, (size_t)a[4], (off_t)a[2]);
            } while (n < 0 && errno == EINTR);
        } else if (nr == MIME_HC_FS_APPEND) {
            uint64_t start = 0;
            n = append_write(fh, buf, (size_t)a[4], &start);
            mime_fswatch_self(fh->host_path, MIME_FSWATCH_MODIFY);
            if (n > 0) {
                if (keeping)
                    times_after_write(fh, &before, &kept);
                mime_fs_touch_access(fh, false);
                if ((uint64_t)n < a[4])
                    mime_warn("fs: append of %llu bytes to %s stopped after %lld bytes: %s", (unsigned long long)a[4],
                              fh->host_path, (long long)n, strerror(errno));
            }
            if (n < 0)
                status = errno_status(errno);
            else
                regs[1] = start;
            break;
        } else {
            n = 0;
            /* a write that comes back short is asked again for the rest: the guest takes a short count for a full disk. */
            while ((uint64_t)n < a[4]) {
                ssize_t part = pwrite(fh->fd, (const char *)buf + n, (size_t)(a[4] - (uint64_t)n),
                                      (off_t)(a[2] + (uint64_t)n));
                if (part < 0 && errno == EINTR)
                    continue;
                if (part == 0)
                    errno = ENOSPC;
                if (part <= 0) {
                    if (part < 0 && n == 0)
                        n = -1;
                    break;
                }
                n += part;
            }
            if (n >= 0 && (uint64_t)n < a[4])
                mime_warn("fs: write of %llu bytes at %llu to %s stopped after %lld bytes: %s", (unsigned long long)a[4],
                          (unsigned long long)a[2], fh->host_path, (long long)n, strerror(errno));
            mime_fswatch_self(fh->host_path, MIME_FSWATCH_MODIFY);
            if (n > 0) {
                if (keeping)
                    times_after_write(fh, &before, &kept);
                mime_fs_touch_access(fh, false);
            }
        }
        if (n < 0)
            status = errno_status(errno);
        else
            regs[1] = (uint64_t)n;
        break;
    }
    case MIME_HC_FS_VOLUME_QUERY: {
        MimeFsVolumeInfo *info = mime_vm_phys(vm, a[2], sizeof(*info));
        char root[MIME_PATH_MAX];
        if (!info || !mime_fs_volume_root(vm, (uint32_t)a[1], root, sizeof(root))) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        MimeFsHandle *fh = get_handle(vm, a[3]);
        struct statfs volume;
        if ((fh && fh->volume == a[1] && fh->fd >= 0 ? fstatfs(fh->fd, &volume) : statfs(root[0] ? root : "/", &volume)) != 0) {
            status = errno_status(errno);
            break;
        }
        memset(info, 0, sizeof(*info));
        info->total_units = volume.f_blocks;
        info->available_units = volume.f_bavail;
        info->free_units = volume.f_bfree;
        info->bytes_per_unit = volume.f_bsize;
        break;
    }
    case MIME_HC_FS_QUERY: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        MimeFsInfo *info = mime_vm_phys(vm, a[2], sizeof(MimeFsInfo));
        MimeFsStat st;
        if (!fh || !info) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        if (mime_fs_fstat(fh->fd, &st) != 0) {
            status = errno_status(errno);
            break;
        }
        const char *name = strrchr(fh->host_path, '/');
        fill_info(&st, fh->host_path, fh->fd, name ? name + 1 : fh->host_path, info);
        break;
    }
    case MIME_HC_FS_READDIR: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        if (fh && fh->is_link) {
            regs[1] = 0;
            break;
        }
        /* batch directory entries to avoid one guest exit per entry. */
        uint64_t want = a[4] ? MIME_MIN(a[4], 64u) : 1;
        MimeFsDirEntry *de = mime_vm_phys(vm, a[3], want * sizeof(MimeFsDirEntry));
        if (!fh || !de || !fh->is_dir) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        if (a[2] == 0 || !fh->dir_entries) {
            free(fh->dir_entries);
            fh->dir_entries = nullptr;
            fh->dir_count = 0;
            const uint16_t *pat = (a[2] == 0 && a[5] && a[6] && a[6] <= 260)
                                      ? mime_vm_phys(vm, a[5], a[6] * sizeof(uint16_t))
                                      : nullptr;
            load_dir(vm, fh, pat, pat ? (uint32_t)a[6] : 0);
        }
        uint64_t n = 0;
        while (n < want && a[2] + n < fh->dir_count) {
            de[n] = ((MimeFsDirEntry *)fh->dir_entries)[a[2] + n];
            n++;
        }
        regs[1] = n;
        break;
    }
    case MIME_HC_FS_SET_SIZE: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        if (!fh || fh->is_dir || fh->is_link)
            status = MIME_HC_STATUS_INVALID;
        else {
            mime_fswatch_self(fh->host_path, MIME_FSWATCH_MODIFY);
            MimeFsStat before = {};
            MimeFsTimes kept = {};
            bool keeping = (fh->frozen & (MIME_FS_TIME_WRITE | MIME_FS_TIME_CHANGE)) && mime_fs_fstat(fh->fd, &before) == 0;
            if (keeping)
                mime_fs_times(fh->host_path, fh->fd, &before, &kept);
            if (ftruncate(fh->fd, (off_t)a[2]) != 0) {
                status = errno_status(errno);
            } else if (keeping) {
                times_after_write(fh, &before, &kept);
            } else {
                /* a size set is a write even when the size stays, which the host would not count. */
                struct timespec times[2] = {{.tv_nsec = UTIME_OMIT}, {.tv_nsec = UTIME_NOW}};
                clock_gettime(CLOCK_REALTIME, &times[1]);
                futimens(fh->fd, times);
            }
            mime_fswatch_self(fh->host_path, MIME_FSWATCH_MODIFY);
        }
        break;
    }
    case MIME_HC_FS_SPARSE: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        status = fh ? fs_sparse(vm, fh, a[2], a[3], a[4], a[5], a[6], &regs[1]) : MIME_HC_STATUS_INVALID;
        break;
    }
    case MIME_HC_FS_SET_BASIC: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        status = fh ? fs_set_basic(vm, fh, a[2]) : MIME_HC_STATUS_INVALID;
        if (status == MIME_HC_STATUS_OK && fh->host_path)
            mime_fswatch_self(fh->host_path, MIME_FSWATCH_MODIFY);
        break;
    }
    case MIME_HC_FS_WATCH: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        status = fh && fh->is_dir && fh->host_path ? mime_fswatch_add(vm, fh->host_path, (uint32_t)a[2], (uint32_t)a[3], a[4] != 0)
                                                    : MIME_HC_STATUS_INVALID;
        break;
    }
    case MIME_HC_FS_UNWATCH:
        mime_fswatch_remove((uint32_t)a[1]);
        break;
    case MIME_HC_FS_CHANGES:
        status = mime_fswatch_fetch(vm, a[1], a[2], &regs[1]);
        break;
    case MIME_HC_FS_GET_SD: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        status = fh ? fs_get_sd(vm, fh, a[2], a[3], a[4], &regs[1]) : MIME_HC_STATUS_INVALID;
        break;
    }
    case MIME_HC_FS_SET_SD: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        if (!fh) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        mime_fswatch_self(fh->host_path, MIME_FSWATCH_MODIFY);
        status = fs_set_sd(vm, fh, a[2], a[3]);
        sd_changed();
        mime_fswatch_self(fh->host_path, MIME_FSWATCH_MODIFY);
        break;
    }
    case MIME_HC_FS_DELETE: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        if (!fh)
            status = MIME_HC_STATUS_INVALID;
        else if (a[2] && fh->is_dir && fh->host_path && !dir_empty(fh->host_path))
            status = MIME_HC_STATUS_NOT_EMPTY;
        else
            fh->delete_on_close = a[2] != 0;
        break;
    }
    case MIME_HC_FS_RENAME:
        status = fs_rename(vm, a);
        break;
    case MIME_HC_FS_LINK: {
        MimeFsHandle *src = get_handle(vm, a[1]), *dir = a[2] ? get_handle(vm, a[2]) : nullptr;
        const uint16_t *wide = a[4] && a[4] < 256 ? mime_vm_phys(vm, a[3], a[4] * 2) : nullptr;
        if (!src || (a[2] && !dir) || !wide) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        char leaf[1024];
        mime_utf16_to_utf8(leaf, sizeof(leaf), wide, a[4]);
        uint32_t flags = (uint32_t)a[5];
        status = mime_fs_link(vm, src, dir, leaf, flags, &regs[1]);
        sd_changed();
        if (status == MIME_HC_STATUS_OK && src->host_path)
            mime_fs_times_changed(src->host_path, src->fd);
        break;
    }
    case MIME_HC_FS_SET_REPARSE:
    case MIME_HC_FS_GET_REPARSE:
    case MIME_HC_FS_DELETE_REPARSE: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        if (!fh) {
            status = MIME_HC_STATUS_INVALID;
            break;
        }
        if (nr == MIME_HC_FS_GET_REPARSE) {
            status = mime_fs_reparse_get(vm, fh, a[2]);
            break;
        }
        status = nr == MIME_HC_FS_SET_REPARSE ? mime_fs_reparse_set(vm, fh, a[2])
                                              : mime_fs_reparse_delete(vm, fh, (uint32_t)a[2]);
        sd_changed();
        if (status == MIME_HC_STATUS_OK && fh->host_path)
            mime_fswatch_self(fh->host_path, MIME_FSWATCH_MODIFY);
        break;
    }
    case MIME_HC_FS_OBJECT_ID: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        pthread_mutex_lock(&g_object_id_lock);
        status = fh ? fs_object_id(vm, fh, a[2], a[3] != 0) : MIME_HC_STATUS_INVALID;
        pthread_mutex_unlock(&g_object_id_lock);
        break;
    }
    case MIME_HC_FS_LINKS: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        status = fh ? mime_fs_links(vm, fh, a[2], a[3], &regs[1]) : MIME_HC_STATUS_INVALID;
        break;
    }
    case MIME_HC_FS_MAP: {
        MimeFsHandle *fh = get_handle(vm, a[1]);
        pthread_mutex_lock(WINDOW_LOCK(vm));
        status = fh && !fh->is_dir && !fh->is_link ? mime_window_map(vm, fh->fd, (a[2] & MIME_FS_MAP_WRITABLE) != 0, &regs[1])
                                    : MIME_HC_STATUS_INVALID;
        pthread_mutex_unlock(WINDOW_LOCK(vm));
        if (fh && status == MIME_HC_STATUS_OK && !fh->no_access_update)
            mime_fs_touch_access(fh, false);
        break;
    }
    case MIME_HC_FS_WARM:
#ifdef __linux__
        pthread_mutex_lock(WINDOW_LOCK(vm));
        mime_window_warm(vm, a[1]);
        pthread_mutex_unlock(WINDOW_LOCK(vm));
#endif
        break;
    case MIME_HC_FS_WINDOW_LOST:
#ifdef __linux__
        status = mime_window_lost(vm, a[1]);
#else
        status = MIME_HC_STATUS_UNSUPPORTED;
#endif
        break;
    case MIME_HC_FS_UNMAP:
        pthread_mutex_lock(WINDOW_LOCK(vm));
        status = mime_window_unmap(vm, a[1]);
        pthread_mutex_unlock(WINDOW_LOCK(vm));
        break;
    case MIME_HC_FS_DRIVES:
        status = mime_fs_drives(vm, a[1], a[2], &regs[1]);
        break;
    case MIME_HC_FS_SYNC: {
        char root[MIME_PATH_MAX];
        if (!mime_fs_volume_root(vm, (uint32_t)a[1], root, sizeof(root))) {
          status = MIME_HC_STATUS_INVALID;
          break;
        }
        int fd = open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) {
            status = errno_status(errno);
            break;
        }
#ifdef __linux__
        status = syncfs(fd) == 0 ? MIME_HC_STATUS_OK : errno_status(errno);
#else
        sync();
#endif
        close(fd);
        break;
    }
    default:
        status = MIME_HC_STATUS_UNSUPPORTED;
        break;
    }
    return status;
}

void mime_fs_close_all(MimeVm *vm)
{
    mime_fswatch_stop();
    mime_fs_drives_stop();
    for (uint32_t i = 0; i < vm->fs_handle_slots; i++) {
        MimeFsHandle *fh = get_handle(vm, i + 1);
        if (fh) {
            fh->delete_on_close = false;
            free_handle(vm, i + 1);
        }
    }
    pthread_mutex_lock(WINDOW_LOCK(vm));
    mime_window_unmap_all(vm);
    pthread_mutex_unlock(WINDOW_LOCK(vm));
}
