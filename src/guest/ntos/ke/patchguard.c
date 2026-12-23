#include "../ntos.h"
#include "../se/se.h"
#include <crypto/crypto.h>

#define PG_BUGCHECK_CODE 0x00000109u
#define PG_SUBTYPE_GENERIC 0x00u
#define PG_SUBTYPE_CODE_OR_PDATA 0x01u
#define PG_SUBTYPE_IDT 0x02u
#define PG_SUBTYPE_GDT 0x03u
#define PG_SUBTYPE_MSR 0x07u
#define PG_SUBTYPE_OBJECT_TYPE 0x08u
#define PG_SUBTYPE_SSDT 0x0Au
#define PG_SUBTYPE_MODULE_LIST 0x0Fu
#define PG_SUBTYPE_CONTEXT 0x10u
#define PG_SUBTYPE_HAL_DISPATCH 0x11u
#define PG_SUBTYPE_CI_STATE 0x14u
#define PG_SUBTYPE_CONTROL_REG 0x15u
#define PG_SUBTYPE_DEBUGGER 0x1Cu

#define PG_CONTEXT_COUNT 3u
#define PG_MAX_SECTIONS 48u
#define PG_MAX_DRIVERS 16u
#define PG_MAX_OBJECT_TYPES 8u
#define PG_MAX_CPUS MAXIMUM_PROCESSORS

#define PG_MIN_INTERVAL_SEC 15ull
#define PG_MAX_INTERVAL_SEC 45ull

#ifdef __x86_64__
#define PG_MSR_SYSENTER_CS 0x174u
#define PG_MSR_SYSENTER_ESP 0x175u
#define PG_MSR_SYSENTER_EIP 0x176u
#define PG_CR0_REQUIRED 0x80010001ull
#define PG_CR4_BASE_REQUIRED 0x000000A0ull
#define PG_CR4_SMEP_BIT (1ull << 20)
#define PG_EFER_REQUIRED 0x00000D01ull
#endif

typedef void(NTAPI *PG_WORKER_ROUTINE)(PVOID parameter);

typedef struct _PG_WORK_ITEM {
  LIST_ENTRY List;
  PG_WORKER_ROUTINE WorkerRoutine;
  PVOID Parameter;
} PG_WORK_ITEM;

extern void NTAPI ExQueueWorkItem(PVOID item, ULONG type);
extern void NTAPI KeSetTargetProcessorDpc(PRKDPC dpc, CCHAR number);

extern BOOLEAN KdDebuggerEnabled;
extern BOOLEAN KdDebuggerNotPresent;
extern BOOLEAN KdpDataBlockEncoded;

extern POBJECT_TYPE CmKeyObjectType;
extern POBJECT_TYPE PsProcessTypeObject;
extern POBJECT_TYPE PsThreadTypeObject;
extern POBJECT_TYPE IoDriverObjectType;
extern POBJECT_TYPE IoDeviceObjectType;
extern POBJECT_TYPE IoFileObjectTypeObject;

typedef struct _PG_HAL_DISPATCH {
  ULONG Version;
  PVOID Routines[22];
} PG_HAL_DISPATCH;

typedef struct _PG_HAL_PRIVATE_DISPATCH {
  ULONG Version;
  PVOID Routines[162];
} PG_HAL_PRIVATE_DISPATCH;

extern PG_HAL_DISPATCH HalDispatchTable;
extern PG_HAL_PRIVATE_DISPATCH HalPrivateDispatchTable;

#ifdef __x86_64__
typedef struct _PG_SERVICE_ENTRY {
  PLONG Base;
  PVOID Count;
  ULONG64 Limit;
  PUCHAR Number;
} PG_SERVICE_ENTRY;
MIME_STATIC_ASSERT(sizeof(PG_SERVICE_ENTRY) == 32, "PG_SERVICE_ENTRY");

extern PG_SERVICE_ENTRY KeServiceDescriptorTable[2];
extern PG_SERVICE_ENTRY KeServiceDescriptorTableShadow[2];
extern PG_SERVICE_ENTRY KeServiceDescriptorTableFilter[2];
#endif

typedef struct _PG_REGION {
  ULONG64 Base;
  ULONG Size;
  ULONG MappedBytes;
  UCHAR Hash[32];
  UCHAR Subtype;
  UCHAR Reserved[3];
} PG_REGION;

typedef struct _PG_DRIVER_RECORD {
  PVOID Base;
  ULONG SizeOfImage;
  ULONG CheckSum;
  ULONG TimeDateStamp;
  USHORT SignatureInfo;
  USHORT Reserved;
  UCHAR CodeHash[32];
  ULONG MappedBytes;
} PG_DRIVER_RECORD;

typedef struct _PG_OBJECT_TYPE_RECORD {
  POBJECT_TYPE Type;
  UCHAR InitHash[32];
} PG_OBJECT_TYPE_RECORD;

typedef struct _PG_CPU_BASELINE {
  ULONG64 IdtBase;
  USHORT IdtLimit;
  USHORT GdtLimit;
  ULONG64 GdtBase;
  UCHAR GdtHash[32];
} PG_CPU_BASELINE;

typedef struct _PG_PAYLOAD {
  ULONG64 Magic;
  ULONG Version;
  ULONG CpuCount;

  PVOID KernelBase;
  ULONG KernelSize;
  ULONG KernelTimeDateStamp;
  ULONG KernelCheckSum;
  USHORT KernelSignatureInfo;
  UCHAR KernelSigned;
  UCHAR HvciEnabled;

  PG_REGION KernelHeaders;
  ULONG SectionCount;
  PG_REGION Sections[PG_MAX_SECTIONS];

  ULONG DriverCount;
  PG_DRIVER_RECORD Drivers[PG_MAX_DRIVERS];

  ULONG ObjectTypeCount;
  PG_OBJECT_TYPE_RECORD ObjectTypes[PG_MAX_OBJECT_TYPES];

  UCHAR HalDispatchHash[32];
  UCHAR HalPrivateDispatchHash[32];
  PVOID GenuineHalDispatch;
  PVOID GenuineHalPrivateDispatch;
  UCHAR GenuineHalDispatchHash[32];
  UCHAR GenuineHalPrivateDispatchHash[32];
  UCHAR CiCallbacksHash[32];
  ULONG CiCallbacksSize;

#ifdef __x86_64__
  UCHAR IdtHash[32];
  PG_CPU_BASELINE Cpus[PG_MAX_CPUS];

  ULONG64 MsrLstar;
  ULONG64 MsrCstar;
  ULONG64 MsrStar;
  ULONG64 MsrFmask;
  ULONG64 MsrSysenterCs;
  ULONG64 MsrSysenterEsp;
  ULONG64 MsrSysenterEip;
  ULONG64 Cr4Required;

  UCHAR SsdtDescHash[32];
  UCHAR SsdtNtHash[32];
  UCHAR SsdtWin32kHash[32];
  ULONG SsdtWin32kPresent;
#endif

  UCHAR SelfHash[32];
} PG_PAYLOAD;

