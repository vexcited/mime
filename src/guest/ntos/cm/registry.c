/*
 * the registry: a tree of key nodes in memory, loaded lazily from hives,
 * exposed as Key objects below \REGISTRY, and the Nt*Key system services.
 * links such as CurrentControlSet are keys with a SymbolicLinkValue,
 * followed while parsing a path.
 */
#include "cm.h"
#include "../se/se.h"
#include <mime/ntrtlsec.h>

#undef REG_NT_PRE_DELETE_KEY
#undef REG_NT_PRE_SET_VALUE_KEY
#undef REG_NT_PRE_DELETE_VALUE_KEY
#undef REG_NT_PRE_QUERY_KEY
#undef REG_NT_PRE_QUERY_VALUE_KEY
#undef REG_NT_KEY_HANDLE_CLOSE
#undef REG_NT_POST_DELETE_KEY
#undef REG_NT_POST_SET_VALUE_KEY
#undef REG_NT_POST_DELETE_VALUE_KEY
#undef REG_NT_POST_QUERY_KEY
#undef REG_NT_POST_QUERY_VALUE_KEY
#undef REG_NT_POST_KEY_HANDLE_CLOSE
#undef REG_NT_PRE_CREATE_KEY_EX
#undef REG_NT_PRE_OPEN_KEY_EX
#undef REG_NT_POST_CREATE_KEY_EX
#undef REG_NT_POST_OPEN_KEY_EX

#define REG_NT_PRE_DELETE_KEY 0u
#define REG_NT_PRE_SET_VALUE_KEY 1u
#define REG_NT_PRE_DELETE_VALUE_KEY 2u
#define REG_NT_PRE_SET_INFORMATION_KEY 3u
#define REG_NT_PRE_ENUMERATE_KEY 5u
#define REG_NT_PRE_ENUMERATE_VALUE_KEY 6u
#define REG_NT_PRE_QUERY_KEY 7u
#define REG_NT_PRE_QUERY_VALUE_KEY 8u
#define REG_NT_PRE_QUERY_MULTIPLE_VALUE_KEY 9u
#define REG_NT_KEY_HANDLE_CLOSE 14u
#define REG_NT_POST_DELETE_KEY 15u
#define REG_NT_POST_SET_VALUE_KEY 16u
#define REG_NT_POST_DELETE_VALUE_KEY 17u
#define REG_NT_POST_SET_INFORMATION_KEY 18u
#define REG_NT_POST_ENUMERATE_KEY 20u
#define REG_NT_POST_ENUMERATE_VALUE_KEY 21u
#define REG_NT_POST_QUERY_KEY 22u
#define REG_NT_POST_QUERY_VALUE_KEY 23u
#define REG_NT_POST_QUERY_MULTIPLE_VALUE_KEY 24u
#define REG_NT_POST_KEY_HANDLE_CLOSE 25u
#define REG_NT_PRE_CREATE_KEY_EX 26u
#define REG_NT_POST_CREATE_KEY_EX 27u
#define REG_NT_PRE_OPEN_KEY_EX 28u
#define REG_NT_POST_OPEN_KEY_EX 29u
#define REG_NT_PRE_FLUSH_KEY 30u
#define REG_NT_POST_FLUSH_KEY 31u
#define REG_NT_PRE_LOAD_KEY 32u
#define REG_NT_POST_LOAD_KEY 33u
#define REG_NT_PRE_UNLOAD_KEY 34u
#define REG_NT_POST_UNLOAD_KEY 35u
#define REG_NT_PRE_QUERY_KEY_SECURITY 36u
#define REG_NT_POST_QUERY_KEY_SECURITY 37u
#define REG_NT_PRE_SET_KEY_SECURITY 38u
#define REG_NT_POST_SET_KEY_SECURITY 39u
#define REG_NT_PRE_QUERY_KEY_NAME 47u
#define REG_NT_POST_QUERY_KEY_NAME 48u

typedef struct REG_SET_INFO_KEY_INFO {
  PVOID Object;
  ULONG KeySetInformationClass;
  PVOID KeySetInformation;
  ULONG KeySetInformationLength;
  PVOID CallContext;
  PVOID ObjectContext;
  PVOID Reserved;
} REG_SET_INFO_KEY_INFO;

typedef struct REG_ENUMERATE_KEY_INFO {
  PVOID Object;
  ULONG Index;
  ULONG KeyInformationClass;
  PVOID KeyInformation;
  ULONG Length;
  PULONG ResultLength;
  PVOID CallContext;
  PVOID ObjectContext;
  PVOID Reserved;
} REG_ENUMERATE_KEY_INFO;

typedef struct REG_ENUMERATE_VALUE_KEY_INFO {
  PVOID Object;
  ULONG Index;
  ULONG KeyValueInformationClass;
  PVOID KeyValueInformation;
  ULONG Length;
  PULONG ResultLength;
  PVOID CallContext;
  PVOID ObjectContext;
  PVOID Reserved;
} REG_ENUMERATE_VALUE_KEY_INFO;

typedef struct REG_QUERY_MULTIPLE_VALUE_KEY_INFO {
  PVOID Object;
  PVOID ValueEntries;
  ULONG EntryCount;
  PVOID ValueBuffer;
  PULONG BufferLength;
  PULONG RequiredBufferLength;
  PVOID CallContext;
  PVOID ObjectContext;
  PVOID Reserved;
} REG_QUERY_MULTIPLE_VALUE_KEY_INFO;

typedef struct REG_FLUSH_KEY_INFO {
  PVOID Object;
  PVOID CallContext;
  PVOID ObjectContext;
  PVOID Reserved;
} REG_FLUSH_KEY_INFO;

typedef struct REG_LOAD_KEY_INFO {
  PVOID Object;
  PUNICODE_STRING KeyName;
  PUNICODE_STRING SourceFile;
  ULONG Flags;
  PVOID TrustClassObject;
  PVOID UserEvent;
  ACCESS_MASK DesiredAccess;
  PHANDLE RootHandle;
  PVOID CallContext;
  PVOID ObjectContext;
  PVOID Reserved;
} REG_LOAD_KEY_INFO;

typedef struct REG_UNLOAD_KEY_INFO {
  PVOID Object;
  PVOID UserEvent;
  PVOID CallContext;
  PVOID ObjectContext;
  PVOID Reserved;
} REG_UNLOAD_KEY_INFO;

typedef struct REG_QUERY_KEY_SECURITY_INFO {
  PVOID Object;
  PULONG SecurityInformation;
  PVOID SecurityDescriptor;
  PULONG Length;
  PVOID CallContext;
  PVOID ObjectContext;
  PVOID Reserved;
} REG_QUERY_KEY_SECURITY_INFO;

typedef struct REG_SET_KEY_SECURITY_INFO {
  PVOID Object;
  PULONG SecurityInformation;
  PVOID SecurityDescriptor;
  PVOID CallContext;
  PVOID ObjectContext;
  PVOID Reserved;
} REG_SET_KEY_SECURITY_INFO;

typedef struct REG_QUERY_KEY_NAME_INFO {
  PVOID Object;
  PVOID ObjectNameInfo;
  ULONG Length;
  PULONG ReturnLength;
  PVOID CallContext;
  PVOID ObjectContext;
  PVOID Reserved;
} REG_QUERY_KEY_NAME_INFO;

#define MAX_REPARSE 16
#define MAX_PATH_CHARS 2048

FAST_MUTEX CmpLock;
CM_NODE *CmpRoot;
POBJECT_TYPE CmKeyType;
POBJECT_TYPE CmRegistryTransactionType;

static LIST_ENTRY CmpOpenKeys;
static KSPIN_LOCK CmpOpenKeysLock;
static BOOLEAN CmpOpenKeysReady;

static BOOLEAN CmpRegistryFrozen;
static LARGE_INTEGER CmpFreezeExpiry;

#define CM_TX_ACTIVE 0u
#define CM_TX_COMMITTED 1u
#define CM_TX_ABORTED 2u

typedef struct CM_TX_VALUE {
  struct CM_TX_VALUE *Next;
  BOOLEAN Deleted;
  ULONG Type;
  ULONG DataLength;
  PUCHAR Data;
  USHORT NameLength;
  WCHAR Name[];
} CM_TX_VALUE;

struct CM_TX_KEY {
  struct CM_TX_KEY *Next;
  struct CM_TX_KEY *ParentTx;
  CM_NODE *RealNode;
  CM_NODE *RealParent;
  BOOLEAN Created;
  BOOLEAN Deleted;
  BOOLEAN Renamed;
  ULONG Flags;
  SD_BLOB *Sd;
  LARGE_INTEGER LastWrite;
  CM_TX_VALUE *Values;
  USHORT NameLength;
  USHORT NameCapacity;
  PWCHAR Name;
  WCHAR InlineName[];
};

struct CM_REG_TX {
  ULONG State;
  CM_TX_KEY *Keys;
  CM_TX_KEY *KeysTail;
};

static BOOLEAN node_is_readonly_or_locked(const CM_NODE *node)
{
  return node && (node->Flags & (CM_NODE_LOCKED | CM_NODE_READ_ONLY)) != 0;
}

static LARGE_INTEGER now(void);

BOOLEAN CmpIsRegistryFrozen(void)
{
  if (!__atomic_load_n(&CmpRegistryFrozen, __ATOMIC_ACQUIRE))
    return FALSE;

  LARGE_INTEGER t = now();
  if (t.QuadPart >= CmpFreezeExpiry.QuadPart) {
    __atomic_store_n(&CmpRegistryFrozen, FALSE, __ATOMIC_RELEASE);
    return FALSE;
  }

  return TRUE;
}

typedef struct CM_PARSE_CONTEXT {
    BOOLEAN Create;
    BOOLEAN Kernel; /* boot time creation: children of volatile keys become volatile */
    ULONG Options;
    ULONG Disposition;
    BOOLEAN Replay;
    KPROCESSOR_MODE Mode; /* of the creating program */
    SD_BLOB *Creator;     /* the descriptor it offered for the new key */
    BOOLEAN Check;        /* key descriptors apply to the program */
    ACCESS_MASK Access;   /* requested, then granted once checked */
    ACCESS_MASK Granted;
    BOOLEAN Checked;
    UCHAR RegistryView;
    BOOLEAN SelectView;
    BOOLEAN ViewContainer;
} CM_PARSE_CONTEXT;

#define KEY_QUERY_VALUE 0x0001
#define KEY_SET_VALUE 0x0002
#define KEY_CREATE_SUB_KEY_ 0x0004
#define KEY_ENUMERATE_SUB_KEYS 0x0008
#define KEY_ALL_ACCESS_ 0xF003F
#define KEY_WOW64_64KEY_ 0x0100
#define KEY_WOW64_32KEY_ 0x0200
#define REG_OPTION_BACKUP_RESTORE_ 0x00000004
/* what the backup privilege gives a key, KEY_READ, and what the restore privilege gives, KEY_WRITE and the standard rights. */
#define KEY_BACKUP_RIGHTS 0x00020019
#define KEY_RESTORE_RIGHTS 0x000F0006

static inline WCHAR upcase(WCHAR c)
{
  if (c >= L'a' && c <= L'z')
    return (WCHAR)(c - 32);
  if (c < 0x80)
    return c;
  return (WCHAR)towupper(c);
}

static ULONG hash_name(const WCHAR *name, ULONG chars)
{
  ULONG h = 2166136261u;
  for (ULONG i = 0; i < chars; i++) {
    h ^= (ULONG)upcase(name[i]);
    h *= 16777619u;
  }
  return h;
}

static void invalidate_child_hash(CM_NODE *parent)
{
  if (parent && parent->ChildHash) {
    ExFreePool(parent->ChildHash);
    parent->ChildHash = nullptr;
    parent->ChildHashMask = 0;
  }
}

static void build_child_hash(CM_NODE *parent, ULONG count)
{
  ULONG cap = 32u;
  while (cap < count * 2u && cap < 0x100000u)
    cap <<= 1;
  CM_NODE **tbl = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                  (SIZE_T)cap * sizeof(CM_NODE *),
                                  KI_TAG('C', 'm', 'C', 'h'));
  if (!tbl)
    return;
  ULONG mask = cap - 1u;
  for (CM_NODE *c = parent->Child; c; c = c->Next) {
    ULONG slot = c->NameHash & mask;
    while (tbl[slot])
      slot = (slot + 1u) & mask;
    tbl[slot] = c;
  }
  parent->ChildHash = tbl;
  parent->ChildHashMask = mask;
}

static LONG compare_names(const WCHAR *a, ULONG alen, const WCHAR *b, ULONG blen)
{
    for (ULONG i = 0; i < alen && i < blen; i++) {
        WCHAR x = upcase(a[i]), y = upcase(b[i]);
        if (x != y)
            return x < y ? -1 : 1;
    }
    return alen == blen ? 0 : alen < blen ? -1 : 1;
}

LONG CmpCompareNames(const WCHAR *a, ULONG alen, const WCHAR *b, ULONG blen)
{
  return compare_names(a, alen, b, blen);
}

static LARGE_INTEGER now(void)
{
    LARGE_INTEGER t;
    KeQuerySystemTime(&t);
    return t;
}

static CM_NODE *new_node(CM_NODE *parent, const WCHAR *name, ULONG chars)
{
    CM_NODE *n = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(CM_NODE) + chars * sizeof(WCHAR), KI_TAG('C', 'm', 'N', 'd'));
    if (!n)
        return nullptr;
    n->Parent = parent;
    n->NameLength = (USHORT)chars;
    n->NameCapacity = (USHORT)chars;
    n->Name = n->InlineName;
    if (chars)
        memcpy(n->Name, name, chars * sizeof(WCHAR));
    n->NameHash = hash_name(name, chars);
    return n;
}

CM_NODE *CmpNewDetachedNode(CM_NODE *parent, const WCHAR *name, ULONG chars)
{
  return new_node(parent, name, chars);
}

static void link_child(CM_NODE *parent, CM_NODE *child)
{
    invalidate_child_hash(parent);
    CM_NODE **link = &parent->Child;
    while (*link && compare_names((*link)->Name, (*link)->NameLength, child->Name, child->NameLength) < 0)
        link = &(*link)->Next;
    child->Next = *link;
    *link = child;
}

void CmpLinkChild(CM_NODE *parent, CM_NODE *child)
{
  link_child(parent, child);
}

typedef struct LOAD_CONTEXT {
    CM_NODE *Parent;
    CM_NODE **Tail;
    CM_HIVE_KEY Key;
} LOAD_CONTEXT;

static NTSTATUS load_child(PVOID context, ULONG cell)
{
    LOAD_CONTEXT *c = context;
    NTSTATUS status = CmpReadKey(c->Parent->Hive, cell, &c->Key);
    if (!NT_SUCCESS(status))
        return status;
    CM_NODE *n = new_node(c->Parent, c->Key.Name, c->Key.NameLength);
    if (!n)
        return STATUS_INSUFFICIENT_RESOURCES;
    n->Hive = c->Parent->Hive;
    n->Cell = cell;
    n->Flags |= c->Parent->Flags & CM_NODE_APP_HIVE;
    n->LastWrite = c->Key.LastWrite;
    if (c->Key.Flags & CM_HIVE_KEY_LINK)
        n->Flags |= CM_NODE_LINK;
    /* the hive keeps subkeys sorted; keys created earlier are merged in order. */
    while (*c->Tail && compare_names((*c->Tail)->Name, (*c->Tail)->NameLength, n->Name, n->NameLength) < 0)
        c->Tail = &(*c->Tail)->Next;
    if (*c->Tail && compare_names((*c->Tail)->Name, (*c->Tail)->NameLength, n->Name, n->NameLength) == 0) {
        ExFreePool(n);
        c->Tail = &(*c->Tail)->Next;
        return STATUS_SUCCESS;
    }
    n->Next = *c->Tail;
    *c->Tail = n;
    c->Tail = &n->Next;
    return STATUS_SUCCESS;
}

NTSTATUS CmpLoadChildren(CM_NODE *node)
{
    if (node->Flags & CM_NODE_CHILDREN_LOADED)
        return STATUS_SUCCESS;
    if (!node->Hive) {
        node->Flags |= CM_NODE_CHILDREN_LOADED;
        return STATUS_SUCCESS;
    }
    LOAD_CONTEXT *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), KI_TAG('C', 'm', 'L', 'c'));
    if (!c)
        return STATUS_INSUFFICIENT_RESOURCES;
    c->Parent = node;
    c->Tail = &node->Child;
    NTSTATUS status = CmpReadKey(node->Hive, node->Cell, &c->Key);
    if (NT_SUCCESS(status)) {
        CM_HIVE_KEY key = c->Key;
        status = CmpForEachSubKey(node->Hive, &key, load_child, c);
    }
    ExFreePool(c);
    if (!NT_SUCCESS(status))
        KiLogPrintf("registry: cannot read the subkeys of %.*ls: %08x", node->NameLength, node->Name, status);
    else
        node->Flags |= CM_NODE_CHILDREN_LOADED;
    return status;
}

static CM_VALUE *new_value(const WCHAR *name, ULONG chars)
{
    CM_VALUE *v = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(CM_VALUE) + chars * sizeof(WCHAR), KI_TAG('C', 'm', 'V', 'l'));
    if (!v)
        return nullptr;
    v->NameLength = (USHORT)chars;
    memcpy(v->Name, name, chars * sizeof(WCHAR));
    v->NameHash = hash_name(name, chars);
    return v;
}

NTSTATUS CmpLoadValues(CM_NODE *node)
{
    if (node->Flags & CM_NODE_VALUES_LOADED)
        return STATUS_SUCCESS;
    if (!node->Hive) {
        node->Flags |= CM_NODE_VALUES_LOADED;
        return STATUS_SUCCESS;
    }
    CM_HIVE_KEY *key = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*key) + 256 * sizeof(WCHAR), KI_TAG('C', 'm', 'L', 'v'));
    if (!key)
        return STATUS_INSUFFICIENT_RESOURCES;
    PWCHAR name = (PWCHAR)(key + 1);
    NTSTATUS status = CmpReadKey(node->Hive, node->Cell, key);
    CM_VALUE **tail = &node->Values;
    while (*tail)
        tail = &(*tail)->Next;
    for (ULONG i = 0; NT_SUCCESS(status) && i < key->ValueCount; i++) {
        USHORT chars;
        ULONG type, length;
        PUCHAR data;
        status = CmpReadValue(node->Hive, key, i, name, &chars, &type, &data, &length);
        if (!NT_SUCCESS(status))
            break;
        if (CmpFindValue(node, name, chars)) {
            ExFreePool(data); /* set since boot, that value wins. */
            continue;
        }
        CM_VALUE *v = new_value(name, chars);
        if (!v) {
            ExFreePool(data);
            status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        v->Type = type;
        v->Data = data;
        v->DataLength = length;
        *tail = v;
        tail = &v->Next;
    }
    ExFreePool(key);
    if (!NT_SUCCESS(status))
        KiLogPrintf("registry: cannot read the values of %.*ls: %08x", node->NameLength, node->Name, status);
    else
        node->Flags |= CM_NODE_VALUES_LOADED;
    return status;
}

CM_NODE *CmpFindChild(CM_NODE *node, const WCHAR *name, ULONG chars)
{
  CmpLoadChildren(node);
  ULONG h = hash_name(name, chars);

  if (node->ChildHash) {
    ULONG mask = node->ChildHashMask;
    ULONG slot = h & mask;
    for (;;) {
      CM_NODE *c = node->ChildHash[slot];
      if (!c)
        return nullptr;
      if (c->NameHash == h && c->NameLength == chars &&
          compare_names(c->Name, c->NameLength, name, chars) == 0) {
        return c;
      }
      slot = (slot + 1u) & mask;
    }
  }

  ULONG walked = 0;
  CM_NODE *found = nullptr;
  for (CM_NODE *c = node->Child; c; c = c->Next) {
    walked++;
    if (c->NameHash == h && c->NameLength == chars &&
        compare_names(c->Name, c->NameLength, name, chars) == 0) {
      found = c;
      break;
    }
  }

  if (walked > 16u) {
    ULONG total = walked;
    if (found) {
      for (CM_NODE *c = found->Next; c; c = c->Next)
        total++;
    }
    build_child_hash(node, total);
  }
  return found;
}

static NTSTATUS create_child(CM_NODE *node, const WCHAR *name, ULONG chars, ULONG flags, CM_NODE **out)
{
    NTSTATUS status = CmpLoadChildren(node);
    if (!NT_SUCCESS(status))
        return status;
    CM_NODE *n = new_node(node, name, chars);
    if (!n)
        return STATUS_INSUFFICIENT_RESOURCES;
    n->Flags = flags | CM_NODE_CHILDREN_LOADED | CM_NODE_VALUES_LOADED;
    n->LastWrite = now();
    status = CmpJournalAppend(n, CM_JOURNAL_CREATE_KEY, flags & CM_NODE_LINK ? CM_JOURNAL_LINK : 0,
                              nullptr, 0, nullptr, 0, n->LastWrite);
    if (!NT_SUCCESS(status)) {
        ExFreePool(n);
        return status;
    }
    link_child(node, n);
    node->LastWrite = n->LastWrite;
    CmpNotifyChange(node, REG_NOTIFY_CHANGE_NAME);
    *out = n;
    return STATUS_SUCCESS;
}

CM_NODE *CmpCreateChild(CM_NODE *node, const WCHAR *name, ULONG chars, ULONG flags)
{
    CM_NODE *n = nullptr;
    create_child(node, name, chars, flags, &n);
    return n;
}

CM_NODE *CmpMount(CM_NODE *node, PCWSTR name, CM_HIVE *hive)
{
    CM_NODE *n = CmpCreateChild(node, name, (ULONG)wcslen(name), 0);
    if (!n)
        return nullptr;
    CM_HIVE_KEY key;
    if (NT_SUCCESS(CmpReadKey(hive, hive->RootCell, &key)))
        n->LastWrite = key.LastWrite;
    n->Hive = hive;
    n->Cell = hive->RootCell;
    n->Flags &= ~(CM_NODE_CHILDREN_LOADED | CM_NODE_VALUES_LOADED);
    return n;
}

CM_VALUE *CmpFindValue(CM_NODE *node, const WCHAR *name, ULONG chars)
{
  ULONG h = hash_name(name, chars);
  for (CM_VALUE *v = node->Values; v; v = v->Next) {
    if (v->NameHash == h && v->NameLength == chars &&
        compare_names(v->Name, v->NameLength, name, chars) == 0) {
      return v;
    }
  }
  return nullptr;
}

