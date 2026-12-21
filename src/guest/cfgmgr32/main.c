/*
 * cfgmgr32: the kernel's device tree read through NtPlugPlayControl, and device properties from the registry Enum
 * keys. a DEVINST is per process: an index into the instance ids seen so far, the root first.
 */
#define MIME_BUILD_CFGMGR32
#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/pnp.h>
#include <mime/win32/cfgmgr32.h>
#include "cfgmgr32_private.h"

#define MAX_NODES 1024

static WCHAR *g_nodes[MAX_NODES];
static DWORD g_count;
static RTL_CRITICAL_SECTION g_lock;

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
        RtlInitializeCriticalSection(&g_lock);
    return TRUE;
}

HANDLE start_device_worker(LPTHREAD_START_ROUTINE run, PVOID arg, DWORD *id)
{
  /* The loader knows the DLL by name. The worker's code can live in a
   * separate mapping and outlast the caller's reference. */
  HMODULE self;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN, L"cfgmgr32.dll",
                          &self))
    return nullptr;
  return CreateThread(nullptr, 0, run, arg, 0, id);
}

/* assigns a handle the first time an id is seen. */
DEVINST node_of(PCWSTR id)
{
    RtlEnterCriticalSection(&g_lock);
    DEVINST found = 0;
    for (DWORD i = 0; i < g_count && !found; i++)
        if (!lstrcmpiW(g_nodes[i], id))
            found = i + 1;
    if (!found && g_count < MAX_NODES) {
        SIZE_T bytes = (lstrlenW(id) + 1) * sizeof(WCHAR);
        WCHAR *copy = HeapAlloc(GetProcessHeap(), 0, bytes);
        if (copy) {
            memcpy(copy, id, bytes);
            g_nodes[g_count++] = copy;
            found = g_count;
        }
    }
    RtlLeaveCriticalSection(&g_lock);
    return found;
}

PCWSTR id_of(DEVINST devinst)
{
    if (!g_count)
        node_of(ROOT_ID);
    RtlEnterCriticalSection(&g_lock);
    PCWSTR id = devinst && devinst <= g_count ? g_nodes[devinst - 1] : nullptr;
    RtlLeaveCriticalSection(&g_lock);
    return id;
}

BOOL is_root(PCWSTR id)
{
    return !lstrcmpiW(id, ROOT_ID);
}

#ifdef __i386__
/*
 * a 32-bit process runs on the wow64 layer of windows, which answers NtPlugPlayControl with STATUS_NOT_IMPLEMENTED:
 * the request goes to the device of the plug and play manager as a control.
 */
static NTSTATUS control(MIME_PNP_CLASS klass, MIME_PNP_REQUEST *r, ULONG size)
{
    static HANDLE device;
    if (!device) {
        UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\DeviceApi\\CMApi");
        OBJECT_ATTRIBUTES attributes;
        InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
        IO_STATUS_BLOCK iosb;
        HANDLE opened;
        /* not a synchronous handle: the wait for a change of one thread must not hold the requests of the others. */
        NTSTATUS status = NtOpenFile(&opened, FILE_READ_DATA | FILE_WRITE_DATA, &attributes, &iosb,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
        if (!NT_SUCCESS(status))
            return status;
        if (InterlockedCompareExchangePointer(&device, opened, nullptr))
            NtClose(opened);
    }
    IO_STATUS_BLOCK iosb;
    NTSTATUS status = NtDeviceIoControlFile(device, nullptr, nullptr, nullptr, &iosb, MIME_PNP_CONTROL(klass), r, size, r, size);
    if (NT_SUCCESS(status) && r->Flags == MIME_PNP_TOO_SMALL)
        status = STATUS_BUFFER_TOO_SMALL;
    return status;
}
#else
static NTSTATUS control(MIME_PNP_CLASS klass, MIME_PNP_REQUEST *r, ULONG size)
{
    return NtPlugPlayControl(klass, r, size);
}
#endif

/* the caller frees *out. */
NTSTATUS request(MIME_PNP_CLASS klass, ULONG flags, const GUID *guid, PCWSTR in, MIME_PNP_REQUEST **out)
{
    ULONG chars = 1024;
    for (;;) {
        ULONG size = (ULONG)sizeof(MIME_PNP_REQUEST) + chars * sizeof(WCHAR);
        MIME_PNP_REQUEST *r = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
        if (!r)
            return STATUS_NO_MEMORY;
        r->Flags = flags;
        if (guid)
            r->Class = *guid;
        if (in)
            lstrcpynW(r->Instance, in, RTL_NUMBER_OF(r->Instance));
        NTSTATUS status = control(klass, r, size);
        if (status == STATUS_BUFFER_TOO_SMALL && r->OutChars > chars) {
            chars = r->OutChars;
            HeapFree(GetProcessHeap(), 0, r);
            continue;
        }
        if (!NT_SUCCESS(status)) {
            HeapFree(GetProcessHeap(), 0, r);
            return status;
        }
        *out = r;
        return status;
    }
}

BOOL present(PCWSTR id)
{
    if (is_root(id))
        return TRUE;
    MIME_PNP_REQUEST *r;
    if (!NT_SUCCESS(request(MIME_PNP_STATUS, 0, nullptr, id, &r)))
        return FALSE;
    HeapFree(GetProcessHeap(), 0, r);
    return TRUE;
}

HKEY open_enum(PCWSTR id, REGSAM access)
{
    WCHAR path[MAX_DEVICE_ID_LEN + 64] = L"SYSTEM\\CurrentControlSet\\Enum\\";
    lstrcatW(path, id);
    HKEY key;
    return RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, access, &key) ? nullptr : key;
}

/* ------------------------------------------------------------------ device nodes */

CMAPI CONFIGRET WINAPI CM_Locate_DevNodeW(PDEVINST devinst, PCWSTR id, ULONG flags)
{
    if (!devinst)
        return CR_INVALID_POINTER;
    if (flags & ~CM_LOCATE_DEVNODE_BITS)
        return CR_INVALID_FLAG;
    *devinst = 0;
    if (!id || !id[0])
        id = ROOT_ID;
    if (lstrlenW(id) >= MAX_DEVICE_ID_LEN)
        return CR_INVALID_DEVICE_ID;
    if (!(flags & CM_LOCATE_DEVNODE_PHANTOM) && !present(id))
        return CR_NO_SUCH_DEVNODE;
    if (flags & CM_LOCATE_DEVNODE_PHANTOM) {
        HKEY key = is_root(id) ? nullptr : open_enum(id, KEY_READ);
        if (!key && !is_root(id))
            return CR_NO_SUCH_DEVNODE;
        if (key) {
            /* measured on windows 11: the key CM_Create_DevNode leaves for a phantom is not found, it has the value */
            /* Phantom and only the handle of the creation leads to it. */
            DWORD phantom = 0, bytes = sizeof(phantom);
            RegQueryValueExW(key, L"Phantom", nullptr, nullptr, (BYTE *)&phantom, &bytes);
            RegCloseKey(key);
            if (phantom && !present(id))
                return CR_NO_SUCH_DEVNODE;
        }
    }
    *devinst = node_of(id);
    return *devinst ? CR_SUCCESS : CR_OUT_OF_MEMORY;
}

CMAPI CONFIGRET WINAPI CM_Locate_DevNodeA(PDEVINST devinst, PCSTR id, ULONG flags)
{
    WCHAR w[MAX_DEVICE_ID_LEN];
    if (id)
        MultiByteToWideChar(CP_ACP, 0, id, -1, w, MAX_DEVICE_ID_LEN);
    return CM_Locate_DevNodeW(devinst, id ? w : nullptr, flags);
}

static CONFIGRET related(PDEVINST out, DEVINST devinst, ULONG relation)
{
    if (!out)
        return CR_INVALID_POINTER;
    *out = 0;
    PCWSTR id = id_of(devinst);
    if (!id)
        return CR_INVALID_DEVNODE;
    MIME_PNP_REQUEST *r;
    if (is_root(id)) {
        if (relation != MIME_PNP_CHILD)
            return CR_NO_SUCH_DEVNODE;
        /* the root's first child is the first device without a parent. */
        if (!NT_SUCCESS(request(MIME_PNP_LIST_DEVICES, 0, nullptr, nullptr, &r)))
            return CR_NO_SUCH_DEVNODE;
        CONFIGRET cr = CR_NO_SUCH_DEVNODE;
        for (PCWSTR p = r->Out; *p && cr; p += lstrlenW(p) + 1) {
            MIME_PNP_REQUEST *parent;
            if (NT_SUCCESS(request(MIME_PNP_RELATED, MIME_PNP_PARENT, nullptr, p, &parent))) {
                HeapFree(GetProcessHeap(), 0, parent);
                continue;
            }
            *out = node_of(p);
            cr = CR_SUCCESS;
        }
        HeapFree(GetProcessHeap(), 0, r);
        return cr;
    }
    NTSTATUS status = request(MIME_PNP_RELATED, relation, nullptr, id, &r);
    if (!NT_SUCCESS(status)) {
        /* a device that is only a key of the registry hangs under the root, as windows answers for a phantom. */
        HKEY key = relation == MIME_PNP_PARENT && !present(id) ? open_enum(id, KEY_READ) : nullptr;
        if (key)
            RegCloseKey(key);
        if (relation == MIME_PNP_PARENT && (key || present(id))) {
            *out = node_of(ROOT_ID);
            return CR_SUCCESS;
        }
        return CR_NO_SUCH_DEVNODE;
    }
    *out = node_of(r->Out);
    HeapFree(GetProcessHeap(), 0, r);
    return CR_SUCCESS;
}

CMAPI CONFIGRET WINAPI CM_Get_Parent(PDEVINST out, DEVINST devinst, ULONG flags)
{
    return flags ? CR_INVALID_FLAG : related(out, devinst, MIME_PNP_PARENT);
}

CMAPI CONFIGRET WINAPI CM_Get_Child(PDEVINST out, DEVINST devinst, ULONG flags)
{
    return flags ? CR_INVALID_FLAG : related(out, devinst, MIME_PNP_CHILD);
}

CMAPI CONFIGRET WINAPI CM_Get_Sibling(PDEVINST out, DEVINST devinst, ULONG flags)
{
    return flags ? CR_INVALID_FLAG : related(out, devinst, MIME_PNP_SIBLING);
}

/*
 * measured on windows 11: a flag fails with CR_INVALID_FLAG, and the size is 0 then. the wide id needs no room for its
 * terminator, the ansi one does.
 */
