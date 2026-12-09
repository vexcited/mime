#include "cli_ui.h"
#include "genuine.h"
#include "mime_host.h"

#include "../guest/lib/wim/wim.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __x86_64__

typedef struct FEATURE_FONT {
  const char *File;
  const char *Sha256;
  const char *Sha1;
  uint64_t Size;
} FEATURE_FONT;

#include "../guest/lib/features/systemcatalogs.inc"

#define CATALOG_COUNT ((uint32_t)(sizeof(g_system_catalogs) / sizeof(g_system_catalogs[0])))
#define CAT_GUID_DRIVER "{F750E6C3-38EE-11D1-85E5-00C04FC295EE}"
#define CAT_GUID_EMPTY "{127D0A1D-4EF2-11D1-8608-00C04FC295EE}"

static void hex_of(const uint8_t *bytes, size_t n, char *out)
{
  static const char digits[] = "0123456789abcdef";

  for (size_t i = 0; i < n; i++) {
    out[i * 2] = digits[bytes[i] >> 4];
    out[i * 2 + 1] = digits[bytes[i] & 15];
  }

  out[n * 2] = 0;
}

static void catalog_cache_dir(const MimePaths *paths, char *out, size_t size)
{
  MimeSha256 sha;
  mime_sha256_init(&sha);

  for (uint32_t i = 0; i < CATALOG_COUNT; i++) {
    mime_sha256_update(&sha, g_system_catalogs[i].File,
                       strlen(g_system_catalogs[i].File));
    mime_sha256_update(&sha, g_system_catalogs[i].Sha256,
                       strlen(g_system_catalogs[i].Sha256));
  }

  uint8_t digest[32];
  char tag[17];
  mime_sha256_final(&sha, digest);
  hex_of(digest, 8, tag);
  snprintf(out, size, "%s/catalogs/%s", paths->cache, tag);
}

static bool resolve_dir_nocase(const char *root, const char *rel, char *out,
                               size_t size)
{
  mime_strlcpy(out, root, size);
  const char *p = rel;

  while (*p) {
    while (*p == '/')
      p++;

    if (!*p)
      break;

    const char *slash = strchr(p, '/');
    size_t len = slash ? (size_t)(slash - p) : strlen(p);
    char part[256];

    if (len >= sizeof(part))
      return false;

    memcpy(part, p, len);
    part[len] = 0;
    char found[256] = "";
    DIR *d = opendir(out);

    if (d) {
      struct dirent *e;

      while ((e = readdir(d))) {
        if (strcasecmp(e->d_name, part) == 0) {
          mime_strlcpy(found, e->d_name, sizeof(found));
          break;
        }
      }

      closedir(d);
    }

    size_t cur = strlen(out);
    const char *name = found[0] ? found : part;

    if (cur + 1 + strlen(name) >= size)
      return false;

    out[cur] = '/';
    memcpy(out + cur + 1, name, strlen(name) + 1);

    if (!mime_dir_exists(out) && mkdir(out, 0755) != 0 && errno != EEXIST)
      return false;

    p = slash ? slash + 1 : p + len;
  }

  return true;
}

static bool catalog_cached(const char *cache_dir, uint32_t i)
{
  char path[MIME_PATH_MAX];
  snprintf(path, sizeof(path), "%s/%s", cache_dir, g_system_catalogs[i].File);
  struct stat st;
  return stat(path, &st) == 0 && S_ISREG(st.st_mode) &&
         (uint64_t)st.st_size == g_system_catalogs[i].Size;
}

static uint32_t missing_catalogs(const char *cache_dir)
{
  uint32_t n = 0;

  for (uint32_t i = 0; i < CATALOG_COUNT; i++)
    n += !catalog_cached(cache_dir, i);

  return n;
}

static bool copy_file_atomic(const char *src, const char *dst, uint64_t size,
                             char *detail, size_t detail_size)
{
  int in = open(src, O_RDONLY | O_CLOEXEC);

  if (in < 0) {
    snprintf(detail, detail_size, "cannot open %s: %s", src, strerror(errno));
    return false;
  }

  uint8_t *buf = malloc(size ? (size_t)size : 1);

  if (!buf) {
    close(in);
    snprintf(detail, detail_size, "out of memory copying %s", src);
    return false;
  }

  size_t got = 0;

  while (got < size) {
    ssize_t n = read(in, buf + got, (size_t)size - got);

    if (n < 0 && errno == EINTR)
      continue;

    if (n <= 0)
      break;

    got += (size_t)n;
  }

  close(in);
  bool ok = got == size &&
            genuine_write_atomic(dst, buf, (size_t)size, detail, detail_size);
  free(buf);
  return ok;
}

