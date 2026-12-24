#include "host_assets.h"
#include "../mime_host.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef MIME_HAVE_SDBUS
#include <systemd/sd-bus.h>
#endif

#if defined(MIME_HAS_FFMPEG) && defined(MIME_HAS_AVFORMAT)
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/log.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#endif

#define XCUR_MAGIC 0x72756358u
#define XCUR_TYPE_IMAGE 0xfffd0002u
#define MAX_THEMES 16
#define MAX_CUR_SIZES 8
#define MAX_ANI_FRAMES 64
#define MAX_WAV_BYTES (8u << 20)

#define PORTAL_BUS "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define PORTAL_IFACE "org.freedesktop.portal.Settings"

typedef struct XcurFrame {
  uint32_t nominal;
  uint32_t width;
  uint32_t height;
  uint32_t hot_x;
  uint32_t hot_y;
  uint32_t delay_ms;
  const uint8_t *pixels;
} XcurFrame;

typedef struct CursorSpec {
  const char *win_name;
  bool animated;
  const char *aliases[6];
  const char *xnames[5];
} CursorSpec;

typedef struct SoundSpec {
  const char *win_name;
  const char *fdo_names[4];
} SoundSpec;

static const CursorSpec g_cursor_specs[] = {
  {
    "aero_arrow.cur",
    false,
    {"aero_arrow_l.cur", "aero_arrow_xl.cur", "arrow_m.cur", "arrow_l.cur",
     "arrow_r.cur", "larrow.cur"},
    {"default", "left_ptr", "arrow", nullptr, nullptr},
  },
  {
    "aero_helpsel.cur",
    false,
    {"aero_helpsel_l.cur", "aero_helpsel_xl.cur", "help_m.cur", "help_l.cur",
     "help_r.cur", nullptr},
    {"help", "question_arrow", "left_ptr_help", "whats_this", "default"},
  },
  {
    "aero_working.ani",
    true,
    {"aero_working_l.ani", "aero_working_xl.ani", nullptr, nullptr, nullptr,
     nullptr},
    {"progress", "left_ptr_watch", "half-busy", "wait", "default"},
  },
  {
    "aero_busy.ani",
    true,
    {"aero_busy_l.ani", "aero_busy_xl.ani", nullptr, nullptr, nullptr,
     nullptr},
    {"wait", "watch", "progress", "left_ptr_watch", "default"},
  },
  {
    "aero_link.cur",
    false,
    {"aero_link_l.cur", "aero_link_xl.cur", "aero_link_i.cur", nullptr,
     nullptr, nullptr},
    {"pointer", "hand2", "hand1", "pointing_hand", "default"},
  },
  {
    "aero_move.cur",
    false,
    {"aero_move_l.cur", "aero_move_xl.cur", "move_m.cur", "move_l.cur",
     "move_r.cur", "lmove.cur"},
    {"move", "fleur", "all-scroll", "size_all", "default"},
  },
  {
    "aero_ns.cur",
    false,
    {"aero_ns_l.cur", "aero_ns_xl.cur", "size4_m.cur", "size4_l.cur",
     "size4_r.cur", "lns.cur"},
    {"ns-resize", "sb_v_double_arrow", "size_ver", "v_double_arrow",
     "default"},
  },
  {
    "aero_ew.cur",
    false,
    {"aero_ew_l.cur", "aero_ew_xl.cur", "size3_m.cur", "size3_l.cur",
     "size3_r.cur", "lwe.cur"},
    {"ew-resize", "sb_h_double_arrow", "size_hor", "h_double_arrow",
     "default"},
  },
  {
    "aero_nwse.cur",
    false,
    {"aero_nwse_l.cur", "aero_nwse_xl.cur", "size2_m.cur", "size2_l.cur",
     "size2_r.cur", "lnwse.cur"},
    {"nwse-resize", "size_fdiag", "bd_double_arrow", "top_left_corner",
     "default"},
  },
  {
    "aero_nesw.cur",
    false,
    {"aero_nesw_l.cur", "aero_nesw_xl.cur", "size1_m.cur", "size1_l.cur",
     "size1_r.cur", "lnesw.cur"},
    {"nesw-resize", "size_bdiag", "fd_double_arrow", "top_right_corner",
     "default"},
  },
  {
    "aero_unavail.cur",
    false,
    {"aero_unavail_l.cur", "aero_unavail_xl.cur", "no_m.cur", "no_l.cur",
     "no_r.cur", "lnodrop.cur"},
    {"not-allowed", "crossed_circle", "forbidden", "circle", "default"},
  },
  {
    "aero_up.cur",
    false,
    {"aero_up_l.cur", "aero_up_xl.cur", "up_m.cur", "up_l.cur", "up_r.cur",
     nullptr},
    {"up-arrow", "center_ptr", "sb_up_arrow", "default", nullptr},
  },
  {
    "aero_pen.cur",
    false,
    {"aero_pen_l.cur", "aero_pen_xl.cur", "pen_m.cur", "pen_l.cur",
     "pen_r.cur", nullptr},
    {"pencil", "draft", "default", nullptr, nullptr},
  },
  {
    "aero_pin.cur",
    false,
    {"aero_pin_l.cur", "aero_pin_xl.cur", "pin_m.cur", "pin_l.cur",
     "pin_r.cur", "lpin.cur"},
    {"pointer", "hand2", "default", nullptr, nullptr},
  },
  {
    "aero_person.cur",
    false,
    {"aero_person_l.cur", "aero_person_xl.cur", "person_m.cur",
     "person_l.cur", "person_r.cur", "lperson.cur"},
    {"pointer", "hand2", "default", nullptr, nullptr},
  },
  {
    "beam_r.cur",
    false,
    {"beam_m.cur", "beam_l.cur", "libeam.cur", nullptr, nullptr, nullptr},
    {"text", "xterm", "ibeam", "default", nullptr},
  },
  {
    "cross_r.cur",
    false,
    {"cross_m.cur", "cross_l.cur", "lcross.cur", nullptr, nullptr, nullptr},
    {"crosshair", "cross", "tcross", "default", nullptr},
  },
  {
    "busy_r.cur",
    false,
    {"busy_m.cur", "busy_l.cur", "lwait.cur", nullptr, nullptr, nullptr},
    {"wait", "watch", "default", nullptr, nullptr},
  },
  {
    "wait_r.cur",
    false,
    {"wait_m.cur", "wait_l.cur", "lappstrt.cur", nullptr, nullptr, nullptr},
    {"progress", "left_ptr_watch", "wait", "default", nullptr},
  },
};

