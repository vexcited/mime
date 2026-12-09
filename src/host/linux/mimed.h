#ifndef MIME_LINUX_MIMED_H
#define MIME_LINUX_MIMED_H

#include "../firmware.h"
#include "../mimed/protocol.h"
#include "../vmm/pci.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct MimedLease {
  MimeFirmware *firmware;
  size_t firmware_size;
  MimePciCapture *pci;
  size_t pci_size;
  int tpm_fd;
  int bind_fd;
  int session_fd;
} MimedLease;

bool mimed_available(void);
bool mimed_service_installed(void);
bool mimed_can_activate(void);
bool mimed_activate_service(void);
bool mimed_prepare(const MimePaths *paths, MimedLease *out, char *err,
                   size_t err_size);
void mimed_lease_close(MimedLease *lease);

#endif
