#include "../ntos.h"

#define IOCTL_MOUNTMGR_QUERY_POINTS 0x6D0008
#define IOCTL_MOUNTMGR_QUERY_DOS_VOLUME_PATH 0x6D0030
#define IOCTL_MOUNTMGR_QUERY_DOS_VOLUME_PATHS 0x6D0034

#define POINT_SIZE 24 /* MOUNTMGR_MOUNT_POINT: three offsets and lengths of names. */

static NTSTATUS complete(PIRP irp, NTSTATUS status, ULONG_PTR information)
{
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = information;
    IofCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

/*
 * Volume 1 is C:, volume 2 is the letterless EFI System Partition, and mounted
 * host drives use letter L - 'A'.
 */

static WCHAR volume_letter(ULONG number)
{
  if (number == 1)
    return L'C';
  if (number >= MIME_FS_DRIVE_FIRST - 'A' &&
      number <= MIME_FS_DRIVE_LAST - 'A')
    return (WCHAR)(L'A' + number);
  return 0;
}

static BOOLEAN volume_known(ULONG number)
{
  return number == 2 || volume_letter(number) != 0;
}

static BOOLEAN name_exists(PCWSTR path)
{
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, path);
    PVOID object = nullptr;
    if (!NT_SUCCESS(ObReferenceObjectByName(&name, OBJ_CASE_INSENSITIVE, nullptr, 0, nullptr, KernelMode, nullptr,
                                            &object)))
        return FALSE;
    ObDereferenceObject(object);
    return TRUE;
}

/* the device of a host drive outlives the drive, so an unplugged one is told by its letter being gone. */
static BOOLEAN volume_present(ULONG number)
{
    WCHAR path[40];
    _snwprintf(path, RTL_NUMBER_OF(path), L"\\Device\\HarddiskVolume%u", number);
    if (!name_exists(path))
        return FALSE;
    if (number <= 2)
        return TRUE;
    _snwprintf(path, RTL_NUMBER_OF(path), L"\\GLOBAL??\\%c:", volume_letter(number));
    return name_exists(path);
}

static void derive_volume_guid(WCHAR letter, GUID *guid)
{
    UCHAR b[16];
    memcpy(b, HalBootInfo->system_uuid, 16);
    for (ULONG i = 0; i < 16; i++)
        b[i] ^= (UCHAR)(letter * 37u + i * 17u + 0x5Au);
    b[6] = (UCHAR)((b[6] & 0x0Fu) | 0x40u);
    b[8] = (UCHAR)((b[8] & 0x3Fu) | 0x80u);
    memcpy(guid, b, 16);
}

void MountVolumeGuid(WCHAR letter, GUID *guid)
{
  if (letter >= L'a' && letter <= L'z')
    letter = (WCHAR)(letter - L'a' + L'A');
  if (letter == L'C') {
    MimeGptPartGuid(&HalBootInfo->drive, 4, (uint8_t *)guid);
    return;
  }
  derive_volume_guid(letter, guid);
}

static void volume_guid(ULONG number, GUID *guid)
{
  if (number == 2) {
    MimeGptPartGuid(&HalBootInfo->drive, 2, (uint8_t *)guid);
    return;
  }
  MountVolumeGuid(volume_letter(number), guid);
}

static ULONG volume_unique_id(ULONG number, UCHAR out[24])
{
  memcpy(out, "DMIO:ID:", 8);
  GUID guid;
  volume_guid(number, &guid);
  memcpy(out + 8, &guid, sizeof(guid));
  return 24;
}

ULONG MountVolumeUniqueId(WCHAR letter, UCHAR out[24])
{
  memcpy(out, "DMIO:ID:", 8);
  GUID guid;
  MountVolumeGuid(letter, &guid);
  memcpy(out + 8, &guid, sizeof(guid));
  return 24;
}

static ULONG put_text(WCHAR *out, PCWSTR format, ULONG a)
{
  return (ULONG)_snwprintf(out, 64, format, a);
}

static ULONG volume_name_link(ULONG number, WCHAR *out)
{
  GUID g;
  volume_guid(number, &g);
  return (ULONG)_snwprintf(
    out, 64,
    L"\\??\\Volume{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
    g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2],
    g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
}