static const SoundSpec g_sound_specs[] = {
  {"Windows Background.wav",
   {"bell", "dialog-information", "audio-volume-change", nullptr}},
  {"Windows Ding.wav",
   {"bell", "dialog-information", "audio-volume-change", nullptr}},
  {"ding.wav", {"bell", "dialog-information", nullptr, nullptr}},
  {"Windows Default.wav", {"bell", "dialog-information", nullptr, nullptr}},
  {"Windows Foreground.wav", {"dialog-warning", "bell", nullptr, nullptr}},
  {"Windows Exclamation.wav", {"dialog-warning", "bell", nullptr, nullptr}},
  {"chord.wav", {"dialog-warning", "bell", nullptr, nullptr}},
  {"Windows Critical Stop.wav",
   {"dialog-error", "dialog-warning", "bell", nullptr}},
  {"Windows Error.wav", {"dialog-error", "dialog-warning", "bell", nullptr}},
  {"Windows Notify System Generic.wav",
   {"message", "dialog-information", "bell", nullptr}},
  {"Windows Notify.wav", {"message", "dialog-information", "bell", nullptr}},
  {"notify.wav", {"message", "dialog-information", "bell", nullptr}},
  {"Windows Balloon.wav", {"message", "dialog-information", "bell", nullptr}},
  {"Windows Notify Messaging.wav",
   {"message-new-instant", "message", "dialog-information", nullptr}},
  {"Windows Notify Email.wav",
   {"message-new-instant", "message", "dialog-information", nullptr}},
  {"Windows Message Nudge.wav",
   {"message-new-instant", "message", "bell", nullptr}},
  {"Windows Notify Calendar.wav",
   {"message", "dialog-information", "bell", nullptr}},
  {"Windows Calendar.wav",
   {"message", "dialog-information", "bell", nullptr}},
  {"Windows Hardware Insert.wav",
   {"device-added", "power-plug", "dialog-information", nullptr}},
  {"Windows Hardware Remove.wav",
   {"device-removed", "power-unplug", "dialog-information", nullptr}},
  {"Windows Hardware Fail.wav",
   {"dialog-error", "dialog-warning", "bell", nullptr}},
  {"Windows Battery Low.wav",
   {"suspend-error", "dialog-warning", "dialog-error", nullptr}},
  {"Windows Battery Critical.wav",
   {"dialog-error", "suspend-error", "dialog-warning", nullptr}},
  {"Windows Print complete.wav",
   {"complete", "dialog-information", nullptr, nullptr}},
  {"tada.wav", {"complete", "dialog-information", nullptr, nullptr}},
  {"chimes.wav", {"complete", "dialog-information", nullptr, nullptr}},
  {"Windows Recycle.wav",
   {"trash-empty", "complete", "audio-volume-change", nullptr}},
  {"recycle.wav",
   {"trash-empty", "complete", "audio-volume-change", nullptr}},
  {"Windows Unlock.wav",
   {"service-login", "desktop-login", "complete", nullptr}},
  {"Windows Logon.wav",
   {"service-login", "desktop-login", "complete", nullptr}},
  {"Windows Startup.wav",
   {"desktop-login", "service-login", "complete", nullptr}},
  {"Windows Logoff Sound.wav",
   {"service-logout", "desktop-logout", nullptr, nullptr}},
  {"Windows Shutdown.wav",
   {"desktop-logout", "service-logout", nullptr, nullptr}},
  {"Windows User Account Control.wav",
   {"dialog-warning", "bell", nullptr, nullptr}},
  {"Windows Navigation Start.wav",
   {"audio-volume-change", "dialog-information", nullptr, nullptr}},
  {"Windows Menu Command.wav",
   {"audio-volume-change", "dialog-information", nullptr, nullptr}},
  {"Windows Popup Blocked.wav",
   {"dialog-warning", "audio-volume-change", nullptr, nullptr}},
  {"Windows Feed Discovered.wav",
   {"dialog-information", "bell", nullptr, nullptr}},
  {"Windows Information Bar.wav",
   {"dialog-information", "bell", nullptr, nullptr}},
  {"Windows Proximity Notification.wav",
   {"message", "dialog-information", nullptr, nullptr}},
  {"Windows Proximity Connection.wav",
   {"device-added", "dialog-information", nullptr, nullptr}},
  {"Alarm01.wav", {"alarm-clock-elapsed", "bell", nullptr, nullptr}},
  {"Alarm02.wav", {"alarm-clock-elapsed", "bell", nullptr, nullptr}},
  {"Alarm03.wav", {"alarm-clock-elapsed", "bell", nullptr, nullptr}},
  {"Alarm04.wav", {"alarm-clock-elapsed", "bell", nullptr, nullptr}},
  {"Alarm05.wav", {"alarm-clock-elapsed", "bell", nullptr, nullptr}},
  {"Alarm06.wav", {"alarm-clock-elapsed", "bell", nullptr, nullptr}},
  {"Alarm07.wav", {"alarm-clock-elapsed", "bell", nullptr, nullptr}},
  {"Alarm08.wav", {"alarm-clock-elapsed", "bell", nullptr, nullptr}},
  {"Alarm09.wav", {"alarm-clock-elapsed", "bell", nullptr, nullptr}},
  {"Alarm10.wav", {"alarm-clock-elapsed", "bell", nullptr, nullptr}},
  {"Ring01.wav",
   {"phone-incoming-call", "phone-outgoing-calling", "bell", nullptr}},
  {"Ring02.wav",
   {"phone-incoming-call", "phone-outgoing-calling", "bell", nullptr}},
  {"Ring03.wav",
   {"phone-incoming-call", "phone-outgoing-calling", "bell", nullptr}},
  {"Ring04.wav",
   {"phone-incoming-call", "phone-outgoing-calling", "bell", nullptr}},
  {"Ring05.wav",
   {"phone-incoming-call", "phone-outgoing-calling", "bell", nullptr}},
  {"Ring06.wav",
   {"phone-incoming-call", "phone-outgoing-calling", "bell", nullptr}},
  {"Ring07.wav",
   {"phone-incoming-call", "phone-outgoing-calling", "bell", nullptr}},
  {"Ring08.wav",
   {"phone-incoming-call", "phone-outgoing-calling", "bell", nullptr}},
  {"Ring09.wav",
   {"phone-incoming-call", "phone-outgoing-calling", "bell", nullptr}},
  {"Ring10.wav",
   {"phone-incoming-call", "phone-outgoing-calling", "bell", nullptr}},
  {"ringout.wav",
   {"phone-outgoing-calling", "phone-incoming-call", "bell", nullptr}},
  {"Windows Ringin.wav",
   {"phone-incoming-call", "phone-outgoing-calling", "bell", nullptr}},
  {"Windows Ringout.wav",
   {"phone-outgoing-calling", "phone-incoming-call", "bell", nullptr}},
};

static uint32_t read_le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static void put_le16(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)(v & 0xffu);
  p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void put_le32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xffu);
  p[1] = (uint8_t)((v >> 8) & 0xffu);
  p[2] = (uint8_t)((v >> 16) & 0xffu);
  p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void trim_ws(char *s) {
  char *p = s;

  while (*p && isspace((unsigned char)*p)) {
    p++;
  }

  if (p != s) {
    memmove(s, p, strlen(p) + 1);
  }

  size_t n = strlen(s);

  while (n > 0 && isspace((unsigned char)s[n - 1])) {
    s[--n] = 0;
  }
}

static bool read_ini_key(
    const char *path,
    const char *section,
    const char *key,
    char *out,
    size_t out_size
) {
  FILE *f = fopen(path, "r");

  if (!f) {
    return false;
  }

  char line[512];
  bool in_sec = !section;
  bool found = false;

  while (fgets(line, sizeof(line), f)) {
    trim_ws(line);

    if (!line[0] || line[0] == '#' || line[0] == ';') {
      continue;
    }

    if (line[0] == '[') {
      char *close = strchr(line, ']');

      if (close) {
        *close = 0;
        in_sec = !section || !strcasecmp(line + 1, section);
      }

      continue;
    }

    if (!in_sec) {
      continue;
    }

    char *eq = strchr(line, '=');

    if (!eq) {
      continue;
    }

    *eq = 0;
    char *k = line;
    char *v = eq + 1;
    trim_ws(k);
    trim_ws(v);

    if (!strcasecmp(k, key) && v[0]) {
      mime_strlcpy(out, v, out_size);
      found = true;
      break;
    }
  }

  fclose(f);
  return found;
}

