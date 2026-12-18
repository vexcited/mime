#ifndef MIME_CFGMGR32_PRIVATE_H
#define MIME_CFGMGR32_PRIVATE_H

#define ROOT_ID L"HTREE\\ROOT\\0"

HANDLE start_device_worker(LPTHREAD_START_ROUTINE run, PVOID arg, DWORD *id);
DEVINST node_of(PCWSTR id);
PCWSTR id_of(DEVINST devinst);
BOOL is_root(PCWSTR id);
NTSTATUS request(MIME_PNP_CLASS klass, ULONG flags, const GUID *guid, PCWSTR in, MIME_PNP_REQUEST **out);
BOOL present(PCWSTR id);
HKEY open_enum(PCWSTR id, REGSAM access);
BOOL key_is(const DEVPROPKEY *a, const DEVPROPKEY *b);
CONFIGRET put(DEVPROPTYPE kind, const void *data, ULONG size, DEVPROPTYPE *type, PBYTE buffer, PULONG length);
BOOL parse_guid(PCWSTR text, GUID *out);

CONFIGRET InterfaceOwnProperty(PCWSTR path, const DEVPROPKEY *key, DEVPROPTYPE *type, PBYTE buffer, PULONG size,
                               BOOL *handled);

void format_guid(const GUID *g, WCHAR *out);
CONFIGRET from_registry(LSTATUS error);
CONFIGRET devnode_key_path(PCWSTR id, ULONG profile, ULONG flags, HKEY *root, WCHAR *path);
BOOL interface_path(PCWSTR link, WCHAR *path, ULONG chars);
BOOL interface_owner(PCWSTR link, WCHAR *device, GUID *klass, BOOL *enabled);
BOOL machine_local(void *machine);
/* the interfaces that are registered for a class and not enabled, as a multi-sz the caller frees. */
WCHAR *registered_interfaces(const GUID *klass, PCWSTR device, ULONG *chars);

CMAPI CONFIGRET WINAPI CM_Get_Device_ID_List_SizeA(
    PULONG length, PCSTR filter, ULONG flags);
CMAPI CONFIGRET WINAPI CM_Get_Device_ID_ListA(
    PCSTR filter, PCHAR buffer, ULONG length, ULONG flags);

#endif
