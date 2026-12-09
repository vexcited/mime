#include "cli_ui.h"
#include "mime_host.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static const char *g_prefix = "mime";
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

void mime_log_set_prefix(const char *prefix)
{
  g_prefix = prefix;
}

void mime_logv(MimeLogLevel level, const char *fmt, va_list ap)
{
  static const char *const names[] = {"info", "warn", "error"};
  static const char *const glyphs[] = {"●", "▲", "✗"};
  static const char *const colors[] = {
    MIME_ANSI_CYAN,
    MIME_ANSI_YELLOW,
    MIME_ANSI_RED,
  };
  FILE *out = level >= MIME_LOG_WARN ? stderr : stdout;
  bool tty = isatty(fileno(out)) != 0;
  bool color = level >= MIME_LOG_WARN ? mime_ui_color_stderr()
                                      : mime_ui_color_stdout();

  pthread_mutex_lock(&g_lock);

  if (tty) {
    if (color) {
      fprintf(out, "%s%s%s%s ", MIME_ANSI_BOLD, colors[level], glyphs[level],
              MIME_ANSI_RESET);

      if (level == MIME_LOG_ERROR)
        fputs(MIME_ANSI_BRIGHT, out);
      else
        fputs(MIME_ANSI_SOFT, out);

      vfprintf(out, fmt, ap);
      fputs(MIME_ANSI_RESET "\n", out);
    }
    else {
      fprintf(out, "%s ", glyphs[level]);
      vfprintf(out, fmt, ap);
      fputc('\n', out);
    }
  }
  else {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    fprintf(out, "%02d:%02d:%02d.%03ld %s: %s: ", tm.tm_hour, tm.tm_min,
            tm.tm_sec, ts.tv_nsec / 1000000, g_prefix, names[level]);
    vfprintf(out, fmt, ap);
    fputc('\n', out);
  }

  fflush(out);
  pthread_mutex_unlock(&g_lock);
}

void mime_log(MimeLogLevel level, const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  mime_logv(level, fmt, ap);
  va_end(ap);
}

void mime_fatal(const char *fmt, ...)
{
  va_list ap;
  va_start(ap, fmt);
  mime_logv(MIME_LOG_ERROR, fmt, ap);
  va_end(ap);
  exit(1);
}