static bool atomic_write_file(
    const char *dir,
    const char *name,
    const uint8_t *data,
    size_t size
) {
  char tmp[MIME_PATH_MAX];
  char dst[MIME_PATH_MAX];
  int n1 = snprintf(
      tmp, sizeof(tmp), "%s/.%s.tmp.%ld", dir, name, (long)getpid()
  );
  int n2 = snprintf(dst, sizeof(dst), "%s/%s", dir, name);

  if (n1 < 0 || (size_t)n1 >= sizeof(tmp) || n2 < 0 ||
      (size_t)n2 >= sizeof(dst)) {
    return false;
  }

  int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);

  if (fd < 0) {
    return false;
  }

  size_t done = 0;

  while (done < size) {
    ssize_t w = write(fd, data + done, size - done);

    if (w < 0) {
      if (errno == EINTR) {
        continue;
      }

      close(fd);
      unlink(tmp);
      return false;
    }

    done += (size_t)w;
  }

  if (close(fd) != 0 || rename(tmp, dst) != 0) {
    unlink(tmp);
    return false;
  }

  return true;
}

static void atomic_link_or_copy(
    const char *dir,
    const char *src_name,
    const char *dst_name
) {
  char src[MIME_PATH_MAX];
  char tmp[MIME_PATH_MAX];
  char dst[MIME_PATH_MAX];
  int n0 = snprintf(src, sizeof(src), "%s/%s", dir, src_name);
  int n1 = snprintf(
      tmp, sizeof(tmp), "%s/.%s.lnk.%ld", dir, dst_name, (long)getpid()
  );
  int n2 = snprintf(dst, sizeof(dst), "%s/%s", dir, dst_name);

  if (n0 < 0 || (size_t)n0 >= sizeof(src) || n1 < 0 ||
      (size_t)n1 >= sizeof(tmp) || n2 < 0 || (size_t)n2 >= sizeof(dst)) {
    return;
  }

  unlink(tmp);

  if (link(src, tmp) == 0) {
    if (rename(tmp, dst) == 0) {
      return;
    }

    unlink(tmp);
  }

  FILE *in = fopen(src, "rb");

  if (!in) {
    return;
  }

  fseek(in, 0, SEEK_END);
  long sz = ftell(in);
  fseek(in, 0, SEEK_SET);

  if (sz > 0 && (size_t)sz <= MAX_WAV_BYTES) {
    uint8_t *buf = malloc((size_t)sz);

    if (buf && fread(buf, 1, (size_t)sz, in) == (size_t)sz) {
      atomic_write_file(dir, dst_name, buf, (size_t)sz);
    }

    free(buf);
  }

  fclose(in);
}

#ifdef MIME_HAVE_SDBUS
static bool portal_read_string(
    sd_bus *bus,
    const char *ns,
    const char *key,
    char *out,
    size_t out_size
) {
  if (!bus) {
    return false;
  }

  sd_bus_message *reply = nullptr;
  int r = sd_bus_call_method(
      bus, PORTAL_BUS, PORTAL_PATH, PORTAL_IFACE, "ReadOne", nullptr, &reply,
      "ss", ns, key
  );

  if (r < 0 || !reply) {
    return false;
  }

  bool ok = false;

  if (sd_bus_message_enter_container(reply, 'v', "s") >= 0) {
    const char *val = nullptr;

    if (sd_bus_message_read(reply, "s", &val) > 0 && val && val[0]) {
      mime_strlcpy(out, val, out_size);
      ok = true;
    }

    sd_bus_message_exit_container(reply);
  }

  sd_bus_message_unref(reply);
  return ok;
}

static bool portal_read_int(
    sd_bus *bus,
    const char *ns,
    const char *key,
    int *out
) {
  if (!bus) {
    return false;
  }

  sd_bus_message *reply = nullptr;
  int r = sd_bus_call_method(
      bus, PORTAL_BUS, PORTAL_PATH, PORTAL_IFACE, "ReadOne", nullptr, &reply,
      "ss", ns, key
  );

  if (r < 0 || !reply) {
    return false;
  }

  bool ok = false;

  if (sd_bus_message_enter_container(reply, 'v', "i") >= 0) {
    int32_t val = 0;

    if (sd_bus_message_read(reply, "i", &val) > 0 && val > 0) {
      *out = val;
      ok = true;
    }

    sd_bus_message_exit_container(reply);
  }

  sd_bus_message_unref(reply);
  return ok;
}
#endif

static void get_config_dir(char *out, size_t out_size) {
  const char *xdg = getenv("XDG_CONFIG_HOME");

  if (xdg && xdg[0]) {
    mime_strlcpy(out, xdg, out_size);
    return;
  }

  const char *home = getenv("HOME");

  if (home && home[0]) {
    snprintf(out, out_size, "%s/.config", home);
    return;
  }

  out[0] = 0;
}

static void detect_cursor_settings(
#ifdef MIME_HAVE_SDBUS
    sd_bus *bus,
#endif
    char *theme,
    size_t theme_size,
    int *size_out
) {
  theme[0] = 0;
  int size = 0;

#ifdef MIME_HAVE_SDBUS
  sd_bus *local_bus = nullptr;

  if (!bus && sd_bus_open_user(&local_bus) >= 0) {
    bus = local_bus;
  }

  if (bus) {
    portal_read_string(
        bus, "org.gnome.desktop.interface", "cursor-theme", theme, theme_size
    );
    portal_read_int(
        bus, "org.gnome.desktop.interface", "cursor-size", &size
    );
  }

  if (local_bus) {
    sd_bus_flush_close_unref(local_bus);
  }
#endif

  char cfg[MIME_PATH_MAX];
  get_config_dir(cfg, sizeof(cfg));

  if (cfg[0]) {
    char path[MIME_PATH_MAX];
    char val[128];

    if (!theme[0] || !strcasecmp(theme, "default")) {
      snprintf(path, sizeof(path), "%s/kcminputrc", cfg);

      if (read_ini_key(path, "Mouse", "cursorTheme", val, sizeof(val))) {
        mime_strlcpy(theme, val, theme_size);
      }

      if (!size &&
          read_ini_key(path, "Mouse", "cursorSize", val, sizeof(val))) {
        size = atoi(val);
      }
    }

    if (!theme[0] || !strcasecmp(theme, "default")) {
      snprintf(path, sizeof(path), "%s/gtk-3.0/settings.ini", cfg);

      if (read_ini_key(
              path, "Settings", "gtk-cursor-theme-name", val, sizeof(val)
          )) {
        mime_strlcpy(theme, val, theme_size);
      }

      if (!size &&
          read_ini_key(
              path, "Settings", "gtk-cursor-theme-size", val, sizeof(val)
          )) {
        size = atoi(val);
      }
    }
  }

  if (!theme[0] || !strcasecmp(theme, "default")) {
    const char *env = getenv("XCURSOR_THEME");

    if (env && env[0]) {
      mime_strlcpy(theme, env, theme_size);
    }
  }

  if (!size) {
    const char *env = getenv("XCURSOR_SIZE");

    if (env && env[0]) {
      size = atoi(env);
    }
  }

  if (!theme[0]) {
    mime_strlcpy(theme, "default", theme_size);
  }

  if (size <= 0 || size > 256) {
    size = 24;
  }

  *size_out = size;
}

