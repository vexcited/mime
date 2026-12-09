#include "../ntos.h"

#define IOCTL_MIME_CODEC_OPEN  0x00222100u
#define IOCTL_MIME_CODEC_CLOSE 0x00222104u
#define IOCTL_MIME_CODEC_FLUSH 0x00222108u
#define IOCTL_MIME_CODEC_DRAIN 0x0022210Cu
#define IOCTL_MIME_CODEC_SEND  0x00222110u
#define IOCTL_MIME_CODEC_RECV  0x00222114u
#define IOCTL_MIME_CODEC_READ  0x00222118u

typedef struct MIME_CODEC_SEND_IN {
    ULONG Handle;
    ULONG Reserved;
    LONGLONG Pts;
    LONGLONG Duration;
} MIME_CODEC_SEND_IN;

typedef struct MIME_CODEC_RECV_OUT {
    ULONG Status; /* 0 = ready, 1 = need_more, 2 = eof, 3 = buffer_too_small */
    ULONG Reserved;
    MimeCodecFrameInfo Info;
} MIME_CODEC_RECV_OUT;

static NTSTATUS codec_ioctl(ULONG code, PUCHAR buf, ULONG in_len, ULONG out_len, PULONG_PTR info_out)
{
    const ULONG chunk_pages = 16;
    const ULONG chunk_bytes = chunk_pages * PAGE_SIZE;

    if (code == IOCTL_MIME_CODEC_OPEN) {
        if (!buf || in_len < sizeof(MimeCodecConfig) || in_len > chunk_bytes || out_len < sizeof(ULONG))
            return STATUS_INVALID_PARAMETER;
        ULONG64 pa = MmAllocateContiguous(chunk_pages);
        if (!pa)
            return STATUS_INSUFFICIENT_RESOURCES;
        memcpy(HalPhysmap(pa), buf, in_len);
        ULONG64 handle = 0;
        ULONG64 hc = HalHypercall(MIME_HC_CODEC, MIME_CODEC_OP_OPEN, pa, in_len, 0, 0, 0, &handle);
        MmFreeContiguous(pa, chunk_pages);
        if (hc != MIME_HC_STATUS_OK || !handle)
            return hc == MIME_HC_STATUS_UNSUPPORTED ? STATUS_NOT_SUPPORTED : STATUS_IO_DEVICE_ERROR;
        *(PULONG)buf = (ULONG)handle;
        *info_out = sizeof(ULONG);
        return STATUS_SUCCESS;
    }

    if (code == IOCTL_MIME_CODEC_CLOSE || code == IOCTL_MIME_CODEC_FLUSH || code == IOCTL_MIME_CODEC_DRAIN) {
        if (!buf || in_len < sizeof(ULONG))
            return STATUS_INVALID_PARAMETER;
        ULONG handle = *(PULONG)buf;
        ULONG op = code == IOCTL_MIME_CODEC_CLOSE   ? MIME_CODEC_OP_CLOSE
                   : code == IOCTL_MIME_CODEC_FLUSH ? MIME_CODEC_OP_FLUSH
                                                    : MIME_CODEC_OP_DRAIN;
        ULONG64 val = 0;
        ULONG64 hc = HalHypercall(MIME_HC_CODEC, op, handle, 0, 0, 0, 0, &val);
        return hc == MIME_HC_STATUS_OK ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
    }

    if (code == IOCTL_MIME_CODEC_SEND) {
        if (!buf || in_len < sizeof(MIME_CODEC_SEND_IN) || out_len < sizeof(ULONG))
            return STATUS_INVALID_PARAMETER;
        MIME_CODEC_SEND_IN hdr;
        memcpy(&hdr, buf, sizeof(hdr));
        ULONG payload_len = in_len - (ULONG)sizeof(hdr);
        ULONG64 pa = MmAllocateContiguous(chunk_pages);
        if (!pa)
            return STATUS_INSUFFICIENT_RESOURCES;
        ULONG64 val = 0;
        ULONG64 hc = MIME_HC_STATUS_OK;
        ULONG off = 0;
        BOOLEAN first = TRUE;
        while (off < payload_len || first) {
            ULONG n = payload_len - off;
            if (n > chunk_bytes)
                n = chunk_bytes;
            if (n)
                memcpy(HalPhysmap(pa), buf + sizeof(hdr) + off, n);
            hc = HalHypercall(MIME_HC_CODEC, MIME_CODEC_OP_SEND_CHUNK, hdr.Handle, pa, n, first ? 1 : 0, 0, &val);
            first = FALSE;
            if (hc != MIME_HC_STATUS_OK)
                break;
            off += n;
        }
        MmFreeContiguous(pa, chunk_pages);
        if (hc != MIME_HC_STATUS_OK)
            return STATUS_IO_DEVICE_ERROR;
        hc = HalHypercall(MIME_HC_CODEC, MIME_CODEC_OP_SEND_COMMIT, hdr.Handle, (ULONG64)hdr.Pts, (ULONG64)hdr.Duration,
                          0, 0, &val);
        if (hc != MIME_HC_STATUS_OK)
            return STATUS_IO_DEVICE_ERROR;
        *(PULONG)buf = (ULONG)val;
        *info_out = sizeof(ULONG);
        return STATUS_SUCCESS;
    }

    if (code == IOCTL_MIME_CODEC_RECV) {
        if (!buf || in_len < sizeof(ULONG) || out_len < sizeof(MIME_CODEC_RECV_OUT))
            return STATUS_INVALID_PARAMETER;
        ULONG handle = *(PULONG)buf;
        ULONG64 pa = MmAllocateContiguous(chunk_pages);
        if (!pa)
            return STATUS_INSUFFICIENT_RESOURCES;
        ULONG64 rc = 0;
        ULONG64 hc = HalHypercall(MIME_HC_CODEC, MIME_CODEC_OP_RECV, handle, pa, 0, 0, 0, &rc);
        if (hc != MIME_HC_STATUS_OK) {
            MmFreeContiguous(pa, chunk_pages);
            return STATUS_IO_DEVICE_ERROR;
        }
        MIME_CODEC_RECV_OUT out = {};
        out.Status = (ULONG)rc;
        if (rc == 0) {
            memcpy(&out.Info, HalPhysmap(pa), sizeof(out.Info));
            ULONG avail = out_len - (ULONG)sizeof(out);
            if (out.Info.data_size > avail) {
                out.Status = 3; /* buffer_too_small: caller resizes and calls READ */
                memcpy(buf, &out, sizeof(out));
                *info_out = sizeof(out);
                MmFreeContiguous(pa, chunk_pages);
                return STATUS_SUCCESS;
            }
            ULONG off = 0;
            while (off < out.Info.data_size) {
                ULONG n = out.Info.data_size - off;
                if (n > chunk_bytes)
                    n = chunk_bytes;
                ULONG64 got = 0;
                hc = HalHypercall(MIME_HC_CODEC, MIME_CODEC_OP_READ_CHUNK, handle, off, pa, n, 0, &got);
                if (hc != MIME_HC_STATUS_OK || !got)
                    break;
                memcpy(buf + sizeof(out) + off, HalPhysmap(pa), (SIZE_T)got);
                off += (ULONG)got;
            }
            memcpy(buf, &out, sizeof(out));
            *info_out = sizeof(out) + off;
        } else {
            memcpy(buf, &out, sizeof(out));
            *info_out = sizeof(out);
        }
        MmFreeContiguous(pa, chunk_pages);
        return STATUS_SUCCESS;
    }

    if (code == IOCTL_MIME_CODEC_READ) {
        if (!buf || in_len < sizeof(ULONG))
            return STATUS_INVALID_PARAMETER;
        ULONG handle = *(PULONG)buf;
        ULONG64 pa = MmAllocateContiguous(chunk_pages);
        if (!pa)
            return STATUS_INSUFFICIENT_RESOURCES;
        ULONG off = 0;
        while (off < out_len) {
            ULONG n = out_len - off;
            if (n > chunk_bytes)
                n = chunk_bytes;
            ULONG64 got = 0;
            ULONG64 hc = HalHypercall(MIME_HC_CODEC, MIME_CODEC_OP_READ_CHUNK, handle, off, pa, n, 0, &got);
            if (hc != MIME_HC_STATUS_OK || !got)
                break;
            memcpy(buf + off, HalPhysmap(pa), (SIZE_T)got);
            off += (ULONG)got;
        }
        MmFreeContiguous(pa, chunk_pages);
        *info_out = off;
        return STATUS_SUCCESS;
    }

    return STATUS_INVALID_DEVICE_REQUEST;
}

