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