static void detect_sound_theme(
#ifdef MIME_HAVE_SDBUS
    sd_bus *bus,
#endif
    char *theme,
    size_t theme_size
) {
  theme[0] = 0;

#ifdef MIME_HAVE_SDBUS
  sd_bus *local_bus = nullptr;

  if (!bus && sd_bus_open_user(&local_bus) >= 0) {
    bus = local_bus;
  }

  if (bus) {
    portal_read_string(
        bus, "org.gnome.desktop.sound", "theme-name", theme, theme_size
    );
  }

  if (local_bus) {
    sd_bus_flush_close_unref(local_bus);
  }
#endif

  if (!theme[0]) {
    char cfg[MIME_PATH_MAX];
    get_config_dir(cfg, sizeof(cfg));

    if (cfg[0]) {
      char path[MIME_PATH_MAX];
      snprintf(path, sizeof(path), "%s/gtk-3.0/settings.ini", cfg);
      read_ini_key(
          path, "Settings", "gtk-sound-theme-name", theme, theme_size
      );
    }
  }

  if (!theme[0]) {
    mime_strlcpy(theme, "freedesktop", theme_size);
  }
}

static size_t collect_icon_roots(char roots[][MIME_PATH_MAX], size_t max_roots) {
  size_t n = 0;
  const char *xcur_path = getenv("XCURSOR_PATH");

  if (xcur_path && xcur_path[0]) {
    char copy[1024];
    mime_strlcpy(copy, xcur_path, sizeof(copy));
    char *save = nullptr;

    for (char *tok = strtok_r(copy, ":", &save); tok && n < max_roots;
         tok = strtok_r(nullptr, ":", &save)) {
      if (tok[0] == '~' && tok[1] == '/') {
        const char *home = getenv("HOME");

        if (home && home[0]) {
          snprintf(roots[n++], MIME_PATH_MAX, "%s/%s", home, tok + 2);
        }
      }
      else if (tok[0]) {
        mime_strlcpy(roots[n++], tok, MIME_PATH_MAX);
      }
    }
  }

  const char *home = getenv("HOME");

  if (home && home[0] && n < max_roots) {
    snprintf(roots[n++], MIME_PATH_MAX, "%s/.icons", home);
  }

  const char *xdg_data = getenv("XDG_DATA_HOME");

  if (xdg_data && xdg_data[0] && n < max_roots) {
    snprintf(roots[n++], MIME_PATH_MAX, "%s/icons", xdg_data);
  }
  else if (home && home[0] && n < max_roots) {
    snprintf(roots[n++], MIME_PATH_MAX, "%s/.local/share/icons", home);
  }

  if (n < max_roots) {
    mime_strlcpy(roots[n++], "/usr/share/icons", MIME_PATH_MAX);
  }

  if (n < max_roots) {
    mime_strlcpy(roots[n++], "/usr/share/pixmaps", MIME_PATH_MAX);
  }

  return n;
}

static void build_theme_chain(
    const char *start,
    char roots[][MIME_PATH_MAX],
    size_t root_count,
    const char *const *fallbacks,
    size_t fb_count,
    char themes[][128],
    size_t *theme_count
) {
  size_t count = 0;

  if (start && start[0]) {
    mime_strlcpy(themes[count++], start, 128);
  }

  for (size_t i = 0; i < count && count < MAX_THEMES; i++) {
    for (size_t r = 0; r < root_count && count < MAX_THEMES; r++) {
      char ini[MIME_PATH_MAX];
      snprintf(ini, sizeof(ini), "%s/%s/index.theme", roots[r], themes[i]);
      char inherits[256];

      if (!read_ini_key(
              ini, "Icon Theme", "Inherits", inherits, sizeof(inherits)
          )) {
        continue;
      }

      char *save = nullptr;

      for (char *tok = strtok_r(inherits, ",", &save);
           tok && count < MAX_THEMES; tok = strtok_r(nullptr, ",", &save)) {
        trim_ws(tok);

        if (!tok[0]) {
          continue;
        }

        bool seen = false;

        for (size_t j = 0; j < count; j++) {
          if (!strcmp(themes[j], tok)) {
            seen = true;
            break;
          }
        }

        if (!seen) {
          mime_strlcpy(themes[count++], tok, 128);
        }
      }
    }
  }

  for (size_t f = 0; f < fb_count && count < MAX_THEMES; f++) {
    bool seen = false;

    for (size_t j = 0; j < count; j++) {
      if (!strcmp(themes[j], fallbacks[f])) {
        seen = true;
        break;
      }
    }

    if (!seen) {
      mime_strlcpy(themes[count++], fallbacks[f], 128);
    }
  }

  *theme_count = count;
}

static bool find_xcursor_file(
    char roots[][MIME_PATH_MAX],
    size_t root_count,
    char themes[][128],
    size_t theme_count,
    const char *const *xnames,
    char *out_path,
    size_t out_size
) {
  for (size_t t = 0; t < theme_count; t++) {
    for (size_t r = 0; r < root_count; r++) {
      for (int s = 0; s < 5 && xnames[s]; s++) {
        char p[MIME_PATH_MAX];
        snprintf(
            p, sizeof(p), "%s/%s/cursors/%s", roots[r], themes[t], xnames[s]
        );
        struct stat st;

        if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 16) {
          mime_strlcpy(out_path, p, out_size);
          return true;
        }
      }
    }
  }

  return false;
}

static size_t parse_xcursor(
    const uint8_t *buf,
    size_t len,
    XcurFrame *frames,
    size_t max_frames
) {
  if (len < 16 || read_le32(buf) != XCUR_MAGIC) {
    return 0;
  }

  uint32_t hdr = read_le32(buf + 4);
  uint32_t ntoc = read_le32(buf + 12);

  if (hdr < 16 || (size_t)hdr > len ||
      (size_t)ntoc > (len - hdr) / 12) {
    return 0;
  }

  size_t count = 0;

  for (uint32_t i = 0; i < ntoc && count < max_frames; i++) {
    const uint8_t *e = buf + hdr + (size_t)i * 12;
    uint32_t type = read_le32(e);
    uint32_t subtype = read_le32(e + 4);
    uint32_t pos = read_le32(e + 8);

    if (type != XCUR_TYPE_IMAGE || (size_t)pos + 36 > len) {
      continue;
    }

    const uint8_t *ch = buf + pos;
    uint32_t ch_hdr = read_le32(ch);
    uint32_t w = read_le32(ch + 16);
    uint32_t h = read_le32(ch + 20);
    uint32_t xhot = read_le32(ch + 24);
    uint32_t yhot = read_le32(ch + 28);
    uint32_t delay = read_le32(ch + 32);

    if (ch_hdr < 36 || w == 0 || w > 256 || h == 0 || h > 256) {
      continue;
    }

    size_t pix_bytes = (size_t)w * (size_t)h * 4;

    if ((size_t)pos + ch_hdr + pix_bytes > len) {
      continue;
    }

    frames[count++] = (XcurFrame){
      .nominal = subtype,
      .width = w,
      .height = h,
      .hot_x = xhot < w ? xhot : 0,
      .hot_y = yhot < h ? yhot : 0,
      .delay_ms = delay,
      .pixels = ch + ch_hdr,
    };
  }

  return count;
}

