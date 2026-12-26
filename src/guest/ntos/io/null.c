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
        ULONG64 hc = HalHypercallUnlocked(MIME_HC_CODEC, MIME_CODEC_OP_OPEN, pa, in_len, 0, 0, 0, &handle);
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
        ULONG64 hc = HalHypercallUnlocked(MIME_HC_CODEC, op, handle, 0, 0, 0, 0, &val);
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
            hc = HalHypercallUnlocked(MIME_HC_CODEC, MIME_CODEC_OP_SEND_CHUNK, hdr.Handle, pa, n, first ? 1 : 0, 0, &val);
            first = FALSE;
            if (hc != MIME_HC_STATUS_OK)
                break;
            off += n;
        }
        MmFreeContiguous(pa, chunk_pages);
        if (hc != MIME_HC_STATUS_OK)
            return STATUS_IO_DEVICE_ERROR;
        hc = HalHypercallUnlocked(MIME_HC_CODEC, MIME_CODEC_OP_SEND_COMMIT, hdr.Handle, (ULONG64)hdr.Pts, (ULONG64)hdr.Duration,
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
        ULONG64 hc = HalHypercallUnlocked(MIME_HC_CODEC, MIME_CODEC_OP_RECV, handle, pa, 0, 0, 0, &rc);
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
                hc = HalHypercallUnlocked(MIME_HC_CODEC, MIME_CODEC_OP_READ_CHUNK, handle, off, pa, n, 0, &got);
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
            ULONG64 hc = HalHypercallUnlocked(MIME_HC_CODEC, MIME_CODEC_OP_READ_CHUNK, handle, off, pa, n, 0, &got);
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

extern BOOLEAN KiIsMimeInternalUserCaller(ULONG64 pc);

static UCHAR g_codec_channel_tag;

static BOOLEAN has_codec_ea(const void *buf, ULONG len)
{
  if (!buf || len < 16u)
    return FALSE;
  const UCHAR *p = (const UCHAR *)buf;
  UCHAR name_len = p[5];
  if (name_len != 7u || 8u + (ULONG)name_len + 1u > len)
    return FALSE;
  return memcmp(p + 8, "MFCodec", 7) == 0;
}

static BOOLEAN is_codec_open_allowed(PIRP irp, PIO_STACK_LOCATION stack)
{
  if (!has_codec_ea(irp->AssociatedIrp.SystemBuffer,
                    stack->Parameters.Create.EaLength)) {
    return FALSE;
  }
  if (irp->RequestorMode == KernelMode)
    return TRUE;
  PKTHREAD t = KiCurrentThread();
  return t && t->TrapFrame &&
         KiIsMimeInternalUserCaller(KI_TRAP_PC(t->TrapFrame));
}

static NTSTATUS NTAPI null_request(PDEVICE_OBJECT device, PIRP irp)
{
  (void)device;
  PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
  NTSTATUS status = STATUS_SUCCESS;
  ULONG_PTR information = 0;
  switch (stack->MajorFunction) {
  case IRP_MJ_DEVICE_CONTROL: {
    ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
    if (stack->FileObject &&
        stack->FileObject->FsContext == &g_codec_channel_tag &&
        code >= IOCTL_MIME_CODEC_OPEN && code <= IOCTL_MIME_CODEC_READ) {
      status = codec_ioctl(
        code, irp->AssociatedIrp.SystemBuffer,
        stack->Parameters.DeviceIoControl.InputBufferLength,
        stack->Parameters.DeviceIoControl.OutputBufferLength, &information);
    }
    else {
      status = STATUS_INVALID_DEVICE_REQUEST;
    }
    break;
  }
  case IRP_MJ_CREATE:
    if (stack->Parameters.Create.Options & FILE_DIRECTORY_FILE) {
      status = STATUS_NOT_A_DIRECTORY;
    }
    else if (stack->FileObject->FileName.Length) {
      status = STATUS_OBJECT_NAME_NOT_FOUND;
    }
    else {
      if (is_codec_open_allowed(irp, stack))
        stack->FileObject->FsContext = &g_codec_channel_tag;
      information = FILE_OPENED;
    }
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

#define IOCTL_TPM_CANCEL             0x0022C004u
#define IOCTL_TPM_SUBMIT_WIN         0x0022C00Cu
#define IOCTL_TPM_PHYSICAL_PRESENCE  0x0022C014u
#define IOCTL_TPM_REVOKE_ATTESTATION 0x0022C018u
#define IOCTL_TPM_GET_DEVICEINFO     0x0022C01Cu
#define IOCTL_TPM_SUBMIT_RAW         0x0022C0C0u
#define IOCTL_TPM_GET_STATUS         0x0022C0C4u
#define IOCTL_TPM_SUBMIT_WIN_EX      0x0022C194u
#define IOCTL_TPM_TEST_MOR_BIT       0x0022C198u
#define IOCTL_TPM_CREATE_WINDOWS_KEY 0x0022C19Cu
#define IOCTL_TPM_TEST_INTERRUPT     0x0022C1A0u

#define TPM_IFACE_DISCRETE 1

static void tpm_be16(PUCHAR p, USHORT v)
{
  p[0] = (UCHAR)(v >> 8);
  p[1] = (UCHAR)v;
}

static void tpm_be32(PUCHAR p, ULONG v)
{
  p[0] = (UCHAR)(v >> 24);
  p[1] = (UCHAR)(v >> 16);
  p[2] = (UCHAR)(v >> 8);
  p[3] = (UCHAR)v;
}

static ULONG tpm_get_be32(const UCHAR *p)
{
  return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) |
         (ULONG)p[3];
}

static BOOLEAN tpm_submit_cmd(const UCHAR *cmd, ULONG cmd_len, PUCHAR rsp,
                              ULONG rsp_cap, PULONG rsp_len)
{
  if (!cmd || !rsp || cmd_len < 10 || cmd_len > PAGE_SIZE || rsp_cap < 10)
    return FALSE;
  ULONG64 in_page = MmAllocatePage();
  ULONG64 out_page = MmAllocatePage();
  if (!in_page || !out_page) {
    if (in_page)
      MmFreePage(in_page);
    if (out_page)
      MmFreePage(out_page);
    return FALSE;
  }
  memcpy(HalPhysmap(in_page), cmd, cmd_len);
  ULONG cap = rsp_cap < PAGE_SIZE ? rsp_cap : PAGE_SIZE;
  ULONG64 got = 0;
  ULONG64 hc = HalHypercallUnlocked(MIME_HC_TPM, MIME_TPM_OP_SUBMIT, in_page,
                                    cmd_len, out_page, cap, 0, &got);
  BOOLEAN ok = hc == MIME_HC_STATUS_OK && got >= 10 && got <= cap;
  if (ok) {
    memcpy(rsp, HalPhysmap(out_page), (SIZE_T)got);
    if (rsp_len)
      *rsp_len = (ULONG)got;
  }
  MmFreePage(in_page);
  MmFreePage(out_page);
  return ok;
}

static void tpm_flush_handle(ULONG handle)
{
  UCHAR cmd[14];
  UCHAR rsp[32];
  ULONG rlen = 0;
  tpm_be16(cmd + 0, 0x8001u);
  tpm_be32(cmd + 2, sizeof(cmd));
  tpm_be32(cmd + 6, 0x00000165u);
  tpm_be32(cmd + 10, handle);
  tpm_submit_cmd(cmd, sizeof(cmd), rsp, sizeof(rsp), &rlen);
}

static NTSTATUS tpm_create_windows_key(ULONG key)
{
  ULONG64 present = 0;
  HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0, &present);
  if (!present)
    return STATUS_NOT_SUPPORTED;

  UCHAR *rsp = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE,
                               KI_TAG('T', 'p', 'm', 'K'));
  if (!rsp)
    return STATUS_INSUFFICIENT_RESOURCES;

  UCHAR read_pub[14];
  ULONG rlen = 0;
  tpm_be16(read_pub + 0, 0x8001u);
  tpm_be32(read_pub + 2, sizeof(read_pub));
  tpm_be32(read_pub + 6, 0x00000173u);
  tpm_be32(read_pub + 10, key);
  if (!tpm_submit_cmd(read_pub, sizeof(read_pub), rsp, PAGE_SIZE, &rlen)) {
    ExFreePool(rsp);
    return STATUS_IO_DEVICE_ERROR;
  }
  ULONG rc = tpm_get_be32(rsp + 6);
  if (rc == 0u) {
    ExFreePool(rsp);
    return STATUS_SUCCESS;
  }
  BOOLEAN is_handle_rc =
    rc == 0x0000018Bu || rc == 0x0000008Bu ||
    ((rc & 0x80u) != 0 && (rc & 0x3Fu) == 0x0Bu);
  if (!is_handle_rc) {
    ExFreePool(rsp);
    return STATUS_IO_DEVICE_ERROR;
  }

  static const UCHAR ek_policy[32] = {
    0x83, 0x71, 0x97, 0x67, 0x44, 0x84, 0xB3, 0xF8,
    0x1A, 0x90, 0xCC, 0x8D, 0x46, 0xA5, 0xD7, 0x24,
    0xFD, 0x52, 0xD7, 0x6E, 0x06, 0x52, 0x0B, 0x64,
    0xF2, 0xA1, 0xDA, 0x1B, 0x33, 0x14, 0x69, 0xAA,
  };
  BOOLEAN is_ek = key == 0x81010001u;
  UCHAR *cmd = ExAllocatePool2(POOL_FLAG_NON_PAGED, 512,
                               KI_TAG('T', 'p', 'm', 'C'));
  if (!cmd) {
    ExFreePool(rsp);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ULONG off = 0;
  tpm_be16(cmd + off, 0x8002u);
  off += 2;
  off += 4;
  tpm_be32(cmd + off, 0x00000131u);
  off += 4;
  tpm_be32(cmd + off, is_ek ? 0x4000000Bu : 0x40000001u);
  off += 4;
  tpm_be32(cmd + off, 9u);
  off += 4;
  tpm_be32(cmd + off, 0x40000009u);
  off += 4;
  tpm_be16(cmd + off, 0u);
  off += 2;
  cmd[off++] = 0u;
  tpm_be16(cmd + off, 0u);
  off += 2;
  tpm_be16(cmd + off, 4u);
  off += 2;
  tpm_be16(cmd + off, 0u);
  off += 2;
  tpm_be16(cmd + off, 0u);
  off += 2;

  ULONG pub_len_off = off;
  off += 2;
  ULONG pub_start = off;
  tpm_be16(cmd + off, 0x0001u);
  off += 2;
  tpm_be16(cmd + off, 0x000Bu);
  off += 2;
  tpm_be32(cmd + off, is_ek ? 0x000300B2u : 0x00030472u);
  off += 4;
  if (is_ek) {
    tpm_be16(cmd + off, sizeof(ek_policy));
    off += 2;
    memcpy(cmd + off, ek_policy, sizeof(ek_policy));
    off += sizeof(ek_policy);
  }
  else {
    tpm_be16(cmd + off, 0u);
    off += 2;
  }
  tpm_be16(cmd + off, 0x0006u);
  off += 2;
  tpm_be16(cmd + off, 128u);
  off += 2;
  tpm_be16(cmd + off, 0x0043u);
  off += 2;
  tpm_be16(cmd + off, 0x0010u);
  off += 2;
  tpm_be16(cmd + off, 2048u);
  off += 2;
  tpm_be32(cmd + off, 0u);
  off += 4;
  if (is_ek) {
    tpm_be16(cmd + off, 256u);
    off += 2;
    memset(cmd + off, 0, 256u);
    off += 256u;
  }
  else {
    tpm_be16(cmd + off, 0u);
    off += 2;
  }
  tpm_be16(cmd + pub_len_off, (USHORT)(off - pub_start));

  tpm_be16(cmd + off, 0u);
  off += 2;
  tpm_be32(cmd + off, 0u);
  off += 4;
  tpm_be32(cmd + 2, off);

  NTSTATUS status = STATUS_IO_DEVICE_ERROR;
  if (tpm_submit_cmd(cmd, off, rsp, PAGE_SIZE, &rlen) && rlen >= 14) {
    rc = tpm_get_be32(rsp + 6);
    if (rc == 0u) {
      ULONG obj_handle = tpm_get_be32(rsp + 10);
      UCHAR evict[35];
      ULONG eoff = 0;
      tpm_be16(evict + eoff, 0x8002u);
      eoff += 2;
      tpm_be32(evict + eoff, sizeof(evict));
      eoff += 4;
      tpm_be32(evict + eoff, 0x00000120u);
      eoff += 4;
      tpm_be32(evict + eoff, 0x40000001u);
      eoff += 4;
      tpm_be32(evict + eoff, obj_handle);
      eoff += 4;
      tpm_be32(evict + eoff, 9u);
      eoff += 4;
      tpm_be32(evict + eoff, 0x40000009u);
      eoff += 4;
      tpm_be16(evict + eoff, 0u);
      eoff += 2;
      evict[eoff++] = 0u;
      tpm_be16(evict + eoff, 0u);
      eoff += 2;
      tpm_be32(evict + eoff, key);
      if (tpm_submit_cmd(evict, sizeof(evict), rsp, PAGE_SIZE, &rlen)) {
        ULONG erc = tpm_get_be32(rsp + 6);
        if (erc == 0u || erc == 0x0000014Cu)
          status = STATUS_SUCCESS;
      }
      tpm_flush_handle(obj_handle);
    }
  }
  ExFreePool(cmd);
  ExFreePool(rsp);
  return status;
}

static ULONG tpm_device_iface(void)
{
#ifdef __x86_64__
  return TPM_IFACE_DISCRETE;
#else
  return HalBootInfo->host_tpm_interface ? (ULONG)HalBootInfo->host_tpm_interface
                                         : TPM_IFACE_DISCRETE;
#endif
}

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
    case IRP_MJ_QUERY_INFORMATION: {
        ULONG klass = stack->Parameters.QueryFile.FileInformationClass;
        ULONG len = stack->Parameters.QueryFile.Length;
        PUCHAR buf = irp->AssociatedIrp.SystemBuffer;
        if (klass == FileModeInformation) {
            if (!buf || len < sizeof(ULONG)) {
                status = STATUS_INFO_LENGTH_MISMATCH;
            }
            else {
                PFILE_OBJECT fo = stack->FileObject;
                *(PULONG)buf = (fo && (fo->Flags & FO_SYNCHRONOUS_IO))
                                   ? FILE_SYNCHRONOUS_IO_NONALERT
                                   : 0u;
                information = sizeof(ULONG);
            }
        }
        else {
            status = STATUS_INVALID_INFO_CLASS;
        }
        break;
    }
    case IRP_MJ_DEVICE_CONTROL: {
        ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
        ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
        ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
        PUCHAR buf = irp->AssociatedIrp.SystemBuffer;
        if (code == IOCTL_TPM_GET_STATUS) {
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
        } else if (code == IOCTL_TPM_PHYSICAL_PRESENCE) {
            if (!buf || in_len < sizeof(ULONG) || out_len < sizeof(ULONG)) {
                status = STATUS_INVALID_PARAMETER;
            }
            else {
                *(PULONG)buf = 0u;
                information = sizeof(ULONG);
            }
        } else if (code == IOCTL_TPM_REVOKE_ATTESTATION) {
            status = STATUS_SUCCESS;
            information = 0;
        } else if (code == IOCTL_TPM_TEST_MOR_BIT ||
                   code == IOCTL_TPM_TEST_INTERRUPT) {
            if (!buf || out_len < sizeof(ULONG)) {
                status = STATUS_INVALID_PARAMETER;
            }
            else {
                *(PULONG)buf = 0u;
                information = sizeof(ULONG);
            }
        } else if (code == IOCTL_TPM_CREATE_WINDOWS_KEY) {
            if (!buf || in_len != sizeof(ULONG)) {
                status = STATUS_INVALID_PARAMETER;
            }
            else {
                ULONG key = *(PULONG)buf;
                if (key != 0x81000001u && key != 0x81010001u)
                    status = STATUS_INVALID_PARAMETER;
                else
                    status = tpm_create_windows_key(key);
            }
        } else if (code == IOCTL_TPM_GET_DEVICEINFO) {
            if (out_len < 16 || !buf) {
                status = STATUS_INVALID_PARAMETER;
            } else {
                ULONG64 present = 0;
                HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0, &present);
                ULONG ver = HalBootInfo->host_tpm_version ? (ULONG)HalBootInfo->host_tpm_version : 2u;
                ULONG iface = tpm_device_iface();
                ULONG imp_rev = HalBootInfo->host_tpm_imp_rev;
                ULONG info[4] = {1u, present ? ver : 0u, present ? iface : 0u,
                                 present ? imp_rev : 0u};
                memcpy(buf, info, sizeof(info));
                information = sizeof(info);
            }
        }
        else if (code == IOCTL_TPM_SUBMIT_WIN ||
                 code == IOCTL_TPM_SUBMIT_WIN_EX ||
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
    driver->MajorFunction[IRP_MJ_QUERY_INFORMATION] = tpm_request;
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

#define TBS_SUCCESS 0x00000000u
#define TBS_E_INTERNAL_ERROR 0x80284001u
#define TBS_E_BAD_PARAMETER 0x80284002u
#define TBS_E_INVALID_OUTPUT_POINTER 0x80284003u
#define TBS_E_INVALID_CONTEXT 0x80284004u
#define TBS_E_INSUFFICIENT_BUFFER 0x80284005u
#define TBS_E_IOERROR 0x80284006u
#define TBS_E_INVALID_CONTEXT_PARAM 0x80284007u
#define TBS_E_BUFFER_TOO_LARGE 0x8028400Eu
#define TBS_E_TPM_NOT_FOUND 0x8028400Fu
#define TBS_E_NO_EVENT_LOG 0x80284011u
#define TBS_E_OWNERAUTH_NOT_FOUND 0x80284015u

#define TBS_KM_CONTEXT_MAGIC 0x5442534Bu

typedef struct _TBS_KM_CONTEXT {
  ULONG Magic;
  ULONG Reserved;
} TBS_KM_CONTEXT;

static BOOLEAN tbs_tpm_present(void)
{
  ULONG64 present = 0;
  HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0, &present);
  return present != 0;
}

static BOOLEAN tbs_km_context_valid(PVOID context)
{
  if (!context || !MmIsAddressValid(context))
    return FALSE;
  return ((const TBS_KM_CONTEXT *)context)->Magic == TBS_KM_CONTEXT_MAGIC;
}

static ULONG NTAPI tbs_get_device_info(ULONG size, PVOID info)
{
  if (!info || size < 16)
    return TBS_E_BAD_PARAMETER;
  if (!tbs_tpm_present())
    return TBS_E_TPM_NOT_FOUND;
  ULONG ver =
    HalBootInfo->host_tpm_version ? (ULONG)HalBootInfo->host_tpm_version : 2u;
  ULONG iface = tpm_device_iface();
  ULONG imp_rev = HalBootInfo->host_tpm_imp_rev;
  ULONG out[4] = {1u, ver, iface, imp_rev};
  memcpy(info, out, sizeof(out));
  return TBS_SUCCESS;
}

static BOOLEAN NTAPI tbs_is_tpm_present(void)
{
  return tbs_tpm_present();
}

static ULONG NTAPI tbs_context_create(const ULONG *params, PVOID *context)
{
  if (!params)
    return TBS_E_BAD_PARAMETER;
  if (!context)
    return TBS_E_INVALID_OUTPUT_POINTER;
  ULONG info[4];
  ULONG res = tbs_get_device_info(sizeof(info), info);
  if (res != TBS_SUCCESS)
    return res;
  ULONG version = params[0];
  if (version == 1) {
    if (info[1] != 1)
      return TBS_E_TPM_NOT_FOUND;
  }
  else if (version == 2) {
    ULONG flags = params[1];
    if (!((info[1] != 1 || (flags & 2)) && (info[1] != 2 || (flags & 4))))
      return TBS_E_TPM_NOT_FOUND;
  }
  else {
    return TBS_E_INVALID_CONTEXT_PARAM;
  }
  TBS_KM_CONTEXT *ctx =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ctx), KI_TAG('T', 'b', 's', 'K'));
  if (!ctx)
    return TBS_E_INTERNAL_ERROR;
  ctx->Magic = TBS_KM_CONTEXT_MAGIC;
  *context = ctx;
  return TBS_SUCCESS;
}

