#include "cli_ui.h"
#include "mime_host.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static bool g_cursor_hidden;
static bool g_atexit_installed;

static void restore_cursor_atexit(void)
{
  if (g_cursor_hidden) {
    ssize_t r = write(STDOUT_FILENO, "\x1b[?25h", 6);
    (void)r;
    g_cursor_hidden = false;
  }
}

static void cursor_hide(void)
{
  if (!mime_ui_stdout_tty() || g_cursor_hidden)
    return;

  if (!g_atexit_installed) {
    atexit(restore_cursor_atexit);
    g_atexit_installed = true;
  }

  fputs("\x1b[?25l", stdout);
  fflush(stdout);
  g_cursor_hidden = true;
}

static void cursor_show(void)
{
  if (!g_cursor_hidden)
    return;

  fputs("\x1b[?25h", stdout);
  fflush(stdout);
  g_cursor_hidden = false;
}

static bool env_dumb_term(void)
{
  const char *term = getenv("TERM");
  return term && strcmp(term, "dumb") == 0;
}

static bool env_no_color(void)
{
  const char *v = getenv("NO_COLOR");
  return v && v[0] != '\0';
}

static bool env_force_color(void)
{
  const char *v = getenv("FORCE_COLOR");

  if (!v)
    v = getenv("CLICOLOR_FORCE");

  return v && v[0] != '\0' && strcmp(v, "0") != 0;
}

bool mime_ui_stdout_tty(void)
{
  return isatty(STDOUT_FILENO) && !env_dumb_term();
}

bool mime_ui_stderr_tty(void)
{
  return isatty(STDERR_FILENO) && !env_dumb_term();
}

bool mime_ui_color_stdout(void)
{
  if (env_no_color() || env_dumb_term())
    return false;

  if (env_force_color())
    return true;

  return isatty(STDOUT_FILENO) != 0;
}

bool mime_ui_color_stderr(void)
{
  if (env_no_color() || env_dumb_term())
    return false;

  if (env_force_color())
    return true;

  return isatty(STDERR_FILENO) != 0;
}

