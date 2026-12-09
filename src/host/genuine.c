/*
 * the system files of windows that are microsoft's own, kept in a host cache outside the guest drive: mime has no code
 * for them, and a program only ever sees the bytes microsoft ships. data/genuine-<arch>.manifest, of the guest's
 * architecture, lists each file by its windows path, sha-256, source and size, all of the manifest's build: on arm64
 * the arm64x files of windows on arm. mime needs them all to run anything: mime setup, mime up and mime run get the
 * missing ones from microsoft, check each against the manifest and install it atomically. a file's source is its
 * symbol server key, or image:<sha-1> for a file read out of the windows image the manifest names, see
 * genuine_image.c. nothing goes on the guest drive and nothing of microsoft's is in the build: the rom names each file
 * with no bytes, see guest/ntos/io/mimefs.c and MimeRomEntry.genuine.
 */
#include "cli_ui.h"
#include "genuine.h"
#include "mime_cli.h"
#include "mime_host.h"
#include "ui/ui.h"
#include "rom.h"
#include "ui/pe_icon.h"
#include "vmm/vmm.h"

#include "genuine_manifest.h" /* mime_genuine_manifest[], written by scripts/genuine.cmake. */
#include "../guest/lib/wim/wim.h"

#include <curl/curl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define SYMBOL_SERVER "https://msdl.microsoft.com/download/symbols"
#define GENUINE_MAX_FILE (64u << 20) /* no system file the manifest names is near this big. */

GenuineEntry g_genuine[MIME_GENUINE_MAX];
uint32_t g_genuine_count;
char g_genuine_build[32] = "?";
char g_genuine_dir[MIME_PATH_MAX]; /* <cache>/genuine/<manifest digest>. */
bool g_genuine_terminal;
static char g_image[512]; /* the address of the windows image. */
static bool g_parsed;


/* ------------------------------------------------------------------ the manifest */

static void hex_of(const uint8_t *bytes, size_t n, char *out)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = digits[bytes[i] >> 4];
        out[i * 2 + 1] = digits[bytes[i] & 15];
    }
    out[n * 2] = 0;
}

/* parses the embedded manifest once, and names the cache directory after its digest so a change starts a fresh one. */
static bool parse_manifest(const MimePaths *paths)
{
    if (g_parsed)
        return g_genuine_count > 0;
    g_parsed = true;
    uint8_t digest[32];
    MimeSha256 sha;
    mime_sha256_init(&sha);
    mime_sha256_update(&sha, mime_genuine_manifest, strlen(mime_genuine_manifest));
    mime_sha256_final(&sha, digest);
    char tag[17];
    hex_of(digest, 8, tag);
    snprintf(g_genuine_dir, sizeof(g_genuine_dir), "%s/genuine/%s", paths->cache, tag);

    for (const char *line = mime_genuine_manifest; *line && g_genuine_count < MIME_GENUINE_MAX;) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        const char *next = end ? end + 1 : line + length;
        if (length > 8 && !strncmp(line, "# build ", 8)) {
            size_t n = length - 8 < sizeof(g_genuine_build) - 1 ? length - 8 : sizeof(g_genuine_build) - 1;
            memcpy(g_genuine_build, line + 8, n);
            g_genuine_build[n] = 0;
        }
        if (length > 8 && !strncmp(line, "# image ", 8)) {
            size_t n = length - 8 < sizeof(g_image) - 1 ? length - 8 : sizeof(g_image) - 1;
            memcpy(g_image, line + 8, n);
            g_image[n] = 0;
        }
        if (length == 0 || line[0] == '#') {
            line = next;
            continue;
        }
        /* path, sha256, source and size, by tabs. */
        const char *field[4];
        size_t field_length[4];
        const char *at = line, *stop = line + length;
        int fields = 0;
        while (fields < 4 && at <= stop) {
            const char *tab = memchr(at, '\t', (size_t)(stop - at));
            field[fields] = at;
            field_length[fields] = (size_t)((tab ? tab : stop) - at);
            fields++;
            at = tab ? tab + 1 : stop + 1;
        }
        GenuineEntry *e = &g_genuine[g_genuine_count];
        if (fields != 4 || field_length[0] >= sizeof(e->path) || field_length[1] != 64 ||
            (field_length[2] >= sizeof(e->key) && strncmp(field[2], "image:", 6))) {
            mime_warn("genuine: ignoring a malformed manifest line");
            line = next;
            continue;
        }
        *e = (GenuineEntry){};
        memcpy(e->path, field[0], field_length[0]);
        e->path[field_length[0]] = 0;
        memcpy(e->sha256, field[1], 64);
        e->sha256[64] = 0;
        if (field_length[2] > 6 && !strncmp(field[2], "image:", 6)) {
            e->image = mime_wim_sha1(field[2] + 6, field_length[2] - 6, e->sha1);
            if (!e->image) {
                mime_warn("genuine: ignoring a malformed manifest line");
                line = next;
                continue;
            }
        } else {
            memcpy(e->key, field[2], field_length[2]);
            e->key[field_length[2]] = 0;
        }
        e->size = strtoull(field[3], nullptr, 10);
        const char *slash = strrchr(e->path, '/');
        mime_strlcpy(e->name, slash ? slash + 1 : e->path, sizeof(e->name));
        g_genuine_count++;
        line = next;
    }
    return g_genuine_count > 0;
}