static size_t frame_dib_size(const XcurFrame *f) {
  size_t xor_bytes = (size_t)f->width * (size_t)f->height * 4;
  size_t and_stride = (((size_t)f->width + 31) / 32) * 4;
  size_t and_bytes = and_stride * (size_t)f->height;
  return 40 + xor_bytes + and_bytes;
}

static void write_frame_dib(uint8_t *out, const XcurFrame *f) {
  size_t xor_bytes = (size_t)f->width * (size_t)f->height * 4;
  size_t and_stride = (((size_t)f->width + 31) / 32) * 4;
  size_t and_bytes = and_stride * (size_t)f->height;

  memset(out, 0, 40);
  put_le32(out + 0, 40);
  put_le32(out + 4, f->width);
  put_le32(out + 8, f->height * 2);
  put_le16(out + 12, 1);
  put_le16(out + 14, 32);
  put_le32(out + 16, 0);
  put_le32(out + 20, (uint32_t)(xor_bytes + and_bytes));

  uint8_t *xor_dst = out + 40;
  uint8_t *and_dst = xor_dst + xor_bytes;
  memset(and_dst, 0, and_bytes);

  for (uint32_t y = 0; y < f->height; y++) {
    uint32_t sy = f->height - 1 - y;
    const uint8_t *src_row = f->pixels + (size_t)sy * f->width * 4;
    uint8_t *dst_row = xor_dst + (size_t)y * f->width * 4;
    uint8_t *mask_row = and_dst + (size_t)y * and_stride;

    for (uint32_t x = 0; x < f->width; x++) {
      uint8_t b = src_row[x * 4 + 0];
      uint8_t g = src_row[x * 4 + 1];
      uint8_t r = src_row[x * 4 + 2];
      uint8_t a = src_row[x * 4 + 3];

      /* Xcursor stores premultiplied ARGB32; Windows DIB expects straight BGRA. */
      if (a == 0) {
        dst_row[x * 4 + 0] = 0;
        dst_row[x * 4 + 1] = 0;
        dst_row[x * 4 + 2] = 0;
        dst_row[x * 4 + 3] = 0;
        mask_row[x / 8] |= (uint8_t)(0x80u >> (x & 7u));
      }
      else if (a == 255) {
        dst_row[x * 4 + 0] = b;
        dst_row[x * 4 + 1] = g;
        dst_row[x * 4 + 2] = r;
        dst_row[x * 4 + 3] = 255;
      }
      else {
        uint32_t ub = ((uint32_t)b * 255u + a / 2u) / a;
        uint32_t ug = ((uint32_t)g * 255u + a / 2u) / a;
        uint32_t ur = ((uint32_t)r * 255u + a / 2u) / a;
        dst_row[x * 4 + 0] = (uint8_t)(ub > 255u ? 255u : ub);
        dst_row[x * 4 + 1] = (uint8_t)(ug > 255u ? 255u : ug);
        dst_row[x * 4 + 2] = (uint8_t)(ur > 255u ? 255u : ur);
        dst_row[x * 4 + 3] = a;
      }
    }
  }
}

static uint8_t *build_cur_blob(
    const XcurFrame *const *imgs,
    size_t count,
    size_t *out_size
) {
  size_t total = 6 + count * 16;

  for (size_t i = 0; i < count; i++) {
    total += frame_dib_size(imgs[i]);
  }

  uint8_t *buf = malloc(total);

  if (!buf) {
    return nullptr;
  }

  put_le16(buf + 0, 0);
  put_le16(buf + 2, 2);
  put_le16(buf + 4, (uint16_t)count);

  size_t offset = 6 + count * 16;

  for (size_t i = 0; i < count; i++) {
    const XcurFrame *f = imgs[i];
    size_t dsz = frame_dib_size(f);
    uint8_t *e = buf + 6 + i * 16;

    e[0] = (uint8_t)(f->width >= 256 ? 0 : f->width);
    e[1] = (uint8_t)(f->height >= 256 ? 0 : f->height);
    e[2] = 0;
    e[3] = 0;
    put_le16(e + 4, (uint16_t)f->hot_x);
    put_le16(e + 6, (uint16_t)f->hot_y);
    put_le32(e + 8, (uint32_t)dsz);
    put_le32(e + 12, (uint32_t)offset);

    write_frame_dib(buf + offset, f);
    offset += dsz;
  }

  *out_size = total;
  return buf;
}

static uint8_t *build_ani_blob(
    const XcurFrame *const *frames,
    size_t count,
    size_t *out_size
) {
  if (count == 0 || count > MAX_ANI_FRAMES) {
    return nullptr;
  }

  uint8_t *blobs[MAX_ANI_FRAMES] = {};
  size_t sizes[MAX_ANI_FRAMES] = {};
  size_t fram_payload = 4;

  for (size_t i = 0; i < count; i++) {
    blobs[i] = build_cur_blob(&frames[i], 1, &sizes[i]);

    if (!blobs[i]) {
      for (size_t j = 0; j < i; j++) {
        free(blobs[j]);
      }

      return nullptr;
    }

    fram_payload += 8 + sizes[i] + (sizes[i] & 1u);
  }

  size_t rate_bytes = count * 4;
  size_t riff_payload = 4 + (8 + 36) + (8 + rate_bytes) + (8 + fram_payload);
  size_t total = 8 + riff_payload;
  uint8_t *out = calloc(1, total);

  if (!out) {
    for (size_t i = 0; i < count; i++) {
      free(blobs[i]);
    }

    return nullptr;
  }

  uint8_t *p = out;
  memcpy(p, "RIFF", 4);
  put_le32(p + 4, (uint32_t)riff_payload);
  memcpy(p + 8, "ACON", 4);
  p += 12;

  uint32_t first_jif = frames[0]->delay_ms
      ? (frames[0]->delay_ms * 60u + 500u) / 1000u
      : 6u;

  if (first_jif == 0) {
    first_jif = 1;
  }

  memcpy(p, "anih", 4);
  put_le32(p + 4, 36);
  put_le32(p + 8, 36);
  put_le32(p + 12, (uint32_t)count);
  put_le32(p + 16, (uint32_t)count);
  put_le32(p + 36, first_jif);
  put_le32(p + 40, 1);
  p += 44;

  memcpy(p, "rate", 4);
  put_le32(p + 4, (uint32_t)rate_bytes);
  p += 8;

  for (size_t i = 0; i < count; i++) {
    uint32_t jif = frames[i]->delay_ms
        ? (frames[i]->delay_ms * 60u + 500u) / 1000u
        : 6u;

    if (jif == 0) {
      jif = 1;
    }

    put_le32(p, jif);
    p += 4;
  }

  memcpy(p, "LIST", 4);
  put_le32(p + 4, (uint32_t)fram_payload);
  memcpy(p + 8, "fram", 4);
  p += 12;

  for (size_t i = 0; i < count; i++) {
    memcpy(p, "icon", 4);
    put_le32(p + 4, (uint32_t)sizes[i]);
    memcpy(p + 8, blobs[i], sizes[i]);
    p += 8 + sizes[i] + (sizes[i] & 1u);
    free(blobs[i]);
  }

  *out_size = total;
  return out;
}

