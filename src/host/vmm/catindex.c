#include "vmm.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CATALOGS \
  "Windows/System32/CatRoot/{F750E6C3-38EE-11D1-85E5-00C04FC295EE}"
#define CATALOG_MIN 32
#define CATALOG_MAX (8 << 20)
#define NAME_MAX_CHARS 256

#ifdef __APPLE__
#define CHANGED(st) ((st)->st_ctimespec)
#define WRITTEN(st) ((st)->st_mtimespec)
#else
#define CHANGED(st) ((st)->st_ctim)
#define WRITTEN(st) ((st)->st_mtim)
#endif

typedef struct Catalog {
  char *name;
  struct stat st;
} Catalog;

typedef struct Index {
  MimeCatalogIndex head;
  MimeCatalogEntry *entries;
  uint32_t *names; /* where the name of a catalog starts. */
  uint16_t *text;
  uint32_t entry_room;
} Index;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *g_index; /* until the guest has read it. */
static size_t g_size;

static int by_name(const void *a, const void *b)
{
  return strcmp(((const Catalog *)a)->name, ((const Catalog *)b)->name);
}

static int by_key(const void *a, const void *b)
{
  const MimeCatalogEntry *x = a, *y = b;

  if (x->key != y->key)
    return x->key < y->key ? -1 : 1;
  if (x->catalog != y->catalog)
    return x->catalog < y->catalog ? -1 : 1;
  return x->offset < y->offset ? -1 : x->offset > y->offset;
}

