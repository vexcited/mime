#ifndef MIME_HOST_GENUINE_H
#define MIME_HOST_GENUINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct MimePaths MimePaths;

typedef struct GenuineEntry {
    char path[128]; /* below \Windows, forward slashes, e.g. System32/wow64.dll. */
    char name[64];  /* the leaf, for the symbol server and the messages. */
    char sha256[65];
    char key[40]; /* time-date stamp and size-of-image, the symbol server key. empty for a file of the image. */
    uint8_t server; /* the symbol server the key is on, see genuine.c. */
    bool required;
    bool image;     /* The image can supply this file if the symbol server cannot. */
    uint8_t sha1[20];
    uint64_t size;
} GenuineEntry;

typedef struct GenuineImageItem {
    const char *dir;
    const char *sha256;
    const char *name;
    uint8_t sha1[20];
    uint64_t size;
} GenuineImageItem;

/* genuine.c. */
extern GenuineEntry g_genuine[];
extern uint32_t g_genuine_count;
extern char g_genuine_build[32];
extern char g_genuine_dir[];
bool genuine_missing(uint32_t index);
bool genuine_hash_is(const uint8_t *bytes, size_t length, const char *want_hex);
bool genuine_hash_file_is(const char *path, const char *want_hex);
bool genuine_write_atomic(const char *path, const uint8_t *bytes, size_t length, char *detail, size_t detail_size);
bool genuine_make_parents(const char *path);
void genuine_remove_tree(const char *path);

bool genuine_from_image(const char *url, const GenuineImageItem *catalogs,
                         uint32_t count, char *detail, size_t detail_size);

bool genuine_ensure_image_files(const MimePaths *paths, const char *image_url,
                                bool verify, char *detail, size_t detail_size);

#endif
