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

static WCHAR upcase(WCHAR c)
{
    return (WCHAR)towupper(c);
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
    memcpy(n->Name, name, chars * sizeof(WCHAR));
    return n;
}

static void link_child(CM_NODE *parent, CM_NODE *child)
{
    CM_NODE **link = &parent->Child;
    while (*link && compare_names((*link)->Name, (*link)->NameLength, child->Name, child->NameLength) < 0)
        link = &(*link)->Next;
    child->Next = *link;
    *link = child;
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
    for (CM_NODE *c = node->Child; c; c = c->Next)
        if (compare_names(c->Name, c->NameLength, name, chars) == 0)
            return c;
    return nullptr;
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
    for (CM_VALUE *v = node->Values; v; v = v->Next)
        if (compare_names(v->Name, v->NameLength, name, chars) == 0)
            return v;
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
        body->Node = node;
        body->Notify = nullptr;
        body->RegistryView = 0;
        body->PhysicalView = FALSE;
        body->HandleTags = 0;
        body->CallbackName = nullptr;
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
      if (pre.SecurityDescriptor && sd_len) {
        NTSTATUS cap = SeSdCapture(pre.SecurityDescriptor, KernelMode,
                                   (SD_BLOB **)blob);
        if (!NT_SUCCESS(cap))
          return cap;
      }
      return STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(cb_pre))
      return cb_pre;
  }
  CM_NODE *node = ((CM_KEY_BODY *)object)->Node;
  ExAcquireFastMutex(&CmpLock);
  NTSTATUS status = (node->Flags & CM_NODE_DELETED)
                        ? STATUS_KEY_DELETED
                        : effective_sd(node, (SD_BLOB **)blob);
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
    if (cb_pre == STATUS_CALLBACK_BYPASS_)
      return STATUS_SUCCESS;
    if (!NT_SUCCESS(cb_pre))
      return cb_pre;
  }
  CM_NODE *node = ((CM_KEY_BODY *)object)->Node;
  ExAcquireFastMutex(&CmpLock);
  NTSTATUS status = (node->Flags & CM_NODE_DELETED) ? STATUS_KEY_DELETED
                                                    : store_sd(node, blob);
  CmpUnlock();
  if (do_cb)
    status = CmpCallPostCallback(REG_NT_POST_SET_KEY_SECURITY, object, status,
                                 &pre, &cb_state);
  return status;
}

/* refuses deleted keys and handles without the rights. takes the lock on success. */
static NTSTATUS lock_key_for(HANDLE handle, ACCESS_MASK access, CM_KEY_BODY **body, CM_NODE **node, PCSTR service)
{
    NTSTATUS status = ObReferenceHandleAccess(handle, access, CmKeyType, KeGetPreviousMode(), (PVOID *)body, service);
    if (!NT_SUCCESS(status))
        return status;
    ExAcquireFastMutex(&CmpLock);
    *node = (*body)->Node;
    if ((*node)->Flags & CM_NODE_DELETED) {
        CmpUnlock();
        ObDereferenceObject(*body);
        return STATUS_KEY_DELETED;
    }
    return STATUS_SUCCESS;
}

#define lock_key(handle, access, body, node) lock_key_for(handle, access, body, node, __func__)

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

ULONG CmQueryKeyObjectName(PVOID key, PWCHAR out, ULONG capacity)
{
  CM_KEY_BODY *body = key;
  if (!body || !body->Node)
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
      ExFreePool(name_info);
      return chars;
    }
    if (!NT_SUCCESS(cb_pre)) {
      ExFreePool(name_info);
      return 0;
    }
  }
  ULONG chars = CmpFullPath(body->Node, out, capacity);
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