typedef struct _PG_ENVELOPE {
  KTIMER Timer;
  KDPC Dpc;
  PG_WORK_ITEM Work;
  ULONG64 Key;
  ULONG Index;
  ULONG NextCpu;
  volatile LONG Busy;
  volatile LONG Armed;
  UCHAR Encrypted[sizeof(PG_PAYLOAD)];
} PG_ENVELOPE;

static PG_ENVELOPE *g_contexts[PG_CONTEXT_COUNT];
static volatile LONG g_initialized;

static void pg_zero_secure(void *ptr, SIZE_T size)
{
  volatile UCHAR *p = (volatile UCHAR *)ptr;
  while (size--)
    *p++ = 0;
}

static ULONG64 pg_mix64(ULONG64 z)
{
  z += 0x9E3779B97F4A7C15ull;
  z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
  z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
  return z ^ (z >> 31);
}

static ULONG64 pg_derive_seed(ULONG64 key)
{
  return pg_mix64(key ^ KiWaitNever ^ __builtin_bswap64(KiWaitAlways));
}

static void pg_crypt(const void *src, void *dst, SIZE_T size, ULONG64 key)
{
  const UCHAR *in = (const UCHAR *)src;
  UCHAR *out = (UCHAR *)dst;
  ULONG64 state = pg_derive_seed(key);
  SIZE_T i = 0;
  while (i < size) {
    state = pg_mix64(state);
    SIZE_T chunk = size - i < 8 ? size - i : 8;
    for (SIZE_T b = 0; b < chunk; b++) {
      out[i + b] = (UCHAR)(in[i + b] ^ (UCHAR)(state >> (b * 8)));
    }
    i += chunk;
  }
}

static void pg_bugcheck(ULONG_PTR target, ULONG_PTR expected, ULONG_PTR actual,
                        ULONG subtype)
{
  KiLogPrintf("PatchGuard CRITICAL_STRUCTURE_CORRUPTION subtype=0x%x "
              "target=%p expected=0x%llx actual=0x%llx",
              subtype, (PVOID)target, (ULONG64)expected, (ULONG64)actual);
  KeBugCheckEx(PG_BUGCHECK_CODE, target, expected, actual, subtype);
}

static ULONG64 pg_hash_prefix(const UCHAR hash[32])
{
  ULONG64 v = 0;
  memcpy(&v, hash, sizeof(v));
  return v;
}

static BOOLEAN pg_page_mapped(ULONG_PTR va)
{
#ifdef __x86_64__
  return MmIsAddressMappedNoFault((PVOID)va);
#else
  return (MiReadPte(MiKernelRoot(), va) & MM_PTE_VALID) != 0;
#endif
}

static ULONG pg_hash_mapped_range(ULONG_PTR base, ULONG size, UCHAR out[32])
{
  MimeHashCtx ctx;
  mime_sha256.init(&ctx);
  ULONG hashed = 0;
  ULONG off = 0;
  while (off < size) {
    ULONG_PTR va = base + off;
    ULONG page_rem = PAGE_SIZE - (ULONG)(va & (PAGE_SIZE - 1));
    ULONG n = size - off < page_rem ? size - off : page_rem;
    if (pg_page_mapped(va)) {
      mime_sha256.update(&ctx, (const void *)va, n);
      hashed += n;
    }
    off += n;
  }
  mime_sha256.final(&ctx, out);
  return hashed;
}

static BOOLEAN pg_is_padding_section(const UCHAR name[8])
{
  return name[0] == 'P' && name[1] == 'a' && name[2] == 'd' &&
         name[3] >= '0' && name[3] <= '9';
}

static BOOLEAN pg_is_protected_kernel_section(const IMAGE_SECTION_HEADER *sec)
{
  ULONG ch = sec->Characteristics;
  if (ch & IMAGE_SCN_MEM_DISCARDABLE)
    return FALSE;
  if (pg_is_padding_section(sec->Name))
    return FALSE;
  if (memcmp(sec->Name, "CFGRO\0\0\0", 8) == 0)
    return TRUE;
  if ((ch & IMAGE_SCN_MEM_EXECUTE) && !(ch & IMAGE_SCN_MEM_WRITE))
    return TRUE;
  if (!(ch & IMAGE_SCN_MEM_WRITE))
    return TRUE;
  return FALSE;
}

