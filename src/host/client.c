#include "cli_ui.h"
#include "firmware.h"
#include "genuine.h"
#include "identity.h"
#include "instance.h"
#include "invoker.h"
#include "ipc.h"
#include "mime_cli.h"
#include "vmm/pci.h"
#ifdef __linux__
#include "linux/mimed.h"
#include "linux/ui_internal.h"
#include "vmm/vmm.h"
#endif

#include <mime/abi.h>

#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define MIME_START_CMD "mime up"

#ifdef __linux__
static void gui_progress_hook(const char *label, const char *detail,
                              int32_t permille, void *ctx)
{
  uint32_t *id = ctx;
  if (!*id) {
    return;
  }
  mime_ui_progress_update(*id, label && label[0] ? label : "Setting up Mime",
                          detail ? detail : "", permille);
}

#endif

static void setup_summary(const MimePaths *paths) {
  mime_ui_kv("Drive C", paths->drive_c);
  mime_ui_kv("Cache root", paths->cache);
  mime_ui_kv("File cache", g_genuine_dir);
  mime_ui_info("Manage optional features later with these commands.");
  mime_ui_kv("List", "mime features list");
  mime_ui_kv("Enable", "mime features enable <name>");
}

static bool is_help_flag(int argc, char **argv)
{
  return argc == 1 && (strcmp(argv[0], "--help") == 0 ||
                       strcmp(argv[0], "-h") == 0);
}

static bool query_status(const MimePaths *paths, MimeIpcStatus *status)
{
    int fd = mime_ipc_connect(paths->socket);
    if (fd < 0)
        return false;
    bool ok = false;
    MimeIpcHeader h;
    void *payload;
    if (mime_ipc_send(fd, MIME_IPC_STATUS, nullptr, 0) && mime_ipc_recv(fd, &h, &payload)) {
        if (h.type == MIME_IPC_STATUS_REPLY && h.size >= MIME_IPC_STATUS_V1_SIZE) {
            memset(status, 0, sizeof(*status));
            memcpy(status, payload, MIME_MIN((size_t)h.size, sizeof(*status)));
            /* an older machine cannot tell whether programs are open, so it is taken as busy. */
            if (h.size < sizeof(*status))
                status->user_processes = UINT32_MAX;
            status->build_id_size = MIME_MIN(status->build_id_size, (uint32_t)sizeof(status->build_id));
            ok = true;
        }
        free(payload);
    }
    close(fd);
    return ok;
}

/* whether the machine runs this very binary, not one an update or a rebuild has replaced since it started. */
static bool same_build(const MimeIpcStatus *status)
{
    uint8_t id[MIME_BUILD_ID_MAX];
    size_t length = mime_build_id(id);
    /* a binary linked without a build id cannot tell, so it leaves the machine alone. */
    if (!length)
        return true;
    return status->build_id_size == length && !memcmp(status->build_id, id, length);
}

static pid_t read_pid(const MimePaths *paths)
{
    size_t size;
    char *text = mime_read_file(paths->pidfile, &size);
    if (!text)
        return 0;
    pid_t pid = (pid_t)atoi(text);
    free(text);
    return pid;
}

static void print_log_tail(const MimePaths *paths)
{
  size_t size;
  char *log = mime_read_file(paths->logfile, &size);
  if (!log)
    return;

  size_t start = size > 4000 ? size - 4000 : 0;
  while (start > 0 && log[start - 1] != '\n')
    start++;

  char short_path[MIME_PATH_MAX];
  mime_ui_shorten_path(paths->logfile, short_path, sizeof(short_path));
  bool c = mime_ui_color_stderr();

  if (c) {
    fprintf(stderr, "\n%s// last lines of %s%s\n%s%s%s", MIME_ANSI_MUTED,
            short_path, MIME_ANSI_RESET, MIME_ANSI_DIM, log + start,
            MIME_ANSI_RESET);
  }
  else {
    fprintf(stderr, "--- last lines of %s ---\n%s", paths->logfile,
            log + start);
  }

  free(log);
}

static void print_other_instance(const MimeInstanceHolder *holder)
{
  mime_ui_error("Another Mime machine is already running, pid %d.",
                (int)holder->pid);
  mime_ui_hint("Socket:", "%s", holder->socket[0] ? holder->socket : "unknown");
  mime_ui_hint("Stop it first:", "mime down");
}

static int wait_ready(const MimePaths *paths, pid_t pid, bool quiet,
                      const char *label)
{
  MimeSpinner sp = {};
  uint64_t start_ns = mime_now_ns();

  if (!quiet)
    mime_spinner_init(&sp, label ? label : "Starting Windows environment...");

  MimeIpcStatus status;
  uint64_t deadline = start_ns + 30ull * 1000000000ull;

  while (mime_now_ns() < deadline) {
    int wstatus;
    bool exited = pid > 0 ? waitpid(pid, &wstatus, WNOHANG) == pid
                          : !mime_instance_running(paths, nullptr);

    if (exited) {
      if (!quiet)
        mime_spinner_fail(&sp, "Mime stopped unexpectedly while starting.");
      else
        mime_ui_error("Mime stopped unexpectedly while starting.");

      print_log_tail(paths);
      return 1;
    }

    if (query_status(paths, &status) && status.ready) {
      if (!quiet) {
        char dur[32];
        uint64_t elapsed_ms = (mime_now_ns() - start_ns) / 1000000ull;
        mime_ui_format_duration(elapsed_ms, dur, sizeof(dur));
        mime_spinner_done(&sp, "Mime is running, pid %u, booted in %s.",
                          status.pid, dur);

        if (mime_ui_stdout_tty())
          mime_ui_tip("Try:", "mime apps");
      }

      return 0;
    }

    if (!quiet)
      mime_spinner_tick(&sp);

    usleep(5000);
  }

  if (!quiet)
    mime_spinner_fail(&sp, "Timed out waiting for Mime to start.");
  else
    mime_ui_error("Timed out waiting for Mime to start.");

  print_log_tail(paths);
  return 1;
}

static int machine_down(const MimePaths *paths, const MimeIpcStop *stop,
                        bool quiet);

/*
 * Restarts a machine on another build while idle, otherwise keeps open apps.
 */
