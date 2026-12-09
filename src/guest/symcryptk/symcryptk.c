#include <mime/ddk.h>
#include "rtl.h"

#define SYMCRYPT_API_VERSION 103
#define SYMCRYPT_MINOR_VERSION 12
#define SYMCRYPT_FATAL_BUGCHECK 0x171
#define ACCUMULATOR_TAG 0x61654353 /* "SCea" */

#define SAMPLES_PER_BATCH 1024
#define BATCH_BYTES 128
#define RAW_SAMPLE_LIMIT 0x8000000
/* what a full batch is credited with, in thousandths of a bit: three quarters of a bit a sample. */
#define BATCH_ENTROPY 768000

typedef void (*PROVIDE_ENTROPY)(const UCHAR *entropy, SIZE_T size, ULONG estimate, ULONG64 samples);

typedef struct WORK_ITEM {
    LIST_ENTRY List;
    void(NTAPI *Routine)(PVOID parameter);
    PVOID Parameter;
} WORK_ITEM;

/*
 * the accumulator of one processor, 384 bytes the kernel keeps in its processor block. the pool is two batches
 * of sixteen words: a word takes sixty four samples, each rotated in over the last.
 */
typedef struct ENTROPY_ACCUMULATOR {
    ULONG64 Pool[32];
    KDPC Dpc;
    ULONG64 Samples;
    ULONG64 HealthFailures;
    ULONG64 *RawSamples;
    ULONG64 RawSampleLimit;
    ULONG Id;
    ULONG DroppedBatches;
    BOOLEAN DpcQueued;
} ENTROPY_ACCUMULATOR;
MIME_STATIC_ASSERT(offsetof(ENTROPY_ACCUMULATOR, Samples) == 320, "accumulator samples");
MIME_STATIC_ASSERT(offsetof(ENTROPY_ACCUMULATOR, DpcQueued) == 360, "accumulator dpc flag");
MIME_STATIC_ASSERT(sizeof(ENTROPY_ACCUMULATOR) <= 384, "accumulator size");

typedef struct RAW_SAMPLE_LOG {
    PVOID Buffer;
    ULONG64 Samples;
    ULONG64 Id;
} RAW_SAMPLE_LOG;

typedef struct OS_VERSION {
    ULONG Size, Major, Minor, Build, Platform;
    WCHAR ServicePack[128];
} OS_VERSION;

NTKERNELAPI NTSTATUS NTAPI RtlGetVersion(OS_VERSION *version);
NTKERNELAPI void NTAPI ExQueueWorkItem(WORK_ITEM *item, ULONG queue);
NTKERNELAPI NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTKERNELAPI NTSTATUS NTAPI ZwDeleteValueKey(HANDLE key, PUNICODE_STRING name);

static LONG g_flags;
static LONG g_next_id;
/* 1 the samples themselves are not kept, 2 those of the first processor are written to a file. */
static ULONG g_config;
static RAW_SAMPLE_LOG g_log;
static WORK_ITEM g_log_item;
static PROVIDE_ENTROPY g_provide_entropy;

static void wipe(PVOID p, SIZE_T size)
{
    volatile UCHAR *bytes = p;
    while (size--)
        *bytes++ = 0;
}

static DECLSPEC_NORETURN void fatal(ULONG code)
{
    KeBugCheckEx(SYMCRYPT_FATAL_BUGCHECK, code, 0, 0, 0);
}

/* the bytes of the sample log: sixteen for each sample, and a batch of the pool for each thousand and twenty four. */
static SIZE_T raw_log_size(ULONG64 samples)
{
    return 16 * (samples + 8 * (samples >> 10));
}

/*
 * the kernel names the version of the interface it was built against. SymCryptInit also wants windows 8.1 or
 * later. the processor features it then detects serve the ciphers of the library, of which this module has none.
 */
void SymCryptModuleInit(ULONG api, ULONG minor)
{
    if (api != SYMCRYPT_API_VERSION || minor > SYMCRYPT_MINOR_VERSION)
        fatal(0x76657273 /* "vers" */);
    if (g_flags & 1)
        return;
    OS_VERSION version = {.Size = sizeof(version)};
    if (!NT_SUCCESS(RtlGetVersion(&version)) || version.Major < 6 || (version.Major == 6 && version.Minor < 3))
        fatal(0x6E736F76 /* "nosv" */);
    _InterlockedOr(&g_flags, 1);
}