static bool export_cursor_file(
    const char *xcur_path,
    const char *dst_dir,
    const CursorSpec *spec,
    int target_size
) {
  FILE *f = fopen(xcur_path, "rb");

  if (!f) {
    return false;
  }

  fseek(f, 0, SEEK_END);
  long fsz = ftell(f);
  fseek(f, 0, SEEK_SET);

  if (fsz < 16 || fsz > (16 << 20)) {
    fclose(f);
    return false;
  }

  uint8_t *raw = malloc((size_t)fsz);

  if (!raw || fread(raw, 1, (size_t)fsz, f) != (size_t)fsz) {
    free(raw);
    fclose(f);
    return false;
  }

  fclose(f);

  XcurFrame frames[256];
  size_t nframes = parse_xcursor(raw, (size_t)fsz, frames, 256);

  if (nframes == 0) {
    free(raw);
    return false;
  }

  uint8_t *blob = nullptr;
  size_t blob_size = 0;

  if (!spec->animated) {
    const XcurFrame *picked[MAX_CUR_SIZES];
    size_t npicked = 0;

    for (size_t i = 0; i < nframes && npicked < MAX_CUR_SIZES; i++) {
      bool dup = false;

      for (size_t j = 0; j < npicked; j++) {
        if (picked[j]->width == frames[i].width &&
            picked[j]->height == frames[i].height) {
          dup = true;
          break;
        }
      }

      if (!dup) {
        picked[npicked++] = &frames[i];
      }
    }

    blob = build_cur_blob(picked, npicked, &blob_size);
  }
  else {
    uint32_t best_nom = frames[0].nominal;
    int best_score = INT_MAX;
    int want = target_size >= 32 ? target_size : 32;

    for (size_t i = 0; i < nframes; i++) {
      int nom = (int)(frames[i].nominal ? frames[i].nominal : frames[i].width);
      int diff = nom >= want ? nom - want : (want - nom) * 2;

      if (diff < best_score) {
        best_score = diff;
        best_nom = frames[i].nominal;
      }
    }

    const XcurFrame *picked[MAX_ANI_FRAMES];
    size_t npicked = 0;

    for (size_t i = 0; i < nframes && npicked < MAX_ANI_FRAMES; i++) {
      if (frames[i].nominal == best_nom) {
        picked[npicked++] = &frames[i];
      }
    }

    blob = build_ani_blob(picked, npicked, &blob_size);
  }

  free(raw);

  if (!blob) {
    return false;
  }

  bool ok = atomic_write_file(dst_dir, spec->win_name, blob, blob_size);
  free(blob);

  if (ok) {
    for (int a = 0; a < 6 && spec->aliases[a]; a++) {
      atomic_link_or_copy(dst_dir, spec->win_name, spec->aliases[a]);
    }
  }

  return ok;
}

static void sync_cursors(
    const char *drive_c,
    const char *theme_name,
    int cursor_size,
    bool log_result
) {
  char dst_dir[MIME_PATH_MAX];
  snprintf(dst_dir, sizeof(dst_dir), "%s/Windows/Cursors", drive_c);

  if (!mime_dir_exists(dst_dir) && !mime_mkdir_p(dst_dir, 0755)) {
    return;
  }

  char roots[12][MIME_PATH_MAX];
  size_t root_count = collect_icon_roots(roots, 12);
  static const char *const fallbacks[] = {
    "default", "Adwaita", "breeze_cursors", "breeze", "hicolor",
  };
  char themes[MAX_THEMES][128];
  size_t theme_count = 0;
  build_theme_chain(
      theme_name, roots, root_count, fallbacks,
      sizeof(fallbacks) / sizeof(fallbacks[0]), themes, &theme_count
  );

  size_t written = 0;

  for (size_t i = 0; i < sizeof(g_cursor_specs) / sizeof(g_cursor_specs[0]);
       i++) {
    char xcur_path[MIME_PATH_MAX];

    if (find_xcursor_file(
            roots, root_count, themes, theme_count, g_cursor_specs[i].xnames,
            xcur_path, sizeof(xcur_path)
        )) {
      if (export_cursor_file(
              xcur_path, dst_dir, &g_cursor_specs[i], cursor_size
          )) {
        written++;
      }
    }
  }

  if (log_result && written > 0) {
    mime_info(
        "synced %zu host cursor shapes from theme %s (%dpx)", written,
        theme_name, cursor_size
    );
  }
}

#if defined(MIME_HAS_FFMPEG) && defined(MIME_HAS_AVFORMAT)
static bool decode_audio_to_wav(
    const char *src_path,
    const char *dst_dir,
    const char *dst_name
) {
  av_log_set_level(AV_LOG_ERROR);
  AVFormatContext *fmt = nullptr;

  if (avformat_open_input(&fmt, src_path, nullptr, nullptr) < 0) {
    return false;
  }

  if (avformat_find_stream_info(fmt, nullptr) < 0) {
    avformat_close_input(&fmt);
    return false;
  }

  const AVCodec *codec = nullptr;
  int stream_idx =
      av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);

  if (stream_idx < 0 || !codec) {
    avformat_close_input(&fmt);
    return false;
  }

  AVStream *st = fmt->streams[stream_idx];
  AVCodecContext *ctx = avcodec_alloc_context3(codec);

  if (!ctx || avcodec_parameters_to_context(ctx, st->codecpar) < 0 ||
      avcodec_open2(ctx, codec, nullptr) < 0) {
    avcodec_free_context(&ctx);
    avformat_close_input(&fmt);
    return false;
  }

  int out_rate = ctx->sample_rate > 0 ? ctx->sample_rate : 44100;
  int out_ch = ctx->ch_layout.nb_channels == 1 ? 1 : 2;
  AVChannelLayout out_layout;
  av_channel_layout_default(&out_layout, out_ch);

  AVChannelLayout in_layout;
  memset(&in_layout, 0, sizeof(in_layout));

  if (ctx->ch_layout.nb_channels > 0) {
    av_channel_layout_copy(&in_layout, &ctx->ch_layout);
  }
  else {
    av_channel_layout_default(&in_layout, 2);
  }

  SwrContext *swr = nullptr;
  int rc = swr_alloc_set_opts2(
      &swr, &out_layout, AV_SAMPLE_FMT_S16, out_rate, &in_layout,
      ctx->sample_fmt, out_rate, 0, nullptr
  );
  av_channel_layout_uninit(&in_layout);
  av_channel_layout_uninit(&out_layout);

  if (rc < 0 || !swr || swr_init(swr) < 0) {
    swr_free(&swr);
    avcodec_free_context(&ctx);
    avformat_close_input(&fmt);
    return false;
  }

  size_t cap = 65536;
  size_t pcm_len = 0;
  uint8_t *wav = malloc(44 + cap);
  AVPacket *pkt = av_packet_alloc();
  AVFrame *frame = av_frame_alloc();

  if (!wav || !pkt || !frame) {
    free(wav);
    av_packet_free(&pkt);
    av_frame_free(&frame);
    swr_free(&swr);
    avcodec_free_context(&ctx);
    avformat_close_input(&fmt);
    return false;
  }

  bool ok = true;

  while (av_read_frame(fmt, pkt) >= 0) {
    if (pkt->stream_index == stream_idx && avcodec_send_packet(ctx, pkt) >= 0) {
      while (avcodec_receive_frame(ctx, frame) >= 0) {
        int max_out = swr_get_out_samples(swr, frame->nb_samples);

        if (max_out <= 0) {
          continue;
        }

        size_t need = (size_t)max_out * (size_t)out_ch * 2;

        if (pcm_len + need > MAX_WAV_BYTES) {
          break;
        }

        if (pcm_len + need > cap) {
          size_t ncap = cap * 2;

          while (ncap < pcm_len + need) {
            ncap *= 2;
          }

          uint8_t *nw = realloc(wav, 44 + ncap);

          if (!nw) {
            ok = false;
            break;
          }

          wav = nw;
          cap = ncap;
        }

        uint8_t *dst_planes[1] = {wav + 44 + pcm_len};
        int got = swr_convert(
            swr, dst_planes, max_out, (const uint8_t **)frame->extended_data,
            frame->nb_samples
        );

        if (got > 0) {
          pcm_len += (size_t)got * (size_t)out_ch * 2;
        }
      }
    }

    av_packet_unref(pkt);

    if (!ok || pcm_len >= MAX_WAV_BYTES) {
      break;
    }
  }

  if (ok && pcm_len > 0) {
    uint32_t data_sz = (uint32_t)pcm_len;
    memcpy(wav + 0, "RIFF", 4);
    put_le32(wav + 4, 36 + data_sz);
    memcpy(wav + 8, "WAVE", 4);
    memcpy(wav + 12, "fmt ", 4);
    put_le32(wav + 16, 16);
    put_le16(wav + 20, 1);
    put_le16(wav + 22, (uint16_t)out_ch);
    put_le32(wav + 24, (uint32_t)out_rate);
    put_le32(wav + 28, (uint32_t)(out_rate * out_ch * 2));
    put_le16(wav + 32, (uint16_t)(out_ch * 2));
    put_le16(wav + 34, 16);
    memcpy(wav + 36, "data", 4);
    put_le32(wav + 40, data_sz);
    ok = atomic_write_file(dst_dir, dst_name, wav, 44 + pcm_len);
  }
  else {
    ok = false;
  }

  free(wav);
  av_packet_free(&pkt);
  av_frame_free(&frame);
  swr_free(&swr);
  avcodec_free_context(&ctx);
  avformat_close_input(&fmt);
  return ok;
}
#endif