static int machine_up(const MimePaths *paths, bool quiet)
{
  MimeIpcStatus status;
  bool restarted = false;

  if (query_status(paths, &status)) {
    if (!status.ready)
      return wait_ready(paths, 0, quiet, "Waiting for Mime to finish booting...");

    if (same_build(&status)) {
      if (!quiet)
        mime_ui_info("Mime is already running, pid %u.", status.pid);

      return 0;
    }

    if (status.user_processes || status.running_programs) {
      mime_ui_warn("Mime is running an older version with apps still open.");
      mime_ui_hint("Restart when ready:", "mime down && " MIME_START_CMD);
      return 0;
    }

    MimeSpinner sp = {};
    if (!quiet)
      mime_spinner_init(&sp, "Stopping older Mime version...");

    int down_r = machine_down(paths, &(MimeIpcStop){}, true);

    if (!quiet)
      mime_spinner_clear(&sp);

    if (down_r != 0)
      return 1;

    restarted = true;
  }

  if (!mime_paths_ensure(paths))
    return 1;

  MimeInstanceHolder holder;
  int lock_fd = mime_instance_lock(paths, &holder);

  for (int i = 0; lock_fd == -1 && holder.pid == 0 && i < 100; i++) {
    usleep(10000);
    lock_fd = mime_instance_lock(paths, &holder);
  }

  if (lock_fd == -1) {
    if (holder.socket[0] && strcmp(holder.socket, paths->socket) == 0)
      return wait_ready(paths, 0, quiet, "Waiting for Mime to finish booting...");

    print_other_instance(&holder);
    return 1;
  }

  if (lock_fd < 0)
    return 1;

  mime_instance_publish(lock_fd, paths);

  bool first_setup = !mime_dir_exists(paths->drive_c);
#ifdef __linux__
  uint32_t gui_prog = 0;
  MimeGenuineStatus gs;
  if (!mime_ui_stdout_tty() &&
      (first_setup || !mime_genuine_status(paths, &gs) || gs.have < gs.total)) {
    gui_prog = mime_ui_progress_open(
      "Setting up Mime", "Preparing Windows environment...",
      "Downloading Windows system files for the first time.", -1);
    if (gui_prog) {
      mime_cli_set_progress_hook(gui_progress_hook, &gui_prog);
    }
  }
#endif

  MimeSpinner prep = {};
  if (!quiet)
    mime_spinner_start(&prep, "Preparing drive C:...");

  bool prepared = mime_prepare_drive(paths);

  if (!quiet)
    mime_spinner_clear(&prep);

  if (!prepared || mime_genuine_ensure(paths, false) != 0) {
#ifdef __linux__
    if (gui_prog) {
      mime_cli_set_progress_hook(nullptr, nullptr);
      mime_ui_progress_close(gui_prog);
    }
    if (!mime_ui_stderr_tty()) {
      mime_ui_show_error(
        "Mime", "First-time setup failed.",
        "Mime could not prepare drive C: or download Windows system files.\n\n"
        "Check your internet connection and run `mime setup` in a terminal for details.");
    }
#endif
    close(lock_fd);
    return 1;
  }

#ifdef __linux__
  if (gui_prog) {
    mime_cli_set_progress_hook(nullptr, nullptr);
    mime_ui_progress_update(gui_prog, "Starting Windows environment...",
                            "Almost ready.", -1);
  }
#endif

  pid_t pid = mime_instance_launch(paths, lock_fd);
  close(lock_fd);

  if (pid < 0) {
#ifdef __linux__
    if (gui_prog) {
      mime_ui_progress_close(gui_prog);
    }
#endif
    return 1;
  }

  const char *label = restarted ? "Restarting Mime on the new version..."
                                : "Starting Windows environment...";
  int r = wait_ready(paths, pid, quiet, label);

#ifdef __linux__
  if (gui_prog) {
    mime_ui_progress_close(gui_prog);
    if (r == 0 && first_setup && quiet && !mime_ui_stderr_tty()) {
      char summary[2 * MIME_PATH_MAX + 192];
      snprintf(summary, sizeof(summary),
               "Drive C\n%s\n\nSystem files\n%s\n\n"
               "Manage optional features in a terminal.\n"
               "mime features list\nmime features enable <name>",
               paths->drive_c, g_genuine_dir);
      mime_ui_show_info("Mime", "Setup is complete.", summary);
    }
  }
#endif

  if (r == 0 && first_setup && (!quiet || mime_ui_stdout_tty()))
    setup_summary(paths);

  if (r != 0) {
    kill(pid, SIGTERM);
#ifdef __linux__
    if (!mime_ui_stderr_tty()) {
      char log_msg[MIME_PATH_MAX + 128];
      snprintf(log_msg, sizeof(log_msg),
               "Mime stopped while starting.\n\nCheck the log for details:\n%s",
               paths->logfile);
      mime_ui_show_error("Mime", "Could not start Mime.", log_msg);
    }
#endif
  }

  return r;
}

static int start_machine(const MimePaths *paths, bool quiet, bool allow_gui)
{
  MimeIpcStatus status;
  if (query_status(paths, &status) && status.ready && same_build(&status)) {
    if (!quiet) {
      mime_ui_info("Mime is already running, pid %u.", status.pid);
    }
    return 0;
  }

#ifdef __linux__
  MimedLease lease = {.tpm_fd = -1, .bind_fd = -1, .session_fd = -1};
  char err[256] = {};

  if (!mimed_prepare(paths, &lease, err, sizeof(err))) {
    bool installed = mimed_service_installed();

    if (allow_gui && !mime_ui_stderr_tty() && mimed_can_activate()) {
      int answer = mime_ui_ask(
        "Mime", "The mimed background service is not running.",
        "Mime uses mimed to read hardware tables and manage the Windows environment.\n\n"
        "Enable and start mimed.service now?",
        "Start Service", "Cancel");

      if (answer != 0) {
        return 1;
      }

      if (!mimed_activate_service() ||
          !mimed_prepare(paths, &lease, err, sizeof(err))) {
        mime_ui_show_error(
          "Mime", "Could not start mimed.service.",
          "Enable the service from a terminal:\n\n"
          "sudo systemctl enable --now mimed.service");
        return 1;
      }
    }
    else {
      if (installed) {
        mime_ui_error("Failed to connect to mimed: the service is not running.");
        mime_ui_hint("Start and enable:",
                     "sudo systemctl enable --now mimed.service");
      }
      else {
        mime_ui_error("Failed to connect to mimed at %s.", MIMED_SOCKET_PATH);
        mime_ui_hint("Start the daemon:", "sudo mimed");
      }

      if (allow_gui && !mime_ui_stderr_tty()) {
        const char *body =
          installed
            ? "Enable the service from a terminal:\n\n"
              "sudo systemctl enable --now mimed.service"
            : "Install and enable mimed.service, or start mimed as root:\n\n"
              "sudo mimed";
        mime_ui_show_error("Mime", "The mimed service is not running.", body);
      }
      return 1;
    }
  }

  bool saved = mime_paths_ensure(paths) &&
               mime_firmware_save(paths, lease.firmware, lease.firmware_size) &&
               mime_pci_save(paths, lease.pci, lease.pci_size);
  if (!saved) {
    mimed_lease_close(&lease);
    return 1;
  }

  mime_instance_set_tpm_fd(lease.tpm_fd);
  mime_instance_set_bind_fd(lease.bind_fd);
  mime_instance_set_mimed_fd(lease.session_fd);
  int r = machine_up(paths, quiet);
  mime_instance_set_tpm_fd(-1);
  mime_instance_set_bind_fd(-1);
  mime_instance_set_mimed_fd(-1);
  mimed_lease_close(&lease);
  return r;
#else
  (void)allow_gui;
  return machine_up(paths, quiet);
#endif
}

int mime_cmd_up(const MimePaths *paths, int argc, char **argv)
{
  if (is_help_flag(argc, argv)) {
    mime_ui_usage(MIME_START_CMD);
    return 0;
  }

  if (argc) {
    mime_ui_usage(MIME_START_CMD);
    return 2;
  }

  return start_machine(paths, false, false);
}