static ULONG NTAPI tbs_context_close(PVOID context)
{
  if (!tbs_km_context_valid(context))
    return TBS_E_INVALID_CONTEXT;
  ((TBS_KM_CONTEXT *)context)->Magic = 0;
  ExFreePool(context);
  return TBS_SUCCESS;
}

static ULONG NTAPI tbs_cancel_commands(PVOID context)
{
  return tbs_km_context_valid(context) ? TBS_SUCCESS : TBS_E_INVALID_CONTEXT;
}

static ULONG NTAPI tbs_submit_command(PVOID context, ULONG locality,
                                      ULONG priority, const UCHAR *command,
                                      ULONG size, PUCHAR result,
                                      PULONG result_size)
{
  (void)locality;
  (void)priority;
  if (!command || size < 10)
    return TBS_E_BAD_PARAMETER;
  if (!result || !result_size)
    return TBS_E_INVALID_OUTPUT_POINTER;
  if (*result_size < 10)
    return TBS_E_INSUFFICIENT_BUFFER;
  if (size > PAGE_SIZE)
    return TBS_E_BUFFER_TOO_LARGE;
  if (!tbs_km_context_valid(context))
    return TBS_E_INVALID_CONTEXT;
  ULONG64 in_page = MmAllocatePage();
  ULONG64 out_page = MmAllocatePage();
  if (!in_page || !out_page) {
    if (in_page)
      MmFreePage(in_page);
    if (out_page)
      MmFreePage(out_page);
    return TBS_E_INTERNAL_ERROR;
  }
  memcpy(HalPhysmap(in_page), command, size);
  ULONG cap = *result_size < PAGE_SIZE ? *result_size : PAGE_SIZE;
  ULONG64 got = 0;
  ULONG64 hc = HalHypercallUnlocked(MIME_HC_TPM, MIME_TPM_OP_SUBMIT, in_page,
                                    size, out_page, cap, 0, &got);
  ULONG ret = TBS_E_IOERROR;
  if (hc == MIME_HC_STATUS_OK && got <= cap) {
    memcpy(result, HalPhysmap(out_page), (SIZE_T)got);
    *result_size = (ULONG)got;
    ret = TBS_SUCCESS;
  }
  else if (hc == MIME_HC_STATUS_NO_MEMORY) {
    *result_size = (ULONG)got;
    ret = TBS_E_INSUFFICIENT_BUFFER;
  }
  MmFreePage(in_page);
  MmFreePage(out_page);
  return ret;
}

