#include "../ntos.h"

/* string and memory routines of the kernel's rtl drivers import. */
#define STATUS_BUFFER_TOO_SMALL_ ((NTSTATUS)0xC0000023L)
#define STATUS_INVALID_PARAMETER_ ((NTSTATUS)0xC000000DL)

CHAR NTAPI RtlUpperChar(CHAR c);
WCHAR NTAPI RtlUpcaseUnicodeChar(WCHAR c);

BOOLEAN NTAPI RtlIsZeroMemory(const void *buffer, SIZE_T length)
{
    const UCHAR *p = buffer;
    for (SIZE_T i = 0; i < length; i++)
        if (p[i])
            return FALSE;
    return TRUE;
}

LONG NTAPI RtlCompareString(const STRING *a, const STRING *b, BOOLEAN case_insensitive)
{
    USHORT n = a->Length < b->Length ? a->Length : b->Length;
    for (USHORT i = 0; i < n; i++) {
        CHAR x = a->Buffer[i], y = b->Buffer[i];
        if (case_insensitive) {
            x = RtlUpperChar(x);
            y = RtlUpperChar(y);
        }
        if (x != y)
            return (LONG)(UCHAR)x - (LONG)(UCHAR)y;
    }
    return (LONG)a->Length - (LONG)b->Length;
}

BOOLEAN NTAPI RtlPrefixString(const STRING *prefix, const STRING *string, BOOLEAN case_insensitive)
{
    if (prefix->Length > string->Length)
        return FALSE;
    for (USHORT i = 0; i < prefix->Length; i++) {
        CHAR x = prefix->Buffer[i], y = string->Buffer[i];
        if (case_insensitive ? RtlUpperChar(x) != RtlUpperChar(y) : x != y)
            return FALSE;
    }
    return TRUE;
}

void NTAPI RtlUpperString(PSTRING dst, const STRING *src)
{
    USHORT n = src->Length < dst->MaximumLength ? src->Length : dst->MaximumLength;
    for (USHORT i = 0; i < n; i++)
        dst->Buffer[i] = RtlUpperChar(src->Buffer[i]);
    dst->Length = n;
}

NTSTATUS NTAPI RtlAppendStringToString(PSTRING dst, const STRING *src)
{
    if (!src->Length)
        return STATUS_SUCCESS;
    if ((ULONG)dst->Length + src->Length > dst->MaximumLength)
        return STATUS_BUFFER_TOO_SMALL_;
    memmove(dst->Buffer + dst->Length, src->Buffer, src->Length);
    dst->Length += src->Length;
    return STATUS_SUCCESS;
}

/* the first occurrence of the substring, case blind when asked, or nullptr. */
PWCHAR NTAPI RtlFindUnicodeSubstring(PCUNICODE_STRING full, PCUNICODE_STRING search, BOOLEAN case_insensitive)
{
    USHORT n = full->Length / sizeof(WCHAR), m = search->Length / sizeof(WCHAR);
    if (!m || m > n)
        return nullptr;
    for (USHORT i = 0; i + m <= n; i++) {
        USHORT k = 0;
        for (; k < m; k++) {
            WCHAR x = full->Buffer[i + k], y = search->Buffer[k];
            if (case_insensitive ? RtlUpcaseUnicodeChar(x) != RtlUpcaseUnicodeChar(y) : x != y)
                break;
        }
        if (k == m)
            return full->Buffer + i;
    }
    return nullptr;
}

/* blanks, a sign, then 0x 0o 0b or the base given; the digits stop at the first that is not one. */
NTSTATUS NTAPI RtlUnicodeStringToInt64(PCUNICODE_STRING string, ULONG base, LONGLONG *number, PWSTR *end)
{
    const WCHAR *s = string->Buffer, *e = s + string->Length / sizeof(WCHAR);
    while (s < e && *s <= L' ')
        s++;
    BOOLEAN negative = FALSE;
    if (s < e && (*s == L'+' || *s == L'-'))
        negative = *s++ == L'-';
    if (!base) {
        base = 10;
        if (e - s >= 2 && s[0] == L'0') {
            WCHAR c = s[1] | 0x20;
            base = c == L'x' ? 16 : c == L'o' ? 8 : c == L'b' ? 2 : 10;
            if (base != 10)
                s += 2;
        }
    } else if (base != 2 && base != 8 && base != 10 && base != 16) {
        return STATUS_INVALID_PARAMETER_;
    }
    ULONG64 value = 0;
    for (; s < e; s++) {
        WCHAR c = *s;
        ULONG d = c >= L'0' && c <= L'9' ? c - L'0' : (c | 0x20) >= L'a' && (c | 0x20) <= L'f' ? (c | 0x20) - L'a' + 10 : 99;
        if (d >= base)
            break;
        value = value * base + d;
    }
    if (end)
        *end = (PWSTR)s;
    *number = negative ? -(LONG64)value : (LONG64)value;
    return STATUS_SUCCESS;
}

