/*
 * the global atom table shared by every process of the session: integer
 * atoms below 0xC000 named "#n", string atoms from 0xC000 compared without
 * case and reference counted, as in windows' rtl atom tables.
 */
#include "../ntos.h"

#define MAX_ATOMS 0x4000
#define MAX_NAME 255
#define BUCKETS 1024
#define FIRST_STRING_ATOM 0xC000
#define ATOM_PINNED 0x01

enum { AtomBasicInformation, AtomTableInformation };

typedef struct ATOM_ENTRY {
    USHORT Count; /* 0 for a free slot */
    USHORT Flags;
    USHORT Length;
    USHORT Next; /* the slot after it in its bucket plus one, 0 at the end. */
    WCHAR Name[MAX_NAME];
} ATOM_ENTRY;

typedef struct ATOM_TABLE {
    ATOM_ENTRY *Atoms[MAX_ATOMS];
    USHORT Buckets[BUCKETS]; /* the first slot of the names with one hash plus one, 0 for none. */
    ULONG Used;
    ULONG Free; /* no slot below this one is free. */
} ATOM_TABLE;

static ATOM_TABLE *g_global;
static KGUARDED_MUTEX g_lock;

static ATOM_TABLE *global_table(void)
{
  ATOM_TABLE *t = __atomic_load_n(&g_global, __ATOMIC_ACQUIRE);
  if (t)
    return t;
  ATOM_TABLE *fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ATOM_TABLE),
                                      KI_TAG('A', 't', 'o', 'G'));
  if (!fresh)
    return nullptr;
  ATOM_TABLE *expected = nullptr;
  if (!__atomic_compare_exchange_n(&g_global, &expected, fresh, FALSE,
                                   __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    ExFreePool(fresh);
    return expected;
  }
  return fresh;
}

void ExpInitializeAtoms(void)
{
  KeInitializeGuardedMutex(&g_lock);
  (void)global_table();
}

void ExpFreeAtomTable(PVOID table)
{
  ATOM_TABLE *t = table;
  for (ULONG i = 0; i < MAX_ATOMS; i++) {
    if (t->Atoms[i])
      ExFreePool(t->Atoms[i]);
  }
  ExFreePool(t);
}

static ATOM_TABLE *table_of_caller(void)
{
  PVOID *slot = PspJobAtomTableSlot(PsCurrentProcess());
  if (!slot)
    return global_table();
  ATOM_TABLE *t = __atomic_load_n((ATOM_TABLE **)slot, __ATOMIC_ACQUIRE);
  if (t)
    return t;
  KeAcquireGuardedMutex(&g_lock);
  if (!*slot) {
    *slot = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ATOM_TABLE),
                            KI_TAG('A', 't', 'o', 'T'));
  }
  t = *slot;
  KeReleaseGuardedMutex(&g_lock);
  return t ? t : global_table();
}

static void lock(void)
{
    KeAcquireGuardedMutex(&g_lock);
}

static void unlock(void)
{
    KeReleaseGuardedMutex(&g_lock);
}

/* "#n" with decimal digits only names integer atom n, which must be below 0xC000. */
static BOOLEAN integer_atom(const WCHAR *name, ULONG chars, USHORT *atom, NTSTATUS *status)
{
    if (!chars || name[0] != L'#')
        return FALSE;
    ULONG value = 0;
    for (ULONG i = 1; i < chars; i++) {
        if (name[i] < L'0' || name[i] > L'9')
            return FALSE;
        value = value * 10 + (name[i] - L'0');
        if (value > 0xFFFF)
            value = 0x10000;
    }
    if (chars == 1)
        return FALSE;
    *status = value && value < FIRST_STRING_ATOM ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
    *atom = (USHORT)value;
    return TRUE;
}

static BOOLEAN same(const ATOM_ENTRY *e, const WCHAR *name, ULONG chars)
{
    if (e->Length != chars)
        return FALSE;
    for (ULONG i = 0; i < chars; i++)
        if (RtlUpcaseUnicodeChar(e->Name[i]) != RtlUpcaseUnicodeChar(name[i]))
            return FALSE;
    return TRUE;
}

