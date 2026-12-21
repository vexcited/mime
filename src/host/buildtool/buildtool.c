#include "../../include/mime/abi.h"
#include "../rom_hardware.h"

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

static void die(const char *msg) {
  fprintf(stderr, "buildtool: %s\n", msg);
  exit(1);
}

static void *xmalloc(size_t n) {
  void *p = malloc(n ? n : 1);
  if (!p) {
    die("out of memory");
  }
  return p;
}

static void *xrealloc(void *ptr, size_t n) {
  void *p = realloc(ptr, n ? n : 1);
  if (!p) {
    die("out of memory");
  }
  return p;
}

static char *xstrndup(const char *s, size_t n) {
  char *p = xmalloc(n + 1);
  memcpy(p, s, n);
  p[n] = '\0';
  return p;
}

static char *read_file(const char *path, size_t *out_len) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "buildtool: cannot open %s: %s\n", path, strerror(errno));
    exit(1);
  }
  if (fseek(f, 0, SEEK_END) != 0) {
    die("fseek failed");
  }
  long sz = ftell(f);
  if (sz < 0) {
    die("ftell failed");
  }
  rewind(f);

  size_t len = (size_t)sz;
  char *buf = xmalloc(len + 1);
  if (len > 0 && fread(buf, 1, len, f) != len) {
    fprintf(stderr, "buildtool: read failed: %s\n", path);
    exit(1);
  }
  buf[len] = '\0';
  fclose(f);
  if (out_len) {
    *out_len = len;
  }
  return buf;
}

typedef struct {
  char *data;
  size_t len;
  size_t cap;
} Buf;

static void buf_reserve(Buf *b, size_t extra) {
  if (b->len + extra + 1 <= b->cap) {
    return;
  }
  size_t cap = b->cap ? b->cap * 2 : 4096;
  while (cap < b->len + extra + 1) {
    cap *= 2;
  }
  b->data = xrealloc(b->data, cap);
  b->cap = cap;
}

static void buf_append(Buf *b, const void *src, size_t n) {
  buf_reserve(b, n);
  memcpy(b->data + b->len, src, n);
  b->len += n;
  b->data[b->len] = '\0';
}

static void buf_puts(Buf *b, const char *s) {
  buf_append(b, s, strlen(s));
}

static void buf_putc(Buf *b, char c) {
  buf_reserve(b, 1);
  b->data[b->len++] = c;
  b->data[b->len] = '\0';
}

static void buf_put_le16(Buf *b, uint16_t v) {
  uint8_t raw[2] = {
    (uint8_t)(v & 0xFFu),
    (uint8_t)((v >> 8) & 0xFFu),
  };
  buf_append(b, raw, 2);
}

static void buf_put_le32(Buf *b, uint32_t v) {
  uint8_t raw[4] = {
    (uint8_t)(v & 0xFFu),
    (uint8_t)((v >> 8) & 0xFFu),
    (uint8_t)((v >> 16) & 0xFFu),
    (uint8_t)((v >> 24) & 0xFFu),
  };
  buf_append(b, raw, 4);
}

static void write_file(const char *path, const void *data, size_t len) {
  FILE *f = fopen(path, "wb");
  if (!f) {
    fprintf(stderr, "buildtool: cannot write %s: %s\n", path, strerror(errno));
    exit(1);
  }
  if (len > 0 && fwrite(data, 1, len, f) != len) {
    fprintf(stderr, "buildtool: write failed: %s\n", path);
    exit(1);
  }
  if (fclose(f) != 0) {
    fprintf(stderr, "buildtool: close failed: %s\n", path);
    exit(1);
  }
}

typedef struct {
  uint32_t id;
  uint16_t *units;
  size_t n_units;
} MsgEntry;

static int cmp_msg(const void *a, const void *b) {
  const MsgEntry *ma = a;
  const MsgEntry *mb = b;
  if (ma->id < mb->id) {
    return -1;
  }
  if (ma->id > mb->id) {
    return 1;
  }
  return 0;
}