CMAPI CONFIGRET WINAPI CM_Get_Device_ID_Size(PULONG length, DEVINST devinst, ULONG flags)
{
    if (!length)
        return CR_INVALID_POINTER;
    if (flags) {
        *length = 0;
        return CR_INVALID_FLAG;
    }
    PCWSTR id = id_of(devinst);
    if (!id)
        return CR_INVALID_DEVNODE;
    *length = (ULONG)lstrlenW(id);
    return CR_SUCCESS;
}

/* truncates with CR_BUFFER_SMALL, and terminates only when there is room. */
CMAPI CONFIGRET WINAPI CM_Get_Device_IDW(DEVINST devinst, PWSTR buffer, ULONG length, ULONG flags)
{
    if (!buffer)
        return CR_INVALID_POINTER;
    if (flags)
        return CR_INVALID_FLAG;
    PCWSTR id = id_of(devinst);
    if (!id)
        return CR_INVALID_DEVNODE;
    ULONG n = (ULONG)lstrlenW(id);
    memcpy(buffer, id, (n < length ? n : length) * sizeof(WCHAR));
    if (n < length)
        buffer[n] = 0;
    return n <= length ? CR_SUCCESS : CR_BUFFER_SMALL;
}

CMAPI CONFIGRET WINAPI CM_Get_Device_IDA(DEVINST devinst, PSTR buffer, ULONG length, ULONG flags)
{
    if (!buffer)
        return CR_INVALID_POINTER;
    WCHAR w[MAX_DEVICE_ID_LEN + 1];
    CONFIGRET cr = CM_Get_Device_IDW(devinst, w, RTL_NUMBER_OF(w), flags);
    if (cr)
        return cr;
    int need = WideCharToMultiByte(CP_ACP, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (!need || (ULONG)need > length)
        return CR_BUFFER_SMALL;
    WideCharToMultiByte(CP_ACP, 0, w, -1, buffer, need, nullptr, nullptr);
    return CR_SUCCESS;
}

CMAPI CONFIGRET WINAPI CM_Get_DevNode_Status(PULONG status, PULONG problem, DEVINST devinst, ULONG flags)
{
    if (!status || !problem)
        return CR_INVALID_POINTER;
    PCWSTR id = id_of(devinst);
    if (!id)
        return CR_INVALID_DEVNODE;
    if (!present(id))
        return CR_NO_SUCH_DEVINST;
    /* every device belongs to a mime driver and cannot be disabled. */
    *status = DN_DRIVER_LOADED | DN_STARTED | DN_NT_ENUMERATOR | DN_NT_DRIVER;
    *problem = 0;
    return CR_SUCCESS;
}

/* ------------------------------------------------------------------ registry properties */

#ifndef CM_DRP_CAPABILITIES
#define CM_DRP_CAPABILITIES 0x00000010
#endif
#ifndef CM_DRP_UI_NUMBER
#define CM_DRP_UI_NUMBER 0x00000011
#endif
#ifndef CM_DRP_BUSTYPEGUID
#define CM_DRP_BUSTYPEGUID 0x00000014
#endif
#ifndef CM_DRP_LEGACYBUSTYPE
#define CM_DRP_LEGACYBUSTYPE 0x00000015
#endif
#ifndef CM_DRP_BUSNUMBER
#define CM_DRP_BUSNUMBER 0x00000016
#endif
#ifndef CM_DRP_ADDRESS
#define CM_DRP_ADDRESS 0x0000001D
#endif
#ifndef CM_DRP_REMOVAL_POLICY
#define CM_DRP_REMOVAL_POLICY 0x00000020
#endif
#ifndef CM_DRP_REMOVAL_POLICY_HW_DEFAULT
#define CM_DRP_REMOVAL_POLICY_HW_DEFAULT 0x00000021
#endif
#ifndef CM_DRP_INSTALL_STATE
#define CM_DRP_INSTALL_STATE 0x00000023
#endif

static BOOL parse_uint_after(PCWSTR text, PCWSTR prefix, ULONG *out);

static PCWSTR value_name(ULONG property)
{
    switch (property) {
    case CM_DRP_DEVICEDESC:
        return L"DeviceDesc";
    case CM_DRP_HARDWAREID:
        return L"HardwareID";
    case CM_DRP_COMPATIBLEIDS:
        return L"CompatibleIDs";
    case CM_DRP_SERVICE:
        return L"Service";
    case CM_DRP_CLASS:
        return L"Class";
    case CM_DRP_CLASSGUID:
        return L"ClassGUID";
    case CM_DRP_DRIVER:
        return L"Driver";
    case CM_DRP_CONFIGFLAGS:
        return L"ConfigFlags";
    case CM_DRP_MFG:
        return L"Mfg";
    case CM_DRP_FRIENDLYNAME:
        return L"FriendlyName";
    case CM_DRP_LOCATION_INFORMATION:
        return L"LocationInformation";
    case CM_DRP_PHYSICAL_DEVICE_OBJECT_NAME:
        return L"PhysicalDeviceObjectName";
    case CM_DRP_CAPABILITIES:
        return L"Capabilities";
    case CM_DRP_UI_NUMBER:
        return L"UINumber";
    case CM_DRP_UPPERFILTERS:
        return L"UpperFilters";
    case CM_DRP_LOWERFILTERS:
        return L"LowerFilters";
    case CM_DRP_BUSNUMBER:
        return L"BusNumber";
    case CM_DRP_SECURITY:
        return L"Security";
    case CM_DRP_DEVTYPE:
        return L"DeviceType";
    case CM_DRP_EXCLUSIVE:
        return L"Exclusive";
    case CM_DRP_CHARACTERISTICS:
        return L"DeviceCharacteristics";
    case CM_DRP_ADDRESS:
        return L"Address";
    default:
        return nullptr;
    }
}

static CONFIGRET drp_put_raw(
  ULONG kind, const void *src, ULONG need, PULONG type, PVOID buffer,
  PULONG length)
{
  if (type)
    *type = kind;
  if (!buffer || *length < need) {
    *length = need;
    return CR_BUFFER_SMALL;
  }
  memcpy(buffer, src, need);
  *length = need;
  return CR_SUCCESS;
}

static ULONG drp_hash_id(PCWSTR id)
{
  ULONG h = 2166136261u;
  for (PCWSTR p = id; *p; p++) {
    WCHAR c = *p;
    if (c >= L'a' && c <= L'z')
      c -= L'a' - L'A';
    h = (h ^ (ULONG)c) * 16777619u;
  }
  return h;
}

static CONFIGRET drp_computed(
  PCWSTR id, ULONG property, PULONG type, PVOID buffer, PULONG length)
{
  static const GUID bus_pci = {
    0xC8EBDFB0, 0xB510, 0x11D0,
    {0x80, 0xE5, 0x00, 0xA0, 0xC9, 0x25, 0x42, 0xE3}
  };
  static const GUID bus_usb = {
    0x9D7DEBBC, 0xC85D, 0x11D1,
    {0x9E, 0xB4, 0x00, 0x60, 0x08, 0xC3, 0xA1, 0x9A}
  };
  static const GUID bus_hid = {
    0xEEAF37D0, 0x1963, 0x47C4,
    {0xAA, 0x48, 0x72, 0x47, 0x6D, 0xB7, 0xCF, 0x49}
  };
  static const GUID bus_internal = {
    0x2530EA73, 0x086B, 0x11D1,
    {0xA0, 0x9F, 0x00, 0xC0, 0x4F, 0xC3, 0x40, 0xB1}
  };

  BOOL is_pci = !_wcsnicmp(id, L"PCI\\", 4);
  BOOL is_usb = !_wcsnicmp(id, L"USB\\", 4);
  BOOL is_hid = !_wcsnicmp(id, L"HID\\", 4);
  BOOL is_acpi = !_wcsnicmp(id, L"ACPI\\", 5);
  BOOL is_scsi = !_wcsnicmp(id, L"SCSI\\", 5);
  BOOL is_stor = !_wcsnicmp(id, L"STORAGE\\", 8);

  switch (property) {
    case CM_DRP_BUSTYPEGUID: {
      const GUID *g = is_pci ? &bus_pci : is_usb ? &bus_usb
                      : is_hid ? &bus_hid : &bus_internal;
      return drp_put_raw(REG_BINARY, g, sizeof(GUID), type, buffer, length);
    }
    case CM_DRP_LEGACYBUSTYPE: {
      DWORD v = is_pci ? 5u : 15u;
      return drp_put_raw(REG_DWORD, &v, sizeof(v), type, buffer, length);
    }
    case CM_DRP_CAPABILITIES: {
      DWORD v = (is_usb || is_hid) ? 0x84u : 0x10u;
      return drp_put_raw(REG_DWORD, &v, sizeof(v), type, buffer, length);
    }
    case CM_DRP_UI_NUMBER: {
      DWORD v = 0;
      return drp_put_raw(REG_DWORD, &v, sizeof(v), type, buffer, length);
    }
    case CM_DRP_DEVTYPE: {
      DWORD v = (is_scsi || is_stor) ? 0x07u : 0x22u;
      return drp_put_raw(REG_DWORD, &v, sizeof(v), type, buffer, length);
    }
    case CM_DRP_EXCLUSIVE: {
      DWORD v = 0;
      return drp_put_raw(REG_DWORD, &v, sizeof(v), type, buffer, length);
    }
    case CM_DRP_CHARACTERISTICS: {
      DWORD v = 0x100u;
      return drp_put_raw(REG_DWORD, &v, sizeof(v), type, buffer, length);
    }
    case CM_DRP_REMOVAL_POLICY:
    case CM_DRP_REMOVAL_POLICY_HW_DEFAULT: {
      DWORD v = (is_usb || is_hid) ? 3u : 1u;
      return drp_put_raw(REG_DWORD, &v, sizeof(v), type, buffer, length);
    }
    case CM_DRP_INSTALL_STATE: {
      DWORD v = 0;
      return drp_put_raw(REG_DWORD, &v, sizeof(v), type, buffer, length);
    }
    case CM_DRP_PHYSICAL_DEVICE_OBJECT_NAME: {
      WCHAR pdo[64];
      ULONG h = drp_hash_id(id);
      if (is_pci)
        _snwprintf(pdo, RTL_NUMBER_OF(pdo), L"\\Device\\NTPNP_PCI%04lx",
                   h & 0xFFFFu);
      else if (is_usb)
        _snwprintf(pdo, RTL_NUMBER_OF(pdo), L"\\Device\\USBPDO-%lu", h & 0xFFu);
      else if (is_hid)
        _snwprintf(pdo, RTL_NUMBER_OF(pdo), L"\\Device\\HIDPDO-%lu", h & 0xFFu);
      else if (is_acpi)
        _snwprintf(pdo, RTL_NUMBER_OF(pdo), L"\\Device\\%08lx", h & 0xFFFFu);
      else
        _snwprintf(pdo, RTL_NUMBER_OF(pdo), L"\\Device\\%08lx", h);
      pdo[RTL_NUMBER_OF(pdo) - 1] = 0;
      ULONG need = (ULONG)(lstrlenW(pdo) + 1) * sizeof(WCHAR);
      return drp_put_raw(REG_SZ, pdo, need, type, buffer, length);
    }
    case CM_DRP_BUSNUMBER:
    case CM_DRP_ADDRESS: {
      HKEY ek = open_enum(id, KEY_READ);
      if (ek) {
        WCHAR loc[256] = {};
        DWORD bytes = sizeof(loc) - sizeof(WCHAR), reg_type = 0;
        BOOL have_loc = RegQueryValueExW(
                          ek, L"LocationInformation", nullptr, &reg_type,
                          (BYTE *)loc, &bytes) == 0 && reg_type == REG_SZ;
        RegCloseKey(ek);
        if (have_loc) {
          ULONG bus = 0, dev = 0, fn = 0;
          if (property == CM_DRP_BUSNUMBER &&
              parse_uint_after(loc, L"PCI bus ", &bus)) {
            return drp_put_raw(REG_DWORD, &bus, sizeof(bus), type, buffer,
                               length);
          }
          if (property == CM_DRP_ADDRESS &&
              parse_uint_after(loc, L"device ", &dev) &&
              parse_uint_after(loc, L"function ", &fn)) {
            ULONG addr = (dev << 16) | (fn & 0xFFFFu);
            return drp_put_raw(REG_DWORD, &addr, sizeof(addr), type, buffer,
                               length);
          }
        }
      }
      if (property == CM_DRP_BUSNUMBER) {
        DWORD zero = 0;
        return drp_put_raw(REG_DWORD, &zero, sizeof(zero), type, buffer,
                           length);
      }
      return CR_NO_SUCH_VALUE;
    }
    default:
      return CR_NO_SUCH_VALUE;
  }
}

/* the enumerator is the first part of the instance id. */
static CONFIGRET enumerator(PCWSTR id, PULONG type, PVOID buffer, PULONG length)
{
    ULONG n = 0;
    while (id[n] && id[n] != L'\\')
        n++;
    ULONG need = (n + 1) * sizeof(WCHAR);
    if (type)
        *type = REG_SZ;
    if (!buffer || *length < need) {
        *length = need;
        return CR_BUFFER_SMALL;
    }
    memcpy(buffer, id, n * sizeof(WCHAR));
    ((PWCHAR)buffer)[n] = 0;
    *length = need;
    return CR_SUCCESS;
}

static LSTATUS device_text(HKEY key, PCWSTR name, DWORD *kind, PVOID buffer,
                           DWORD *size)
{
  WCHAR local[256], *text = local;
  DWORD bytes = sizeof(local);
  LSTATUS error = RegQueryValueExW(key, name, nullptr, kind, (BYTE *)text,
                                   &bytes);
  if (error == ERROR_MORE_DATA) {
    text = HeapAlloc(GetProcessHeap(), 0, bytes);
    if (!text)
      return ERROR_NOT_ENOUGH_MEMORY;
    error = RegQueryValueExW(key, name, nullptr, kind, (BYTE *)text, &bytes);
  }

  if (!error) {
    /* An INF reference stores the display text after the resource token. */
    PCWSTR value = text;
    DWORD count = bytes / sizeof(WCHAR);
    if (*kind == REG_SZ && count && text[0] == L'@') {
      for (DWORD i = 1; i + 1 < count && text[i]; i++) {
        if (text[i] == L'%' && text[i + 1] == L';') {
          value = text + i + 2;
          bytes -= (i + 2) * sizeof(WCHAR);
          break;
        }
      }
    }

    if (buffer && *size >= bytes)
      memcpy(buffer, value, bytes);
    else
      error = ERROR_MORE_DATA;
  }

  if (text != local)
    HeapFree(GetProcessHeap(), 0, text);
  *size = bytes;
  return error;
}

CMAPI CONFIGRET WINAPI CM_Get_DevNode_Registry_PropertyW(DEVINST devinst, ULONG property, PULONG type, PVOID buffer,
                                                         PULONG length, ULONG flags)
{
    if (!length)
        return CR_INVALID_POINTER;
    if (property < CM_DRP_DEVICEDESC || property > CM_DRP_MAX)
        return CR_INVALID_PROPERTY;
    PCWSTR id = id_of(devinst);
    if (!id)
        return CR_INVALID_DEVNODE;
    if (property == CM_DRP_ENUMERATOR_NAME)
        return enumerator(id, type, buffer, length);
    PCWSTR name = value_name(property);
    HKEY key = name ? open_enum(id, KEY_READ) : nullptr;
    if (!key)
        return drp_computed(id, property, type, buffer, length);
    DWORD kind = 0, size = buffer ? *length : 0;
    BOOL text = property == CM_DRP_DEVICEDESC || property == CM_DRP_MFG ||
                property == CM_DRP_FRIENDLYNAME;
    LSTATUS error = text ? device_text(key, name, &kind, buffer, &size)
                         : RegQueryValueExW(key, name, nullptr, &kind, buffer,
                                            &size);
    RegCloseKey(key);
    if (error == ERROR_FILE_NOT_FOUND)
        return drp_computed(id, property, type, buffer, length);
    if (type)
        *type = kind;
    *length = size;
    if (error == ERROR_MORE_DATA || (!buffer && !error))
        return CR_BUFFER_SMALL;
    return error ? CR_REGISTRY_ERROR : CR_SUCCESS;
}

CMAPI CONFIGRET WINAPI CM_Get_DevNode_Registry_PropertyA(DEVINST devinst, ULONG property, PULONG type, PVOID buffer,
                                                         PULONG length, ULONG flags)
{
    if (!length)
        return CR_INVALID_POINTER;
    BYTE wide[2048];
    ULONG size = sizeof(wide), kind = 0;
    CONFIGRET cr = CM_Get_DevNode_Registry_PropertyW(devinst, property, &kind, wide, &size, flags);
    if (cr)
        return cr;
    if (type)
        *type = kind;
    if (kind != REG_SZ && kind != REG_MULTI_SZ && kind != REG_EXPAND_SZ) {
        if (!buffer || *length < size) {
            *length = size;
            return CR_BUFFER_SMALL;
        }
        memcpy(buffer, wide, size);
        *length = size;
        return CR_SUCCESS;
    }
    int need = WideCharToMultiByte(CP_ACP, 0, (PCWSTR)wide, (int)(size / sizeof(WCHAR)), nullptr, 0, nullptr, nullptr);
    if (!buffer || *length < (ULONG)need) {
        *length = (ULONG)need;
        return CR_BUFFER_SMALL;
    }
    WideCharToMultiByte(CP_ACP, 0, (PCWSTR)wide, (int)(size / sizeof(WCHAR)), buffer, need, nullptr, nullptr);
    *length = (ULONG)need;
    return CR_SUCCESS;
}

/*
 * the key of a device that the flags name. the hardware key is Device Parameters of the instance and the software
 * key is the driver key of its class. the user's and a profile's keys repeat System\CurrentControlSet under the
 * user's hive and under the profile, where the hardware key is the instance itself. profile 0 is the current one.
 */
CONFIGRET devnode_key_path(PCWSTR id, ULONG profile, ULONG flags, HKEY *root, WCHAR *path)
{
    WCHAR driver[128];
    if (flags & CM_REGISTRY_SOFTWARE) {
        WCHAR instance[MAX_DEVICE_ID_LEN + 40] = L"SYSTEM\\CurrentControlSet\\Enum\\";
        lstrcatW(instance, id);
        DWORD bytes = sizeof(driver);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, instance, L"Driver", RRF_RT_REG_SZ, nullptr, driver, &bytes) || !driver[0])
            return CR_NO_SUCH_REGISTRY_KEY;
    }
    *root = flags & CM_REGISTRY_USER ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE;
    if (flags & CM_REGISTRY_CONFIG) {
        lstrcpyW(path, L"SYSTEM\\CurrentControlSet\\Hardware Profiles\\0000\\System\\CurrentControlSet\\");
        WCHAR *digits = path + 43;
        if (!profile)
            profile = 1;
        for (int i = 3; i >= 0; i--, profile /= 10)
            digits[i] = (WCHAR)(L'0' + profile % 10);
    } else {
        lstrcpyW(path, flags & CM_REGISTRY_USER ? L"System\\CurrentControlSet\\" : L"SYSTEM\\CurrentControlSet\\");
    }
    if (flags & CM_REGISTRY_SOFTWARE) {
        lstrcatW(path, L"Control\\Class\\");
        lstrcatW(path, driver);
        return CR_SUCCESS;
    }
    lstrcatW(path, L"Enum\\");
    lstrcatW(path, id);
    if (!(flags & (CM_REGISTRY_USER | CM_REGISTRY_CONFIG)))
        lstrcatW(path, L"\\Device Parameters");
    return CR_SUCCESS;
}

