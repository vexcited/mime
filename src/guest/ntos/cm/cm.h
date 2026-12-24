/*
 * configuration manager internals: the registry is a tree of nodes kept in
 * memory, loaded lazily from the hive files of the c: drive. nonvolatile
 * changes are committed to a separate journal before becoming visible.
 */
#ifndef MIME_CM_H
#define MIME_CM_H

#include "../ntos.h"
#include "journal_format.h"

#define REG_NONE 0
#define REG_SZ 1
#define REG_EXPAND_SZ 2
#define REG_BINARY 3
#define REG_DWORD 4
#define REG_LINK 6
#define REG_MULTI_SZ 7
#define REG_QWORD 11

#define REG_OPTION_VOLATILE 0x00000001
#define REG_OPTION_CREATE_LINK 0x00000002
#define REG_CREATED_NEW_KEY 1
#define REG_OPENED_EXISTING_KEY 2

#define STATUS_KEY_DELETED ((NTSTATUS)0xC000017CL)
#define STATUS_CHILD_MUST_BE_VOLATILE ((NTSTATUS)0xC0000181L)
#define STATUS_CANNOT_DELETE ((NTSTATUS)0xC0000121L)
#define STATUS_REGISTRY_CORRUPT ((NTSTATUS)0xC000014CL)
#define STATUS_NOTIFY_CLEANUP ((NTSTATUS)0x0000010BL)
#define STATUS_NOTIFY_ENUM_DIR ((NTSTATUS)0x0000010CL)

#ifndef STATUS_NOT_REGISTRY_FILE
#define STATUS_NOT_REGISTRY_FILE ((NTSTATUS)0xC000015CL)
#endif
#ifndef STATUS_TRANSACTION_NOT_ACTIVE
#define STATUS_TRANSACTION_NOT_ACTIVE ((NTSTATUS)0xC0190003L)
#endif
#ifndef STATUS_TRANSACTION_ALREADY_ABORTED
#define STATUS_TRANSACTION_ALREADY_ABORTED ((NTSTATUS)0xC0190015L)
#endif
#ifndef STATUS_TRANSACTION_ALREADY_COMMITTED
#define STATUS_TRANSACTION_ALREADY_COMMITTED ((NTSTATUS)0xC0190016L)
#endif

#define REG_STANDARD_FORMAT 1u
#define REG_LATEST_FORMAT 2u
#define REG_NO_COMPRESSION 4u

#define REG_WHOLE_HIVE_VOLATILE 0x00000001u
#define REG_REFRESH_HIVE 0x00000002u
#define REG_NO_LAZY_FLUSH 0x00000004u
#define REG_FORCE_RESTORE 0x00000008u
#define REG_APP_HIVE 0x00000010u
#define REG_PROCESS_PRIVATE 0x00000020u
#define REG_START_JOURNAL 0x00000040u
#define REG_HIVE_EXACT_FILE_GROWTH 0x00000080u
#define REG_HIVE_NO_RM 0x00000100u
#define REG_HIVE_SINGLE_LOG 0x00000200u
#define REG_BOOT_HIVE 0x00000400u
#define REG_LOAD_HIVE_OPEN_HANDLE 0x00000800u
#define REG_FLUSH_HIVE_FILE_GROWTH 0x00001000u
#define REG_OPEN_READ_ONLY 0x00002000u
#define REG_IMMUTABLE 0x00004000u
#define REG_NO_IMPERSONATION_FALLBACK 0x00008000u

#define CM_TX_QUERY_INFORMATION 0x0001u
#define CM_TX_SET_INFORMATION 0x0002u
#define CM_TX_ENLIST 0x0004u
#define CM_TX_COMMIT 0x0008u
#define CM_TX_ROLLBACK 0x0010u
#define CM_TX_PROPAGATE 0x0020u
#define CM_TX_ALL_ACCESS 0x1F003Fu

#define REG_NOTIFY_CHANGE_NAME 0x00000001
#define REG_NOTIFY_CHANGE_ATTRIBUTES 0x00000002
#define REG_NOTIFY_CHANGE_LAST_SET 0x00000004
#define REG_NOTIFY_CHANGE_SECURITY 0x00000008

/* ------------------------------------------------------------------ hive.c */

/* a regf hive file, read on demand through the file cache, or from memory when the ROM carries it. */
typedef struct CM_HIVE {
    PFILE_OBJECT File;
    const UCHAR *Image; /* the whole file, for a hive in the ROM */
    ULONG64 Size;
    ULONG RootCell;
    ULONG Minor;
} CM_HIVE;