static NTSTATUS NTAPI null_request(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS status = STATUS_SUCCESS;
    ULONG_PTR information = 0;
    switch (stack->MajorFunction) {
    case IRP_MJ_DEVICE_CONTROL: {
        ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
        if (code >= IOCTL_MIME_CODEC_OPEN && code <= IOCTL_MIME_CODEC_READ) {
            status = codec_ioctl(code, irp->AssociatedIrp.SystemBuffer,
                                 stack->Parameters.DeviceIoControl.InputBufferLength,
                                 stack->Parameters.DeviceIoControl.OutputBufferLength, &information);
        } else {
            status = STATUS_INVALID_DEVICE_REQUEST;
        }
        break;
    }
    case IRP_MJ_CREATE:
        if (stack->Parameters.Create.Options & FILE_DIRECTORY_FILE)
            status = STATUS_NOT_A_DIRECTORY;
        else if (stack->FileObject->FileName.Length)
            status = STATUS_OBJECT_NAME_NOT_FOUND;
        else
            information = FILE_OPENED;
        break;
    case IRP_MJ_READ:
        if (stack->Parameters.Read.Length)
            status = STATUS_END_OF_FILE;
        break;
    case IRP_MJ_WRITE:
        information = stack->Parameters.Write.Length;
        break;
    case IRP_MJ_CLEANUP:
    case IRP_MJ_CLOSE:
    case IRP_MJ_FLUSH_BUFFERS:
        break;
    case IRP_MJ_QUERY_INFORMATION:
        if (stack->Parameters.QueryFile.FileInformationClass == FileStandardInformation) {
            FILE_STANDARD_INFORMATION *info = irp->AssociatedIrp.SystemBuffer;
            if (stack->Parameters.QueryFile.Length < sizeof(*info)) {
                status = STATUS_INFO_LENGTH_MISMATCH;
                break;
            }
            memset(info, 0, sizeof(*info));
            info->NumberOfLinks = 1;
            information = sizeof(*info);
        } else {
            status = STATUS_INVALID_PARAMETER;
        }
        break;
    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI NullDriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    driver->MajorFunction[IRP_MJ_CREATE] = null_request;
    driver->MajorFunction[IRP_MJ_READ] = null_request;
    driver->MajorFunction[IRP_MJ_WRITE] = null_request;
    driver->MajorFunction[IRP_MJ_CLEANUP] = null_request;
    driver->MajorFunction[IRP_MJ_CLOSE] = null_request;
    driver->MajorFunction[IRP_MJ_FLUSH_BUFFERS] = null_request;
    driver->MajorFunction[IRP_MJ_QUERY_INFORMATION] = null_request;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = null_request;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\Null");
    PDEVICE_OBJECT device;
    NTSTATUS status = IoCreateDevice(driver, 0, &name, FILE_DEVICE_NULL, 0, FALSE, &device);
    if (NT_SUCCESS(status))
        device->Flags &= ~DO_DEVICE_INITIALIZING;
    return status;
}

void IopInitializeNull(void)
{
    NTSTATUS status = IoCreateDriver(L"\\Driver\\Null", NullDriverEntry, nullptr);
    if (!NT_SUCCESS(status)) {
        KiLogPrintf("null device failed to start: %08x", status);
        return;
    }
    ObCreateSymbolicLink(L"\\GLOBAL??\\NUL", L"\\Device\\Null");
}

#define IOCTL_MIME_TPM_PRESENT   0x00222000u
#define IOCTL_MIME_TPM_SUBMIT    0x00222004u
#define IOCTL_TPM_CANCEL         0x0022C004u
#define IOCTL_TPM_SUBMIT_WIN     0x0022C00Cu
#define IOCTL_TPM_GET_DEVICEINFO 0x0022C01Cu
#define IOCTL_TPM_SUBMIT_RAW     0x0022C0C0u
#define IOCTL_TPM_GET_STATUS     0x0022C0C4u
#define IOCTL_TPM_SUBMIT_WIN_EX  0x0022C194u

/* the interface a tpm is reached through: a machine's own chip is discrete. tbs.dll names the same value. */
#define TPM_IFACE_DISCRETE 1

static NTSTATUS NTAPI tpm_request(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS status = STATUS_SUCCESS;
    ULONG_PTR information = 0;
    switch (stack->MajorFunction) {
    case IRP_MJ_CREATE:
        if (stack->Parameters.Create.Options & FILE_DIRECTORY_FILE)
            status = STATUS_NOT_A_DIRECTORY;
        else
            information = FILE_OPENED;
        break;
    case IRP_MJ_CLEANUP:
    case IRP_MJ_CLOSE:
        break;
    case IRP_MJ_DEVICE_CONTROL: {
        ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
        ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
        ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
        PUCHAR buf = irp->AssociatedIrp.SystemBuffer;
        if (code == IOCTL_MIME_TPM_PRESENT || code == IOCTL_TPM_GET_STATUS) {
            if (out_len < sizeof(ULONG) || !buf) {
                status = STATUS_BUFFER_TOO_SMALL;
            } else {
                ULONG64 present = 0;
                HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0, &present);
                *(PULONG)buf = present ? 1 : 0;
                information = sizeof(ULONG);
            }
        } else if (code == IOCTL_TPM_CANCEL) {
            status = STATUS_SUCCESS;
            information = 0;
        } else if (code == IOCTL_TPM_GET_DEVICEINFO) {
            /* 16-byte TPM_DEVICE_INFO matching Windows 11 tpm.sys (structVersion, tpmVersion, interfaceType, impRev). */
            if (out_len < 16 || !buf) {
                status = STATUS_INVALID_PARAMETER;
            } else {
                ULONG64 present = 0;
                HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0, &present);
                ULONG ver = HalBootInfo->host_tpm_version ? (ULONG)HalBootInfo->host_tpm_version : 2u;
                ULONG iface = HalBootInfo->host_tpm_interface ? (ULONG)HalBootInfo->host_tpm_interface : TPM_IFACE_DISCRETE;
                ULONG info[4] = {1, present ? ver : 0u, present ? iface : 0u, 0};
                memcpy(buf, info, sizeof(info));
                information = sizeof(info);
            }
        } else if (code == IOCTL_MIME_TPM_SUBMIT || code == IOCTL_TPM_SUBMIT_WIN || code == IOCTL_TPM_SUBMIT_WIN_EX ||
                   code == IOCTL_TPM_SUBMIT_RAW) {
            BOOLEAN tbs_frame = code == IOCTL_TPM_SUBMIT_WIN || code == IOCTL_TPM_SUBMIT_WIN_EX;
            ULONG min_len = tbs_frame ? 10 : 1;
            if (!buf || in_len < min_len || in_len > PAGE_SIZE || out_len < min_len) {
                status = STATUS_INVALID_PARAMETER;
            } else {
                ULONG64 in_page = MmAllocatePage();
                ULONG64 out_page = MmAllocatePage();
                if (!in_page || !out_page) {
                    status = STATUS_INSUFFICIENT_RESOURCES;
                } else {
                    PUCHAR cmd = HalPhysmap(in_page);
                    memcpy(cmd, buf, in_len);
                    /* tbs.sys places the command priority in byte 0; tpm.sys restores 0x80 before hardware submit. */
                    if (tbs_frame)
                        cmd[0] = 0x80;
                    ULONG cap = out_len < PAGE_SIZE ? out_len : PAGE_SIZE;
                    ULONG64 got = 0;
                    ULONG64 hc = HalHypercallUnlocked(MIME_HC_TPM, MIME_TPM_OP_SUBMIT, in_page, in_len, out_page, cap, 0, &got);
                    if (hc == MIME_HC_STATUS_OK && got <= cap) {
                        memcpy(buf, HalPhysmap(out_page), (SIZE_T)got);
                        information = (ULONG_PTR)got;
                    } else if (hc == MIME_HC_STATUS_NO_MEMORY) {
                        status = STATUS_BUFFER_TOO_SMALL;
                        information = (ULONG_PTR)got;
                    } else if (hc == MIME_HC_STATUS_UNSUPPORTED) {
                        status = STATUS_NOT_SUPPORTED;
                    } else {
                        status = STATUS_IO_DEVICE_ERROR;
                    }
                }
                if (in_page)
                    MmFreePage(in_page);
                if (out_page)
                    MmFreePage(out_page);
            }
        } else {
            status = STATUS_INVALID_DEVICE_REQUEST;
        }
        break;
    }
    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS NTAPI TpmDriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    driver->MajorFunction[IRP_MJ_CREATE] = tpm_request;
    driver->MajorFunction[IRP_MJ_CLEANUP] = tpm_request;
    driver->MajorFunction[IRP_MJ_CLOSE] = tpm_request;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = tpm_request;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\TPM");
    PDEVICE_OBJECT device;
    NTSTATUS status = IoCreateDevice(driver, 0, &name, FILE_DEVICE_UNKNOWN, 0, FALSE, &device);
    if (NT_SUCCESS(status)) {
        device->Flags |= DO_BUFFERED_IO;
        device->Flags &= ~DO_DEVICE_INITIALIZING;
    }
    return status;
}

void IopInitializeTpm(void)
{
    ULONG64 present = 0;
    HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0, &present);
    if (!present)
        return;
    NTSTATUS status = IoCreateDriver(L"\\Driver\\tpm", TpmDriverEntry, nullptr);
    if (!NT_SUCCESS(status)) {
        KiLogPrintf("tpm device failed to start: %08x", status);
        return;
    }
    ObCreateSymbolicLink(L"\\GLOBAL??\\TPM", L"\\Device\\TPM");
    ObCreateSymbolicLink(L"\\Device\\Tcm", L"\\Device\\TPM");
    ObCreateSymbolicLink(L"\\GLOBAL??\\TCM", L"\\Device\\TPM");
}
