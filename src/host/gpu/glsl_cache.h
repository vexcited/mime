#ifndef MIME_HOST_GPU_GLSL_CACHE_H
#define MIME_HOST_GPU_GLSL_CACHE_H

#include "shader.h"

typedef struct MimeGlslKey {
  uint64_t hash[2];
} MimeGlslKey;

/* Starts a key, which every text the translation reads must be added to. */
MimeGlslKey mime_glsl_key(void);
void mime_glsl_key_add(MimeGlslKey *key, const void *data, size_t size);

/* Programs are kept on disk between runs of the same build. */
bool mime_glsl_cache_get(const MimeGlslKey *key, MimeShaderResult *out);
void mime_glsl_cache_put(const MimeGlslKey *key, const MimeShaderResult *r);

#endif
