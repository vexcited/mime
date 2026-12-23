#include "protocol.h"

#include "../firmware.h"
#include "../ipc.h"
#include "../mime_host.h"
#include "../vmm/pci.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/capability.h>
#include <linux/fs.h>
#include <netinet/in.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/swap.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#define MAX_SESSIONS 64
#define MAX_SWAP_FILES 8
#define SWAP_MIN_SIZE (256ull << 20)
#define SWAP_DISK_MIN (4ull << 30)
#define SWAP_POLL_MS 1000
#define SWAP_GRACE_NS 5000000000ull
#define SWAP_RETRY_NS 10000000000ull
#define SHUTDOWN_WAIT_MS (MIME_SHUTDOWN_DEFAULT_MS + 15000u)

#define MIME_BIND_MAGIC 0x4D424E44u

typedef struct MimeBindReq {
  uint32_t magic;
  uint32_t addrlen;
  struct sockaddr_storage addr;
} MimeBindReq;

typedef struct MimeBindResp {
  uint32_t magic;
  int32_t err;
} MimeBindResp;

typedef struct SwapHeader {
  uint8_t boot[1024];
  uint32_t version;
  uint32_t last_page;
  uint32_t bad_pages;
  uint8_t uuid[16];
  char label[16];
} SwapHeader;

typedef struct Meminfo {
  uint64_t total;
  uint64_t avail;
  uint64_t swap_total;
  uint64_t swap_free;
} Meminfo;

typedef struct SwapState {
  int dir_fd;
  unsigned count;
  int fd[MAX_SWAP_FILES];
  char name[MAX_SWAP_FILES][24];
  uint64_t size;
  uint64_t limit;
  uint64_t retry_ns;
  uint64_t idle_since_ns;
} SwapState;

typedef struct Session {
  bool used;
  uid_t uid;
  gid_t gid;
  int session_fd;
  char vm_socket[MIME_PATH_MAX];
} Session;

static bool parse_id(const char *text, unsigned long *out)
{
  if (!text || !*text || text[0] < '0' || text[0] > '9') {
    return false;
  }

  errno = 0;
  char *end = nullptr;
  unsigned long long v = strtoull(text, &end, 10);
  if (errno || !end || *end || v > (unsigned long long)(uid_t)-2) {
    return false;
  }

  *out = (unsigned long)v;
  return true;
}

static bool drop_bind_caps(uid_t uid, gid_t gid)
{
  if (geteuid() == 0 && uid != 0) {
    if (prctl(PR_SET_KEEPCAPS, 1, 0, 0, 0) != 0) {
      return false;
    }
    if (setgroups(0, nullptr) != 0) {
      return false;
    }
    if (setgid(gid) != 0 || setuid(uid) != 0) {
      return false;
    }
    if (getuid() != uid || geteuid() != uid) {
      return false;
    }
  }

  prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0, 0, 0);
  if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
    return false;
  }

  struct __user_cap_header_struct hdr = {
    .version = _LINUX_CAPABILITY_VERSION_3,
    .pid = 0,
  };
  struct __user_cap_data_struct data[2] = {};
  if (syscall(SYS_capget, &hdr, data) != 0) {
    return false;
  }

  uint32_t bit = 1u << CAP_NET_BIND_SERVICE;
  if (!(data[0].permitted & bit)) {
    return false;
  }

  memset(data, 0, sizeof(data));
  data[0].effective = bit;
  data[0].permitted = bit;
  return syscall(SYS_capset, &hdr, data) == 0;
}

static bool validate_bind(int fd, const struct sockaddr_storage *addr,
                          uint32_t addrlen)
{
  int type = 0;
  socklen_t optlen = sizeof(type);
  if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &optlen) != 0) {
    return false;
  }
  if (type != SOCK_STREAM && type != SOCK_DGRAM) {
    return false;
  }

  int domain = 0;
  optlen = sizeof(domain);
  if (getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &domain, &optlen) != 0) {
    return false;
  }
  if (domain != AF_INET && domain != AF_INET6) {
    return false;
  }
  if (addr->ss_family != domain) {
    return false;
  }

  uint16_t port = 0;
  if (domain == AF_INET) {
    if (addrlen != sizeof(struct sockaddr_in)) {
      return false;
    }
    port = ntohs(((const struct sockaddr_in *)addr)->sin_port);
  }
  else {
    if (addrlen != sizeof(struct sockaddr_in6)) {
      return false;
    }
    port = ntohs(((const struct sockaddr_in6 *)addr)->sin6_port);
  }

  return port >= 1 && port < 1024;
}