static USHORT *bucket_of(ATOM_TABLE *t, const WCHAR *name, ULONG chars)
{
    ULONG hash = 0;
    for (ULONG i = 0; i < chars; i++)
        hash = hash * 31 + RtlUpcaseUnicodeChar(name[i]);
    return &t->Buckets[hash % BUCKETS];
}

static int lookup(ATOM_TABLE *t, const WCHAR *name, ULONG chars)
{
    for (ULONG i = *bucket_of(t, name, chars); i; i = t->Atoms[i - 1]->Next)
        if (same(t->Atoms[i - 1], name, chars))
            return (int)i - 1;
    return -1;
}

static ATOM_ENTRY *entry_of(ATOM_TABLE *t, USHORT atom)
{
    if (atom < FIRST_STRING_ATOM || atom - FIRST_STRING_ATOM >= MAX_ATOMS)
        return nullptr;
    ATOM_ENTRY *e = t->Atoms[atom - FIRST_STRING_ATOM];
    return e && e->Count ? e : nullptr;
}

/* names too long for an atom are refused; windows stops at the first nul inside the captured buffer. */
static NTSTATUS capture(PWSTR user_name, ULONG length, WCHAR *name, ULONG *chars)
{
    if (!user_name || (length & 1))
        return STATUS_INVALID_PARAMETER;
    if (length > MAX_NAME * sizeof(WCHAR))
        return STATUS_INVALID_PARAMETER;
    ULONG n = length / sizeof(WCHAR);
    if (KeGetPreviousMode() == UserMode) {
        NTSTATUS status = KiCopyFromUser(name, user_name, length);
        if (!NT_SUCCESS(status))
            return status;
    } else {
        memcpy(name, user_name, length);
    }
    ULONG actual = 0;
    while (actual < n && name[actual])
        actual++;
    *chars = actual;
    return STATUS_SUCCESS;
}

static NTSTATUS store_atom(PUSHORT user_atom, USHORT atom)
{
    if (!user_atom)
        return STATUS_SUCCESS;
    if (KeGetPreviousMode() == UserMode)
        return KiCopyToUser(user_atom, &atom, sizeof(atom));
    *user_atom = atom;
    return STATUS_SUCCESS;
}

/* a reference on the atom of a name, made when there is none: 0 when the table is full. */
static USHORT add_named(const WCHAR *name, ULONG chars)
{
    ATOM_TABLE *t = table_of_caller();
    lock();
    int index = lookup(t, name, chars);
    if (index >= 0) {
        ATOM_ENTRY *e = t->Atoms[index];
        if (!(e->Flags & ATOM_PINNED) && e->Count < 0xFFFF)
            e->Count++;
    } else {
        for (ULONG i = t->Free; i < MAX_ATOMS && index < 0; i++)
            if (!t->Atoms[i] || !t->Atoms[i]->Count)
                index = (int)i;
        if (index < 0) {
            unlock();
            return 0;
        }
        if (!t->Atoms[index] &&
            !(t->Atoms[index] = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(ATOM_ENTRY), KI_TAG('A', 't', 'o', 'm')))) {
            unlock();
            return 0;
        }
        ATOM_ENTRY *e = t->Atoms[index];
        e->Count = 1;
        e->Flags = 0;
        e->Length = (USHORT)chars;
        memcpy(e->Name, name, chars * sizeof(WCHAR));
        USHORT *bucket = bucket_of(t, name, chars);
        e->Next = *bucket;
        *bucket = (USHORT)(index + 1);
        t->Used++;
        t->Free = (ULONG)index + 1;
    }
    unlock();
    return (USHORT)(FIRST_STRING_ATOM + index);
}