int mime_cmd_setup(const MimePaths *paths, int argc, char **argv)
{
  if (is_help_flag(argc, argv)) {
    mime_ui_usage("mime setup");
    return 0;
  }

  if (argc) {
    mime_ui_usage("mime setup");
    return 2;
  }

  if (!mime_paths_ensure(paths))
    return 1;

  MimeInstanceHolder holder;
  int lock_fd = mime_instance_lock(paths, &holder);

  if (lock_fd == -2)
    return 1;

  if (lock_fd >= 0) {
    MimeSpinner sp = {};
    mime_spinner_start(&sp, "Preparing drive C:...");
    bool prepared = mime_prepare_drive(paths);
    close(lock_fd);

    if (!prepared) {
      mime_spinner_fail(&sp, "Failed to prepare drive C:.");
      return 1;
    }

    mime_spinner_done(&sp, "Drive C: is ready.");
  }

  int r = mime_genuine_ensure(paths, true);

  if (r == 0) {
    mime_ui_ok("Mime is set up and ready.");
    setup_summary(paths);
    MimeIpcStatus status;

    if (mime_ui_stdout_tty() && !query_status(paths, &status))
      mime_ui_tip("Start Mime:", MIME_START_CMD);
  }

  return r;
}

static void print_status_badge(const char *label, const char *color)
{
  bool c = mime_ui_color_stdout();

  if (c) {
    printf("%s%s◢◤%s %s%smime%s  %s%s[ %s ]%s\n\n", MIME_ANSI_BOLD,
           MIME_ANSI_BRIGHT, MIME_ANSI_RESET, MIME_ANSI_BOLD, MIME_ANSI_BRIGHT,
           MIME_ANSI_RESET, MIME_ANSI_BOLD, color, label, MIME_ANSI_RESET);
  }
  else {
    printf("mime [%s]\n", label);
  }
}

static void print_system_row(const MimePaths *paths, bool *incomplete)
{
  MimeGenuineStatus gs;
  if (!mime_genuine_status(paths, &gs))
    return;

  char text[128];

  if (gs.have < gs.total) {
    *incomplete = true;
    snprintf(text, sizeof(text), "%u / %u files · Windows %s · incomplete",
             gs.have, gs.total, gs.build);
    mime_ui_kv_colored("System", MIME_ANSI_YELLOW, text);
  }
  else {
    snprintf(text, sizeof(text), "%u / %u files · Windows %s", gs.have,
             gs.total, gs.build);
    mime_ui_kv_colored("System", MIME_ANSI_SOFT, text);
  }
}

int mime_cmd_status(const MimePaths *paths, int argc, char **argv)
{
  if (is_help_flag(argc, argv)) {
    mime_ui_usage("mime status");
    return 0;
  }

  if (argc) {
    mime_ui_usage("mime status");
    return 2;
  }

  char drive_path[MIME_PATH_MAX], log_path[MIME_PATH_MAX];
  mime_ui_shorten_path(paths->drive_c, drive_path, sizeof(drive_path));
  mime_ui_shorten_path(paths->logfile, log_path, sizeof(log_path));
  bool incomplete = false;

  MimeIpcStatus status;
  if (!query_status(paths, &status)) {
    print_status_badge("STOPPED", MIME_ANSI_MUTED);
    MimeInstanceHolder holder;

    if (mime_instance_running(paths, &holder)) {
      char other[MIME_PATH_MAX + 64];
      snprintf(other, sizeof(other), "pid %d · %s", (int)holder.pid,
               holder.socket[0] ? holder.socket : "unknown");
      mime_ui_kv_colored("Other VM", MIME_ANSI_YELLOW, other);
    }

    print_system_row(paths, &incomplete);
#ifdef __linux__
    if (mimed_available()) {
      mime_ui_kv_colored("Service", MIME_ANSI_GREEN, "mimed running");
    }
    else {
      mime_ui_kv_colored("Service", MIME_ANSI_YELLOW, "mimed stopped");
    }
#endif
    mime_ui_kv_colored("Drive C:", MIME_ANSI_MUTED, drive_path);
    mime_ui_kv_colored("Log", MIME_ANSI_MUTED, log_path);

    if (mime_ui_stdout_tty()) {
      putchar('\n');

      if (incomplete)
        mime_ui_tip("Download files:", "mime setup");

#ifdef __linux__
      if (!mimed_available() && mimed_service_installed())
        mime_ui_tip("Enable mimed:", "sudo systemctl enable --now mimed.service");
#endif

      mime_ui_tip("Start Mime:", MIME_START_CMD);
    }

    return 1;
  }

  if (status.ready)
    print_status_badge("RUNNING", MIME_ANSI_GREEN);
  else
    print_status_badge("BOOTING", MIME_ANSI_YELLOW);

  char pid_text[32], up_text[48], apps_text[96];
  snprintf(pid_text, sizeof(pid_text), "%u", status.pid);
  mime_ui_format_duration(status.uptime_ms, up_text, sizeof(up_text));
  uint32_t procs = status.user_processes != UINT32_MAX
                     ? status.user_processes
                     : status.running_programs;

  if (status.running_programs) {
    snprintf(apps_text, sizeof(apps_text), "%u running · %u attached", procs,
             status.running_programs);
  }
  else {
    snprintf(apps_text, sizeof(apps_text), "%u running", procs);
  }

  mime_ui_kv("PID", pid_text);
  mime_ui_kv("Uptime", up_text);
  mime_ui_kv_colored("Apps", procs ? MIME_ANSI_CYAN : MIME_ANSI_SOFT,
                     apps_text);
  print_system_row(paths, &incomplete);

  uint8_t id[MIME_BUILD_ID_MAX];
  size_t length = mime_build_id(id);
  char machine[2 * MIME_BUILD_ID_MAX + 1], self[2 * MIME_BUILD_ID_MAX + 1];
  mime_build_id_text(status.build_id, status.build_id_size, machine,
                     sizeof(machine));
  mime_build_id_text(id, length, self, sizeof(self));
  char build_text[160];
  bool outdated = !same_build(&status);

  if (outdated) {
    snprintf(build_text, sizeof(build_text), "%.10s · update ready %.10s",
             machine, self);
    mime_ui_kv_colored("Build", MIME_ANSI_YELLOW, build_text);
  }
  else {
    snprintf(build_text, sizeof(build_text), "%.10s · up to date", machine);
    mime_ui_kv_colored("Build", MIME_ANSI_MUTED, build_text);
  }

  mime_ui_kv_colored("Drive C:", MIME_ANSI_MUTED, drive_path);
  mime_ui_kv_colored("Log", MIME_ANSI_MUTED, log_path);

  if (mime_ui_stdout_tty() && (outdated || incomplete)) {
    putchar('\n');

    if (outdated)
      mime_ui_tip("Apply update:", "mime down && " MIME_START_CMD);

    if (incomplete)
      mime_ui_tip("Download files:", "mime setup");
  }

  return 0;
}

static void print_setting_row(const char *name, const char *value,
                              const char *desc, bool muted_val)
{
  if (!mime_ui_stdout_tty()) {
    printf("%-10s %s\n", name, value);
    return;
  }

  bool c = mime_ui_color_stdout();

  if (c) {
    printf("  %s%-10s%s %s%-12s%s %s%s%s\n", MIME_ANSI_BOLD MIME_ANSI_BRIGHT,
           name, MIME_ANSI_RESET, muted_val ? MIME_ANSI_MUTED : MIME_ANSI_CYAN,
           value, MIME_ANSI_RESET, MIME_ANSI_MUTED, desc, MIME_ANSI_RESET);
  }
  else {
    printf("  %-10s %-12s %s\n", name, value, desc);
  }
}

static const char *setting_desc(const char *name)
{
  if (strcmp(name, "locale") == 0)
    return "Windows language and region";

  if (strcmp(name, "internet") == 0)
    return "Network access inside Mime";

  return "";
}