static void cache_path(uint32_t index, char *out, size_t size)
{
    snprintf(out, size, "%s/%s", g_genuine_dir, g_genuine[index].path);
}

/* ------------------------------------------------------------------ the cache */

/* a file is in the cache only after its bytes matched the manifest, so its size is all that is looked at here. */
bool genuine_cached(uint32_t index)
{
    char path[MIME_PATH_MAX];
    cache_path(index, path, sizeof(path));
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size == g_genuine[index].size;
}

static uint32_t missing(void)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < g_genuine_count; i++)
        n += !genuine_cached(i);
    return n;
}

static uint32_t missing_from(bool image)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < g_genuine_count; i++)
        n += g_genuine[i].image == image && !genuine_cached(i);
    return n;
}

bool genuine_hash_is(const uint8_t *bytes, size_t length, const char *want_hex)
{
    uint8_t digest[32];
    char got[65];
    MimeSha256 sha;
    mime_sha256_init(&sha);
    mime_sha256_update(&sha, bytes, length);
    mime_sha256_final(&sha, digest);
    hex_of(digest, 32, got);
    return strcasecmp(got, want_hex) == 0;
}

bool genuine_make_parents(const char *path)
{
    char work[MIME_PATH_MAX];
    mime_strlcpy(work, path, sizeof(work));
    char *slash = strrchr(work, '/');
    if (!slash)
        return false;
    *slash = 0;
    return mime_mkdir_p(work, 0755);
}

bool genuine_write_atomic(const char *path, const uint8_t *bytes, size_t length, char *detail, size_t detail_size)
{
    char part[MIME_PATH_MAX];
    snprintf(part, sizeof(part), "%s.%d.part", path, (int)getpid());
    int fd = genuine_make_parents(path) ? open(part, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : -1;
    if (fd < 0) {
        snprintf(detail, detail_size, "cannot write %s: %s", path, strerror(errno));
        return false;
    }
    size_t written = 0;
    while (written < length) {
        ssize_t n = write(fd, bytes + written, length - written);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        written += (size_t)n;
    }
    bool flushed = written == length && fsync(fd) == 0;
    close(fd);
    if (flushed && rename(part, path) == 0)
        return true;
    snprintf(detail, detail_size, "cannot write %s: %s", path, strerror(errno));
    unlink(part);
    return false;
}

/* checks the bytes against the manifest and puts them in the cache in one rename, so a reader never sees half a file. */
bool genuine_install(uint32_t index, const uint8_t *bytes, size_t length, const char *from, char *detail, size_t detail_size)
{
    const GenuineEntry *e = &g_genuine[index];
    if (length != e->size || !genuine_hash_is(bytes, length, e->sha256)) {
        snprintf(detail, detail_size, "the %s that %s gave is not the one of Windows build %s", e->name, from, g_genuine_build);
        return false;
    }
    char path[MIME_PATH_MAX];
    cache_path(index, path, sizeof(path));
    return genuine_write_atomic(path, bytes, length, detail, detail_size);
}

void genuine_remove_tree(const char *path)
{
    DIR *root = opendir(path);
    if (!root)
        return;
    struct dirent *e;
    while ((e = readdir(root))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        char child[MIME_PATH_MAX];
        snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
        struct stat st;
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode))
            genuine_remove_tree(child);
        else
            unlink(child);
    }
    closedir(root);
    rmdir(path);
}

