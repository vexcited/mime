#include "../ntos.h"

/*
 * what the memory manager answers a file system about the sections of its streams. mime maps no file of a driver's
 * file system through its SectionObjectPointer, so no image or data section of such a stream ever exists to hold it.
 */
#define MM_LARGE_SYSTEM 2

BOOLEAN NTAPI MmFlushImageSection(PSECTION_OBJECT_POINTERS pointers, ULONG type)
{
    return TRUE;
}

BOOLEAN NTAPI MmCanFileBeTruncated(PSECTION_OBJECT_POINTERS pointers, PLARGE_INTEGER size)
{
    return TRUE;
}

ULONG NTAPI MmDoesFileHaveUserWritableReferences(PSECTION_OBJECT_POINTERS pointers)
{
    return 0;
}

BOOLEAN NTAPI MmForceSectionClosed(PSECTION_OBJECT_POINTERS pointers, BOOLEAN delay_close)
{
    return TRUE;
}

BOOLEAN NTAPI MmForceSectionClosedEx(PSECTION_OBJECT_POINTERS pointers, ULONG flags)
{
    return TRUE;
}

/* a workstation, which every mime machine is. */
BOOLEAN NTAPI MmIsThisAnNtAsSystem(void)
{
    return FALSE;
}

ULONG NTAPI MmQuerySystemSize(void)
{
    return MM_LARGE_SYSTEM;
}

/* whether a data or an image section of the stream is mapped; mime's file system streams back none, as above. */
NTSTATUS NTAPI MmIsFileSectionActive(PSECTION_OBJECT_POINTERS pointers, ULONG flags, PBOOLEAN active)
{
    if ((flags & ~7u) || !(flags & 3) || !(flags & 4))
        return STATUS_INVALID_PARAMETER;
    *active = FALSE;
    return STATUS_SUCCESS;
}
