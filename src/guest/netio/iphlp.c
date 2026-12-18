#include <mime/ddk.h>
#include <mime/nsi.h>
#include "rtl.h"

#define NETIO_MIB_TAG 'paLN'
#define NETIO_TMP_TAG 'piLN'

#define IF_MAX_STRING_SIZE 256
#define IF_MAX_PHYS_ADDRESS_LENGTH 32

#define STATUS_MORE_ENTRIES ((NTSTATUS)0x00000105L)
#define STATUS_INTEGER_OVERFLOW ((NTSTATUS)0xC0000095L)

typedef ULONG NET_IFINDEX, *PNET_IFINDEX;

typedef union _NET_LUID_LH {
  ULONG64 Value;
  struct {
    ULONG64 Reserved : 24;
    ULONG64 NetLuidIndex : 24;
    ULONG64 IfType : 16;
  } Info;
} NET_LUID, *PNET_LUID;

typedef enum _MIB_IF_TABLE_LEVEL {
  MibIfTableNormal = 0,
  MibIfTableRaw = 1,
  MibIfTableNormalWithoutStatistics = 2,
} MIB_IF_TABLE_LEVEL;

typedef enum _MIB_IF_ENTRY_LEVEL {
  MibIfEntryNormal = 0,
  MibIfEntryNormalWithoutStatistics = 2,
} MIB_IF_ENTRY_LEVEL;

typedef struct _MIB_IF_ROW2 {
  NET_LUID InterfaceLuid;
  NET_IFINDEX InterfaceIndex;
  GUID InterfaceGuid;
  WCHAR Alias[IF_MAX_STRING_SIZE + 1];
  WCHAR Description[IF_MAX_STRING_SIZE + 1];
  ULONG PhysicalAddressLength;
  UCHAR PhysicalAddress[IF_MAX_PHYS_ADDRESS_LENGTH];
  UCHAR PermanentPhysicalAddress[IF_MAX_PHYS_ADDRESS_LENGTH];
  ULONG Mtu;
  ULONG Type;
  ULONG TunnelType;
  ULONG MediaType;
  ULONG PhysicalMediumType;
  ULONG AccessType;
  ULONG DirectionType;
  struct {
    BOOLEAN HardwareInterface : 1;
    BOOLEAN FilterInterface : 1;
    BOOLEAN ConnectorPresent : 1;
    BOOLEAN NotAuthenticated : 1;
    BOOLEAN NotMediaConnected : 1;
    BOOLEAN Paused : 1;
    BOOLEAN LowPower : 1;
    BOOLEAN EndPointInterface : 1;
  } InterfaceAndOperStatusFlags;
  ULONG OperStatus;
  ULONG AdminStatus;
  ULONG MediaConnectState;
  GUID NetworkGuid;
  ULONG ConnectionType;
  ULONG64 TransmitLinkSpeed;
  ULONG64 ReceiveLinkSpeed;
  ULONG64 InOctets;
  ULONG64 InUcastPkts;
  ULONG64 InNUcastPkts;
  ULONG64 InDiscards;
  ULONG64 InErrors;
  ULONG64 InUnknownProtos;
  ULONG64 InUcastOctets;
  ULONG64 InMulticastOctets;
  ULONG64 InBroadcastOctets;
  ULONG64 OutOctets;
  ULONG64 OutUcastPkts;
  ULONG64 OutNUcastPkts;
  ULONG64 OutDiscards;
  ULONG64 OutErrors;
  ULONG64 OutUcastOctets;
  ULONG64 OutMulticastOctets;
  ULONG64 OutBroadcastOctets;
  ULONG64 OutQLen;
} MIB_IF_ROW2, *PMIB_IF_ROW2;

typedef struct _MIB_IF_TABLE2 {
  ULONG NumEntries;
  MIB_IF_ROW2 Table[1];
} MIB_IF_TABLE2, *PMIB_IF_TABLE2;

MIME_STATIC_ASSERT(sizeof(MIB_IF_ROW2) == 1352, "MIB_IF_ROW2 size");
MIME_FIELD_AT(MIB_IF_ROW2, PhysicalAddressLength, 1056);
MIME_FIELD_AT(MIB_IF_ROW2, Mtu, 1124);
MIME_FIELD_AT(MIB_IF_ROW2, InterfaceAndOperStatusFlags, 1152);
MIME_FIELD_AT(MIB_IF_ROW2, TransmitLinkSpeed, 1192);
MIME_FIELD_AT(MIB_IF_TABLE2, Table, 8);

static const NSI_MODULEID g_ndis_module = {
  sizeof(NSI_MODULEID),
  0,
  1,
  {
    0xEB004A11, 0x9B1A, 0x11D4,
    {0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xBC}
  }
};

static NTSTATUS open_nsi(HANDLE *out)
{
  UNICODE_STRING name;
  RtlInitUnicodeString(&name, MIME_NSI_DEVICE);

  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(
    &oa, &name, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, nullptr, nullptr
  );

  IO_STATUS_BLOCK iosb = {};
  return ZwCreateFile(
    out,
    GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE,
    &oa,
    &iosb,
    nullptr,
    0,
    FILE_SHARE_READ | FILE_SHARE_WRITE,
    FILE_OPEN,
    0,
    nullptr,
    0
  );
}

static NTSTATUS nsi_ioctl(HANDLE handle, ULONG code, PVOID buf, ULONG len)
{
  HANDLE ev = nullptr;
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, nullptr, OBJ_KERNEL_HANDLE, nullptr, nullptr);

  NTSTATUS status = ZwCreateEvent(
    &ev, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE
  );
  if (!NT_SUCCESS(status)) {
    return status;
  }

  IO_STATUS_BLOCK iosb = {};
  status = ZwDeviceIoControlFile(
    handle, ev, nullptr, nullptr, &iosb, code, buf, len, buf, len
  );
  if (status == STATUS_PENDING) {
    ZwWaitForSingleObject(ev, FALSE, nullptr);
    status = iosb.Status;
  }

  ZwClose(ev);
  return status;
}

static NTSTATUS nsi_get_parameter(
  ULONG table,
  const void *key,
  ULONG key_size,
  ULONG param_type,
  void *data,
  ULONG data_size,
  ULONG data_offset
)
{
  HANDLE h = nullptr;
  NTSTATUS status = open_nsi(&h);
  if (!NT_SUCCESS(status)) {
    return status;
  }

  NSI_GET_PARAMETER req = {};
  req.Module = (ULONG64)(ULONG_PTR)&g_ndis_module;
  req.Table = table;
  req.Store = NSI_STORE_ACTIVE;
  req.Action = 1;
  req.Key = (ULONG64)(ULONG_PTR)key;
  req.KeySize = key_size;
  req.Type = param_type;
  req.Data = (ULONG64)(ULONG_PTR)data;
  req.DataSize = data_size;
  req.DataOffset = data_offset;

  status = nsi_ioctl(h, IOCTL_NSI_GET_PARAMETER, &req, sizeof(req));
  ZwClose(h);
  return status;
}

static NTSTATUS nsi_get_all(
  ULONG table,
  const void *key,
  ULONG key_size,
  void *rw,
  ULONG rw_size,
  void *dynamic,
  ULONG dynamic_size,
  void *fixed,
  ULONG fixed_size
)
{
  HANDLE h = nullptr;
  NTSTATUS status = open_nsi(&h);
  if (!NT_SUCCESS(status)) {
    return status;
  }

  NSI_GET_ALL_PARAMETERS req = {};
  req.Module = (ULONG64)(ULONG_PTR)&g_ndis_module;
  req.Table = table;
  req.Store = NSI_STORE_ACTIVE;
  req.Action = 1;
  req.Key = (ULONG64)(ULONG_PTR)key;
  req.KeySize = key_size;
  req.Rw = (ULONG64)(ULONG_PTR)rw;
  req.RwSize = rw_size;
  req.Dynamic = (ULONG64)(ULONG_PTR)dynamic;
  req.DynamicSize = dynamic_size;
  req.Static = (ULONG64)(ULONG_PTR)fixed;
  req.StaticSize = fixed_size;

  status = nsi_ioctl(h, IOCTL_NSI_GET_ALL_PARAMETERS, &req, sizeof(req));
  ZwClose(h);
  return status;
}

static void *alloc_zero(SIZE_T size, ULONG tag)
{
  void *p = ExAllocatePool2(POOL_FLAG_NON_PAGED, size ? size : 1, tag);
  if (p) {
    memset(p, 0, size ? size : 1);
  }
  return p;
}

static NTSTATUS nsi_enumerate(
  ULONG table,
  ULONG key_size,
  ULONG rw_size,
  ULONG dynamic_size,
  ULONG fixed_size,
  void **keys_out,
  void **rw_out,
  void **dynamic_out,
  void **fixed_out,
  ULONG *count_out
)
{
  *keys_out = nullptr;
  if (rw_out) {
    *rw_out = nullptr;
  }
  if (dynamic_out) {
    *dynamic_out = nullptr;
  }
  if (fixed_out) {
    *fixed_out = nullptr;
  }
  *count_out = 0;

  HANDLE h = nullptr;
  NTSTATUS status = open_nsi(&h);
  if (!NT_SUCCESS(status)) {
    return status;
  }

  ULONG capacity = 0;
  for (ULONG attempt = 0; attempt < 4; attempt++) {
    if (!capacity) {
      NSI_ENUMERATE_ALL probe = {};
      probe.Module = (ULONG64)(ULONG_PTR)&g_ndis_module;
      probe.Table = table;
      probe.Store = NSI_STORE_ACTIVE;
      probe.Action = 1;

      status = nsi_ioctl(h, IOCTL_NSI_ENUMERATE_ALL, &probe, sizeof(probe));
      if (!NT_SUCCESS(status)) {
        break;
      }

      capacity = (ULONG)probe.Count;
      if (!capacity) {
        status = STATUS_SUCCESS;
        break;
      }
    }

    ULONG64 stride = (ULONG64)key_size + rw_size + dynamic_size + fixed_size;
    if (stride * capacity > 0xFFFFFFFFull) {
      status = STATUS_INTEGER_OVERFLOW;
      break;
    }

    void *keys = alloc_zero((SIZE_T)capacity * key_size, NETIO_TMP_TAG);
    void *rw = (rw_out && rw_size)
      ? alloc_zero((SIZE_T)capacity * rw_size, NETIO_TMP_TAG)
      : nullptr;
    void *dyn = (dynamic_out && dynamic_size)
      ? alloc_zero((SIZE_T)capacity * dynamic_size, NETIO_TMP_TAG)
      : nullptr;
    void *fix = (fixed_out && fixed_size)
      ? alloc_zero((SIZE_T)capacity * fixed_size, NETIO_TMP_TAG)
      : nullptr;

    if (
      !keys ||
      (rw_out && rw_size && !rw) ||
      (dynamic_out && dynamic_size && !dyn) ||
      (fixed_out && fixed_size && !fix)
    ) {
      if (keys) {
        ExFreePoolWithTag(keys, NETIO_TMP_TAG);
      }
      if (rw) {
        ExFreePoolWithTag(rw, NETIO_TMP_TAG);
      }
      if (dyn) {
        ExFreePoolWithTag(dyn, NETIO_TMP_TAG);
      }
      if (fix) {
        ExFreePoolWithTag(fix, NETIO_TMP_TAG);
      }
      status = STATUS_INSUFFICIENT_RESOURCES;
      break;
    }

    NSI_ENUMERATE_ALL req = {};
    req.Module = (ULONG64)(ULONG_PTR)&g_ndis_module;
    req.Table = table;
    req.Store = NSI_STORE_ACTIVE;
    req.Action = 1;
    req.Key = (ULONG64)(ULONG_PTR)keys;
    req.KeySize = key_size;
    req.Rw = (ULONG64)(ULONG_PTR)rw;
    req.RwSize = rw ? rw_size : 0;
    req.Dynamic = (ULONG64)(ULONG_PTR)dyn;
    req.DynamicSize = dyn ? dynamic_size : 0;
    req.Static = (ULONG64)(ULONG_PTR)fix;
    req.StaticSize = fix ? fixed_size : 0;
    req.Count = capacity;

    status = nsi_ioctl(h, IOCTL_NSI_ENUMERATE_ALL, &req, sizeof(req));
    if (status == STATUS_MORE_ENTRIES) {
      ExFreePoolWithTag(keys, NETIO_TMP_TAG);
      if (rw) {
        ExFreePoolWithTag(rw, NETIO_TMP_TAG);
      }
      if (dyn) {
        ExFreePoolWithTag(dyn, NETIO_TMP_TAG);
      }
      if (fix) {
        ExFreePoolWithTag(fix, NETIO_TMP_TAG);
      }
      capacity = req.Count > capacity ? (ULONG)req.Count : capacity * 2;
      continue;
    }

    if (!NT_SUCCESS(status)) {
      ExFreePoolWithTag(keys, NETIO_TMP_TAG);
      if (rw) {
        ExFreePoolWithTag(rw, NETIO_TMP_TAG);
      }
      if (dyn) {
        ExFreePoolWithTag(dyn, NETIO_TMP_TAG);
      }
      if (fix) {
        ExFreePoolWithTag(fix, NETIO_TMP_TAG);
      }
      break;
    }

    *keys_out = keys;
    if (rw_out) {
      *rw_out = rw;
    }
    if (dynamic_out) {
      *dynamic_out = dyn;
    }
    if (fixed_out) {
      *fixed_out = fix;
    }
    *count_out = (ULONG)req.Count;
    status = STATUS_SUCCESS;
    break;
  }

  if (status == STATUS_MORE_ENTRIES) {
    status = STATUS_BUFFER_TOO_SMALL;
  }

  ZwClose(h);
  return status;
}

static void copy_counted_string(WCHAR *dst, const NSI_COUNTED_STRING *src)
{
  ULONG chars = src->Length / sizeof(WCHAR);
  if (chars > IF_MAX_STRING_SIZE) {
    chars = IF_MAX_STRING_SIZE;
  }
  if (chars) {
    memcpy(dst, src->String, chars * sizeof(WCHAR));
  }
  dst[chars] = 0;
}

static void copy_physical_address(
  UCHAR *dst,
  ULONG *len_out,
  const NSI_PHYSICAL_ADDRESS *src
)
{
  ULONG len = src->Length;
  if (len > IF_MAX_PHYS_ADDRESS_LENGTH) {
    len = IF_MAX_PHYS_ADDRESS_LENGTH;
  }
  if (len_out) {
    *len_out = len;
  }
  if (len) {
    memcpy(dst, src->Address, len);
  }
}

static void fill_if_row2_full(
  MIB_IF_ROW2 *row,
  ULONG64 luid,
  const NSI_NDIS_IFINFO_RW *rw,
  const NSI_NDIS_IFINFO_DYNAMIC *dyn,
  const NSI_NDIS_IFINFO_STATIC *fix
)
{
  memset(row, 0, sizeof(*row));
  row->InterfaceLuid.Value = luid;
  row->InterfaceIndex = fix->Index;
  row->InterfaceGuid = fix->Guid;
  copy_counted_string(row->Alias, &rw->Alias);
  copy_counted_string(row->Description, &fix->Description);
  copy_physical_address(
    row->PhysicalAddress, &row->PhysicalAddressLength, &rw->PhysicalAddress
  );
  copy_physical_address(
    row->PermanentPhysicalAddress, nullptr, &fix->PermanentPhysicalAddress
  );
  row->Mtu = dyn->Mtu;
  row->Type = fix->Type;
  row->TunnelType = 0;
  row->MediaType = fix->MediaType;
  row->PhysicalMediumType = fix->PhysicalMediumType;
  row->AccessType = fix->AccessType;
  row->DirectionType = fix->DirectionType;
  row->InterfaceAndOperStatusFlags.HardwareInterface = (fix->Flags & 1u) != 0;
  row->InterfaceAndOperStatusFlags.FilterInterface = (fix->Flags & 2u) != 0;
  row->InterfaceAndOperStatusFlags.ConnectorPresent = fix->ConnectorPresent != 0;
  row->InterfaceAndOperStatusFlags.NotAuthenticated = (dyn->Flags & 1u) != 0;
  row->InterfaceAndOperStatusFlags.NotMediaConnected = (dyn->Flags & 2u) != 0;
  row->InterfaceAndOperStatusFlags.Paused = (dyn->Flags & 4u) != 0;
  row->InterfaceAndOperStatusFlags.LowPower = (dyn->Flags & 8u) != 0;
  row->InterfaceAndOperStatusFlags.EndPointInterface = (fix->Flags & 4u) != 0;
  row->OperStatus = dyn->OperStatus;
  row->AdminStatus = rw->AdminStatus;
  row->MediaConnectState = dyn->MediaConnectState;
  row->NetworkGuid = rw->NetworkGuid;
  row->ConnectionType = fix->ConnectionType;
  row->TransmitLinkSpeed = dyn->TransmitSpeed;
  row->ReceiveLinkSpeed = dyn->ReceiveSpeed;
  row->InOctets = dyn->InOctets;
  row->InUcastPkts = dyn->InUcastPkts;
  row->InNUcastPkts = dyn->InMulticastPkts + dyn->InBroadcastPkts;
  row->InDiscards = dyn->InDiscards;
  row->InErrors = dyn->InErrors;
  row->InUcastOctets = dyn->InUcastOctets;
  row->InMulticastOctets = dyn->InMulticastOctets;
  row->InBroadcastOctets = dyn->InBroadcastOctets;
  row->OutOctets = dyn->OutOctets;
  row->OutUcastPkts = dyn->OutUcastPkts;
  row->OutNUcastPkts = dyn->OutMulticastPkts + dyn->OutBroadcastPkts;
  row->OutDiscards = dyn->OutDiscards;
  row->OutErrors = dyn->OutErrors;
  row->OutUcastOctets = dyn->OutUcastOctets;
  row->OutMulticastOctets = dyn->OutMulticastOctets;
  row->OutBroadcastOctets = dyn->OutBroadcastOctets;
}

static void fill_if_row2_nostats(
  MIB_IF_ROW2 *row,
  ULONG64 luid,
  const NSI_NDIS_INTERFACE_DYNAMIC *dyn,
  const NSI_NDIS_INTERFACE_STATIC *fix
)
{
  memset(row, 0, sizeof(*row));
  row->InterfaceLuid.Value = luid;
  row->InterfaceIndex = fix->Index;
  row->InterfaceGuid = fix->Guid;
  copy_counted_string(row->Alias, &dyn->Alias);
  copy_counted_string(row->Description, &fix->Description);
  copy_physical_address(
    row->PhysicalAddress, &row->PhysicalAddressLength, &dyn->PhysicalAddress
  );
  copy_physical_address(
    row->PermanentPhysicalAddress, nullptr, &dyn->PermanentPhysicalAddress
  );
  row->Mtu = dyn->Mtu;
  row->Type = fix->Type;
  row->TunnelType = 0;
  row->MediaType = fix->MediaType;
  row->PhysicalMediumType = fix->PhysicalMediumType;
  row->AccessType = fix->AccessType;
  row->DirectionType = fix->DirectionType;
  row->InterfaceAndOperStatusFlags.HardwareInterface = (fix->Flags & 1u) != 0;
  row->InterfaceAndOperStatusFlags.FilterInterface = (fix->Flags & 2u) != 0;
  row->InterfaceAndOperStatusFlags.ConnectorPresent = fix->ConnectorPresent != 0;
  row->InterfaceAndOperStatusFlags.NotAuthenticated = (dyn->Flags & 1u) != 0;
  row->InterfaceAndOperStatusFlags.NotMediaConnected =
    (dyn->Flags & 2u) != 0 || dyn->MediaConnectState == 2u;
  row->InterfaceAndOperStatusFlags.Paused = (dyn->Flags & 4u) != 0;
  row->InterfaceAndOperStatusFlags.LowPower = (dyn->Flags & 8u) != 0;
  row->InterfaceAndOperStatusFlags.EndPointInterface = (fix->Flags & 4u) != 0;
  row->OperStatus = dyn->OperStatus;
  row->AdminStatus = dyn->AdminStatus;
  row->MediaConnectState = dyn->MediaConnectState;
  row->NetworkGuid = dyn->NetworkGuid;
  row->ConnectionType = fix->ConnectionType;
  row->TransmitLinkSpeed = dyn->TransmitSpeed;
  row->ReceiveLinkSpeed = dyn->ReceiveSpeed;
}

static NTSTATUS alloc_if_table2(ULONG count, PMIB_IF_TABLE2 *out)
{
  *out = nullptr;
  ULONG64 bytes = (ULONG64)count * sizeof(MIB_IF_ROW2);
  if (bytes > 0xFFFFFFFFull - 12ull) {
    return STATUS_INTEGER_OVERFLOW;
  }

  /* Match genuine netio.sys AllocMibTable sizing of count * row_size + 12. */
  PMIB_IF_TABLE2 table = alloc_zero((SIZE_T)bytes + 12u, NETIO_MIB_TAG);
  if (!table) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  table->NumEntries = count;
  *out = table;
  return STATUS_SUCCESS;
}

static BOOLEAN wcs_eq_icase(const WCHAR *a, const WCHAR *b)
{
  for (;;) {
    WCHAR ca = *a++;
    WCHAR cb = *b++;
    if (ca >= L'A' && ca <= L'Z') {
      ca = (WCHAR)(ca + (L'a' - L'A'));
    }
    if (cb >= L'A' && cb <= L'Z') {
      cb = (WCHAR)(cb + (L'a' - L'A'));
    }
    if (ca != cb) {
      return FALSE;
    }
    if (!ca) {
      return TRUE;
    }
  }
}

void NTAPI FreeMibTable(PVOID memory)
{
  if (memory) {
    ExFreePoolWithTag(memory, NETIO_MIB_TAG);
  }
}

NTSTATUS NTAPI ConvertInterfaceIndexToLuid(
  NET_IFINDEX index,
  PNET_LUID luid
)
{
  if (!luid) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG64 value = 0;
  NTSTATUS status = nsi_get_parameter(
    NSI_NDIS_INDEX, &index, sizeof(index), NSI_PARAM_STATIC, &value, 8, 0
  );
  if (NT_SUCCESS(status)) {
    luid->Value = value;
  }
  return status;
}

NTSTATUS NTAPI ConvertInterfaceLuidToIndex(
  const NET_LUID *luid,
  PNET_IFINDEX index
)
{
  if (!luid || !index) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG64 key = luid->Value;
  return nsi_get_parameter(
    NSI_NDIS_IFINFO,
    &key,
    sizeof(key),
    NSI_PARAM_STATIC,
    index,
    sizeof(*index),
    0
  );
}

NTSTATUS NTAPI ConvertInterfaceLuidToGuid(
  const NET_LUID *luid,
  GUID *guid
)
{
  if (!luid || !guid) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG64 key = luid->Value;
  return nsi_get_parameter(
    NSI_NDIS_IFINFO,
    &key,
    sizeof(key),
    NSI_PARAM_STATIC,
    guid,
    sizeof(*guid),
    (ULONG)__builtin_offsetof(NSI_NDIS_IFINFO_STATIC, Guid)
  );
}

NTSTATUS NTAPI ConvertInterfaceGuidToLuid(
  const GUID *guid,
  PNET_LUID luid
)
{
  if (!guid || !luid) {
    return STATUS_INVALID_PARAMETER;
  }

  void *keys = nullptr;
  void *fixed = nullptr;
  ULONG count = 0;
  NTSTATUS status = nsi_enumerate(
    NSI_NDIS_INTERFACE,
    sizeof(ULONG64),
    0,
    0,
    sizeof(NSI_NDIS_INTERFACE_STATIC),
    &keys,
    nullptr,
    nullptr,
    &fixed,
    &count
  );
  if (!NT_SUCCESS(status)) {
    return status;
  }

  status = STATUS_OBJECT_NAME_NOT_FOUND;
  const ULONG64 *luids = (const ULONG64 *)keys;
  const NSI_NDIS_INTERFACE_STATIC *rows =
    (const NSI_NDIS_INTERFACE_STATIC *)fixed;
  for (ULONG i = 0; i < count; i++) {
    if (!memcmp(&rows[i].Guid, guid, sizeof(GUID))) {
      luid->Value = luids[i];
      status = STATUS_SUCCESS;
      break;
    }
  }

  if (keys) {
    ExFreePoolWithTag(keys, NETIO_TMP_TAG);
  }
  if (fixed) {
    ExFreePoolWithTag(fixed, NETIO_TMP_TAG);
  }
  return status;
}