static int run_bind_helper(int argc, char **argv)
{
  if (argc != 5 || strcmp(argv[1], "--bind-helper") != 0 ||
      strcmp(argv[2], "--fd") != 0) {
    return -1;
  }

  signal(SIGPIPE, SIG_IGN);

  unsigned long u = 0;
  unsigned long g = 0;
  if (!parse_id(argv[3], &u) || !parse_id(argv[4], &g)) {
    return 2;
  }
  if (!drop_bind_caps((uid_t)u, (gid_t)g)) {
    return 1;
  }

  for (;;) {
    MimeBindReq req = {};
    struct iovec iov = {.iov_base = &req, .iov_len = sizeof(req)};
    union {
      char buf[CMSG_SPACE(sizeof(int) * 4)];
      struct cmsghdr align;
    } control = {};
    struct msghdr msg = {
      .msg_iov = &iov,
      .msg_iovlen = 1,
      .msg_control = control.buf,
      .msg_controllen = sizeof(control.buf),
    };

    ssize_t n = recvmsg(STDIN_FILENO, &msg, MSG_CMSG_CLOEXEC);
    if (n == 0) {
      return 0;
    }
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return 1;
    }

    int target_fd = -1;
    int fd_count = 0;
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c;
         c = CMSG_NXTHDR(&msg, c)) {
      if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) {
        continue;
      }
      size_t bytes = c->cmsg_len - CMSG_LEN(0);
      size_t count = bytes / sizeof(int);
      for (size_t i = 0; i < count; i++) {
        int fd = -1;
        memcpy(&fd, CMSG_DATA(c) + i * sizeof(int), sizeof(fd));
        if (fd < 0) {
          continue;
        }
        if (fd_count == 0) {
          target_fd = fd;
        }
        else {
          close(fd);
        }
        fd_count++;
      }
    }

    int32_t err = EINVAL;
    if (!(msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) && fd_count == 1 &&
        n == (ssize_t)sizeof(req) && req.magic == MIME_BIND_MAGIC &&
        validate_bind(target_fd, &req.addr, req.addrlen)) {
      err = bind(target_fd, (const struct sockaddr *)&req.addr, req.addrlen) == 0
              ? 0
              : errno;
    }

    if (target_fd >= 0) {
      close(target_fd);
    }

    MimeBindResp resp = {.magic = MIME_BIND_MAGIC, .err = err};
    ssize_t sent = send(STDIN_FILENO, &resp, sizeof(resp), MSG_NOSIGNAL);
    if (sent != (ssize_t)sizeof(resp)) {
      return 1;
    }
  }
}

static int spawn_bind_helper(uid_t uid, gid_t gid)
{
  char exe[MIME_PATH_MAX];
  ssize_t exe_len = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
  if (exe_len <= 0) {
    return -1;
  }
  exe[exe_len] = 0;

  int sv[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0) {
    return -1;
  }

  char uid_str[32];
  char gid_str[32];
  snprintf(uid_str, sizeof(uid_str), "%lu", (unsigned long)uid);
  snprintf(gid_str, sizeof(gid_str), "%lu", (unsigned long)gid);

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, sv[1], STDIN_FILENO);
  posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null",
                                   O_WRONLY, 0);
  posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);

  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);

  char *argv[] = {"mimed-bind", "--bind-helper", "--fd", uid_str, gid_str,
                  nullptr};
  pid_t pid = -1;
  int r = posix_spawn(&pid, exe, &actions, &attr, argv, environ);
  posix_spawn_file_actions_destroy(&actions);
  posix_spawnattr_destroy(&attr);
  close(sv[1]);

  if (r != 0) {
    close(sv[0]);
    return -1;
  }

  return sv[0];
}

static void sd_notify_send(const char *msg)
{
  const char *addr_env = getenv("NOTIFY_SOCKET");
  if (!addr_env || !*addr_env) {
    return;
  }

  struct sockaddr_un sa = {.sun_family = AF_UNIX};
  size_t len = strlen(addr_env);
  if (len >= sizeof(sa.sun_path)) {
    return;
  }

  socklen_t sa_len = 0;
  if (addr_env[0] == '@') {
    sa.sun_path[0] = 0;
    memcpy(sa.sun_path + 1, addr_env + 1, len - 1);
    sa_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len);
  }
  else {
    memcpy(sa.sun_path, addr_env, len + 1);
    sa_len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len + 1);
  }

  int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    return;
  }

  sendto(fd, msg, strlen(msg), MSG_NOSIGNAL, (const struct sockaddr *)&sa,
         sa_len);
  close(fd);
}

