#include <mime/nt.h>
#include <mime/ntapi.h>
#include <mime/ntrtl.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define MI_RESULT_OK 0u
#define MI_RESULT_FAILED 1u
#define MI_RESULT_ACCESS_DENIED 2u
#define MI_RESULT_INVALID_NAMESPACE 3u
#define MI_RESULT_INVALID_PARAMETER 4u
#define MI_RESULT_INVALID_CLASS 5u
#define MI_RESULT_NOT_FOUND 6u
#define MI_RESULT_NOT_SUPPORTED 7u
#define MI_RESULT_ALREADY_EXISTS 11u
#define MI_RESULT_SERVER_LIMITS_EXCEEDED 27u

typedef DWORD MI_Result;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static void *mi_alloc(SIZE_T size)
{
  return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1);
}

static void mi_free(void *p)
{
  if (p) {
    HeapFree(GetProcessHeap(), 0, p);
  }
}

static PWSTR mi_dup_w(LPCWSTR s)
{
  if (!s) {
    return nullptr;
  }

  SIZE_T bytes = ((SIZE_T)lstrlenW(s) + 1) * sizeof(WCHAR);
  PWSTR copy = mi_alloc(bytes);
  if (copy) {
    memcpy(copy, s, bytes);
  }

  return copy;
}

DECLSPEC_EXPORT ULONG WINAPI MI_Hash(LPCWSTR str)
{
  if (!str) {
    return 0;
  }

  ULONG h = 0;
  for (LPCWSTR p = str; *p; p++) {
    WCHAR c = *p;
    if (c >= L'A' && c <= L'Z') {
      c = (WCHAR)(c + (L'a' - L'A'));
    }

    h = h * 31u + (ULONG)c;
  }

  return h;
}

DECLSPEC_EXPORT ULONG WINAPI OSC_Type_GetSize(ULONG type)
{
  static const ULONG sizes[32] = {
    1, 1, 1, 2, 2, 4, 4, 8, 8, 4, 8, 2, 36, 8, 8, 8,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16
  };
  return type < 32 ? sizes[type] : 0;
}

DECLSPEC_EXPORT ULONG WINAPI MiErrorCategoryFromWindowsError(DWORD win_err)
{
  switch (win_err) {
    case ERROR_SUCCESS:
      return 0;
    case ERROR_ACCESS_DENIED:
      return 2;
    case ERROR_INVALID_PARAMETER:
      return 5;
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_NOT_FOUND:
      return 13;
    case ERROR_ALREADY_EXISTS:
    case ERROR_FILE_EXISTS:
      return 14;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY:
      return 11;
    case ERROR_NOT_SUPPORTED:
      return 1;
    case ERROR_TIMEOUT:
      return 24;
    default:
      return 0;
  }
}

DECLSPEC_EXPORT MI_Result WINAPI OSC_StringToMiValue(
  LPCWSTR str, ULONG type, PVOID value_out, PVOID batch
) {
  (void)batch;
  if (!str || !value_out) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  switch (type) {
    case 0:
      *(BYTE *)value_out = (!_wcsicmp(str, L"true") || !lstrcmpW(str, L"1"))
        ? 1 : 0;
      return MI_RESULT_OK;

    case 1:
    case 3:
    case 5:
    case 7: {
      ULONGLONG v = 0;
      for (LPCWSTR p = str; *p >= L'0' && *p <= L'9'; p++) {
        v = v * 10 + (ULONGLONG)(*p - L'0');
      }

      if (type == 1) {
        *(BYTE *)value_out = (BYTE)v;
      }
      else if (type == 3) {
        *(USHORT *)value_out = (USHORT)v;
      }
      else if (type == 5) {
        *(ULONG *)value_out = (ULONG)v;
      }
      else {
        *(ULONGLONG *)value_out = v;
      }

      return MI_RESULT_OK;
    }

    case 2:
    case 4:
    case 6:
    case 8: {
      BOOL neg = FALSE;
      LPCWSTR p = str;
      if (*p == L'-') {
        neg = TRUE;
        p++;
      }

      LONGLONG v = 0;
      for (; *p >= L'0' && *p <= L'9'; p++) {
        v = v * 10 + (LONGLONG)(*p - L'0');
      }

      if (neg) {
        v = -v;
      }

      if (type == 2) {
        *(signed char *)value_out = (signed char)v;
      }
      else if (type == 4) {
        *(SHORT *)value_out = (SHORT)v;
      }
      else if (type == 6) {
        *(LONG *)value_out = (LONG)v;
      }
      else {
        *(LONGLONG *)value_out = v;
      }

      return MI_RESULT_OK;
    }

    case 11:
      *(WCHAR *)value_out = str[0];
      return MI_RESULT_OK;

    case 13:
      *(PWSTR *)value_out = mi_dup_w(str);
      return *(PWSTR *)value_out ? MI_RESULT_OK : MI_RESULT_FAILED;

    default:
      return MI_RESULT_NOT_SUPPORTED;
  }
}