/* the sets of earlier manifests, which a new mime no longer reads. */
static void remove_old_sets(void)
{
    char base[MIME_PATH_MAX];
    mime_strlcpy(base, g_genuine_dir, sizeof(base));
    char *slash = strrchr(base, '/');
    if (!slash)
        return;
    const char *current = slash + 1;
    *slash = 0;
    DIR *root = opendir(base);
    if (!root)
        return;
    struct dirent *e;
    while ((e = readdir(root))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, current))
            continue;
        char child[MIME_PATH_MAX];
        snprintf(child, sizeof(child), "%s/%s", base, e->d_name);
        genuine_remove_tree(child);
    }
    closedir(root);
}

/* ------------------------------------------------------------------ getting them */

#define PARALLEL_DOWNLOADS 8

typedef struct {
  uint32_t index;
  uint8_t *data;
  size_t length, capacity;
  bool overflow;
  CURL *curl;
  MimeProgress *prog;
  uint64_t *bytes_done;
  uint32_t *files_done;
} Download;

static size_t on_bytes(char *ptr, size_t size, size_t count, void *context)
{
  Download *d = context;
  size_t add = size * count;

  if (d->overflow || add > d->capacity - d->length) {
    d->overflow = true;
    return 0;
  }

  memcpy(d->data + d->length, ptr, add);
  d->length += add;
  *d->bytes_done += add;
  mime_progress_update(d->prog, *d->files_done, *d->bytes_done);
  return add;
}

static CURL *start_download(CURLM *multi, Download *d, uint32_t index,
                            MimeProgress *prog, uint64_t *bytes_done,
                            uint32_t *files_done)
{
  const GenuineEntry *e = &g_genuine[index];
  d->index = index;
  d->length = 0;
  d->overflow = false;
  d->capacity = (size_t)e->size;
  d->data = malloc(d->capacity ? d->capacity : 1);
  d->curl = d->data ? curl_easy_init() : nullptr;
  d->prog = prog;
  d->bytes_done = bytes_done;
  d->files_done = files_done;

  if (!d->curl) {
    free(d->data);
    d->data = nullptr;
    return nullptr;
  }

  char url[512];
  snprintf(url, sizeof(url), SYMBOL_SERVER "/%s/%s/%s", e->name, e->key,
           e->name);
  CURL *c = d->curl;
  curl_easy_setopt(c, CURLOPT_URL, url);
  curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(c, CURLOPT_MAXREDIRS, 8L);
  curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
  curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
  curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
  curl_easy_setopt(c, CURLOPT_TIMEOUT, 300L);
  curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt(c, CURLOPT_USERAGENT, "Microsoft-Symbol-Server/10.0");
  curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_bytes);
  curl_easy_setopt(c, CURLOPT_WRITEDATA, d);
  curl_easy_setopt(c, CURLOPT_PRIVATE, d);
  curl_multi_add_handle(multi, c);
  return c;
}

static void end_download(CURLM *multi, Download *d)
{
  curl_multi_remove_handle(multi, d->curl);
  curl_easy_cleanup(d->curl);
  free(d->data);
  d->curl = nullptr;
  d->data = nullptr;
}