NTSTATUS CmpSetValue(CM_NODE *node, const WCHAR *name, ULONG chars, ULONG type, const void *data, ULONG length)
{
    NTSTATUS status = CmpLoadValues(node);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1, KI_TAG('C', 'm', 'V', 'd'));
    if (!copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (length)
        memcpy(copy, data, length);
    CM_VALUE *v = CmpFindValue(node, name, chars);
    /* the same type and data again changes nothing: no record, no new time, no notification. */
    if (v && v->Type == type && v->DataLength == length && (!length || !memcmp(v->Data, data, length))) {
        ExFreePool(copy);
        return STATUS_SUCCESS;
    }
    BOOLEAN created = v == nullptr;
    if (!v) {
        v = new_value(name, chars);
        if (!v) {
            ExFreePool(copy);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    LARGE_INTEGER changed = now();
    status = CmpJournalAppend(node, CM_JOURNAL_SET_VALUE, type, name, chars, data, length, changed);
    if (!NT_SUCCESS(status)) {
        if (created)
            ExFreePool(v);
        ExFreePool(copy);
        return status;
    }
    if (created) {
        CM_VALUE **tail = &node->Values;
        while (*tail)
            tail = &(*tail)->Next;
        *tail = v;
    } else {
        ExFreePool(v->Data);
    }
    v->Type = type;
    v->Data = copy;
    v->DataLength = length;
    v->Written = TRUE;
    node->LastWrite = changed;
    CmpNotifyChange(node, REG_NOTIFY_CHANGE_LAST_SET);
    return STATUS_SUCCESS;
}

NTSTATUS CmpDeleteValue(CM_NODE *node, const WCHAR *name, ULONG chars)
{
    NTSTATUS status = CmpLoadValues(node);
    if (!NT_SUCCESS(status))
        return status;
    for (CM_VALUE **link = &node->Values; *link; link = &(*link)->Next) {
        CM_VALUE *v = *link;
        if (compare_names(v->Name, v->NameLength, name, chars) == 0) {
            LARGE_INTEGER changed = now();
            status = CmpJournalAppend(node, CM_JOURNAL_DELETE_VALUE, 0, name, chars, nullptr, 0, changed);
            if (!NT_SUCCESS(status))
                return status;
            *link = v->Next;
            ExFreePool(v->Data);
            ExFreePool(v);
            node->LastWrite = changed;
            CmpNotifyChange(node, REG_NOTIFY_CHANGE_LAST_SET);
            return STATUS_SUCCESS;
        }
    }
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

/* the target, a \REGISTRY path, points into the value data. */
static BOOLEAN link_target(CM_NODE *node, PWCHAR *target, ULONG *chars)
{
    static const WCHAR name[] = L"SymbolicLinkValue";
    CmpLoadValues(node);
    CM_VALUE *v = CmpFindValue(node, name, RTL_NUMBER_OF(name) - 1);
    if (!v || v->Type != REG_LINK || v->DataLength < 2 * sizeof(WCHAR))
        return FALSE;
    *chars = v->DataLength / sizeof(WCHAR);
    *target = (PWCHAR)v->Data;
    while (*chars && (*target)[*chars - 1] == 0)
        (*chars)--;
    return TRUE;
}

/* ------------------------------------------------------------------ security */

static SD_MAPPING key_mapping(void)
{
    return CmKeyType->Init.GenericMapping;
}

static CM_HIVE *g_user_hive;
static CM_NODE *g_user_key, *g_machine_key;

static BOOLEAN node_is(const CM_NODE *node, PCWSTR name)
{
    ULONG chars = (ULONG)wcslen(name);
    return node && node->NameLength == chars && compare_names(node->Name, chars, name, chars) == 0;
}

/*
 * HKLM\Software\Classes\Installer and below, where the products of the installer are recorded. the user may write
 * there whatever his token's rights, unlike the machine keys that decide who may be elevated, as windows' own
 * installer keeps its bookkeeping under the user's own classes key for a per user install.
 */
static BOOLEAN in_installer_catalog(const CM_NODE *node)
{
    for (; node; node = node->Parent) {
        if (node_is(node, L"Installer") && node->Parent && node_is(node->Parent, L"Classes") && node->Parent->Parent &&
            node_is(node->Parent->Parent, L"SOFTWARE") && g_machine_key && node->Parent->Parent->Parent == g_machine_key)
            return TRUE;
    }
    return FALSE;
}

/* HKCU\Software\AppDataLow, writable by low integrity programs, like the LocalLow folder. */
static BOOLEAN is_low_integrity_key(const CM_NODE *node)
{
    return node_is(node, L"AppDataLow") && node->Parent && node_is(node->Parent, L"Software") &&
           node->Parent->Parent && node->Parent->Parent->Parent == g_user_key && g_user_key;
}

/*
 * a referenced descriptor: the one set on the key, else the hive's, else what the parent hands down. lock held.
 */
static NTSTATUS effective_sd(CM_NODE *node, SD_BLOB **out)
{
    if (node->Sd) {
        *out = SeSdReference(node->Sd);
        return STATUS_SUCCESS;
    }
    if (node->Hive && !(node->Flags & CM_NODE_SD_UNREADABLE)) {
        SD_BLOB *sd;
        if (NT_SUCCESS(CmpReadSecurity(node->Hive, node->Cell, &sd))) {
            /* the user hive was made for nobody in particular: like windows, the profile gives its user full access. */
            if (node->Hive == g_user_hive) {
                UCHAR user[28];
                SD_BLOB *owned;
                MimeUserSid(user);
                if (NT_SUCCESS(SeSdAppendAllowAce(sd, user, 0xF003F, 0x2 /* container inherit */, &owned))) {
                    SeSdDereference(sd);
                    sd = owned;
                }
            }
            node->Sd = sd;
            *out = SeSdReference(sd);
            return STATUS_SUCCESS;
        }
        node->Flags |= CM_NODE_SD_UNREADABLE;
    }
    if (!node->Parent)
        return SeSdSystemDefault(key_mapping(), TRUE, out);
    SD_BLOB *parent;
    NTSTATUS status = effective_sd(node->Parent, &parent);
    if (!NT_SUCCESS(status))
        return status;
    status = SeSdDerive(parent, key_mapping(), TRUE, out);
    SeSdDereference(parent);
    if (NT_SUCCESS(status) && in_installer_catalog(node)) {
        SD_BLOB *open_to_users;
        if (NT_SUCCESS(SeSdAppendAllowAce(*out, SeSidAuthenticatedUsers, 0x3003F, 0, &open_to_users))) {
            SeSdDereference(*out);
            *out = open_to_users;
        }
    }
    if (NT_SUCCESS(status) && is_low_integrity_key(node)) {
        SD_BLOB *labelled;
        if (NT_SUCCESS(SeSdAddInheritedLabel(*out, 0x1000, &labelled))) {
            SeSdDereference(*out);
            *out = labelled;
        }
    }
    return status;
}

NTSTATUS CmpEffectiveSd(CM_NODE *node, SD_BLOB **out)
{
  return effective_sd(node, out);
}

/* journaled first. lock held. */
static NTSTATUS store_sd(CM_NODE *node, SD_BLOB *sd)
{
    LARGE_INTEGER changed = now();
    NTSTATUS status = CmpJournalAppend(node, CM_JOURNAL_SET_SECURITY, 0, nullptr, 0, sd->Data, sd->Length, changed);
    if (!NT_SUCCESS(status))
        return status;
    SD_BLOB *old = node->Sd;
    node->Sd = SeSdReference(sd);
    node->LastWrite = changed;
    SeSdDereference(old);
    CmpNotifyChange(node, REG_NOTIFY_CHANGE_ATTRIBUTES | REG_NOTIFY_CHANGE_SECURITY);
    return STATUS_SUCCESS;
}

/*
 * follows links. path is a writable buffer of MAX_PATH_CHARS characters. lock held.
 */
static NTSTATUS walk(CM_NODE *start, PWCHAR path, ULONG len, ULONG attributes, CM_PARSE_CONTEXT *create,
                     CM_NODE **out)
{
    /* creating a key directly under a handle's key depends on the handle's access. */
    CM_NODE *node = start;
    ULONG pos = 0;
    int reparse = 0;
    for (;;) {
        if (node->Flags & CM_NODE_DELETED)
            return STATUS_KEY_DELETED;
        while (pos < len && path[pos] == '\\')
            pos++;
        if (pos >= len)
            break;
        ULONG begin = pos;
        while (pos < len && path[pos] != '\\')
            pos++;
        ULONG chars = pos - begin;
        BOOLEAN last = true;
        for (ULONG i = pos; i < len; i++)
            if (path[i] != '\\')
                last = false;
        if (chars > 255)
            return STATUS_OBJECT_NAME_INVALID;
        for (ULONG i = begin; i < pos; i++)
            if (!path[i])
                return STATUS_OBJECT_NAME_INVALID;
        NTSTATUS status = CmpLoadChildren(node);
        if (!NT_SUCCESS(status))
            return status;
        CM_NODE *child = CmpFindChild(node, path + begin, chars);
        BOOLEAN view_container = create && create->ViewContainer &&
                                 compare_names(path + begin, chars, L"Wow6432Node", 11) == 0;
        if (view_container)
            create->ViewContainer = FALSE;
        if (!child) {
            if (!create || !create->Create || (!last && !create->Kernel && !view_container))
                return STATUS_OBJECT_NAME_NOT_FOUND;
            if (!create->Kernel && node_is_readonly_or_locked(node))
                return STATUS_ACCESS_DENIED;
            ULONG flags = 0;
            if ((create->Options & REG_OPTION_VOLATILE) ||
                (create->Kernel && !create->Replay && (node->Flags & CM_NODE_VOLATILE)))
                flags |= CM_NODE_VOLATILE;
            else if ((node->Flags & CM_NODE_VOLATILE) && node != CmpRoot)
                return STATUS_CHILD_MUST_BE_VOLATILE;
            flags |= node->Flags & CM_NODE_APP_HIVE;
            if (last && (create->Options & REG_OPTION_CREATE_LINK))
                flags |= CM_NODE_LINK;
            /* the parent's descriptor must grant KEY_CREATE_SUB_KEY, whatever rights the handle to it holds. */
            if (create->Check) {
                SD_BLOB *parent_sd;
                status = effective_sd(node, &parent_sd);
                if (NT_SUCCESS(status)) {
                    ACCESS_MASK unused;
                    status = SeCheckAccess(parent_sd, key_mapping(), KEY_CREATE_SUB_KEY_, 0,
                                           (create->Options & REG_OPTION_BACKUP_RESTORE_) ? SE_ACCESS_BACKUP_INTENT : 0,
                                           &unused);
                    SeSdDereference(parent_sd);
                }
                if (!NT_SUCCESS(status))
                    return status;
            }
            /* the new key's descriptor is worked out first, so a refusal creates nothing. */
            SD_BLOB *sd = nullptr;
            if (last && !create->Replay && !create->Kernel && (create->Creator || !SeSdSubjectIsDefault())) {
                SD_BLOB *parent_sd;
                status = effective_sd(node, &parent_sd);
                if (NT_SUCCESS(status)) {
                    status = SeSdAssign(parent_sd, create->Creator, key_mapping(), TRUE, create->Mode, &sd);
                    SeSdDereference(parent_sd);
                }
                if (!NT_SUCCESS(status))
                    return status;
            }
            status = create_child(node, path + begin, chars, flags, &child);
            if (NT_SUCCESS(status) && sd)
                status = store_sd(child, sd);
            if (sd)
                SeSdDereference(sd);
            if (!NT_SUCCESS(status))
                return status;
            if (last)
                create->Disposition = REG_CREATED_NEW_KEY;
            node = child;
            continue;
        }
        PWCHAR target;
        ULONG target_chars;
        if ((child->Flags & CM_NODE_LINK) && !(last && (attributes & OBJ_OPENLINK)) &&
            link_target(child, &target, &target_chars)) {
            static const WCHAR prefix[] = L"\\REGISTRY";
            ULONG p = RTL_NUMBER_OF(prefix) - 1;
            if (++reparse > MAX_REPARSE || target_chars < p || compare_names(target, p, prefix, p) != 0)
                return STATUS_OBJECT_NAME_NOT_FOUND;
            ULONG rest = len - pos;
            if (target_chars - p + rest >= MAX_PATH_CHARS)
                return STATUS_NAME_TOO_LONG;
            memmove(path + target_chars - p, path + pos, rest * sizeof(WCHAR));
            memcpy(path, target + p, (target_chars - p) * sizeof(WCHAR));
            len = target_chars - p + rest;
            pos = 0;
            node = CmpRoot;
            continue;
        }
        node = child;
    }
    if (create && create->Disposition == 0)
        create->Disposition = REG_OPENED_EXISTING_KEY;
    *out = node;
    return STATUS_SUCCESS;
}

CM_NODE *CmpOpenPath(PCWSTR path, BOOLEAN create)
{
    static const WCHAR prefix[] = L"\\REGISTRY";
    ULONG len = (ULONG)wcslen(path), p = RTL_NUMBER_OF(prefix) - 1;
    if (len < p || compare_names(path, p, prefix, p) != 0 || len >= MAX_PATH_CHARS)
        return nullptr;
    PWCHAR buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, MAX_PATH_CHARS * sizeof(WCHAR), KI_TAG('C', 'm', 'P', 't'));
    if (!buffer)
        return nullptr;
    memcpy(buffer, path + p, (len - p) * sizeof(WCHAR));
    CM_PARSE_CONTEXT ctx = {create, TRUE, 0, 0};
    CM_NODE *node = nullptr;
    if (!NT_SUCCESS(walk(CmpRoot, buffer, len - p, 0, &ctx, &node)))
        node = nullptr;
    ExFreePool(buffer);
    return node;
}

/* ------------------------------------------------------------------ objects */

static NTSTATUS new_body(CM_NODE *node, PVOID *out)
{
    CM_KEY_BODY *body;
    NTSTATUS status = ObCreateObject(CmKeyType, nullptr, KernelMode, sizeof(*body), (PVOID *)&body);
    if (NT_SUCCESS(status)) {
        memset(body, 0, sizeof(*body));
        body->Node = node;
        PEPROCESS proc = PsCurrentProcess();
        body->OwnerPid = proc ? proc->UniqueProcessId : nullptr;
        if (CmpOpenKeysReady) {
            KIRQL irql;
            KeAcquireSpinLock(&CmpOpenKeysLock, &irql);
            InsertTailList(&CmpOpenKeys, &body->OpenLinks);
            KeReleaseSpinLock(&CmpOpenKeysLock, irql);
        }
        *out = body;
    }
    return status;
}

static NTSTATUS key_parse(PVOID object, PVOID type, ULONG attributes, PUNICODE_STRING complete,
                          PUNICODE_STRING remaining, PVOID context, PVOID *found)
{
    if (type && type != CmKeyType)
        return STATUS_OBJECT_TYPE_MISMATCH;
    ULONG len = remaining->Length / sizeof(WCHAR);
    if (len >= MAX_PATH_CHARS)
        return STATUS_NAME_TOO_LONG;
    PWCHAR path = ExAllocatePool2(POOL_FLAG_NON_PAGED, MAX_PATH_CHARS * sizeof(WCHAR), KI_TAG('C', 'm', 'P', 't'));
    if (!path)
        return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(path, remaining->Buffer, len * sizeof(WCHAR));
    CM_NODE *node;
    CM_PARSE_CONTEXT *ctx = context;
    ExAcquireFastMutex(&CmpLock);
    CM_KEY_BODY *root = object;
    CM_NODE *start = root->Node;
    if (!start && root->Tx && root->Tx->State == CM_TX_COMMITTED &&
        root->TxKey && !root->TxKey->Deleted) {
      start = root->TxKey->RealNode;
    }
    if (!start) {
      CmpUnlock();
      ExFreePool(path);
      return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    ULONG view = root->RegistryView;
    BOOLEAN physical = root->PhysicalView;
    NTSTATUS status = STATUS_SUCCESS;
    /* an empty name is the key the handle is to, whatever view it asks. measured on windows. */
    if (ctx && ctx->SelectView && len) {
        if (ctx->RegistryView)
            view = ctx->RegistryView;
        /*
         * a 32-bit program has no view of its own here: its wow64 writes Wow6432Node into the paths and asks for the
         * keys by name, with calls of its own that must reach the keys as written. a view is asked with the flags.
         */
        if (!view)
            view = 64;
        status = CmpMapRegistryView(root, view, path, &len, MAX_PATH_CHARS, &start, &physical, &ctx->ViewContainer);
    }
    if (NT_SUCCESS(status))
        status = walk(start, path, len, attributes, context, &node);
    /*
     * an existing key is checked against its descriptor; a key the program just made is its own. one opened for backup
     * or restore gets what the privileges held give whatever is asked and whatever the descriptor says, and is refused
     * without them.
     */
    if (NT_SUCCESS(status) && ctx && ctx->Check && ctx->Disposition != REG_CREATED_NEW_KEY &&
        (ctx->Options & REG_OPTION_BACKUP_RESTORE_)) {
        ctx->Granted = 0;
        if (SepSinglePrivilegeCheck(SE_BACKUP_PRIVILEGE, ctx->Mode))
            ctx->Granted |= KEY_BACKUP_RIGHTS | ACCESS_SYSTEM_SECURITY;
        if (SepSinglePrivilegeCheck(SE_RESTORE_PRIVILEGE, ctx->Mode))
            ctx->Granted |= KEY_RESTORE_RIGHTS | ACCESS_SYSTEM_SECURITY;
        if (ctx->Granted)
            ctx->Checked = TRUE;
        else
            status = STATUS_ACCESS_DENIED;
    } else if (NT_SUCCESS(status) && ctx && ctx->Check && ctx->Disposition != REG_CREATED_NEW_KEY) {
        SD_BLOB *sd;
        status = effective_sd(node, &sd);
        if (NT_SUCCESS(status)) {
            /* the wow64 view flags are not rights, the descriptor knows nothing of them. */
            status = SeCheckAccess(sd, key_mapping(), ctx->Access & ~(ACCESS_MASK)(KEY_WOW64_64KEY_ | KEY_WOW64_32KEY_), 0,
                                   (ctx->Options & REG_OPTION_BACKUP_RESTORE_) ? SE_ACCESS_BACKUP_INTENT : 0, &ctx->Granted);
            SeSdDereference(sd);
            /* a key asked for its system list without the security privilege is denied, not refused the privilege. */
            if (status == STATUS_PRIVILEGE_NOT_HELD)
                status = STATUS_ACCESS_DENIED;
        }
        if (NT_SUCCESS(status))
            ctx->Checked = TRUE;
    }
    CmpUnlock();
    ExFreePool(path);
    if (NT_SUCCESS(status)) {
        status = new_body(node, found);
        if (NT_SUCCESS(status)) {
            /*
             * a key takes the tags and the view of the handle it was opened from. the view flags of the access only
             * pick the key of this open: kernelbase gives the handle its view with the tags afterwards, and a handle
             * RtlOpenCurrentUser opens with them has none. measured on windows.
             */
            ((CM_KEY_BODY *)*found)->RegistryView = root->RegistryView;
            ((CM_KEY_BODY *)*found)->PhysicalView = physical;
            ((CM_KEY_BODY *)*found)->HandleTags = root->HandleTags;
        }
    }
    return status;
}

/* the last handle ends the change notifications waiting on it. */
static void key_close(PEPROCESS process, PVOID object, ULONG handle_count)
{
    (void)process;
    if (handle_count <= 1) {
        if (CmpCallbacksPresent()) {
            REG_DELETE_KEY_INFO pre = {.Object = object};
            CM_CALL_STATE state = {};
            CmpCallPreCallback(REG_NT_KEY_HANDLE_CLOSE, &pre, &pre.CallContext, object, &pre.ObjectContext, &state);
            CmpCallPostCallback(REG_NT_POST_KEY_HANDLE_CLOSE, object, STATUS_SUCCESS, &pre, &state);
        }
        CmpNotifyClose(object);
    }
}

static void key_delete_body(PVOID object)
{
    CmpNotifyDelete(object);
    CM_KEY_BODY *body = object;
    if (CmpOpenKeysReady && body->OpenLinks.Flink) {
      KIRQL irql;
      KeAcquireSpinLock(&CmpOpenKeysLock, &irql);
      RemoveEntryList(&body->OpenLinks);
      body->OpenLinks.Flink = nullptr;
      body->OpenLinks.Blink = nullptr;
      KeReleaseSpinLock(&CmpOpenKeysLock, irql);
    }
    if (body->Tx) {
      ObDereferenceObject(body->Tx);
      body->Tx = nullptr;
      body->TxKey = nullptr;
    }
    if (body->CallbackName)
        ExFreePool(body->CallbackName);
    CmpDropObjectContexts(object);
}

NTSTATUS CmpReferenceKeyByName(POBJECT_ATTRIBUTES attributes, KPROCESSOR_MODE mode, ACCESS_MASK access,
                               CM_KEY_BODY **body)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = ObCaptureObjectAttributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    oa.Attributes |= OBJ_KERNEL_HANDLE;
    CM_PARSE_CONTEXT ctx = {FALSE, FALSE, 0, 0};
    ctx.Mode = mode;
    ctx.SelectView = mode == UserMode || (access & (KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_));
    ctx.RegistryView = access & KEY_WOW64_32KEY_ ? 32 : access & KEY_WOW64_64KEY_ ? 64 : 0;
    if ((access & (KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_)) == (KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_)) {
        KiFreeCapturedString(&name);
        return STATUS_INVALID_PARAMETER;
    }
    access &= ~(ACCESS_MASK)(KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_);
    HANDLE h;
    status = ObOpenObjectByName(&oa, CmKeyType, mode, nullptr, access, &ctx, &h);
    KiFreeCapturedString(&name);
    if (!NT_SUCCESS(status))
        return status;
    status = ObReferenceHandle(h, CmKeyType, KernelMode, (PVOID *)body, nullptr);
    ObCloseHandle(h, KernelMode);
    return status;
}

static NTSTATUS key_get_security(PVOID object, PVOID *blob)
{
  BOOLEAN do_cb = CmpCallbacksPresent() && CmpLock.Owner != KiCurrentThread();
  ULONG sec_info = 0x7u;
  ULONG sd_len = 0;
  REG_QUERY_KEY_SECURITY_INFO pre = {
    .Object = object,
    .SecurityInformation = &sec_info,
    .SecurityDescriptor = nullptr,
    .Length = &sd_len,
  };
  CM_CALL_STATE cb_state = {};
  if (do_cb) {
    NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_QUERY_KEY_SECURITY, &pre,
                                         &pre.CallContext, object,
                                         &pre.ObjectContext, &cb_state);
    if (cb_pre == STATUS_CALLBACK_BYPASS_) {
      NTSTATUS st = STATUS_SUCCESS;
      if (pre.SecurityDescriptor && sd_len)
        st = SeSdCapture(pre.SecurityDescriptor, KernelMode, (SD_BLOB **)blob);
      NTSTATUS post = CmpCallPostCallback(REG_NT_POST_QUERY_KEY_SECURITY,
                                          object, st, &pre, &cb_state);
      if (NT_SUCCESS(st) && !NT_SUCCESS(post) && *blob) {
        SeSdDereference(*blob);
        *blob = nullptr;
      }
      return post;
    }
    if (!NT_SUCCESS(cb_pre)) {
      return CmpCallPostCallback(REG_NT_POST_QUERY_KEY_SECURITY, object,
                                 cb_pre, &pre, &cb_state);
    }
  }
  CM_KEY_BODY *body = object;
  ExAcquireFastMutex(&CmpLock);
  CM_NODE *node = body->Node;
  NTSTATUS status;
  if (body->Tx && body->Tx->State == CM_TX_ACTIVE && body->TxKey) {
    if (body->TxKey->Deleted) {
      status = STATUS_KEY_DELETED;
    }
    else if (body->TxKey->Sd) {
      *blob = SeSdReference(body->TxKey->Sd);
      status = STATUS_SUCCESS;
    }
    else if (body->TxKey->RealNode) {
      status = (body->TxKey->RealNode->Flags & CM_NODE_DELETED)
                 ? STATUS_KEY_DELETED
                 : effective_sd(body->TxKey->RealNode, (SD_BLOB **)blob);
    }
    else {
      CM_NODE *rp = body->TxKey->RealParent;
      for (CM_TX_KEY *p = body->TxKey->ParentTx; p && !rp; p = p->ParentTx)
        rp = p->RealNode ? p->RealNode : p->RealParent;
      status = rp ? effective_sd(rp, (SD_BLOB **)blob)
                  : SeSdSystemDefault(key_mapping(), TRUE, (SD_BLOB **)blob);
    }
  }
  else {
    if (!node && body->Tx && body->Tx->State == CM_TX_COMMITTED && body->TxKey)
      node = body->TxKey->RealNode;
    status = (!node || (node->Flags & CM_NODE_DELETED))
               ? STATUS_KEY_DELETED
               : effective_sd(node, (SD_BLOB **)blob);
  }
  CmpUnlock();
  if (do_cb) {
    if (NT_SUCCESS(status) && *blob) {
      SD_BLOB *sd = *blob;
      pre.SecurityDescriptor = sd->Data;
      sd_len = sd->Length;
    }
    NTSTATUS post = CmpCallPostCallback(REG_NT_POST_QUERY_KEY_SECURITY, object,
                                        status, &pre, &cb_state);
    if (NT_SUCCESS(status) && !NT_SUCCESS(post) && *blob) {
      SeSdDereference(*blob);
      *blob = nullptr;
    }
    status = post;
  }
  return status;
}

static NTSTATUS key_put_security(PVOID object, PVOID blob)
{
  BOOLEAN do_cb = CmpCallbacksPresent() && CmpLock.Owner != KiCurrentThread();
  ULONG sec_info = 0x7u;
  SD_BLOB *sd = blob;
  REG_SET_KEY_SECURITY_INFO pre = {
    .Object = object,
    .SecurityInformation = &sec_info,
    .SecurityDescriptor = sd ? sd->Data : nullptr,
  };
  CM_CALL_STATE cb_state = {};
  if (do_cb) {
    NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_SET_KEY_SECURITY, &pre,
                                         &pre.CallContext, object,
                                         &pre.ObjectContext, &cb_state);
    if (cb_pre == STATUS_CALLBACK_BYPASS_) {
      return CmpCallPostCallback(REG_NT_POST_SET_KEY_SECURITY, object,
                                 STATUS_SUCCESS, &pre, &cb_state);
    }
    if (!NT_SUCCESS(cb_pre)) {
      return CmpCallPostCallback(REG_NT_POST_SET_KEY_SECURITY, object, cb_pre,
                                 &pre, &cb_state);
    }
  }
  CM_KEY_BODY *body = object;
  ExAcquireFastMutex(&CmpLock);
  NTSTATUS status;
  if (body->Tx && body->Tx->State == CM_TX_ACTIVE && body->TxKey) {
    if (body->TxKey->Deleted) {
      status = STATUS_KEY_DELETED;
    }
    else if (body->TxKey->RealNode &&
             node_is_readonly_or_locked(body->TxKey->RealNode)) {
      status = STATUS_ACCESS_DENIED;
    }
    else {
      SD_BLOB *old = body->TxKey->Sd;
      body->TxKey->Sd = SeSdReference(blob);
      body->TxKey->LastWrite = now();
      SeSdDereference(old);
      status = STATUS_SUCCESS;
    }
  }
  else if (body->Tx && body->Tx->State == CM_TX_ABORTED) {
    status = STATUS_TRANSACTION_NOT_ACTIVE;
  }
  else {
    CM_NODE *node = body->Node;
    if (!node && body->Tx && body->Tx->State == CM_TX_COMMITTED && body->TxKey)
      node = body->TxKey->RealNode;
    if (!node || (node->Flags & CM_NODE_DELETED))
      status = STATUS_KEY_DELETED;
    else if (node_is_readonly_or_locked(node))
      status = STATUS_ACCESS_DENIED;
    else
      status = store_sd(node, blob);
  }
  CmpUnlock();
  if (do_cb)
    status = CmpCallPostCallback(REG_NT_POST_SET_KEY_SECURITY, object, status,
                                 &pre, &cb_state);
  return status;
}

static NTSTATUS lock_key_tx_for(HANDLE handle, ACCESS_MASK access,
                                BOOLEAN for_write, CM_KEY_BODY **body,
                                CM_NODE **node, CM_TX_KEY **txk, PCSTR service)
{
  NTSTATUS status = ObReferenceHandleAccess(
    handle, access, CmKeyType, KeGetPreviousMode(), (PVOID *)body, service);
  if (!NT_SUCCESS(status))
    return status;

  ExAcquireFastMutex(&CmpLock);
  CM_KEY_BODY *b = *body;
  *node = nullptr;
  *txk = nullptr;

  if (b->Tx) {
    CM_TX_KEY *tk = b->TxKey;
    if (b->Tx->State == CM_TX_ACTIVE) {
      if (!tk || tk->Deleted ||
          (tk->RealNode && (tk->RealNode->Flags & CM_NODE_DELETED))) {
        CmpUnlock();
        ObDereferenceObject(b);
        return STATUS_KEY_DELETED;
      }
      *node = tk->RealNode;
      *txk = tk;
      return STATUS_SUCCESS;
    }
    if (b->Tx->State == CM_TX_COMMITTED) {
      if (!tk || tk->Deleted || !tk->RealNode ||
          (tk->RealNode->Flags & CM_NODE_DELETED)) {
        CmpUnlock();
        ObDereferenceObject(b);
        return STATUS_KEY_DELETED;
      }
      *node = tk->RealNode;
      return STATUS_SUCCESS;
    }
    if (for_write) {
      CmpUnlock();
      ObDereferenceObject(b);
      return STATUS_TRANSACTION_NOT_ACTIVE;
    }
    if (!tk || tk->Created || !tk->RealNode ||
        (tk->RealNode->Flags & CM_NODE_DELETED)) {
      CmpUnlock();
      ObDereferenceObject(b);
      return STATUS_KEY_DELETED;
    }
    *node = tk->RealNode;
    return STATUS_SUCCESS;
  }

  *node = b->Node;
  if (!(*node) || ((*node)->Flags & CM_NODE_DELETED)) {
    CmpUnlock();
    ObDereferenceObject(b);
    return STATUS_KEY_DELETED;
  }

  return STATUS_SUCCESS;
}

#define lock_key_tx(handle, access, for_write, body, node, txk) \
  lock_key_tx_for(handle, access, for_write, body, node, txk, __func__)

static void unlock_key(CM_KEY_BODY *body)
{
    CmpUnlock();
    ObDereferenceObject(body);
}

/* ------------------------------------------------------------------ output */

/* copies a fixed header and variable data out, following the windows partial copy rules. */
typedef struct OUT_BUFFER {
    PUCHAR Buffer;
    ULONG Size;
    ULONG Used;
} OUT_BUFFER;

static BOOLEAN out_init(OUT_BUFFER *o, ULONG size)
{
    o->Buffer = ExAllocatePool2(POOL_FLAG_NON_PAGED, size ? size : 1, KI_TAG('C', 'm', 'O', 'u'));
    o->Size = size;
    o->Used = 0;
    return o->Buffer != nullptr;
}

static NTSTATUS out_finish(OUT_BUFFER *o, ULONG fixed, PVOID user, ULONG length, PULONG returned)
{
    NTSTATUS status = STATUS_SUCCESS;
    if (returned)
        status = KiCopyToUser(returned, &o->Used, sizeof(ULONG));
    if (NT_SUCCESS(status)) {
        if (length < fixed)
            status = STATUS_BUFFER_TOO_SMALL;
        else if (length < o->Used)
            status = NT_SUCCESS(KiCopyToUser(user, o->Buffer, length)) ? STATUS_BUFFER_OVERFLOW : STATUS_ACCESS_VIOLATION;
        else
            status = KiCopyToUser(user, o->Buffer, o->Used);
    }
    ExFreePool(o->Buffer);
    return status;
}

#define KeyBasicInformation 0
#define KeyNodeInformation 1
#define KeyFullInformation 2
#define KeyNameInformation 3
#define KeyCachedInformation 4
#define KeyFlagsInformation 5
#define KeyValueBasicInformation 0
#define KeyValueFullInformation 1
#define KeyValuePartialInformation 2
#define KeyValueFullInformationAlign64 3
#define KeyValuePartialInformationAlign64 4

ULONG CmpFullPath(CM_NODE *node, PWCHAR out, ULONG capacity)
{
    ULONG len = 0;
    for (CM_NODE *n = node; n; n = n->Parent)
        len += 1 + n->NameLength;
    if (len > capacity)
        return len;
    ULONG pos = len;
    for (CM_NODE *n = node; n; n = n->Parent) {
        pos -= n->NameLength;
        memcpy(out + pos, n->Name, n->NameLength * sizeof(WCHAR));
        out[--pos] = '\\';
    }
    return len;
}

static ULONG tx_full_path(CM_TX_KEY *tk, PWCHAR out, ULONG capacity)
{
  ULONG len = 0;
  CM_NODE *base = nullptr;

  for (CM_TX_KEY *k = tk; k; k = k->ParentTx) {
    if (!k->Created && !k->Renamed && k->RealNode) {
      base = k->RealNode;
      break;
    }
    len += 1u + k->NameLength;
    if (!k->ParentTx) {
      base = k->RealParent ? k->RealParent
                           : (k->RealNode ? k->RealNode->Parent : nullptr);
      break;
    }
  }

  ULONG base_len = base ? CmpFullPath(base, nullptr, 0) : 0;
  ULONG total = base_len + len;
  if (total > capacity)
    return total;

  if (base)
    CmpFullPath(base, out, base_len);

  ULONG pos = total;
  for (CM_TX_KEY *k = tk; k; k = k->ParentTx) {
    if (!k->Created && !k->Renamed && k->RealNode)
      break;
    pos -= k->NameLength;
    if (k->NameLength)
      memcpy(out + pos, k->Name, k->NameLength * sizeof(WCHAR));
    out[--pos] = '\\';
    if (!k->ParentTx)
      break;
  }

  return total;
}