int mime_cmd_config(const MimePaths *paths, int argc, char **argv)
{
  if (is_help_flag(argc, argv)) {
    mime_ui_usage("mime config [get <name> | set <name> <value>]");
    return 0;
  }

  bool get = argc == 2 && strcmp(argv[0], "get") == 0;
  bool set = argc == 3 && strcmp(argv[0], "set") == 0;

  if (argc && !get && !set) {
    mime_ui_usage("mime config [get <name> | set <name> <value>]");
    return 2;
  }

  if ((get || set) && strcmp(argv[1], "locale") == 0) {
    MimeIdentity id;

    if (set) {
      if (!mime_identity_set_locale(paths, argv[2])) {
        mime_ui_error("'%s' is not a valid Windows locale.", argv[2]);
        mime_ui_hint("Example:", "mime config set locale fr-FR");
        return 1;
      }

      mime_ui_ok("Locale set to %s.", argv[2]);
      MimeIpcStatus status;

      if (query_status(paths, &status) && status.ready)
        mime_ui_tip("Restart to apply:", "mime down && " MIME_START_CMD);

      return 0;
    }

    mime_identity_load(paths, &id);
    printf("%s\n", id.locale);
    return 0;
  }

  if (!argc) {
    MimeIdentity id;
    mime_identity_load(paths, &id);

    if (mime_ui_stdout_tty()) {
      bool c = mime_ui_color_stdout();

      if (c) {
        printf("%s//%s %s%sSETTINGS%s\n\n", MIME_ANSI_MUTED, MIME_ANSI_RESET,
               MIME_ANSI_BOLD, MIME_ANSI_BRIGHT, MIME_ANSI_RESET);
      }
      else {
        printf("SETTINGS:\n\n");
      }
    }

    print_setting_row("locale", id.locale, setting_desc("locale"), false);
    MimeIpcStatus status;

    if (!query_status(paths, &status)) {
      if (mime_ui_stdout_tty()) {
        print_setting_row("internet", "stopped",
                          "Start Mime to view or change", true);
        putchar('\n');
      }

      return 0;
    }
  }

  size_t size = 0;
  char payload[512];

  for (int i = 1; i < argc; i++) {
    size_t length = strlen(argv[i]) + 1;

    if (size + length > sizeof(payload)) {
      mime_ui_error("That setting value is too long.");
      return 2;
    }

    memcpy(payload + size, argv[i], length);
    size += length;
  }

  int fd = mime_ipc_connect(paths->socket);
  if (fd < 0) {
    mime_ui_error("Mime is not running.");
    mime_ui_hint("Start it first:", MIME_START_CMD);
    return 1;
  }

  MimeIpcHeader h;
  void *reply;

  if (!mime_ipc_send(fd, MIME_IPC_CONFIG, payload, (uint32_t)size) ||
      !mime_ipc_recv(fd, &h, &reply)) {
    close(fd);
    mime_ui_error("Could not reach the running Mime machine.");
    return 1;
  }

  close(fd);
  int r = 0;

  if (h.type == MIME_IPC_CONFIG_REPLY) {
    const char *p = reply, *end = p + h.size;

    while (p < end) {
      const char *name = p;
      const char *value = name + strlen(name) + 1;

      if (value >= end)
        break;

      if (get)
        printf("%s\n", value);
      else if (set)
        mime_ui_ok("Setting '%s' set to %s.", name, value);
      else
        print_setting_row(name, value, setting_desc(name), false);

      p = value + strlen(value) + 1;
    }

    if (!argc && mime_ui_stdout_tty())
      putchar('\n');
  }
  else {
    mime_ui_error("%s", h.type == MIME_IPC_ERROR
                          ? (char *)reply
                          : "Unexpected answer from the Mime machine.");
    r = 1;
  }

  free(reply);
  return r;
}

int mime_cmd_down(const MimePaths *paths, int argc, char **argv)
{
  if (is_help_flag(argc, argv)) {
    mime_ui_usage("mime down [--force]");
    return 0;
  }

  MimeIpcStop stop = {};

  for (int i = 0; i < argc; i++) {
    if (strcmp(argv[i], "--force") == 0 || strcmp(argv[i], "-f") == 0) {
      stop.flags |= MIME_SHUTDOWN_FORCE;
    }
    else {
      mime_ui_usage("mime down [--force]");
      return 2;
    }
  }

  return machine_down(paths, &stop, false);
}

static int machine_down(const MimePaths *paths, const MimeIpcStop *stop,
                        bool quiet)
{
  int fd = mime_ipc_connect(paths->socket);
  pid_t pid = read_pid(paths);
  bool force = (stop->flags & MIME_SHUTDOWN_FORCE) != 0;

  if (fd < 0) {
    if (pid > 0 && kill(pid, 0) == 0) {
      kill(pid, SIGTERM);

      if (!quiet)
        mime_ui_ok("Mime stopped.");

      return 0;
    }

    if (!quiet)
      mime_ui_info("Mime is not running.");

    return 0;
  }

  MimeSpinner sp = {};
  if (!quiet) {
    mime_spinner_init(&sp, force ? "Powering off Mime..."
                                 : "Stopping Mime and saving open apps...");
  }

  mime_ipc_send(fd, MIME_IPC_STOP, stop, sizeof(*stop));
  MimeIpcHeader h;
  void *payload;
  uint64_t wait_ms = force ? 10000 : (MIME_SHUTDOWN_DEFAULT_MS + 20000);
  uint64_t give_up = mime_now_ns() + wait_ms * 1000000ull;

  for (;;) {
    struct pollfd p = {.fd = fd, .events = POLLIN};
    int64_t left = (int64_t)(give_up - mime_now_ns()) / 1000000;

    if (left <= 0)
      break;

    int slice = left > 60 ? 60 : (int)left;
    int pr = poll(&p, 1, slice);

    if (pr == 0) {
      if (!quiet)
        mime_spinner_tick(&sp);

      continue;
    }

    if (pr < 0) {
      if (errno == EINTR)
        continue;

      break;
    }

    if (!mime_ipc_recv(fd, &h, &payload))
      break;

    free(payload);
  }

  close(fd);
  uint64_t deadline = mime_now_ns() + (force ? 1ull : 10ull) * 1000000000ull;

  while (pid > 0 && kill(pid, 0) == 0 && mime_now_ns() < deadline) {
    if (!quiet)
      mime_spinner_tick(&sp);

    usleep(5000);
  }

  if (pid > 0 && kill(pid, 0) == 0) {
    /* Capture vCPU state in vmm.log before killing a wedged VM. */
    kill(pid, SIGUSR1);
    usleep(300000);
    kill(pid, SIGKILL);
    deadline = mime_now_ns() + 2ull * 1000000000ull;

    while (kill(pid, 0) == 0 && mime_now_ns() < deadline) {
      if (!quiet)
        mime_spinner_tick(&sp);

      usleep(5000);
    }
  }

  if (!quiet)
    mime_spinner_done(&sp, force ? "Mime powered off." : "Mime stopped.");

  return 0;
}

/* ------------------------------------------------------------------ run */

/*
 * relays console I/O and Ctrl+C or Ctrl+Break events; disconnecting closes the console. GUI programs return
 * immediately, as cmd.exe does.
 */

#define ENABLE_PROCESSED_INPUT 0x1
#define ENABLE_LINE_INPUT 0x2
#define ENABLE_ECHO_INPUT 0x4

