#include "cli_ui.h"
#include "genuine.h"
#include "mime_host.h"

#include "../guest/lib/wim/wim.h"

#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define PARALLEL_CHUNKS 4
#define ATTEMPTS 4
#define USER_AGENT "Microsoft-Delivery-Optimization/10.0"

/* the errors of a read, beside the reader's own. */
enum { READ_NETWORK = 1, READ_STATUS, READ_DISK };

typedef struct Chunk {
    const char *name;
    int solid;
    uint32_t index;
    uint64_t offset, stored; /* in the image. */
    uint64_t have;           /* bytes in its part file. */
} Chunk;

typedef struct Image {
  const char *url;
  const char *chunk_dir;
  CURL *curl;
  uint64_t total;
  long status;
  char *detail;
  size_t detail_size;
  Chunk *chunks;
  uint32_t chunk_count;
  uint64_t bytes, expect;
  MimeProgress prog;
} Image;

typedef struct Sink {
    uint8_t *buffer;
    size_t length, capacity;
    CURL *curl;
    bool refused;
} Sink;

static void chunk_path(const Image *image, const Chunk *c, bool part, char *out, size_t size)
{
    snprintf(out, size, "%s/%llu.%s", image->chunk_dir, (unsigned long long)c->offset, part ? "part" : "chunk");
}

/* ------------------------------------------------------------------ ranges */

/* the size after the slash of "Content-Range: bytes 5-9/1000". */
static size_t on_header(char *text, size_t size, size_t count, void *context)
{
    Image *image = context;
    size_t length = size * count;
    if (length > 14 && !strncasecmp(text, "content-range:", 14)) {
        const char *slash = memchr(text, '/', length);
        if (slash)
            image->total = strtoull(slash + 1, nullptr, 10);
    }
    return length;
}

/* a server that does not answer with the range would send the whole image. */
static bool partial(CURL *curl)
{
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    return status == 206;
}

static size_t on_range(char *ptr, size_t size, size_t count, void *context)
{
    Sink *sink = context;
    size_t add = size * count;
    if (!partial(sink->curl) || add > sink->capacity - sink->length) {
        sink->refused = true;
        return 0;
    }
    memcpy(sink->buffer + sink->length, ptr, add);
    sink->length += add;
    return add;
}

static void common_options(CURL *c, const char *url)
{
    curl_easy_setopt(c, CURLOPT_URL, url);
    /* the address is microsoft's own and answers itself: no redirect leads elsewhere. */
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
}

static int read_network(Image *image, uint64_t offset, size_t length, void *buffer)
{
    char range[64];
    snprintf(range, sizeof(range), "%llu-%llu", (unsigned long long)offset, (unsigned long long)(offset + length - 1));
    for (int attempt = 0; attempt < ATTEMPTS; attempt++) {
        Sink sink = {buffer, 0, length, image->curl, false};
        curl_easy_setopt(image->curl, CURLOPT_RANGE, range);
        curl_easy_setopt(image->curl, CURLOPT_WRITEFUNCTION, on_range);
        curl_easy_setopt(image->curl, CURLOPT_WRITEDATA, &sink);
        CURLcode result = curl_easy_perform(image->curl);
        curl_easy_getinfo(image->curl, CURLINFO_RESPONSE_CODE, &image->status);
        if (result == CURLE_OK && sink.length == length && image->status == 206)
            return 0;
        if (image->status && image->status != 206) {
            snprintf(image->detail, image->detail_size, "the server of the Windows image answered %ld to a request for "
                     "a part of %s", image->status, image->url);
            return READ_STATUS;
        }
        if (attempt + 1 < ATTEMPTS)
            sleep((unsigned)attempt + 1);
        else
            snprintf(image->detail, image->detail_size, "cannot read the Windows image from Microsoft: %s. Check the "
                     "connection and try again", curl_easy_strerror(result));
    }
    return READ_NETWORK;
}