static ULONG NTAPI tbs_get_tcg_log(PVOID context, PUCHAR log, PULONG size)
{
  (void)context;
  if (!size)
    return TBS_E_INVALID_OUTPUT_POINTER;
  if (!tbs_tpm_present())
    return TBS_E_TPM_NOT_FOUND;
  if (!HalBootInfo->tpm_wbcl_phys || !HalBootInfo->tpm_wbcl_size) {
    *size = 0;
    return TBS_E_NO_EVENT_LOG;
  }
  ULONG needed = (ULONG)HalBootInfo->tpm_wbcl_size;
  ULONG cap = *size;
  *size = needed;
  if (!log)
    return TBS_SUCCESS;
  if (cap < needed)
    return TBS_E_INSUFFICIENT_BUFFER;
  memcpy(log, HalPhysmap(HalBootInfo->tpm_wbcl_phys), needed);
  return TBS_SUCCESS;
}

static ULONG NTAPI tbs_get_owner_auth(PVOID context, ULONG type, PUCHAR buf,
                                      PULONG len)
{
  (void)context;
  (void)type;
  (void)buf;
  if (!len)
    return TBS_E_INVALID_OUTPUT_POINTER;
  *len = 0;
  return TBS_E_OWNERAUTH_NOT_FOUND;
}