static uint16_t *encode_msg_text(const char *text, size_t len, size_t *out_n) {
  /* Worst case: every char becomes 2 units, plus \r\n, NUL, and align pad. */
  uint16_t *u = xmalloc((len * 2 + 4) * sizeof(uint16_t));
  size_t n = 0;

  for (size_t i = 0; i < len; i++) {
    if (text[i] == '\\' && i + 1 < len && text[i + 1] == 'n') {
      u[n++] = '\r';
      u[n++] = '\n';
      i++;
    }
    else {
      u[n++] = (uint8_t)text[i];
    }
  }
  u[n++] = '\r';
  u[n++] = '\n';
  u[n++] = 0;
  if (n % 2 == 1) {
    u[n++] = 0;
  }

  *out_n = n;
  return u;
}

static int cmd_messages(int argc, char **argv) {
  if (argc < 3) {
    die("usage: buildtool messages <output> <input...>");
  }
  const char *output = argv[1];

  MsgEntry *entries = NULL;
  size_t count = 0;
  size_t cap = 0;

  for (int argi = 2; argi < argc; argi++) {
    size_t len = 0;
    char *content = read_file(argv[argi], &len);
    size_t pos = 0;
    size_t line_no = 0;

    while (pos <= len) {
      size_t start = pos;
      while (pos < len && content[pos] != '\n') {
        pos++;
      }
      size_t end = pos;
      if (end > start && content[end - 1] == '\r') {
        end--;
      }
      line_no++;

      size_t s = start;
      while (s < end && isspace((unsigned char)content[s])) {
        s++;
      }
      if (s == end || content[s] == '#') {
        if (pos == len) {
          break;
        }
        pos++;
        continue;
      }

      const char *line = content + start;
      size_t line_len = end - start;
      const char *t1 = memchr(line, '\t', line_len);
      if (!t1 || t1 == line) {
        fprintf(stderr, "%s:%zu: expected id, symbol and text\n",
          argv[argi], line_no);
        exit(1);
      }
      const char *after1 = t1 + 1;
      size_t rem1 = line_len - (size_t)(after1 - line);
      const char *t2 = memchr(after1, '\t', rem1);
      if (!t2) {
        fprintf(stderr, "%s:%zu: expected id, symbol and text\n",
          argv[argi], line_no);
        exit(1);
      }

      char *id_str = xstrndup(line, (size_t)(t1 - line));
      char *ep = NULL;
      errno = 0;
      uint32_t id = 0;
      if (id_str[0] == '-') {
        id = (uint32_t)strtoll(id_str, &ep, 0);
      }
      else {
        id = (uint32_t)strtoull(id_str, &ep, 0);
      }
      if (errno != 0 || ep == id_str || *ep != '\0') {
        fprintf(stderr, "%s:%zu: invalid message id: %s\n",
          argv[argi], line_no, id_str);
        exit(1);
      }
      free(id_str);

      const char *text = t2 + 1;
      size_t text_len = line_len - (size_t)(text - line);
      size_t n_units = 0;
      uint16_t *units = encode_msg_text(text, text_len, &n_units);

      if (count == cap) {
        cap = cap ? cap * 2 : 1024;
        entries = xrealloc(entries, cap * sizeof(MsgEntry));
      }
      entries[count++] = (MsgEntry){
        .id = id,
        .units = units,
        .n_units = n_units,
      };

      if (pos == len) {
        break;
      }
      pos++;
    }
    free(content);
  }

  qsort(entries, count, sizeof(MsgEntry), cmp_msg);
  for (size_t i = 1; i < count; i++) {
    if (entries[i].id == entries[i - 1].id) {
      fprintf(stderr, "buildtool: message %u is listed twice\n",
        entries[i].id);
      exit(1);
    }
  }

  typedef struct {
    size_t first;
    size_t last;
  } MsgBlock;

  MsgBlock *blocks = NULL;
  size_t n_blocks = 0;
  size_t block_cap = 0;

  for (size_t i = 0; i < count; ) {
    size_t j = i;
    while (j + 1 < count && entries[j + 1].id == entries[j].id + 1u) {
      j++;
    }
    if (n_blocks == block_cap) {
      block_cap = block_cap ? block_cap * 2 : 256;
      blocks = xrealloc(blocks, block_cap * sizeof(MsgBlock));
    }
    blocks[n_blocks++] = (MsgBlock){ .first = i, .last = j };
    i = j + 1;
  }

  Buf out = { 0 };
  buf_put_le32(&out, (uint32_t)n_blocks);

  uint32_t offset = (uint32_t)(4 + 12 * n_blocks);
  for (size_t b = 0; b < n_blocks; b++) {
    size_t first = blocks[b].first;
    size_t last = blocks[b].last;
    buf_put_le32(&out, entries[first].id);
    buf_put_le32(&out, entries[last].id);
    buf_put_le32(&out, offset);
    for (size_t i = first; i <= last; i++) {
      offset += (uint32_t)(4 + entries[i].n_units * 2);
    }
  }

  for (size_t i = 0; i < count; i++) {
    uint16_t entry_len = (uint16_t)(4 + entries[i].n_units * 2);
    buf_put_le16(&out, entry_len);
    buf_put_le16(&out, 1);
    for (size_t u = 0; u < entries[i].n_units; u++) {
      buf_put_le16(&out, entries[i].units[u]);
    }
    free(entries[i].units);
  }

  write_file(output, out.data, out.len);
  free(out.data);
  free(blocks);
  free(entries);
  return 0;
}