ULONG CmQueryKeyObjectName(PVOID key, PWCHAR out, ULONG capacity)
{
  CM_KEY_BODY *body = key;
  if (!body || (!body->Node && !body->TxKey))
    return 0;
  BOOLEAN do_cb = CmpCallbacksPresent() &&
                  CmpLock.Owner != KiCurrentThread() && out && capacity &&
                  capacity <= 0x7FFFu;
  PUNICODE_STRING name_info = nullptr;
  ULONG buf_len = 0;
  ULONG ret_len = 0;
  if (do_cb) {
    buf_len = sizeof(UNICODE_STRING) + capacity * sizeof(WCHAR);
    name_info = ExAllocatePool2(POOL_FLAG_PAGED, buf_len,
                                KI_TAG('C', 'm', 'Q', 'n'));
    if (name_info) {
      name_info->Length = 0;
      name_info->MaximumLength = (USHORT)(capacity * sizeof(WCHAR));
      name_info->Buffer = (PWCHAR)(name_info + 1);
    }
    else {
      do_cb = FALSE;
    }
  }
  REG_QUERY_KEY_NAME_INFO pre = {
    .Object = key,
    .ObjectNameInfo = name_info,
    .Length = buf_len,
    .ReturnLength = &ret_len,
  };
  CM_CALL_STATE cb_state = {};
  if (do_cb) {
    NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_QUERY_KEY_NAME, &pre,
                                         &pre.CallContext, key,
                                         &pre.ObjectContext, &cb_state);
    if (cb_pre == STATUS_CALLBACK_BYPASS_) {
      ULONG chars = name_info->Length / sizeof(WCHAR);
      ULONG copy = chars < capacity ? chars : capacity;
      if (copy && name_info->Buffer)
        memcpy(out, name_info->Buffer, copy * sizeof(WCHAR));
      NTSTATUS post = CmpCallPostCallback(REG_NT_POST_QUERY_KEY_NAME, key,
                                          STATUS_SUCCESS, &pre, &cb_state);
      ExFreePool(name_info);
      return NT_SUCCESS(post) ? chars : 0;
    }
    if (!NT_SUCCESS(cb_pre)) {
      CmpCallPostCallback(REG_NT_POST_QUERY_KEY_NAME, key, cb_pre, &pre,
                          &cb_state);
      ExFreePool(name_info);
      return 0;
    }
  }
  ULONG chars = body->TxKey && body->Tx && body->Tx->State == CM_TX_ACTIVE
                  ? tx_full_path(body->TxKey, out, capacity)
                  : CmpFullPath(body->Node ? body->Node : body->TxKey->RealNode,
                                out, capacity);
  if (do_cb) {
    ULONG copy = chars < capacity ? chars : capacity;
    if (copy)
      memcpy(name_info->Buffer, out, copy * sizeof(WCHAR));
    name_info->Length = (USHORT)(copy * sizeof(WCHAR));
    ret_len = sizeof(UNICODE_STRING) + (chars + 1) * sizeof(WCHAR);
    NTSTATUS post = CmpCallPostCallback(
        REG_NT_POST_QUERY_KEY_NAME, key,
        chars <= capacity ? STATUS_SUCCESS : STATUS_BUFFER_OVERFLOW, &pre,
        &cb_state);
    ExFreePool(name_info);
    if (!NT_SUCCESS(post))
      return 0;
  }
  return chars;
}

typedef struct KEY_STATS {
    ULONG SubKeys, MaxNameLen, Values, MaxValueNameLen, MaxValueDataLen;
} KEY_STATS;

static void key_stats(CM_NODE *node, KEY_STATS *s)
{
    memset(s, 0, sizeof(*s));
    CmpLoadChildren(node);
    CmpLoadValues(node);
    for (CM_NODE *c = node->Child; c; c = c->Next) {
        s->SubKeys++;
        if (c->NameLength * sizeof(WCHAR) > s->MaxNameLen)
            s->MaxNameLen = c->NameLength * sizeof(WCHAR);
    }
    for (CM_VALUE *v = node->Values; v; v = v->Next) {
        s->Values++;
        if (v->NameLength * sizeof(WCHAR) > s->MaxValueNameLen)
            s->MaxValueNameLen = v->NameLength * sizeof(WCHAR);
        if (v->DataLength > s->MaxValueDataLen)
            s->MaxValueDataLen = v->DataLength;
    }
}

static void put32(PUCHAR p, ULONG v)
{
    memcpy(p, &v, 4);
}

static NTSTATUS key_info(CM_NODE *node, ULONG klass, OUT_BUFFER *o, ULONG *fixed)
{
    ULONG name_bytes = node->NameLength * sizeof(WCHAR);
    KEY_STATS s;
    switch (klass) {
    case KeyBasicInformation:
        *fixed = 16;
        if (!out_init(o, 16 + name_bytes))
            return STATUS_INSUFFICIENT_RESOURCES;
        memcpy(o->Buffer, &node->LastWrite, 8);
        put32(o->Buffer + 8, 0);
        put32(o->Buffer + 12, name_bytes);
        memcpy(o->Buffer + 16, node->Name, name_bytes);
        o->Used = 16 + name_bytes;
        return STATUS_SUCCESS;
    case KeyNodeInformation:
        *fixed = 24;
        if (!out_init(o, 24 + name_bytes))
            return STATUS_INSUFFICIENT_RESOURCES;
        memcpy(o->Buffer, &node->LastWrite, 8);
        put32(o->Buffer + 8, 0);
        put32(o->Buffer + 12, 0xFFFFFFFF); /* no class */
        put32(o->Buffer + 16, 0);
        put32(o->Buffer + 20, name_bytes);
        memcpy(o->Buffer + 24, node->Name, name_bytes);
        o->Used = 24 + name_bytes;
        return STATUS_SUCCESS;
    case KeyFullInformation:
    case KeyCachedInformation:
        key_stats(node, &s);
        *fixed = klass == KeyFullInformation ? 44 : 40;
        if (!out_init(o, *fixed))
            return STATUS_INSUFFICIENT_RESOURCES;
        memcpy(o->Buffer, &node->LastWrite, 8);
        put32(o->Buffer + 8, 0);
        if (klass == KeyFullInformation) {
            ULONG f[] = {0xFFFFFFFF, 0, s.SubKeys, s.MaxNameLen, 0, s.Values, s.MaxValueNameLen, s.MaxValueDataLen};
            memcpy(o->Buffer + 12, f, sizeof(f));
        } else {
            ULONG f[] = {s.SubKeys, s.MaxNameLen, s.Values, s.MaxValueNameLen, s.MaxValueDataLen, name_bytes};
            memcpy(o->Buffer + 12, f, sizeof(f));
        }
        o->Used = *fixed;
        return STATUS_SUCCESS;
    case KeyFlagsInformation:
        /* the wow64, key and control flags, none of them set on a plain key. */
        *fixed = 12;
        if (!out_init(o, 12))
            return STATUS_INSUFFICIENT_RESOURCES;
        memset(o->Buffer, 0, 12);
        o->Used = 12;
        return STATUS_SUCCESS;
    case KeyNameInformation: {
        *fixed = 4;
        ULONG chars = CmpFullPath(node, nullptr, 0);
        if (!out_init(o, 4 + chars * sizeof(WCHAR)))
            return STATUS_INSUFFICIENT_RESOURCES;
        CmpFullPath(node, (PWCHAR)(o->Buffer + 4), chars);
        put32(o->Buffer, chars * sizeof(WCHAR));
        o->Used = 4 + chars * sizeof(WCHAR);
        return STATUS_SUCCESS;
    }
    default:
        return STATUS_INVALID_PARAMETER;
    }
}

static NTSTATUS value_info_raw(const WCHAR *name, ULONG name_chars, ULONG type,
                               const UCHAR *val_data, ULONG data_len,
                               ULONG klass, OUT_BUFFER *o, ULONG *fixed)
{
    ULONG name_bytes = name_chars * sizeof(WCHAR);
    switch (klass) {
    case KeyValueBasicInformation:
        *fixed = 12;
        if (!out_init(o, 12 + name_bytes))
            return STATUS_INSUFFICIENT_RESOURCES;
        put32(o->Buffer, 0);
        put32(o->Buffer + 4, type);
        put32(o->Buffer + 8, name_bytes);
        if (name_bytes)
            memcpy(o->Buffer + 12, name, name_bytes);
        o->Used = 12 + name_bytes;
        return STATUS_SUCCESS;
    case KeyValueFullInformation:
    case KeyValueFullInformationAlign64: {
        *fixed = 20;
        ULONG align = klass == KeyValueFullInformation && PspIsWow64Process(PsCurrentProcess()) ? 4 : 8;
        ULONG data = (20 + name_bytes + align - 1) & ~(align - 1);
        if (!out_init(o, data + data_len))
            return STATUS_INSUFFICIENT_RESOURCES;
        memset(o->Buffer, 0, data);
        put32(o->Buffer + 4, type);
        put32(o->Buffer + 8, data);
        put32(o->Buffer + 12, data_len);
        put32(o->Buffer + 16, name_bytes);
        if (name_bytes)
            memcpy(o->Buffer + 20, name, name_bytes);
        if (data_len)
            memcpy(o->Buffer + data, val_data, data_len);
        o->Used = data + data_len;
        return STATUS_SUCCESS;
    }
    case KeyValuePartialInformation:
        *fixed = 12;
        if (!out_init(o, 12 + data_len))
            return STATUS_INSUFFICIENT_RESOURCES;
        put32(o->Buffer, 0);
        put32(o->Buffer + 4, type);
        put32(o->Buffer + 8, data_len);
        if (data_len)
            memcpy(o->Buffer + 12, val_data, data_len);
        o->Used = 12 + data_len;
        return STATUS_SUCCESS;
    case KeyValuePartialInformationAlign64:
        *fixed = 8;
        if (!out_init(o, 8 + data_len))
            return STATUS_INSUFFICIENT_RESOURCES;
        put32(o->Buffer, type);
        put32(o->Buffer + 4, data_len);
        if (data_len)
            memcpy(o->Buffer + 8, val_data, data_len);
        o->Used = 8 + data_len;
        return STATUS_SUCCESS;
    default:
        return STATUS_INVALID_PARAMETER;
    }
}

static NTSTATUS value_info(CM_VALUE *v, ULONG klass, OUT_BUFFER *o,
                           ULONG *fixed)
{
  return value_info_raw(v->Name, v->NameLength, v->Type, v->Data,
                        v->DataLength, klass, o, fixed);
}

static CM_TX_VALUE *tx_find_value(CM_TX_KEY *tk, const WCHAR *name,
                                  ULONG chars)
{
  for (CM_TX_VALUE *v = tk->Values; v; v = v->Next) {
    if (compare_names(v->Name, v->NameLength, name, chars) == 0)
      return v;
  }

  return nullptr;
}

static CM_TX_KEY *tx_find_overlay_for_real(CM_REG_TX *tx, CM_NODE *real)
{
  if (!tx || !real)
    return nullptr;

  CM_TX_KEY *found = nullptr;
  for (CM_TX_KEY *k = tx->Keys; k; k = k->Next) {
    if (k->RealNode == real)
      found = k;
  }

  return found;
}

static BOOLEAN tx_key_is_child_of(CM_TX_KEY *k, CM_NODE *parent_real,
                                  CM_TX_KEY *parent_tx)
{
  if (parent_tx && k->ParentTx == parent_tx)
    return TRUE;

  if (parent_real && !k->ParentTx) {
    if (k->RealParent == parent_real)
      return TRUE;
    if (k->RealNode && k->RealNode->Parent == parent_real)
      return TRUE;
  }

  if (parent_tx && parent_tx->RealNode && !k->ParentTx) {
    if (k->RealParent == parent_tx->RealNode)
      return TRUE;
    if (k->RealNode && k->RealNode->Parent == parent_tx->RealNode)
      return TRUE;
  }

  return FALSE;
}

static CM_TX_KEY *tx_find_child_key(CM_REG_TX *tx, CM_NODE *parent_real,
                                    CM_TX_KEY *parent_tx, const WCHAR *name,
                                    ULONG chars)
{
  CM_TX_KEY *found = nullptr;

  for (CM_TX_KEY *k = tx->Keys; k; k = k->Next) {
    if (!tx_key_is_child_of(k, parent_real, parent_tx))
      continue;
    if (compare_names(k->Name, k->NameLength, name, chars) == 0)
      found = k;
  }

  return found;
}

static NTSTATUS tx_set_value(CM_TX_KEY *tk, const WCHAR *name, ULONG chars,
                             ULONG type, const void *data, ULONG length)
{
  if (tk->RealNode && node_is_readonly_or_locked(tk->RealNode))
    return STATUS_ACCESS_DENIED;

  PUCHAR copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, length ? length : 1u,
                                KI_TAG('C', 'm', 'T', 'v'));
  if (!copy)
    return STATUS_INSUFFICIENT_RESOURCES;

  if (length)
    memcpy(copy, data, length);

  CM_TX_VALUE *tv = tx_find_value(tk, name, chars);
  if (!tv) {
    tv = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                         sizeof(*tv) + chars * sizeof(WCHAR),
                         KI_TAG('C', 'm', 'T', 'v'));
    if (!tv) {
      ExFreePool(copy);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    memset(tv, 0, sizeof(*tv));
    tv->NameLength = (USHORT)chars;
    if (chars)
      memcpy(tv->Name, name, chars * sizeof(WCHAR));
    CM_TX_VALUE **tail = &tk->Values;
    while (*tail)
      tail = &(*tail)->Next;
    *tail = tv;
  }
  else if (tv->Data) {
    ExFreePool(tv->Data);
  }

  tv->Deleted = FALSE;
  tv->Type = type;
  tv->Data = copy;
  tv->DataLength = length;
  tk->LastWrite = now();
  return STATUS_SUCCESS;
}

static NTSTATUS tx_delete_value(CM_TX_KEY *tk, const WCHAR *name, ULONG chars)
{
  if (tk->RealNode && node_is_readonly_or_locked(tk->RealNode))
    return STATUS_ACCESS_DENIED;

  CM_TX_VALUE *tv = tx_find_value(tk, name, chars);
  if (tv) {
    if (tv->Deleted)
      return STATUS_OBJECT_NAME_NOT_FOUND;
    if (tv->Data) {
      ExFreePool(tv->Data);
      tv->Data = nullptr;
    }
    tv->DataLength = 0;
    tv->Deleted = TRUE;
    tk->LastWrite = now();
    return STATUS_SUCCESS;
  }

  if (!tk->RealNode)
    return STATUS_OBJECT_NAME_NOT_FOUND;

  CmpLoadValues(tk->RealNode);
  if (!CmpFindValue(tk->RealNode, name, chars))
    return STATUS_OBJECT_NAME_NOT_FOUND;

  tv = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                       sizeof(*tv) + chars * sizeof(WCHAR),
                       KI_TAG('C', 'm', 'T', 'v'));
  if (!tv)
    return STATUS_INSUFFICIENT_RESOURCES;

  memset(tv, 0, sizeof(*tv));
  tv->Deleted = TRUE;
  tv->NameLength = (USHORT)chars;
  if (chars)
    memcpy(tv->Name, name, chars * sizeof(WCHAR));

  CM_TX_VALUE **tail = &tk->Values;
  while (*tail)
    tail = &(*tail)->Next;
  *tail = tv;
  tk->LastWrite = now();
  return STATUS_SUCCESS;
}

typedef struct TX_MERGED_CHILD {
  CM_NODE *Real;
  CM_TX_KEY *Tx;
  const WCHAR *Name;
  ULONG NameLength;
} TX_MERGED_CHILD;

static NTSTATUS tx_collect_children(CM_REG_TX *tx, CM_TX_KEY *tk,
                                    TX_MERGED_CHILD **out_list,
                                    ULONG *out_count)
{
  ULONG cap = 0;
  if (tk->RealNode) {
    CmpLoadChildren(tk->RealNode);
    for (CM_NODE *c = tk->RealNode->Child; c; c = c->Next) {
      if (!(c->Flags & CM_NODE_DELETED))
        cap++;
    }
  }
  for (CM_TX_KEY *k = tx->Keys; k; k = k->Next) {
    if (!k->Deleted && (k->Created || k->Renamed) &&
        tx_key_is_child_of(k, tk->RealNode, tk)) {
      cap++;
    }
  }

  if (!cap) {
    *out_list = nullptr;
    *out_count = 0;
    return STATUS_SUCCESS;
  }

  TX_MERGED_CHILD *arr = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                         cap * sizeof(*arr),
                                         KI_TAG('C', 'm', 'T', 'c'));
  if (!arr)
    return STATUS_INSUFFICIENT_RESOURCES;

  ULONG count = 0;
  if (tk->RealNode) {
    for (CM_NODE *c = tk->RealNode->Child; c; c = c->Next) {
      if (c->Flags & CM_NODE_DELETED)
        continue;
      CM_TX_KEY *ov = tx_find_overlay_for_real(tx, c);
      if (ov && (ov->Deleted || ov->Renamed))
        continue;
      arr[count].Real = c;
      arr[count].Tx = ov;
      arr[count].Name = c->Name;
      arr[count].NameLength = c->NameLength;
      count++;
    }
  }

  for (CM_TX_KEY *k = tx->Keys; k; k = k->Next) {
    if (k->Deleted || (!k->Created && !k->Renamed))
      continue;
    if (!tx_key_is_child_of(k, tk->RealNode, tk))
      continue;

    BOOLEAN dup = FALSE;
    for (ULONG i = 0; i < count; i++) {
      if (compare_names(arr[i].Name, arr[i].NameLength,
                        k->Name, k->NameLength) == 0) {
        arr[i].Tx = k;
        arr[i].Real = k->RealNode;
        arr[i].Name = k->Name;
        arr[i].NameLength = k->NameLength;
        dup = TRUE;
        break;
      }
    }
    if (!dup) {
      arr[count].Real = k->RealNode;
      arr[count].Tx = k;
      arr[count].Name = k->Name;
      arr[count].NameLength = k->NameLength;
      count++;
    }
  }

  for (ULONG i = 1; i < count; i++) {
    TX_MERGED_CHILD cur = arr[i];
    ULONG j = i;
    while (j > 0 &&
           compare_names(arr[j - 1].Name, arr[j - 1].NameLength,
                         cur.Name, cur.NameLength) > 0) {
      arr[j] = arr[j - 1];
      j--;
    }
    arr[j] = cur;
  }

  *out_list = arr;
  *out_count = count;
  return STATUS_SUCCESS;
}

static NTSTATUS tx_key_stats(CM_REG_TX *tx, CM_TX_KEY *tk, KEY_STATS *s)
{
  memset(s, 0, sizeof(*s));

  TX_MERGED_CHILD *subs = nullptr;
  ULONG sub_count = 0;
  NTSTATUS status = tx_collect_children(tx, tk, &subs, &sub_count);
  if (!NT_SUCCESS(status))
    return status;

  s->SubKeys = sub_count;
  for (ULONG i = 0; i < sub_count; i++) {
    ULONG nb = subs[i].NameLength * sizeof(WCHAR);
    if (nb > s->MaxNameLen)
      s->MaxNameLen = nb;
  }
  if (subs)
    ExFreePool(subs);

  if (tk->RealNode) {
    CmpLoadValues(tk->RealNode);
    for (CM_VALUE *v = tk->RealNode->Values; v; v = v->Next) {
      if (tx_find_value(tk, v->Name, v->NameLength))
        continue;
      s->Values++;
      if (v->NameLength * sizeof(WCHAR) > s->MaxValueNameLen)
        s->MaxValueNameLen = v->NameLength * sizeof(WCHAR);
      if (v->DataLength > s->MaxValueDataLen)
        s->MaxValueDataLen = v->DataLength;
    }
  }

  for (CM_TX_VALUE *tv = tk->Values; tv; tv = tv->Next) {
    if (tv->Deleted)
      continue;
    s->Values++;
    if (tv->NameLength * sizeof(WCHAR) > s->MaxValueNameLen)
      s->MaxValueNameLen = tv->NameLength * sizeof(WCHAR);
    if (tv->DataLength > s->MaxValueDataLen)
      s->MaxValueDataLen = tv->DataLength;
  }

  return STATUS_SUCCESS;
}

static NTSTATUS tx_key_info(CM_REG_TX *tx, CM_TX_KEY *tk, ULONG klass,
                            OUT_BUFFER *o, ULONG *fixed)
{
  ULONG name_bytes = tk->NameLength * sizeof(WCHAR);
  KEY_STATS s;

  switch (klass) {
  case KeyBasicInformation:
    *fixed = 16;
    if (!out_init(o, 16 + name_bytes))
      return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(o->Buffer, &tk->LastWrite, 8);
    put32(o->Buffer + 8, 0);
    put32(o->Buffer + 12, name_bytes);
    if (name_bytes)
      memcpy(o->Buffer + 16, tk->Name, name_bytes);
    o->Used = 16 + name_bytes;
    return STATUS_SUCCESS;
  case KeyNodeInformation:
    *fixed = 24;
    if (!out_init(o, 24 + name_bytes))
      return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(o->Buffer, &tk->LastWrite, 8);
    put32(o->Buffer + 8, 0);
    put32(o->Buffer + 12, 0xFFFFFFFFu);
    put32(o->Buffer + 16, 0);
    put32(o->Buffer + 20, name_bytes);
    if (name_bytes)
      memcpy(o->Buffer + 24, tk->Name, name_bytes);
    o->Used = 24 + name_bytes;
    return STATUS_SUCCESS;
  case KeyFullInformation:
  case KeyCachedInformation: {
    NTSTATUS st = tx_key_stats(tx, tk, &s);
    if (!NT_SUCCESS(st))
      return st;
    *fixed = klass == KeyFullInformation ? 44 : 40;
    if (!out_init(o, *fixed))
      return STATUS_INSUFFICIENT_RESOURCES;
    memcpy(o->Buffer, &tk->LastWrite, 8);
    put32(o->Buffer + 8, 0);
    if (klass == KeyFullInformation) {
      ULONG f[] = {0xFFFFFFFFu, 0, s.SubKeys, s.MaxNameLen, 0, s.Values,
                   s.MaxValueNameLen, s.MaxValueDataLen};
      memcpy(o->Buffer + 12, f, sizeof(f));
    }
    else {
      ULONG f[] = {s.SubKeys, s.MaxNameLen, s.Values, s.MaxValueNameLen,
                   s.MaxValueDataLen, name_bytes};
      memcpy(o->Buffer + 12, f, sizeof(f));
    }
    o->Used = *fixed;
    return STATUS_SUCCESS;
  }
  case KeyFlagsInformation:
    *fixed = 12;
    if (!out_init(o, 12))
      return STATUS_INSUFFICIENT_RESOURCES;
    memset(o->Buffer, 0, 12);
    o->Used = 12;
    return STATUS_SUCCESS;
  case KeyNameInformation: {
    *fixed = 4;
    ULONG chars = tx_full_path(tk, nullptr, 0);
    if (!out_init(o, 4 + chars * sizeof(WCHAR)))
      return STATUS_INSUFFICIENT_RESOURCES;
    tx_full_path(tk, (PWCHAR)(o->Buffer + 4), chars);
    put32(o->Buffer, chars * sizeof(WCHAR));
    o->Used = 4 + chars * sizeof(WCHAR);
    return STATUS_SUCCESS;
  }
  default:
    return STATUS_INVALID_PARAMETER;
  }
}

static NTSTATUS tx_query_value(CM_TX_KEY *tk, const WCHAR *name, ULONG chars,
                               ULONG klass, OUT_BUFFER *o, ULONG *fixed)
{
  CM_TX_VALUE *tv = tx_find_value(tk, name, chars);
  if (tv) {
    if (tv->Deleted)
      return STATUS_OBJECT_NAME_NOT_FOUND;
    return value_info_raw(tv->Name, tv->NameLength, tv->Type, tv->Data,
                          tv->DataLength, klass, o, fixed);
  }

  if (!tk->RealNode)
    return STATUS_OBJECT_NAME_NOT_FOUND;

  CmpLoadValues(tk->RealNode);
  CM_VALUE *v = CmpFindValue(tk->RealNode, name, chars);
  if (!v)
    return STATUS_OBJECT_NAME_NOT_FOUND;

  return value_info(v, klass, o, fixed);
}

static NTSTATUS tx_enumerate_value(CM_TX_KEY *tk, ULONG index, ULONG klass,
                                   OUT_BUFFER *o, ULONG *fixed)
{
  ULONG cur = 0;

  if (tk->RealNode) {
    CmpLoadValues(tk->RealNode);
    for (CM_VALUE *v = tk->RealNode->Values; v; v = v->Next) {
      if (tx_find_value(tk, v->Name, v->NameLength))
        continue;
      if (cur == index)
        return value_info(v, klass, o, fixed);
      cur++;
    }
  }

  for (CM_TX_VALUE *tv = tk->Values; tv; tv = tv->Next) {
    if (tv->Deleted)
      continue;
    if (cur == index) {
      return value_info_raw(tv->Name, tv->NameLength, tv->Type, tv->Data,
                            tv->DataLength, klass, o, fixed);
    }
    cur++;
  }

  return STATUS_NO_MORE_ENTRIES;
}

static NTSTATUS tx_delete_key(CM_REG_TX *tx, CM_TX_KEY *tk)
{
  if (tk->RealNode) {
    if (!tk->RealNode->Parent || tk->RealNode == CmpRoot ||
        (tk->RealNode->Hive &&
         tk->RealNode->Cell == tk->RealNode->Hive->RootCell)) {
      return STATUS_CANNOT_DELETE;
    }
    if (node_is_readonly_or_locked(tk->RealNode))
      return STATUS_ACCESS_DENIED;
  }

  TX_MERGED_CHILD *subs = nullptr;
  ULONG sub_count = 0;
  NTSTATUS status = tx_collect_children(tx, tk, &subs, &sub_count);
  if (subs)
    ExFreePool(subs);
  if (!NT_SUCCESS(status))
    return status;

  if (sub_count)
    return STATUS_CANNOT_DELETE;

  tk->Deleted = TRUE;
  return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ system services */

/* the handle gets the access the key's descriptor granted when checked. */
static NTSTATUS open_key(POBJECT_ATTRIBUTES oa, ACCESS_MASK access, CM_PARSE_CONTEXT *ctx, PHANDLE handle)
{
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    if (!oa->ObjectName)
        return STATUS_OBJECT_NAME_INVALID;
    /* both view flags ask no view here; advapi and wow64 refuse them before they come. measured on windows. */
    ULONG selectors = access & (KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_);
    if (selectors == (KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_))
        selectors = 0;
    ctx->SelectView = mode == UserMode || selectors;
    ctx->RegistryView = selectors & KEY_WOW64_32KEY_ ? 32 : selectors & KEY_WOW64_64KEY_ ? 64 : 0;
    access &= ~(ACCESS_MASK)(KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_);
    ctx->Mode = mode;
    ctx->Check = mode == UserMode && SeAccessCheckRequired();
    ctx->Access = access;
    PVOID object;
    NTSTATUS status = ObLookupObjectName(oa->ObjectName, oa->RootDirectory, oa->Attributes, CmKeyType, mode, ctx, &object);
    if (!NT_SUCCESS(status))
        return status;
    ULONG attrs = oa->Attributes;
    if (mode == UserMode)
        attrs &= ~OBJ_KERNEL_HANDLE;
    /* the system list the backup and restore privileges grant needs no security privilege. */
    if (ctx->Checked && (ctx->Options & REG_OPTION_BACKUP_RESTORE_)) {
        status = ObCreateHandle(PsCurrentProcess(), object, ctx->Granted, attrs, handle);
        if (!NT_SUCCESS(status))
            ObDereferenceObject(object);
        return status;
    }
    return ObInsertObject(object, ctx->Checked ? ctx->Granted : access, attrs, handle);
}

static PVOID ref_key_for_cb(HANDLE key)
{
    if (!key || !CmpCallbacksPresent())
        return nullptr;
    PVOID obj = nullptr;
    if (!NT_SUCCESS(ObReferenceHandle(key, CmKeyType, KeGetPreviousMode(), &obj, nullptr)))
        return nullptr;
    return obj;
}

NTSTATUS NTAPI NtCreateKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, ULONG index,
                           PUNICODE_STRING klass, ULONG options, PULONG disposition)
{
    (void)index;
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = ObCaptureObjectAttributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    CM_PARSE_CONTEXT ctx = {TRUE, FALSE, options, 0};
    ctx.Mode = KeGetPreviousMode();
    if (oa.SecurityDescriptor) {
        status = SeSdCapture(oa.SecurityDescriptor, ctx.Mode, &ctx.Creator);
        if (!NT_SUCCESS(status)) {
            KiFreeCapturedString(&name);
            return status;
        }
    }
    PVOID root_obj = ref_key_for_cb(oa.RootDirectory);
    PVOID cb_result = nullptr;
    ULONG cb_disp = 0;
    REG_CREATE_KEY_INFO_V1 pre = {
        .CompleteName = oa.ObjectName,
        .RootObject = root_obj,
        .ObjectType = CmKeyType,
        .Options = options,
        .Class = klass,
        .SecurityDescriptor = oa.SecurityDescriptor,
        .DesiredAccess = access,
        .Disposition = &cb_disp,
        .ResultObject = &cb_result,
        .Version = 1,
        .RemainingName = oa.ObjectName,
        .Attributes = oa.Attributes,
        .CheckAccessMode = ctx.Mode,
    };
    CM_CALL_STATE cb_state = {};
    BOOLEAN has_cb = CmpCallbacksPresent();
    NTSTATUS cb_pre = has_cb ? CmpCallPreCallback(REG_NT_PRE_CREATE_KEY_EX, &pre, &pre.CallContext, root_obj,
                                                  &pre.RootObjectContext, &cb_state)
                             : STATUS_SUCCESS;
    HANDLE h = nullptr;
    if (cb_pre == STATUS_CALLBACK_BYPASS_) {
        ctx.Disposition = cb_disp;
        if (cb_result) {
            ACCESS_MASK granted = pre.DesiredAccess &
                                  ~(ACCESS_MASK)(KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_);
            ULONG attrs = oa.Attributes;
            if (ctx.Mode == UserMode)
                attrs &= ~OBJ_KERNEL_HANDLE;
            status = ObInsertObject(cb_result, granted, attrs, &h);
        }
        else {
            status = STATUS_SUCCESS;
        }
    } else if (!NT_SUCCESS(cb_pre)) {
        status = cb_pre;
    } else {
        status = open_key(&oa, pre.DesiredAccess, &ctx, &h);
    }
    if (has_cb) {
        PVOID opened = NT_SUCCESS(status) && h ? ref_key_for_cb(h) : nullptr;
        status = CmpCallPostCallback(REG_NT_POST_CREATE_KEY_EX, opened, status, &pre, &cb_state);
        if (opened)
            ObDereferenceObject(opened);
        if (!NT_SUCCESS(status) && h) {
            ObCloseHandle(h, ctx.Mode);
            h = nullptr;
        }
    }
    if (root_obj)
        ObDereferenceObject(root_obj);
    if (ctx.Creator)
        SeSdDereference(ctx.Creator);
    KiFreeCapturedString(&name);
    if (NT_SUCCESS(status)) {
        if (h)
            status = ObStoreHandle(handle, h);
        if (NT_SUCCESS(status) && disposition)
            status = KiCopyToUser(disposition, &ctx.Disposition, sizeof(ULONG));
    }
    return status;
}