typedef struct MI_FAST_LOCK {
  SRWLOCK Lock;
} MI_FAST_LOCK;

DECLSPEC_EXPORT NTSTATUS WINAPI RtlInitializeCachedFastLock(
  PVOID lock_ptr, ULONG flags
) {
  (void)flags;
  MI_FAST_LOCK *l = lock_ptr;
  if (!l) {
    return STATUS_INVALID_PARAMETER;
  }

  InitializeSRWLock(&l->Lock);
  return STATUS_SUCCESS;
}

DECLSPEC_EXPORT void WINAPI RtlDeleteCachedFastLock(PVOID lock_ptr)
{
  (void)lock_ptr;
}

DECLSPEC_EXPORT void WINAPI RtlQueueAcquireCachedFastLockExclusive(
  PVOID lock_ptr
) {
  MI_FAST_LOCK *l = lock_ptr;
  if (l) {
    AcquireSRWLockExclusive(&l->Lock);
  }
}

DECLSPEC_EXPORT void WINAPI RtlQueueAcquireCachedFastLockShared(
  PVOID lock_ptr, PVOID cookie
) {
  (void)cookie;
  MI_FAST_LOCK *l = lock_ptr;
  if (l) {
    AcquireSRWLockShared(&l->Lock);
  }
}

DECLSPEC_EXPORT void WINAPI RtlReleaseCachedFastLockExclusive(PVOID lock_ptr)
{
  MI_FAST_LOCK *l = lock_ptr;
  if (l) {
    ReleaseSRWLockExclusive(&l->Lock);
  }
}

DECLSPEC_EXPORT void WINAPI RtlReleaseCachedFastLockShared(
  PVOID lock_ptr, PVOID cookie
) {
  (void)cookie;
  MI_FAST_LOCK *l = lock_ptr;
  if (l) {
    ReleaseSRWLockShared(&l->Lock);
  }
}

DECLSPEC_EXPORT BOOLEAN WINAPI RtlTryAcquireCachedFastLockShared(
  PVOID lock_ptr, PVOID cookie
) {
  (void)cookie;
  MI_FAST_LOCK *l = lock_ptr;
  if (!l) {
    return FALSE;
  }

  return TryAcquireSRWLockShared(&l->Lock) != FALSE;
}

DECLSPEC_EXPORT void WINAPI RtlInterlockedCompareWait(
  volatile LONG *addr, LONG expected
) {
  if (!addr) {
    return;
  }

  while (InterlockedCompareExchange(addr, expected, expected) == expected) {
    SwitchToThread();
  }
}

DECLSPEC_EXPORT void WINAPI RtlInterlockedWakeAll(volatile LONG *addr)
{
  (void)addr;
}

typedef struct MI_OPT_ITEM {
  struct MI_OPT_ITEM *Next;
  PWSTR Name;
  ULONG Type;
  ULONG Flags;
  ULONGLONG Value;
  PWSTR StrVal;
} MI_OPT_ITEM;

typedef struct MI_OPT_STORE {
  ULONG_PTR Reserved1;
  ULONG_PTR Reserved2;
  const void *FT;
  MI_OPT_ITEM *Items;
} MI_OPT_STORE;

static MI_Result opt_store_init(PVOID out_opts)
{
  if (!out_opts) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  MI_OPT_STORE *st = out_opts;
  memset(st, 0, sizeof(*st));
  return MI_RESULT_OK;
}

