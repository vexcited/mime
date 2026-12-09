#include "mimed.h"

#include <errno.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

static bool tool_on_path(const char *name)
{
  const char *path = getenv("PATH");
  char candidate[MIME_PATH_MAX];
  while (path && *path) {
    const char *end = strchr(path, ':');
    size_t len = end ? (size_t)(end - path) : strlen(path);
    if (len && len + strlen(name) + 2 < sizeof(candidate)) {
      snprintf(candidate, sizeof(candidate), "%.*s/%s", (int)len, path, name);
      if (access(candidate, X_OK) == 0) {
        return true;
      }
    }
    path = end ? end + 1 : nullptr;
  }
  return false;
}

bool mimed_service_installed(void)
{
  static const char *const paths[] = {
    "/etc/systemd/system/mimed.service",
    "/usr/lib/systemd/system/mimed.service",
    "/lib/systemd/system/mimed.service",
    "/run/current-system/sw/lib/systemd/system/mimed.service",
  };
  for (size_t i = 0; i < MIME_ARRAY_COUNT(paths); i++) {
    if (access(paths[i], F_OK) == 0) {
      return true;
    }
  }
  return false;
}

bool mimed_can_activate(void)
{
  return mimed_service_installed() && tool_on_path("pkexec") &&
         tool_on_path("systemctl");
}

bool mimed_activate_service(void)
{
  if (!mimed_can_activate()) {
    return false;
  }

  char *argv[] = {"pkexec", "systemctl", "enable", "--now", "mimed.service",
                  nullptr};
  pid_t pid = -1;
  if (posix_spawnp(&pid, argv[0], nullptr, nullptr, argv, environ) != 0) {
    return false;
  }

  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    return false;
  }

  for (int i = 0; i < 50; i++) {
    if (mimed_available()) {
      return true;
    }
    usleep(100000);
  }
  return false;
}

static int connect_mimed(void)
{
  int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    return -1;
  }

  struct sockaddr_un sa = {.sun_family = AF_UNIX};
  mime_strlcpy(sa.sun_path, MIMED_SOCKET_PATH, sizeof(sa.sun_path));

  if (connect(fd, (const struct sockaddr *)&sa, sizeof(sa)) != 0) {
    close(fd);
    return -1;
  }

  return fd;
}

bool mimed_available(void)
{
  int fd = connect_mimed();
  if (fd < 0) {
    return false;
  }
  close(fd);
  return true;
}

static bool read_fd_blob(int fd, void *out, size_t size)
{
  uint8_t *p = out;
  size_t left = size;
  while (left) {
    ssize_t n = read(fd, p, left);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return false;
    }
    if (n == 0) {
      return false;
    }
    p += n;
    left -= (size_t)n;
  }
  return true;
}

void mimed_lease_close(MimedLease *lease)
{
  if (!lease) {
    return;
  }
  free(lease->firmware);
  free(lease->pci);
  if (lease->tpm_fd >= 0) {
    close(lease->tpm_fd);
  }
  if (lease->bind_fd >= 0) {
    close(lease->bind_fd);
  }
  if (lease->session_fd >= 0) {
    close(lease->session_fd);
  }
  *lease = (MimedLease){.tpm_fd = -1, .bind_fd = -1, .session_fd = -1};
}