static int g_signal_pipe[2] = {-1, -1};
static struct termios g_saved_termios;
static bool g_termios_saved;
static bool g_raw_terminal;

static void on_run_signal(int sig)
{
    int saved = errno;
    unsigned char b = (unsigned char)sig;
    if (write(g_signal_pipe[1], &b, 1) < 0) {
    }
    errno = saved;
}

/* tracks terminal modes enabled by guest escape sequences so they can be restored even if the program is killed. */
typedef struct TerminalModes {
    bool alt_screen, cursor_hidden, wrap_off, keypad_application, cursor_application;
    bool mouse_9, mouse_1000, mouse_1002, mouse_1003, mouse_1005, mouse_1006, mouse_1007, mouse_1015;
    bool paste, focus, win32_input, cursor_style;
    int state;
    char buffer[64];
    int length;
} TerminalModes;

static TerminalModes g_modes;
static int g_modes_fd = -1; /* the terminal the guest's escape sequences went to. */

static void note_mode(TerminalModes *m, int mode, bool on)
{
    switch (mode) {
    case 1: m->cursor_application = on; break;
    case 7: m->wrap_off = !on; break;
    case 9: m->mouse_9 = on; break;
    case 25: m->cursor_hidden = !on; break;
    case 1000: m->mouse_1000 = on; break;
    case 1002: m->mouse_1002 = on; break;
    case 1003: m->mouse_1003 = on; break;
    case 1004: m->focus = on; break;
    case 1005: m->mouse_1005 = on; break;
    case 1006: m->mouse_1006 = on; break;
    case 1007: m->mouse_1007 = on; break;
    case 1015: m->mouse_1015 = on; break;
    case 1049: m->alt_screen = on; break;
    case 2004: m->paste = on; break;
    case 9001: m->win32_input = on; break;
    default: break;
    }
}

static void track_output(int fd, const uint8_t *data, size_t size)
{
    TerminalModes *m = &g_modes;
    g_modes_fd = fd;
    for (size_t i = 0; i < size; i++) {
        uint8_t c = data[i];
        switch (m->state) {
        case 0:
            if (c == 0x1B)
                m->state = 1;
            break;
        case 1:
            m->length = 0;
            if (c == '[')
                m->state = 2;
            else if (c == '=') {
                m->keypad_application = true;
                m->state = 0;
            } else if (c == '>') {
                m->keypad_application = false;
                m->state = 0;
            } else if (c == ']' || c == 'P' || c == '_' || c == '^' || c == 'X')
                m->state = 3;
            else
                m->state = c == 0x1B ? 1 : 0;
            break;
        case 2:
            if (c >= 0x40 && c <= 0x7E) {
                m->buffer[m->length] = 0;
                if (m->buffer[0] == '?' && (c == 'h' || c == 'l')) {
                    int value = 0;
                    for (int k = 1; k <= m->length; k++) {
                        char ch = m->buffer[k];
                        if (ch >= '0' && ch <= '9') {
                            value = value * 10 + (ch - '0');
                        } else {
                            note_mode(m, value, c == 'h');
                            value = 0;
                        }
                    }
                } else if (c == 'q' && m->length >= 2 && m->buffer[m->length - 1] == ' ') {
                    m->cursor_style = m->buffer[0] != '0';
                }
                m->state = 0;
            } else if (m->length < (int)sizeof(m->buffer) - 1) {
                m->buffer[m->length++] = (char)c;
            }
            break;
        default:
            /* a string ends with the bell or the escape that starts its terminator. */
            if (c == 0x07)
                m->state = 0;
            else if (c == 0x1B)
                m->state = 1;
            break;
        }
    }
}

/* restores terminal modes changed by the guest. */
static void restore_terminal_modes(void)
{
    TerminalModes *m = &g_modes;
    char out[512];
    int n = 0;
    if (m->mouse_9) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?9l");
    if (m->mouse_1000) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?1000l");
    if (m->mouse_1002) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?1002l");
    if (m->mouse_1003) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?1003l");
    if (m->mouse_1005) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?1005l");
    if (m->mouse_1006) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?1006l");
    if (m->mouse_1007) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?1007l");
    if (m->mouse_1015) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?1015l");
    if (m->paste) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?2004l");
    if (m->focus) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?1004l");
    if (m->win32_input) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?9001l");
    if (m->cursor_application) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?1l");
    if (m->keypad_application) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b>");
    if (m->wrap_off) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?7h");
    if (m->cursor_style) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[0 q");
    if (m->alt_screen) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?1049l");
    if (m->cursor_hidden) n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[?25h");
    if (g_modes_fd >= 0 && n > 0) {
        n += snprintf(out + n, sizeof(out) - (size_t)n, "\x1b[0m");
        ssize_t w = write(g_modes_fd, out, (size_t)n);
        (void)w;
    }
    memset(m, 0, sizeof(*m));
}

static void restore_terminal(void)
{
    restore_terminal_modes();
    g_raw_terminal = false;
    if (g_termios_saved)
        tcsetattr(STDIN_FILENO, TCSANOW, &g_saved_termios);
}

/* the terminal does the line editing, echo and ctrl+c a windows console's input mode asks for. */
static void apply_console_mode(uint32_t mode)
{
    if (!g_termios_saved || g_raw_terminal)
        return;
    struct termios t = g_saved_termios;
    if (mode & ENABLE_LINE_INPUT) {
        t.c_lflag |= ICANON;
        t.c_lflag = (mode & ENABLE_ECHO_INPUT) ? t.c_lflag | ECHO : t.c_lflag & ~(tcflag_t)ECHO;
    } else {
        /* raw keys: enter arrives as \r, as a windows console reports it. */
        t.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
        t.c_iflag &= ~(tcflag_t)(ICRNL | IXON);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
    }
    t.c_lflag = (mode & ENABLE_PROCESSED_INPUT) ? t.c_lflag | ISIG : t.c_lflag & ~(tcflag_t)ISIG;
    tcsetattr(STDIN_FILENO, TCSANOW, &t);
}

/*
 * the guest handles editing, echo and Ctrl+C, so pass keys through immediately. Ctrl+backslash remains a signal for
 * Ctrl+Break.
 */
static void enter_raw_terminal(void)
{
    if (!g_termios_saved || g_raw_terminal)
        return;
    struct termios t = g_saved_termios;
    t.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ECHONL | IEXTEN);
    t.c_lflag |= ISIG;
    t.c_iflag &= ~(tcflag_t)(ICRNL | INLCR | IGNCR | IXON | IXOFF | ISTRIP | BRKINT | PARMRK);
    t.c_oflag &= ~(tcflag_t)OPOST;
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    t.c_cc[VINTR] = _POSIX_VDISABLE;
    t.c_cc[VSUSP] = _POSIX_VDISABLE;
#ifdef VDSUSP
    t.c_cc[VDSUSP] = _POSIX_VDISABLE;
#endif
    if (tcsetattr(STDIN_FILENO, TCSANOW, &t) == 0)
        g_raw_terminal = true;
}

static uint32_t terminal_size(void)
{
    struct winsize ws;
    for (int fd = STDOUT_FILENO; fd >= STDIN_FILENO; fd--)
        if (ioctl(fd, TIOCGWINSZ, &ws) == 0 && ws.ws_col && ws.ws_row)
            return (uint32_t)ws.ws_col | (uint32_t)ws.ws_row << 16;
    return 0;
}

/*
 * the shell receives the low byte of the 32-bit exit code, or 1 if a nonzero code has a zero low byte, so failure
 * never becomes success. print codes the 8-bit shell status cannot represent.
 */
static int shell_status(uint32_t code)
{
  if (code == 0xC000013Au)
    return 130;

  int status = (int)(code & 0xFF);

  if (code && !status)
    status = 1;

  if (code > 0xFF)
    mime_ui_warn("Program exited with code %u, 0x%08X.", code, code);

  return status;
}

static void write_all(int fd, const void *data, size_t size)
{
    const char *p = data;
    while (size) {
        ssize_t n = write(fd, p, size);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return;
        p += n;
        size -= (size_t)n;
    }
}

/*
 * queries the cursor so guest output preserves shell text above it. returns column + 1 | row + 1 << 16, or 0 if
 * unanswered.
 */
static uint32_t terminal_cursor(void)
{
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))
        return 0;
    struct termios saved, t;
    if (tcgetattr(STDIN_FILENO, &saved) != 0)
        return 0;
    t = saved;
    t.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &t) != 0)
        return 0;
    uint32_t result = 0;
    static const char query[] = "\x1b[6n";
    if (write(STDOUT_FILENO, query, sizeof(query) - 1) == (ssize_t)(sizeof(query) - 1)) {
        char reply[32];
        size_t length = 0;
        uint64_t give_up = mime_now_ns() + 200ull * 1000000ull;
        while (length < sizeof(reply) - 1) {
            int64_t left = (int64_t)(give_up - mime_now_ns()) / 1000000;
            struct pollfd p = {.fd = STDIN_FILENO, .events = POLLIN};
            if (left <= 0 || poll(&p, 1, (int)left) <= 0)
                break;
            ssize_t got = read(STDIN_FILENO, reply + length, 1);
            if (got <= 0)
                break;
            length++;
            if (reply[length - 1] == 'R')
                break;
        }
        reply[length] = 0;
        unsigned row, column;
        const char *start = strstr(reply, "\x1b[");
        if (start && sscanf(start, "\x1b[%u;%uR", &row, &column) == 2 && row && column && row < 0x7FFF && column < 0x7FFF)
            result = column | (row << 16);
    }
    tcsetattr(STDIN_FILENO, TCSANOW, &saved);
    return result;
}