DECLSPEC_EXPORT MI_Result WINAPI DestinationOptions_Create(
  PVOID app, PVOID out_opts
) {
  (void)app;
  return opt_store_init(out_opts);
}

DECLSPEC_EXPORT MI_Result WINAPI DestinationOptions_Duplicate(
  const void *src_opts, PVOID dst_opts
) {
  if (!src_opts || !dst_opts) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  memcpy(dst_opts, src_opts, sizeof(MI_OPT_STORE));
  return MI_RESULT_OK;
}

DECLSPEC_EXPORT MI_Result WINAPI DestinationOptions_MigrateOptions(
  const void *src_opts, PVOID dst_opts
) {
  return DestinationOptions_Duplicate(src_opts, dst_opts);
}

DECLSPEC_EXPORT MI_Result WINAPI OperationOptions_Create(
  PVOID app, BOOL custom, PVOID out_opts
) {
  (void)app;
  (void)custom;
  return opt_store_init(out_opts);
}

DECLSPEC_EXPORT MI_Result WINAPI OperationOptions_MigrateOptions(
  const void *src_opts, PVOID dst_opts
) {
  return DestinationOptions_Duplicate(src_opts, dst_opts);
}

DECLSPEC_EXPORT MI_Result WINAPI SubscriptionDeliveryOptions_Create(
  PVOID app, ULONG kind, PVOID out_opts
) {
  (void)app;
  (void)kind;
  return opt_store_init(out_opts);
}

DECLSPEC_EXPORT MI_Result WINAPI SubscriptionDeliveryOptions_MigrateOptions(
  const void *src_opts, PVOID dst_opts
) {
  return DestinationOptions_Duplicate(src_opts, dst_opts);
}

DECLSPEC_EXPORT MI_Result WINAPI Options_FindValue(
  const void *opts_ptr, LPCWSTR name, PVOID value_out,
  PULONG type_out, PULONG flags_out
) {
  const MI_OPT_STORE *st = opts_ptr;
  if (!st || !name) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  for (MI_OPT_ITEM *it = st->Items; it; it = it->Next) {
    if (it->Name && !lstrcmpiW(it->Name, name)) {
      if (type_out) {
        *type_out = it->Type;
      }

      if (flags_out) {
        *flags_out = it->Flags;
      }

      if (value_out) {
        if (it->StrVal) {
          *(PWSTR *)value_out = it->StrVal;
        }
        else {
          *(ULONGLONG *)value_out = it->Value;
        }
      }

      return MI_RESULT_OK;
    }
  }

  return MI_RESULT_NOT_FOUND;
}

#define MI_INST_MAGIC 0x54534E49u
#define MI_CLASS_MAGIC 0x534C434Du

typedef struct MI_DYN_ELEM {
  struct MI_DYN_ELEM *Next;
  PWSTR Name;
  ULONG Type;
  ULONG Flags;
  ULONGLONG Value;
  PVOID ArrayData;
  ULONG ArrayCount;
} MI_DYN_ELEM;

typedef struct MI_DYN_INSTANCE {
  const void *FT;
  const void *ClassDecl;
  const void *ServerName;
  const void *NameSpace;
  ULONG_PTR Reserved[4];
  DWORD Magic;
  BOOL Dynamic;
  PWSTR ClassName;
  MI_DYN_ELEM *Elements;
} MI_DYN_INSTANCE;

typedef struct MI_DYN_CLASS {
  const void *FT;
  const void *ClassDecl;
  const void *NamespaceName;
  const void *ServerName;
  ULONG_PTR Reserved[4];
  DWORD Magic;
  PWSTR ClassName;
  MI_DYN_ELEM *Elements;
  MI_DYN_ELEM *Qualifiers;
  MI_DYN_ELEM *Methods;
} MI_DYN_CLASS;

DECLSPEC_EXPORT MI_Result WINAPI Instance_New(
  const void *class_decl, PVOID *out_inst
) {
  if (!out_inst) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  MI_DYN_INSTANCE *inst = mi_alloc(sizeof(*inst));
  if (!inst) {
    return MI_RESULT_FAILED;
  }

  inst->ClassDecl = class_decl;
  inst->Magic = MI_INST_MAGIC;
  inst->Dynamic = FALSE;
  *out_inst = inst;
  return MI_RESULT_OK;
}