static uint64_t memory_floor(uint64_t total)
{
  return MIME_MAX(640ull << 20, total / 100 * 6);
}

static bool read_meminfo(Meminfo *m)
{
  FILE *f = fopen("/proc/meminfo", "r");
  if (!f) {
    return false;
  }

  char line[128];
  unsigned long long v = 0;
  *m = (Meminfo){};
  while (fgets(line, sizeof(line), f)) {
    if (sscanf(line, "MemTotal: %llu kB", &v) == 1) {
      m->total = (uint64_t)v << 10;
    }
    else if (sscanf(line, "MemAvailable: %llu kB", &v) == 1) {
      m->avail = (uint64_t)v << 10;
    }
    else if (sscanf(line, "SwapTotal: %llu kB", &v) == 1) {
      m->swap_total = (uint64_t)v << 10;
    }
    else if (sscanf(line, "SwapFree: %llu kB", &v) == 1) {
      m->swap_free = (uint64_t)v << 10;
    }
  }

  fclose(f);
  return m->total != 0;
}

static void swap_file_name(unsigned index, char *out, size_t size)
{
  if (index) {
    snprintf(out, size, "pagefile%u.sys", index);
  }
  else {
    snprintf(out, size, "pagefile.sys");
  }
}

static uint64_t swap_initial_size(uint64_t ram)
{
  return MIME_MIN(ram / 8, 32ull << 30);
}

static uint64_t swap_max_size(int dir_fd, uint64_t ram)
{
  struct statvfs fs;
  if (fstatvfs(dir_fd, &fs) != 0) {
    return 0;
  }
  return MIME_MIN(MIME_MAX(3 * ram, 4ull << 30),
                  (uint64_t)fs.f_blocks * fs.f_frsize / 8);
}

static uint64_t swap_disk_room(int dir_fd)
{
  struct statvfs fs;
  if (fstatvfs(dir_fd, &fs) != 0) {
    return 0;
  }
  uint64_t avail = (uint64_t)fs.f_bavail * fs.f_frsize;
  return avail > SWAP_DISK_MIN ? avail - SWAP_DISK_MIN : 0;
}

static bool swap_file_ours(int fd)
{
  struct stat st;
  return fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == 0 &&
         st.st_nlink == 1 && !(st.st_mode & (S_IRWXG | S_IRWXO));
}

static void swap_drop_file(int dir_fd, const char *name, int fd)
{
  char path[64];
  snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
  swapoff(path);
  unlinkat(dir_fd, name, 0);
}

static void swap_drop_stale(int dir_fd)
{
  for (unsigned i = 0; i < MAX_SWAP_FILES; i++) {
    char name[24];
    swap_file_name(i, name, sizeof(name));
    int fd = openat(dir_fd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
      continue;
    }
    if (swap_file_ours(fd)) {
      swap_drop_file(dir_fd, name, fd);
    }
    close(fd);
  }
}

static bool swap_write_header(int fd, uint64_t size)
{
  long page = sysconf(_SC_PAGESIZE);
  if (page < 4096 || size < (uint64_t)page * 10) {
    return false;
  }

  uint8_t *buf = calloc(1, (size_t)page);
  if (!buf) {
    return false;
  }

  SwapHeader *h = (SwapHeader *)buf;
  h->version = 1;
  h->last_page = (uint32_t)(size / (uint64_t)page - 1);
  if (getrandom(h->uuid, sizeof(h->uuid), 0) != (ssize_t)sizeof(h->uuid)) {
    free(buf);
    return false;
  }
  h->uuid[6] = (h->uuid[6] & 0x0F) | 0x40;
  h->uuid[8] = (h->uuid[8] & 0x3F) | 0x80;
  memcpy(h->label, "mime-pagefile", 13);
  memcpy(buf + page - 10, "SWAPSPACE2", 10);

  bool ok = pwrite(fd, buf, (size_t)page, 0) == (ssize_t)page;
  free(buf);
  return ok;
}

