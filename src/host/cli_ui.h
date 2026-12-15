#ifndef MIME_CLI_UI_H
#define MIME_CLI_UI_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define MIME_ANSI_RESET "\x1b[0m"
#define MIME_ANSI_BOLD "\x1b[1m"
#define MIME_ANSI_DIM "\x1b[2m"
#define MIME_ANSI_INVERT "\x1b[7m"
#define MIME_ANSI_BRIGHT "\x1b[97m"
#define MIME_ANSI_SOFT "\x1b[37m"
#define MIME_ANSI_MUTED "\x1b[90m"
#define MIME_ANSI_GREEN "\x1b[92m"
#define MIME_ANSI_YELLOW "\x1b[93m"
#define MIME_ANSI_RED "\x1b[91m"
#define MIME_ANSI_CYAN "\x1b[96m"

bool mime_ui_stdout_tty(void);
bool mime_ui_stderr_tty(void);
bool mime_ui_color_stdout(void);
bool mime_ui_color_stderr(void);
int mime_ui_term_width(void);

const char *mime_ui_s(bool color, const char *code);

void mime_ui_brand(const char *version, const char *tagline);
void mime_ui_section(const char *title);
void mime_ui_kv(const char *key, const char *value);
void mime_ui_kv_colored(const char *key, const char *color, const char *value);

[[gnu::format(printf, 1, 2)]] void mime_ui_ok(const char *fmt, ...);
[[gnu::format(printf, 1, 2)]] void mime_ui_info(const char *fmt, ...);
[[gnu::format(printf, 1, 2)]] void mime_ui_warn(const char *fmt, ...);
[[gnu::format(printf, 1, 2)]] void mime_ui_error(const char *fmt, ...);
[[gnu::format(printf, 2, 3)]] void mime_ui_hint(const char *label,
                                                const char *cmd_fmt, ...);
[[gnu::format(printf, 2, 3)]] void mime_ui_tip(const char *label,
                                               const char *cmd_fmt, ...);
[[gnu::format(printf, 1, 2)]] void mime_ui_usage(const char *fmt, ...);

void mime_ui_format_duration(uint64_t ms, char *out, size_t size);
void mime_ui_format_bytes(uint64_t bytes, char *out, size_t size);
void mime_ui_shorten_path(const char *path, char *out, size_t size);

typedef struct MimeSpinner {
  char label[160];
  uint64_t start_ns;
  uint64_t last_draw_ns;
  unsigned frame;
  bool active;
  bool threaded;
  bool stop_flag;
  pthread_t thread;
  pthread_mutex_t lock;
} MimeSpinner;

void mime_spinner_init(MimeSpinner *sp, const char *label);
void mime_spinner_tick(MimeSpinner *sp);
void mime_spinner_set_label(MimeSpinner *sp, const char *label);
void mime_spinner_start(MimeSpinner *sp, const char *label);
void mime_spinner_clear(MimeSpinner *sp);
[[gnu::format(printf, 2, 3)]] void mime_spinner_done(MimeSpinner *sp,
                                                     const char *fmt, ...);
[[gnu::format(printf, 2, 3)]] void mime_spinner_warn(MimeSpinner *sp,
                                                     const char *fmt, ...);
[[gnu::format(printf, 2, 3)]] void mime_spinner_fail(MimeSpinner *sp,
                                                     const char *fmt, ...);

typedef struct MimeProgress {
  const char *item;
  char label[96];
  char unit[24];
  uint64_t total;
  uint64_t current;
  uint64_t bytes_done;
  uint64_t bytes_total;
  uint64_t start_ns;
  uint64_t last_draw_ns;
  uint64_t rate_ns;
  uint64_t rate_bytes;
  double rate_bps;
  unsigned frame;
  bool is_bytes;
  bool terminal;
  bool active;
} MimeProgress;

typedef void (*MimeProgressHookFn)(const char *label, const char *detail,
                                   int32_t permille, void *ctx);

void mime_cli_set_progress_hook(MimeProgressHookFn fn, void *ctx);

void mime_progress_begin(MimeProgress *p, const char *label, uint64_t total,
                         const char *unit, bool is_bytes);
void mime_progress_set_bytes_total(MimeProgress *p, uint64_t bytes_total);
void mime_progress_update(MimeProgress *p, uint64_t current,
                          uint64_t bytes_done);
void mime_progress_clear(MimeProgress *p);
[[gnu::format(printf, 2, 3)]] void mime_progress_done(MimeProgress *p,
                                                      const char *fmt, ...);

#endif
