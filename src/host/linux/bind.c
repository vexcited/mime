#include "../vmm/vmm.h"
#include "ui_internal.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/capability.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

#define MIME_BIND_MAGIC 0x4D424E44u
#define RULE_CAP 128

typedef struct MimeBindReq {
  uint32_t magic;
  uint32_t addrlen;
  struct sockaddr_storage addr;
} MimeBindReq;

typedef struct MimeBindResp {
  uint32_t magic;
  int32_t err;
} MimeBindResp;

typedef struct AllowedRule {
  char process[256];
  bool stream;
  uint16_t port;
} AllowedRule;

typedef struct DeniedRule {
  uint32_t pid;
  bool stream;
  uint16_t port;
} DeniedRule;

static pthread_mutex_t g_bind_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_helper_fd = -1;
static pid_t g_helper_pid = -1;
static uint32_t g_sock_seq;
static bool g_warned_missing;
static AllowedRule g_allowed[RULE_CAP];
static size_t g_allowed_count;
static DeniedRule g_denied[RULE_CAP];
static size_t g_denied_count;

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

static bool drop_privileges(uid_t target_uid, gid_t target_gid)
{
  if (geteuid() == 0 && target_uid != 0) {
    if (prctl(PR_SET_KEEPCAPS, 1, 0, 0, 0) != 0) {
      return false;
    }
    if (setgroups(0, nullptr) != 0) {
      return false;
    }
    if (setgid(target_gid) != 0 || setuid(target_uid) != 0) {
      return false;
    }
    if (getuid() != target_uid || geteuid() != target_uid) {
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

static int connect_helper_socket(const char *path, uid_t expected_uid)
{
  size_t len = strlen(path);
  struct sockaddr_un sa = {.sun_family = AF_UNIX};
  if (!len || len >= sizeof(sa.sun_path)) {
    return -1;
  }
  memcpy(sa.sun_path, path, len + 1);

  int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    return -1;
  }

  if (connect(fd, (const struct sockaddr *)&sa, sizeof(sa)) != 0) {
    close(fd);
    return -1;
  }

  struct ucred cred = {};
  socklen_t cred_len = sizeof(cred);
  if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &cred_len) != 0 ||
      cred.uid != expected_uid) {
    close(fd);
    return -1;
  }

  return fd;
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

static int serve_bind_requests(int conn_fd)
{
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

    ssize_t n = recvmsg(conn_fd, &msg, MSG_CMSG_CLOEXEC);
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
    ssize_t sent = send(conn_fd, &resp, sizeof(resp), MSG_NOSIGNAL);
    if (sent != (ssize_t)sizeof(resp)) {
      return 1;
    }
  }
}

int mime_net_bind_helper(int argc, char **argv)
{
  if (argc < 2 || strcmp(argv[1], "--bind-helper") != 0) {
    return -1;
  }

  signal(SIGPIPE, SIG_IGN);

  bool use_fd = argc == 5 && strcmp(argv[2], "--fd") == 0;
  bool use_socket = argc == 4 && strcmp(argv[2], "--socket") == 0;
  if (!use_fd && !use_socket) {
    return 2;
  }

  uid_t target_uid = getuid();
  gid_t target_gid = getgid();

  if (use_fd) {
    if (getenv("PKEXEC_UID")) {
      return 2;
    }
    unsigned long u = 0, g = 0;
    if (!parse_id(argv[3], &u) || !parse_id(argv[4], &g)) {
      return 2;
    }
    target_uid = (uid_t)u;
    target_gid = (gid_t)g;
  }
  else if (geteuid() == 0 && target_uid == 0) {
    const char *pk = getenv("PKEXEC_UID");
    unsigned long u = 0;
    if (!pk || !parse_id(pk, &u)) {
      return 1;
    }
    target_uid = (uid_t)u;
    struct passwd *pw = getpwuid(target_uid);
    if (!pw) {
      return 1;
    }
    target_gid = pw->pw_gid;
  }

  if (!drop_privileges(target_uid, target_gid)) {
    return 1;
  }

  int conn_fd =
    use_fd ? STDIN_FILENO : connect_helper_socket(argv[3], target_uid);
  if (conn_fd < 0) {
    return 1;
  }

  int rc = serve_bind_requests(conn_fd);
  close(conn_fd);
  return rc;
}

