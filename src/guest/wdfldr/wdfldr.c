#include <mime/ddk.h>
#include "rtl.h"

#define WDF_TAG 'dfWM'

typedef void (*WDF_FUNC)(void);

typedef struct _WDF_VERSION {
    ULONG Major;
    ULONG Minor;
    ULONG Build;
} WDF_VERSION;

typedef struct _WDF_BIND_INFO {
    ULONG Size;
    PWCHAR Component;
    WDF_VERSION Version;
    ULONG FuncCount;
    WDF_FUNC *FuncTable;
    PVOID Module;
} WDF_BIND_INFO, *PWDF_BIND_INFO;

typedef struct _WDF_DRIVER_GLOBALS {
    PVOID Driver;
    ULONG DriverFlags;
    ULONG DriverTag;
    CHAR DriverName[32];
    BOOLEAN DisplaceDriverUnload;
} WDF_DRIVER_GLOBALS, *PWDF_DRIVER_GLOBALS;

typedef NTSTATUS(NTAPI *PFN_WDF_LIB_COMMISSION)(void);
typedef NTSTATUS(NTAPI *PFN_WDF_LIB_DECOMMISSION)(void);
typedef NTSTATUS(NTAPI *PFN_WDF_LIB_REGISTER)(PVOID info, PVOID *ctx);
typedef NTSTATUS(NTAPI *PFN_WDF_LIB_UNREGISTER)(PVOID info, PVOID ctx);

typedef struct _WDF_LIBRARY_INFO {
  ULONG Size;
  PFN_WDF_LIB_COMMISSION LibraryCommission;
  PFN_WDF_LIB_DECOMMISSION LibraryDecommission;
  PFN_WDF_LIB_REGISTER LibraryRegisterClient;
  PFN_WDF_LIB_UNREGISTER LibraryUnregisterClient;
  WDF_VERSION Version;
} WDF_LIBRARY_INFO, *PWDF_LIBRARY_INFO;

typedef struct _WDF_CLASS_LIBRARY_INFO {
  ULONG Size;
  WDF_VERSION Version;
  PVOID FunctionTable;
  ULONG FunctionTableCount;
  PVOID ClassLibraryInitialize;
  PVOID ClassLibraryDeinitialize;
  PVOID ClassLibraryBindClient;
  PVOID ClassLibraryUnbindClient;
} WDF_CLASS_LIBRARY_INFO, *PWDF_CLASS_LIBRARY_INFO;

typedef struct _WDF_INTERFACE_HEADER {
  const GUID *InterfaceType;
  ULONG InterfaceSize;
  PVOID Interface;
  PVOID InterfaceContext;
} WDF_INTERFACE_HEADER, *PWDF_INTERFACE_HEADER;

typedef struct WDF_LIB_ENTRY {
  LIST_ENTRY Links;
  PVOID Info;
  BOOLEAN IsClass;
} WDF_LIB_ENTRY;

static LIST_ENTRY g_libraries = {&g_libraries, &g_libraries};
static FAST_MUTEX g_wdf_lock;
static BOOLEAN g_wdf_lock_init;

static void ensure_wdf_lock(void)
{
  if (!g_wdf_lock_init) {
    ExInitializeFastMutex(&g_wdf_lock);
    g_wdf_lock_init = TRUE;
  }
}

static NTSTATUS NTAPI wdf_stub(void)
{
    return STATUS_NOT_IMPLEMENTED;
}

static WDF_FUNC g_stub_table[512];
static BOOLEAN g_stub_ready;

static void init_stubs(void)
{
    if (g_stub_ready)
        return;
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_stub_table); i++)
        g_stub_table[i] = (WDF_FUNC)wdf_stub;
    g_stub_ready = TRUE;
}