NTSTATUS NTAPI NtOpenKeyEx(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, ULONG options)
{
    OBJECT_ATTRIBUTES oa;
    UNICODE_STRING name;
    NTSTATUS status = ObCaptureObjectAttributes(attributes, &oa, &name);
    if (!NT_SUCCESS(status))
        return status;
    KPROCESSOR_MODE mode = KeGetPreviousMode();
    PVOID root_obj = ref_key_for_cb(oa.RootDirectory);
    PVOID cb_result = nullptr;
    REG_CREATE_KEY_INFO_V1 pre = {
        .CompleteName = oa.ObjectName,
        .RootObject = root_obj,
        .ObjectType = CmKeyType,
        .Options = options,
        .DesiredAccess = access,
        .ResultObject = &cb_result,
        .Version = 1,
        .RemainingName = oa.ObjectName,
        .Attributes = oa.Attributes,
        .CheckAccessMode = mode,
    };
    CM_CALL_STATE cb_state = {};
    BOOLEAN has_cb = CmpCallbacksPresent();
    NTSTATUS cb_pre = has_cb ? CmpCallPreCallback(REG_NT_PRE_OPEN_KEY_EX, &pre, &pre.CallContext, root_obj,
                                                  &pre.RootObjectContext, &cb_state)
                             : STATUS_SUCCESS;
    HANDLE h = nullptr;
    if (cb_pre == STATUS_CALLBACK_BYPASS_) {
        if (cb_result) {
            ACCESS_MASK granted = pre.DesiredAccess &
                                  ~(ACCESS_MASK)(KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_);
            ULONG attrs = oa.Attributes;
            if (mode == UserMode)
                attrs &= ~OBJ_KERNEL_HANDLE;
            status = ObInsertObject(cb_result, granted, attrs, &h);
        }
        else {
            status = STATUS_SUCCESS;
        }
    } else if (!NT_SUCCESS(cb_pre)) {
        status = cb_pre;
    } else {
        CM_PARSE_CONTEXT ctx = {FALSE, FALSE, options, 0};
        status = open_key(&oa, pre.DesiredAccess, &ctx, &h);
        /* the key a feature on demand is found by: the feature is asked for, once, and the key looked for again. */
        if (status == STATUS_OBJECT_NAME_NOT_FOUND && mode == UserMode &&
            ExFeatureKeyFault(oa.RootDirectory, oa.ObjectName)) {
            ctx = (CM_PARSE_CONTEXT){FALSE, FALSE, options, 0};
            status = open_key(&oa, pre.DesiredAccess, &ctx, &h);
        }
    }
    if (has_cb) {
        PVOID opened = NT_SUCCESS(status) && h ? ref_key_for_cb(h) : nullptr;
        status = CmpCallPostCallback(REG_NT_POST_OPEN_KEY_EX, opened, status, &pre, &cb_state);
        if (opened)
            ObDereferenceObject(opened);
        if (!NT_SUCCESS(status) && h) {
            ObCloseHandle(h, mode);
            h = nullptr;
        }
    }
    if (root_obj)
        ObDereferenceObject(root_obj);
    KiFreeCapturedString(&name);
    if (NT_SUCCESS(status) && h)
        status = ObStoreHandle(handle, h);
    return status;
}

NTSTATUS NTAPI NtOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    return NtOpenKeyEx(handle, access, attributes, 0);
}

/* the name of a key, its handle tags, its trust and its layers are told to any handle. */
static ACCESS_MASK query_rights(ULONG klass)
{
    return klass == 3 || (klass >= 7 && klass <= 9) ? 0 : KEY_QUERY_VALUE;
}

NTSTATUS NTAPI NtQueryKey(HANDLE key, ULONG klass, PVOID info, ULONG length, PULONG returned)
{
    PVOID cb_obj = ref_key_for_cb(key);
    REG_QUERY_KEY_INFO pre = {
        .Object = cb_obj,
        .KeyInformationClass = klass,
        .KeyInformation = info,
        .Length = length,
        .ResultLength = returned,
    };
    CM_CALL_STATE cb_state = {};
    if (cb_obj) {
        NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_QUERY_KEY, &pre, &pre.CallContext, cb_obj,
                                             &pre.ObjectContext, &cb_state);
        if (cb_pre == STATUS_CALLBACK_BYPASS_ || !NT_SUCCESS(cb_pre)) {
            NTSTATUS st = cb_pre == STATUS_CALLBACK_BYPASS_ ? STATUS_SUCCESS : cb_pre;
            st = CmpCallPostCallback(REG_NT_POST_QUERY_KEY, cb_obj, st, &pre, &cb_state);
            ObDereferenceObject(cb_obj);
            return st;
        }
    }
    CM_KEY_BODY *body;
    CM_NODE *node;
    CM_TX_KEY *txk;
    NTSTATUS status = lock_key_tx(key, query_rights(klass), FALSE, &body,
                                  &node, &txk);
    if (!NT_SUCCESS(status)) {
        if (cb_obj) {
            status = CmpCallPostCallback(REG_NT_POST_QUERY_KEY, cb_obj, status, &pre, &cb_state);
            ObDereferenceObject(cb_obj);
        }
        return status;
    }
    OUT_BUFFER o;
    ULONG fixed;
    if (klass >= 6 && klass <= 8) {
        fixed = 4;
        status = out_init(&o, 4) ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
        if (NT_SUCCESS(status)) {
            put32(o.Buffer, klass == 7 ? body->HandleTags : klass == 8 ? 1 : 0);
            o.Used = 4;
        }
    }
    else if (txk) {
        status = tx_key_info(body->Tx, txk, klass, &o, &fixed);
    }
    else {
        status = key_info(node, klass, &o, &fixed);
    }
    unlock_key(body);
    if (NT_SUCCESS(status))
        status = out_finish(&o, fixed, info, length, returned);
    if (cb_obj) {
        status = CmpCallPostCallback(REG_NT_POST_QUERY_KEY, cb_obj, status, &pre, &cb_state);
        ObDereferenceObject(cb_obj);
    }
    return status;
}

/*
 * measured on windows 11: the write time takes eight bytes and the other classes four, checked before anything else;
 * the handle tags need no right and keep their low sixteen bits, the rest need the right to set values, and the wow64
 * flags are refused even then.
 */
NTSTATUS NTAPI NtSetInformationKey(HANDLE key, ULONG klass, PVOID info,
                                   ULONG length)
{
  if (klass > 5)
    return STATUS_INVALID_INFO_CLASS;
  if (length != (klass ? 4u : 8u))
    return STATUS_INFO_LENGTH_MISMATCH;
  UCHAR data[8];
  NTSTATUS status = KiCopyFromUser(data, info, length);
  if (!NT_SUCCESS(status))
    return status;
  PVOID cb_obj = ref_key_for_cb(key);
  REG_SET_INFO_KEY_INFO pre = {
    .Object = cb_obj,
    .KeySetInformationClass = klass,
    .KeySetInformation = data,
    .KeySetInformationLength = length,
  };
  CM_CALL_STATE cb_state = {};
  if (cb_obj) {
    NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_SET_INFORMATION_KEY, &pre,
                                         &pre.CallContext, cb_obj,
                                         &pre.ObjectContext, &cb_state);
    if (cb_pre == STATUS_CALLBACK_BYPASS_ || !NT_SUCCESS(cb_pre)) {
      NTSTATUS st = cb_pre == STATUS_CALLBACK_BYPASS_ ? STATUS_SUCCESS : cb_pre;
      st = CmpCallPostCallback(REG_NT_POST_SET_INFORMATION_KEY, cb_obj, st,
                               &pre, &cb_state);
      ObDereferenceObject(cb_obj);
      return st;
    }
  }
  CM_KEY_BODY *body;
  CM_NODE *node;
  CM_TX_KEY *txk;
  status = lock_key_tx(key, klass == 5 ? 0 : KEY_SET_VALUE, klass != 5, &body,
                       &node, &txk);
  if (NT_SUCCESS(status)) {
    if (klass == 5) {
      ULONG tags;
      memcpy(&tags, data, 4);
      body->HandleTags = (USHORT)tags;
      body->RegistryView = tags & KEY_WOW64_32KEY_   ? 32
                           : tags & KEY_WOW64_64KEY_ ? 64
                                                     : 0;
    }
    else if (klass == 0) {
      if (txk) {
        if (txk->RealNode && node_is_readonly_or_locked(txk->RealNode))
          status = STATUS_ACCESS_DENIED;
        else
          memcpy(&txk->LastWrite, data, 8);
      }
      else if (node_is_readonly_or_locked(node)) {
        status = STATUS_ACCESS_DENIED;
      }
      else {
        memcpy(&node->LastWrite, data, 8);
      }
    }
    else if (klass == 1) {
      status = STATUS_INVALID_PARAMETER;
    }
    unlock_key(body);
  }
  if (cb_obj) {
    status = CmpCallPostCallback(REG_NT_POST_SET_INFORMATION_KEY, cb_obj,
                                 status, &pre, &cb_state);
    ObDereferenceObject(cb_obj);
  }
  return status;
}

NTSTATUS NTAPI NtEnumerateKey(HANDLE key, ULONG index, ULONG klass, PVOID info,
                              ULONG length, PULONG returned)
{
  PVOID cb_obj = ref_key_for_cb(key);
  REG_ENUMERATE_KEY_INFO pre = {
    .Object = cb_obj,
    .Index = index,
    .KeyInformationClass = klass,
    .KeyInformation = info,
    .Length = length,
    .ResultLength = returned,
  };
  CM_CALL_STATE cb_state = {};
  if (cb_obj) {
    NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_ENUMERATE_KEY, &pre,
                                         &pre.CallContext, cb_obj,
                                         &pre.ObjectContext, &cb_state);
    if (cb_pre == STATUS_CALLBACK_BYPASS_ || !NT_SUCCESS(cb_pre)) {
      NTSTATUS st = cb_pre == STATUS_CALLBACK_BYPASS_ ? STATUS_SUCCESS : cb_pre;
      st = CmpCallPostCallback(REG_NT_POST_ENUMERATE_KEY, cb_obj, st, &pre,
                               &cb_state);
      ObDereferenceObject(cb_obj);
      return st;
    }
  }
  CM_KEY_BODY *body;
  CM_NODE *node;
  CM_TX_KEY *txk;
  NTSTATUS status = lock_key_tx(key, KEY_ENUMERATE_SUB_KEYS, FALSE, &body,
                                &node, &txk);
  if (!NT_SUCCESS(status)) {
    if (cb_obj) {
      status = CmpCallPostCallback(REG_NT_POST_ENUMERATE_KEY, cb_obj, status,
                                   &pre, &cb_state);
      ObDereferenceObject(cb_obj);
    }
    return status;
  }
  OUT_BUFFER o;
  ULONG fixed;
  if (txk) {
    TX_MERGED_CHILD *subs = nullptr;
    ULONG sub_count = 0;
    status = tx_collect_children(body->Tx, txk, &subs, &sub_count);
    if (NT_SUCCESS(status)) {
      if (index >= sub_count)
        status = STATUS_NO_MORE_ENTRIES;
      else if (klass == KeyFlagsInformation)
        status = STATUS_INVALID_PARAMETER;
      else if (subs[index].Tx)
        status = tx_key_info(body->Tx, subs[index].Tx, klass, &o, &fixed);
      else
        status = key_info(subs[index].Real, klass, &o, &fixed);
    }
    if (subs)
      ExFreePool(subs);
  }
  else {
    CmpLoadChildren(node);
    CM_NODE *child = node->Child;
    for (ULONG i = 0; child && i < index; i++)
      child = child->Next;
    status = !child ? STATUS_NO_MORE_ENTRIES
             : klass == KeyFlagsInformation
               ? STATUS_INVALID_PARAMETER
               : key_info(child, klass, &o, &fixed);
  }
  unlock_key(body);
  if (NT_SUCCESS(status))
    status = out_finish(&o, fixed, info, length, returned);
  if (cb_obj) {
    status = CmpCallPostCallback(REG_NT_POST_ENUMERATE_KEY, cb_obj, status,
                                 &pre, &cb_state);
    ObDereferenceObject(cb_obj);
  }
  return status;
}

NTSTATUS NTAPI NtQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length,
                               PULONG returned)
{
    UNICODE_STRING captured;
    NTSTATUS status = KiCaptureUnicodeString(&captured, name);
    if (!NT_SUCCESS(status))
        return status;
    PVOID cb_obj = ref_key_for_cb(key);
    REG_QUERY_VALUE_KEY_INFO pre = {
        .Object = cb_obj,
        .ValueName = &captured,
        .KeyValueInformationClass = klass,
        .KeyValueInformation = info,
        .Length = length,
        .ResultLength = returned,
    };
    CM_CALL_STATE cb_state = {};
    if (cb_obj) {
        NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_QUERY_VALUE_KEY, &pre, &pre.CallContext, cb_obj,
                                             &pre.ObjectContext, &cb_state);
        if (cb_pre == STATUS_CALLBACK_BYPASS_ || !NT_SUCCESS(cb_pre)) {
            NTSTATUS st = cb_pre == STATUS_CALLBACK_BYPASS_ ? STATUS_SUCCESS : cb_pre;
            st = CmpCallPostCallback(REG_NT_POST_QUERY_VALUE_KEY, cb_obj, st, &pre, &cb_state);
            ObDereferenceObject(cb_obj);
            KiFreeCapturedString(&captured);
            return st;
        }
    }
    CM_KEY_BODY *body;
    CM_NODE *node;
    CM_TX_KEY *txk;
    status = lock_key_tx(key, KEY_QUERY_VALUE, FALSE, &body, &node, &txk);
    if (!NT_SUCCESS(status)) {
        if (cb_obj) {
            status = CmpCallPostCallback(REG_NT_POST_QUERY_VALUE_KEY, cb_obj, status, &pre, &cb_state);
            ObDereferenceObject(cb_obj);
        }
        KiFreeCapturedString(&captured);
        return status;
    }
    OUT_BUFFER o;
    ULONG fixed;
    if (txk) {
      status = tx_query_value(txk, captured.Buffer,
                              captured.Length / sizeof(WCHAR), klass, &o,
                              &fixed);
    }
    else {
      CmpLoadValues(node);
      CM_VALUE *v = CmpFindValue(node, captured.Buffer,
                                 captured.Length / sizeof(WCHAR));
      status = v ? value_info(v, klass, &o, &fixed)
                 : STATUS_OBJECT_NAME_NOT_FOUND;
    }
    unlock_key(body);
    if (NT_SUCCESS(status))
        status = out_finish(&o, fixed, info, length, returned);
    if (cb_obj) {
        status = CmpCallPostCallback(REG_NT_POST_QUERY_VALUE_KEY, cb_obj, status, &pre, &cb_state);
        ObDereferenceObject(cb_obj);
    }
    KiFreeCapturedString(&captured);
    return status;
}

NTSTATUS NTAPI NtEnumerateValueKey(HANDLE key, ULONG index, ULONG klass,
                                   PVOID info, ULONG length, PULONG returned)
{
  PVOID cb_obj = ref_key_for_cb(key);
  REG_ENUMERATE_VALUE_KEY_INFO pre = {
    .Object = cb_obj,
    .Index = index,
    .KeyValueInformationClass = klass,
    .KeyValueInformation = info,
    .Length = length,
    .ResultLength = returned,
  };
  CM_CALL_STATE cb_state = {};
  if (cb_obj) {
    NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_ENUMERATE_VALUE_KEY, &pre,
                                         &pre.CallContext, cb_obj,
                                         &pre.ObjectContext, &cb_state);
    if (cb_pre == STATUS_CALLBACK_BYPASS_ || !NT_SUCCESS(cb_pre)) {
      NTSTATUS st = cb_pre == STATUS_CALLBACK_BYPASS_ ? STATUS_SUCCESS : cb_pre;
      st = CmpCallPostCallback(REG_NT_POST_ENUMERATE_VALUE_KEY, cb_obj, st,
                               &pre, &cb_state);
      ObDereferenceObject(cb_obj);
      return st;
    }
  }
  CM_KEY_BODY *body;
  CM_NODE *node;
  CM_TX_KEY *txk;
  NTSTATUS status = lock_key_tx(key, KEY_QUERY_VALUE, FALSE, &body, &node,
                                &txk);
  if (!NT_SUCCESS(status)) {
    if (cb_obj) {
      status = CmpCallPostCallback(REG_NT_POST_ENUMERATE_VALUE_KEY, cb_obj,
                                   status, &pre, &cb_state);
      ObDereferenceObject(cb_obj);
    }
    return status;
  }
  OUT_BUFFER o;
  ULONG fixed;
  if (txk) {
    status = tx_enumerate_value(txk, index, klass, &o, &fixed);
  }
  else {
    CmpLoadValues(node);
    CM_VALUE *v = node->Values;
    for (ULONG i = 0; v && i < index; i++)
      v = v->Next;
    status = v ? value_info(v, klass, &o, &fixed) : STATUS_NO_MORE_ENTRIES;
  }
  unlock_key(body);
  if (NT_SUCCESS(status))
    status = out_finish(&o, fixed, info, length, returned);
  if (cb_obj) {
    status = CmpCallPostCallback(REG_NT_POST_ENUMERATE_VALUE_KEY, cb_obj,
                                 status, &pre, &cb_state);
    ObDereferenceObject(cb_obj);
  }
  return status;
}

typedef struct KEY_VALUE_ENTRY {
    PUNICODE_STRING ValueName;
    ULONG DataLength;
    ULONG DataOffset;
    ULONG Type;
} KEY_VALUE_ENTRY;

/* like ProbeForWrite: a byte of every page is read and written back. */
static NTSTATUS probe_write(PVOID user, SIZE_T length, ULONG alignment)
{
    if (!length || KeGetPreviousMode() != UserMode)
        return STATUS_SUCCESS;
    if ((ULONG_PTR)user & (alignment - 1))
        return STATUS_DATATYPE_MISALIGNMENT;
    if (!KiIsUserRange(user, length))
        return STATUS_ACCESS_VIOLATION;
    ULONG_PTR last = (ULONG_PTR)user + length - 1;
    for (ULONG_PTR at = (ULONG_PTR)user;; at = (at & ~(ULONG_PTR)(PAGE_SIZE - 1)) + PAGE_SIZE) {
        UCHAR byte;
        if (!NT_SUCCESS(KiCopyFromUser(&byte, (PVOID)at, 1)) || !NT_SUCCESS(KiCopyToUser((PVOID)at, &byte, 1)))
            return STATUS_ACCESS_VIOLATION;
        if ((at | (PAGE_SIZE - 1)) >= last)
            return STATUS_SUCCESS;
    }
}

/*
 * measured on windows 11: at most 0x10000 entries, the entries and the buffer on a boundary of four, the data of each
 * value on a boundary of four with the bytes between them zeroed. a value that does not fit leaves its entry zero and
 * the call answers an overflow with the bytes used and the bytes needed. a missing value writes a needed length of zero
 * and nothing else. no entries writes the needed length alone.
 */
NTSTATUS NTAPI NtQueryMultipleValueKey(HANDLE key, KEY_VALUE_ENTRY *entries, ULONG count, PVOID buffer,
                                       PULONG buffer_length, PULONG required_length)
{
    if (count > 0x10000)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = probe_write(entries, (SIZE_T)count * sizeof(KEY_VALUE_ENTRY), sizeof(ULONG));
    ULONG length = 0;
    if (NT_SUCCESS(status))
        status = KiCopyFromUser(&length, buffer_length, sizeof(length));
    if (NT_SUCCESS(status))
        status = KiCopyToUser(buffer_length, &length, sizeof(length));
    if (NT_SUCCESS(status))
        status = probe_write(buffer, length, sizeof(ULONG));
    ULONG required = 0;
    if (NT_SUCCESS(status) && required_length && NT_SUCCESS(status = KiCopyFromUser(&required, required_length, 4)))
        status = KiCopyToUser(required_length, &required, sizeof(required));
    if (!NT_SUCCESS(status))
        return status;
    KEY_VALUE_ENTRY *copy = nullptr;
    UNICODE_STRING *names = nullptr;
    if (count) {
        copy = ExAllocatePool2(POOL_FLAG_PAGED, count * sizeof(KEY_VALUE_ENTRY), KI_TAG('C', 'm', 'M', 'v'));
        names = ExAllocatePool2(POOL_FLAG_PAGED, count * sizeof(UNICODE_STRING), KI_TAG('C', 'm', 'M', 'n'));
        if (!copy || !names)
            status = STATUS_INSUFFICIENT_RESOURCES;
    }
    for (ULONG i = 0; NT_SUCCESS(status) && i < count; i++) {
        PUNICODE_STRING user_name;
        UNICODE_STRING name;
        status = KiCopyFromUser(&user_name, &entries[i].ValueName, sizeof(user_name));
        if (NT_SUCCESS(status))
            status = user_name ? KiCopyFromUser(&name, user_name, sizeof(name)) : STATUS_ACCESS_VIOLATION;
        if (NT_SUCCESS(status) && (name.Length & 1))
            status = STATUS_INVALID_PARAMETER;
        if (NT_SUCCESS(status))
            status = KiCaptureUnicodeStringValue(&names[i], name);
        if (NT_SUCCESS(status))
            copy[i].ValueName = &names[i];
        if (!NT_SUCCESS(status))
            count = i;
    }
    PVOID cb_obj = NT_SUCCESS(status) ? ref_key_for_cb(key) : nullptr;
    REG_QUERY_MULTIPLE_VALUE_KEY_INFO pre = {
      .Object = cb_obj,
      .ValueEntries = copy ? copy : entries,
      .EntryCount = count,
      .ValueBuffer = buffer,
      .BufferLength = &length,
      .RequiredBufferLength = required_length,
    };
    CM_CALL_STATE cb_state = {};
    BOOLEAN do_op = NT_SUCCESS(status);
    if (cb_obj) {
      NTSTATUS cb_pre = CmpCallPreCallback(
          REG_NT_PRE_QUERY_MULTIPLE_VALUE_KEY, &pre, &pre.CallContext, cb_obj,
          &pre.ObjectContext, &cb_state);
      if (cb_pre == STATUS_CALLBACK_BYPASS_) {
        do_op = FALSE;
        status = KiCopyToUser(buffer_length, &length, sizeof(length));
      }
      else if (!NT_SUCCESS(cb_pre)) {
        do_op = FALSE;
        status = cb_pre;
      }
    }
    CM_KEY_BODY *body;
    CM_NODE *node;
    CM_TX_KEY *txk;
    if (do_op)
        status = lock_key_tx(key, KEY_QUERY_VALUE, FALSE, &body, &node, &txk);
    PUCHAR data = nullptr;
    ULONG used = 0;
    if (do_op && NT_SUCCESS(status)) {
        if (node)
            CmpLoadValues(node);
        required = 0;
        const UCHAR **found_data =
          count ? ExAllocatePool2(POOL_FLAG_PAGED,
                                  count * sizeof(const UCHAR *),
                                  KI_TAG('C', 'm', 'M', 'f'))
                : nullptr;
        if (count && !found_data)
            status = STATUS_INSUFFICIENT_RESOURCES;
        for (ULONG i = 0; NT_SUCCESS(status) && i < count; i++) {
            ULONG vtype = 0;
            ULONG vlen = 0;
            const UCHAR *vptr = nullptr;
            ULONG nchars = names[i].Length / sizeof(WCHAR);
            BOOLEAN got = FALSE;

            if (txk) {
              CM_TX_VALUE *tv = tx_find_value(txk, names[i].Buffer, nchars);
              if (tv) {
                if (!tv->Deleted) {
                  vtype = tv->Type;
                  vlen = tv->DataLength;
                  vptr = tv->Data;
                  got = TRUE;
                }
              }
              else if (node) {
                CM_VALUE *v = CmpFindValue(node, names[i].Buffer, nchars);
                if (v) {
                  vtype = v->Type;
                  vlen = v->DataLength;
                  vptr = v->Data;
                  got = TRUE;
                }
              }
            }
            else {
              CM_VALUE *v = CmpFindValue(node, names[i].Buffer, nchars);
              if (v) {
                vtype = v->Type;
                vlen = v->DataLength;
                vptr = v->Data;
                got = TRUE;
              }
            }

            if (!got) {
                status = STATUS_OBJECT_NAME_NOT_FOUND;
                break;
            }
            found_data[i] = vptr;
            ULONG offset = (required + 3) & ~3u;
            copy[i].DataLength = 0;
            copy[i].DataOffset = 0;
            copy[i].Type = 0;
            if (offset + (ULONG64)vlen <= length) {
                copy[i].Type = vtype;
                copy[i].DataLength = vlen;
                copy[i].DataOffset = offset;
                used = offset + vlen;
            }
            required = offset + vlen;
        }
        if (NT_SUCCESS(status) && used && !(data = ExAllocatePool2(POOL_FLAG_PAGED, used, KI_TAG('C', 'm', 'M', 'd'))))
            status = STATUS_INSUFFICIENT_RESOURCES;
        if (NT_SUCCESS(status)) {
            if (used)
                memset(data, 0, used);
            for (ULONG i = 0; i < count; i++) {
              if (copy[i].DataLength) {
                memcpy(data + copy[i].DataOffset, found_data[i],
                       copy[i].DataLength);
              }
            }
        }
        if (found_data)
            ExFreePool(found_data);
        unlock_key(body);
        if (status == STATUS_OBJECT_NAME_NOT_FOUND)
            required = 0;
        if (NT_SUCCESS(status) || status == STATUS_OBJECT_NAME_NOT_FOUND) {
            NTSTATUS written = required_length ? KiCopyToUser(required_length, &required, sizeof(required))
                                               : STATUS_SUCCESS;
            if (NT_SUCCESS(status))
                status = written;
        }
        if (NT_SUCCESS(status) && count) {
            for (ULONG i = 0; i < count && NT_SUCCESS(status); i++)
                status = KiCopyToUser(&entries[i].DataLength, &copy[i].DataLength, 3 * sizeof(ULONG));
            if (NT_SUCCESS(status) && used)
                status = KiCopyToUser(buffer, data, used);
            if (NT_SUCCESS(status))
                status = KiCopyToUser(buffer_length, &used, sizeof(used));
            if (NT_SUCCESS(status) && used < required)
                status = STATUS_BUFFER_OVERFLOW;
        }
    }
    if (cb_obj) {
      status = CmpCallPostCallback(REG_NT_POST_QUERY_MULTIPLE_VALUE_KEY, cb_obj,
                                   status, &pre, &cb_state);
      ObDereferenceObject(cb_obj);
    }
    if (data)
        ExFreePool(data);
    for (ULONG i = 0; names && i < count; i++)
        KiFreeCapturedString(&names[i]);
    if (names)
        ExFreePool(names);
    if (copy)
        ExFreePool(copy);
    return status;
}

