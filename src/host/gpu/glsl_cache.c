#include "glsl_cache.h"

#include "../mime_host.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CACHE_MAGIC 0x4C534C47u
#define CACHE_MAX_FILE (64ull << 20)
#define CACHE_MAX_RECORD (32u << 20)
#define CACHE_PARTS (MIME_GPU_STAGES + MIME_SHADER_EXTRAS + 2)

typedef struct Record {
  uint32_t magic, bytes;
  MimeGlslKey key, sum;
} Record;

/* What follows a record: this, then its parts. */
typedef struct Body {
  uint32_t draw_parameters, draw_location;
  uint32_t size[CACHE_PARTS];
  char entry[MIME_GPU_STAGES][64];
} Body;

typedef struct Slot {
  MimeGlslKey key;
  uint64_t offset;
  uint32_t bytes;
} Slot;

static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_file = -1;
static uint64_t g_size;
static MimeGlslKey g_build;
static Slot *g_slots;
static size_t g_count, g_capacity;

static uint64_t rotate(uint64_t v, int n)
{
  return v << n | v >> (64 - n);
}

static uint64_t finish(uint64_t v)
{
  v = (v ^ v >> 33) * 0xFF51AFD7ED558CCDull;
  v = (v ^ v >> 33) * 0xC4CEB9FE1A85EC53ull;
  return v ^ v >> 33;
}

/* MurmurHash3, with the length of each part after it. */
void mime_glsl_key_add(MimeGlslKey *key, const void *data, size_t size)
{
  const uint64_t m = 0x87C37B91114253D5ull, n = 0x4CF5AD432745937Full;
  const uint8_t *at = data;
  uint64_t a = key->hash[0], b = key->hash[1];

  for (size_t left = size; left;) {
    uint64_t k[2] = {};
    size_t part = left < sizeof(k) ? left : sizeof(k);
    memcpy(k, at, part);
    at += part;
    left -= part;

    a ^= rotate(k[0] * m, 31) * n;
    a = (rotate(a, 27) + b) * 5 + 0x52DCE729;
    b ^= rotate(k[1] * n, 33) * m;
    b = (rotate(b, 31) + a) * 5 + 0x38495AB5;
  }

  a ^= size;
  b ^= size;
  a += b;
  b += a;
  a = finish(a);
  b = finish(b);
  a += b;
  b += a;
  *key = (MimeGlslKey){{a, b}};
}

static bool same(const MimeGlslKey *a, const MimeGlslKey *b)
{
  return a->hash[0] == b->hash[0] && a->hash[1] == b->hash[1];
}

static Slot *find(const MimeGlslKey *key)
{
  if (!g_capacity)
    return nullptr;
  size_t i = key->hash[0] & (g_capacity - 1);
  while (g_slots[i].bytes && !same(&g_slots[i].key, key))
    i = (i + 1) & (g_capacity - 1);
  return &g_slots[i];
}

static void remember(const MimeGlslKey *key, uint64_t offset, uint32_t bytes)
{
  if (g_count * 2 >= g_capacity) {
    size_t old_capacity = g_capacity;
    Slot *old = g_slots;
    size_t capacity = old_capacity ? old_capacity * 2 : 1024;
    Slot *slots = calloc(capacity, sizeof(*slots));
    if (!slots)
      return;
    g_slots = slots;
    g_capacity = capacity;
    for (size_t i = 0; i < old_capacity; i++)
      if (old[i].bytes)
        *find(&old[i].key) = old[i];
    free(old);
  }

  Slot *slot = find(key);
  g_count += !slot->bytes;
  *slot = (Slot){*key, offset, bytes};
}

static void forget(void)
{
  memset(g_slots, 0, g_capacity * sizeof(*g_slots));
  g_count = 0;
  g_size = 0;
}

static bool read_at(void *to, size_t size, uint64_t offset)
{
  ssize_t n;
  do {
    n = pread(g_file, to, size, (off_t)offset);
  } while (n < 0 && errno == EINTR);
  return n == (ssize_t)size;
}

