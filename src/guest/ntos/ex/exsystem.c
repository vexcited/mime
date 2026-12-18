#include "../ntos.h"

#define RPC_NT_UUID_LOCAL_ONLY ((NTSTATUS)0x40020056L)
#define STATUS_DEVICE_NOT_READY_ ((NTSTATUS)0xC00000A3L)
#define STATUS_INVALID_LEVEL_ ((NTSTATUS)0xC0000148L)
#define STATUS_RETRY_ ((NTSTATUS)0xC000022DL)
#define REG_DWORD 4

ULONG InitSafeBootMode;
BOOLEAN ExpSoftBootEnabled;
BOOLEAN ExpManufacturingMode;
BOOLEAN ExpRealTimeIsUniversal;

BOOLEAN NTAPI ExIsSoftBoot(void)
{
  return __atomic_load_n(&ExpSoftBootEnabled, __ATOMIC_RELAXED);
}

BOOLEAN NTAPI ExIsManufacturingModeEnabled(void)
{
  return __atomic_load_n(&ExpManufacturingMode, __ATOMIC_RELAXED);
}

BOOLEAN NTAPI ExRealTimeIsUniversal(void)
{
  return __atomic_load_n(&ExpRealTimeIsUniversal, __ATOMIC_RELAXED);
}

/* EXCEPTION_EXECUTE_HANDLER for an exception a caller from user mode caused, the search goes on for the kernel's. */
LONG NTAPI ExSystemExceptionFilter(void)
{
    return KeGetPreviousMode() != KernelMode;
}

BOOLEAN NTAPI ExVerifySuite(ULONG suite)
{
    if (suite > 18) /* MaxSuiteType */
        return FALSE;
    return (SharedUserData->SuiteMask >> suite) & 1;
}

/* ------------------------------------------------------------------ uuids */

/*
 * time based uuids as ExUuidCreate makes them: the values cached hand out up to 10000 of the 100 ns ticks that went by
 * since the last allocation, counted down. the node is the one NtSetUuidSeed gives, which nobody gave here, so it stays
 * "\x80nonic" and every uuid is local only. the clock sequence starts from the performance counter, as windows does when
 * the one it keeps in the registry cannot be read.
 */
static struct {
    ULONG64 Time;
    volatile LONG AllocatedCount;
    UCHAR ClockSeqHiAndReserved;
    UCHAR ClockSeqLow;
    UCHAR NodeId[6];
} ExpUuidCachedValues = {0, -1, 0, 0, {0x80, 'n', 'o', 'n', 'i', 'c'}};
static BOOLEAN ExpUuidNodeValid;
static ULONG64 ExpUuidLastTimeAllocated;
static ULONG ExpUuidSequenceNumber;
static BOOLEAN ExpUuidSequenceNumberValid;
static ULONG ExpUuidTimeSequenceNumber;
static EX_PUSH_LOCK ExpUuidLock;

static ULONG64 system_time(void)
{
    for (;;) {
        LONG high = SharedUserData->SystemTime.High1Time;
        ULONG low = SharedUserData->SystemTime.LowPart;
        if (high == SharedUserData->SystemTime.High2Time)
            return (ULONG64)(ULONG)high << 32 | low;
    }
}

/* ExpAllocateUuids: the start of the range, how many it holds and the clock sequence. */
static NTSTATUS allocate_uuids(ULONG64 *time, PULONG range, PULONG sequence)
{
    if (!ExpUuidSequenceNumberValid) {
        LARGE_INTEGER frequency;
        LARGE_INTEGER counter = KeQueryPerformanceCounter(&frequency);
        ExpUuidSequenceNumber ^= (ULONG)(ULONG_PTR)&frequency ^ counter.LowPart ^ (ULONG)counter.HighPart;
        ExpUuidSequenceNumberValid = TRUE;
    }
    ULONG64 now = system_time();
    LONG64 elapsed = (LONG64)(now - ExpUuidLastTimeAllocated);
    if (elapsed < 0) {
        /* the clock went back: another sequence keeps the uuids apart. */
        ExpUuidSequenceNumber++;
        ExpUuidLastTimeAllocated = now - 20000;
        elapsed = 20000;
    }
    if (elapsed) {
        ExpUuidTimeSequenceNumber = 0;
        if (elapsed > 10000000)
            elapsed = 10000000;
        *range = elapsed > 10000 ? 10000 : (ULONG)elapsed;
        *time = now - elapsed;
        ExpUuidLastTimeAllocated = *time + *range;
    } else {
        /* within one tick: bits 59 down to 55 of the time, the count reversed, tell 31 allocations apart. */
        if (ExpUuidTimeSequenceNumber >= 0x1F)
            return STATUS_RETRY_;
        ULONG n = ++ExpUuidTimeSequenceNumber;
        ULONG64 bits = 0;
        for (ULONG i = 0; i < 5; i++)
            if (n & 1u << i)
                bits |= 1ull << (59 - i);
        *range = 10000;
        *time = (now - 10000) | bits;
    }
    *sequence = ExpUuidSequenceNumber;
    return STATUS_SUCCESS;
}