static BOOLEAN pg_hash_driver_code(PVOID base, ULONG image_size, UCHAR out[32],
                                   PULONG mapped_out)
{
  if (!base || image_size < PAGE_SIZE || !pg_page_mapped((ULONG_PTR)base))
    return FALSE;
  const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)base;
  if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    return FALSE;
  ULONG lfanew = (ULONG)dos->e_lfanew;
  if (lfanew + sizeof(IMAGE_NT_HEADERS64) > image_size)
    return FALSE;
  const IMAGE_NT_HEADERS64 *nt =
    (const IMAGE_NT_HEADERS64 *)((const UCHAR *)base + lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE)
    return FALSE;

  MimeHashCtx ctx;
  mime_sha256.init(&ctx);
  ULONG total = 0;

  ULONG hdr_size = nt->OptionalHeader.SizeOfHeaders;
  if (hdr_size > image_size)
    hdr_size = image_size;
  if (hdr_size) {
    UCHAR h[32];
    total += pg_hash_mapped_range((ULONG_PTR)base, hdr_size, h);
    mime_sha256.update(&ctx, h, sizeof(h));
  }

  const IMAGE_SECTION_HEADER *secs = IMAGE_FIRST_SECTION(nt);
  USHORT nsec = nt->FileHeader.NumberOfSections;
  for (USHORT i = 0; i < nsec; i++) {
    ULONG ch = secs[i].Characteristics;
    if (ch & IMAGE_SCN_MEM_DISCARDABLE)
      continue;
    if (pg_is_padding_section(secs[i].Name))
      continue;
    if (ch & IMAGE_SCN_MEM_WRITE)
      continue;
    ULONG vsize = secs[i].Misc.VirtualSize ? secs[i].Misc.VirtualSize
                                           : secs[i].SizeOfRawData;
    if (!vsize || (ULONG64)secs[i].VirtualAddress + vsize > image_size)
      continue;
    UCHAR sh[32];
    total += pg_hash_mapped_range((ULONG_PTR)base + secs[i].VirtualAddress,
                                  vsize, sh);
    mime_sha256.update(&ctx, sh, sizeof(sh));
  }
  mime_sha256.final(&ctx, out);
  *mapped_out = total;
  return total != 0;
}

#ifdef __x86_64__
typedef struct __attribute__((packed)) _PG_DESC_PTR {
  USHORT Limit;
  ULONG64 Base;
} PG_DESC_PTR;

static ULONG64 pg_read_cr0(void)
{
  ULONG64 v;
  __asm__ volatile("movq %%cr0, %0" : "=r"(v));
  return v;
}

static ULONG64 pg_read_cr4(void)
{
  ULONG64 v;
  __asm__ volatile("movq %%cr4, %0" : "=r"(v));
  return v;
}

static void pg_hash_gdt(const ULONG64 *gdt, UCHAR out[32])
{
  MimeHashCtx ctx;
  mime_sha256.init(&ctx);
  for (ULONG i = 0; i < 11; i++) {
    /* Slot KGDT64_R3_CMTEB changes base on WOW64 thread switches. */
    if (i == KGDT64_R3_CMTEB / 8)
      continue;
    ULONG64 val = gdt[i];
    mime_sha256.update(&ctx, &val, sizeof(val));
  }
  mime_sha256.final(&ctx, out);
}

static void pg_hash_ssdt_descriptors(UCHAR out[32])
{
  MimeHashCtx ctx;
  mime_sha256.init(&ctx);
  mime_sha256.update(&ctx, KeServiceDescriptorTable,
                     sizeof(KeServiceDescriptorTable));
  mime_sha256.update(&ctx, KeServiceDescriptorTableShadow,
                     sizeof(KeServiceDescriptorTableShadow));
  mime_sha256.update(&ctx, KeServiceDescriptorTableFilter,
                     sizeof(KeServiceDescriptorTableFilter));
  mime_sha256.final(&ctx, out);
}

static void pg_hash_service_table(const PG_SERVICE_ENTRY *entry, UCHAR out[32])
{
  MimeHashCtx ctx;
  mime_sha256.init(&ctx);
  if (entry->Base && entry->Limit) {
    mime_sha256.update(&ctx, entry->Base, (SIZE_T)(entry->Limit * sizeof(LONG)));
  }
  if (entry->Number && entry->Limit) {
    mime_sha256.update(&ctx, entry->Number, (SIZE_T)entry->Limit);
  }
  mime_sha256.final(&ctx, out);
}
#endif

static void pg_seal_payload(PG_ENVELOPE *env, PG_PAYLOAD *plain)
{
  mime_hash(&mime_sha256, plain, offsetof(PG_PAYLOAD, SelfHash),
            plain->SelfHash);
  ULONG64 key = MiRandom() ^ KeQueryInterruptTime() ^
                ((ULONG64)(env->Index + 1) * 0xD6E8FEB86659FD93ull);
  if (!key)
    key = 0xA5A55A5AF0F00F0Full ^ (ULONG64)(env->Index + 1);
  env->Key = key;
  pg_crypt(plain, env->Encrypted, sizeof(*plain), key);
}

static void pg_unseal_payload(const PG_ENVELOPE *env, PG_PAYLOAD *plain)
{
  pg_crypt(env->Encrypted, plain, sizeof(*plain), env->Key);
  UCHAR expected[32];
  mime_hash(&mime_sha256, plain, offsetof(PG_PAYLOAD, SelfHash), expected);
  if (plain->Magic != 0x50474B5050323633ull ||
      memcmp(expected, plain->SelfHash, 32) != 0) {
    pg_bugcheck((ULONG_PTR)env, pg_hash_prefix(plain->SelfHash),
                pg_hash_prefix(expected), PG_SUBTYPE_CONTEXT);
  }
}

static void pg_hash_hal_private_dispatch(const PG_HAL_PRIVATE_DISPATCH *tbl,
                                         UCHAR out[32])
{
  MIME_STATIC_ASSERT(
    offsetof(PG_HAL_PRIVATE_DISPATCH, Routines[72]) == 0x248,
    "HalCollectPmcCounters offset");
  MIME_STATIC_ASSERT(
    offsetof(PG_HAL_PRIVATE_DISPATCH, Routines[127]) == 0x400,
    "HalClearLastBranchRecordStack offset");
  MimeHashCtx ctx;
  mime_sha256.init(&ctx);
  mime_sha256.update(&ctx, &tbl->Version, sizeof(tbl->Version));
  for (ULONG i = 0; i < RTL_NUMBER_OF(tbl->Routines); i++) {
    if (i == 72u || i == 127u)
      continue;
    PVOID fn = tbl->Routines[i];
    mime_sha256.update(&ctx, &fn, sizeof(fn));
  }
  mime_sha256.final(&ctx, out);
}

