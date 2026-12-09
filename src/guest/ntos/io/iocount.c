#include "../ntos.h"

/* a service that reached the file system counts as one operation; with bytes, its answer adds what it moved. */
void IopCountOperation(ULONG kind, BOOLEAN bytes)
{
    __atomic_add_fetch(&PsCurrentProcess()->IoCounts[kind], 1, __ATOMIC_RELAXED);
    PsCurrentThread()->IoCountKind = bytes ? (UCHAR)(kind + 1) : 0;
}

void IopCountProcessOperation(PEPROCESS process, ULONG kind)
{
    if (process)
        __atomic_add_fetch(&process->IoCounts[kind], 1, __ATOMIC_RELAXED);
}

/* the information of the answer, the low 32 bits for the other operations as windows adds them. */
void IopCountBytes(PEPROCESS process, UCHAR kind, NTSTATUS status, ULONG_PTR information)
{
    if (!kind || !process || status == STATUS_PENDING)
        return;
    ULONG64 bytes = information;
    if (kind == IO_COUNT_OTHER + 1) {
        if ((LONG_PTR)information < 0)
            return;
        bytes = (ULONG)information;
    }
    __atomic_add_fetch(&process->IoCounts[3 + kind - 1], (LONG64)bytes, __ATOMIC_RELAXED);
}

/* a request that answers later takes the kind of the service that made it. */
UCHAR IopTakeCountKind(void)
{
    PETHREAD t = PsCurrentThread();
    UCHAR kind = t->IoCountKind;
    t->IoCountKind = 0;
    return kind;
}

void IopCountDone(void)
{
    PsCurrentThread()->IoCountKind = 0;
}