static ULONG volume_of(const WCHAR *name, ULONG chars)
{
  WCHAR text[80];
  if (!chars || chars >= RTL_NUMBER_OF(text))
    return 0;
  memcpy(text, name, chars * sizeof(WCHAR));
  text[chars] = 0;
  for (ULONG n = 1; n < 32; n++) {
    if (!volume_known(n) || !volume_present(n))
      continue;
    WCHAR probe[64];
    put_text(probe, L"\\Device\\HarddiskVolume%u", n);
    if (!_wcsicmp(text, probe))
      return n;
    WCHAR letter = volume_letter(n);
    if (letter) {
      _snwprintf(probe, RTL_NUMBER_OF(probe), L"\\DosDevices\\%c:", letter);
      if (!_wcsicmp(text, probe))
        return n;
      _snwprintf(probe, RTL_NUMBER_OF(probe), L"\\??\\%c:", letter);
      if (!_wcsicmp(text, probe))
        return n;
    }
    volume_name_link(n, probe);
    if (!_wcsicmp(text, probe))
      return n;
  }
  return 0;
}

static NTSTATUS dos_volume_path(PIRP irp, PIO_STACK_LOCATION stack)
{
  ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
  ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
  PUCHAR buf = irp->AssociatedIrp.SystemBuffer;
  if (in_len < sizeof(USHORT) || in_len < sizeof(USHORT) + *(PUSHORT)buf ||
      out_len < sizeof(ULONG))
    return complete(irp, STATUS_INVALID_PARAMETER, 0);
  ULONG volume =
    volume_of((const WCHAR *)(buf + sizeof(USHORT)),
              *(PUSHORT)buf / sizeof(WCHAR));
  if (!volume)
    return complete(irp, STATUS_OBJECT_NAME_NOT_FOUND, 0);
  WCHAR letter = volume_letter(volume);
  if (!letter) {
    static const WCHAR empty = 0;
    *(PULONG)buf = sizeof(empty);
    if (out_len < sizeof(ULONG) + sizeof(empty))
      return complete(irp, STATUS_BUFFER_OVERFLOW, sizeof(ULONG));
    memcpy(buf + sizeof(ULONG), &empty, sizeof(empty));
    return complete(irp, STATUS_SUCCESS, sizeof(ULONG) + sizeof(empty));
  }
  const WCHAR paths[4] = {letter, L':', 0, 0};
  *(PULONG)buf = sizeof(paths);
  if (out_len < sizeof(ULONG) + sizeof(paths))
    return complete(irp, STATUS_BUFFER_OVERFLOW, sizeof(ULONG));
  memcpy(buf + sizeof(ULONG), paths, sizeof(paths));
  return complete(irp, STATUS_SUCCESS, sizeof(ULONG) + sizeof(paths));
}

typedef struct POINT_NAMES {
    WCHAR Link[64];
    ULONG LinkChars;
} POINT_NAMES;

/*
 * MOUNTMGR_MOUNT_POINT in, the points that match it out. asked by its link it is one point, laid out as the link, the
 * unique id, the device name; asked by the device it is every link of the volume, the letter then the volume name,
 * after the one unique id and device name they share. an input that names nothing asks for the points of every
 * volume, which is how kernelbase lists the volumes for FindFirstVolume.
 */