static bool from_network(char *detail, size_t detail_size)
{
  static bool curl_ready;

  if (!curl_ready) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    curl_ready = true;
  }

  CURLM *multi = curl_multi_init();
  if (!multi) {
    snprintf(detail, detail_size, "Could not start the download.");
    return false;
  }

  uint32_t todo = missing_from(false), done = 0, next = 0;
  uint64_t total_bytes = 0, bytes_done = 0;

  for (uint32_t i = 0; i < g_genuine_count; i++) {
    if (!g_genuine[i].image && !genuine_cached(i))
      total_bytes += g_genuine[i].size;
  }

  MimeProgress prog = {};
  mime_progress_begin(&prog, "Downloading Windows files", todo, "files", false);
  mime_progress_set_bytes_total(&prog, total_bytes);
  mime_progress_update(&prog, 0, 0);

  Download slots[PARALLEL_DOWNLOADS] = {};
  bool ok = true;
  int running = 0;

  for (;;) {
    for (int k = 0; k < PARALLEL_DOWNLOADS && ok; k++) {
      if (slots[k].curl)
        continue;

      while (next < g_genuine_count &&
             (g_genuine[next].image || genuine_cached(next)))
        next++;

      if (next == g_genuine_count)
        break;

      if (!start_download(multi, &slots[k], next++, &prog, &bytes_done,
                          &done)) {
        snprintf(detail, detail_size, "Could not start the download.");
        ok = false;
      }
    }

    curl_multi_perform(multi, &running);
    CURLMsg *message;
    int left;

    while ((message = curl_multi_info_read(multi, &left))) {
      if (message->msg != CURLMSG_DONE)
        continue;

      Download *d = nullptr;
      curl_easy_getinfo(message->easy_handle, CURLINFO_PRIVATE, (char **)&d);
      CURLcode result = message->data.result;
      const GenuineEntry *e = &g_genuine[d->index];

      if (ok && result != CURLE_OK) {
        long status = 0;
        curl_easy_getinfo(d->curl, CURLINFO_RESPONSE_CODE, &status);

        if (d->overflow) {
          snprintf(detail, detail_size,
                   "Microsoft's server sent a mismatched %s for Windows build "
                   "%s.",
                   e->name, g_genuine_build);
        }
        else if (status) {
          snprintf(detail, detail_size,
                   "Microsoft's server returned HTTP %ld for %s.", status,
                   e->name);
        }
        else {
          snprintf(detail, detail_size,
                   "Could not download %s from Microsoft: %s. Check your "
                   "internet connection and try again.",
                   e->name, curl_easy_strerror(result));
        }

        ok = false;
      }
      else if (ok && !genuine_install(d->index, d->data, d->length,
                                      "Microsoft's server", detail,
                                      detail_size)) {
        ok = false;
      }
      else if (ok) {
        mime_progress_update(&prog, ++done, bytes_done);
      }

      end_download(multi, d);
    }

    bool busy = false;
    for (int k = 0; k < PARALLEL_DOWNLOADS; k++)
      busy |= slots[k].curl != nullptr;

    if (!busy && (!ok || next == g_genuine_count))
      break;

    if (!ok) {
      for (int k = 0; k < PARALLEL_DOWNLOADS; k++) {
        if (slots[k].curl)
          end_download(multi, &slots[k]);
      }

      break;
    }

    curl_multi_poll(multi, nullptr, 0, 100, nullptr);
    mime_progress_update(&prog, done, bytes_done);
  }

  curl_multi_cleanup(multi);

  if (ok) {
    char size_text[32], dur_text[32];
    uint64_t elapsed_ms = (mime_now_ns() - prog.start_ns) / 1000000ull;
    mime_ui_format_bytes(bytes_done, size_text, sizeof(size_text));
    mime_ui_format_duration(elapsed_ms, dur_text, sizeof(dur_text));
    mime_progress_done(&prog, "Downloaded %u Windows system files, %s in %s.",
                       todo, size_text, dur_text);
  }
  else {
    mime_progress_clear(&prog);
  }

  return ok;
}

