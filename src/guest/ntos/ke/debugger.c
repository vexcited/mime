#include "../ntos.h"

/*
 * the kernel debugger of a windows booted without one, which pitches it: the variables say there is none, the
 * services that would change it are inactive and a prompt is a breakpoint for the caller's handlers.
 */
#define STATUS_DEBUGGER_INACTIVE ((NTSTATUS)0xC0000354L)
#define BREAKPOINT_PROMPT 2

BOOLEAN KdDebuggerEnabled = FALSE;
BOOLEAN KdDebuggerNotPresent = TRUE;
ULONG KdEnteredDebugger = FALSE;

NTSTATUS NTAPI KdChangeOption(ULONG option, ULONG in_length, PVOID in, ULONG out_length, PVOID out, PULONG needed)
{
    (void)option, (void)in_length, (void)in, (void)out_length, (void)out, (void)needed;
    return STATUS_DEBUGGER_INACTIVE;
}

NTSTATUS NTAPI KdDisableDebugger(void)
{
    return STATUS_DEBUGGER_INACTIVE;
}

NTSTATUS NTAPI KdEnableDebugger(void)
{
    return STATUS_DEBUGGER_INACTIVE;
}

BOOLEAN NTAPI KdRefreshDebuggerNotPresent(void)
{
    return TRUE;
}

BOOLEAN NTAPI KdPollBreakIn(void)
{
    return FALSE;
}

/* the debug service windows makes of it: the prompt in rcx and dx, the reply's buffer in r8 and r9w. */
ULONG NTAPI DbgPrompt(PCSTR prompt, PSTR response, ULONG length)
{
    ULONG result;
    ULONG64 prompt_length = strlen(prompt) & 0xFFFF;
    register PSTR reply __asm__("r8") = response;
    register ULONG64 reply_length __asm__("r9") = length & 0xFFFF;
    __asm__ volatile("int $0x2d\n\t"
                     "int3"
                     : "=a"(result)
                     : "a"(BREAKPOINT_PROMPT), "c"(prompt), "d"(prompt_length), "r"(reply), "r"(reply_length)
                     : "memory");
    return result;
}

/*
 * KDDEBUGGER_DATA64 as KdCopyDataBlock hands it out on windows 26300: the debugger's view of the kernel, the
 * structure offsets of that build, which mime's thread, process and processor regions follow, and the addresses of
 * the kernel's lists. what this kernel keeps in another shape than windows, the pfn database, the cid table and the
 * page table self map, is left out as a kernel without them would.
 */
#define KDBG_SIZE 0x3A0
#define KDBG_TAG 0x4742444B /* "KDBG" */

extern const PVOID MmHighestUserAddress;
extern const PVOID MmSystemRangeStart;
extern ULONG_PTR KiBugCheckData[5];
void NTAPI DbgBreakPointWithStatus(ULONG status);

#define MM_UNLOADED_DRIVERS_MAX 50

typedef struct _MM_UNLOADED_DRIVER {
    UNICODE_STRING Name;
    PVOID ModuleStart;
    PVOID ModuleEnd;
    ULONG64 UnloadTime;
} MM_UNLOADED_DRIVER, *PMM_UNLOADED_DRIVER;

static MM_UNLOADED_DRIVER g_unloaded_drivers[MM_UNLOADED_DRIVERS_MAX];
PMM_UNLOADED_DRIVER MmUnloadedDrivers = g_unloaded_drivers;
ULONG MmLastUnloadedDriver;

void MiRememberUnloadedDriver(PCUNICODE_STRING name, PVOID base, ULONG size)
{
    if (!MmUnloadedDrivers || !name || !name->Buffer || !name->Length)
        return;
    ULONG slot = MmLastUnloadedDriver < MM_UNLOADED_DRIVERS_MAX ? MmLastUnloadedDriver++
                                                                : (MmLastUnloadedDriver++ % MM_UNLOADED_DRIVERS_MAX);
    PMM_UNLOADED_DRIVER entry = &MmUnloadedDrivers[slot];
    if (entry->Name.Buffer)
        ExFreePool(entry->Name.Buffer);
    PWSTR copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, name->Length, KI_TAG('M', 'm', 'U', 'n'));
    if (!copy) {
        memset(entry, 0, sizeof(*entry));
        return;
    }
    memcpy(copy, name->Buffer, name->Length);
    entry->Name.Length = name->Length;
    entry->Name.MaximumLength = name->Length;
    entry->Name.Buffer = copy;
    entry->ModuleStart = base;
    entry->ModuleEnd = (PUCHAR)base + size;
    entry->UnloadTime = KiQueryTickSystemTime();
}