static bool swap_add_file(SwapState *s, uint64_t want)
{
  if (s->dir_fd < 0 || s->count >= MAX_SWAP_FILES) {
    return false;
  }

  long page = sysconf(_SC_PAGESIZE);
  if (page < 4096) {
    return false;
  }

  uint64_t room = swap_disk_room(s->dir_fd);
  uint64_t size = MIME_ALIGN_DOWN(MIME_MIN(want, room), (uint64_t)page);
  if (size < SWAP_MIN_SIZE) {
    return false;
  }

  char name[24];
  swap_file_name(s->count, name, sizeof(name));
  unlinkat(s->dir_fd, name, 0);

  int fd = openat(s->dir_fd, name,
                  O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) {
    return false;
  }

  int flags = 0;
  if (ioctl(fd, FS_IOC_GETFLAGS, &flags) == 0) {
    flags |= FS_NOCOW_FL;
    ioctl(fd, FS_IOC_SETFLAGS, &flags);
  }

  bool ok = fallocate(fd, 0, 0, (off_t)size) == 0 &&
            swap_write_header(fd, size) && fsync(fd) == 0;
  if (ok) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
    ok = swapon(path, 0) == 0;
  }

  if (!ok) {
    unlinkat(s->dir_fd, name, 0);
    close(fd);
    return false;
  }

  s->fd[s->count] = fd;
  mime_strlcpy(s->name[s->count], name, sizeof(s->name[s->count]));
  s->count++;
  s->size += size;
  return true;
}

static void swap_ensure_initial(SwapState *s)
{
  if (s->dir_fd < 0 || s->count > 0) {
    return;
  }

  Meminfo m;
  if (!read_meminfo(&m)) {
    return;
  }

  s->limit = swap_max_size(s->dir_fd, m.total);
  uint64_t want = swap_initial_size(m.total);
  want = want > m.swap_total ? want - m.swap_total : 0;
  if (want >= SWAP_MIN_SIZE) {
    swap_add_file(s, MIME_MIN(want, s->limit));
  }
}

static void swap_maybe_grow(SwapState *s)
{
  if (s->dir_fd < 0) {
    return;
  }

  Meminfo m;
  uint64_t now = mime_now_ns();
  if (now < s->retry_ns || s->size >= s->limit || !read_meminfo(&m)) {
    return;
  }

  uint64_t floor = memory_floor(m.total);
  uint64_t limit = m.total + m.swap_total / 2;
  uint64_t room = m.avail + m.swap_free / 2;
  if (limit <= floor || room >= floor + (limit - floor) / 10) {
    return;
  }

  uint64_t step = MIME_MAX(s->size, swap_initial_size(m.total));
  if (!swap_add_file(s, MIME_MIN(step, s->limit - s->size))) {
    s->retry_ns = now + SWAP_RETRY_NS;
  }
}

static void swap_release_all(SwapState *s)
{
  for (unsigned i = 0; i < s->count; i++) {
    swap_drop_file(s->dir_fd, s->name[i], s->fd[i]);
    close(s->fd[i]);
    s->fd[i] = -1;
  }
  s->count = 0;
  s->size = 0;
  s->retry_ns = 0;
  s->idle_since_ns = 0;
}

static int create_memfd_blob(const char *name, const void *data, size_t size)
{
  int fd = memfd_create(name, MFD_CLOEXEC | MFD_ALLOW_SEALING);
  if (fd < 0) {
    return -1;
  }

  const uint8_t *p = data;
  size_t left = size;
  while (left) {
    ssize_t n = write(fd, p, left);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      close(fd);
      return -1;
    }
    p += n;
    left -= (size_t)n;
  }

  if (lseek(fd, 0, SEEK_SET) != 0) {
    close(fd);
    return -1;
  }

  fcntl(fd, F_ADD_SEALS,
        F_SEAL_SEAL | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE);
  return fd;
}

static bool valid_socket_path(const char *path)
{
  if (!path || path[0] != '/') {
    return false;
  }
  if (strstr(path, "/../") || strstr(path, "/..") == path + strlen(path) - 3) {
    return false;
  }
  return strlen(path) < sizeof(((struct sockaddr_un *)0)->sun_path);
}

static bool caller_allowed(uid_t uid)
{
  if (uid == 0) {
    return true;
  }
  if (uid < 1000) {
    return false;
  }
  return getpwuid(uid) != nullptr;
}