static ULONG NTAPI tbs_physical_presence_command(PVOID context,
                                                 const UCHAR *input,
                                                 ULONG input_size,
                                                 PUCHAR output,
                                                 PULONG output_size)
{
  if (!input)
    return TBS_E_BAD_PARAMETER;
  if (!output || !output_size)
    return TBS_E_INVALID_OUTPUT_POINTER;
  if (input_size > 0x40000 || *output_size > 0x40000)
    return TBS_E_BUFFER_TOO_LARGE;
  return tbs_km_context_valid(context) ? TBS_SUCCESS : TBS_E_INVALID_CONTEXT;
}

static ULONG NTAPI tbs_revoke_attestation(void)
{
  return TBS_SUCCESS;
}

static ULONG NTAPI tbs_create_windows_key(ULONG key)
{
  if (key != 0x81000001u && key != 0x81010001u)
    return TBS_E_BAD_PARAMETER;
  return TBS_SUCCESS;
}

static ULONG NTAPI tbs_test_stub(PVOID a, PVOID b)
{
  (void)a;
  (void)b;
  return TBS_SUCCESS;
}

#define TDI_PNP_HANDLE_MAGIC 0x54444950u

typedef struct _TDI_PNP_HANDLE {
  ULONG Magic;
  ULONG Size;
} TDI_PNP_HANDLE;