static bool find_sound_file(
    char roots[][MIME_PATH_MAX],
    size_t root_count,
    char themes[][128],
    size_t theme_count,
    const char *const *names,
    char *out_path,
    size_t out_size
) {
  static const char *const exts[] = {"oga", "ogg", "wav", "flac", "opus"};

  for (size_t t = 0; t < theme_count; t++) {
    for (size_t r = 0; r < root_count; r++) {
      for (int i = 0; i < 4 && names[i]; i++) {
        for (size_t e = 0; e < sizeof(exts) / sizeof(exts[0]); e++) {
          char p[MIME_PATH_MAX];
          snprintf(
              p, sizeof(p), "%s/%s/stereo/%s.%s", roots[r], themes[t],
              names[i], exts[e]
          );
          struct stat st;

          if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            mime_strlcpy(out_path, p, out_size);
            return true;
          }
        }
      }
    }
  }

  return false;
}

static void sync_sounds(
    const char *drive_c,
    const char *theme_name,
    bool log_result
) {
#if defined(MIME_HAS_FFMPEG) && defined(MIME_HAS_AVFORMAT)
  char dst_dir[MIME_PATH_MAX];
  snprintf(dst_dir, sizeof(dst_dir), "%s/Windows/Media", drive_c);

  if (!mime_dir_exists(dst_dir) && !mime_mkdir_p(dst_dir, 0755)) {
    return;
  }

  char roots[4][MIME_PATH_MAX];
  size_t root_count = 0;
  const char *xdg_data = getenv("XDG_DATA_HOME");
  const char *home = getenv("HOME");

  if (xdg_data && xdg_data[0]) {
    snprintf(roots[root_count++], MIME_PATH_MAX, "%s/sounds", xdg_data);
  }
  else if (home && home[0]) {
    snprintf(
        roots[root_count++], MIME_PATH_MAX, "%s/.local/share/sounds", home
    );
  }

  mime_strlcpy(roots[root_count++], "/usr/share/sounds", MIME_PATH_MAX);
  mime_strlcpy(roots[root_count++], "/usr/local/share/sounds", MIME_PATH_MAX);

  static const char *const fallbacks[] = {
    "freedesktop", "ocean", "ubuntu", "oxygen",
  };
  char themes[MAX_THEMES][128];
  size_t theme_count = 0;
  build_theme_chain(
      theme_name, roots, root_count, fallbacks,
      sizeof(fallbacks) / sizeof(fallbacks[0]), themes, &theme_count
  );

  char cache_src[32][MIME_PATH_MAX];
  char cache_win[32][64];
  size_t cache_count = 0;
  size_t mapped = 0;

  for (size_t i = 0; i < sizeof(g_sound_specs) / sizeof(g_sound_specs[0]);
       i++) {
    char src[MIME_PATH_MAX];

    if (!find_sound_file(
            roots, root_count, themes, theme_count, g_sound_specs[i].fdo_names,
            src, sizeof(src)
        )) {
      continue;
    }

    const char *existing = nullptr;

    for (size_t c = 0; c < cache_count; c++) {
      if (!strcmp(cache_src[c], src)) {
        existing = cache_win[c];
        break;
      }
    }

    if (existing) {
      atomic_link_or_copy(dst_dir, existing, g_sound_specs[i].win_name);
      mapped++;
      continue;
    }

    if (decode_audio_to_wav(src, dst_dir, g_sound_specs[i].win_name)) {
      if (cache_count < 32) {
        mime_strlcpy(cache_src[cache_count], src, MIME_PATH_MAX);
        mime_strlcpy(
            cache_win[cache_count], g_sound_specs[i].win_name,
            sizeof(cache_win[0])
        );
        cache_count++;
      }

      mapped++;
    }
  }

  if (log_result && mapped > 0) {
    mime_info(
        "synced %zu host system sounds from theme %s", mapped, theme_name
    );
  }
#else
  (void)drive_c;
  (void)theme_name;
  (void)log_result;
#endif
}

void mime_host_assets_sync(const MimePaths *paths) {
  if (!paths || !paths->drive_c[0]) {
    return;
  }

  /* The machine syncs as it starts, only a new drive needs it before. */
  char arrow[MIME_PATH_MAX];
  snprintf(
      arrow, sizeof(arrow), "%s/Windows/Cursors/%s", paths->drive_c,
      g_cursor_specs[0].win_name
  );

  if (access(arrow, F_OK) == 0) {
    return;
  }

  char cursor_theme[128];
  int cursor_size = 24;
  detect_cursor_settings(
#ifdef MIME_HAVE_SDBUS
      nullptr,
#endif
      cursor_theme, sizeof(cursor_theme), &cursor_size
  );
  sync_cursors(paths->drive_c, cursor_theme, cursor_size, false);

  char sound_theme[128];
  detect_sound_theme(
#ifdef MIME_HAVE_SDBUS
      nullptr,
#endif
      sound_theme, sizeof(sound_theme)
  );
  sync_sounds(paths->drive_c, sound_theme, false);
}