static Catalog *list_catalogs(int fd, size_t *count_out)
{
  int own = openat(fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  DIR *dir = own >= 0 ? fdopendir(own) : nullptr;
  Catalog *list = nullptr;
  size_t count = 0, room = 0;

  if (!dir) {
    if (own >= 0)
      close(own);
    return nullptr;
  }
  for (struct dirent *e; (e = readdir(dir));) {
    size_t length = strlen(e->d_name);
    struct stat st;

    if (length < 5 || strcasecmp(e->d_name + length - 4, ".cat") != 0 ||
        fstatat(fd, e->d_name, &st, 0) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size < CATALOG_MIN || st.st_size > CATALOG_MAX)
      continue;
    if (count == room) {
      room = room ? room * 2 : 4096;
      list = mime_xrealloc(list, room * sizeof(*list));
    }
    list[count].name = mime_xstrdup(e->d_name);
    list[count++].st = st;
  }
  closedir(dir);
  if (count)
    qsort(list, count, sizeof(*list), by_name);
  *count_out = count;

  return list;
}

static void free_catalogs(Catalog *list, size_t count)
{
  for (size_t i = 0; i < count; i++)
    free(list[i].name);
  free(list);
}

static void stamp_of(const Catalog *list, size_t count,
                     uint8_t stamp[static 32])
{
  MimeSha256 sha;

  mime_sha256_init(&sha);
  for (size_t i = 0; i < count; i++) {
    const struct stat *st = &list[i].st;
    int64_t what[] = {
      (int64_t)st->st_ino,        (int64_t)st->st_size,
      (int64_t)WRITTEN(st).tv_sec, (int64_t)WRITTEN(st).tv_nsec,
      (int64_t)CHANGED(st).tv_sec, (int64_t)CHANGED(st).tv_nsec,
    };

    mime_sha256_update(&sha, list[i].name, strlen(list[i].name) + 1);
    mime_sha256_update(&sha, what, sizeof(what));
  }
  mime_sha256_final(&sha, stamp);
}

/* the digests of a catalog: every octet string as long as one. */
static void add_digests(Index *x, const uint8_t *data, size_t size)
{
  const uint8_t *at = data, *end = data + size;

  while (end - at >= 22 && (at = memchr(at, 0x04, (size_t)(end - at) - 21))) {
    size_t length = at[1];

    if (length != 20 && (length != 32 || end - at < 34)) {
      at++;
      continue;
    }
    if (x->head.entries == x->entry_room) {
      x->entry_room = x->entry_room ? x->entry_room * 2 : 1u << 16;
      x->entries =
        mime_xrealloc(x->entries, x->entry_room * sizeof(*x->entries));
    }

    MimeCatalogEntry *entry = &x->entries[x->head.entries++];

    memcpy(&entry->key, at + 2, sizeof(entry->key));
    entry->catalog = x->head.catalogs;
    entry->offset = (uint32_t)(at - data);
    at += 2 + length;
  }
}

static bool read_whole(int dir, const Catalog *catalog, uint8_t *out)
{
  int fd = openat(dir, catalog->name, O_RDONLY | O_CLOEXEC);
  size_t size = (size_t)catalog->st.st_size, done = 0;

  if (fd < 0)
    return false;
  while (done < size) {
    ssize_t n = pread(fd, out + done, size - done, (off_t)done);

    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      break;
    done += (size_t)n;
  }
  close(fd);

  return done == size;
}

static uint8_t *build(int dir, const Catalog *list, size_t count,
                      const uint8_t stamp[static 32], size_t *size_out)
{
  Index x = {.head = {.version = MIME_CATALOG_INDEX_VERSION}};
  uint8_t *data = mime_xmalloc(CATALOG_MAX);

  memcpy(x.head.stamp, stamp, sizeof(x.head.stamp));
  x.names = mime_xcalloc(count, sizeof(*x.names));
  x.text = mime_xcalloc(count * NAME_MAX_CHARS, sizeof(*x.text));
  for (size_t i = 0; i < count; i++) {
    if (!read_whole(dir, &list[i], data))
      continue;
    add_digests(&x, data, (size_t)list[i].st.st_size);
    x.names[x.head.catalogs++] = x.head.text;
    x.head.text += 1 + (uint32_t)mime_utf8_to_utf16(
      x.text + x.head.text, NAME_MAX_CHARS, list[i].name);
  }
  free(data);
  if (x.head.entries)
    qsort(x.entries, x.head.entries, sizeof(*x.entries), by_key);

  size_t entries = x.head.entries * sizeof(*x.entries);
  size_t names = x.head.catalogs * sizeof(*x.names);
  size_t text = x.head.text * sizeof(*x.text);
  uint8_t *out = mime_xmalloc(sizeof(x.head) + entries + names + text);
  uint8_t *at = out;

  memcpy(at, &x.head, sizeof(x.head));
  at += sizeof(x.head);
  if (entries)
    memcpy(at, x.entries, entries);
  at += entries;
  memcpy(at, x.names, names);
  at += names;
  memcpy(at, x.text, text);
  *size_out = (size_t)(at + text - out);
  free(x.entries);
  free(x.names);
  free(x.text);

  return out;
}

static bool index_holds(const uint8_t *index, size_t size,
                        const uint8_t stamp[static 32])
{
  MimeCatalogIndex head;

  if (!index || size < sizeof(head))
    return false;
  memcpy(&head, index, sizeof(head));

  return head.version == MIME_CATALOG_INDEX_VERSION &&
         !memcmp(head.stamp, stamp, sizeof(head.stamp)) &&
         size == sizeof(head) +
                   (uint64_t)head.entries * sizeof(MimeCatalogEntry) +
                   (uint64_t)head.catalogs * sizeof(uint32_t) +
                   (uint64_t)head.text * sizeof(uint16_t);
}

/* the lock is held. */
static void refresh(const MimePaths *paths)
{
  char path[MIME_PATH_MAX];

  mime_path_join(path, sizeof(path), paths->drive_c, CATALOGS);

  int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  size_t count = 0;
  Catalog *list = dir >= 0 ? list_catalogs(dir, &count) : nullptr;
  uint8_t stamp[32];

  if (list) {
    stamp_of(list, count, stamp);
    if (!index_holds(g_index, g_size, stamp)) {
      free(g_index);
      mime_path_join(path, sizeof(path), paths->state, "catalogs.index");
      g_index = mime_read_file(path, &g_size);
    }
    if (!index_holds(g_index, g_size, stamp)) {
      free(g_index);
      g_index = build(dir, list, count, stamp, &g_size);
      mime_write_file(path, g_index, g_size);
    }
  }
  else {
    free(g_index);
    g_index = nullptr;
  }
  free_catalogs(list, count);
  if (dir >= 0)
    close(dir);
}

static void *start_main(void *context)
{
  MimeVm *vm = context;

  pthread_mutex_lock(&g_lock);
  if (!g_index)
    refresh(vm->paths);
  pthread_mutex_unlock(&g_lock);

  return nullptr;
}

void mime_catalog_index_start(MimeVm *vm)
{
  pthread_t thread;

  if (pthread_create(&thread, nullptr, start_main, vm) == 0)
    pthread_detach(thread);
}

void mime_catalog_stamp(const MimePaths *paths, uint8_t stamp[static 32])
{
  char path[MIME_PATH_MAX];

  mime_path_join(path, sizeof(path), paths->drive_c, CATALOGS);

  int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  size_t count = 0;
  Catalog *list = dir >= 0 ? list_catalogs(dir, &count) : nullptr;

  stamp_of(list, count, stamp);
  free_catalogs(list, count);
  if (dir >= 0)
    close(dir);
}

/* a read from the start looks for changed catalogs first. */
uint64_t mime_catalog_index_read(MimeVm *vm, uint64_t offset, uint64_t pa,
                                 uint64_t length, uint64_t *done)
{
  uint64_t status = MIME_HC_STATUS_NOT_FOUND;
  void *out = mime_vm_phys_write(vm, pa, length);

  if (!out)
    return MIME_HC_STATUS_INVALID;
  pthread_mutex_lock(&g_lock);
  if (!offset)
    refresh(vm->paths);
  if (g_index && offset <= g_size) {
    *done = MIME_MIN(length, g_size - offset);
    memcpy(out, g_index + offset, *done);
    status = MIME_HC_STATUS_OK;
    if (offset + *done == g_size) {
      free(g_index);
      g_index = nullptr;
      g_size = 0;
    }
  }
  pthread_mutex_unlock(&g_lock);

  return status;
}