static int cmd_genuine(int argc, char **argv) {
  if (argc != 3) {
    die("usage: buildtool genuine <input.manifest> <output.h>");
  }
  size_t len = 0;
  char *src = read_file(argv[1], &len);

  Buf out = { 0 };
  buf_puts(&out, "static const char mime_genuine_manifest[] =\n    \"");
  for (size_t i = 0; i < len; i++) {
    unsigned char c = (unsigned char)src[i];
    if (c == '\\') {
      buf_puts(&out, "\\\\");
    }
    else if (c == '"') {
      buf_puts(&out, "\\\"");
    }
    else if (c == '\t') {
      buf_puts(&out, "\\t");
    }
    else if (c == '\n') {
      buf_puts(&out, "\\n\"\n    \"");
    }
    else {
      buf_putc(&out, (char)c);
    }
  }
  buf_puts(&out, "\";\n");

  write_file(argv[2], out.data, out.len);
  free(out.data);
  free(src);
  return 0;
}

static int cmd_concat(int argc, char **argv) {
  if (argc < 5) {
    die("usage: buildtool concat <output> <root> <assets> <input...>");
  }
  const char *output = argv[1];
  const char *root = argv[2];
  const char *assets = argv[3];
  const char *tok_root = "@MIME_ROOT@";
  const char *tok_assets = "@MIME_ASSETS@";
  size_t len_root = strlen(tok_root);
  size_t len_assets = strlen(tok_assets);

  Buf out = { 0 };
  for (int i = 4; i < argc; i++) {
    size_t len = 0;
    char *part = read_file(argv[i], &len);
    size_t pos = 0;
    while (pos < len) {
      if (pos + len_root <= len &&
          memcmp(part + pos, tok_root, len_root) == 0) {
        buf_puts(&out, root);
        pos += len_root;
      }
      else if (pos + len_assets <= len &&
          memcmp(part + pos, tok_assets, len_assets) == 0) {
        buf_puts(&out, assets);
        pos += len_assets;
      }
      else {
        buf_putc(&out, part[pos++]);
      }
    }
    free(part);
  }

  write_file(output, out.data, out.len);
  free(out.data);
  return 0;
}