CMAPI CONFIGRET WINAPI CM_Open_DevNode_Key(DEVINST devinst, REGSAM access, ULONG profile, DWORD disposition,
                                           HKEY *out, ULONG flags)
{
    if (!out)
        return CR_INVALID_POINTER;
    *out = nullptr;
    if (!devinst)
        return CR_INVALID_DEVNODE;
    if ((flags & ~(ULONG)(CM_REGISTRY_SOFTWARE | CM_REGISTRY_USER | CM_REGISTRY_CONFIG)) ||
        (flags & (CM_REGISTRY_USER | CM_REGISTRY_CONFIG)) == (CM_REGISTRY_USER | CM_REGISTRY_CONFIG))
        return CR_INVALID_FLAG;
    /* RegDisposition_OpenAlways is 0 and makes the key if it is not there, RegDisposition_OpenExisting is 1. */
    if (disposition > RegDisposition_OpenExisting || ((flags & CM_REGISTRY_CONFIG) && profile > 9999))
        return CR_INVALID_DATA;
    PCWSTR id = id_of(devinst);
    if (!id)
        return CR_INVALID_DEVNODE;
    WCHAR path[MAX_DEVICE_ID_LEN + 256];
    HKEY root;
    CONFIGRET cr = devnode_key_path(id, profile, flags, &root, path);
    if (cr)
        return cr;
    LSTATUS error = disposition == RegDisposition_OpenAlways
                        ? RegCreateKeyExW(root, path, 0, nullptr, 0, access, nullptr, out, nullptr)
                        : RegOpenKeyExW(root, path, 0, access, out);
    if (error)
        *out = nullptr;
    if (error == ERROR_ACCESS_DENIED)
        return CR_ACCESS_DENIED;
    return error ? CR_NO_SUCH_REGISTRY_KEY : CR_SUCCESS;
}