/* runs a guest program with the terminal as its console; returns the shell status of its exit. */
static int run_program(const MimePaths *paths, int argc, char **argv)
{
  MimeIpcStatus status;

  if (!query_status(paths, &status) || !status.ready) {
    if (start_machine(paths, true, true) != 0 ||
        !query_status(paths, &status) || !status.ready) {
      return 1;
    }
  }

  if (!same_build(&status)) {
    mime_ui_error("Mime is running an older version.");
    mime_ui_hint("Restart it:", MIME_START_CMD);
#ifdef __linux__
    if (!mime_ui_stderr_tty()) {
      mime_ui_show_error(
        "Mime", "Mime is running an older version.",
        "Restart Mime by closing open Windows apps and running `mime up` in a terminal.");
    }
#endif
    return 1;
  }
    char cwd[MIME_PATH_MAX];
    if (!getcwd(cwd, sizeof(cwd)))
        mime_strlcpy(cwd, "/", sizeof(cwd));

    MimeIpcRun header = {};
    if (isatty(STDIN_FILENO))
        header.flags |= MIME_RUN_TTY_INPUT;
    if (isatty(STDOUT_FILENO))
        header.flags |= MIME_RUN_TTY_OUTPUT;
    if (isatty(STDERR_FILENO))
        header.flags |= MIME_RUN_TTY_ERROR;
    header.console_size = terminal_size();
    header.console_cursor = terminal_cursor();

    size_t total = sizeof(header) + strlen(cwd) + 1;
    for (int i = 0; i < argc; i++)
        total += strlen(argv[i]) + 1;
    char *payload = mime_xmalloc(total);
    size_t off = 0;
    memcpy(payload, &header, sizeof(header));
    off += sizeof(header);
    memcpy(payload + off, cwd, strlen(cwd) + 1);
    off += strlen(cwd) + 1;
    for (int i = 0; i < argc; i++) {
        memcpy(payload + off, argv[i], strlen(argv[i]) + 1);
        off += strlen(argv[i]) + 1;
    }

    int fd = mime_ipc_connect(paths->socket);
    if (fd < 0 || !mime_ipc_send(fd, MIME_IPC_RUN, payload, (uint32_t)total)) {
        mime_error("cannot reach the machine");
        free(payload);
        return 1;
    }
    free(payload);

    if (pipe(g_signal_pipe) != 0) {
        mime_error("cannot create a pipe: %s", strerror(errno));
        close(fd);
        return 1;
    }
    fcntl(g_signal_pipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(g_signal_pipe[1], F_SETFD, FD_CLOEXEC);
    fcntl(g_signal_pipe[0], F_SETFL, O_NONBLOCK);
    fcntl(g_signal_pipe[1], F_SETFL, O_NONBLOCK);
    struct sigaction sa = {};
    sa.sa_handler = on_run_signal;
    sigemptyset(&sa.sa_mask);
    int signals[] = {SIGINT, SIGQUIT, SIGHUP, SIGTERM, SIGWINCH};
    for (size_t i = 0; i < MIME_ARRAY_COUNT(signals); i++)
        sigaction(signals[i], &sa, nullptr);
    signal(SIGPIPE, SIG_IGN);

    int exit_code = 1;
    bool exited = false;
    uint32_t program_code = 0;
    bool done = false, console = false, input_open = false;
    while (!done) {
        struct pollfd fds[3] = {{fd, POLLIN, 0}, {g_signal_pipe[0], POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}};
        int n = poll(fds, input_open ? 3 : 2, -1);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (fds[1].revents & POLLIN) {
            unsigned char sig;
            while (read(g_signal_pipe[0], &sig, 1) == 1) {
                uint32_t value;
                if (sig == SIGINT || sig == SIGQUIT) {
                    if (!console) {
                        /* GUI programs continue after the console wait ends. */
                        done = true;
                        exit_code = 128 + sig;
                        break;
                    }
                    value = sig == SIGINT ? 0 : 1; /* CTRL_C_EVENT, CTRL_BREAK_EVENT. */
                    mime_ipc_send(fd, MIME_IPC_SIGNAL, &value, sizeof(value));
                } else if (sig == SIGWINCH) {
                    value = terminal_size();
                    if (value)
                        mime_ipc_send(fd, MIME_IPC_RESIZE, &value, sizeof(value));
                } else {
                    /* the terminal goes away: hanging up closes the console. */
                    restore_terminal();
                    close(fd);
                    return 128 + sig;
                }
            }
            if (done)
                break;
        }
        if (input_open && (fds[2].revents & (POLLIN | POLLHUP | POLLERR))) {
            char buf[4096];
            ssize_t got = read(STDIN_FILENO, buf, sizeof(buf));
            if (got < 0 && errno == EINTR)
                continue;
            mime_ipc_send(fd, MIME_IPC_INPUT, buf, got > 0 ? (uint32_t)got : 0);
            /* a terminal reads again after an end of file, a pipe or file does not. */
            if (got <= 0 && !(header.flags & MIME_RUN_TTY_INPUT))
                input_open = false;
            if (got < 0)
                input_open = false;
        }
        if (!(fds[0].revents & (POLLIN | POLLHUP | POLLERR)))
            continue;
        MimeIpcHeader h;
        void *msg;
        if (!mime_ipc_recv(fd, &h, &msg)) {
            restore_terminal();
            mime_error("lost connection to the machine");
            break;
        }
        switch (h.type) {
        case MIME_IPC_OUTPUT:
            track_output(STDOUT_FILENO, msg, h.size);
            write_all(STDOUT_FILENO, msg, h.size);
            break;
        case MIME_IPC_STDERR:
            track_output(STDERR_FILENO, msg, h.size);
            write_all(STDERR_FILENO, msg, h.size);
            break;
        case MIME_IPC_DEBUG:
            if (g_raw_terminal) {
                /* the terminal no longer turns a line feed into a return too. */
                const char *text = msg;
                size_t from = 0;
                for (size_t i = 0; i < h.size; i++) {
                    if (text[i] == '\n') {
                        write_all(STDERR_FILENO, text + from, i - from);
                        write_all(STDERR_FILENO, "\r\n", 2);
                        from = i + 1;
                    }
                }
                write_all(STDERR_FILENO, text + from, h.size - from);
            } else {
                write_all(STDERR_FILENO, msg, h.size);
            }
            break;
        case MIME_IPC_STARTED: {
            uint32_t subsystem = 0;
            if (h.size >= sizeof(subsystem))
                memcpy(&subsystem, msg, sizeof(subsystem));
            console = subsystem == MIME_SUBSYSTEM_CUI;
            if (!console) {
                exit_code = 0;
                done = true;
                break;
            }
            if (console) {
                input_open = true;
                if (header.flags & MIME_RUN_TTY_INPUT) {
                    g_termios_saved = tcgetattr(STDIN_FILENO, &g_saved_termios) == 0;
                    atexit(restore_terminal);
                    /* the console edits the line itself when it shows it on this terminal. */
                    if (header.flags & (MIME_RUN_TTY_OUTPUT | MIME_RUN_TTY_ERROR))
                        enter_raw_terminal();
                }
            }
            break;
        }
        case MIME_IPC_CONSOLE_MODE:
            if (h.size >= sizeof(uint32_t)) {
                uint32_t mode;
                memcpy(&mode, msg, sizeof(mode));
                apply_console_mode(mode);
            }
            break;
        case MIME_IPC_ERROR:
            restore_terminal();
            mime_error("%s", (char *)msg);
            done = true;
            break;
        case MIME_IPC_EXIT:
            if (h.size >= 4) {
                memcpy(&program_code, msg, 4);
                exited = true;
            }
            done = true;
            break;
        default:
            break;
        }
        free(msg);
    }
    restore_terminal();
    close(fd);
    return exited ? shell_status(program_code) : exit_code;
}

/* ------------------------------------------------------------------ the machine's shell */

#define OPENWITH "C:\\Windows\\System32\\openwith.exe"

/* runs openwith.exe with a command, then the arguments. */
static int run_openwith(const MimePaths *paths, const char *command, bool admin, const char *first, int argc,
                        char **argv)
{
    char **args = mime_xcalloc((size_t)argc + 6, sizeof(char *));
    int n = 0;
    args[n++] = OPENWITH;
    args[n++] = (char *)command;
    if (admin)
        args[n++] = "--admin";
    if (first)
        args[n++] = (char *)first;
    for (int i = 0; i < argc; i++)
        args[n++] = argv[i];
    int r = run_program(paths, n, args);
    free(args);
    return r;
}

static bool is_program(const char *path)
{
    size_t n = strlen(path);
    return n > 4 && (strcasecmp(path + n - 4, ".exe") == 0 || strcasecmp(path + n - 4, ".com") == 0);
}

#ifdef __linux__
static bool is_batch(const char *path)
{
  size_t n = strlen(path);
  return n > 4 && (strcasecmp(path + n - 4, ".bat") == 0 ||
                   strcasecmp(path + n - 4, ".cmd") == 0);
}

static bool is_console_pe(const char *path)
{
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return false;
  }

  uint8_t header[1024];
  ssize_t got = read(fd, header, sizeof(header));
  close(fd);
  if (got < 0x40 || header[0] != 'M' || header[1] != 'Z') {
    return false;
  }

  uint32_t pe = 0;
  memcpy(&pe, header + 0x3C, sizeof(pe));
  if (pe > (uint32_t)got - 0x5E) {
    return false;
  }

  uint32_t sig = 0;
  memcpy(&sig, header + pe, sizeof(sig));
  if (sig != 0x00004550u) {
    return false;
  }

  uint16_t subsystem = 0;
  memcpy(&subsystem, header + pe + 0x5C, sizeof(subsystem));
  return subsystem == 3;
}