/* a range inside a chunk that came down is read from its file, the rest from the server. */
static int io_read(void *context, uint64_t offset, size_t length, void *buffer)
{
    Image *image = context;
    for (uint32_t i = 0; i < image->chunk_count; i++) {
        const Chunk *c = &image->chunks[i];
        if (offset < c->offset || offset + length > c->offset + c->stored)
            continue;
        char path[MIME_PATH_MAX];
        chunk_path(image, c, false, path, sizeof(path));
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        ssize_t got = fd >= 0 ? pread(fd, buffer, length, (off_t)(offset - c->offset)) : -1;
        if (fd >= 0)
            close(fd);
        if (got == (ssize_t)length)
            return 0;
        snprintf(image->detail, image->detail_size, "cannot read %s: %s", path, got < 0 ? strerror(errno) : "short");
        return READ_DISK;
    }
    return read_network(image, offset, length, buffer);
}

static uint64_t io_total(void *context)
{
    return ((Image *)context)->total;
}

static void *io_alloc(void *context, size_t size)
{
    return malloc(size ? size : 1);
}

static void io_free(void *context, void *block)
{
    free(block);
}

/* ------------------------------------------------------------------ the chunks */

typedef struct Transfer {
  Image *image;
  Chunk *chunk;
  FILE *file;
  CURL *curl;
  bool refused;
} Transfer;

static size_t on_chunk(char *ptr, size_t size, size_t count, void *context)
{
  Transfer *t = context;
  size_t add = size * count;

  if (!partial(t->curl) || add > t->chunk->stored - t->chunk->have ||
      fwrite(ptr, 1, add, t->file) != add) {
    t->refused = true;
    return 0;
  }

  t->chunk->have += add;
  t->image->bytes += add;
  t->image->prog.item = t->chunk->name;
  mime_progress_update(&t->image->prog, t->image->bytes, t->image->bytes);
  return add;
}

static bool start_chunk(CURLM *multi, Transfer *t, Image *image, Chunk *chunk)
{
    char path[MIME_PATH_MAX];
    chunk_path(image, chunk, true, path, sizeof(path));
    *t = (Transfer){image, chunk, fopen(path, "ab"), nullptr, false};
    if (t->file)
        t->curl = curl_easy_init();
    if (!t->curl) {
        if (t->file)
            fclose(t->file);
        t->file = nullptr;
        return false;
    }
    /* a part file from a run that was cut short goes on where it stopped. */
    char range[64];
    snprintf(range, sizeof(range), "%llu-%llu", (unsigned long long)(chunk->offset + chunk->have),
             (unsigned long long)(chunk->offset + chunk->stored - 1));
    common_options(t->curl, image->url);
    curl_easy_setopt(t->curl, CURLOPT_RANGE, range);
    curl_easy_setopt(t->curl, CURLOPT_WRITEFUNCTION, on_chunk);
    curl_easy_setopt(t->curl, CURLOPT_WRITEDATA, t);
    curl_easy_setopt(t->curl, CURLOPT_PRIVATE, t);
    if (curl_multi_add_handle(multi, t->curl) != CURLM_OK) {
      curl_easy_cleanup(t->curl);
      fclose(t->file);
      t->curl = nullptr;
      t->file = nullptr;
      return false;
    }
    image->prog.item = chunk->name;
    mime_progress_update(&image->prog, image->bytes, image->bytes);
    return true;
}

/* ends a transfer, and makes its part file the chunk's file once it is whole. */
static bool end_chunk(CURLM *multi, Transfer *t)
{
    curl_multi_remove_handle(multi, t->curl);
    curl_easy_cleanup(t->curl);
    bool flushed = fflush(t->file) == 0 && fsync(fileno(t->file)) == 0;
    fclose(t->file);
    t->curl = nullptr;
    t->file = nullptr;
    if (!flushed || t->chunk->have != t->chunk->stored)
        return false;
    char part[MIME_PATH_MAX], path[MIME_PATH_MAX];
    chunk_path(t->image, t->chunk, true, part, sizeof(part));
    chunk_path(t->image, t->chunk, false, path, sizeof(path));
    return rename(part, path) == 0;
}