int mime_net_bind_spawn_root(uid_t uid, gid_t gid)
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

  char uid_str[32], gid_str[32];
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

  char *argv[] = {"mime-bind", "--bind-helper", "--fd", uid_str, gid_str,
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

void mime_net_set_bind_fd(int fd)
{
  pthread_mutex_lock(&g_bind_lock);
  if (g_helper_fd >= 0) {
    close(g_helper_fd);
  }
  g_helper_fd = fd;
  g_helper_pid = -1;
  pthread_mutex_unlock(&g_bind_lock);
}

int mime_net_take_bind_fd(void)
{
  pthread_mutex_lock(&g_bind_lock);
  int fd = g_helper_fd;
  g_helper_fd = -1;
  g_helper_pid = -1;
  pthread_mutex_unlock(&g_bind_lock);
  return fd;
}

static bool on_path(const char *name, char *out, size_t size)
{
  const char *path = getenv("PATH");
  while (path && *path) {
    const char *end = strchr(path, ':');
    size_t len = end ? (size_t)(end - path) : strlen(path);
    if (len && (size_t)snprintf(out, size, "%.*s/%s", (int)len, path, name) <
                 size &&
        access(out, X_OK) == 0) {
      return true;
    }
    path = end ? end + 1 : nullptr;
  }
  return false;
}

static bool self_exe(char *out, size_t size)
{
  ssize_t n = readlink("/proc/self/exe", out, size - 1);
  if (n <= 0) {
    return false;
  }
  out[n] = 0;
  return true;
}

static bool is_allowed(const char *process, bool stream, uint16_t port)
{
  for (size_t i = 0; i < g_allowed_count; i++) {
    if (g_allowed[i].stream == stream && g_allowed[i].port == port &&
        strcmp(g_allowed[i].process, process) == 0) {
      return true;
    }
  }
  return false;
}

static void record_allowed(const char *process, bool stream, uint16_t port)
{
  if (is_allowed(process, stream, port)) {
    return;
  }
  if (g_allowed_count == RULE_CAP) {
    memmove(&g_allowed[0], &g_allowed[1], (RULE_CAP - 1) * sizeof(g_allowed[0]));
    g_allowed_count--;
  }
  AllowedRule *r = &g_allowed[g_allowed_count++];
  mime_strlcpy(r->process, process, sizeof(r->process));
  r->stream = stream;
  r->port = port;
}

static bool is_denied(uint32_t pid, bool stream, uint16_t port)
{
  for (size_t i = 0; i < g_denied_count; i++) {
    if (g_denied[i].pid == pid && g_denied[i].stream == stream &&
        g_denied[i].port == port) {
      return true;
    }
  }
  return false;
}

static void record_denied(uint32_t pid, bool stream, uint16_t port)
{
  if (is_denied(pid, stream, port)) {
    return;
  }
  if (g_denied_count == RULE_CAP) {
    memmove(&g_denied[0], &g_denied[1], (RULE_CAP - 1) * sizeof(g_denied[0]));
    g_denied_count--;
  }
  g_denied[g_denied_count++] = (DeniedRule){
    .pid = pid,
    .stream = stream,
    .port = port,
  };
}

static void close_helper(void)
{
  if (g_helper_fd >= 0) {
    close(g_helper_fd);
    g_helper_fd = -1;
  }
  if (g_helper_pid > 0) {
    int status = 0;
    for (int i = 0; i < 20; i++) {
      pid_t r = waitpid(g_helper_pid, &status, WNOHANG);
      if (r == g_helper_pid || (r < 0 && errno != EINTR)) {
        g_helper_pid = -1;
        return;
      }
      usleep(5000);
    }
    kill(g_helper_pid, SIGTERM);
    while (waitpid(g_helper_pid, &status, 0) < 0 && errno == EINTR) {
    }
    g_helper_pid = -1;
  }
}

static bool spawn_pkexec(void)
{
  char pkexec[MIME_PATH_MAX], exe[MIME_PATH_MAX];
  if (!on_path("pkexec", pkexec, sizeof(pkexec)) ||
      !self_exe(exe, sizeof(exe))) {
    return false;
  }

  const char *run = getenv("XDG_RUNTIME_DIR");
  char fallback[64];
  if (!run || !*run) {
    snprintf(fallback, sizeof(fallback), "/run/user/%u", (unsigned)getuid());
    run = access(fallback, W_OK) == 0 ? fallback : "/tmp";
  }

  struct sockaddr_un sa = {.sun_family = AF_UNIX};
  int len = snprintf(sa.sun_path, sizeof(sa.sun_path), "%s/mime-bind-%d-%u.sock",
                     run, (int)getpid(), ++g_sock_seq);
  if (len <= 0 || (size_t)len >= sizeof(sa.sun_path)) {
    return false;
  }

  int listen_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  if (listen_fd < 0) {
    return false;
  }

  unlink(sa.sun_path);
  if (bind(listen_fd, (const struct sockaddr *)&sa, sizeof(sa)) != 0 ||
      chmod(sa.sun_path, 0600) != 0 || listen(listen_fd, 1) != 0) {
    unlink(sa.sun_path);
    close(listen_fd);
    return false;
  }

  char *argv[] = {pkexec, exe, "--bind-helper", "--socket", sa.sun_path,
                  nullptr};
  pid_t pid = -1;
  int r = posix_spawn(&pid, pkexec, nullptr, nullptr, argv, environ);
  if (r != 0) {
    unlink(sa.sun_path);
    close(listen_fd);
    return false;
  }

  int conn_fd = -1;
  for (;;) {
    struct pollfd pfd = {.fd = listen_fd, .events = POLLIN};
    int pr = poll(&pfd, 1, 100);
    if (pr > 0 && (pfd.revents & POLLIN)) {
      conn_fd = accept4(listen_fd, nullptr, nullptr, SOCK_CLOEXEC);
      break;
    }
    if (pr < 0 && errno != EINTR) {
      break;
    }
    int status = 0;
    pid_t wr = waitpid(pid, &status, WNOHANG);
    if (wr == pid) {
      pid = -1;
      break;
    }
  }

  unlink(sa.sun_path);
  close(listen_fd);

  if (conn_fd < 0) {
    if (pid > 0) {
      kill(pid, SIGTERM);
      while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
      }
    }
    return false;
  }

  g_helper_fd = conn_fd;
  g_helper_pid = pid;
  return true;
}