static NTSTATUS add_atom(PWSTR user_name, ULONG length, PUSHORT user_atom)
{
    WCHAR name[MAX_NAME];
    ULONG chars;
    NTSTATUS status = capture(user_name, length, name, &chars);
    if (!NT_SUCCESS(status))
        return status;
    USHORT atom;
    if (integer_atom(name, chars, &atom, &status))
        return NT_SUCCESS(status) ? store_atom(user_atom, atom) : status;
    if (!chars)
        return STATUS_INVALID_PARAMETER;
    atom = add_named(name, chars);
    return atom ? store_atom(user_atom, atom) : STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS NTAPI NtAddAtom(PWSTR name, ULONG length, PUSHORT atom)
{
    return add_atom(name, length, atom);
}

/* uses the caller's table: the session's, unless its job keeps its own. */
NTSTATUS NTAPI NtAddAtomEx(PWSTR name, ULONG length, PUSHORT atom, ULONG flags)
{
    return add_atom(name, length, atom);
}

NTSTATUS NTAPI NtFindAtom(PWSTR user_name, ULONG length, PUSHORT user_atom)
{
    WCHAR name[MAX_NAME];
    ULONG chars;
    NTSTATUS status = capture(user_name, length, name, &chars);
    if (!NT_SUCCESS(status))
        return status;
    USHORT atom;
    if (integer_atom(name, chars, &atom, &status))
        return NT_SUCCESS(status) ? store_atom(user_atom, atom) : status;
    if (!chars)
        return STATUS_OBJECT_NAME_NOT_FOUND;
    ATOM_TABLE *t = table_of_caller();
    lock();
    int index = lookup(t, name, chars);
    unlock();
    if (index < 0)
        return STATUS_OBJECT_NAME_NOT_FOUND;
    return store_atom(user_atom, (USHORT)(FIRST_STRING_ATOM + index));
}

/* for win32k, which keys the properties user32 names with global atoms. */
USHORT NTAPI MimeFindGlobalAtom(PCWSTR name)
{
    ULONG chars = (ULONG)wcslen(name);
    if (!chars || chars > MAX_NAME)
        return 0;
    ATOM_TABLE *t = table_of_caller();
    lock();
    int index = lookup(t, name, chars);
    unlock();
    return index < 0 ? 0 : (USHORT)(FIRST_STRING_ATOM + index);
}

/* for win32k, whose SetProp of a name makes the atom itself. */
USHORT NTAPI MimeAddGlobalAtom(PCWSTR name)
{
    ULONG chars = (ULONG)wcslen(name);
    if (!chars || chars > MAX_NAME)
        return 0;
    return add_named(name, chars);
}

/* drops one reference; the last frees the atom unless pinned. integer atoms are never stored. */
NTSTATUS NTAPI NtDeleteAtom(USHORT atom)
{
    if (atom && atom < FIRST_STRING_ATOM)
        return STATUS_SUCCESS;
    ATOM_TABLE *t = table_of_caller();
    lock();
    ATOM_ENTRY *e = entry_of(t, atom);
    NTSTATUS status = STATUS_INVALID_HANDLE;
    if (e) {
        status = STATUS_SUCCESS;
        if (!(e->Flags & ATOM_PINNED) && !--e->Count) {
            ULONG slot = atom - FIRST_STRING_ATOM;
            USHORT *link = bucket_of(t, e->Name, e->Length);
            while (*link != slot + 1)
                link = &t->Atoms[*link - 1]->Next;
            *link = e->Next;
            t->Used--;
            if (slot < t->Free)
                t->Free = slot;
        }
    }
    unlock();
    return status;
}

NTSTATUS NTAPI NtQueryInformationAtom(USHORT atom, ULONG klass, PVOID info, ULONG length, PULONG returned)
{
    BYTE buffer[8 + (MAX_NAME + 1) * sizeof(WCHAR)];
    ULONG size;
    NTSTATUS status = STATUS_SUCCESS;
    switch (klass) {
    case AtomBasicInformation: {
        USHORT count, flags, chars;
        WCHAR name[MAX_NAME + 1];
        if (atom && atom < FIRST_STRING_ATOM) {
            /* an integer atom reports its "#n" name, pinned, with one reference. */
            WCHAR digits[8];
            ULONG n = 0, v = atom;
            do
                digits[n++] = (WCHAR)(L'0' + v % 10);
            while (v /= 10);
            name[0] = L'#';
            for (ULONG i = 0; i < n; i++)
                name[1 + i] = digits[n - 1 - i];
            chars = (USHORT)(n + 1);
            count = 1;
            flags = ATOM_PINNED;
        } else {
            ATOM_TABLE *t = table_of_caller();
            lock();
            ATOM_ENTRY *e = entry_of(t, atom);
            if (e) {
                count = e->Count;
                flags = e->Flags;
                chars = e->Length;
                memcpy(name, e->Name, chars * sizeof(WCHAR));
            }
            unlock();
            if (!e)
                return STATUS_INVALID_HANDLE;
        }
        name[chars] = 0;
        if (length < 8)
            return STATUS_INFO_LENGTH_MISMATCH;
        /* the name is cut to fit, like rtl's copy. */
        ULONG room = (length - 6) / sizeof(WCHAR);
        if (room <= chars) {
            chars = (USHORT)(room ? room - 1 : 0);
            name[chars] = 0;
            status = STATUS_BUFFER_TOO_SMALL;
        }
        USHORT header[3] = {count, flags, (USHORT)(chars * sizeof(WCHAR))};
        memcpy(buffer, header, sizeof(header));
        memcpy(buffer + 6, name, (chars + 1) * sizeof(WCHAR));
        size = 6 + (chars + 1) * sizeof(WCHAR);
        break;
    }
    case AtomTableInformation: {
        if (length < sizeof(ULONG))
            return STATUS_INFO_LENGTH_MISMATCH;
        ULONG fits = (length - sizeof(ULONG)) / sizeof(USHORT), n = 0;
        ATOM_TABLE *t = table_of_caller();
        lock();
        ULONG total = t->Used;
        if (total > fits) {
            unlock();
            return STATUS_INFO_LENGTH_MISMATCH;
        }
        size = sizeof(ULONG) + total * sizeof(USHORT);
        BYTE *table = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, KI_TAG('A', 't', 'o', 'm'));
        if (!table) {
            unlock();
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        for (ULONG i = 0; i < MAX_ATOMS && n < total; i++)
            if (t->Atoms[i] && t->Atoms[i]->Count) {
                USHORT value = (USHORT)(FIRST_STRING_ATOM + i);
                memcpy(table + sizeof(ULONG) + n++ * sizeof(USHORT), &value, sizeof(value));
            }
        unlock();
        memcpy(table, &n, sizeof(n));
        status = KeGetPreviousMode() == UserMode ? KiCopyToUser(info, table, size) : (memcpy(info, table, size), STATUS_SUCCESS);
        ExFreePool(table);
        if (NT_SUCCESS(status) && returned)
            status = KeGetPreviousMode() == UserMode ? KiCopyToUser(returned, &size, sizeof(size)) : (*returned = size, STATUS_SUCCESS);
        return status;
    }
    default:
        return STATUS_INVALID_INFO_CLASS;
    }
    if (size > length)
        size = length;
    NTSTATUS copied = KeGetPreviousMode() == UserMode ? KiCopyToUser(info, buffer, size)
                                                      : (memcpy(info, buffer, size), STATUS_SUCCESS);
    if (!NT_SUCCESS(copied))
        return copied;
    if (returned) {
        copied = KeGetPreviousMode() == UserMode ? KiCopyToUser(returned, &size, sizeof(size))
                                                 : (*returned = size, STATUS_SUCCESS);
        if (!NT_SUCCESS(copied))
            return copied;
    }
    return status;
}

NTSTATUS NTAPI RtlCreateAtomTableEx(ULONG number_of_buckets, ULONG tag,
                                    PVOID *atom_table_handle)
{
  (void)number_of_buckets;
  if (!atom_table_handle)
    return STATUS_INVALID_PARAMETER;
  ATOM_TABLE *t = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*t),
                                  tag ? tag : KI_TAG('A', 't', 'o', 'T'));
  if (!t)
    return STATUS_NO_MEMORY;
  memset(t, 0, sizeof(*t));
  *atom_table_handle = t;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlCreateAtomTable(ULONG number_of_buckets,
                                  PVOID *atom_table_handle)
{
  return RtlCreateAtomTableEx(number_of_buckets, KI_TAG('A', 't', 'o', 'T'),
                              atom_table_handle);
}