static bool fetch_chunks(Image *image)
{
    CURLM *multi = curl_multi_init();
    if (!multi) {
        snprintf(image->detail, image->detail_size, "cannot start a download");
        return false;
    }
    Transfer slots[PARALLEL_CHUNKS] = {};
    uint32_t next = 0;
    int attempts[PARALLEL_CHUNKS] = {};
    bool ok = true;
    for (;;) {
        for (int k = 0; k < PARALLEL_CHUNKS && ok; k++) {
            if (slots[k].curl)
                continue;
            while (next < image->chunk_count && image->chunks[next].have == image->chunks[next].stored)
                next++;
            if (next == image->chunk_count)
                break;
            attempts[k] = 0;
            if (!start_chunk(multi, &slots[k], image, &image->chunks[next++])) {
                snprintf(image->detail, image->detail_size, "cannot start a download into %s: %s",
                         image->chunk_dir, strerror(errno));
                ok = false;
            }
        }
        int running = 0;
        if (curl_multi_perform(multi, &running) != CURLM_OK) {
          snprintf(image->detail, image->detail_size,
                   "Could not process image downloads.");
          ok = false;
        }
        bool refill = false;
        CURLMsg *message;
        int left;
        while ((message = curl_multi_info_read(multi, &left))) {
            if (message->msg != CURLMSG_DONE)
                continue;
            Transfer *t = nullptr;
            curl_easy_getinfo(message->easy_handle, CURLINFO_PRIVATE, (char **)&t);
            CURLcode result = message->data.result;
            long status = 0;
            curl_easy_getinfo(t->curl, CURLINFO_RESPONSE_CODE, &status);
            Chunk *chunk = t->chunk;
            int k = (int)(t - slots);
            bool whole = end_chunk(multi, t);
            refill = true;
            if (!ok || whole)
                continue;
            if (status && status != 206) {
                snprintf(image->detail, image->detail_size, "the server of the Windows image answered %ld to a request "
                         "for a part of %s", status, image->url);
                ok = false;
            } else if (++attempts[k] == ATTEMPTS || !start_chunk(multi, t, image, chunk)) {
                snprintf(image->detail, image->detail_size, "cannot download the Windows image from Microsoft: %s. "
                         "Check the connection and try again", curl_easy_strerror(result));
                ok = false;
            }
        }
        bool busy = false;
        for (int k = 0; k < PARALLEL_CHUNKS; k++)
            busy |= slots[k].curl != nullptr;
        if (!ok) {
            /* the bytes that came stay in their part files for the next run. */
            for (int k = 0; k < PARALLEL_CHUNKS; k++)
                if (slots[k].curl)
                    end_chunk(multi, &slots[k]);
            break;
        }
        if (!busy && next == image->chunk_count)
            break;
        if (refill)
            continue;
        curl_multi_poll(multi, nullptr, 0, 100, nullptr);
        mime_progress_update(&image->prog, image->bytes, image->bytes);
    }
    curl_multi_cleanup(multi);
    return ok;
}

/* ------------------------------------------------------------------ the files */

static int compare_chunks(const void *a, const void *b)
{
    const Chunk *x = a, *y = b;
    return x->offset < y->offset ? -1 : x->offset > y->offset;
}

static void add_chunk(Image *image, const MimeWim *wim, int solid,
                      uint32_t index, const char *name)
{
    for (uint32_t i = 0; i < image->chunk_count; i++)
        if (image->chunks[i].solid == solid && image->chunks[i].index == index)
            return;
    Chunk *c = &image->chunks[image->chunk_count++];
    *c = (Chunk){.name = name, .solid = solid, .index = index};
    mime_wim_chunk_range(wim, solid, index, &c->offset, &c->stored);
}

/* what is on the disk already, a whole chunk or a part of one. */
static void count_cached(Image *image)
{
    for (uint32_t i = 0; i < image->chunk_count; i++) {
        Chunk *c = &image->chunks[i];
        char path[MIME_PATH_MAX];
        struct stat st;
        chunk_path(image, c, false, path, sizeof(path));
        if (stat(path, &st) == 0 && (uint64_t)st.st_size == c->stored) {
            c->have = c->stored;
            continue;
        }
        unlink(path);
        char part[MIME_PATH_MAX];
        chunk_path(image, c, true, part, sizeof(part));
        if (stat(part, &st) != 0 || (uint64_t)st.st_size > c->stored)
            unlink(part);
        else if ((uint64_t)st.st_size < c->stored)
            c->have = (uint64_t)st.st_size;
        else if (rename(part, path) == 0)
            /* the run that fetched it was stopped before it could say so. */
            c->have = c->stored;
    }
}