typedef struct {
  char *path;
  char *key;
  char *size;
  bool emitted;
} GenuineEntry;

static bool is_lower_hex(const char *s, size_t n) {
  if (n == 0) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  return true;
}

static bool is_hex(const char *s, size_t n) {
  if (n == 0) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    if (!isxdigit((unsigned char)s[i])) {
      return false;
    }
  }
  return true;
}

static bool is_digits(const char *s, size_t n) {
  if (n == 0) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    if (!isdigit((unsigned char)s[i])) {
      return false;
    }
  }
  return true;
}

static char *to_lower_str(const char *s) {
  size_t n = strlen(s);
  char *r = xmalloc(n + 1);
  for (size_t i = 0; i < n; i++) {
    r[i] = (char)tolower((unsigned char)s[i]);
  }
  r[n] = '\0';
  return r;
}

static uint32_t rom_hardware(const char *path) {
  static const struct {
    const char *name;
    uint32_t mask;
  } files[] = {
    {"mcupdate_AuthenticAMD.dll", MIME_CPU_AMD},
    {"amdppm.sys", MIME_CPU_AMD},
    {"amdwps.sys", MIME_CPU_AMD},
    {"mcupdate_GenuineIntel.dll", MIME_CPU_INTEL},
    {"intelppm.sys", MIME_CPU_INTEL},
    {"intelpep.sys", MIME_CPU_INTEL},
    {"IntelPMT.sys", MIME_CPU_INTEL},
    {"processr.sys", MIME_CPU_OTHER},
    {"atiadlxx.dll", MIME_GPU_AMD},
    {"atiadlxy.dll", MIME_GPU_AMD},
    {"amd-vulkan64.json", MIME_GPU_AMD},
    {"amd-vulkan32.json", MIME_GPU_AMD},
    {"ControlLib.dll", MIME_GPU_INTEL},
    {"ControlLib32.dll", MIME_GPU_INTEL},
    {"igvk64.json", MIME_GPU_INTEL},
    {"igvk32.json", MIME_GPU_INTEL},
    {"nvapi64.dll", MIME_GPU_NVIDIA},
    {"nvapi.dll", MIME_GPU_NVIDIA},
    {"nv-vk64.json", MIME_GPU_NVIDIA},
    {"nv-vk32.json", MIME_GPU_NVIDIA},
    {"vk-icd64.json", MIME_GPU_OTHER},
    {"vk-icd32.json", MIME_GPU_OTHER},
  };

  const char *leaf = strrchr(path, '\\');
  leaf = leaf ? leaf + 1 : path;
  for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
    if (!strcasecmp(leaf, files[i].name))
      return files[i].mask;
  }
  return 0;
}

static void emit_rom_entry(Buf *text, size_t *count, const char *path,
    const char *offset, const char *size, const char *genuine_size,
    size_t genuine) {
  size_t len = strlen(path);
  if (len > 127) {
    fprintf(stderr, "buildtool: rom path longer than MimeRomEntry.path: %s\n",
      path);
    exit(1);
  }
  size_t pad = 128 - len;
  buf_puts(text, ".ascii \"");
  for (size_t i = 0; i < len; i++) {
    if (path[i] == '\\') {
      buf_puts(text, "\\\\");
    }
    else {
      buf_putc(text, path[i]);
    }
  }
  /* OpenGL exposes more entry points than the system 1.1 export table.
   * Keep the publisher's file for reads and use the renderer for imports. */
  static_assert(MIME_GENUINE_MAX <= UINT16_MAX);
  const char *leaf = strrchr(path, '\\');
  unsigned rom_exports =
    genuine && leaf && !strcasecmp(leaf + 1, "opengl32.dll");

  char tail[256];
  int n = snprintf(tail, sizeof(tail),
    "\"\n.space %zu\n.quad %s, %s, %s\n.short %zu, %u\n.long %u\n",
    pad, offset, size, genuine_size, genuine, rom_exports, rom_hardware(path));
  if (n < 0 || (size_t)n >= sizeof(tail)) {
    die("rom entry buffer overflow");
  }
  buf_append(text, tail, (size_t)n);
  (*count)++;
}