/* ------------------------------------------------------------------ DEVPKEY properties */

BOOL key_is(const DEVPROPKEY *a, const DEVPROPKEY *b)
{
    return a->pid == b->pid && !memcmp(&a->fmtid, &b->fmtid, sizeof(GUID));
}

CONFIGRET put(DEVPROPTYPE kind, const void *data, ULONG size, DEVPROPTYPE *type, PBYTE buffer, PULONG length)
{
    *type = kind;
    if (!buffer || *length < size) {
        *length = size;
        return CR_BUFFER_SMALL;
    }
    memcpy(buffer, data, size);
    *length = size;
    return CR_SUCCESS;
}

static int hex(WCHAR c)
{
    if (c >= L'0' && c <= L'9')
        return c - L'0';
    if (c >= L'a' && c <= L'f')
        return c - L'a' + 10;
    if (c >= L'A' && c <= L'F')
        return c - L'A' + 10;
    return -1;
}

/* {xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx} */
BOOL parse_guid(PCWSTR text, GUID *out)
{
    static const BYTE DIGITS[] = {8, 4, 4, 2, 2, 2, 2, 2, 2, 2, 2};
    ULONG v[11];
    if (*text++ != L'{')
        return FALSE;
    for (int i = 0; i < 11; i++) {
        v[i] = 0;
        for (int d = 0; d < DIGITS[i]; d++) {
            int h = hex(*text++);
            if (h < 0)
                return FALSE;
            v[i] = v[i] << 4 | (ULONG)h;
        }
        if ((i < 3 || i == 4) && *text++ != L'-')
            return FALSE;
    }
    if (*text != L'}')
        return FALSE;
    *out = (GUID){v[0], (USHORT)v[1], (USHORT)v[2],
                  {(BYTE)v[3], (BYTE)v[4], (BYTE)v[5], (BYTE)v[6], (BYTE)v[7], (BYTE)v[8], (BYTE)v[9], (BYTE)v[10]}};
    return TRUE;
}

static BOOL class_listed(const GUID *list, ULONG count, const GUID *klass)
{
    for (ULONG i = 0; i < count; i++)
        if (!memcmp(&list[i], klass, sizeof(GUID)))
            return TRUE;
    return FALSE;
}

/*
 * the classes are the keys of the registry that are named by a guid: setup classes, or interface classes with flag 1.
 * the class of an interface a driver enabled is one too, whether or not a key was written for it: on windows the
 * plug and play manager writes that key when the interface is registered.
 */
CMAPI CONFIGRET WINAPI CM_Enumerate_Classes(ULONG index, GUID *guid, ULONG flags)
{
    if (!guid)
        return CR_INVALID_POINTER;
    if (flags > 1)
        return CR_INVALID_FLAG;
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      flags ? L"SYSTEM\\CurrentControlSet\\Control\\DeviceClasses"
                            : L"SYSTEM\\CurrentControlSet\\Control\\Class",
                      0, KEY_ENUMERATE_SUB_KEYS, &key))
        return CR_REGISTRY_ERROR;
    ULONG room = 256, seen = 0;
    GUID *classes = HeapAlloc(GetProcessHeap(), 0, room * sizeof(GUID));
    if (!classes) {
        RegCloseKey(key);
        return CR_OUT_OF_MEMORY;
    }
    for (DWORD i = 0; seen < room; i++) {
        WCHAR name[64];
        DWORD length = ARRAYSIZE(name);
        LONG error = RegEnumKeyExW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (error == ERROR_NO_MORE_ITEMS)
            break;
        GUID parsed;
        if (error || !parse_guid(name, &parsed))
            continue;
        classes[seen++] = parsed;
    }
    RegCloseKey(key);
    MIME_PNP_REQUEST *r;
    if (flags && NT_SUCCESS(request(MIME_PNP_LIST_INTERFACES, 1, nullptr, nullptr, &r))) {
        for (PCWSTR p = r->Out; *p && seen < room; p += lstrlenW(p) + 1) {
            PCWSTR brace = nullptr;
            for (PCWSTR q = p; *q; q++)
                if (*q == L'{')
                    brace = q;
            GUID parsed;
            if (brace && parse_guid(brace, &parsed) && !class_listed(classes, seen, &parsed))
                classes[seen++] = parsed;
        }
        HeapFree(GetProcessHeap(), 0, r);
    }
    CONFIGRET result = CR_NO_SUCH_VALUE;
    if (index < seen) {
        *guid = classes[index];
        result = CR_SUCCESS;
    }
    HeapFree(GetProcessHeap(), 0, classes);
    return result;
}

static const DEVPROPKEY g_pk_driver = {
  {0xA45C254Eu, 0xDF1Cu, 0x4EFDu,
   {0x80u, 0x20u, 0x67u, 0xD1u, 0x46u, 0xA8u, 0x50u, 0xE0u}},
  11u,
};
static const DEVPROPKEY g_pk_pdo_name = {
  {0xA45C254Eu, 0xDF1Cu, 0x4EFDu,
   {0x80u, 0x20u, 0x67u, 0xD1u, 0x46u, 0xA8u, 0x50u, 0xE0u}},
  16u,
};
static const DEVPROPKEY g_pk_bus_number = {
  {0xA45C254Eu, 0xDF1Cu, 0x4EFDu,
   {0x80u, 0x20u, 0x67u, 0xD1u, 0x46u, 0xA8u, 0x50u, 0xE0u}},
  23u,
};
static const DEVPROPKEY g_pk_enumerator = {
  {0xA45C254Eu, 0xDF1Cu, 0x4EFDu,
   {0x80u, 0x20u, 0x67u, 0xD1u, 0x46u, 0xA8u, 0x50u, 0xE0u}},
  24u,
};
static const DEVPROPKEY g_pk_address = {
  {0xA45C254Eu, 0xDF1Cu, 0x4EFDu,
   {0x80u, 0x20u, 0x67u, 0xD1u, 0x46u, 0xA8u, 0x50u, 0xE0u}},
  30u,
};
static const DEVPROPKEY g_pk_location_paths = {
  {0xA45C254Eu, 0xDF1Cu, 0x4EFDu,
   {0x80u, 0x20u, 0x67u, 0xD1u, 0x46u, 0xA8u, 0x50u, 0xE0u}},
  37u,
};
static const DEVPROPKEY g_pk_driver_date = {
  {0xA8B865DDu, 0x2E3Du, 0x4094u,
   {0xADu, 0x97u, 0xE5u, 0x93u, 0xA7u, 0x0Cu, 0x75u, 0xD6u}},
  2u,
};
static const DEVPROPKEY g_pk_driver_version = {
  {0xA8B865DDu, 0x2E3Du, 0x4094u,
   {0xADu, 0x97u, 0xE5u, 0x93u, 0xA7u, 0x0Cu, 0x75u, 0xD6u}},
  3u,
};
static const DEVPROPKEY g_pk_driver_desc = {
  {0xA8B865DDu, 0x2E3Du, 0x4094u,
   {0xADu, 0x97u, 0xE5u, 0x93u, 0xA7u, 0x0Cu, 0x75u, 0xD6u}},
  4u,
};
static const DEVPROPKEY g_pk_driver_inf_path = {
  {0xA8B865DDu, 0x2E3Du, 0x4094u,
   {0xADu, 0x97u, 0xE5u, 0x93u, 0xA7u, 0x0Cu, 0x75u, 0xD6u}},
  5u,
};
static const DEVPROPKEY g_pk_driver_inf_section = {
  {0xA8B865DDu, 0x2E3Du, 0x4094u,
   {0xADu, 0x97u, 0xE5u, 0x93u, 0xA7u, 0x0Cu, 0x75u, 0xD6u}},
  6u,
};
static const DEVPROPKEY g_pk_driver_provider = {
  {0xA8B865DDu, 0x2E3Du, 0x4094u,
   {0xADu, 0x97u, 0xE5u, 0x93u, 0xA7u, 0x0Cu, 0x75u, 0xD6u}},
  9u,
};
static const DEVPROPKEY g_pk_phys_location = {
  {0x540B947Eu, 0x8B40u, 0x45BCu,
   {0xA8u, 0xA2u, 0x6Au, 0x0Bu, 0x89u, 0x4Cu, 0xBDu, 0xA2u}},
  9u,
};
static const DEVPROPKEY g_pk_bios_name = {
  {0x540B947Eu, 0x8B40u, 0x45BCu,
   {0xA8u, 0xA2u, 0x6Au, 0x0Bu, 0x89u, 0x4Cu, 0xBDu, 0xA2u}},
  10u,
};
static const DEVPROPKEY g_pk_devnode_status = {
  {0x4340A6C5u, 0x93FAu, 0x4706u,
   {0x97u, 0x2Cu, 0x7Bu, 0x64u, 0x80u, 0x08u, 0xA5u, 0xA7u}},
  2u,
};
static const DEVPROPKEY g_pk_problem_code = {
  {0x4340A6C5u, 0x93FAu, 0x4706u,
   {0x97u, 0x2Cu, 0x7Bu, 0x64u, 0x80u, 0x08u, 0xA5u, 0xA7u}},
  3u,
};
static const GUID g_fmtid_hid_if = {
  0xCBF38310u, 0x4A17u, 0x4310u,
  {0xA1u, 0xEBu, 0x24u, 0x7Fu, 0x0Bu, 0x67u, 0x59u, 0x3Bu},
};

static HKEY open_driver_class(PCWSTR id)
{
  HKEY ek = open_enum(id, KEY_READ);
  if (!ek) {
    return nullptr;
  }
  WCHAR drv[128] = {};
  DWORD bytes = sizeof(drv) - sizeof(WCHAR);
  DWORD reg_type = 0;
  LSTATUS st = RegQueryValueExW(
    ek, L"Driver", nullptr, &reg_type, (BYTE *)drv, &bytes);
  RegCloseKey(ek);
  if (st != ERROR_SUCCESS || reg_type != REG_SZ || !drv[0]) {
    return nullptr;
  }
  WCHAR path[224] = L"SYSTEM\\CurrentControlSet\\Control\\Class\\";
  if ((SIZE_T)lstrlenW(path) + (SIZE_T)lstrlenW(drv) >= RTL_NUMBER_OF(path)) {
    return nullptr;
  }
  lstrcatW(path, drv);
  HKEY ck = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &ck) != 0) {
    return nullptr;
  }
  return ck;
}