static void NTAPI write_samples_worker(PVOID parameter)
{
    RAW_SAMPLE_LOG *log = parameter;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\SystemRoot\\EntropyAccumulator\\samples.dat");
    OBJECT_ATTRIBUTES attributes;
    IO_STATUS_BLOCK iosb = {0};
    LARGE_INTEGER offset = {0};
    HANDLE file = nullptr;
    InitializeObjectAttributes(&attributes, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    /* a new file, written through, opened for synchronous use. */
    if (NT_SUCCESS(ZwCreateFile(&file, 0x120116, &attributes, &iosb, nullptr, 0x80, 0, 2, 0x24, nullptr, 0)))
        ZwWriteFile(file, nullptr, nullptr, nullptr, &iosb, log->Buffer, (ULONG)raw_log_size(log->Samples), &offset,
                    nullptr);
    if (file)
        ZwClose(file);
    ExFreePoolWithTag(log->Buffer, ACCUMULATOR_TAG);
}

/*
 * SymCryptEntropyAccumulatorDpcRoutine of symcryptk 26300: the batch that just filled is checked, a word left at
 * zero or all ones makes it worth nothing, handed to whoever takes the entropy, and wiped. the first argument is
 * the count of samples when the batch filled.
 */
static void NTAPI accumulator_dpc(PKDPC dpc, PVOID context, PVOID argument1, PVOID argument2)
{
    (void)dpc;
    (void)argument2;
    ENTROPY_ACCUMULATOR *state = context;
    ULONG64 samples = (ULONG64)argument1, first = samples - SAMPLES_PER_BATCH;
    ULONG64 *batch = &state->Pool[first & SAMPLES_PER_BATCH ? 16 : 0];
    ULONG estimate = BATCH_ENTROPY;
    for (ULONG i = 0; i < 16; i++) {
        if (batch[i] == ~0ull || batch[i] == 0) {
            estimate = 0;
            state->HealthFailures++;
            break;
        }
    }
    ULONG64 *raw = state->RawSamples;
    if (raw) {
        if (g_config == 2) {
            memcpy(&raw[2 * (state->RawSampleLimit + 8 * (first >> 10))], batch, BATCH_BYTES);
            if (samples >= state->RawSampleLimit) {
                g_log.Id = state->Id;
                g_log.Samples = state->RawSampleLimit;
                g_log.Buffer = raw;
                state->RawSamples = nullptr;
                g_log_item.List.Flink = nullptr;
                g_log_item.Routine = write_samples_worker;
                g_log_item.Parameter = &g_log;
                ExQueueWorkItem(&g_log_item, 1 /* DelayedWorkQueue */);
            }
        } else if (g_config == 1) {
            state->RawSamples = nullptr;
            wipe(raw, raw_log_size(state->RawSampleLimit));
        }
    }
    if (g_provide_entropy)
        g_provide_entropy((const UCHAR *)batch, BATCH_BYTES, estimate, samples);
    wipe(batch, BATCH_BYTES);
    state->DpcQueued = FALSE;
}

/* the one taker of the entropy, set once. windows exports this for cng, the kernel does not import it. */
BOOLEAN SymCryptEntropyAccumulatorGlobalSetCallbackProvideEntropyFn(PROVIDE_ENTROPY callback)
{
    if (g_provide_entropy)
        return FALSE;
    g_provide_entropy = callback;
    return TRUE;
}

void SymCryptEntropyAccumulatorInit0(PVOID accumulator)
{
    ENTROPY_ACCUMULATOR *state = accumulator;
    wipe(state, 384);
    KeInitializeDpc(&state->Dpc, accumulator_dpc, state);
}

/*
 * each accumulator gets the next id and starts its count three samples apart from the last one, so the batches of
 * the processors do not fill together. the first one may be given a count of raw samples to keep for the log.
 */
NTSTATUS SymCryptEntropyAccumulatorInit1(PVOID accumulator, ULONG64 raw_samples)
{
    ENTROPY_ACCUMULATOR *state = accumulator;
    LONG id = _InterlockedExchangeAdd(&g_next_id, 1);
    raw_samples &= ~(ULONG64)(SAMPLES_PER_BATCH - 1);
    state->Id = (ULONG)id;
    if (id == 0 && raw_samples) {
        if (raw_samples > RAW_SAMPLE_LIMIT)
            raw_samples = RAW_SAMPLE_LIMIT;
        state->RawSampleLimit = raw_samples;
        state->RawSamples = ExAllocatePool2(POOL_FLAG_NON_PAGED, raw_log_size(raw_samples), ACCUMULATOR_TAG);
    }
    wipe(state->Pool, sizeof(state->Pool));
    state->HealthFailures = 0;
    state->DroppedBatches = 0;
    state->Samples = (3 * (ULONG)id) & (SAMPLES_PER_BATCH - 1);
    return STATUS_SUCCESS;
}

/*
 * called on every interrupt with the accumulator of the processor: the time stamp counter is the sample. a batch
 * that fills goes to the dpc. when the dpc of the last one has not run yet, or cannot be queued, the batch is
 * wiped and filled again.
 */
void SymCryptEntropyAccumulatorAccumulateSample(PVOID accumulator)
{
    ENTROPY_ACCUMULATOR *state = accumulator;
    ULONG64 sample = __builtin_ia32_rdtsc();
    ULONG64 count = state->Samples;
    ULONG64 *word = &state->Pool[(count >> 6) & 0x1F];
    *word = sample ^ ((*word >> 19) | (*word << 45));
    if (state->RawSamples && count < state->RawSampleLimit) {
        state->RawSamples[2 * count] = count;
        state->RawSamples[2 * count + 1] = sample;
    }
    count++;
    if (!(count & (SAMPLES_PER_BATCH - 1))) {
        if (state->DpcQueued || !(state->DpcQueued = KeInsertQueueDpc(&state->Dpc, (PVOID)count, nullptr))) {
            count -= SAMPLES_PER_BATCH;
            wipe((PUCHAR)state->Pool + (UCHAR)(count >> 3), BATCH_BYTES);
            state->DroppedBatches++;
        }
    }
    state->Samples = count;
}

/*
 * the registry decides once whether raw samples are logged: a Config value under SYSTEM\RNG\EntropyAccumulator
 * that could be deleted turns the log on for this boot only.
 */
void SymCryptEntropyAccumulatorGlobalInitFromRegistry(void)
{
    if (g_config)
        return;
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\RNG\\EntropyAccumulator");
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"Config");
    OBJECT_ATTRIBUTES attributes;
    HANDLE key = nullptr;
    ULONG config = 1;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE | 0x400 /* OBJ_FORCE_ACCESS_CHECK */,
                               nullptr, nullptr);
    if (NT_SUCCESS(ZwOpenKey(&key, 0x3001F, &attributes)) && NT_SUCCESS(ZwDeleteValueKey(key, &value)))
        config = 2;
    if (key)
        ZwClose(key);
    g_config = config;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    (void)registry;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_SUCCESS;
}