static ULONG g_ke_time_increment = 156250;
static LIST_ENTRY g_bugcheck_callbacks = {&g_bugcheck_callbacks, &g_bugcheck_callbacks};
static LIST_ENTRY g_error_log_head = {&g_error_log_head, &g_error_log_head};
static SIZE_T g_paged_pool_size = 0x10000000;
static const CHAR g_nt_build_lab_ex[] = "26300.9457.amd64fre.ge_release_svc_prod1.260101-1200";
static ULONG g_verifier_triage;
static ULONG g_special_pool_tag;
static ULONG g_kernel_verifier;
static ULONG g_csd_version;
static BOOLEAN g_kernel_cet_enabled;
static ULONG64 g_mm_pfn_database = 0xFFFFFA8000000000ull;

static const struct {
    USHORT Offset;
    ULONG64 Value;
} g_kdbg_constants[] = {
    {0x30, 0x0011000000000000ull},  {0x138, 0x0000000000001000ull}, {0x298, 0x0028005800f00218ull},
    {0x2a0, 0x00000000018400b8ull}, {0x2a8, 0x002802d002e00840ull}, {0x2b0, 0x0044000838bacf00ull},
    {0x2b8, 0x002401f08f900040ull}, {0x2c0, 0x0000000000000798ull}, {0x2e0, 0x018000200018d080ull},
    {0x2f0, 0x0018001001000000ull}, {0x2f8, 0x0000002800300000ull}, {0x300, 0x0050002000400000ull},
    {0x338, 0x0000000000008fc0ull}, {0x340, 0x0000003800000030ull}, {0x348, 0x0000054000000208ull},
    {0x350, 0x8fd838a038bc0018ull}, {0x358, 0x0000028302a00050ull}, {0x378, 0x0000077800000000ull},
    {0x380, 0x0000041800000420ull}, {0x398, 0x0000000000008768ull},
};

static void put64(PUCHAR at, ULONG offset, ULONG64 value)
{
    memcpy(at + offset, &value, sizeof(value));
}

static void put32(PUCHAR at, ULONG offset, ULONG value)
{
    memcpy(at + offset, &value, sizeof(value));
}

/* the block is the one entry of the list of debugger data, its header links it there. */
UCHAR KdDebuggerDataBlock[KDBG_SIZE] __attribute__((aligned(16)));
BOOLEAN KdpDataBlockEncoded;
static LIST_ENTRY KdpDebuggerDataListHead;

/*
 * windows booted without a debugger encodes the block in KeInitSystem with the keys of KiInitializeKernel, and
 * KdCopyDataBlock decodes a copy for whoever asks. mime never boots with one.
 */
void KdInitializeDataBlock(void)
{
    PUCHAR out = KdDebuggerDataBlock;
    memset(out, 0, KDBG_SIZE);
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_kdbg_constants); i++)
        put64(out, g_kdbg_constants[i].Offset, g_kdbg_constants[i].Value);
    KdpDebuggerDataListHead.Flink = KdpDebuggerDataListHead.Blink = (PLIST_ENTRY)out;
    put64(out, 0, (ULONG64)&KdpDebuggerDataListHead);
    put64(out, 8, (ULONG64)&KdpDebuggerDataListHead);
    put32(out, 0x10, KDBG_TAG);
    put32(out, 0x14, KDBG_SIZE);
    put64(out, 0x18, (ULONG64)MiKernelModule()->DllBase);
    put64(out, 0x20, (ULONG64)DbgBreakPointWithStatus);
    put64(out, 0x48, (ULONG64)&PsLoadedModuleList);
    put64(out, 0x50, (ULONG64)&PsActiveProcessHead);
    put64(out, 0x78, (ULONG64)&g_ke_time_increment);
    put64(out, 0x80, (ULONG64)&g_bugcheck_callbacks);
    put64(out, 0x88, (ULONG64)KiBugCheckData);
    put64(out, 0x90, (ULONG64)&g_error_log_head);