static NTSTATUS NTAPI tdi_register_pnp_handlers(PVOID client_interface,
                                                ULONG size,
                                                PHANDLE binding_handle)
{
  if (!client_interface || !binding_handle || size < 0x10)
    return STATUS_INVALID_PARAMETER;
  TDI_PNP_HANDLE *h =
    ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*h), KI_TAG('T', 'd', 'i', 'P'));
  if (!h)
    return STATUS_INSUFFICIENT_RESOURCES;
  h->Magic = TDI_PNP_HANDLE_MAGIC;
  h->Size = size;
  *binding_handle = (HANDLE)h;
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI tdi_deregister_pnp_handlers(HANDLE binding_handle)
{
  if (!binding_handle || !MmIsAddressValid(binding_handle))
    return STATUS_INVALID_PARAMETER;
  TDI_PNP_HANDLE *h = (TDI_PNP_HANDLE *)binding_handle;
  if (h->Magic == TDI_PNP_HANDLE_MAGIC) {
    h->Magic = 0;
    ExFreePool(h);
  }
  return STATUS_SUCCESS;
}

static NTSTATUS NTAPI tdi_enumerate_addresses(HANDLE binding_handle)
{
  if (!binding_handle)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

static const MIME_SYSIMAGE_CALL g_tbs_sys_calls[] = {
  {"tbs.sys", "Tbsi_GetDeviceInfo", tbs_get_device_info, nullptr},
  {"tbs.sys", "Tbsi_Is_Tpm_Present", tbs_is_tpm_present, nullptr},
  {"tbs.sys", "Tbsi_Context_Create", tbs_context_create, nullptr},
  {"tbs.sys", "Tbsi_Tpm_Vendor_Maintenance_Mode", tbs_context_create, nullptr},
  {"tbs.sys", "Tbsip_Context_Close", tbs_context_close, nullptr},
  {"tbs.sys", "Tbsip_Cancel_Commands", tbs_cancel_commands, nullptr},
  {"tbs.sys", "Tbsip_Submit_Command", tbs_submit_command, nullptr},
  {"tbs.sys", "Tbsip_Submit_Command_NonBlocking", tbs_submit_command, nullptr},
  {"tbs.sys", "Tbsi_Get_TCG_Log", tbs_get_tcg_log, nullptr},
  {"tbs.sys", "Tbsi_Get_OwnerAuth", tbs_get_owner_auth, nullptr},
  {"tbs.sys", "Tbsi_Physical_Presence_Command", tbs_physical_presence_command,
   nullptr},
  {"tbs.sys", "Tbsi_Revoke_Attestation", tbs_revoke_attestation, nullptr},
  {"tbs.sys", "Tbsi_Create_Windows_Key", tbs_create_windows_key, nullptr},
  {"tbs.sys", "Tbsi_TestInterruptInformation", tbs_test_stub, nullptr},
  {"tbs.sys", "Tbsi_TestMorBit", tbs_test_stub, nullptr},
  {"TDI.SYS", "TdiRegisterPnPHandlers", tdi_register_pnp_handlers, nullptr},
  {"TDI.SYS", "TdiDeregisterPnPHandlers", tdi_deregister_pnp_handlers, nullptr},
  {"TDI.SYS", "TdiEnumerateAddresses", tdi_enumerate_addresses, nullptr},
};

void IopInitializeTpm(void)
{
    MiRegisterSystemImageCalls(g_tbs_sys_calls, RTL_NUMBER_OF(g_tbs_sys_calls));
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