static bool send_prepare_reply(int conn_fd, const MimedPrepareResp *resp,
                               const int *fds, int fd_count)
{
  struct iovec iov = {.iov_base = (void *)resp, .iov_len = sizeof(*resp)};
  union {
    char buf[CMSG_SPACE(sizeof(int) * 8)];
    struct cmsghdr align;
  } control = {};
  struct msghdr msg = {
    .msg_iov = &iov,
    .msg_iovlen = 1,
  };

  if (fd_count > 0) {
    msg.msg_control = control.buf;
    msg.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)fd_count);
    struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)fd_count);
    memcpy(CMSG_DATA(c), fds, sizeof(int) * (size_t)fd_count);
  }

  ssize_t sent;
  while ((sent = sendmsg(conn_fd, &msg, MSG_NOSIGNAL)) < 0 && errno == EINTR) {
  }
  return sent == (ssize_t)sizeof(*resp);
}

static int find_free_session(const Session *sessions)
{
  for (int i = 0; i < MAX_SESSIONS; i++) {
    if (!sessions[i].used) {
      return i;
    }
  }
  return -1;
}

static int active_session_count(const Session *sessions)
{
  int n = 0;
  for (int i = 0; i < MAX_SESSIONS; i++) {
    if (sessions[i].used) {
      n++;
    }
  }
  return n;
}

static void handle_client(int conn_fd, Session *sessions, SwapState *swap)
{
  struct ucred cred = {};
  socklen_t cred_len = sizeof(cred);
  MimedPrepareResp resp = {.magic = MIMED_MAGIC, .version = MIMED_VERSION};

  if (getsockopt(conn_fd, SOL_SOCKET, SO_PEERCRED, &cred, &cred_len) != 0 ||
      !caller_allowed(cred.uid)) {
    resp.status = EACCES;
    mime_strlcpy(resp.error, "caller is not permitted to use mimed",
                 sizeof(resp.error));
    send_prepare_reply(conn_fd, &resp, nullptr, 0);
    return;
  }

  MimedPrepareReq req = {};
  ssize_t n;
  while ((n = recv(conn_fd, &req, sizeof(req), 0)) < 0 && errno == EINTR) {
  }
  if (n != (ssize_t)sizeof(req) || req.magic != MIMED_MAGIC ||
      req.version != MIMED_VERSION || req.type != MIMED_REQ_PREPARE) {
    resp.status = EINVAL;
    mime_strlcpy(resp.error, "invalid prepare request", sizeof(resp.error));
    send_prepare_reply(conn_fd, &resp, nullptr, 0);
    return;
  }

  req.vm_socket[sizeof(req.vm_socket) - 1] = 0;
  req.lockfile[sizeof(req.lockfile) - 1] = 0;

  if (!valid_socket_path(req.vm_socket)) {
    resp.status = EINVAL;
    mime_strlcpy(resp.error, "invalid machine socket path", sizeof(resp.error));
    send_prepare_reply(conn_fd, &resp, nullptr, 0);
    return;
  }

  int slot = find_free_session(sessions);
  if (slot < 0) {
    resp.status = EAGAIN;
    mime_strlcpy(resp.error, "too many active Mime machines",
                 sizeof(resp.error));
    send_prepare_reply(conn_fd, &resp, nullptr, 0);
    return;
  }

  int tpm_fd = open("/dev/tpmrm0", O_RDWR | O_CLOEXEC);
  MimeFirmware *fw = nullptr;
  size_t fw_size = 0;
  if (!mime_firmware_build(&fw, &fw_size, tpm_fd >= 0)) {
    if (tpm_fd >= 0) {
      close(tpm_fd);
    }
    resp.status = EIO;
    mime_strlcpy(resp.error, "cannot read host firmware tables",
                 sizeof(resp.error));
    send_prepare_reply(conn_fd, &resp, nullptr, 0);
    return;
  }

  MimePciCapture *pci = nullptr;
  size_t pci_size = 0;
  if (!mime_pci_capture(&pci, &pci_size)) {
    free(fw);
    if (tpm_fd >= 0) {
      close(tpm_fd);
    }
    resp.status = EIO;
    mime_strlcpy(resp.error, "cannot read host PCI configuration",
                 sizeof(resp.error));
    send_prepare_reply(conn_fd, &resp, nullptr, 0);
    return;
  }

  int fw_fd = create_memfd_blob("mime-firmware", fw, fw_size);
  int pci_fd = create_memfd_blob("mime-pci", pci, pci_size);
  free(fw);
  free(pci);

  if (fw_fd < 0 || pci_fd < 0) {
    if (fw_fd >= 0) {
      close(fw_fd);
    }
    if (pci_fd >= 0) {
      close(pci_fd);
    }
    if (tpm_fd >= 0) {
      close(tpm_fd);
    }
    resp.status = ENOMEM;
    mime_strlcpy(resp.error, "cannot allocate hardware table buffer",
                 sizeof(resp.error));
    send_prepare_reply(conn_fd, &resp, nullptr, 0);
    return;
  }

  int sess_pair[2] = {-1, -1};
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sess_pair) != 0) {
    resp.status = errno;
    close(fw_fd);
    close(pci_fd);
    if (tpm_fd >= 0) {
      close(tpm_fd);
    }
    mime_strlcpy(resp.error, "cannot create session channel",
                 sizeof(resp.error));
    send_prepare_reply(conn_fd, &resp, nullptr, 0);
    return;
  }

  int bind_fd = spawn_bind_helper(cred.uid, cred.gid);

  swap->idle_since_ns = 0;
  swap_ensure_initial(swap);

  int out_fds[5];
  int out_count = 0;
  resp.status = 0;
  resp.fw_size = (uint32_t)fw_size;
  resp.pci_size = (uint32_t)pci_size;

  resp.fd_mask |= MIMED_FD_FIRMWARE;
  out_fds[out_count++] = fw_fd;
  resp.fd_mask |= MIMED_FD_PCI;
  out_fds[out_count++] = pci_fd;

  if (tpm_fd >= 0) {
    resp.fd_mask |= MIMED_FD_TPM;
    out_fds[out_count++] = tpm_fd;
  }
  if (bind_fd >= 0) {
    resp.fd_mask |= MIMED_FD_BIND;
    out_fds[out_count++] = bind_fd;
  }

  resp.fd_mask |= MIMED_FD_SESSION;
  out_fds[out_count++] = sess_pair[1];

  bool sent = send_prepare_reply(conn_fd, &resp, out_fds, out_count);

  close(fw_fd);
  close(pci_fd);
  if (tpm_fd >= 0) {
    close(tpm_fd);
  }
  if (bind_fd >= 0) {
    close(bind_fd);
  }
  close(sess_pair[1]);

  if (!sent) {
    close(sess_pair[0]);
    return;
  }

  sessions[slot] = (Session){
    .used = true,
    .uid = cred.uid,
    .gid = cred.gid,
    .session_fd = sess_pair[0],
  };
  mime_strlcpy(sessions[slot].vm_socket, req.vm_socket,
               sizeof(sessions[slot].vm_socket));
  mime_info("registered machine for uid %u (%s)", (unsigned)cred.uid,
            sessions[slot].vm_socket);
}