bool mimed_prepare(const MimePaths *paths, MimedLease *out, char *err,
                   size_t err_size)
{
  *out = (MimedLease){.tpm_fd = -1, .bind_fd = -1, .session_fd = -1};
  if (err && err_size) {
    err[0] = 0;
  }

  int fd = connect_mimed();
  if (fd < 0) {
    if (err && err_size) {
      snprintf(err, err_size, "cannot connect to mimed at %s",
               MIMED_SOCKET_PATH);
    }
    return false;
  }

  MimedPrepareReq req = {
    .magic = MIMED_MAGIC,
    .version = MIMED_VERSION,
    .type = MIMED_REQ_PREPARE,
  };
  mime_strlcpy(req.vm_socket, paths->socket, sizeof(req.vm_socket));
  mime_strlcpy(req.lockfile, paths->lockfile, sizeof(req.lockfile));

  ssize_t sent;
  while ((sent = send(fd, &req, sizeof(req), MSG_NOSIGNAL)) < 0 &&
         errno == EINTR) {
  }
  if (sent != (ssize_t)sizeof(req)) {
    close(fd);
    if (err && err_size) {
      snprintf(err, err_size, "failed to send request to mimed");
    }
    return false;
  }

  MimedPrepareResp resp = {};
  struct iovec iov = {.iov_base = &resp, .iov_len = sizeof(resp)};
  union {
    char buf[CMSG_SPACE(sizeof(int) * 8)];
    struct cmsghdr align;
  } control = {};
  struct msghdr msg = {
    .msg_iov = &iov,
    .msg_iovlen = 1,
    .msg_control = control.buf,
    .msg_controllen = sizeof(control.buf),
  };

  ssize_t got;
  while ((got = recvmsg(fd, &msg, MSG_CMSG_CLOEXEC)) < 0 && errno == EINTR) {
  }
  close(fd);

  int recv_fds[8];
  int recv_count = 0;
  if (got == (ssize_t)sizeof(resp)) {
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c;
         c = CMSG_NXTHDR(&msg, c)) {
      if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) {
        continue;
      }
      size_t bytes = c->cmsg_len - CMSG_LEN(0);
      size_t count = bytes / sizeof(int);
      for (size_t i = 0; i < count; i++) {
        int f = -1;
        memcpy(&f, CMSG_DATA(c) + i * sizeof(int), sizeof(f));
        if (f < 0) {
          continue;
        }
        if (recv_count < 8) {
          recv_fds[recv_count++] = f;
        }
        else {
          close(f);
        }
      }
    }
  }

  if (got != (ssize_t)sizeof(resp) || resp.magic != MIMED_MAGIC ||
      resp.version != MIMED_VERSION ||
      (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) {
    for (int i = 0; i < recv_count; i++) {
      close(recv_fds[i]);
    }
    if (err && err_size) {
      snprintf(err, err_size, "invalid response from mimed");
    }
    return false;
  }

  if (resp.status != 0) {
    for (int i = 0; i < recv_count; i++) {
      close(recv_fds[i]);
    }
    if (err && err_size) {
      mime_strlcpy(err, resp.error[0] ? resp.error : strerror(resp.status),
                   err_size);
    }
    return false;
  }

  int fw_fd = -1;
  int pci_fd = -1;
  int idx = 0;

  if (resp.fd_mask & MIMED_FD_FIRMWARE) {
    if (idx < recv_count) {
      fw_fd = recv_fds[idx++];
    }
  }
  if (resp.fd_mask & MIMED_FD_PCI) {
    if (idx < recv_count) {
      pci_fd = recv_fds[idx++];
    }
  }
  if (resp.fd_mask & MIMED_FD_TPM) {
    if (idx < recv_count) {
      out->tpm_fd = recv_fds[idx++];
    }
  }
  if (resp.fd_mask & MIMED_FD_BIND) {
    if (idx < recv_count) {
      out->bind_fd = recv_fds[idx++];
    }
  }
  if (resp.fd_mask & MIMED_FD_SESSION) {
    if (idx < recv_count) {
      out->session_fd = recv_fds[idx++];
    }
  }
  while (idx < recv_count) {
    close(recv_fds[idx++]);
  }

  if (fw_fd < 0 || pci_fd < 0 || resp.fw_size < sizeof(MimeFirmware) ||
      resp.fw_size > MIME_FIRMWARE_MAX ||
      resp.pci_size < sizeof(MimePciCapture)) {
    if (fw_fd >= 0) {
      close(fw_fd);
    }
    if (pci_fd >= 0) {
      close(pci_fd);
    }
    mimed_lease_close(out);
    if (err && err_size) {
      snprintf(err, err_size, "incomplete hardware data from mimed");
    }
    return false;
  }

  out->firmware = aligned_alloc(0x1000, MIME_FIRMWARE_MAX);
  out->pci = malloc(resp.pci_size);
  bool ok = out->firmware && out->pci;
  if (ok) {
    memset(out->firmware, 0, MIME_FIRMWARE_MAX);
    ok = read_fd_blob(fw_fd, out->firmware, resp.fw_size) &&
         read_fd_blob(pci_fd, out->pci, resp.pci_size) &&
         out->firmware->magic == MIME_FIRMWARE_MAGIC &&
         out->pci->magic == MIME_PCI_MAGIC;
  }

  close(fw_fd);
  close(pci_fd);

  if (!ok) {
    mimed_lease_close(out);
    if (err && err_size) {
      snprintf(err, err_size, "corrupt hardware data from mimed");
    }
    return false;
  }

  out->firmware_size = resp.fw_size;
  out->pci_size = resp.pci_size;
  return true;
}