typedef struct WatchState {
  pthread_t thread;
  bool running;
  int stop_fd;
  char drive_c[MIME_PATH_MAX];
  char cursor_theme[128];
  int cursor_size;
  char sound_theme[128];
} WatchState;

static WatchState g_watch = {.stop_fd = -1};

static void refresh_assets(
#ifdef MIME_HAVE_SDBUS
    sd_bus *bus
#endif
) {
  char cur_theme[128];
  int cur_size = 24;
  detect_cursor_settings(
#ifdef MIME_HAVE_SDBUS
      bus,
#endif
      cur_theme, sizeof(cur_theme), &cur_size
  );

  if (strcmp(cur_theme, g_watch.cursor_theme) != 0 ||
      cur_size != g_watch.cursor_size) {
    mime_strlcpy(
        g_watch.cursor_theme, cur_theme, sizeof(g_watch.cursor_theme)
    );
    g_watch.cursor_size = cur_size;
    sync_cursors(g_watch.drive_c, cur_theme, cur_size, true);
    mime_ui_cursor_theme_changed(cur_theme, cur_size);
  }

  char snd_theme[128];
  detect_sound_theme(
#ifdef MIME_HAVE_SDBUS
      bus,
#endif
      snd_theme, sizeof(snd_theme)
  );

  if (strcmp(snd_theme, g_watch.sound_theme) != 0) {
    mime_strlcpy(
        g_watch.sound_theme, snd_theme, sizeof(g_watch.sound_theme)
    );
    sync_sounds(g_watch.drive_c, snd_theme, true);
  }
}

#ifdef MIME_HAVE_SDBUS
static int on_setting_changed(
    sd_bus_message *m,
    void *userdata,
    sd_bus_error *error
) {
  (void)error;
  sd_bus *bus = userdata;
  const char *ns = nullptr;
  const char *key = nullptr;

  if (sd_bus_message_read(m, "ss", &ns, &key) < 0 || !ns || !key) {
    return 0;
  }

  if (!strcmp(key, "cursor-theme") || !strcmp(key, "cursor-size") ||
      !strcmp(key, "theme-name") || strstr(ns, "kdeglobals") != nullptr) {
    refresh_assets(bus);
  }

  return 0;
}
#endif

static void add_inotify_dir(int ifd, const char *dir) {
  if (dir && dir[0] && mime_dir_exists(dir)) {
    inotify_add_watch(
        ifd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE
    );
  }
}

static void *watch_thread(void *arg) {
  (void)arg;
  mime_set_thread_name("mime-assets");

#ifdef MIME_HAVE_SDBUS
  sd_bus *bus = nullptr;

  if (sd_bus_open_user(&bus) >= 0) {
    sd_bus_match_signal(
        bus, nullptr, PORTAL_BUS, PORTAL_PATH, PORTAL_IFACE, "SettingChanged",
        on_setting_changed, bus
    );
  }
  else {
    bus = nullptr;
  }
#endif

  int ifd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);

  if (ifd >= 0) {
    char cfg[MIME_PATH_MAX];
    get_config_dir(cfg, sizeof(cfg));

    if (cfg[0]) {
      add_inotify_dir(ifd, cfg);
      char gtk3[MIME_PATH_MAX];
      snprintf(gtk3, sizeof(gtk3), "%s/gtk-3.0", cfg);
      add_inotify_dir(ifd, gtk3);
    }

    const char *home = getenv("HOME");

    if (home && home[0]) {
      char def_icons[MIME_PATH_MAX];
      snprintf(def_icons, sizeof(def_icons), "%s/.icons/default", home);
      add_inotify_dir(ifd, def_icons);
      snprintf(
          def_icons, sizeof(def_icons), "%s/.local/share/icons/default", home
      );
      add_inotify_dir(ifd, def_icons);
    }
  }

  refresh_assets(
#ifdef MIME_HAVE_SDBUS
      bus
#endif
  );

  for (;;) {
    struct pollfd fds[3];
    nfds_t nfds = 0;

    fds[nfds++] = (struct pollfd){.fd = g_watch.stop_fd, .events = POLLIN};
    int ifd_idx = -1;

    if (ifd >= 0) {
      ifd_idx = (int)nfds;
      fds[nfds++] = (struct pollfd){.fd = ifd, .events = POLLIN};
    }

#ifdef MIME_HAVE_SDBUS
    int bus_idx = -1;

    if (bus) {
      while (sd_bus_process(bus, nullptr) > 0) {
      }

      int bfd = sd_bus_get_fd(bus);

      if (bfd >= 0) {
        bus_idx = (int)nfds;
        fds[nfds++] = (struct pollfd){
          .fd = bfd,
          .events = (short)sd_bus_get_events(bus),
        };
      }
    }
#endif

    int r = poll(fds, nfds, -1);

    if (r < 0) {
      if (errno == EINTR) {
        continue;
      }

      break;
    }

    if (fds[0].revents & POLLIN) {
      break;
    }

    if (ifd_idx >= 0 && (fds[ifd_idx].revents & POLLIN)) {
      char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
      bool relevant = false;

      for (;;) {
        ssize_t n = read(ifd, buf, sizeof(buf));

        if (n <= 0) {
          break;
        }

        for (char *p = buf; p < buf + n;) {
          const struct inotify_event *ev = (const struct inotify_event *)p;

          if (ev->len > 0 &&
              (!strcmp(ev->name, "kcminputrc") ||
               !strcmp(ev->name, "settings.ini") ||
               !strcmp(ev->name, "index.theme"))) {
            relevant = true;
          }

          p += sizeof(*ev) + ev->len;
        }
      }

      if (relevant) {
        refresh_assets(
#ifdef MIME_HAVE_SDBUS
            bus
#endif
        );
      }
    }

#ifdef MIME_HAVE_SDBUS
    if (bus_idx >= 0 && fds[bus_idx].revents) {
      while (sd_bus_process(bus, nullptr) > 0) {
      }
    }
#endif
  }

  if (ifd >= 0) {
    close(ifd);
  }

#ifdef MIME_HAVE_SDBUS
  if (bus) {
    sd_bus_flush_close_unref(bus);
  }
#endif

  return nullptr;
}

void mime_host_assets_watch_start(const MimePaths *paths) {
  if (!paths || !paths->drive_c[0] || g_watch.running) {
    return;
  }

  g_watch.stop_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);

  if (g_watch.stop_fd < 0) {
    return;
  }

  mime_strlcpy(g_watch.drive_c, paths->drive_c, sizeof(g_watch.drive_c));
  g_watch.cursor_theme[0] = 0;
  g_watch.cursor_size = 0;
  g_watch.sound_theme[0] = 0;

  if (pthread_create(&g_watch.thread, nullptr, watch_thread, nullptr) != 0) {
    close(g_watch.stop_fd);
    g_watch.stop_fd = -1;
    return;
  }

  g_watch.running = true;
}

void mime_host_assets_watch_stop(void) {
  if (!g_watch.running) {
    return;
  }

  uint64_t one = 1;

  if (write(g_watch.stop_fd, &one, sizeof(one)) < 0) {
    /* nothing to do if stop_fd already closed */
  }

  pthread_join(g_watch.thread, nullptr);
  close(g_watch.stop_fd);
  g_watch.stop_fd = -1;
  g_watch.running = false;
}