static bool ends_with(const char *s, const char *suffix) {
  size_t sl = strlen(s);
  size_t su = strlen(suffix);
  return sl >= su && memcmp(s + sl - su, suffix, su) == 0;
}

static bool is_dual_allowed(const char *key, char **dual_keys, size_t n_dual) {
  if (ends_with(key, ".sys")) {
    return true;
  }
  static const char *const kernel_images[] = {
    "windows/system32/ntoskrnl.exe",
    "windows/system32/bootvid.dll",
    "windows/system32/pshed.dll",
    "windows/system32/ci.dll",
    "windows/system32/kd.dll",
    "windows/system32/symcryptk.dll",
  };
  for (size_t i = 0; i < sizeof(kernel_images) / sizeof(kernel_images[0]);
      i++) {
    if (strcmp(key, kernel_images[i]) == 0) {
      return true;
    }
  }
  for (size_t i = 0; i < n_dual; i++) {
    if (strcmp(key, dual_keys[i]) == 0) {
      return true;
    }
  }
  return false;
}

static int cmd_rom(int argc, char **argv) {
  if (argc < 2) {
    die("usage: buildtool rom <output.S> --system <sys> --manifest <path>"
      " --files <list> [--sysx64] [--dual <name>...] [--dual-x86 <name>...]");
  }
  const char *output = argv[1];
  const char *system_name = "Linux";
  const char *manifest_path = NULL;
  const char *files_path = NULL;
  bool sysx64 = false;

  char **dual_keys = NULL;
  size_t n_dual = 0;
  size_t dual_cap = 0;

  for (int i = 2; i < argc; i++) {
    if (strcmp(argv[i], "--system") == 0 && i + 1 < argc) {
      system_name = argv[++i];
    }
    else if (strcmp(argv[i], "--manifest") == 0 && i + 1 < argc) {
      manifest_path = argv[++i];
    }
    else if (strcmp(argv[i], "--files") == 0 && i + 1 < argc) {
      files_path = argv[++i];
    }
    else if (strcmp(argv[i], "--sysx64") == 0) {
      sysx64 = true;
    }
    else if (!strcmp(argv[i], "--dual") || !strcmp(argv[i], "--dual-x86")) {
      const char *dir = !strcmp(argv[i], "--dual-x86")
        ? "windows/syswow64/" : "windows/system32/";
      while (i + 1 < argc && strncmp(argv[i + 1], "--", 2) != 0) {
        const char *name = argv[++i];
        char *low = to_lower_str(name);
        for (char *p = low; *p; p++) {
          if (*p == '\\') {
            *p = '/';
          }
        }
        char *key;
        if (strncmp(low, "windows/", 8) == 0) {
          key = low;
        }
        else {
          size_t l = strlen(dir) + strlen(low);
          key = xmalloc(l + 1);
          snprintf(key, l + 1, "%s%s", dir, low);
          free(low);
        }
        if (n_dual == dual_cap) {
          dual_cap = dual_cap ? dual_cap * 2 : 128;
          dual_keys = xrealloc(dual_keys, dual_cap * sizeof(char *));
        }
        dual_keys[n_dual++] = key;
      }
    }
    else {
      fprintf(stderr, "buildtool rom: unknown argument: %s\n", argv[i]);
      exit(1);
    }
  }

  if (!files_path) {
    die("rom requires --files <list>");
  }

  bool is_darwin = strcmp(system_name, "Darwin") == 0;
  const char *section = is_darwin
    ? ".section __TEXT,__const"
    : ".section .rodata.mime_rom,\"a\"";
  const char *prefix = is_darwin ? "_" : "";

  GenuineEntry *genuine = NULL;
  size_t n_genuine = 0;
  size_t genuine_cap = 0;

  if (manifest_path && manifest_path[0] != '\0') {
    FILE *mf = fopen(manifest_path, "rb");
    if (mf) {
      fclose(mf);
      size_t mlen = 0;
      char *mbuf = read_file(manifest_path, &mlen);
      size_t pos = 0;
      while (pos <= mlen) {
        size_t start = pos;
        while (pos < mlen && mbuf[pos] != '\n') {
          pos++;
        }
        size_t end = pos;
        if (end > start && mbuf[end - 1] == '\r') {
          end--;
        }
        size_t llen = end - start;
        const char *line = mbuf + start;
        if (llen == 0 || line[0] == '#') {
          if (pos == mlen) {
            break;
          }
          pos++;
          continue;
        }

        const char *t1 = memchr(line, '\t', llen);
        const char *t2 = t1 ? memchr(t1 + 1, '\t',
          llen - (size_t)(t1 + 1 - line)) : NULL;
        const char *t3 = t2 ? memchr(t2 + 1, '\t',
          llen - (size_t)(t2 + 1 - line)) : NULL;
        const char *t4 = t3 ? memchr(t3 + 1, '\t',
          llen - (size_t)(t3 + 1 - line)) : NULL;

        bool ok = t1 && t2 && t3 && !t4 && (t1 > line);
        if (ok) {
          size_t f2_len = (size_t)(t2 - (t1 + 1));
          const char *f3 = t2 + 1;
          size_t f3_len = (size_t)(t3 - f3);
          const char *f4 = t3 + 1;
          size_t f4_len = (size_t)((line + llen) - f4);

          bool f3_ok;
          const char *src = f3;
          size_t src_len = f3_len;
          static const char *const prefixes[] = {"nvidia:", "intel:", "amd:", "nuget:"};
          for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
            size_t n = strlen(prefixes[i]);
            if (src_len > n && memcmp(src, prefixes[i], n) == 0) {
              src += n;
              src_len -= n;
              break;
            }
          }
          const char *image = memchr(src, ',', src_len);
          size_t key_len = image ? (size_t)(image - src) : src_len;
          if (!image && src == f3 && src_len >= 6 &&
              !memcmp(src, "image:", 6)) {
            image = src;
            key_len = 0;
          }
          else if (image) {
            image++;
          }
          f3_ok = (key_len ? key_len < 40 && is_hex(src, key_len)
                           : image == src) &&
            (!image || (src + src_len - image == 46 &&
                        !memcmp(image, "image:", 6) &&
                        is_lower_hex(image + 6, 40)));
          ok = f2_len == 64 && is_lower_hex(t1 + 1, f2_len) &&
               f3_ok && is_digits(f4, f4_len);
        }
        if (!ok) {
          fprintf(stderr, "%s: not an entry: %.*s\n",
            manifest_path, (int)llen, line);
          exit(1);
        }

        char *gpath = xstrndup(line, (size_t)(t1 - line));
        char *low_p = to_lower_str(gpath);
        size_t kl = strlen("windows/") + strlen(low_p);
        char *gkey = xmalloc(kl + 1);
        snprintf(gkey, kl + 1, "windows/%s", low_p);
        free(low_p);

        const char *f4 = t3 + 1;
        size_t f4_len = (size_t)((line + llen) - f4);
        char *gsize = xstrndup(f4, f4_len);

        if (n_genuine == genuine_cap) {
          genuine_cap = genuine_cap ? genuine_cap * 2 : 512;
          genuine = xrealloc(genuine, genuine_cap * sizeof(GenuineEntry));
        }
        genuine[n_genuine++] = (GenuineEntry){
          .path = gpath,
          .key = gkey,
          .size = gsize,
          .emitted = false,
        };

        if (pos == mlen) {
          break;
        }
        pos++;
      }
      free(mbuf);
    }
  }

  if (n_genuine > MIME_GENUINE_MAX) {
    fprintf(stderr, "%s lists more files than MIME_GENUINE_MAX\n",
      manifest_path);
    exit(1);
  }

  Buf entries = { 0 };
  Buf data = { 0 };
  size_t count = 0;
  size_t file_idx = 0;

  size_t flen = 0;
  char *fbuf = read_file(files_path, &flen);
  size_t fpos = 0;
  while (fpos <= flen) {
    size_t start = fpos;
    while (fpos < flen && fbuf[fpos] != '\n') {
      fpos++;
    }
    size_t end = fpos;
    if (end > start && fbuf[end - 1] == '\r') {
      end--;
    }
    if (end == start) {
      if (fpos == flen) {
        break;
      }
      fpos++;
      continue;
    }

    char *file = xstrndup(fbuf + start, end - start);
    const char *dir = "System32";
    if (strstr(file, "/hives/")) {
      dir = "config";
    }
    else if (strstr(file, "/themes/aero/")) {
      dir = "Resources/Themes/aero";
    }
    else if (strstr(file, "/winroot/")) {
      dir = ".";
    }
    else if (strstr(file, "/winfonts/")) {
      dir = "Fonts";
    }
    else if (strstr(file, "/winmedia/")) {
      dir = "Media";
    }
    else if (strstr(file, "/wincolor/")) {
      dir = "System32/spool/drivers/color";
    }
    else if (strstr(file, "/windrivers/")) {
      dir = "System32/drivers";
    }
    else if (strstr(file, "/winwbem/")) {
      dir = "System32/wbem";
    }
    else if (strstr(file, "/syswow64wbem/")) {
      dir = "SysWOW64/wbem";
    }
    else if (strstr(file, "/windefender/")) {
      dir = "windefender";
    }
    else if (strstr(file, "/sysx64/")) {
      dir = "SysX64";
    }
    else if (strstr(file, "/syswow64/")) {
      dir = "SysWOW64";
    }

    const char *slash = strrchr(file, '/');
    const char *name = slash ? slash + 1 : file;

    char path[256];
    if (strcmp(dir, ".") == 0) {
      snprintf(path, sizeof(path), "\\Windows\\%s", name);
    }
    else if (strcmp(dir, "config") == 0) {
      if (strcmp(name, "NTUSER.DAT") == 0) {
        snprintf(path, sizeof(path), "\\Users\\Default\\NTUSER.DAT");
      }
      else {
        snprintf(path, sizeof(path), "\\Windows\\System32\\config\\%s", name);
      }
    }
    else if (strcmp(dir, "windefender") == 0) {
      snprintf(
        path, sizeof(path),
        "\\ProgramData\\Microsoft\\Windows Defender\\Platform\\4.18.24090.11-0\\%s",
        name
      );
    }
    else {
      snprintf(path, sizeof(path), "\\Windows\\%s\\%s", dir, name);
    }
    for (char *p = path; *p; p++) {
      if (*p == '/') {
        *p = '\\';
      }
    }

    char key[256];
    size_t plen = strlen(path);
    for (size_t k = 1; k <= plen; k++) {
      char c = path[k];
      key[k - 1] = (c == '\\') ? '/' : (char)tolower((unsigned char)c);
    }
    if (strncmp(key, "windows/sysx64/", 15) == 0) {
      char tmp[256];
      snprintf(tmp, sizeof(tmp), "windows/system32/%s", key + 15);
      strcpy(key, tmp);
    }

    size_t gidx = n_genuine;
    for (size_t j = 0; j < n_genuine; j++) {
      if (strcmp(genuine[j].key, key) == 0) {
        gidx = j;
        break;
      }
    }

    char off_expr[64];
    char sz_expr[64];
    snprintf(off_expr, sizeof(off_expr), "data%zu - %smime_rom",
      file_idx, prefix);
    snprintf(sz_expr, sizeof(sz_expr), "data%zu_end - data%zu",
      file_idx, file_idx);

    if (gidx < n_genuine) {
      if (!is_dual_allowed(key, dual_keys, n_dual)) {
        fprintf(stderr, "%s: %s lists this file, the rom carries no bytes"
          " for it\n", file, manifest_path);
        exit(1);
      }
      emit_rom_entry(&entries, &count, path, off_expr, sz_expr,
        genuine[gidx].size, gidx + 1);
      genuine[gidx].emitted = true;
    }
    else {
      emit_rom_entry(&entries, &count, path, off_expr, sz_expr, "0", 0);
    }

    char dhead[64];
    snprintf(dhead, sizeof(dhead), ".p2align 12\ndata%zu: .incbin \"",
      file_idx);
    buf_puts(&data, dhead);
    buf_puts(&data, file);
    char dtail[64];
    snprintf(dtail, sizeof(dtail), "\"\ndata%zu_end:\n", file_idx);
    buf_puts(&data, dtail);

    free(file);
    file_idx++;
    if (fpos == flen) {
      break;
    }
    fpos++;
  }
  free(fbuf);

  for (size_t j = 0; j < n_genuine; j++) {
    if (genuine[j].emitted) {
      continue;
    }
    char wpath[256];
    snprintf(wpath, sizeof(wpath), "%s", genuine[j].path);
    for (char *p = wpath; *p; p++) {
      if (*p == '/') {
        *p = '\\';
      }
    }
    char full[256];
    snprintf(full, sizeof(full), "\\Windows\\%s", wpath);
    emit_rom_entry(&entries, &count, full, "0", "0", genuine[j].size, j + 1);
    if (sysx64 && strncmp(wpath, "System32\\", 9) == 0) {
      snprintf(full, sizeof(full), "\\Windows\\SysX64\\%s", wpath + 9);
      emit_rom_entry(&entries, &count, full, "0", "0",
        genuine[j].size, j + 1);
    }
  }

  Buf out = { 0 };
  char header[512];
  long long built = (long long)time(NULL);
  snprintf(header, sizeof(header),
    "%s\n.p2align 14\n.globl %smime_rom\n%smime_rom:\n"
    ".quad 0x004D4F52454D494D\n.long %zu, %lld\n",
    section, prefix, prefix, count, built);
  buf_puts(&out, header);
  buf_append(&out, entries.data, entries.len);
  buf_append(&out, data.data, data.len);

  char footer[256];
  snprintf(footer, sizeof(footer),
    ".p2align 14\n.globl %smime_rom_end\n%smime_rom_end:\n",
    prefix, prefix);
  buf_puts(&out, footer);
  if (!is_darwin) {
    /* Without the note, ld.bfd gives the whole host an executable stack. */
    buf_puts(&out, ".section .note.GNU-stack,\"\",@progbits\n");
  }

  write_file(output, out.data, out.len);

  free(out.data);
  free(entries.data);
  free(data.data);
  for (size_t j = 0; j < n_genuine; j++) {
    free(genuine[j].path);
    free(genuine[j].key);
    free(genuine[j].size);
  }
  free(genuine);
  for (size_t j = 0; j < n_dual; j++) {
    free(dual_keys[j]);
  }
  free(dual_keys);
  return 0;
}

int main(int argc, char **argv) {
  if (argc < 2) {
    die("usage: buildtool <messages|genuine|concat|rom> ...");
  }
  if (strcmp(argv[1], "messages") == 0) {
    return cmd_messages(argc - 1, argv + 1);
  }
  if (strcmp(argv[1], "genuine") == 0) {
    return cmd_genuine(argc - 1, argv + 1);
  }
  if (strcmp(argv[1], "concat") == 0) {
    return cmd_concat(argc - 1, argv + 1);
  }
  if (strcmp(argv[1], "rom") == 0) {
    return cmd_rom(argc - 1, argv + 1);
  }
  fprintf(stderr, "buildtool: unknown subcommand: %s\n", argv[1]);
  return 1;
}