/* the fixed part of a key node cell. */
typedef struct CM_HIVE_KEY {
    USHORT Flags;
    LARGE_INTEGER LastWrite;
    ULONG SubKeyCount;
    ULONG SubKeyList;
    ULONG ValueCount;
    ULONG ValueList;
    USHORT NameLength; /* in characters */
    WCHAR Name[256];
} CM_HIVE_KEY;

#define CM_HIVE_KEY_LINK 0x0010
#define CM_HIVE_NAME_ASCII 0x0020

NTSTATUS CmpOpenHive(PCWSTR path, CM_HIVE **out);
NTSTATUS CmpOpenHiveFromFile(PFILE_OBJECT file, CM_HIVE **out);
void CmpCloseHive(CM_HIVE *hive);
/* the hive's security descriptor for a key node, whole, in a blob. */
NTSTATUS CmpReadSecurity(CM_HIVE *hive, ULONG cell, SD_BLOB **out);
NTSTATUS CmpReadKey(CM_HIVE *hive, ULONG cell, CM_HIVE_KEY *key);
/* in the hive's sorted order. */
NTSTATUS CmpForEachSubKey(CM_HIVE *hive, const CM_HIVE_KEY *key, NTSTATUS (*fn)(PVOID ctx, ULONG cell), PVOID ctx);
/* data gets a pool copy. */
NTSTATUS CmpReadValue(CM_HIVE *hive, const CM_HIVE_KEY *key, ULONG index, PWCHAR name, PUSHORT name_chars,
                      PULONG type, PUCHAR *data, PULONG data_length);

/* ------------------------------------------------------------------ registry.c */

typedef struct CM_VALUE {
    struct CM_VALUE *Next;
    ULONG Type;
    ULONG DataLength;
    PUCHAR Data;
    BOOLEAN Written; /* set since boot or by the journal, not read from the hive */
    USHORT NameLength; /* in characters */
    ULONG NameHash;
    WCHAR Name[];
} CM_VALUE;

#define CM_NODE_CHILDREN_LOADED 0x01
#define CM_NODE_VALUES_LOADED 0x02
#define CM_NODE_VOLATILE 0x04
#define CM_NODE_DELETED 0x08
#define CM_NODE_LINK 0x10
#define CM_NODE_SD_UNREADABLE 0x20 /* the hive has no usable descriptor for the key */
#define CM_NODE_APP_HIVE 0x40 /* in a hive loaded for one program, changes stay in memory */
#define CM_NODE_LOCKED 0x80
#define CM_NODE_READ_ONLY 0x100

typedef struct CM_NODE {
    struct CM_NODE *Parent;
    struct CM_NODE *Child; /* first child, children sorted by name */
    struct CM_NODE *Next;
    struct CM_NODE *LastLinked; /* keys often come in the order of names. */
    struct CM_NODE **ChildHash;
    ULONG ChildHashMask;
    ULONG ChildHashUsed;
    ULONG NameHash;
    CM_HIVE *Hive; /* NULL for keys created since boot */
    ULONG Cell;
    ULONG Flags;
    CM_VALUE *Values;
    SD_BLOB *Sd; /* set by a program, or the hive's own once read */
    LARGE_INTEGER LastWrite;
    USHORT NameLength;
    USHORT NameCapacity;
    PWCHAR Name;
    WCHAR InlineName[];
} CM_NODE;

extern FAST_MUTEX CmpLock;
extern CM_NODE *CmpRoot;
extern POBJECT_TYPE CmKeyType;
extern POBJECT_TYPE CmRegistryTransactionType;

/* an open key handle: the node, and the notify block of requests on the handle. */
typedef struct CM_NOTIFY CM_NOTIFY;
typedef struct CM_REG_TX CM_REG_TX;
typedef struct CM_TX_KEY CM_TX_KEY;
typedef struct CM_KEY_BODY {
    CM_NODE *Node;
    CM_NOTIFY *Notify;
    UCHAR RegistryView;
    BOOLEAN PhysicalView;
    USHORT HandleTags; /* the KEY_WOW64 bits the handle was opened with, as KeyHandleTagsInformation tells them. */
    PUNICODE_STRING CallbackName; /* the name CmCallbackGetKeyObjectID handed out, freed with the body. */
    CM_REG_TX *Tx;
    CM_TX_KEY *TxKey;
    HANDLE OwnerPid;
    LIST_ENTRY OpenLinks;
} CM_KEY_BODY;

