#include "../fsrtl/fsrtl.h"

/*
 * the fast i/o routines a file system hands its dispatch table, over the cache: they work only on a cached stream
 * whose header says fast i/o may be possible, take its main resource, keep within the sizes, and give FALSE for the
 * file system to take the request the slow way whenever any of that fails.
 */
#define FAST_IO_IS_NOT_POSSIBLE 0
#define FAST_IO_IS_QUESTIONABLE 2
#define FO_FILE_MODIFIED_ 0x00001000
#define FO_FILE_SIZE_CHANGED_ 0x00002000
#define FO_FILE_FAST_IO_READ_ 0x00080000
#define STATUS_END_OF_FILE_ ((NTSTATUS)0xC0000011L)

typedef BOOLEAN(NTAPI *FAST_IO_CHECK_IF_POSSIBLE)(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length,
                                                  BOOLEAN wait, ULONG key, BOOLEAN read, PIO_STATUS_BLOCK iosb,
                                                  PDEVICE_OBJECT device);

NTSTATUS CcpCopy(PFILE_OBJECT file, LONGLONG offset, PVOID buffer, ULONG length, BOOLEAN write, BOOLEAN wait);

static BOOLEAN acquire(PERESOURCE resource, BOOLEAN exclusive, BOOLEAN wait)
{
    return exclusive ? ExAcquireResourceExclusiveLite(resource, wait) : ExAcquireResourceSharedLite(resource, wait);
}

/* the stream is cached, and fast i/o is possible or the file system says so for this request. */
static BOOLEAN possible(PFILE_OBJECT file, PFSRTL_COMMON_FCB_HEADER header, PLARGE_INTEGER offset, ULONG length,
                        BOOLEAN wait, ULONG key, BOOLEAN read, PIO_STATUS_BLOCK iosb, PDEVICE_OBJECT device)
{
    if (!file->PrivateCacheMap || header->IsFastIoPossible == FAST_IO_IS_NOT_POSSIBLE)
        return FALSE;
    if (header->IsFastIoPossible != FAST_IO_IS_QUESTIONABLE)
        return TRUE;
    PDEVICE_OBJECT target = IoGetRelatedDeviceObject(file);
    PFAST_IO_DISPATCH dispatch = target->DriverObject->FastIoDispatch;
    FAST_IO_CHECK_IF_POSSIBLE check = dispatch ? (FAST_IO_CHECK_IF_POSSIBLE)dispatch->FastIoCheckIfPossible : nullptr;
    return check && check(file, offset, length, wait, key, read, iosb, target);
}

BOOLEAN NTAPI FsRtlCopyRead(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, BOOLEAN wait, ULONG key,
                            PVOID buffer, PIO_STATUS_BLOCK iosb, PDEVICE_OBJECT device)
{
    if (!length) {
        iosb->Status = STATUS_SUCCESS;
        iosb->Information = 0;
        return TRUE;
    }
    if (offset->QuadPart + length < offset->QuadPart)
        return FALSE;
    PFSRTL_COMMON_FCB_HEADER header = file->FsContext;
    KeEnterCriticalRegion();
    if (!acquire(header->Resource, FALSE, wait)) {
        KeLeaveCriticalRegion();
        return FALSE;
    }
    BOOLEAN done = FALSE;
    if (possible(file, header, offset, length, wait, key, TRUE, iosb, device)) {
        LONGLONG size = header->FileSize.QuadPart;
        if (offset->QuadPart >= size) {
            iosb->Status = STATUS_END_OF_FILE_;
            iosb->Information = 0;
            done = TRUE;
        } else {
            if (offset->QuadPart + length > size)
                length = (ULONG)(size - offset->QuadPart);
            NTSTATUS status = CcpCopy(file, offset->QuadPart, buffer, length, FALSE, wait);
            if (status == STATUS_SUCCESS) {
                iosb->Status = STATUS_SUCCESS;
                iosb->Information = length;
                file->Flags |= FO_FILE_FAST_IO_READ_;
                file->CurrentByteOffset.QuadPart = offset->QuadPart + length;
                done = TRUE;
            }
        }
    }
    ExReleaseResourceLite(header->Resource);
    KeLeaveCriticalRegion();
    return done;
}