static void pg_verify_fast(const PG_PAYLOAD *p)
{
  if (KdDebuggerEnabled || !KdDebuggerNotPresent || !KdpDataBlockEncoded) {
    ULONG64 state = ((ULONG64)(KdDebuggerEnabled ? 1 : 0)) |
                    ((ULONG64)(KdDebuggerNotPresent ? 2 : 0)) |
                    ((ULONG64)(KdpDataBlockEncoded ? 4 : 0));
    pg_bugcheck((ULONG_PTR)&KdDebuggerEnabled, 6ull, state,
                PG_SUBTYPE_DEBUGGER);
  }

  UCHAR hash[32];
  mime_hash(&mime_sha256, &HalDispatchTable, sizeof(HalDispatchTable), hash);
  if (memcmp(hash, p->HalDispatchHash, 32) != 0) {
    pg_bugcheck((ULONG_PTR)&HalDispatchTable,
                pg_hash_prefix(p->HalDispatchHash), pg_hash_prefix(hash),
                PG_SUBTYPE_HAL_DISPATCH);
  }

  pg_hash_hal_private_dispatch(&HalPrivateDispatchTable, hash);
  if (memcmp(hash, p->HalPrivateDispatchHash, 32) != 0) {
    pg_bugcheck((ULONG_PTR)&HalPrivateDispatchTable,
                pg_hash_prefix(p->HalPrivateDispatchHash),
                pg_hash_prefix(hash), PG_SUBTYPE_HAL_DISPATCH);
  }

  if (p->GenuineHalDispatch) {
    ULONG_PTR va = (ULONG_PTR)p->GenuineHalDispatch;
    if (!pg_page_mapped(va) ||
        !pg_page_mapped(va + sizeof(PG_HAL_DISPATCH) - 1u)) {
      pg_bugcheck(va, 1, 0, PG_SUBTYPE_HAL_DISPATCH);
    }
    mime_hash(&mime_sha256, p->GenuineHalDispatch, sizeof(PG_HAL_DISPATCH),
              hash);
    if (memcmp(hash, p->GenuineHalDispatchHash, 32) != 0) {
      pg_bugcheck(va, pg_hash_prefix(p->GenuineHalDispatchHash),
                  pg_hash_prefix(hash), PG_SUBTYPE_HAL_DISPATCH);
    }
  }

  if (p->GenuineHalPrivateDispatch) {
    ULONG_PTR va = (ULONG_PTR)p->GenuineHalPrivateDispatch;
    if (!pg_page_mapped(va) ||
        !pg_page_mapped(va + sizeof(PG_HAL_PRIVATE_DISPATCH) - 1u)) {
      pg_bugcheck(va, 1, 0, PG_SUBTYPE_HAL_DISPATCH);
    }
    pg_hash_hal_private_dispatch(
      (const PG_HAL_PRIVATE_DISPATCH *)p->GenuineHalPrivateDispatch, hash);
    if (memcmp(hash, p->GenuineHalPrivateDispatchHash, 32) != 0) {
      pg_bugcheck(va, pg_hash_prefix(p->GenuineHalPrivateDispatchHash),
                  pg_hash_prefix(hash), PG_SUBTYPE_HAL_DISPATCH);
    }
  }

  ULONG ci_size = 0;
  const ULONG64 *ci = SeGetCiCallbacks(&ci_size);
  if (ci_size != p->CiCallbacksSize) {
    pg_bugcheck((ULONG_PTR)ci, p->CiCallbacksSize, ci_size,
                PG_SUBTYPE_CI_STATE);
  }
  if (ci && ci_size) {
    mime_hash(&mime_sha256, ci, ci_size, hash);
    if (memcmp(hash, p->CiCallbacksHash, 32) != 0) {
      pg_bugcheck((ULONG_PTR)ci, pg_hash_prefix(p->CiCallbacksHash),
                  pg_hash_prefix(hash), PG_SUBTYPE_CI_STATE);
    }
  }
  if ((VslIsHvciEnabled() ? 1u : 0u) != p->HvciEnabled) {
    pg_bugcheck((ULONG_PTR)HalBootInfo, p->HvciEnabled,
                VslIsHvciEnabled() ? 1u : 0u, PG_SUBTYPE_CI_STATE);
  }

#ifdef __x86_64__
  ULONG cpu = KeGetCurrentProcessorNumber();
  if (cpu < p->CpuCount) {
    PG_DESC_PTR idtr = {}, gdtr = {};
    BOOLEAN shown = KiShowGenuineIdt(TRUE);
    __asm__ volatile("sidt %0" : "=m"(idtr));
    KiShowGenuineIdt(shown);
    __asm__ volatile("sgdt %0" : "=m"(gdtr));
    const PG_CPU_BASELINE *cb = &p->Cpus[cpu];
    if (idtr.Base != cb->IdtBase || idtr.Limit != cb->IdtLimit) {
      pg_bugcheck((ULONG_PTR)idtr.Base, cb->IdtBase, idtr.Base,
                  PG_SUBTYPE_IDT);
    }
    mime_hash(&mime_sha256, (const void *)idtr.Base, (SIZE_T)idtr.Limit + 1,
              hash);
    if (memcmp(hash, p->IdtHash, 32) != 0) {
      pg_bugcheck((ULONG_PTR)idtr.Base, pg_hash_prefix(p->IdtHash),
                  pg_hash_prefix(hash), PG_SUBTYPE_IDT);
    }

    if (gdtr.Base != cb->GdtBase || gdtr.Limit != cb->GdtLimit) {
      pg_bugcheck((ULONG_PTR)gdtr.Base, cb->GdtBase, gdtr.Base,
                  PG_SUBTYPE_GDT);
    }
    pg_hash_gdt((const ULONG64 *)gdtr.Base, hash);
    if (memcmp(hash, cb->GdtHash, 32) != 0) {
      pg_bugcheck((ULONG_PTR)gdtr.Base, pg_hash_prefix(cb->GdtHash),
                  pg_hash_prefix(hash), PG_SUBTYPE_GDT);
    }
  }

  struct {
    ULONG Msr;
    ULONG64 Expected;
  } msrs[] = {
    {MSR_LSTAR, p->MsrLstar},
    {MSR_CSTAR, p->MsrCstar},
    {MSR_STAR, p->MsrStar},
    {MSR_FMASK, p->MsrFmask},
    {PG_MSR_SYSENTER_CS, p->MsrSysenterCs},
    {PG_MSR_SYSENTER_ESP, p->MsrSysenterEsp},
    {PG_MSR_SYSENTER_EIP, p->MsrSysenterEip},
  };
  for (ULONG i = 0; i < RTL_NUMBER_OF(msrs); i++) {
    ULONG64 cur = KiReadMsr(msrs[i].Msr);
    if (cur != msrs[i].Expected) {
      pg_bugcheck((ULONG_PTR)msrs[i].Msr, msrs[i].Expected, cur,
                  PG_SUBTYPE_MSR);
    }
  }
  ULONG64 efer = KiReadMsr(MSR_EFER);
  if ((efer & PG_EFER_REQUIRED) != PG_EFER_REQUIRED) {
    pg_bugcheck((ULONG_PTR)MSR_EFER, PG_EFER_REQUIRED, efer, PG_SUBTYPE_MSR);
  }

  ULONG64 cr0 = pg_read_cr0();
  if ((cr0 & PG_CR0_REQUIRED) != PG_CR0_REQUIRED) {
    pg_bugcheck(0, PG_CR0_REQUIRED, cr0, PG_SUBTYPE_CONTROL_REG);
  }
  ULONG64 cr4 = pg_read_cr4();
  if ((cr4 & p->Cr4Required) != p->Cr4Required) {
    pg_bugcheck(4, p->Cr4Required, cr4, PG_SUBTYPE_CONTROL_REG);
  }

  pg_hash_ssdt_descriptors(hash);
  if (memcmp(hash, p->SsdtDescHash, 32) != 0) {
    pg_bugcheck((ULONG_PTR)KeServiceDescriptorTable,
                pg_hash_prefix(p->SsdtDescHash), pg_hash_prefix(hash),
                PG_SUBTYPE_SSDT);
  }
#endif
}