static BOOL parse_uint_after(PCWSTR text, PCWSTR prefix, ULONG *out)
{
  int plen = lstrlenW(prefix);
  for (PCWSTR p = text; *p; p++) {
    if (_wcsnicmp(p, prefix, plen) == 0) {
      p += plen;
      if (*p < L'0' || *p > L'9') {
        return FALSE;
      }
      ULONG v = 0;
      while (*p >= L'0' && *p <= L'9') {
        v = v * 10u + (ULONG)(*p - L'0');
        p++;
      }
      *out = v;
      return TRUE;
    }
  }
  return FALSE;
}

static BOOL parse_hex16_after(PCWSTR text, PCWSTR prefix, USHORT *out)
{
  int plen = lstrlenW(prefix);
  for (PCWSTR p = text; *p; p++) {
    if (_wcsnicmp(p, prefix, plen) == 0) {
      p += plen;
      ULONG v = 0;
      UINT digits = 0;
      while (digits < 4) {
        WCHAR ch = p[digits];
        ULONG d = 0;
        if (ch >= L'0' && ch <= L'9') {
          d = (ULONG)(ch - L'0');
        }
        else if (ch >= L'a' && ch <= L'f') {
          d = (ULONG)(ch - L'a' + 10);
        }
        else if (ch >= L'A' && ch <= L'F') {
          d = (ULONG)(ch - L'A' + 10);
        }
        else {
          break;
        }
        v = (v << 4) | d;
        digits++;
      }
      if (digits) {
        *out = (USHORT)v;
        return TRUE;
      }
    }
  }
  return FALSE;
}

static BOOL parse_driver_date_ft(PCWSTR text, FILETIME *ft)
{
  ULONG vals[3] = {};
  PCWSTR p = text;
  for (UINT i = 0; i < 3; i++) {
    if (*p < L'0' || *p > L'9') {
      return FALSE;
    }
    ULONG v = 0;
    while (*p >= L'0' && *p <= L'9') {
      v = v * 10u + (ULONG)(*p - L'0');
      p++;
    }
    vals[i] = v;
    if (i < 2) {
      if (*p != L'-' && *p != L'/') {
        return FALSE;
      }
      p++;
    }
  }
  SYSTEMTIME st = {};
  st.wMonth = (WORD)vals[0];
  st.wDay = (WORD)vals[1];
  st.wYear = (WORD)vals[2];
  return SystemTimeToFileTime(&st, ft);
}

static CONFIGRET query_class_str(
  PCWSTR id, PCWSTR val_name, DEVPROPTYPE *type, PBYTE buffer, PULONG size)
{
  HKEY ck = open_driver_class(id);
  if (!ck) {
    return CR_NO_SUCH_VALUE;
  }
  WCHAR text[256] = {};
  DWORD bytes = sizeof(text) - sizeof(WCHAR);
  DWORD reg_type = 0;
  LSTATUS st = RegQueryValueExW(
    ck, val_name, nullptr, &reg_type, (BYTE *)text, &bytes);
  RegCloseKey(ck);
  if (st != ERROR_SUCCESS || reg_type != REG_SZ) {
    return CR_NO_SUCH_VALUE;
  }
  return put(
    DEVPROP_TYPE_STRING, text, (lstrlenW(text) + 1) * sizeof(WCHAR),
    type, buffer, size);
}

static CONFIGRET query_hid_interface_prop(
  PCWSTR path, PCWSTR device, const GUID *iface_class, const DEVPROPKEY *key,
  DEVPROPTYPE *type, PBYTE buffer, PULONG size)
{
  if (memcmp(&key->fmtid, &g_fmtid_hid_if, sizeof(GUID)) != 0) {
    return CR_NO_SUCH_VALUE;
  }
  if (_wcsnicmp(device, L"HID\\", 4) != 0 &&
      _wcsnicmp(device, L"USB\\", 4) != 0) {
    return CR_NO_SUCH_VALUE;
  }
  USHORT vid = 0, pid = 0, rev = 0x0100u;
  USHORT usage_page = 0, usage_id = 0;
  BOOL have_vid = parse_hex16_after(device, L"VID_", &vid);
  BOOL have_pid = parse_hex16_after(device, L"PID_", &pid);
  parse_hex16_after(device, L"REV_", &rev);

  HKEY ek = open_enum(device, KEY_READ);
  if (ek) {
    WCHAR hwids[512] = {};
    DWORD bytes = sizeof(hwids) - 2 * sizeof(WCHAR);
    DWORD reg_type = 0;
    if (RegQueryValueExW(
          ek, L"HardwareID", nullptr, &reg_type, (BYTE *)hwids, &bytes) == 0) {
      for (PCWSTR q = hwids; *q; q += lstrlenW(q) + 1) {
        if (!have_vid) {
          have_vid = parse_hex16_after(q, L"VID_", &vid);
        }
        if (!have_pid) {
          have_pid = parse_hex16_after(q, L"PID_", &pid);
        }
        if (!usage_page) {
          parse_hex16_after(q, L"UP:", &usage_page);
        }
        if (!usage_id) {
          parse_hex16_after(q, L"_U:", &usage_id);
        }
      }
    }
    RegCloseKey(ek);
  }
  if (!usage_page || !usage_id) {
    static const GUID kbd_guid = {
      0x884B96C3u, 0x56EFu, 0x11D1u,
      {0xBCu, 0x8Cu, 0x00u, 0xA0u, 0xC9u, 0x14u, 0x05u, 0xDDu},
    };
    static const GUID mou_guid = {
      0x378DE44Cu, 0x56EFu, 0x11D1u,
      {0xBCu, 0x8Cu, 0x00u, 0xA0u, 0xC9u, 0x14u, 0x05u, 0xDDu},
    };
    if (iface_class && memcmp(iface_class, &kbd_guid, sizeof(GUID)) == 0) {
      usage_page = 0x0001u;
      usage_id = 0x0006u;
    }
    else if (iface_class && memcmp(iface_class, &mou_guid, sizeof(GUID)) == 0) {
      usage_page = 0x0001u;
      usage_id = 0x0002u;
    }
  }
  (void)path;
  switch (key->pid) {
    case 2u:
      if (!usage_page) {
        return CR_NO_SUCH_VALUE;
      }
      return put(DEVPROP_TYPE_UINT16, &usage_page, sizeof(usage_page),
                 type, buffer, size);
    case 3u:
      if (!usage_id) {
        return CR_NO_SUCH_VALUE;
      }
      return put(DEVPROP_TYPE_UINT16, &usage_id, sizeof(usage_id),
                 type, buffer, size);
    case 4u: {
      BYTE ro = 0;
      return put(DEVPROP_TYPE_BOOLEAN, &ro, sizeof(ro), type, buffer, size);
    }
    case 5u:
      if (!have_vid) {
        return CR_NO_SUCH_VALUE;
      }
      return put(DEVPROP_TYPE_UINT16, &vid, sizeof(vid), type, buffer, size);
    case 6u:
      if (!have_pid) {
        return CR_NO_SUCH_VALUE;
      }
      return put(DEVPROP_TYPE_UINT16, &pid, sizeof(pid), type, buffer, size);
    case 7u:
      return put(DEVPROP_TYPE_UINT16, &rev, sizeof(rev), type, buffer, size);
    case 8u: {
      ULONG bg = 0;
      return put(DEVPROP_TYPE_UINT32, &bg, sizeof(bg), type, buffer, size);
    }
    default:
      return CR_NO_SUCH_VALUE;
  }
}

static void append_loc_seg(WCHAR *dst, ULONG cap, PCWSTR seg)
{
  ULONG cur = (ULONG)lstrlenW(dst);
  ULONG add = (ULONG)lstrlenW(seg);
  ULONG sep = cur ? 1u : 0u;
  if (cur + sep + add + 1u > cap) {
    return;
  }
  if (sep) {
    dst[cur++] = L'#';
  }
  memcpy(dst + cur, seg, (add + 1u) * sizeof(WCHAR));
}

static void read_node_bdf(PCWSTR id, ULONG *bus, ULONG *dev, ULONG *fn)
{
  *bus = 0;
  *dev = 0;
  *fn = 0;
  HKEY ek = open_enum(id, KEY_READ);
  if (!ek) {
    return;
  }
  ULONG val = 0;
  DWORD bytes = sizeof(val), reg_type = 0;
  BOOL have_addr = FALSE;
  if (RegQueryValueExW(
        ek, L"BusNumber", nullptr, &reg_type, (BYTE *)&val, &bytes) == 0 &&
      reg_type == REG_DWORD) {
    *bus = val;
  }
  bytes = sizeof(val);
  if (RegQueryValueExW(
        ek, L"Address", nullptr, &reg_type, (BYTE *)&val, &bytes) == 0 &&
      reg_type == REG_DWORD) {
    *dev = (val >> 16) & 0xFFFFu;
    *fn = val & 0xFFFFu;
    have_addr = TRUE;
  }
  if (!have_addr) {
    WCHAR loc[256] = {};
    bytes = sizeof(loc) - sizeof(WCHAR);
    if (RegQueryValueExW(
          ek, L"LocationInformation", nullptr, &reg_type,
          (BYTE *)loc, &bytes) == 0 && reg_type == REG_SZ) {
      parse_uint_after(loc, L"PCI bus ", bus);
      parse_uint_after(loc, L"device ", dev);
      parse_uint_after(loc, L"function ", fn);
    }
  }
  RegCloseKey(ek);
}