ULONG64 NTAPI RtlGetEnabledExtendedFeatures(ULONG64 mask)
{
    return mask & (SharedUserData->XState.EnabledFeatures | SharedUserData->XState.EnabledSupervisorFeatures);
}

ULONG NTAPI RtlGetActiveConsoleId(void)
{
    return SharedUserData->ActiveConsoleId;
}

BOOLEAN NTAPI RtlIsMultiSessionSku(void)
{
    return (SharedUserData->SharedDataFlags & 0x100) != 0;
}

void NTAPI RtlSetActiveConsoleId(ULONG session_id)
{
  if (SharedUserData)
    SharedUserData->ActiveConsoleId = session_id;
}

void NTAPI RtlSetConsoleSessionForegroundProcessId(ULONG64 pid)
{
  if (SharedUserData)
    SharedUserData->ConsoleSessionForegroundProcessId = pid;
}

extern ULONG NtGlobalFlag;
PVOID NTAPI PsGetCurrentServerSilo(void);
ULONG NTAPI PsGetServerSiloServiceSessionId(PVOID silo);

ULONG NTAPI RtlGetCurrentServiceSessionId(void)
{
  PVOID silo = PsGetCurrentServerSilo();
  if (!silo)
    return 0;
  return PsGetServerSiloServiceSessionId(silo);
}

ULONG NTAPI RtlGetNtGlobalFlags(void)
{
  return __atomic_load_n(&NtGlobalFlag, __ATOMIC_RELAXED);
}

NTSTATUS NTAPI RtlCapabilityCheckForSingleSessionSku(HANDLE token,
                                                     PCUNICODE_STRING cap,
                                                     PBOOLEAN has_cap)
{
  (void)token;
  if (!cap || !has_cap)
    return STATUS_INVALID_PARAMETER_;
  *has_cap = TRUE;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlGetThreadLangIdByIndex(PVOID thread, ULONG index,
                                         PUSHORT lang_id, ULONG flags)
{
  (void)thread;
  (void)flags;
  if (!lang_id)
    return STATUS_INVALID_PARAMETER_;
  if (index > 0)
    return (NTSTATUS)0xC0000225L;
  *lang_id = 0x0409;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlIntegerToChar(ULONG value, ULONG base, ULONG length,
                                PCHAR string)
{
  if (!string || !length)
    return STATUS_INVALID_PARAMETER_;
  if (!base)
    base = 10;
  if (base != 2 && base != 8 && base != 10 && base != 16)
    return STATUS_INVALID_PARAMETER_;

  CHAR tmp[36];
  ULONG n = 0;
  ULONG v = value;
  do {
    ULONG d = v % base;
    tmp[n++] = (CHAR)(d < 10 ? ('0' + d) : ('A' + (d - 10)));
    v /= base;
  } while (v && n < sizeof(tmp));

  if (n > length)
    return STATUS_BUFFER_OVERFLOW;
  for (ULONG i = 0; i < n; i++)
    string[i] = tmp[n - 1 - i];
  if (n < length)
    string[n] = 0;
  return STATUS_SUCCESS;
}

typedef struct _RTL_KERNEL_HEAP_BLOCK {
  ULONG Magic;
  ULONG Flags;
  SIZE_T Size;
  LIST_ENTRY Links;
} RTL_KERNEL_HEAP_BLOCK;

MIME_STATIC_ASSERT(sizeof(RTL_KERNEL_HEAP_BLOCK) == 32,
                   "RTL_KERNEL_HEAP_BLOCK");

typedef struct _RTL_KERNEL_HEAP {
  ULONG Signature;
  ULONG Flags;
  SIZE_T ReserveSize;
  SIZE_T CommitSize;
  KSPIN_LOCK Lock;
  LIST_ENTRY Blocks;
} RTL_KERNEL_HEAP;

#define RTL_KERNEL_HEAP_SIG 0x4B485031u
#define RTL_KERNEL_HEAP_BLK_SIG 0x4B484231u

PVOID NTAPI RtlCreateHeap(ULONG flags, PVOID heap_base, SIZE_T reserve_size,
                          SIZE_T commit_size, PVOID lock, PVOID parameters)
{
  (void)heap_base;
  (void)lock;
  (void)parameters;
  RTL_KERNEL_HEAP *h = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*h),
                                       KI_TAG('R', 't', 'l', 'H'));
  if (!h) {
    return nullptr;
  }

  h->Signature = RTL_KERNEL_HEAP_SIG;
  h->Flags = flags;
  h->ReserveSize = reserve_size;
  h->CommitSize = commit_size;
  KeInitializeSpinLock(&h->Lock);
  InitializeListHead(&h->Blocks);
  return h;
}

