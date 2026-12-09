#ifndef MIME_MSRPC_ENGINE_H
#define MIME_MSRPC_ENGINE_H

#include <mime/ddk.h>

/* the engine's routines stay inside the module: only the definition file exports. */
#undef DECLSPEC_EXPORT
#define DECLSPEC_EXPORT

#include "../rpcrt4/ndr.h"

void *NdrpPoolAllocate(SIZE_T size);
void NdrpPoolFree(void *memory);

/* the engine keeps its queues and tables on the process heap in user mode, on pool here. */
#define GetProcessHeap() nullptr
#define HeapAlloc(heap, flags, size) NdrpPoolAllocate(size)
#define HeapFree(heap, flags, memory) NdrpPoolFree(memory)

#endif