static CONFIGRET query_location_paths(
  DEVINST devinst, PCWSTR id, DEVPROPTYPE *type, PBYTE buffer, PULONG size)
{
  HKEY ek = open_enum(id, KEY_READ);
  if (ek) {
    WCHAR raw[1024] = {};
    DWORD bytes = sizeof(raw) - 2 * sizeof(WCHAR), reg_type = 0;
    LSTATUS st = RegQueryValueExW(
      ek, L"LocationPaths", nullptr, &reg_type, (BYTE *)raw, &bytes);
    RegCloseKey(ek);
    if (st == ERROR_SUCCESS && bytes >= sizeof(WCHAR)) {
      if (reg_type == REG_MULTI_SZ) {
        return put(DEVPROP_TYPE_STRING_LIST, raw, bytes, type, buffer, size);
      }
      if (reg_type == REG_SZ && raw[0]) {
        ULONG chars = (ULONG)lstrlenW(raw);
        raw[chars] = 0;
        raw[chars + 1] = 0;
        return put(
          DEVPROP_TYPE_STRING_LIST, raw, (chars + 2u) * sizeof(WCHAR),
          type, buffer, size);
      }
    }
  }

  DEVINST chain[16];
  ULONG depth = 0;
  DEVINST cur = devinst;
  while (cur && depth < RTL_NUMBER_OF(chain)) {
    PCWSTR cid = id_of(cur);
    if (!cid || is_root(cid)) {
      break;
    }
    BOOL seen = FALSE;
    for (ULONG j = 0; j < depth; j++) {
      if (chain[j] == cur) {
        seen = TRUE;
        break;
      }
    }
    if (seen) {
      break;
    }
    chain[depth++] = cur;
    DEVINST parent = 0;
    if (CM_Get_Parent(&parent, cur, 0) != CR_SUCCESS || parent == cur) {
      break;
    }
    cur = parent;
  }

  WCHAR pci_path[512] = {};
  WCHAR acpi_path[512] = {};
  for (ULONG i = depth; i > 0; i--) {
    PCWSTR cid = id_of(chain[i - 1]);
    if (!cid) {
      continue;
    }
    if (!_wcsnicmp(cid, L"ACPI\\", 5)) {
      WCHAR hid[64] = {};
      PCWSTR p = cid + 5;
      ULONG n = 0;
      while (p[n] && p[n] != L'\\' && n + 1 < RTL_NUMBER_OF(hid)) {
        hid[n] = p[n];
        n++;
      }
      hid[n] = 0;
      if (!_wcsicmp(hid, L"PNP0A08") || !_wcsicmp(hid, L"PNP0A03")) {
        ULONG bus = 0, dev = 0, fn = 0;
        read_node_bdf(cid, &bus, &dev, &fn);
        WCHAR seg[32];
        _snwprintf(seg, RTL_NUMBER_OF(seg), L"PCIROOT(%lX)", bus);
        seg[RTL_NUMBER_OF(seg) - 1] = 0;
        append_loc_seg(pci_path, RTL_NUMBER_OF(pci_path), seg);
        if (!acpi_path[0]) {
          append_loc_seg(acpi_path, RTL_NUMBER_OF(acpi_path), L"ACPI(_SB_)");
        }
        append_loc_seg(acpi_path, RTL_NUMBER_OF(acpi_path), L"ACPI(PCI0)");
      }
      else if (hid[0]) {
        WCHAR seg[80];
        if (!acpi_path[0]) {
          append_loc_seg(acpi_path, RTL_NUMBER_OF(acpi_path), L"ACPI(_SB_)");
        }
        _snwprintf(seg, RTL_NUMBER_OF(seg), L"ACPI(%ls)", hid);
        seg[RTL_NUMBER_OF(seg) - 1] = 0;
        append_loc_seg(acpi_path, RTL_NUMBER_OF(acpi_path), seg);
      }
    }
    else if (!_wcsnicmp(cid, L"PCI\\", 4)) {
      ULONG bus = 0, dev = 0, fn = 0;
      read_node_bdf(cid, &bus, &dev, &fn);
      if (!pci_path[0]) {
        append_loc_seg(pci_path, RTL_NUMBER_OF(pci_path), L"PCIROOT(0)");
      }
      if (!acpi_path[0]) {
        append_loc_seg(acpi_path, RTL_NUMBER_OF(acpi_path), L"ACPI(_SB_)");
        append_loc_seg(acpi_path, RTL_NUMBER_OF(acpi_path), L"ACPI(PCI0)");
      }
      WCHAR seg[32];
      _snwprintf(
        seg, RTL_NUMBER_OF(seg), L"PCI(%02lX%02lX)",
        dev & 0xFFu, fn & 0xFFu);
      seg[RTL_NUMBER_OF(seg) - 1] = 0;
      append_loc_seg(pci_path, RTL_NUMBER_OF(pci_path), seg);
      append_loc_seg(acpi_path, RTL_NUMBER_OF(acpi_path), seg);
    }
    else if (!_wcsnicmp(cid, L"USB\\ROOT_HUB", 12)) {
      if (pci_path[0]) {
        append_loc_seg(pci_path, RTL_NUMBER_OF(pci_path), L"USBROOT(0)");
      }
      if (acpi_path[0]) {
        append_loc_seg(acpi_path, RTL_NUMBER_OF(acpi_path), L"USBROOT(0)");
      }
    }
    else if (!_wcsnicmp(cid, L"USB\\", 4)) {
      USHORT mi = 0;
      WCHAR seg[32];
      if (parse_hex16_after(cid, L"MI_", &mi)) {
        _snwprintf(seg, RTL_NUMBER_OF(seg), L"USBMI(%u)", (UINT)mi);
      }
      else {
        ULONG port = 1;
        HKEY uk = open_enum(cid, KEY_READ);
        if (uk) {
          WCHAR loc[256] = {};
          DWORD bytes = sizeof(loc) - sizeof(WCHAR), reg_type = 0;
          if (RegQueryValueExW(
                uk, L"LocationInformation", nullptr, &reg_type,
                (BYTE *)loc, &bytes) == 0 && reg_type == REG_SZ) {
            parse_uint_after(loc, L"Port_#", &port);
          }
          RegCloseKey(uk);
        }
        _snwprintf(seg, RTL_NUMBER_OF(seg), L"USB(%lu)", port);
      }
      seg[RTL_NUMBER_OF(seg) - 1] = 0;
      if (pci_path[0]) {
        append_loc_seg(pci_path, RTL_NUMBER_OF(pci_path), seg);
      }
      if (acpi_path[0]) {
        append_loc_seg(acpi_path, RTL_NUMBER_OF(acpi_path), seg);
      }
    }
    else if (!_wcsnicmp(cid, L"SCSI\\", 5)) {
      if (pci_path[0]) {
        append_loc_seg(pci_path, RTL_NUMBER_OF(pci_path), L"SCSI(P00T00L00)");
      }
      if (acpi_path[0]) {
        append_loc_seg(acpi_path, RTL_NUMBER_OF(acpi_path), L"SCSI(P00T00L00)");
      }
    }
  }

  WCHAR list[1024] = {};
  ULONG pos = 0;
  if (pci_path[0]) {
    ULONG n = (ULONG)lstrlenW(pci_path) + 1u;
    if (pos + n + 1u <= RTL_NUMBER_OF(list)) {
      memcpy(list + pos, pci_path, n * sizeof(WCHAR));
      pos += n;
    }
  }
  if (acpi_path[0] && lstrcmpiW(pci_path, acpi_path) != 0) {
    ULONG n = (ULONG)lstrlenW(acpi_path) + 1u;
    if (pos + n + 1u <= RTL_NUMBER_OF(list)) {
      memcpy(list + pos, acpi_path, n * sizeof(WCHAR));
      pos += n;
    }
  }
  if (!pos) {
    return CR_NO_SUCH_VALUE;
  }
  list[pos++] = 0;
  return put(
    DEVPROP_TYPE_STRING_LIST, list, pos * sizeof(WCHAR), type, buffer, size);
}