NTSTATUS NTAPI RtlDestroyAtomTable(PVOID atom_table_handle)
{
  if (!atom_table_handle)
    return STATUS_INVALID_PARAMETER;
  ExpFreeAtomTable(atom_table_handle);
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI RtlGetIntegerAtom(PWSTR name, PUSHORT atom)
{
  if (!name)
    return FALSE;
  if (((ULONG_PTR)name & ~(ULONG_PTR)0xFFFF) == 0) {
    USHORT v = (USHORT)(ULONG_PTR)name;
    if (v == 0 || v >= FIRST_STRING_ATOM)
      return FALSE;
    if (atom)
      *atom = v;
    return TRUE;
  }
  ULONG chars = (ULONG)wcslen(name);
  USHORT v = 0;
  NTSTATUS st = STATUS_SUCCESS;
  if (integer_atom(name, chars, &v, &st) && NT_SUCCESS(st)) {
    if (atom)
      *atom = v;
    return TRUE;
  }
  return FALSE;
}

NTSTATUS NTAPI RtlAddAtomToAtomTableEx(PVOID atom_table_handle, PWSTR atom_name,
                                       PUSHORT atom, ULONG flags)
{
  if (!atom_table_handle)
    return STATUS_INVALID_PARAMETER;
  ATOM_TABLE *t = (ATOM_TABLE *)atom_table_handle;
  USHORT int_atom = 0;
  if (RtlGetIntegerAtom(atom_name, &int_atom)) {
    if (atom)
      *atom = int_atom;
    return STATUS_SUCCESS;
  }
  if (!atom_name || !atom_name[0])
    return STATUS_OBJECT_NAME_INVALID;

  ULONG chars = (ULONG)wcslen(atom_name);
  if (chars > MAX_NAME)
    return STATUS_INVALID_PARAMETER;

  lock();
  int existing = lookup(t, atom_name, chars);
  if (existing >= 0) {
    ATOM_ENTRY *e = t->Atoms[existing];
    if (!(e->Flags & ATOM_PINNED) && e->Count < 0xFFFF)
      e->Count++;
    if (flags & 1u)
      e->Flags |= ATOM_PINNED;
    if (atom)
      *atom = (USHORT)(FIRST_STRING_ATOM + existing);
    unlock();
    return STATUS_SUCCESS;
  }

  ULONG slot = t->Free;
  while (slot < MAX_ATOMS && t->Atoms[slot] && t->Atoms[slot]->Count)
    slot++;
  if (slot >= MAX_ATOMS) {
    unlock();
    return STATUS_NO_MEMORY;
  }

  ATOM_ENTRY *e = t->Atoms[slot];
  if (!e) {
    e = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*e),
                        KI_TAG('A', 't', 'o', 'E'));
    if (!e) {
      unlock();
      return STATUS_NO_MEMORY;
    }
    t->Atoms[slot] = e;
  }
  e->Count = 1;
  e->Flags = (flags & 1u) ? ATOM_PINNED : 0;
  e->Length = (USHORT)chars;
  memcpy(e->Name, atom_name, chars * sizeof(WCHAR));
  USHORT *bucket = bucket_of(t, atom_name, chars);
  e->Next = *bucket;
  *bucket = (USHORT)(slot + 1);
  t->Used++;
  t->Free = slot + 1;
  if (atom)
    *atom = (USHORT)(FIRST_STRING_ATOM + slot);
  unlock();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlAddAtomToAtomTable(PVOID atom_table_handle, PWSTR atom_name,
                                     PUSHORT atom)
{
  return RtlAddAtomToAtomTableEx(atom_table_handle, atom_name, atom, 0);
}