static void adopt_catalogs(const char *cache_dir, const char *drive_dir)
{
  char base[MIME_PATH_MAX];
  mime_strlcpy(base, cache_dir, sizeof(base));
  char *slash = strrchr(base, '/');
  const char *current = slash ? slash + 1 : "";

  if (slash)
    *slash = 0;

  for (uint32_t i = 0; i < CATALOG_COUNT; i++) {
    if (catalog_cached(cache_dir, i))
      continue;

    char dst[MIME_PATH_MAX];
    snprintf(dst, sizeof(dst), "%s/%s", cache_dir, g_system_catalogs[i].File);

    char from_drive[MIME_PATH_MAX];
    snprintf(from_drive, sizeof(from_drive), "%s/%s", drive_dir,
             g_system_catalogs[i].File);
    struct stat st;

    if (stat(from_drive, &st) == 0 && S_ISREG(st.st_mode) &&
        (uint64_t)st.st_size == g_system_catalogs[i].Size &&
        genuine_hash_file_is(from_drive, g_system_catalogs[i].Sha256) &&
        genuine_make_parents(dst)) {
      if (link(from_drive, dst) == 0)
        continue;

      char tmp_err[128] = "";

      if (copy_file_atomic(from_drive, dst, g_system_catalogs[i].Size, tmp_err,
                           sizeof(tmp_err))) {
        continue;
      }
    }
  }

  if (!slash)
    return;

  DIR *root = opendir(base);

  if (!root)
    return;

  struct dirent *d;

  while ((d = readdir(root))) {
    if (d->d_name[0] == '.' || strcmp(d->d_name, current) == 0)
      continue;

    for (uint32_t i = 0; i < CATALOG_COUNT; i++) {
      if (catalog_cached(cache_dir, i))
        continue;

      char old[MIME_PATH_MAX], dst[MIME_PATH_MAX];
      snprintf(old, sizeof(old), "%s/%s/%s", base, d->d_name,
               g_system_catalogs[i].File);
      snprintf(dst, sizeof(dst), "%s/%s", cache_dir, g_system_catalogs[i].File);
      struct stat st;

      if (stat(old, &st) == 0 &&
          (uint64_t)st.st_size == g_system_catalogs[i].Size &&
          genuine_hash_file_is(old, g_system_catalogs[i].Sha256) &&
          genuine_make_parents(dst)) {
        rename(old, dst);
      }
    }
  }

  closedir(root);
}

static void remove_old_catalog_sets(const char *cache_dir)
{
  char base[MIME_PATH_MAX];
  mime_strlcpy(base, cache_dir, sizeof(base));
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
    if (e->d_name[0] == '.' || strcmp(e->d_name, current) == 0)
      continue;

    char child[MIME_PATH_MAX];
    snprintf(child, sizeof(child), "%s/%s", base, e->d_name);
    genuine_remove_tree(child);
  }

  closedir(root);
}

typedef struct CatalogInstallCtx {
  const char *cache_dir;
  const uint32_t *indices;
} CatalogInstallCtx;

static bool install_catalog_item(uint32_t item_index, const uint8_t *bytes,
                                 size_t length, void *context, char *detail,
                                 size_t detail_size)
{
  CatalogInstallCtx *ctx = context;
  const FEATURE_FONT *c = &g_system_catalogs[ctx->indices[item_index]];

  if (length != c->Size || !genuine_hash_is(bytes, length, c->Sha256)) {
    snprintf(detail, detail_size,
             "the catalog %s from the Windows image did not match its hash",
             c->File);
    return false;
  }

  char path[MIME_PATH_MAX];
  snprintf(path, sizeof(path), "%s/%s", ctx->cache_dir, c->File);
  return genuine_write_atomic(path, bytes, length, detail, detail_size);
}

static bool sync_catalogs_to_drive(const char *cache_dir, const char *drive_dir,
                                   bool verify, char *detail,
                                   size_t detail_size)
{
  for (uint32_t i = 0; i < CATALOG_COUNT; i++) {
    const FEATURE_FONT *c = &g_system_catalogs[i];
    char src[MIME_PATH_MAX], dst[MIME_PATH_MAX];
    snprintf(src, sizeof(src), "%s/%s", cache_dir, c->File);
    snprintf(dst, sizeof(dst), "%s/%s", drive_dir, c->File);
    struct stat st_src, st_dst;

    if (stat(src, &st_src) != 0) {
      snprintf(detail, detail_size, "cached catalog %s is missing", c->File);
      return false;
    }

    if (stat(dst, &st_dst) == 0 && S_ISREG(st_dst.st_mode) &&
        (uint64_t)st_dst.st_size == c->Size) {
      if (!verify ||
          (st_src.st_dev == st_dst.st_dev && st_src.st_ino == st_dst.st_ino) ||
          genuine_hash_file_is(dst, c->Sha256)) {
        continue;
      }
    }

    unlink(dst);

    if (link(src, dst) == 0)
      continue;

    if (!copy_file_atomic(src, dst, c->Size, detail, detail_size))
      return false;
  }

  return true;
}