static void pg_verify_full(const PG_PAYLOAD *p)
{
  UCHAR hash[32];

  ULONG mapped = pg_hash_mapped_range((ULONG_PTR)p->KernelHeaders.Base,
                                      p->KernelHeaders.Size, hash);
  if (mapped != p->KernelHeaders.MappedBytes ||
      memcmp(hash, p->KernelHeaders.Hash, 32) != 0) {
    pg_bugcheck((ULONG_PTR)p->KernelHeaders.Base,
                pg_hash_prefix(p->KernelHeaders.Hash), pg_hash_prefix(hash),
                p->KernelHeaders.Subtype);
  }

  for (ULONG i = 0; i < p->SectionCount; i++) {
    const PG_REGION *r = &p->Sections[i];
    mapped = pg_hash_mapped_range((ULONG_PTR)r->Base, r->Size, hash);
    if (mapped != r->MappedBytes || memcmp(hash, r->Hash, 32) != 0) {
      pg_bugcheck((ULONG_PTR)r->Base, pg_hash_prefix(r->Hash),
                  pg_hash_prefix(hash), r->Subtype);
    }
  }

#ifdef __x86_64__
  pg_hash_service_table(&KeServiceDescriptorTable[0], hash);
  if (memcmp(hash, p->SsdtNtHash, 32) != 0) {
    pg_bugcheck((ULONG_PTR)KeServiceDescriptorTable[0].Base,
                pg_hash_prefix(p->SsdtNtHash), pg_hash_prefix(hash),
                PG_SUBTYPE_SSDT);
  }
  if (p->SsdtWin32kPresent) {
    pg_hash_service_table(&KeServiceDescriptorTableShadow[1], hash);
    if (memcmp(hash, p->SsdtWin32kHash, 32) != 0) {
      pg_bugcheck((ULONG_PTR)KeServiceDescriptorTableShadow[1].Base,
                  pg_hash_prefix(p->SsdtWin32kHash), pg_hash_prefix(hash),
                  PG_SUBTYPE_SSDT);
    }
  }
#endif

  for (ULONG i = 0; i < p->ObjectTypeCount; i++) {
    POBJECT_TYPE t = p->ObjectTypes[i].Type;
    if (!t || !pg_page_mapped((ULONG_PTR)t)) {
      pg_bugcheck((ULONG_PTR)t, 1, 0, PG_SUBTYPE_OBJECT_TYPE);
    }
    mime_hash(&mime_sha256, &t->Init, sizeof(t->Init), hash);
    if (memcmp(hash, p->ObjectTypes[i].InitHash, 32) != 0) {
      pg_bugcheck((ULONG_PTR)&t->Init,
                  pg_hash_prefix(p->ObjectTypes[i].InitHash),
                  pg_hash_prefix(hash), PG_SUBTYPE_OBJECT_TYPE);
    }
  }

  PKLDR_DATA_TABLE_ENTRY km = MiKernelModule();
  if (!km || km->DllBase != p->KernelBase || km->SizeOfImage != p->KernelSize ||
      km->TimeDateStamp != p->KernelTimeDateStamp ||
      km->CheckSum != p->KernelCheckSum ||
      km->SignatureInfo != p->KernelSignatureInfo) {
    pg_bugcheck((ULONG_PTR)km, (ULONG_PTR)p->KernelBase,
                km ? (ULONG_PTR)km->DllBase : 0, PG_SUBTYPE_MODULE_LIST);
  }

  BOOLEAN found_kernel = FALSE;
  PLIST_ENTRY head = MiLoadedModuleList();
  MiLockLoadedModules();
  ULONG steps = 0;
  for (PLIST_ENTRY l = head->Flink; l != head;
       l = l->Flink) {
    if (!l || !l->Flink || !l->Blink || l->Flink->Blink != l ||
        l->Blink->Flink != l || ++steps > 4096) {
      MiUnlockLoadedModules();
      pg_bugcheck((ULONG_PTR)l, 0, steps, PG_SUBTYPE_MODULE_LIST);
    }
    PKLDR_DATA_TABLE_ENTRY m =
      CONTAINING_RECORD(l, KLDR_DATA_TABLE_ENTRY, InLoadOrderLinks);
    if (m == km)
      found_kernel = TRUE;
  }
  MiUnlockLoadedModules();
  if (!found_kernel) {
    pg_bugcheck((ULONG_PTR)head, (ULONG_PTR)km, 0,
                PG_SUBTYPE_MODULE_LIST);
  }

  for (ULONG i = 0; i < p->DriverCount; i++) {
    const PG_DRIVER_RECORD *d = &p->Drivers[i];
    ULONG drv_mapped = 0;
    if (!pg_hash_driver_code(d->Base, d->SizeOfImage, hash, &drv_mapped) ||
        drv_mapped != d->MappedBytes ||
        memcmp(hash, d->CodeHash, 32) != 0) {
      pg_bugcheck((ULONG_PTR)d->Base, pg_hash_prefix(d->CodeHash),
                  pg_hash_prefix(hash), PG_SUBTYPE_CODE_OR_PDATA);
    }
  }

  for (ULONG i = 0; i < PG_CONTEXT_COUNT; i++) {
    PG_ENVELOPE *env = g_contexts[i];
    if (!env || !pg_page_mapped((ULONG_PTR)env)) {
      pg_bugcheck((ULONG_PTR)&g_contexts[i], i, 0, PG_SUBTYPE_CONTEXT);
    }
    ULONG64 ds = KiAcquireDispatcherLock();
    BOOLEAN bad = FALSE;
    ULONG_PTR got_dpc = 0;
    if (__atomic_load_n(&env->Armed, __ATOMIC_ACQUIRE) &&
        !__atomic_load_n(&env->Busy, __ATOMIC_ACQUIRE) &&
        !env->Dpc.Inserted) {
      if (!env->Timer.TimerListEntry.Flink ||
          !(env->Timer.Header.Reserved1 & 0x40u) ||
          KiDecodeTimerDpc(&env->Timer, env->Timer.Dpc) != &env->Dpc) {
        bad = TRUE;
        got_dpc = (ULONG_PTR)env->Timer.Dpc;
      }
    }
    KiReleaseDispatcherLock(ds);
    if (bad) {
      pg_bugcheck((ULONG_PTR)&env->Timer, (ULONG_PTR)&env->Dpc, got_dpc,
                  PG_SUBTYPE_CONTEXT);
    }
  }
}