NTSTATUS NTAPI RtlLookupAtomInAtomTable(PVOID atom_table_handle,
                                        PWSTR atom_name, PUSHORT atom)
{
  if (!atom_table_handle)
    return STATUS_INVALID_PARAMETER;
  USHORT int_atom = 0;
  if (RtlGetIntegerAtom(atom_name, &int_atom)) {
    if (atom)
      *atom = int_atom;
    return STATUS_SUCCESS;
  }
  if (!atom_name || !atom_name[0])
    return STATUS_OBJECT_NAME_INVALID;

  ULONG chars = (ULONG)wcslen(atom_name);
  if (chars > MAX_NAME)
    return STATUS_OBJECT_NAME_NOT_FOUND;

  ATOM_TABLE *t = (ATOM_TABLE *)atom_table_handle;
  lock();
  int existing = lookup(t, atom_name, chars);
  if (existing >= 0 && atom)
    *atom = (USHORT)(FIRST_STRING_ATOM + existing);
  unlock();
  return existing >= 0 ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS NTAPI RtlDeleteAtomFromAtomTable(PVOID atom_table_handle, USHORT atom)
{
  if (!atom_table_handle || !atom)
    return STATUS_INVALID_HANDLE;
  if (atom < FIRST_STRING_ATOM)
    return STATUS_SUCCESS;

  ATOM_TABLE *t = (ATOM_TABLE *)atom_table_handle;
  ULONG slot = (ULONG)(atom - FIRST_STRING_ATOM);
  if (slot >= MAX_ATOMS)
    return STATUS_INVALID_HANDLE;

  lock();
  ATOM_ENTRY *e = t->Atoms[slot];
  if (!e || !e->Count) {
    unlock();
    return STATUS_INVALID_HANDLE;
  }
  if (e->Flags & ATOM_PINNED) {
    unlock();
    return (NTSTATUS)0x40000017L /* STATUS_WAS_LOCKED */;
  }
  if (--e->Count == 0) {
    USHORT *p = bucket_of(t, e->Name, e->Length);
    while (*p && *p != slot + 1)
      p = &t->Atoms[*p - 1]->Next;
    if (*p == slot + 1)
      *p = e->Next;
    e->Next = 0;
    t->Used--;
    if (slot < t->Free)
      t->Free = slot;
  }
  unlock();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlPinAtomInAtomTable(PVOID atom_table_handle, USHORT atom)
{
  if (!atom_table_handle || !atom)
    return STATUS_INVALID_HANDLE;
  if (atom < FIRST_STRING_ATOM)
    return STATUS_SUCCESS;

  ATOM_TABLE *t = (ATOM_TABLE *)atom_table_handle;
  ULONG slot = (ULONG)(atom - FIRST_STRING_ATOM);
  if (slot >= MAX_ATOMS)
    return STATUS_INVALID_HANDLE;

  lock();
  ATOM_ENTRY *e = t->Atoms[slot];
  NTSTATUS status = STATUS_INVALID_HANDLE;
  if (e && e->Count) {
    e->Flags |= ATOM_PINNED;
    status = STATUS_SUCCESS;
  }
  unlock();
  return status;
}

NTSTATUS NTAPI RtlQueryAtomInAtomTable(PVOID atom_table_handle, USHORT atom,
                                       PULONG usage_count, PULONG flags,
                                       PWSTR atom_name, PULONG name_length)
{
  if (!atom_table_handle || !atom)
    return STATUS_INVALID_HANDLE;
  if (atom < FIRST_STRING_ATOM) {
    if (usage_count)
      *usage_count = 1;
    if (flags)
      *flags = ATOM_PINNED;
    if (name_length) {
      WCHAR tmp[16];
      int n = _snwprintf(tmp, RTL_NUMBER_OF(tmp), L"#%u", (ULONG)atom);
      ULONG bytes = (ULONG)n * sizeof(WCHAR);
      ULONG cap = *name_length;
      *name_length = bytes;
      if (atom_name && cap) {
        ULONG copy = bytes + sizeof(WCHAR) <= cap ? bytes : cap - sizeof(WCHAR);
        memcpy(atom_name, tmp, copy);
        atom_name[copy / sizeof(WCHAR)] = 0;
      }
    }
    return STATUS_SUCCESS;
  }

  ATOM_TABLE *t = (ATOM_TABLE *)atom_table_handle;
  ULONG slot = (ULONG)(atom - FIRST_STRING_ATOM);
  if (slot >= MAX_ATOMS)
    return STATUS_INVALID_HANDLE;

  lock();
  ATOM_ENTRY *e = t->Atoms[slot];
  if (!e || !e->Count) {
    unlock();
    return STATUS_INVALID_HANDLE;
  }
  if (usage_count)
    *usage_count = e->Count;
  if (flags)
    *flags = e->Flags;
  if (name_length) {
    ULONG bytes = (ULONG)e->Length * sizeof(WCHAR);
    ULONG cap = *name_length;
    *name_length = bytes;
    if (atom_name && cap) {
      ULONG copy = bytes + sizeof(WCHAR) <= cap ? bytes : cap - sizeof(WCHAR);
      memcpy(atom_name, e->Name, copy);
      atom_name[copy / sizeof(WCHAR)] = 0;
    }
  }
  unlock();
  return STATUS_SUCCESS;
}