DECLSPEC_EXPORT MI_Result WINAPI Instance_InitDynamic(
  PVOID *out_inst, LPCWSTR class_name, ULONG flags
) {
  (void)flags;
  if (!out_inst || !class_name) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  MI_DYN_INSTANCE *inst = mi_alloc(sizeof(*inst));
  if (!inst) {
    return MI_RESULT_FAILED;
  }

  inst->Magic = MI_INST_MAGIC;
  inst->Dynamic = TRUE;
  inst->ClassName = mi_dup_w(class_name);
  *out_inst = inst;
  return MI_RESULT_OK;
}

DECLSPEC_EXPORT BOOL WINAPI Instance_IsDynamic(const void *inst_ptr)
{
  const MI_DYN_INSTANCE *inst = inst_ptr;
  return inst && inst->Magic == MI_INST_MAGIC && inst->Dynamic;
}

DECLSPEC_EXPORT MI_Result WINAPI Instance_SetElementArray(
  PVOID inst_ptr, LPCWSTR name, ULONG type, ULONG count, ULONG flags
) {
  MI_DYN_INSTANCE *inst = inst_ptr;
  if (!inst || inst->Magic != MI_INST_MAGIC || !name) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  MI_DYN_ELEM *el = mi_alloc(sizeof(*el));
  if (!el) {
    return MI_RESULT_FAILED;
  }

  el->Name = mi_dup_w(name);
  el->Type = type;
  el->Flags = flags;
  el->ArrayCount = count;
  if (count) {
    el->ArrayData = mi_alloc((SIZE_T)count * sizeof(ULONGLONG));
  }

  el->Next = inst->Elements;
  inst->Elements = el;
  return MI_RESULT_OK;
}

DECLSPEC_EXPORT MI_Result WINAPI Instance_SetElementArrayItem(
  PVOID inst_ptr, LPCWSTR name, ULONG index, const void *value, ULONG flags
) {
  (void)flags;
  MI_DYN_INSTANCE *inst = inst_ptr;
  if (!inst || inst->Magic != MI_INST_MAGIC || !name || !value) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  for (MI_DYN_ELEM *el = inst->Elements; el; el = el->Next) {
    if (el->Name && !lstrcmpiW(el->Name, name)) {
      if (index >= el->ArrayCount || !el->ArrayData) {
        return MI_RESULT_INVALID_PARAMETER;
      }

      ((ULONGLONG *)el->ArrayData)[index] = *(const ULONGLONG *)value;
      return MI_RESULT_OK;
    }
  }

  return MI_RESULT_NOT_FOUND;
}

DECLSPEC_EXPORT MI_Result WINAPI CimErrorFromErrorCode(
  DWORD error_code, LPCWSTR error_type, LPCWSTR message, PVOID *out_inst
) {
  (void)error_type;
  (void)message;
  if (!out_inst) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  MI_Result r = Instance_InitDynamic(out_inst, L"CIM_Error", 0);
  if (r == MI_RESULT_OK) {
    MI_DYN_INSTANCE *inst = *out_inst;
    inst->Reserved[0] = error_code;
  }

  return r;
}