CMAPI CONFIGRET WINAPI CM_Get_DevNode_PropertyW(DEVINST devinst, const DEVPROPKEY *key, DEVPROPTYPE *type,
                                                PBYTE buffer, PULONG size, ULONG flags)
{
    if (!key || !type || !size)
        return CR_INVALID_POINTER;
    if (flags)
        return CR_INVALID_FLAG;
    PCWSTR id = id_of(devinst);
    if (!id)
        return CR_INVALID_DEVNODE;
    if (key_is(key, &DEVPKEY_Device_InstanceId))
        return put(DEVPROP_TYPE_STRING, id, (lstrlenW(id) + 1) * sizeof(WCHAR), type, buffer, size);
    if (key_is(key, &DEVPKEY_Device_Parent)) {
        DEVINST parent;
        WCHAR pid[MAX_DEVICE_ID_LEN + 1];
        if (CM_Get_Parent(&parent, devinst, 0) || CM_Get_Device_IDW(parent, pid, RTL_NUMBER_OF(pid), 0))
            return CR_NO_SUCH_VALUE;
        return put(DEVPROP_TYPE_STRING, pid, (lstrlenW(pid) + 1) * sizeof(WCHAR), type, buffer, size);
    }
    static const struct {
        const DEVPROPKEY *key;
        ULONG property;
    } REGISTRY[] = {
        {&DEVPKEY_Device_DeviceDesc, CM_DRP_DEVICEDESC},     {&DEVPKEY_Device_HardwareIds, CM_DRP_HARDWAREID},
        {&DEVPKEY_Device_CompatibleIds, CM_DRP_COMPATIBLEIDS}, {&DEVPKEY_Device_Service, CM_DRP_SERVICE},
        {&DEVPKEY_Device_Class, CM_DRP_CLASS},               {&DEVPKEY_Device_ClassGuid, CM_DRP_CLASSGUID},
        {&g_pk_driver, CM_DRP_DRIVER},
        {&DEVPKEY_Device_Manufacturer, CM_DRP_MFG},          {&DEVPKEY_Device_FriendlyName, CM_DRP_FRIENDLYNAME},
        {&DEVPKEY_Device_LocationInfo, CM_DRP_LOCATION_INFORMATION},
        {&g_pk_pdo_name, CM_DRP_PHYSICAL_DEVICE_OBJECT_NAME},
        {&g_pk_enumerator, CM_DRP_ENUMERATOR_NAME},
        {&DEVPKEY_Device_BusReportedDeviceDesc, CM_DRP_DEVICEDESC},
        {&DEVPKEY_NAME, CM_DRP_FRIENDLYNAME},
    };
    for (DWORD i = 0; i < RTL_NUMBER_OF(REGISTRY); i++) {
        if (!key_is(key, REGISTRY[i].key))
            continue;
        BYTE data[2048];
        ULONG length = sizeof(data), kind;
        CONFIGRET cr = CM_Get_DevNode_Registry_PropertyW(devinst, REGISTRY[i].property, &kind, data, &length, 0);
        /* like windows' DEVPKEY_NAME, the name falls back to the description. */
        if (cr == CR_NO_SUCH_VALUE && key_is(key, &DEVPKEY_NAME)) {
            length = sizeof(data);
            cr = CM_Get_DevNode_Registry_PropertyW(devinst, CM_DRP_DEVICEDESC, &kind, data, &length, 0);
        }
        if (cr)
            return cr;
        if (REGISTRY[i].property == CM_DRP_CLASSGUID) {
            GUID guid;
            return parse_guid((PCWSTR)data, &guid) ? put(DEVPROP_TYPE_GUID, &guid, sizeof(guid), type, buffer, size)
                                                    : CR_INVALID_DATA;
        }
        return put(kind == REG_MULTI_SZ ? DEVPROP_TYPE_STRING_LIST : DEVPROP_TYPE_STRING, data, length, type, buffer,
                   size);
    }
    if (key_is(key, &DEVPKEY_Device_ContainerId)) {
        HKEY k = open_enum(id, KEY_READ);
        WCHAR text[64];
        DWORD bytes = sizeof(text);
        LSTATUS error = k ? RegQueryValueExW(k, L"ContainerID", nullptr, nullptr, (BYTE *)text, &bytes) : 1;
        if (k)
            RegCloseKey(k);
        GUID guid;
        if (error || !parse_guid(text, &guid))
            return CR_NO_SUCH_VALUE;
        return put(DEVPROP_TYPE_GUID, &guid, sizeof(guid), type, buffer, size);
    }
    if (key_is(key, &g_pk_devnode_status) || key_is(key, &g_pk_problem_code)) {
      ULONG st = 0, prob = 0;
      CONFIGRET cr = CM_Get_DevNode_Status(&st, &prob, devinst, 0);
      if (cr) {
        return cr;
      }
      ULONG val = key_is(key, &g_pk_devnode_status) ? st : prob;
      return put(DEVPROP_TYPE_UINT32, &val, sizeof(val), type, buffer, size);
    }
    if (key_is(key, &g_pk_driver_date)) {
      HKEY ck = open_driver_class(id);
      if (!ck) {
        return CR_NO_SUCH_VALUE;
      }
      FILETIME ft = {};
      DWORD bytes = sizeof(ft), reg_type = 0;
      BOOL ok = RegQueryValueExW(
                  ck, L"DriverDateData", nullptr, &reg_type, (BYTE *)&ft,
                  &bytes) == 0 && bytes == sizeof(ft);
      if (!ok) {
        WCHAR ds[64] = {};
        bytes = sizeof(ds) - sizeof(WCHAR);
        if (RegQueryValueExW(
              ck, L"DriverDate", nullptr, &reg_type, (BYTE *)ds, &bytes) == 0 &&
            reg_type == REG_SZ) {
          ok = parse_driver_date_ft(ds, &ft);
        }
      }
      RegCloseKey(ck);
      return ok ? put(DEVPROP_TYPE_FILETIME, &ft, sizeof(ft),
                      type, buffer, size)
                : CR_NO_SUCH_VALUE;
    }
    if (key_is(key, &g_pk_driver_version)) {
      return query_class_str(id, L"DriverVersion", type, buffer, size);
    }
    if (key_is(key, &g_pk_driver_desc)) {
      CONFIGRET cr = query_class_str(id, L"DriverDesc", type, buffer, size);
      if (cr != CR_NO_SUCH_VALUE) {
        return cr;
      }
      WCHAR desc[256] = {};
      ULONG len = sizeof(desc), kind = 0;
      cr = CM_Get_DevNode_Registry_PropertyW(
        devinst, CM_DRP_DEVICEDESC, &kind, (BYTE *)desc, &len, 0);
      return cr ? cr : put(DEVPROP_TYPE_STRING, desc, len, type, buffer, size);
    }
    if (key_is(key, &g_pk_driver_inf_path)) {
      return query_class_str(id, L"InfPath", type, buffer, size);
    }
    if (key_is(key, &g_pk_driver_inf_section)) {
      return query_class_str(id, L"InfSection", type, buffer, size);
    }
    if (key_is(key, &g_pk_driver_provider)) {
      CONFIGRET cr = query_class_str(id, L"ProviderName", type, buffer, size);
      if (cr != CR_NO_SUCH_VALUE) {
        return cr;
      }
      WCHAR mfg[256] = {};
      ULONG len = sizeof(mfg), kind = 0;
      cr = CM_Get_DevNode_Registry_PropertyW(
        devinst, CM_DRP_MFG, &kind, (BYTE *)mfg, &len, 0);
      return cr ? cr : put(DEVPROP_TYPE_STRING, mfg, len, type, buffer, size);
    }
    if (key_is(key, &g_pk_bus_number) || key_is(key, &g_pk_address)) {
      BOOL want_bus = key_is(key, &g_pk_bus_number);
      HKEY ek = open_enum(id, KEY_READ);
      if (ek) {
        ULONG val = 0;
        DWORD bytes = sizeof(val), reg_type = 0;
        if (RegQueryValueExW(
              ek, want_bus ? L"BusNumber" : L"Address", nullptr, &reg_type,
              (BYTE *)&val, &bytes) == 0 && reg_type == REG_DWORD) {
          RegCloseKey(ek);
          return put(
            DEVPROP_TYPE_UINT32, &val, sizeof(val), type, buffer, size);
        }
        WCHAR loc[256] = {};
        bytes = sizeof(loc) - sizeof(WCHAR);
        BOOL have_loc = RegQueryValueExW(
                          ek, L"LocationInformation", nullptr, &reg_type,
                          (BYTE *)loc, &bytes) == 0 && reg_type == REG_SZ;
        RegCloseKey(ek);
        if (have_loc) {
          ULONG bus = 0, dev = 0, fn = 0;
          if (want_bus && parse_uint_after(loc, L"PCI bus ", &bus)) {
            return put(
              DEVPROP_TYPE_UINT32, &bus, sizeof(bus), type, buffer, size);
          }
          if (!want_bus && parse_uint_after(loc, L"device ", &dev) &&
              parse_uint_after(loc, L"function ", &fn)) {
            ULONG addr = (dev << 16) | (fn & 0xFFFFu);
            return put(
              DEVPROP_TYPE_UINT32, &addr, sizeof(addr), type, buffer, size);
          }
        }
      }
      return CR_NO_SUCH_VALUE;
    }
    if (key_is(key, &g_pk_bios_name)) {
      HKEY ek = open_enum(id, KEY_READ);
      if (ek) {
        WCHAR name[256] = {};
        DWORD bytes = sizeof(name) - sizeof(WCHAR), reg_type = 0;
        if (RegQueryValueExW(
              ek, L"BiosDeviceName", nullptr, &reg_type, (BYTE *)name,
              &bytes) == 0 && reg_type == REG_SZ) {
          RegCloseKey(ek);
          return put(
            DEVPROP_TYPE_STRING, name, (lstrlenW(name) + 1) * sizeof(WCHAR),
            type, buffer, size);
        }
        RegCloseKey(ek);
      }
      if (_wcsnicmp(id, L"ACPI\\", 5) == 0) {
        WCHAR hid[64] = {};
        PCWSTR p = id + 5;
        UINT n = 0;
        while (p[n] && p[n] != L'\\' && n + 1 < RTL_NUMBER_OF(hid)) {
          hid[n] = p[n];
          n++;
        }
        hid[n] = 0;
        WCHAR bios[96] = {};
        if (!_wcsicmp(hid, L"PNP0A08") || !_wcsicmp(hid, L"PNP0A03")) {
          lstrcpyW(bios, L"\\_SB.PCI0");
        }
        else if (hid[0]) {
          lstrcpyW(bios, L"\\_SB.");
          lstrcatW(bios, hid);
        }
        if (bios[0]) {
          return put(
            DEVPROP_TYPE_STRING, bios, (lstrlenW(bios) + 1) * sizeof(WCHAR),
            type, buffer, size);
        }
      }
      return CR_NO_SUCH_VALUE;
    }
    if (key_is(key, &g_pk_location_paths)) {
      return query_location_paths(devinst, id, type, buffer, size);
    }
    if (key_is(key, &g_pk_phys_location)) {
      HKEY ek = open_enum(id, KEY_READ);
      if (ek) {
        BYTE pld[64] = {};
        DWORD bytes = sizeof(pld), reg_type = 0;
        if (RegQueryValueExW(
              ek, L"PhysicalDeviceLocation", nullptr, &reg_type, pld,
              &bytes) == 0 && reg_type == REG_BINARY && bytes) {
          RegCloseKey(ek);
          return put(DEVPROP_TYPE_BINARY, pld, bytes, type, buffer, size);
        }
        RegCloseKey(ek);
      }
      return CR_NO_SUCH_VALUE;
    }
    return CR_NO_SUCH_VALUE;
}

/* ------------------------------------------------------------------ interfaces */

static ULONG multi_length(PCWSTR s)
{
    ULONG n = 0;
    while (s[n])
        n += (ULONG)lstrlenW(s + n) + 1;
    return n + 1;
}

/*
 * the links of a class as a multi-sz the caller frees: the ones drivers have enabled, which the kernel lists, and
 * with CM_GET_DEVICE_INTERFACE_LIST_ALL_DEVICES the ones that are only registered.
 */
static CONFIGRET interface_list(GUID *klass, PCWSTR device, ULONG flags, WCHAR **out, ULONG *chars)
{
    if (!klass)
        return CR_INVALID_POINTER;
    BOOL all = (flags & CM_GET_DEVICE_INTERFACE_LIST_ALL_DEVICES) != 0;
    if (device && device[0] && !present(device)) {
        HKEY key = all ? open_enum(device, KEY_READ) : nullptr;
        if (!key)
            return CR_INVALID_DEVICE_ID;
        RegCloseKey(key);
    }
    MIME_PNP_REQUEST *r = nullptr;
    if (!NT_SUCCESS(request(MIME_PNP_LIST_INTERFACES, 0, klass, device, &r)))
        r = nullptr;
    ULONG live = r ? multi_length(r->Out) - 1 : 0, extra = 0;
    WCHAR *registered = all ? registered_interfaces(klass, device, &extra) : nullptr;
    WCHAR *list = HeapAlloc(GetProcessHeap(), 0, (live + extra + 1) * sizeof(WCHAR));
    if (list) {
        if (live)
            memcpy(list, r->Out, live * sizeof(WCHAR));
        if (extra)
            memcpy(list + live, registered, extra * sizeof(WCHAR));
        list[live + extra] = 0;
    }
    if (r)
        HeapFree(GetProcessHeap(), 0, r);
    if (registered)
        HeapFree(GetProcessHeap(), 0, registered);
    if (!list)
        return CR_OUT_OF_MEMORY;
    *out = list;
    *chars = live + extra + 1;
    return CR_SUCCESS;
}

CMAPI CONFIGRET WINAPI CM_Get_Device_Interface_List_SizeW(PULONG length, GUID *klass, PCWSTR device, ULONG flags)
{
    if (!length)
        return CR_INVALID_POINTER;
    if (flags & ~CM_GET_DEVICE_INTERFACE_LIST_ALL_DEVICES)
        return CR_INVALID_FLAG;
    WCHAR *list;
    ULONG chars;
    CONFIGRET cr = interface_list(klass, device, flags, &list, &chars);
    if (cr)
        return cr;
    *length = chars;
    HeapFree(GetProcessHeap(), 0, list);
    return CR_SUCCESS;
}

CMAPI CONFIGRET WINAPI CM_Get_Device_Interface_List_SizeA(PULONG length, GUID *klass, PCSTR device, ULONG flags)
{
    WCHAR w[MAX_DEVICE_ID_LEN];
    if (device)
        MultiByteToWideChar(CP_ACP, 0, device, -1, w, MAX_DEVICE_ID_LEN);
    return CM_Get_Device_Interface_List_SizeW(length, klass, device ? w : nullptr, flags);
}