NTSTATUS NTAPI WdfVersionBind(PDRIVER_OBJECT driver_object, PUNICODE_STRING registry_path, PWDF_BIND_INFO info,
                              PWDF_DRIVER_GLOBALS *globals)
{
    if (!info || !globals || !info->FuncTable)
        return STATUS_INVALID_PARAMETER;
    init_stubs();
    PWDF_DRIVER_GLOBALS g = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*g), WDF_TAG);
    if (!g)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(g, 0, sizeof(*g));
    g->Driver = driver_object;
    g->DriverTag = WDF_TAG;
    if (info->Version.Major == 1 && info->Version.Minor < 15) {
        for (ULONG i = 0; i < info->FuncCount; i++)
            info->FuncTable[i] = (WDF_FUNC)wdf_stub;
    } else {
        *(WDF_FUNC **)info->FuncTable = g_stub_table;
    }
    *globals = g;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WdfVersionUnbind(PUNICODE_STRING registry_path, PWDF_BIND_INFO info, PWDF_DRIVER_GLOBALS globals)
{
    if (globals)
        ExFreePool(globals);
    return STATUS_SUCCESS;
}

typedef struct _WDF_CLASS_BIND_INFO {
  ULONG Size;
  PWCHAR ClassName;
  WDF_VERSION Version;
  PVOID FunctionTable;
  ULONG FunctionTableCount;
  PVOID ClassBindInfo;
  PVOID ClientBindClass;
  PVOID EventCallbacks;
} WDF_CLASS_BIND_INFO, *PWDF_CLASS_BIND_INFO;

typedef NTSTATUS(NTAPI *PFN_WDF_CLASS_BIND_CLIENT)(
  PWDF_CLASS_BIND_INFO class_bind_info,
  PWDF_DRIVER_GLOBALS *globals
);

typedef void(NTAPI *PFN_WDF_CLASS_UNBIND_CLIENT)(
  PWDF_CLASS_BIND_INFO class_bind_info,
  PWDF_DRIVER_GLOBALS *globals
);