static void forget_chunks(Image *image, const MimeWim *wim, const MimeWimStream *stream)
{
    uint32_t first, last;
    mime_wim_chunks(wim, stream, &first, &last);
    for (uint32_t i = 0; i < image->chunk_count; i++) {
        Chunk *c = &image->chunks[i];
        if (c->solid != stream->solid || c->index < first || c->index > last)
            continue;
        char path[MIME_PATH_MAX];
        chunk_path(image, c, false, path, sizeof(path));
        unlink(path);
    }
}

static const char *wim_error(int error)
{
    switch (error) {
    case MIME_WIM_BAD_FORMAT:
        return "is not a Windows image Mime can read";
    case MIME_WIM_UNSUPPORTED:
        return "is stored in a way Mime cannot read";
    case MIME_WIM_NO_MEMORY:
        return "needs more memory than there is";
    default:
        return "holds damaged data";
    }
}

typedef struct StreamOrder {
    uint32_t pos;
    int solid;
    uint64_t offset;
} StreamOrder;

static int compare_stream_order(const void *a, const void *b)
{
    const StreamOrder *x = a, *y = b;
    if (x->solid != y->solid)
        return x->solid < y->solid ? -1 : 1;
    return x->offset < y->offset ? -1 : x->offset > y->offset ? 1 : 0;
}