#ifdef __x86_64__
    put64(out, 0xc0, (ULONG64)&g_mm_pfn_database);
#endif
    put64(out, 0x140, (ULONG64)&g_paged_pool_size);
    put64(out, 0x1c8, (ULONG64)&MmHighestUserAddress);
    put64(out, 0x1d0, (ULONG64)&MmSystemRangeStart);
    put64(out, 0x1d8, (ULONG64)&MmUserProbeAddress);
    put64(out, 0x208, (ULONG64)g_nt_build_lab_ex);
    put64(out, 0x218, (ULONG64)KiProcessorBlock);
    put64(out, 0x220, (ULONG64)&MmUnloadedDrivers);
    put64(out, 0x228, (ULONG64)&MmLastUnloadedDriver);
    put64(out, 0x230, (ULONG64)&g_verifier_triage);
    put64(out, 0x238, (ULONG64)&g_special_pool_tag);
    put64(out, 0x240, (ULONG64)&g_kernel_verifier);
    put64(out, 0x268, (ULONG64)&g_csd_version);
    put64(out, 0x388, (ULONG64)&g_kernel_cet_enabled);
    KdpDataBlockEncoded = TRUE;
    PULONG64 q = (PULONG64)out;
    for (ULONG i = 0; i < KDBG_SIZE / 8; i++)
        q[i] = KiWaitNever ^ __builtin_rotateright64((ULONG64)&KdpDataBlockEncoded ^
                                                         __builtin_bswap64(KiWaitAlways ^ q[i]),
                                                     KiWaitNever & 63);
}

#ifndef __x86_64__
void KdCopyDataBlock(PVOID buffer)
{
    const ULONG64 *in = (const ULONG64 *)KdDebuggerDataBlock;
    PULONG64 out = buffer;
    for (ULONG i = 0; i < KDBG_SIZE / 8; i++)
        out[i] = KdpDataBlockEncoded ? KiWaitAlways ^ __builtin_bswap64((ULONG64)&KdpDataBlockEncoded ^
                                                                        __builtin_rotateleft64(KiWaitNever ^ in[i],
                                                                                               KiWaitNever & 63))
                                     : in[i];
}
#endif

/*
 * KeCapturePersistentThreadState: the triage dump header windows writes for a thread into the caller's 256 KiB, its
 * context, the debugger data, its processor block, process and thread, and the stack it is on. the buffer is filled
 * with "PAGE" first, as a dump file's unused space is.
 */
#define DUMP_SIZE 0x40000
#define DUMP_PAGE 0x45474150   /* "PAGE" */
#define DUMP_VALID 0x34365544  /* "DU64" */
#define DUMP_END 0x44554D50    /* "PMUD" */
#define DUMP_CONTEXT 0x348
#define DUMP_KDBG 0x2080
#define DUMP_PRCB 0x2420
#define DUMP_PROCESS 0xF320
#define DUMP_THREAD 0xFB60
#define DUMP_STACK 0x102F8