NTSTATUS NTAPI ConvertInterfaceLuidToAlias(
  const NET_LUID *luid,
  PWSTR alias,
  SIZE_T length
)
{
  if (!luid || !alias) {
    return STATUS_INVALID_PARAMETER;
  }

  NSI_COUNTED_STRING cs = {};
  ULONG64 key = luid->Value;
  NTSTATUS status = nsi_get_parameter(
    NSI_NDIS_IFINFO,
    &key,
    sizeof(key),
    NSI_PARAM_RW,
    &cs,
    sizeof(cs),
    (ULONG)__builtin_offsetof(NSI_NDIS_IFINFO_RW, Alias)
  );
  if (!NT_SUCCESS(status)) {
    return status;
  }

  ULONG chars = cs.Length / sizeof(WCHAR);
  if (chars > IF_MAX_STRING_SIZE) {
    chars = IF_MAX_STRING_SIZE;
  }
  if (length < (SIZE_T)chars + 1u) {
    return STATUS_BUFFER_TOO_SMALL;
  }
  if (chars) {
    memcpy(alias, cs.String, chars * sizeof(WCHAR));
  }
  alias[chars] = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ConvertInterfaceAliasToLuid(
  const WCHAR *alias,
  PNET_LUID luid
)
{
  if (!alias || !luid) {
    return STATUS_INVALID_PARAMETER;
  }

  void *keys = nullptr;
  void *dynamic = nullptr;
  ULONG count = 0;
  NTSTATUS status = nsi_enumerate(
    NSI_NDIS_INTERFACE,
    sizeof(ULONG64),
    0,
    sizeof(NSI_NDIS_INTERFACE_DYNAMIC),
    0,
    &keys,
    nullptr,
    &dynamic,
    nullptr,
    &count
  );
  if (!NT_SUCCESS(status)) {
    return status;
  }

  status = STATUS_OBJECT_NAME_NOT_FOUND;
  const ULONG64 *luids = (const ULONG64 *)keys;
  const NSI_NDIS_INTERFACE_DYNAMIC *rows =
    (const NSI_NDIS_INTERFACE_DYNAMIC *)dynamic;
  for (ULONG i = 0; i < count; i++) {
    WCHAR candidate[IF_MAX_STRING_SIZE + 1];
    copy_counted_string(candidate, &rows[i].Alias);
    if (wcs_eq_icase(candidate, alias)) {
      luid->Value = luids[i];
      status = STATUS_SUCCESS;
      break;
    }
  }

  if (keys) {
    ExFreePoolWithTag(keys, NETIO_TMP_TAG);
  }
  if (dynamic) {
    ExFreePoolWithTag(dynamic, NETIO_TMP_TAG);
  }
  return status;
}

NTSTATUS NTAPI GetIfTable2Ex(MIB_IF_TABLE_LEVEL level, PMIB_IF_TABLE2 *table)
{
  if (!table) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG nsi_table;
  BOOLEAN full_stats;
  switch (level) {
    case MibIfTableNormal:
      nsi_table = NSI_NDIS_IFINFO;
      full_stats = TRUE;
      break;
    case MibIfTableRaw:
      nsi_table = NSI_NDIS_IFINFO_ALL;
      full_stats = TRUE;
      break;
    case MibIfTableNormalWithoutStatistics:
      nsi_table = NSI_NDIS_INTERFACE;
      full_stats = FALSE;
      break;
    default:
      return STATUS_INVALID_PARAMETER;
  }

  *table = nullptr;

  void *keys = nullptr;
  void *rw = nullptr;
  void *dynamic = nullptr;
  void *fixed = nullptr;
  ULONG count = 0;

  NTSTATUS status;
  if (full_stats) {
    status = nsi_enumerate(
      nsi_table,
      sizeof(ULONG64),
      sizeof(NSI_NDIS_IFINFO_RW),
      sizeof(NSI_NDIS_IFINFO_DYNAMIC),
      sizeof(NSI_NDIS_IFINFO_STATIC),
      &keys,
      &rw,
      &dynamic,
      &fixed,
      &count
    );
  }
  else {
    status = nsi_enumerate(
      nsi_table,
      sizeof(ULONG64),
      0,
      sizeof(NSI_NDIS_INTERFACE_DYNAMIC),
      sizeof(NSI_NDIS_INTERFACE_STATIC),
      &keys,
      nullptr,
      &dynamic,
      &fixed,
      &count
    );
  }

  if (!NT_SUCCESS(status)) {
    return status;
  }

  PMIB_IF_TABLE2 out = nullptr;
  status = alloc_if_table2(count, &out);
  if (NT_SUCCESS(status)) {
    const ULONG64 *luids = (const ULONG64 *)keys;
    if (full_stats) {
      const NSI_NDIS_IFINFO_RW *rw_rows = (const NSI_NDIS_IFINFO_RW *)rw;
      const NSI_NDIS_IFINFO_DYNAMIC *dyn_rows =
        (const NSI_NDIS_IFINFO_DYNAMIC *)dynamic;
      const NSI_NDIS_IFINFO_STATIC *fix_rows =
        (const NSI_NDIS_IFINFO_STATIC *)fixed;
      for (ULONG i = 0; i < count; i++) {
        fill_if_row2_full(
          &out->Table[i], luids[i], &rw_rows[i], &dyn_rows[i], &fix_rows[i]
        );
      }
    }
    else {
      const NSI_NDIS_INTERFACE_DYNAMIC *dyn_rows =
        (const NSI_NDIS_INTERFACE_DYNAMIC *)dynamic;
      const NSI_NDIS_INTERFACE_STATIC *fix_rows =
        (const NSI_NDIS_INTERFACE_STATIC *)fixed;
      for (ULONG i = 0; i < count; i++) {
        fill_if_row2_nostats(
          &out->Table[i], luids[i], &dyn_rows[i], &fix_rows[i]
        );
      }
    }
    *table = out;
  }

  if (keys) {
    ExFreePoolWithTag(keys, NETIO_TMP_TAG);
  }
  if (rw) {
    ExFreePoolWithTag(rw, NETIO_TMP_TAG);
  }
  if (dynamic) {
    ExFreePoolWithTag(dynamic, NETIO_TMP_TAG);
  }
  if (fixed) {
    ExFreePoolWithTag(fixed, NETIO_TMP_TAG);
  }
  return status;
}

NTSTATUS NTAPI GetIfTable2(PMIB_IF_TABLE2 *table)
{
  return GetIfTable2Ex(MibIfTableNormal, table);
}

NTSTATUS NTAPI GetIfEntry2Ex(MIB_IF_ENTRY_LEVEL level, PMIB_IF_ROW2 row)
{
  if (!row) {
    return STATUS_INVALID_PARAMETER;
  }
  if (level != MibIfEntryNormal && level != MibIfEntryNormalWithoutStatistics) {
    return STATUS_INVALID_PARAMETER;
  }

  NET_LUID luid = row->InterfaceLuid;
  if (!luid.Value) {
    if (!row->InterfaceIndex) {
      return STATUS_INVALID_PARAMETER;
    }
    NTSTATUS st = ConvertInterfaceIndexToLuid(row->InterfaceIndex, &luid);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }

  if (level == MibIfEntryNormal) {
    NSI_NDIS_IFINFO_RW *rw = alloc_zero(sizeof(*rw), NETIO_TMP_TAG);
    NSI_NDIS_IFINFO_DYNAMIC *dyn = alloc_zero(sizeof(*dyn), NETIO_TMP_TAG);
    NSI_NDIS_IFINFO_STATIC *fix = alloc_zero(sizeof(*fix), NETIO_TMP_TAG);
    if (!rw || !dyn || !fix) {
      if (rw) {
        ExFreePoolWithTag(rw, NETIO_TMP_TAG);
      }
      if (dyn) {
        ExFreePoolWithTag(dyn, NETIO_TMP_TAG);
      }
      if (fix) {
        ExFreePoolWithTag(fix, NETIO_TMP_TAG);
      }
      return STATUS_INSUFFICIENT_RESOURCES;
    }

    NTSTATUS status = nsi_get_all(
      NSI_NDIS_IFINFO,
      &luid.Value,
      sizeof(luid.Value),
      rw,
      sizeof(*rw),
      dyn,
      sizeof(*dyn),
      fix,
      sizeof(*fix)
    );
    if (NT_SUCCESS(status)) {
      fill_if_row2_full(row, luid.Value, rw, dyn, fix);
    }

    ExFreePoolWithTag(rw, NETIO_TMP_TAG);
    ExFreePoolWithTag(dyn, NETIO_TMP_TAG);
    ExFreePoolWithTag(fix, NETIO_TMP_TAG);
    return status;
  }

  NSI_NDIS_INTERFACE_DYNAMIC *dyn = alloc_zero(sizeof(*dyn), NETIO_TMP_TAG);
  NSI_NDIS_INTERFACE_STATIC *fix = alloc_zero(sizeof(*fix), NETIO_TMP_TAG);
  if (!dyn || !fix) {
    if (dyn) {
      ExFreePoolWithTag(dyn, NETIO_TMP_TAG);
    }
    if (fix) {
      ExFreePoolWithTag(fix, NETIO_TMP_TAG);
    }
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  NTSTATUS status = nsi_get_all(
    NSI_NDIS_INTERFACE,
    &luid.Value,
    sizeof(luid.Value),
    nullptr,
    0,
    dyn,
    sizeof(*dyn),
    fix,
    sizeof(*fix)
  );
  if (NT_SUCCESS(status)) {
    fill_if_row2_nostats(row, luid.Value, dyn, fix);
  }

  ExFreePoolWithTag(dyn, NETIO_TMP_TAG);
  ExFreePoolWithTag(fix, NETIO_TMP_TAG);
  return status;
}

NTSTATUS NTAPI GetIfEntry2(PMIB_IF_ROW2 row)
{
  return GetIfEntry2Ex(MibIfEntryNormal, row);
}

#define NETIO_NSI_TAG 'isNN'
#define NETIO_DNS_TAG 'ndNN'
#define NETIO_AF_UNSPEC 0u
#define NETIO_AF_INET 2u
#define NETIO_AF_INET6 23u

NTKERNELAPI NTSTATUS NTAPI RtlCreateSecurityDescriptor(
  PVOID security_descriptor,
  ULONG revision
);
NTKERNELAPI BOOLEAN NTAPI RtlValidSecurityDescriptor(
  PVOID security_descriptor
);

static const NSI_MODULEID g_ipv4_module = {
  sizeof(NSI_MODULEID),
  0,
  1,
  {
    0xEB004A00, 0x9B1A, 0x11D4,
    {0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xBC}
  }
};

static const NSI_MODULEID g_ipv6_module = {
  sizeof(NSI_MODULEID),
  0,
  1,
  {
    0xEB004A01, 0x9B1A, 0x11D4,
    {0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xBC}
  }
};

static const NSI_MODULEID *ip_module_for_family(USHORT family)
{
  if (family == NETIO_AF_INET) {
    return &g_ipv4_module;
  }
  if (family == NETIO_AF_INET6) {
    return &g_ipv6_module;
  }
  return nullptr;
}

typedef struct _NSI_SET_ALL_PARAMETERS_EX {
  PVOID Reserved0;
  PVOID Reserved1;
  const NSI_MODULEID *ModuleId;
  ULONG ObjectIndex;
  ULONG Pad0;
  ULONG StoreType;
  ULONG Action;
  PVOID KeyStruct;
  ULONG KeyStructLength;
  ULONG Pad1;
  PVOID RwParameterStruct;
  ULONG RwParameterStructLength;
  ULONG Pad2;
} NSI_SET_ALL_PARAMETERS_EX, *PNSI_SET_ALL_PARAMETERS_EX;

MIME_STATIC_ASSERT(
  sizeof(NSI_SET_ALL_PARAMETERS_EX) == 0x48,
  "NSI_SET_ALL_PARAMETERS_EX size"
);

typedef struct _NSI_REGISTER_CHANGE_NOTIFICATION_EX {
  PVOID Reserved0;
  const NSI_MODULEID *ModuleId;
  ULONG ObjectIndex;
  ULONG Pad0;
  PVOID Callback;
  BOOLEAN InitialNotification;
  UCHAR Pad1[7];
  PVOID CallerContext;
  ULONG Flags;
  ULONG CompartmentScope;
  ULONG CompartmentId;
  ULONG Pad2;
  PHANDLE NotificationHandle;
} NSI_REGISTER_CHANGE_NOTIFICATION_EX, *PNSI_REGISTER_CHANGE_NOTIFICATION_EX;

MIME_STATIC_ASSERT(
  sizeof(NSI_REGISTER_CHANGE_NOTIFICATION_EX) == 0x48,
  "NSI_REGISTER_CHANGE_NOTIFICATION_EX size"
);

typedef struct _NSI_DEREGISTER_CHANGE_NOTIFICATION_EX {
  PVOID Reserved0;
  const NSI_MODULEID *ModuleId;
  ULONG ObjectIndex;
  ULONG Pad0;
  HANDLE NotificationHandle;
  ULONG Flags;
  ULONG Pad1;
} NSI_DEREGISTER_CHANGE_NOTIFICATION_EX,
  *PNSI_DEREGISTER_CHANGE_NOTIFICATION_EX;

MIME_STATIC_ASSERT(
  sizeof(NSI_DEREGISTER_CHANGE_NOTIFICATION_EX) == 0x28,
  "NSI_DEREGISTER_CHANGE_NOTIFICATION_EX size"
);

typedef struct _NSI_KEYSTRUCT_DESC {
  PVOID KeyStruct;
  ULONG KeyStructLength;
  ULONG Pad;
} NSI_KEYSTRUCT_DESC;

typedef struct _NSI_SINGLE_PARAM_DESC {
  PVOID Parameter;
  ULONG ParameterLength;
  ULONG ParameterOffset;
} NSI_SINGLE_PARAM_DESC;

typedef void(NTAPI *PNSI_NOTIFICATION_CALLBACK)(
  PVOID caller_context,
  NSI_KEYSTRUCT_DESC *key_desc,
  NSI_SINGLE_PARAM_DESC *param_desc,
  ULONG notification_type
);

typedef struct _NSI_GET_MODULE_HANDLE_PARAM {
  const NSI_MODULEID *ModuleId;
  ULONG ModuleHandle;
  ULONG Pad;
} NSI_GET_MODULE_HANDLE_PARAM;

typedef struct _NSI_SET_OBJECT_SECURITY_PARAM {
  ULONG ModuleHandle;
  ULONG Pad0;
  const NSI_MODULEID *ModuleId;
  ULONG ObjectIndex;
  ULONG Pad1;
  PVOID SecurityDescriptor;
  ULONG SecurityInformation;
  ULONG Pad2;
} NSI_SET_OBJECT_SECURITY_PARAM;

typedef struct _NSI_PERSIST_ENTRY {
  LIST_ENTRY Link;
  LIST_ENTRY HashLink;
  NSI_MODULEID Module;
  ULONG ObjectIndex;
  ULONG KeySize;
  ULONG RwSize;
  UCHAR *Key;
  UCHAR *Rw;
  UCHAR *Mask;
} NSI_PERSIST_ENTRY;

typedef struct _NSI_NOTIFY_REG {
  LIST_ENTRY Link;
  NSI_MODULEID Module;
  ULONG ObjectIndex;
  PNSI_NOTIFICATION_CALLBACK Callback;
  PVOID CallerContext;
  ULONG Flags;
  ULONG CompartmentId;
} NSI_NOTIFY_REG;

typedef struct _NSI_OBJ_SECURITY {
  LIST_ENTRY Link;
  NSI_MODULEID Module;
  ULONG ObjectIndex;
  PVOID SecurityDescriptor;
  ULONG SecurityInformation;
} NSI_OBJ_SECURITY;

typedef struct _NETIO_DNS_ENTRY {
  LIST_ENTRY Link;
  GUID InterfaceGuid;
  ULONG Version;
  ULONG64 Flags;
  PWSTR Domain;
  PWSTR NameServer;
  PWSTR SearchList;
  ULONG RegistrationEnabled;
  ULONG RegisterAdapterName;
  ULONG EnableLLMNR;
  ULONG QueryAdapterName;
  PWSTR ProfileNameServer;
  ULONG DisableUnconstrainedQueries;
  PWSTR SupplementalSearchList;
} NETIO_DNS_ENTRY;

typedef struct _NETIO_MIB_NOTIFY {
  LIST_ENTRY Link;
  ULONG Kind;
  USHORT Family;
  PVOID Callback;
  PVOID CallerContext;
  HANDLE NsiHandle;
} NETIO_MIB_NOTIFY;

#define NSI_PERSIST_BUCKETS 128u
#define NSI_PERSIST_MASK (NSI_PERSIST_BUCKETS - 1u)

static volatile LONG g_iphlp_init_state = 0;
static KSPIN_LOCK g_nsi_state_lock;
static LIST_ENTRY g_nsi_persist_list;
static LIST_ENTRY g_nsi_persist_buckets[NSI_PERSIST_BUCKETS];
static LIST_ENTRY g_nsi_notify_list;
static LIST_ENTRY g_nsi_sec_list;
static LIST_ENTRY g_netio_dns_list;
static LIST_ENTRY g_netio_mib_notify_list;
static PVOID g_nsi_legacy_handler = nullptr;
static volatile LONG g_nsi_legacy_refs = 1;
static UCHAR g_nsi_default_sd[64];
static volatile ULONG g_default_compartment_id = 1;

static void iphlp_ensure_init(void)
{
  if (__builtin_expect(
    __atomic_load_n(&g_iphlp_init_state, __ATOMIC_ACQUIRE) == 2, 1
  )) {
    return;
  }

  LONG expected = 0;
  if (__atomic_compare_exchange_n(
    &g_iphlp_init_state, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE
  )) {
    KeInitializeSpinLock(&g_nsi_state_lock);
    InitializeListHead(&g_nsi_persist_list);
    for (ULONG i = 0; i < NSI_PERSIST_BUCKETS; i++) {
      InitializeListHead(&g_nsi_persist_buckets[i]);
    }
    InitializeListHead(&g_nsi_notify_list);
    InitializeListHead(&g_nsi_sec_list);
    InitializeListHead(&g_netio_dns_list);
    InitializeListHead(&g_netio_mib_notify_list);
    memset(g_nsi_default_sd, 0, sizeof(g_nsi_default_sd));
    RtlCreateSecurityDescriptor(g_nsi_default_sd, 1);
    __atomic_store_n(&g_iphlp_init_state, 2, __ATOMIC_RELEASE);
    return;
  }

  while (__atomic_load_n(&g_iphlp_init_state, __ATOMIC_ACQUIRE) != 2) {
    __asm__ __volatile__("pause");
  }
}

static ULONG nsi_persist_hash(
  const NSI_MODULEID *mod,
  ULONG object_index,
  const void *key,
  ULONG key_size
)
{
  ULONG h = 2166136261u ^ object_index ^ (mod ? mod->Guid.Data1 : 0u);
  if (mod) {
    h = (h ^ mod->Type) * 16777619u;
  }
  const UCHAR *p = (const UCHAR *)key;
  for (ULONG i = 0; p && i < key_size; i++) {
    h = (h ^ (ULONG)p[i]) * 16777619u;
  }
  return (h ^ (h >> 16)) & NSI_PERSIST_MASK;
}

static BOOLEAN nsi_module_eq(const NSI_MODULEID *a, const NSI_MODULEID *b)
{
  if (!a || !b) {
    return FALSE;
  }
  return memcmp(&a->Guid, &b->Guid, sizeof(GUID)) == 0 && a->Type == b->Type;
}

static ULONG nsi_builtin_module_id(const NSI_MODULEID *mod)
{
  static const GUID stem = {
    0xEB004A00, 0x9B1A, 0x11D4,
    {0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xBC}
  };
  if (!mod || mod->Type != 1) {
    return 0xFFFFFFFFu;
  }
  GUID g = mod->Guid;
  ULONG low = g.Data1 & 0xFFu;
  g.Data1 &= ~0xFFu;
  if (memcmp(&g, &stem, sizeof(GUID)) != 0) {
    return 0xFFFFFFFFu;
  }
  if (
    low == NSI_MODULE_IPV4 ||
    low == NSI_MODULE_IPV6 ||
    low == NSI_MODULE_UDP ||
    low == NSI_MODULE_TCP ||
    low == NSI_MODULE_NDIS
  ) {
    return low;
  }
  return 0xFFFFFFFFu;
}

static NTSTATUS nsi_ioctl_module(ULONG code, void *buf, ULONG len)
{
  HANDLE h = nullptr;
  NTSTATUS status = open_nsi(&h);
  if (!NT_SUCCESS(status)) {
    return status;
  }
  status = nsi_ioctl(h, code, buf, len);
  ZwClose(h);
  return status;
}

static NTSTATUS nsi_enumerate_mod(
  const NSI_MODULEID *mod,
  ULONG store,
  ULONG table,
  ULONG key_size,
  ULONG rw_size,
  ULONG dynamic_size,
  ULONG fixed_size,
  void **keys_out,
  void **rw_out,
  void **dynamic_out,
  void **fixed_out,
  ULONG *count_out
)
{
  if (keys_out) {
    *keys_out = nullptr;
  }
  if (rw_out) {
    *rw_out = nullptr;
  }
  if (dynamic_out) {
    *dynamic_out = nullptr;
  }
  if (fixed_out) {
    *fixed_out = nullptr;
  }
  if (count_out) {
    *count_out = 0;
  }

  HANDLE h = nullptr;
  NTSTATUS status = open_nsi(&h);
  if (!NT_SUCCESS(status)) {
    return status;
  }

  ULONG capacity = 0;
  for (ULONG attempt = 0; attempt < 4; attempt++) {
    if (!capacity) {
      NSI_ENUMERATE_ALL probe = {};
      probe.Module = (ULONG64)(ULONG_PTR)mod;
      probe.Table = table;
      probe.Store = store;
      probe.Action = 1;

      status = nsi_ioctl(h, IOCTL_NSI_ENUMERATE_ALL, &probe, sizeof(probe));
      if (!NT_SUCCESS(status)) {
        break;
      }

      capacity = (ULONG)probe.Count;
      if (!capacity) {
        status = STATUS_SUCCESS;
        break;
      }
    }

    ULONG64 stride = (ULONG64)key_size + rw_size + dynamic_size + fixed_size;
    if (stride * capacity > 0xFFFFFFFFull) {
      status = STATUS_INTEGER_OVERFLOW;
      break;
    }

    void *keys = (keys_out && key_size)
      ? alloc_zero((SIZE_T)capacity * key_size, NETIO_NSI_TAG)
      : nullptr;
    void *rw = (rw_out && rw_size)
      ? alloc_zero((SIZE_T)capacity * rw_size, NETIO_NSI_TAG)
      : nullptr;
    void *dyn = (dynamic_out && dynamic_size)
      ? alloc_zero((SIZE_T)capacity * dynamic_size, NETIO_NSI_TAG)
      : nullptr;
    void *fix = (fixed_out && fixed_size)
      ? alloc_zero((SIZE_T)capacity * fixed_size, NETIO_NSI_TAG)
      : nullptr;

    if (
      (keys_out && key_size && !keys) ||
      (rw_out && rw_size && !rw) ||
      (dynamic_out && dynamic_size && !dyn) ||
      (fixed_out && fixed_size && !fix)
    ) {
      if (keys) {
        ExFreePool(keys);
      }
      if (rw) {
        ExFreePool(rw);
      }
      if (dyn) {
        ExFreePool(dyn);
      }
      if (fix) {
        ExFreePool(fix);
      }
      status = STATUS_INSUFFICIENT_RESOURCES;
      break;
    }

    NSI_ENUMERATE_ALL req = {};
    req.Module = (ULONG64)(ULONG_PTR)mod;
    req.Table = table;
    req.Store = store;
    req.Action = 1;
    req.Key = (ULONG64)(ULONG_PTR)keys;
    req.KeySize = keys ? key_size : 0;
    req.Rw = (ULONG64)(ULONG_PTR)rw;
    req.RwSize = rw ? rw_size : 0;
    req.Dynamic = (ULONG64)(ULONG_PTR)dyn;
    req.DynamicSize = dyn ? dynamic_size : 0;
    req.Static = (ULONG64)(ULONG_PTR)fix;
    req.StaticSize = fix ? fixed_size : 0;
    req.Count = capacity;

    status = nsi_ioctl(h, IOCTL_NSI_ENUMERATE_ALL, &req, sizeof(req));
    if (status == STATUS_MORE_ENTRIES) {
      if (keys) {
        ExFreePool(keys);
      }
      if (rw) {
        ExFreePool(rw);
      }
      if (dyn) {
        ExFreePool(dyn);
      }
      if (fix) {
        ExFreePool(fix);
      }
      capacity = req.Count > capacity ? (ULONG)req.Count : capacity * 2;
      continue;
    }

    if (!NT_SUCCESS(status)) {
      if (keys) {
        ExFreePool(keys);
      }
      if (rw) {
        ExFreePool(rw);
      }
      if (dyn) {
        ExFreePool(dyn);
      }
      if (fix) {
        ExFreePool(fix);
      }
      break;
    }

    if (keys_out) {
      *keys_out = keys;
    }
    if (rw_out) {
      *rw_out = rw;
    }
    if (dynamic_out) {
      *dynamic_out = dyn;
    }
    if (fixed_out) {
      *fixed_out = fix;
    }
    if (count_out) {
      *count_out = (ULONG)req.Count;
    }
    status = STATUS_SUCCESS;
    break;
  }

  if (status == STATUS_MORE_ENTRIES) {
    status = STATUS_BUFFER_TOO_SMALL;
  }

  ZwClose(h);
  return status;
}

NTSTATUS NTAPI NsiGetParameterEx(NSI_GET_PARAMETER *param)
{
  iphlp_ensure_init();
  if (!param || !param->Module) {
    return STATUS_INVALID_PARAMETER;
  }
  return nsi_ioctl_module(IOCTL_NSI_GET_PARAMETER, param, sizeof(*param));
}

NTSTATUS NTAPI NsiGetParameter(
  ULONG store_type,
  const NSI_MODULEID *module_id,
  ULONG object_index,
  PVOID key_struct,
  ULONG key_struct_length,
  ULONG struct_type,
  PVOID parameter,
  ULONG parameter_length,
  ULONG parameter_offset
)
{
  NSI_GET_PARAMETER req = {};
  req.Module = (ULONG64)(ULONG_PTR)module_id;
  req.Table = object_index;
  req.Store = store_type;
  req.Action = 0;
  req.Key = (ULONG64)(ULONG_PTR)key_struct;
  req.KeySize = key_struct_length;
  req.Type = struct_type;
  req.Data = (ULONG64)(ULONG_PTR)parameter;
  req.DataSize = parameter_length;
  req.DataOffset = parameter_offset;
  return NsiGetParameterEx(&req);
}

NTSTATUS NTAPI NsiGetAllParametersEx(NSI_GET_ALL_PARAMETERS *param)
{
  iphlp_ensure_init();
  if (!param || !param->Module) {
    return STATUS_INVALID_PARAMETER;
  }
  return nsi_ioctl_module(IOCTL_NSI_GET_ALL_PARAMETERS, param, sizeof(*param));
}

NTSTATUS NTAPI NsiGetAllParameters(
  ULONG store_type,
  const NSI_MODULEID *module_id,
  ULONG object_index,
  PVOID key_struct,
  ULONG key_struct_length,
  PVOID rw_param,
  ULONG rw_param_length,
  PVOID dyn_param,
  ULONG dyn_param_length,
  PVOID static_param,
  ULONG static_param_length
)
{
  NSI_GET_ALL_PARAMETERS req = {};
  req.Module = (ULONG64)(ULONG_PTR)module_id;
  req.Table = object_index;
  req.Store = store_type;
  req.Action = 0;
  req.Key = (ULONG64)(ULONG_PTR)key_struct;
  req.KeySize = key_struct_length;
  req.Rw = (ULONG64)(ULONG_PTR)rw_param;
  req.RwSize = rw_param_length;
  req.Dynamic = (ULONG64)(ULONG_PTR)dyn_param;
  req.DynamicSize = dyn_param_length;
  req.Static = (ULONG64)(ULONG_PTR)static_param;
  req.StaticSize = static_param_length;
  return NsiGetAllParametersEx(&req);
}

NTSTATUS NTAPI NsiSetParameterEx(NSI_GET_PARAMETER *param)
{
  iphlp_ensure_init();
  if (!param || !param->Module) {
    return STATUS_INVALID_PARAMETER;
  }
  return nsi_ioctl_module(IOCTL_NSI_SET_PARAMETER, param, sizeof(*param));
}

NTSTATUS NTAPI NsiSetParameter(
  ULONG store_type,
  ULONG action,
  const NSI_MODULEID *module_id,
  ULONG object_index,
  PVOID key_struct,
  ULONG key_struct_length,
  ULONG struct_type,
  PVOID parameter,
  ULONG parameter_length,
  ULONG parameter_offset
)
{
  NSI_GET_PARAMETER req = {};
  req.Module = (ULONG64)(ULONG_PTR)module_id;
  req.Table = object_index;
  req.Store = store_type;
  req.Action = action;
  req.Key = (ULONG64)(ULONG_PTR)key_struct;
  req.KeySize = key_struct_length;
  req.Type = struct_type;
  req.Data = (ULONG64)(ULONG_PTR)parameter;
  req.DataSize = parameter_length;
  req.DataOffset = parameter_offset;
  return NsiSetParameterEx(&req);
}

NTSTATUS NTAPI NsiSetAllParametersEx(PNSI_SET_ALL_PARAMETERS_EX param)
{
  iphlp_ensure_init();
  if (!param || !param->ModuleId) {
    return STATUS_INVALID_PARAMETER;
  }

  NSI_GET_ALL_PARAMETERS req = {};
  req.Module = (ULONG64)(ULONG_PTR)param->ModuleId;
  req.Table = param->ObjectIndex;
  req.Store = param->StoreType;
  req.Action = param->Action;
  req.Key = (ULONG64)(ULONG_PTR)param->KeyStruct;
  req.KeySize = param->KeyStructLength;
  req.Rw = (ULONG64)(ULONG_PTR)param->RwParameterStruct;
  req.RwSize = param->RwParameterStructLength;
  return nsi_ioctl_module(IOCTL_NSI_SET_ALL_PARAMETERS, &req, sizeof(req));
}

NTSTATUS NTAPI NsiSetAllParameters(
  ULONG store_type,
  ULONG action,
  const NSI_MODULEID *module_id,
  ULONG object_index,
  PVOID key_struct,
  ULONG key_struct_length,
  PVOID rw_param,
  ULONG rw_param_length
)
{
  NSI_SET_ALL_PARAMETERS_EX req = {};
  req.ModuleId = module_id;
  req.ObjectIndex = object_index;
  req.StoreType = store_type;
  req.Action = action;
  req.KeyStruct = key_struct;
  req.KeyStructLength = key_struct_length;
  req.RwParameterStruct = rw_param;
  req.RwParameterStructLength = rw_param_length;
  return NsiSetAllParametersEx(&req);
}

NTSTATUS NTAPI NsiEnumerateObjectsAllParametersEx(NSI_ENUMERATE_ALL *param)
{
  iphlp_ensure_init();
  if (!param || !param->Module) {
    return STATUS_INVALID_PARAMETER;
  }
  return nsi_ioctl_module(IOCTL_NSI_ENUMERATE_ALL, param, sizeof(*param));
}

NTSTATUS NTAPI NsiAllocateAndGetTable(
  ULONG store_type,
  const NSI_MODULEID *module_id,
  ULONG object_index,
  PVOID *key_table,
  ULONG key_size,
  PVOID *rw_table,
  ULONG rw_size,
  PVOID *dyn_table,
  ULONG dyn_size,
  PVOID *static_table,
  ULONG static_size,
  PULONG count,
  BOOLEAN always_allocate
)
{
  iphlp_ensure_init();
  if (!module_id || !count) {
    return STATUS_INVALID_PARAMETER;
  }

  NTSTATUS status = nsi_enumerate_mod(
    module_id,
    store_type,
    object_index,
    key_size,
    rw_size,
    dyn_size,
    static_size,
    key_table,
    rw_table,
    dyn_table,
    static_table,
    count
  );
  if (!NT_SUCCESS(status)) {
    return status;
  }

  if (always_allocate && *count == 0) {
    if (key_table && key_size && !*key_table) {
      *key_table = alloc_zero(key_size, NETIO_NSI_TAG);
    }
    if (rw_table && rw_size && !*rw_table) {
      *rw_table = alloc_zero(rw_size, NETIO_NSI_TAG);
    }
    if (dyn_table && dyn_size && !*dyn_table) {
      *dyn_table = alloc_zero(dyn_size, NETIO_NSI_TAG);
    }
    if (static_table && static_size && !*static_table) {
      *static_table = alloc_zero(static_size, NETIO_NSI_TAG);
    }
  }
  return STATUS_SUCCESS;
}

void NTAPI NsiFreeTable(
  PVOID key_table,
  PVOID rw_table,
  PVOID dyn_table,
  PVOID static_table
)
{
  if (key_table) {
    ExFreePool(key_table);
  }
  if (rw_table) {
    ExFreePool(rw_table);
  }
  if (dyn_table) {
    ExFreePool(dyn_table);
  }
  if (static_table) {
    ExFreePool(static_table);
  }
}

NTSTATUS NTAPI NsiRegisterChangeNotificationEx(
  PNSI_REGISTER_CHANGE_NOTIFICATION_EX param
)
{
  iphlp_ensure_init();
  if (
    !param ||
    !param->ModuleId ||
    !param->Callback ||
    !param->NotificationHandle
  ) {
    return STATUS_INVALID_PARAMETER;
  }

  NSI_NOTIFY_REG *reg = alloc_zero(sizeof(*reg), NETIO_NSI_TAG);
  if (!reg) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  reg->Module = *param->ModuleId;
  reg->ObjectIndex = param->ObjectIndex;
  reg->Callback = (PNSI_NOTIFICATION_CALLBACK)param->Callback;
  reg->CallerContext = param->CallerContext;
  reg->Flags = param->Flags;
  reg->CompartmentId = param->CompartmentId;

  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  InsertTailList(&g_nsi_notify_list, &reg->Link);
  KeReleaseSpinLock(&g_nsi_state_lock, irql);

  *param->NotificationHandle = (HANDLE)reg;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NsiRegisterChangeNotification(
  const NSI_MODULEID *module_id,
  ULONG object_index,
  PVOID callback,
  BOOLEAN initial_notification,
  PVOID caller_context,
  PHANDLE notification_handle
)
{
  NSI_REGISTER_CHANGE_NOTIFICATION_EX req = {};
  req.ModuleId = module_id;
  req.ObjectIndex = object_index;
  req.Callback = callback;
  req.InitialNotification = initial_notification;
  req.CallerContext = caller_context;
  req.NotificationHandle = notification_handle;
  return NsiRegisterChangeNotificationEx(&req);
}

NTSTATUS NTAPI NsiDeregisterChangeNotificationEx(
  PNSI_DEREGISTER_CHANGE_NOTIFICATION_EX param
)
{
  iphlp_ensure_init();
  if (!param || !param->NotificationHandle) {
    return STATUS_INVALID_PARAMETER;
  }

  NSI_NOTIFY_REG *target = (NSI_NOTIFY_REG *)param->NotificationHandle;
  BOOLEAN found = FALSE;

  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  for (
    PLIST_ENTRY e = g_nsi_notify_list.Flink;
    e != &g_nsi_notify_list;
    e = e->Flink
  ) {
    NSI_NOTIFY_REG *cur = CONTAINING_RECORD(e, NSI_NOTIFY_REG, Link);
    if (cur == target) {
      RemoveEntryList(&cur->Link);
      found = TRUE;
      break;
    }
  }
  KeReleaseSpinLock(&g_nsi_state_lock, irql);

  if (!found) {
    return STATUS_NOT_FOUND;
  }

  ExFreePool(target);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NsiDeregisterChangeNotification(
  const NSI_MODULEID *module_id,
  ULONG object_index,
  HANDLE notification_handle
)
{
  NSI_DEREGISTER_CHANGE_NOTIFICATION_EX req = {};
  req.ModuleId = module_id;
  req.ObjectIndex = object_index;
  req.NotificationHandle = notification_handle;
  return NsiDeregisterChangeNotificationEx(&req);
}

static NSI_PERSIST_ENTRY *nsi_find_persist_locked(
  const NSI_MODULEID *mod,
  ULONG object_index,
  const void *key,
  ULONG key_size
)
{
  ULONG b = nsi_persist_hash(mod, object_index, key, key_size);
  PLIST_ENTRY head = &g_nsi_persist_buckets[b];
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    NSI_PERSIST_ENTRY *cur = CONTAINING_RECORD(e, NSI_PERSIST_ENTRY, HashLink);
    if (
      nsi_module_eq(&cur->Module, mod) &&
      cur->ObjectIndex == object_index &&
      cur->KeySize == key_size &&
      (key_size == 0 || (key && memcmp(cur->Key, key, key_size) == 0))
    ) {
      return cur;
    }
  }
  return nullptr;
}

static void nsi_free_persist_entry(NSI_PERSIST_ENTRY *entry)
{
  if (!entry) {
    return;
  }
  if (entry->Key) {
    ExFreePool(entry->Key);
  }
  if (entry->Rw) {
    ExFreePool(entry->Rw);
  }
  if (entry->Mask) {
    ExFreePool(entry->Mask);
  }
  ExFreePool(entry);
}

NTSTATUS NTAPI NsiGetAllPersistentParametersWithMask(
  const NSI_MODULEID *module_id,
  ULONG object_index,
  const void *key_struct,
  ULONG key_struct_length,
  void *rw_param,
  void *rw_mask,
  ULONG rw_length
)
{
  iphlp_ensure_init();
  if (!module_id) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  NSI_PERSIST_ENTRY *entry = nsi_find_persist_locked(
    module_id, object_index, key_struct, key_struct_length
  );
  if (!entry) {
    KeReleaseSpinLock(&g_nsi_state_lock, irql);
    return STATUS_NOT_FOUND;
  }
  if (rw_length < entry->RwSize) {
    KeReleaseSpinLock(&g_nsi_state_lock, irql);
    return STATUS_BUFFER_TOO_SMALL;
  }
  if (rw_param && entry->RwSize) {
    memcpy(rw_param, entry->Rw, entry->RwSize);
  }
  if (rw_mask && entry->RwSize) {
    memcpy(rw_mask, entry->Mask, entry->RwSize);
  }
  KeReleaseSpinLock(&g_nsi_state_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NsiSetAllPersistentParametersWithMask(
  ULONG action,
  const NSI_MODULEID *module_id,
  ULONG object_index,
  const void *key_struct,
  ULONG key_struct_length,
  const void *rw_param,
  const void *rw_mask,
  ULONG rw_length
)
{
  iphlp_ensure_init();
  if (!module_id) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  NSI_PERSIST_ENTRY *entry = nsi_find_persist_locked(
    module_id, object_index, key_struct, key_struct_length
  );

  if (action == 3) {
    if (!entry) {
      KeReleaseSpinLock(&g_nsi_state_lock, irql);
      return STATUS_NOT_FOUND;
    }
    RemoveEntryList(&entry->Link);
    RemoveEntryList(&entry->HashLink);
    KeReleaseSpinLock(&g_nsi_state_lock, irql);
    nsi_free_persist_entry(entry);
    return STATUS_SUCCESS;
  }

  if (entry) {
    if (rw_length == entry->RwSize && rw_param && entry->Rw) {
      if (rw_mask && entry->Mask) {
        const UCHAR *src = (const UCHAR *)rw_param;
        const UCHAR *msk = (const UCHAR *)rw_mask;
        for (ULONG i = 0; i < rw_length; i++) {
          entry->Rw[i] = (UCHAR)((entry->Rw[i] & ~msk[i]) | (src[i] & msk[i]));
          entry->Mask[i] |= msk[i];
        }
      }
      else {
        memcpy(entry->Rw, rw_param, rw_length);
        if (entry->Mask) {
          memset(entry->Mask, 0xFF, rw_length);
        }
      }
    }
    KeReleaseSpinLock(&g_nsi_state_lock, irql);
    return STATUS_SUCCESS;
  }
  KeReleaseSpinLock(&g_nsi_state_lock, irql);

  NSI_PERSIST_ENTRY *fresh = alloc_zero(sizeof(*fresh), NETIO_NSI_TAG);
  if (!fresh) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  fresh->Module = *module_id;
  fresh->ObjectIndex = object_index;
  fresh->KeySize = key_struct_length;
  fresh->RwSize = rw_length;

  if (key_struct_length) {
    fresh->Key = alloc_zero(key_struct_length, NETIO_NSI_TAG);
    if (!fresh->Key) {
      nsi_free_persist_entry(fresh);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (key_struct) {
      memcpy(fresh->Key, key_struct, key_struct_length);
    }
  }
  if (rw_length) {
    fresh->Rw = alloc_zero(rw_length, NETIO_NSI_TAG);
    fresh->Mask = alloc_zero(rw_length, NETIO_NSI_TAG);
    if (!fresh->Rw || !fresh->Mask) {
      nsi_free_persist_entry(fresh);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    if (rw_param) {
      memcpy(fresh->Rw, rw_param, rw_length);
    }
    if (rw_mask) {
      memcpy(fresh->Mask, rw_mask, rw_length);
    }
    else {
      memset(fresh->Mask, 0xFF, rw_length);
    }
  }

  ULONG b = nsi_persist_hash(
    module_id, object_index, key_struct, key_struct_length
  );
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  InsertTailList(&g_nsi_persist_list, &fresh->Link);
  InsertTailList(&g_nsi_persist_buckets[b], &fresh->HashLink);
  KeReleaseSpinLock(&g_nsi_state_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NsiEnumerateObjectsAllPersistentParametersWithMask(
  ULONG action,
  const NSI_MODULEID *module_id,
  ULONG object_index,
  void *key_table,
  ULONG key_size,
  void *rw_table,
  void *rw_mask_table,
  ULONG rw_size,
  PULONG count
)
{
  iphlp_ensure_init();
  if (!module_id || !count) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG max_count = *count;
  ULONG matched = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  for (
    PLIST_ENTRY e = g_nsi_persist_list.Flink;
    e != &g_nsi_persist_list;
    e = e->Flink
  ) {
    NSI_PERSIST_ENTRY *cur = CONTAINING_RECORD(e, NSI_PERSIST_ENTRY, Link);
    if (
      !nsi_module_eq(&cur->Module, module_id) ||
      cur->ObjectIndex != object_index
    ) {
      continue;
    }
    if (matched < max_count) {
      if (key_table && key_size && cur->Key && key_size >= cur->KeySize) {
        memcpy(
          (UCHAR *)key_table + (SIZE_T)matched * key_size,
          cur->Key,
          cur->KeySize
        );
      }
      if (rw_table && rw_size && cur->Rw && rw_size >= cur->RwSize) {
        memcpy(
          (UCHAR *)rw_table + (SIZE_T)matched * rw_size,
          cur->Rw,
          cur->RwSize
        );
      }
      if (rw_mask_table && rw_size && cur->Mask && rw_size >= cur->RwSize) {
        memcpy(
          (UCHAR *)rw_mask_table + (SIZE_T)matched * rw_size,
          cur->Mask,
          cur->RwSize
        );
      }
    }
    matched++;
  }
  KeReleaseSpinLock(&g_nsi_state_lock, irql);

  *count = matched;
  if (max_count && matched > max_count) {
    return STATUS_MORE_ENTRIES;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NsiClearPersistentSetting(
  const NSI_MODULEID *module_id,
  ULONG object_index,
  const void *key_struct,
  ULONG key_struct_length,
  const void *mask,
  ULONG mask_length
)
{
  iphlp_ensure_init();
  if (!module_id) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  NSI_PERSIST_ENTRY *entry = nsi_find_persist_locked(
    module_id, object_index, key_struct, key_struct_length
  );
  if (!entry) {
    KeReleaseSpinLock(&g_nsi_state_lock, irql);
    return STATUS_NOT_FOUND;
  }
  if (!mask || !mask_length) {
    RemoveEntryList(&entry->Link);
    RemoveEntryList(&entry->HashLink);
    KeReleaseSpinLock(&g_nsi_state_lock, irql);
    nsi_free_persist_entry(entry);
    return STATUS_SUCCESS;
  }

  ULONG len = mask_length < entry->RwSize ? mask_length : entry->RwSize;
  const UCHAR *m = (const UCHAR *)mask;
  for (ULONG i = 0; i < len; i++) {
    entry->Mask[i] &= (UCHAR)~m[i];
    entry->Rw[i] &= (UCHAR)~m[i];
  }
  KeReleaseSpinLock(&g_nsi_state_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NsiResetPersistentSetting(
  const NSI_MODULEID *module_id,
  ULONG object_index,
  const void *key_struct,
  ULONG key_struct_length
)
{
  return NsiClearPersistentSetting(
    module_id, object_index, key_struct, key_struct_length, nullptr, 0
  );
}

NTSTATUS NTAPI NsiGetModuleHandle(NSI_GET_MODULE_HANDLE_PARAM *param)
{
  iphlp_ensure_init();
  if (!param || !param->ModuleId) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG id = nsi_builtin_module_id(param->ModuleId);
  if (id == 0xFFFFFFFFu) {
    return STATUS_NOT_FOUND;
  }

  param->ModuleHandle = id + 1;
  return STATUS_SUCCESS;
}

PVOID NTAPI NsiReferenceDefaultObjectSecurity(void)
{
  iphlp_ensure_init();
  return g_nsi_default_sd;
}

NTSTATUS NTAPI NsiSetObjectSecurity(NSI_SET_OBJECT_SECURITY_PARAM *param)
{
  iphlp_ensure_init();
  if (!param || !param->SecurityDescriptor) {
    return STATUS_INVALID_PARAMETER;
  }
  if (!RtlValidSecurityDescriptor(param->SecurityDescriptor)) {
    return STATUS_INVALID_PARAMETER;
  }

  NSI_MODULEID mod = {};
  if (param->ModuleId) {
    mod = *param->ModuleId;
  }
  else if (param->ModuleHandle >= 1) {
    mod = g_ndis_module;
    mod.Guid.Data1 =
      (mod.Guid.Data1 & ~0xFFu) | ((param->ModuleHandle - 1) & 0xFFu);
  }
  else {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  for (
    PLIST_ENTRY e = g_nsi_sec_list.Flink;
    e != &g_nsi_sec_list;
    e = e->Flink
  ) {
    NSI_OBJ_SECURITY *cur = CONTAINING_RECORD(e, NSI_OBJ_SECURITY, Link);
    if (
      nsi_module_eq(&cur->Module, &mod) &&
      cur->ObjectIndex == param->ObjectIndex
    ) {
      cur->SecurityDescriptor = param->SecurityDescriptor;
      cur->SecurityInformation = param->SecurityInformation;
      KeReleaseSpinLock(&g_nsi_state_lock, irql);
      return STATUS_SUCCESS;
    }
  }
  KeReleaseSpinLock(&g_nsi_state_lock, irql);

  NSI_OBJ_SECURITY *sec = alloc_zero(sizeof(*sec), NETIO_NSI_TAG);
  if (!sec) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  sec->Module = mod;
  sec->ObjectIndex = param->ObjectIndex;
  sec->SecurityDescriptor = param->SecurityDescriptor;
  sec->SecurityInformation = param->SecurityInformation;

  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  InsertTailList(&g_nsi_sec_list, &sec->Link);
  KeReleaseSpinLock(&g_nsi_state_lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NsiGetObjectSecurity(NSI_SET_OBJECT_SECURITY_PARAM *param)
{
  iphlp_ensure_init();
  if (!param) {
    return STATUS_INVALID_PARAMETER;
  }
  NSI_MODULEID mod = {};
  if (param->ModuleId) {
    mod = *param->ModuleId;
  }
  else if (param->ModuleHandle >= 1) {
    mod = g_ndis_module;
    mod.Guid.Data1 =
      (mod.Guid.Data1 & ~0xFFu) | ((param->ModuleHandle - 1) & 0xFFu);
  }
  else {
    return STATUS_INVALID_PARAMETER;
  }

  PVOID sd = g_nsi_default_sd;
  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  for (
    PLIST_ENTRY e = g_nsi_sec_list.Flink;
    e != &g_nsi_sec_list;
    e = e->Flink
  ) {
    NSI_OBJ_SECURITY *cur = CONTAINING_RECORD(e, NSI_OBJ_SECURITY, Link);
    if (
      nsi_module_eq(&cur->Module, &mod) &&
      cur->ObjectIndex == param->ObjectIndex
    ) {
      sd = cur->SecurityDescriptor;
      break;
    }
  }
  KeReleaseSpinLock(&g_nsi_state_lock, irql);
  param->SecurityDescriptor = sd;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NsiRegisterLegacyHandler(PVOID handler)
{
  iphlp_ensure_init();
  if (!handler) {
    return STATUS_INVALID_PARAMETER;
  }
  if (__atomic_load_n(&g_nsi_legacy_refs, __ATOMIC_ACQUIRE) != 1) {
    return STATUS_INVALID_PARAMETER;
  }
  PVOID expected = nullptr;
  if (!__atomic_compare_exchange_n(
    &g_nsi_legacy_handler,
    &expected,
    handler,
    0,
    __ATOMIC_ACQ_REL,
    __ATOMIC_ACQUIRE
  )) {
    return STATUS_INVALID_PARAMETER;
  }
  __atomic_store_n(&g_nsi_legacy_refs, 2, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NsiDeregisterLegacyHandler(PVOID handler)
{
  iphlp_ensure_init();
  PVOID expected = handler;
  if (!__atomic_compare_exchange_n(
    &g_nsi_legacy_handler,
    &expected,
    nullptr,
    0,
    __ATOMIC_ACQ_REL,
    __ATOMIC_ACQUIRE
  )) {
    return STATUS_INVALID_PARAMETER;
  }
  __atomic_sub_fetch(&g_nsi_legacy_refs, 1, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

typedef struct _NETIO_SOCKADDR_IN {
  USHORT sin_family;
  USHORT sin_port;
  UCHAR sin_addr[4];
  UCHAR sin_zero[8];
} NETIO_SOCKADDR_IN;

typedef struct _NETIO_SOCKADDR_IN6 {
  USHORT sin6_family;
  USHORT sin6_port;
  ULONG sin6_flowinfo;
  UCHAR sin6_addr[16];
  ULONG sin6_scope_id;
} NETIO_SOCKADDR_IN6;

typedef union _NETIO_SOCKADDR_INET {
  NETIO_SOCKADDR_IN Ipv4;
  NETIO_SOCKADDR_IN6 Ipv6;
  USHORT si_family;
} NETIO_SOCKADDR_INET, *PNETIO_SOCKADDR_INET;

MIME_STATIC_ASSERT(sizeof(NETIO_SOCKADDR_INET) == 28, "SOCKADDR_INET size");

typedef struct _NETIO_IP_ADDRESS_PREFIX {
  NETIO_SOCKADDR_INET Prefix;
  UCHAR PrefixLength;
  UCHAR Pad[3];
} NETIO_IP_ADDRESS_PREFIX;

MIME_STATIC_ASSERT(sizeof(NETIO_IP_ADDRESS_PREFIX) == 32, "IP_ADDRESS_PREFIX");

typedef struct _MIB_UNICASTIPADDRESS_ROW {
  NETIO_SOCKADDR_INET Address;
  ULONG Pad0;
  NET_LUID InterfaceLuid;
  NET_IFINDEX InterfaceIndex;
  ULONG PrefixOrigin;
  ULONG SuffixOrigin;
  ULONG ValidLifetime;
  ULONG PreferredLifetime;
  UCHAR OnLinkPrefixLength;
  BOOLEAN SkipAsSource;
  USHORT Pad1;
  ULONG DadState;
  ULONG ScopeId;
  LARGE_INTEGER CreationTimeStamp;
} MIB_UNICASTIPADDRESS_ROW, *PMIB_UNICASTIPADDRESS_ROW;

typedef struct _MIB_UNICASTIPADDRESS_TABLE {
  ULONG NumEntries;
  ULONG Pad;
  MIB_UNICASTIPADDRESS_ROW Table[1];
} MIB_UNICASTIPADDRESS_TABLE, *PMIB_UNICASTIPADDRESS_TABLE;

MIME_STATIC_ASSERT(sizeof(MIB_UNICASTIPADDRESS_ROW) == 0x50, "unicast row");
MIME_FIELD_AT(MIB_UNICASTIPADDRESS_ROW, InterfaceLuid, 0x20);
MIME_FIELD_AT(MIB_UNICASTIPADDRESS_ROW, OnLinkPrefixLength, 0x3C);
MIME_FIELD_AT(MIB_UNICASTIPADDRESS_TABLE, Table, 8);

typedef struct _MIB_IPINTERFACE_ROW {
  USHORT Family;
  USHORT Pad0[3];
  NET_LUID InterfaceLuid;
  NET_IFINDEX InterfaceIndex;
  ULONG MaxReassemblySize;
  ULONG64 InterfaceIdentifier;
  ULONG MinRouterAdvertisementInterval;
  ULONG MaxRouterAdvertisementInterval;
  BOOLEAN AdvertisingEnabled;
  BOOLEAN ForwardingEnabled;
  BOOLEAN WeakHostSend;
  BOOLEAN WeakHostReceive;
  BOOLEAN UseAutomaticMetric;
  BOOLEAN UseNeighborUnreachabilityDetection;
  BOOLEAN ManagedAddressConfigurationSupported;
  BOOLEAN OtherStatefulConfigurationSupported;
  BOOLEAN AdvertiseDefaultRoute;
  UCHAR Pad1[3];
  ULONG RouterDiscoveryBehavior;
  ULONG DadTransmits;
  ULONG BaseReachableTime;
  ULONG RetransmitTime;
  ULONG PathMtuDiscoveryTimeout;
  ULONG LinkLocalAddressBehavior;
  ULONG LinkLocalAddressTimeout;
  ULONG ZoneIndices[16];
  ULONG SitePrefixLength;
  ULONG Metric;
  ULONG NlMtu;
  BOOLEAN Connected;
  BOOLEAN SupportsWakeUpPatterns;
  BOOLEAN SupportsNeighborDiscovery;
  BOOLEAN SupportsRouterDiscovery;
  ULONG ReachableTime;
  UCHAR TransmitOffload;
  UCHAR ReceiveOffload;
  BOOLEAN DisableDefaultRoutes;
  UCHAR Pad2;
} MIB_IPINTERFACE_ROW, *PMIB_IPINTERFACE_ROW;

typedef struct _MIB_IPINTERFACE_TABLE {
  ULONG NumEntries;
  ULONG Pad;
  MIB_IPINTERFACE_ROW Table[1];
} MIB_IPINTERFACE_TABLE, *PMIB_IPINTERFACE_TABLE;

MIME_STATIC_ASSERT(sizeof(MIB_IPINTERFACE_ROW) == 0xA8, "ipinterface row");
MIME_FIELD_AT(MIB_IPINTERFACE_ROW, InterfaceLuid, 0x08);
MIME_FIELD_AT(MIB_IPINTERFACE_ROW, NlMtu, 0x98);
MIME_FIELD_AT(MIB_IPINTERFACE_TABLE, Table, 8);

typedef struct _MIB_IPFORWARD_ROW2 {
  NET_LUID InterfaceLuid;
  NET_IFINDEX InterfaceIndex;
  NETIO_IP_ADDRESS_PREFIX DestinationPrefix;
  NETIO_SOCKADDR_INET NextHop;
  UCHAR SitePrefixLength;
  UCHAR Pad0[3];
  ULONG ValidLifetime;
  ULONG PreferredLifetime;
  ULONG Metric;
  ULONG Protocol;
  BOOLEAN Loopback;
  BOOLEAN AutoconfigureAddress;
  BOOLEAN Publish;
  BOOLEAN Immortal;
  ULONG Age;
  ULONG Origin;
} MIB_IPFORWARD_ROW2, *PMIB_IPFORWARD_ROW2;

typedef struct _MIB_IPFORWARD_TABLE2 {
  ULONG NumEntries;
  ULONG Pad;
  MIB_IPFORWARD_ROW2 Table[1];
} MIB_IPFORWARD_TABLE2, *PMIB_IPFORWARD_TABLE2;

MIME_STATIC_ASSERT(sizeof(MIB_IPFORWARD_ROW2) == 0x68, "ipforward row2");
MIME_FIELD_AT(MIB_IPFORWARD_ROW2, SitePrefixLength, 0x48);
MIME_FIELD_AT(MIB_IPFORWARD_TABLE2, Table, 8);

typedef struct _MIB_IPNET_ROW2 {
  NETIO_SOCKADDR_INET Address;
  NET_IFINDEX InterfaceIndex;
  NET_LUID InterfaceLuid;
  UCHAR PhysicalAddress[IF_MAX_PHYS_ADDRESS_LENGTH];
  ULONG PhysicalAddressLength;
  ULONG State;
  UCHAR Flags;
  UCHAR Pad0[3];
  ULONG ReachabilityTime;
} MIB_IPNET_ROW2, *PMIB_IPNET_ROW2;

MIME_STATIC_ASSERT(sizeof(MIB_IPNET_ROW2) == 0x58, "ipnet row2");

typedef struct _MIB_IPPATH_ROW {
  NETIO_SOCKADDR_INET Source;
  NETIO_SOCKADDR_INET Destination;
  NET_LUID InterfaceLuid;
  NET_IFINDEX InterfaceIndex;
  NETIO_SOCKADDR_INET CurrentNextHop;
  ULONG PathMtu;
  ULONG RttMean;
  ULONG RttDeviation;
  ULONG LastReachable;
  BOOLEAN IsReachable;
  UCHAR Pad0[3];
  ULONG64 LinkTransmitSpeed;
  ULONG64 LinkReceiveSpeed;
} MIB_IPPATH_ROW, *PMIB_IPPATH_ROW;

typedef struct _SOCKADDR_IN6_PAIR {
  NETIO_SOCKADDR_IN6 *SourceAddress;
  NETIO_SOCKADDR_IN6 *DestinationAddress;
} SOCKADDR_IN6_PAIR, *PSOCKADDR_IN6_PAIR;

typedef struct _DNS_INTERFACE_SETTINGS {
  ULONG Version;
  ULONG64 Flags;
  PWSTR Domain;
  PWSTR NameServer;
  PWSTR SearchList;
  ULONG RegistrationEnabled;
  ULONG RegisterAdapterName;
  ULONG EnableLLMNR;
  ULONG QueryAdapterName;
  PWSTR ProfileNameServer;
  ULONG DisableUnconstrainedQueries;
  PWSTR SupplementalSearchList;
} DNS_INTERFACE_SETTINGS, *PDNS_INTERFACE_SETTINGS;

typedef struct _NSI_IP_INTERFACE_RW {
  UCHAR Bytes[240];
} NSI_IP_INTERFACE_RW;

typedef struct _NSI_IP_INTERFACE_DYNAMIC {
  UCHAR Bytes[88];
} NSI_IP_INTERFACE_DYNAMIC;

typedef struct _NSI_IP_INTERFACE_STATIC {
  UCHAR Bytes[32];
} NSI_IP_INTERFACE_STATIC;

MIME_STATIC_ASSERT(sizeof(NSI_IP_INTERFACE_RW) == 240, "NSI_IP_INTERFACE_RW");
MIME_STATIC_ASSERT(
  sizeof(NSI_IP_INTERFACE_DYNAMIC) == 88,
  "NSI_IP_INTERFACE_DYNAMIC"
);
MIME_STATIC_ASSERT(
  sizeof(NSI_IP_INTERFACE_STATIC) == 32,
  "NSI_IP_INTERFACE_STATIC"
);

static ULONG read_u32(const UCHAR *p, ULONG off)
{
  ULONG v = 0;
  memcpy(&v, p + off, sizeof(v));
  return v;
}

static ULONG64 read_u64(const UCHAR *p, ULONG off)
{
  ULONG64 v = 0;
  memcpy(&v, p + off, sizeof(v));
  return v;
}

static void write_u32(UCHAR *p, ULONG off, ULONG v)
{
  memcpy(p + off, &v, sizeof(v));
}

NTSTATUS NTAPI ConvertLengthToIpv4Mask(ULONG mask_length, PULONG mask)
{
  if (!mask) {
    return STATUS_INVALID_PARAMETER;
  }
  if (mask_length > 32) {
    *mask = 0xFFFFFFFFu;
    return STATUS_INVALID_PARAMETER;
  }
  if (mask_length == 0) {
    *mask = 0;
    return STATUS_SUCCESS;
  }
  ULONG host_mask = 0xFFFFFFFFu << (32u - mask_length);
  *mask =
    ((host_mask & 0x000000FFu) << 24) |
    ((host_mask & 0x0000FF00u) << 8) |
    ((host_mask & 0x00FF0000u) >> 8) |
    ((host_mask & 0xFF000000u) >> 24);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ConvertIpv4MaskToLength(ULONG mask, PUCHAR mask_length)
{
  if (!mask_length) {
    return STATUS_INVALID_PARAMETER;
  }
  ULONG host_mask =
    ((mask & 0x000000FFu) << 24) |
    ((mask & 0x0000FF00u) << 8) |
    ((mask & 0x00FF0000u) >> 8) |
    ((mask & 0xFF000000u) >> 24);
  UCHAR len = 0;
  while (len < 32 && (host_mask & 0x80000000u)) {
    len++;
    host_mask <<= 1;
  }
  if (host_mask != 0) {
    return STATUS_INVALID_PARAMETER;
  }
  *mask_length = len;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ConvertCompartmentGuidToId(
  const GUID *compartment_guid,
  PULONG compartment_id
)
{
  if (!compartment_guid || !compartment_id) {
    return STATUS_INVALID_PARAMETER;
  }
  ULONG id = 0;
  NTSTATUS status = nsi_get_parameter(
    NSI_NDIS_COMPARTMENT_GUID,
    compartment_guid,
    sizeof(*compartment_guid),
    NSI_PARAM_STATIC,
    &id,
    sizeof(id),
    0
  );
  if (NT_SUCCESS(status)) {
    *compartment_id = id;
    return STATUS_SUCCESS;
  }
  *compartment_id = 1;
  return STATUS_SUCCESS;
}

ULONG NTAPI GetDefaultCompartmentId(void)
{
  iphlp_ensure_init();
  ULONG id = __atomic_load_n(&g_default_compartment_id, __ATOMIC_ACQUIRE);
  return id ? id : 1u;
}

NTSTATUS NTAPI ConvertCompartmentIdToGuid(
  ULONG compartment_id,
  GUID *compartment_guid
)
{
  if (!compartment_guid || compartment_id == 0) {
    return STATUS_INVALID_PARAMETER;
  }
  static const GUID default_guid = {
    0x10000001u, 0x0000u, 0x0000u,
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01}
  };
  *compartment_guid = default_guid;
  compartment_guid->Data1 = 0x10000000u | compartment_id;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ConvertInterfaceLuidToNameW(
  const NET_LUID *interface_luid,
  PWSTR interface_name,
  SIZE_T length
)
{
  if (!interface_luid || !interface_name || length < 16) {
    return STATUS_INVALID_PARAMETER;
  }
  ULONG type = (ULONG)((interface_luid->Value >> 48) & 0xFFFFu);
  ULONG idx = (ULONG)((interface_luid->Value >> 24) & 0xFFFFFFu);
  const WCHAR *prefix = (type == 24) ? L"loopback_" : L"ethernet_";
  SIZE_T pos = 0;
  while (prefix[pos] && pos + 1 < length) {
    interface_name[pos] = prefix[pos];
    pos++;
  }
  WCHAR digits[16];
  ULONG dlen = 0;
  ULONG v = idx;
  do {
    digits[dlen++] = (WCHAR)(L'0' + (v % 10u));
    v /= 10u;
  } while (v && dlen < 15);
  if (pos + dlen + 1 > length) {
    return STATUS_BUFFER_TOO_SMALL;
  }
  while (dlen > 0) {
    interface_name[pos++] = digits[--dlen];
  }
  interface_name[pos] = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ConvertInterfaceLuidToNameA(
  const NET_LUID *interface_luid,
  PSTR interface_name,
  SIZE_T length
)
{
  if (!interface_luid || !interface_name || length == 0) {
    return STATUS_INVALID_PARAMETER;
  }
  WCHAR wbuf[64];
  NTSTATUS st = ConvertInterfaceLuidToNameW(
    interface_luid, wbuf, RTL_NUMBER_OF(wbuf)
  );
  if (!NT_SUCCESS(st)) {
    return st;
  }
  SIZE_T i = 0;
  while (wbuf[i] && i + 1 < length) {
    interface_name[i] = (CHAR)wbuf[i];
    i++;
  }
  if (wbuf[i]) {
    return STATUS_BUFFER_TOO_SMALL;
  }
  interface_name[i] = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ConvertInterfaceNameToLuidW(
  PCWSTR interface_name,
  NET_LUID *interface_luid
)
{
  if (!interface_name || !interface_luid) {
    return STATUS_INVALID_PARAMETER;
  }
  ULONG type = 6;
  const WCHAR *p = interface_name;
  if (p[0] == L'l' && p[1] == L'o') {
    type = 24;
  }
  while (*p && *p != L'_') {
    p++;
  }
  if (*p != L'_') {
    return STATUS_INVALID_PARAMETER;
  }
  p++;
  ULONG idx = 0;
  while (*p >= L'0' && *p <= L'9') {
    idx = idx * 10u + (ULONG)(*p - L'0');
    p++;
  }
  interface_luid->Value = ((ULONG64)type << 48) | ((ULONG64)idx << 24);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ConvertInterfaceNameToLuidA(
  PCSTR interface_name,
  NET_LUID *interface_luid
)
{
  if (!interface_name || !interface_luid) {
    return STATUS_INVALID_PARAMETER;
  }
  WCHAR wbuf[64];
  SIZE_T i = 0;
  while (interface_name[i] && i + 1 < RTL_NUMBER_OF(wbuf)) {
    wbuf[i] = (WCHAR)(UCHAR)interface_name[i];
    i++;
  }
  wbuf[i] = 0;
  return ConvertInterfaceNameToLuidW(wbuf, interface_luid);
}

PSTR NTAPI if_indextoname(NET_IFINDEX interface_index, PSTR interface_name)
{
  if (!interface_name || !interface_index) {
    return nullptr;
  }
  NET_LUID luid = {};
  if (!NT_SUCCESS(ConvertInterfaceIndexToLuid(interface_index, &luid))) {
    return nullptr;
  }
  if (!NT_SUCCESS(ConvertInterfaceLuidToNameA(&luid, interface_name, 256))) {
    return nullptr;
  }
  return interface_name;
}

NET_IFINDEX NTAPI if_nametoindex(PCSTR interface_name)
{
  if (!interface_name) {
    return 0;
  }
  NET_LUID luid = {};
  if (!NT_SUCCESS(ConvertInterfaceNameToLuidA(interface_name, &luid))) {
    return 0;
  }
  NET_IFINDEX idx = 0;
  if (!NT_SUCCESS(ConvertInterfaceLuidToIndex(&luid, &idx))) {
    return 0;
  }
  return idx;
}

ULONG NTAPI GetInterfaceCompartmentId(const NET_LUID *interface_luid)
{
  if (!interface_luid) {
    return 1;
  }
  ULONG comp = 1;
  NSI_NDIS_IFINFO_DYNAMIC dyn = {};
  if (NT_SUCCESS(nsi_get_all(
    NSI_NDIS_IFINFO,
    &interface_luid->Value,
    sizeof(interface_luid->Value),
    nullptr,
    0,
    &dyn,
    sizeof(dyn),
    nullptr,
    0
  ))) {
    comp = dyn.CompartmentId ? dyn.CompartmentId : 1;
  }
  return comp;
}

NTSTATUS NTAPI OpenCompartment(ULONG compartment_id, PHANDLE compartment_handle)
{
  if (!compartment_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  ULONG id = compartment_id ? compartment_id : 1;
  ULONG *obj = alloc_zero(sizeof(*obj), NETIO_NSI_TAG);
  if (!obj) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  *obj = id;
  *compartment_handle = (HANDLE)obj;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI CloseCompartment(HANDLE compartment_handle)
{
  if (!compartment_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  ExFreePool(compartment_handle);
  return STATUS_SUCCESS;
}

void NTAPI InitializeUnicastIpAddressEntry(PMIB_UNICASTIPADDRESS_ROW row)
{
  if (!row) {
    return;
  }
  memset(row, 0, sizeof(*row));
  row->PrefixOrigin = 0x10;
  row->SuffixOrigin = 0x10;
  row->ValidLifetime = 0xFFFFFFFFu;
  row->PreferredLifetime = 0xFFFFFFFFu;
  row->OnLinkPrefixLength = 0xFF;
  row->SkipAsSource = FALSE;
}

static void fill_unicast_row(
  PMIB_UNICASTIPADDRESS_ROW dst,
  USHORT family,
  ULONG64 luid,
  const UCHAR *addr,
  const NSI_IP_UNICAST_RW *rw,
  const NSI_IP_UNICAST_DYNAMIC *dyn,
  const NSI_IP_UNICAST_STATIC *fix
)
{
  memset(dst, 0, sizeof(*dst));
  dst->Address.si_family = family;
  if (family == NETIO_AF_INET) {
    memcpy(dst->Address.Ipv4.sin_addr, addr, 4);
  }
  else if (family == NETIO_AF_INET6) {
    memcpy(dst->Address.Ipv6.sin6_addr, addr, 16);
    dst->Address.Ipv6.sin6_scope_id = dyn ? dyn->ScopeId : 0;
  }
  dst->InterfaceLuid.Value = luid;
  NET_IFINDEX idx = 0;
  NET_LUID nl = {.Value = luid};
  if (NT_SUCCESS(ConvertInterfaceLuidToIndex(&nl, &idx))) {
    dst->InterfaceIndex = idx;
  }
  if (rw) {
    dst->PreferredLifetime = rw->PreferredLifetime;
    dst->ValidLifetime = rw->ValidLifetime;
    dst->PrefixOrigin = rw->PrefixOrigin;
    dst->SuffixOrigin = rw->SuffixOrigin;
    dst->OnLinkPrefixLength = (UCHAR)rw->OnLinkPrefixLength;
  }
  if (dyn) {
    dst->ScopeId = dyn->ScopeId;
    dst->DadState = dyn->DadState;
  }
  if (fix) {
    dst->CreationTimeStamp.QuadPart = (LONGLONG)fix->CreationTime;
  }
}

NTSTATUS NTAPI GetUnicastIpAddressEntry(PMIB_UNICASTIPADDRESS_ROW row)
{
  if (!row) {
    return STATUS_INVALID_PARAMETER;
  }
  USHORT family = row->Address.si_family;
  const NSI_MODULEID *mod = ip_module_for_family(family);
  if (!mod) {
    return STATUS_INVALID_PARAMETER;
  }

  NET_LUID luid = row->InterfaceLuid;
  if (!luid.Value) {
    if (!row->InterfaceIndex) {
      return STATUS_INVALID_PARAMETER;
    }
    NTSTATUS st = ConvertInterfaceIndexToLuid(row->InterfaceIndex, &luid);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }

  NSI_IP_UNICAST_RW rw = {};
  NSI_IP_UNICAST_DYNAMIC dyn = {};
  NSI_IP_UNICAST_STATIC fix = {};
  NTSTATUS status;

  if (family == NETIO_AF_INET) {
    NSI_IPV4_UNICAST_KEY key = {};
    key.Luid = luid.Value;
    memcpy(key.Address, row->Address.Ipv4.sin_addr, 4);
    status = NsiGetAllParameters(
      NSI_STORE_ACTIVE,
      mod,
      NSI_IP_UNICAST,
      &key,
      sizeof(key),
      &rw,
      sizeof(rw),
      &dyn,
      sizeof(dyn),
      &fix,
      sizeof(fix)
    );
    if (NT_SUCCESS(status)) {
      fill_unicast_row(row, family, luid.Value, key.Address, &rw, &dyn, &fix);
    }
  }
  else {
    NSI_IPV6_UNICAST_KEY key = {};
    key.Luid = luid.Value;
    memcpy(key.Address, row->Address.Ipv6.sin6_addr, 16);
    status = NsiGetAllParameters(
      NSI_STORE_ACTIVE,
      mod,
      NSI_IP_UNICAST,
      &key,
      sizeof(key),
      &rw,
      sizeof(rw),
      &dyn,
      sizeof(dyn),
      &fix,
      sizeof(fix)
    );
    if (NT_SUCCESS(status)) {
      fill_unicast_row(row, family, luid.Value, key.Address, &rw, &dyn, &fix);
    }
  }
  return status;
}

NTSTATUS NTAPI GetUnicastIpAddressTable(
  USHORT family,
  PMIB_UNICASTIPADDRESS_TABLE *table
)
{
  if (!table) {
    return STATUS_INVALID_PARAMETER;
  }
  if (
    family != NETIO_AF_UNSPEC &&
    family != NETIO_AF_INET &&
    family != NETIO_AF_INET6
  ) {
    return STATUS_INVALID_PARAMETER;
  }
  *table = nullptr;

  void *k4 = nullptr, *rw4 = nullptr, *d4 = nullptr, *s4 = nullptr;
  void *k6 = nullptr, *rw6 = nullptr, *d6 = nullptr, *s6 = nullptr;
  ULONG c4 = 0, c6 = 0;

  if (family == NETIO_AF_UNSPEC || family == NETIO_AF_INET) {
    NTSTATUS st = nsi_enumerate_mod(
      &g_ipv4_module,
      NSI_STORE_ACTIVE,
      NSI_IP_UNICAST,
      sizeof(NSI_IPV4_UNICAST_KEY),
      sizeof(NSI_IP_UNICAST_RW),
      sizeof(NSI_IP_UNICAST_DYNAMIC),
      sizeof(NSI_IP_UNICAST_STATIC),
      &k4,
      &rw4,
      &d4,
      &s4,
      &c4
    );
    if (!NT_SUCCESS(st) && family == NETIO_AF_INET) {
      return st;
    }
  }

  if (family == NETIO_AF_UNSPEC || family == NETIO_AF_INET6) {
    NTSTATUS st = nsi_enumerate_mod(
      &g_ipv6_module,
      NSI_STORE_ACTIVE,
      NSI_IP_UNICAST,
      sizeof(NSI_IPV6_UNICAST_KEY),
      sizeof(NSI_IP_UNICAST_RW),
      sizeof(NSI_IP_UNICAST_DYNAMIC),
      sizeof(NSI_IP_UNICAST_STATIC),
      &k6,
      &rw6,
      &d6,
      &s6,
      &c6
    );
    if (!NT_SUCCESS(st) && family == NETIO_AF_INET6) {
      NsiFreeTable(k4, rw4, d4, s4);
      return st;
    }
  }

  ULONG total = c4 + c6;
  SIZE_T bytes =
    offsetof(MIB_UNICASTIPADDRESS_TABLE, Table) +
    (SIZE_T)(total ? total : 1) * sizeof(MIB_UNICASTIPADDRESS_ROW);
  PMIB_UNICASTIPADDRESS_TABLE out = alloc_zero(bytes, NETIO_MIB_TAG);
  if (!out) {
    NsiFreeTable(k4, rw4, d4, s4);
    NsiFreeTable(k6, rw6, d6, s6);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  out->NumEntries = total;
  ULONG pos = 0;
  for (ULONG i = 0; i < c4; i++) {
    const NSI_IPV4_UNICAST_KEY *k = &((const NSI_IPV4_UNICAST_KEY *)k4)[i];
    const NSI_IP_UNICAST_RW *r =
      rw4 ? &((const NSI_IP_UNICAST_RW *)rw4)[i] : nullptr;
    const NSI_IP_UNICAST_DYNAMIC *d =
      d4 ? &((const NSI_IP_UNICAST_DYNAMIC *)d4)[i] : nullptr;
    const NSI_IP_UNICAST_STATIC *s =
      s4 ? &((const NSI_IP_UNICAST_STATIC *)s4)[i] : nullptr;
    fill_unicast_row(
      &out->Table[pos++], NETIO_AF_INET, k->Luid, k->Address, r, d, s
    );
  }
  for (ULONG i = 0; i < c6; i++) {
    const NSI_IPV6_UNICAST_KEY *k = &((const NSI_IPV6_UNICAST_KEY *)k6)[i];
    const NSI_IP_UNICAST_RW *r =
      rw6 ? &((const NSI_IP_UNICAST_RW *)rw6)[i] : nullptr;
    const NSI_IP_UNICAST_DYNAMIC *d =
      d6 ? &((const NSI_IP_UNICAST_DYNAMIC *)d6)[i] : nullptr;
    const NSI_IP_UNICAST_STATIC *s =
      s6 ? &((const NSI_IP_UNICAST_STATIC *)s6)[i] : nullptr;
    fill_unicast_row(
      &out->Table[pos++], NETIO_AF_INET6, k->Luid, k->Address, r, d, s
    );
  }

  NsiFreeTable(k4, rw4, d4, s4);
  NsiFreeTable(k6, rw6, d6, s6);
  *table = out;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI CreateUnicastIpAddressEntry(const MIB_UNICASTIPADDRESS_ROW *row)
{
  if (!row) {
    return STATUS_INVALID_PARAMETER;
  }
  USHORT family = row->Address.si_family;
  const NSI_MODULEID *mod = ip_module_for_family(family);
  if (!mod) {
    return STATUS_INVALID_PARAMETER;
  }

  NET_LUID luid = row->InterfaceLuid;
  if (!luid.Value && row->InterfaceIndex) {
    NTSTATUS st = ConvertInterfaceIndexToLuid(row->InterfaceIndex, &luid);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }

  NSI_IP_UNICAST_RW rw = {};
  rw.PreferredLifetime = row->PreferredLifetime;
  rw.ValidLifetime = row->ValidLifetime;
  rw.PrefixOrigin = row->PrefixOrigin;
  rw.SuffixOrigin = row->SuffixOrigin;
  rw.OnLinkPrefixLength = row->OnLinkPrefixLength;

  if (family == NETIO_AF_INET) {
    NSI_IPV4_UNICAST_KEY key = {};
    key.Luid = luid.Value;
    memcpy(key.Address, row->Address.Ipv4.sin_addr, 4);
    return NsiSetAllParameters(
      NSI_STORE_ACTIVE,
      1,
      mod,
      NSI_IP_UNICAST,
      &key,
      sizeof(key),
      &rw,
      sizeof(rw)
    );
  }

  NSI_IPV6_UNICAST_KEY key = {};
  key.Luid = luid.Value;
  memcpy(key.Address, row->Address.Ipv6.sin6_addr, 16);
  return NsiSetAllParameters(
    NSI_STORE_ACTIVE, 1, mod, NSI_IP_UNICAST, &key, sizeof(key), &rw, sizeof(rw)
  );
}

NTSTATUS NTAPI DeleteUnicastIpAddressEntry(const MIB_UNICASTIPADDRESS_ROW *row)
{
  if (!row) {
    return STATUS_INVALID_PARAMETER;
  }
  USHORT family = row->Address.si_family;
  const NSI_MODULEID *mod = ip_module_for_family(family);
  if (!mod) {
    return STATUS_INVALID_PARAMETER;
  }

  NET_LUID luid = row->InterfaceLuid;
  if (!luid.Value && row->InterfaceIndex) {
    NTSTATUS st = ConvertInterfaceIndexToLuid(row->InterfaceIndex, &luid);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }

  if (family == NETIO_AF_INET) {
    NSI_IPV4_UNICAST_KEY key = {};
    key.Luid = luid.Value;
    memcpy(key.Address, row->Address.Ipv4.sin_addr, 4);
    return NsiSetAllParameters(
      NSI_STORE_ACTIVE, 3, mod, NSI_IP_UNICAST, &key, sizeof(key), nullptr, 0
    );
  }

  NSI_IPV6_UNICAST_KEY key = {};
  key.Luid = luid.Value;
  memcpy(key.Address, row->Address.Ipv6.sin6_addr, 16);
  return NsiSetAllParameters(
    NSI_STORE_ACTIVE, 3, mod, NSI_IP_UNICAST, &key, sizeof(key), nullptr, 0
  );
}

void NTAPI InitializeIpInterfaceEntry(PMIB_IPINTERFACE_ROW row)
{
  if (!row) {
    return;
  }
  memset(row, 0xFF, sizeof(*row));
  row->Family = 0;
  row->InterfaceLuid.Value = 0;
  row->InterfaceIndex = 0;
  row->BaseReachableTime = 0;
  row->RetransmitTime = 0;
  row->PathMtuDiscoveryTimeout = 0;
  row->NlMtu = 0;
}

static void fill_ip_interface_row(
  PMIB_IPINTERFACE_ROW dst,
  USHORT family,
  ULONG64 luid,
  const NSI_IP_INTERFACE_RW *rw,
  const NSI_IP_INTERFACE_DYNAMIC *dyn,
  const NSI_IP_INTERFACE_STATIC *fix
)
{
  memset(dst, 0, sizeof(*dst));
  dst->Family = family;
  dst->InterfaceLuid.Value = luid;
  NET_LUID nl = {.Value = luid};
  NET_IFINDEX idx = 0;
  if (NT_SUCCESS(ConvertInterfaceLuidToIndex(&nl, &idx))) {
    dst->InterfaceIndex = idx;
  }
  if (rw) {
    const UCHAR *b = rw->Bytes;
    dst->AdvertisingEnabled = b[0] ? TRUE : FALSE;
    dst->ForwardingEnabled = b[1] ? TRUE : FALSE;
    dst->WeakHostSend = b[3] ? TRUE : FALSE;
    dst->WeakHostReceive = b[4] ? TRUE : FALSE;
    dst->UseNeighborUnreachabilityDetection = b[5] ? TRUE : FALSE;
    dst->UseAutomaticMetric = b[6] ? TRUE : FALSE;
    dst->ManagedAddressConfigurationSupported = b[10] ? TRUE : FALSE;
    dst->OtherStatefulConfigurationSupported = b[11] ? TRUE : FALSE;
    dst->AdvertiseDefaultRoute = b[12] ? TRUE : FALSE;
    dst->RouterDiscoveryBehavior = read_u32(b, 20);
    dst->Metric = read_u32(b, 28);
    dst->BaseReachableTime = read_u32(b, 32);
    dst->RetransmitTime = read_u32(b, 36);
    dst->PathMtuDiscoveryTimeout = read_u32(b, 40);
    dst->DadTransmits = read_u32(b, 44);
    dst->LinkLocalAddressBehavior = read_u32(b, 48);
    dst->LinkLocalAddressTimeout = read_u32(b, 52);
    memcpy(dst->ZoneIndices, b + 56, sizeof(dst->ZoneIndices));
    dst->NlMtu = read_u32(b, 120);
    dst->SitePrefixLength = read_u32(b, 124);
  }
  if (dyn) {
    const UCHAR *b = dyn->Bytes;
    ULONG d_idx = read_u32(b, 0);
    if (d_idx) {
      dst->InterfaceIndex = d_idx;
    }
    dst->SupportsWakeUpPatterns = b[8] ? TRUE : FALSE;
    dst->ReachableTime = read_u32(b, 12);
    dst->Connected = read_u32(b, 16) ? TRUE : FALSE;
    dst->TransmitOffload = b[32];
    dst->ReceiveOffload = b[33];
  }
  if (fix) {
    const UCHAR *b = fix->Bytes;
    dst->SupportsNeighborDiscovery = b[0] ? TRUE : FALSE;
    dst->SupportsRouterDiscovery = b[1] ? TRUE : FALSE;
    dst->MaxReassemblySize = 0xFFFFu;
    dst->InterfaceIdentifier = read_u64(b, 16);
  }
}

NTSTATUS NTAPI GetIpInterfaceEntry(PMIB_IPINTERFACE_ROW row)
{
  if (!row) {
    return STATUS_INVALID_PARAMETER;
  }
  const NSI_MODULEID *mod = ip_module_for_family(row->Family);
  if (!mod) {
    return STATUS_INVALID_PARAMETER;
  }

  NET_LUID luid = row->InterfaceLuid;
  if (!luid.Value) {
    if (!row->InterfaceIndex) {
      return STATUS_INVALID_PARAMETER;
    }
    NTSTATUS st = ConvertInterfaceIndexToLuid(row->InterfaceIndex, &luid);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }

  NSI_IP_INTERFACE_RW rw = {};
  NSI_IP_INTERFACE_DYNAMIC dyn = {};
  NSI_IP_INTERFACE_STATIC fix = {};
  NTSTATUS status = NsiGetAllParameters(
    NSI_STORE_ACTIVE,
    mod,
    NSI_IP_INTERFACE,
    &luid.Value,
    sizeof(luid.Value),
    &rw,
    sizeof(rw),
    &dyn,
    sizeof(dyn),
    &fix,
    sizeof(fix)
  );
  if (NT_SUCCESS(status)) {
    fill_ip_interface_row(row, row->Family, luid.Value, &rw, &dyn, &fix);
  }
  return status;
}

NTSTATUS NTAPI GetIpInterfaceTable(
  USHORT family,
  PMIB_IPINTERFACE_TABLE *table
)
{
  if (!table) {
    return STATUS_INVALID_PARAMETER;
  }
  if (
    family != NETIO_AF_UNSPEC &&
    family != NETIO_AF_INET &&
    family != NETIO_AF_INET6
  ) {
    return STATUS_INVALID_PARAMETER;
  }
  *table = nullptr;

  void *k4 = nullptr, *rw4 = nullptr, *d4 = nullptr, *s4 = nullptr;
  void *k6 = nullptr, *rw6 = nullptr, *d6 = nullptr, *s6 = nullptr;
  ULONG c4 = 0, c6 = 0;

  if (family == NETIO_AF_UNSPEC || family == NETIO_AF_INET) {
    NTSTATUS st = nsi_enumerate_mod(
      &g_ipv4_module,
      NSI_STORE_ACTIVE,
      NSI_IP_INTERFACE,
      sizeof(ULONG64),
      sizeof(NSI_IP_INTERFACE_RW),
      sizeof(NSI_IP_INTERFACE_DYNAMIC),
      sizeof(NSI_IP_INTERFACE_STATIC),
      &k4,
      &rw4,
      &d4,
      &s4,
      &c4
    );
    if (!NT_SUCCESS(st) && family == NETIO_AF_INET) {
      return st;
    }
  }

  if (family == NETIO_AF_UNSPEC || family == NETIO_AF_INET6) {
    NTSTATUS st = nsi_enumerate_mod(
      &g_ipv6_module,
      NSI_STORE_ACTIVE,
      NSI_IP_INTERFACE,
      sizeof(ULONG64),
      sizeof(NSI_IP_INTERFACE_RW),
      sizeof(NSI_IP_INTERFACE_DYNAMIC),
      sizeof(NSI_IP_INTERFACE_STATIC),
      &k6,
      &rw6,
      &d6,
      &s6,
      &c6
    );
    if (!NT_SUCCESS(st) && family == NETIO_AF_INET6) {
      NsiFreeTable(k4, rw4, d4, s4);
      return st;
    }
  }

  ULONG total = c4 + c6;
  SIZE_T bytes =
    offsetof(MIB_IPINTERFACE_TABLE, Table) +
    (SIZE_T)(total ? total : 1) * sizeof(MIB_IPINTERFACE_ROW);
  PMIB_IPINTERFACE_TABLE out = alloc_zero(bytes, NETIO_MIB_TAG);
  if (!out) {
    NsiFreeTable(k4, rw4, d4, s4);
    NsiFreeTable(k6, rw6, d6, s6);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  out->NumEntries = total;
  ULONG pos = 0;
  for (ULONG i = 0; i < c4; i++) {
    ULONG64 luid = ((const ULONG64 *)k4)[i];
    const NSI_IP_INTERFACE_RW *r =
      rw4 ? &((const NSI_IP_INTERFACE_RW *)rw4)[i] : nullptr;
    const NSI_IP_INTERFACE_DYNAMIC *d =
      d4 ? &((const NSI_IP_INTERFACE_DYNAMIC *)d4)[i] : nullptr;
    const NSI_IP_INTERFACE_STATIC *s =
      s4 ? &((const NSI_IP_INTERFACE_STATIC *)s4)[i] : nullptr;
    fill_ip_interface_row(&out->Table[pos++], NETIO_AF_INET, luid, r, d, s);
  }
  for (ULONG i = 0; i < c6; i++) {
    ULONG64 luid = ((const ULONG64 *)k6)[i];
    const NSI_IP_INTERFACE_RW *r =
      rw6 ? &((const NSI_IP_INTERFACE_RW *)rw6)[i] : nullptr;
    const NSI_IP_INTERFACE_DYNAMIC *d =
      d6 ? &((const NSI_IP_INTERFACE_DYNAMIC *)d6)[i] : nullptr;
    const NSI_IP_INTERFACE_STATIC *s =
      s6 ? &((const NSI_IP_INTERFACE_STATIC *)s6)[i] : nullptr;
    fill_ip_interface_row(&out->Table[pos++], NETIO_AF_INET6, luid, r, d, s);
  }

  NsiFreeTable(k4, rw4, d4, s4);
  NsiFreeTable(k6, rw6, d6, s6);
  *table = out;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SetIpInterfaceEntry(PMIB_IPINTERFACE_ROW row)
{
  if (!row) {
    return STATUS_INVALID_PARAMETER;
  }
  const NSI_MODULEID *mod = ip_module_for_family(row->Family);
  if (!mod) {
    return STATUS_INVALID_PARAMETER;
  }

  NET_LUID luid = row->InterfaceLuid;
  if (!luid.Value && row->InterfaceIndex) {
    NTSTATUS st = ConvertInterfaceIndexToLuid(row->InterfaceIndex, &luid);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }

  NSI_IP_INTERFACE_RW rw = {};
  UCHAR *b = rw.Bytes;
  b[0] = row->AdvertisingEnabled;
  b[1] = row->ForwardingEnabled;
  b[3] = row->WeakHostSend;
  b[4] = row->WeakHostReceive;
  b[5] = row->UseNeighborUnreachabilityDetection;
  b[6] = row->UseAutomaticMetric;
  b[10] = row->ManagedAddressConfigurationSupported;
  b[11] = row->OtherStatefulConfigurationSupported;
  b[12] = row->AdvertiseDefaultRoute;
  write_u32(b, 20, row->RouterDiscoveryBehavior);
  write_u32(b, 28, row->Metric);
  write_u32(b, 32, row->BaseReachableTime);
  write_u32(b, 36, row->RetransmitTime);
  write_u32(b, 40, row->PathMtuDiscoveryTimeout);
  write_u32(b, 44, row->DadTransmits);
  write_u32(b, 48, row->LinkLocalAddressBehavior);
  write_u32(b, 52, row->LinkLocalAddressTimeout);
  memcpy(b + 56, row->ZoneIndices, sizeof(row->ZoneIndices));
  write_u32(b, 120, row->NlMtu);
  write_u32(b, 124, row->SitePrefixLength);

  return NsiSetAllParameters(
    NSI_STORE_ACTIVE,
    0,
    mod,
    NSI_IP_INTERFACE,
    &luid.Value,
    sizeof(luid.Value),
    &rw,
    sizeof(rw)
  );
}

void NTAPI InitializeIpForwardEntry(PMIB_IPFORWARD_ROW2 row)
{
  if (!row) {
    return;
  }
  memset(row, 0, sizeof(*row));
  row->SitePrefixLength = 0xFF;
  row->ValidLifetime = 0xFFFFFFFFu;
  row->PreferredLifetime = 0xFFFFFFFFu;
  row->Metric = 0xFFFFFFFFu;
  row->Protocol = 0xFFFFFFFFu;
  row->Loopback = 0xFF;
  row->AutoconfigureAddress = 0xFF;
  row->Publish = 0xFF;
  row->Immortal = 0xFF;
}

static void fill_forward_row_v4(
  PMIB_IPFORWARD_ROW2 dst,
  const NSI_IPV4_FORWARD_KEY *key,
  const NSI_IP_FORWARD_RW *rw,
  const NSI_IPV4_FORWARD_DYNAMIC *dyn,
  const NSI_IP_FORWARD_STATIC *fix
)
{
  memset(dst, 0, sizeof(*dst));
  dst->InterfaceLuid.Value = key->Luid;
  dst->DestinationPrefix.Prefix.si_family = NETIO_AF_INET;
  memcpy(dst->DestinationPrefix.Prefix.Ipv4.sin_addr, key->Prefix, 4);
  dst->DestinationPrefix.PrefixLength = key->PrefixLength;
  dst->NextHop.si_family = NETIO_AF_INET;
  memcpy(dst->NextHop.Ipv4.sin_addr, key->NextHop, 4);
  if (rw) {
    dst->SitePrefixLength = (UCHAR)rw->SitePrefixLength;
    dst->ValidLifetime = rw->ValidLifetime;
    dst->PreferredLifetime = rw->PreferredLifetime;
    dst->Metric = rw->Metric;
    dst->Protocol = rw->Protocol;
    dst->Loopback = rw->Loopback;
    dst->AutoconfigureAddress = rw->AutoconfigureAddress;
    dst->Publish = rw->Publish;
    dst->Immortal = rw->Immortal;
  }
  if (dyn) {
    dst->Age = dyn->Age;
  }
  if (fix) {
    dst->Origin = fix->Origin;
    dst->InterfaceIndex = fix->Index;
  }
  if (!dst->InterfaceIndex && dst->InterfaceLuid.Value) {
    NET_LUID nl = dst->InterfaceLuid;
    ConvertInterfaceLuidToIndex(&nl, &dst->InterfaceIndex);
  }
}

static void fill_forward_row_v6(
  PMIB_IPFORWARD_ROW2 dst,
  const NSI_IPV6_FORWARD_KEY *key,
  const NSI_IP_FORWARD_RW *rw,
  const NSI_IPV6_FORWARD_DYNAMIC *dyn,
  const NSI_IP_FORWARD_STATIC *fix
)
{
  memset(dst, 0, sizeof(*dst));
  dst->InterfaceLuid.Value = key->Luid;
  dst->DestinationPrefix.Prefix.si_family = NETIO_AF_INET6;
  memcpy(dst->DestinationPrefix.Prefix.Ipv6.sin6_addr, key->Prefix, 16);
  dst->DestinationPrefix.PrefixLength = key->PrefixLength;
  dst->NextHop.si_family = NETIO_AF_INET6;
  memcpy(dst->NextHop.Ipv6.sin6_addr, key->NextHop, 16);
  if (rw) {
    dst->SitePrefixLength = (UCHAR)rw->SitePrefixLength;
    dst->ValidLifetime = rw->ValidLifetime;
    dst->PreferredLifetime = rw->PreferredLifetime;
    dst->Metric = rw->Metric;
    dst->Protocol = rw->Protocol;
    dst->Loopback = rw->Loopback;
    dst->AutoconfigureAddress = rw->AutoconfigureAddress;
    dst->Publish = rw->Publish;
    dst->Immortal = rw->Immortal;
  }
  if (dyn) {
    dst->Age = dyn->Age;
  }
  if (fix) {
    dst->Origin = fix->Origin;
    dst->InterfaceIndex = fix->Index;
  }
  if (!dst->InterfaceIndex && dst->InterfaceLuid.Value) {
    NET_LUID nl = dst->InterfaceLuid;
    ConvertInterfaceLuidToIndex(&nl, &dst->InterfaceIndex);
  }
}

NTSTATUS NTAPI GetIpForwardTable2(
  USHORT family,
  PMIB_IPFORWARD_TABLE2 *table
)
{
  if (!table) {
    return STATUS_INVALID_PARAMETER;
  }
  if (
    family != NETIO_AF_UNSPEC &&
    family != NETIO_AF_INET &&
    family != NETIO_AF_INET6
  ) {
    return STATUS_INVALID_PARAMETER;
  }
  *table = nullptr;

  void *k4 = nullptr, *rw4 = nullptr, *d4 = nullptr, *s4 = nullptr;
  void *k6 = nullptr, *rw6 = nullptr, *d6 = nullptr, *s6 = nullptr;
  ULONG c4 = 0, c6 = 0;

  if (family == NETIO_AF_UNSPEC || family == NETIO_AF_INET) {
    NTSTATUS st = nsi_enumerate_mod(
      &g_ipv4_module,
      NSI_STORE_ACTIVE,
      NSI_IP_FORWARD,
      sizeof(NSI_IPV4_FORWARD_KEY),
      sizeof(NSI_IP_FORWARD_RW),
      sizeof(NSI_IPV4_FORWARD_DYNAMIC),
      sizeof(NSI_IP_FORWARD_STATIC),
      &k4,
      &rw4,
      &d4,
      &s4,
      &c4
    );
    if (!NT_SUCCESS(st) && family == NETIO_AF_INET) {
      return st;
    }
  }

  if (family == NETIO_AF_UNSPEC || family == NETIO_AF_INET6) {
    NTSTATUS st = nsi_enumerate_mod(
      &g_ipv6_module,
      NSI_STORE_ACTIVE,
      NSI_IP_FORWARD,
      sizeof(NSI_IPV6_FORWARD_KEY),
      sizeof(NSI_IP_FORWARD_RW),
      sizeof(NSI_IPV6_FORWARD_DYNAMIC),
      sizeof(NSI_IP_FORWARD_STATIC),
      &k6,
      &rw6,
      &d6,
      &s6,
      &c6
    );
    if (!NT_SUCCESS(st) && family == NETIO_AF_INET6) {
      NsiFreeTable(k4, rw4, d4, s4);
      return st;
    }
  }

  ULONG total = c4 + c6;
  SIZE_T bytes =
    offsetof(MIB_IPFORWARD_TABLE2, Table) +
    (SIZE_T)(total ? total : 1) * sizeof(MIB_IPFORWARD_ROW2);
  PMIB_IPFORWARD_TABLE2 out = alloc_zero(bytes, NETIO_MIB_TAG);
  if (!out) {
    NsiFreeTable(k4, rw4, d4, s4);
    NsiFreeTable(k6, rw6, d6, s6);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  out->NumEntries = total;
  ULONG pos = 0;
  for (ULONG i = 0; i < c4; i++) {
    const NSI_IPV4_FORWARD_KEY *k = &((const NSI_IPV4_FORWARD_KEY *)k4)[i];
    const NSI_IP_FORWARD_RW *r =
      rw4 ? &((const NSI_IP_FORWARD_RW *)rw4)[i] : nullptr;
    const NSI_IPV4_FORWARD_DYNAMIC *d =
      d4 ? &((const NSI_IPV4_FORWARD_DYNAMIC *)d4)[i] : nullptr;
    const NSI_IP_FORWARD_STATIC *s =
      s4 ? &((const NSI_IP_FORWARD_STATIC *)s4)[i] : nullptr;
    fill_forward_row_v4(&out->Table[pos++], k, r, d, s);
  }
  for (ULONG i = 0; i < c6; i++) {
    const NSI_IPV6_FORWARD_KEY *k = &((const NSI_IPV6_FORWARD_KEY *)k6)[i];
    const NSI_IP_FORWARD_RW *r =
      rw6 ? &((const NSI_IP_FORWARD_RW *)rw6)[i] : nullptr;
    const NSI_IPV6_FORWARD_DYNAMIC *d =
      d6 ? &((const NSI_IPV6_FORWARD_DYNAMIC *)d6)[i] : nullptr;
    const NSI_IP_FORWARD_STATIC *s =
      s6 ? &((const NSI_IP_FORWARD_STATIC *)s6)[i] : nullptr;
    fill_forward_row_v6(&out->Table[pos++], k, r, d, s);
  }

  NsiFreeTable(k4, rw4, d4, s4);
  NsiFreeTable(k6, rw6, d6, s6);
  *table = out;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI GetBestRoute2(
  const NET_LUID *interface_luid,
  NET_IFINDEX interface_index,
  const NETIO_SOCKADDR_INET *source_address,
  const NETIO_SOCKADDR_INET *destination_address,
  ULONG address_sort_options,
  PMIB_IPFORWARD_ROW2 best_route,
  PNETIO_SOCKADDR_INET best_source_address
)
{
  if (!destination_address || !best_route || !best_source_address) {
    return STATUS_INVALID_PARAMETER;
  }

  USHORT family = destination_address->si_family;
  NET_LUID luid = {};
  if (interface_luid && interface_luid->Value) {
    luid = *interface_luid;
  }
  else if (interface_index) {
    NTSTATUS st = ConvertInterfaceIndexToLuid(interface_index, &luid);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }

  if (family == NETIO_AF_INET) {
    NSI_IPV4_BEST_ROUTE_KEY key = {};
    key.CompartmentId = 1;
    memcpy(key.Destination, destination_address->Ipv4.sin_addr, 4);
    if (source_address && source_address->si_family == NETIO_AF_INET) {
      memcpy(key.Source, source_address->Ipv4.sin_addr, 4);
    }
    key.Luid = luid.Value;

    NSI_IPV4_BEST_ROUTE ans = {};
    NTSTATUS st = NsiGetAllParameters(
      NSI_STORE_ACTIVE,
      &g_ipv4_module,
      NSI_IP_BEST_ROUTE,
      &key,
      sizeof(key),
      nullptr,
      0,
      &ans,
      sizeof(ans),
      nullptr,
      0
    );
    if (!NT_SUCCESS(st)) {
      return st;
    }

    NSI_IP_FORWARD_RW rw = {};
    memcpy(&rw, ans.Rw, sizeof(ans.Rw));
    NSI_IPV4_FORWARD_DYNAMIC dyn = {};
    dyn.Age = ans.Age;
    fill_forward_row_v4(best_route, &ans.Key, &rw, &dyn, &ans.Static);
    memcpy(best_route->NextHop.Ipv4.sin_addr, ans.NextHop, 4);

    memset(best_source_address, 0, sizeof(*best_source_address));
    best_source_address->si_family = NETIO_AF_INET;
    memcpy(best_source_address->Ipv4.sin_addr, ans.Source, 4);
    return STATUS_SUCCESS;
  }

  if (family == NETIO_AF_INET6) {
    NSI_IPV6_BEST_ROUTE_KEY key = {};
    key.CompartmentId = 1;
    memcpy(key.Destination, destination_address->Ipv6.sin6_addr, 16);
    key.DestinationScope = destination_address->Ipv6.sin6_scope_id;
    if (source_address && source_address->si_family == NETIO_AF_INET6) {
      memcpy(key.Source, source_address->Ipv6.sin6_addr, 16);
      key.SourceScope = source_address->Ipv6.sin6_scope_id;
    }
    key.Luid = luid.Value;

    NSI_IPV6_BEST_ROUTE ans = {};
    NTSTATUS st = NsiGetAllParameters(
      NSI_STORE_ACTIVE,
      &g_ipv6_module,
      NSI_IP_BEST_ROUTE,
      &key,
      sizeof(key),
      nullptr,
      0,
      &ans,
      sizeof(ans),
      nullptr,
      0
    );
    if (!NT_SUCCESS(st)) {
      return st;
    }

    NSI_IP_FORWARD_RW rw = {};
    memcpy(&rw, ans.Rw, sizeof(ans.Rw));
    NSI_IPV6_FORWARD_DYNAMIC dyn = {};
    dyn.Age = ans.Age;
    fill_forward_row_v6(best_route, &ans.Key, &rw, &dyn, &ans.Static);
    memcpy(best_route->NextHop.Ipv6.sin6_addr, ans.NextHop, 16);

    memset(best_source_address, 0, sizeof(*best_source_address));
    best_source_address->si_family = NETIO_AF_INET6;
    memcpy(best_source_address->Ipv6.sin6_addr, ans.Source, 16);
    best_source_address->Ipv6.sin6_scope_id = ans.SourceScope;
    return STATUS_SUCCESS;
  }

  return STATUS_INVALID_PARAMETER;
}

static NTSTATUS forward_entry_op(
  ULONG store,
  ULONG action,
  const MIB_IPFORWARD_ROW2 *row
)
{
  if (!row) {
    return STATUS_INVALID_PARAMETER;
  }
  USHORT family = row->DestinationPrefix.Prefix.si_family;
  const NSI_MODULEID *mod = ip_module_for_family(family);
  if (!mod) {
    return STATUS_INVALID_PARAMETER;
  }

  NET_LUID luid = row->InterfaceLuid;
  if (!luid.Value && row->InterfaceIndex) {
    NTSTATUS st = ConvertInterfaceIndexToLuid(row->InterfaceIndex, &luid);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }

  NSI_IP_FORWARD_RW rw = {};
  rw.SitePrefixLength = row->SitePrefixLength;
  rw.ValidLifetime = row->ValidLifetime;
  rw.PreferredLifetime = row->PreferredLifetime;
  rw.Metric = row->Metric;
  rw.Protocol = row->Protocol;
  rw.Loopback = row->Loopback;
  rw.AutoconfigureAddress = row->AutoconfigureAddress;
  rw.Publish = row->Publish;
  rw.Immortal = row->Immortal;

  void *rw_ptr = (action == 3) ? nullptr : &rw;
  ULONG rw_len = (action == 3) ? 0 : sizeof(rw);

  if (family == NETIO_AF_INET) {
    NSI_IPV4_FORWARD_KEY key = {};
    key.CompartmentId = 1;
    memcpy(key.Prefix, row->DestinationPrefix.Prefix.Ipv4.sin_addr, 4);
    key.PrefixLength = row->DestinationPrefix.PrefixLength;
    key.Luid = luid.Value;
    key.Luid2 = luid.Value;
    memcpy(key.NextHop, row->NextHop.Ipv4.sin_addr, 4);
    return NsiSetAllParameters(
      store, action, mod, NSI_IP_FORWARD, &key, sizeof(key), rw_ptr, rw_len
    );
  }

  NSI_IPV6_FORWARD_KEY key = {};
  key.CompartmentId = 1;
  memcpy(key.Prefix, row->DestinationPrefix.Prefix.Ipv6.sin6_addr, 16);
  key.PrefixLength = row->DestinationPrefix.PrefixLength;
  key.Luid = luid.Value;
  key.Luid2 = luid.Value;
  memcpy(key.NextHop, row->NextHop.Ipv6.sin6_addr, 16);
  return NsiSetAllParameters(
    store, action, mod, NSI_IP_FORWARD, &key, sizeof(key), rw_ptr, rw_len
  );
}

NTSTATUS NTAPI CreateIpForwardEntry2(const MIB_IPFORWARD_ROW2 *row)
{
  return forward_entry_op(NSI_STORE_ACTIVE, 1, row);
}

NTSTATUS NTAPI DeleteIpForwardEntry2(const MIB_IPFORWARD_ROW2 *row)
{
  return forward_entry_op(NSI_STORE_ACTIVE, 3, row);
}

NTSTATUS NTAPI InternalCreateOrRefIpForwardEntry2(
  ULONG store,
  const MIB_IPFORWARD_ROW2 *row
)
{
  return forward_entry_op(store, 1, row);
}

NTSTATUS NTAPI GetIpNetEntry2(PMIB_IPNET_ROW2 row)
{
  if (!row) {
    return STATUS_INVALID_PARAMETER;
  }
  USHORT family = row->Address.si_family;
  const NSI_MODULEID *mod = ip_module_for_family(family);
  if (!mod) {
    return STATUS_INVALID_PARAMETER;
  }

  NET_LUID luid = row->InterfaceLuid;
  if (!luid.Value && row->InterfaceIndex) {
    NTSTATUS st = ConvertInterfaceIndexToLuid(row->InterfaceIndex, &luid);
    if (!NT_SUCCESS(st)) {
      return st;
    }
  }
  row->InterfaceLuid = luid;
  if (!row->InterfaceIndex && luid.Value) {
    ConvertInterfaceLuidToIndex(&luid, &row->InterfaceIndex);
  }

  MIB_IF_ROW2 if_row = {};
  if_row.InterfaceLuid = luid;
  if (NT_SUCCESS(GetIfEntry2Ex(MibIfEntryNormalWithoutStatistics, &if_row))) {
    row->PhysicalAddressLength = if_row.PhysicalAddressLength;
    memcpy(
      row->PhysicalAddress,
      if_row.PhysicalAddress,
      IF_MAX_PHYS_ADDRESS_LENGTH
    );
    row->State = 4;
    return STATUS_SUCCESS;
  }
  return STATUS_NOT_FOUND;
}

NTSTATUS NTAPI ResolveIpNetEntry2(
  PMIB_IPNET_ROW2 row,
  const NETIO_SOCKADDR_INET *source_address
)
{
  return GetIpNetEntry2(row);
}

NTSTATUS NTAPI GetIpPathEntry(PMIB_IPPATH_ROW row)
{
  if (!row) {
    return STATUS_INVALID_PARAMETER;
  }

  MIB_IPFORWARD_ROW2 route = {};
  NETIO_SOCKADDR_INET src = {};
  NTSTATUS st = GetBestRoute2(
    row->InterfaceLuid.Value ? &row->InterfaceLuid : nullptr,
    row->InterfaceIndex,
    row->Source.si_family ? &row->Source : nullptr,
    &row->Destination,
    0,
    &route,
    &src
  );
  if (!NT_SUCCESS(st)) {
    return st;
  }

  row->Source = src;
  row->InterfaceLuid = route.InterfaceLuid;
  row->InterfaceIndex = route.InterfaceIndex;
  row->CurrentNextHop = route.NextHop;
  row->IsReachable = TRUE;

  MIB_IF_ROW2 if_row = {};
  if_row.InterfaceLuid = route.InterfaceLuid;
  if (NT_SUCCESS(GetIfEntry2Ex(MibIfEntryNormalWithoutStatistics, &if_row))) {
    row->PathMtu = if_row.Mtu;
    row->LinkTransmitSpeed = if_row.TransmitLinkSpeed;
    row->LinkReceiveSpeed = if_row.ReceiveLinkSpeed;
  }
  else {
    row->PathMtu = 1500;
  }
  return STATUS_SUCCESS;
}

static NTSTATUS register_mib_notify(
  ULONG kind,
  USHORT family,
  PVOID callback,
  PVOID caller_context,
  BOOLEAN initial_notification,
  PHANDLE notification_handle
)
{
  iphlp_ensure_init();
  if (!callback || !notification_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  if (
    family != NETIO_AF_UNSPEC &&
    family != NETIO_AF_INET &&
    family != NETIO_AF_INET6
  ) {
    return STATUS_INVALID_PARAMETER;
  }

  NETIO_MIB_NOTIFY *reg = alloc_zero(sizeof(*reg), NETIO_NSI_TAG);
  if (!reg) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  reg->Kind = kind;
  reg->Family = family;
  reg->Callback = callback;
  reg->CallerContext = caller_context;

  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  InsertTailList(&g_netio_mib_notify_list, &reg->Link);
  KeReleaseSpinLock(&g_nsi_state_lock, irql);

  *notification_handle = (HANDLE)reg;

  if (initial_notification) {
    typedef void(NTAPI *PFN_MIB_CB)(PVOID ctx, PVOID row, ULONG type);
    PFN_MIB_CB cb = (PFN_MIB_CB)callback;
    if (kind == 1) {
      PMIB_UNICASTIPADDRESS_TABLE tbl = nullptr;
      if (NT_SUCCESS(GetUnicastIpAddressTable(family, &tbl)) && tbl) {
        for (ULONG i = 0; i < tbl->NumEntries; i++) {
          cb(caller_context, &tbl->Table[i], 3);
        }
        FreeMibTable(tbl);
      }
      cb(caller_context, nullptr, 3);
    }
    else if (kind == 2) {
      PMIB_IPINTERFACE_TABLE tbl = nullptr;
      if (NT_SUCCESS(GetIpInterfaceTable(family, &tbl)) && tbl) {
        for (ULONG i = 0; i < tbl->NumEntries; i++) {
          cb(caller_context, &tbl->Table[i], 3);
        }
        FreeMibTable(tbl);
      }
      cb(caller_context, nullptr, 3);
    }
    else if (kind == 3) {
      PMIB_IPFORWARD_TABLE2 tbl = nullptr;
      if (NT_SUCCESS(GetIpForwardTable2(family, &tbl)) && tbl) {
        for (ULONG i = 0; i < tbl->NumEntries; i++) {
          cb(caller_context, &tbl->Table[i], 3);
        }
        FreeMibTable(tbl);
      }
      cb(caller_context, nullptr, 3);
    }
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NotifyUnicastIpAddressChange(
  USHORT family,
  PVOID callback,
  PVOID caller_context,
  BOOLEAN initial_notification,
  PHANDLE notification_handle
)
{
  return register_mib_notify(
    1,
    family,
    callback,
    caller_context,
    initial_notification,
    notification_handle
  );
}

NTSTATUS NTAPI NotifyIpInterfaceChange(
  USHORT family,
  PVOID callback,
  PVOID caller_context,
  BOOLEAN initial_notification,
  PHANDLE notification_handle
)
{
  return register_mib_notify(
    2,
    family,
    callback,
    caller_context,
    initial_notification,
    notification_handle
  );
}

NTSTATUS NTAPI NotifyRouteChange2(
  USHORT family,
  PVOID callback,
  PVOID caller_context,
  BOOLEAN initial_notification,
  PHANDLE notification_handle
)
{
  return register_mib_notify(
    3,
    family,
    callback,
    caller_context,
    initial_notification,
    notification_handle
  );
}

NTSTATUS NTAPI CancelMibChangeNotify2(HANDLE notification_handle)
{
  iphlp_ensure_init();
  if (!notification_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  NETIO_MIB_NOTIFY *target = (NETIO_MIB_NOTIFY *)notification_handle;
  BOOLEAN found = FALSE;

  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  for (
    PLIST_ENTRY e = g_netio_mib_notify_list.Flink;
    e != &g_netio_mib_notify_list;
    e = e->Flink
  ) {
    NETIO_MIB_NOTIFY *cur = CONTAINING_RECORD(e, NETIO_MIB_NOTIFY, Link);
    if (cur == target) {
      RemoveEntryList(&cur->Link);
      found = TRUE;
      break;
    }
  }
  KeReleaseSpinLock(&g_nsi_state_lock, irql);

  if (!found) {
    return STATUS_INVALID_PARAMETER;
  }

  ExFreePool(target);
  return STATUS_SUCCESS;
}

static BOOLEAN is_ipv4_mapped_v6(const UCHAR addr[16])
{
  for (ULONG i = 0; i < 10; i++) {
    if (addr[i] != 0) {
      return FALSE;
    }
  }
  return addr[10] == 0xFF && addr[11] == 0xFF;
}

NTSTATUS NTAPI CreateSortedAddressPairs(
  const NETIO_SOCKADDR_IN6 *source_address_list,
  ULONG source_address_count,
  const NETIO_SOCKADDR_IN6 *destination_address_list,
  ULONG destination_address_count,
  ULONG address_sort_options,
  PSOCKADDR_IN6_PAIR *sorted_address_pair_list,
  PULONG sorted_address_pair_count
)
{
  if (
    !destination_address_list ||
    !destination_address_count ||
    !sorted_address_pair_list ||
    !sorted_address_pair_count
  ) {
    return STATUS_INVALID_PARAMETER;
  }
  *sorted_address_pair_list = nullptr;
  *sorted_address_pair_count = 0;

  SIZE_T pair_bytes =
    (SIZE_T)destination_address_count * sizeof(SOCKADDR_IN6_PAIR);
  SIZE_T addr_bytes =
    (SIZE_T)destination_address_count * 2 * sizeof(NETIO_SOCKADDR_IN6);
  UCHAR *buf = alloc_zero(pair_bytes + addr_bytes, NETIO_MIB_TAG);
  if (!buf) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  PSOCKADDR_IN6_PAIR pairs = (PSOCKADDR_IN6_PAIR)buf;
  NETIO_SOCKADDR_IN6 *addrs = (NETIO_SOCKADDR_IN6 *)(buf + pair_bytes);
  ULONG out_count = 0;

  for (ULONG i = 0; i < destination_address_count; i++) {
    const NETIO_SOCKADDR_IN6 *dst = &destination_address_list[i];
    NETIO_SOCKADDR_IN6 src = {};
    src.sin6_family = NETIO_AF_INET6;

    if (source_address_list && source_address_count) {
      src = source_address_list[0];
    }
    else {
      MIB_IPFORWARD_ROW2 route = {};
      NETIO_SOCKADDR_INET dst_inet = {};
      NETIO_SOCKADDR_INET best_src = {};
      if (is_ipv4_mapped_v6(dst->sin6_addr)) {
        dst_inet.si_family = NETIO_AF_INET;
        memcpy(dst_inet.Ipv4.sin_addr, dst->sin6_addr + 12, 4);
        if (NT_SUCCESS(GetBestRoute2(
          nullptr,
          0,
          nullptr,
          &dst_inet,
          address_sort_options,
          &route,
          &best_src
        ))) {
          src.sin6_addr[10] = 0xFF;
          src.sin6_addr[11] = 0xFF;
          memcpy(src.sin6_addr + 12, best_src.Ipv4.sin_addr, 4);
        }
      }
      else {
        dst_inet.Ipv6 = *dst;
        if (NT_SUCCESS(GetBestRoute2(
          nullptr,
          0,
          nullptr,
          &dst_inet,
          address_sort_options,
          &route,
          &best_src
        ))) {
          src = best_src.Ipv6;
        }
      }
    }

    addrs[out_count * 2] = src;
    addrs[out_count * 2 + 1] = *dst;
    pairs[out_count].SourceAddress = &addrs[out_count * 2];
    pairs[out_count].DestinationAddress = &addrs[out_count * 2 + 1];
    out_count++;
  }

  *sorted_address_pair_list = pairs;
  *sorted_address_pair_count = out_count;
  return STATUS_SUCCESS;
}

static PWSTR dup_wstr(const WCHAR *src)
{
  if (!src) {
    return nullptr;
  }
  SIZE_T len = 0;
  while (src[len]) {
    len++;
  }
  PWSTR dst = alloc_zero((len + 1) * sizeof(WCHAR), NETIO_DNS_TAG);
  if (dst) {
    memcpy(dst, src, (len + 1) * sizeof(WCHAR));
  }
  return dst;
}

void NTAPI FreeInterfaceDnsSettings(PDNS_INTERFACE_SETTINGS settings)
{
  if (!settings || settings->Version < 1 || settings->Version > 4) {
    return;
  }
  if (settings->Domain) {
    ExFreePool(settings->Domain);
    settings->Domain = nullptr;
  }
  if (settings->NameServer) {
    ExFreePool(settings->NameServer);
    settings->NameServer = nullptr;
  }
  if (settings->SearchList) {
    ExFreePool(settings->SearchList);
    settings->SearchList = nullptr;
  }
  if (settings->ProfileNameServer) {
    ExFreePool(settings->ProfileNameServer);
    settings->ProfileNameServer = nullptr;
  }
  if (settings->Version >= 3 && settings->SupplementalSearchList) {
    ExFreePool(settings->SupplementalSearchList);
    settings->SupplementalSearchList = nullptr;
  }
}

NTSTATUS NTAPI GetInterfaceDnsSettings(
  GUID interface_guid,
  PDNS_INTERFACE_SETTINGS settings
)
{
  iphlp_ensure_init();
  if (!settings || settings->Version < 1 || settings->Version > 4) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG ver = settings->Version;
  memset(settings, 0, sizeof(DNS_INTERFACE_SETTINGS));
  settings->Version = ver;

  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  NETIO_DNS_ENTRY *found = nullptr;
  for (
    PLIST_ENTRY e = g_netio_dns_list.Flink;
    e != &g_netio_dns_list;
    e = e->Flink
  ) {
    NETIO_DNS_ENTRY *cur = CONTAINING_RECORD(e, NETIO_DNS_ENTRY, Link);
    if (memcmp(&cur->InterfaceGuid, &interface_guid, sizeof(GUID)) == 0) {
      found = cur;
      break;
    }
  }
  if (found) {
    settings->Flags = found->Flags;
    settings->RegistrationEnabled = found->RegistrationEnabled;
    settings->RegisterAdapterName = found->RegisterAdapterName;
    settings->EnableLLMNR = found->EnableLLMNR;
    settings->QueryAdapterName = found->QueryAdapterName;
    settings->DisableUnconstrainedQueries = found->DisableUnconstrainedQueries;
  }
  KeReleaseSpinLock(&g_nsi_state_lock, irql);

  if (found) {
    settings->Domain = dup_wstr(found->Domain);
    settings->NameServer = dup_wstr(found->NameServer);
    settings->SearchList = dup_wstr(found->SearchList);
    settings->ProfileNameServer = dup_wstr(found->ProfileNameServer);
    if (ver >= 3) {
      settings->SupplementalSearchList =
        dup_wstr(found->SupplementalSearchList);
    }
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI SetInterfaceDnsSettings(
  GUID interface_guid,
  const DNS_INTERFACE_SETTINGS *settings
)
{
  iphlp_ensure_init();
  if (!settings || settings->Version < 1 || settings->Version > 4) {
    return STATUS_INVALID_PARAMETER;
  }

  PWSTR domain = dup_wstr(settings->Domain);
  PWSTR ns = dup_wstr(settings->NameServer);
  PWSTR sl = dup_wstr(settings->SearchList);
  PWSTR pns = dup_wstr(settings->ProfileNameServer);
  PWSTR ssl = (settings->Version >= 3)
    ? dup_wstr(settings->SupplementalSearchList)
    : nullptr;

  KIRQL irql;
  KeAcquireSpinLock(&g_nsi_state_lock, &irql);
  NETIO_DNS_ENTRY *entry = nullptr;
  for (
    PLIST_ENTRY e = g_netio_dns_list.Flink;
    e != &g_netio_dns_list;
    e = e->Flink
  ) {
    NETIO_DNS_ENTRY *cur = CONTAINING_RECORD(e, NETIO_DNS_ENTRY, Link);
    if (memcmp(&cur->InterfaceGuid, &interface_guid, sizeof(GUID)) == 0) {
      entry = cur;
      break;
    }
  }

  if (!entry) {
    KeReleaseSpinLock(&g_nsi_state_lock, irql);
    entry = alloc_zero(sizeof(*entry), NETIO_DNS_TAG);
    if (!entry) {
      if (domain) {
        ExFreePool(domain);
      }
      if (ns) {
        ExFreePool(ns);
      }
      if (sl) {
        ExFreePool(sl);
      }
      if (pns) {
        ExFreePool(pns);
      }
      if (ssl) {
        ExFreePool(ssl);
      }
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    entry->InterfaceGuid = interface_guid;
    KeAcquireSpinLock(&g_nsi_state_lock, &irql);
    InsertTailList(&g_netio_dns_list, &entry->Link);
  }

  PWSTR old_domain = entry->Domain;
  PWSTR old_ns = entry->NameServer;
  PWSTR old_sl = entry->SearchList;
  PWSTR old_pns = entry->ProfileNameServer;
  PWSTR old_ssl = entry->SupplementalSearchList;

  entry->Version = settings->Version;
  entry->Flags = settings->Flags;
  entry->Domain = domain;
  entry->NameServer = ns;
  entry->SearchList = sl;
  entry->RegistrationEnabled = settings->RegistrationEnabled;
  entry->RegisterAdapterName = settings->RegisterAdapterName;
  entry->EnableLLMNR = settings->EnableLLMNR;
  entry->QueryAdapterName = settings->QueryAdapterName;
  entry->ProfileNameServer = pns;
  entry->DisableUnconstrainedQueries = settings->DisableUnconstrainedQueries;
  entry->SupplementalSearchList = ssl;
  KeReleaseSpinLock(&g_nsi_state_lock, irql);

  if (old_domain) {
    ExFreePool(old_domain);
  }
  if (old_ns) {
    ExFreePool(old_ns);
  }
  if (old_sl) {
    ExFreePool(old_sl);
  }
  if (old_pns) {
    ExFreePool(old_pns);
  }
  if (old_ssl) {
    ExFreePool(old_ssl);
  }
  return STATUS_SUCCESS;
}

#define WFP_POOL_TAG 'pfWN'
#define WFP_LAYER_TAG 'lfWN'
#define WFP_CALLOUT_TAG 'cfWN'
#define WFP_STREAM_TAG 'sfWN'
#define WFP_NBL_TAG 'nfWN'
#define WFP_NBL_MAGIC 0x6E706657u
#define WFP_FLOW_TAG 'wfWN'
#define WFP_LRU_TAG 'rfWN'
#define WFP_DECODE_TAG 'dfWN'
#define WFP_EVENT_TAG 'efWN'
#define WFP_HANDLE_TAG 'hfWN'
#define WFP_SD_TAG 'SpfW'

#ifndef STATUS_ALREADY_REGISTERED
#define STATUS_ALREADY_REGISTERED ((NTSTATUS)0xC0000718L)
#endif
#ifndef STATUS_FWP_CALLOUT_NOT_FOUND
#define STATUS_FWP_CALLOUT_NOT_FOUND ((NTSTATUS)0xC0220001L)
#endif
#ifndef STATUS_FWP_FILTER_NOT_FOUND
#define STATUS_FWP_FILTER_NOT_FOUND ((NTSTATUS)0xC0220003L)
#endif
#ifndef STATUS_FWP_LAYER_NOT_FOUND
#define STATUS_FWP_LAYER_NOT_FOUND ((NTSTATUS)0xC0220004L)
#endif
#ifndef STATUS_FWP_NO_TXN_IN_PROGRESS
#define STATUS_FWP_NO_TXN_IN_PROGRESS ((NTSTATUS)0xC0220008L)
#endif
#ifndef STATUS_FWP_ALREADY_EXISTS
#define STATUS_FWP_ALREADY_EXISTS ((NTSTATUS)0xC0220009L)
#endif
#ifndef STATUS_FWP_IN_USE
#define STATUS_FWP_IN_USE ((NTSTATUS)0xC022000AL)
#endif
#ifndef STATUS_FWP_TXN_IN_PROGRESS
#define STATUS_FWP_TXN_IN_PROGRESS ((NTSTATUS)0xC022000DL)
#endif
#ifndef STATUS_FWP_NULL_POINTER
#define STATUS_FWP_NULL_POINTER ((NTSTATUS)0xC022001CL)
#endif
#ifndef STATUS_FWP_INVALID_PARAMETER
#define STATUS_FWP_INVALID_PARAMETER ((NTSTATUS)0xC022001DL)
#endif
#ifndef STATUS_FWP_OUT_OF_BOUNDS
#define STATUS_FWP_OUT_OF_BOUNDS ((NTSTATUS)0xC0220021L)
#endif

#define WFP_ACTION_NONE 0x00000007u
#define WFP_ACTION_NONE_NO_MATCH 0x00000008u
#define WFP_ACTION_BLOCK 0x00001001u
#define WFP_ACTION_PERMIT 0x00001002u
#define WFP_ACTION_CALLOUT_TERMINATING 0x00005003u
#define WFP_ACTION_CALLOUT_INSPECTION 0x00006004u
#define WFP_ACTION_CALLOUT_UNKNOWN 0x00004005u
#define WFP_ACTION_CONTINUE 0x00002006u
#define WFP_ACTION_FLAG_TERMINATING 0x00001000u
#define WFP_ACTION_FLAG_CALLOUT 0x00004000u

#define WFP_RIGHT_ACTION_WRITE 0x00000001u

#define WFP_MATCH_EQUAL 0u
#define WFP_MATCH_GREATER 1u
#define WFP_MATCH_LESS 2u
#define WFP_MATCH_GREATER_OR_EQUAL 3u
#define WFP_MATCH_LESS_OR_EQUAL 4u
#define WFP_MATCH_RANGE 5u
#define WFP_MATCH_FLAGS_ALL_SET 6u
#define WFP_MATCH_FLAGS_ANY_SET 7u
#define WFP_MATCH_FLAGS_NONE_SET 8u
#define WFP_MATCH_EQUAL_CASE_INSENSITIVE 9u
#define WFP_MATCH_NOT_EQUAL 10u
#define WFP_MATCH_PREFIX 11u
#define WFP_MATCH_NOT_PREFIX 12u

#define WFP_DATA_EMPTY 0u
#define WFP_DATA_UINT8 1u
#define WFP_DATA_UINT16 2u
#define WFP_DATA_UINT32 3u
#define WFP_DATA_UINT64 4u
#define WFP_DATA_INT8 5u
#define WFP_DATA_INT16 6u
#define WFP_DATA_INT32 7u
#define WFP_DATA_INT64 8u
#define WFP_DATA_BYTE_ARRAY16 11u
#define WFP_DATA_BYTE_BLOB 12u
#define WFP_DATA_SID 13u
#define WFP_DATA_SECURITY_DESCRIPTOR 14u
#define WFP_DATA_UNICODE_STRING 17u
#define WFP_DATA_BYTE_ARRAY6 18u
#define WFP_DATA_V4_ADDR_MASK 0x100u
#define WFP_DATA_V6_ADDR_MASK 0x101u
#define WFP_DATA_RANGE 0x102u

#define WFP_MAX_LAYERS 128u
#define WFP_MAX_INDEX_TYPES 8u
#define WFP_MAX_FLOW_LOCATIONS 64u
#define WFP_DIAG_RING_SIZE 64u
#define WFP_EVENT_RING_SIZE 64u
#define WFP_NBL_INFO_OFFSET 0xE0u
#define WFP_NBL_FLAGS_MASK 0x3ull
#define WFP_NBL_DISPATCH_SIZE 0x48u

#define WFP_IOCTL_SET_BFE_SD_ALLOC 0x124048u
#define WFP_IOCTL_SET_BFE_SD_ABORT 0x124050u

#define WFP_LAYER_IN_IP_V4 0x00u
#define WFP_LAYER_IN_IP_V4_DISC 0x01u
#define WFP_LAYER_OUT_IP_V4 0x04u
#define WFP_LAYER_OUT_IP_V6 0x06u
#define WFP_LAYER_FWD_V4 0x08u
#define WFP_LAYER_FWD_V6 0x0Au
#define WFP_LAYER_IN_TRANS_V4 0x0Cu
#define WFP_LAYER_IN_TRANS_V6 0x0Eu
#define WFP_LAYER_OUT_TRANS_V4 0x10u
#define WFP_LAYER_OUT_TRANS_V6 0x12u
#define WFP_LAYER_STREAM_V4 0x14u
#define WFP_LAYER_STREAM_V6 0x16u
#define WFP_LAYER_ALE_RECV_V4 0x2Cu
#define WFP_LAYER_ALE_RECV_V6 0x2Eu
#define WFP_LAYER_ALE_CONN_V4 0x30u
#define WFP_LAYER_ALE_CONN_V6 0x32u
#define WFP_LAYER_TRANS_COMMON 0x46u
#define WFP_LAYER_OFFLOAD_FAST0 0x4Eu
#define WFP_LAYER_OFFLOAD_FAST1 0x4Fu

typedef struct _WFP_BYTE_BLOB {
  ULONG Size;
  UCHAR *Data;
} WFP_BYTE_BLOB;

typedef struct _WFP_V4_ADDR_MASK {
  ULONG Addr;
  ULONG Mask;
} WFP_V4_ADDR_MASK;

typedef struct _WFP_V6_ADDR_MASK {
  UCHAR Addr[16];
  ULONG PrefixLength;
} WFP_V6_ADDR_MASK;

typedef struct _WFP_VALUE0 {
  ULONG Type;
  union {
    UCHAR Uint8;
    USHORT Uint16;
    ULONG Uint32;
    ULONG64 *Uint64;
    CHAR Int8;
    SHORT Int16;
    LONG Int32;
    LONG64 *Int64;
    UCHAR *ByteArray16;
    WFP_BYTE_BLOB *ByteBlob;
    PVOID Sid;
    WFP_BYTE_BLOB *Sd;
    UNICODE_STRING *UnicodeString;
    UCHAR *ByteArray6;
    WFP_V4_ADDR_MASK *V4AddrMask;
    WFP_V6_ADDR_MASK *V6AddrMask;
    PVOID RangeValue;
    ULONG64 Raw;
  } u;
} WFP_VALUE0;

typedef struct _WFP_RANGE0 {
  WFP_VALUE0 ValueLow;
  WFP_VALUE0 ValueHigh;
} WFP_RANGE0;

typedef struct _WFP_FILTER_CONDITION0 {
  USHORT FieldIndex;
  USHORT Reserved;
  ULONG MatchType;
  WFP_VALUE0 ConditionValue;
} WFP_FILTER_CONDITION0;

typedef struct _WFP_INCOMING_VALUES0 {
  USHORT LayerId;
  USHORT ValueCount;
  WFP_VALUE0 *IncomingValue;
} WFP_INCOMING_VALUES0;

typedef struct _WFP_CLASSIFY_OUT0 {
  ULONG ActionType;
  ULONG64 OutContext;
  ULONG64 FilterId;
  ULONG Rights;
  ULONG Flags;
} WFP_CLASSIFY_OUT0;

typedef struct _WFP_FILTER_ACTION {
  ULONG Type;
  union {
    ULONG FilterId;
    ULONG CalloutId;
  };
} WFP_FILTER_ACTION;

#define WFP_FILTER_BUCKETS 512u
#define WFP_FILTER_MASK (WFP_FILTER_BUCKETS - 1u)
#define WFP_CALLOUT_BUCKETS 256u
#define WFP_CALLOUT_MASK (WFP_CALLOUT_BUCKETS - 1u)
#define WFP_FLOW_BUCKETS 512u
#define WFP_FLOW_MASK (WFP_FLOW_BUCKETS - 1u)
#define WFP_CHANDLE_BUCKETS 256u
#define WFP_CHANDLE_MASK (WFP_CHANDLE_BUCKETS - 1u)
#define WFP_LAYER_CACHE_SLOTS 64u
#define WFP_LAYER_CACHE_MASK (WFP_LAYER_CACHE_SLOTS - 1u)
#define WFP_NBL_POOL_MAX 256u

typedef struct _WFP_FILTER_CONTEXT {
  LIST_ENTRY Link;
  LIST_ENTRY HashLink;
  volatile LONG64 RefCount;
  ULONG64 FilterId;
  ULONG64 Weight;
  USHORT LayerId;
  USHORT SubLayerWeight;
  ULONG Flags;
  ULONG ActionType;
  ULONG CalloutId;
  ULONG ConditionCount;
  WFP_FILTER_CONDITION0 *Conditions;
  ULONG64 Context;
  BOOLEAN Active;
  BOOLEAN TfoIncompatible;
  BOOLEAN StagedDelete;
  BOOLEAN InHash;
} WFP_FILTER_CONTEXT;

typedef struct _WFP_FILTER_REF_NODE {
  LIST_ENTRY Link;
  WFP_FILTER_CONTEXT *Filter;
} WFP_FILTER_REF_NODE;

typedef struct _WFP_ENUM_HANDLE {
  ULONG Count;
  ULONG Index;
  USHORT LayerId;
  WFP_FILTER_CONTEXT **Filters;
} WFP_ENUM_HANDLE;

typedef struct _WFP_LAYER_CACHE_SLOT {
  ULONG Epoch;
  ULONG Action;
  ULONG64 KeyHash;
  ULONG64 Context;
} WFP_LAYER_CACHE_SLOT;

typedef struct _WFP_LAYER_INDEX_NODE {
  LIST_ENTRY Link;
  ULONG IndexId;
  ULONG IndexType;
  USHORT FieldIndex;
} WFP_LAYER_INDEX_NODE;

typedef struct _WFP_LAYER_STATE {
  USHORT LayerId;
  BOOLEAN CacheEnabled;
  ULONG FilterCount;
  ULONG ActiveFilterCount;
  ULONG CacheEpoch;
  ULONG IndexCount;
  ULONG NextIndexId;
  ULONG64 ClassifyCount;
  ULONG64 CacheHitCount;
  ULONG64 PermitCount;
  ULONG64 BlockCount;
  LIST_ENTRY FilterList;
  LIST_ENTRY StagedAddList;
  WFP_LAYER_CACHE_SLOT *CacheSlots;
  LIST_ENTRY IndexList;
} WFP_LAYER_STATE;

typedef void(NTAPI *PFN_WFP_CLASSIFY0)(
  const WFP_INCOMING_VALUES0 *in_fixed,
  const void *in_meta,
  void *layer_data,
  const void *filter,
  ULONG64 flow_context,
  WFP_CLASSIFY_OUT0 *classify_out
);

typedef void(NTAPI *PFN_WFP_CLASSIFY1)(
  const WFP_INCOMING_VALUES0 *in_fixed,
  const void *in_meta,
  void *layer_data,
  const void *classify_ctx,
  const void *filter,
  ULONG64 flow_context,
  WFP_CLASSIFY_OUT0 *classify_out
);

typedef NTSTATUS(NTAPI *PFN_WFP_NOTIFY)(
  ULONG notify_type,
  const GUID *filter_key,
  void *filter
);

typedef void(NTAPI *PFN_WFP_FLOW_DELETE)(
  USHORT layer_id,
  ULONG callout_id,
  ULONG64 flow_context
);

typedef struct _WFP_CALLOUT_ENTRY {
  LIST_ENTRY Link;
  LIST_ENTRY HashLink;
  ULONG CalloutId;
  ULONG Flags;
  ULONG Version;
  USHORT ApplicableLayerId;
  BOOLEAN IsCallout2;
  BOOLEAN Added;
  BOOLEAN Registered;
  volatile LONG RefCount;
  PVOID ClassifyFn;
  PFN_WFP_NOTIFY NotifyFn;
  PFN_WFP_FLOW_DELETE FlowDeleteFn;
  PVOID DeviceObject;
} WFP_CALLOUT_ENTRY;

typedef void(NTAPI *PFN_WFP_LAYER_EVENT)(
  ULONG event_type,
  USHORT layer_id,
  PVOID context
);

typedef struct _WFP_LAYER_EVENT_NODE {
  LIST_ENTRY Link;
  ULONG EventType;
  BOOLEAN Flags;
  ULONG ExtraFlags;
  PFN_WFP_LAYER_EVENT Callback;
  PVOID Context;
} WFP_LAYER_EVENT_NODE;

typedef void(NTAPI *PFN_WFP_INCOMPAT_NOTIFY)(
  PVOID context,
  BOOLEAN incompatible
);

typedef struct _WFP_INCOMPAT_NODE {
  LIST_ENTRY Link;
  PFN_WFP_INCOMPAT_NOTIFY Callback;
  PVOID Context;
} WFP_INCOMPAT_NODE;

typedef struct _WFP_ALE_CONTEXT_NODE {
  LIST_ENTRY Link;
  USHORT LayerId;
  ULONG CalloutId;
  ULONG64 Context;
} WFP_ALE_CONTEXT_NODE;

typedef struct _WFP_ALE_FLOW_TABLE {
  LIST_ENTRY Link;
  LIST_ENTRY EpHashLink;
  LIST_ENTRY HandleHashLink;
  LIST_ENTRY ContextList;
  KSPIN_LOCK Lock;
  ULONG64 FlowHandle;
  PVOID Endpoint;
  ULONG Status;
  ULONG Flags;
  volatile LONG RefCount;
  BOOLEAN Deleting;
} WFP_ALE_FLOW_TABLE;

typedef struct _WFP_CLASSIFY_HANDLE_OBJ {
  LIST_ENTRY Link;
  LIST_ENTRY HashLink;
  ULONG64 HandleValue;
  PVOID ClassifyContext;
  PVOID LayerData;
  PVOID WritableLayerData;
  SIZE_T WritableLayerDataSize;
  PVOID CompletionContext;
  WFP_CLASSIFY_OUT0 ClassifyOut;
  ULONG Flags;
  ULONG PendingFlags;
  volatile LONG RefCount;
  BOOLEAN Pended;
  BOOLEAN Completed;
  BOOLEAN Modified;
  BOOLEAN WritableAcquired;
} WFP_CLASSIFY_HANDLE_OBJ;

typedef struct _WFP_NBL_INFO {
  ULONG Magic;
  ULONG Flags;
  volatile LONG RefCount;
  ULONG Reserved;
  PVOID ReassemblyContext;
  PVOID InjectionContext;
  ULONG InjectionState;
  ULONG CompartmentId;
  ULONG64 FlowHandle;
  PVOID OriginalNbl;
  PVOID ClonedFrom;
} WFP_NBL_INFO;

typedef struct _WFP_REASSEMBLY_CONTEXT {
  ULONG Magic;
  ULONG Flags;
  volatile LONG RefCount;
  ULONG FragmentCount;
  ULONG64 FlowHandle;
  PVOID Metadata;
} WFP_REASSEMBLY_CONTEXT;

typedef struct _WFP_NBL_DISPATCH_TABLE {
  PVOID Entries[9];
} WFP_NBL_DISPATCH_TABLE;

typedef struct _WFP_LRU_LIST_HDR {
  KSPIN_LOCK Lock;
  LIST_ENTRY Head;
  ULONG EntryCount;
  ULONG MaxEntries;
  ULONG TimeoutMs;
  ULONG Flags;
  PVOID CleanupCallback;
  PVOID DeferredCallback;
  PVOID Context;
  BOOLEAN UseWorkQueue;
  BOOLEAN Uninitializing;
  volatile LONG RefCount;
} WFP_LRU_LIST_HDR;

typedef struct _WFP_LRU_ENTRY_HDR {
  WFP_LRU_LIST_HDR *List;
  LIST_ENTRY Link;
  ULONGLONG Timestamp;
  ULONG Flags;
  volatile LONG State;
  PVOID DeferredNext;
} WFP_LRU_ENTRY_HDR;

typedef struct _WFP_STREAM_DATA_OFFSET {
  PVOID NetBufferList;
  PVOID NetBuffer;
  PMDL Mdl;
  ULONG MdlOffset;
  ULONG NetBufferOffset;
  SIZE_T StreamDataOffset;
} WFP_STREAM_DATA_OFFSET;

typedef struct _WFP_STREAM_DATA0 {
  ULONG Flags;
  WFP_STREAM_DATA_OFFSET DataOffset;
  SIZE_T DataLength;
  PVOID NetBufferListChain;
} WFP_STREAM_DATA0;

typedef struct _WFP_STREAM_NET_BUFFER {
  struct _WFP_STREAM_NET_BUFFER *Next;
  PMDL CurrentMdl;
  ULONG CurrentMdlOffset;
  ULONG Pad0;
  ULONG DataLength;
  ULONG Pad1;
  PMDL MdlChain;
  ULONG DataOffset;
  ULONG Pad2;
} WFP_STREAM_NET_BUFFER;

typedef struct _WFP_STREAM_NBL {
  struct _WFP_STREAM_NBL *Next;
  WFP_STREAM_NET_BUFFER *FirstNetBuffer;
} WFP_STREAM_NBL;

typedef struct _WFP_EVENT_PROVIDER {
  LIST_ENTRY Link;
  ULONG ProviderType;
  ULONG EnabledMask;
  BOOLEAN Active;
  ULONG64 EventCount;
} WFP_EVENT_PROVIDER;

typedef struct _WFP_DIAG_RECORD {
  ULONG Kind;
  USHORT LayerId;
  ULONG Flags;
  ULONG Status;
  ULONG64 Arg0;
  ULONG64 Arg1;
  ULONGLONG Timestamp;
} WFP_DIAG_RECORD;

typedef struct _WFP_DECODED_HEADER {
  ULONG Magic;
  ULONG Kind;
  ULONG Length;
  ULONG Reserved;
  UCHAR Payload[];
} WFP_DECODED_HEADER;

typedef struct _WFP_BATCH_OP {
  ULONG OpType;
  USHORT LayerId;
  USHORT Reserved;
  ULONG64 FilterId;
  ULONG64 Weight;
  ULONG ActionType;
  ULONG CalloutId;
  ULONG Flags;
  ULONG ConditionCount;
} WFP_BATCH_OP;

typedef struct _WFP_LAYER_STATS_OUT {
  USHORT LayerId;
  USHORT Reserved;
  ULONG FilterCount;
  ULONG ActiveFilterCount;
  ULONG CacheEpoch;
  ULONG IndexCount;
  ULONG64 ClassifyCount;
  ULONG64 CacheHitCount;
  ULONG64 PermitCount;
  ULONG64 BlockCount;
} WFP_LAYER_STATS_OUT;

typedef struct _WFP_GLOBAL_STATE {
  KSPIN_LOCK Lock;
  LONG InitState;
  ULONG EngineState;
  USHORT LayerCount;
  USHORT IndexTypeCounts[WFP_MAX_INDEX_TYPES];
  WFP_LAYER_STATE Layers[WFP_MAX_LAYERS];
  LIST_ENTRY CalloutList;
  LIST_ENTRY CalloutBuckets[WFP_CALLOUT_BUCKETS];
  LIST_ENTRY FilterBuckets[WFP_FILTER_BUCKETS];
  LIST_ENTRY LayerEventList;
  LIST_ENTRY RscIncompatList;
  LIST_ENTRY UroIncompatList;
  LIST_ENTRY UsoIncompatList;
  LIST_ENTRY AleFlowTableList;
  LIST_ENTRY AleFlowEpBuckets[WFP_FLOW_BUCKETS];
  LIST_ENTRY AleFlowHandleBuckets[WFP_FLOW_BUCKETS];
  LIST_ENTRY ClassifyHandleList;
  LIST_ENTRY ClassifyHandleBuckets[WFP_CHANDLE_BUCKETS];
  LIST_ENTRY EventProviderList;
  LIST_ENTRY LruCleanupList;
  KSPIN_LOCK NblPoolLock;
  WFP_NBL_INFO *NblFreeHead;
  ULONG NblFreeCount;
  ULONG OffloadEpoch;
  ULONG AuditModeFlags;
  ULONG AbortedTxnCount;
  ULONG TransactionId;
  BOOLEAN TransactionActive;
  BOOLEAN AllIpv4InLayersEmpty;
  BOOLEAN TfoIncompatibleFilterPresent;
  BOOLEAN AleFlowHandlesInitialized;
  BOOLEAN StreamShimRunning;
  PVOID DeviceObject;
  PVOID PerProcContextPtr;
  ULONG PerProcContextSize;
  PVOID CalloutFilterChangeNotify;
  PVOID CalloutTelemetryValidateFn;
  PVOID BfeEngineSd;
  ULONG BfeEngineSdLen;
  PVOID PendingBfeEngineSd;
  ULONG PendingBfeEngineSdLen;
  PVOID FlowLocations[WFP_MAX_FLOW_LOCATIONS];
  WFP_NBL_DISPATCH_TABLE NblDispatchTable;
  volatile LONG64 PacketTagCount;
  volatile LONG64 NextFlowHandle;
  volatile LONG64 NextClassifyHandle;
  volatile LONG64 NextFilterId;
  ULONG DiagWriteIdx;
  WFP_DIAG_RECORD DiagRing[WFP_DIAG_RING_SIZE];
  ULONG EventWriteIdx;
  WFP_DIAG_RECORD EventRing[WFP_EVENT_RING_SIZE];
  ULONG64 AuditEventCount;
  ULONG64 DiagnoseEventCount;
  ULONG64 VpnEventCount;
} WFP_GLOBAL_STATE;

static WFP_GLOBAL_STATE g_wfp;

static void wfp_recompute_layer_flags_locked(void)
{
  BOOLEAN v4_in_empty = TRUE;
  BOOLEAN tfo_incompat = FALSE;
  USHORT v4_in_layers[3] = {
    WFP_LAYER_IN_IP_V4,
    WFP_LAYER_IN_IP_V4_DISC,
    WFP_LAYER_IN_TRANS_V4
  };

  for (ULONG i = 0; i < 3; i++) {
    if (g_wfp.Layers[v4_in_layers[i]].ActiveFilterCount > 0) {
      v4_in_empty = FALSE;
      break;
    }
  }

  for (USHORT l = 0; l < g_wfp.LayerCount; l++) {
    PLIST_ENTRY head = &g_wfp.Layers[l].FilterList;
    for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
      WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(
        e,
        WFP_FILTER_CONTEXT,
        Link
      );
      if (f->Active && f->TfoIncompatible) {
        tfo_incompat = TRUE;
        break;
      }
    }
    if (tfo_incompat) {
      break;
    }
  }

  __atomic_store_n(&g_wfp.AllIpv4InLayersEmpty, v4_in_empty, __ATOMIC_RELEASE);
  __atomic_store_n(
    &g_wfp.TfoIncompatibleFilterPresent, tfo_incompat, __ATOMIC_RELEASE
  );
}

static inline ULONG wfp_hash_u64(ULONG64 v)
{
  v ^= v >> 33;
  v *= 0xFF51AFD7ED558CCDull;
  v ^= v >> 33;
  return (ULONG)v;
}

static inline ULONG wfp_filter_bucket(USHORT layer_id, ULONG64 filter_id)
{
  return wfp_hash_u64(filter_id ^ ((ULONG64)layer_id << 48)) & WFP_FILTER_MASK;
}

static inline ULONG wfp_callout_bucket(ULONG callout_id)
{
  return (callout_id * 2654435761u >> 24) & WFP_CALLOUT_MASK;
}

static inline ULONG wfp_flow_ep_bucket(PVOID ep)
{
  return wfp_hash_u64((ULONG64)(ULONG_PTR)ep) & WFP_FLOW_MASK;
}

static inline ULONG wfp_flow_handle_bucket(ULONG64 h)
{
  return wfp_hash_u64(h) & WFP_FLOW_MASK;
}

static inline ULONG wfp_chandle_bucket(ULONG64 h)
{
  return wfp_hash_u64(h) & WFP_CHANDLE_MASK;
}

static WFP_FILTER_CONTEXT *wfp_find_filter_locked(
  USHORT layer_id,
  ULONG64 filter_id
)
{
  ULONG b = wfp_filter_bucket(layer_id, filter_id);
  PLIST_ENTRY head = &g_wfp.FilterBuckets[b];
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(e, WFP_FILTER_CONTEXT, HashLink);
    if (f->LayerId == layer_id && f->FilterId == filter_id) {
      return f;
    }
  }
  return nullptr;
}

static void wfp_hash_insert_filter_locked(WFP_FILTER_CONTEXT *f)
{
  if (!f->InHash) {
    ULONG b = wfp_filter_bucket(f->LayerId, f->FilterId);
    InsertTailList(&g_wfp.FilterBuckets[b], &f->HashLink);
    f->InHash = TRUE;
  }
}

static void wfp_hash_remove_filter_locked(WFP_FILTER_CONTEXT *f)
{
  if (f->InHash) {
    RemoveEntryList(&f->HashLink);
    f->InHash = FALSE;
  }
}

static void wfp_ensure_init(void)
{
  if (__builtin_expect(
    __atomic_load_n(&g_wfp.InitState, __ATOMIC_ACQUIRE) == 2, 1
  )) {
    return;
  }

  LONG expected = 0;
  if (__atomic_compare_exchange_n(
    &g_wfp.InitState,
    &expected,
    1,
    false,
    __ATOMIC_ACQ_REL,
    __ATOMIC_ACQUIRE
  )) {
    KeInitializeSpinLock(&g_wfp.Lock);
    KeInitializeSpinLock(&g_wfp.NblPoolLock);
    g_wfp.EngineState = 1;
    g_wfp.LayerCount = WFP_MAX_LAYERS;
    g_wfp.OffloadEpoch = 1;
    g_wfp.AllIpv4InLayersEmpty = TRUE;
    g_wfp.TfoIncompatibleFilterPresent = FALSE;
    g_wfp.NextFlowHandle = 1;
    g_wfp.NextClassifyHandle = 1;
    g_wfp.NextFilterId = 1;
    g_wfp.IndexTypeCounts[0] = WFP_MAX_LAYERS;

    InitializeListHead(&g_wfp.CalloutList);
    for (ULONG i = 0; i < WFP_CALLOUT_BUCKETS; i++) {
      InitializeListHead(&g_wfp.CalloutBuckets[i]);
    }
    for (ULONG i = 0; i < WFP_FILTER_BUCKETS; i++) {
      InitializeListHead(&g_wfp.FilterBuckets[i]);
    }
    InitializeListHead(&g_wfp.LayerEventList);
    InitializeListHead(&g_wfp.RscIncompatList);
    InitializeListHead(&g_wfp.UroIncompatList);
    InitializeListHead(&g_wfp.UsoIncompatList);
    InitializeListHead(&g_wfp.AleFlowTableList);
    for (ULONG i = 0; i < WFP_FLOW_BUCKETS; i++) {
      InitializeListHead(&g_wfp.AleFlowEpBuckets[i]);
      InitializeListHead(&g_wfp.AleFlowHandleBuckets[i]);
    }
    InitializeListHead(&g_wfp.ClassifyHandleList);
    for (ULONG i = 0; i < WFP_CHANDLE_BUCKETS; i++) {
      InitializeListHead(&g_wfp.ClassifyHandleBuckets[i]);
    }
    InitializeListHead(&g_wfp.EventProviderList);
    InitializeListHead(&g_wfp.LruCleanupList);

    for (USHORT i = 0; i < WFP_MAX_LAYERS; i++) {
      g_wfp.Layers[i].LayerId = i;
      g_wfp.Layers[i].CacheEpoch = 1;
      g_wfp.Layers[i].NextIndexId = 1;
      InitializeListHead(&g_wfp.Layers[i].FilterList);
      InitializeListHead(&g_wfp.Layers[i].StagedAddList);
      g_wfp.Layers[i].CacheSlots = nullptr;
      InitializeListHead(&g_wfp.Layers[i].IndexList);
    }

    __atomic_store_n(&g_wfp.InitState, 2, __ATOMIC_RELEASE);
  }
  else {
    while (__atomic_load_n(&g_wfp.InitState, __ATOMIC_ACQUIRE) != 2) {
      __builtin_ia32_pause();
    }
  }
}

static void wfp_record_diag(
  ULONG kind,
  USHORT layer_id,
  ULONG flags,
  ULONG status,
  ULONG64 arg0,
  ULONG64 arg1
)
{
  wfp_ensure_init();
  ULONG idx = __atomic_fetch_add(&g_wfp.DiagWriteIdx, 1, __ATOMIC_RELAXED);
  WFP_DIAG_RECORD *rec = &g_wfp.DiagRing[idx % WFP_DIAG_RING_SIZE];
  rec->Kind = kind;
  rec->LayerId = layer_id;
  rec->Flags = flags;
  rec->Status = status;
  rec->Arg0 = arg0;
  rec->Arg1 = arg1;
  rec->Timestamp = KeQueryInterruptTime();
}

static void wfp_record_event(
  ULONG kind,
  USHORT layer_id,
  ULONG flags,
  ULONG status,
  ULONG64 arg0,
  ULONG64 arg1
)
{
  wfp_ensure_init();
  ULONG idx = __atomic_fetch_add(&g_wfp.EventWriteIdx, 1, __ATOMIC_RELAXED);
  WFP_DIAG_RECORD *rec = &g_wfp.EventRing[idx % WFP_EVENT_RING_SIZE];
  rec->Kind = kind;
  rec->LayerId = layer_id;
  rec->Flags = flags;
  rec->Status = status;
  rec->Arg0 = arg0;
  rec->Arg1 = arg1;
  rec->Timestamp = KeQueryInterruptTime();
}

static BOOLEAN wfp_value_as_u64(const WFP_VALUE0 *val, ULONG64 *out)
{
  if (!val || !out) {
    return FALSE;
  }

  switch (val->Type) {
    case WFP_DATA_UINT8:
      *out = (ULONG64)val->u.Uint8;
      return TRUE;
    case WFP_DATA_UINT16:
      *out = (ULONG64)val->u.Uint16;
      return TRUE;
    case WFP_DATA_UINT32:
      *out = (ULONG64)val->u.Uint32;
      return TRUE;
    case WFP_DATA_UINT64:
      *out = val->u.Uint64 ? *val->u.Uint64 : 0;
      return TRUE;
    default:
      return FALSE;
  }
}

static BOOLEAN wfp_value_as_i64(const WFP_VALUE0 *val, LONG64 *out)
{
  if (!val || !out) {
    return FALSE;
  }

  switch (val->Type) {
    case WFP_DATA_INT8:
      *out = (LONG64)val->u.Int8;
      return TRUE;
    case WFP_DATA_INT16:
      *out = (LONG64)val->u.Int16;
      return TRUE;
    case WFP_DATA_INT32:
      *out = (LONG64)val->u.Int32;
      return TRUE;
    case WFP_DATA_INT64:
      *out = val->u.Int64 ? *val->u.Int64 : 0;
      return TRUE;
    default:
      return FALSE;
  }
}

static BOOLEAN wfp_match_v6_prefix(
  const UCHAR *addr,
  const UCHAR *prefix,
  ULONG prefix_len
)
{
  if (!addr || !prefix) {
    return FALSE;
  }
  if (prefix_len > 128) {
    prefix_len = 128;
  }

  ULONG full_bytes = prefix_len / 8;
  ULONG rem_bits = prefix_len % 8;

  if (full_bytes > 0 && memcmp(addr, prefix, full_bytes) != 0) {
    return FALSE;
  }
  if (rem_bits > 0) {
    UCHAR mask = (UCHAR)(0xFFu << (8 - rem_bits));
    if ((addr[full_bytes] & mask) != (prefix[full_bytes] & mask)) {
      return FALSE;
    }
  }
  return TRUE;
}

static BOOLEAN wfp_match_value_pair(
  ULONG match_type,
  const WFP_VALUE0 *cond,
  const WFP_VALUE0 *val
)
{
  if (!cond || !val) {
    return FALSE;
  }
  if (cond->Type == WFP_DATA_EMPTY) {
    return TRUE;
  }

  if (cond->Type == WFP_DATA_RANGE && cond->u.RangeValue) {
    const WFP_RANGE0 *rng = (const WFP_RANGE0 *)cond->u.RangeValue;
    BOOLEAN ge_low = wfp_match_value_pair(
      WFP_MATCH_GREATER_OR_EQUAL,
      &rng->ValueLow,
      val
    );
    BOOLEAN le_high = wfp_match_value_pair(
      WFP_MATCH_LESS_OR_EQUAL,
      &rng->ValueHigh,
      val
    );
    return (BOOLEAN)(ge_low && le_high);
  }

  if (cond->Type == WFP_DATA_V4_ADDR_MASK && cond->u.V4AddrMask) {
    if (val->Type != WFP_DATA_UINT32) {
      return FALSE;
    }
    ULONG masked = val->u.Uint32 & cond->u.V4AddrMask->Mask;
    ULONG target = cond->u.V4AddrMask->Addr & cond->u.V4AddrMask->Mask;
    BOOLEAN eq = (masked == target);
    if (match_type == WFP_MATCH_NOT_EQUAL ||
        match_type == WFP_MATCH_NOT_PREFIX) {
      return (BOOLEAN)(!eq);
    }
    return eq;
  }

  if (cond->Type == WFP_DATA_V6_ADDR_MASK && cond->u.V6AddrMask) {
    if (val->Type != WFP_DATA_BYTE_ARRAY16 || !val->u.ByteArray16) {
      return FALSE;
    }
    BOOLEAN eq = wfp_match_v6_prefix(
      val->u.ByteArray16,
      cond->u.V6AddrMask->Addr,
      cond->u.V6AddrMask->PrefixLength
    );
    if (match_type == WFP_MATCH_NOT_EQUAL ||
        match_type == WFP_MATCH_NOT_PREFIX) {
      return (BOOLEAN)(!eq);
    }
    return eq;
  }

  ULONG64 cu = 0;
  ULONG64 vu = 0;
  if (wfp_value_as_u64(cond, &cu) && wfp_value_as_u64(val, &vu)) {
    switch (match_type) {
      case WFP_MATCH_EQUAL:
        return (BOOLEAN)(vu == cu);
      case WFP_MATCH_NOT_EQUAL:
        return (BOOLEAN)(vu != cu);
      case WFP_MATCH_GREATER:
        return (BOOLEAN)(vu > cu);
      case WFP_MATCH_LESS:
        return (BOOLEAN)(vu < cu);
      case WFP_MATCH_GREATER_OR_EQUAL:
        return (BOOLEAN)(vu >= cu);
      case WFP_MATCH_LESS_OR_EQUAL:
        return (BOOLEAN)(vu <= cu);
      case WFP_MATCH_FLAGS_ALL_SET:
        return (BOOLEAN)((vu & cu) == cu);
      case WFP_MATCH_FLAGS_ANY_SET:
        return (BOOLEAN)((vu & cu) != 0);
      case WFP_MATCH_FLAGS_NONE_SET:
        return (BOOLEAN)((vu & cu) == 0);
      default:
        return FALSE;
    }
  }

  LONG64 ci = 0;
  LONG64 vi = 0;
  if (wfp_value_as_i64(cond, &ci) && wfp_value_as_i64(val, &vi)) {
    switch (match_type) {
      case WFP_MATCH_EQUAL:
        return (BOOLEAN)(vi == ci);
      case WFP_MATCH_NOT_EQUAL:
        return (BOOLEAN)(vi != ci);
      case WFP_MATCH_GREATER:
        return (BOOLEAN)(vi > ci);
      case WFP_MATCH_LESS:
        return (BOOLEAN)(vi < ci);
      case WFP_MATCH_GREATER_OR_EQUAL:
        return (BOOLEAN)(vi >= ci);
      case WFP_MATCH_LESS_OR_EQUAL:
        return (BOOLEAN)(vi <= ci);
      default:
        return FALSE;
    }
  }

  if (cond->Type == WFP_DATA_BYTE_ARRAY16 &&
      val->Type == WFP_DATA_BYTE_ARRAY16 &&
      cond->u.ByteArray16 &&
      val->u.ByteArray16) {
    int cmp = memcmp(val->u.ByteArray16, cond->u.ByteArray16, 16);
    if (match_type == WFP_MATCH_EQUAL) {
      return (BOOLEAN)(cmp == 0);
    }
    if (match_type == WFP_MATCH_NOT_EQUAL) {
      return (BOOLEAN)(cmp != 0);
    }
    if (match_type == WFP_MATCH_GREATER) {
      return (BOOLEAN)(cmp > 0);
    }
    if (match_type == WFP_MATCH_LESS) {
      return (BOOLEAN)(cmp < 0);
    }
    if (match_type == WFP_MATCH_GREATER_OR_EQUAL) {
      return (BOOLEAN)(cmp >= 0);
    }
    if (match_type == WFP_MATCH_LESS_OR_EQUAL) {
      return (BOOLEAN)(cmp <= 0);
    }
    return FALSE;
  }

  if (cond->Type == WFP_DATA_BYTE_ARRAY6 &&
      val->Type == WFP_DATA_BYTE_ARRAY6 &&
      cond->u.ByteArray6 &&
      val->u.ByteArray6) {
    int cmp = memcmp(val->u.ByteArray6, cond->u.ByteArray6, 6);
    if (match_type == WFP_MATCH_EQUAL) {
      return (BOOLEAN)(cmp == 0);
    }
    if (match_type == WFP_MATCH_NOT_EQUAL) {
      return (BOOLEAN)(cmp != 0);
    }
    return FALSE;
  }

  if (cond->Type == WFP_DATA_BYTE_BLOB &&
      val->Type == WFP_DATA_BYTE_BLOB &&
      cond->u.ByteBlob &&
      val->u.ByteBlob) {
    const WFP_BYTE_BLOB *cb = cond->u.ByteBlob;
    const WFP_BYTE_BLOB *vb = val->u.ByteBlob;
    if (match_type == WFP_MATCH_PREFIX ||
        match_type == WFP_MATCH_NOT_PREFIX) {
      BOOLEAN pref = (vb->Size >= cb->Size) &&
        (cb->Size == 0 ||
         (vb->Data && cb->Data &&
          memcmp(vb->Data, cb->Data, cb->Size) == 0));
      return (match_type == WFP_MATCH_PREFIX) ? pref : (BOOLEAN)(!pref);
    }
    BOOLEAN eq = (vb->Size == cb->Size) &&
      (cb->Size == 0 ||
       (vb->Data && cb->Data &&
        memcmp(vb->Data, cb->Data, cb->Size) == 0));
    if (match_type == WFP_MATCH_NOT_EQUAL) {
      return (BOOLEAN)(!eq);
    }
    return eq;
  }

  if (cond->Type == WFP_DATA_UNICODE_STRING &&
      val->Type == WFP_DATA_UNICODE_STRING &&
      cond->u.UnicodeString &&
      val->u.UnicodeString) {
    BOOLEAN icase = (match_type == WFP_MATCH_EQUAL_CASE_INSENSITIVE);
    LONG cmp = RtlCompareUnicodeString(
      val->u.UnicodeString,
      cond->u.UnicodeString,
      icase
    );
    if (match_type == WFP_MATCH_NOT_EQUAL) {
      return (BOOLEAN)(cmp != 0);
    }
    return (BOOLEAN)(cmp == 0);
  }

  return FALSE;
}

BOOLEAN NTAPI MatchCondition(
  const WFP_FILTER_CONDITION0 *condition,
  const WFP_VALUE0 *value,
  PVOID match_context
)
{
  (void)match_context;
  if (!condition || !value) {
    return FALSE;
  }
  return wfp_match_value_pair(
    condition->MatchType,
    &condition->ConditionValue,
    value
  );
}

void NTAPI SetWfpDeviceObject(PVOID device_object)
{
  wfp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  g_wfp.DeviceObject = device_object;
  KeReleaseSpinLock(&g_wfp.Lock, irql);
}

static void wfp_free_filter_context(WFP_FILTER_CONTEXT *filter)
{
  if (!filter) {
    return;
  }
  if (filter->Conditions) {
    ExFreePool(filter->Conditions);
  }
  ExFreePool(filter);
}

static void wfp_ref_filter_context(WFP_FILTER_CONTEXT *filter)
{
  if (filter) {
    __atomic_fetch_add(&filter->RefCount, 1, __ATOMIC_RELAXED);
  }
}

void NTAPI KfdReleaseFilterContext(PVOID filter_context)
{
  WFP_FILTER_CONTEXT *filter = (WFP_FILTER_CONTEXT *)filter_context;
  if (!filter) {
    return;
  }
  LONG64 prev = __atomic_fetch_sub(&filter->RefCount, 1, __ATOMIC_ACQ_REL);
  if (prev <= 1) {
    wfp_free_filter_context(filter);
  }
}

void NTAPI KfdDerefFilterContext(PVOID filter_context)
{
  KfdReleaseFilterContext(filter_context);
}

static inline BOOLEAN wfp_is_layer_empty_unlocked(USHORT layer_id)
{
  if (__builtin_expect(
    layer_id >= g_wfp.LayerCount ||
    __atomic_load_n(&g_wfp.EngineState, __ATOMIC_RELAXED) != 1, 0
  )) {
    return FALSE;
  }
  return (BOOLEAN)(
    __atomic_load_n(
      &g_wfp.Layers[layer_id].ActiveFilterCount, __ATOMIC_RELAXED
    ) == 0
  );
}

static void wfp_fire_layer_event(ULONG event_type, USHORT layer_id)
{
  PFN_WFP_LAYER_EVENT cbs[32];
  PVOID ctxs[32];
  ULONG count = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  PLIST_ENTRY head = &g_wfp.LayerEventList;
  for (PLIST_ENTRY e = head->Flink; e != head && count < 32; e = e->Flink) {
    WFP_LAYER_EVENT_NODE *n = CONTAINING_RECORD(
      e,
      WFP_LAYER_EVENT_NODE,
      Link
    );
    if (n->Callback && (n->EventType == event_type || n->EventType == 2)) {
      cbs[count] = n->Callback;
      ctxs[count] = n->Context;
      count++;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  for (ULONG i = 0; i < count; i++) {
    cbs[i](event_type, layer_id, ctxs[i]);
  }
}

static WFP_CALLOUT_ENTRY *wfp_find_callout_locked(ULONG callout_id)
{
  ULONG b = wfp_callout_bucket(callout_id);
  PLIST_ENTRY head = &g_wfp.CalloutBuckets[b];
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_CALLOUT_ENTRY *c = CONTAINING_RECORD(e, WFP_CALLOUT_ENTRY, HashLink);
    if (c->CalloutId == callout_id) {
      return c;
    }
  }
  return nullptr;
}

static void wfp_clear_layer_cache_locked(WFP_LAYER_STATE *layer)
{
  if (layer->CacheSlots) {
    memset(
      layer->CacheSlots, 0, WFP_LAYER_CACHE_SLOTS * sizeof(WFP_LAYER_CACHE_SLOT)
    );
  }
}

static ULONG64 wfp_hash_bytes(const void *buf, SIZE_T len)
{
  const UCHAR *p = (const UCHAR *)buf;
  ULONG64 h = 14695981039346656037ull;
  for (SIZE_T i = 0; i < len; i++) {
    h ^= (ULONG64)p[i];
    h *= 1099511628211ull;
  }
  return h;
}

static BOOLEAN wfp_filter_matches_values(
  const WFP_FILTER_CONTEXT *filter,
  const WFP_INCOMING_VALUES0 *in_values
)
{
  if (!filter || !filter->Active) {
    return FALSE;
  }
  if (filter->ConditionCount == 0) {
    return TRUE;
  }
  if (!in_values || !in_values->IncomingValue) {
    return FALSE;
  }

  for (ULONG i = 0; i < filter->ConditionCount; i++) {
    const WFP_FILTER_CONDITION0 *cond = &filter->Conditions[i];
    if (cond->FieldIndex >= in_values->ValueCount) {
      return FALSE;
    }
    if (!MatchCondition(
      cond,
      &in_values->IncomingValue[cond->FieldIndex],
      nullptr
    )) {
      return FALSE;
    }
  }
  return TRUE;
}

NTSTATUS NTAPI KfdAddCalloutEntry(ULONG callout_id)
{
  wfp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CALLOUT_ENTRY *c = wfp_find_callout_locked(callout_id);
  if (c) {
    c->Added = TRUE;
    KeReleaseSpinLock(&g_wfp.Lock, irql);
    return STATUS_SUCCESS;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  c = alloc_zero(sizeof(*c), WFP_CALLOUT_TAG);
  if (!c) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  c->CalloutId = callout_id;
  c->Added = TRUE;
  c->RefCount = 1;

  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CALLOUT_ENTRY *dup = wfp_find_callout_locked(callout_id);
  if (dup) {
    dup->Added = TRUE;
    KeReleaseSpinLock(&g_wfp.Lock, irql);
    ExFreePool(c);
    return STATUS_SUCCESS;
  }
  InsertTailList(&g_wfp.CalloutList, &c->Link);
  InsertTailList(
    &g_wfp.CalloutBuckets[wfp_callout_bucket(callout_id)], &c->HashLink
  );
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KfdRegisterCalloutEntry(
  ULONG callout_id,
  PVOID classify_fn,
  PVOID notify_fn,
  PVOID flow_delete_fn,
  ULONG flags,
  BOOLEAN is_callout2,
  ULONG version,
  PVOID device_object,
  USHORT applicable_layer_id
)
{
  wfp_ensure_init();
  if (!classify_fn) {
    return STATUS_FWP_NULL_POINTER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CALLOUT_ENTRY *c = wfp_find_callout_locked(callout_id);
  if (c) {
    if (c->Registered) {
      KeReleaseSpinLock(&g_wfp.Lock, irql);
      return STATUS_FWP_ALREADY_EXISTS;
    }
    c->ClassifyFn = classify_fn;
    c->NotifyFn = (PFN_WFP_NOTIFY)notify_fn;
    c->FlowDeleteFn = (PFN_WFP_FLOW_DELETE)flow_delete_fn;
    c->Flags = flags;
    c->IsCallout2 = is_callout2;
    c->Version = version;
    c->DeviceObject = device_object;
    c->ApplicableLayerId = applicable_layer_id;
    c->Registered = TRUE;
    g_wfp.OffloadEpoch++;
    KeReleaseSpinLock(&g_wfp.Lock, irql);
    return STATUS_SUCCESS;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  c = alloc_zero(sizeof(*c), WFP_CALLOUT_TAG);
  if (!c) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  c->CalloutId = callout_id;
  c->ClassifyFn = classify_fn;
  c->NotifyFn = (PFN_WFP_NOTIFY)notify_fn;
  c->FlowDeleteFn = (PFN_WFP_FLOW_DELETE)flow_delete_fn;
  c->Flags = flags;
  c->IsCallout2 = is_callout2;
  c->Version = version;
  c->DeviceObject = device_object;
  c->ApplicableLayerId = applicable_layer_id;
  c->Registered = TRUE;
  c->RefCount = 1;

  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CALLOUT_ENTRY *dup = wfp_find_callout_locked(callout_id);
  if (dup) {
    if (dup->Registered) {
      KeReleaseSpinLock(&g_wfp.Lock, irql);
      ExFreePool(c);
      return STATUS_FWP_ALREADY_EXISTS;
    }
    dup->ClassifyFn = classify_fn;
    dup->NotifyFn = (PFN_WFP_NOTIFY)notify_fn;
    dup->FlowDeleteFn = (PFN_WFP_FLOW_DELETE)flow_delete_fn;
    dup->Flags = flags;
    dup->IsCallout2 = is_callout2;
    dup->Version = version;
    dup->DeviceObject = device_object;
    dup->ApplicableLayerId = applicable_layer_id;
    dup->Registered = TRUE;
    g_wfp.OffloadEpoch++;
    KeReleaseSpinLock(&g_wfp.Lock, irql);
    ExFreePool(c);
    return STATUS_SUCCESS;
  }
  InsertTailList(&g_wfp.CalloutList, &c->Link);
  InsertTailList(
    &g_wfp.CalloutBuckets[wfp_callout_bucket(callout_id)], &c->HashLink
  );
  __atomic_fetch_add(&g_wfp.OffloadEpoch, 1, __ATOMIC_RELEASE);
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KfdUnregisterCalloutEntry(ULONG callout_id)
{
  wfp_ensure_init();
  KIRQL irql;
  WFP_CALLOUT_ENTRY *to_free = nullptr;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CALLOUT_ENTRY *c = wfp_find_callout_locked(callout_id);
  if (!c || !c->Registered) {
    KeReleaseSpinLock(&g_wfp.Lock, irql);
    return STATUS_FWP_CALLOUT_NOT_FOUND;
  }
  c->Registered = FALSE;
  c->ClassifyFn = nullptr;
  c->NotifyFn = nullptr;
  c->FlowDeleteFn = nullptr;
  __atomic_fetch_add(&g_wfp.OffloadEpoch, 1, __ATOMIC_RELEASE);
  if (!c->Added) {
    RemoveEntryList(&c->Link);
    RemoveEntryList(&c->HashLink);
    to_free = c;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (to_free) {
    ExFreePool(to_free);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KfdDeleteCalloutEntry(ULONG callout_id)
{
  wfp_ensure_init();
  KIRQL irql;
  WFP_CALLOUT_ENTRY *to_free = nullptr;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CALLOUT_ENTRY *c = wfp_find_callout_locked(callout_id);
  if (!c) {
    KeReleaseSpinLock(&g_wfp.Lock, irql);
    return STATUS_FWP_CALLOUT_NOT_FOUND;
  }
  c->Added = FALSE;
  if (!c->Registered) {
    RemoveEntryList(&c->Link);
    RemoveEntryList(&c->HashLink);
    to_free = c;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (to_free) {
    ExFreePool(to_free);
  }
  return STATUS_SUCCESS;
}

PVOID NTAPI KfdGetRefCallout(ULONG callout_id)
{
  wfp_ensure_init();
  WFP_CALLOUT_ENTRY *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CALLOUT_ENTRY *c = wfp_find_callout_locked(callout_id);
  if (c && c->Registered) {
    __atomic_fetch_add(&c->RefCount, 1, __ATOMIC_RELAXED);
    found = c;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return found;
}

void NTAPI KfdDeRefCallout(PVOID callout_ptr)
{
  WFP_CALLOUT_ENTRY *c = (WFP_CALLOUT_ENTRY *)callout_ptr;
  if (!c) {
    return;
  }
  if (__atomic_fetch_sub(&c->RefCount, 1, __ATOMIC_ACQ_REL) <= 1) {
    ExFreePool(c);
  }
}

BOOLEAN NTAPI KfdIsActiveCallout(PVOID callout_ptr)
{
  wfp_ensure_init();
  if (!callout_ptr) {
    return FALSE;
  }

  KIRQL irql;
  BOOLEAN active = FALSE;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  PLIST_ENTRY head = &g_wfp.CalloutList;
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_CALLOUT_ENTRY *c = CONTAINING_RECORD(e, WFP_CALLOUT_ENTRY, Link);
    if ((PVOID)c == callout_ptr || c->ClassifyFn == callout_ptr) {
      active = c->Registered;
      break;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return active;
}

NTSTATUS NTAPI KfdRegisterCalloutFilterChangeNotify(PVOID notify_fn)
{
  wfp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  if (g_wfp.CalloutFilterChangeNotify) {
    KeReleaseSpinLock(&g_wfp.Lock, irql);
    return STATUS_ALREADY_REGISTERED;
  }
  g_wfp.CalloutFilterChangeNotify = notify_fn;
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

void NTAPI KfdUnregisterCalloutFilterChangeNotify(void)
{
  wfp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  g_wfp.CalloutFilterChangeNotify = nullptr;
  KeReleaseSpinLock(&g_wfp.Lock, irql);
}

NTSTATUS NTAPI KfdRegisterCalloutTelemetryValidateFn(PVOID validate_fn)
{
  wfp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  if (g_wfp.CalloutTelemetryValidateFn) {
    KeReleaseSpinLock(&g_wfp.Lock, irql);
    return STATUS_ALREADY_REGISTERED;
  }
  g_wfp.CalloutTelemetryValidateFn = validate_fn;
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

void NTAPI KfdUnregisterCalloutTelemetryValidateFn(void)
{
  wfp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  g_wfp.CalloutTelemetryValidateFn = nullptr;
  KeReleaseSpinLock(&g_wfp.Lock, irql);
}

NTSTATUS NTAPI KfdRegisterLayerEventNotifyEx(
  ULONG event_type,
  BOOLEAN flags,
  PVOID callback,
  ULONG extra_flags,
  PVOID context
)
{
  wfp_ensure_init();
  if (!callback) {
    return STATUS_INVALID_PARAMETER;
  }

  WFP_LAYER_EVENT_NODE *node = alloc_zero(sizeof(*node), WFP_LAYER_TAG);
  if (!node) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  node->EventType = event_type;
  node->Flags = flags;
  node->ExtraFlags = extra_flags;
  node->Callback = (PFN_WFP_LAYER_EVENT)callback;
  node->Context = context;

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  InsertTailList(&g_wfp.LayerEventList, &node->Link);
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KfdRegisterLayerEventNotify(
  ULONG event_type,
  BOOLEAN flags,
  PVOID callback
)
{
  return KfdRegisterLayerEventNotifyEx(event_type, flags, callback, 0, nullptr);
}

NTSTATUS NTAPI KfdRegisterLayerChangeCallback2(PVOID callback)
{
  return KfdRegisterLayerEventNotifyEx(2, FALSE, callback, 0, nullptr);
}

void NTAPI KfdDeregisterLayerEventNotify(ULONG event_type, PVOID callback)
{
  wfp_ensure_init();
  if (!callback) {
    return;
  }

  WFP_LAYER_EVENT_NODE *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  PLIST_ENTRY head = &g_wfp.LayerEventList;
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_LAYER_EVENT_NODE *n = CONTAINING_RECORD(
      e,
      WFP_LAYER_EVENT_NODE,
      Link
    );
    if (n->EventType == event_type && (PVOID)n->Callback == callback) {
      RemoveEntryList(&n->Link);
      found = n;
      break;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (found) {
    ExFreePool(found);
  }
}

void NTAPI KfdDeregisterLayerChangeCallback2(PVOID callback)
{
  KfdDeregisterLayerEventNotify(2, callback);
}

static NTSTATUS wfp_register_incompat_notify(
  PLIST_ENTRY list_head,
  PVOID callback,
  PVOID context
)
{
  wfp_ensure_init();
  if (!callback) {
    return STATUS_INVALID_PARAMETER;
  }

  WFP_INCOMPAT_NODE *node = alloc_zero(sizeof(*node), WFP_CALLOUT_TAG);
  if (!node) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  node->Callback = (PFN_WFP_INCOMPAT_NOTIFY)callback;
  node->Context = context;

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  InsertTailList(list_head, &node->Link);
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KfdRegisterRscIncompatCalloutNotify(
  PVOID callback,
  PVOID context
)
{
  return wfp_register_incompat_notify(
    &g_wfp.RscIncompatList,
    callback,
    context
  );
}

NTSTATUS NTAPI KfdRegisterUroIncompatCalloutNotify(
  PVOID callback,
  PVOID context
)
{
  return wfp_register_incompat_notify(
    &g_wfp.UroIncompatList,
    callback,
    context
  );
}

NTSTATUS NTAPI KfdRegisterUsoIncompatCalloutNotify(
  PVOID callback,
  PVOID context
)
{
  return wfp_register_incompat_notify(
    &g_wfp.UsoIncompatList,
    callback,
    context
  );
}

BOOLEAN NTAPI KfdIsLayerEmpty(USHORT layer_id)
{
  wfp_ensure_init();
  return wfp_is_layer_empty_unlocked(layer_id);
}

BOOLEAN NTAPI KfdAreAllIpv4InLayersEmpty(void)
{
  wfp_ensure_init();
  return __atomic_load_n(&g_wfp.AllIpv4InLayersEmpty, __ATOMIC_ACQUIRE);
}

BOOLEAN NTAPI KfdIsTfoIncompatibleFilterPresent(void)
{
  wfp_ensure_init();
  return __atomic_load_n(&g_wfp.TfoIncompatibleFilterPresent, __ATOMIC_ACQUIRE);
}

BOOLEAN NTAPI KfdIsLsoOffloadPossibleV4(void)
{
  wfp_ensure_init();
  return (BOOLEAN)(
    wfp_is_layer_empty_unlocked(WFP_LAYER_OUT_TRANS_V4) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_OUT_IP_V4) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_FWD_V4) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_TRANS_COMMON)
  );
}

BOOLEAN NTAPI KfdIsLsoOffloadPossibleV6(void)
{
  wfp_ensure_init();
  return (BOOLEAN)(
    wfp_is_layer_empty_unlocked(WFP_LAYER_OUT_TRANS_V6) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_OUT_IP_V6) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_FWD_V6) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_TRANS_COMMON)
  );
}

BOOLEAN NTAPI KfdIsV4InTransportFastEmpty(void)
{
  wfp_ensure_init();
  if (wfp_is_layer_empty_unlocked(WFP_LAYER_ALE_RECV_V4) &&
      wfp_is_layer_empty_unlocked(WFP_LAYER_ALE_CONN_V4)) {
    return FALSE;
  }
  return (BOOLEAN)(
    wfp_is_layer_empty_unlocked(WFP_LAYER_IN_TRANS_V4) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_TRANS_COMMON) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_OFFLOAD_FAST0)
  );
}

BOOLEAN NTAPI KfdIsV4OutTransportFastEmpty(void)
{
  wfp_ensure_init();
  if (wfp_is_layer_empty_unlocked(WFP_LAYER_ALE_RECV_V4) &&
      wfp_is_layer_empty_unlocked(WFP_LAYER_ALE_CONN_V4)) {
    return FALSE;
  }
  return (BOOLEAN)(
    wfp_is_layer_empty_unlocked(WFP_LAYER_OUT_TRANS_V4) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_TRANS_COMMON)
  );
}

BOOLEAN NTAPI KfdIsV6InTransportFastEmpty(void)
{
  wfp_ensure_init();
  if (wfp_is_layer_empty_unlocked(WFP_LAYER_ALE_RECV_V6) &&
      wfp_is_layer_empty_unlocked(WFP_LAYER_ALE_CONN_V6)) {
    return FALSE;
  }
  return (BOOLEAN)(
    wfp_is_layer_empty_unlocked(WFP_LAYER_IN_TRANS_V6) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_TRANS_COMMON) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_OFFLOAD_FAST0)
  );
}

BOOLEAN NTAPI KfdIsV6OutTransportFastEmpty(void)
{
  wfp_ensure_init();
  if (wfp_is_layer_empty_unlocked(WFP_LAYER_ALE_RECV_V6) &&
      wfp_is_layer_empty_unlocked(WFP_LAYER_ALE_CONN_V6)) {
    return FALSE;
  }
  return (BOOLEAN)(
    wfp_is_layer_empty_unlocked(WFP_LAYER_OUT_TRANS_V6) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_TRANS_COMMON)
  );
}

NTSTATUS NTAPI KfdCheckOffloadFastLayers(BOOLEAN *offload_possible)
{
  wfp_ensure_init();
  if (!offload_possible) {
    return STATUS_INVALID_PARAMETER;
  }
  *offload_possible = (BOOLEAN)(
    wfp_is_layer_empty_unlocked(WFP_LAYER_OFFLOAD_FAST1) &&
    wfp_is_layer_empty_unlocked(WFP_LAYER_OFFLOAD_FAST0)
  );
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI KfdGetLayerCacheEpoch(USHORT layer_id, ULONG *epoch)
{
  wfp_ensure_init();
  if (!epoch) {
    return FALSE;
  }
  if (layer_id >= g_wfp.LayerCount) {
    *epoch = 0;
    return FALSE;
  }
  *epoch = __atomic_load_n(
    &g_wfp.Layers[layer_id].CacheEpoch, __ATOMIC_ACQUIRE
  );
  return TRUE;
}

BOOLEAN NTAPI KfdCheckClassifyNeededAndUpdateEpoch(
  USHORT layer_id,
  PVOID cache_entry
)
{
  wfp_ensure_init();
  if (__builtin_expect(layer_id >= g_wfp.LayerCount || !cache_entry, 0)) {
    return TRUE;
  }

  ULONG epoch = __atomic_load_n(
    &g_wfp.Layers[layer_id].CacheEpoch, __ATOMIC_ACQUIRE
  );
  ULONG *entry_u32 = (ULONG *)cache_entry;
  ULONG64 *entry_token = (ULONG64 *)((UCHAR *)cache_entry + 8);

  if (__builtin_expect(entry_u32[0] == epoch, 1)) {
    return (BOOLEAN)(entry_u32[1] != 1u);
  }

  entry_u32[0] = epoch;
  entry_u32[1] = 0;
  if (*entry_token != ~0ull) {
    *entry_token = 0;
  }
  return TRUE;
}

USHORT NTAPI KfdGetLayerCountWithIndexType(ULONG index_type)
{
  wfp_ensure_init();
  if (index_type >= WFP_MAX_INDEX_TYPES) {
    return 0;
  }
  return __atomic_load_n(&g_wfp.IndexTypeCounts[index_type], __ATOMIC_RELAXED);
}

BOOLEAN NTAPI KfdGetOffloadEpoch(ULONG *epoch)
{
  wfp_ensure_init();
  if (!epoch) {
    return FALSE;
  }
  *epoch = __atomic_load_n(&g_wfp.OffloadEpoch, __ATOMIC_ACQUIRE);
  return TRUE;
}

void NTAPI KfdSetWfpPerProcContextPtr(PVOID context_ptr, ULONG context_size)
{
  wfp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  g_wfp.PerProcContextPtr = context_ptr;
  g_wfp.PerProcContextSize = context_size;
  KeReleaseSpinLock(&g_wfp.Lock, irql);
}

static void wfp_classify_layer_core(
  USHORT layer_id,
  const WFP_INCOMING_VALUES0 *in_fixed,
  const void *in_meta,
  void *layer_data,
  const void *classify_ctx,
  ULONG64 flow_context,
  WFP_CLASSIFY_OUT0 *out
)
{
  if (!out) {
    return;
  }

  memset(out, 0, sizeof(*out));
  out->ActionType = WFP_ACTION_PERMIT;
  out->Rights = WFP_RIGHT_ACTION_WRITE;

  if (layer_id >= g_wfp.LayerCount || g_wfp.EngineState != 1) {
    return;
  }

  WFP_LAYER_STATE *layer = &g_wfp.Layers[layer_id];
  __atomic_fetch_add(&layer->ClassifyCount, 1, __ATOMIC_RELAXED);

  if (__builtin_expect(
    __atomic_load_n(&layer->ActiveFilterCount, __ATOMIC_ACQUIRE) == 0, 1
  )) {
    __atomic_fetch_add(&layer->PermitCount, 1, __ATOMIC_RELAXED);
    return;
  }

  WFP_FILTER_CONTEXT *matched = nullptr;
  PVOID callout_fn = nullptr;
  BOOLEAN is_callout2 = FALSE;

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  PLIST_ENTRY head = &layer->FilterList;
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(
      e,
      WFP_FILTER_CONTEXT,
      Link
    );
    if (!wfp_filter_matches_values(f, in_fixed)) {
      continue;
    }

    wfp_ref_filter_context(f);
    matched = f;

    if ((f->ActionType & WFP_ACTION_FLAG_CALLOUT) != 0) {
      WFP_CALLOUT_ENTRY *c = wfp_find_callout_locked(f->CalloutId);
      if (c && c->Registered && c->ClassifyFn) {
        callout_fn = c->ClassifyFn;
        is_callout2 = c->IsCallout2;
      }
    }
    break;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (!matched) {
    __atomic_fetch_add(&layer->PermitCount, 1, __ATOMIC_RELAXED);
    return;
  }

  out->FilterId = matched->FilterId;
  out->OutContext = matched->Context;

  if (callout_fn) {
    if (is_callout2 || classify_ctx) {
      PFN_WFP_CLASSIFY1 fn1 = (PFN_WFP_CLASSIFY1)callout_fn;
      fn1(
        in_fixed,
        in_meta,
        layer_data,
        classify_ctx,
        matched,
        flow_context,
        out
      );
    }
    else {
      PFN_WFP_CLASSIFY0 fn0 = (PFN_WFP_CLASSIFY0)callout_fn;
      fn0(in_fixed, in_meta, layer_data, matched, flow_context, out);
    }
  }
  else {
    out->ActionType = matched->ActionType;
    if ((matched->ActionType & WFP_ACTION_FLAG_TERMINATING) != 0) {
      out->Rights &= ~WFP_RIGHT_ACTION_WRITE;
    }
  }

  if (out->ActionType == WFP_ACTION_BLOCK) {
    __atomic_fetch_add(&layer->BlockCount, 1, __ATOMIC_RELAXED);
  }
  else {
    __atomic_fetch_add(&layer->PermitCount, 1, __ATOMIC_RELAXED);
  }

  KfdReleaseFilterContext(matched);
}

void NTAPI KfdClassify(
  USHORT layer_id,
  const WFP_INCOMING_VALUES0 *in_fixed,
  const void *in_meta,
  void *layer_data,
  ULONG64 flow_context,
  WFP_CLASSIFY_OUT0 *classify_out
)
{
  wfp_ensure_init();
  wfp_classify_layer_core(
    layer_id,
    in_fixed,
    in_meta,
    layer_data,
    nullptr,
    flow_context,
    classify_out
  );
}

void NTAPI KfdClassify2(
  PVOID classify_info,
  PVOID layer_data,
  WFP_CLASSIFY_OUT0 *classify_out
)
{
  wfp_ensure_init();
  if (!classify_out) {
    return;
  }

  USHORT layer_id = 0;
  const WFP_INCOMING_VALUES0 *in_fixed = nullptr;
  const void *in_meta = nullptr;
  ULONG64 flow_context = 0;

  if (classify_info) {
    const USHORT *hdr = (const USHORT *)classify_info;
    layer_id = hdr[0];
    in_fixed = *(const WFP_INCOMING_VALUES0 *const *)(
      (const UCHAR *)classify_info + 8
    );
    in_meta = *(const void *const *)((const UCHAR *)classify_info + 16);
    flow_context = *(const ULONG64 *)((const UCHAR *)classify_info + 24);
  }

  wfp_classify_layer_core(
    layer_id,
    in_fixed,
    in_meta,
    layer_data,
    classify_info,
    flow_context,
    classify_out
  );
}

NTSTATUS NTAPI KfdDirectClassify(
  USHORT layer_id,
  const WFP_INCOMING_VALUES0 *in_fixed,
  const void *in_meta,
  void *layer_data,
  ULONG64 flow_context,
  WFP_CLASSIFY_OUT0 *classify_out
)
{
  wfp_ensure_init();
  if (!classify_out) {
    return STATUS_INVALID_PARAMETER;
  }
  if (layer_id >= g_wfp.LayerCount) {
    memset(classify_out, 0, sizeof(*classify_out));
    return STATUS_FWP_LAYER_NOT_FOUND;
  }

  wfp_classify_layer_core(
    layer_id,
    in_fixed,
    in_meta,
    layer_data,
    nullptr,
    flow_context,
    classify_out
  );
  return STATUS_SUCCESS;
}

static NTSTATUS wfp_check_bypass_common(
  USHORT layer_id,
  const void *tuple,
  BOOLEAN cache_result,
  ULONG *action_out,
  ULONG *epoch_out
)
{
  wfp_ensure_init();
  if (layer_id >= g_wfp.LayerCount) {
    return STATUS_FWP_LAYER_NOT_FOUND;
  }

  WFP_LAYER_STATE *layer = &g_wfp.Layers[layer_id];
  if (__builtin_expect(
    __atomic_load_n(&layer->ActiveFilterCount, __ATOMIC_ACQUIRE) == 0, 1
  )) {
    if (action_out) {
      *action_out = WFP_ACTION_PERMIT;
    }
    if (epoch_out) {
      *epoch_out = __atomic_load_n(&layer->CacheEpoch, __ATOMIC_RELAXED);
    }
    return STATUS_SUCCESS;
  }

  ULONG64 key_hash = tuple ? wfp_hash_bytes(tuple, 32) : 0;
  ULONG slot_idx = (ULONG)(key_hash & WFP_LAYER_CACHE_MASK);
  ULONG action = WFP_ACTION_PERMIT;
  ULONG epoch = 0;
  BOOLEAN hit = FALSE;

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  epoch = layer->CacheEpoch;
  if (layer->ActiveFilterCount == 0) {
    action = WFP_ACTION_PERMIT;
    hit = TRUE;
  }
  else if (layer->CacheEnabled && layer->CacheSlots && tuple) {
    WFP_LAYER_CACHE_SLOT *s = &layer->CacheSlots[slot_idx];
    if (s->Epoch == epoch && s->KeyHash == key_hash) {
      action = s->Action;
      layer->CacheHitCount++;
      hit = TRUE;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (!hit && cache_result && tuple) {
    WFP_CLASSIFY_OUT0 out = {};
    wfp_classify_layer_core(
      layer_id,
      (const WFP_INCOMING_VALUES0 *)tuple,
      nullptr,
      nullptr,
      nullptr,
      0,
      &out
    );
    action = out.ActionType;

    WFP_LAYER_CACHE_SLOT *fresh_slots = nullptr;
    if (!__atomic_load_n(&layer->CacheSlots, __ATOMIC_ACQUIRE)) {
      fresh_slots = alloc_zero(
        WFP_LAYER_CACHE_SLOTS * sizeof(WFP_LAYER_CACHE_SLOT), WFP_LAYER_TAG
      );
    }

    KeAcquireSpinLock(&g_wfp.Lock, &irql);
    if (!layer->CacheSlots && fresh_slots) {
      __atomic_store_n(&layer->CacheSlots, fresh_slots, __ATOMIC_RELEASE);
      fresh_slots = nullptr;
    }
    if (layer->CacheSlots && layer->CacheEpoch == epoch) {
      WFP_LAYER_CACHE_SLOT *s = &layer->CacheSlots[slot_idx];
      s->Epoch = epoch;
      s->Action = action;
      s->KeyHash = key_hash;
      s->Context = out.OutContext;
    }
    KeReleaseSpinLock(&g_wfp.Lock, irql);

    if (fresh_slots) {
      ExFreePool(fresh_slots);
    }
  }

  if (action_out) {
    *action_out = action;
  }
  if (epoch_out) {
    *epoch_out = epoch;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KfdCheckAcceptBypass(
  USHORT layer_id,
  const void *tuple,
  PVOID endpoint_ctx,
  ULONG *action_out
)
{
  (void)endpoint_ctx;
  return wfp_check_bypass_common(layer_id, tuple, FALSE, action_out, nullptr);
}

NTSTATUS NTAPI KfdCheckAndCacheAcceptBypass(
  USHORT layer_id,
  ULONG flags,
  const void *tuple,
  ULONG *action_out
)
{
  (void)flags;
  return wfp_check_bypass_common(layer_id, tuple, TRUE, action_out, nullptr);
}

NTSTATUS NTAPI KfdCheckConnectBypass(
  USHORT layer_id,
  const void *tuple,
  PVOID endpoint_ctx,
  ULONG *action_out
)
{
  (void)endpoint_ctx;
  return wfp_check_bypass_common(layer_id, tuple, FALSE, action_out, nullptr);
}

NTSTATUS NTAPI KfdCheckAndCacheConnectBypass(
  USHORT layer_id,
  ULONG flags,
  const void *tuple,
  PVOID endpoint_ctx,
  WFP_CLASSIFY_OUT0 *classify_out
)
{
  (void)flags;
  (void)endpoint_ctx;
  ULONG action = WFP_ACTION_NONE;
  NTSTATUS status = wfp_check_bypass_common(
    layer_id,
    tuple,
    TRUE,
    &action,
    nullptr
  );
  if (NT_SUCCESS(status) && classify_out) {
    memset(classify_out, 0, sizeof(*classify_out));
    classify_out->ActionType = action;
    classify_out->Rights = WFP_RIGHT_ACTION_WRITE;
  }
  return status;
}

NTSTATUS NTAPI KfdEnumLayer(
  USHORT layer_id,
  const void *enum_template,
  PVOID *enum_handle_out,
  ULONG *filter_count_out
)
{
  (void)enum_template;
  wfp_ensure_init();
  if (!enum_handle_out || !filter_count_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *enum_handle_out = nullptr;
  *filter_count_out = 0;

  if (layer_id >= g_wfp.LayerCount) {
    return STATUS_FWP_LAYER_NOT_FOUND;
  }

  WFP_ENUM_HANDLE *eh = alloc_zero(sizeof(*eh), WFP_LAYER_TAG);
  if (!eh) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  eh->LayerId = layer_id;

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  ULONG count = g_wfp.Layers[layer_id].FilterCount;
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  WFP_FILTER_CONTEXT **arr = nullptr;
  if (count > 0) {
    arr = alloc_zero((SIZE_T)count * sizeof(*arr), WFP_LAYER_TAG);
    if (!arr) {
      ExFreePool(eh);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
  }

  ULONG copied = 0;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  PLIST_ENTRY head = &g_wfp.Layers[layer_id].FilterList;
  for (PLIST_ENTRY e = head->Flink; e != head && copied < count; e = e->Flink) {
    WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(
      e,
      WFP_FILTER_CONTEXT,
      Link
    );
    wfp_ref_filter_context(f);
    arr[copied++] = f;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  eh->Count = copied;
  eh->Index = 0;
  eh->Filters = arr;
  *enum_handle_out = eh;
  *filter_count_out = copied;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KfdGetNextFilter(
  PVOID *enum_handle_ptr,
  PVOID *filter_out,
  ULONG *remaining_out
)
{
  wfp_ensure_init();
  if (filter_out) {
    *filter_out = nullptr;
  }
  if (remaining_out) {
    *remaining_out = 0;
  }
  if (!enum_handle_ptr || !*enum_handle_ptr) {
    return STATUS_NO_MORE_ENTRIES;
  }

  WFP_ENUM_HANDLE *eh = (WFP_ENUM_HANDLE *)(*enum_handle_ptr);
  if (eh->Index >= eh->Count) {
    return STATUS_NO_MORE_ENTRIES;
  }

  WFP_FILTER_CONTEXT *f = eh->Filters[eh->Index++];
  if (filter_out) {
    wfp_ref_filter_context(f);
    *filter_out = f;
  }
  if (remaining_out) {
    *remaining_out = eh->Count - eh->Index;
  }
  return STATUS_SUCCESS;
}

void NTAPI KfdFreeEnumHandle(PVOID enum_handle)
{
  WFP_ENUM_HANDLE *eh = (WFP_ENUM_HANDLE *)enum_handle;
  if (!eh) {
    return;
  }
  if (eh->Filters) {
    for (ULONG i = 0; i < eh->Count; i++) {
      if (eh->Filters[i]) {
        KfdReleaseFilterContext(eh->Filters[i]);
      }
    }
    ExFreePool(eh->Filters);
  }
  ExFreePool(eh);
}

NTSTATUS NTAPI KfdFindFilterById(
  USHORT layer_id,
  ULONG64 filter_id,
  PVOID *filter_out,
  ULONG *flags_out
)
{
  wfp_ensure_init();
  if (filter_out) {
    *filter_out = nullptr;
  }
  if (flags_out) {
    *flags_out = 0;
  }
  if (layer_id >= g_wfp.LayerCount) {
    return STATUS_FWP_LAYER_NOT_FOUND;
  }

  WFP_FILTER_CONTEXT *found = nullptr;
  ULONG flags = 0;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_FILTER_CONTEXT *f = wfp_find_filter_locked(layer_id, filter_id);
  if (f) {
    flags = f->Flags;
    if (filter_out) {
      wfp_ref_filter_context(f);
    }
    found = f;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (!found) {
    return STATUS_FWP_FILTER_NOT_FOUND;
  }
  if (filter_out) {
    *filter_out = found;
  }
  if (flags_out) {
    *flags_out = flags;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KfdGetLayerActionFromEnumTemplate(
  USHORT layer_id,
  const void *enum_template,
  ULONG *action_out
)
{
  (void)enum_template;
  wfp_ensure_init();
  if (!action_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *action_out = WFP_ACTION_PERMIT;
  if (layer_id >= g_wfp.LayerCount) {
    return STATUS_FWP_LAYER_NOT_FOUND;
  }

  if (__atomic_load_n(
    &g_wfp.Layers[layer_id].ActiveFilterCount, __ATOMIC_ACQUIRE
  ) == 0) {
    return STATUS_SUCCESS;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  PLIST_ENTRY head = &g_wfp.Layers[layer_id].FilterList;
  if (!IsListEmpty(head)) {
    WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(
      head->Flink, WFP_FILTER_CONTEXT, Link
    );
    if (f->Active) {
      *action_out = f->ActionType;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KfdToggleFilterActivation(
  USHORT layer_id,
  ULONG64 filter_id,
  BOOLEAN activate
)
{
  wfp_ensure_init();
  if (layer_id >= g_wfp.LayerCount) {
    return STATUS_FWP_LAYER_NOT_FOUND;
  }

  NTSTATUS status = STATUS_FWP_FILTER_NOT_FOUND;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_LAYER_STATE *layer = &g_wfp.Layers[layer_id];
  WFP_FILTER_CONTEXT *f = wfp_find_filter_locked(layer_id, filter_id);
  if (f) {
    BOOLEAN want = (BOOLEAN)(activate != FALSE);
    if (f->Active != want) {
      f->Active = want;
      if (want) {
        __atomic_fetch_add(&layer->ActiveFilterCount, 1, __ATOMIC_RELEASE);
      }
      else if (layer->ActiveFilterCount > 0) {
        __atomic_fetch_sub(&layer->ActiveFilterCount, 1, __ATOMIC_RELEASE);
      }
      __atomic_fetch_add(&layer->CacheEpoch, 1, __ATOMIC_RELEASE);
      wfp_clear_layer_cache_locked(layer);
      wfp_recompute_layer_flags_locked();
      __atomic_fetch_add(&g_wfp.OffloadEpoch, 1, __ATOMIC_RELEASE);
    }
    status = STATUS_SUCCESS;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (NT_SUCCESS(status)) {
    wfp_fire_layer_event(2, layer_id);
  }
  return status;
}

void NTAPI KfdReleaseCachedFilters(PVOID cached_filters)
{
  WFP_ENUM_HANDLE *eh = (WFP_ENUM_HANDLE *)cached_filters;
  if (!eh) {
    return;
  }
  KfdFreeEnumHandle(eh);
}

void NTAPI KfdReleaseTerminatingFilters(PLIST_ENTRY filter_list)
{
  if (!filter_list) {
    return;
  }
  while (!IsListEmpty(filter_list)) {
    PLIST_ENTRY e = RemoveHeadList(filter_list);
    WFP_FILTER_REF_NODE *node = CONTAINING_RECORD(
      e,
      WFP_FILTER_REF_NODE,
      Link
    );
    if (node->Filter) {
      KfdReleaseFilterContext(node->Filter);
    }
    ExFreePool(node);
  }
}

void NTAPI KfdAuditEvent(const void *audit_event)
{
  wfp_ensure_init();
  if (!audit_event) {
    return;
  }
  if ((g_wfp.AuditModeFlags & 0x1u) == 0) {
    return;
  }
  __atomic_fetch_add(&g_wfp.AuditEventCount, 1, __ATOMIC_RELAXED);
  wfp_record_event(
    1,
    0,
    g_wfp.AuditModeFlags,
    STATUS_SUCCESS,
    (ULONG64)(ULONG_PTR)audit_event,
    0
  );
}

void NTAPI KfdDiagnoseEvent(const void *diag_event)
{
  wfp_ensure_init();
  if (!diag_event) {
    return;
  }
  __atomic_fetch_add(&g_wfp.DiagnoseEventCount, 1, __ATOMIC_RELAXED);
  wfp_record_event(
    2,
    0,
    g_wfp.AuditModeFlags,
    STATUS_SUCCESS,
    (ULONG64)(ULONG_PTR)diag_event,
    0
  );
}

BOOLEAN NTAPI KfdIsDiagnoseEventEnabled(ULONG event_category, ULONG event_type)
{
  wfp_ensure_init();
  (void)event_category;
  (void)event_type;
  return (BOOLEAN)((g_wfp.AuditModeFlags & 0x3u) != 0);
}

NTSTATUS NTAPI KfdBfeEngineAccessCheck(PVOID access_state_or_token)
{
  wfp_ensure_init();
  (void)access_state_or_token;
  return STATUS_SUCCESS;
}

void NTAPI KfdQueueLruCleanupWorkItem(void)
{
  wfp_ensure_init();
  KIRQL irql;
  LIST_ENTRY local_list;
  InitializeListHead(&local_list);

  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  while (!IsListEmpty(&g_wfp.LruCleanupList)) {
    PLIST_ENTRY e = RemoveHeadList(&g_wfp.LruCleanupList);
    InsertTailList(&local_list, e);
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  while (!IsListEmpty(&local_list)) {
    PLIST_ENTRY e = RemoveHeadList(&local_list);
    WFP_LRU_ENTRY_HDR *entry = CONTAINING_RECORD(
      e,
      WFP_LRU_ENTRY_HDR,
      Link
    );
    if (entry->List && entry->List->CleanupCallback) {
      typedef void(NTAPI *PFN_LRU_CLEAN)(PVOID entry_ptr);
      PFN_LRU_CLEAN cb = (PFN_LRU_CLEAN)entry->List->CleanupCallback;
      cb(entry);
    }
  }
}

NTSTATUS NTAPI KfdAleInitializeFlowHandles(void)
{
  wfp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  g_wfp.AleFlowHandlesInitialized = TRUE;
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

void NTAPI KfdAleUninitializeFlowHandles(void)
{
  wfp_ensure_init();
  LIST_ENTRY to_free;
  InitializeListHead(&to_free);

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  g_wfp.AleFlowHandlesInitialized = FALSE;
  while (!IsListEmpty(&g_wfp.AleFlowTableList)) {
    PLIST_ENTRY e = RemoveHeadList(&g_wfp.AleFlowTableList);
    WFP_ALE_FLOW_TABLE *tbl = CONTAINING_RECORD(e, WFP_ALE_FLOW_TABLE, Link);
    RemoveEntryList(&tbl->EpHashLink);
    RemoveEntryList(&tbl->HandleHashLink);
    InsertTailList(&to_free, e);
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  while (!IsListEmpty(&to_free)) {
    PLIST_ENTRY e = RemoveHeadList(&to_free);
    WFP_ALE_FLOW_TABLE *tbl = CONTAINING_RECORD(
      e,
      WFP_ALE_FLOW_TABLE,
      Link
    );
    while (!IsListEmpty(&tbl->ContextList)) {
      PLIST_ENTRY ce = RemoveHeadList(&tbl->ContextList);
      WFP_ALE_CONTEXT_NODE *cn = CONTAINING_RECORD(
        ce,
        WFP_ALE_CONTEXT_NODE,
        Link
      );
      ExFreePool(cn);
    }
    ExFreePool(tbl);
  }
}

static WFP_ALE_FLOW_TABLE *wfp_find_ale_flow_by_handle_locked(
  ULONG64 flow_handle
)
{
  ULONG b = wfp_flow_handle_bucket(flow_handle);
  PLIST_ENTRY head = &g_wfp.AleFlowHandleBuckets[b];
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_ALE_FLOW_TABLE *t = CONTAINING_RECORD(
      e, WFP_ALE_FLOW_TABLE, HandleHashLink
    );
    if (t->FlowHandle == flow_handle) {
      return t;
    }
  }
  return nullptr;
}

static WFP_ALE_FLOW_TABLE *wfp_find_ale_flow_by_ep_locked(PVOID endpoint)
{
  ULONG b = wfp_flow_ep_bucket(endpoint);
  PLIST_ENTRY head = &g_wfp.AleFlowEpBuckets[b];
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_ALE_FLOW_TABLE *t = CONTAINING_RECORD(
      e, WFP_ALE_FLOW_TABLE, EpHashLink
    );
    if (t->Endpoint == endpoint) {
      return t;
    }
  }
  return nullptr;
}

static void wfp_deref_ale_flow_table(WFP_ALE_FLOW_TABLE *tbl)
{
  if (!tbl) {
    return;
  }
  LONG prev = __atomic_fetch_sub(&tbl->RefCount, 1, __ATOMIC_ACQ_REL);
  if (prev <= 1) {
    while (!IsListEmpty(&tbl->ContextList)) {
      PLIST_ENTRY ce = RemoveHeadList(&tbl->ContextList);
      WFP_ALE_CONTEXT_NODE *cn = CONTAINING_RECORD(
        ce,
        WFP_ALE_CONTEXT_NODE,
        Link
      );
      ExFreePool(cn);
    }
    ExFreePool(tbl);
  }
}

static void wfp_drain_flow_contexts(WFP_ALE_FLOW_TABLE *tbl)
{
  if (!tbl) {
    return;
  }

  LIST_ENTRY drained;
  InitializeListHead(&drained);

  KIRQL irql;
  KeAcquireSpinLock(&tbl->Lock, &irql);
  while (!IsListEmpty(&tbl->ContextList)) {
    PLIST_ENTRY e = RemoveHeadList(&tbl->ContextList);
    InsertTailList(&drained, e);
  }
  KeReleaseSpinLock(&tbl->Lock, irql);

  while (!IsListEmpty(&drained)) {
    PLIST_ENTRY e = RemoveHeadList(&drained);
    WFP_ALE_CONTEXT_NODE *cn = CONTAINING_RECORD(
      e,
      WFP_ALE_CONTEXT_NODE,
      Link
    );
    PFN_WFP_FLOW_DELETE del_fn = nullptr;
    KeAcquireSpinLock(&g_wfp.Lock, &irql);
    WFP_CALLOUT_ENTRY *c = wfp_find_callout_locked(cn->CalloutId);
    if (c && c->Registered) {
      del_fn = c->FlowDeleteFn;
    }
    KeReleaseSpinLock(&g_wfp.Lock, irql);

    if (del_fn) {
      del_fn(cn->LayerId, cn->CalloutId, cn->Context);
    }
    ExFreePool(cn);
  }
}

NTSTATUS NTAPI KfdAleInitializeFlowTable(
  PVOID endpoint,
  PVOID flow_context_table_out
)
{
  wfp_ensure_init();
  if (!endpoint) {
    return STATUS_INVALID_PARAMETER;
  }

  WFP_ALE_FLOW_TABLE *tbl = alloc_zero(sizeof(*tbl), WFP_FLOW_TAG);
  if (!tbl) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  KeInitializeSpinLock(&tbl->Lock);
  InitializeListHead(&tbl->ContextList);
  tbl->Endpoint = endpoint;
  tbl->FlowHandle = (ULONG64)__atomic_fetch_add(
    &g_wfp.NextFlowHandle,
    1,
    __ATOMIC_RELAXED
  );
  tbl->RefCount = 1;

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  InsertTailList(&g_wfp.AleFlowTableList, &tbl->Link);
  InsertTailList(
    &g_wfp.AleFlowEpBuckets[wfp_flow_ep_bucket(endpoint)], &tbl->EpHashLink
  );
  InsertTailList(
    &g_wfp.AleFlowHandleBuckets[wfp_flow_handle_bucket(tbl->FlowHandle)],
    &tbl->HandleHashLink
  );
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (flow_context_table_out) {
    *(PVOID *)flow_context_table_out = tbl;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI KfdAleAcquireFlowHandleForFlow(
  PVOID endpoint,
  BOOLEAN create_if_missing,
  ULONG64 *flow_handle_out
)
{
  wfp_ensure_init();
  if (!endpoint || !flow_handle_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *flow_handle_out = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_ALE_FLOW_TABLE *tbl = wfp_find_ale_flow_by_ep_locked(endpoint);
  if (tbl && !tbl->Deleting) {
    __atomic_fetch_add(&tbl->RefCount, 1, __ATOMIC_RELAXED);
    *flow_handle_out = tbl->FlowHandle;
    KeReleaseSpinLock(&g_wfp.Lock, irql);
    return STATUS_SUCCESS;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (!create_if_missing) {
    return STATUS_NOT_FOUND;
  }

  PVOID created = nullptr;
  NTSTATUS status = KfdAleInitializeFlowTable(endpoint, &created);
  if (!NT_SUCCESS(status)) {
    return status;
  }
  tbl = (WFP_ALE_FLOW_TABLE *)created;
  __atomic_fetch_add(&tbl->RefCount, 1, __ATOMIC_RELAXED);
  *flow_handle_out = tbl->FlowHandle;
  return STATUS_SUCCESS;
}

void NTAPI KfdAleReleaseFlowHandleForFlow(PVOID endpoint)
{
  wfp_ensure_init();
  if (!endpoint) {
    return;
  }

  WFP_ALE_FLOW_TABLE *tbl = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  tbl = wfp_find_ale_flow_by_ep_locked(endpoint);
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (tbl) {
    wfp_deref_ale_flow_table(tbl);
  }
}

PVOID NTAPI KfdAleAcquireEndpointContextFromFlow(ULONG64 flow_handle)
{
  wfp_ensure_init();
  if (flow_handle == 0) {
    return nullptr;
  }

  PVOID ep = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_ALE_FLOW_TABLE *tbl = wfp_find_ale_flow_by_handle_locked(flow_handle);
  if (tbl && !tbl->Deleting) {
    __atomic_fetch_add(&tbl->RefCount, 1, __ATOMIC_RELAXED);
    ep = tbl->Endpoint;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return ep;
}

void NTAPI KfdAleRemoveFlowContextTable(PVOID endpoint_or_table)
{
  wfp_ensure_init();
  if (!endpoint_or_table) {
    return;
  }

  WFP_ALE_FLOW_TABLE *tbl = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_ALE_FLOW_TABLE *cur = wfp_find_ale_flow_by_ep_locked(endpoint_or_table);
  if (!cur) {
    PLIST_ENTRY head = &g_wfp.AleFlowTableList;
    for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
      WFP_ALE_FLOW_TABLE *cand = CONTAINING_RECORD(
        e, WFP_ALE_FLOW_TABLE, Link
      );
      if ((PVOID)cand == endpoint_or_table) {
        cur = cand;
        break;
      }
    }
  }
  if (cur) {
    RemoveEntryList(&cur->Link);
    RemoveEntryList(&cur->EpHashLink);
    RemoveEntryList(&cur->HandleHashLink);
    cur->Deleting = TRUE;
    tbl = cur;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (tbl) {
    wfp_drain_flow_contexts(tbl);
    wfp_deref_ale_flow_table(tbl);
  }
}

void NTAPI KfdAleNotifyFlowDeletion(PVOID endpoint)
{
  KfdAleRemoveFlowContextTable(endpoint);
}

void NTAPI KfdNotifyFlowDeletion(PVOID endpoint)
{
  KfdAleRemoveFlowContextTable(endpoint);
}

void NTAPI WfpProcessFlowDelete(PVOID endpoint)
{
  KfdAleRemoveFlowContextTable(endpoint);
}

PVOID NTAPI KfdAleGetTableFromHandle(ULONG64 flow_handle)
{
  wfp_ensure_init();
  if (flow_handle == 0) {
    return nullptr;
  }
  WFP_ALE_FLOW_TABLE *tbl = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  tbl = wfp_find_ale_flow_by_handle_locked(flow_handle);
  if (tbl && tbl->Deleting) {
    tbl = nullptr;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return tbl;
}

NTSTATUS NTAPI KfdAleUpdateEndpointContextStatus(
  ULONG64 flow_handle,
  ULONG status_flags,
  ULONG mask
)
{
  wfp_ensure_init();
  if (flow_handle == 0) {
    return STATUS_INVALID_PARAMETER;
  }

  NTSTATUS status = STATUS_NOT_FOUND;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_ALE_FLOW_TABLE *tbl = wfp_find_ale_flow_by_handle_locked(flow_handle);
  if (tbl && !tbl->Deleting) {
    tbl->Status = (tbl->Status & ~mask) | (status_flags & mask);
    status = STATUS_SUCCESS;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return status;
}

static NTSTATUS wfp_associate_ctx_to_table(
  WFP_ALE_FLOW_TABLE *tbl,
  USHORT layer_id,
  ULONG callout_id,
  ULONG64 context
)
{
  if (!tbl || tbl->Deleting) {
    return STATUS_INVALID_PARAMETER;
  }

  WFP_ALE_CONTEXT_NODE *node = alloc_zero(sizeof(*node), WFP_FLOW_TAG);
  if (!node) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  node->LayerId = layer_id;
  node->CalloutId = callout_id;
  node->Context = context;

  KIRQL irql;
  KeAcquireSpinLock(&tbl->Lock, &irql);
  PLIST_ENTRY head = &tbl->ContextList;
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_ALE_CONTEXT_NODE *cur = CONTAINING_RECORD(
      e,
      WFP_ALE_CONTEXT_NODE,
      Link
    );
    if (cur->LayerId == layer_id && cur->CalloutId == callout_id) {
      KeReleaseSpinLock(&tbl->Lock, irql);
      ExFreePool(node);
      return STATUS_FWP_ALREADY_EXISTS;
    }
  }
  InsertTailList(&tbl->ContextList, &node->Link);
  KeReleaseSpinLock(&tbl->Lock, irql);
  return STATUS_SUCCESS;
}

static NTSTATUS wfp_remove_ctx_from_table(
  WFP_ALE_FLOW_TABLE *tbl,
  USHORT layer_id,
  ULONG callout_id,
  ULONG64 *removed_context_out
)
{
  if (!tbl) {
    return STATUS_NOT_FOUND;
  }

  WFP_ALE_CONTEXT_NODE *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&tbl->Lock, &irql);
  PLIST_ENTRY head = &tbl->ContextList;
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_ALE_CONTEXT_NODE *cur = CONTAINING_RECORD(
      e,
      WFP_ALE_CONTEXT_NODE,
      Link
    );
    if (cur->CalloutId == callout_id &&
        (layer_id == 0 || cur->LayerId == layer_id)) {
      RemoveEntryList(&cur->Link);
      found = cur;
      break;
    }
  }
  KeReleaseSpinLock(&tbl->Lock, irql);

  if (!found) {
    return STATUS_NOT_FOUND;
  }
  if (removed_context_out) {
    *removed_context_out = found->Context;
  }
  ExFreePool(found);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WfpAssociateContextToFlow(
  ULONG64 flow_handle,
  USHORT layer_id,
  ULONG callout_id,
  ULONG64 context
)
{
  wfp_ensure_init();
  if (flow_handle == 0) {
    return STATUS_INVALID_PARAMETER;
  }

  WFP_ALE_FLOW_TABLE *tbl = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  tbl = wfp_find_ale_flow_by_handle_locked(flow_handle);
  if (tbl && !tbl->Deleting) {
    __atomic_fetch_add(&tbl->RefCount, 1, __ATOMIC_RELAXED);
  }
  else {
    tbl = nullptr;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (!tbl) {
    return STATUS_NOT_FOUND;
  }

  NTSTATUS status = wfp_associate_ctx_to_table(
    tbl,
    layer_id,
    callout_id,
    context
  );
  wfp_deref_ale_flow_table(tbl);
  return status;
}

NTSTATUS NTAPI WfpAssociateContextToFlowFast(
  ULONG64 flow_handle,
  PVOID endpoint_ctx,
  USHORT layer_id,
  ULONG callout_id,
  ULONG64 context
)
{
  (void)endpoint_ctx;
  return WfpAssociateContextToFlow(flow_handle, layer_id, callout_id, context);
}

NTSTATUS NTAPI WfpRemoveContextFromFlow(
  ULONG64 flow_handle,
  USHORT layer_id,
  ULONG callout_id
)
{
  wfp_ensure_init();
  if (flow_handle == 0) {
    return STATUS_INVALID_PARAMETER;
  }

  WFP_ALE_FLOW_TABLE *tbl = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  tbl = wfp_find_ale_flow_by_handle_locked(flow_handle);
  if (tbl) {
    __atomic_fetch_add(&tbl->RefCount, 1, __ATOMIC_RELAXED);
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (!tbl) {
    return STATUS_NOT_FOUND;
  }

  NTSTATUS status = wfp_remove_ctx_from_table(
    tbl,
    layer_id,
    callout_id,
    nullptr
  );
  wfp_deref_ale_flow_table(tbl);
  return status;
}

NTSTATUS NTAPI WfpRemoveContextFromFlowFast(
  ULONG64 flow_handle,
  ULONG callout_id
)
{
  return WfpRemoveContextFromFlow(flow_handle, 0, callout_id);
}

PVOID NTAPI WfpFlowToEndpoint(ULONG64 flow_handle)
{
  wfp_ensure_init();
  if (flow_handle == 0) {
    return nullptr;
  }

  PVOID ep = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_ALE_FLOW_TABLE *tbl = wfp_find_ale_flow_by_handle_locked(flow_handle);
  if (tbl && !tbl->Deleting) {
    ep = tbl->Endpoint;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return ep;
}

NTSTATUS NTAPI WfpReserveFlowLocation(PVOID owner, ULONG *location_out)
{
  wfp_ensure_init();
  if (!owner || !location_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *location_out = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  for (ULONG i = 0; i < WFP_MAX_FLOW_LOCATIONS; i++) {
    if (!g_wfp.FlowLocations[i]) {
      g_wfp.FlowLocations[i] = owner;
      *location_out = i;
      KeReleaseSpinLock(&g_wfp.Lock, irql);
      return STATUS_SUCCESS;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_INSUFFICIENT_RESOURCES;
}

void NTAPI WfpReleaseFlowLocation(ULONG location)
{
  wfp_ensure_init();
  if (location >= WFP_MAX_FLOW_LOCATIONS) {
    return;
  }
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  g_wfp.FlowLocations[location] = nullptr;
  KeReleaseSpinLock(&g_wfp.Lock, irql);
}

static ULONG_PTR *wfp_nbl_slot(PVOID nbl)
{
  return (ULONG_PTR *)((UCHAR *)nbl + WFP_NBL_INFO_OFFSET);
}

ULONG NTAPI WfpNblInfoGetFlags(PVOID nbl)
{
  if (!nbl) {
    return 0;
  }
  return (ULONG)(*wfp_nbl_slot(nbl) & WFP_NBL_FLAGS_MASK);
}

void NTAPI WfpNblInfoSetFlags(PVOID nbl, ULONG_PTR flags)
{
  if (!nbl) {
    return;
  }
  ULONG_PTR *slot = wfp_nbl_slot(nbl);
  *slot |= (flags & WFP_NBL_FLAGS_MASK);
}

void NTAPI WfpNblInfoClearFlags(PVOID nbl, ULONG_PTR flags)
{
  if (!nbl) {
    return;
  }
  ULONG_PTR *slot = wfp_nbl_slot(nbl);
  *slot &= ~(flags & WFP_NBL_FLAGS_MASK);
}

PVOID NTAPI WfpNblInfoGet(PVOID nbl)
{
  if (!nbl) {
    return nullptr;
  }
  ULONG_PTR raw = *wfp_nbl_slot(nbl) & ~WFP_NBL_FLAGS_MASK;
  WFP_NBL_INFO *info = (WFP_NBL_INFO *)raw;
  if (info && info->Magic != WFP_NBL_MAGIC) {
    return nullptr;
  }
  return info;
}

void NTAPI WfpNblInfoSet(PVOID nbl, PVOID nbl_info)
{
  if (!nbl) {
    return;
  }
  ULONG_PTR *slot = wfp_nbl_slot(nbl);
  ULONG_PTR flags = *slot & WFP_NBL_FLAGS_MASK;
  *slot = ((ULONG_PTR)nbl_info & ~WFP_NBL_FLAGS_MASK) | flags;
}

PVOID NTAPI WfpNblInfoAlloc(PVOID nbl)
{
  wfp_ensure_init();
  if (!nbl) {
    return nullptr;
  }

  WFP_NBL_INFO *existing = (WFP_NBL_INFO *)WfpNblInfoGet(nbl);
  if (existing) {
    return existing;
  }

  WFP_NBL_INFO *info = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.NblPoolLock, &irql);
  if (g_wfp.NblFreeHead) {
    info = g_wfp.NblFreeHead;
    g_wfp.NblFreeHead = (WFP_NBL_INFO *)info->ClonedFrom;
    if (g_wfp.NblFreeCount > 0) {
      g_wfp.NblFreeCount--;
    }
  }
  KeReleaseSpinLock(&g_wfp.NblPoolLock, irql);

  if (info) {
    memset(info, 0, sizeof(*info));
  }
  else {
    info = alloc_zero(sizeof(*info), WFP_NBL_TAG);
    if (!info) {
      return nullptr;
    }
  }

  info->Magic = WFP_NBL_MAGIC;
  info->RefCount = 1;
  info->OriginalNbl = nbl;
  WfpNblInfoSet(nbl, info);
  return info;
}

void NTAPI WfpNblInfoInit(PVOID nbl_info, PVOID nbl)
{
  WFP_NBL_INFO *info = (WFP_NBL_INFO *)nbl_info;
  if (!info) {
    return;
  }
  memset(info, 0, sizeof(*info));
  info->Magic = WFP_NBL_MAGIC;
  info->RefCount = 1;
  info->OriginalNbl = nbl;
  if (nbl) {
    WfpNblInfoSet(nbl, info);
  }
}

void NTAPI WfpNblInfoCleanup(PVOID nbl, BOOLEAN free_reassembly)
{
  if (!nbl) {
    return;
  }
  WFP_NBL_INFO *info = (WFP_NBL_INFO *)WfpNblInfoGet(nbl);
  if (!info) {
    return;
  }
  WfpNblInfoSet(nbl, nullptr);

  if (free_reassembly && info->ReassemblyContext) {
    WFP_REASSEMBLY_CONTEXT *rc =
      (WFP_REASSEMBLY_CONTEXT *)info->ReassemblyContext;
    info->ReassemblyContext = nullptr;
    if (__atomic_fetch_sub(&rc->RefCount, 1, __ATOMIC_ACQ_REL) <= 1) {
      ExFreePool(rc);
    }
  }

  if (__atomic_fetch_sub(&info->RefCount, 1, __ATOMIC_ACQ_REL) <= 1) {
    info->Magic = 0;
    KIRQL irql;
    KeAcquireSpinLock(&g_wfp.NblPoolLock, &irql);
    if (g_wfp.NblFreeCount < WFP_NBL_POOL_MAX) {
      info->ClonedFrom = g_wfp.NblFreeHead;
      g_wfp.NblFreeHead = info;
      g_wfp.NblFreeCount++;
      KeReleaseSpinLock(&g_wfp.NblPoolLock, irql);
      return;
    }
    KeReleaseSpinLock(&g_wfp.NblPoolLock, irql);
    ExFreePool(info);
  }
}

void NTAPI WfpNblInfoDestroyIfUnused(PVOID nbl)
{
  if (!nbl) {
    return;
  }
  WFP_NBL_INFO *info = (WFP_NBL_INFO *)WfpNblInfoGet(nbl);
  if (!info) {
    return;
  }
  if (!info->ReassemblyContext &&
      !info->InjectionContext &&
      info->FlowHandle == 0 &&
      info->Flags == 0) {
    WfpNblInfoCleanup(nbl, FALSE);
  }
}

NTSTATUS NTAPI WfpNblInfoClone(
  PVOID src_nbl,
  PVOID dst_nbl,
  BOOLEAN copy_injection,
  BOOLEAN copy_reassembly,
  BOOLEAN copy_flow
)
{
  wfp_ensure_init();
  if (!src_nbl || !dst_nbl) {
    return STATUS_INVALID_PARAMETER;
  }

  WFP_NBL_INFO *src = (WFP_NBL_INFO *)WfpNblInfoGet(src_nbl);
  if (!src) {
    return STATUS_SUCCESS;
  }

  WFP_NBL_INFO *dst = (WFP_NBL_INFO *)WfpNblInfoAlloc(dst_nbl);
  if (!dst) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  dst->Flags = src->Flags;
  dst->CompartmentId = src->CompartmentId;
  dst->ClonedFrom = src_nbl;
  if (copy_injection) {
    dst->InjectionContext = src->InjectionContext;
    dst->InjectionState = src->InjectionState;
  }
  if (copy_reassembly && src->ReassemblyContext) {
    WFP_REASSEMBLY_CONTEXT *rc =
      (WFP_REASSEMBLY_CONTEXT *)src->ReassemblyContext;
    __atomic_fetch_add(&rc->RefCount, 1, __ATOMIC_RELAXED);
    dst->ReassemblyContext = rc;
  }
  if (copy_flow) {
    dst->FlowHandle = src->FlowHandle;
  }
  WfpNblInfoSetFlags(dst_nbl, WfpNblInfoGetFlags(src_nbl));
  return STATUS_SUCCESS;
}

void NTAPI WfpNblInfoDispatchTableSet(const void *dispatch_table)
{
  wfp_ensure_init();
  if (!dispatch_table) {
    return;
  }
  memcpy(&g_wfp.NblDispatchTable, dispatch_table, WFP_NBL_DISPATCH_SIZE);
}

void NTAPI WfpNblInfoDispatchTableClear(void)
{
  wfp_ensure_init();
  memset(&g_wfp.NblDispatchTable, 0, WFP_NBL_DISPATCH_SIZE);
}

NTSTATUS NTAPI WfpCreateReassemblyContext(PVOID *context_out)
{
  wfp_ensure_init();
  if (!context_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *context_out = nullptr;

  WFP_REASSEMBLY_CONTEXT *rc = alloc_zero(sizeof(*rc), WFP_NBL_TAG);
  if (!rc) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  rc->Magic = WFP_NBL_MAGIC;
  rc->RefCount = 1;
  *context_out = rc;
  return STATUS_SUCCESS;
}

void NTAPI WfpFreeReassemblyContext(PVOID context)
{
  WFP_REASSEMBLY_CONTEXT *rc = (WFP_REASSEMBLY_CONTEXT *)context;
  if (!rc) {
    return;
  }
  if (__atomic_fetch_sub(&rc->RefCount, 1, __ATOMIC_ACQ_REL) <= 1) {
    ExFreePool(rc);
  }
}

static NTSTATUS wfp_transfer_reassembly_ctx(
  PVOID src_nbl,
  PVOID dst_nbl,
  ULONG mode
)
{
  if (!src_nbl || !dst_nbl) {
    return STATUS_INVALID_PARAMETER;
  }

  WFP_NBL_INFO *src = (WFP_NBL_INFO *)WfpNblInfoGet(src_nbl);
  if (!src || !src->ReassemblyContext) {
    return STATUS_SUCCESS;
  }

  WFP_NBL_INFO *dst = (WFP_NBL_INFO *)WfpNblInfoAlloc(dst_nbl);
  if (!dst) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  WFP_REASSEMBLY_CONTEXT *rc =
    (WFP_REASSEMBLY_CONTEXT *)src->ReassemblyContext;
  if (mode == 4) {
    __atomic_fetch_add(&rc->RefCount, 1, __ATOMIC_RELAXED);
    rc->FragmentCount++;
    dst->ReassemblyContext = rc;
  }
  else {
    dst->ReassemblyContext = rc;
    src->ReassemblyContext = nullptr;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WfpTransferReassemblyContextForFragments(
  PVOID src_nbl,
  PVOID dst_nbl
)
{
  return wfp_transfer_reassembly_ctx(src_nbl, dst_nbl, 4);
}

NTSTATUS NTAPI WfpTransferReassemblyContextUponCompletion(
  PVOID src_nbl,
  PVOID dst_nbl
)
{
  return wfp_transfer_reassembly_ctx(src_nbl, dst_nbl, 5);
}

ULONG64 NTAPI WfpGetPacketTagCount(void)
{
  wfp_ensure_init();
  return (ULONG64)__atomic_load_n(&g_wfp.PacketTagCount, __ATOMIC_ACQUIRE);
}

void NTAPI WfpPacketTagCountIncrement(void)
{
  wfp_ensure_init();
  if (__atomic_load_n(&g_wfp.PacketTagCount, __ATOMIC_RELAXED) == 0) {
    __atomic_fetch_add(&g_wfp.PacketTagCount, 1, __ATOMIC_ACQ_REL);
  }
}

NTSTATUS NTAPI WfpInitializeLeastRecentlyUsedList(
  PVOID list_mem,
  ULONG max_entries,
  ULONG timeout_ms,
  ULONG flags,
  PVOID cleanup_cb,
  PVOID deferred_cb,
  BOOLEAN use_work_queue,
  PVOID context
)
{
  wfp_ensure_init();
  if (!list_mem) {
    return STATUS_INVALID_PARAMETER;
  }

  WFP_LRU_LIST_HDR *lru = (WFP_LRU_LIST_HDR *)list_mem;
  memset(lru, 0, sizeof(*lru));
  KeInitializeSpinLock(&lru->Lock);
  InitializeListHead(&lru->Head);
  lru->MaxEntries = max_entries;
  lru->TimeoutMs = timeout_ms;
  lru->Flags = flags;
  lru->CleanupCallback = cleanup_cb;
  lru->DeferredCallback = deferred_cb;
  lru->UseWorkQueue = use_work_queue;
  lru->Context = context;
  lru->RefCount = 1;
  return STATUS_SUCCESS;
}

void NTAPI WfpProcessLruEntryCleanup(PVOID list_mem, PVOID entry_mem)
{
  WFP_LRU_LIST_HDR *lru = (WFP_LRU_LIST_HDR *)list_mem;
  WFP_LRU_ENTRY_HDR *entry = (WFP_LRU_ENTRY_HDR *)entry_mem;
  if (!lru || !entry) {
    return;
  }

  if (lru->UseWorkQueue) {
    if (lru->DeferredCallback) {
      typedef void(NTAPI *PFN_LRU_PREP)(PVOID e);
      ((PFN_LRU_PREP)lru->DeferredCallback)(entry);
    }
    KIRQL irql;
    KeAcquireSpinLock(&g_wfp.Lock, &irql);
    InsertTailList(&g_wfp.LruCleanupList, &entry->Link);
    KeReleaseSpinLock(&g_wfp.Lock, irql);
  }
  else if (lru->CleanupCallback) {
    typedef void(NTAPI *PFN_LRU_CLEAN)(PVOID e);
    ((PFN_LRU_CLEAN)lru->CleanupCallback)(entry);
  }
}

void NTAPI WfpInsertEntryLru(
  PVOID list_mem,
  ULONG flags,
  PVOID entry_mem
)
{
  wfp_ensure_init();
  WFP_LRU_LIST_HDR *lru = (WFP_LRU_LIST_HDR *)list_mem;
  WFP_LRU_ENTRY_HDR *entry = (WFP_LRU_ENTRY_HDR *)entry_mem;
  if (!lru || !entry) {
    return;
  }

  WFP_LRU_ENTRY_HDR *evicted = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&lru->Lock, &irql);
  if (!lru->Uninitializing) {
    entry->List = lru;
    entry->Flags = flags;
    entry->Timestamp = KeQueryInterruptTime();
    entry->State = 1;
    InsertHeadList(&lru->Head, &entry->Link);
    lru->EntryCount++;

    if (lru->MaxEntries > 0 && lru->EntryCount > lru->MaxEntries) {
      PLIST_ENTRY tail = RemoveTailList(&lru->Head);
      evicted = CONTAINING_RECORD(tail, WFP_LRU_ENTRY_HDR, Link);
      evicted->State = 0;
      lru->EntryCount--;
    }
  }
  KeReleaseSpinLock(&lru->Lock, irql);

  if (evicted) {
    WfpProcessLruEntryCleanup(lru, evicted);
  }
}

BOOLEAN NTAPI WfpRemoveEntryLru(PVOID entry_mem)
{
  WFP_LRU_ENTRY_HDR *entry = (WFP_LRU_ENTRY_HDR *)entry_mem;
  if (!entry || !entry->List) {
    return FALSE;
  }

  WFP_LRU_LIST_HDR *lru = entry->List;
  BOOLEAN removed = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&lru->Lock, &irql);
  if (__atomic_exchange_n(&entry->State, 0, __ATOMIC_ACQ_REL) == 1) {
    RemoveEntryList(&entry->Link);
    if (lru->EntryCount > 0) {
      lru->EntryCount--;
    }
    removed = TRUE;
  }
  KeReleaseSpinLock(&lru->Lock, irql);
  return removed;
}

void NTAPI WfpLruEntryDeferredCleanupRoutine(PVOID deferred_list_head)
{
  PVOID cur = deferred_list_head;
  while (cur) {
    PVOID next = *(PVOID *)cur;
    WFP_LRU_ENTRY_HDR *entry = (WFP_LRU_ENTRY_HDR *)(
      (UCHAR *)cur - offsetof(WFP_LRU_ENTRY_HDR, DeferredNext)
    );
    if (entry->List && entry->List->CleanupCallback) {
      typedef void(NTAPI *PFN_LRU_CLEAN)(PVOID e);
      ((PFN_LRU_CLEAN)entry->List->CleanupCallback)(entry);
    }
    cur = next;
  }
}

void NTAPI WfpLruQueueLruCleanupWorkItemForContext(
  PVOID list_mem,
  ULONG max_age_ms
)
{
  wfp_ensure_init();
  WFP_LRU_LIST_HDR *lru = (WFP_LRU_LIST_HDR *)list_mem;
  if (!lru) {
    return;
  }

  ULONGLONG now = KeQueryInterruptTime();
  ULONGLONG timeout_100ns = (ULONGLONG)(
    max_age_ms ? max_age_ms : lru->TimeoutMs
  ) * 10000ull;

  LIST_ENTRY expired;
  InitializeListHead(&expired);

  KIRQL irql;
  KeAcquireSpinLock(&lru->Lock, &irql);
  PLIST_ENTRY e = lru->Head.Blink;
  while (e != &lru->Head) {
    PLIST_ENTRY prev = e->Blink;
    WFP_LRU_ENTRY_HDR *entry = CONTAINING_RECORD(
      e,
      WFP_LRU_ENTRY_HDR,
      Link
    );
    if (timeout_100ns == 0 || (now - entry->Timestamp) >= timeout_100ns) {
      RemoveEntryList(&entry->Link);
      entry->State = 0;
      if (lru->EntryCount > 0) {
        lru->EntryCount--;
      }
      InsertTailList(&expired, &entry->Link);
    }
    e = prev;
  }
  KeReleaseSpinLock(&lru->Lock, irql);

  while (!IsListEmpty(&expired)) {
    PLIST_ENTRY node = RemoveHeadList(&expired);
    WFP_LRU_ENTRY_HDR *entry = CONTAINING_RECORD(
      node,
      WFP_LRU_ENTRY_HDR,
      Link
    );
    WfpProcessLruEntryCleanup(lru, entry);
  }
}

void NTAPI WfpUninitializeLeastRecentlyUsedList(PVOID list_mem)
{
  WFP_LRU_LIST_HDR *lru = (WFP_LRU_LIST_HDR *)list_mem;
  if (!lru) {
    return;
  }

  LIST_ENTRY drained;
  InitializeListHead(&drained);

  KIRQL irql;
  KeAcquireSpinLock(&lru->Lock, &irql);
  lru->Uninitializing = TRUE;
  while (!IsListEmpty(&lru->Head)) {
    PLIST_ENTRY e = RemoveHeadList(&lru->Head);
    WFP_LRU_ENTRY_HDR *entry = CONTAINING_RECORD(
      e,
      WFP_LRU_ENTRY_HDR,
      Link
    );
    entry->State = 0;
    InsertTailList(&drained, &entry->Link);
  }
  lru->EntryCount = 0;
  KeReleaseSpinLock(&lru->Lock, irql);

  while (!IsListEmpty(&drained)) {
    PLIST_ENTRY e = RemoveHeadList(&drained);
    WFP_LRU_ENTRY_HDR *entry = CONTAINING_RECORD(
      e,
      WFP_LRU_ENTRY_HDR,
      Link
    );
    if (lru->CleanupCallback) {
      typedef void(NTAPI *PFN_LRU_CLEAN)(PVOID ent);
      ((PFN_LRU_CLEAN)lru->CleanupCallback)(entry);
    }
  }
}

void NTAPI WfpDecodedBufferFreeHelper(PVOID decoded_buffer)
{
  if (!decoded_buffer) {
    return;
  }
  WFP_DECODED_HEADER *hdr = (WFP_DECODED_HEADER *)(
    (UCHAR *)decoded_buffer - sizeof(WFP_DECODED_HEADER)
  );
  if (hdr->Magic == WFP_NBL_MAGIC) {
    ExFreePool(hdr);
  }
  else {
    ExFreePool(decoded_buffer);
  }
}

static NTSTATUS wfp_decode_helper_common(
  ULONG kind,
  const void *encoded_buf,
  ULONG encoded_len,
  PVOID *decoded_out
)
{
  wfp_ensure_init();
  if (!decoded_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *decoded_out = nullptr;
  if (!encoded_buf || encoded_len == 0) {
    return STATUS_INVALID_PARAMETER;
  }

  SIZE_T total = sizeof(WFP_DECODED_HEADER) + (SIZE_T)encoded_len;
  WFP_DECODED_HEADER *hdr = alloc_zero(total, WFP_DECODE_TAG);
  if (!hdr) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  hdr->Magic = WFP_NBL_MAGIC;
  hdr->Kind = kind;
  hdr->Length = encoded_len;
  memcpy(hdr->Payload, encoded_buf, encoded_len);
  *decoded_out = hdr->Payload;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WfpNrptTriggerDecodeHelper(
  const void *encoded_buf,
  ULONG encoded_len,
  PVOID *decoded_out
)
{
  return wfp_decode_helper_common(1, encoded_buf, encoded_len, decoded_out);
}

NTSTATUS NTAPI WfpSetConfigureParametersDecodeHelper(
  const void *encoded_buf,
  ULONG encoded_len,
  PVOID *decoded_out
)
{
  return wfp_decode_helper_common(2, encoded_buf, encoded_len, decoded_out);
}

NTSTATUS NTAPI WfpSetDisconnectDecodeHelper(
  const void *encoded_buf,
  ULONG encoded_len,
  PVOID *decoded_out
)
{
  return wfp_decode_helper_common(3, encoded_buf, encoded_len, decoded_out);
}

NTSTATUS NTAPI WfpSetVpnTriggerFilePathsDecodeHelper(
  const void *encoded_buf,
  ULONG encoded_len,
  PVOID *decoded_out
)
{
  return wfp_decode_helper_common(4, encoded_buf, encoded_len, decoded_out);
}

NTSTATUS NTAPI WfpSetVpnTriggerSecurityDescriptorDecodeHelper(
  const void *encoded_buf,
  ULONG encoded_len,
  PVOID *decoded_out
)
{
  return wfp_decode_helper_common(5, encoded_buf, encoded_len, decoded_out);
}

NTSTATUS NTAPI WfpSetVpnTriggerSidsDecodeHelper(
  const void *encoded_buf,
  ULONG encoded_len,
  PVOID *decoded_out
)
{
  return wfp_decode_helper_common(6, encoded_buf, encoded_len, decoded_out);
}

void NTAPI WfpCalloutDiagTraceConnectRedirectClassify(
  const void *classify_values,
  const void *connect_request,
  ULONG callout_id,
  ULONG status,
  const void *local_addr,
  const void *remote_addr
)
{
  (void)local_addr;
  (void)remote_addr;
  wfp_record_diag(
    1,
    0,
    callout_id,
    status,
    (ULONG64)(ULONG_PTR)classify_values,
    (ULONG64)(ULONG_PTR)connect_request
  );
}

void NTAPI WfpCalloutDiagTraceInjectionEpilogue(
  PVOID nbl,
  ULONG status
)
{
  wfp_record_diag(2, 0, 0, status, (ULONG64)(ULONG_PTR)nbl, 0);
}

void NTAPI WfpCalloutDiagTraceInjectionPrologue(
  PVOID nbl,
  ULONG callout_id,
  USHORT layer_id
)
{
  wfp_record_diag(
    3,
    layer_id,
    callout_id,
    STATUS_SUCCESS,
    (ULONG64)(ULONG_PTR)nbl,
    0
  );
}

void NTAPI WfpCalloutDiagTraceQueryConnectionRedirectState(
  PVOID handle,
  PVOID redirect_ctx,
  ULONG state
)
{
  wfp_record_diag(
    4,
    0,
    state,
    STATUS_SUCCESS,
    (ULONG64)(ULONG_PTR)handle,
    (ULONG64)(ULONG_PTR)redirect_ctx
  );
}

void NTAPI WfpCalloutDiagTraceQueryInjectionState(
  PVOID nbl,
  USHORT layer_id,
  ULONG state
)
{
  wfp_record_diag(
    5,
    layer_id,
    state,
    STATUS_SUCCESS,
    (ULONG64)(ULONG_PTR)nbl,
    0
  );
}

void NTAPI WfpCalloutDiagTraceRedirectedAuthConnect(
  const void *in_fixed,
  const void *in_meta,
  const void *redirect_records
)
{
  wfp_record_diag(
    6,
    0,
    0,
    STATUS_SUCCESS,
    (ULONG64)(ULONG_PTR)in_fixed,
    (ULONG64)(ULONG_PTR)in_meta + (ULONG64)(ULONG_PTR)redirect_records * 0
  );
}

void NTAPI WfpCalloutDiagTraceSetRedirectRecords(PVOID redirect_ctx)
{
  if (!redirect_ctx) {
    return;
  }
  wfp_record_diag(
    7,
    0,
    0,
    STATUS_SUCCESS,
    (ULONG64)(ULONG_PTR)redirect_ctx,
    0
  );
}

NTSTATUS NTAPI WfpStartStreamShim(void)
{
  wfp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  g_wfp.StreamShimRunning = TRUE;
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

void NTAPI WfpStopStreamShim(void)
{
  wfp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  g_wfp.StreamShimRunning = FALSE;
  KeReleaseSpinLock(&g_wfp.Lock, irql);
}

void NTAPI WfpStreamEndpointCleanupBegin(PVOID endpoint)
{
  wfp_ensure_init();
  if (endpoint) {
    wfp_record_diag(
      8,
      WFP_LAYER_STREAM_V4,
      0,
      STATUS_SUCCESS,
      (ULONG64)(ULONG_PTR)endpoint,
      0
    );
  }
}

BOOLEAN NTAPI WfpStreamIsFilterPresent(
  USHORT address_family,
  USHORT local_port,
  USHORT remote_port,
  const void *local_addr,
  const void *remote_addr,
  BOOLEAN inbound,
  ULONG64 *flow_context_out
)
{
  (void)local_port;
  (void)remote_port;
  (void)local_addr;
  (void)remote_addr;
  (void)inbound;
  wfp_ensure_init();
  if (flow_context_out) {
    *flow_context_out = 0;
  }
  USHORT layer_id = (address_family == 23)
    ? WFP_LAYER_STREAM_V6
    : WFP_LAYER_STREAM_V4;
  return (BOOLEAN)(!KfdIsLayerEmpty(layer_id));
}

NTSTATUS NTAPI WfpStreamInspectSend(
  PVOID stream_ctx,
  PVOID nbl_chain,
  PVOID meta_info,
  ULONG *action_out
)
{
  (void)meta_info;
  wfp_ensure_init();
  if (action_out) {
    *action_out = WFP_ACTION_PERMIT;
  }
  if (!stream_ctx) {
    return STATUS_INVALID_PARAMETER;
  }

  WFP_CLASSIFY_OUT0 out = {};
  wfp_classify_layer_core(
    WFP_LAYER_STREAM_V4,
    nullptr,
    meta_info,
    nbl_chain,
    nullptr,
    (ULONG64)(ULONG_PTR)stream_ctx,
    &out
  );
  if (action_out) {
    *action_out = out.ActionType;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WfpStreamInspectReceive(
  PVOID stream_ctx,
  BOOLEAN is_urgent,
  PVOID nbl_chain,
  ULONG *action_out
)
{
  (void)is_urgent;
  wfp_ensure_init();
  if (action_out) {
    *action_out = WFP_ACTION_PERMIT;
  }
  if (!stream_ctx) {
    return STATUS_INVALID_PARAMETER;
  }

  WFP_CLASSIFY_OUT0 out = {};
  wfp_classify_layer_core(
    WFP_LAYER_STREAM_V4,
    nullptr,
    nullptr,
    nbl_chain,
    nullptr,
    (ULONG64)(ULONG_PTR)stream_ctx,
    &out
  );
  if (action_out) {
    *action_out = out.ActionType;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WfpStreamInspectDisconnect(
  PVOID stream_ctx,
  PVOID disconnect_info,
  ULONG *action_out
)
{
  (void)disconnect_info;
  wfp_ensure_init();
  if (action_out) {
    *action_out = WFP_ACTION_PERMIT;
  }
  if (!stream_ctx) {
    return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WfpStreamInspectRemoteDisconnect(
  PVOID stream_ctx,
  BOOLEAN abortive,
  ULONG *action_out
)
{
  (void)abortive;
  wfp_ensure_init();
  if (action_out) {
    *action_out = WFP_ACTION_PERMIT;
  }
  if (!stream_ctx) {
    return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

PVOID NTAPI FeGetWfpGlobalPtr(void)
{
  wfp_ensure_init();
  return &g_wfp;
}

static WFP_CLASSIFY_HANDLE_OBJ *wfp_find_classify_handle_locked(
  ULONG64 handle_val
)
{
  ULONG b = wfp_chandle_bucket(handle_val);
  PLIST_ENTRY head = &g_wfp.ClassifyHandleBuckets[b];
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_CLASSIFY_HANDLE_OBJ *obj = CONTAINING_RECORD(
      e, WFP_CLASSIFY_HANDLE_OBJ, HashLink
    );
    if (obj->HandleValue == handle_val) {
      return obj;
    }
  }
  return nullptr;
}

static void wfp_deref_classify_handle(WFP_CLASSIFY_HANDLE_OBJ *obj)
{
  if (!obj) {
    return;
  }
  if (__atomic_fetch_sub(&obj->RefCount, 1, __ATOMIC_ACQ_REL) <= 1) {
    if (obj->WritableLayerData) {
      ExFreePool(obj->WritableLayerData);
    }
    ExFreePool(obj);
  }
}

NTSTATUS NTAPI FeAcquireClassifyHandle(
  PVOID classify_context,
  ULONG flags,
  ULONG64 *classify_handle_out
)
{
  wfp_ensure_init();
  if (!classify_handle_out) {
    return STATUS_FWP_NULL_POINTER;
  }
  *classify_handle_out = 0;

  WFP_CLASSIFY_HANDLE_OBJ *obj = alloc_zero(sizeof(*obj), WFP_HANDLE_TAG);
  if (!obj) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  obj->HandleValue = (ULONG64)__atomic_fetch_add(
    &g_wfp.NextClassifyHandle,
    1,
    __ATOMIC_RELAXED
  );
  obj->ClassifyContext = classify_context;
  obj->Flags = flags;
  obj->RefCount = 1;

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  InsertTailList(&g_wfp.ClassifyHandleList, &obj->Link);
  InsertTailList(
    &g_wfp.ClassifyHandleBuckets[wfp_chandle_bucket(obj->HandleValue)],
    &obj->HashLink
  );
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  *classify_handle_out = obj->HandleValue;
  return STATUS_SUCCESS;
}

void NTAPI FeReleaseClassifyHandle(ULONG64 classify_handle)
{
  wfp_ensure_init();
  if (classify_handle == 0) {
    return;
  }

  WFP_CLASSIFY_HANDLE_OBJ *obj = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  obj = wfp_find_classify_handle_locked(classify_handle);
  if (obj) {
    RemoveEntryList(&obj->Link);
    RemoveEntryList(&obj->HashLink);
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (obj) {
    wfp_deref_classify_handle(obj);
  }
}

NTSTATUS NTAPI FePendClassify(
  ULONG64 classify_handle,
  ULONG64 filter_id,
  ULONG flags,
  WFP_CLASSIFY_OUT0 *classify_out
)
{
  wfp_ensure_init();
  if (classify_handle == 0) {
    return STATUS_INVALID_HANDLE;
  }

  NTSTATUS status = STATUS_INVALID_HANDLE;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CLASSIFY_HANDLE_OBJ *obj = wfp_find_classify_handle_locked(
    classify_handle
  );
  if (obj) {
    if (obj->Pended) {
      status = STATUS_FWP_IN_USE;
    }
    else {
      obj->Pended = TRUE;
      obj->PendingFlags = flags;
      if (classify_out) {
        obj->ClassifyOut = *classify_out;
        obj->ClassifyOut.FilterId = filter_id;
        classify_out->ActionType = WFP_ACTION_BLOCK;
        classify_out->Rights &= ~WFP_RIGHT_ACTION_WRITE;
      }
      status = STATUS_SUCCESS;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return status;
}

void NTAPI FeCompleteClassify(
  ULONG64 classify_handle,
  ULONG flags,
  const WFP_CLASSIFY_OUT0 *classify_out
)
{
  wfp_ensure_init();
  if (classify_handle == 0) {
    return;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CLASSIFY_HANDLE_OBJ *obj = wfp_find_classify_handle_locked(
    classify_handle
  );
  if (obj) {
    obj->Pended = FALSE;
    obj->Completed = TRUE;
    obj->Flags |= flags;
    if (classify_out) {
      obj->ClassifyOut = *classify_out;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
}

NTSTATUS NTAPI FeAcquireWritableLayerDataPointer(
  ULONG64 classify_handle,
  ULONG64 filter_id,
  ULONG flags,
  PVOID *writable_layer_data_out,
  WFP_CLASSIFY_OUT0 *classify_out
)
{
  (void)filter_id;
  (void)classify_out;
  wfp_ensure_init();
  if (!writable_layer_data_out) {
    return STATUS_FWP_NULL_POINTER;
  }
  *writable_layer_data_out = nullptr;
  if (classify_handle == 0) {
    return STATUS_INVALID_HANDLE;
  }

  const SIZE_T layer_buf_size = 512;
  PVOID buf = alloc_zero(layer_buf_size, WFP_HANDLE_TAG);
  if (!buf) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  NTSTATUS status = STATUS_INVALID_HANDLE;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CLASSIFY_HANDLE_OBJ *obj = wfp_find_classify_handle_locked(
    classify_handle
  );
  if (obj) {
    if (obj->WritableAcquired) {
      status = STATUS_FWP_IN_USE;
    }
    else {
      if (obj->WritableLayerData) {
        ExFreePool(buf);
        buf = nullptr;
      }
      else {
        obj->WritableLayerData = buf;
        obj->WritableLayerDataSize = layer_buf_size;
        buf = nullptr;
      }
      obj->WritableAcquired = TRUE;
      obj->Flags |= flags;
      *writable_layer_data_out = obj->WritableLayerData;
      status = STATUS_SUCCESS;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (buf) {
    ExFreePool(buf);
  }
  return status;
}

void NTAPI FeApplyModifiedLayerData(
  ULONG64 classify_handle,
  PVOID modified_layer_data,
  ULONG flags
)
{
  wfp_ensure_init();
  if (classify_handle == 0) {
    return;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CLASSIFY_HANDLE_OBJ *obj = wfp_find_classify_handle_locked(
    classify_handle
  );
  if (obj) {
    if (modified_layer_data &&
        modified_layer_data != obj->WritableLayerData &&
        obj->WritableLayerData) {
      memcpy(
        obj->WritableLayerData,
        modified_layer_data,
        obj->WritableLayerDataSize
      );
    }
    obj->WritableAcquired = FALSE;
    obj->Modified = TRUE;
    obj->Flags |= flags;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
}

NTSTATUS NTAPI FeCopyIncomingValues(
  const WFP_INCOMING_VALUES0 *src_values,
  ULONG pool_tag,
  WFP_INCOMING_VALUES0 **dst_values_out
)
{
  wfp_ensure_init();
  if (!src_values || !dst_values_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *dst_values_out = nullptr;

  ULONG tag = pool_tag ? pool_tag : WFP_POOL_TAG;
  ULONG count = src_values->ValueCount;
  SIZE_T extra = 0;

  if (src_values->IncomingValue) {
    for (ULONG i = 0; i < count; i++) {
      const WFP_VALUE0 *v = &src_values->IncomingValue[i];
      if (v->Type == WFP_DATA_UINT64 || v->Type == WFP_DATA_INT64) {
        extra += 8;
      }
      else if (v->Type == WFP_DATA_BYTE_ARRAY16) {
        extra += 16;
      }
      else if (v->Type == WFP_DATA_BYTE_ARRAY6) {
        extra += 8;
      }
      else if (v->Type == WFP_DATA_BYTE_BLOB && v->u.ByteBlob) {
        extra += sizeof(WFP_BYTE_BLOB) + ((v->u.ByteBlob->Size + 7u) & ~7u);
      }
      else if (v->Type == WFP_DATA_UNICODE_STRING && v->u.UnicodeString) {
        extra += sizeof(UNICODE_STRING) +
          (((SIZE_T)v->u.UnicodeString->Length + 9u) & ~7u);
      }
    }
  }

  SIZE_T hdr_sz = (sizeof(WFP_INCOMING_VALUES0) + 7u) & ~7u;
  SIZE_T vals_sz = (SIZE_T)count * sizeof(WFP_VALUE0);
  SIZE_T total = hdr_sz + vals_sz + extra;

  UCHAR *mem = alloc_zero(total, tag);
  if (!mem) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  WFP_INCOMING_VALUES0 *dst = (WFP_INCOMING_VALUES0 *)mem;
  WFP_VALUE0 *dst_vals = (WFP_VALUE0 *)(mem + hdr_sz);
  UCHAR *cursor = mem + hdr_sz + vals_sz;

  dst->LayerId = src_values->LayerId;
  dst->ValueCount = src_values->ValueCount;
  dst->IncomingValue = count ? dst_vals : nullptr;

  if (src_values->IncomingValue && count > 0) {
    for (ULONG i = 0; i < count; i++) {
      const WFP_VALUE0 *sv = &src_values->IncomingValue[i];
      WFP_VALUE0 *dv = &dst_vals[i];
      *dv = *sv;

      if ((sv->Type == WFP_DATA_UINT64 || sv->Type == WFP_DATA_INT64) &&
          sv->u.Uint64) {
        memcpy(cursor, sv->u.Uint64, 8);
        dv->u.Uint64 = (ULONG64 *)cursor;
        cursor += 8;
      }
      else if (sv->Type == WFP_DATA_BYTE_ARRAY16 && sv->u.ByteArray16) {
        memcpy(cursor, sv->u.ByteArray16, 16);
        dv->u.ByteArray16 = cursor;
        cursor += 16;
      }
      else if (sv->Type == WFP_DATA_BYTE_ARRAY6 && sv->u.ByteArray6) {
        memcpy(cursor, sv->u.ByteArray6, 6);
        dv->u.ByteArray6 = cursor;
        cursor += 8;
      }
      else if (sv->Type == WFP_DATA_BYTE_BLOB && sv->u.ByteBlob) {
        WFP_BYTE_BLOB *db = (WFP_BYTE_BLOB *)cursor;
        cursor += sizeof(WFP_BYTE_BLOB);
        db->Size = sv->u.ByteBlob->Size;
        db->Data = db->Size ? cursor : nullptr;
        if (db->Size && sv->u.ByteBlob->Data) {
          memcpy(cursor, sv->u.ByteBlob->Data, db->Size);
        }
        cursor += (db->Size + 7u) & ~7u;
        dv->u.ByteBlob = db;
      }
      else if (sv->Type == WFP_DATA_UNICODE_STRING && sv->u.UnicodeString) {
        UNICODE_STRING *du = (UNICODE_STRING *)cursor;
        cursor += sizeof(UNICODE_STRING);
        USHORT bytes = sv->u.UnicodeString->Length;
        du->Length = bytes;
        du->MaximumLength = (USHORT)(bytes + sizeof(WCHAR));
        du->Buffer = (PWSTR)cursor;
        if (bytes && sv->u.UnicodeString->Buffer) {
          memcpy(cursor, sv->u.UnicodeString->Buffer, bytes);
        }
        cursor += ((SIZE_T)bytes + 9u) & ~7u;
        dv->u.UnicodeString = du;
      }
    }
  }

  *dst_values_out = dst;
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI FeQueryPreviousLocalRedirection(
  PVOID classify_context,
  PVOID redirect_handle
)
{
  if (!classify_context) {
    return FALSE;
  }
  const UCHAR *ctx = (const UCHAR *)classify_context;
  const UCHAR *node = *(const UCHAR *const *)(ctx + 0x30);
  ULONG guard = 0;

  while (node && guard < 64) {
    PVOID node_handle = *(PVOID const *)(node + 0x118);
    ULONG64 local_redir = *(const ULONG64 *)(node + 0x120);
    if (node_handle != redirect_handle && local_redir != 0) {
      return TRUE;
    }
    node = *(const UCHAR *const *)(node + 0x110);
    guard++;
  }
  return FALSE;
}

void NTAPI FeReleaseCalloutContextList(PVOID context_list)
{
  UCHAR *cur = (UCHAR *)context_list;
  ULONG guard = 0;
  while (cur && guard < 256) {
    UCHAR *next = *(UCHAR **)(cur + 0x50);
    WFP_CLASSIFY_HANDLE_OBJ *obj = (WFP_CLASSIFY_HANDLE_OBJ *)(cur - 0x38);
    wfp_deref_classify_handle(obj);
    cur = next;
    guard++;
  }
}

void NTAPI FeSetCalloutApplicableLayerId(
  ULONG callout_id,
  USHORT applicable_layer_id
)
{
  wfp_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_CALLOUT_ENTRY *c = wfp_find_callout_locked(callout_id);
  if (c) {
    c->ApplicableLayerId = applicable_layer_id;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);
}

static UCHAR *wfp_mdl_va(PMDL mdl)
{
  if (!mdl) {
    return nullptr;
  }
  if (mdl->MappedSystemVa) {
    return (UCHAR *)mdl->MappedSystemVa;
  }
  if (mdl->StartVa) {
    return (UCHAR *)mdl->StartVa + mdl->ByteOffset;
  }
  return nullptr;
}

void NTAPI FwppCopyStreamDataToBuffer(
  const WFP_STREAM_DATA0 *stream_data,
  PVOID buffer,
  SIZE_T bytes_to_copy,
  SIZE_T *bytes_copied
)
{
  if (bytes_copied) {
    *bytes_copied = 0;
  }
  if (!stream_data || !buffer || bytes_to_copy == 0) {
    return;
  }

  SIZE_T limit = stream_data->DataLength;
  if (bytes_to_copy < limit) {
    limit = bytes_to_copy;
  }

  UCHAR *dst = (UCHAR *)buffer;
  SIZE_T copied = 0;
  WFP_STREAM_NBL *nbl = (WFP_STREAM_NBL *)(
    stream_data->DataOffset.NetBufferList
      ? stream_data->DataOffset.NetBufferList
      : stream_data->NetBufferListChain
  );
  WFP_STREAM_NET_BUFFER *first_nb =
    (WFP_STREAM_NET_BUFFER *)stream_data->DataOffset.NetBuffer;
  PMDL first_mdl = stream_data->DataOffset.Mdl;
  ULONG first_mdl_off = stream_data->DataOffset.MdlOffset;
  BOOLEAN started = FALSE;

  while (nbl && copied < limit) {
    WFP_STREAM_NET_BUFFER *nb = (!started && first_nb)
      ? first_nb
      : nbl->FirstNetBuffer;

    while (nb && copied < limit) {
      PMDL mdl = (!started && first_mdl) ? first_mdl : nb->CurrentMdl;
      ULONG mdl_off = (!started && first_mdl)
        ? first_mdl_off
        : nb->CurrentMdlOffset;
      ULONG nb_rem = nb->DataLength;
      started = TRUE;

      while (mdl && nb_rem > 0 && copied < limit) {
        if (mdl_off < mdl->ByteCount) {
          ULONG avail = mdl->ByteCount - mdl_off;
          if (avail > nb_rem) {
            avail = nb_rem;
          }
          SIZE_T want = limit - copied;
          SIZE_T chunk = ((SIZE_T)avail < want) ? (SIZE_T)avail : want;
          UCHAR *va = wfp_mdl_va(mdl);
          if (va) {
            memcpy(dst + copied, va + mdl_off, chunk);
          }
          else {
            memset(dst + copied, 0, chunk);
          }
          copied += chunk;
          nb_rem -= (ULONG)chunk;
        }
        mdl = mdl->Next;
        mdl_off = 0;
      }
      nb = nb->Next;
    }
    nbl = nbl->Next;
  }

  if (bytes_copied) {
    *bytes_copied = copied;
  }
}

void NTAPI FwppAdvanceStreamDataPastOffset(
  WFP_STREAM_DATA0 *stream_data,
  SIZE_T bytes_to_advance
)
{
  if (!stream_data || bytes_to_advance == 0) {
    return;
  }

  SIZE_T step = bytes_to_advance;
  if (step > stream_data->DataLength) {
    step = stream_data->DataLength;
  }

  stream_data->DataLength -= step;
  stream_data->DataOffset.StreamDataOffset += step;

  PMDL mdl = stream_data->DataOffset.Mdl;
  ULONG off = stream_data->DataOffset.MdlOffset;
  SIZE_T rem = step;

  while (mdl && rem > 0) {
    ULONG avail = (off < mdl->ByteCount) ? (mdl->ByteCount - off) : 0;
    if (rem < avail) {
      off += (ULONG)rem;
      rem = 0;
      break;
    }
    rem -= avail;
    mdl = mdl->Next;
    off = 0;
  }

  stream_data->DataOffset.Mdl = mdl;
  stream_data->DataOffset.MdlOffset = off;
}

void NTAPI FwppTruncateStreamDataAfterOffset(
  WFP_STREAM_DATA0 *stream_data,
  SIZE_T new_length,
  PVOID reserved0,
  ULONG flags
)
{
  (void)reserved0;
  (void)flags;
  if (!stream_data) {
    return;
  }
  if (new_length < stream_data->DataLength) {
    stream_data->DataLength = new_length;
  }
}

void NTAPI FwppDiscardClonedStreamData(
  PVOID nbl_chain,
  ULONG flags
)
{
  (void)flags;
  if (!nbl_chain) {
    return;
  }
  wfp_record_diag(
    9,
    WFP_LAYER_STREAM_V4,
    flags,
    STATUS_SUCCESS,
    (ULONG64)(ULONG_PTR)nbl_chain,
    0
  );
}

NTSTATUS NTAPI FwppStreamInject(
  PVOID injection_handle,
  ULONG64 flow_id,
  ULONG callout_id,
  USHORT layer_id,
  ULONG stream_flags,
  PVOID nbl_chain,
  SIZE_T data_length,
  PVOID completion_fn,
  PVOID completion_context
)
{
  (void)callout_id;
  wfp_ensure_init();
  if (!injection_handle) {
    return STATUS_INVALID_PARAMETER;
  }

  wfp_record_diag(
    10,
    layer_id,
    stream_flags,
    STATUS_SUCCESS,
    flow_id,
    (ULONG64)data_length
  );

  if (completion_fn) {
    typedef void(NTAPI *PFN_STREAM_INJECT_COMP)(
      PVOID context,
      PVOID nbl,
      BOOLEAN dispatch_level
    );
    PFN_STREAM_INJECT_COMP cb = (PFN_STREAM_INJECT_COMP)completion_fn;
    cb(completion_context, nbl_chain, FALSE);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FwppStreamContinue(
  ULONG64 flow_id,
  ULONG callout_id,
  USHORT layer_id,
  ULONG stream_flags
)
{
  wfp_ensure_init();
  if (flow_id == 0) {
    return STATUS_INVALID_PARAMETER;
  }
  wfp_record_diag(
    11,
    layer_id,
    stream_flags,
    STATUS_SUCCESS,
    flow_id,
    (ULONG64)callout_id
  );
  return STATUS_SUCCESS;
}

void NTAPI FwppStreamDeleteDpcQueue(PVOID stream_ctx)
{
  if (!stream_ctx) {
    return;
  }
  PVOID *queue_slot = (PVOID *)((UCHAR *)stream_ctx + 0x20);
  if (*queue_slot) {
    ExFreePool(*queue_slot);
    *queue_slot = nullptr;
  }
}

void NTAPI FwppLogVpnEvent(const void *vpn_event)
{
  wfp_ensure_init();
  __atomic_fetch_add(&g_wfp.VpnEventCount, 1, __ATOMIC_RELAXED);
  wfp_record_event(
    3,
    0,
    0,
    STATUS_SUCCESS,
    (ULONG64)(ULONG_PTR)vpn_event,
    0
  );
}

NTSTATUS NTAPI IoctlEnableAuditMode(const void *in_buf, ULONG in_len)
{
  wfp_ensure_init();
  if (!in_buf || in_len != sizeof(ULONG)) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG flags = *(const ULONG *)in_buf;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  g_wfp.AuditModeFlags = flags;
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

static void wfp_insert_filter_sorted_locked(
  WFP_LAYER_STATE *layer,
  WFP_FILTER_CONTEXT *filter
)
{
  PLIST_ENTRY head = &layer->FilterList;
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_FILTER_CONTEXT *cur = CONTAINING_RECORD(
      e,
      WFP_FILTER_CONTEXT,
      Link
    );
    if (filter->Weight > cur->Weight) {
      InsertTailList(e, &filter->Link);
      return;
    }
  }
  InsertTailList(head, &filter->Link);
}

NTSTATUS NTAPI IoctlKfdBatchUpdate(
  const void *in_buf,
  ULONG in_len,
  ULONG_PTR *info_out
)
{
  wfp_ensure_init();
  if (info_out) {
    *info_out = 0;
  }
  if (!in_buf || in_len == 0) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  if (!g_wfp.TransactionActive) {
    g_wfp.TransactionActive = TRUE;
    g_wfp.TransactionId++;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  ULONG op_count = in_len / sizeof(WFP_BATCH_OP);
  const WFP_BATCH_OP *ops = (const WFP_BATCH_OP *)in_buf;

  for (ULONG i = 0; i < op_count; i++) {
    const WFP_BATCH_OP *op = &ops[i];
    if (op->LayerId >= g_wfp.LayerCount) {
      continue;
    }

    if (op->OpType == 1) {
      WFP_FILTER_CONTEXT *f = alloc_zero(sizeof(*f), WFP_LAYER_TAG);
      if (!f) {
        return STATUS_INSUFFICIENT_RESOURCES;
      }
      f->RefCount = 1;
      f->FilterId = op->FilterId
        ? op->FilterId
        : (ULONG64)__atomic_fetch_add(
            &g_wfp.NextFilterId,
            1,
            __ATOMIC_RELAXED
          );
      f->Weight = op->Weight;
      f->LayerId = op->LayerId;
      f->ActionType = op->ActionType ? op->ActionType : WFP_ACTION_PERMIT;
      f->CalloutId = op->CalloutId;
      f->Flags = op->Flags;
      f->Active = TRUE;

      KeAcquireSpinLock(&g_wfp.Lock, &irql);
      InsertTailList(&g_wfp.Layers[op->LayerId].StagedAddList, &f->Link);
      KeReleaseSpinLock(&g_wfp.Lock, irql);
    }
    else if (op->OpType == 2) {
      KeAcquireSpinLock(&g_wfp.Lock, &irql);
      WFP_FILTER_CONTEXT *f = wfp_find_filter_locked(op->LayerId, op->FilterId);
      if (f) {
        f->StagedDelete = TRUE;
      }
      KeReleaseSpinLock(&g_wfp.Lock, irql);
    }
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoctlKfdCommitTransaction(
  const void *in_buf,
  ULONG in_len,
  ULONG_PTR *info_out
)
{
  (void)in_buf;
  (void)in_len;
  wfp_ensure_init();
  if (info_out) {
    *info_out = 0;
  }

  LIST_ENTRY to_release;
  InitializeListHead(&to_release);
  BOOLEAN changed[WFP_MAX_LAYERS];
  memset(changed, 0, sizeof(changed));

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  for (USHORT l = 0; l < g_wfp.LayerCount; l++) {
    WFP_LAYER_STATE *layer = &g_wfp.Layers[l];
    BOOLEAN layer_dirty = FALSE;

    PLIST_ENTRY e = layer->FilterList.Flink;
    while (e != &layer->FilterList) {
      PLIST_ENTRY next = e->Flink;
      WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(
        e,
        WFP_FILTER_CONTEXT,
        Link
      );
      if (f->StagedDelete) {
        RemoveEntryList(&f->Link);
        wfp_hash_remove_filter_locked(f);
        if (layer->FilterCount > 0) {
          layer->FilterCount--;
        }
        if (f->Active && layer->ActiveFilterCount > 0) {
          __atomic_fetch_sub(&layer->ActiveFilterCount, 1, __ATOMIC_RELEASE);
        }
        InsertTailList(&to_release, &f->Link);
        layer_dirty = TRUE;
      }
      e = next;
    }

    while (!IsListEmpty(&layer->StagedAddList)) {
      PLIST_ENTRY ae = RemoveHeadList(&layer->StagedAddList);
      WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(
        ae,
        WFP_FILTER_CONTEXT,
        Link
      );
      wfp_insert_filter_sorted_locked(layer, f);
      wfp_hash_insert_filter_locked(f);
      layer->FilterCount++;
      if (f->Active) {
        __atomic_fetch_add(&layer->ActiveFilterCount, 1, __ATOMIC_RELEASE);
      }
      layer_dirty = TRUE;
    }

    if (layer_dirty) {
      __atomic_fetch_add(&layer->CacheEpoch, 1, __ATOMIC_RELEASE);
      wfp_clear_layer_cache_locked(layer);
      changed[l] = TRUE;
    }
  }

  g_wfp.TransactionActive = FALSE;
  __atomic_fetch_add(&g_wfp.OffloadEpoch, 1, __ATOMIC_RELEASE);
  wfp_recompute_layer_flags_locked();
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  while (!IsListEmpty(&to_release)) {
    PLIST_ENTRY e = RemoveHeadList(&to_release);
    WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(e, WFP_FILTER_CONTEXT, Link);
    KfdReleaseFilterContext(f);
  }

  for (USHORT l = 0; l < g_wfp.LayerCount; l++) {
    if (changed[l]) {
      wfp_fire_layer_event(2, l);
    }
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoctlKfdAbortTransaction(
  const void *in_buf,
  ULONG in_len,
  ULONG_PTR *info_out
)
{
  (void)in_buf;
  (void)in_len;
  wfp_ensure_init();
  if (info_out) {
    *info_out = 0;
  }

  LIST_ENTRY to_free;
  InitializeListHead(&to_free);

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  g_wfp.AbortedTxnCount++;
  g_wfp.TransactionActive = FALSE;

  for (USHORT l = 0; l < g_wfp.LayerCount; l++) {
    WFP_LAYER_STATE *layer = &g_wfp.Layers[l];
    while (!IsListEmpty(&layer->StagedAddList)) {
      PLIST_ENTRY e = RemoveHeadList(&layer->StagedAddList);
      InsertTailList(&to_free, e);
    }
    PLIST_ENTRY head = &layer->FilterList;
    for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
      WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(
        e,
        WFP_FILTER_CONTEXT,
        Link
      );
      f->StagedDelete = FALSE;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  while (!IsListEmpty(&to_free)) {
    PLIST_ENTRY e = RemoveHeadList(&to_free);
    WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(e, WFP_FILTER_CONTEXT, Link);
    KfdReleaseFilterContext(f);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoctlKfdAddIndex(
  const void *in_buf,
  ULONG in_len,
  ULONG_PTR *info_out
)
{
  wfp_ensure_init();
  if (!in_buf || in_len < sizeof(USHORT) || !info_out) {
    return STATUS_INVALID_PARAMETER;
  }

  USHORT layer_id = *(const USHORT *)in_buf;
  if (layer_id >= g_wfp.LayerCount) {
    return STATUS_FWP_LAYER_NOT_FOUND;
  }

  WFP_LAYER_INDEX_NODE *idx = alloc_zero(sizeof(*idx), WFP_LAYER_TAG);
  if (!idx) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  if (in_len >= 8) {
    idx->FieldIndex = ((const USHORT *)in_buf)[1];
    idx->IndexType = ((const ULONG *)in_buf)[1];
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_LAYER_STATE *layer = &g_wfp.Layers[layer_id];
  idx->IndexId = layer->NextIndexId++;
  InsertTailList(&layer->IndexList, &idx->Link);
  layer->IndexCount++;
  if (idx->IndexType < WFP_MAX_INDEX_TYPES) {
    g_wfp.IndexTypeCounts[idx->IndexType]++;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  *info_out = sizeof(ULONG);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoctlKfdDeleteIndex(
  const void *in_buf,
  ULONG in_len,
  ULONG_PTR *info_out
)
{
  wfp_ensure_init();
  if (info_out) {
    *info_out = 0;
  }
  if (!in_buf || in_len < 8) {
    return STATUS_INVALID_PARAMETER;
  }

  USHORT layer_id = *(const USHORT *)in_buf;
  ULONG index_id = *(const ULONG *)((const UCHAR *)in_buf + 4);
  if (layer_id >= g_wfp.LayerCount) {
    return STATUS_FWP_LAYER_NOT_FOUND;
  }

  WFP_LAYER_INDEX_NODE *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_LAYER_STATE *layer = &g_wfp.Layers[layer_id];
  PLIST_ENTRY head = &layer->IndexList;
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_LAYER_INDEX_NODE *cur = CONTAINING_RECORD(
      e,
      WFP_LAYER_INDEX_NODE,
      Link
    );
    if (cur->IndexId == index_id) {
      RemoveEntryList(&cur->Link);
      if (layer->IndexCount > 0) {
        layer->IndexCount--;
      }
      if (cur->IndexType < WFP_MAX_INDEX_TYPES &&
          g_wfp.IndexTypeCounts[cur->IndexType] > 0) {
        g_wfp.IndexTypeCounts[cur->IndexType]--;
      }
      found = cur;
      break;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (!found) {
    return STATUS_NOT_FOUND;
  }
  ExFreePool(found);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoctlKfdAddCache(
  const void *in_buf,
  ULONG in_len,
  ULONG_PTR *info_out
)
{
  wfp_ensure_init();
  if (info_out) {
    *info_out = 0;
  }
  if (!in_buf || in_len < sizeof(USHORT)) {
    return STATUS_INVALID_PARAMETER;
  }

  USHORT layer_id = *(const USHORT *)in_buf;
  if (layer_id >= g_wfp.LayerCount) {
    return STATUS_FWP_LAYER_NOT_FOUND;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_LAYER_STATE *layer = &g_wfp.Layers[layer_id];
  layer->CacheEnabled = TRUE;
  layer->CacheEpoch++;
  wfp_clear_layer_cache_locked(layer);
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoctlKfdDeleteCache(
  const void *in_buf,
  ULONG in_len,
  ULONG_PTR *info_out
)
{
  (void)in_len;
  wfp_ensure_init();
  if (info_out) {
    *info_out = 0;
  }
  if (!in_buf) {
    return STATUS_INVALID_PARAMETER;
  }

  USHORT layer_id = *(const USHORT *)in_buf;
  if (layer_id >= g_wfp.LayerCount) {
    return STATUS_FWP_LAYER_NOT_FOUND;
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  WFP_LAYER_STATE *layer = &g_wfp.Layers[layer_id];
  layer->CacheEnabled = FALSE;
  layer->CacheEpoch++;
  wfp_clear_layer_cache_locked(layer);
  KeReleaseSpinLock(&g_wfp.Lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoctlKfdQueryLayerStatistics(
  PVOID out_buf,
  ULONG out_len,
  ULONG_PTR *info_out
)
{
  wfp_ensure_init();
  if (info_out) {
    *info_out = 0;
  }

  ULONG needed = (ULONG)g_wfp.LayerCount * sizeof(WFP_LAYER_STATS_OUT);
  if (!out_buf || out_len < needed) {
    return STATUS_BUFFER_TOO_SMALL;
  }

  WFP_LAYER_STATS_OUT *dst = (WFP_LAYER_STATS_OUT *)out_buf;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  for (USHORT l = 0; l < g_wfp.LayerCount; l++) {
    WFP_LAYER_STATE *layer = &g_wfp.Layers[l];
    dst[l].LayerId = layer->LayerId;
    dst[l].Reserved = 0;
    dst[l].FilterCount = layer->FilterCount;
    dst[l].ActiveFilterCount = layer->ActiveFilterCount;
    dst[l].CacheEpoch = layer->CacheEpoch;
    dst[l].IndexCount = layer->IndexCount;
    dst[l].ClassifyCount = layer->ClassifyCount;
    dst[l].CacheHitCount = layer->CacheHitCount;
    dst[l].PermitCount = layer->PermitCount;
    dst[l].BlockCount = layer->BlockCount;
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (info_out) {
    *info_out = needed;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoctlKfdResetState(
  const void *in_buf,
  ULONG in_len,
  ULONG_PTR *info_out
)
{
  (void)in_buf;
  (void)in_len;
  wfp_ensure_init();
  if (info_out) {
    *info_out = 0;
  }

  LIST_ENTRY filters_to_free;
  LIST_ENTRY indexes_to_free;
  InitializeListHead(&filters_to_free);
  InitializeListHead(&indexes_to_free);

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  __atomic_store_n(&g_wfp.EngineState, 2, __ATOMIC_RELEASE);
  g_wfp.TransactionActive = FALSE;

  for (USHORT l = 0; l < g_wfp.LayerCount; l++) {
    WFP_LAYER_STATE *layer = &g_wfp.Layers[l];
    while (!IsListEmpty(&layer->StagedAddList)) {
      PLIST_ENTRY e = RemoveHeadList(&layer->StagedAddList);
      InsertTailList(&filters_to_free, e);
    }
    while (!IsListEmpty(&layer->FilterList)) {
      PLIST_ENTRY e = RemoveHeadList(&layer->FilterList);
      WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(e, WFP_FILTER_CONTEXT, Link);
      wfp_hash_remove_filter_locked(f);
      InsertTailList(&filters_to_free, e);
    }
    while (!IsListEmpty(&layer->IndexList)) {
      PLIST_ENTRY e = RemoveHeadList(&layer->IndexList);
      InsertTailList(&indexes_to_free, e);
    }
    wfp_clear_layer_cache_locked(layer);
    layer->FilterCount = 0;
    __atomic_store_n(&layer->ActiveFilterCount, 0, __ATOMIC_RELEASE);
    layer->IndexCount = 0;
    layer->CacheEnabled = FALSE;
    __atomic_fetch_add(&layer->CacheEpoch, 1, __ATOMIC_RELEASE);
  }

  for (ULONG i = 1; i < WFP_MAX_INDEX_TYPES; i++) {
    g_wfp.IndexTypeCounts[i] = 0;
  }
  __atomic_fetch_add(&g_wfp.OffloadEpoch, 1, __ATOMIC_RELEASE);
  __atomic_store_n(&g_wfp.EngineState, 1, __ATOMIC_RELEASE);
  wfp_recompute_layer_flags_locked();
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  while (!IsListEmpty(&filters_to_free)) {
    PLIST_ENTRY e = RemoveHeadList(&filters_to_free);
    WFP_FILTER_CONTEXT *f = CONTAINING_RECORD(e, WFP_FILTER_CONTEXT, Link);
    KfdReleaseFilterContext(f);
  }
  while (!IsListEmpty(&indexes_to_free)) {
    PLIST_ENTRY e = RemoveHeadList(&indexes_to_free);
    WFP_LAYER_INDEX_NODE *idx = CONTAINING_RECORD(
      e,
      WFP_LAYER_INDEX_NODE,
      Link
    );
    ExFreePool(idx);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI IoctlKfdSetBfeEngineSd(
  ULONG ioctl_code,
  const void *sd_buf,
  ULONG sd_len
)
{
  wfp_ensure_init();
  KIRQL irql;

  if (ioctl_code == WFP_IOCTL_SET_BFE_SD_ALLOC) {
    if (sd_len == 0) {
      return STATUS_INVALID_PARAMETER;
    }
    PVOID mem = alloc_zero(sd_len, WFP_SD_TAG);
    if (!mem) {
      return STATUS_INSUFFICIENT_RESOURCES;
    }

    PVOID old_pending = nullptr;
    KeAcquireSpinLock(&g_wfp.Lock, &irql);
    old_pending = g_wfp.PendingBfeEngineSd;
    g_wfp.PendingBfeEngineSd = mem;
    g_wfp.PendingBfeEngineSdLen = sd_len;
    KeReleaseSpinLock(&g_wfp.Lock, irql);

    if (old_pending) {
      ExFreePool(old_pending);
    }
    return STATUS_SUCCESS;
  }

  if (ioctl_code == WFP_IOCTL_SET_BFE_SD_ABORT) {
    PVOID old_pending = nullptr;
    KeAcquireSpinLock(&g_wfp.Lock, &irql);
    old_pending = g_wfp.PendingBfeEngineSd;
    g_wfp.PendingBfeEngineSd = nullptr;
    g_wfp.PendingBfeEngineSdLen = 0;
    KeReleaseSpinLock(&g_wfp.Lock, irql);

    if (old_pending) {
      ExFreePool(old_pending);
    }
    return STATUS_SUCCESS;
  }

  if (!sd_buf || sd_len == 0) {
    return STATUS_INVALID_PARAMETER;
  }

  PVOID copy = alloc_zero(sd_len, WFP_SD_TAG);
  if (!copy) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  memcpy(copy, sd_buf, sd_len);

  PVOID old_active = nullptr;
  PVOID old_pending = nullptr;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  old_active = g_wfp.BfeEngineSd;
  old_pending = g_wfp.PendingBfeEngineSd;
  g_wfp.BfeEngineSd = copy;
  g_wfp.BfeEngineSdLen = sd_len;
  g_wfp.PendingBfeEngineSd = nullptr;
  g_wfp.PendingBfeEngineSdLen = 0;
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (old_active) {
    ExFreePool(old_active);
  }
  if (old_pending) {
    ExFreePool(old_pending);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FwpmEventProviderCreate0(
  ULONG provider_type,
  HANDLE *provider_handle_out
)
{
  wfp_ensure_init();
  if (provider_type >= 11) {
    return STATUS_FWP_INVALID_PARAMETER;
  }
  if (!provider_handle_out) {
    return STATUS_FWP_NULL_POINTER;
  }
  *provider_handle_out = nullptr;

  WFP_EVENT_PROVIDER *prov = alloc_zero(sizeof(*prov), WFP_EVENT_TAG);
  if (!prov) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  prov->ProviderType = provider_type;
  prov->EnabledMask = 0xFFFFFFFFu;
  prov->Active = TRUE;

  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  InsertTailList(&g_wfp.EventProviderList, &prov->Link);
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  *provider_handle_out = (HANDLE)prov;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FwpmEventProviderDestroy0(HANDLE provider_handle)
{
  wfp_ensure_init();
  if (!provider_handle) {
    return STATUS_SUCCESS;
  }

  WFP_EVENT_PROVIDER *found = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&g_wfp.Lock, &irql);
  PLIST_ENTRY head = &g_wfp.EventProviderList;
  for (PLIST_ENTRY e = head->Flink; e != head; e = e->Flink) {
    WFP_EVENT_PROVIDER *cur = CONTAINING_RECORD(
      e,
      WFP_EVENT_PROVIDER,
      Link
    );
    if ((HANDLE)cur == provider_handle) {
      RemoveEntryList(&cur->Link);
      cur->Active = FALSE;
      found = cur;
      break;
    }
  }
  KeReleaseSpinLock(&g_wfp.Lock, irql);

  if (found) {
    ExFreePool(found);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI FwpmEventProviderFireNetEvent0(
  HANDLE provider_handle,
  ULONG event_type,
  const void *event_data,
  BOOLEAN is_audit
)
{
  wfp_ensure_init();
  if (!provider_handle) {
    return STATUS_FWP_NULL_POINTER;
  }

  WFP_EVENT_PROVIDER *prov = (WFP_EVENT_PROVIDER *)provider_handle;
  __atomic_fetch_add(&prov->EventCount, 1, __ATOMIC_RELAXED);
  wfp_record_event(
    4,
    (USHORT)prov->ProviderType,
    event_type | (is_audit ? 0x80000000u : 0u),
    STATUS_SUCCESS,
    (ULONG64)(ULONG_PTR)event_data,
    prov->EventCount
  );
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI FwpmEventProviderIsNetEventTypeEnabled0(
  HANDLE provider_handle,
  ULONG event_type,
  BOOLEAN is_audit
)
{
  wfp_ensure_init();
  if (!provider_handle) {
    return FALSE;
  }
  WFP_EVENT_PROVIDER *prov = (WFP_EVENT_PROVIDER *)provider_handle;
  if (!prov->Active) {
    return FALSE;
  }
  if (is_audit && (g_wfp.AuditModeFlags & 0x1u) == 0) {
    return FALSE;
  }
  if (event_type < 32) {
    return (BOOLEAN)((prov->EnabledMask & (1u << event_type)) != 0);
  }
  return TRUE;
}