NTSTATUS CmpMapRegistryView(CM_KEY_BODY *root, ULONG view, PWCHAR path, ULONG *length, ULONG capacity,
                            CM_NODE **start, BOOLEAN *physical, BOOLEAN *container);

/* change notifications are answered once the lock is released, so release it with this. */
extern volatile LONG CmpNotifyReady;
void CmpNotifyFinish(void);
static inline void CmpUnlock(void)
{
    ExReleaseFastMutex(&CmpLock);
    if (CmpNotifyReady)
        CmpNotifyFinish();
}

/* lock held for all of these. */
LONG CmpCompareNames(const WCHAR *a, ULONG alen, const WCHAR *b, ULONG blen);
CM_NODE *CmpNewDetachedNode(CM_NODE *parent, const WCHAR *name, ULONG chars);
void CmpLinkChild(CM_NODE *parent, CM_NODE *child);
NTSTATUS CmpEffectiveSd(CM_NODE *node, SD_BLOB **out);
CM_NODE *CmpFindChild(CM_NODE *node, const WCHAR *name, ULONG chars);
CM_NODE *CmpCreateChild(CM_NODE *node, const WCHAR *name, ULONG chars, ULONG flags);
CM_NODE *CmpMount(CM_NODE *node, PCWSTR name, CM_HIVE *hive);
CM_NODE *CmpOpenPath(PCWSTR path, BOOLEAN create);
CM_VALUE *CmpFindValue(CM_NODE *node, const WCHAR *name, ULONG chars);
NTSTATUS CmpSetValue(CM_NODE *node, const WCHAR *name, ULONG chars, ULONG type, const void *data, ULONG length);
NTSTATUS CmpDeleteValue(CM_NODE *node, const WCHAR *name, ULONG chars);
NTSTATUS CmpLoadValues(CM_NODE *node);
NTSTATUS CmpLoadChildren(CM_NODE *node);
ULONG CmpFullPath(CM_NODE *node, PWCHAR out, ULONG capacity);
NTSTATUS CmpRestoreJournal(const CmJournalRecord *record, const UCHAR *payload);
/* references the body a handle opened with this access would refer to. */
NTSTATUS CmpReferenceKeyByName(POBJECT_ATTRIBUTES attributes, KPROCESSOR_MODE mode, ACCESS_MASK access,
                               CM_KEY_BODY **body);
BOOLEAN CmpIsRegistryFrozen(void);

NTSTATUS CmpSerializeHive(CM_NODE *high, CM_NODE *low, PUCHAR *out_data,
                          PULONG out_size);
NTSTATUS CmpWriteHiveToFile(PFILE_OBJECT file, const UCHAR *data, ULONG size);
NTSTATUS CmpLoadHiveTree(CM_HIVE *hive, ULONG cell, ULONG depth,
                         CM_NODE **out);
void CmpFreeDetachedTree(CM_NODE *node);

/* ------------------------------------------------------------------ notify.c */

void CmpNotifyInitialize(void);
/* lock held: a key's names, values, attributes or security changed. */
void CmpNotifyChange(CM_NODE *node, ULONG filter);
/* lock held. */
void CmpNotifyKeyDeleted(CM_NODE *node);
/* lock not held. */
void CmpNotifyClose(CM_KEY_BODY *body);
void CmpNotifyDelete(CM_KEY_BODY *body);

/* ------------------------------------------------------------------ journal.c */

void CmpJournalInitialize(void);
void CmpJournalEnable(void);
NTSTATUS CmpJournalAppend(CM_NODE *node, ULONG operation, ULONG type, const WCHAR *name, ULONG chars,
                         const void *data, ULONG length, LARGE_INTEGER last_write);
/* compact.c: rewrites the records of a long journal that still count as the new journal. */
PVOID CmpCompactBegin(void);
void CmpCompactNote(PVOID context, ULONG64 offset, const CmJournalRecord *record, const UCHAR *payload);
void CmpCompactFinish(PVOID context, PFILE_OBJECT *journal, ULONG64 *offset, ULONG64 *sequence);
void CmpCompactAbandon(PVOID context);
NTSTATUS CmpJournalReadBytes(void *data, ULONG bytes, ULONG64 offset);
/* starts the worker that makes appended records durable, once threads can run. */
void CmpJournalStart(void);
/* RegFlushKey: on success every record appended before the call is on the host disk. */
NTSTATUS CmpJournalFlush(BOOLEAN volatile_key);
void CmpJournalKickFlush(void);

