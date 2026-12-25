#ifndef MIME_MVK_SPLIT_H
#define MIME_MVK_SPLIT_H

#include "mvk_host.h"

typedef struct MvkStreamStatus {
  bool open;
  bool in_rendering;
  bool bad_gfx;
  bool bad_comp;
  bool failed;
} MvkStreamStatus;

typedef struct MvkStreamState {
  MvkConnection *conn;
  VkCommandBuffer buffer;
  uint8_t *arena;
  size_t arena_size;
  MvkStreamStatus status;
} MvkStreamState;

typedef struct MvkStreamPart {
  const uint8_t *data;
  size_t size;
} MvkStreamPart;

typedef struct MvkStreamView {
  uint32_t count;
  MvkStreamPart parts[256];
} MvkStreamView;

typedef struct MvkBufferPool {
  VkCommandBuffer buffer;
  VkCommandPool pool;
  uint32_t id;
  bool secondary;
  MvkStreamStatus status;
  uint64_t submitted; /* the ticket of its last submit, see submit.h. */
  struct MvkPiece *pieces; /* what the host split its commands into. */
  size_t bytes, last_bytes; /* of its stream, and of the one before. */
  struct MvkRecorder *recorder; /* that had its last segment, */
  uint64_t turn;                /* and waited for one with this mail. */
  bool aside; /* a recorder has some of its commands. */
} MvkBufferPool;

void mvk_run_stream(MvkStreamState *st, const MvkStreamPart *part);
/* marks the calling thread as one that records beside the connection's. */
void mvk_recorder_thread(void);

/* The connection's thread alone calls these. */
bool mvk_split_active(const MvkConnection *c, const MvkBufferPool *entry);
bool mvk_split_begin(MvkConnection *c, MvkBufferPool *entry,
                     const VkCommandBufferBeginInfo *info);
/* Only a caller that is behind the guest gains from other threads. */
void mvk_split_segment(MvkConnection *c, MvkBufferPool *entry,
                       const MvkStreamView *view, volatile uint64_t *reader,
                       uint64_t serial, uint64_t flags, bool behind);
/* Records what is left of the pieces handed out so far. */
void mvk_split_settle(MvkConnection *c);
/* Does a part of that, false when there is nothing to do. */
bool mvk_split_help(MvkConnection *c);
/* The command buffer no longer executes its pieces. */
void mvk_split_release(MvkConnection *c, MvkBufferPool *entry);
/* Remembers what a pass has to tell of its attachments. */
void mvk_split_note(const MvkCall *call);
void mvk_split_close(MvkConnection *c);

#endif