ULONG NTAPI KeCapturePersistentThreadState(PCONTEXT context, PKTHREAD thread, ULONG code, ULONG_PTR p1, ULONG_PTR p2,
                                           ULONG_PTR p3, ULONG_PTR p4, PVOID buffer)
{
    PUCHAR out = buffer;
    if (!out)
        return 0;
    if (!thread)
        thread = KiCurrentThread();
    memset(out, 0, DUMP_SIZE);
    for (ULONG i = 0; i < 0x2000; i += 4)
        put32(out, i, DUMP_PAGE);
    put32(out, 4, DUMP_VALID);
    put32(out, 8, 0xF);
    put32(out, 12, MIME_NT_BUILD_NUMBER & 0xFFFF);
    put64(out, 16, (ULONG64)thread->ApcStateProcess->DirectoryTableBase & ~0xFFFull);
    put64(out, 24, 0);
    put64(out, 32, (ULONG64)&PsLoadedModuleList);
    put64(out, 40, (ULONG64)&PsActiveProcessHead);
    put32(out, 48, IMAGE_FILE_MACHINE_AMD64);
    put32(out, 52, KeNumberProcessors);
    put32(out, 56, code);
    put64(out, 64, p1);
    put64(out, 72, p2);
    put64(out, 80, p3);
    put64(out, 88, p4);
    put64(out, 128, (ULONG64)KdDebuggerDataBlock);
    memset(out + 0xF00, 0, 0x98);
    put32(out, 0xF00, STATUS_BREAKPOINT);
    put32(out, 0xF04, 1);
    put64(out, 0xF10, context ? context->Rip : 0);
    put32(out, 0xF98, 4);
    put64(out, 0xFA0, DUMP_SIZE);
    put32(out, 0xFA8, SharedUserData->SystemTime.LowPart);
    put32(out, 0xFAC, (ULONG)SharedUserData->SystemTime.High1Time);
    put32(out, 0x1030, SharedUserData->InterruptTime.LowPart);
    put32(out, 0x1034, (ULONG)SharedUserData->InterruptTime.High1Time);
    put32(out, 0x1040, SharedUserData->NtProductType);
    put32(out, 0x1044, SharedUserData->SuiteMask);
    put32(out, 0x1050, 24);
    put32(out, 0x1054, *(PULONG)((PUCHAR)SharedUserData + 0x2C4));
    /* the triage header: what it holds, and where. */
    ULONG flags = 0x82 | 1 | 0x400 | 4 | 8 | 0x10;
    memset(out + 0x2000, 0, 0x80);
    put32(out, 0x2000, 0);
    put32(out, 0x2004, DUMP_SIZE);
    put32(out, 0x2008, DUMP_SIZE - 4);
    put32(out, 0x200C, DUMP_CONTEXT);
    put32(out, 0x2010, 0xF00);
    put32(out, 0x201C, DUMP_PRCB);
    put32(out, 0x2020, DUMP_PROCESS);
    put32(out, 0x2024, DUMP_THREAD);
    put32(out, 0x2070, DUMP_KDBG);
    put32(out, 0x2074, KDBG_SIZE);
    if (context)
        memcpy(out + DUMP_CONTEXT, context, sizeof(CONTEXT));
    KdCopyDataBlock(out + DUMP_KDBG);
    memcpy(out + DUMP_PRCB, KeGetCurrentPrcb(), 0xCF00);
    memcpy(out + DUMP_PROCESS, thread->ApcStateProcess, 0x840);
    memcpy(out + DUMP_THREAD, thread, 0x798);
    /* the stack of the current thread from the context's stack pointer up, as far as it is there. */
    if (thread == KiCurrentThread() && context) {
        ULONG_PTR from = context->Rsp, base = (ULONG_PTR)thread->StackBase, limit = (ULONG_PTR)thread->StackLimit;
        if (from < limit || from >= base)
            from = limit;
        ULONG size = base > from ? (ULONG)(base - from) : 0;
        if (size > 0x7FFF)
            size = 0x7FFF;
        ULONG valid = 0;
        while (valid < size && MmIsAddressValid((PVOID)(from + valid)))
            valid += PAGE_SIZE - ((from + valid) & (PAGE_SIZE - 1));
        if (valid > size)
            valid = size;
        if (valid) {
            flags |= 0x20;
            put32(out, 0x2028, DUMP_STACK);
            put32(out, 0x202C, valid);
            put64(out, 0x2048, from);
            memcpy(out + DUMP_STACK, (PVOID)from, valid);
        }
    }
    put32(out, 0x1038, flags);
    put32(out, DUMP_SIZE - 4, DUMP_END);
    return DUMP_SIZE;
}
