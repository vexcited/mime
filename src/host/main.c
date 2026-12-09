#include "cli_ui.h"
#include "instance.h"
#include "invoker.h"
#include "mime_cli.h"
#include "ui/app_identity.h"
#include "ui/ui.h"
#ifdef __linux__
#include "vmm/vmm.h"
#endif

#include <stdio.h>
#include <string.h>

static void print_cmd(const char *name, const char *args, const char *desc)
{
  bool c = mime_ui_color_stdout();
  int col = 31;
  int len = (int)strlen(name) + (args[0] ? 1 + (int)strlen(args) : 0);

  if (c) {
    printf("  %s%s%s%s", MIME_ANSI_BOLD, MIME_ANSI_BRIGHT, name,
           MIME_ANSI_RESET);

    if (args[0])
      printf(" %s%s%s", MIME_ANSI_CYAN, args, MIME_ANSI_RESET);
  }
  else {
    printf("  %s", name);

    if (args[0])
      printf(" %s", args);
  }

  if (len >= col) {
    printf("\n  %-*s", col, "");
  }
  else {
    for (int i = len; i < col; i++)
      putchar(' ');
  }

  if (c)
    printf(" %s%s%s\n", MIME_ANSI_SOFT, desc, MIME_ANSI_RESET);
  else
    printf(" %s\n", desc);
}

static void print_example(const char *cmd, const char *desc)
{
  bool c = mime_ui_color_stdout();

  if (c) {
    printf("  %s$%s %s%-29s%s %s%s%s\n", MIME_ANSI_MUTED, MIME_ANSI_RESET,
           MIME_ANSI_CYAN, cmd, MIME_ANSI_RESET, MIME_ANSI_MUTED, desc,
           MIME_ANSI_RESET);
  }
  else {
    printf("  $ %-29s %s\n", cmd, desc);
  }
}

static void usage(void)
{
  bool c = mime_ui_color_stdout();

#ifdef __APPLE__
  mime_ui_brand(MIME_VERSION_STRING, "Run Windows programs on macOS");
#else
  mime_ui_brand(MIME_VERSION_STRING, "Run Windows programs on Linux");
#endif

  printf("\n%sUsage:%s  %smime%s %s<command>%s %s[options]%s\n",
         mime_ui_s(c, MIME_ANSI_MUTED), mime_ui_s(c, MIME_ANSI_RESET),
         mime_ui_s(c, MIME_ANSI_BOLD MIME_ANSI_BRIGHT),
         mime_ui_s(c, MIME_ANSI_RESET), mime_ui_s(c, MIME_ANSI_CYAN),
         mime_ui_s(c, MIME_ANSI_RESET), mime_ui_s(c, MIME_ANSI_MUTED),
         mime_ui_s(c, MIME_ANSI_RESET));

  mime_ui_section("MACHINE");
  print_cmd("setup", "", "Download Windows files and prepare drive C:");
#ifdef __APPLE__
  print_cmd("up", "", "Start Mime in the background");
#else
  print_cmd("up", "", "Start Mime in the background with sudo");
#endif
  print_cmd("down", "[--force]",
            "Stop Mime safely, or power off with --force");
  print_cmd("status", "", "Show machine state, uptime, and file paths");

  mime_ui_section("PROGRAMS");
  print_cmd("run", "[--admin] <target> [args]",
            "Launch an .exe, app name, file, or URL");
  print_cmd("apps", "[--installed | --scheme]",
            "List Start Menu apps, programs, or URL links");
  print_cmd("uninstall", "<id>", "Remove an installed Windows program");

  mime_ui_section("FEATURES & SETTINGS");
  print_cmd("features", "[list | status | enable | disable]",
            "Manage Windows components like .NET or fonts");
  print_cmd("config", "[get | set <key> <val>]",
            "View or change locale and internet settings");

  mime_ui_section("QUICK START");
#ifdef __APPLE__
  print_example("mime up", "Start Mime and download Windows files once");
#else
  print_example("sudo mime up", "Start Mime and download Windows files once");
#endif
  print_example("mime run notepad", "Open a Windows app");
  print_example("mime run ~/setup.exe", "Install a Windows program");
  putchar('\n');
}

int main(int argc, char **argv)
{
#ifdef __linux__
  int bind_result = mime_net_bind_helper(argc, argv);
  if (bind_result >= 0)
    return bind_result;
#endif

  int presence_result = mime_ui_presence_helper(argc, argv);
  if (presence_result >= 0)
    return presence_result;

  /* Shows a host dialog when the desktop has no helper for it. */
  int dialog_result = mime_ui_dialog_helper(argc, argv);
  if (dialog_result >= 0)
    return dialog_result;

  int proxy_result = mime_app_proxy_main(argc, argv);
  if (proxy_result >= 0)
    return proxy_result;

  int lock_fd;
  if (mime_instance_accept_launch(&lock_fd)) {
    MimePaths paths;
    if (!mime_paths_init(&paths))
      return 1;

    return mime_vmm_main(&paths, lock_fd);
  }

  if (argc < 2) {
    usage();
    return 2;
  }

  mime_invoker_adopt();

  /* up needs root for hardware tables and drops it itself. */
  if (strcmp(argv[1], "up") != 0 && !mime_invoker_drop())
    return 1;

  MimePaths paths;
  if (!mime_paths_init(&paths))
    return 1;

  const char *cmd = argv[1];

  if (strcmp(cmd, "up") == 0)
    return mime_cmd_up(&paths, argc - 2, argv + 2);

  if (strcmp(cmd, "run") == 0)
    return mime_cmd_run(&paths, argc - 2, argv + 2);

  if (strcmp(cmd, "apps") == 0)
    return mime_cmd_apps(&paths, argc - 2, argv + 2);

  if (strcmp(cmd, "uninstall") == 0)
    return mime_cmd_uninstall(&paths, argc - 2, argv + 2);

  if (strcmp(cmd, "features") == 0)
    return mime_cmd_features(&paths, argc - 2, argv + 2);

  if (strcmp(cmd, "setup") == 0)
    return mime_cmd_setup(&paths, argc - 2, argv + 2);

  if (strcmp(cmd, "down") == 0)
    return mime_cmd_down(&paths, argc - 2, argv + 2);

  if (strcmp(cmd, "status") == 0)
    return mime_cmd_status(&paths, argc - 2, argv + 2);

  if (strcmp(cmd, "config") == 0)
    return mime_cmd_config(&paths, argc - 2, argv + 2);

  if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0 ||
      strcmp(cmd, "-v") == 0) {
    if (mime_ui_stdout_tty())
      mime_ui_brand(MIME_VERSION_STRING, nullptr);
    else
      printf("mime %s\n", MIME_VERSION_STRING);

    return 0;
  }

  if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 ||
      strcmp(cmd, "-h") == 0) {
    usage();
    return 0;
  }

  mime_ui_error("Unknown command '%s'.", cmd);
  mime_ui_hint("Run:", "mime help");
  return 2;
}