static void launch_in_terminal(const MimePaths *paths, bool admin, int argc,
                               char **argv)
{
  char exe[MIME_PATH_MAX];
  snprintf(exe, sizeof(exe), "%s/mime", paths->exe_dir);

  static const struct {
    const char *term;
    const char *flag1;
    const char *flag2;
  } terms[] = {
    {"xdg-terminal-exec", nullptr, nullptr},
    {"konsole", "-e", nullptr},
    {"gnome-terminal", "--", nullptr},
    {"kitty", nullptr, nullptr},
    {"alacritty", "-e", nullptr},
    {"foot", nullptr, nullptr},
    {"wezterm", "start", "--"},
    {"xfce4-terminal", "-x", nullptr},
    {"xterm", "-e", nullptr},
  };

  char **cmd = mime_xcalloc((size_t)argc + 10, sizeof(char *));
  for (size_t i = 0; i < MIME_ARRAY_COUNT(terms); i++) {
    int n = 0;
    cmd[n++] = (char *)terms[i].term;
    if (terms[i].flag1) {
      cmd[n++] = (char *)terms[i].flag1;
    }
    if (terms[i].flag2) {
      cmd[n++] = (char *)terms[i].flag2;
    }
    cmd[n++] = exe;
    cmd[n++] = "run";
    cmd[n++] = "--open";
    if (admin) {
      cmd[n++] = "--admin";
    }
    for (int j = 0; j < argc; j++) {
      cmd[n++] = argv[j];
    }
    cmd[n] = nullptr;
    execvp(terms[i].term, cmd);
  }
  free(cmd);
}
#endif

/* an address with a scheme, "name://". */
static bool is_address(const char *target)
{
    const char *p = target;
    while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
           (p > target && *p && ((*p >= '0' && *p <= '9') || strchr("+-.", *p))))
        p++;
    return p - target >= 2 && !strncmp(p, "://", 3);
}

/* the opener of plasma hands an address over with its %20 turned to spaces, which no address holds. */
static char *escape_spaces(const char *address)
{
    char *out = mime_xmalloc(strlen(address) * 3 + 1), *d = out;
    for (const char *p = address; *p; p++) {
        if (*p == ' ') {
            memcpy(d, "%20", 3);
            d += 3;
        } else {
            *d++ = *p;
        }
    }
    *d = 0;
    return out;
}

/*
 * programs start directly. anything else goes to openwith: an app by its id or name, or what the run box opens, a
 * program found on the path or under App Paths, a document with its program, a shortcut, a url.
 */