PVOID NTAPI RtlDestroyHeap(PVOID heap_handle)
{
  if (!heap_handle) {
    return nullptr;
  }

  RTL_KERNEL_HEAP *h = (RTL_KERNEL_HEAP *)heap_handle;
  if (h->Signature == RTL_KERNEL_HEAP_SIG) {
    KIRQL old_irql;
    KeAcquireSpinLock(&h->Lock, &old_irql);
    LIST_ENTRY list = h->Blocks;
    InitializeListHead(&h->Blocks);
    if (!IsListEmpty(&list)) {
      list.Flink->Blink = &list;
      list.Blink->Flink = &list;
    }
    h->Signature = 0;
    KeReleaseSpinLock(&h->Lock, old_irql);

    while (!IsListEmpty(&list)) {
      PLIST_ENTRY e = RemoveHeadList(&list);
      RTL_KERNEL_HEAP_BLOCK *blk =
          CONTAINING_RECORD(e, RTL_KERNEL_HEAP_BLOCK, Links);
      blk->Magic = 0;
      ExFreePool(blk);
    }
    ExFreePool(h);
  }
  return nullptr;
}

PVOID NTAPI RtlAllocateHeap(PVOID heap_handle, ULONG flags, SIZE_T size)
{
  SIZE_T payload = size ? size : 1;
  SIZE_T total = sizeof(RTL_KERNEL_HEAP_BLOCK) + payload;

  if (total < payload) {
    return nullptr;
  }

  RTL_KERNEL_HEAP_BLOCK *blk = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, total, KI_TAG('R', 't', 'l', 'A'));
  if (!blk) {
    return nullptr;
  }

  blk->Magic = RTL_KERNEL_HEAP_BLK_SIG;
  blk->Flags = flags;
  blk->Size = size;
  InitializeListHead(&blk->Links);

  RTL_KERNEL_HEAP *h = (RTL_KERNEL_HEAP *)heap_handle;
  if (h && h->Signature == RTL_KERNEL_HEAP_SIG) {
    KIRQL old_irql;
    KeAcquireSpinLock(&h->Lock, &old_irql);
    InsertTailList(&h->Blocks, &blk->Links);
    KeReleaseSpinLock(&h->Lock, old_irql);
  }

  PVOID user = (PVOID)(blk + 1);
  if (flags & 0x00000008u) {
    memset(user, 0, payload);
  }
  return user;
}

BOOLEAN NTAPI RtlFreeHeap(PVOID heap_handle, ULONG flags, PVOID base_address)
{
  (void)flags;
  if (!base_address) {
    return TRUE;
  }

  RTL_KERNEL_HEAP_BLOCK *blk = ((RTL_KERNEL_HEAP_BLOCK *)base_address) - 1;
  if (blk->Magic != RTL_KERNEL_HEAP_BLK_SIG) {
    return FALSE;
  }

  RTL_KERNEL_HEAP *h = (RTL_KERNEL_HEAP *)heap_handle;
  if (h && h->Signature == RTL_KERNEL_HEAP_SIG) {
    KIRQL old_irql;
    KeAcquireSpinLock(&h->Lock, &old_irql);
    if (!IsListEmpty(&blk->Links)) {
      RemoveEntryList(&blk->Links);
    }
    KeReleaseSpinLock(&h->Lock, old_irql);
  }

  blk->Magic = 0;
  ExFreePool(blk);
  return TRUE;
}

SIZE_T NTAPI RtlSizeHeap(PVOID heap_handle, ULONG flags,
                         const void *base_address)
{
  (void)flags;
  if (!heap_handle || !base_address) {
    return (SIZE_T)-1;
  }

  const RTL_KERNEL_HEAP *h = (const RTL_KERNEL_HEAP *)heap_handle;
  if (h->Signature != RTL_KERNEL_HEAP_SIG) {
    return (SIZE_T)-1;
  }

  const RTL_KERNEL_HEAP_BLOCK *blk =
      ((const RTL_KERNEL_HEAP_BLOCK *)base_address) - 1;
  if (blk->Magic != RTL_KERNEL_HEAP_BLK_SIG) {
    return (SIZE_T)-1;
  }

  return blk->Size;
}

BOOLEAN NTAPI RtlZeroHeap(PVOID heap_handle, ULONG flags)
{
  (void)flags;
  if (!heap_handle) {
    return FALSE;
  }

  RTL_KERNEL_HEAP *h = (RTL_KERNEL_HEAP *)heap_handle;
  if (h->Signature != RTL_KERNEL_HEAP_SIG) {
    return FALSE;
  }

  KIRQL old_irql;
  KeAcquireSpinLock(&h->Lock, &old_irql);
  ULONG count = 0;
  for (PLIST_ENTRY l = h->Blocks.Flink; l != &h->Blocks; l = l->Flink) {
    RTL_KERNEL_HEAP_BLOCK *blk =
        CONTAINING_RECORD(l, RTL_KERNEL_HEAP_BLOCK, Links);
    if (blk->Magic != RTL_KERNEL_HEAP_BLK_SIG) {
      KeReleaseSpinLock(&h->Lock, old_irql);
      return FALSE;
    }
    count++;
  }
  KeReleaseSpinLock(&h->Lock, old_irql);
  (void)count;
  return TRUE;
}