static NTSTATUS value_info(CM_VALUE *v, ULONG klass, OUT_BUFFER *o, ULONG *fixed)
{
    ULONG name_bytes = v->NameLength * sizeof(WCHAR);
    switch (klass) {
    case KeyValueBasicInformation:
        *fixed = 12;
        if (!out_init(o, 12 + name_bytes))
            return STATUS_INSUFFICIENT_RESOURCES;
        put32(o->Buffer, 0);
        put32(o->Buffer + 4, v->Type);
        put32(o->Buffer + 8, name_bytes);
        memcpy(o->Buffer + 12, v->Name, name_bytes);
        o->Used = 12 + name_bytes;
        return STATUS_SUCCESS;
    case KeyValueFullInformation:
    case KeyValueFullInformationAlign64: {
        *fixed = 20;
        /*
         * the data starts on a boundary of the caller's pointer: eight bytes for a 64-bit program, as the reference
         * machine lays it out, and four for a 32-bit one, which asks for the other class when it wants eight.
         */
        ULONG align = klass == KeyValueFullInformation && PspIsWow64Process(PsCurrentProcess()) ? 4 : 8;
        ULONG data = (20 + name_bytes + align - 1) & ~(align - 1);
        if (!out_init(o, data + v->DataLength))
            return STATUS_INSUFFICIENT_RESOURCES;
        memset(o->Buffer, 0, data);
        put32(o->Buffer + 4, v->Type);
        put32(o->Buffer + 8, data);
        put32(o->Buffer + 12, v->DataLength);
        put32(o->Buffer + 16, name_bytes);
        memcpy(o->Buffer + 20, v->Name, name_bytes);
        memcpy(o->Buffer + data, v->Data, v->DataLength);
        o->Used = data + v->DataLength;
        return STATUS_SUCCESS;
    }
    case KeyValuePartialInformation:
        *fixed = 12;
        if (!out_init(o, 12 + v->DataLength))
            return STATUS_INSUFFICIENT_RESOURCES;
        put32(o->Buffer, 0);
        put32(o->Buffer + 4, v->Type);
        put32(o->Buffer + 8, v->DataLength);
        memcpy(o->Buffer + 12, v->Data, v->DataLength);
        o->Used = 12 + v->DataLength;
        return STATUS_SUCCESS;
    case KeyValuePartialInformationAlign64:
        *fixed = 8;
        if (!out_init(o, 8 + v->DataLength))
            return STATUS_INSUFFICIENT_RESOURCES;
        put32(o->Buffer, v->Type);
        put32(o->Buffer + 4, v->DataLength);
        memcpy(o->Buffer + 8, v->Data, v->DataLength);
        o->Used = 8 + v->DataLength;
        return STATUS_SUCCESS;
    default:
        return STATUS_INVALID_PARAMETER;
    }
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
        if (has_cb) {
            PVOID opened = NT_SUCCESS(status) ? ref_key_for_cb(h) : nullptr;
            status = CmpCallPostCallback(REG_NT_POST_CREATE_KEY_EX, opened, status, &pre, &cb_state);
            if (opened)
                ObDereferenceObject(opened);
            if (!NT_SUCCESS(status) && h) {
                ObCloseHandle(h, ctx.Mode);
                h = nullptr;
            }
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
        if (has_cb) {
            PVOID opened = NT_SUCCESS(status) ? ref_key_for_cb(h) : nullptr;
            status = CmpCallPostCallback(REG_NT_POST_OPEN_KEY_EX, opened, status, &pre, &cb_state);
            if (opened)
                ObDereferenceObject(opened);
            if (!NT_SUCCESS(status) && h) {
                ObCloseHandle(h, mode);
                h = nullptr;
            }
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
        if (cb_pre == STATUS_CALLBACK_BYPASS_) {
            ObDereferenceObject(cb_obj);
            return STATUS_SUCCESS;
        }
        if (!NT_SUCCESS(cb_pre)) {
            ObDereferenceObject(cb_obj);
            return cb_pre;
        }
    }
    CM_KEY_BODY *body;
    CM_NODE *node;
    NTSTATUS status = lock_key(key, query_rights(klass), &body, &node);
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
        /*
         * measured on windows 11: a virtualization state of zero, the KEY_WOW64 bits the handle was opened with, and a
         * trust class of one. the KernelBase of windows asks for the tags of every key it opens.
         */
        fixed = 4;
        status = out_init(&o, 4) ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
        if (NT_SUCCESS(status)) {
            put32(o.Buffer, klass == 7 ? body->HandleTags : klass == 8 ? 1 : 0);
            o.Used = 4;
        }
    } else {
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
    if (cb_pre == STATUS_CALLBACK_BYPASS_) {
      ObDereferenceObject(cb_obj);
      return STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(cb_pre)) {
      ObDereferenceObject(cb_obj);
      return cb_pre;
    }
  }
  CM_KEY_BODY *body;
  CM_NODE *node;
  status = lock_key(key, klass == 5 ? 0 : KEY_SET_VALUE, &body, &node);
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
      memcpy(&node->LastWrite, data, 8);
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
    if (cb_pre == STATUS_CALLBACK_BYPASS_) {
      ObDereferenceObject(cb_obj);
      return STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(cb_pre)) {
      ObDereferenceObject(cb_obj);
      return cb_pre;
    }
  }
  CM_KEY_BODY *body;
  CM_NODE *node;
  NTSTATUS status = lock_key(key, KEY_ENUMERATE_SUB_KEYS, &body, &node);
  if (!NT_SUCCESS(status)) {
    if (cb_obj) {
      status = CmpCallPostCallback(REG_NT_POST_ENUMERATE_KEY, cb_obj, status,
                                   &pre, &cb_state);
      ObDereferenceObject(cb_obj);
    }
    return status;
  }
  CmpLoadChildren(node);
  CM_NODE *child = node->Child;
  for (ULONG i = 0; child && i < index; i++)
    child = child->Next;
  OUT_BUFFER o;
  ULONG fixed;
  status = !child                          ? STATUS_NO_MORE_ENTRIES
           : klass == KeyFlagsInformation  ? STATUS_INVALID_PARAMETER
                                           : key_info(child, klass, &o, &fixed);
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
        if (cb_pre == STATUS_CALLBACK_BYPASS_) {
            ObDereferenceObject(cb_obj);
            KiFreeCapturedString(&captured);
            return STATUS_SUCCESS;
        }
        if (!NT_SUCCESS(cb_pre)) {
            ObDereferenceObject(cb_obj);
            KiFreeCapturedString(&captured);
            return cb_pre;
        }
    }
    CM_KEY_BODY *body;
    CM_NODE *node;
    status = lock_key(key, KEY_QUERY_VALUE, &body, &node);
    if (!NT_SUCCESS(status)) {
        if (cb_obj) {
            status = CmpCallPostCallback(REG_NT_POST_QUERY_VALUE_KEY, cb_obj, status, &pre, &cb_state);
            ObDereferenceObject(cb_obj);
        }
        KiFreeCapturedString(&captured);
        return status;
    }
    CmpLoadValues(node);
    CM_VALUE *v = CmpFindValue(node, captured.Buffer, captured.Length / sizeof(WCHAR));
    OUT_BUFFER o;
    ULONG fixed;
    status = v ? value_info(v, klass, &o, &fixed) : STATUS_OBJECT_NAME_NOT_FOUND;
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
    if (cb_pre == STATUS_CALLBACK_BYPASS_) {
      ObDereferenceObject(cb_obj);
      return STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(cb_pre)) {
      ObDereferenceObject(cb_obj);
      return cb_pre;
    }
  }
  CM_KEY_BODY *body;
  CM_NODE *node;
  NTSTATUS status = lock_key(key, KEY_QUERY_VALUE, &body, &node);
  if (!NT_SUCCESS(status)) {
    if (cb_obj) {
      status = CmpCallPostCallback(REG_NT_POST_ENUMERATE_VALUE_KEY, cb_obj,
                                   status, &pre, &cb_state);
      ObDereferenceObject(cb_obj);
    }
    return status;
  }
  CmpLoadValues(node);
  CM_VALUE *v = node->Values;
  for (ULONG i = 0; v && i < index; i++)
    v = v->Next;
  OUT_BUFFER o;
  ULONG fixed;
  status = v ? value_info(v, klass, &o, &fixed) : STATUS_NO_MORE_ENTRIES;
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
    if (do_op)
        status = lock_key(key, KEY_QUERY_VALUE, &body, &node);
    PUCHAR data = nullptr;
    ULONG used = 0;
    if (do_op && NT_SUCCESS(status)) {
        CmpLoadValues(node);
        required = 0;
        CM_VALUE **found = count ? ExAllocatePool2(POOL_FLAG_PAGED, count * sizeof(CM_VALUE *), KI_TAG('C', 'm', 'M', 'f'))
                                 : nullptr;
        if (count && !found)
            status = STATUS_INSUFFICIENT_RESOURCES;
        for (ULONG i = 0; NT_SUCCESS(status) && i < count; i++) {
            found[i] = CmpFindValue(node, names[i].Buffer, names[i].Length / sizeof(WCHAR));
            if (!found[i]) {
                status = STATUS_OBJECT_NAME_NOT_FOUND;
                break;
            }
            ULONG offset = (required + 3) & ~3u;
            copy[i].DataLength = 0;
            copy[i].DataOffset = 0;
            copy[i].Type = 0;
            if (offset + (ULONG64)found[i]->DataLength <= length) {
                copy[i].Type = found[i]->Type;
                copy[i].DataLength = found[i]->DataLength;
                copy[i].DataOffset = offset;
                used = offset + found[i]->DataLength;
            }
            required = offset + found[i]->DataLength;
        }
        if (NT_SUCCESS(status) && used && !(data = ExAllocatePool2(POOL_FLAG_PAGED, used, KI_TAG('C', 'm', 'M', 'd'))))
            status = STATUS_INSUFFICIENT_RESOURCES;
        if (NT_SUCCESS(status)) {
            memset(data, 0, used);
            for (ULONG i = 0; i < count; i++)
                if (copy[i].DataLength)
                    memcpy(data + copy[i].DataOffset, found[i]->Data, copy[i].DataLength);
        }
        if (found)
            ExFreePool(found);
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
    if (do_op && cb_obj)
      status = CmpCallPostCallback(REG_NT_POST_QUERY_MULTIPLE_VALUE_KEY, cb_obj,
                                   status, &pre, &cb_state);
    if (cb_obj)
      ObDereferenceObject(cb_obj);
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
    if (do_op) {
        status = lock_key(key, KEY_SET_VALUE, &body, &node);
        if (NT_SUCCESS(status)) {
            status = CmpSetValue(node, captured.Buffer, captured.Length / sizeof(WCHAR), pre.Type, pre.Data,
                                 pre.DataSize);
            unlock_key(body);
        }
        if (cb_obj)
            status = CmpCallPostCallback(REG_NT_POST_SET_VALUE_KEY, cb_obj, status, &pre, &cb_state);
    }
    if (cb_obj)
        ObDereferenceObject(cb_obj);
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
        if (cb_pre == STATUS_CALLBACK_BYPASS_) {
            ObDereferenceObject(cb_obj);
            KiFreeCapturedString(&captured);
            return STATUS_SUCCESS;
        }
        if (!NT_SUCCESS(cb_pre)) {
            ObDereferenceObject(cb_obj);
            KiFreeCapturedString(&captured);
            return cb_pre;
        }
    }
    CM_KEY_BODY *body;
    CM_NODE *node;
    status = lock_key(key, KEY_SET_VALUE, &body, &node);
    if (NT_SUCCESS(status)) {
        status = CmpDeleteValue(node, captured.Buffer, captured.Length / sizeof(WCHAR));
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
    if (node->Child || !node->Parent || (node->Hive && node->Cell == node->Hive->RootCell)) {
        status = STATUS_CANNOT_DELETE;
    } else {
        LARGE_INTEGER changed = now();
        status = CmpJournalAppend(node, CM_JOURNAL_DELETE_KEY, 0, nullptr, 0, nullptr, 0, changed);
        if (!NT_SUCCESS(status))
            return status;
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
        if (cb_pre == STATUS_CALLBACK_BYPASS_) {
            ObDereferenceObject(cb_obj);
            return STATUS_SUCCESS;
        }
        if (!NT_SUCCESS(cb_pre)) {
            ObDereferenceObject(cb_obj);
            return cb_pre;
        }
    }
    CM_KEY_BODY *body;
    CM_NODE *node;
    NTSTATUS status = lock_key(key, DELETE, &body, &node);
    if (NT_SUCCESS(status)) {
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
    if (cb_pre == STATUS_CALLBACK_BYPASS_) {
      ObDereferenceObject(cb_obj);
      return STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(cb_pre)) {
      ObDereferenceObject(cb_obj);
      return cb_pre;
    }
  }
  CM_KEY_BODY *body;
  CM_NODE *node;
  NTSTATUS status = lock_key(key, 0, &body, &node);
  if (NT_SUCCESS(status)) {
    BOOLEAN is_volatile = (node->Flags & (CM_NODE_VOLATILE | CM_NODE_APP_HIVE)) != 0;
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

void CmInitSystem1(void)
{
    ExInitializeFastMutex(&CmpLock);
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = 0xF003F;
    init.ParseProcedure = key_parse;
    init.CloseProcedure = key_close;
    init.DeleteProcedure = key_delete_body;
    ObSetGenericMapping(&init, 0x20019, 0x20006, 0x20019, 0xF003F);
    init.GetSecurity = key_get_security;
    init.PutSecurity = key_put_security;
    CmKeyType = ObCreateObjectType(L"Key", &init);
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

/*
 * loading and unloading hives needs SeRestorePrivilege, which no token of the
 * session holds, so callers get what windows gives a user without it.
 */
NTSTATUS NTAPI NtLoadKey(POBJECT_ATTRIBUTES target, POBJECT_ATTRIBUTES source)
{
    return STATUS_PRIVILEGE_NOT_HELD;
}

NTSTATUS NTAPI NtLoadKey2(POBJECT_ATTRIBUTES target, POBJECT_ATTRIBUTES source, ULONG flags)
{
    return STATUS_PRIVILEGE_NOT_HELD;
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
      if (has_cb)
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
  else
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
