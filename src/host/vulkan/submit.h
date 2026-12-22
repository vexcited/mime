#ifndef MIME_MVK_SUBMIT_H
#define MIME_MVK_SUBMIT_H

#include "mvk_host.h"

typedef struct MvkSubmit {
  uint32_t op;
  uint32_t count;
  VkQueue queue;
  void *submits; /* VkSubmitInfo or VkSubmitInfo2, by the op. */
  VkFence fence;
} MvkSubmit;

/* Hands a submit to the driver, on any thread. */
void mvk_submit_run(MvkConnection *c, const MvkSubmit *submit);

/* The connection's thread alone calls these. */
/* Gives room for a submit another thread is to run, null to run it here. */
MvkSubmit *mvk_submit_room(MvkCall *call, MvkDecoder *d);
/* The ticket it has once it is sent. */
uint64_t mvk_submit_ticket(const MvkConnection *c);
void mvk_submit_send(MvkConnection *c);
/* Waits for a ticket and all before it, ~0 waits for every one. */
void mvk_submit_wait(MvkConnection *c, uint64_t ticket);
void mvk_submit_close(MvkConnection *c);

#endif