NTSTATUS NTAPI NtSetValueKey(HANDLE key, PUNICODE_STRING name, ULONG title_index, ULONG type, PVOID data,
                             ULONG size)
{
    if (size > (64u << 20))
        return STATUS_INVALID_PARAMETER;
    UNICODE_STRING captured;
    NTSTATUS status = KiCaptureUnicodeString(&captured, name);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, size ? size : 1, KI_TAG('C', 'm', 'S', 'v'));
    if (!copy) {
        KiFreeCapturedString(&captured);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    status = KiCopyFromUser(copy, data, size);
    PVOID cb_obj = NT_SUCCESS(status) ? ref_key_for_cb(key) : nullptr;
    REG_SET_VALUE_KEY_INFO pre = {
        .Object = cb_obj,
        .ValueName = &captured,
        .TitleIndex = title_index,
        .Type = type,
        .Data = copy,
        .DataSize = size,
    };
    CM_CALL_STATE cb_state = {};
    BOOLEAN do_op = NT_SUCCESS(status);
    if (cb_obj) {
        NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_SET_VALUE_KEY, &pre, &pre.CallContext, cb_obj,
                                             &pre.ObjectContext, &cb_state);
        if (cb_pre == STATUS_CALLBACK_BYPASS_) {
            do_op = FALSE;
            status = STATUS_SUCCESS;
        } else if (!NT_SUCCESS(cb_pre)) {
            do_op = FALSE;
            status = cb_pre;
        }
    }
    CM_KEY_BODY *body;
    CM_NODE *node;
    CM_TX_KEY *txk;
    if (do_op) {
        status = lock_key_tx(key, KEY_SET_VALUE, TRUE, &body, &node, &txk);
        if (NT_SUCCESS(status)) {
            if (txk) {
              status = tx_set_value(txk, captured.Buffer,
                                    captured.Length / sizeof(WCHAR), pre.Type,
                                    pre.Data, pre.DataSize);
            }
            else if (node_is_readonly_or_locked(node)) {
              status = STATUS_ACCESS_DENIED;
            }
            else {
              status = CmpSetValue(node, captured.Buffer,
                                   captured.Length / sizeof(WCHAR), pre.Type,
                                   pre.Data, pre.DataSize);
            }
            unlock_key(body);
        }
    }
    if (cb_obj) {
        status = CmpCallPostCallback(REG_NT_POST_SET_VALUE_KEY, cb_obj, status, &pre, &cb_state);
        ObDereferenceObject(cb_obj);
    }
    ExFreePool(copy);
    KiFreeCapturedString(&captured);
    return status;
}

NTSTATUS NTAPI NtDeleteValueKey(HANDLE key, PUNICODE_STRING name)
{
    UNICODE_STRING captured;
    NTSTATUS status = KiCaptureUnicodeString(&captured, name);
    if (!NT_SUCCESS(status))
        return status;
    PVOID cb_obj = ref_key_for_cb(key);
    REG_DELETE_VALUE_KEY_INFO pre = {.Object = cb_obj, .ValueName = &captured};
    CM_CALL_STATE cb_state = {};
    if (cb_obj) {
        NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_DELETE_VALUE_KEY, &pre, &pre.CallContext, cb_obj,
                                             &pre.ObjectContext, &cb_state);
        if (cb_pre == STATUS_CALLBACK_BYPASS_ || !NT_SUCCESS(cb_pre)) {
            NTSTATUS st = cb_pre == STATUS_CALLBACK_BYPASS_ ? STATUS_SUCCESS : cb_pre;
            st = CmpCallPostCallback(REG_NT_POST_DELETE_VALUE_KEY, cb_obj, st, &pre, &cb_state);
            ObDereferenceObject(cb_obj);
            KiFreeCapturedString(&captured);
            return st;
        }
    }
    CM_KEY_BODY *body;
    CM_NODE *node;
    CM_TX_KEY *txk;
    status = lock_key_tx(key, KEY_SET_VALUE, TRUE, &body, &node, &txk);
    if (NT_SUCCESS(status)) {
        if (txk)
          status = tx_delete_value(txk, captured.Buffer,
                                   captured.Length / sizeof(WCHAR));
        else if (node_is_readonly_or_locked(node))
          status = STATUS_ACCESS_DENIED;
        else
          status = CmpDeleteValue(node, captured.Buffer,
                                  captured.Length / sizeof(WCHAR));
        unlock_key(body);
    }
    if (cb_obj) {
        status = CmpCallPostCallback(REG_NT_POST_DELETE_VALUE_KEY, cb_obj, status, &pre, &cb_state);
        ObDereferenceObject(cb_obj);
    }
    KiFreeCapturedString(&captured);
    return status;
}

static NTSTATUS delete_key(CM_NODE *node)
{
    NTSTATUS status = CmpLoadChildren(node);
    if (!NT_SUCCESS(status))
        return status;
    if (node_is_readonly_or_locked(node))
        return STATUS_ACCESS_DENIED;
    if (node->Child || !node->Parent || (node->Hive && node->Cell == node->Hive->RootCell)) {
        status = STATUS_CANNOT_DELETE;
    } else {
        LARGE_INTEGER changed = now();
        status = CmpJournalAppend(node, CM_JOURNAL_DELETE_KEY, 0, nullptr, 0, nullptr, 0, changed);
        if (!NT_SUCCESS(status))
            return status;
        invalidate_child_hash(node->Parent);
        invalidate_child_hash(node);
        CM_NODE **link = &node->Parent->Child;
        while (*link != node)
            link = &(*link)->Next;
        *link = node->Next;
        node->Flags |= CM_NODE_DELETED;
        node->Parent->LastWrite = changed;
        CmpNotifyChange(node->Parent, REG_NOTIFY_CHANGE_NAME);
        CmpNotifyKeyDeleted(node);
    }
    return status;
}

/*
 * a journaled deletion takes the keys below with it. a compacted journal no longer holds the deletions of keys
 * below a key deleted later, and those keys may still be in the hive the journal replays onto.
 */
static NTSTATUS delete_tree(CM_NODE *node)
{
    for (;;) {
        CM_NODE *leaf = node;
        NTSTATUS status = CmpLoadChildren(leaf);
        while (NT_SUCCESS(status) && leaf->Child) {
            leaf = leaf->Child;
            status = CmpLoadChildren(leaf);
        }
        if (NT_SUCCESS(status))
            status = delete_key(leaf);
        if (!NT_SUCCESS(status) || leaf == node)
            return status;
    }
}

NTSTATUS CmpRestoreJournal(const CmJournalRecord *record, const UCHAR *payload)
{
    /* the walk edits the path and needs room to follow a link. replay is single threaded at boot. */
    static PWCHAR path;
    if (!path)
        path = ExAllocatePool2(POOL_FLAG_NON_PAGED, MAX_PATH_CHARS * sizeof(WCHAR), KI_TAG('C', 'm', 'J', 'p'));
    if (!path)
        return STATUS_INSUFFICIENT_RESOURCES;
    ULONG prefix = 9;
    ULONG chars = record->path_bytes / sizeof(WCHAR) - prefix;
    memcpy(path, payload + prefix * sizeof(WCHAR), chars * sizeof(WCHAR));
    CM_PARSE_CONTEXT create = {TRUE, TRUE, 0, 0, TRUE};
    if (record->operation == CM_JOURNAL_CREATE_KEY && (record->type & CM_JOURNAL_LINK))
        create.Options = REG_OPTION_CREATE_LINK;
    BOOLEAN deleting = record->operation == CM_JOURNAL_DELETE_KEY || record->operation == CM_JOURNAL_DELETE_VALUE ||
                       record->operation == CM_JOURNAL_SET_SECURITY;
    CM_NODE *node;
    NTSTATUS status = walk(CmpRoot, path, chars, OBJ_OPENLINK, deleting ? nullptr : &create, &node);
    if (deleting && status == STATUS_OBJECT_NAME_NOT_FOUND)
        return STATUS_SUCCESS;
    /* Records under a volatile parent (for example an old user SID after machine.ini is recreated) cannot be replayed;
     * skip them instead of discarding the entire journal. */
    if (status == STATUS_CHILD_MUST_BE_VOLATILE)
        return STATUS_SUCCESS;
    if (!NT_SUCCESS(status))
        return status;
    if (node->Flags & CM_NODE_VOLATILE)
        return STATUS_REGISTRY_CORRUPT;
    const WCHAR *name = (const WCHAR *)(payload + record->path_bytes);
    const UCHAR *data = payload + record->path_bytes + record->name_bytes;
    switch (record->operation) {
    case CM_JOURNAL_CREATE_KEY:
        if (record->type & CM_JOURNAL_LINK)
            node->Flags |= CM_NODE_LINK;
        break;
    case CM_JOURNAL_SET_VALUE:
        status = CmpSetValue(node, name, record->name_bytes / sizeof(WCHAR), record->type, data, record->data_bytes);
        break;
    case CM_JOURNAL_DELETE_VALUE:
        status = CmpDeleteValue(node, name, record->name_bytes / sizeof(WCHAR));
        if (status == STATUS_OBJECT_NAME_NOT_FOUND)
            status = STATUS_SUCCESS;
        break;
    case CM_JOURNAL_DELETE_KEY:
        status = delete_tree(node);
        break;
    case CM_JOURNAL_SET_SECURITY: {
        SD_BLOB *sd;
        status = SeSdFromBytes(data, record->data_bytes, &sd);
        if (!NT_SUCCESS(status))
            return STATUS_REGISTRY_CORRUPT;
        SeSdDereference(node->Sd);
        node->Sd = sd;
        break;
    }
    default:
        return STATUS_REGISTRY_CORRUPT;
    }
    if (NT_SUCCESS(status)) {
        node->LastWrite.QuadPart = (LONGLONG)record->last_write;
        if (node->Parent && (record->operation == CM_JOURNAL_CREATE_KEY || record->operation == CM_JOURNAL_DELETE_KEY))
            node->Parent->LastWrite = node->LastWrite;
    }
    return status;
}

NTSTATUS NTAPI NtDeleteKey(HANDLE key)
{
    PVOID cb_obj = ref_key_for_cb(key);
    REG_DELETE_KEY_INFO pre = {.Object = cb_obj};
    CM_CALL_STATE cb_state = {};
    if (cb_obj) {
        NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_DELETE_KEY, &pre, &pre.CallContext, cb_obj,
                                             &pre.ObjectContext, &cb_state);
        if (cb_pre == STATUS_CALLBACK_BYPASS_ || !NT_SUCCESS(cb_pre)) {
            NTSTATUS st = cb_pre == STATUS_CALLBACK_BYPASS_ ? STATUS_SUCCESS : cb_pre;
            st = CmpCallPostCallback(REG_NT_POST_DELETE_KEY, cb_obj, st, &pre, &cb_state);
            ObDereferenceObject(cb_obj);
            return st;
        }
    }
    CM_KEY_BODY *body;
    CM_NODE *node;
    CM_TX_KEY *txk;
    NTSTATUS status = lock_key_tx(key, DELETE, TRUE, &body, &node, &txk);
    if (NT_SUCCESS(status)) {
        if (txk)
          status = tx_delete_key(body->Tx, txk);
        else
          status = delete_key(node);
        unlock_key(body);
    }
    if (cb_obj) {
        status = CmpCallPostCallback(REG_NT_POST_DELETE_KEY, cb_obj, status, &pre, &cb_state);
        ObDereferenceObject(cb_obj);
    }
    return status;
}

/*
 * CmBootAcceptFirstTime: the service control manager accepts the boot once, CM_BOOT_FLAG_ACCEPTED and up, which
 * tells the host the drivers of this boot are good. the registry was set up at boot, so the other flags of smss and
 * setup are refused as on a second call.
 */
static LONG g_boot_accepted;

NTSTATUS NTAPI NtInitializeRegistry(USHORT flag)
{
    if (flag < 2 || (KeGetPreviousMode() == UserMode && !SepSinglePrivilegeCheck(SE_TCB_PRIVILEGE, UserMode)))
        return STATUS_ACCESS_DENIED;
    if (__atomic_exchange_n(&g_boot_accepted, 1, __ATOMIC_ACQ_REL))
        return STATUS_ACCESS_DENIED;
    HalHypercall(MIME_HC_BOOT_STATUS, MIME_BOOT_ACCEPTED, 0, 0, 0, 0, 0, nullptr);
    ExpCompleteLibraries();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtFlushKey(HANDLE key)
{
  PVOID cb_obj = ref_key_for_cb(key);
  REG_FLUSH_KEY_INFO pre = {.Object = cb_obj};
  CM_CALL_STATE cb_state = {};
  if (cb_obj) {
    NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_FLUSH_KEY, &pre,
                                         &pre.CallContext, cb_obj,
                                         &pre.ObjectContext, &cb_state);
    if (cb_pre == STATUS_CALLBACK_BYPASS_ || !NT_SUCCESS(cb_pre)) {
      NTSTATUS st = cb_pre == STATUS_CALLBACK_BYPASS_ ? STATUS_SUCCESS : cb_pre;
      st = CmpCallPostCallback(REG_NT_POST_FLUSH_KEY, cb_obj, st, &pre,
                               &cb_state);
      ObDereferenceObject(cb_obj);
      return st;
    }
  }
  CM_KEY_BODY *body;
  CM_NODE *node;
  CM_TX_KEY *txk;
  NTSTATUS status = lock_key_tx(key, 0, FALSE, &body, &node, &txk);
  if (NT_SUCCESS(status)) {
    BOOLEAN is_volatile =
      txk != nullptr ||
      (node->Flags & (CM_NODE_VOLATILE | CM_NODE_APP_HIVE)) != 0;
    unlock_key(body);
    status = CmpJournalFlush(is_volatile);
  }
  if (cb_obj) {
    status = CmpCallPostCallback(REG_NT_POST_FLUSH_KEY, cb_obj, status, &pre,
                                 &cb_state);
    ObDereferenceObject(cb_obj);
  }
  return status;
}

#define ZW_WRAP(call)                                                                                             \
    PKTHREAD t_ = KiCurrentThread();                                                                              \
    KPROCESSOR_MODE old_ = t_->PreviousMode;                                                                      \
    t_->PreviousMode = KernelMode;                                                                                \
    NTSTATUS st_ = call;                                                                                          \
    t_->PreviousMode = old_;                                                                                      \
    return st_

NTSTATUS NTAPI ZwCreateKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, ULONG index,
                           PUNICODE_STRING klass, ULONG options, PULONG disposition)
{
    ZW_WRAP(NtCreateKey(handle, access, attributes, index, klass, options, disposition));
}

NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    ZW_WRAP(NtOpenKey(handle, access, attributes));
}

NTSTATUS NTAPI ZwOpenKeyEx(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, ULONG options)
{
    ZW_WRAP(NtOpenKeyEx(handle, access, attributes, options));
}

NTSTATUS NTAPI ZwQueryKey(HANDLE key, ULONG klass, PVOID info, ULONG length, PULONG returned)
{
    ZW_WRAP(NtQueryKey(key, klass, info, length, returned));
}

NTSTATUS NTAPI ZwEnumerateKey(HANDLE key, ULONG index, ULONG klass, PVOID info, ULONG length, PULONG returned)
{
    ZW_WRAP(NtEnumerateKey(key, index, klass, info, length, returned));
}

NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length,
                               PULONG returned)
{
    ZW_WRAP(NtQueryValueKey(key, name, klass, info, length, returned));
}

NTSTATUS NTAPI ZwEnumerateValueKey(HANDLE key, ULONG index, ULONG klass, PVOID info, ULONG length, PULONG returned)
{
    ZW_WRAP(NtEnumerateValueKey(key, index, klass, info, length, returned));
}

NTSTATUS NTAPI ZwSetValueKey(HANDLE key, PUNICODE_STRING name, ULONG title_index, ULONG type, PVOID data, ULONG size)
{
    ZW_WRAP(NtSetValueKey(key, name, title_index, type, data, size));
}

NTSTATUS NTAPI ZwDeleteKey(HANDLE key)
{
    ZW_WRAP(NtDeleteKey(key));
}

NTSTATUS NTAPI ZwDeleteValueKey(HANDLE key, PUNICODE_STRING name)
{
    ZW_WRAP(NtDeleteValueKey(key, name));
}

NTSTATUS NTAPI ZwFlushKey(HANDLE key)
{
    ZW_WRAP(NtFlushKey(key));
}

/* ------------------------------------------------------------------ queries for the kernel */

NTSTATUS CmQueryValue(PCWSTR key_path, PCWSTR name, PULONG type, PVOID data, PULONG length)
{
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = CmpOpenPath(key_path, FALSE);
    CM_VALUE *v = nullptr;
    if (node) {
        CmpLoadValues(node);
        v = CmpFindValue(node, name, (ULONG)wcslen(name));
    }
    NTSTATUS status = STATUS_OBJECT_NAME_NOT_FOUND;
    if (v) {
        if (type)
            *type = v->Type;
        status = v->DataLength <= *length ? STATUS_SUCCESS : STATUS_BUFFER_OVERFLOW;
        if (NT_SUCCESS(status))
            memcpy(data, v->Data, v->DataLength);
        *length = v->DataLength;
    }
    CmpUnlock();
    return status;
}

/* for the file system, which is asked while the registry may be opening its own files: no answer from a thread that holds the registry. */
NTSTATUS CmQueryValueUnlessBusy(PCWSTR key_path, PCWSTR name, PULONG type, PVOID data, PULONG length)
{
    if (!CmpRoot || CmpLock.Owner == KiCurrentThread())
        return STATUS_UNSUCCESSFUL;
    return CmQueryValue(key_path, name, type, data, length);
}

NTSTATUS CmSetValue(PCWSTR key_path, PCWSTR name, ULONG type, const void *data, ULONG length)
{
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = CmpOpenPath(key_path, TRUE);
    NTSTATUS status = node ? CmpSetValue(node, name, (ULONG)wcslen(name), type, data, length) : STATUS_OBJECT_NAME_NOT_FOUND;
    CmpUnlock();
    return status;
}

NTSTATUS CmDeleteValue(PCWSTR key_path, PCWSTR name)
{
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = CmpOpenPath(key_path, FALSE);
    NTSTATUS status = node ? CmpDeleteValue(node, name, (ULONG)wcslen(name)) : STATUS_OBJECT_NAME_NOT_FOUND;
    CmpUnlock();
    return status;
}

/* the key goes with the keys below it. */
NTSTATUS CmDeleteKey(PCWSTR key_path)
{
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = CmpOpenPath(key_path, FALSE);
    NTSTATUS status = node ? delete_tree(node) : STATUS_OBJECT_NAME_NOT_FOUND;
    CmpUnlock();
    return status;
}

/* what an open of the key with this access answers to the thread when a driver forces the check. */
NTSTATUS CmCheckAccess(PCWSTR key_path, ACCESS_MASK access)
{
    BOOLEAN required = SeAccessCheckRequired();
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = CmpOpenPath(key_path, FALSE);
    NTSTATUS status = node ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
    if (node && required) {
        SD_BLOB *sd;
        status = effective_sd(node, &sd);
        if (NT_SUCCESS(status)) {
            ACCESS_MASK granted;
            status = SeCheckAccess(sd, key_mapping(), access, 0, 0, &granted);
            SeSdDereference(sd);
        }
    }
    CmpUnlock();
    return status;
}

NTSTATUS CmEnumerateValues(PCWSTR key_path, void (*fn)(PVOID ctx, PCWSTR name, ULONG name_chars, ULONG type,
                                                        const void *data, ULONG length),
                           PVOID ctx)
{
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = CmpOpenPath(key_path, FALSE);
    if (node) {
        CmpLoadValues(node);
        for (CM_VALUE *v = node->Values; v; v = v->Next)
            fn(ctx, v->Name, v->NameLength, v->Type, v->Data, v->DataLength);
    }
    CmpUnlock();
    return node ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS CmEnumerateSubkeys(PCWSTR key_path, void (*fn)(PVOID ctx, PCWSTR name, ULONG name_chars), PVOID ctx)
{
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = CmpOpenPath(key_path, FALSE);
    if (node && NT_SUCCESS(CmpLoadChildren(node)))
        for (CM_NODE *c = node->Child; c; c = c->Next)
            if (!(c->Flags & CM_NODE_DELETED))
                fn(ctx, c->Name, c->NameLength);
    CmpUnlock();
    return node ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

/* ------------------------------------------------------------------ boot */

static CM_HIVE *mount(CM_NODE *parent, PCWSTR name, PCWSTR file)
{
    CM_HIVE *hive;
    NTSTATUS status = CmpOpenHive(file, &hive);
    if (!NT_SUCCESS(status) || !CmpMount(parent, name, hive)) {
        KiLogPrintf("registry: cannot load the hive %ls: %08x", file, status);
        return nullptr;
    }
    return hive;
}

static void link_key(PCWSTR path, PCWSTR target)
{
    CM_NODE *node = CmpOpenPath(path, TRUE);
    if (!node)
        return;
    node->Flags |= CM_NODE_LINK | CM_NODE_VOLATILE;
    static const WCHAR name[] = L"SymbolicLinkValue";
    CmpSetValue(node, name, RTL_NUMBER_OF(name) - 1, REG_LINK, target, (ULONG)(wcslen(target) * sizeof(WCHAR)));
}

/*
 * the files of the hive of the user in its profile. NTUSER.DAT and its two logs are
 * there, hidden, and the registry holds them open and shares nothing, so that a program opens them for their attributes
 * and gets STATUS_SHARING_VIOLATION when it asks to read. mime keeps the hive of the user as the default one and the
 * journal, so the file is a copy of the default hive that is made once and never read back.
 */
static PFILE_OBJECT g_user_hive_files[3];
static HANDLE g_user_hive_handles[3]; /* the share of a file ends with its handle, so each stays open. */

static void hold_user_hive_files(void)
{
    static const PCWSTR leaves[] = {L"NTUSER.DAT", L"ntuser.dat.LOG1", L"ntuser.dat.LOG2"};
    static const ULONG attributes[] = {FILE_ATTRIBUTE_HIDDEN, FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM,
                                       FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM};
    WCHAR user[RTL_NUMBER_OF(HalBootInfo->user_name) + 1] = {};
    for (ULONG i = 0; i < RTL_NUMBER_OF(HalBootInfo->user_name) && HalBootInfo->user_name[i]; i++)
        user[i] = (WCHAR)(UCHAR)HalBootInfo->user_name[i];
    if (!user[0])
        return;
    for (ULONG i = 0; i < RTL_NUMBER_OF(leaves); i++) {
        WCHAR text[160] = {};
        _snwprintf(text, RTL_NUMBER_OF(text) - 1, L"\\??\\C:\\Users\\%ls\\%ls", user, leaves[i]);
        UNICODE_STRING path;
        RtlInitUnicodeString(&path, text);
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
        HANDLE handle;
        IO_STATUS_BLOCK io = {};
        NTSTATUS status = IopCreateFile(&handle, FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, &oa, &io, attributes[i], 0,
                                        FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, KernelMode);
        if (!NT_SUCCESS(status)) {
            KiLogPrintf("registry: the profile has no %ls: %08x", leaves[i], status);
            continue;
        }
        g_user_hive_handles[i] = handle;
        status = ObReferenceHandle(handle, IoFileObjectTypeObject, KernelMode, (PVOID *)&g_user_hive_files[i], nullptr);
        if (!NT_SUCCESS(status) || i || io.Information != FILE_CREATED || !g_user_hive || !g_user_hive->Image)
            continue;
        for (ULONG64 done = 0; done < g_user_hive->Size;) {
            ULONG chunk = g_user_hive->Size - done > 0x10000 ? 0x10000 : (ULONG)(g_user_hive->Size - done), written = 0;
            if (!NT_SUCCESS(IoWriteFileObject(g_user_hive_files[i], g_user_hive->Image + done, chunk, done, &written)) ||
                !written)
                break;
            done += written;
        }
    }
}

static POBJECT_TYPE ensure_tx_type(void);

void CmInitSystem1(void)
{
    ExInitializeFastMutex(&CmpLock);
    InitializeListHead(&CmpOpenKeys);
    KeInitializeSpinLock(&CmpOpenKeysLock);
    CmpOpenKeysReady = TRUE;
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = 0xF003F;
    init.ParseProcedure = key_parse;
    init.CloseProcedure = key_close;
    init.DeleteProcedure = key_delete_body;
    ObSetGenericMapping(&init, 0x20019, 0x20006, 0x20019, 0xF003F);
    init.GetSecurity = key_get_security;
    init.PutSecurity = key_put_security;
    CmKeyType = ObCreateObjectType(L"Key", &init);
    ensure_tx_type();
    CmpNotifyInitialize();

    static const WCHAR registry[] = L"REGISTRY";
    CmpRoot = new_node(nullptr, registry, RTL_NUMBER_OF(registry) - 1);
    CmpRoot->Flags = CM_NODE_CHILDREN_LOADED | CM_NODE_VALUES_LOADED | CM_NODE_VOLATILE;
    PVOID root;
    if (!CmpRoot || !NT_SUCCESS(new_body(CmpRoot, &root)))
        KeBugCheckEx(0x00000067, 1, 0, 0, 0); /* CONFIG_INITIALIZATION_FAILED */
    OBJECT_TO_HEADER(root)->Flags |= OB_FLAG_PERMANENT;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"REGISTRY");
    ObInsertIntoDirectory(ObRootDirectory, root, &name);

    ExAcquireFastMutex(&CmpLock);
    CM_NODE *machine = CmpCreateChild(CmpRoot, L"MACHINE", 7, CM_NODE_VOLATILE);
    CM_NODE *user = CmpCreateChild(CmpRoot, L"USER", 4, CM_NODE_VOLATILE);
    CmpCreateChild(CmpRoot, L"A", 1, CM_NODE_VOLATILE);
    CmpCreateChild(CmpRoot, L"WC", 2, CM_NODE_VOLATILE);
    CmpCreateChild(machine, L"HARDWARE", 8, CM_NODE_VOLATILE);
    CmpCreateChild(machine, L"SAM", 3, CM_NODE_VOLATILE);
    /*
     * the hive of the security authority, where its secrets are. it is kept by the journal, and only the system opens
     * it: the administrators can read and change its descriptor, as on windows.
     */
    CM_NODE *security = CmpCreateChild(machine, L"SECURITY", 8, 0);
    if (security) {
        SD_ACE aces[] = {{CONTAINER_INHERIT_ACE, KEY_ALL_ACCESS_, SeSidSystem},
                         {CONTAINER_INHERIT_ACE, 0x60000, SeSidAdministrators}};
        SD_BLOB *sd;
        if (NT_SUCCESS(SeSdBuild(SeSidAdministrators, SeSidSystem, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, aces, 2, &sd)))
            security->Sd = sd;
    }
    mount(machine, L"SYSTEM", L"\\SystemRoot\\System32\\config\\SYSTEM");
    mount(machine, L"SOFTWARE", L"\\SystemRoot\\System32\\config\\SOFTWARE");
    mount(user, L".DEFAULT", L"\\SystemRoot\\System32\\config\\DEFAULT");

    /* the logged on user's hive, which the profile service loads on windows. every profile starts as the default one. */
    WCHAR sid[96] = {};
    _snwprintf(sid, RTL_NUMBER_OF(sid) - 1, L"S-1-5-21-%u-%u-%u-1001", HalBootInfo->user_sid[0], HalBootInfo->user_sid[1],
             HalBootInfo->user_sid[2]);
    g_user_hive = mount(user, sid, L"\\??\\C:\\Users\\Default\\NTUSER.DAT");
    g_user_key = user;
    /*
     * the two service accounts have a hive of their own on windows, where their programs keep settings and the store of
     * their certificates. here the keys of the accounts are kept by the journal like the changes of every other key, so
     * the roots are not volatile and they exist before the journal is replayed.
     */
    static const UCHAR local_service[12] = {1, 1, 0, 0, 0, 0, 0, 5, 19, 0, 0, 0};
    static const UCHAR network_service[12] = {1, 1, 0, 0, 0, 0, 0, 5, 20, 0, 0, 0};
    CM_NODE *accounts[2] = {CmpCreateChild(user, L"S-1-5-19", 8, 0), CmpCreateChild(user, L"S-1-5-20", 8, 0)};
    for (int i = 0; i < 2; i++) {
        if (!accounts[i])
            continue;
        /* the account, the system and the administrators, over the keys below. */
        SD_ACE aces[] = {{CONTAINER_INHERIT_ACE, KEY_ALL_ACCESS_, SeSidSystem},
                         {CONTAINER_INHERIT_ACE, KEY_ALL_ACCESS_, SeSidAdministrators},
                         {CONTAINER_INHERIT_ACE, KEY_ALL_ACCESS_, i ? network_service : local_service}};
        SD_BLOB *sd;
        if (NT_SUCCESS(SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, aces, 3, &sd))) {
            accounts[i]->Sd = sd;
        }
    }
    CmpJournalInitialize();
    hold_user_hive_files();

    /* the current control set, from the restored Select key. */
    ULONG current = 1;
    CM_NODE *select = CmpOpenPath(L"\\REGISTRY\\MACHINE\\SYSTEM\\Select", FALSE);
    if (select) {
        CmpLoadValues(select);
        CM_VALUE *v = CmpFindValue(select, L"Current", 7);
        if (v && v->Type == REG_DWORD && v->DataLength == 4)
            memcpy(&current, v->Data, 4);
    }
    WCHAR target[64] = {};
    _snwprintf(target, RTL_NUMBER_OF(target) - 1, L"\\REGISTRY\\MACHINE\\SYSTEM\\ControlSet%03u", current);
    link_key(L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet", target);
    link_key(L"\\REGISTRY\\USER\\S-1-5-18", L"\\REGISTRY\\USER\\.DEFAULT");
    /* the installer catalog exists from the start, so its write rule applies. */
    CmpOpenPath(L"\\REGISTRY\\MACHINE\\SOFTWARE\\Classes\\Installer", TRUE);
    /* and AppDataLow, which every profile has from the start. */
    WCHAR low_path[200] = {};
    _snwprintf(low_path, RTL_NUMBER_OF(low_path) - 1, L"\\REGISTRY\\USER\\%s\\Software\\AppDataLow", sid);
    CmpOpenPath(low_path, TRUE);
    g_machine_key = machine;

    CmpUnlock();

    CmpSpecialize();
    CmpImportHostRoots();
    ExAcquireFastMutex(&CmpLock);
    CmpJournalEnable();
    CmpUnlock();
    CmpJournalStart();
}

NTSTATUS NTAPI NtLoadKeyEx(POBJECT_ATTRIBUTES target, POBJECT_ATTRIBUTES source,
                           ULONG flags, HANDLE trust_key, HANDLE event,
                           ACCESS_MASK access, PHANDLE root, PVOID reserved);

NTSTATUS NTAPI NtLoadKey2(POBJECT_ATTRIBUTES target, POBJECT_ATTRIBUTES source,
                          ULONG flags)
{
  if (KeGetPreviousMode() == UserMode &&
      !SeThreadHasPrivilege(SE_RESTORE_PRIVILEGE)) {
    return STATUS_PRIVILEGE_NOT_HELD;
  }
  return NtLoadKeyEx(target, source, flags, nullptr, nullptr, 0, nullptr,
                     nullptr);
}

NTSTATUS NTAPI NtLoadKey(POBJECT_ATTRIBUTES target, POBJECT_ATTRIBUTES source)
{
  return NtLoadKey2(target, source, 0);
}

#define REG_APP_HIVE_ 0x10

/* the text of an object name as a string with an end, in a pool block. */
static PWSTR terminated_name(PCUNICODE_STRING name)
{
    ULONG chars = name->Length / sizeof(WCHAR);
    PWSTR text = ExAllocatePool2(POOL_FLAG_NON_PAGED, (chars + 1) * sizeof(WCHAR), KI_TAG('C', 'm', 'L', 'n'));
    if (text)
        memcpy(text, name->Buffer, chars * sizeof(WCHAR));
    return text;
}

/*
 * a hive loaded for one program needs no privilege: its root is a key below \Registry\A that the caller names, and
 * the handle it gets is the only way to it. what is written stays in memory, the file is not changed.
 */
NTSTATUS NTAPI NtLoadKeyEx(POBJECT_ATTRIBUTES target, POBJECT_ATTRIBUTES source, ULONG flags, HANDLE trust_key,
                           HANDLE event, ACCESS_MASK access, PHANDLE root, PVOID reserved)
{
    if (!(flags & REG_APP_HIVE_))
        return STATUS_PRIVILEGE_NOT_HELD;
    if (!root || !target || !source)
        return STATUS_INVALID_PARAMETER;
    OBJECT_ATTRIBUTES target_oa, source_oa;
    UNICODE_STRING target_name, source_name;
    NTSTATUS status = ObCaptureObjectAttributes(target, &target_oa, &target_name);
    if (!NT_SUCCESS(status))
        return status;
    status = ObCaptureObjectAttributes(source, &source_oa, &source_name);
    if (!NT_SUCCESS(status)) {
        KiFreeCapturedString(&target_name);
        return status;
    }
    PWSTR target_path = target_oa.ObjectName ? terminated_name(target_oa.ObjectName) : nullptr;
    PWSTR source_path = source_oa.ObjectName ? terminated_name(source_oa.ObjectName) : nullptr;
    static const WCHAR below[] = L"\\REGISTRY\\A\\";
    CM_HIVE *hive = nullptr;
    BOOLEAN has_cb = CmpCallbacksPresent();
    REG_LOAD_KEY_INFO pre = {
      .Object = nullptr,
      .KeyName = target_oa.ObjectName,
      .SourceFile = source_oa.ObjectName,
      .Flags = flags,
      .TrustClassObject = nullptr,
      .UserEvent = nullptr,
      .DesiredAccess = access,
      .RootHandle = root,
    };
    CM_CALL_STATE cb_state = {};
    BOOLEAN do_op = TRUE;
    if (has_cb) {
      NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_LOAD_KEY, &pre,
                                           &pre.CallContext, nullptr,
                                           &pre.ObjectContext, &cb_state);
      if (cb_pre == STATUS_CALLBACK_BYPASS_) {
        do_op = FALSE;
        status = STATUS_SUCCESS;
      }
      else if (!NT_SUCCESS(cb_pre)) {
        do_op = FALSE;
        status = cb_pre;
      }
    }
    if (do_op) {
      if (!target_path || !source_path)
        status = STATUS_INSUFFICIENT_RESOURCES;
      else if (target_oa.RootDirectory ||
               wcslen(target_path) <= RTL_NUMBER_OF(below) - 1 ||
               compare_names(target_path, RTL_NUMBER_OF(below) - 1, below,
                             RTL_NUMBER_OF(below) - 1) != 0 ||
               wcschr(target_path + RTL_NUMBER_OF(below) - 1, L'\\'))
        status = STATUS_INVALID_PARAMETER;
      else
        status = CmpOpenHive(source_path, &hive);
      if (NT_SUCCESS(status)) {
        ExAcquireFastMutex(&CmpLock);
        CM_NODE *node = CmpOpenPath(target_path, FALSE);
        if (node || !(node = CmpOpenPath(target_path, TRUE))) {
          status = node ? STATUS_OBJECT_NAME_COLLISION
                        : STATUS_INSUFFICIENT_RESOURCES;
          ObDereferenceObject(hive->File);
          ExFreePool(hive);
        }
        else {
          CM_HIVE_KEY key;
          if (NT_SUCCESS(CmpReadKey(hive, hive->RootCell, &key)))
            node->LastWrite = key.LastWrite;
          node->Hive = hive;
          node->Cell = hive->RootCell;
          node->Flags = CM_NODE_APP_HIVE;
        }
        PVOID body = nullptr;
        if (NT_SUCCESS(status))
          status = new_body(node, &body);
        CmpUnlock();
        HANDLE h = nullptr;
        if (NT_SUCCESS(status))
          status = ObInsertObject(body, access ? access : KEY_ALL_ACCESS_, 0,
                                  &h);
        if (NT_SUCCESS(status))
          status = ObStoreHandle(root, h);
      }
    }
    if (has_cb) {
      status = CmpCallPostCallback(REG_NT_POST_LOAD_KEY, nullptr, status,
                                   &pre, &cb_state);
    }
    if (target_path)
        ExFreePool(target_path);
    if (source_path)
        ExFreePool(source_path);
    KiFreeCapturedString(&source_name);
    KiFreeCapturedString(&target_name);
    return status;
}