bool mime_catalogs_ensure(const MimePaths *paths, const char *image_url,
                          bool verify, char *detail, size_t detail_size)
{
  char cat_driver[MIME_PATH_MAX], cat_empty[MIME_PATH_MAX];
  char cat2_driver[MIME_PATH_MAX], cat2_empty[MIME_PATH_MAX];

  if (!resolve_dir_nocase(paths->drive_c,
                          "Windows/System32/CatRoot/" CAT_GUID_DRIVER,
                          cat_driver, sizeof(cat_driver)) ||
      !resolve_dir_nocase(paths->drive_c,
                          "Windows/System32/CatRoot/" CAT_GUID_EMPTY,
                          cat_empty, sizeof(cat_empty)) ||
      !resolve_dir_nocase(paths->drive_c,
                          "Windows/System32/CatRoot2/" CAT_GUID_DRIVER,
                          cat2_driver, sizeof(cat2_driver)) ||
      !resolve_dir_nocase(paths->drive_c,
                          "Windows/System32/CatRoot2/" CAT_GUID_EMPTY,
                          cat2_empty, sizeof(cat2_empty))) {
    snprintf(detail, detail_size, "cannot create CatRoot directories on C:");
    return false;
  }

  char cache_dir[MIME_PATH_MAX];
  catalog_cache_dir(paths, cache_dir, sizeof(cache_dir));

  if (verify) {
    uint32_t cached = CATALOG_COUNT - missing_catalogs(cache_dir);

    if (cached > 0) {
      uint32_t checked = 0, removed = 0;
      MimeProgress prog = {};
      mime_progress_begin(&prog, "Verifying system catalogs", cached, "files",
                          false);

      for (uint32_t i = 0; i < CATALOG_COUNT; i++) {
        if (!catalog_cached(cache_dir, i))
          continue;

        char path[MIME_PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", cache_dir,
                 g_system_catalogs[i].File);

        if (!genuine_hash_file_is(path, g_system_catalogs[i].Sha256)) {
          unlink(path);
          removed++;
        }

        mime_progress_update(&prog, ++checked, 0);
      }

      if (removed == 0) {
        mime_progress_done(&prog, "Verified %u Windows system catalogs.",
                           checked);
      }
      else {
        mime_progress_clear(&prog);
        mime_ui_warn("%u damaged system catalogs will be downloaded again.",
                     removed);
      }
    }
  }

  if (missing_catalogs(cache_dir) > 0)
    adopt_catalogs(cache_dir, cat_driver);

  uint32_t want = missing_catalogs(cache_dir);

  if (want > 0) {
    if (!image_url || !image_url[0]) {
      snprintf(detail, detail_size,
               "Manifest references a Windows image that is missing.");
      return false;
    }

    uint32_t *indices = calloc(want, sizeof(*indices));
    GenuineImageItem *items = calloc(want, sizeof(*items));

    if (!indices || !items) {
      free(indices);
      free(items);
      snprintf(detail, detail_size, "cannot start catalog download");
      return false;
    }

    uint32_t n = 0;

    for (uint32_t i = 0; i < CATALOG_COUNT; i++) {
      if (catalog_cached(cache_dir, i))
        continue;

      const FEATURE_FONT *c = &g_system_catalogs[i];

      if (!mime_wim_sha1(c->Sha1, strlen(c->Sha1), items[n].sha1)) {
        free(indices);
        free(items);
        snprintf(detail, detail_size, "malformed catalog sha1 for %s", c->File);
        return false;
      }

      indices[n] = i;
      items[n].name = c->File;
      items[n].size = c->Size;
      n++;
    }

    char chunk_dir[MIME_PATH_MAX];
    snprintf(chunk_dir, sizeof(chunk_dir), "%s/.chunks", cache_dir);
    CatalogInstallCtx ctx = {cache_dir, indices};
    bool ok = genuine_fetch_image_items(
        image_url, chunk_dir, items, n, "Windows system catalogs",
        "Extracting system catalogs", install_catalog_item, &ctx, detail,
        detail_size);
    free(items);
    free(indices);

    if (!ok)
      return false;

    mime_ui_ok("Windows system catalogs ready, %u catalogs.", CATALOG_COUNT);
  }

  remove_old_catalog_sets(cache_dir);
  return sync_catalogs_to_drive(cache_dir, cat_driver, verify, detail,
                                detail_size);
}

#else

bool mime_catalogs_ensure(const MimePaths *paths, const char *image_url,
                          bool verify, char *detail, size_t detail_size)
{
  (void)paths;
  (void)image_url;
  (void)verify;
  (void)detail;
  (void)detail_size;
  return true;
}

#endif