/*
 * a write within the allocation: one that extends the file takes the resource exclusive and moves the sizes, a gap
 * past the valid data is zeroed first.
 */
BOOLEAN NTAPI FsRtlCopyWrite(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, BOOLEAN wait, ULONG key,
                             PVOID buffer, PIO_STATUS_BLOCK iosb, PDEVICE_OBJECT device)
{
    if (!length) {
        iosb->Status = STATUS_SUCCESS;
        iosb->Information = 0;
        return TRUE;
    }
    PFSRTL_COMMON_FCB_HEADER header = file->FsContext;
    BOOLEAN append = offset->LowPart == 0xFFFFFFFF && offset->HighPart == -1;
    KeEnterCriticalRegion();
    LONGLONG start = append ? header->FileSize.QuadPart : offset->QuadPart;
    BOOLEAN extending = append || start + length > header->FileSize.QuadPart;
    if (!acquire(header->Resource, extending, wait)) {
        KeLeaveCriticalRegion();
        return FALSE;
    }
    if (append)
        start = header->FileSize.QuadPart;
    LARGE_INTEGER at = {.QuadPart = start};
    BOOLEAN done = FALSE;
    if (start + length >= start && possible(file, header, &at, length, wait, key, FALSE, iosb, device) &&
        (!extending || start + length <= header->AllocationSize.QuadPart)) {
        LARGE_INTEGER old_size = header->FileSize, old_valid = header->ValidDataLength;
        NTSTATUS status = STATUS_SUCCESS;
        if (extending) {
            header->FileSize.QuadPart = start + length;
            CcSetFileSizes(file, (PCC_FILE_SIZES)&header->AllocationSize);
        }
        if (start > header->ValidDataLength.QuadPart) {
            LARGE_INTEGER from = header->ValidDataLength;
            static const UCHAR zeros[PAGE_SIZE];
            for (LONGLONG z = from.QuadPart; z < start && status == STATUS_SUCCESS;) {
                ULONG chunk = (ULONG)(start - z < PAGE_SIZE ? start - z : PAGE_SIZE);
                status = CcpCopy(file, z, (PVOID)zeros, chunk, TRUE, wait);
                z += chunk;
            }
        }
        if (status == STATUS_SUCCESS)
            status = CcpCopy(file, start, buffer, length, TRUE, wait);
        if (status == STATUS_SUCCESS) {
            if (start + length > header->ValidDataLength.QuadPart)
                header->ValidDataLength.QuadPart = start + length;
            file->Flags |= FO_FILE_MODIFIED_ | (extending ? FO_FILE_SIZE_CHANGED_ : 0);
            file->CurrentByteOffset.QuadPart = start + length;
            iosb->Status = STATUS_SUCCESS;
            iosb->Information = length;
            done = TRUE;
        } else if (extending) {
            header->FileSize = old_size;
            header->ValidDataLength = old_valid;
            CcSetFileSizes(file, (PCC_FILE_SIZES)&header->AllocationSize);
        }
    }
    ExReleaseResourceLite(header->Resource);
    KeLeaveCriticalRegion();
    return done;
}