static PVOID pg_make_noncanonical_context(PG_ENVELOPE *env)
{
  ULONG64 salt = MiRandom() ^ HalReadCounter() ^
                 ((ULONG64)(env->Index + 1u) << 52);
  ULONG64 v = (salt & 0xFFFF000000000000ull) |
              (((ULONG64)(ULONG_PTR)env ^ salt) & 0x0000FFFFFFFFFFFFull);
  ULONG64 top17 = v >> 47;
  if (top17 == 0 || top17 == 0x1FFFFull)
    v ^= 0x5A00000000000000ull;
  return (PVOID)(ULONG_PTR)v;
}

static void pg_arm_timer(PG_ENVELOPE *env)
{
  ULONG span = (ULONG)(PG_MAX_INTERVAL_SEC - PG_MIN_INTERVAL_SEC + 1);
  ULONG64 sec = PG_MIN_INTERVAL_SEC + (MiRandom() % span);
  ULONG64 jitter_ms = MiRandom() % 1000ull;
  LARGE_INTEGER due;
  due.QuadPart = -((LONGLONG)sec * 10000000ll + (LONGLONG)jitter_ms * 10000ll);
  ULONG cpus = KeNumberProcessors ? KeNumberProcessors : 1;
  ULONG target = env->NextCpu % cpus;
  env->NextCpu = (target + 1) % cpus;
  env->Dpc.DeferredContext = pg_make_noncanonical_context(env);
  KeSetTargetProcessorDpc(&env->Dpc, (CCHAR)target);
  __atomic_store_n(&env->Armed, 1, __ATOMIC_RELEASE);
  KeSetTimer(&env->Timer, due, &env->Dpc);
}

static void NTAPI pg_worker(PVOID parameter)
{
  PG_ENVELOPE *env = (PG_ENVELOPE *)parameter;
  PG_PAYLOAD *plain = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*plain),
                                      KI_TAG('K', 'p', 'W', 'k'));
  if (plain) {
    pg_unseal_payload(env, plain);
    pg_verify_full(plain);
    pg_seal_payload(env, plain);
    pg_zero_secure(plain, sizeof(*plain));
    ExFreePool(plain);
  }
  __atomic_store_n(&env->Busy, 0, __ATOMIC_RELEASE);
  pg_arm_timer(env);
}

static void NTAPI pg_dpc(PKDPC dpc, PVOID deferred_context, PVOID arg1,
                         PVOID arg2)
{
  (void)deferred_context;
  (void)arg1;
  (void)arg2;
  PG_ENVELOPE *env = nullptr;
  for (ULONG i = 0; i < PG_CONTEXT_COUNT; i++) {
    if (g_contexts[i] && dpc == &g_contexts[i]->Dpc) {
      env = g_contexts[i];
      break;
    }
  }
  if (!env)
    return;
  __atomic_store_n(&env->Armed, 0, __ATOMIC_RELEASE);
  if (__atomic_exchange_n(&env->Busy, 1, __ATOMIC_ACQ_REL) != 0)
    return;

  PG_PAYLOAD *plain = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*plain),
                                      KI_TAG('K', 'p', 'D', 'p'));
  if (plain) {
    pg_unseal_payload(env, plain);
    pg_verify_fast(plain);
    pg_seal_payload(env, plain);
    pg_zero_secure(plain, sizeof(*plain));
    ExFreePool(plain);
  }
  env->Work.WorkerRoutine = pg_worker;
  env->Work.Parameter = env;
  ExQueueWorkItem(&env->Work, 1);
}