static NTSTATUS query_points(PIRP irp, PIO_STACK_LOCATION stack)
{
    ULONG in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
    PUCHAR buf = irp->AssociatedIrp.SystemBuffer;
    if (in_len < POINT_SIZE || out_len < 8 + POINT_SIZE)
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
    ULONG link_offset = *(PULONG)buf, device_offset = *(PULONG)(buf + 16);
    USHORT link_length = *(PUSHORT)(buf + 4), device_length = *(PUSHORT)(buf + 20);
    if ((link_length && (link_offset > in_len || link_length > in_len - link_offset)) ||
        (device_length && (device_offset > in_len || device_length > in_len - device_offset)))
        return complete(irp, STATUS_INVALID_PARAMETER, 0);
    BOOLEAN by_link = link_length != 0;
    ULONG volumes[32], volume_count = 0;
    if (!link_length && !device_length) {
      for (ULONG n = 1; n < 32; n++) {
        if (volume_known(n) && volume_present(n))
          volumes[volume_count++] = n;
      }
    }
    else {
      ULONG volume = by_link
        ? volume_of((const WCHAR *)(buf + link_offset),
                    link_length / sizeof(WCHAR))
        : volume_of((const WCHAR *)(buf + device_offset),
                    device_length / sizeof(WCHAR));
      if (volume)
        volumes[volume_count++] = volume;
    }
    if (!volume_count)
      return complete(irp, STATUS_OBJECT_NAME_NOT_FOUND, 0);
    ULONG count = 0;
    for (ULONG v = 0; v < volume_count; v++)
      count += (!by_link && volume_letter(volumes[v])) ? 2 : 1;
    ULONG size = 8 + count * POINT_SIZE;
    for (ULONG pass = 0; pass < 2; pass++) {
      ULONG at = 8 + count * POINT_SIZE;
      PUCHAR point = buf + 8;
      for (ULONG v = 0; v < volume_count; v++) {
        WCHAR letter = volume_letter(volumes[v]), device[40];
        ULONG device_chars =
          put_text(device, L"\\Device\\HarddiskVolume%u", volumes[v]);
        UCHAR id[24];
        ULONG id_bytes = volume_unique_id(volumes[v], id);
        POINT_NAMES links[2];
        ULONG nlinks = 0;
        if (letter) {
          links[nlinks].LinkChars =
            (ULONG)_snwprintf(links[nlinks].Link, 64,
                              L"\\DosDevices\\%c:", letter);
          nlinks++;
          if (!by_link) {
            links[nlinks].LinkChars =
              volume_name_link(volumes[v], links[nlinks].Link);
            nlinks++;
          }
        }
        else {
          links[nlinks].LinkChars =
            volume_name_link(volumes[v], links[nlinks].Link);
          nlinks++;
        }
        ULONG link_at[2] = {}, id_at, device_at;
        if (by_link) {
          link_at[0] = at;
          at += links[0].LinkChars * sizeof(WCHAR);
        }
        id_at = at;
        at += id_bytes;
        device_at = at;
        at += device_chars * sizeof(WCHAR);
        for (ULONG i = 0; i < nlinks && !by_link; i++) {
          link_at[i] = at;
          at += links[i].LinkChars * sizeof(WCHAR);
        }
        if (!pass)
          continue;
        memcpy(buf + id_at, id, id_bytes);
        memcpy(buf + device_at, device, device_chars * sizeof(WCHAR));
        for (ULONG i = 0; i < nlinks; i++, point += POINT_SIZE) {
          memcpy(buf + link_at[i], links[i].Link,
                 links[i].LinkChars * sizeof(WCHAR));
          *(PULONG)point = link_at[i];
          *(PUSHORT)(point + 4) =
            (USHORT)(links[i].LinkChars * sizeof(WCHAR));
          *(PULONG)(point + 8) = id_at;
          *(PUSHORT)(point + 12) = (USHORT)id_bytes;
          *(PULONG)(point + 16) = device_at;
          *(PUSHORT)(point + 20) = (USHORT)(device_chars * sizeof(WCHAR));
        }
      }
      if (pass)
        break;
      size = at;
      *(PULONG)buf = size;
      *(PULONG)(buf + 4) = count;
      if (out_len < size)
        return complete(irp, STATUS_BUFFER_OVERFLOW, 8);
      memset(buf + 8, 0, count * POINT_SIZE);
    }
    return complete(irp, STATUS_SUCCESS, size);
}

static NTSTATUS NTAPI mountmgr_create_close(PDEVICE_OBJECT device, PIRP irp)
{
    return complete(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS NTAPI mountmgr_control(PDEVICE_OBJECT device, PIRP irp)
{
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    switch (stack->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_MOUNTMGR_QUERY_POINTS:
        return query_points(irp, stack);
    case IOCTL_MOUNTMGR_QUERY_DOS_VOLUME_PATH:
    case IOCTL_MOUNTMGR_QUERY_DOS_VOLUME_PATHS:
        return dos_volume_path(irp, stack);
    default:
        return complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
    }
}

static NTSTATUS NTAPI MountMgrEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    driver->MajorFunction[IRP_MJ_CREATE] = mountmgr_create_close;
    driver->MajorFunction[IRP_MJ_CLOSE] = mountmgr_create_close;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = mountmgr_control;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\MountPointManager");
    PDEVICE_OBJECT device;
    NTSTATUS status = IoCreateDevice(driver, 0, &name, 0x4D /* FILE_DEVICE_MOUNTMGR */, 0, FALSE, &device);
    if (NT_SUCCESS(status)) {
        device->Flags &= ~DO_DEVICE_INITIALIZING;
        UNICODE_STRING link = RTL_CONSTANT_STRING(L"\\GLOBAL??\\MountPointManager");
        IoCreateSymbolicLink(&link, &name);
    }
    return status;
}

void IopInitializeMountManager(void)
{
    NTSTATUS status = IoCreateDriver(L"\\Driver\\mountmgr", MountMgrEntry, nullptr);
    if (!NT_SUCCESS(status))
        KiLogPrintf("mountmgr failed to start: %08x", status);
}
