#include "vmm.h"

#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SIGNATURES_VERSION 1
#define SIGNATURES_MAX (1u << 13)
#define SETTLED_NS 20000000ll /* longer than the clock of file times ticks. */

#ifdef __APPLE__
#define CHANGED(st) ((st)->st_ctimespec)
#define WRITTEN(st) ((st)->st_mtimespec)
#else
#define CHANGED(st) ((st)->st_ctim)
#define WRITTEN(st) ((st)->st_mtim)
#endif

typedef struct Head {
  uint32_t version;
  uint32_t count;
  uint8_t build[MIME_BUILD_ID_MAX];
  uint8_t catalogs[32];
} Head;

/* a file as it was when the guest began to check it. */
typedef struct Checked {
  uint64_t device, inode;
  int64_t size;
  int64_t written[2], changed[2];
  uint64_t done; /* 0 while the guest still checks it. */
  MimeFsSignature signature;
} Checked;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static Checked g_checked[SIGNATURES_MAX * 2]; /* by inode, 0 in a free one. */
static uint32_t g_count;
static Head g_head;
static bool g_loaded, g_news;

static Checked checked_as(const struct stat *st)
{
  return (Checked){
    .device = (uint64_t)st->st_dev,
    .inode = (uint64_t)st->st_ino,
    .size = (int64_t)st->st_size,
    .written = {WRITTEN(st).tv_sec, WRITTEN(st).tv_nsec},
    .changed = {CHANGED(st).tv_sec, CHANGED(st).tv_nsec},
  };
}

static Checked *slot_of(uint64_t device, uint64_t inode)
{
  uint32_t mask = MIME_ARRAY_COUNT(g_checked) - 1;
  uint32_t at = (uint32_t)((inode * 0x9E3779B97F4A7C15ull) >> 40);

  for (;; at++) {
    Checked *c = &g_checked[at & mask];

    if (!c->inode || (c->inode == inode && c->device == device))
      return c;
  }
}

static void put(const Checked *checked)
{
  /* files that are gone stay in it, so a full one starts over. */
  if (g_count == SIGNATURES_MAX) {
    memset(g_checked, 0, sizeof(g_checked));
    g_count = 0;
  }

  Checked *c = slot_of(checked->device, checked->inode);

  g_count += !c->inode;
  *c = *checked;
}

static bool unchanged(const Checked *c, const struct stat *st)
{
  Checked now = checked_as(st);

  return c->inode && !memcmp(c, &now, offsetof(Checked, done));
}

/*
 * every write from here on moves the change time: nobody can write yet, and
 * the clock has passed the time the file has.
 */
static bool settled(int fd, const struct stat *st)
{
#ifdef __linux__
  struct timespec now;

  clock_gettime(CLOCK_REALTIME, &now);
  if ((now.tv_sec - CHANGED(st).tv_sec) * 1000000000ll + now.tv_nsec -
        CHANGED(st).tv_nsec < SETTLED_NS)
    return false;

  /* linux grants a read lease only while no one has the file open to write. */
  if (fcntl(fd, F_SETLEASE, F_RDLCK) != 0)
    return false;
  fcntl(fd, F_SETLEASE, F_UNLCK);

  return true;
#else
  return false;
#endif
}

static void path_of(const MimePaths *paths, char path[static MIME_PATH_MAX])
{
  mime_path_join(path, MIME_PATH_MAX, paths->state, "signatures.bin");
}

/* the lock is held. */
static void load(const MimePaths *paths)
{
  char path[MIME_PATH_MAX];
  size_t size = 0;

  /* sent when a program breaks a lease, and it would end this one. */
  signal(SIGIO, SIG_IGN);
  g_loaded = true;
  g_head.version = SIGNATURES_VERSION;
  mime_build_id(g_head.build);
  mime_catalog_stamp(paths, g_head.catalogs);
  path_of(paths, path);

  uint8_t *data = mime_read_file(path, &size);
  Head head = g_head;

  if (data && size >= sizeof(head)) {
    memcpy(&head.count, data + offsetof(Head, count), sizeof(head.count));
    if (!memcmp(&head, data, sizeof(head)) &&
        size == sizeof(head) + (size_t)head.count * sizeof(Checked)) {
      for (uint32_t i = 0; i < head.count; i++) {
        Checked c;

        memcpy(&c, data + sizeof(head) + i * sizeof(c), sizeof(c));
        if (c.inode)
          put(&c);
      }
    }
  }
  free(data);
}

static void *load_main(void *context)
{
  MimeVm *vm = context;

  pthread_mutex_lock(&g_lock);
  if (!g_loaded)
    load(vm->paths);
  pthread_mutex_unlock(&g_lock);

  return nullptr;
}

void mime_signatures_start(MimeVm *vm)
{
  pthread_t thread;

  if (pthread_create(&thread, nullptr, load_main, vm) == 0)
    pthread_detach(thread);
}

uint64_t mime_signature(MimeVm *vm, uint64_t handle, uint64_t pa, bool done)
{
  MimeFsHandle *fh = mime_fs_handle(vm, handle);
  MimeFsSignature *signature = mime_vm_phys_write(vm, pa, sizeof(*signature));
  uint64_t status = MIME_HC_STATUS_NOT_FOUND;
  struct stat st;

  if (!fh || !signature)
    return MIME_HC_STATUS_INVALID;
  if (fh->fd < 0 || fstat(fh->fd, &st) != 0 || !S_ISREG(st.st_mode))
    return status;

  pthread_mutex_lock(&g_lock);
  if (!g_loaded)
    load(vm->paths);

  Checked *c = slot_of((uint64_t)st.st_dev, (uint64_t)st.st_ino);
  bool same = unchanged(c, &st) && c->signature.stores == signature->stores;

  if (done && same && !c->done) {
    c->signature = *signature;
    c->done = 1;
    g_news = true;
    status = MIME_HC_STATUS_OK;
  }
  else if (!done && same && c->done) {
    *signature = c->signature;
    status = MIME_HC_STATUS_OK;
  }
  else if (!done && settled(fh->fd, &st)) {
    Checked fresh = checked_as(&st);

    fresh.signature.stores = signature->stores;
    put(&fresh);
  }
  pthread_mutex_unlock(&g_lock);

  return status;
}

void mime_signatures_save(MimeVm *vm)
{
  char path[MIME_PATH_MAX];
  uint8_t catalogs[sizeof(g_head.catalogs)];

  pthread_mutex_lock(&g_lock);
  if (g_news) {
    path_of(vm->paths, path);
    mime_catalog_stamp(vm->paths, catalogs);

    /* what was found with the catalogs of the start says nothing now. */
    if (memcmp(catalogs, g_head.catalogs, sizeof(catalogs)) != 0) {
      unlink(path);
    }
    else {
      uint8_t *data =
        mime_xmalloc(sizeof(g_head) + (size_t)g_count * sizeof(Checked));
      uint8_t *at = data + sizeof(g_head);

      g_head.count = 0;
      for (size_t i = 0; i < MIME_ARRAY_COUNT(g_checked); i++) {
        if (!g_checked[i].done)
          continue;
        memcpy(at, &g_checked[i], sizeof(Checked));
        at += sizeof(Checked);
        g_head.count++;
      }
      memcpy(data, &g_head, sizeof(g_head));
      mime_write_file(path, data, (size_t)(at - data));
      free(data);
    }
    g_news = false;
  }
  pthread_mutex_unlock(&g_lock);
}