DECLSPEC_EXPORT MI_Result WINAPI Class_New(
  const void *class_decl, LPCWSTR ns, LPCWSTR server, PVOID *out_class
) {
  if (!out_class) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  MI_DYN_CLASS *cls = mi_alloc(sizeof(*cls));
  if (!cls) {
    return MI_RESULT_FAILED;
  }

  cls->ClassDecl = class_decl;
  cls->NamespaceName = mi_dup_w(ns);
  cls->ServerName = mi_dup_w(server);
  cls->Magic = MI_CLASS_MAGIC;
  *out_class = cls;
  return MI_RESULT_OK;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_New(
  LPCWSTR class_name, LPCWSTR ns, LPCWSTR server, PVOID *out_class
) {
  if (!class_name || !out_class) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  MI_Result r = Class_New(nullptr, ns, server, out_class);
  if (r == MI_RESULT_OK) {
    ((MI_DYN_CLASS *)(*out_class))->ClassName = mi_dup_w(class_name);
  }

  return r;
}

static MI_Result rc_add_item(
  PVOID cls_ptr, MI_DYN_ELEM **head_off, LPCWSTR name, ULONG type
) {
  MI_DYN_CLASS *cls = cls_ptr;
  if (!cls || cls->Magic != MI_CLASS_MAGIC || !name) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  MI_DYN_ELEM *el = mi_alloc(sizeof(*el));
  if (!el) {
    return MI_RESULT_FAILED;
  }

  el->Name = mi_dup_w(name);
  el->Type = type;
  el->Next = *head_off;
  *head_off = el;
  return MI_RESULT_OK;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddElement(
  PVOID cls, LPCWSTR name, const void *val, ULONG type, ULONG flags
) {
  (void)val;
  (void)flags;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Elements, name, type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddElementArray(
  PVOID cls, LPCWSTR name, ULONG type, ULONG count, ULONG flags
) {
  (void)count;
  (void)flags;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Elements, name, type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddElementArrayItem(
  PVOID cls, LPCWSTR name, ULONG idx, const void *val, ULONG flags
) {
  (void)idx;
  (void)val;
  (void)flags;
  MI_DYN_CLASS *c = cls;
  return (c && c->Magic == MI_CLASS_MAGIC && name)
    ? MI_RESULT_OK
    : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddClassQualifier(
  PVOID cls, LPCWSTR name, const void *val, ULONG type, ULONG flavor
) {
  (void)val;
  (void)flavor;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Qualifiers, name, type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddClassQualifierArray(
  PVOID cls, LPCWSTR name, ULONG type, ULONG count, ULONG flavor
) {
  (void)count;
  (void)flavor;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Qualifiers, name, type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddClassQualifierArrayItem(
  PVOID cls, LPCWSTR name, ULONG idx, const void *val
) {
  (void)idx;
  (void)val;
  MI_DYN_CLASS *c = cls;
  return (c && c->Magic == MI_CLASS_MAGIC && name)
    ? MI_RESULT_OK
    : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddElementQualifier(
  PVOID cls, LPCWSTR elem, LPCWSTR name, const void *val,
  ULONG type, ULONG flavor
) {
  (void)elem;
  (void)val;
  (void)flavor;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Qualifiers, name, type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddElementQualifierArray(
  PVOID cls, LPCWSTR elem, LPCWSTR name, ULONG type, ULONG count, ULONG flavor
) {
  (void)elem;
  (void)count;
  (void)flavor;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Qualifiers, name, type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddElementQualifierArrayItem(
  PVOID cls, LPCWSTR elem, LPCWSTR name, ULONG idx, const void *val
) {
  (void)elem;
  (void)idx;
  (void)val;
  MI_DYN_CLASS *c = cls;
  return (c && c->Magic == MI_CLASS_MAGIC && name)
    ? MI_RESULT_OK
    : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddMethod(
  PVOID cls, LPCWSTR name, ULONG ret_type, ULONG flags
) {
  (void)flags;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Methods, name, ret_type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddMethodParameter(
  PVOID cls, LPCWSTR method, LPCWSTR param, ULONG type, ULONG flags
) {
  (void)method;
  (void)flags;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Methods, param, type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddMethodQualifier(
  PVOID cls, LPCWSTR method, LPCWSTR name, const void *val,
  ULONG type, ULONG flavor
) {
  (void)method;
  (void)val;
  (void)flavor;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Qualifiers, name, type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddMethodQualifierArray(
  PVOID cls, LPCWSTR method, LPCWSTR name, ULONG type,
  ULONG count, ULONG flavor
) {
  (void)method;
  (void)count;
  (void)flavor;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Qualifiers, name, type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddMethodQualifierArrayItem(
  PVOID cls, LPCWSTR method, LPCWSTR name, ULONG idx, const void *val
) {
  (void)method;
  (void)idx;
  (void)val;
  MI_DYN_CLASS *c = cls;
  return (c && c->Magic == MI_CLASS_MAGIC && name)
    ? MI_RESULT_OK
    : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddMethodParameterQualifier(
  PVOID cls, LPCWSTR method, LPCWSTR param, LPCWSTR name,
  const void *val, ULONG type, ULONG flavor
) {
  (void)method;
  (void)param;
  (void)val;
  (void)flavor;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Qualifiers, name, type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddMethodParameterQualifierArray(
  PVOID cls, LPCWSTR method, LPCWSTR param, LPCWSTR name,
  ULONG type, ULONG count, ULONG flavor
) {
  (void)method;
  (void)param;
  (void)count;
  (void)flavor;
  MI_DYN_CLASS *c = cls;
  return c ? rc_add_item(c, &c->Qualifiers, name, type)
           : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT MI_Result WINAPI RCClass_AddMethodParameterQualifierArrayItem(
  PVOID cls, LPCWSTR method, LPCWSTR param, LPCWSTR name,
  ULONG idx, const void *val
) {
  (void)method;
  (void)param;
  (void)idx;
  (void)val;
  MI_DYN_CLASS *c = cls;
  return (c && c->Magic == MI_CLASS_MAGIC && name)
    ? MI_RESULT_OK
    : MI_RESULT_INVALID_PARAMETER;
}

DECLSPEC_EXPORT DWORD WINAPI Config_GetRegString(
  LPCWSTR subkey, LPCWSTR value_name, PWSTR buf, DWORD buf_chars
) {
  if (!subkey || !value_name || !buf || !buf_chars) {
    return ERROR_INVALID_PARAMETER;
  }

  HKEY key = nullptr;
  LSTATUS st = RegOpenKeyExW(HKEY_LOCAL_MACHINE, subkey, 0, KEY_READ, &key);
  if (st != ERROR_SUCCESS) {
    return (DWORD)st;
  }

  DWORD type = 0, cb = buf_chars * (DWORD)sizeof(WCHAR);
  st = RegQueryValueExW(key, value_name, nullptr, &type, (BYTE *)buf, &cb);
  RegCloseKey(key);
  return (DWORD)st;
}

DECLSPEC_EXPORT MI_Result WINAPI Config_GetProtocolHandlerDetails(
  LPCWSTR protocol, PWSTR dll_path, DWORD dll_chars,
  PWSTR entry_point, DWORD entry_chars
) {
  if (!protocol || !*protocol || !dll_path || !dll_chars) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  if (!_wcsicmp(protocol, L"WMIDCOM")) {
    lstrcpynW(dll_path, L"wmidcom.dll", dll_chars);
    if (entry_point && entry_chars) {
      lstrcpynW(entry_point, L"ProtocolHandlerMain", entry_chars);
    }

    return MI_RESULT_OK;
  }

  if (!_wcsicmp(protocol, L"WINRM")) {
    lstrcpynW(dll_path, L"wsmsvc.dll", dll_chars);
    if (entry_point && entry_chars) {
      lstrcpynW(entry_point, L"ProtocolHandlerMain", entry_chars);
    }

    return MI_RESULT_OK;
  }

  return MI_RESULT_NOT_FOUND;
}

typedef struct MI_XML_NODE {
  PWSTR Tag;
  PWSTR Text;
} MI_XML_NODE;

DECLSPEC_EXPORT MI_Result WINAPI XMLDOM_Parse(
  LPCWSTR xml, PVOID *dom_out
) {
  if (!xml || !*xml || !dom_out) {
    return MI_RESULT_INVALID_PARAMETER;
  }

  MI_XML_NODE *node = mi_alloc(sizeof(*node));
  if (!node) {
    return MI_RESULT_FAILED;
  }

  node->Text = mi_dup_w(xml);
  *dom_out = node;
  return MI_RESULT_OK;
}

DECLSPEC_EXPORT void WINAPI XMLDOM_Free(PVOID dom_ptr)
{
  MI_XML_NODE *node = dom_ptr;
  if (!node) {
    return;
  }

  mi_free(node->Tag);
  mi_free(node->Text);
  mi_free(node);
}

DECLSPEC_EXPORT void WINAPI PublishDebugMessage(
  ULONG level, LPCWSTR file, ULONG line, LPCWSTR msg
) {
  (void)level;
  (void)file;
  (void)line;
  if (msg && *msg) {
    OutputDebugStringW(msg);
  }
}