NTSTATUS NTAPI WdfVersionBindClass(
  PWDF_BIND_INFO info,
  PWDF_DRIVER_GLOBALS *globals,
  PVOID class_info
)
{
  if (!info || !globals || !class_info) {
    return STATUS_INVALID_PARAMETER;
  }

  PWDF_CLASS_BIND_INFO bind = (PWDF_CLASS_BIND_INFO)class_info;
  if (bind->Size < offsetof(WDF_CLASS_BIND_INFO, ClassBindInfo)) {
    return STATUS_INVALID_PARAMETER;
  }

  ensure_wdf_lock();
  init_stubs();

  PWDF_CLASS_LIBRARY_INFO matched = nullptr;
  ExAcquireFastMutex(&g_wdf_lock);
  for (
    PLIST_ENTRY e = g_libraries.Flink;
    e != &g_libraries;
    e = e->Flink
  ) {
    WDF_LIB_ENTRY *entry = CONTAINING_RECORD(e, WDF_LIB_ENTRY, Links);
    if (!entry->IsClass || !entry->Info) {
      continue;
    }
    PWDF_CLASS_LIBRARY_INFO cli = (PWDF_CLASS_LIBRARY_INFO)entry->Info;
    if (
      cli->Version.Major == bind->Version.Major &&
      cli->Version.Minor >= bind->Version.Minor
    ) {
      matched = cli;
      break;
    }
  }
  ExReleaseFastMutex(&g_wdf_lock);

  if (matched) {
    if (matched->ClassLibraryBindClient) {
      PFN_WDF_CLASS_BIND_CLIENT fn =
        (PFN_WDF_CLASS_BIND_CLIENT)matched->ClassLibraryBindClient;
      NTSTATUS st = fn(bind, globals);
      if (!NT_SUCCESS(st)) {
        return st;
      }
    }
    if (bind->FunctionTable && matched->FunctionTable) {
      *(PVOID *)bind->FunctionTable = matched->FunctionTable;
    }
    return STATUS_SUCCESS;
  }

  if (bind->FunctionTable) {
    *(WDF_FUNC **)bind->FunctionTable = g_stub_table;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WdfVersionUnbindClass(
  PWDF_BIND_INFO info,
  PWDF_DRIVER_GLOBALS *globals,
  PVOID class_info
)
{
  if (!info || !globals || !class_info) {
    return STATUS_INVALID_PARAMETER;
  }

  PWDF_CLASS_BIND_INFO bind = (PWDF_CLASS_BIND_INFO)class_info;
  ensure_wdf_lock();

  PWDF_CLASS_LIBRARY_INFO matched = nullptr;
  ExAcquireFastMutex(&g_wdf_lock);
  for (
    PLIST_ENTRY e = g_libraries.Flink;
    e != &g_libraries;
    e = e->Flink
  ) {
    WDF_LIB_ENTRY *entry = CONTAINING_RECORD(e, WDF_LIB_ENTRY, Links);
    if (!entry->IsClass || !entry->Info) {
      continue;
    }
    PWDF_CLASS_LIBRARY_INFO cli = (PWDF_CLASS_LIBRARY_INFO)entry->Info;
    if (
      cli->Version.Major == bind->Version.Major &&
      cli->Version.Minor >= bind->Version.Minor
    ) {
      matched = cli;
      break;
    }
  }
  ExReleaseFastMutex(&g_wdf_lock);

  if (matched && matched->ClassLibraryUnbindClient) {
    PFN_WDF_CLASS_UNBIND_CLIENT fn =
      (PFN_WDF_CLASS_UNBIND_CLIENT)matched->ClassLibraryUnbindClient;
    fn(bind, globals);
  }
  if (bind->FunctionTable) {
    *(PVOID *)bind->FunctionTable = nullptr;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WdfRegisterLibrary(PWDF_LIBRARY_INFO library_info,
                                  PUNICODE_STRING service_path,
                                  const UNICODE_STRING *library_device_name)
{
  (void)service_path;
  (void)library_device_name;
  if (!library_info || library_info->Size < sizeof(WDF_LIBRARY_INFO))
    return STATUS_INVALID_PARAMETER;
  ensure_wdf_lock();
  WDF_LIB_ENTRY *entry =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*entry), WDF_TAG);
  if (!entry)
    return STATUS_INSUFFICIENT_RESOURCES;
  entry->Info = library_info;
  entry->IsClass = FALSE;
  if (library_info->LibraryCommission) {
    NTSTATUS status = library_info->LibraryCommission();
    if (!NT_SUCCESS(status)) {
      ExFreePool(entry);
      return status;
    }
  }
  ExAcquireFastMutex(&g_wdf_lock);
  InsertTailList(&g_libraries, &entry->Links);
  ExReleaseFastMutex(&g_wdf_lock);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WdfRegisterClassLibrary(PWDF_CLASS_LIBRARY_INFO class_info,
                                       PUNICODE_STRING source_device_name,
                                       PUNICODE_STRING object_name)
{
  (void)source_device_name;
  (void)object_name;
  if (!class_info || class_info->Size < sizeof(ULONG))
    return STATUS_INVALID_PARAMETER;
  ensure_wdf_lock();
  WDF_LIB_ENTRY *entry =
      ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*entry), WDF_TAG);
  if (!entry)
    return STATUS_INSUFFICIENT_RESOURCES;
  entry->Info = class_info;
  entry->IsClass = TRUE;
  ExAcquireFastMutex(&g_wdf_lock);
  InsertTailList(&g_libraries, &entry->Links);
  ExReleaseFastMutex(&g_wdf_lock);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI WdfLdrQueryInterface(PWDF_INTERFACE_HEADER header)
{
  if (!header || !header->InterfaceType || !header->Interface)
    return STATUS_INVALID_PARAMETER;
  return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI WdfLdrDiagnosticsValueByNameAsULONG(PUNICODE_STRING value_name,
                                                   PULONG value)
{
  if (!value_name || !value_name->Buffer || !value_name->Length || !value)
    return STATUS_INVALID_PARAMETER;
  UNICODE_STRING key_path = RTL_CONSTANT_STRING(
      L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\"
      L"Control\\Wdf\\Diagnostics");
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(&oa, &key_path,
                             OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                             nullptr, nullptr);
  HANDLE key = nullptr;
  NTSTATUS status = ZwOpenKey(&key, 0x20019u, &oa);
  if (!NT_SUCCESS(status))
    return status;
  UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
  ULONG ret = 0;
  status = ZwQueryValueKey(key, value_name, KeyValuePartialInformation, buf,
                           sizeof(buf), &ret);
  ZwClose(key);
  if (!NT_SUCCESS(status))
    return status;
  PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
  if (info->Type != 4u || info->DataLength < sizeof(ULONG))
    return STATUS_OBJECT_TYPE_MISMATCH;
  memcpy(value, info->Data, sizeof(*value));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    (void)registry;
    ensure_wdf_lock();
    init_stubs();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    return STATUS_SUCCESS;
}
