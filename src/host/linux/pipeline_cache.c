#include "pipeline_cache.h"

#include "../gpu/glsl_cache.h"
#include "../mime_host.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define CACHE_MAX_FILE (64ull << 20)
#define CACHE_PAUSE 3
#define CACHE_REST 20

static MvkConnection *g_vk;
static VkPipelineCache g_cache;
static char g_path[MIME_PATH_MAX];
static size_t g_saved;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_work = PTHREAD_COND_INITIALIZER;
static uint64_t g_builds;
static bool g_saves;

static bool transfer(int fd, uint8_t *data, size_t size, bool out)
{
  while (size) {
    ssize_t n = out ? write(fd, data, size) : read(fd, data, size);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return false;
    data += n;
    size -= (size_t)n;
  }
  return true;
}

/* The file is a hash of the data, then the data. */
static uint8_t *load(size_t *size)
{
  int fd = open(g_path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return nullptr;

  struct stat st;
  MimeGlslKey key = {}, sum;
  uint8_t *data = nullptr;
  if (!fstat(fd, &st) && (uint64_t)st.st_size > sizeof(sum) &&
      (uint64_t)st.st_size <= CACHE_MAX_FILE) {
    *size = (size_t)st.st_size - sizeof(sum);
    data = malloc(*size);
    bool ok = data && transfer(fd, (uint8_t *)&sum, sizeof(sum), false) &&
      transfer(fd, data, *size, false);
    if (ok)
      mime_glsl_key_add(&key, data, *size);
    if (!ok || key.hash[0] != sum.hash[0] || key.hash[1] != sum.hash[1]) {
      free(data);
      data = nullptr;
    }
  }
  close(fd);
  return data;
}

static void save(void)
{
  size_t size = 0;
  if (g_vk->fn.vkGetPipelineCacheData(g_vk->device, g_cache, &size,
                                      nullptr) != VK_SUCCESS ||
      size == g_saved || size + sizeof(MimeGlslKey) > CACHE_MAX_FILE)
    return;
  uint8_t *data = malloc(size);
  if (!data)
    return;

  char path[sizeof(g_path) + 8];
  int fd = -1;
  if (g_vk->fn.vkGetPipelineCacheData(g_vk->device, g_cache, &size,
                                      data) == VK_SUCCESS) {
    snprintf(path, sizeof(path), "%s.XXXXXX", g_path);
    fd = mkstemp(path);
  }
  if (fd >= 0) {
    MimeGlslKey sum = {};
    mime_glsl_key_add(&sum, data, size);
    bool ok = transfer(fd, (uint8_t *)&sum, sizeof(sum), true) &&
      transfer(fd, data, size, true);
    if (close(fd) || !ok || rename(path, g_path))
      unlink(path);
    else
      g_saved = size;
  }
  free(data);
}

static void *saver_main(void *arg)
{
  mime_set_thread_name("mime-gpu-cache");
  uint64_t seen = 0;
  pthread_mutex_lock(&g_lock);
  for (;;) {
    while (g_builds == seen)
      pthread_cond_wait(&g_work, &g_lock);
    while (g_builds != seen) {
      seen = g_builds;
      pthread_mutex_unlock(&g_lock);
      sleep(CACHE_PAUSE);
      pthread_mutex_lock(&g_lock);
    }
    pthread_mutex_unlock(&g_lock);
    save();
    sleep(CACHE_REST);
    pthread_mutex_lock(&g_lock);
  }
  return nullptr;
}

VkPipelineCache pipeline_cache_open(MvkConnection *vk,
                                    const VkPhysicalDeviceProperties *props)
{
  const MimePaths *paths = mime_daemon_paths();
  VkPipelineCacheCreateInfo info = {
    VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO
  };
  uint8_t *data = nullptr;
  if (paths && paths->cache[0] &&
      snprintf(g_path, sizeof(g_path), "%s/gl_%04x_%04x.cache", paths->cache,
               props->vendorID, props->deviceID) < (int)sizeof(g_path))
    data = load(&info.initialDataSize);
  else
    g_path[0] = 0;
  info.pInitialData = data;
  g_saved = info.initialDataSize;

  if (vk->fn.vkCreatePipelineCache(vk->device, &info, nullptr, &g_cache) !=
      VK_SUCCESS)
    g_cache = VK_NULL_HANDLE;
  free(data);
  g_vk = vk;

  pthread_t t;
  if (g_cache && g_path[0] && !pthread_create(&t, nullptr, saver_main,
                                              nullptr)) {
    pthread_detach(t);
    g_saves = true;
  }
  return g_cache;
}

void pipeline_cache_built(void)
{
  if (!g_saves)
    return;
  pthread_mutex_lock(&g_lock);
  g_builds++;
  pthread_cond_signal(&g_work);
  pthread_mutex_unlock(&g_lock);
}