static bool fetch_items(const char *url, const char *chunk_dir,
                        const GenuineImageItem *items, uint32_t count,
                        char *detail, size_t detail_size)
{
    if (!count)
        return true;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    Image image = {.url = url, .chunk_dir = chunk_dir, .detail = detail, .detail_size = detail_size};
    MimeWimStream *streams = calloc(count, sizeof(*streams));
    StreamOrder *order = calloc(count, sizeof(*order));
    MimeWim *wim = calloc(1, sizeof(*wim));
    image.curl = curl_easy_init();
    bool ok = false, opened = false;
    uint8_t *bytes = nullptr;
    if (!streams || !order || !wim || !image.curl) {
        snprintf(detail, detail_size, "cannot start a download");
        goto done;
    }
    common_options(image.curl, url);
    curl_easy_setopt(image.curl, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(image.curl, CURLOPT_HEADERDATA, &image);
    for (uint32_t k = 0; k < count; k++) {
        memcpy(streams[k].sha1, items[k].sha1, 20);
        streams[k].size = items[k].size;
    }
    MimeSpinner inspect = {};
    mime_spinner_start(&inspect, "Inspecting Windows image...");
    MimeWimIo io = {&image, io_read, io_total, io_alloc, io_free};
    int error = mime_wim_open(wim, &io, streams, count);
    mime_spinner_clear(&inspect);
    opened = true;
    if (error) {
        if (error < 0)
            snprintf(detail, detail_size, "the file at %s %s", url, wim_error(error));
        goto done;
    }
    size_t room = 0;
    for (uint32_t k = 0; k < count; k++) {
        if (!streams[k].found) {
            snprintf(detail, detail_size, "the Windows image at %s does not have %s, a file of Windows build %s", url,
                     items[k].name, g_genuine_build);
            goto done;
        }
        uint32_t first, last;
        mime_wim_chunks(wim, &streams[k], &first, &last);
        room += last - first + 1;
        order[k] = (StreamOrder){k, streams[k].solid, streams[k].offset};
    }
    image.chunks = calloc(room ? room : 1, sizeof(Chunk));
    if (!image.chunks) {
        snprintf(detail, detail_size, "cannot start a download");
        goto done;
    }
    for (uint32_t k = 0; k < count; k++) {
        uint32_t first, last;
        mime_wim_chunks(wim, &streams[k], &first, &last);
        for (uint32_t c = first; c <= last; c++)
            add_chunk(&image, wim, streams[k].solid, c, items[k].name);
    }
    qsort(image.chunks, image.chunk_count, sizeof(Chunk), compare_chunks);
    qsort(order, count, sizeof(StreamOrder), compare_stream_order);
    if (!mime_mkdir_p(chunk_dir, 0755)) {
        snprintf(detail, detail_size, "cannot make %s: %s", chunk_dir, strerror(errno));
        goto done;
    }
    count_cached(&image);
    for (uint32_t i = 0; i < image.chunk_count; i++)
        image.expect += image.chunks[i].stored - image.chunks[i].have;
    if (image.expect) {
      mime_progress_begin(&image.prog, "Downloading image data", image.expect,
                          "", true);

      if (!fetch_chunks(&image)) {
        mime_progress_clear(&image.prog);
        goto done;
      }

      char size_text[32], dur_text[32];
      uint64_t elapsed_ms = (mime_now_ns() - image.prog.start_ns) / 1000000ull;
      mime_ui_format_bytes(image.expect, size_text, sizeof(size_text));
      mime_ui_format_duration(elapsed_ms, dur_text, sizeof(dur_text));
      mime_progress_done(&image.prog, "Downloaded %s of image data in %s.",
                         size_text, dur_text);
    }

    MimeProgress unpack = {};
    const char *unit = count == 1 ? "file" : "files";
    mime_progress_begin(&unpack, "Extracting Windows files", count, unit,
                        false);

    for (uint32_t done_files = 0, k = 0; k < count; k++) {
      uint32_t pos = order[k].pos;
      const GenuineImageItem *item = &items[pos];
      unpack.item = item->name;
      mime_progress_update(&unpack, done_files, 0);
      bytes = malloc(item->size ? item->size : 1);

      if (!bytes) {
        mime_progress_clear(&unpack);
        snprintf(detail, detail_size, "Not enough memory to extract %s.",
                 item->name);
        goto done;
      }

      error = mime_wim_read(wim, &streams[pos], bytes);

      if (error > 0) {
        mime_progress_clear(&unpack);
        goto done;
      }

      if (error < 0 || !genuine_hash_is(bytes, item->size, item->sha256)) {
        mime_progress_clear(&unpack);
        snprintf(detail, detail_size, "Invalid image data for %s.", item->name);
        forget_chunks(&image, wim, &streams[pos]);
        goto done;
      }

      char path[MIME_PATH_MAX];
      snprintf(path, sizeof(path), "%s/%s", item->dir, item->name);
      if (!genuine_write_atomic(path, bytes, item->size, detail, detail_size)) {
        mime_progress_clear(&unpack);
        goto done;
      }

      free(bytes);
      bytes = nullptr;
      done_files++;
    }

    mime_progress_update(&unpack, count, 0);
    mime_progress_done(&unpack, "Extracted %u %s.", count, unit);
    ok = true;
    genuine_remove_tree(chunk_dir);
done:
    free(bytes);
    if (opened)
        mime_wim_close(wim);
    if (image.curl)
        curl_easy_cleanup(image.curl);
    free(image.chunks);
    free(wim);
    free(order);
    free(streams);
    return ok;
}

/* A single image range can contain both system files and catalogs. */
bool genuine_from_image(const char *url, const GenuineImageItem *catalogs,
                         uint32_t count, char *detail, size_t detail_size)
{
  uint32_t want = count;
  for (uint32_t i = 0; i < g_genuine_count; i++)
    want += g_genuine[i].image && genuine_missing(i);

  if (!want)
    return true;
  if (!url || !url[0]) {
    snprintf(detail, detail_size, "The manifest has no Windows image URL.");
    return false;
  }

  GenuineImageItem *items = calloc(want, sizeof(*items));
  if (!items) {
    snprintf(detail, detail_size, "Cannot start image download.");
    return false;
  }

  uint32_t n = 0;
  for (uint32_t i = 0; i < g_genuine_count && n < want - count; i++) {
    const GenuineEntry *e = &g_genuine[i];
    if (!e->image || !genuine_missing(i))
      continue;
    items[n].dir = g_genuine_dir;
    items[n].name = e->path;
    items[n].sha256 = e->sha256;
    items[n].size = e->size;
    memcpy(items[n].sha1, e->sha1, sizeof(e->sha1));
    n++;
  }
  if (count)
    memcpy(items + n, catalogs, count * sizeof(*items));

  char chunk_dir[MIME_PATH_MAX];
  snprintf(chunk_dir, sizeof(chunk_dir), "%s/.chunks", g_genuine_dir);
  bool ok = fetch_items(url, chunk_dir, items, n + count, detail, detail_size);
  free(items);
  return ok;
}
