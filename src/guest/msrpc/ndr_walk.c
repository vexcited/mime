#include "engine.h"

/*
 * the walk of the engine and the end of a region are renamed here and the ones below take their names: the engine
 * keeps its queue of pointees, 3 KB, in the frame of the walk, follows a pointer at once for the first 64 of a
 * chain, about 1 KB of stack each, and sends the pointees that waited out first in, first out.
 */
#define NdrpWalkTop NdrpWalkTopInFrame
#define NdrpRegionLeave NdrpRegionLeaveInTurn
#include "../rpcrt4/ndr_walk.c"
#undef NdrpWalkTop
#undef NdrpRegionLeave

/* the count of pointers followed at once starts past the 64 the engine allows, so every embedded pointee waits. */
#define WALK_DEPTH_QUEUED 65

/*
 * the pointees that wait go out depth first, as rpcrt4 of Windows 26300 writes them: what a pointee queues follows
 * it at once, before the pointees that waited beside it. a kernel stack does not grow under a walk, and this way
 * the stack a walk takes depends on how deep the type nests, not on the data.
 */
static void queue_drain(NDRC *c)
{
    NDR_QUEUE *q = c->Q;
    if (q->Draining)
        return;
    q->Draining = TRUE;
    while (q->Head) {
        NDR_QITEM item = *q->Head;
        NDR_QITEM *rest = item.Next, *rest_tail = q->Tail;
        q->Head = q->Tail = nullptr;
        uchar *saved = c->M->Memory;
        c->M->Memory = item.Memory;
        pointee_walk(c, item.Slot, item.Pointer, item.Format, item.RefId);
        c->M->Memory = saved;
        if (!rest)
            continue;
        if (q->Tail)
            q->Tail->Next = rest;
        else
            q->Head = rest;
        q->Tail = rest_tail;
    }
    q->Draining = FALSE;
}

void NdrpRegionLeave(NDRC *c)
{
    if (--c->Q->Regions == 0)
        queue_drain(c);
}

/* the queue of a walk comes from pool. a nested walk uses the queue of the outer one, as in the engine. */
void NdrpWalkTop(PMIDL_STUB_MESSAGE m, NDR_PASS pass, uchar **memory, PFORMAT_STRING format, ULONG flags)
{
    NDR_QUEUE *existing = m->pPointerQueueState;
    if (existing) {
        NDRC c = {m, pass, existing};
        NdrpWalk(&c, memory, format, flags);
        return;
    }
    NDR_QUEUE *queue = NdrpPoolAllocate(sizeof(*queue));
    if (!queue)
        NDR_RAISE(RPC_S_OUT_OF_MEMORY);
    queue_init(queue, pass);
    queue->Depth = WALK_DEPTH_QUEUED;
    m->pPointerQueueState = queue;
    __try {
        NDRC c = {m, pass, queue};
        NdrpWalk(&c, memory, format, flags);
        queue_drain(&c);
    }
    __finally {
        m->pPointerQueueState = nullptr;
        queue_free(queue);
        NdrpPoolFree(queue);
    }
}