NTSTATUS NTAPI LdrResFindResourceDirectory(PVOID dll_handle, ULONG_PTR type,
                                           ULONG_PTR name, PVOID *res_dir,
                                           PULONG res_dir_size, PVOID lang_info,
                                           ULONG flags)
{
  (void)type;
  (void)name;
  (void)lang_info;
  (void)flags;
  if (!dll_handle || !res_dir)
    return STATUS_INVALID_PARAMETER_;
  *res_dir = nullptr;
  if (res_dir_size)
    *res_dir_size = 0;

  PUCHAR base = (PUCHAR)((ULONG_PTR)dll_handle & ~(ULONG_PTR)3);
  PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)base;
  if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    return STATUS_INVALID_IMAGE_FORMAT;
  PIMAGE_NT_HEADERS64 nt = (PIMAGE_NT_HEADERS64)(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE)
    return STATUS_INVALID_IMAGE_FORMAT;
  IMAGE_DATA_DIRECTORY dir =
      nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE];
  if (!dir.VirtualAddress || !dir.Size)
    return STATUS_RESOURCE_DATA_NOT_FOUND;

  *res_dir = base + dir.VirtualAddress;
  if (res_dir_size)
    *res_dir_size = dir.Size;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlInitAnsiStringEx(PANSI_STRING string, const char *source);
NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass,
                               PVOID info, ULONG length, PULONG returned);

void NTAPI RtlCopyMemory(void *dst, const void *src, SIZE_T length)
{
  if (length) {
    memcpy(dst, src, length);
  }
}

void NTAPI RtlMoveMemory(void *dst, const void *src, SIZE_T length)
{
  if (length) {
    memmove(dst, src, length);
  }
}

void NTAPI RtlZeroMemory(void *dst, SIZE_T length)
{
  if (length) {
    memset(dst, 0, length);
  }
}

void NTAPI RtlFillMemory(void *dst, SIZE_T length, UCHAR fill)
{
  if (length) {
    memset(dst, fill, length);
  }
}