static int connect_verified_vm(const Session *s)
{
  struct stat st;
  if (lstat(s->vm_socket, &st) != 0 || !S_ISSOCK(st.st_mode) ||
      st.st_uid != s->uid) {
    return -1;
  }

  int fd = mime_ipc_connect(s->vm_socket);
  if (fd < 0) {
    return -1;
  }

  struct ucred peer = {};
  socklen_t len = sizeof(peer);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) != 0 ||
      peer.uid != s->uid) {
    close(fd);
    return -1;
  }

  return fd;
}

static void shutdown_sessions(Session *sessions)
{
  int stop_fds[MAX_SESSIONS];
  for (int i = 0; i < MAX_SESSIONS; i++) {
    stop_fds[i] = -1;
    if (!sessions[i].used) {
      continue;
    }

    int fd = connect_verified_vm(&sessions[i]);
    if (fd < 0) {
      continue;
    }

    MimeIpcStop stop = {.flags = 0, .timeout_ms = 0};
    if (mime_ipc_send(fd, MIME_IPC_STOP, &stop, sizeof(stop))) {
      mime_info("requested clean shutdown for uid %u",
                (unsigned)sessions[i].uid);
      stop_fds[i] = fd;
    }
    else {
      close(fd);
    }
  }

  uint64_t deadline = mime_now_ns() + (uint64_t)SHUTDOWN_WAIT_MS * 1000000ull;

  for (;;) {
    struct pollfd pfds[MAX_SESSIONS];
    int map[MAX_SESSIONS];
    int count = 0;

    for (int i = 0; i < MAX_SESSIONS; i++) {
      if (!sessions[i].used) {
        continue;
      }
      pfds[count] = (struct pollfd){
        .fd = sessions[i].session_fd,
        .events = POLLIN | POLLHUP | POLLERR,
      };
      map[count++] = i;
    }

    if (count == 0) {
      break;
    }

    uint64_t now = mime_now_ns();
    if (now >= deadline) {
      mime_warn("timed out waiting for %d machine(s) to shut down", count);
      break;
    }

    int timeout_ms = (int)((deadline - now) / 1000000ull);
    if (timeout_ms > 500) {
      timeout_ms = 500;
    }

    int pr = poll(pfds, (nfds_t)count, timeout_ms);
    if (pr <= 0) {
      continue;
    }

    for (int k = 0; k < count; k++) {
      if (!(pfds[k].revents & (POLLIN | POLLHUP | POLLERR))) {
        continue;
      }

      int idx = map[k];
      char buf[16];
      ssize_t got = recv(sessions[idx].session_fd, buf, sizeof(buf),
                         MSG_DONTWAIT);
      if (got <= 0) {
        close(sessions[idx].session_fd);
        sessions[idx].used = false;
        if (stop_fds[idx] >= 0) {
          close(stop_fds[idx]);
          stop_fds[idx] = -1;
        }
      }
    }
  }

  for (int i = 0; i < MAX_SESSIONS; i++) {
    if (stop_fds[i] >= 0) {
      close(stop_fds[i]);
    }
    if (sessions[i].used) {
      close(sessions[i].session_fd);
      sessions[i].used = false;
    }
  }
}