int mime_ui_term_width(void)
{
  struct winsize ws;

  if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
    return (int)ws.ws_col;

  if (ioctl(STDERR_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
    return (int)ws.ws_col;

  return 80;
}

const char *mime_ui_s(bool color, const char *code)
{
  return color ? code : "";
}

void mime_ui_brand(const char *version, const char *tagline)
{
  bool c = mime_ui_color_stdout();

  if (c) {
    printf("%s%s◢◤%s %s%smime%s %s%s%s", MIME_ANSI_BOLD, MIME_ANSI_BRIGHT,
           MIME_ANSI_RESET, MIME_ANSI_BOLD, MIME_ANSI_BRIGHT, MIME_ANSI_RESET,
           MIME_ANSI_MUTED, version, MIME_ANSI_RESET);

    if (tagline && tagline[0]) {
      printf("  %s//%s  %s%s%s", MIME_ANSI_MUTED, MIME_ANSI_RESET,
             MIME_ANSI_SOFT, tagline, MIME_ANSI_RESET);
    }

    putchar('\n');
  }
  else {
    if (tagline && tagline[0])
      printf("mime %s  //  %s\n", version, tagline);
    else
      printf("mime %s\n", version);
  }
}

void mime_ui_section(const char *title)
{
  bool c = mime_ui_color_stdout();

  if (c) {
    printf("\n%s//%s %s%s%s%s\n", MIME_ANSI_MUTED, MIME_ANSI_RESET,
           MIME_ANSI_BOLD, MIME_ANSI_BRIGHT, title, MIME_ANSI_RESET);
  }
  else {
    printf("\n%s:\n", title);
  }
}

void mime_ui_kv(const char *key, const char *value)
{
  mime_ui_kv_colored(key, MIME_ANSI_BRIGHT, value);
}

void mime_ui_kv_colored(const char *key, const char *color, const char *value)
{
  bool c = mime_ui_color_stdout();

  if (c) {
    printf("  %s%-11s%s %s%s%s\n", MIME_ANSI_MUTED, key, MIME_ANSI_RESET,
           color ? color : "", value, MIME_ANSI_RESET);
  }
  else {
    printf("  %-11s %s\n", key, value);
  }
}

static void print_status(FILE *stream, bool color, const char *glyph,
                         const char *glyph_color, const char *text_color,
                         const char *fmt, va_list ap)
{
  if (color) {
    fprintf(stream, "%s%s%s%s ", MIME_ANSI_BOLD, glyph_color, glyph,
            MIME_ANSI_RESET);

    if (text_color && text_color[0])
      fputs(text_color, stream);

    vfprintf(stream, fmt, ap);

    if (text_color && text_color[0])
      fputs(MIME_ANSI_RESET, stream);

    fputc('\n', stream);
  }
  else {
    fprintf(stream, "%s ", glyph);
    vfprintf(stream, fmt, ap);
    fputc('\n', stream);
  }

  fflush(stream);
}

void mime_ui_ok(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  print_status(stdout, mime_ui_color_stdout(), "✓", MIME_ANSI_GREEN,
               MIME_ANSI_BRIGHT, fmt, ap);
  va_end(ap);
}

void mime_ui_info(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  print_status(stdout, mime_ui_color_stdout(), "●", MIME_ANSI_CYAN,
               MIME_ANSI_SOFT, fmt, ap);
  va_end(ap);
}

void mime_ui_warn(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  print_status(stderr, mime_ui_color_stderr(), "▲", MIME_ANSI_YELLOW,
               MIME_ANSI_SOFT, fmt, ap);
  va_end(ap);
}

void mime_ui_error(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  print_status(stderr, mime_ui_color_stderr(), "✗", MIME_ANSI_RED,
               MIME_ANSI_BRIGHT, fmt, ap);
  va_end(ap);
}

static void print_hint(FILE *stream, bool color, const char *label,
                       const char *cmd_fmt, va_list ap)
{
  char cmd[512];
  vsnprintf(cmd, sizeof(cmd), cmd_fmt, ap);

  if (color) {
    fprintf(stream, "  %s%s%s %s%s%s\n", MIME_ANSI_MUTED, label,
            MIME_ANSI_RESET, MIME_ANSI_CYAN, cmd, MIME_ANSI_RESET);
  }
  else {
    fprintf(stream, "  %s %s\n", label, cmd);
  }

  fflush(stream);
}

void mime_ui_hint(const char *label, const char *cmd_fmt, ...)
{
  va_list ap;
  va_start(ap, cmd_fmt);
  print_hint(stderr, mime_ui_color_stderr(), label, cmd_fmt, ap);
  va_end(ap);
}

void mime_ui_tip(const char *label, const char *cmd_fmt, ...)
{
  va_list ap;
  va_start(ap, cmd_fmt);
  print_hint(stdout, mime_ui_color_stdout(), label, cmd_fmt, ap);
  va_end(ap);
}

void mime_ui_usage(const char *fmt, ...)
{
  bool c = mime_ui_color_stderr();
  char text[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);

  if (c) {
    fprintf(stderr, "%sUsage:%s %s%s%s\n", MIME_ANSI_MUTED, MIME_ANSI_RESET,
            MIME_ANSI_CYAN, text, MIME_ANSI_RESET);
  }
  else {
    fprintf(stderr, "usage: %s\n", text);
  }

  fflush(stderr);
}

void mime_ui_format_duration(uint64_t ms, char *out, size_t size)
{
  if (ms < 1000) {
    snprintf(out, size, "%llums", (unsigned long long)ms);
    return;
  }

  uint64_t sec = ms / 1000;

  if (sec < 60) {
    uint64_t tenths = (ms % 1000) / 100;

    if (sec < 10 && tenths > 0)
      snprintf(out, size, "%llu.%llus", (unsigned long long)sec,
               (unsigned long long)tenths);
    else
      snprintf(out, size, "%llus", (unsigned long long)sec);

    return;
  }

  uint64_t min = sec / 60;
  sec %= 60;

  if (min < 60) {
    if (sec)
      snprintf(out, size, "%llum %llus", (unsigned long long)min,
               (unsigned long long)sec);
    else
      snprintf(out, size, "%llum", (unsigned long long)min);

    return;
  }

  uint64_t hr = min / 60;
  min %= 60;

  if (hr < 24) {
    if (min)
      snprintf(out, size, "%lluh %llum", (unsigned long long)hr,
               (unsigned long long)min);
    else
      snprintf(out, size, "%lluh", (unsigned long long)hr);

    return;
  }

  uint64_t days = hr / 24;
  hr %= 24;

  if (hr)
    snprintf(out, size, "%llud %lluh", (unsigned long long)days,
             (unsigned long long)hr);
  else
    snprintf(out, size, "%llud", (unsigned long long)days);
}

void mime_ui_format_bytes(uint64_t bytes, char *out, size_t size)
{
  static const double kb = 1024.0;
  static const double mb = 1024.0 * 1024.0;
  static const double gb = 1024.0 * 1024.0 * 1024.0;

  if (bytes >= (uint64_t)gb)
    snprintf(out, size, "%.2f GB", (double)bytes / gb);
  else if (bytes >= (uint64_t)mb)
    snprintf(out, size, "%.1f MB", (double)bytes / mb);
  else if (bytes >= (uint64_t)kb)
    snprintf(out, size, "%.0f KB", (double)bytes / kb);
  else
    snprintf(out, size, "%llu B", (unsigned long long)bytes);
}

void mime_ui_shorten_path(const char *path, char *out, size_t size)
{
  const char *home = getenv("HOME");

  if (mime_ui_stdout_tty() && home && home[0]) {
    size_t len = strlen(home);

    if (strncmp(path, home, len) == 0 &&
        (path[len] == '/' || path[len] == '\0')) {
      snprintf(out, size, "~%s", path + len);
      return;
    }
  }

  mime_strlcpy(out, path, size);
}

static const char *const g_spinner_frames[] = {
  "⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏",
};

static void spinner_draw(MimeSpinner *sp)
{
  if (!mime_ui_stdout_tty())
    return;

  uint64_t now = mime_now_ns();
  uint64_t elapsed_ms = (now - sp->start_ns) / 1000000ull;
  const char *glyph = g_spinner_frames[sp->frame %
                                       MIME_ARRAY_COUNT(g_spinner_frames)];
  bool c = mime_ui_color_stdout();

  fputs("\r\x1b[2K", stdout);

  if (c) {
    printf("%s%s%s %s%s%s", MIME_ANSI_CYAN, glyph, MIME_ANSI_RESET,
           MIME_ANSI_BRIGHT, sp->label, MIME_ANSI_RESET);

    if (elapsed_ms >= 500) {
      printf("  %s%.1fs%s", MIME_ANSI_MUTED, (double)elapsed_ms / 1000.0,
             MIME_ANSI_RESET);
    }
  }
  else {
    printf("%s %s", glyph, sp->label);

    if (elapsed_ms >= 500)
      printf("  %.1fs", (double)elapsed_ms / 1000.0);
  }

  fflush(stdout);
  sp->last_draw_ns = now;
  sp->frame++;
}

void mime_spinner_init(MimeSpinner *sp, const char *label)
{
  memset(sp, 0, sizeof(*sp));
  mime_strlcpy(sp->label, label ? label : "", sizeof(sp->label));
  sp->start_ns = mime_now_ns();
  sp->active = true;
  pthread_mutex_init(&sp->lock, nullptr);

  if (mime_ui_stdout_tty()) {
    cursor_hide();
    spinner_draw(sp);
  }
}

void mime_spinner_tick(MimeSpinner *sp)
{
  if (!sp->active || !mime_ui_stdout_tty())
    return;

  uint64_t now = mime_now_ns();

  if (now - sp->last_draw_ns < 80ull * 1000000ull)
    return;

  spinner_draw(sp);
}

void mime_spinner_set_label(MimeSpinner *sp, const char *label)
{
  if (!sp->active)
    return;

  pthread_mutex_lock(&sp->lock);
  mime_strlcpy(sp->label, label ? label : "", sizeof(sp->label));
  pthread_mutex_unlock(&sp->lock);
}

static void *spinner_thread_main(void *arg)
{
  MimeSpinner *sp = arg;
  mime_set_thread_name("mime-spinner");

  for (;;) {
    pthread_mutex_lock(&sp->lock);

    if (sp->stop_flag) {
      pthread_mutex_unlock(&sp->lock);
      break;
    }

    spinner_draw(sp);
    pthread_mutex_unlock(&sp->lock);
    usleep(80000);
  }

  return nullptr;
}

void mime_spinner_start(MimeSpinner *sp, const char *label)
{
  mime_spinner_init(sp, label);

  if (!mime_ui_stdout_tty())
    return;

  if (pthread_create(&sp->thread, nullptr, spinner_thread_main, sp) == 0)
    sp->threaded = true;
}

static void spinner_stop_internal(MimeSpinner *sp)
{
  if (!sp->active)
    return;

  if (sp->threaded) {
    pthread_mutex_lock(&sp->lock);
    sp->stop_flag = true;
    pthread_mutex_unlock(&sp->lock);
    pthread_join(sp->thread, nullptr);
    sp->threaded = false;
  }

  if (mime_ui_stdout_tty()) {
    fputs("\r\x1b[2K", stdout);
    fflush(stdout);
    cursor_show();
  }

  pthread_mutex_destroy(&sp->lock);
  sp->active = false;
}

void mime_spinner_clear(MimeSpinner *sp)
{
  spinner_stop_internal(sp);
}

void mime_spinner_done(MimeSpinner *sp, const char *fmt, ...)
{
  spinner_stop_internal(sp);

  if (!fmt || !fmt[0])
    return;

  va_list ap;
  va_start(ap, fmt);
  print_status(stdout, mime_ui_color_stdout(), "✓", MIME_ANSI_GREEN,
               MIME_ANSI_BRIGHT, fmt, ap);
  va_end(ap);
}

void mime_spinner_warn(MimeSpinner *sp, const char *fmt, ...)
{
  spinner_stop_internal(sp);

  if (!fmt || !fmt[0])
    return;

  va_list ap;
  va_start(ap, fmt);
  print_status(stderr, mime_ui_color_stderr(), "▲", MIME_ANSI_YELLOW,
               MIME_ANSI_SOFT, fmt, ap);
  va_end(ap);
}

void mime_spinner_fail(MimeSpinner *sp, const char *fmt, ...)
{
  spinner_stop_internal(sp);

  if (!fmt || !fmt[0])
    return;

  va_list ap;
  va_start(ap, fmt);
  print_status(stderr, mime_ui_color_stderr(), "✗", MIME_ANSI_RED,
               MIME_ANSI_BRIGHT, fmt, ap);
  va_end(ap);
}

static MimeProgressHookFn g_progress_hook;
static void *g_progress_hook_ctx;

void mime_cli_set_progress_hook(MimeProgressHookFn fn, void *ctx)
{
  g_progress_hook = fn;
  g_progress_hook_ctx = ctx;
}

static void progress_emit_hook(MimeProgress *p)
{
  if (!g_progress_hook)
    return;

  uint64_t now = mime_now_ns();

  if (p->bytes_done > p->rate_bytes && now > p->rate_ns) {
    uint64_t dt_ns = now - p->rate_ns;

    if (dt_ns >= 350ull * 1000000ull) {
      double sample = (double)(p->bytes_done - p->rate_bytes) * 1e9 /
                      (double)dt_ns;
      p->rate_bps = p->rate_bps > 0.0 ? p->rate_bps * 0.7 + sample * 0.3
                                      : sample;
      p->rate_ns = now;
      p->rate_bytes = p->bytes_done;
    }
  }

  int32_t permille = -1;

  if (p->total > 0) {
    double ratio = (double)p->current / (double)p->total;
    if (ratio < 0.0)
      ratio = 0.0;
    if (ratio > 1.0)
      ratio = 1.0;
    permille = (int32_t)(ratio * 1000.0 + 0.5);
    if (permille > 1000)
      permille = 1000;
  }

  char meta[128] = "";

  if (p->is_bytes) {
    char have[32], all[32];
    mime_ui_format_bytes(p->current, have, sizeof(have));
    mime_ui_format_bytes(p->total, all, sizeof(all));
    snprintf(meta, sizeof(meta), "%s / %s", have, all);
  }
  else if (p->total > 0) {
    if (p->unit[0]) {
      snprintf(meta, sizeof(meta), "%llu / %llu %s",
               (unsigned long long)p->current, (unsigned long long)p->total,
               p->unit);
    }
    else {
      snprintf(meta, sizeof(meta), "%llu / %llu",
               (unsigned long long)p->current, (unsigned long long)p->total);
    }
  }

  char detail[256] = "";

  if (p->rate_bps >= 1024.0) {
    char rate[32];
    mime_ui_format_bytes((uint64_t)p->rate_bps, rate, sizeof(rate));
    uint64_t ref_total = p->is_bytes ? p->total : p->bytes_total;
    uint64_t ref_done = p->is_bytes ? p->current : p->bytes_done;

    if (ref_total > ref_done && p->rate_bps > 0.0) {
      uint64_t left_ms = (uint64_t)(((double)(ref_total - ref_done) /
                                     p->rate_bps) * 1000.0);
      char eta[24];
      mime_ui_format_duration(left_ms, eta, sizeof(eta));
      snprintf(detail, sizeof(detail), "%s · %s/s · %s left", meta, rate, eta);
    }
    else {
      snprintf(detail, sizeof(detail), "%s · %s/s", meta, rate);
    }
  }
  else {
    mime_strlcpy(detail, meta, sizeof(detail));
  }

  p->last_draw_ns = now;
  g_progress_hook(p->label, detail, permille, g_progress_hook_ctx);
}

void mime_progress_begin(MimeProgress *p, const char *label, uint64_t total,
                         const char *unit, bool is_bytes)
{
  memset(p, 0, sizeof(*p));
  mime_strlcpy(p->label, label ? label : "", sizeof(p->label));
  mime_strlcpy(p->unit, unit ? unit : "", sizeof(p->unit));
  p->total = total;
  p->is_bytes = is_bytes;
  p->start_ns = mime_now_ns();
  p->rate_ns = p->start_ns;
  p->active = true;

  if (mime_ui_stdout_tty()) {
    cursor_hide();
  }
  else {
    if (g_progress_hook) {
      g_progress_hook(p->label, "", total ? 0 : -1, g_progress_hook_ctx);
    }
    if (label && label[0]) {
      printf("%s...\n", label);
      fflush(stdout);
    }
  }
}

void mime_progress_set_bytes_total(MimeProgress *p, uint64_t bytes_total)
{
  p->bytes_total = bytes_total;
}

static void progress_draw(MimeProgress *p)
{
  if (!mime_ui_stdout_tty())
    return;

  uint64_t now = mime_now_ns();

  if (p->bytes_done > p->rate_bytes && now > p->rate_ns) {
    uint64_t dt_ns = now - p->rate_ns;

    if (dt_ns >= 350ull * 1000000ull) {
      double sample = (double)(p->bytes_done - p->rate_bytes) * 1e9 /
                      (double)dt_ns;
      p->rate_bps = p->rate_bps > 0.0 ? p->rate_bps * 0.7 + sample * 0.3
                                      : sample;
      p->rate_ns = now;
      p->rate_bytes = p->bytes_done;
    }
  }

  double ratio = 0.0;

  if (p->total > 0)
    ratio = (double)p->current / (double)p->total;

  if (ratio < 0.0)
    ratio = 0.0;

  if (ratio > 1.0)
    ratio = 1.0;

  int pct = (int)(ratio * 100.0 + 0.5);

  if (pct > 100)
    pct = 100;

  char meta[128] = "";

  if (p->is_bytes) {
    char have[32], all[32];
    mime_ui_format_bytes(p->current, have, sizeof(have));
    mime_ui_format_bytes(p->total, all, sizeof(all));
    snprintf(meta, sizeof(meta), "%s / %s", have, all);
  }
  else {
    if (p->unit[0]) {
      snprintf(meta, sizeof(meta), "%llu/%llu %s",
               (unsigned long long)p->current, (unsigned long long)p->total,
               p->unit);
    }
    else {
      snprintf(meta, sizeof(meta), "%llu/%llu", (unsigned long long)p->current,
               (unsigned long long)p->total);
    }
  }

  char speed_eta[64] = "";

  if (p->rate_bps >= 1024.0) {
    char rate[32];
    mime_ui_format_bytes((uint64_t)p->rate_bps, rate, sizeof(rate));
    uint64_t ref_total = p->is_bytes ? p->total : p->bytes_total;
    uint64_t ref_done = p->is_bytes ? p->current : p->bytes_done;

    if (ref_total > ref_done && p->rate_bps > 0.0) {
      uint64_t left_ms = (uint64_t)(((double)(ref_total - ref_done) /
                                     p->rate_bps) * 1000.0);
      char eta[24];
      mime_ui_format_duration(left_ms, eta, sizeof(eta));
      snprintf(speed_eta, sizeof(speed_eta), "  %s/s  ~%s", rate, eta);
    }
    else {
      snprintf(speed_eta, sizeof(speed_eta), "  %s/s", rate);
    }
  }

  int width = mime_ui_term_width();
  int fixed = 2 + (int)strlen(p->label) + 2 + 2 + 5 + 2 + (int)strlen(meta) +
              (int)strlen(speed_eta) + 2;
  int bar_width = width - fixed;

  if (bar_width > 28)
    bar_width = 28;

  if (bar_width < 10)
    bar_width = 10;

  int filled = (int)(ratio * (double)bar_width + 0.5);

  if (filled > bar_width)
    filled = bar_width;

  const char *glyph = g_spinner_frames[p->frame %
                                       MIME_ARRAY_COUNT(g_spinner_frames)];
  bool c = mime_ui_color_stdout();

  fputs("\r\x1b[2K", stdout);

  if (c) {
    printf("%s%s%s %s%s%s  %s[%s", MIME_ANSI_CYAN, glyph, MIME_ANSI_RESET,
           MIME_ANSI_BRIGHT, p->label, MIME_ANSI_RESET, MIME_ANSI_MUTED,
           MIME_ANSI_RESET);
    fputs(MIME_ANSI_BRIGHT, stdout);

    for (int i = 0; i < filled; i++)
      fputs("█", stdout);

    fputs(MIME_ANSI_MUTED, stdout);

    for (int i = filled; i < bar_width; i++)
      fputs("░", stdout);

    printf("]%s %s%3d%%%s  %s%s%s%s", MIME_ANSI_RESET, MIME_ANSI_BOLD, pct,
           MIME_ANSI_RESET, MIME_ANSI_SOFT, meta, MIME_ANSI_MUTED, speed_eta);
    fputs(MIME_ANSI_RESET, stdout);
  }
  else {
    printf("%s %s  [", glyph, p->label);

    for (int i = 0; i < filled; i++)
      fputs("█", stdout);

    for (int i = filled; i < bar_width; i++)
      fputs("░", stdout);

    printf("] %3d%%  %s%s", pct, meta, speed_eta);
  }

  fflush(stdout);
  p->last_draw_ns = now;
  p->frame++;
}

void mime_progress_update(MimeProgress *p, uint64_t current,
                          uint64_t bytes_done)
{
  if (!p->active)
    return;

  p->current = current;
  p->bytes_done = bytes_done;

  if (!mime_ui_stdout_tty()) {
    if (!g_progress_hook)
      return;

    uint64_t now = mime_now_ns();
    if (p->last_draw_ns && current < p->total &&
        now - p->last_draw_ns < 100ull * 1000000ull)
      return;

    progress_emit_hook(p);
    return;
  }

  uint64_t now = mime_now_ns();

  if (p->last_draw_ns && current < p->total &&
      now - p->last_draw_ns < 60ull * 1000000ull)
    return;

  progress_draw(p);
}

void mime_progress_clear(MimeProgress *p)
{
  if (!p->active)
    return;

  if (mime_ui_stdout_tty()) {
    fputs("\r\x1b[2K", stdout);
    fflush(stdout);
    cursor_show();
  }

  p->active = false;
}

void mime_progress_done(MimeProgress *p, const char *fmt, ...)
{
  mime_progress_clear(p);

  if (!fmt || !fmt[0])
    return;

  va_list ap;
  va_start(ap, fmt);
  print_status(stdout, mime_ui_color_stdout(), "✓", MIME_ANSI_GREEN,
               MIME_ANSI_BRIGHT, fmt, ap);
  va_end(ap);
}