static bool send_bind(int target_fd, const struct sockaddr_storage *ss,
                      uint32_t addrlen, int *out_err)
{
  MimeBindReq req = {
    .magic = MIME_BIND_MAGIC,
    .addrlen = addrlen,
    .addr = *ss,
  };
  struct iovec iov = {.iov_base = &req, .iov_len = sizeof(req)};
  union {
    char buf[CMSG_SPACE(sizeof(int))];
    struct cmsghdr align;
  } control = {};
  struct msghdr msg = {
    .msg_iov = &iov,
    .msg_iovlen = 1,
    .msg_control = control.buf,
    .msg_controllen = sizeof(control.buf),
  };

  struct cmsghdr *c = CMSG_FIRSTHDR(&msg);
  c->cmsg_level = SOL_SOCKET;
  c->cmsg_type = SCM_RIGHTS;
  c->cmsg_len = CMSG_LEN(sizeof(int));
  memcpy(CMSG_DATA(c), &target_fd, sizeof(int));

  ssize_t sent;
  while ((sent = sendmsg(g_helper_fd, &msg, MSG_NOSIGNAL)) < 0 &&
         errno == EINTR) {
  }
  if (sent != (ssize_t)sizeof(req)) {
    return false;
  }

  MimeBindResp resp = {};
  ssize_t got;
  while ((got = recv(g_helper_fd, &resp, sizeof(resp), 0)) < 0 &&
         errno == EINTR) {
  }
  if (got != (ssize_t)sizeof(resp) || resp.magic != MIME_BIND_MAGIC) {
    return false;
  }

  *out_err = resp.err;
  return true;
}

static void describe_addr(const struct sockaddr_storage *ss, char *out,
                          size_t size)
{
  if (ss->ss_family == AF_INET) {
    const struct sockaddr_in *s4 = (const struct sockaddr_in *)ss;
    uint32_t ip = ntohl(s4->sin_addr.s_addr);
    if (ip == INADDR_LOOPBACK) {
      mime_strlcpy(out, "localhost", size);
      return;
    }
    if (ip == INADDR_ANY) {
      mime_strlcpy(out, "all interfaces", size);
      return;
    }
    inet_ntop(AF_INET, &s4->sin_addr, out, (socklen_t)size);
    return;
  }

  const struct sockaddr_in6 *s6 = (const struct sockaddr_in6 *)ss;
  if (IN6_IS_ADDR_LOOPBACK(&s6->sin6_addr)) {
    mime_strlcpy(out, "localhost", size);
    return;
  }
  if (IN6_IS_ADDR_UNSPECIFIED(&s6->sin6_addr)) {
    mime_strlcpy(out, "all interfaces", size);
    return;
  }
  inet_ntop(AF_INET6, &s6->sin6_addr, out, (socklen_t)size);
}