CMAPI CONFIGRET WINAPI CM_Get_Device_Interface_ListW(GUID *klass, PCWSTR device, PWSTR buffer, ULONG length,
                                                     ULONG flags)
{
    if (!buffer || !length)
        return CR_INVALID_POINTER;
    if (flags & ~CM_GET_DEVICE_INTERFACE_LIST_ALL_DEVICES)
        return CR_INVALID_FLAG;
    WCHAR *list;
    ULONG n;
    CONFIGRET cr = interface_list(klass, device, flags, &list, &n);
    if (cr)
        return cr;
    if (n > length) {
        buffer[0] = 0;
        cr = CR_BUFFER_SMALL;
    } else {
        memcpy(buffer, list, n * sizeof(WCHAR));
    }
    HeapFree(GetProcessHeap(), 0, list);
    return cr;
}

CMAPI CONFIGRET WINAPI CM_Get_Device_Interface_ListA(GUID *klass, PCSTR device, PSTR buffer, ULONG length,
                                                     ULONG flags)
{
    if (!buffer || !length)
        return CR_INVALID_POINTER;
    WCHAR w[MAX_DEVICE_ID_LEN];
    if (device)
        MultiByteToWideChar(CP_ACP, 0, device, -1, w, MAX_DEVICE_ID_LEN);
    ULONG chars;
    CONFIGRET cr = CM_Get_Device_Interface_List_SizeW(&chars, klass, device ? w : nullptr, flags);
    if (cr)
        return cr;
    PWSTR list = HeapAlloc(GetProcessHeap(), 0, chars * sizeof(WCHAR));
    if (!list)
        return CR_OUT_OF_MEMORY;
    cr = CM_Get_Device_Interface_ListW(klass, device ? w : nullptr, list, chars, flags);
    if (!cr && !WideCharToMultiByte(CP_ACP, 0, list, (int)chars, buffer, (int)length, nullptr, nullptr)) {
        buffer[0] = 0;
        cr = CR_BUFFER_SMALL;
    }
    HeapFree(GetProcessHeap(), 0, list);
    return cr;
}

/* looks up the interface's device, then reads that device's properties. */
CMAPI CONFIGRET WINAPI CM_Get_Device_Interface_PropertyW(PCWSTR path, const DEVPROPKEY *key, DEVPROPTYPE *type,
                                                         PBYTE buffer, PULONG size, ULONG flags)
{
    if (!path || !key || !type || !size)
        return CR_INVALID_POINTER;
    BOOL handled;
    CONFIGRET own = InterfaceOwnProperty(path, key, type, buffer, size, &handled);
    if (handled)
        return own;
    WCHAR device[MAX_DEVICE_ID_LEN];
    GUID iface_class = {};
    if (!interface_owner(path, device, &iface_class, nullptr))
        return CR_NO_SUCH_DEVICE_INTERFACE;
    if (memcmp(&key->fmtid, &g_fmtid_hid_if, sizeof(GUID)) == 0) {
      return query_hid_interface_prop(
        path, device, &iface_class, key, type, buffer, size);
    }
    return CM_Get_DevNode_PropertyW(node_of(device), key, type, buffer, size, flags);
}

CMAPI DWORD WINAPI CM_MapCrToWin32Err(CONFIGRET cr, DWORD fallback)
{
    switch (cr) {
    case CR_SUCCESS:
        return ERROR_SUCCESS;
    case CR_OUT_OF_MEMORY:
        return ERROR_NOT_ENOUGH_MEMORY;
    case CR_INVALID_POINTER:
        return ERROR_INVALID_USER_BUFFER;
    case CR_INVALID_FLAG:
        return ERROR_INVALID_FLAGS;
    case CR_INVALID_DEVNODE:
    case CR_INVALID_DEVICE_ID:
        return ERROR_INVALID_DATA;
    case CR_NO_SUCH_DEVNODE:
    case CR_NO_SUCH_DEVICE_INTERFACE:
        return ERROR_NOT_FOUND;
    case CR_NO_SUCH_VALUE:
        return ERROR_NOT_FOUND;
    case CR_BUFFER_SMALL:
        return ERROR_INSUFFICIENT_BUFFER;
    case CR_REGISTRY_ERROR:
        return ERROR_REGISTRY_CORRUPT;
    case CR_NO_SUCH_REGISTRY_KEY:
        return ERROR_FILE_NOT_FOUND;
    default:
        return fallback;
    }
}

/* ------------------------------------------------------------------ device id lists */

#define CM_GETIDLIST_FILTER_ENUMERATOR 0x1
#define CM_GETIDLIST_FILTER_SERVICE 0x2
#define CM_GETIDLIST_FILTER_EJECTRELATIONS 0x4
#define CM_GETIDLIST_FILTER_REMOVALRELATIONS 0x8
#define CM_GETIDLIST_FILTER_POWERRELATIONS 0x10
#define CM_GETIDLIST_FILTER_BUSRELATIONS 0x20
#define CM_GETIDLIST_FILTER_TRANSPORTRELATIONS 0x80
#define CM_GETIDLIST_FILTER_CLASS 0x200
#define CM_GETIDLIST_FILTER_BITS 0x100003FF

static BOOL value_is(PCWSTR id, PCWSTR name, PCWSTR wanted)
{
    HKEY key = open_enum(id, KEY_QUERY_VALUE);
    if (!key)
        return FALSE;
    WCHAR value[128];
    DWORD size = sizeof(value) - sizeof(WCHAR), type;
    BOOL match = !RegQueryValueExW(key, name, nullptr, &type, (BYTE *)value, &size) && type == REG_SZ &&
                 (value[size / sizeof(WCHAR)] = 0, !lstrcmpiW(value, wanted));
    RegCloseKey(key);
    return match;
}

static BOOL id_wanted(PCWSTR id, PCWSTR filter, ULONG flags)
{
    if (flags & CM_GETIDLIST_FILTER_ENUMERATOR) {
        int n = lstrlenW(filter);
        /* a bare enumerator matches its devices, a device id itself and its instances. */
        if (_wcsnicmp(id, filter, n) || (id[n] && id[n] != L'\\'))
            return FALSE;
    }
    if ((flags & CM_GETIDLIST_FILTER_SERVICE) && !value_is(id, L"Service", filter))
        return FALSE;
    if ((flags & CM_GETIDLIST_FILTER_CLASS) && !value_is(id, L"ClassGUID", filter))
        return FALSE;
    return TRUE;
}

/* a multi string of matching ids, the root first unless filtered out. */
static CONFIGRET id_list(PCWSTR filter, ULONG flags, PWSTR buffer, ULONG *length)
{
    if (flags & ~CM_GETIDLIST_FILTER_BITS)
        return CR_INVALID_FLAG;
    ULONG relations = flags & (CM_GETIDLIST_FILTER_EJECTRELATIONS | CM_GETIDLIST_FILTER_REMOVALRELATIONS |
                               CM_GETIDLIST_FILTER_POWERRELATIONS | CM_GETIDLIST_FILTER_BUSRELATIONS |
                               CM_GETIDLIST_FILTER_TRANSPORTRELATIONS);
    if ((flags & (CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_SERVICE | CM_GETIDLIST_FILTER_CLASS)) ||
        relations) {
        if (!filter || !filter[0])
            return CR_INVALID_POINTER;
    }
    MIME_PNP_REQUEST *r;
    if (!NT_SUCCESS(request(MIME_PNP_LIST_DEVICES, 0, nullptr, nullptr, &r)))
        return CR_FAILURE;
    ULONG used = 0, room = buffer ? *length : 0;
    CONFIGRET cr = CR_SUCCESS;
    BOOL with_root = !(flags & (CM_GETIDLIST_FILTER_SERVICE | CM_GETIDLIST_FILTER_CLASS)) && !relations &&
                     (!(flags & CM_GETIDLIST_FILTER_ENUMERATOR) || !lstrcmpiW(filter, L"HTREE"));
    static const WCHAR root[] = ROOT_ID;
    for (PCWSTR p = with_root ? root : r->Out; *p;) {
        BOOL wanted = p == root || (relations ? FALSE : id_wanted(p, filter, flags));
        if (wanted) {
            ULONG n = (ULONG)lstrlenW(p) + 1;
            if (buffer && used + n < room)
                memcpy(buffer + used, p, n * sizeof(WCHAR));
            else if (buffer)
                cr = CR_BUFFER_SMALL;
            used += n;
        }
        p = p == root ? r->Out : p + lstrlenW(p) + 1;
    }
    HeapFree(GetProcessHeap(), 0, r);
    if (buffer) {
        if (used < room)
            buffer[used] = 0;
        else
            cr = CR_BUFFER_SMALL;
    }
    *length = used + 1;
    return cr;
}

CMAPI CONFIGRET WINAPI CM_Get_Device_ID_List_SizeW(PULONG length, PCWSTR filter, ULONG flags)
{
    if (!length)
        return CR_INVALID_POINTER;
    return id_list(filter, flags, nullptr, length);
}

CMAPI CONFIGRET WINAPI CM_Get_Device_ID_ListW(PCWSTR filter, PWCHAR buffer, ULONG length, ULONG flags)
{
    if (!buffer || !length)
        return CR_INVALID_POINTER;
    ULONG n = length;
    return id_list(filter, flags, buffer, &n);
}

CMAPI CONFIGRET WINAPI CM_Get_Device_ID_List_SizeA(PULONG length, PCSTR filter, ULONG flags)
{
    WCHAR w[MAX_DEVICE_ID_LEN];
    if (filter)
        MultiByteToWideChar(CP_ACP, 0, filter, -1, w, MAX_DEVICE_ID_LEN);
    return CM_Get_Device_ID_List_SizeW(length, filter ? w : nullptr, flags);
}

CMAPI CONFIGRET WINAPI CM_Get_Device_ID_ListA(PCSTR filter, PCHAR buffer, ULONG length, ULONG flags)
{
    if (!buffer || !length)
        return CR_INVALID_POINTER;
    WCHAR w[MAX_DEVICE_ID_LEN];
    if (filter)
        MultiByteToWideChar(CP_ACP, 0, filter, -1, w, MAX_DEVICE_ID_LEN);
    PWSTR wide = HeapAlloc(GetProcessHeap(), 0, length * sizeof(WCHAR));
    if (!wide)
        return CR_OUT_OF_MEMORY;
    ULONG n = length;
    CONFIGRET cr = id_list(filter ? w : nullptr, flags, wide, &n);
    if (!cr)
        WideCharToMultiByte(CP_ACP, 0, wide, (int)n, buffer, (int)length, nullptr, nullptr);
    HeapFree(GetProcessHeap(), 0, wide);
    return cr;
}