/* a file whose bytes are not the manifest's any more, the disk's doing or a hand's, goes and comes again. */
bool genuine_hash_file_is(const char *path, const char *want_hex)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    static uint8_t buffer[1 << 20];
    MimeSha256 sha;
    mime_sha256_init(&sha);
    ssize_t n;
    while ((n = read(fd, buffer, sizeof(buffer))) > 0)
        mime_sha256_update(&sha, buffer, (size_t)n);
    close(fd);
    if (n < 0)
        return false;
    uint8_t digest[32];
    char got[65];
    mime_sha256_final(&sha, digest);
    hex_of(digest, 32, got);
    return strcasecmp(got, want_hex) == 0;
}

static uint32_t remove_damaged(void)
{
  uint32_t cached = g_genuine_count - missing();
  uint32_t checked = 0, removed = 0;
  MimeProgress prog = {};

  if (cached > 0)
    mime_progress_begin(&prog, "Verifying system files", cached, "files", false);

  for (uint32_t i = 0; i < g_genuine_count; i++) {
    char path[MIME_PATH_MAX];
    cache_path(i, path, sizeof(path));

    if (!genuine_cached(i))
      continue;

    if (!genuine_hash_file_is(path, g_genuine[i].sha256)) {
      unlink(path);
      removed++;
    }

    mime_progress_update(&prog, ++checked, 0);
  }

  if (cached > 0) {
    if (removed == 0) {
      mime_progress_done(&prog, "Verified %u Windows system files, build %s.",
                         checked, g_genuine_build);
    }
    else {
      mime_progress_clear(&prog);
      mime_ui_warn("%u damaged system files will be downloaded again.",
                   removed);
    }
  }

  return removed;
}

/* a file an earlier set has with the same bytes moves into this one, so a new manifest fetches only what is new. */
static void adopt_from_old_sets(void)
{
    char base[MIME_PATH_MAX];
    mime_strlcpy(base, g_genuine_dir, sizeof(base));
    char *slash = strrchr(base, '/');
    if (!slash)
        return;
    const char *current = slash + 1;
    *slash = 0;
    DIR *root = opendir(base);
    if (!root)
        return;
    struct dirent *d;
    while ((d = readdir(root))) {
        if (d->d_name[0] == '.' || !strcmp(d->d_name, current))
            continue;
        for (uint32_t i = 0; i < g_genuine_count; i++) {
            if (genuine_cached(i))
                continue;
            char old[MIME_PATH_MAX], path[MIME_PATH_MAX];
            snprintf(old, sizeof(old), "%s/%s/%s", base, d->d_name, g_genuine[i].path);
            cache_path(i, path, sizeof(path));
            struct stat st;
            if (stat(old, &st) == 0 && (uint64_t)st.st_size == g_genuine[i].size && genuine_hash_file_is(old, g_genuine[i].sha256) &&
                genuine_make_parents(path))
                rename(old, path);
        }
    }
    closedir(root);
}

int mime_genuine_ensure(const MimePaths *paths, bool verify)
{
  if (!parse_manifest(paths))
    return 0;

  if (verify)
    remove_damaged();

  g_genuine_terminal = mime_ui_stdout_tty();
  char detail[1024] = "";
  bool ok = true;
  bool downloaded_genuine = false;

  if (missing()) {
    adopt_from_old_sets();

    if (missing()) {
      downloaded_genuine = true;
      ok = !missing_from(false) || from_network(detail, sizeof(detail));

      if (ok && missing_from(true)) {
        if (g_image[0]) {
          ok = genuine_from_image(g_image, detail, sizeof(detail));
        }
        else {
          snprintf(detail, sizeof(detail),
                   "Manifest references a Windows image that is missing.");
          ok = false;
        }
      }
    }
  }

  if (ok && !missing()) {
    remove_old_sets();

    if (downloaded_genuine)
      mime_ui_ok("Windows system files ready, build %s.", g_genuine_build);

    if (mime_catalogs_ensure(paths, g_image, verify, detail, sizeof(detail)))
      return 0;

    ok = false;
  }

  if (!detail[0]) {
    snprintf(detail, sizeof(detail), "%u Windows system files are still missing.",
             missing());
  }

  if (detail[0] >= 'a' && detail[0] <= 'z')
    detail[0] = (char)(detail[0] - 'a' + 'A');

  mime_ui_error("%s", detail);

  if (!isatty(STDERR_FILENO))
    mime_ui_alert(detail);

  return 1;
}