static uint16_t addr_port(const struct sockaddr_storage *ss, uint32_t addrlen)
{
  if (ss->ss_family == AF_INET && addrlen == sizeof(struct sockaddr_in)) {
    return ntohs(((const struct sockaddr_in *)ss)->sin_port);
  }
  if (ss->ss_family == AF_INET6 && addrlen == sizeof(struct sockaddr_in6)) {
    return ntohs(((const struct sockaddr_in6 *)ss)->sin6_port);
  }
  return 0;
}

int mime_net_privileged_bind(int fd, const void *addr, uint32_t addrlen,
                             bool stream, uint32_t pid, const char *process)
{
  if (!addr || addrlen > sizeof(struct sockaddr_storage)) {
    return EACCES;
  }

  struct sockaddr_storage ss = {};
  memcpy(&ss, addr, addrlen);
  uint16_t port = addr_port(&ss, addrlen);
  if (port == 0 || port >= 1024) {
    return EACCES;
  }

  const char *name = (process && *process) ? process : "A Windows program";

  pthread_mutex_lock(&g_bind_lock);

  bool allowed = is_allowed(name, stream, port);
  if (!allowed && is_denied(pid, stream, port)) {
    pthread_mutex_unlock(&g_bind_lock);
    return EACCES;
  }

  bool needs_pkexec = g_helper_fd < 0;
  if (needs_pkexec) {
    char pkexec[MIME_PATH_MAX];
    if (!on_path("pkexec", pkexec, sizeof(pkexec))) {
      if (!g_warned_missing) {
        g_warned_missing = true;
        mime_warn("privileged port %u requires sudo mime up or pkexec", port);
      }
      pthread_mutex_unlock(&g_bind_lock);
      return EACCES;
    }
  }

  if (!allowed) {
    if (!getenv("WAYLAND_DISPLAY") && !getenv("DISPLAY")) {
      pthread_mutex_unlock(&g_bind_lock);
      return EACCES;
    }

    char addr_text[INET6_ADDRSTRLEN];
    describe_addr(&ss, addr_text, sizeof(addr_text));

    char instruction[384];
    snprintf(instruction, sizeof(instruction),
             "Allow %s to listen on port %u?", name, port);

    char content[768];
    if (needs_pkexec) {
      snprintf(
        content, sizeof(content),
        "%s wants to accept %s connections on port %u (%s).\n\n"
        "Administrator authentication will be requested to bind this port.",
        name, stream ? "TCP" : "UDP", port, addr_text);
    }
    else {
      snprintf(content, sizeof(content),
               "%s wants to accept %s connections on port %u (%s).", name,
               stream ? "TCP" : "UDP", port, addr_text);
    }

    int answer = mime_ui_ask("Mime Firewall", instruction, content, "Allow",
                             "Deny");
    if (answer != 0) {
      record_denied(pid, stream, port);
      pthread_mutex_unlock(&g_bind_lock);
      return EACCES;
    }
  }

  int err = EACCES;
  bool ok = false;
  for (int attempt = 0; attempt < 2 && !ok; attempt++) {
    if (g_helper_fd < 0 && !spawn_pkexec()) {
      break;
    }
    if (send_bind(fd, &ss, addrlen, &err)) {
      ok = true;
    }
    else {
      close_helper();
    }
  }

  if (ok) {
    record_allowed(name, stream, port);
  }
  else {
    record_denied(pid, stream, port);
    err = EACCES;
  }

  pthread_mutex_unlock(&g_bind_lock);
  return err;
}

void mime_net_privileged_bind_shutdown(void)
{
  pthread_mutex_lock(&g_bind_lock);
  close_helper();
  g_allowed_count = 0;
  g_denied_count = 0;
  g_warned_missing = false;
  pthread_mutex_unlock(&g_bind_lock);
}