static BOOLEAN pg_capture_baseline(PG_PAYLOAD *p)
{
  memset(p, 0, sizeof(*p));
  p->Magic = 0x50474B5050323633ull;
  p->Version = 1u;
  p->CpuCount = KeNumberProcessors ? KeNumberProcessors : 1u;
  if (p->CpuCount > PG_MAX_CPUS)
    p->CpuCount = PG_MAX_CPUS;

  PKLDR_DATA_TABLE_ENTRY km = MiKernelModule();
  PKLDR_DATA_TABLE_ENTRY bk = MiBackingKernelModule();
  if (!km || !km->DllBase || !km->SizeOfImage || !bk || !bk->DllBase ||
      !bk->SizeOfImage)
    return FALSE;
  p->KernelBase = km->DllBase;
  p->KernelSize = km->SizeOfImage;
  p->KernelTimeDateStamp = km->TimeDateStamp;
  p->KernelCheckSum = km->CheckSum;
  p->KernelSignatureInfo = km->SignatureInfo;
  p->KernelSigned = HalBootInfo->kernel_signed ? 1u : 0u;
  p->HvciEnabled = VslIsHvciEnabled() ? 1u : 0u;

  const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)bk->DllBase;
  if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    return FALSE;
  const IMAGE_NT_HEADERS64 *nt =
    (const IMAGE_NT_HEADERS64 *)((const UCHAR *)bk->DllBase + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE)
    return FALSE;

  ULONG hdr_size = nt->OptionalHeader.SizeOfHeaders;
  if (hdr_size > bk->SizeOfImage)
    hdr_size = bk->SizeOfImage;
  p->KernelHeaders.Base = (ULONG64)bk->DllBase;
  p->KernelHeaders.Size = hdr_size;
  p->KernelHeaders.Subtype = PG_SUBTYPE_GENERIC;
  p->KernelHeaders.MappedBytes =
    pg_hash_mapped_range((ULONG_PTR)bk->DllBase, hdr_size,
                         p->KernelHeaders.Hash);

  if (km != bk && p->SectionCount < PG_MAX_SECTIONS) {
    ULONG ghdr = PAGE_SIZE < km->SizeOfImage ? PAGE_SIZE : km->SizeOfImage;
    PG_REGION *r = &p->Sections[p->SectionCount];
    r->Base = (ULONG64)km->DllBase;
    r->Size = ghdr;
    r->Subtype = PG_SUBTYPE_GENERIC;
    r->MappedBytes = pg_hash_mapped_range((ULONG_PTR)r->Base, r->Size, r->Hash);
    if (r->MappedBytes)
      p->SectionCount++;
  }
#ifdef __x86_64__
  if (km != bk) {
    ULONG64 lstar_page = KiReadMsr(MSR_LSTAR) & ~(ULONG64)(PAGE_SIZE - 1u);
    ULONG64 kstart = (ULONG64)(ULONG_PTR)km->DllBase;
    ULONG64 kend = kstart + km->SizeOfImage;
    if (lstar_page >= kstart && lstar_page + PAGE_SIZE <= kend &&
        p->SectionCount < PG_MAX_SECTIONS &&
        pg_page_mapped((ULONG_PTR)lstar_page)) {
      PG_REGION *r = &p->Sections[p->SectionCount];
      r->Base = lstar_page;
      r->Size = PAGE_SIZE;
      r->Subtype = PG_SUBTYPE_CODE_OR_PDATA;
      r->MappedBytes =
        pg_hash_mapped_range((ULONG_PTR)r->Base, r->Size, r->Hash);
      if (r->MappedBytes)
        p->SectionCount++;
    }
  }
#endif

  const IMAGE_SECTION_HEADER *secs = IMAGE_FIRST_SECTION(nt);
  USHORT nsec = nt->FileHeader.NumberOfSections;
  for (USHORT i = 0; i < nsec && p->SectionCount < PG_MAX_SECTIONS; i++) {
    if (!pg_is_protected_kernel_section(&secs[i]))
      continue;
    ULONG vsize = secs[i].Misc.VirtualSize ? secs[i].Misc.VirtualSize
                                           : secs[i].SizeOfRawData;
    if (!vsize || (ULONG64)secs[i].VirtualAddress + vsize > bk->SizeOfImage)
      continue;
    PG_REGION *r = &p->Sections[p->SectionCount];
    r->Base = (ULONG64)((const UCHAR *)bk->DllBase + secs[i].VirtualAddress);
    r->Size = vsize;
    r->Subtype = PG_SUBTYPE_CODE_OR_PDATA;
    r->MappedBytes = pg_hash_mapped_range((ULONG_PTR)r->Base, r->Size, r->Hash);
    if (r->MappedBytes)
      p->SectionCount++;
  }

  static const char *const core_drivers[] = {
    "CI.DLL",        "WIN32K.SYS",  "FLTMGR.SYS",   "CNG.SYS",
    "WDFLDR.SYS",    "NETIO.SYS",   "SYMCRYPTK.DLL", "TM.SYS",
    "CLFS.SYS",      "CLIPSP.SYS",  "BOOTVID.DLL",  "KD.DLL",
    "PSHED.DLL",
  };
  for (ULONG i = 0;
       i < RTL_NUMBER_OF(core_drivers) && p->DriverCount < PG_MAX_DRIVERS;
       i++) {
    PKLDR_DATA_TABLE_ENTRY m = MiFindLoadedImage(core_drivers[i]);
    if (!m || m == km || m == bk || MiIsSystemImageRecord(m) || !m->DllBase ||
        !m->SizeOfImage)
      continue;
    PG_DRIVER_RECORD *d = &p->Drivers[p->DriverCount];
    d->Base = m->DllBase;
    d->SizeOfImage = m->SizeOfImage;
    d->CheckSum = m->CheckSum;
    d->TimeDateStamp = m->TimeDateStamp;
    d->SignatureInfo = m->SignatureInfo;
    if (pg_hash_driver_code(d->Base, d->SizeOfImage, d->CodeHash,
                            &d->MappedBytes)) {
      p->DriverCount++;
    }
  }

  POBJECT_TYPE types[] = {
    PsProcessTypeObject, PsThreadTypeObject, IoDriverObjectType,
    IoDeviceObjectType,  IoFileObjectTypeObject, ObTypeType,
    CmKeyObjectType,     SeTokenObjectType,
  };
  for (ULONG i = 0;
       i < RTL_NUMBER_OF(types) && p->ObjectTypeCount < PG_MAX_OBJECT_TYPES;
       i++) {
    if (!types[i])
      continue;
    PG_OBJECT_TYPE_RECORD *o = &p->ObjectTypes[p->ObjectTypeCount++];
    o->Type = types[i];
    mime_hash(&mime_sha256, &types[i]->Init, sizeof(types[i]->Init),
              o->InitHash);
  }

  mime_hash(&mime_sha256, &HalDispatchTable, sizeof(HalDispatchTable),
            p->HalDispatchHash);
  pg_hash_hal_private_dispatch(&HalPrivateDispatchTable,
                               p->HalPrivateDispatchHash);

  PVOID gen_hal = MiFindGenuineKernelExport("HalDispatchTable");
  if (gen_hal && gen_hal != &HalDispatchTable &&
      pg_page_mapped((ULONG_PTR)gen_hal) &&
      pg_page_mapped((ULONG_PTR)gen_hal + sizeof(PG_HAL_DISPATCH) - 1u)) {
    p->GenuineHalDispatch = gen_hal;
    mime_hash(&mime_sha256, gen_hal, sizeof(PG_HAL_DISPATCH),
              p->GenuineHalDispatchHash);
  }

  PVOID gen_priv = MiFindGenuineKernelExport("HalPrivateDispatchTable");
  if (gen_priv && gen_priv != &HalPrivateDispatchTable &&
      pg_page_mapped((ULONG_PTR)gen_priv) &&
      pg_page_mapped((ULONG_PTR)gen_priv +
                     sizeof(PG_HAL_PRIVATE_DISPATCH) - 1u)) {
    p->GenuineHalPrivateDispatch = gen_priv;
    pg_hash_hal_private_dispatch((const PG_HAL_PRIVATE_DISPATCH *)gen_priv,
                                 p->GenuineHalPrivateDispatchHash);
  }

  ULONG ci_size = 0;
  const ULONG64 *ci = SeGetCiCallbacks(&ci_size);
  p->CiCallbacksSize = ci_size;
  if (ci && ci_size)
    mime_hash(&mime_sha256, ci, ci_size, p->CiCallbacksHash);