static void open_cache(void)
{
  uint8_t id[MIME_BUILD_ID_MAX];
  size_t length = mime_build_id(id);
  const MimePaths *paths = mime_daemon_paths();
  char path[MIME_PATH_MAX];
  if (!length || !paths || !paths->cache[0] ||
      snprintf(path, sizeof(path), "%s/glsl.cache", paths->cache) >=
        (int)sizeof(path))
    return;
  mime_glsl_key_add(&g_build, id, length);

  g_file = open(path, O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
  struct stat st;
  if (g_file < 0 || fstat(g_file, &st))
    return;

  uint64_t end = (uint64_t)st.st_size;
  Record r;
  while (g_size + sizeof(r) <= end && read_at(&r, sizeof(r), g_size) &&
         r.magic == CACHE_MAGIC && r.bytes >= sizeof(Body) &&
         r.bytes <= CACHE_MAX_RECORD && g_size + sizeof(r) + r.bytes <= end) {
    remember(&r.key, g_size, r.bytes);
    g_size += sizeof(r) + r.bytes;
  }
  /* A record cut short would hide those after it. */
  if (g_size < end && ftruncate(g_file, (off_t)g_size))
    forget();
}

MimeGlslKey mime_glsl_key(void)
{
  pthread_once(&g_once, open_cache);
  return g_build;
}

static bool take_parts(MimeShaderResult *out, const uint8_t *data,
                       uint32_t bytes)
{
  const Body *body = (const Body *)data;
  void *parts[CACHE_PARTS] = {};
  uint64_t at = sizeof(*body);
  bool ok = true;

  for (int i = 0; ok && i < CACHE_PARTS; i++) {
    uint32_t size = body->size[i];
    ok = at + size <= bytes;
    if (!ok || !size)
      continue;
    parts[i] = malloc(size);
    ok = parts[i] != nullptr;
    if (ok)
      memcpy(parts[i], data + at, size);
    at += size;
  }

  int i = 0;
  *out = (MimeShaderResult){
    .ok = true,
    .draw_parameters = body->draw_parameters,
    .draw_location = body->draw_location
  };
  memcpy(out->entry, body->entry, sizeof(out->entry));
  for (int s = 0; s < MIME_GPU_STAGES; s++, i++) {
    out->spirv[s] = parts[i];
    out->spirv_words[s] = body->size[i] / sizeof(uint32_t);
  }
  for (int x = 0; x < MIME_SHADER_EXTRAS; x++, i++) {
    out->spirv_extra[x] = parts[i];
    out->extra_words[x] = body->size[i] / sizeof(uint32_t);
  }
  out->bindings = parts[i];
  out->binding_count = body->size[i++] / sizeof(MimeShaderBinding);
  out->info = parts[i];
  out->info_size = body->size[i];

  ok = ok && out->info_size >= sizeof(MimeGpuProgramInfo);
  if (!ok)
    mime_shader_free(out);
  return ok;
}

bool mime_glsl_cache_get(const MimeGlslKey *key, MimeShaderResult *out)
{
  pthread_mutex_lock(&g_lock);
  Slot *found = find(key);
  Slot slot = found ? *found : (Slot){};
  pthread_mutex_unlock(&g_lock);
  if (!slot.bytes)
    return false;

  /* The file may have started over since. */
  uint8_t *data = malloc(sizeof(Record) + slot.bytes);
  Record *r = (Record *)data;
  bool ok = data && read_at(data, sizeof(*r) + slot.bytes, slot.offset) &&
    r->magic == CACHE_MAGIC && r->bytes == slot.bytes && same(&r->key, key);
  if (ok) {
    MimeGlslKey sum = {};
    mime_glsl_key_add(&sum, r + 1, r->bytes);
    ok = same(&sum, &r->sum) &&
      take_parts(out, (const uint8_t *)(r + 1), r->bytes);
  }
  free(data);
  return ok;
}

void mime_glsl_cache_put(const MimeGlslKey *key, const MimeShaderResult *r)
{
  if (g_file < 0)
    return;

  Body body = {.draw_parameters = r->draw_parameters,
               .draw_location = r->draw_location};
  memcpy(body.entry, r->entry, sizeof(body.entry));
  const void *parts[CACHE_PARTS];
  size_t sizes[CACHE_PARTS];
  int count = 0;
  for (int s = 0; s < MIME_GPU_STAGES; s++) {
    parts[count] = r->spirv[s];
    sizes[count++] = r->spirv_words[s] * sizeof(uint32_t);
  }
  for (int x = 0; x < MIME_SHADER_EXTRAS; x++) {
    parts[count] = r->spirv_extra[x];
    sizes[count++] = r->extra_words[x] * sizeof(uint32_t);
  }
  parts[count] = r->bindings;
  sizes[count++] = r->binding_count * sizeof(MimeShaderBinding);
  parts[count] = r->info;
  sizes[count++] = r->info_size;

  size_t bytes = sizeof(body);
  for (int i = 0; i < CACHE_PARTS; i++) {
    if (sizes[i] > CACHE_MAX_RECORD - bytes)
      return;
    body.size[i] = (uint32_t)sizes[i];
    bytes += sizes[i];
  }
  uint8_t *data = malloc(sizeof(Record) + bytes);
  if (!data)
    return;

  Record *record = (Record *)data;
  uint8_t *at = data + sizeof(*record);
  memcpy(at, &body, sizeof(body));
  at += sizeof(body);
  for (int i = 0; i < CACHE_PARTS; i++) {
    if (sizes[i])
      memcpy(at, parts[i], sizes[i]);
    at += sizes[i];
  }
  *record = (Record){CACHE_MAGIC, (uint32_t)bytes, *key, {}};
  mime_glsl_key_add(&record->sum, record + 1, bytes);

  size_t total = sizeof(*record) + bytes;
  pthread_mutex_lock(&g_lock);
  Slot *slot = find(key);
  if (!slot || !slot->bytes) {
    if (g_size + total > CACHE_MAX_FILE && !ftruncate(g_file, 0))
      forget();
    ssize_t n;
    do {
      n = write(g_file, data, total);
    } while (n < 0 && errno == EINTR);
    /* Another machine may have written to the file too. */
    off_t end = lseek(g_file, 0, SEEK_CUR);
    if (n == (ssize_t)total && end >= n) {
      remember(key, (uint64_t)(end - n), (uint32_t)bytes);
      g_size = (uint64_t)end;
    }
  }
  pthread_mutex_unlock(&g_lock);
  free(data);
}
