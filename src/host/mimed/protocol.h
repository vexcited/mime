#ifndef MIME_MIMED_PROTOCOL_H
#define MIME_MIMED_PROTOCOL_H

#include "../mime_host.h"

#include <stdint.h>

#define MIMED_SOCKET_PATH "/run/mimed/mimed.sock"
#define MIMED_STATE_DIR "/var/lib/mimed"
#define MIMED_MAGIC 0x4D494D44u
#define MIMED_VERSION 1u

enum {
  MIMED_REQ_PREPARE = 1,
};

enum {
  MIMED_FD_FIRMWARE = 1u << 0,
  MIMED_FD_PCI = 1u << 1,
  MIMED_FD_TPM = 1u << 2,
  MIMED_FD_BIND = 1u << 3,
  MIMED_FD_SESSION = 1u << 4,
};

typedef struct MimedPrepareReq {
  uint32_t magic;
  uint32_t version;
  uint32_t type;
  uint32_t flags;
  char vm_socket[MIME_PATH_MAX];
  char lockfile[MIME_PATH_MAX];
} MimedPrepareReq;

typedef struct MimedPrepareResp {
  uint32_t magic;
  uint32_t version;
  int32_t status;
  uint32_t fd_mask;
  uint32_t fw_size;
  uint32_t pci_size;
  char error[256];
} MimedPrepareResp;

#endif