bool mime_genuine_status(const MimePaths *paths, MimeGenuineStatus *out)
{
  if (!parse_manifest(paths))
    return false;

  out->total = g_genuine_count;
  out->have = g_genuine_count - missing();
  mime_strlcpy(out->build, g_genuine_build, sizeof(out->build));
  return true;
}

void mime_genuine_print_status(const MimePaths *paths)
{
  MimeGenuineStatus gs;
  if (!mime_genuine_status(paths, &gs))
    return;

  printf("Windows system files: %u of %u, build %s%s\n", gs.have, gs.total,
         gs.build, gs.have < gs.total ? ", run mime setup for the rest" : "");
}

/* ------------------------------------------------------------------ the running machine */

static int g_fds[MIME_GENUINE_MAX];

bool mime_genuine_open_all(MimeVm *vm)
{
    if (!parse_manifest(vm->paths))
        return true;
    for (uint32_t i = 0; i < g_genuine_count; i++)
        g_fds[i] = -1;
    for (uint32_t i = 0; i < g_genuine_count; i++) {
        char path[MIME_PATH_MAX];
        cache_path(i, path, sizeof(path));
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        struct stat st;
        if (fd < 0 || fstat(fd, &st) != 0 || (uint64_t)st.st_size != g_genuine[i].size) {
            mime_error("the Windows system file %s is not in %s, run mime setup", g_genuine[i].path, g_genuine_dir);
            if (fd >= 0)
                close(fd);
            for (uint32_t k = 0; k < i; k++)
                close(g_fds[k]);
            return false;
        }
        g_fds[i] = fd;
    }
    return true;
}

int mime_genuine_dup(uint32_t index, char *path, size_t size)
{
    if (index >= g_genuine_count || g_fds[index] < 0)
        return -1;
    cache_path(index, path, size);
    return fcntl(g_fds[index], F_DUPFD_CLOEXEC, 0);
}

static int32_t find_entry(const char *path)
{
    for (uint32_t i = 0; i < g_genuine_count; i++)
        if (!strcasecmp(g_genuine[i].path, path))
            return (int32_t)i;
    return -1;
}

/*
 * an icon group of a file of the manifest, by id or -1 for the first. on windows 11 a module of the system keeps its
 * icons in SystemResources\<name>.mun and the loader finds them there, as this does.
 */
bool mime_genuine_icon(const MimeRomEntry *rom, int32_t group, void **icon, size_t *icon_size)
{
    if (!rom || !rom->genuine || rom->genuine > g_genuine_count)
        return false;
    char path[MIME_PATH_MAX];
    cache_path(rom->genuine - 1, path, sizeof(path));
    if (mime_pe_icon_read(path, group, icon, icon_size))
        return true;
    char mun[160];
    snprintf(mun, sizeof(mun), "SystemResources/%s.mun", g_genuine[rom->genuine - 1].name);
    int32_t index = find_entry(mun);
    if (index < 0)
        return false;
    cache_path((uint32_t)index, path, sizeof(path));
    return mime_pe_icon_read(path, group, icon, icon_size);
}

/* windows keeps the version strings of a module of the system in the module itself or in its language file. */
bool mime_genuine_description(const MimeRomEntry *rom, uint16_t *out, size_t out_chars)
{
    if (!rom || !rom->genuine || rom->genuine > g_genuine_count)
        return false;
    const GenuineEntry *e = &g_genuine[rom->genuine - 1];
    char path[MIME_PATH_MAX];
    cache_path(rom->genuine - 1, path, sizeof(path));
    if (mime_pe_description_read(path, out, out_chars))
        return true;
    char mui[sizeof(e->path) + 16];
    size_t directory = strlen(e->path) - strlen(e->name);
    snprintf(mui, sizeof(mui), "%.*sen-US/%s.mui", (int)directory, e->path, e->name);
    int32_t index = find_entry(mui);
    if (index < 0)
        return false;
    cache_path((uint32_t)index, path, sizeof(path));
    return mime_pe_description_read(path, out, out_chars);
}