#ifdef __x86_64__
  PG_DESC_PTR idtr = {};
  BOOLEAN shown = KiShowGenuineIdt(TRUE);
  __asm__ volatile("sidt %0" : "=m"(idtr));
  KiShowGenuineIdt(shown);
  mime_hash(&mime_sha256, (const void *)idtr.Base, (SIZE_T)idtr.Limit + 1,
            p->IdtHash);

  for (ULONG i = 0; i < p->CpuCount; i++) {
    PKPRCB prcb = KiProcessorBlock[i];
    if (!prcb)
      continue;
    PKPCR pcr = CONTAINING_RECORD(prcb, KPCR, Prcb);
    p->Cpus[i].IdtBase = (ULONG64)pcr->IdtBase;
    p->Cpus[i].IdtLimit = idtr.Limit;
    p->Cpus[i].GdtBase = (ULONG64)pcr->GdtBase;
    p->Cpus[i].GdtLimit = (USHORT)(11 * sizeof(ULONG64) - 1);
    if (pcr->GdtBase)
      pg_hash_gdt(pcr->GdtBase, p->Cpus[i].GdtHash);
  }

  p->MsrLstar = KiReadMsr(MSR_LSTAR);
  p->MsrCstar = KiReadMsr(MSR_CSTAR);
  p->MsrStar = KiReadMsr(MSR_STAR);
  p->MsrFmask = KiReadMsr(MSR_FMASK);
  p->MsrSysenterCs = KiReadMsr(PG_MSR_SYSENTER_CS);
  p->MsrSysenterEsp = KiReadMsr(PG_MSR_SYSENTER_ESP);
  p->MsrSysenterEip = KiReadMsr(PG_MSR_SYSENTER_EIP);
  ULONG64 cr4 = pg_read_cr4();
  p->Cr4Required = PG_CR4_BASE_REQUIRED | (cr4 & PG_CR4_SMEP_BIT);

  pg_hash_ssdt_descriptors(p->SsdtDescHash);
  pg_hash_service_table(&KeServiceDescriptorTable[0], p->SsdtNtHash);
  if (KeServiceDescriptorTableShadow[1].Base &&
      KeServiceDescriptorTableShadow[1].Limit) {
    p->SsdtWin32kPresent = 1;
    pg_hash_service_table(&KeServiceDescriptorTableShadow[1],
                          p->SsdtWin32kHash);
  }
#endif

  return TRUE;
}

static ULONG pg_random_tag(ULONG index)
{
  static const ULONG tags[PG_CONTEXT_COUNT] = {
    KI_TAG('M', 'm', 'S', 't'),
    KI_TAG('K', 'e', 'I', 'c'),
    KI_TAG('E', 'x', 'C', 'f'),
  };
  return tags[index % PG_CONTEXT_COUNT];
}

void KiInitializePatchGuard(void)
{
  if (__atomic_exchange_n(&g_initialized, 1, __ATOMIC_ACQ_REL) != 0)
    return;

  PG_PAYLOAD *base = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*base),
                                     KI_TAG('K', 'p', 'I', 'n'));
  if (!base)
    return;

  if (!pg_capture_baseline(base)) {
    pg_zero_secure(base, sizeof(*base));
    ExFreePool(base);
    return;
  }

  ULONG cpus = base->CpuCount;

  for (ULONG i = 0; i < PG_CONTEXT_COUNT; i++) {
    PG_ENVELOPE *env = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*env),
                                       pg_random_tag(i));
    if (!env)
      continue;
    memset(env, 0, sizeof(*env));
    env->Index = i;
    env->NextCpu = i % (cpus ? cpus : 1);
    KeInitializeTimer(&env->Timer);
    PKDEFERRED_ROUTINE routine =
      (PKDEFERRED_ROUTINE)MiBindPatchGuardDpcRoutine(i, (PVOID)pg_dpc);
    KeInitializeDpc(&env->Dpc, routine, pg_make_noncanonical_context(env));
    pg_seal_payload(env, base);
    g_contexts[i] = env;
  }

  pg_verify_fast(base);
  pg_verify_full(base);
  pg_zero_secure(base, sizeof(*base));
  ExFreePool(base);

  for (ULONG i = 0; i < PG_CONTEXT_COUNT; i++) {
    if (g_contexts[i])
      pg_arm_timer(g_contexts[i]);
  }
}