static NTSTATUS refill_uuids(void)
{
    ULONG64 time;
    ULONG range, sequence;
    NTSTATUS status = allocate_uuids(&time, &range, &sequence);
    if (status == STATUS_RETRY_)
        return STATUS_RETRY_;
    if (!NT_SUCCESS(status))
        return STATUS_NO_MEMORY;
    ExpUuidCachedValues.ClockSeqLow = (UCHAR)sequence;
    ExpUuidCachedValues.ClockSeqHiAndReserved = (UCHAR)(sequence >> 8 & 0x3F) | 0x80;
    /* the time of the uuid epoch, 1582-10-15, is that far before 1601. */
    ExpUuidCachedValues.Time = time + range - 1 + 5748192000000000ull;
    __atomic_store_n(&ExpUuidCachedValues.AllocatedCount, (LONG)range, __ATOMIC_RELEASE);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI ExUuidCreate(GUID *uuid)
{
    NTSTATUS status = STATUS_SUCCESS;
    for (;;) {
        ULONG64 time;
        LONG left;
        do {
            time = __atomic_load_n(&ExpUuidCachedValues.Time, __ATOMIC_ACQUIRE);
            memcpy(uuid->Data4, &ExpUuidCachedValues.ClockSeqHiAndReserved, 8);
            left = __atomic_sub_fetch(&ExpUuidCachedValues.AllocatedCount, 1, __ATOMIC_ACQ_REL);
        } while (time != __atomic_load_n(&ExpUuidCachedValues.Time, __ATOMIC_ACQUIRE));
        if (left >= 0) {
            time -= (ULONG)left;
            uuid->Data1 = (ULONG)time;
            uuid->Data2 = (USHORT)(time >> 32);
            uuid->Data3 = (USHORT)((time >> 48 & 0x0FFF) | 0x1000);
            return ExpUuidNodeValid ? status : RPC_NT_UUID_LOCAL_ONLY;
        }
        KeEnterCriticalRegion();
        ExfAcquirePushLockExclusive(&ExpUuidLock);
        if (time == ExpUuidCachedValues.Time)
            status = refill_uuids();
        ExfReleasePushLockExclusive(&ExpUuidLock);
        KeLeaveCriticalRegion();
        if (!NT_SUCCESS(status))
            return status;
    }
}

NTSTATUS NTAPI NtAllocateUuids(PLARGE_INTEGER time_out, PULONG range_out,
                               PULONG sequence_out, PUCHAR seed_out)
{
  if (!time_out || !range_out || !sequence_out || !seed_out)
    return STATUS_INVALID_PARAMETER;

  ULONG64 time = 0;
  ULONG range = 0;
  ULONG sequence = 0;
  UCHAR node[6];

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&ExpUuidLock);
  NTSTATUS status = allocate_uuids(&time, &range, &sequence);
  if (NT_SUCCESS(status))
    memcpy(node, ExpUuidCachedValues.NodeId, sizeof(node));
  ExfReleasePushLockExclusive(&ExpUuidLock);
  KeLeaveCriticalRegion();

  if (!NT_SUCCESS(status))
    return status;

  LARGE_INTEGER t;
  t.QuadPart = (LONGLONG)time;
  if (KeGetPreviousMode() == UserMode) {
    if (!NT_SUCCESS(KiCopyToUser(time_out, &t, sizeof(t))) ||
        !NT_SUCCESS(KiCopyToUser(range_out, &range, sizeof(range))) ||
        !NT_SUCCESS(KiCopyToUser(sequence_out, &sequence, sizeof(sequence))) ||
        !NT_SUCCESS(KiCopyToUser(seed_out, node, sizeof(node))))
      return STATUS_ACCESS_VIOLATION;
  }
  else {
    *time_out = t;
    *range_out = range;
    *sequence_out = sequence;
    memcpy(seed_out, node, sizeof(node));
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSetUuidSeed(PUCHAR seed)
{
  if (!seed)
    return STATUS_INVALID_PARAMETER;

  UCHAR node[6];
  if (KeGetPreviousMode() == UserMode) {
    if (!NT_SUCCESS(KiCopyFromUser(node, seed, sizeof(node))))
      return STATUS_ACCESS_VIOLATION;
  }
  else {
    memcpy(node, seed, sizeof(node));
  }

  KeEnterCriticalRegion();
  ExfAcquirePushLockExclusive(&ExpUuidLock);
  memcpy(ExpUuidCachedValues.NodeId, node, sizeof(node));
  ExpUuidNodeValid = TRUE;
  ExfReleasePushLockExclusive(&ExpUuidLock);
  KeLeaveCriticalRegion();

  return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ firmware tables */

/* SystemFirmwareTableInformation asked from kernel mode: the size it needs is returned on STATUS_BUFFER_TOO_SMALL. */
static NTSTATUS query_firmware_table(ULONG provider, ULONG action, ULONG id, PVOID buffer, ULONG length,
                                     PULONG returned)
{
    if (!buffer && length)
        return STATUS_INVALID_PARAMETER;
    ULONG header = offsetof(SYSTEM_FIRMWARE_TABLE_INFORMATION, TableBuffer);
    SYSTEM_FIRMWARE_TABLE_INFORMATION *info =
        ExAllocatePool2(POOL_FLAG_PAGED, header + length, KI_TAG('A', 'R', 'F', 'T'));
    if (!info)
        return STATUS_INSUFFICIENT_RESOURCES;
    info->ProviderSignature = provider;
    info->Action = action;
    info->TableId = id;
    info->TableBufferLength = length;
    NTSTATUS status = ZwQuerySystemInformation(SystemFirmwareTableInformation, info, header + length, nullptr);
    if (NT_SUCCESS(status) || status == STATUS_BUFFER_TOO_SMALL) {
        if (returned)
            *returned = info->TableBufferLength;
        if (NT_SUCCESS(status) && buffer)
            memmove(buffer, info->TableBuffer, info->TableBufferLength);
    }
    ExFreePool(info);
    return status;
}

NTSTATUS NTAPI ExGetSystemFirmwareTable(ULONG provider, ULONG id, PVOID buffer, ULONG length, PULONG returned)
{
    return query_firmware_table(provider, SystemFirmwareTable_Get, id, buffer, length, returned);
}

NTSTATUS NTAPI ExEnumerateSystemFirmwareTables(ULONG provider, PVOID buffer, ULONG length, PULONG returned)
{
    return query_firmware_table(provider, SystemFirmwareTable_Enumerate, 0, buffer, length, returned);
}

/* ------------------------------------------------------------------ devices sharing address spaces */

/* ExpShareAddressSpaceWithDevice of a machine whose iommu has no shared virtual memory: no pasid, not supported. */
NTSTATUS NTAPI ExShareAddressSpaceWithDevice(PVOID device, PULONG pasid)
{
    *pasid = (ULONG)-1;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI ExShareSystemAddressSpaceWithDevice(PVOID device, PULONG pasid)
{
    *pasid = (ULONG)-1;
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI ExStopSharingAddressSpaceWithDevice(PVOID device, ULONG pasid)
{
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI ExStopSharingSystemAddressSpaceWithDevice(PVOID device, ULONG pasid)
{
    return STATUS_NOT_SUPPORTED;
}

/* ------------------------------------------------------------------ licensing */

static BOOLEAN unlock_setting(PCWSTR key, PCWSTR name, PULONG value)
{
    ULONG type = 0, length = sizeof(*value);
    return NT_SUCCESS(CmQueryValue(key, name, &type, value, &length)) && type == REG_DWORD && length == sizeof(*value);
}

/* KIsDeveloperModeEnabled: the policy first, then the setting of the machine. */
BOOLEAN NTAPI ExQueryFastCacheDevLicense(void)
{
    ULONG value = 0;
    if (unlock_setting(L"\\Registry\\Machine\\SOFTWARE\\Policies\\Microsoft\\Windows\\Appx",
                       L"AllowDevelopmentWithoutDevLicense", &value))
        return value == 1;
    if (unlock_setting(L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModelUnlock",
                       L"AllowDevelopmentWithoutDevLicense", &value))
        return value == 1;
    return FALSE;
}