static bool make_parent_dir(const char *path, mode_t mode)
{
  char dir[MIME_PATH_MAX];
  mime_strlcpy(dir, path, sizeof(dir));
  char *slash = strrchr(dir, '/');
  if (!slash || slash == dir) {
    return true;
  }
  *slash = 0;
  return mime_mkdir_p(dir, mode);
}

static int listen_mimed_socket(const char *path)
{
  if (!make_parent_dir(path, 0755)) {
    mime_error("cannot create socket directory for %s: %s", path,
               strerror(errno));
    return -1;
  }

  unlink(path);

  int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    mime_error("cannot create socket: %s", strerror(errno));
    return -1;
  }

  struct sockaddr_un sa = {.sun_family = AF_UNIX};
  if (strlen(path) >= sizeof(sa.sun_path)) {
    close(fd);
    mime_error("socket path too long: %s", path);
    return -1;
  }
  mime_strlcpy(sa.sun_path, path, sizeof(sa.sun_path));

  if (bind(fd, (const struct sockaddr *)&sa, sizeof(sa)) != 0 ||
      chmod(path, 0666) != 0 || listen(fd, 16) != 0) {
    mime_error("cannot listen on %s: %s", path, strerror(errno));
    close(fd);
    unlink(path);
    return -1;
  }

  return fd;
}

static void print_usage(void)
{
  printf("Usage: mimed [--socket <path>] [--state-dir <path>]\n");
}

