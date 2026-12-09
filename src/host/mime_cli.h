#ifndef MIME_CLI_H
#define MIME_CLI_H

#include "mime_host.h"

int mime_cmd_up(const MimePaths *paths, int argc, char **argv);
int mime_cmd_run(const MimePaths *paths, int argc, char **argv);
int mime_cmd_down(const MimePaths *paths, int argc, char **argv);
int mime_cmd_status(const MimePaths *paths, int argc, char **argv);
int mime_cmd_config(const MimePaths *paths, int argc, char **argv);
int mime_cmd_apps(const MimePaths *paths, int argc, char **argv);
int mime_cmd_uninstall(const MimePaths *paths, int argc, char **argv);
int mime_cmd_features(const MimePaths *paths, int argc, char **argv);
int mime_cmd_setup(const MimePaths *paths, int argc, char **argv);

typedef struct MimeGenuineStatus {
  uint32_t have;
  uint32_t total;
  char build[32];
} MimeGenuineStatus;

int mime_genuine_ensure(const MimePaths *paths, bool verify);
bool mime_genuine_status(const MimePaths *paths, MimeGenuineStatus *out);
void mime_genuine_print_status(const MimePaths *paths);

/* entry point of the background machine process, see instance.h. */
int mime_vmm_main(const MimePaths *paths, int lock_fd);


/* copies the mime system binaries into the C: drive. */
bool mime_prepare_drive(const MimePaths *paths);

#endif