BOOLEAN NTAPI FsRtlMdlReadDev(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG key, PMDL *chain,
                              PIO_STATUS_BLOCK iosb, PDEVICE_OBJECT device)
{
    *chain = nullptr;
    if (!length) {
        iosb->Status = STATUS_SUCCESS;
        iosb->Information = 0;
        return TRUE;
    }
    PFSRTL_COMMON_FCB_HEADER header = file->FsContext;
    KeEnterCriticalRegion();
    acquire(header->Resource, FALSE, TRUE);
    BOOLEAN done = FALSE;
    if (possible(file, header, offset, length, TRUE, key, TRUE, iosb, device)) {
        LONGLONG size = header->FileSize.QuadPart;
        if (offset->QuadPart >= size) {
            iosb->Status = STATUS_END_OF_FILE_;
            iosb->Information = 0;
            done = TRUE;
        } else {
            if (offset->QuadPart + length > size)
                length = (ULONG)(size - offset->QuadPart);
            CcMdlRead(file, offset, length, chain, iosb);
            file->Flags |= FO_FILE_FAST_IO_READ_;
            done = NT_SUCCESS(iosb->Status);
        }
    }
    ExReleaseResourceLite(header->Resource);
    KeLeaveCriticalRegion();
    return done;
}

BOOLEAN NTAPI FsRtlMdlRead(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG key, PMDL *chain,
                           PIO_STATUS_BLOCK iosb)
{
    return FsRtlMdlReadDev(file, offset, length, key, chain, iosb, nullptr);
}

BOOLEAN NTAPI FsRtlMdlReadCompleteDev(PFILE_OBJECT file, PMDL chain, PDEVICE_OBJECT device)
{
    CcMdlReadComplete(file, chain);
    return TRUE;
}

BOOLEAN NTAPI FsRtlMdlReadComplete(PFILE_OBJECT file, PMDL chain)
{
    return FsRtlMdlReadCompleteDev(file, chain, nullptr);
}

/* within the allocation only, the sizes moved as a copy write moves them. */
BOOLEAN NTAPI FsRtlPrepareMdlWriteDev(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG key, PMDL *chain,
                                      PIO_STATUS_BLOCK iosb, PDEVICE_OBJECT device)
{
    *chain = nullptr;
    if (!length) {
        iosb->Status = STATUS_SUCCESS;
        iosb->Information = 0;
        return TRUE;
    }
    PFSRTL_COMMON_FCB_HEADER header = file->FsContext;
    KeEnterCriticalRegion();
    LONGLONG start = offset->QuadPart;
    BOOLEAN extending = start + length > header->FileSize.QuadPart;
    acquire(header->Resource, extending, TRUE);
    BOOLEAN done = FALSE;
    if (possible(file, header, offset, length, TRUE, key, FALSE, iosb, device) &&
        (!extending || start + length <= header->AllocationSize.QuadPart) &&
        start <= header->ValidDataLength.QuadPart) {
        if (extending) {
            header->FileSize.QuadPart = start + length;
            CcSetFileSizes(file, (PCC_FILE_SIZES)&header->AllocationSize);
        }
        CcPrepareMdlWrite(file, offset, length, chain, iosb);
        if (NT_SUCCESS(iosb->Status)) {
            if (start + length > header->ValidDataLength.QuadPart)
                header->ValidDataLength.QuadPart = start + length;
            file->Flags |= FO_FILE_MODIFIED_ | (extending ? FO_FILE_SIZE_CHANGED_ : 0);
            done = TRUE;
        }
    }
    ExReleaseResourceLite(header->Resource);
    KeLeaveCriticalRegion();
    return done;
}

BOOLEAN NTAPI FsRtlPrepareMdlWrite(PFILE_OBJECT file, PLARGE_INTEGER offset, ULONG length, ULONG key, PMDL *chain,
                                   PIO_STATUS_BLOCK iosb)
{
    return FsRtlPrepareMdlWriteDev(file, offset, length, key, chain, iosb, nullptr);
}

BOOLEAN NTAPI FsRtlMdlWriteCompleteDev(PFILE_OBJECT file, PLARGE_INTEGER offset, PMDL chain, PDEVICE_OBJECT device)
{
    CcMdlWriteComplete(file, offset, chain);
    return TRUE;
}

BOOLEAN NTAPI FsRtlMdlWriteComplete(PFILE_OBJECT file, PLARGE_INTEGER offset, PMDL chain)
{
    return FsRtlMdlWriteCompleteDev(file, offset, chain, nullptr);
}