/* ------------------------------------------------------------------ boot.c */

void CmpSpecialize(void);

/* ------------------------------------------------------------------ certs.c */

/* unjournaled, so never saved. */
void CmpImportHostRoots(void);

void CmpDropObjectContexts(PVOID object);

/* ------------------------------------------------------------------ drvcallback.c */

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
#define STATUS_CALLBACK_BYPASS_ ((NTSTATUS)0xC0000503L)

/* one callback called before an operation, until its call after it. */
typedef struct CM_CALL_FRAME {
  struct CM_CALL_FRAME *NextActive;
  struct CM_CALL_FRAME *Previous;
  PETHREAD Thread;
  struct CM_CALLBACK *Callback;
  PVOID CallContext;
} CM_CALL_FRAME;

/* linked by address, so it stays in place between the two calls. */
typedef struct CM_CALL_STATE {
  CM_CALL_FRAME *Last;
  ULONG Count;
  CM_CALL_FRAME Inline[8];
} CM_CALL_STATE;

typedef struct REG_DELETE_KEY_INFO {
    PVOID Object;
    PVOID CallContext;
    PVOID ObjectContext;
    PVOID Reserved;
} REG_DELETE_KEY_INFO;

typedef struct REG_SET_VALUE_KEY_INFO {
    PVOID Object;
    PUNICODE_STRING ValueName;
    ULONG TitleIndex;
    ULONG Type;
    PVOID Data;
    ULONG DataSize;
    PVOID CallContext;
    PVOID ObjectContext;
    PVOID Reserved;
} REG_SET_VALUE_KEY_INFO;

typedef struct REG_DELETE_VALUE_KEY_INFO {
    PVOID Object;
    PUNICODE_STRING ValueName;
    PVOID CallContext;
    PVOID ObjectContext;
    PVOID Reserved;
} REG_DELETE_VALUE_KEY_INFO;

typedef struct REG_QUERY_KEY_INFO {
    PVOID Object;
    ULONG KeyInformationClass;
    PVOID KeyInformation;
    ULONG Length;
    PULONG ResultLength;
    PVOID CallContext;
    PVOID ObjectContext;
    PVOID Reserved;
} REG_QUERY_KEY_INFO;

typedef struct REG_QUERY_VALUE_KEY_INFO {
    PVOID Object;
    PUNICODE_STRING ValueName;
    ULONG KeyValueInformationClass;
    PVOID KeyValueInformation;
    ULONG Length;
    PULONG ResultLength;
    PVOID CallContext;
    PVOID ObjectContext;
    PVOID Reserved;
} REG_QUERY_VALUE_KEY_INFO;

typedef struct REG_CREATE_KEY_INFO_V1 {
    PUNICODE_STRING CompleteName;
    PVOID RootObject;
    PVOID ObjectType;
    ULONG Options;
    PUNICODE_STRING Class;
    PVOID SecurityDescriptor;
    PVOID SecurityQualityOfService;
    ACCESS_MASK DesiredAccess;
    ACCESS_MASK GrantedAccess;
    PULONG Disposition;
    PVOID *ResultObject;
    PVOID CallContext;
    PVOID RootObjectContext;
    PVOID Transaction;
    ULONG_PTR Version;
    PUNICODE_STRING RemainingName;
    ULONG Wow64Flags;
    ULONG Attributes;
    KPROCESSOR_MODE CheckAccessMode;
} REG_CREATE_KEY_INFO_V1;

typedef struct REG_POST_OPERATION_INFO {
    PVOID Object;
    NTSTATUS Status;
    PVOID PreInformation;
    NTSTATUS ReturnStatus;
    PVOID CallContext;
    PVOID ObjectContext;
    PVOID Reserved;
} REG_POST_OPERATION_INFO;

BOOLEAN CmpCallbacksPresent(void);
NTSTATUS CmpCallPreCallback(ULONG notify_class, PVOID info, PVOID *call_ctx_slot, PVOID object, PVOID *obj_ctx_slot,
                            CM_CALL_STATE *state);
NTSTATUS CmpCallPostCallback(ULONG notify_class, PVOID object, NTSTATUS op_status, PVOID pre_info,
                             CM_CALL_STATE *state);

#endif