/* whether the address is of one of the schemes of a list with commas. */
static bool scheme_listed(const char *address, const char *schemes)
{
    size_t length = (size_t)(strstr(address, "://") - address);
    for (const char *p = schemes; *p;) {
        const char *end = strchrnul(p, ',');
        if ((size_t)(end - p) == length && !strncasecmp(p, address, length))
            return true;
        p = *end ? end + 1 : end;
    }
    return false;
}

int mime_cmd_run(const MimePaths *paths, int argc, char **argv)
{
    bool admin = false;
    bool open_mode = false;
    const char *schemes = nullptr;
    for (;;) {
        if (argc > 0 && strcmp(argv[0], "--admin") == 0) {
            admin = true;
            argc--;
            argv++;
        } else if (argc > 0 && strcmp(argv[0], "--open") == 0) {
            open_mode = true;
            argc--;
            argv++;
        } else if (argc > 1 && strcmp(argv[0], "--protocols") == 0) {
            schemes = argv[1];
            argc -= 2;
            argv += 2;
        } else {
            break;
        }
    }
    if (is_help_flag(argc, argv)) {
      mime_ui_usage("mime run [--admin] [--open] <target> [args]");
      return 0;
    }

    if (argc < 1 || !strncmp(argv[0], "--", 2)) {
      mime_ui_usage("mime run [--admin] [--open] [--protocols <schemes>] <target> [args]");
      return 2;
    }
    /*
     * the entry of a program is also what the desktop opens the addresses of its protocols with, and it has one
     * command line for both. the address comes last, and is run for itself: the machine knows what answers it.
     */
    if (schemes && argc > 1 && is_address(argv[argc - 1]) && scheme_listed(argv[argc - 1], schemes)) {
        argv += argc - 1;
        argc = 1;
    }
    const char *target = argv[0];
    if (is_address(target) && strchr(target, ' ')) {
        char *address = escape_spaces(target);
        int r = run_openwith(paths, "open", admin, address, argc - 1, argv + 1);
        free(address);
        return r;
    }
    char guest[MIME_PATH_MAX];
    bool windows = ((target[0] | 0x20) >= 'a' && (target[0] | 0x20) <= 'z') && target[1] == ':';
    /* elevation goes through the shell's runas verb, so programs go to openwith too. */
    if (windows) {
        char host_file[MIME_PATH_MAX];
        bool needs_uac = mime_paths_to_host(paths, target, host_file, sizeof(host_file)) &&
                         mime_pe_run_level(host_file) >= 2;
        if (is_program(target) && !admin && !needs_uac)
            return run_program(paths, argc, argv);
    } else {
        char cwd[MIME_PATH_MAX], joined[MIME_PATH_MAX], resolved[PATH_MAX];
        if (target[0] == '/')
            mime_strlcpy(joined, target, sizeof(joined));
        else if (getcwd(cwd, sizeof(cwd)))
            mime_path_join(joined, sizeof(joined), cwd, target);
        else
            mime_strlcpy(joined, target, sizeof(joined));
        bool path = target[0] == '/' || !strncmp(target, "./", 2) || !strncmp(target, "../", 3);
        if (realpath(joined, resolved)) {
            if (open_mode && !mime_dir_exists(resolved)) {
#ifdef __linux__
                if (!isatty(STDIN_FILENO) && !isatty(STDOUT_FILENO) &&
                    (is_batch(resolved) ||
                     (is_program(resolved) && is_console_pe(resolved)))) {
                    argv[0] = resolved;
                    launch_in_terminal(paths, admin, argc, argv);
                }
#endif
                char parent[PATH_MAX];
                mime_strlcpy(parent, resolved, sizeof(parent));
                char *slash = strrchr(parent, '/');
                if (slash) {
                    if (slash == parent) {
                        parent[1] = 0;
                    } else {
                        *slash = 0;
                    }
                    if (chdir(parent) != 0) {
                        mime_warn("cannot change directory to %s: %s", parent,
                                  strerror(errno));
                    }
                }
                argv[0] = resolved;
            }
            if (is_program(resolved) && !mime_dir_exists(resolved) && !admin &&
                mime_pe_run_level(resolved) < 2)
                return run_program(paths, argc, argv);
            if (!mime_paths_to_guest(paths, resolved, guest, sizeof(guest))) {
              mime_error("%s: path is outside accessible drives", resolved);
              return 1;
            }
            target = guest;
        }
        else if (path) {
            if (!mime_paths_to_guest(paths, joined, guest, sizeof(guest))) {
              mime_error("%s: path is outside accessible drives", joined);
              return 1;
            }
            target = guest;
        }
    }
    return run_openwith(paths, "open", admin, target, argc - 1, argv + 1);
}

int mime_cmd_apps(const MimePaths *paths, int argc, char **argv)
{
  if (is_help_flag(argc, argv)) {
    mime_ui_usage("mime apps [--installed | --scheme]");
    return 0;
  }

  if (argc == 0)
    return run_openwith(paths, "apps", false, nullptr, 0, nullptr);

  if (argc == 1 && strcmp(argv[0], "--installed") == 0)
    return run_openwith(paths, "installed", false, nullptr, 0, nullptr);

  if (argc == 1 && strcmp(argv[0], "--scheme") == 0)
    return run_openwith(paths, "schemes", false, nullptr, 0, nullptr);

  mime_ui_usage("mime apps [--installed | --scheme]");
  return 2;
}

int mime_cmd_uninstall(const MimePaths *paths, int argc, char **argv)
{
  if (is_help_flag(argc, argv)) {
    mime_ui_usage("mime uninstall <id>");
    return 0;
  }

  if (argc != 1) {
    mime_ui_usage("mime uninstall <id>");
    return 2;
  }

  return run_openwith(paths, "uninstall", false, nullptr, 1, argv);
}

int mime_cmd_features(const MimePaths *paths, int argc, char **argv)
{
  if (is_help_flag(argc, argv)) {
    mime_ui_usage("mime features [list | status <name> | enable <name> "
                  "[--source <file>] | disable <name>]");
    return 0;
  }

  const char *verb = argc > 0 ? argv[0] : "list";
  bool list = strcmp(verb, "list") == 0;
  bool name_needed = strcmp(verb, "status") == 0 ||
                     strcmp(verb, "enable") == 0 ||
                     strcmp(verb, "disable") == 0;

  if ((argc > 0 && !list && !name_needed) || (list && argc > 1) ||
      (name_needed && argc < 2)) {
    mime_ui_usage("mime features [list | status <name> | enable <name> "
                  "[--source <file>] | disable <name>]");
    return 2;
  }
    /* a source file given as a host path is the same file in the machine. */
    char **args = mime_xcalloc((size_t)argc + 1, sizeof(char *));
    char converted[MIME_PATH_MAX];
    int n = 0;
    for (int i = 1; i < argc; i++) {
        args[n++] = argv[i];
        if (strcmp(argv[i], "--source") == 0 && i + 1 < argc) {
            char resolved[PATH_MAX];
            const char *file = argv[++i];
            if (file[0] != '\0' &&
                !(((file[0] | 0x20) >= 'a' && (file[0] | 0x20) <= 'z') &&
                  file[1] == ':') &&
                realpath(file, resolved)) {
              if (!mime_paths_to_guest(paths, resolved, converted,
                                       sizeof(converted))) {
                mime_error("%s: path is outside accessible drives", resolved);
                free(args);
                return 1;
              }
              file = converted;
            }
            args[n++] = (char *)file;
        }
    }
    int result = run_openwith(paths, "features", false, verb, n, args);
    free(args);
    return result;
}