int main(int argc, char **argv)
{
  int bind_rc = run_bind_helper(argc, argv);
  if (bind_rc >= 0) {
    return bind_rc;
  }

  const char *socket_path = MIMED_SOCKET_PATH;
  const char *state_dir = MIMED_STATE_DIR;

  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
      print_usage();
      return 0;
    }
    if (!strcmp(argv[i], "--version") || !strcmp(argv[i], "-v")) {
      printf("mimed %s\n", MIME_VERSION_STRING);
      return 0;
    }
    if (!strcmp(argv[i], "--socket") && i + 1 < argc) {
      socket_path = argv[++i];
    }
    else if (!strcmp(argv[i], "--state-dir") && i + 1 < argc) {
      state_dir = argv[++i];
    }
    else {
      print_usage();
      return 2;
    }
  }

  mime_log_set_prefix("mimed");

  if (geteuid() != 0) {
    mime_error("mimed must run as root");
    return 1;
  }

  signal(SIGPIPE, SIG_IGN);

  sigset_t sigmask;
  sigemptyset(&sigmask);
  sigaddset(&sigmask, SIGTERM);
  sigaddset(&sigmask, SIGINT);
  sigaddset(&sigmask, SIGCHLD);
  if (sigprocmask(SIG_BLOCK, &sigmask, nullptr) != 0) {
    mime_error("cannot block signals: %s", strerror(errno));
    return 1;
  }

  int sig_fd = signalfd(-1, &sigmask, SFD_NONBLOCK | SFD_CLOEXEC);
  if (sig_fd < 0) {
    mime_error("cannot create signalfd: %s", strerror(errno));
    return 1;
  }

  SwapState swap = {.dir_fd = -1};
  if (mime_mkdir_p(state_dir, 0700)) {
    chmod(state_dir, 0700);
    swap.dir_fd = open(state_dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW |
                                    O_CLOEXEC);
    if (swap.dir_fd >= 0) {
      swap_drop_stale(swap.dir_fd);
    }
  }

  int listen_fd = listen_mimed_socket(socket_path);
  if (listen_fd < 0) {
    if (swap.dir_fd >= 0) {
      close(swap.dir_fd);
    }
    close(sig_fd);
    return 1;
  }

  Session sessions[MAX_SESSIONS] = {};
  sd_notify_send("READY=1");
  mime_info("listening on %s", socket_path);

  bool stopping = false;
  while (!stopping) {
    struct pollfd pfds[2 + MAX_SESSIONS];
    int map[MAX_SESSIONS];
    int count = 0;

    pfds[count++] = (struct pollfd){.fd = listen_fd, .events = POLLIN};
    pfds[count++] = (struct pollfd){.fd = sig_fd, .events = POLLIN};

    int active = 0;
    for (int i = 0; i < MAX_SESSIONS; i++) {
      if (!sessions[i].used) {
        continue;
      }
      map[active] = i;
      pfds[count++] = (struct pollfd){
        .fd = sessions[i].session_fd,
        .events = POLLIN | POLLHUP | POLLERR,
      };
      active++;
    }

    int timeout_ms = -1;
    if (active > 0 && swap.dir_fd >= 0) {
      timeout_ms = SWAP_POLL_MS;
    }
    else if (active == 0 && swap.count > 0) {
      uint64_t now = mime_now_ns();
      if (!swap.idle_since_ns) {
        swap.idle_since_ns = now;
      }
      uint64_t elapsed = now - swap.idle_since_ns;
      if (elapsed >= SWAP_GRACE_NS) {
        swap_release_all(&swap);
      }
      else {
        timeout_ms = (int)((SWAP_GRACE_NS - elapsed) / 1000000ull) + 1;
      }
    }

    int pr = poll(pfds, (nfds_t)count, timeout_ms);
    if (pr < 0) {
      if (errno == EINTR) {
        continue;
      }
      break;
    }

    if (pfds[1].revents & POLLIN) {
      struct signalfd_siginfo si;
      while (read(sig_fd, &si, sizeof(si)) == (ssize_t)sizeof(si)) {
        if (si.ssi_signo == SIGCHLD) {
          while (waitpid(-1, nullptr, WNOHANG) > 0) {
          }
        }
        else if (si.ssi_signo == SIGTERM || si.ssi_signo == SIGINT) {
          stopping = true;
        }
      }
    }

    if (stopping) {
      break;
    }

    if (pfds[0].revents & POLLIN) {
      int conn_fd = accept4(listen_fd, nullptr, nullptr, SOCK_CLOEXEC);
      if (conn_fd >= 0) {
        handle_client(conn_fd, sessions, &swap);
        close(conn_fd);
      }
    }

    for (int k = 0; k < active; k++) {
      if (!(pfds[2 + k].revents & (POLLIN | POLLHUP | POLLERR))) {
        continue;
      }
      int idx = map[k];
      char buf[16];
      ssize_t got = recv(sessions[idx].session_fd, buf, sizeof(buf),
                         MSG_DONTWAIT);
      if (got <= 0) {
        mime_info("machine exited for uid %u", (unsigned)sessions[idx].uid);
        close(sessions[idx].session_fd);
        sessions[idx].used = false;
      }
    }

    int remaining = active_session_count(sessions);
    if (remaining > 0) {
      swap_maybe_grow(&swap);
    }
    else if (swap.count > 0 && !swap.idle_since_ns) {
      swap.idle_since_ns = mime_now_ns();
    }
  }

  sd_notify_send("STOPPING=1");
  close(listen_fd);
  unlink(socket_path);

  if (active_session_count(sessions) > 0) {
    shutdown_sessions(sessions);
  }

  swap_release_all(&swap);
  if (swap.dir_fd >= 0) {
    close(swap.dir_fd);
  }
  close(sig_fd);
  return 0;
}