NTSTATUS NTAPI RtlAppendAsciizToString(PSTRING dst, PCSTR src)
{
  if (!src) {
    return STATUS_SUCCESS;
  }

  SIZE_T n = strlen(src);
  if (n > 0xFFFFu || (ULONG)dst->Length + n > dst->MaximumLength) {
    return STATUS_BUFFER_TOO_SMALL_;
  }

  memmove(dst->Buffer + dst->Length, src, n);
  dst->Length = (USHORT)(dst->Length + n);
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI RtlCreateUnicodeStringFromAsciiz(PUNICODE_STRING dst, PCSTR src)
{
  ANSI_STRING ansi = {};

  if (!NT_SUCCESS(RtlInitAnsiStringEx(&ansi, src))) {
    return FALSE;
  }

  return NT_SUCCESS(RtlAnsiStringToUnicodeString(dst, &ansi, TRUE));
}

NTSTATUS NTAPI RtlInitStringEx(PSTRING dst, PCSTR src)
{
  return RtlInitAnsiStringEx(dst, src);
}

void NTAPI RtlInitUTF8String(PSTRING dst, PCSTR src)
{
  RtlInitAnsiString(dst, src);
}

NTSTATUS NTAPI RtlInitUTF8StringEx(PSTRING dst, PCSTR src)
{
  return RtlInitAnsiStringEx(dst, src);
}

void NTAPI RtlFreeUTF8String(PSTRING s)
{
  if (s && s->Buffer) {
    MimeRtlFree(s->Buffer);
    s->Buffer = nullptr;
    s->Length = 0;
    s->MaximumLength = 0;
  }
}

NTSTATUS NTAPI RtlUTF8StringToUnicodeString(PUNICODE_STRING dst,
                                            const STRING *src,
                                            BOOLEAN allocate)
{
  if (!dst || !src) {
    return STATUS_INVALID_PARAMETER_;
  }

  ULONG bytes = 0;
  NTSTATUS st = RtlUTF8ToUnicodeN(nullptr, 0, &bytes, src->Buffer, src->Length);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  if (bytes > 0xFFFCu) {
    return STATUS_NAME_TOO_LONG;
  }

  ULONG need = bytes + sizeof(WCHAR);
  if (allocate) {
    dst->Buffer = MimeRtlAllocate(need);
    if (!dst->Buffer) {
      return STATUS_NO_MEMORY;
    }
    dst->MaximumLength = (USHORT)need;
  }
  else if (need > dst->MaximumLength || !dst->Buffer) {
    return STATUS_BUFFER_OVERFLOW;
  }

  ULONG written = 0;
  st = RtlUTF8ToUnicodeN(dst->Buffer, dst->MaximumLength, &written, src->Buffer,
                         src->Length);
  if (!NT_SUCCESS(st)) {
    if (allocate) {
      MimeRtlFree(dst->Buffer);
      dst->Buffer = nullptr;
      dst->Length = 0;
      dst->MaximumLength = 0;
    }
    return st;
  }

  dst->Length = (USHORT)written;
  dst->Buffer[written / sizeof(WCHAR)] = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlUnicodeStringToUTF8String(PSTRING dst, PCUNICODE_STRING src,
                                            BOOLEAN allocate)
{
  if (!dst || !src) {
    return STATUS_INVALID_PARAMETER_;
  }

  ULONG bytes = 0;
  NTSTATUS st = RtlUnicodeToUTF8N(nullptr, 0, &bytes, src->Buffer, src->Length);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  if (bytes > 0xFFFEu) {
    return STATUS_NAME_TOO_LONG;
  }

  ULONG need = bytes + 1;
  if (allocate) {
    dst->Buffer = MimeRtlAllocate(need);
    if (!dst->Buffer) {
      return STATUS_NO_MEMORY;
    }
    dst->MaximumLength = (USHORT)need;
  }
  else if (need > dst->MaximumLength || !dst->Buffer) {
    return STATUS_BUFFER_OVERFLOW;
  }

  ULONG written = 0;
  st = RtlUnicodeToUTF8N(dst->Buffer, dst->MaximumLength, &written, src->Buffer,
                         src->Length);
  if (!NT_SUCCESS(st)) {
    if (allocate) {
      MimeRtlFree(dst->Buffer);
      dst->Buffer = nullptr;
      dst->Length = 0;
      dst->MaximumLength = 0;
    }
    return st;
  }

  dst->Length = (USHORT)written;
  dst->Buffer[written] = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlLargeIntegerToChar(PLARGE_INTEGER value, ULONG base,
                                     LONG length, PCHAR string)
{
  if (!value || !string) {
    return STATUS_INVALID_PARAMETER_;
  }

  if (!base) {
    base = 10;
  }

  if (base != 2 && base != 8 && base != 10 && base != 16) {
    return STATUS_INVALID_PARAMETER_;
  }

  BOOLEAN pad = length < 0;
  ULONG cap = pad ? (ULONG)(-length) : (ULONG)length;
  if (!cap) {
    return STATUS_BUFFER_OVERFLOW;
  }

  CHAR tmp[65];
  ULONG n = 0;
  ULONG64 v = (ULONG64)value->QuadPart;

  do {
    ULONG d = (ULONG)(v % base);
    tmp[n++] = (CHAR)(d < 10 ? ('0' + d) : ('A' + (d - 10)));
    v /= base;
  } while (v && n < sizeof(tmp));

  if (pad) {
    while (n < cap && n < sizeof(tmp)) {
      tmp[n++] = '0';
    }
  }

  if (n > cap) {
    return STATUS_BUFFER_OVERFLOW;
  }

  for (ULONG i = 0; i < n; i++) {
    string[i] = tmp[n - 1 - i];
  }

  if (n < cap) {
    string[n] = 0;
  }
  return STATUS_SUCCESS;
}

ULONG64 NTAPI RtlUdiv128(ULONG64 high_dividend, ULONG64 low_dividend,
                         ULONG64 divisor, PULONG64 remainder)
{
  ULONG64 rem = high_dividend;
  ULONG64 quot = low_dividend;

  for (int i = 0; i < 64; i++) {
    ULONG64 carry = rem >> 63;
    rem = (rem << 1) | (quot >> 63);
    quot <<= 1;
    if (carry || rem >= divisor) {
      rem -= divisor;
      quot |= 1;
    }
  }

  if (remainder) {
    *remainder = rem;
  }
  return quot;
}

ULONG64 NTAPI RtlUnsignedMultiplyHigh(ULONG64 a, ULONG64 b)
{
  return (ULONG64)(((__uint128_t)a * (__uint128_t)b) >> 64);
}

static ULONG xstate_total_length(ULONG64 features)
{
  const XSTATE_CONFIGURATION *x = &SharedUserData->XState;

  if (!(x->ControlFlags & 2u)) {
    return x->Size > 512 ? x->Size : 576;
  }

  ULONG length = 576;
  for (ULONG i = 2; i < 64; i++) {
    if (!((features >> i) & 1u)) {
      continue;
    }
    if ((x->AlignedFeatures >> i) & 1u) {
      length = (length + 63u) & ~63u;
    }
    length += x->AllFeatures[i];
  }
  return length;
}

NTSTATUS NTAPI RtlCopyContext(PCONTEXT dst, ULONG flags, PCONTEXT src)
{
  if (!dst || !src) {
    return STATUS_INVALID_PARAMETER_;
  }

  ULONG mask = flags & src->ContextFlags;
  if (!(mask & CONTEXT_AMD64)) {
    return STATUS_SUCCESS;
  }

  if (mask & 0x1u) {
    dst->SegCs = src->SegCs;
    dst->SegSs = src->SegSs;
    dst->EFlags = src->EFlags;
    dst->Rsp = src->Rsp;
    dst->Rip = src->Rip;
  }

  if (mask & 0x2u) {
    dst->Rax = src->Rax;
    dst->Rcx = src->Rcx;
    dst->Rdx = src->Rdx;
    dst->Rbx = src->Rbx;
    dst->Rbp = src->Rbp;
    dst->Rsi = src->Rsi;
    dst->Rdi = src->Rdi;
    dst->R8 = src->R8;
    dst->R9 = src->R9;
    dst->R10 = src->R10;
    dst->R11 = src->R11;
    dst->R12 = src->R12;
    dst->R13 = src->R13;
    dst->R14 = src->R14;
    dst->R15 = src->R15;
  }

  if (mask & 0x4u) {
    dst->SegDs = src->SegDs;
    dst->SegEs = src->SegEs;
    dst->SegFs = src->SegFs;
    dst->SegGs = src->SegGs;
  }

  if (mask & 0x8u) {
    dst->MxCsr = src->MxCsr;
    memcpy(&dst->FltSave, &src->FltSave, sizeof(dst->FltSave));
  }

  if (mask & 0x10u) {
    dst->Dr0 = src->Dr0;
    dst->Dr1 = src->Dr1;
    dst->Dr2 = src->Dr2;
    dst->Dr3 = src->Dr3;
    dst->Dr6 = src->Dr6;
    dst->Dr7 = src->Dr7;
    dst->DebugControl = src->DebugControl;
    dst->LastBranchToRip = src->LastBranchToRip;
    dst->LastBranchFromRip = src->LastBranchFromRip;
    dst->LastExceptionToRip = src->LastExceptionToRip;
    dst->LastExceptionFromRip = src->LastExceptionFromRip;
  }

  dst->ContextFlags |= CONTEXT_AMD64 | (mask & 0x1Fu);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlGetExtendedContextLength(ULONG flags, PULONG length)
{
  if (!length) {
    return STATUS_INVALID_PARAMETER_;
  }

  ULONG need = (ULONG)(sizeof(CONTEXT) + sizeof(CONTEXT_EX) + 16);
  ULONG64 enabled = SharedUserData->XState.EnabledFeatures & ~3ull;

  if ((flags & 0x40u) && enabled) {
    ULONG total = xstate_total_length(enabled);
    ULONG ext_bytes = total > 512 ? total - 512 : 64;
    need += ext_bytes + 64;
  }

  *length = need;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlInitializeExtendedContext(PVOID context, ULONG flags,
                                            PCONTEXT_EX *context_ex)
{
  if (!context || !context_ex) {
    return STATUS_INVALID_PARAMETER_;
  }

  PCONTEXT ctx = (PCONTEXT)(((ULONG_PTR)context + 15u) & ~(ULONG_PTR)15u);
  PCONTEXT_EX ex = (PCONTEXT_EX)(ctx + 1);

  memset(ctx, 0, sizeof(*ctx));
  memset(ex, 0, sizeof(*ex));
  ctx->ContextFlags = flags;
  ex->All.Offset = -(LONG)sizeof(CONTEXT);
  ex->All.Length = (ULONG)(sizeof(CONTEXT) + sizeof(CONTEXT_EX));
  ex->Legacy.Offset = -(LONG)sizeof(CONTEXT);
  ex->Legacy.Length = (ULONG)sizeof(CONTEXT);

  ULONG64 enabled = SharedUserData->XState.EnabledFeatures & ~3ull;
  if ((flags & 0x40u) && enabled) {
    PUCHAR xsave = (PUCHAR)(((ULONG_PTR)(ex + 1) + 63u) & ~(ULONG_PTR)63u);
    ULONG total = xstate_total_length(enabled);
    ULONG xlen = total > 512 ? total - 512 : 64;
    memset(xsave, 0, xlen);
    if (SharedUserData->XState.ControlFlags & 2u) {
      PXSAVE_AREA_HEADER hdr = (PXSAVE_AREA_HEADER)xsave;
      hdr->CompactionMask = (1ull << 63) | enabled;
    }
    ex->XState.Offset = (LONG)(xsave - (PUCHAR)ex);
    ex->XState.Length = xlen;
    ex->All.Length = (ULONG)((xsave + xlen) - (PUCHAR)ctx);
  }

  *context_ex = ex;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlCopyExtendedContext(PCONTEXT_EX dst, ULONG flags,
                                      PCONTEXT_EX src)
{
  if (!dst || !src) {
    return STATUS_INVALID_PARAMETER_;
  }

  PCONTEXT dst_ctx = (PCONTEXT)((PUCHAR)dst + dst->Legacy.Offset);
  PCONTEXT src_ctx = (PCONTEXT)((PUCHAR)src + src->Legacy.Offset);
  NTSTATUS st = RtlCopyContext(dst_ctx, flags, src_ctx);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  if ((flags & 0x40u) && dst->XState.Length && src->XState.Length) {
    PUCHAR d = (PUCHAR)dst + dst->XState.Offset;
    const UCHAR *s = (const UCHAR *)src + src->XState.Offset;
    ULONG copy_len =
        dst->XState.Length < src->XState.Length ? dst->XState.Length
                                                : src->XState.Length;
    memcpy(d, s, copy_len);
    dst_ctx->ContextFlags |= CONTEXT_AMD64_XSTATE;
  }

  return STATUS_SUCCESS;
}

ULONG64 NTAPI RtlGetEnabledExtendedAndSupervisorFeatures(ULONG64 mask)
{
  return mask & (SharedUserData->XState.EnabledFeatures |
                 SharedUserData->XState.EnabledSupervisorFeatures);
}

PVOID NTAPI RtlLocateSupervisorFeature(PCONTEXT_EX context_ex, ULONG feature_id,
                                       PULONG length)
{
  if (!context_ex || feature_id < 2 || feature_id >= 64) {
    return nullptr;
  }

  const XSTATE_CONFIGURATION *xcfg = &SharedUserData->XState;
  ULONG64 bit = 1ull << feature_id;

  if (!(xcfg->EnabledSupervisorFeatures & bit) || !(xcfg->ControlFlags & 2u)) {
    return nullptr;
  }

  if (context_ex->XState.Length < sizeof(XSAVE_AREA_HEADER)) {
    return nullptr;
  }

  PUCHAR area = (PUCHAR)context_ex + context_ex->XState.Offset;
  const XSAVE_AREA_HEADER *hdr = (const XSAVE_AREA_HEADER *)area;

  if (!(hdr->CompactionMask & (1ull << 63)) || !(hdr->CompactionMask & bit)) {
    return nullptr;
  }

  ULONG off = (ULONG)sizeof(XSAVE_AREA_HEADER);
  for (ULONG i = 2; i < feature_id; i++) {
    if (!((hdr->CompactionMask >> i) & 1u)) {
      continue;
    }
    if ((xcfg->AlignedFeatures >> i) & 1u) {
      off = (off + 63u) & ~63u;
    }
    off += xcfg->AllFeatures[i];
  }

  if ((xcfg->AlignedFeatures >> feature_id) & 1u) {
    off = (off + 63u) & ~63u;
  }

  ULONG feat_len = xcfg->AllFeatures[feature_id];
  if (!feat_len || off + feat_len > context_ex->XState.Length) {
    return nullptr;
  }

  if (length) {
    *length = feat_len;
  }
  return area + off;
}

BOOLEAN NTAPI RtlIsProcessorFeaturePresent(ULONG feature)
{
  if (feature >= RTL_NUMBER_OF(SharedUserData->ProcessorFeatures)) {
    return FALSE;
  }
  return SharedUserData->ProcessorFeatures[feature] != 0;
}

ULONG64 NTAPI RtlGetConsoleSessionForegroundProcessId(void)
{
  if (!SharedUserData) {
    return 0;
  }
  return (ULONG64)SharedUserData->ConsoleSessionForegroundProcessId;
}

BOOLEAN NTAPI RtlIsMultiUsersInSessionSku(void)
{
  if (!SharedUserData) {
    return FALSE;
  }
  return (SharedUserData->SharedDataFlags & 0x200u) != 0;
}

NTSTATUS NTAPI RtlPcToFileName(PVOID pc, PUNICODE_STRING file_name)
{
  if (!file_name) {
    return STATUS_INVALID_PARAMETER_;
  }

  PKLDR_DATA_TABLE_ENTRY m = MiLookupModule((ULONG_PTR)pc);
  if (m && MiIsBackingModule(m)) {
    m = nullptr;
  }
  if (!m) {
    return (NTSTATUS)0xC0000225L;
  }

  RtlCopyUnicodeString(file_name, &m->BaseDllName);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlPcToFilePath(PVOID pc, PUNICODE_STRING file_path)
{
  if (!file_path) {
    return STATUS_INVALID_PARAMETER_;
  }

  PKLDR_DATA_TABLE_ENTRY m = MiLookupModule((ULONG_PTR)pc);
  if (m && MiIsBackingModule(m)) {
    m = nullptr;
  }
  if (!m) {
    return (NTSTATUS)0xC0000225L;
  }

  RtlCopyUnicodeString(file_path, &m->FullDllName);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlGetSessionProperties(ULONG session_id, PULONG properties)
{
  if (session_id == (ULONG)-1 || !properties) {
    return STATUS_INVALID_PARAMETER_;
  }

  ULONG props = 0;
  WCHAR path_buf[128];
  int n = _snwprintf(
      path_buf, RTL_NUMBER_OF(path_buf),
      L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\"
      L"Session Manager\\Sessions\\%lu",
      session_id);

  if (n > 0 && (ULONG)n < RTL_NUMBER_OF(path_buf)) {
    UNICODE_STRING key_path;
    RtlInitUnicodeString(&key_path, path_buf);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &key_path,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               nullptr, nullptr);
    HANDLE key = nullptr;
    if (NT_SUCCESS(ZwOpenKey(&key, 0x0001u, &oa))) {
      UNICODE_STRING val_name = RTL_CONSTANT_STRING(L"Properties");
      UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
      ULONG got = 0;
      PKEY_VALUE_PARTIAL_INFORMATION info =
          (PKEY_VALUE_PARTIAL_INFORMATION)buf;
      if (NT_SUCCESS(ZwQueryValueKey(key, &val_name, KeyValuePartialInformation,
                                     buf, sizeof(buf), &got)) &&
          info->DataLength == sizeof(ULONG)) {
        memcpy(&props, info->Data, sizeof(props));
      }
      ZwClose(key);
    }
  }

  if (!props && session_id == RtlGetActiveConsoleId()) {
    props |= 1u;
  }

  *properties = props;
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI RtlIsPartialPlaceholder(ULONG file_attributes)
{
  return (file_attributes & 0x00440000u) != 0;
}

NTSTATUS NTAPI RtlIsPartialPlaceholderFileInfo(const void *info_buffer,
                                               ULONG info_class,
                                               PBOOLEAN is_partial)
{
  if (!info_buffer || !is_partial) {
    return STATUS_INVALID_PARAMETER_;
  }

  ULONG attrs = 0;
  switch (info_class) {
    case 35:
      attrs = *(const ULONG *)info_buffer;
      break;
    case 2:
    case 3:
    case 37:
    case 38:
    case 60:
    case 63:
    case 68:
    case 70:
    case 77:
    case 78:
    case 79:
    case 80:
    case 81:
      attrs = *(const ULONG *)((const UCHAR *)info_buffer + 0x38);
      break;
    default:
      return info_class >= 0x54u ? (NTSTATUS)0xC0000003L
                                 : (NTSTATUS)0xC00000BBL;
  }

  *is_partial = RtlIsPartialPlaceholder(attrs);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlIsPartialPlaceholderFileHandle(HANDLE file_handle,
                                                 PBOOLEAN is_partial)
{
  if (!file_handle || !is_partial) {
    return STATUS_INVALID_PARAMETER_;
  }

  struct {
    ULONG FileAttributes;
    ULONG ReparseTag;
  } tag_info = {};
  IO_STATUS_BLOCK iosb = {};
  NTSTATUS st = ZwQueryInformationFile(file_handle, &iosb, &tag_info,
                                       sizeof(tag_info), 35);
  if (!NT_SUCCESS(st)) {
    return st;
  }

  *is_partial = RtlIsPartialPlaceholder(tag_info.FileAttributes);
  return STATUS_SUCCESS;
}

CHAR NTAPI RtlQueryProcessPlaceholderCompatibilityMode(void)
{
  PEPROCESS proc = PsCurrentProcess();

  if (!proc || !proc->Peb) {
    return (CHAR)-3;
  }
  return proc->Peb->PlaceholderCompatibilityMode;
}

CHAR NTAPI RtlSetProcessPlaceholderCompatibilityMode(CHAR mode)
{
  if ((UCHAR)mode > 3u) {
    return (CHAR)-1;
  }

  PEPROCESS proc = PsCurrentProcess();
  if (!proc || !proc->Peb) {
    return (CHAR)-3;
  }

  CHAR prev = proc->Peb->PlaceholderCompatibilityMode;
  proc->Peb->PlaceholderCompatibilityMode = mode;
  return prev;
}

CHAR NTAPI RtlQueryThreadPlaceholderCompatibilityMode(void)
{
  PKTHREAD thr = KiCurrentThread();

  if (!thr || (thr->MiscFlags & 0x400u) || thr->ApcStateIndex == 1 ||
      !thr->Teb) {
    return (CHAR)-2;
  }
  return thr->Teb->PlaceholderCompatibilityMode;
}

CHAR NTAPI RtlSetThreadPlaceholderCompatibilityMode(CHAR mode)
{
  if ((UCHAR)mode > 3u) {
    return (CHAR)-1;
  }

  PKTHREAD thr = KiCurrentThread();
  if (!thr || (thr->MiscFlags & 0x400u) || thr->ApcStateIndex == 1 ||
      !thr->Teb) {
    return (CHAR)-2;
  }

  CHAR prev = thr->Teb->PlaceholderCompatibilityMode;
  thr->Teb->PlaceholderCompatibilityMode = mode;
  return prev;
}