static NTSTATUS unload_key_notify(POBJECT_ATTRIBUTES target, HANDLE event)
{
  (void)event;
  if (!CmpCallbacksPresent() || !target)
    return STATUS_PRIVILEGE_NOT_HELD;
  CM_KEY_BODY *body = nullptr;
  NTSTATUS ref = CmpReferenceKeyByName(target, KeGetPreviousMode(), 0, &body);
  if (!NT_SUCCESS(ref) || !body)
    return STATUS_PRIVILEGE_NOT_HELD;
  REG_UNLOAD_KEY_INFO pre = {.Object = body, .UserEvent = nullptr};
  CM_CALL_STATE cb_state = {};
  NTSTATUS cb_pre = CmpCallPreCallback(REG_NT_PRE_UNLOAD_KEY, &pre,
                                       &pre.CallContext, body,
                                       &pre.ObjectContext, &cb_state);
  NTSTATUS status = STATUS_PRIVILEGE_NOT_HELD;
  if (cb_pre == STATUS_CALLBACK_BYPASS_)
    status = STATUS_SUCCESS;
  else if (!NT_SUCCESS(cb_pre))
    status = cb_pre;
  status = CmpCallPostCallback(REG_NT_POST_UNLOAD_KEY, body, status, &pre,
                               &cb_state);
  ObDereferenceObject(body);
  return status;
}

NTSTATUS NTAPI NtUnloadKey(POBJECT_ATTRIBUTES target)
{
  return unload_key_notify(target, nullptr);
}

NTSTATUS NTAPI NtUnloadKey2(POBJECT_ATTRIBUTES target, ULONG flags)
{
  (void)flags;
  return unload_key_notify(target, nullptr);
}

NTSTATUS NTAPI NtUnloadKeyEx(POBJECT_ATTRIBUTES target, HANDLE event)
{
  return unload_key_notify(target, event);
}

static BOOLEAN node_is_under(const CM_NODE *ancestor, const CM_NODE *node)
{
  for (const CM_NODE *n = node; n; n = n->Parent) {
    if (n == ancestor)
      return TRUE;
  }

  return FALSE;
}

static BOOLEAN subtree_has_locked(CM_NODE *node)
{
  if (node_is_readonly_or_locked(node))
    return TRUE;

  for (CM_NODE *c = node->Child; c; c = c->Next) {
    if (!(c->Flags & CM_NODE_DELETED) && subtree_has_locked(c))
      return TRUE;
  }

  return FALSE;
}

static BOOLEAN has_open_strict_subkeys(CM_NODE *target)
{
  if (!CmpOpenKeysReady)
    return FALSE;

  BOOLEAN found = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&CmpOpenKeysLock, &irql);
  for (PLIST_ENTRY e = CmpOpenKeys.Flink; e != &CmpOpenKeys; e = e->Flink) {
    CM_KEY_BODY *b = CONTAINING_RECORD(e, CM_KEY_BODY, OpenLinks);
    LONG_PTR hc =
      __atomic_load_n(&OBJECT_TO_HEADER(b)->HandleCount, __ATOMIC_ACQUIRE);
    if (hc <= 0)
      continue;
    CM_NODE *n = b->Node;
    if (!n && b->TxKey)
      n = b->TxKey->RealNode;
    if (!n || n == target || (n->Flags & CM_NODE_DELETED))
      continue;
    if (node_is_under(target, n)) {
      found = TRUE;
      break;
    }
  }
  KeReleaseSpinLock(&CmpOpenKeysLock, irql);
  return found;
}

static NTSTATUS materialize_tree(CM_NODE *node, ULONG depth)
{
  if (depth > 512u)
    return STATUS_NAME_TOO_LONG;

  NTSTATUS status = CmpLoadChildren(node);
  if (!NT_SUCCESS(status))
    return status;

  status = CmpLoadValues(node);
  if (!NT_SUCCESS(status))
    return status;

  if (node->Hive && !node->Sd && !(node->Flags & CM_NODE_SD_UNREADABLE)) {
    SD_BLOB *sd = nullptr;
    if (NT_SUCCESS(CmpReadSecurity(node->Hive, node->Cell, &sd)))
      node->Sd = sd;
    else
      node->Flags |= CM_NODE_SD_UNREADABLE;
  }

  node->Hive = nullptr;
  node->Cell = 0;

  for (CM_NODE *c = node->Child; c; c = c->Next) {
    if (c->Flags & CM_NODE_DELETED)
      continue;
    status = materialize_tree(c, depth + 1u);
    if (!NT_SUCCESS(status))
      return status;
  }

  return STATUS_SUCCESS;
}

static NTSTATUS journal_node_contents(CM_NODE *node, ULONG depth);

static NTSTATUS journal_tree(CM_NODE *node, ULONG depth)
{
  if (depth > 512u)
    return STATUS_NAME_TOO_LONG;

  if (node->Flags & (CM_NODE_VOLATILE | CM_NODE_APP_HIVE))
    return STATUS_SUCCESS;

  NTSTATUS status = CmpJournalAppend(
    node, CM_JOURNAL_CREATE_KEY,
    (node->Flags & CM_NODE_LINK) ? CM_JOURNAL_LINK : 0, nullptr, 0, nullptr, 0,
    node->LastWrite);
  if (!NT_SUCCESS(status))
    return status;

  return journal_node_contents(node, depth);
}

static NTSTATUS journal_node_contents(CM_NODE *node, ULONG depth)
{
  if (depth > 512u)
    return STATUS_NAME_TOO_LONG;

  if (node->Flags & (CM_NODE_VOLATILE | CM_NODE_APP_HIVE))
    return STATUS_SUCCESS;

  NTSTATUS status = STATUS_SUCCESS;
  if (node->Sd) {
    status = CmpJournalAppend(node, CM_JOURNAL_SET_SECURITY, 0, nullptr, 0,
                              node->Sd->Data, node->Sd->Length,
                              node->LastWrite);
    if (!NT_SUCCESS(status))
      return status;
  }

  for (CM_VALUE *v = node->Values; v; v = v->Next) {
    status = CmpJournalAppend(node, CM_JOURNAL_SET_VALUE, v->Type, v->Name,
                              v->NameLength, v->Data, v->DataLength,
                              node->LastWrite);
    if (!NT_SUCCESS(status))
      return status;
  }

  for (CM_NODE *c = node->Child; c; c = c->Next) {
    if (c->Flags & CM_NODE_DELETED)
      continue;
    status = journal_tree(c, depth + 1u);
    if (!NT_SUCCESS(status))
      return status;
  }

  return STATUS_SUCCESS;
}

static void propagate_flags(CM_NODE *node, ULONG flags)
{
  node->Flags |= flags;
  for (CM_NODE *c = node->Child; c; c = c->Next)
    propagate_flags(c, flags);
}

static NTSTATUS swap_subtree_locked(CM_NODE *node, CM_NODE *staged,
                                    ULONG flags)
{
  if (!node || (node->Flags & CM_NODE_DELETED))
    return STATUS_KEY_DELETED;

  if (node == CmpRoot || subtree_has_locked(node))
    return STATUS_ACCESS_DENIED;

  if (!(flags & REG_FORCE_RESTORE) && has_open_strict_subkeys(node))
    return STATUS_ACCESS_DENIED;

  NTSTATUS status = CmpLoadChildren(node);
  if (!NT_SUCCESS(status))
    return status;

  status = CmpLoadValues(node);
  if (!NT_SUCCESS(status))
    return status;

  while (node->Child) {
    status = delete_tree(node->Child);
    if (!NT_SUCCESS(status))
      return status;
  }

  LARGE_INTEGER changed = now();
  while (node->Values) {
    CM_VALUE *v = node->Values;
    if (!(node->Flags & (CM_NODE_VOLATILE | CM_NODE_APP_HIVE))) {
      status = CmpJournalAppend(node, CM_JOURNAL_DELETE_VALUE, 0, v->Name,
                                v->NameLength, nullptr, 0, changed);
      if (!NT_SUCCESS(status))
        return status;
    }
    node->Values = v->Next;
    if (v->Data)
      ExFreePool(v->Data);
    ExFreePool(v);
  }

  node->Hive = nullptr;
  node->Cell = 0;
  node->Flags |= CM_NODE_CHILDREN_LOADED | CM_NODE_VALUES_LOADED;

  ULONG inherit_flags = node->Flags & (CM_NODE_VOLATILE | CM_NODE_APP_HIVE);
  if (flags & REG_WHOLE_HIVE_VOLATILE) {
    inherit_flags |= CM_NODE_VOLATILE;
    node->Flags |= CM_NODE_VOLATILE;
  }

  node->Values = staged->Values;
  staged->Values = nullptr;

  invalidate_child_hash(node);
  invalidate_child_hash(staged);
  node->Child = staged->Child;
  staged->Child = nullptr;
  for (CM_NODE *c = node->Child; c; c = c->Next) {
    c->Parent = node;
    if (inherit_flags)
      propagate_flags(c, inherit_flags);
  }

  if (staged->Sd) {
    SD_BLOB *old = node->Sd;
    node->Sd = staged->Sd;
    staged->Sd = nullptr;
    SeSdDereference(old);
  }

  node->LastWrite = staged->LastWrite.QuadPart ? staged->LastWrite : changed;
  CmpFreeDetachedTree(staged);

  status = journal_node_contents(node, 0);
  CmpNotifyChange(node, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET |
                          REG_NOTIFY_CHANGE_ATTRIBUTES |
                          REG_NOTIFY_CHANGE_SECURITY);
  return status;
}

static NTSTATUS validate_key_leaf_name(const WCHAR *name, ULONG chars)
{
  if (!chars || chars > 255u)
    return STATUS_INVALID_PARAMETER;

  for (ULONG i = 0; i < chars; i++) {
    if (!name[i] || name[i] == L'\\')
      return STATUS_INVALID_PARAMETER;
  }

  return STATUS_SUCCESS;
}

static NTSTATUS rename_node_locked(CM_NODE *node, const WCHAR *new_name,
                                   ULONG chars)
{
  NTSTATUS status = validate_key_leaf_name(new_name, chars);
  if (!NT_SUCCESS(status))
    return status;

  if (!node->Parent || node == CmpRoot || node->Parent == CmpRoot ||
      (node->Hive && node->Cell == node->Hive->RootCell)) {
    return STATUS_ACCESS_DENIED;
  }

  if (node_is_readonly_or_locked(node) ||
      node_is_readonly_or_locked(node->Parent)) {
    return STATUS_ACCESS_DENIED;
  }

  status = CmpLoadChildren(node->Parent);
  if (!NT_SUCCESS(status))
    return status;

  CM_NODE *existing = CmpFindChild(node->Parent, new_name, chars);
  if (existing && existing != node)
    return STATUS_OBJECT_NAME_COLLISION;

  if (existing == node) {
    memcpy(node->Name, new_name, chars * sizeof(WCHAR));
    node->LastWrite = now();
    CmpNotifyChange(node->Parent, REG_NOTIFY_CHANGE_NAME);
    return STATUS_SUCCESS;
  }

  status = materialize_tree(node, 0);
  if (!NT_SUCCESS(status))
    return status;

  PWCHAR new_buf = nullptr;
  if (chars > node->NameCapacity) {
    new_buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, chars * sizeof(WCHAR),
                              KI_TAG('C', 'm', 'R', 'n'));
    if (!new_buf)
      return STATUS_INSUFFICIENT_RESOURCES;
  }

  LARGE_INTEGER changed = now();
  if (!(node->Flags & (CM_NODE_VOLATILE | CM_NODE_APP_HIVE))) {
    status = CmpJournalAppend(node, CM_JOURNAL_DELETE_KEY, 0, nullptr, 0,
                              nullptr, 0, changed);
    if (!NT_SUCCESS(status)) {
      if (new_buf)
        ExFreePool(new_buf);
      return status;
    }
  }

  invalidate_child_hash(node->Parent);
  CM_NODE **link = &node->Parent->Child;
  while (*link && *link != node)
    link = &(*link)->Next;
  if (*link == node)
    *link = node->Next;
  node->Next = nullptr;

  if (new_buf) {
    if (node->Name && node->Name != node->InlineName)
      ExFreePool(node->Name);
    node->Name = new_buf;
    node->NameCapacity = (USHORT)chars;
  }

  memcpy(node->Name, new_name, chars * sizeof(WCHAR));
  node->NameLength = (USHORT)chars;
  node->NameHash = hash_name(new_name, chars);
  node->LastWrite = changed;
  node->Parent->LastWrite = changed;
  link_child(node->Parent, node);

  status = journal_tree(node, 0);
  CmpNotifyChange(node->Parent, REG_NOTIFY_CHANGE_NAME);
  CmpNotifyChange(node, REG_NOTIFY_CHANGE_NAME);
  return status;
}

