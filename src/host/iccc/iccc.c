#include "icc.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void *host_alloc(void *ctx, size_t size) {
  (void)ctx;
  return malloc(size);
}

static void host_free(void *ctx, void *ptr) {
  (void)ctx;
  free(ptr);
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <output-file>\n", argv[0]);
    return 1;
  }

  const char *out_path = argv[1];
  const char *slash = strrchr(out_path, '/');

  if (slash) {
    size_t len = (size_t)(slash - out_path);
    char *dir = malloc(len + 1);

    if (!dir) {
      return 1;
    }

    memcpy(dir, out_path, len);
    dir[len] = 0;

    if (mkdir(dir, 0755) && errno != EEXIST) {
      fprintf(stderr, "mkdir %s: %s\n", dir, strerror(errno));
      free(dir);
      return 1;
    }

    free(dir);
  }

  MimeAllocator alloc = {
    .alloc = host_alloc,
    .free = host_free,
    .ctx = nullptr,
  };

  uint32_t size = 0;
  uint8_t *profile = icc_build_srgb(&alloc, &size);

  if (!profile || !size || !icc_valid(profile, size)) {
    fprintf(stderr, "failed to build valid sRGB profile\n");
    free(profile);
    return 1;
  }

  FILE *f = fopen(out_path, "wb");

  if (!f) {
    fprintf(stderr, "fopen %s: %s\n", out_path, strerror(errno));
    free(profile);
    return 1;
  }

  bool ok = fwrite(profile, 1, size, f) == size && fclose(f) == 0;
  free(profile);

  if (!ok) {
    fprintf(stderr, "write %s failed\n", out_path);
    return 1;
  }

  return 0;
}