static NTSTATUS tx_rename_key(CM_REG_TX *tx, CM_TX_KEY *tk,
                              const WCHAR *new_name, ULONG chars)
{
  NTSTATUS status = validate_key_leaf_name(new_name, chars);
  if (!NT_SUCCESS(status))
    return status;

  if (tk->RealNode) {
    if (!tk->RealNode->Parent || tk->RealNode == CmpRoot ||
        tk->RealNode->Parent == CmpRoot ||
        (tk->RealNode->Hive &&
         tk->RealNode->Cell == tk->RealNode->Hive->RootCell)) {
      return STATUS_ACCESS_DENIED;
    }
    if (node_is_readonly_or_locked(tk->RealNode) ||
        node_is_readonly_or_locked(tk->RealNode->Parent)) {
      return STATUS_ACCESS_DENIED;
    }
  }

  CM_NODE *parent_real =
    tk->ParentTx ? tk->ParentTx->RealNode
                 : (tk->RealParent ? tk->RealParent
                                   : (tk->RealNode ? tk->RealNode->Parent
                                                   : nullptr));
  CM_TX_KEY *other_tx =
    tx_find_child_key(tx, parent_real, tk->ParentTx, new_name, chars);
  if (other_tx && !other_tx->Deleted && other_tx != tk)
    return STATUS_OBJECT_NAME_COLLISION;

  if (parent_real) {
    status = CmpLoadChildren(parent_real);
    if (!NT_SUCCESS(status))
      return status;
    CM_NODE *other_real = CmpFindChild(parent_real, new_name, chars);
    if (other_real && other_real != tk->RealNode) {
      CM_TX_KEY *ov = tx_find_overlay_for_real(tx, other_real);
      if (!ov || (!ov->Deleted && !ov->Renamed))
        return STATUS_OBJECT_NAME_COLLISION;
    }
  }

  if (chars > tk->NameCapacity) {
    PWCHAR buf = ExAllocatePool2(POOL_FLAG_NON_PAGED, chars * sizeof(WCHAR),
                                 KI_TAG('C', 'm', 'T', 'r'));
    if (!buf)
      return STATUS_INSUFFICIENT_RESOURCES;
    if (tk->Name && tk->Name != tk->InlineName)
      ExFreePool(tk->Name);
    tk->Name = buf;
    tk->NameCapacity = (USHORT)chars;
  }

  memcpy(tk->Name, new_name, chars * sizeof(WCHAR));
  tk->NameLength = (USHORT)chars;
  tk->Renamed = TRUE;
  tk->LastWrite = now();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSaveKeyEx(HANDLE key_handle, HANDLE file_handle, ULONG format)
{
  if (format != REG_STANDARD_FORMAT && format != REG_LATEST_FORMAT &&
      format != REG_NO_COMPRESSION) {
    return STATUS_INVALID_PARAMETER;
  }

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && !SepSinglePrivilegeCheck(SE_BACKUP_PRIVILEGE, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  CM_KEY_BODY *body = nullptr;
  NTSTATUS status =
    ObReferenceHandle(key_handle, CmKeyType, mode, (PVOID *)&body, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  PFILE_OBJECT file = nullptr;
  status = ObReferenceHandleAccess(file_handle, FILE_WRITE_DATA,
                                   IoFileObjectTypeObject, mode,
                                   (PVOID *)&file, __func__);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(body);
    return status;
  }

  PUCHAR hive_buf = nullptr;
  ULONG hive_size = 0;

  ExAcquireFastMutex(&CmpLock);
  CM_NODE *node = body->Node;
  if (!node && body->Tx && body->Tx->State == CM_TX_COMMITTED && body->TxKey)
    node = body->TxKey->RealNode;

  if ((body->Tx && body->Tx->State == CM_TX_ACTIVE && body->TxKey &&
       body->TxKey->Deleted) ||
      !node || (node->Flags & CM_NODE_DELETED)) {
    status = STATUS_KEY_DELETED;
  }
  else {
    status = CmpSerializeHive(node, nullptr, &hive_buf, &hive_size);
  }
  CmpUnlock();

  if (NT_SUCCESS(status))
    status = CmpWriteHiveToFile(file, hive_buf, hive_size);

  if (hive_buf)
    ExFreePool(hive_buf);

  ObDereferenceObject(file);
  ObDereferenceObject(body);
  return status;
}

NTSTATUS NTAPI NtSaveKey(HANDLE key_handle, HANDLE file_handle)
{
  return NtSaveKeyEx(key_handle, file_handle, REG_STANDARD_FORMAT);
}

NTSTATUS NTAPI NtSaveMergedKeys(HANDLE high_precedence_key,
                                HANDLE low_precedence_key, HANDLE file_handle)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && !SepSinglePrivilegeCheck(SE_BACKUP_PRIVILEGE, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  CM_KEY_BODY *high_body = nullptr;
  NTSTATUS status = ObReferenceHandle(high_precedence_key, CmKeyType, mode,
                                      (PVOID *)&high_body, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  CM_KEY_BODY *low_body = nullptr;
  status = ObReferenceHandle(low_precedence_key, CmKeyType, mode,
                             (PVOID *)&low_body, nullptr);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(high_body);
    return status;
  }

  PFILE_OBJECT file = nullptr;
  status = ObReferenceHandleAccess(file_handle, FILE_WRITE_DATA,
                                   IoFileObjectTypeObject, mode,
                                   (PVOID *)&file, __func__);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(low_body);
    ObDereferenceObject(high_body);
    return status;
  }

  PUCHAR hive_buf = nullptr;
  ULONG hive_size = 0;

  ExAcquireFastMutex(&CmpLock);
  CM_NODE *hnode = high_body->Node;
  if (!hnode && high_body->Tx && high_body->Tx->State == CM_TX_COMMITTED &&
      high_body->TxKey) {
    hnode = high_body->TxKey->RealNode;
  }
  CM_NODE *lnode = low_body->Node;
  if (!lnode && low_body->Tx && low_body->Tx->State == CM_TX_COMMITTED &&
      low_body->TxKey) {
    lnode = low_body->TxKey->RealNode;
  }

  if (!hnode || (hnode->Flags & CM_NODE_DELETED) || !lnode ||
      (lnode->Flags & CM_NODE_DELETED)) {
    status = STATUS_KEY_DELETED;
  }
  else {
    status = CmpSerializeHive(hnode, lnode, &hive_buf, &hive_size);
  }
  CmpUnlock();

  if (NT_SUCCESS(status))
    status = CmpWriteHiveToFile(file, hive_buf, hive_size);

  if (hive_buf)
    ExFreePool(hive_buf);

  ObDereferenceObject(file);
  ObDereferenceObject(low_body);
  ObDereferenceObject(high_body);
  return status;
}

NTSTATUS NTAPI NtRestoreKey(HANDLE key_handle, HANDLE file_handle, ULONG flags)
{
  const ULONG valid_flags = REG_WHOLE_HIVE_VOLATILE | REG_REFRESH_HIVE |
                            REG_NO_LAZY_FLUSH | REG_FORCE_RESTORE;
  if (flags & ~valid_flags)
    return STATUS_INVALID_PARAMETER;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && !SepSinglePrivilegeCheck(SE_RESTORE_PRIVILEGE, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  CM_KEY_BODY *body = nullptr;
  NTSTATUS status =
    ObReferenceHandle(key_handle, CmKeyType, mode, (PVOID *)&body, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  PFILE_OBJECT file = nullptr;
  CM_HIVE *hive = nullptr;
  CM_NODE *staged = nullptr;

  if (file_handle) {
    status = ObReferenceHandleAccess(file_handle, FILE_READ_DATA,
                                     IoFileObjectTypeObject, mode,
                                     (PVOID *)&file, __func__);
    if (NT_SUCCESS(status))
      status = CmpOpenHiveFromFile(file, &hive);
    if (NT_SUCCESS(status)) {
      status = CmpLoadHiveTree(hive, hive->RootCell, 0, &staged);
      CmpCloseHive(hive);
      hive = nullptr;
    }
    if (file)
      ObDereferenceObject(file);
  }
  else if (flags & REG_REFRESH_HIVE) {
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = body->Node;
    if (!node || (node->Flags & CM_NODE_DELETED))
      status = STATUS_KEY_DELETED;
    else if (!node->Hive)
      status = STATUS_INVALID_PARAMETER;
    else
      status = CmpLoadHiveTree(node->Hive, node->Cell, 0, &staged);
    CmpUnlock();
  }
  else {
    status = STATUS_INVALID_HANDLE;
  }

  if (NT_SUCCESS(status)) {
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = body->Node;
    if (!node && body->Tx && body->Tx->State == CM_TX_COMMITTED && body->TxKey)
      node = body->TxKey->RealNode;

    status = swap_subtree_locked(node, staged, flags);
    if (!NT_SUCCESS(status))
      CmpFreeDetachedTree(staged);
    CmpUnlock();
  }

  ObDereferenceObject(body);
  return status;
}

NTSTATUS NTAPI NtReplaceKey(POBJECT_ATTRIBUTES new_file, HANDLE target_handle,
                            POBJECT_ATTRIBUTES old_file)
{
  if (!new_file || !old_file || !target_handle)
    return STATUS_INVALID_PARAMETER;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && !SepSinglePrivilegeCheck(SE_RESTORE_PRIVILEGE, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  OBJECT_ATTRIBUTES new_oa = {};
  UNICODE_STRING new_name = {};
  NTSTATUS status = ObCaptureObjectAttributes(new_file, &new_oa, &new_name);
  if (!NT_SUCCESS(status))
    return status;

  OBJECT_ATTRIBUTES old_oa = {};
  UNICODE_STRING old_name = {};
  status = ObCaptureObjectAttributes(old_file, &old_oa, &old_name);
  if (!NT_SUCCESS(status)) {
    KiFreeCapturedString(&new_name);
    return status;
  }

  CM_KEY_BODY *body = nullptr;
  status =
    ObReferenceHandle(target_handle, CmKeyType, mode, (PVOID *)&body, nullptr);
  if (!NT_SUCCESS(status)) {
    KiFreeCapturedString(&old_name);
    KiFreeCapturedString(&new_name);
    return status;
  }

  HANDLE new_fh = nullptr;
  IO_STATUS_BLOCK iosb = {};
  new_oa.Attributes |= OBJ_KERNEL_HANDLE;
  status = IopCreateFile(&new_fh, FILE_READ_DATA | SYNCHRONIZE, &new_oa, &iosb,
                         FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN,
                         FILE_NON_DIRECTORY_FILE |
                           FILE_SYNCHRONOUS_IO_NONALERT,
                         mode);

  CM_NODE *staged = nullptr;
  if (NT_SUCCESS(status)) {
    PFILE_OBJECT new_fobj = nullptr;
    status = ObReferenceHandle(new_fh, IoFileObjectTypeObject, KernelMode,
                               (PVOID *)&new_fobj, nullptr);
    ObCloseHandle(new_fh, KernelMode);
    if (NT_SUCCESS(status)) {
      CM_HIVE *hive = nullptr;
      status = CmpOpenHiveFromFile(new_fobj, &hive);
      if (NT_SUCCESS(status)) {
        status = CmpLoadHiveTree(hive, hive->RootCell, 0, &staged);
        CmpCloseHive(hive);
      }
      ObDereferenceObject(new_fobj);
    }
  }

  PUCHAR backup_buf = nullptr;
  ULONG backup_size = 0;
  if (NT_SUCCESS(status)) {
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = body->Node;
    if (!node && body->Tx && body->Tx->State == CM_TX_COMMITTED && body->TxKey)
      node = body->TxKey->RealNode;
    if (!node || (node->Flags & CM_NODE_DELETED))
      status = STATUS_KEY_DELETED;
    else if (node == CmpRoot || subtree_has_locked(node))
      status = STATUS_ACCESS_DENIED;
    else
      status = CmpSerializeHive(node, nullptr, &backup_buf, &backup_size);
    CmpUnlock();
  }

  if (NT_SUCCESS(status)) {
    HANDLE old_fh = nullptr;
    old_oa.Attributes |= OBJ_KERNEL_HANDLE;
    status = IopCreateFile(&old_fh, FILE_WRITE_DATA | SYNCHRONIZE, &old_oa,
                           &iosb, FILE_ATTRIBUTE_NORMAL, 0, FILE_CREATE,
                           FILE_NON_DIRECTORY_FILE |
                             FILE_SYNCHRONOUS_IO_NONALERT,
                           mode);
    if (NT_SUCCESS(status)) {
      PFILE_OBJECT old_fobj = nullptr;
      status = ObReferenceHandle(old_fh, IoFileObjectTypeObject, KernelMode,
                                 (PVOID *)&old_fobj, nullptr);
      ObCloseHandle(old_fh, KernelMode);
      if (NT_SUCCESS(status)) {
        status = CmpWriteHiveToFile(old_fobj, backup_buf, backup_size);
        ObDereferenceObject(old_fobj);
      }
    }
  }

  if (backup_buf)
    ExFreePool(backup_buf);

  if (NT_SUCCESS(status)) {
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = body->Node;
    if (!node && body->Tx && body->Tx->State == CM_TX_COMMITTED && body->TxKey)
      node = body->TxKey->RealNode;
    status = swap_subtree_locked(node, staged, REG_FORCE_RESTORE);
    if (!NT_SUCCESS(status))
      CmpFreeDetachedTree(staged);
    CmpUnlock();
  }
  else if (staged) {
    CmpFreeDetachedTree(staged);
  }

  ObDereferenceObject(body);
  KiFreeCapturedString(&old_name);
  KiFreeCapturedString(&new_name);
  return status;
}

NTSTATUS NTAPI NtRenameKey(HANDLE key_handle, PUNICODE_STRING new_name)
{
  if (!new_name)
    return STATUS_INVALID_PARAMETER;

  UNICODE_STRING captured = {};
  NTSTATUS status = KiCaptureUnicodeString(&captured, new_name);
  if (!NT_SUCCESS(status))
    return status;

  if (captured.Length & 1u) {
    KiFreeCapturedString(&captured);
    return STATUS_INVALID_PARAMETER;
  }

  ULONG chars = captured.Length / sizeof(WCHAR);
  status = validate_key_leaf_name(captured.Buffer, chars);
  if (!NT_SUCCESS(status)) {
    KiFreeCapturedString(&captured);
    return status;
  }

  CM_KEY_BODY *body = nullptr;
  CM_NODE *node = nullptr;
  CM_TX_KEY *txk = nullptr;
  status = lock_key_tx(key_handle, KEY_SET_VALUE | KEY_CREATE_SUB_KEY_, TRUE,
                       &body, &node, &txk);
  if (NT_SUCCESS(status)) {
    if (txk)
      status = tx_rename_key(body->Tx, txk, captured.Buffer, chars);
    else
      status = rename_node_locked(node, captured.Buffer, chars);
    unlock_key(body);
  }

  KiFreeCapturedString(&captured);
  return status;
}

typedef struct CM_EXTENDED_PARAMETER_ {
  ULONG64 TypeAndReserved;
  union {
    ULONG64 ULong64;
    PVOID Pointer;
    SIZE_T Size;
    HANDLE Handle;
    ULONG ULong;
    ACCESS_MASK AccessMask;
  };
} CM_EXTENDED_PARAMETER_;

MIME_STATIC_ASSERT(sizeof(CM_EXTENDED_PARAMETER_) == 16,
                   "CM_EXTENDED_PARAMETER");

#define CM_EXT_PARAM_TRUST_CLASS_KEY 1u
#define CM_EXT_PARAM_EVENT 2u
#define CM_EXT_PARAM_FILE_ACCESS_TOKEN 3u

static BOOLEAN valid_load_target_path(PCWSTR path, BOOLEAN app_hive)
{
  if (app_hive) {
    static const WCHAR prefix[] = L"\\REGISTRY\\A\\";
    ULONG plen = RTL_NUMBER_OF(prefix) - 1u;
    return wcslen(path) > plen &&
           compare_names(path, plen, prefix, plen) == 0 &&
           !wcschr(path + plen, L'\\');
  }

  static const WCHAR m_prefix[] = L"\\REGISTRY\\MACHINE\\";
  static const WCHAR u_prefix[] = L"\\REGISTRY\\USER\\";
  ULONG mlen = RTL_NUMBER_OF(m_prefix) - 1u;
  ULONG ulen = RTL_NUMBER_OF(u_prefix) - 1u;

  if (wcslen(path) > mlen && compare_names(path, mlen, m_prefix, mlen) == 0 &&
      !wcschr(path + mlen, L'\\')) {
    return TRUE;
  }

  if (wcslen(path) > ulen && compare_names(path, ulen, u_prefix, ulen) == 0 &&
      !wcschr(path + ulen, L'\\')) {
    return TRUE;
  }

  return FALSE;
}

NTSTATUS NTAPI NtLoadKey3(POBJECT_ATTRIBUTES target_key,
                          POBJECT_ATTRIBUTES source_file, ULONG flags,
                          PVOID extended_parameters,
                          ULONG extended_parameter_count,
                          ACCESS_MASK desired_access, PHANDLE root_handle,
                          PVOID reserved)
{
  if (reserved || !target_key || !source_file)
    return STATUS_INVALID_PARAMETER;

  if (extended_parameter_count > 16u ||
      (extended_parameter_count && !extended_parameters)) {
    return STATUS_INVALID_PARAMETER;
  }

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  BOOLEAN app_hive = (flags & REG_APP_HIVE) != 0;

  if (!app_hive && mode == UserMode &&
      !SepSinglePrivilegeCheck(SE_RESTORE_PRIVILEGE, mode)) {
    return STATUS_PRIVILEGE_NOT_HELD;
  }

  if ((app_hive || (flags & REG_LOAD_HIVE_OPEN_HANDLE)) && !root_handle)
    return STATUS_INVALID_PARAMETER;

  HANDLE trust_key = nullptr;
  HANDLE event_handle = nullptr;
  HANDLE token_handle = nullptr;
  ULONG seen_mask = 0;

  for (ULONG i = 0; i < extended_parameter_count; i++) {
    CM_EXTENDED_PARAMETER_ ep = {};
    NTSTATUS cap = KiCopyFromUser(
      &ep, (const UCHAR *)extended_parameters + i * sizeof(ep), sizeof(ep));
    if (!NT_SUCCESS(cap))
      return cap;

    ULONG64 ptype = ep.TypeAndReserved & 0xFFu;
    if ((ep.TypeAndReserved >> 8) != 0 ||
        ptype < CM_EXT_PARAM_TRUST_CLASS_KEY ||
        ptype > CM_EXT_PARAM_FILE_ACCESS_TOKEN) {
      return STATUS_INVALID_PARAMETER;
    }

    if (seen_mask & (1u << ptype))
      return STATUS_INVALID_PARAMETER;
    seen_mask |= (1u << ptype);

    if (ptype == CM_EXT_PARAM_TRUST_CLASS_KEY)
      trust_key = ep.Handle;
    else if (ptype == CM_EXT_PARAM_EVENT)
      event_handle = ep.Handle;
    else if (ptype == CM_EXT_PARAM_FILE_ACCESS_TOKEN)
      token_handle = ep.Handle;
  }

  PVOID ev_obj = nullptr;
  if (event_handle) {
    NTSTATUS st =
      ObReferenceHandle(event_handle, ExEventType, mode, &ev_obj, nullptr);
    if (!NT_SUCCESS(st))
      return st;
    ObDereferenceObject(ev_obj);
  }

  PVOID tok_obj = nullptr;
  if (token_handle) {
    NTSTATUS st = ObReferenceHandle(token_handle, SeTokenObjectType, mode,
                                    &tok_obj, nullptr);
    if (!NT_SUCCESS(st))
      return st;
    ObDereferenceObject(tok_obj);
  }

  PVOID trust_obj = nullptr;
  if (trust_key) {
    NTSTATUS st =
      ObReferenceHandle(trust_key, CmKeyType, mode, &trust_obj, nullptr);
    if (!NT_SUCCESS(st))
      return st;
    ObDereferenceObject(trust_obj);
  }

  OBJECT_ATTRIBUTES target_oa = {};
  OBJECT_ATTRIBUTES source_oa = {};
  UNICODE_STRING target_name = {};
  UNICODE_STRING source_name = {};

  NTSTATUS status =
    ObCaptureObjectAttributes(target_key, &target_oa, &target_name);
  if (!NT_SUCCESS(status))
    return status;

  status = ObCaptureObjectAttributes(source_file, &source_oa, &source_name);
  if (!NT_SUCCESS(status)) {
    KiFreeCapturedString(&target_name);
    return status;
  }

  PWSTR target_path =
    target_oa.ObjectName ? terminated_name(target_oa.ObjectName) : nullptr;
  if (!target_path)
    status = STATUS_INSUFFICIENT_RESOURCES;
  else if (target_oa.RootDirectory ||
           !valid_load_target_path(target_path, app_hive))
    status = STATUS_INVALID_PARAMETER;

  CM_HIVE *hive = nullptr;
  if (NT_SUCCESS(status)) {
    HANDLE fh = nullptr;
    IO_STATUS_BLOCK iosb = {};
    source_oa.Attributes |= OBJ_KERNEL_HANDLE;
    status = IopCreateFile(&fh, FILE_READ_DATA | SYNCHRONIZE, &source_oa,
                           &iosb, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                           FILE_OPEN,
                           FILE_NON_DIRECTORY_FILE |
                             FILE_SYNCHRONOUS_IO_NONALERT,
                           mode);
    if (NT_SUCCESS(status)) {
      PFILE_OBJECT fobj = nullptr;
      status = ObReferenceHandle(fh, IoFileObjectTypeObject, KernelMode,
                                 (PVOID *)&fobj, nullptr);
      ObCloseHandle(fh, KernelMode);
      if (NT_SUCCESS(status)) {
        status = CmpOpenHiveFromFile(fobj, &hive);
        ObDereferenceObject(fobj);
      }
    }
  }

  if (NT_SUCCESS(status)) {
    ExAcquireFastMutex(&CmpLock);
    CM_NODE *node = CmpOpenPath(target_path, FALSE);
    if (node || !(node = CmpOpenPath(target_path, TRUE))) {
      status =
        node ? STATUS_OBJECT_NAME_COLLISION : STATUS_INSUFFICIENT_RESOURCES;
      CmpCloseHive(hive);
      hive = nullptr;
    }
    else {
      CM_HIVE_KEY key;
      if (NT_SUCCESS(CmpReadKey(hive, hive->RootCell, &key)))
        node->LastWrite = key.LastWrite;
      node->Hive = hive;
      node->Cell = hive->RootCell;
      node->Flags = app_hive ? CM_NODE_APP_HIVE : 0;
      if (flags & REG_OPEN_READ_ONLY)
        node->Flags |= CM_NODE_READ_ONLY;
    }

    PVOID body = nullptr;
    if (NT_SUCCESS(status) && root_handle)
      status = new_body(node, &body);
    CmpUnlock();

    if (NT_SUCCESS(status) && body) {
      HANDLE h = nullptr;
      ACCESS_MASK grant = desired_access ? desired_access : KEY_ALL_ACCESS_;
      if (flags & REG_OPEN_READ_ONLY)
        grant &= ~(ACCESS_MASK)(KEY_SET_VALUE | KEY_CREATE_SUB_KEY_ | DELETE |
                                WRITE_DAC | WRITE_OWNER);
      status = ObInsertObject(body, grant, 0, &h);
      if (NT_SUCCESS(status))
        status = ObStoreHandle(root_handle, h);
    }
  }

  if (target_path)
    ExFreePool(target_path);

  KiFreeCapturedString(&source_name);
  KiFreeCapturedString(&target_name);
  return status;
}

NTSTATUS NTAPI NtCompactKeys(ULONG count, PHANDLE key_array)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && !SepSinglePrivilegeCheck(SE_BACKUP_PRIVILEGE, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  if (!count)
    return STATUS_SUCCESS;

  if (!key_array || count > 1024u)
    return STATUS_INVALID_PARAMETER;

  HANDLE *handles = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                    count * sizeof(HANDLE),
                                    KI_TAG('C', 'm', 'C', 'k'));
  if (!handles)
    return STATUS_INSUFFICIENT_RESOURCES;

  NTSTATUS status =
    KiCopyFromUser(handles, key_array, count * sizeof(HANDLE));
  BOOLEAN need_flush = FALSE;

  for (ULONG i = 0; i < count && NT_SUCCESS(status); i++) {
    CM_KEY_BODY *body = nullptr;
    CM_NODE *node = nullptr;
    CM_TX_KEY *txk = nullptr;
    status = lock_key_tx(handles[i], 0, FALSE, &body, &node, &txk);
    if (NT_SUCCESS(status)) {
      if (!txk && !(node->Flags & (CM_NODE_VOLATILE | CM_NODE_APP_HIVE)))
        need_flush = TRUE;
      unlock_key(body);
    }
  }

  ExFreePool(handles);

  if (NT_SUCCESS(status) && need_flush)
    status = CmpJournalFlush(FALSE);

  return status;
}

NTSTATUS NTAPI NtCompressKey(HANDLE key)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && !SepSinglePrivilegeCheck(SE_BACKUP_PRIVILEGE, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  CM_KEY_BODY *body = nullptr;
  CM_NODE *node = nullptr;
  CM_TX_KEY *txk = nullptr;
  NTSTATUS status = lock_key_tx(key, 0, FALSE, &body, &node, &txk);
  if (!NT_SUCCESS(status))
    return status;

  BOOLEAN is_volatile =
    txk != nullptr ||
    (node->Flags & (CM_NODE_VOLATILE | CM_NODE_APP_HIVE)) != 0;
  unlock_key(body);
  return CmpJournalFlush(is_volatile);
}

NTSTATUS NTAPI NtLockRegistryKey(HANDLE key_handle)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  CM_KEY_BODY *body = nullptr;
  CM_NODE *node = nullptr;
  CM_TX_KEY *txk = nullptr;

  NTSTATUS status =
    lock_key_tx(key_handle, KEY_SET_VALUE, TRUE, &body, &node, &txk);
  if (status == STATUS_ACCESS_DENIED &&
      (mode == KernelMode ||
       SepSinglePrivilegeCheck(SE_BACKUP_PRIVILEGE, mode))) {
    status = lock_key_tx(key_handle, 0, TRUE, &body, &node, &txk);
  }
  if (!NT_SUCCESS(status))
    return status;

  if (txk && !node) {
    status = STATUS_INVALID_PARAMETER;
  }
  else if (!node || node == CmpRoot) {
    status = STATUS_ACCESS_DENIED;
  }
  else {
    node->Flags |= CM_NODE_LOCKED;
  }

  unlock_key(body);
  return status;
}

NTSTATUS NTAPI NtFreezeRegistry(ULONG time_out_in_seconds)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && !SepSinglePrivilegeCheck(SE_BACKUP_PRIVILEGE, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  NTSTATUS status = CmpJournalFlush(FALSE);
  if (!NT_SUCCESS(status))
    return status;

  ExAcquireFastMutex(&CmpLock);
  LARGE_INTEGER t = now();
  if (CmpRegistryFrozen && t.QuadPart < CmpFreezeExpiry.QuadPart) {
    CmpUnlock();
    return STATUS_INVALID_PARAMETER;
  }

  ULONG secs = time_out_in_seconds ? time_out_in_seconds : 60u;
  if (secs > 3600u)
    secs = 3600u;

  CmpFreezeExpiry.QuadPart = t.QuadPart + (LONGLONG)secs * 10000000LL;
  __atomic_store_n(&CmpRegistryFrozen, TRUE, __ATOMIC_RELEASE);
  CmpUnlock();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtThawRegistry(void)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && !SepSinglePrivilegeCheck(SE_BACKUP_PRIVILEGE, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  ExAcquireFastMutex(&CmpLock);
  BOOLEAN was_frozen = __atomic_load_n(&CmpRegistryFrozen, __ATOMIC_ACQUIRE);
  __atomic_store_n(&CmpRegistryFrozen, FALSE, __ATOMIC_RELEASE);
  CmpFreezeExpiry.QuadPart = 0;
  CmpUnlock();

  if (!was_frozen)
    return STATUS_INVALID_PARAMETER;

  CmpJournalKickFlush();
  return STATUS_SUCCESS;
}

typedef struct KEY_PID_ARRAY_ {
  HANDLE ProcessId;
  UNICODE_STRING KeyName;
} KEY_PID_ARRAY_;

typedef struct KEY_OPEN_SUBKEYS_INFORMATION_ {
  ULONG Count;
  KEY_PID_ARRAY_ KeyArray[1];
} KEY_OPEN_SUBKEYS_INFORMATION_;

MIME_STATIC_ASSERT(offsetof(KEY_OPEN_SUBKEYS_INFORMATION_, KeyArray) == 8,
                   "KEY_OPEN_SUBKEYS_INFORMATION.KeyArray");

NTSTATUS NTAPI NtQueryOpenSubKeys(POBJECT_ATTRIBUTES target_key,
                                  PULONG handle_count)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && !SepSinglePrivilegeCheck(SE_RESTORE_PRIVILEGE, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  if (!target_key || !handle_count)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = probe_write(handle_count, sizeof(ULONG), sizeof(ULONG));
  if (!NT_SUCCESS(status))
    return status;

  CM_KEY_BODY *target_body = nullptr;
  status = CmpReferenceKeyByName(target_key, mode, 0, &target_body);
  if (!NT_SUCCESS(status))
    return status;

  ULONG count = 0;
  ExAcquireFastMutex(&CmpLock);
  CM_NODE *target_node = target_body->Node;
  if (CmpOpenKeysReady && target_node) {
    KIRQL irql;
    KeAcquireSpinLock(&CmpOpenKeysLock, &irql);
    for (PLIST_ENTRY e = CmpOpenKeys.Flink; e != &CmpOpenKeys; e = e->Flink) {
      CM_KEY_BODY *b = CONTAINING_RECORD(e, CM_KEY_BODY, OpenLinks);
      if (b == target_body)
        continue;
      LONG_PTR hc =
        __atomic_load_n(&OBJECT_TO_HEADER(b)->HandleCount, __ATOMIC_ACQUIRE);
      if (hc <= 0)
        continue;
      CM_NODE *n =
        b->Node ? b->Node : (b->TxKey ? b->TxKey->RealNode : nullptr);
      if (!n || (n->Flags & CM_NODE_DELETED))
        continue;
      if (node_is_under(target_node, n))
        count += (ULONG)hc;
    }
    KeReleaseSpinLock(&CmpOpenKeysLock, irql);
  }
  CmpUnlock();
  ObDereferenceObject(target_body);

  return KiCopyToUser(handle_count, &count, sizeof(count));
}

NTSTATUS NTAPI NtQueryOpenSubKeysEx(POBJECT_ATTRIBUTES target_key,
                                    ULONG buffer_length, PVOID buffer,
                                    PULONG required_size)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode && !SepSinglePrivilegeCheck(SE_RESTORE_PRIVILEGE, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  if (!target_key || !required_size)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = probe_write(required_size, sizeof(ULONG), sizeof(ULONG));
  if (NT_SUCCESS(status) && buffer_length) {
    if (!buffer)
      status = STATUS_ACCESS_VIOLATION;
    else
      status = probe_write(buffer, buffer_length, sizeof(ULONG));
  }
  if (!NT_SUCCESS(status))
    return status;

  CM_KEY_BODY *target_body = nullptr;
  status = CmpReferenceKeyByName(target_key, mode, 0, &target_body);
  if (!NT_SUCCESS(status))
    return status;

  PUCHAR kbuf = nullptr;
  ULONG needed = 0;

  ExAcquireFastMutex(&CmpLock);
  CM_NODE *target_node = target_body->Node;
  for (;;) {
    ULONG entries = 0;
    ULONG str_bytes = 0;
    if (CmpOpenKeysReady && target_node) {
      KIRQL irql;
      KeAcquireSpinLock(&CmpOpenKeysLock, &irql);
      for (PLIST_ENTRY e = CmpOpenKeys.Flink; e != &CmpOpenKeys;
           e = e->Flink) {
        CM_KEY_BODY *b = CONTAINING_RECORD(e, CM_KEY_BODY, OpenLinks);
        if (b == target_body)
          continue;
        LONG_PTR hc =
          __atomic_load_n(&OBJECT_TO_HEADER(b)->HandleCount, __ATOMIC_ACQUIRE);
        if (hc <= 0)
          continue;
        CM_NODE *n =
          b->Node ? b->Node : (b->TxKey ? b->TxKey->RealNode : nullptr);
        if (!n || (n->Flags & CM_NODE_DELETED))
          continue;
        if (node_is_under(target_node, n)) {
          entries++;
          str_bytes += (CmpFullPath(n, nullptr, 0) + 1u) * sizeof(WCHAR);
        }
      }
      KeReleaseSpinLock(&CmpOpenKeysLock, irql);
    }

    ULONG header_size =
      (ULONG)offsetof(KEY_OPEN_SUBKEYS_INFORMATION_, KeyArray) +
      entries * (ULONG)sizeof(KEY_PID_ARRAY_);
    needed = header_size + str_bytes;

    if (buffer_length < needed) {
      status = STATUS_BUFFER_OVERFLOW;
      break;
    }

    kbuf = ExAllocatePool2(POOL_FLAG_NON_PAGED, needed,
                           KI_TAG('C', 'm', 'O', 's'));
    if (!kbuf) {
      status = STATUS_INSUFFICIENT_RESOURCES;
      break;
    }
    memset(kbuf, 0, needed);

    KEY_OPEN_SUBKEYS_INFORMATION_ *out_info =
      (KEY_OPEN_SUBKEYS_INFORMATION_ *)kbuf;
    ULONG filled = 0;
    ULONG str_off = header_size;
    BOOLEAN grew = FALSE;

    if (CmpOpenKeysReady && target_node) {
      KIRQL irql;
      KeAcquireSpinLock(&CmpOpenKeysLock, &irql);
      for (PLIST_ENTRY e = CmpOpenKeys.Flink; e != &CmpOpenKeys;
           e = e->Flink) {
        CM_KEY_BODY *b = CONTAINING_RECORD(e, CM_KEY_BODY, OpenLinks);
        if (b == target_body)
          continue;
        LONG_PTR hc =
          __atomic_load_n(&OBJECT_TO_HEADER(b)->HandleCount, __ATOMIC_ACQUIRE);
        if (hc <= 0)
          continue;
        CM_NODE *n =
          b->Node ? b->Node : (b->TxKey ? b->TxKey->RealNode : nullptr);
        if (!n || (n->Flags & CM_NODE_DELETED))
          continue;
        if (!node_is_under(target_node, n))
          continue;

        ULONG chars = CmpFullPath(n, nullptr, 0);
        ULONG bytes = (chars + 1u) * sizeof(WCHAR);
        if (filled >= entries || str_off + bytes > needed) {
          grew = TRUE;
          break;
        }

        PWCHAR dst = (PWCHAR)(kbuf + str_off);
        CmpFullPath(n, dst, chars);
        dst[chars] = 0;
        out_info->KeyArray[filled].ProcessId = b->OwnerPid;
        out_info->KeyArray[filled].KeyName.Length =
          (USHORT)(chars * sizeof(WCHAR));
        out_info->KeyArray[filled].KeyName.MaximumLength = (USHORT)bytes;
        out_info->KeyArray[filled].KeyName.Buffer =
          (PWSTR)((PUCHAR)buffer + str_off);
        filled++;
        str_off += bytes;
      }
      KeReleaseSpinLock(&CmpOpenKeysLock, irql);
    }

    if (grew) {
      ExFreePool(kbuf);
      kbuf = nullptr;
      continue;
    }

    out_info->Count = filled;
    needed = str_off;
    status = STATUS_SUCCESS;
    break;
  }
  CmpUnlock();
  ObDereferenceObject(target_body);

  NTSTATUS rstat = KiCopyToUser(required_size, &needed, sizeof(needed));
  if (NT_SUCCESS(status)) {
    status = rstat;
    if (NT_SUCCESS(status) && kbuf && needed)
      status = KiCopyToUser(buffer, kbuf, needed);
  }
  else if (!NT_SUCCESS(rstat)) {
    status = rstat;
  }

  if (kbuf)
    ExFreePool(kbuf);

  return status;
}

static void tx_delete(PVOID object)
{
  CM_REG_TX *tx = object;
  CM_TX_KEY *tk = tx->Keys;

  while (tk) {
    CM_TX_KEY *next_k = tk->Next;
    CM_TX_VALUE *tv = tk->Values;
    while (tv) {
      CM_TX_VALUE *next_v = tv->Next;
      if (tv->Data)
        ExFreePool(tv->Data);
      ExFreePool(tv);
      tv = next_v;
    }
    if (tk->Sd)
      SeSdDereference(tk->Sd);
    if (tk->Name && tk->Name != tk->InlineName)
      ExFreePool(tk->Name);
    ExFreePool(tk);
    tk = next_k;
  }

  tx->Keys = nullptr;
  tx->KeysTail = nullptr;
  tx->State = CM_TX_ABORTED;
}

static POBJECT_TYPE ensure_tx_type(void)
{
  POBJECT_TYPE cur =
    __atomic_load_n(&CmRegistryTransactionType, __ATOMIC_ACQUIRE);
  if (cur)
    return cur;

  OBJECT_TYPE_INITIALIZER init = {};
  init.ValidAccessMask = CM_TX_ALL_ACCESS;
  init.DeleteProcedure = tx_delete;
  ObSetGenericMapping(&init, 0x120001u, 0x12003Eu, 0x120018u, CM_TX_ALL_ACCESS);
  POBJECT_TYPE created = ObCreateObjectType(L"RegistryTransaction", &init);
  __atomic_store_n(&CmRegistryTransactionType, created, __ATOMIC_RELEASE);
  return created;
}

static CM_TX_KEY *tx_append_key(CM_REG_TX *tx, CM_NODE *real_node,
                                CM_NODE *real_parent, CM_TX_KEY *parent_tx,
                                const WCHAR *name, ULONG chars,
                                BOOLEAN created, ULONG flags)
{
  CM_TX_KEY *tk = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                  sizeof(*tk) + chars * sizeof(WCHAR),
                                  KI_TAG('C', 'm', 'T', 'k'));
  if (!tk)
    return nullptr;

  memset(tk, 0, sizeof(*tk));
  tk->ParentTx = parent_tx;
  tk->RealNode = real_node;
  tk->RealParent = real_parent;
  tk->Created = created;
  tk->Flags = flags;
  tk->LastWrite = real_node ? real_node->LastWrite : now();
  tk->NameLength = (USHORT)chars;
  tk->NameCapacity = (USHORT)chars;
  tk->Name = tk->InlineName;
  if (chars)
    memcpy(tk->Name, name, chars * sizeof(WCHAR));

  if (tx->KeysTail)
    tx->KeysTail->Next = tk;
  else
    tx->Keys = tk;
  tx->KeysTail = tk;
  return tk;
}

NTSTATUS NTAPI NtCreateRegistryTransaction(PHANDLE registry_transaction_handle,
                                           ACCESS_MASK desired_access,
                                           POBJECT_ATTRIBUTES object_attributes,
                                           ULONG create_options)
{
  if (!registry_transaction_handle || create_options != 0)
    return STATUS_INVALID_PARAMETER;

  POBJECT_TYPE tx_type = ensure_tx_type();
  if (!tx_type)
    return STATUS_INSUFFICIENT_RESOURCES;

  OBJECT_ATTRIBUTES oa = {};
  UNICODE_STRING name = {};
  NTSTATUS status =
    ObCaptureObjectAttributes(object_attributes, &oa, &name);
  if (!NT_SUCCESS(status))
    return status;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  CM_REG_TX *tx = nullptr;
  status = ObCreateObject(tx_type, object_attributes ? &oa : nullptr, mode,
                          sizeof(*tx), (PVOID *)&tx);
  if (NT_SUCCESS(status)) {
    memset(tx, 0, sizeof(*tx));
    tx->State = CM_TX_ACTIVE;
    HANDLE h = nullptr;
    status = ObInsertObjectNamed(tx, object_attributes ? &oa : nullptr,
                                 desired_access, mode, &h);
    if (NT_SUCCESS(status))
      status = ObStoreHandle(registry_transaction_handle, h);
  }

  KiFreeCapturedString(&name);
  return status;
}

NTSTATUS NTAPI NtOpenRegistryTransaction(PHANDLE registry_transaction_handle,
                                         ACCESS_MASK desired_access,
                                         POBJECT_ATTRIBUTES object_attributes)
{
  if (!registry_transaction_handle || !object_attributes)
    return STATUS_INVALID_PARAMETER;

  POBJECT_TYPE tx_type = ensure_tx_type();
  if (!tx_type)
    return STATUS_INSUFFICIENT_RESOURCES;

  OBJECT_ATTRIBUTES oa = {};
  UNICODE_STRING name = {};
  NTSTATUS status =
    ObCaptureObjectAttributes(object_attributes, &oa, &name);
  if (!NT_SUCCESS(status))
    return status;

  HANDLE h = nullptr;
  status = ObOpenObjectByName(&oa, tx_type, KeGetPreviousMode(), nullptr,
                              desired_access, nullptr, &h);
  if (NT_SUCCESS(status))
    status = ObStoreHandle(registry_transaction_handle, h);

  KiFreeCapturedString(&name);
  return status;
}

static ULONG node_depth(const CM_NODE *node)
{
  ULONG d = 0;

  for (const CM_NODE *n = node; n; n = n->Parent)
    d++;

  return d;
}

NTSTATUS NTAPI NtCommitRegistryTransaction(HANDLE registry_transaction_handle,
                                           ULONG flags)
{
  if (flags != 0)
    return STATUS_INVALID_PARAMETER;

  POBJECT_TYPE tx_type = ensure_tx_type();
  CM_REG_TX *tx = nullptr;
  NTSTATUS status = ObReferenceHandleAccess(
    registry_transaction_handle, CM_TX_COMMIT, tx_type, KeGetPreviousMode(),
    (PVOID *)&tx, __func__);
  if (!NT_SUCCESS(status))
    return status;

  ExAcquireFastMutex(&CmpLock);
  if (tx->State == CM_TX_COMMITTED) {
    status = STATUS_TRANSACTION_ALREADY_COMMITTED;
  }
  else if (tx->State == CM_TX_ABORTED) {
    status = STATUS_TRANSACTION_ALREADY_ABORTED;
  }
  else {
    ULONG total = 0;
    for (CM_TX_KEY *tk = tx->Keys; tk && NT_SUCCESS(status); tk = tk->Next) {
      total++;
      if (!tk->Created && tk->RealNode) {
        if (tk->RealNode->Flags & CM_NODE_DELETED) {
          status = STATUS_KEY_DELETED;
          break;
        }
        if ((tk->Deleted || tk->Renamed || tk->Values || tk->Sd) &&
            node_is_readonly_or_locked(tk->RealNode)) {
          status = STATUS_ACCESS_DENIED;
          break;
        }
      }
      if (tk->Created && !tk->Deleted && !tk->ParentTx && tk->RealParent) {
        if (tk->RealParent->Flags & CM_NODE_DELETED) {
          status = STATUS_KEY_DELETED;
          break;
        }
        if (node_is_readonly_or_locked(tk->RealParent)) {
          status = STATUS_ACCESS_DENIED;
          break;
        }
      }
    }

    for (CM_TX_KEY *tk = tx->Keys; tk && NT_SUCCESS(status); tk = tk->Next) {
      if (tk->Deleted && tk->Created)
        continue;

      if (tk->Created) {
        CM_NODE *parent =
          tk->ParentTx ? tk->ParentTx->RealNode : tk->RealParent;
        if (!parent || (parent->Flags & CM_NODE_DELETED)) {
          status = STATUS_KEY_DELETED;
          break;
        }

        CM_NODE *existing = CmpFindChild(parent, tk->Name, tk->NameLength);
        if (existing) {
          for (CM_TX_KEY *prev = tx->Keys; prev != tk; prev = prev->Next) {
            if (!prev->Created && prev->Deleted && prev->RealNode == existing) {
              status = delete_tree(existing);
              prev->RealNode = nullptr;
              existing = nullptr;
              break;
            }
          }
        }
        if (!NT_SUCCESS(status))
          break;

        if (existing) {
          tk->RealNode = existing;
        }
        else {
          status =
            create_child(parent, tk->Name, tk->NameLength, tk->Flags,
                         &tk->RealNode);
          if (!NT_SUCCESS(status))
            break;
        }
      }
      else if (tk->Renamed && tk->RealNode && !tk->Deleted) {
        status = rename_node_locked(tk->RealNode, tk->Name, tk->NameLength);
        if (!NT_SUCCESS(status))
          break;
      }

      if (!tk->Deleted && tk->RealNode) {
        if (tk->Sd) {
          status = store_sd(tk->RealNode, tk->Sd);
          if (!NT_SUCCESS(status))
            break;
        }

        for (CM_TX_VALUE *tv = tk->Values; tv && NT_SUCCESS(status);
             tv = tv->Next) {
          if (tv->Deleted) {
            NTSTATUS dst =
              CmpDeleteValue(tk->RealNode, tv->Name, tv->NameLength);
            if (!NT_SUCCESS(dst) && dst != STATUS_OBJECT_NAME_NOT_FOUND)
              status = dst;
          }
          else {
            status = CmpSetValue(tk->RealNode, tv->Name, tv->NameLength,
                                 tv->Type, tv->Data, tv->DataLength);
          }
        }
      }
    }

    if (NT_SUCCESS(status) && total) {
      CM_TX_KEY **arr = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                        total * sizeof(CM_TX_KEY *),
                                        KI_TAG('C', 'm', 'T', 'd'));
      if (!arr) {
        status = STATUS_INSUFFICIENT_RESOURCES;
      }
      else {
        ULONG idx = 0;
        for (CM_TX_KEY *tk = tx->Keys; tk; tk = tk->Next) {
          if (tk->Deleted && !tk->Created && tk->RealNode)
            arr[idx++] = tk;
        }

        for (ULONG i = 1; i < idx; i++) {
          CM_TX_KEY *cur = arr[i];
          ULONG cur_d = node_depth(cur->RealNode);
          ULONG j = i;
          while (j > 0 && node_depth(arr[j - 1]->RealNode) < cur_d) {
            arr[j] = arr[j - 1];
            j--;
          }
          arr[j] = cur;
        }

        for (ULONG i = 0; i < idx && NT_SUCCESS(status); i++) {
          CM_TX_KEY *tk = arr[i];
          if (!(tk->RealNode->Flags & CM_NODE_DELETED))
            status = delete_key(tk->RealNode);
        }
        ExFreePool(arr);
      }
    }

    if (NT_SUCCESS(status))
      tx->State = CM_TX_COMMITTED;
  }
  CmpUnlock();

  ObDereferenceObject(tx);
  return status;
}

NTSTATUS NTAPI NtRollbackRegistryTransaction(HANDLE registry_transaction_handle,
                                             ULONG flags)
{
  if (flags != 0)
    return STATUS_INVALID_PARAMETER;

  POBJECT_TYPE tx_type = ensure_tx_type();
  CM_REG_TX *tx = nullptr;
  NTSTATUS status = ObReferenceHandleAccess(
    registry_transaction_handle, CM_TX_ROLLBACK, tx_type, KeGetPreviousMode(),
    (PVOID *)&tx, __func__);
  if (!NT_SUCCESS(status))
    return status;

  ExAcquireFastMutex(&CmpLock);
  if (tx->State == CM_TX_COMMITTED)
    status = STATUS_TRANSACTION_ALREADY_COMMITTED;
  else if (tx->State == CM_TX_ABORTED)
    status = STATUS_TRANSACTION_ALREADY_ABORTED;
  else
    tx->State = CM_TX_ABORTED;
  CmpUnlock();

  ObDereferenceObject(tx);
  return status;
}

static NTSTATUS tx_walk(CM_REG_TX *tx, CM_NODE *start_real,
                        CM_TX_KEY *start_tx, PWCHAR path, ULONG len,
                        ULONG attributes, CM_PARSE_CONTEXT *ctx,
                        CM_NODE **out_real, CM_TX_KEY **out_tx)
{
  CM_NODE *cur_real = start_real;
  CM_TX_KEY *cur_tx = start_tx;
  ULONG pos = 0;
  int reparse = 0;

  for (;;) {
    if (cur_tx && cur_tx->Deleted)
      return STATUS_KEY_DELETED;
    if (cur_real && (cur_real->Flags & CM_NODE_DELETED))
      return STATUS_KEY_DELETED;

    while (pos < len && path[pos] == L'\\')
      pos++;
    if (pos >= len)
      break;

    ULONG begin = pos;
    while (pos < len && path[pos] != L'\\')
      pos++;
    ULONG chars = pos - begin;

    BOOLEAN last = TRUE;
    for (ULONG i = pos; i < len; i++) {
      if (path[i] != L'\\')
        last = FALSE;
    }

    if (chars > 255u)
      return STATUS_OBJECT_NAME_INVALID;
    for (ULONG i = begin; i < pos; i++) {
      if (!path[i])
        return STATUS_OBJECT_NAME_INVALID;
    }

    CM_TX_KEY *tx_child =
      tx_find_child_key(tx, cur_real, cur_tx, path + begin, chars);
    if (tx_child && !tx_child->Deleted) {
      cur_real = tx_child->RealNode;
      cur_tx = tx_child;
      continue;
    }

    CM_NODE *real_child = nullptr;
    if (cur_real) {
      NTSTATUS st = CmpLoadChildren(cur_real);
      if (!NT_SUCCESS(st))
        return st;
      real_child = CmpFindChild(cur_real, path + begin, chars);
      if (real_child) {
        CM_TX_KEY *ov = tx_find_overlay_for_real(tx, real_child);
        if (ov && (ov->Deleted || ov->Renamed))
          real_child = nullptr;
        else if (ov) {
          cur_real = real_child;
          cur_tx = ov;
          continue;
        }
      }
    }

    BOOLEAN view_container =
      ctx && ctx->ViewContainer &&
      compare_names(path + begin, chars, L"Wow6432Node", 11) == 0;
    if (view_container)
      ctx->ViewContainer = FALSE;

    if (!real_child) {
      if (!ctx || !ctx->Create || (!last && !view_container))
        return STATUS_OBJECT_NAME_NOT_FOUND;

      if (cur_real && node_is_readonly_or_locked(cur_real))
        return STATUS_ACCESS_DENIED;

      ULONG parent_flags = cur_tx ? cur_tx->Flags
                                  : (cur_real ? cur_real->Flags : 0);
      ULONG flags = 0;
      if (ctx->Options & REG_OPTION_VOLATILE)
        flags |= CM_NODE_VOLATILE;
      else if ((parent_flags & CM_NODE_VOLATILE) && cur_real != CmpRoot)
        return STATUS_CHILD_MUST_BE_VOLATILE;

      flags |= parent_flags & CM_NODE_APP_HIVE;
      if (last && (ctx->Options & REG_OPTION_CREATE_LINK))
        flags |= CM_NODE_LINK;

      if (ctx->Check && cur_real) {
        SD_BLOB *parent_sd = nullptr;
        NTSTATUS st = effective_sd(cur_real, &parent_sd);
        if (NT_SUCCESS(st)) {
          ACCESS_MASK unused = 0;
          st = SeCheckAccess(
            parent_sd, key_mapping(), KEY_CREATE_SUB_KEY_, 0,
            (ctx->Options & REG_OPTION_BACKUP_RESTORE_)
              ? SE_ACCESS_BACKUP_INTENT
              : 0,
            &unused);
          SeSdDereference(parent_sd);
        }
        if (!NT_SUCCESS(st))
          return st;
      }

      SD_BLOB *sd = nullptr;
      if (last && cur_real && (ctx->Creator || !SeSdSubjectIsDefault())) {
        SD_BLOB *parent_sd = nullptr;
        NTSTATUS st = effective_sd(cur_real, &parent_sd);
        if (NT_SUCCESS(st)) {
          st = SeSdAssign(parent_sd, ctx->Creator, key_mapping(), TRUE,
                          ctx->Mode, &sd);
          SeSdDereference(parent_sd);
        }
        if (!NT_SUCCESS(st))
          return st;
      }

      CM_TX_KEY *created = tx_append_key(
        tx, nullptr, cur_tx ? nullptr : cur_real, cur_tx, path + begin, chars,
        TRUE, flags);
      if (!created) {
        if (sd)
          SeSdDereference(sd);
        return STATUS_INSUFFICIENT_RESOURCES;
      }
      created->Sd = sd;

      if (last)
        ctx->Disposition = REG_CREATED_NEW_KEY;
      cur_real = nullptr;
      cur_tx = created;
      continue;
    }

    PWCHAR target = nullptr;
    ULONG target_chars = 0;
    if ((real_child->Flags & CM_NODE_LINK) &&
        !(last && (attributes & OBJ_OPENLINK)) &&
        link_target(real_child, &target, &target_chars)) {
      static const WCHAR prefix[] = L"\\REGISTRY";
      ULONG p = RTL_NUMBER_OF(prefix) - 1u;
      if (++reparse > MAX_REPARSE || target_chars < p ||
          compare_names(target, p, prefix, p) != 0) {
        return STATUS_OBJECT_NAME_NOT_FOUND;
      }
      ULONG rest = len - pos;
      if (target_chars - p + rest >= MAX_PATH_CHARS)
        return STATUS_NAME_TOO_LONG;
      memmove(path + target_chars - p, path + pos, rest * sizeof(WCHAR));
      memcpy(path, target + p, (target_chars - p) * sizeof(WCHAR));
      len = target_chars - p + rest;
      pos = 0;
      cur_real = CmpRoot;
      cur_tx = nullptr;
      continue;
    }

    cur_real = real_child;
    cur_tx = nullptr;
  }

  if (ctx && ctx->Disposition == 0)
    ctx->Disposition = REG_OPENED_EXISTING_KEY;

  if (!cur_tx) {
    cur_tx = tx_find_overlay_for_real(tx, cur_real);
    if (!cur_tx) {
      cur_tx = tx_append_key(tx, cur_real, cur_real->Parent, nullptr,
                             cur_real->Name, cur_real->NameLength, FALSE,
                             cur_real->Flags);
      if (!cur_tx)
        return STATUS_INSUFFICIENT_RESOURCES;
    }
  }

  *out_real = cur_real;
  *out_tx = cur_tx;
  return STATUS_SUCCESS;
}

static NTSTATUS open_key_transacted_common(PHANDLE key_handle,
                                           ACCESS_MASK desired_access,
                                           POBJECT_ATTRIBUTES object_attributes,
                                           ULONG options,
                                           HANDLE transaction_handle,
                                           BOOLEAN create, PULONG disposition)
{
  if (!key_handle || !object_attributes || !transaction_handle)
    return STATUS_INVALID_PARAMETER;

  KPROCESSOR_MODE mode = KeGetPreviousMode();
  POBJECT_TYPE tx_type = ensure_tx_type();
  CM_REG_TX *tx = nullptr;
  NTSTATUS status = ObReferenceHandle(transaction_handle, tx_type, mode,
                                      (PVOID *)&tx, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  OBJECT_ATTRIBUTES oa = {};
  UNICODE_STRING name = {};
  status = ObCaptureObjectAttributes(object_attributes, &oa, &name);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(tx);
    return status;
  }

  if (!oa.ObjectName) {
    KiFreeCapturedString(&name);
    ObDereferenceObject(tx);
    return STATUS_OBJECT_NAME_INVALID;
  }

  CM_PARSE_CONTEXT ctx = {};
  ctx.Create = create;
  ctx.Options = options;
  ctx.Mode = mode;

  if (create && oa.SecurityDescriptor) {
    status = SeSdCapture(oa.SecurityDescriptor, mode, &ctx.Creator);
    if (!NT_SUCCESS(status)) {
      KiFreeCapturedString(&name);
      ObDereferenceObject(tx);
      return status;
    }
  }

  ULONG selectors = desired_access & (KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_);
  if (selectors == (KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_))
    selectors = 0;
  ctx.SelectView = mode == UserMode || selectors != 0;
  ctx.RegistryView = (selectors & KEY_WOW64_32KEY_)   ? 32
                     : (selectors & KEY_WOW64_64KEY_) ? 64
                                                      : 0;
  ACCESS_MASK access =
    desired_access & ~(ACCESS_MASK)(KEY_WOW64_32KEY_ | KEY_WOW64_64KEY_);
  ctx.Check = mode == UserMode && SeAccessCheckRequired();
  ctx.Access = access;

  CM_KEY_BODY *root_body = nullptr;
  if (oa.RootDirectory) {
    status = ObReferenceHandle(oa.RootDirectory, CmKeyType, mode,
                               (PVOID *)&root_body, nullptr);
    if (!NT_SUCCESS(status)) {
      if (ctx.Creator)
        SeSdDereference(ctx.Creator);
      KiFreeCapturedString(&name);
      ObDereferenceObject(tx);
      return status;
    }
  }

  PWCHAR path = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                MAX_PATH_CHARS * sizeof(WCHAR),
                                KI_TAG('C', 'm', 'T', 'p'));
  if (!path) {
    if (root_body)
      ObDereferenceObject(root_body);
    if (ctx.Creator)
      SeSdDereference(ctx.Creator);
    KiFreeCapturedString(&name);
    ObDereferenceObject(tx);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  ULONG len = oa.ObjectName->Length / sizeof(WCHAR);
  CM_NODE *final_real = nullptr;
  CM_TX_KEY *final_tx = nullptr;
  BOOLEAN physical = FALSE;

  ExAcquireFastMutex(&CmpLock);
  if (tx->State != CM_TX_ACTIVE) {
    status = STATUS_TRANSACTION_NOT_ACTIVE;
  }
  else if (len >= MAX_PATH_CHARS) {
    status = STATUS_NAME_TOO_LONG;
  }
  else {
    CM_NODE *start_real = nullptr;
    CM_TX_KEY *start_tx = nullptr;

    if (root_body) {
      physical = root_body->PhysicalView;
      if (root_body->Tx) {
        if (root_body->Tx == tx) {
          start_tx = root_body->TxKey;
          start_real = start_tx ? start_tx->RealNode : nullptr;
        }
        else if (root_body->Tx->State == CM_TX_COMMITTED && root_body->TxKey &&
                 !root_body->TxKey->Deleted) {
          start_real = root_body->TxKey->RealNode;
        }
        else {
          start_real = root_body->Node;
        }
      }
      else {
        start_real = root_body->Node;
      }

      if (!start_real && !start_tx)
        status = STATUS_OBJECT_NAME_NOT_FOUND;
      else if (len)
        memcpy(path, oa.ObjectName->Buffer, len * sizeof(WCHAR));
    }
    else {
      static const WCHAR prefix[] = L"\\REGISTRY";
      ULONG p = RTL_NUMBER_OF(prefix) - 1u;
      if (len < p || compare_names(oa.ObjectName->Buffer, p, prefix, p) != 0 ||
          (len > p && oa.ObjectName->Buffer[p] != L'\\')) {
        status = STATUS_OBJECT_PATH_NOT_FOUND;
      }
      else {
        start_real = CmpRoot;
        len -= p;
        if (len)
          memcpy(path, oa.ObjectName->Buffer + p, len * sizeof(WCHAR));
      }
    }

    if (NT_SUCCESS(status) && ctx.SelectView && len && start_real &&
        !start_tx) {
      CM_KEY_BODY fake_root = {};
      fake_root.Node = start_real;
      fake_root.RegistryView = root_body ? root_body->RegistryView : 0;
      fake_root.PhysicalView = physical;
      ULONG view = ctx.RegistryView ? ctx.RegistryView : fake_root.RegistryView;
      if (!view)
        view = 64;
      status = CmpMapRegistryView(&fake_root, view, path, &len, MAX_PATH_CHARS,
                                  &start_real, &physical, &ctx.ViewContainer);
    }

    if (NT_SUCCESS(status)) {
      status = tx_walk(tx, start_real, start_tx, path, len, oa.Attributes,
                       &ctx, &final_real, &final_tx);
    }

    if (NT_SUCCESS(status) && ctx.Check &&
        ctx.Disposition != REG_CREATED_NEW_KEY && final_real) {
      if (ctx.Options & REG_OPTION_BACKUP_RESTORE_) {
        ctx.Granted = 0;
        if (SepSinglePrivilegeCheck(SE_BACKUP_PRIVILEGE, ctx.Mode))
          ctx.Granted |= KEY_BACKUP_RIGHTS | ACCESS_SYSTEM_SECURITY;
        if (SepSinglePrivilegeCheck(SE_RESTORE_PRIVILEGE, ctx.Mode))
          ctx.Granted |= KEY_RESTORE_RIGHTS | ACCESS_SYSTEM_SECURITY;
        if (ctx.Granted)
          ctx.Checked = TRUE;
        else
          status = STATUS_ACCESS_DENIED;
      }
      else {
        SD_BLOB *sd = nullptr;
        status = effective_sd(final_real, &sd);
        if (NT_SUCCESS(status)) {
          status = SeCheckAccess(sd, key_mapping(), ctx.Access, 0, 0,
                                 &ctx.Granted);
          SeSdDereference(sd);
          if (status == STATUS_PRIVILEGE_NOT_HELD)
            status = STATUS_ACCESS_DENIED;
        }
        if (NT_SUCCESS(status))
          ctx.Checked = TRUE;
      }
    }
  }
  CmpUnlock();

  ExFreePool(path);

  HANDLE h = nullptr;
  if (NT_SUCCESS(status)) {
    PVOID obj = nullptr;
    status = new_body(final_real, &obj);
    if (NT_SUCCESS(status)) {
      CM_KEY_BODY *nb = obj;
      ObReferenceObject(tx);
      nb->Tx = tx;
      nb->TxKey = final_tx;
      nb->RegistryView = root_body ? root_body->RegistryView : 0;
      nb->PhysicalView = physical;
      nb->HandleTags = root_body ? root_body->HandleTags : 0;

      ULONG attrs = oa.Attributes;
      if (mode == UserMode)
        attrs &= ~OBJ_KERNEL_HANDLE;

      if (ctx.Checked && (ctx.Options & REG_OPTION_BACKUP_RESTORE_)) {
        status = ObCreateHandle(PsCurrentProcess(), obj, ctx.Granted, attrs,
                                &h);
        if (!NT_SUCCESS(status))
          ObDereferenceObject(obj);
      }
      else {
        status = ObInsertObject(obj, ctx.Checked ? ctx.Granted : access, attrs,
                                &h);
      }
    }
  }

  if (root_body)
    ObDereferenceObject(root_body);
  if (ctx.Creator)
    SeSdDereference(ctx.Creator);
  KiFreeCapturedString(&name);
  ObDereferenceObject(tx);

  if (NT_SUCCESS(status)) {
    status = ObStoreHandle(key_handle, h);
    if (NT_SUCCESS(status) && disposition)
      status = KiCopyToUser(disposition, &ctx.Disposition, sizeof(ULONG));
  }

  return status;
}

NTSTATUS NTAPI NtCreateKeyTransacted(PHANDLE key_handle,
                                     ACCESS_MASK desired_access,
                                     POBJECT_ATTRIBUTES object_attributes,
                                     ULONG title_index, PUNICODE_STRING klass,
                                     ULONG create_options,
                                     HANDLE transaction_handle,
                                     PULONG disposition)
{
  (void)title_index;
  (void)klass;
  return open_key_transacted_common(key_handle, desired_access,
                                    object_attributes, create_options,
                                    transaction_handle, TRUE, disposition);
}

NTSTATUS NTAPI NtOpenKeyTransactedEx(PHANDLE key_handle,
                                     ACCESS_MASK desired_access,
                                     POBJECT_ATTRIBUTES object_attributes,
                                     ULONG open_options,
                                     HANDLE transaction_handle)
{
  return open_key_transacted_common(key_handle, desired_access,
                                    object_attributes, open_options,
                                    transaction_handle, FALSE, nullptr);
}

NTSTATUS NTAPI NtOpenKeyTransacted(PHANDLE key_handle,
                                   ACCESS_MASK desired_access,
                                   POBJECT_ATTRIBUTES object_attributes,
                                   HANDLE transaction_handle)
{
  return NtOpenKeyTransactedEx(key_handle, desired_access, object_attributes,
                               0, transaction_handle);
}
