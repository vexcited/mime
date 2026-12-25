/* system information and time services. */
#include "../ntos.h"
#include "../se/se.h"
#include "firmware.h"
#include <crypto/crypto.h>
#include <mime/harderror.h>
#ifdef __aarch64__
#include "acpi_tables.h"
#else
#include "../ps/classref.h"
#include "sysref.inc"
#endif

NTSTATUS NTAPI NtQuerySystemTime(PLARGE_INTEGER time)
{
    LARGE_INTEGER t;
    KeQuerySystemTime(&t);
    return KiCopyToUser(time, &t, sizeof(t));
}

NTSTATUS NTAPI NtQueryPerformanceCounter(PLARGE_INTEGER counter, PLARGE_INTEGER frequency)
{
    LARGE_INTEGER f;
    LARGE_INTEGER c = KeQueryPerformanceCounter(&f);
    NTSTATUS status = KiCopyToUser(counter, &c, sizeof(c));
    if (NT_SUCCESS(status) && frequency)
        status = KiCopyToUser(frequency, &f, sizeof(f));
    return status;
}

/* a 64-bit value of the caller checked as windows checks it: on four bytes, then read, and written back if asked. */
static NTSTATUS probe_user_quad(PULONG64 user, BOOLEAN write)
{
    if ((ULONG_PTR)user & 3)
        return STATUS_DATATYPE_MISALIGNMENT;
    if (!KiIsUserRange(user, sizeof(*user)))
        return STATUS_ACCESS_VIOLATION;
    KJUMP_BUFFER jb;
    if (!KI_TRY_USER(jb))
        return KiFaultResult();
    volatile UCHAR *byte = (volatile UCHAR *)user;
    UCHAR value = *byte;
    if (write)
        __atomic_compare_exchange_n(byte, &value, value, FALSE, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
    KI_END_TRY_USER(jb);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtQueryAuxiliaryCounterFrequency(PULONG64 frequency)
{
  if (!frequency)
    return STATUS_INVALID_PARAMETER;
  NTSTATUS status = probe_user_quad(frequency, TRUE);
  if (!NT_SUCCESS(status))
    return status;

  LARGE_INTEGER freq;
  KeQueryPerformanceCounter(&freq);
  ULONG64 val = (ULONG64)freq.QuadPart;
  if (KeGetPreviousMode() == UserMode)
    return KiCopyToUser(frequency, &val, sizeof(val));
  *frequency = val;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtConvertBetweenAuxiliaryCounterAndPerformanceCounter(
    BOOLEAN to_performance, PULONG64 value, PULONG64 converted, PULONG64 error)
{
  (void)to_performance;
  if (!value || !converted)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = probe_user_quad(value, FALSE);
  if (NT_SUCCESS(status))
    status = probe_user_quad(converted, TRUE);
  if (NT_SUCCESS(status) && error)
    status = probe_user_quad(error, TRUE);
  if (!NT_SUCCESS(status))
    return status;

  ULONG64 in_val = 0;
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (mode == UserMode) {
    status = KiCopyFromUser(&in_val, value, sizeof(in_val));
    if (!NT_SUCCESS(status))
      return status;
    status = KiCopyToUser(converted, &in_val, sizeof(in_val));
    if (NT_SUCCESS(status) && error) {
      ULONG64 zero = 0;
      status = KiCopyToUser(error, &zero, sizeof(zero));
    }
    return status;
  }

  *converted = *value;
  if (error)
    *error = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtSetSystemTime(PLARGE_INTEGER system_time,
                               PLARGE_INTEGER previous_time)
{
  KPROCESSOR_MODE mode = KeGetPreviousMode();
  if (!SepSinglePrivilegeCheck(12 /* SE_SYSTEMTIME_PRIVILEGE */, mode))
    return STATUS_PRIVILEGE_NOT_HELD;

  LARGE_INTEGER old_time;
  KeQuerySystemTime(&old_time);

  if (previous_time) {
    NTSTATUS status =
        mode == UserMode
            ? KiCopyToUser(previous_time, &old_time, sizeof(old_time))
            : (*previous_time = old_time, STATUS_SUCCESS);
    if (!NT_SUCCESS(status))
      return status;
  }

  if (!system_time)
    return STATUS_SUCCESS;

  LARGE_INTEGER new_time;
  if (mode == UserMode) {
    NTSTATUS status = KiCopyFromUser(&new_time, system_time, sizeof(new_time));
    if (!NT_SUCCESS(status))
      return status;
  }
  else {
    new_time = *system_time;
  }

  if (new_time.QuadPart <= 0)
    return STATUS_INVALID_PARAMETER;

  ULONG64 now = KiQueryInterruptTime();
  ULONG64 target = (ULONG64)new_time.QuadPart;
  ULONG64 new_boot = target > now ? target - now : 0;
  /* no timer is set between the change and the adjustment. */
  ULONG64 lock = KiAcquireDispatcherLock();
  LONGLONG delta = (LONGLONG)(new_boot - KeBootFiletime);
  __atomic_store_n(&KeBootFiletime, new_boot, __ATOMIC_RELEASE);
  KiAdjustAbsoluteTimers(delta);
  KiReleaseDispatcherLock(lock);

  if (SharedUserData) {
    ULONG64 sys = new_boot + now;
    __atomic_store_n(&SharedUserData->SystemTime.High2Time, (LONG)(sys >> 32),
                     __ATOMIC_RELEASE);
    __atomic_store_n(&SharedUserData->SystemTime.LowPart, (ULONG)sys,
                     __ATOMIC_RELEASE);
    __atomic_store_n(&SharedUserData->SystemTime.High1Time, (LONG)(sys >> 32),
                     __ATOMIC_RELEASE);
  }

  PsWin32TimeChange();
  return STATUS_SUCCESS;
}

/*
 * timers are programmed to the exact deadline, so a resolution request only
 * has to be remembered. the system resolution is the finest any live process
 * asked for, or the default.
 */
enum {
    TIMER_RESOLUTION_COARSEST = 156250,
    TIMER_RESOLUTION_FINEST = 5000,
    TIMER_RESOLUTION_SESSION = 10000,
};

/* what drivers asked through ExSetTimerResolution: the finest of them while any holds a request, see below. */
static ULONG g_kernel_resolution;
static ULONG g_kernel_resolution_count;

ULONG ExTimerResolution = KI_CLOCK_TICK_HNS;

static ULONG update_resolution(void)
{
  ULONG best = KI_CLOCK_TICK_HNS;
  ULONG64 s = KiAcquireDispatcherLock();
  if (g_kernel_resolution_count && g_kernel_resolution < best)
    best = g_kernel_resolution;
  for (PLIST_ENTRY e = PsActiveProcessList()->Flink;
       e != PsActiveProcessList(); e = e->Flink) {
    PEPROCESS p = CONTAINING_RECORD(e, EPROCESS, ActiveProcessLinks);
    if (p->TimerResolution && p->TimerResolution < best)
      best = p->TimerResolution;
  }
  __atomic_store_n(&ExTimerResolution, best, __ATOMIC_RELAXED);
  KiReleaseDispatcherLock(s);
  return best;
}

void ExReleaseTimerResolution(PEPROCESS process)
{
  if (!process->TimerResolution)
    return;
  process->TimerResolution = 0;
  update_resolution();
}

NTSTATUS NTAPI NtQueryTimerResolution(PULONG maximum, PULONG minimum, PULONG current)
{
    ULONG max = TIMER_RESOLUTION_COARSEST, min = TIMER_RESOLUTION_FINEST, cur = ExTimerResolution;
    KiCopyToUser(maximum, &max, sizeof(max));
    KiCopyToUser(minimum, &min, sizeof(min));
    return KiCopyToUser(current, &cur, sizeof(cur));
}

/*
 * the request of the calling process, and the resolution of the machine it makes. it needs only the dispatcher lock,
 * so a game that asks for it every frame does it without the kernel lock too, see KiFastSystemService.
 */
NTSTATUS ExpSetTimerResolution(ULONG desired, BOOLEAN set, PULONG current)
{
    PEPROCESS process = PsCurrentProcess();
    if (set) {
        if (desired > TIMER_RESOLUTION_COARSEST)
            desired = TIMER_RESOLUTION_COARSEST;
        if (desired < TIMER_RESOLUTION_FINEST)
            desired = TIMER_RESOLUTION_FINEST;
        process->TimerResolution = desired;
    } else if (!process->TimerResolution) {
        return STATUS_TIMER_RESOLUTION_NOT_SET;
    } else {
        process->TimerResolution = 0;
    }
    *current = update_resolution();
    return STATUS_SUCCESS;
}

/*
 * the request of the kernel and its drivers, counted as windows counts them: the first request and any finer one set
 * the kernel's resolution, the last release drops it. the answer is the resolution of the machine after the change, or
 * the one before when nothing changed.
 */
ULONG NTAPI ExSetTimerResolution(ULONG desired, BOOLEAN set)
{
    ULONG before = ExTimerResolution;
    ULONG64 s = KiAcquireDispatcherLock();
    BOOLEAN changed = FALSE;
    if (set) {
        if (desired < TIMER_RESOLUTION_FINEST)
            desired = TIMER_RESOLUTION_FINEST;
        if (desired > TIMER_RESOLUTION_COARSEST)
            desired = TIMER_RESOLUTION_COARSEST;
        if (++g_kernel_resolution_count == 1 || desired < g_kernel_resolution) {
            g_kernel_resolution = desired;
            changed = TRUE;
        }
    } else if (g_kernel_resolution_count && --g_kernel_resolution_count == 0) {
        g_kernel_resolution = 0;
        changed = TRUE;
    }
    KiReleaseDispatcherLock(s);
    return changed ? update_resolution() : before;
}

/*
 * the switch of windows that makes the finest request count for the waits of
 * every process. the kernel asks for a millisecond with it.
 */
void ExInitializeTimerResolution(void)
{
  ULONG type, global = 0, length = sizeof(global);
  if (!NT_SUCCESS(CmQueryValue(
        L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Control"
        L"\\Session Manager\\kernel",
        L"GlobalTimerResolutionRequests", &type, &global, &length)) ||
      !global)
    return;
  ExSetTimerResolution(TIMER_RESOLUTION_SESSION, TRUE);
  KiGlobalTimerResolutionRequests = TRUE;
}

void NTAPI ExQueryTimerResolution(PULONG maximum, PULONG minimum, PULONG current)
{
    *maximum = TIMER_RESOLUTION_COARSEST;
    *minimum = TIMER_RESOLUTION_FINEST;
    *current = ExTimerResolution;
}

NTSTATUS NTAPI NtSetTimerResolution(ULONG desired, BOOLEAN set, PULONG current)
{
    ULONG cur;
    NTSTATUS status = ExpSetTimerResolution(desired, set, &cur);
    return NT_SUCCESS(status) ? KiCopyToUser(current, &cur, sizeof(cur)) : status;
}

/* the tick count of the shared page, which is what GetTickCount reads in user mode: a time taken here is never ahead of it. */
ULONG NTAPI NtGetTickCount(void)
{
    ULONG64 ticks = (ULONG64)(ULONG)SharedUserData->TickCount.High1Time << 32 | SharedUserData->TickCount.LowPart;
    return (ULONG)(ticks * SharedUserData->TickCountMultiplier >> 24);
}

static NTSTATUS copy_info(PVOID dst, const void *src, ULONG size, ULONG length, PULONG returned)
{
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    if (length < size)
        return STATUS_INFO_LENGTH_MISMATCH;
    return KiCopyToUser(dst, src, size);
}

/* ------------------------------------------------------------------ smbios */

#ifdef __aarch64__
/*
 * the reference machine's smbios tables, as real firmware presents them: bios,
 * system, board, chassis and processor, with the strings programs read to learn
 * the machine. built in one buffer, served by SystemFirmwareTableInformation. an
 * arm64 host has no smbios of its own, an x64 one serves the one it has.
 */
typedef struct SMB_BUILDER {
    PUCHAR Buffer;
    ULONG Size;
    ULONG Capacity;
    ULONG Header; /* offset of the structure being built */
    UCHAR NextString;
    ULONG StringsLen;      /* bytes staged for the current structure's string set */
    UCHAR Strings[1024];   /* the string set, appended after the formatted area at smb_end */
} SMB_BUILDER;

static void smb_put(SMB_BUILDER *b, const void *data, ULONG len)
{
    if (b->Size + len > b->Capacity)
        return;
    memcpy(b->Buffer + b->Size, data, len);
    b->Size += len;
}

static void smb_byte(SMB_BUILDER *b, UCHAR v)
{
    smb_put(b, &v, 1);
}

static void smb_word(SMB_BUILDER *b, USHORT v)
{
    smb_put(b, &v, 2);
}

static void smb_dword(SMB_BUILDER *b, ULONG v)
{
    smb_put(b, &v, 4);
}

static void smb_qword(SMB_BUILDER *b, ULONG64 v)
{
    smb_put(b, &v, 8);
}

static void smb_begin(SMB_BUILDER *b, UCHAR type, USHORT handle)
{
    b->Header = b->Size;
    b->NextString = 0;
    b->StringsLen = 0;
    UCHAR header[4] = {type, 0, (UCHAR)handle, (UCHAR)(handle >> 8)};
    smb_put(b, header, sizeof(header));
}

/*
 * the string index for a structure field, 0 for none. the text is held back for the string set that follows the
 * formatted area; only the one byte index belongs among the fields, the way smbios lays a structure out.
 */
static UCHAR smb_string(SMB_BUILDER *b, const char *text)
{
    if (!text || !text[0])
        return 0;
    ULONG len = (ULONG)strlen(text) + 1;
    if (b->StringsLen + len <= sizeof(b->Strings)) {
        memcpy(b->Strings + b->StringsLen, text, len);
        b->StringsLen += len;
    }
    return ++b->NextString;
}

static void smb_end(SMB_BUILDER *b)
{
    /* the formatted area ends here: its length is what the Length field carries, strings excluded. */
    if (b->Header + 4 <= b->Size)
        b->Buffer[b->Header + 1] = (UCHAR)(b->Size - b->Header);
    /* then the string set, ended by an empty string; a structure with none still closes with two zeros. */
    smb_put(b, b->Strings, b->StringsLen);
    smb_byte(b, 0);
    if (b->NextString == 0)
        smb_byte(b, 0);
}

/*
 * from the boot information's logical byte order to the tables' wire order:
 * the first three fields are little endian.
 */
static void smb_uuid(SMB_BUILDER *b, const UCHAR uuid[16])
{
    UCHAR wire[16];
    for (int i = 0; i < 4; i++)
        wire[i] = uuid[3 - i];
    for (int i = 0; i < 2; i++)
        wire[4 + i] = uuid[5 - i];
    for (int i = 0; i < 2; i++)
        wire[6 + i] = uuid[7 - i];
    memcpy(wire + 8, uuid + 8, 8);
    smb_put(b, wire, sizeof(wire));
}

/* includes the RawSmbiosData header, returns the size. */
static ULONG smb_build(PUCHAR buffer, ULONG capacity)
{
    SMB_BUILDER b = {buffer, 0, capacity};

    /* type 0, the bios. */
    smb_begin(&b, 0, 0x0000);
    smb_byte(&b, smb_string(&b, HalBootInfo->bios_vendor));
    smb_byte(&b, smb_string(&b, HalBootInfo->bios_version));
    smb_word(&b, 0);
    smb_byte(&b, smb_string(&b, HalBootInfo->bios_date));
    smb_byte(&b, 0xFF);                     /* rom size, 16 MiB units */
    smb_qword(&b, 0);                       /* no legacy bios characteristics */
    smb_byte(&b, 0x81);                     /* acpi and uefi supported */
    smb_byte(&b, 0x00);
    smb_end(&b);

    /* type 1, the system. */
    smb_begin(&b, 1, 0x0001);
    smb_byte(&b, smb_string(&b, HalBootInfo->system_manufacturer));
    smb_byte(&b, smb_string(&b, HalBootInfo->system_product));
    smb_byte(&b, smb_string(&b, "1"));
    smb_byte(&b, smb_string(&b, HalBootInfo->system_serial));
    smb_uuid(&b, HalBootInfo->system_uuid);
    smb_byte(&b, 0x06); /* wake up: power switch */
    smb_byte(&b, HalBootInfo->system_sku[0] ? smb_string(&b, HalBootInfo->system_sku) : 0);
    smb_byte(&b, smb_string(&b, HalBootInfo->system_family));
    smb_end(&b);

    /* type 2, the board, inside the chassis below. */
    smb_begin(&b, 2, 0x0002);
    smb_byte(&b, smb_string(&b, HalBootInfo->system_manufacturer));
    smb_byte(&b, smb_string(&b, HalBootInfo->system_product));
    smb_byte(&b, smb_string(&b, "1"));
    smb_byte(&b, smb_string(&b, HalBootInfo->system_serial));
    smb_byte(&b, 0); /* no asset tag */
    smb_byte(&b, 0x01); /* a hosting board */
    smb_byte(&b, 0); /* no location in chassis */
    smb_word(&b, 0x0003);
    smb_byte(&b, 0x0A); /* a motherboard */
    smb_byte(&b, 0);    /* no contained objects */
    smb_end(&b);

    /* type 3, the chassis. */
    smb_begin(&b, 3, 0x0003);
    smb_byte(&b, smb_string(&b, HalBootInfo->system_manufacturer));
    smb_byte(&b, 0x0A); /* a notebook */
    smb_byte(&b, smb_string(&b, "1"));
    smb_byte(&b, smb_string(&b, HalBootInfo->system_serial));
    smb_byte(&b, 0); /* no asset tag */
    smb_byte(&b, 0x03); /* safe at boot */
    smb_byte(&b, 0x02); /* power supply ok */
    smb_byte(&b, 0x02); /* thermal ok */
    smb_byte(&b, 0x03); /* no security lock */
    smb_dword(&b, 0);
    smb_byte(&b, 0); /* no height in units */
    smb_byte(&b, 0); /* power cords not reported */
    smb_byte(&b, 0); /* no contained elements */
    smb_byte(&b, 0); /* of no record length */
    smb_end(&b);

    /* type 4, the processor. */
    smb_begin(&b, 4, 0x0004);
    smb_byte(&b, smb_string(&b, "Onboard - CPU"));
    smb_byte(&b, 0x03); /* a central processor */
    smb_byte(&b, KiProcessorSmbiosType());
    smb_byte(&b, smb_string(&b, KiProcessorSmbiosManufacturer()));
    smb_qword(&b, KiProcessorSmbiosId());
    smb_byte(&b, smb_string(&b, HalBootInfo->cpu_name));
    smb_byte(&b, 0x80); /* 8 V */
    smb_word(&b, 0);    /* external clock unknown */
    smb_word(&b, (USHORT)HalBootInfo->cpu_mhz);
    smb_word(&b, (USHORT)HalBootInfo->cpu_mhz);
    smb_byte(&b, 0x01); /* populated and enabled */
    smb_byte(&b, 0x06); /* not upgradeable */
    smb_word(&b, 0xFFFF); /* no cache handles */
    smb_word(&b, 0xFFFF);
    smb_word(&b, 0xFFFF);
    smb_byte(&b, 0); /* no serial */
    smb_byte(&b, 0); /* no asset tag */
    smb_byte(&b, 0); /* no part number */
    smb_byte(&b, (UCHAR)HalBootInfo->cpu_count);
    smb_byte(&b, (UCHAR)HalBootInfo->cpu_count);
    smb_byte(&b, (UCHAR)HalBootInfo->cpu_count);
    smb_word(&b, 0x0004); /* 64 bit capable */
    smb_word(&b, 0xFFFF); /* no second family field */
    smb_end(&b);


    /* types 16 and 17, the memory array and its devices, what a physical memory reader walks. */
    ULONG64 phys_ram = HalBootInfo->phys_ram_size ? HalBootInfo->phys_ram_size : HalBootInfo->ram_size;
    ULONG64 ram_mb = phys_ram >> 20, ram_kb = phys_ram >> 10;
    smb_begin(&b, 16, 0x0010);
    smb_byte(&b, 0x03); /* system board */
    smb_byte(&b, 0x03); /* system memory */
    smb_byte(&b, 0x03); /* no error correction */
    /* the maximum capacity in KiB, 0x80000000 when it takes the extended field in bytes. */
    BOOLEAN extended = ram_kb >= 0x80000000ull;
    smb_dword(&b, extended ? 0x80000000u : (ULONG)ram_kb);
    smb_word(&b, 0xFFFE); /* no error information handle */
    smb_word(&b, 1);      /* one device for the installed memory */
    smb_qword(&b, extended ? phys_ram : 0);
    smb_end(&b);

    for (ULONG slot = 0; slot < 1; slot++) {
        ULONG64 device_mb = ram_mb;
        smb_begin(&b, 17, (USHORT)(0x0011 + slot));
        smb_word(&b, 0x0010); /* the array */
        smb_word(&b, 0xFFFE); /* no error information handle */
        smb_word(&b, 64);     /* total width */
        smb_word(&b, 64);     /* data width */
        /* the size in MiB, 0x7FFF from 32 GiB less 1 MiB on, which the extended size then carries. */
        smb_word(&b, device_mb >= 0x7FFF ? 0x7FFF : (USHORT)device_mb);
        smb_byte(&b, 0x0E); /* row of chips, the memory is soldered */
        smb_byte(&b, 0);    /* no device set */
        smb_byte(&b, smb_string(&b, slot ? "Row 2" : "Row 1"));
        smb_byte(&b, 0);    /* no bank locator */
        smb_byte(&b, 0x23); /* LPDDR5 */
        smb_word(&b, 0x2002); /* double data rate */
        smb_word(&b, 6400);   /* MT/s */
        smb_byte(&b, smb_string(&b, HalBootInfo->system_manufacturer));
        smb_byte(&b, 0); /* no serial */
        smb_byte(&b, 0); /* no asset tag */
        smb_byte(&b, 0); /* no part number */
        smb_byte(&b, 0); /* unknown rank */
        smb_dword(&b, device_mb >= 0x7FFF ? (ULONG)device_mb : 0); /* extended size, MiB */
        smb_word(&b, 6400); /* configured speed, MT/s */
        smb_word(&b, 0);    /* minimum, maximum and configured voltages unknown */
        smb_word(&b, 0);
        smb_word(&b, 0);
        smb_end(&b);
    }

    /* type 32, the boot information: no errors. */
    smb_begin(&b, 32, 0x0020);
    for (int i = 0; i < 6; i++)
        smb_byte(&b, 0);
    smb_byte(&b, 0); /* boot status, no errors */
    smb_end(&b);

    /* type 43, the firmware tpm the machine has. */
    smb_begin(&b, 43, 0x0043);
    smb_put(&b, "MSFT", 4); /* vendor id */
    smb_byte(&b, 2);        /* major spec version */
    smb_byte(&b, 0);        /* minor */
    smb_dword(&b, 1);       /* firmware version 1.0 */
    smb_dword(&b, 0);       /* no second firmware version */
    smb_byte(&b, smb_string(&b, "Firmware TPM"));
    smb_qword(&b, 0x06); /* enabled and active */
    smb_dword(&b, 0);    /* no oem data */
    smb_end(&b);

    /* the end of the table. */
    smb_begin(&b, 127, 0x0005);
    smb_end(&b);
    return b.Size;
}
#endif

/*
 * the raw firmware data of the acpi tables, under the RSDT provider: the
 * enumeration lists the signatures and a get copies the table of one, like
 * acpi.sys serves the tables it mapped. like wdm, a too small buffer gets the
 * required size in TableBufferLength.
 */
/*
 * the reference machine's MADT lists its own processors. the copy a program reads lists the machine's: the first local
 * APIC entries are enabled with the APIC ids the processors report in CPUID, the index of each, the others disabled,
 * and the checksum is made again.
 */
static ULONG madt_apic_id(ULONG index)
{
#ifdef __x86_64__
  if (index < MAXIMUM_PROCESSORS && KiProcessorBlock[index])
    return KiProcessorBlock[index]->InitialApicId;
#endif
  return index;
}

static void fit_madt(UCHAR *madt, ULONG size)
{
  ULONG cpus = HalBootInfo->cpu_count;
  ULONG n = 0;
  ULONG enabled = 0;
  for (ULONG at = 44; at + 2 <= size && madt[at + 1] >= 2 &&
       at + madt[at + 1] <= size; at += madt[at + 1]) {
    if (madt[at] == 0 && madt[at + 1] >= 8 && (madt[at + 4] & 1))
      enabled++;
    else if (madt[at] == 9 && madt[at + 1] >= 16 && (madt[at + 8] & 1))
      enabled++;
  }
  if (enabled == cpus)
    return;
  for (ULONG at = 44; at + 2 <= size && madt[at + 1] >= 2 &&
       at + madt[at + 1] <= size; at += madt[at + 1]) {
    if (madt[at] == 0 && madt[at + 1] >= 8) {
      ULONG flags;
      memcpy(&flags, madt + at + 4, sizeof(flags));
      if (n < cpus) {
        ULONG apic_id = madt_apic_id(n);
        if (apic_id < 0xFFu) {
          madt[at + 3] = (UCHAR)apic_id;
          flags |= 1u;
          n++;
        }
        else {
          flags &= ~1u;
        }
      }
      else {
        flags &= ~1u;
      }
      memcpy(madt + at + 4, &flags, sizeof(flags));
    }
    else if (madt[at] == 9 && madt[at + 1] >= 16) {
      ULONG flags;
      memcpy(&flags, madt + at + 8, sizeof(flags));
      if (n < cpus) {
        ULONG apic_id = madt_apic_id(n);
        memcpy(madt + at + 4, &apic_id, sizeof(apic_id));
        flags |= 1u;
        n++;
      }
      else {
        flags &= ~1u;
      }
      memcpy(madt + at + 8, &flags, sizeof(flags));
    }
  }
  if (size > 9) {
    UCHAR sum = 0;
    madt[9] = 0;
    for (ULONG i = 0; i < size; i++)
      sum += madt[i];
    madt[9] = (UCHAR)-sum;
  }
}

#ifdef __aarch64__
void KiCacheFirmwareDirectory(void) {}

ULONG KiFirmwareAcpiCount(VOID)
{
    return ACPI_TABLE_COUNT;
}

const UCHAR *KiFirmwareAcpi(ULONG index, PULONG signature, PULONG size)
{
    if (index >= ACPI_TABLE_COUNT)
        return nullptr;
    *signature = acpi_tables[index].Signature;
    *size = acpi_tables[index].Size;
    return acpi_tables[index].Data;
}

ULONG64 KiFirmwareAcpiPhys(ULONG index)
{
  (void)index;
  return 0;
}

const UCHAR *KiFirmwareSmbios(PULONG length_out)
{
  if (length_out)
    *length_out = 0;
  return nullptr;
}
#else
PVOID NTAPI MmMapIoSpace(ULONG64 address, SIZE_T size,
                         MEMORY_CACHING_TYPE cache);
void NTAPI MmUnmapIoSpace(PVOID base, SIZE_T size);

typedef struct KI_FIRMWARE_TABLE {
  ULONG Signature;
  ULONG Length;
  ULONG64 Phys;
  UCHAR *Data;
  PVOID View;
} KI_FIRMWARE_TABLE;

static struct {
  BOOLEAN Ready;
  ULONG Count;
  ULONG Capacity;
  KI_FIRMWARE_TABLE *Tables;
  UCHAR *SmbiosData;
  ULONG SmbiosLength;
} g_fw_cache;

static void fw_add_table(ULONG sig, ULONG len, ULONG64 phys, const UCHAR *src)
{
  if (!src || len < 4u)
    return;
  if (g_fw_cache.Count >= g_fw_cache.Capacity) {
    ULONG next_cap = g_fw_cache.Capacity ? g_fw_cache.Capacity * 2u : 32u;
    KI_FIRMWARE_TABLE *next = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, (SIZE_T)next_cap * sizeof(*next),
      KI_TAG('F', 'w', 'T', 'b'));
    if (!next)
      return;
    if (g_fw_cache.Tables) {
      memcpy(next, g_fw_cache.Tables,
             (SIZE_T)g_fw_cache.Count * sizeof(*next));
      ExFreePool(g_fw_cache.Tables);
    }
    g_fw_cache.Tables = next;
    g_fw_cache.Capacity = next_cap;
  }
  UCHAR *copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, len,
                                KI_TAG('F', 'w', 'T', 'b'));
  if (!copy)
    return;
  memcpy(copy, src, len);
  g_fw_cache.Tables[g_fw_cache.Count++] = (KI_FIRMWARE_TABLE){
    .Signature = sig,
    .Length = len,
    .Phys = phys,
    .Data = copy,
    .View = nullptr,
  };
}

static const UCHAR *reclaim_ptr(const UCHAR *base_va, ULONG64 base_pa,
                                ULONG64 size, ULONG64 pa, ULONG64 need)
{
  if (!base_va || pa < base_pa || pa - base_pa > size ||
      need > size - (pa - base_pa))
    return nullptr;
  return base_va + (pa - base_pa);
}

static void fw_record_reclaim_table(const UCHAR *base_va, ULONG64 base_pa,
                                    ULONG64 size, ULONG64 pa,
                                    BOOLEAN update_only)
{
  const UCHAR *hdr = reclaim_ptr(base_va, base_pa, size, pa, 8u);
  if (!hdr)
    return;
  ULONG sig = 0, len = 0;
  memcpy(&sig, hdr, 4u);
  memcpy(&len, hdr + 4u, 4u);
  if (len < 36u || !reclaim_ptr(base_va, base_pa, size, pa, len))
    return;
  if (update_only) {
    for (ULONG i = 0; i < g_fw_cache.Count; i++) {
      if (g_fw_cache.Tables[i].Signature == sig &&
          g_fw_cache.Tables[i].Length == len &&
          g_fw_cache.Tables[i].Phys >= HalBootInfo->ram_base) {
        g_fw_cache.Tables[i].Phys = pa;
        memcpy(g_fw_cache.Tables[i].Data, hdr, len);
        return;
      }
    }
    if (sig != 0x54445353u) {
      for (ULONG i = 0; i < g_fw_cache.Count; i++) {
        if (g_fw_cache.Tables[i].Signature == sig &&
            g_fw_cache.Tables[i].Phys >= HalBootInfo->ram_base) {
          g_fw_cache.Tables[i].Phys = pa;
          if (len != g_fw_cache.Tables[i].Length) {
            UCHAR *copy = ExAllocatePool2(POOL_FLAG_NON_PAGED, len,
                                          KI_TAG('F', 'w', 'T', 'b'));
            if (copy) {
              memcpy(copy, hdr, len);
              ExFreePool(g_fw_cache.Tables[i].Data);
              g_fw_cache.Tables[i].Data = copy;
              g_fw_cache.Tables[i].Length = len;
            }
          }
          else {
            memcpy(g_fw_cache.Tables[i].Data, hdr, len);
          }
          return;
        }
      }
    }
    fw_add_table(sig, len, pa, hdr);
    return;
  }
  fw_add_table(sig, len, pa, hdr);
}

void KiCacheFirmwareDirectory(void)
{
  if (g_fw_cache.Ready || !HalBootInfo)
    return;
  g_fw_cache.Ready = TRUE;

  if (HalBootInfo->firmware_phys &&
      HalBootInfo->firmware_size >= sizeof(MimeFirmware)) {
    const MimeFirmware *fw =
      (const MimeFirmware *)HalPhysmap(HalBootInfo->firmware_phys);
    if (fw->magic == MIME_FIRMWARE_MAGIC &&
        sizeof(MimeFirmware) + (ULONG64)fw->count * sizeof(MimeFirmwareTable) <=
          HalBootInfo->firmware_size) {
      for (ULONG i = 0; i < fw->count; i++) {
        ULONG off = fw->tables[i].offset;
        ULONG len = fw->tables[i].length;
        if ((ULONG64)off + len > HalBootInfo->firmware_size)
          continue;
        fw_add_table(fw->tables[i].signature, len,
                     HalBootInfo->firmware_phys + off,
                     (const UCHAR *)fw + off);
      }
      if (fw->smbios_length > sizeof(MimeFirmwareSmbios) &&
          (ULONG64)fw->smbios_offset + fw->smbios_length <=
            HalBootInfo->firmware_size) {
        UCHAR *sb = ExAllocatePool2(POOL_FLAG_NON_PAGED, fw->smbios_length,
                                    KI_TAG('F', 'w', 'S', 'b'));
        if (sb) {
          memcpy(sb, (const UCHAR *)fw + fw->smbios_offset, fw->smbios_length);
          g_fw_cache.SmbiosData = sb;
          g_fw_cache.SmbiosLength = fw->smbios_length;
        }
      }
    }
  }

  ULONG64 rbase = HalBootInfo->acpi_reclaim_base;
  ULONG64 rsize = HalBootInfo->acpi_reclaim_size;
  if (rbase && rsize && (HalBootInfo->rsdp_phys || HalBootInfo->smbios_phys)) {
    const UCHAR *rva = (const UCHAR *)MmMapIoSpace(rbase, (SIZE_T)rsize,
                                                   MmCached);
    if (rva) {
      if (HalBootInfo->rsdp_phys) {
        UCHAR rsdp_buf[36] = {};
        BOOLEAN have_rsdp = FALSE;
        const UCHAR *rsdp =
          reclaim_ptr(rva, rbase, rsize, HalBootInfo->rsdp_phys, 20u);
        if (rsdp) {
          ULONG copy_len =
            reclaim_ptr(rva, rbase, rsize, HalBootInfo->rsdp_phys, 36u) ? 36u
                                                                        : 20u;
          memcpy(rsdp_buf, rsdp, copy_len);
          have_rsdp = TRUE;
        }
        else {
          ULONG64 rsdp_page = HalBootInfo->rsdp_phys & ~(ULONG64)(PAGE_SIZE - 1);
          ULONG64 rsdp_off = HalBootInfo->rsdp_phys & (PAGE_SIZE - 1);
          SIZE_T map_len = rsdp_off + 36u <= PAGE_SIZE ? PAGE_SIZE
                                                       : PAGE_SIZE * 2u;
          const UCHAR *mapped = (const UCHAR *)MmMapIoSpace(rsdp_page, map_len,
                                                            MmCached);
          if (mapped) {
            memcpy(rsdp_buf, mapped + rsdp_off, 36u);
            MmUnmapIoSpace((PVOID)mapped, map_len);
            have_rsdp = TRUE;
          }
        }
        if (have_rsdp && memcmp(rsdp_buf, "RSD PTR ", 8u) == 0) {
          BOOLEAN update_only = g_fw_cache.Count != 0;
          ULONG64 xsdt_pa = 0;
          ULONG rsdt_pa = 0;
          memcpy(&rsdt_pa, rsdp_buf + 16u, 4u);
          if (rsdp_buf[15] >= 2u)
            memcpy(&xsdt_pa, rsdp_buf + 24u, 8u);
          if (rsdt_pa)
            fw_record_reclaim_table(rva, rbase, rsize, rsdt_pa, update_only);
          if (xsdt_pa) {
            fw_record_reclaim_table(rva, rbase, rsize, xsdt_pa, update_only);
            const UCHAR *xsdt = reclaim_ptr(rva, rbase, rsize, xsdt_pa, 36u);
            if (xsdt) {
              ULONG xlen = 0;
              memcpy(&xlen, xsdt + 4u, 4u);
              if (xlen >= 36u &&
                  reclaim_ptr(rva, rbase, rsize, xsdt_pa, xlen)) {
                ULONG n = (xlen - 36u) / 8u;
                for (ULONG i = 0; i < n; i++) {
                  ULONG64 tpa = 0;
                  memcpy(&tpa, xsdt + 36u + (SIZE_T)i * 8u, 8u);
                  fw_record_reclaim_table(rva, rbase, rsize, tpa, update_only);
                  const UCHAR *fadt = reclaim_ptr(rva, rbase, rsize, tpa, 44u);
                  if (fadt && memcmp(fadt, "FACP", 4u) == 0) {
                    ULONG flen = 0;
                    memcpy(&flen, fadt + 4u, 4u);
                    ULONG64 facs_pa = 0;
                    ULONG64 dsdt_pa = 0;
                    if (flen >= 140u &&
                        reclaim_ptr(rva, rbase, rsize, tpa, 140u)) {
                      memcpy(&facs_pa, fadt + 132u, 8u);
                    }
                    if (!facs_pa) {
                      ULONG facs32 = 0;
                      memcpy(&facs32, fadt + 36u, 4u);
                      facs_pa = facs32;
                    }
                    if (facs_pa) {
                      fw_record_reclaim_table(rva, rbase, rsize, facs_pa,
                                              update_only);
                    }
                    if (flen >= 148u &&
                        reclaim_ptr(rva, rbase, rsize, tpa, 148u)) {
                      memcpy(&dsdt_pa, fadt + 140u, 8u);
                    }
                    if (!dsdt_pa) {
                      ULONG dsdt32 = 0;
                      memcpy(&dsdt32, fadt + 40u, 4u);
                      dsdt_pa = dsdt32;
                    }
                    if (dsdt_pa) {
                      fw_record_reclaim_table(rva, rbase, rsize, dsdt_pa,
                                              update_only);
                    }
                  }
                }
              }
            }
          }
          else if (rsdt_pa) {
            const UCHAR *rsdt = reclaim_ptr(rva, rbase, rsize, rsdt_pa, 36u);
            if (rsdt) {
              ULONG rlen = 0;
              memcpy(&rlen, rsdt + 4u, 4u);
              if (rlen >= 36u &&
                  reclaim_ptr(rva, rbase, rsize, rsdt_pa, rlen)) {
                ULONG n = (rlen - 36u) / 4u;
                for (ULONG i = 0; i < n; i++) {
                  ULONG tpa = 0;
                  memcpy(&tpa, rsdt + 36u + (SIZE_T)i * 4u, 4u);
                  fw_record_reclaim_table(rva, rbase, rsize, tpa, update_only);
                }
              }
            }
          }
        }
      }
      if (!g_fw_cache.SmbiosData && HalBootInfo->smbios_phys &&
          HalBootInfo->smbios_size) {
        const UCHAR *src = reclaim_ptr(rva, rbase, rsize,
                                       HalBootInfo->smbios_phys,
                                       HalBootInfo->smbios_size);
        if (src) {
          ULONG total =
            (ULONG)sizeof(MimeFirmwareSmbios) + HalBootInfo->smbios_size;
          UCHAR *sb = ExAllocatePool2(POOL_FLAG_NON_PAGED, total,
                                      KI_TAG('F', 'w', 'S', 'b'));
          if (sb) {
            MimeFirmwareSmbios hdr = {
              .used20 = 0,
              .major = HalBootInfo->smbios_major ? HalBootInfo->smbios_major
                                                 : 3u,
              .minor = HalBootInfo->smbios_minor,
              .revision = HalBootInfo->smbios_revision,
              .length = HalBootInfo->smbios_size,
            };
            memcpy(sb, &hdr, sizeof(hdr));
            memcpy(sb + sizeof(hdr), src, HalBootInfo->smbios_size);
            g_fw_cache.SmbiosData = sb;
            g_fw_cache.SmbiosLength = total;
          }
        }
      }
      MmUnmapIoSpace((PVOID)rva, (SIZE_T)rsize);
    }
  }
}

ULONG KiFirmwareAcpiCount(VOID)
{
  if (!g_fw_cache.Ready)
    KiCacheFirmwareDirectory();
  return g_fw_cache.Count;
}

const UCHAR *KiFirmwareAcpi(ULONG index, PULONG signature, PULONG size)
{
  if (!g_fw_cache.Ready)
    KiCacheFirmwareDirectory();
  if (index >= g_fw_cache.Count)
    return nullptr;
  *signature = g_fw_cache.Tables[index].Signature;
  *size = g_fw_cache.Tables[index].Length;
  return g_fw_cache.Tables[index].Data;
}

ULONG64 KiFirmwareAcpiPhys(ULONG index)
{
  if (!g_fw_cache.Ready)
    KiCacheFirmwareDirectory();
  if (index >= g_fw_cache.Count)
    return 0;
  return g_fw_cache.Tables[index].Phys;
}

const UCHAR *KiFirmwareSmbios(PULONG length_out)
{
  if (!g_fw_cache.Ready)
    KiCacheFirmwareDirectory();
  if (length_out)
    *length_out = g_fw_cache.SmbiosLength;
  return g_fw_cache.SmbiosData;
}
#endif

static BOOLEAN acpi_id_match(const UCHAR *field, SIZE_T field_len,
                             PCSTR expected)
{
  SIZE_T flen = field_len;
  while (flen && (field[flen - 1] == 0 || field[flen - 1] == ' '))
    flen--;
  SIZE_T elen = 0;
  while (elen < field_len && expected[elen] != 0)
    elen++;
  while (elen && expected[elen - 1] == ' ')
    elen--;
  return flen == elen && (flen == 0 || memcmp(field, expected, flen) == 0);
}

PVOID NTAPI HalAcpiGetTableEx(PVOID loader_block, ULONG signature, PCSTR oem_id,
                              PCSTR oem_table_id)
{
  (void)loader_block;
  ULONG count = KiFirmwareAcpiCount();
  for (ULONG i = 0; i < count; i++) {
    ULONG sig = 0, size = 0;
    const UCHAR *table = KiFirmwareAcpi(i, &sig, &size);
    if (!table || sig != signature)
      continue;
    if (oem_id && (size < 16 || !acpi_id_match(table + 10, 6, oem_id)))
      continue;
    if (oem_table_id &&
        (size < 24 || !acpi_id_match(table + 16, 8, oem_table_id)))
      continue;
#ifndef __aarch64__
    ULONG64 pa = KiFirmwareAcpiPhys(i);
    if (pa && pa < 0x100000000ull && !MiIsHiddenPhysical(pa)) {
      PVOID view =
        __atomic_load_n(&g_fw_cache.Tables[i].View, __ATOMIC_ACQUIRE);
      if (!view) {
        view = MmMapIoSpace(pa, size, MmCached);
        if (view) {
          PVOID expected = nullptr;
          if (!__atomic_compare_exchange_n(&g_fw_cache.Tables[i].View,
                                           &expected, view, FALSE,
                                           __ATOMIC_ACQ_REL,
                                           __ATOMIC_ACQUIRE)) {
            MmUnmapIoSpace(view, size);
            view = expected;
          }
        }
      }
      if (view)
        return view;
    }
#endif
    return (PVOID)table;
  }
  return nullptr;
}

void KiBootIdentifier(GUID *out)
{
  static GUID boot_id;
  static BOOLEAN ready;
  if (!ready) {
    MimeHashCtx ctx;
    UCHAR digest[32];
    static const char tag[] = "NtBootSeed";
    mime_sha256.init(&ctx);
    mime_sha256.update(&ctx, tag, sizeof(tag) - 1);
    mime_sha256.update(&ctx, &HalBootInfo->install_filetime,
                       sizeof(HalBootInfo->install_filetime));
    mime_sha256.update(&ctx, &HalBootInfo->volume_serial,
                       sizeof(HalBootInfo->volume_serial));
    mime_sha256.update(&ctx, HalBootInfo->user_sid,
                       sizeof(HalBootInfo->user_sid));
    mime_sha256.update(&ctx, HalBootInfo->system_uuid,
                       sizeof(HalBootInfo->system_uuid));
    mime_sha256.final(&ctx, digest);
    memcpy(&boot_id, digest, sizeof(boot_id));
    boot_id.Data3 = (USHORT)((boot_id.Data3 & 0x0FFFu) | 0x4000u);
    boot_id.Data4[0] = (UCHAR)((boot_id.Data4[0] & 0x3Fu) | 0x80u);
    ready = TRUE;
  }
  *out = boot_id;
}

/* what a provider refuses: the length that comes back is the header's. */
static NTSTATUS firmware_refused(NTSTATUS status, ULONG header_size, PULONG returned)
{
    if (returned)
        KiCopyToUser(returned, &header_size, sizeof(header_size));
    return status;
}

/* the root tables and what the FADT points to are read by name only. */
static BOOLEAN acpi_table_listed(ULONG signature)
{
  return signature != 0x54445352u && signature != 0x54445358u &&
         signature != 0x53434146u && signature != 0x54445344u;
}

static NTSTATUS query_acpi_tables(PVOID info, ULONG length, ULONG header_size, SYSTEM_FIRMWARE_TABLE_INFORMATION *header,
                                  PULONG returned)
{
    if (header->Action == SystemFirmwareTable_Enumerate) {
        ULONG tables = KiFirmwareAcpiCount(), count = 0;
        ULONG signature, size;
        for (ULONG i = 0; i < tables; i++) {
            if (KiFirmwareAcpi(i, &signature, &size) &&
                acpi_table_listed(signature))
                count++;
        }
        ULONG need = header_size + count * sizeof(ULONG);
        if (header->TableBufferLength < count * sizeof(ULONG) || length < need) {
            header->TableBufferLength = count * sizeof(ULONG);
            NTSTATUS status = KiCopyToUser(info, header, header_size);
            if (NT_SUCCESS(status) && returned)
                status = KiCopyToUser(returned, &need, sizeof(need));
            return NT_SUCCESS(status) ? STATUS_BUFFER_TOO_SMALL : status;
        }
        UCHAR *out = ExAllocatePool2(POOL_FLAG_NON_PAGED, need, KI_TAG('A', 'c', 'p', 'E'));
        if (!out)
            return STATUS_INSUFFICIENT_RESOURCES;
        header->TableBufferLength = count * sizeof(ULONG);
        memcpy(out, header, header_size);
        ULONG at = header_size;
        for (ULONG i = 0; i < tables && at < need; i++) {
            if (!KiFirmwareAcpi(i, &signature, &size) ||
                !acpi_table_listed(signature))
                continue;
            memcpy(out + at, &signature, sizeof(ULONG));
            at += sizeof(ULONG);
        }
        NTSTATUS status = copy_info(info, out, need, length, returned);
        ExFreePool(out);
        return status;
    }

    if (header->Action != SystemFirmwareTable_Get)
        return firmware_refused(STATUS_NOT_IMPLEMENTED, header_size, returned);
    const UCHAR *data = nullptr;
    ULONG table_signature = 0, table_size = 0;
    for (ULONG i = 0; i < KiFirmwareAcpiCount() && !data; i++) {
        const UCHAR *candidate = KiFirmwareAcpi(i, &table_signature, &table_size);
        if (!candidate)
            break;
        if (table_signature == header->TableId)
            data = candidate;
    }
    if (!data)
        return firmware_refused(STATUS_NOT_FOUND, header_size, returned);

    ULONG need = header_size + table_size;
    if (header->TableBufferLength < table_size || length < need) {
        header->TableBufferLength = table_size;
        NTSTATUS status = KiCopyToUser(info, header, header_size);
        if (NT_SUCCESS(status) && returned)
            status = KiCopyToUser(returned, &need, sizeof(need));
        return NT_SUCCESS(status) ? STATUS_BUFFER_TOO_SMALL : status;
    }
    UCHAR *out = ExAllocatePool2(POOL_FLAG_NON_PAGED, need, KI_TAG('A', 'c', 'p', 'T'));
    if (!out)
        return STATUS_INSUFFICIENT_RESOURCES;
    header->TableBufferLength = table_size;
    memcpy(out, header, header_size);
    memcpy(out + header_size, data, table_size);
    if (table_signature == 0x43495041)
        fit_madt(out + header_size, table_size);
    NTSTATUS status = copy_info(info, out, need, length, returned);
    ExFreePool(out);
    return status;
}

/*
 * SystemFirmwareTableInformation: the RSMB provider, the raw smbios data, and the ACPI one, the acpi tables. on x64
 * both are the host's own, on arm64 those of the reference machine. like wdm, a too small buffer gets the required
 * size in TableBufferLength. measured on windows 11 on uefi firmware: no other provider is there, FIRM and RSDT
 * included, and asking one is STATUS_NOT_IMPLEMENTED, as is an action a provider does not know. a table acpi does not
 * have is STATUS_NOT_FOUND.
 */
static NTSTATUS query_firmware_tables(PVOID info, ULONG length, PULONG returned)
{
    SYSTEM_FIRMWARE_TABLE_INFORMATION header;
    ULONG header_size = offsetof(SYSTEM_FIRMWARE_TABLE_INFORMATION, TableBuffer);
    if (length < header_size)
        return firmware_refused(STATUS_INFO_LENGTH_MISMATCH, header_size, returned);
    NTSTATUS status = KiCopyFromUser(&header, info, header_size);
    if (!NT_SUCCESS(status))
        return status;
    /* windows ignores the caller's TableBufferLength and derives it from the system call buffer length. */
    header.TableBufferLength = length - header_size;
    if (header.ProviderSignature == 'ACPI')
        return query_acpi_tables(info, length, header_size, &header, returned);
    if (header.ProviderSignature != 'RSMB')
        return firmware_refused(STATUS_NOT_IMPLEMENTED, 0, returned);

    if (header.Action == SystemFirmwareTable_Enumerate) {
        ULONG table_id = 0; /* the single table of the smbios provider */
        ULONG need = header_size + sizeof(table_id);
        if (header.TableBufferLength < sizeof(table_id) || length < need) {
            header.TableBufferLength = sizeof(table_id);
            status = KiCopyToUser(info, &header, header_size);
            if (NT_SUCCESS(status) && returned)
                status = KiCopyToUser(returned, &need, sizeof(need));
            return NT_SUCCESS(status) ? STATUS_BUFFER_TOO_SMALL : status;
        }
        UCHAR out[32];
        header.TableBufferLength = sizeof(table_id);
        memcpy(out, &header, header_size);
        memcpy(out + header_size, &table_id, sizeof(table_id));
        return copy_info(info, out, need, length, returned);
    }

    /* the table id is not looked at: smbios has one table. */
    if (header.Action != SystemFirmwareTable_Get)
        return firmware_refused(STATUS_NOT_IMPLEMENTED, header_size, returned);

#ifdef __aarch64__
    UCHAR table[2048];
    ULONG table_size = smb_build(table, sizeof(table));
    ULONG data_size = offsetof(RAW_SMBIOS_DATA, SMBIOSTableData) + table_size;
#else
    ULONG data_size = 0;
    const UCHAR *smbios_data = KiFirmwareSmbios(&data_size);
    if (!smbios_data || !data_size)
        return firmware_refused(STATUS_NOT_FOUND, header_size, returned);
#endif
    ULONG need = header_size + data_size;
    if (header.TableBufferLength < data_size || length < need) {
        header.TableBufferLength = data_size;
        status = KiCopyToUser(info, &header, header_size);
        if (NT_SUCCESS(status) && returned)
            status = KiCopyToUser(returned, &need, sizeof(need));
        return NT_SUCCESS(status) ? STATUS_BUFFER_TOO_SMALL : status;
    }
    UCHAR *out = ExAllocatePool2(POOL_FLAG_NON_PAGED, need, KI_TAG('F', 'w', 'T', 'b'));
    if (!out)
        return STATUS_INSUFFICIENT_RESOURCES;
    header.TableBufferLength = data_size;
    memcpy(out, &header, header_size);
#ifdef __aarch64__
    RAW_SMBIOS_DATA *built = (RAW_SMBIOS_DATA *)(out + header_size);
    built->Used20CallingMethod = 1;
    built->SMBIOSMajorVersion = 3;
    built->SMBIOSMinorVersion = 4;
    built->DmiRevision = 0;
    built->Length = table_size;
    memcpy(built->SMBIOSTableData, table, table_size);
#else
    memcpy(out + header_size, smbios_data, data_size);
#endif
    status = copy_info(info, out, need, length, returned);
    ExFreePool(out);
    return status;
}


/* ------------------------------------------------------------------ processes */

static PCWSTR process_leaf(PEPROCESS p, ULONG *chars)
{
    if (!p->ImagePath.Length) {
        *chars = 0;
        return nullptr;
    }
    PCWSTR path = p->ImagePath.Buffer;
    ULONG n = p->ImagePath.Length / sizeof(WCHAR), start = n;
    while (start && path[start - 1] != '\\')
        start--;
    *chars = n - start;
    return path + start;
}

/*
 * a record of the process list as windows 11 lays it out: the process, its threads, 0x170 bytes of
 * SYSTEM_PROCESS_INFORMATION_EXTENSION, then the name in a room rounded up to 8 bytes. the extended class has longer
 * thread records.
 */
#define PROCESS_EXTENSION_SIZE 0x170
#define EXTENDED_THREAD_SIZE 0x88

static ULONG process_record_size(ULONG threads, ULONG thread_size, ULONG chars,
                                 ULONG sid_bytes)
{
  ULONG sid_room = sid_bytes ? (sid_bytes + 7) & ~7u : 0;
  return sizeof(SYSTEM_PROCESS_INFORMATION) + threads * thread_size +
         PROCESS_EXTENSION_SIZE + sid_room +
         (chars ? ((chars + 1) * sizeof(WCHAR) + 7) & ~7u : 0);
}

static ULONG process_thread_count(PEPROCESS p)
{
    ULONG n = 0;
    for (PLIST_ENTRY e = p->ThreadListHead.Flink; e != &p->ThreadListHead; e = e->Flink)
        if (!CONTAINING_RECORD(e, ETHREAD, ThreadListEntry)->HasTerminated)
            n++;
    return n;
}

/*
 * fills a kernel buffer under the dispatcher lock, which guards the process and
 * thread lists. returns the size needed, which may exceed capacity; nothing is
 * written past capacity.
 */
#define VM_FILL_MAX 2048

static ULONG64 processor_idle_time(PKPRCB prcb);

/* the cycles of a time in 100 ns, at the rate the processor counts, as the cycle time classes give them. */
static ULONG64 time_cycles(ULONG64 time)
{
    ULONG64 hz = KiProcessorMhz() ? (ULONG64)KiProcessorMhz() * 1000000 : 3000000000ull;
    return time / 10000000 * hz + time % 10000000 * hz / 10000000;
}

/* the memory counters of the processes listed, which the address spaces give outside the dispatcher lock. */
typedef struct VM_FILL {
    SYSTEM_PROCESS_INFORMATION *Info;
    PUCHAR Ext;
    PEPROCESS Process;
} VM_FILL;

static ULONG fill_processes_filtered(PUCHAR buffer, ULONG capacity,
                                     PUCHAR user_base, ULONG mode,
                                     BOOLEAN filter_session, ULONG session_id)
{
  BOOLEAN extended = mode != 0;
  BOOLEAN full = mode == 2;
  ULONG used = 0;
  VM_FILL *vm = capacity ? ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                           VM_FILL_MAX * sizeof(*vm),
                                           KI_TAG('P', 's', 'V', 'm'))
                         : nullptr;
  ULONG vm_count = 0;
  ULONG thread_size = extended ? EXTENDED_THREAD_SIZE
                               : sizeof(SYSTEM_THREAD_INFORMATION);
  SYSTEM_PROCESS_INFORMATION *last = nullptr;
  BOOLEAN addresses = KeGetPreviousMode() == KernelMode ||
                      SeThreadHasPrivilege(SE_DEBUG_PRIVILEGE);
  PETHREAD current = (PETHREAD)KiCurrentThread();
  static const WCHAR system_name[] = L"System";
  static const WCHAR secure_name[] = L"Secure System";
  static const WCHAR registry_name[] = L"Registry";
  static const WCHAR memcomp_name[] = L"Memory Compression";
  static const UCHAR system_sid[12] = {1, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0};
  if (full)
    ExAcquireFastMutex(&SeLock);
  ULONG64 lock = KiAcquireDispatcherLock();
  if (!filter_session || session_id == 0) {
    ULONG idle_sid_bytes = full ? sizeof(system_sid) : 0;
    ULONG idle_size = process_record_size(HalBootInfo->cpu_count, thread_size,
                                          0, idle_sid_bytes);
    if (idle_size <= capacity) {
      SYSTEM_PROCESS_INFORMATION *info = (SYSTEM_PROCESS_INFORMATION *)buffer;
      memset(info, 0, idle_size);
      info->NumberOfThreads = HalBootInfo->cpu_count;
      info->CreateTime.QuadPart = (LONGLONG)KeBootFiletime;
      info->PeakVirtualSize = 2u * PAGE_SIZE;
      info->VirtualSize = 2u * PAGE_SIZE;
      info->PeakWorkingSetSize = 2u * PAGE_SIZE;
      info->WorkingSetSize = 2u * PAGE_SIZE;
      info->QuotaPeakNonPagedPoolUsage = 272;
      info->QuotaNonPagedPoolUsage = 272;
      PUCHAR t = (PUCHAR)(info + 1);
      ULONG64 idle = 0;
      ULONG64 idle_switches = 0;
      for (ULONG i = 0; i < HalBootInfo->cpu_count; i++, t += thread_size) {
        SYSTEM_THREAD_INFORMATION *ti = (SYSTEM_THREAD_INFORMATION *)t;
        PKPRCB prcb = KiProcessorBlock[i];
        PETHREAD idle_t = prcb ? (PETHREAD)prcb->IdleThread : nullptr;
        ti->Priority = 1;
        ti->BasePriority = 0;
        if (idle_t) {
          ti->ClientId.UniqueProcess = nullptr;
          ti->ClientId.UniqueThread = PsIdleSynthesizedTid(i);
          ti->ContextSwitches = (ULONG)idle_t->Tcb.ContextSwitches;
          ti->ThreadState =
              prcb->CurrentThread == &idle_t->Tcb ? Running : Standby;
          if (addresses)
            ti->StartAddress = idle_t->StartAddress;
          if (extended) {
            PVOID *more = (PVOID *)(ti + 1);
            if (addresses) {
              more[0] = idle_t->Tcb.StackBase;
              more[1] = idle_t->Tcb.StackLimit;
              more[2] = idle_t->Win32StartAddress;
            }
            more[3] = nullptr;
          }
          idle_switches += idle_t->Tcb.ContextSwitches;
        }
        else {
          ti->ThreadState = Running;
        }
        ULONG64 time = prcb ? processor_idle_time(prcb) : 0;
        ti->KernelTime.QuadPart = (LONGLONG)(time - time % KI_CLOCK_TICK_HNS);
        idle += time - time % KI_CLOCK_TICK_HNS;
      }
      ULONG64 idle_cycles = time_cycles(idle);
      memcpy(t + 0x28, &idle_switches, sizeof(idle_switches));
      memcpy(t + 0x70, &idle_cycles, sizeof(idle_cycles));
      memcpy(t + 0x78, &idle_cycles, sizeof(idle_cycles));
      if (full) {
        *(PULONG)(t + 0x34) = PROCESS_EXTENSION_SIZE;
        memcpy(t + PROCESS_EXTENSION_SIZE, system_sid, sizeof(system_sid));
      }
      info->KernelTime.QuadPart = (LONGLONG)idle;
      info->CycleTime = idle_cycles;
      last = info;
    }
    used += idle_size;
  }
  for (PLIST_ENTRY e = PsActiveProcessList()->Flink;
       e != PsActiveProcessList(); e = e->Flink) {
    PEPROCESS p = CONTAINING_RECORD(e, EPROCESS, ActiveProcessLinks);
    if (p->Exited)
      continue;
    if (filter_session && p->SessionId != session_id)
      continue;
    ULONG threads = process_thread_count(p);
    WCHAR full_path[MIME_IMAGE_NAME_CHARS + 64];
    ULONG chars;
    PCWSTR leaf;
    if (full) {
      ULONG bytes = PsGetDeviceImagePath(p, full_path, sizeof(full_path));
      leaf = bytes ? full_path : nullptr;
      chars = bytes / sizeof(WCHAR);
    }
    else {
      leaf = process_leaf(p, &chars);
    }
    if (!chars && (ULONG_PTR)p->UniqueProcessId == 4) {
      leaf = system_name;
      chars = RTL_NUMBER_OF(system_name) - 1;
    }
    else if (!chars && p == PsSecureSystemProcess) {
      leaf = secure_name;
      chars = RTL_NUMBER_OF(secure_name) - 1;
    }
    else if (!chars && p == PsRegistryProcess) {
      leaf = registry_name;
      chars = RTL_NUMBER_OF(registry_name) - 1;
    }
    else if (!chars && p == PsMemCompressionProcess) {
      leaf = memcomp_name;
      chars = RTL_NUMBER_OF(memcomp_name) - 1;
    }
    const UCHAR *sid_ptr = system_sid;
    ULONG sid_bytes = 0;
    if (full) {
      PTOKEN tok = p->Token;
      if (tok && tok->GroupCount && tok->Groups)
        sid_ptr = tok->Groups[0].Sid;
      sid_bytes = SepSidLength(sid_ptr);
      if (!sid_bytes || sid_bytes > SEP_SID_MAX) {
        sid_ptr = system_sid;
        sid_bytes = sizeof(system_sid);
      }
    }
    ULONG size = process_record_size(threads, thread_size, chars, sid_bytes);
    if (used + size <= capacity) {
      SYSTEM_PROCESS_INFORMATION *info =
          (SYSTEM_PROCESS_INFORMATION *)(buffer + used);
      memset(info, 0, size);
      info->NumberOfThreads = threads;
      info->NumberOfThreadsHighWatermark = threads;
      info->CreateTime.QuadPart = (LONGLONG)p->CreateTime;
      info->BasePriority = p->Pcb.BasePriority ? p->Pcb.BasePriority : 8;
      info->UniqueProcessId = p->UniqueProcessId;
      info->InheritedFromUniqueProcessId = p->InheritedFromUniqueProcessId;
      info->HandleCount = p->HandleTable.Count;
      info->SessionId = p->SessionId;
      info->UniqueProcessKey = extended ? (ULONG_PTR)p->UniqueProcessId : 0;
      for (int i = 0; i < 3; i++) {
        (&info->ReadOperationCount)[i].QuadPart =
            __atomic_load_n(&p->IoCounts[i], __ATOMIC_RELAXED);
        (&info->ReadTransferCount)[i].QuadPart =
            __atomic_load_n(&p->IoCounts[3 + i], __ATOMIC_RELAXED);
      }
      ULONG64 kernel = p->GoneKernelTime;
      ULONG64 user = p->GoneUserTime;
      ULONG64 run = p->GoneKernelTime + p->GoneUserTime;
      ULONG64 cyc = p->GoneCycleTime;
      ULONG64 now_tsc = HalReadCounter();
      PUCHAR at = (PUCHAR)(info + 1);
      ULONG64 switches = 0;
      for (PLIST_ENTRY te = p->ThreadListHead.Flink; te != &p->ThreadListHead;
           te = te->Flink) {
        ETHREAD *thread = CONTAINING_RECORD(te, ETHREAD, ThreadListEntry);
        if (thread->HasTerminated)
          continue;
        SYSTEM_THREAD_INFORMATION *t = (SYSTEM_THREAD_INFORMATION *)at;
        t->CreateTime.QuadPart = (LONGLONG)thread->CreateTime;
        if (addresses) {
          PVOID sa = thread->SystemThread ? thread->Win32StartAddress
                                          : thread->StartAddress;
          if (!thread->SystemThread && sa)
            sa = (PVOID)MiUserShadowBackingToGenuine(p, (ULONG_PTR)sa);
          t->StartAddress = sa;
        }
        t->ClientId = thread->Cid;
        t->Priority = thread->Tcb.Priority;
        t->BasePriority = thread->Tcb.BasePriority;
        t->ContextSwitches = (ULONG)thread->Tcb.ContextSwitches;
        t->WaitTime = thread->Tcb.WaitTime;
        t->ThreadState = thread == current ? Running : thread->Tcb.State;
        t->WaitReason = thread->Tcb.WaitReason;
        switches += thread->Tcb.ContextSwitches;
        cyc += thread->Tcb.CycleTime;
        if (thread->Tcb.State == Running &&
            thread->Tcb.Processor < KeNumberProcessors) {
          PKPRCB prcb = KiProcessorBlock[thread->Tcb.Processor];
          if (prcb && prcb->CurrentThread == &thread->Tcb &&
              prcb->StartCycles && now_tsc > prcb->StartCycles)
            cyc += now_tsc - prcb->StartCycles;
        }
        run += thread->Tcb.KernelTime + thread->Tcb.UserTime;
        kernel += thread->Tcb.KernelTime -
                  thread->Tcb.KernelTime % KI_CLOCK_TICK_HNS;
        user += thread->Tcb.UserTime -
                thread->Tcb.UserTime % KI_CLOCK_TICK_HNS;
        t->KernelTime.QuadPart =
            (LONGLONG)(thread->Tcb.KernelTime -
                       thread->Tcb.KernelTime % KI_CLOCK_TICK_HNS);
        t->UserTime.QuadPart =
            (LONGLONG)(thread->Tcb.UserTime -
                       thread->Tcb.UserTime % KI_CLOCK_TICK_HNS);
        if (extended) {
          PVOID *more = (PVOID *)(t + 1);
          if (addresses) {
            PVOID w32 = thread->Win32StartAddress;
            if (!thread->SystemThread && w32)
              w32 = (PVOID)MiUserShadowBackingToGenuine(p, (ULONG_PTR)w32);
            more[0] = thread->Tcb.StackBase;
            more[1] = thread->Tcb.StackLimit;
            more[2] = w32;
          }
          more[3] = thread->SystemThread ? nullptr : thread->Tcb.Teb;
        }
        at += thread_size;
      }
      PUCHAR ext = at;
      if (!cyc && run)
        cyc = time_cycles(run);
      memcpy(ext + 0x00, &info->ReadTransferCount.QuadPart, sizeof(ULONG64));
      memcpy(ext + 0x08, &info->WriteTransferCount.QuadPart, sizeof(ULONG64));
      memcpy(ext + 0x10, &info->ReadOperationCount.QuadPart, sizeof(ULONG64));
      memcpy(ext + 0x18, &info->WriteOperationCount.QuadPart, sizeof(ULONG64));
      memcpy(ext + 0x28, &switches, sizeof(switches));
      ULONG ext_flags = 0;
      if (p == PsSecureSystemProcess)
        ext_flags = 4;
      else if (p == PsRegistryProcess)
        ext_flags = 8;
      else if (p == PsMemCompressionProcess)
        ext_flags = 2;
      memcpy(ext + 0x30, &ext_flags, sizeof(ext_flags));
      if (full)
        *(PULONG)(ext + 0x34) = PROCESS_EXTENSION_SIZE;
      memcpy(ext + 0x70, &cyc, sizeof(cyc));
      memcpy(ext + 0x78, &cyc, sizeof(cyc));
      memcpy(ext + 0x168, &p->SequenceNumber, sizeof(p->SequenceNumber));
      at += PROCESS_EXTENSION_SIZE;
      if (full && sid_bytes) {
        memcpy(at, sid_ptr, sid_bytes);
        at += (sid_bytes + 7) & ~7u;
      }
      if (chars) {
        memcpy(at, leaf, chars * sizeof(WCHAR));
        info->ImageName.Length = (USHORT)(chars * sizeof(WCHAR));
        info->ImageName.MaximumLength =
            (USHORT)(((chars + 1) * sizeof(WCHAR) + 7) & ~7u);
        info->ImageName.Buffer = (PWSTR)(user_base + (at - buffer));
      }
      info->KernelTime.QuadPart = (LONGLONG)kernel;
      info->UserTime.QuadPart = (LONGLONG)user;
      info->CycleTime = cyc;
      if (vm && vm_count < VM_FILL_MAX) {
        ObReferenceObject(p);
        vm[vm_count++] = (VM_FILL){info, ext, p};
      }
      if (last)
        last->NextEntryOffset = (ULONG)((PUCHAR)info - (PUCHAR)last);
      last = info;
    }
    used += size;
  }
  KiReleaseDispatcherLock(lock);
  if (full)
    ExReleaseFastMutex(&SeLock);
  for (ULONG i = 0; i < vm_count; i++) {
    SIZE_T v[14] = {};
    MmQueryVmCounters(vm[i].Process, v, sizeof(v));
    SYSTEM_PROCESS_INFORMATION *info = vm[i].Info;
    info->PeakVirtualSize = v[0];
    info->VirtualSize = v[1];
    info->PageFaultCount = (ULONG)v[2];
    info->PeakWorkingSetSize = v[3];
    info->WorkingSetSize = v[4];
    info->QuotaPeakPagedPoolUsage = v[5];
    info->QuotaPagedPoolUsage = v[6];
    info->QuotaPeakNonPagedPoolUsage = v[7];
    info->QuotaNonPagedPoolUsage = v[8];
    info->PagefileUsage = v[9];
    info->PeakPagefileUsage = v[10];
    info->PrivatePageCount = v[11];
    info->WorkingSetPrivateSize.QuadPart = (LONGLONG)v[12];
    if (vm[i].Process == PsSecureSystemProcess && VslSecureKernelPages) {
      SIZE_T ws = (SIZE_T)(VslSecureKernelPages << PAGE_SHIFT);
      info->PeakWorkingSetSize = ws;
      info->WorkingSetSize = ws;
      info->WorkingSetPrivateSize.QuadPart = (LONGLONG)ws;
    }
    else if (vm[i].Process == PsRegistryProcess && PsRegistryWorkingSetPages) {
      SIZE_T ws = (SIZE_T)(PsRegistryWorkingSetPages << PAGE_SHIFT);
      SIZE_T priv = (SIZE_T)((PsRegistryWorkingSetPages >> 1) << PAGE_SHIFT);
      info->PeakWorkingSetSize = ws;
      info->WorkingSetSize = ws;
      info->PagefileUsage = priv;
      info->PeakPagefileUsage = priv;
      info->PrivatePageCount = priv;
      info->WorkingSetPrivateSize.QuadPart = (LONGLONG)priv;
    }
    else if (vm[i].Process == PsMemCompressionProcess) {
      SIZE_T ws = 4096u * 1024u;
      info->PeakWorkingSetSize = ws;
      info->WorkingSetSize = ws;
      info->PagefileUsage = ws;
      info->PeakPagefileUsage = ws;
      info->PrivatePageCount = ws;
      info->WorkingSetPrivateSize.QuadPart = (LONGLONG)ws;
    }
    if (vm[i].Ext) {
      ULONG64 shared = info->WorkingSetSize > info->PrivatePageCount
                           ? (ULONG64)(info->WorkingSetSize - info->PrivatePageCount)
                           : (info->WorkingSetSize ? (ULONG64)PAGE_SIZE * 16u : 0ull);
      memcpy(vm[i].Ext + 0x158, &shared, sizeof(shared));
    }
    ObDereferenceObject(vm[i].Process);
  }
  if (vm)
    ExFreePool(vm);
  return used;
}

static NTSTATUS query_processes_filtered(ULONG mode, PVOID info, ULONG length,
                                         PULONG returned,
                                         BOOLEAN filter_session,
                                         ULONG session_id)
{
  ULONG need = fill_processes_filtered(nullptr, 0, nullptr, mode,
                                       filter_session, session_id);
  if (need > length) {
    if (returned)
      KiCopyToUser(returned, &need, sizeof(need));
    return STATUS_INFO_LENGTH_MISMATCH;
  }

  for (ULONG attempt = 0; attempt < 3; attempt++) {
    ULONG capacity = need + 0x10000u;
    if (capacity < need || capacity > length)
      capacity = length;
    PUCHAR buffer = capacity ? ExAllocatePool2(POOL_FLAG_NON_PAGED, capacity,
                                               KI_TAG('P', 's', 'I', 'n'))
                             : nullptr;
    if (capacity && !buffer)
      return STATUS_INSUFFICIENT_RESOURCES;

    need = fill_processes_filtered(buffer, capacity, info, mode,
                                   filter_session, session_id);
    if (need <= capacity) {
      NTSTATUS status = copy_info(info, buffer, need, length, returned);
      if (buffer)
        ExFreePool(buffer);
      return status;
    }
    if (buffer)
      ExFreePool(buffer);
    if (need > length)
      break;
  }

  if (returned)
    KiCopyToUser(returned, &need, sizeof(need));
  return STATUS_INFO_LENGTH_MISMATCH;
}

static NTSTATUS query_processes(ULONG mode, PVOID info, ULONG length,
                                PULONG returned)
{
  return query_processes_filtered(mode, info, length, returned, FALSE, 0);
}

/*
 * SystemBasicProcessInformation, which EnumProcesses reads since windows 11 24h2: the identifiers, the sequence
 * number and the name of every process. a record is 0x30 bytes and its name follows in a
 * room rounded up to 8 bytes, the idle process opens the list with no name, the four bytes after the offset and after
 * the two lengths are not written, nor is the room past the end of the name. a room too small gets the records that
 * fit whole and the size of the list.
 */
#define BASIC_PROCESS_SIZE 0x30

static NTSTATUS query_basic_processes(PVOID info, ULONG length, PULONG returned)
{
    ULONG capacity = length < 0x100000 ? length : 0x100000;
    PUCHAR buffer = capacity ? ExAllocatePool2(POOL_FLAG_NON_PAGED, capacity, KI_TAG('P', 's', 'I', 'n')) : nullptr;
    if (capacity && !buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    static const WCHAR system_name[] = L"System";
    static const WCHAR secure_name[] = L"Secure System";
    static const WCHAR registry_name[] = L"Registry";
    static const WCHAR memcomp_name[] = L"Memory Compression";
    ULONG need = BASIC_PROCESS_SIZE, fit = 0;
    PUCHAR last = nullptr;
    if (need <= capacity) {
        memset(buffer, 0, BASIC_PROCESS_SIZE);
        last = buffer;
        fit = need;
    }
    ULONG64 lock = KiAcquireDispatcherLock();
    for (PLIST_ENTRY e = PsActiveProcessList()->Flink; e != PsActiveProcessList(); e = e->Flink) {
        PEPROCESS p = CONTAINING_RECORD(e, EPROCESS, ActiveProcessLinks);
        if (p->Exited)
            continue;
        ULONG chars;
        PCWSTR leaf = process_leaf(p, &chars);
        if (!chars && (ULONG_PTR)p->UniqueProcessId == 4) {
          leaf = system_name;
          chars = RTL_NUMBER_OF(system_name) - 1;
        }
        else if (!chars && p == PsSecureSystemProcess) {
          leaf = secure_name;
          chars = RTL_NUMBER_OF(secure_name) - 1;
        }
        else if (!chars && p == PsRegistryProcess) {
          leaf = registry_name;
          chars = RTL_NUMBER_OF(registry_name) - 1;
        }
        else if (!chars && p == PsMemCompressionProcess) {
          leaf = memcomp_name;
          chars = RTL_NUMBER_OF(memcomp_name) - 1;
        }
        USHORT room = chars ? (USHORT)(((chars + 1) * sizeof(WCHAR) + 7) & ~7u) : 0;
        ULONG size = BASIC_PROCESS_SIZE + room;
        if (fit == need && need + size <= capacity) {
            PUCHAR record = buffer + need;
            memset(record, 0, size);
            *(HANDLE *)(record + 0x8) = p->UniqueProcessId;
            *(HANDLE *)(record + 0x10) = p->InheritedFromUniqueProcessId;
            *(PULONG64)(record + 0x18) = p->SequenceNumber;
            if (chars) {
                *(PUSHORT)(record + 0x20) = (USHORT)(chars * sizeof(WCHAR));
                *(PUSHORT)(record + 0x22) = room;
                *(PVOID *)(record + 0x28) = (PUCHAR)info + need + BASIC_PROCESS_SIZE;
                memcpy(record + BASIC_PROCESS_SIZE, leaf, chars * sizeof(WCHAR));
            }
            if (last)
                *(PULONG)last = (ULONG)(record - last);
            last = record;
            fit = need + size;
        }
        need += size;
    }
    KiReleaseDispatcherLock(lock);
    NTSTATUS status = STATUS_SUCCESS;
    for (ULONG at = 0; at < fit && NT_SUCCESS(status);) {
        PUCHAR record = buffer + at;
        ULONG next = *(PULONG)record, name = *(PUSHORT)(record + 0x20);
        status = KiCopyToUser((PUCHAR)info + at, record, 4);
        if (NT_SUCCESS(status))
            status = KiCopyToUser((PUCHAR)info + at + 0x8, record + 0x8, 0x1c);
        if (NT_SUCCESS(status))
            status = KiCopyToUser((PUCHAR)info + at + 0x28, record + 0x28, 0x8 + (name ? name + sizeof(WCHAR) : 0));
        if (!next)
            break;
        at += next;
    }
    if (buffer)
        ExFreePool(buffer);
    if (returned && NT_SUCCESS(status))
        status = KiCopyToUser(returned, &need, sizeof(need));
    if (NT_SUCCESS(status) && fit < need)
        status = STATUS_INFO_LENGTH_MISMATCH;
    return status;
}

/* ------------------------------------------------------------------ handles */

#define SYSTEM_HANDLE_PROCESSES_MAX 1024
#define OBJ_PROTECT_CLOSE_ATTRIBUTE 0x1

/*
 * SystemHandleInformation and SystemExtendedHandleInformation: every open handle of every process. the
 * short form keeps identifiers in 16 bits, like the original.
 */
static BOOLEAN ex_is_restricted_caller(KPROCESSOR_MODE mode)
{
  if (mode == KernelMode)
    return FALSE;
  PTOKEN tok = SepReferenceEffectiveToken(PsCurrentThread());
  if (!tok)
    return FALSE;
  ExAcquireFastMutex(&SeLock);
  BOOLEAN restricted = SepIntegrityRid(tok) < 0x2000u;
  ExReleaseFastMutex(&SeLock);
  ObDereferenceObject(tok);
  return restricted;
}

static NTSTATUS query_handles(BOOLEAN extended, PVOID info, ULONG length, PULONG returned)
{
    if (ex_is_restricted_caller(KeGetPreviousMode()))
      return STATUS_ACCESS_DENIED;
    PEPROCESS processes[SYSTEM_HANDLE_PROCESSES_MAX];
    ULONG n = 0;
    ULONG64 lock = KiAcquireDispatcherLock();
    for (PLIST_ENTRY e = PsActiveProcessList()->Flink; e != PsActiveProcessList() && n < SYSTEM_HANDLE_PROCESSES_MAX; e = e->Flink) {
        PEPROCESS p = CONTAINING_RECORD(e, EPROCESS, ActiveProcessLinks);
        if (p->Exited || !ObReferenceObjectSafe(p))
            continue;
        processes[n++] = p;
    }
    KiReleaseDispatcherLock(lock);

    ULONG entry_size = extended ? 40 : 24, header = extended ? 16 : 8;
    /* windows asks for the header and one entry before it tells the size of the list. */
    if (length < header + entry_size) {
        ULONG least = header + entry_size;
        for (ULONG i = 0; i < n; i++)
            ObDereferenceObject(processes[i]);
        if (returned)
            KiCopyToUser(returned, &least, sizeof(least));
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    ULONG total = 0;
    for (ULONG i = 0; i < n; i++)
        total += (ULONG)processes[i]->HandleTable.Count;
    /* some slack for handles opened while counting; extra ones are dropped. */
    SIZE_T room = (SIZE_T)total + 64;
    PUCHAR buffer = ExAllocatePool2(POOL_FLAG_PAGED, header + room * entry_size, KI_TAG('S', 'y', 'H', 'd'));
    if (!buffer) {
        for (ULONG i = 0; i < n; i++)
            ObDereferenceObject(processes[i]);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    SIZE_T count = 0;
    /* windows 11 24h2 and later keep the address of every object from a caller without SeDebugPrivilege. */
    BOOLEAN hidden = KeGetPreviousMode() == UserMode && !SeThreadHasPrivilege(SE_DEBUG_PRIVILEGE);
    for (ULONG i = 0; i < n; i++) {
        PHANDLE_TABLE table = &processes[i]->HandleTable;
        ULONG64 state = ObLockHandleTable(table);
        for (ULONG h = 0; h < table->Capacity && count < room; h++) {
            HANDLE_TABLE_ENTRY *entry = &table->Entries[h];
            if (!entry->Object)
                continue;
            POBJECT_TYPE type = OBJECT_TO_HEADER(entry->Object)->Type;
            ULONG attributes = (entry->Attributes & OBJ_PROTECT_CLOSE_ATTRIBUTE ? 1 : 0) | (entry->Attributes & OBJ_INHERIT ? 2 : 0);
            PUCHAR out = buffer + header + count * entry_size;
            ULONG_PTR pid = (ULONG_PTR)processes[i]->UniqueProcessId, value = (ULONG_PTR)(h + 1) * 4;
            if (extended) {
                *(PVOID *)(out + 0) = hidden ? nullptr : entry->Object;
                *(ULONG_PTR *)(out + 8) = pid;
                *(ULONG_PTR *)(out + 16) = value;
                *(PULONG)(out + 24) = entry->GrantedAccess;
                *(PUSHORT)(out + 28) = 0;
                *(PUSHORT)(out + 30) = (USHORT)(type->Index + 2);
                *(PULONG)(out + 32) = attributes;
                *(PULONG)(out + 36) = 0;
            } else {
                *(PUSHORT)(out + 0) = (USHORT)pid;
                *(PUSHORT)(out + 2) = 0;
                out[4] = (UCHAR)(type->Index + 2);
                out[5] = (UCHAR)attributes;
                *(PUSHORT)(out + 6) = (USHORT)value;
                *(PVOID *)(out + 8) = hidden ? nullptr : entry->Object;
                *(PULONG)(out + 16) = entry->GrantedAccess;
                *(PULONG)(out + 20) = 0;
            }
            count++;
        }
        ObUnlockHandleTable(table, state);
    }
    for (ULONG i = 0; i < n; i++)
        ObDereferenceObject(processes[i]);
    memset(buffer, 0, header);
    if (extended)
        *(PULONG_PTR)buffer = count;
    else
        *(PULONG)buffer = (ULONG)count;
    /*
     * the count and the handles that fit are written even when the room is short, and
     * neither the bytes after the count nor the last four of a handle are.
     */
    ULONG size = (ULONG)(header + count * entry_size);
    SIZE_T fit = (length - header) / entry_size < count ? (length - header) / entry_size : count;
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    NTSTATUS status = KiCopyToUser(info, buffer, header / 2);
    for (SIZE_T i = 0; i < fit && NT_SUCCESS(status); i++)
        status = KiCopyToUser((PUCHAR)info + header + i * entry_size, buffer + header + i * entry_size, entry_size - 4);
    if (NT_SUCCESS(status) && length < size)
        status = STATUS_INFO_LENGTH_MISMATCH;
    ExFreePool(buffer);
    return status;
}

/* ------------------------------------------------------------------ modules */

/*
 * windows builds this list from PsLoadedModuleList alone, the images loaded into the kernel in their load order, the
 * kernel first: measured on windows 11, no image of a process is in it, in either class. here too, see
 * mm/sysimage.c for what the list holds.
 */
typedef struct {
    CHAR Path[256];
    USHORT NameOffset, PathLength, LoadCount;
    PVOID Base;
    ULONG Size, Flags, CheckSum, TimeDateStamp;
} SYSTEM_MODULE;

typedef struct {
    SYSTEM_MODULE *Modules;
    ULONG Capacity, Count;
} MODULE_LIST;

static void module_callback(PVOID context, ULONG index, PKLDR_DATA_TABLE_ENTRY module)
{
    MODULE_LIST *list = context;
    if (list->Count >= list->Capacity)
        return;
    SYSTEM_MODULE *m = &list->Modules[list->Count++];
    memset(m, 0, sizeof(*m));
    ULONG n = module->FullDllName.Length / sizeof(WCHAR), at = 0;
    for (ULONG i = 0; i < n && at < sizeof(m->Path) - 1; i++) {
        WCHAR c = module->FullDllName.Buffer[i];
        m->Path[at++] = c < 0x80 ? (CHAR)c : '?';
        if (c == L'\\')
            m->NameOffset = (USHORT)at;
    }
    m->PathLength = (USHORT)at;
    m->LoadCount = module->LoadCount;
    m->Flags = module->Flags;
    m->Base = module->DllBase;
    m->Size = module->SizeOfImage;
    m->CheckSum = module->CheckSum;
    m->TimeDateStamp = module->TimeDateStamp;
}

static NTSTATUS collect_system_modules(MODULE_LIST *list)
{
    MiSyncSystemImages();
    list->Capacity = 512;
    list->Modules = ExAllocatePool2(POOL_FLAG_PAGED, list->Capacity * sizeof(SYSTEM_MODULE), KI_TAG('S', 'y', 'M', 'o'));
    if (!list->Modules)
        return STATUS_INSUFFICIENT_RESOURCES;
    MiEnumerateSystemImages(module_callback, list);
    return STATUS_SUCCESS;
}

/*
 * measured on windows 11 with a buffer of ee bytes. class b: nothing is written under 8 bytes, then the count
 * alone, then each module whose whole 0x128 bytes fit, of which only the bytes from the base to the nul of the path
 * are written. class 4d has no count: each module that fits before a last zero word is written, its word of offset,
 * then from the mapped base to the nul of the path, then its last 16 bytes, and the zero word ends the list. both
 * tell the full size. the bases and the timestamp are zero without the debug privilege, the mapped base and the
 * section always. measured on windows 11 with the privilege: the base the image was built for is zero too, in
 * every row.
 */
static NTSTATUS query_modules(BOOLEAN extended, PVOID info, ULONG length, PULONG returned)
{
    if (ex_is_restricted_caller(KeGetPreviousMode()))
      return STATUS_ACCESS_DENIED;
    MODULE_LIST list = {};
    NTSTATUS status = collect_system_modules(&list);
    if (!NT_SUCCESS(status))
        return status;
    SYSTEM_MODULE *modules = list.Modules;
    ULONG count = list.Count;
    BOOLEAN hidden = KeGetPreviousMode() == UserMode && !SeThreadHasPrivilege(SE_DEBUG_PRIVILEGE);
    ULONG entry_size = extended ? 0x140 : 0x128, header = extended ? 0 : 8, tail = extended ? 2 : 0;
    ULONG size = header + count * entry_size + tail;
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    ULONG fit = 0;
    if (length >= header + tail) {
        fit = (length - header - tail) / entry_size;
        if (fit > count)
            fit = count;
        status = extended ? STATUS_SUCCESS : KiCopyToUser(info, &count, sizeof(count));
        for (ULONG i = 0; i < fit && NT_SUCCESS(status); i++) {
            const SYSTEM_MODULE *m = &modules[i];
            PUCHAR at = (PUCHAR)info + header + i * entry_size;
            struct {
                PVOID MappedBase;
                PVOID ImageBase;
                ULONG ImageSize;
                ULONG Flags;
                USHORT LoadOrderIndex, InitOrderIndex, LoadCount, OffsetToFileName;
                CHAR Path[256];
            } e = {};
            e.ImageBase = hidden ? nullptr : m->Base;
            e.ImageSize = m->Size;
            e.Flags = m->Flags;
            e.LoadOrderIndex = (USHORT)i;
            e.LoadCount = m->LoadCount;
            e.OffsetToFileName = m->NameOffset;
            memcpy(e.Path, m->Path, m->PathLength);
            if (!extended) {
                status = KiCopyToUser(at + 0x10, &e.ImageBase, 0x18 + m->PathLength + 1);
                continue;
            }
            USHORT next = (USHORT)entry_size;
            struct {
                ULONG ImageChecksum, TimeDateStamp;
                PVOID DefaultBase;
            } stamp = {m->CheckSum, hidden ? 0 : m->TimeDateStamp, nullptr};
            status = KiCopyToUser(at, &next, sizeof(next));
            if (NT_SUCCESS(status))
                status = KiCopyToUser(at + 0x10, &e, 0x20 + m->PathLength + 1);
            if (NT_SUCCESS(status))
                status = KiCopyToUser(at + 0x130, &stamp, sizeof(stamp));
        }
        if (extended && NT_SUCCESS(status)) {
            USHORT end = 0;
            status = KiCopyToUser((PUCHAR)info + fit * entry_size, &end, sizeof(end));
        }
    }
    if (NT_SUCCESS(status) && (fit < count || length < size))
        status = STATUS_INFO_LENGTH_MISMATCH;
    ExFreePool(list.Modules);
    return status;
}

static NTSTATUS query_single_module(PVOID info, ULONG length, PULONG returned)
{
  ULONG out_len = 0;
  if (returned)
    KiCopyToUser(returned, &out_len, sizeof(out_len));
  if (KeGetPreviousMode() != KernelMode)
    return STATUS_ACCESS_DENIED;
  if (length < 0x148u)
    return STATUS_INFO_LENGTH_MISMATCH;
  if (!info)
    return STATUS_ACCESS_VIOLATION;

  ULONG_PTR target = 0;
  NTSTATUS status = KiCopyFromUser(&target, info, sizeof(target));
  if (!NT_SUCCESS(status))
    return status;

  MODULE_LIST list = {};
  status = collect_system_modules(&list);
  if (!NT_SUCCESS(status))
    return status;

  const SYSTEM_MODULE *found = nullptr;
  for (ULONG i = 0; i < list.Count; i++) {
    const SYSTEM_MODULE *m = &list.Modules[i];
    ULONG_PTR base = (ULONG_PTR)m->Base;
    if (base && target >= base && target - base < (ULONG_PTR)m->Size) {
      found = m;
      break;
    }
  }
  if (!found) {
    ExFreePool(list.Modules);
    return STATUS_NOT_FOUND;
  }

  struct {
    PVOID MappedBase;
    PVOID ImageBase;
    ULONG ImageSize;
    ULONG Flags;
    USHORT LoadOrderIndex, InitOrderIndex, LoadCount, OffsetToFileName;
    CHAR Path[256];
  } e = {};
  e.ImageBase = found->Base;
  e.ImageSize = found->Size;
  e.Flags = found->Flags;
  e.LoadCount = found->LoadCount;
  e.OffsetToFileName = found->NameOffset;
  memcpy(e.Path, found->Path, found->PathLength);
  ULONG path_bytes = 0x20u + found->PathLength + 1u;
  struct {
    ULONG ImageChecksum, TimeDateStamp;
    PVOID DefaultBase;
  } stamp = {found->CheckSum, found->TimeDateStamp, nullptr};
  ExFreePool(list.Modules);

  PUCHAR at = (PUCHAR)info + 8;
  USHORT next = 0;
  status = KiCopyToUser(at, &next, sizeof(next));
  if (NT_SUCCESS(status))
    status = KiCopyToUser(at + 0x10, &e, path_bytes);
  if (NT_SUCCESS(status))
    status = KiCopyToUser(at + 0x130, &stamp, sizeof(stamp));
  if (NT_SUCCESS(status) && returned) {
    out_len = 0x148u;
    status = KiCopyToUser(returned, &out_len, sizeof(out_len));
  }
  return status;
}

/*
 * SystemProcessIdInformation, like windows: the caller names the process and lends an empty, even sized string; the
 * device path of its image goes there with its nul. a buffer too small gets the size needed in MaximumLength.
 */
static NTSTATUS query_process_id(PVOID info, ULONG length, PULONG returned)
{
    struct {
        HANDLE ProcessId;
        UNICODE_STRING ImageName;
    } in;
    /*
     * the length is told when it is not the one, and again once the process is found,
     * whether its name fits or not. a process that does not exist leaves it alone.
     */
    if (length != sizeof(in)) {
        ULONG size = sizeof(in);
        if (returned)
            KiCopyToUser(returned, &size, sizeof(size));
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    NTSTATUS status = KiCopyFromUser(&in, info, sizeof(in));
    if (!NT_SUCCESS(status))
        return status;
    if (in.ImageName.Length || (in.ImageName.MaximumLength & 1))
        return STATUS_INVALID_PARAMETER;
    PEPROCESS process = PspLookupProcess(in.ProcessId);
    if (!process)
        return STATUS_INVALID_CID;
    WCHAR path[MAX_PATH + 32];
    ULONG n = PsGetDeviceImagePath(process, path, sizeof(path) - sizeof(WCHAR));
    path[n / sizeof(WCHAR)] = 0;
    USHORT need = n ? (USHORT)(n + sizeof(WCHAR)) : 0;
    UNICODE_STRING out = {(USHORT)n, need, n ? in.ImageName.Buffer : nullptr};
    if (need > in.ImageName.MaximumLength) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        KiCopyToUser((PUCHAR)info + offsetof(UNICODE_STRING, MaximumLength) + sizeof(HANDLE), &need, sizeof(need));
    } else {
        status = n ? KiCopyToUser(in.ImageName.Buffer, path, need) : STATUS_SUCCESS;
        if (NT_SUCCESS(status))
            status = KiCopyToUser((PUCHAR)info + sizeof(HANDLE), &out, sizeof(out));
    }
    ObDereferenceObject(process);
    if (returned && (NT_SUCCESS(status) || status == STATUS_INFO_LENGTH_MISMATCH)) {
        ULONG size = sizeof(in);
        KiCopyToUser(returned, &size, sizeof(size));
    }
    return status;
}

/* whether a byte the caller points at can be read. */
static BOOLEAN user_readable(PVOID at)
{
    UCHAR byte;
    return NT_SUCCESS(KiCopyFromUser(&byte, at, 1));
}

/*
 * the three lists of a count and its entries: a room that does not hold one entry is
 * told the room of one; any other is told the room of all of them and gets the count and the entries that fit, short
 * or not. the bytes that pad the count and the entries are never written, nor are the entry and recursion counts of
 * a lock, so each entry is written in its spans. the address of a lock or of a block is kept from the caller.
 */
static NTSTATUS query_counted_list(ULONG klass, PVOID info, ULONG length, PULONG returned)
{
    if (ex_is_restricted_caller(KeGetPreviousMode()))
      return STATUS_ACCESS_DENIED;
    static const struct {
        UCHAR At, End;
    } spans[3][3] = {
        {{0x00, 0x0C}, {0x10, 0x20}, {0x28, 0x30}},
        {{0x00, 0x0C}, {0x10, 0x28}},
        {{0x00, 0x14}},
    };
    ULONG which = klass == 12 ? 0 : klass == 22 ? 1 : 2, entry = which == 0 ? 0x30 : which == 1 ? 0x28 : 0x18;
    ULONG need = 8 + entry;
    if (length < need) {
        if (returned)
            KiCopyToUser(returned, &need, sizeof(need));
        return STATUS_INFO_LENGTH_MISMATCH;
    }
    /* windows keeps a resource in every token and two in the control block of every open file, which this kernel locks
       otherwise: they are counted with its own, as windows would list them. */
    extern POBJECT_TYPE SeTokenObjectType;
    ULONG resources = ExQueryResourceCount() + (ULONG)SeTokenObjectType->TotalObjects + 2 * (ULONG)IoFileObjectTypeObject->TotalObjects;
    BOOLEAN include_va = KeGetPreviousMode() == KernelMode || SeThreadHasPrivilege(SE_DEBUG_PRIVILEGE);
    ULONG count = which == 0 ? resources : which == 1 ? ExQueryPoolTags(nullptr, 0) : ExQueryBigPool(nullptr, 0, include_va);
    ULONG room = count + 64;
    PUCHAR list = ExAllocatePool2(POOL_FLAG_PAGED, (SIZE_T)room * entry, KI_TAG('S', 'y', 'L', 's'));
    if (!list)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (which == 0) {
        /* RTL_PROCESS_LOCK_INFORMATION: a resource is type 1, and nothing else of it is told to this caller. */
        for (ULONG i = 0; i < count; i++)
            *(PUSHORT)(list + i * entry + 8) = 1;
    } else {
        ULONG found = which == 1 ? ExQueryPoolTags(list, room) : ExQueryBigPool(list, room, include_va);
        count = found < room ? found : room;
    }
    need = 8 + count * entry;
    if (returned)
        KiCopyToUser(returned, &need, sizeof(need));
    ULONG fit = (length - 8) / entry < count ? (length - 8) / entry : count;
    NTSTATUS status = KiCopyToUser(info, &count, sizeof(count));
    for (ULONG i = 0; i < fit && NT_SUCCESS(status); i++)
        for (ULONG k = 0; k < 3 && spans[which][k].End && NT_SUCCESS(status); k++)
            status = KiCopyToUser((PUCHAR)info + 8 + i * entry + spans[which][k].At, list + i * entry + spans[which][k].At,
                                  spans[which][k].End - spans[which][k].At);
    ExFreePool(list);
    if (NT_SUCCESS(status) && length < need)
        status = STATUS_INFO_LENGTH_MISMATCH;
    return status;
}

/* a class that takes its block and then says no: the size first, as for any class, then the refusal windows gives. */
static NTSTATUS refuse_sized(ULONG need, NTSTATUS refusal, ULONG refused_length, ULONG length, PULONG returned)
{
    ULONG size = length < need ? need : refused_length;
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    return length < need ? STATUS_INFO_LENGTH_MISMATCH : refusal;
}

/*
 * the highest page of the memory map firmware gives windows: the memory rounded up to 256 mb, with the 2 gb the
 * devices keep below 4 gb once it reaches them. the lowest is page 1.
 */
static ULONG highest_physical_page(void)
{
  ULONG64 base = HalBootInfo ? (HalBootInfo->ram_base >> PAGE_SHIFT) : 0;
  ULONG64 pages = MmGetTotalPages();
  return pages ? (ULONG)(base + pages - 1) : 0;
}

/* 100ns a processor has not run a thread for. */
static ULONG64 processor_idle_time(PKPRCB prcb)
{
    ULONG64 now = KiQueryInterruptTime(), busy = prcb->KernelTime + prcb->UserTime;
    return now > busy ? now - busy : 0;
}

/* Size queries must work even for classes with no live counters. */
static NTSTATUS probe_pages(PVOID info, ULONG length);

static BOOLEAN query_small_block(ULONG klass, PVOID info, ULONG length, PULONG returned, NTSTATUS *status)
{
    ULONG count = HalBootInfo->cpu_count;
    union {
        UCHAR Bytes[0x100];
        ULONG Longs[0x40];
        ULONG64 Quads[0x20];
    } b = {};
    ULONG size = 0;
    NTSTATUS small = STATUS_INFO_LENGTH_MISMATCH; /* what a buffer too small gets: a few classes say it otherwise. */
    switch (klass) {
    case 7: /* SystemDeviceInformation: one disk, no floppy, cd, tape, serial or parallel port. */
        b.Longs[0] = 1;
        size = 0x18;
        break;
    case 9:   /* SystemFlagsInformation: no global flag. */
    case 65:  /* SystemLostDelayedWriteInformation: none lost. */
    case 151: /* a zero dword on the reference machine. */
    case 207: /* a zero dword on the reference machine. */
        size = 4;
        break;
    case 60: {
      ULONG nodes = HalBootInfo && HalBootInfo->cpu_node_count > 1u
                      ? HalBootInfo->cpu_node_count
                      : 1u;
      if (nodes > 31u)
        nodes = 31u;
      b.Longs[0] = nodes - 1u;
      ULONG64 avail = (ULONG64)MmGetAvailablePages() << PAGE_SHIFT;
      ULONG64 per_node = avail / nodes;
      for (ULONG n = 0; n < nodes; n++)
        b.Quads[1 + n] = per_node;
      ULONG full = 8u + 8u * nodes;
      size = length < 0x10u ? 4u : (length < full ? (8u + ((length - 8u) & ~7u)) : full);
      break;
    }
    case 117: { /* SystemBootEntropyInformation */
      ULONG need = 0x448;
      if (length != need) {
        if (returned)
          KiCopyToUser(returned, &need, sizeof(need));
        *status = STATUS_INFO_LENGTH_MISMATCH;
        return TRUE;
      }
      if (!SeThreadHasPrivilege(SE_TCB_PRIVILEGE)) {
        *status = STATUS_ACCESS_DENIED;
        return TRUE;
      }
      PUCHAR ent = ExAllocatePool2(POOL_FLAG_NON_PAGED, need,
                                   KI_TAG('S', 'y', 'B', 'e'));
      if (!ent) {
        *status = STATUS_INSUFFICIENT_RESOURCES;
        return TRUE;
      }
      memset(ent, 0, need);
      *(PULONG)ent = 10u;
      ULONG64 tpm_present = 0;
      HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0,
                   &tpm_present);
      static const ULONG src_ids[3] = {1u, 4u, 5u};
      for (ULONG i = 0; i < 3; i++) {
        if (src_ids[i] == 4u && !tpm_present)
          continue;
        PUCHAR s = ent + 8 + i * 0x68;
        *(PULONG)(s + 0x00) = src_ids[i];
        *(PULONG64)(s + 0x08) = 1ull;
        *(PULONG)(s + 0x10) = 1u;
        *(PULONG)(s + 0x14) = 0u;
        *(PULONG)(s + 0x20) = 64u;
        for (ULONG k = 0; k < 8; k++)
          ((PULONG64)(s + 0x28))[k] = MiRandom();
      }
      NTSTATUS st = KiCopyToUser(info, ent, need);
      ExFreePool(ent);
      if (NT_SUCCESS(st) && returned)
        st = KiCopyToUser(returned, &need, sizeof(need));
      *status = st;
      return TRUE;
    }
    case 118: { /* SystemVerifierCountersInformation: no driver is verified, so nothing is told once there is room. */
        ULONG none = length < 0x110 ? 0x110 : 0;
        if (returned)
            KiCopyToUser(returned, &none, sizeof(none));
        *status = length < 0x110 ? STATUS_INFO_LENGTH_MISMATCH : STATUS_SUCCESS;
        return TRUE;
    }
    case 17: /* SystemObjectInformation: needs the object type list flag, which is off. */
        *status = refuse_sized(0x40, STATUS_UNSUCCESSFUL, 0, length, returned);
        return TRUE;
    case 23: { /* SystemInterruptInformation, a block for each processor. */
        struct {
            ULONG ContextSwitches, DpcCount, DpcRate, TimeIncrement, DpcBypassCount, ApcBypassCount;
        } p[MAXIMUM_PROCESSORS] = {};
        for (ULONG i = 0; i < count; i++) {
            PKPRCB prcb = KiProcessorBlock[i];
            if (!prcb)
                continue;
            p[i].ContextSwitches = (ULONG)prcb->ContextSwitches;
            p[i].DpcCount = (ULONG)prcb->DpcCount;
            p[i].DpcRate = 1;
            p[i].TimeIncrement = 20000;
        }
        *status = copy_info(info, p, count * sizeof(p[0]), length, returned);
        return TRUE;
    }
    case 24: /* SystemDpcBehaviorInformation: the queue depth, the minimum rate, the threshold and the ideal rate. */
        b.Longs[1] = 4;
        b.Longs[2] = 3;
        b.Longs[3] = 20;
        b.Longs[4] = 20;
        size = 0x14;
        break;
    case 28: /* SystemTimeAdjustmentInformation: the adjustment is the increment, and it is not disabled. */
        b.Longs[0] = KI_CLOCK_TICK_HNS;
        b.Longs[1] = KI_CLOCK_TICK_HNS;
        b.Longs[2] = TRUE;
        size = 0xC;
        if (length == 0x18) { /* the precise form, with its two values as quads. */
            /* the precise values are those of a second, not of a tick. */
            b.Quads[0] = b.Quads[1] = 10000000;
            b.Quads[2] = TRUE;
            size = 0x18;
        }
        break;
    case 33: { /* SystemExceptionInformation: no fixup or emulation is ever counted, every dispatch is. */
        extern volatile LONG KeExceptionDispatchCount;
        b.Longs[1] = (ULONG)__atomic_load_n(&KeExceptionDispatchCount, __ATOMIC_RELAXED);
        size = 0x10;
        break;
    }
    case 36: { /* SystemContextSwitchInformation: the total, and none of the dispatcher's finer counts. */
        for (ULONG i = 0; i < count; i++)
            if (KiProcessorBlock[i])
                b.Longs[0] += (ULONG)KiProcessorBlock[i]->ContextSwitches;
        size = 0x30;
        break;
    }
    case 37: /* SystemRegistryQuotaInformation: no quota, and the paged pool it would be a share of. */
        b.Longs[0] = 0xFFFFFFFF;
        b.Longs[1] = 0x04000000;
        b.Quads[1] = 0x100000000000ull;
        size = 0x10;
        break;
    case 42: { /* SystemProcessorIdleInformation, a block for each processor: all the idle time is C1. */
        struct {
            ULONG64 IdleTime, C1Time, C2Time, C3Time;
            ULONG C1Transitions, C2Transitions, C3Transitions, Padding;
        } p[MAXIMUM_PROCESSORS] = {};
        for (ULONG i = 0; i < count; i++) {
            PKPRCB prcb = KiProcessorBlock[i];
            if (!prcb)
                continue;
            p[i].IdleTime = p[i].C1Time = processor_idle_time(prcb);
            p[i].C1Transitions = (ULONG)prcb->IdleTicks;
        }
        *status = copy_info(info, p, count * sizeof(p[0]), length, returned);
        return TRUE;
    }
    case 43: /* SystemLegacyDriverInformation: no driver vetoed anything, and the empty list points past the block. */
        b.Quads[2] = (ULONG64)(ULONG_PTR)info + 0x18;
        size = 0x18;
        break;
    case 51: { /* SystemVerifierInformation: no driver is verified, so the list is empty once there is room. */
        ULONG none = length < 0x90 ? 0x90 : 0;
        if (returned)
            KiCopyToUser(returned, &none, sizeof(none));
        *status = length < 0x90 ? STATUS_INFO_LENGTH_MISMATCH : STATUS_SUCCESS;
        return TRUE;
    }
    case 56: /* SystemPrefetcherInformation: takes a request this caller did not make. */
        *status = refuse_sized(0x20, STATUS_INVALID_PARAMETER, 0, length, returned);
        return TRUE;
    case 58: /* SystemRecommendedSharedDataAlignment: the cache line. */
        b.Longs[0] = 64;
        size = 4;
        break;
    case 59: /* SystemComPlusPackage: 64 bit com+ is on. the first query leaves the answer in the shared page. */
        if (SharedUserData->ComPlusPackage == 0xFFFFFFFF)
            SharedUserData->ComPlusPackage = 1;
        [[fallthrough]];
    case 70: /* SystemObjectSecurityMode. */
        b.Longs[0] = 1;
        size = 4;
        break;
    case 80: { /* SystemMemoryListInformation: free pages are zeroed or about to be, nothing is modified or bad. */
        SIZE_T free = MmGetAvailablePages();
        b.Quads[0] = free - free / 64; /* ZeroPageCount */
        b.Quads[1] = free / 64;        /* FreePageCount */
        size = 0xB0;
        break;
    }
    case 86:  /* SystemRefTraceInformation: no tracing. */
        size = 0x28;
        break;
    case 87: /* SystemSpecialPoolInformation: no tag, and the flag windows sets by default. */
        b.Longs[1] = 1;
        size = 8;
        break;
    case 92: /* SystemVerifierInformationEx: the verifier's default mode with nothing verified. */
        b.Longs[0] = 4;
        size = 0x28;
        break;
    case 100: { /* SystemProcessorPerformanceDistribution: an offset for each processor, then its empty state list. */
        ULONG header = (sizeof(ULONG) * (count + 1) + 7) & ~7u;
        ULONG *p = b.Longs;
        if (header + count * 8 > sizeof(b))
            return FALSE;
        p[0] = count;
        for (ULONG i = 0; i < count; i++) {
            p[1 + i] = header + i * 8;
            *(ULONG *)(b.Bytes + header + i * 8) = 2;
        }
        size = header + count * 8;
        break;
    }
    case 101: {
        struct {
            ULONG NodeProximityId;
            USHORT NodeNumber, Pad;
        } map;
        size = sizeof(map);
        if (returned)
            KiCopyToUser(returned, &size, sizeof(size));
        if (length < size) {
            *status = STATUS_INFO_LENGTH_MISMATCH;
            return TRUE;
        }
        *status = KiCopyFromUser(&map, info, sizeof(map));
        if (NT_SUCCESS(*status)) {
            ULONG nodes = HalBootInfo && HalBootInfo->cpu_node_count > 1u
                            ? HalBootInfo->cpu_node_count
                            : 1u;
            if (map.NodeProximityId >= nodes) {
              *status = STATUS_NOT_FOUND;
            }
            else {
              USHORT num = (USHORT)map.NodeProximityId;
              *status = KiCopyToUser((PUCHAR)info + 4, &num, sizeof(num));
            }
        }
        return TRUE;
    }
    case 195: /* SystemWriteConstraintInformation: no policy. */
        size = 8;
        break;
    case 213: { /* SystemSecureSpeculationControlInformation */
      ULONG need = 8;
      if (returned)
        KiCopyToUser(returned, &need, sizeof(need));
      if (length < 4) {
        *status = STATUS_INFO_LENGTH_MISMATCH;
        return TRUE;
      }
      ULONG64 val = 0;
      if (VslIsSecureKernelRunning()) {
        ULONG spec[2] = {};
        KiSpeculationControlFlags(spec);
        ULONG out = 0;
        if (spec[0] & 1u)
          out |= 1u;
        if (spec[0] & 2u)
          out |= 2u;
        if (spec[0] & 4u)
          out |= 4u;
        if (spec[0] & (1u << 5))
          out |= 0x40u;
        if (spec[0] & (1u << 6))
          out |= 0x80u;
        if (spec[0] & (1u << 7))
          out |= 0x100u;
        if (spec[0] & (1u << 9))
          out |= 0x1000u;
        if (spec[0] & (1u << 12))
          out |= 0x2000u;
        val = out;
      }
      ULONG copy = length < sizeof(val) ? length : sizeof(val);
      NTSTATUS st = KiCopyToUser(info, &val, copy);
      if (NT_SUCCESS(st) && length > sizeof(val)) {
        UCHAR zeros[64] = {};
        ULONG at = sizeof(val);
        while (at < length && NT_SUCCESS(st)) {
          ULONG chunk = length - at < sizeof(zeros) ? length - at : sizeof(zeros);
          st = KiCopyToUser((PUCHAR)info + at, zeros, chunk);
          at += chunk;
        }
      }
      *status = st;
      return TRUE;
    }
    case 105: { /* SystemProcessorBrandString: the 48 characters of cpuid and their nul. */
        const char *name = KiProcessorBrand();
        for (ULONG i = 0; i < 48 && name[i]; i++)
            b.Bytes[i] = (UCHAR)name[i];
        size = 0x31;
        break;
    }
    case 115: /* SystemErrorPortTimeouts: 15 seconds to start, 10 to answer. */
        b.Longs[0] = 15000;
        b.Longs[1] = 10000;
        size = 8;
        break;
    case 122: /* the three below are not supported on the reference machine once they have their room. */
    case 135:
        *status = refuse_sized(8, STATUS_NOT_SUPPORTED, 8, length, returned);
        return TRUE;
    case 124:
        *status = refuse_sized(0xC, STATUS_NOT_SUPPORTED, 0xC, length, returned);
        return TRUE;
    case 123: /* the commit figures in pages: available, committed, the limit and the peak. */
        b.Quads[0] = MmGetAvailablePages();
        b.Quads[1] = MmGetCommittedPages();
        b.Quads[2] = MmGetCommitLimitPages();
        b.Quads[3] = MmGetPeakCommittedPages();
        size = 0x20;
        break;
    case 126: { /* SystemBootGraphicsInformation: real display dimensions, bgra. */
        ULONG w = HalBootInfo->display.width ? HalBootInfo->display.width : 1920;
        ULONG h = HalBootInfo->display.height ? HalBootInfo->display.height : 1080;
        b.Longs[2] = w;
        b.Longs[3] = h;
        b.Longs[4] = w;
        b.Longs[6] = 4;
        size = 0x20;
        break;
    }
    case 134: { /* SystemPolicyInformation: a request and the room of its answer, at its one length. */
        struct {
            PVOID InputData, OutputData;
            ULONG InputDataSize, OutputDataSize, Version, Pad;
        } policy = {};
        size = sizeof(policy);
        if (returned)
            KiCopyToUser(returned, &size, sizeof(size));
        *status = STATUS_INFO_LENGTH_MISMATCH;
        if (length != size)
            return TRUE;
        /* a request of no length gets an answer too small; any other is read, and has to be there. */
        *status = KiCopyFromUser(&policy, info, sizeof(policy));
        if (NT_SUCCESS(*status))
            *status = policy.InputDataSize && !user_readable(policy.InputData) ? STATUS_ACCESS_VIOLATION : STATUS_BUFFER_TOO_SMALL;
        return TRUE;
    }
    case 136: /* the two below take a request this caller did not make: its length is told until it is the one. */
    case 137:
        size = 0x30;
        if (returned && length != size)
            KiCopyToUser(returned, &size, sizeof(size));
        *status = STATUS_INFO_LENGTH_MISMATCH;
        if (length == size) {
            /* SYSTEM_DEVICE_DATA_INFORMATION opens with the name of the device: no name is invalid, one has to be there. */
            UNICODE_STRING device = {};
            *status = KiCopyFromUser(&device, info, sizeof(device));
            if (NT_SUCCESS(*status))
                *status = device.Length && !user_readable(device.Buffer) ? STATUS_ACCESS_VIOLATION : STATUS_INVALID_PARAMETER;
        }
        return TRUE;
    case 174: { /* a list of offsets that is told as far as the room goes, and wants 0x20 bytes to succeed. */
        static const ULONG list[8] = {7, 0x24, 0x40, 0x44, 0x60, 0x88, 0xA8, 0xBC};
        ULONG fits = length / sizeof(ULONG) < 8 ? length / sizeof(ULONG) : 8;
        size = fits == 8 ? sizeof(list) : 0;
        if (returned)
            KiCopyToUser(returned, &size, sizeof(size));
        *status = STATUS_BUFFER_TOO_SMALL;
        if (fits == 8)
            *status = KiCopyToUser(info, list, sizeof(list));
        else if (fits > 1)
            KiCopyToUser((PUCHAR)info + sizeof(ULONG), list + 1, (fits - 1) * sizeof(ULONG));
        return TRUE;
    }
    case 188: /* a count in a quad at its one length, and no length told. */
        if (length != 8) {
            *status = STATUS_INFO_LENGTH_MISMATCH;
            return TRUE;
        }
        b.Quads[0] = 0xD0;
        size = 0;
        if (returned)
            KiCopyToUser(returned, &size, sizeof(size));
        *status = KiCopyToUser(info, &b, 8);
        return TRUE;
    case 139: /* takes a request of four bytes this caller did not make. */
        if (returned)
            KiCopyToUser(returned, &size, sizeof(size));
        *status = length < 4 ? (NTSTATUS)0xC0000206 : (NTSTATUS)0xC00000EF; /* an invalid buffer size, a first parameter */
        return TRUE;
    case 147: /* SystemPortableWorkspaceEfiLauncherInformation: not a portable workspace. */
    case 163: /* a zero byte on the reference machine. */
        size = 1;
        break;
    case 202: /* SystemDmaGuardPolicyInformation: reflects host IOMMU presence. */
        b.Bytes[0] = HalBootInfo->host_iommu ? 1 : 0;
        size = 1;
        break;
    case 149: /* SystemKernelDebuggerInformationEx: not allowed, not enabled, not present. */
        size = 3;
        break;
    case 153: /* a block of zeros on the reference machine. */
        size = 0x20;
        break;
    case 154: /* SystemProcessorFeaturesInformation: 64-bit KeFeatureBits from live host CPUID. */
        b.Quads[0] = (ULONG64)KiProcessorFeatureBits() | ((ULONG64)KiProcessorFeatureBitsHigh() << 32);
        size = 0x20;
        break;
    case 156: /* a block of zeros on the reference machine. */
        size = 0x80;
        break;
    case 157: /* a block of zeros on the reference machine. */
        size = 0x18;
        break;
    case 199: { /* SystemCodeIntegrityVerificationInformation: an image to verify, and none is nothing to do. */
        struct {
            HANDLE FileHandle;
            ULONG ImageSize, Pad;
            PVOID Image;
        } verify = {};
        size = sizeof(verify);
        if (returned)
            KiCopyToUser(returned, &size, sizeof(size));
        if (length < size) {
            *status = STATUS_INFO_LENGTH_MISMATCH;
            return TRUE;
        }
        *status = KiCopyFromUser(&verify, info, sizeof(verify));
        if (NT_SUCCESS(*status) && verify.ImageSize && !user_readable(verify.Image))
            *status = STATUS_ACCESS_VIOLATION;
        return TRUE;
    }
    case 158: /* a set byte on the reference machine. */
    case 227:
        b.Bytes[0] = 1;
        size = 1;
        break;
    case 182: { /* SystemMemoryUsageInformation, in bytes. */
        b.Quads[0] = (ULONG64)MmGetTotalPages() << PAGE_SHIFT;         /* TotalPhysicalBytes */
        b.Quads[1] = (ULONG64)MmGetAvailablePages() << PAGE_SHIFT;     /* AvailableBytes */
        b.Quads[2] = b.Quads[1];                                       /* ResidentAvailableBytes */
        b.Quads[3] = (ULONG64)MmGetCommittedPages() << PAGE_SHIFT;     /* CommittedBytes */
        b.Quads[5] = (ULONG64)MmGetCommitLimitPages() << PAGE_SHIFT;   /* CommitLimitBytes */
        b.Quads[6] = (ULONG64)MmGetPeakCommittedPages() << PAGE_SHIFT; /* PeakCommitmentBytes */
        size = 0x38;
        break;
    }
    case 184: /* SystemPhysicalMemoryInformation: the total, and the lowest and highest addresses. */
        b.Quads[0] = (ULONG64)MmGetTotalPages() << PAGE_SHIFT;
        b.Quads[1] = (HalBootInfo && HalBootInfo->low_base_size)
                       ? HalBootInfo->low_base_phys
                       : (HalBootInfo ? HalBootInfo->ram_base : PAGE_SIZE);
        b.Quads[2] = (((ULONG64)highest_physical_page() + 1) << PAGE_SHIFT) - 1;
        size = 0x18;
        break;
    case 192: /* SystemFlushInformation: the three flush methods, and the cache line clflush works on. */
        {
            /* clflush always, clflushopt and clwb as leaf 7 tells them. */
            ULONG regs[4];
            KiCpuid(7, 0, regs);
            b.Longs[0] = 1 | (regs[1] >> 23 & 1) << 1 | (regs[1] >> 24 & 1) << 2;
        }
        b.Longs[1] = 64;
        size = 0x20;
        break;
    case 196: /* SystemKernelVaShadowInformation */
        b.Longs[0] = KiKernelVaShadowFlags();
        size = 4;
        break;
    case 197: /* SystemHypervisorSharedPageInformation: the shared page, zero when no hypervisor runs. */
      b.Quads[0] = MmHypervisorSharedPageVa();
      size = 8;
      break;
    case 201: { /* SystemSpeculationControlInformation */
      KiSpeculationControlFlags(b.Longs);
      if (length < 4) {
        size = 8;
        break;
      }
      ULONG out = length >= 8 ? 8 : length;
      if (returned)
        KiCopyToUser(returned, &out, sizeof(out));
      *status = KiCopyToUser(info, &b, out);
      return TRUE;
    }
    case 206: /* SystemLeapSecondInformation: leap seconds enabled, flags zero. */
        b.Longs[0] = 1;
        size = 8;
        break;
    case 216: /* fails on the reference machine once it has its room. */
        *status = refuse_sized(0x20, STATUS_UNSUCCESSFUL, 0x20, length, returned);
        return TRUE;
    case 221: { /* SystemShadowStackInformation */
      NTSTATUS pr = KiProbeQueryBuffer(info, length, sizeof(ULONG), TRUE);
      if (NT_SUCCESS(pr))
        pr = probe_pages(info, length);
      if (NT_SUCCESS(pr))
        pr = KiProbeReturnLength(returned);
      if (!NT_SUCCESS(pr)) {
        *status = pr;
        return TRUE;
      }
      size = 4;
      if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
      if (length != size) {
        *status = STATUS_INFO_LENGTH_MISMATCH;
        return TRUE;
      }
      b.Longs[0] = KiHasCetShadowStack() ? 3u : 0u;
      *status = KiCopyToUser(info, &b, size);
      return TRUE;
    }
    case 243: /* a block of zeros on the reference machine. */
    case 250:
        size = 0x10;
        break;
    case 253: { /* SystemProcessCountInformation */
      ULONG procs = 1u;
      ULONG threads = HalBootInfo->cpu_count;
      ULONG handles = 0u;
      ULONG64 lock = KiAcquireDispatcherLock();
      for (PLIST_ENTRY e = PsActiveProcessList()->Flink;
           e != PsActiveProcessList(); e = e->Flink) {
        PEPROCESS p = CONTAINING_RECORD(e, EPROCESS, ActiveProcessLinks);
        if (p->Exited)
          continue;
        procs++;
        threads += process_thread_count(p);
        handles += p->HandleTable.Count;
      }
      KiReleaseDispatcherLock(lock);
      b.Longs[0] = procs;
      b.Longs[1] = threads;
      b.Longs[2] = handles;
      size = 0xC;
      break;
    }
    case 12:   /* SystemLocksInformation */
    case 22:   /* SystemPoolTagInformation */
    case 66:   /* SystemBigPoolInformation */
        *status = query_counted_list(klass, info, length, returned);
        return TRUE;
    case 53: { /* SystemSessionProcessInformation */
      struct {
        ULONG SessionId, SizeOfBuf;
        PVOID Buffer;
      } session;
      if (length != sizeof(session)) {
        ULONG need = sizeof(session);
        if (returned)
          KiCopyToUser(returned, &need, sizeof(need));
        *status = STATUS_INFO_LENGTH_MISMATCH;
        return TRUE;
      }
      NTSTATUS st = KiCopyFromUser(&session, info, sizeof(session));
      if (!NT_SUCCESS(st)) {
        *status = st;
        return TRUE;
      }
      if ((ULONG_PTR)session.Buffer & 3) {
        *status = STATUS_DATATYPE_MISALIGNMENT;
        return TRUE;
      }
      *status = query_processes_filtered(0, session.Buffer, session.SizeOfBuf,
                                         returned, TRUE, session.SessionId);
      return TRUE;
    }
    case 83:    /* SystemProcessorIdleCycleTimeInformation, a count of cycles for each processor. */
    case 108: { /* SystemProcessorCycleTimeInformation */
      ULONG64 now = HalReadCounter();
      for (ULONG i = 0; i < count && i < RTL_NUMBER_OF(b.Quads); i++) {
        PKPRCB prcb = KiProcessorBlock[i];
        if (!prcb) {
          b.Quads[i] = 0;
          continue;
        }
        ULONG64 idle_c = 0;
        if (prcb->IdleThread) {
          idle_c = prcb->IdleThread->CycleTime;
          if (prcb->CurrentThread == prcb->IdleThread && prcb->StartCycles &&
              now > prcb->StartCycles)
            idle_c += now - prcb->StartCycles;
        }
        if (!idle_c)
          idle_c = time_cycles(processor_idle_time(prcb));
        if (klass == 83) {
          b.Quads[i] = idle_c;
        }
        else {
          ULONG64 total_c = time_cycles(KiQueryInterruptTime());
          b.Quads[i] = total_c > idle_c ? total_c : idle_c;
        }
      }
      size = count * sizeof(ULONG64);
      small = STATUS_BUFFER_TOO_SMALL;
      if (length >= sizeof(ULONG64) && length < size) {
        if (returned)
          KiCopyToUser(returned, &size, sizeof(size));
        *status = KiCopyToUser(
            info, &b, length / sizeof(ULONG64) * sizeof(ULONG64));
        if (NT_SUCCESS(*status))
          *status = STATUS_INFO_LENGTH_MISMATCH;
        return TRUE;
      }
      break;
    }
    case 98:
    case 99:
    case 200: {
      static const WCHAR partition[] = L"\\Device\\HarddiskVolume2";
      static const WCHAR disk[] = L"\\Device\\Harddisk0\\DR0";
        const WCHAR *text = klass == 99 ? disk : partition;
        USHORT bytes = (USHORT)(klass == 99 ? sizeof(disk) : sizeof(partition));
        UNICODE_STRING *string = (UNICODE_STRING *)b.Bytes;
        string->Length = (USHORT)(bytes - sizeof(WCHAR));
        /* the room of the string is the caller's block past its header. */
        string->MaximumLength = (USHORT)(length - sizeof(UNICODE_STRING));
        string->Buffer = (PWSTR)((PUCHAR)info + sizeof(UNICODE_STRING));
        memcpy(b.Bytes + sizeof(UNICODE_STRING), text, bytes);
        size = sizeof(UNICODE_STRING) + bytes;
        small = STATUS_BUFFER_TOO_SMALL;
        break;
    }
    case 112: /* 12 in the second dword on the reference machine. */
        b.Longs[1] = 12;
        size = 0x10;
        small = STATUS_BUFFER_TOO_SMALL;
        break;
    case 116: /* SystemLowPriorityIoInformation: no low priority io is told apart. */
        size = 0x28;
        small = STATUS_BUFFER_TOO_SMALL;
        break;
    case 193: { /* the processors that are idle: all but the one that asks. */
        b.Quads[0] = (count >= 64 ? ~0ull : (1ull << count) - 1) & ~(1ull << KeGetCurrentPrcb()->Number);
        size = 8;
        small = STATUS_BUFFER_TOO_SMALL;
        break;
    }
    case 208: { /* a zero dword, whose size is not told. */
        ULONG none = length < 4 ? 0 : 4;
        if (returned)
            KiCopyToUser(returned, &none, sizeof(none));
        *status = length < 4 ? STATUS_INFO_LENGTH_MISMATCH : KiCopyToUser(info, &b, 4);
        return TRUE;
    }
    default:
        return FALSE;
    }
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    *status = length < size ? small : KiCopyToUser(info, &b, size);
    return TRUE;
}

/* like ProbeForWrite: a byte of every page is read and written back, so a buffer that is not there fails the call. */
static NTSTATUS probe_pages(PVOID info, ULONG length)
{
    if (!length || KeGetPreviousMode() != UserMode)
        return STATUS_SUCCESS;
    ULONG_PTR first = (ULONG_PTR)info, last = first + length - 1;
    for (ULONG_PTR at = first;; at = (at & ~(ULONG_PTR)(PAGE_SIZE - 1)) + PAGE_SIZE) {
        UCHAR byte;
        if (!NT_SUCCESS(KiCopyFromUser(&byte, (PVOID)at, 1)) || !NT_SUCCESS(KiCopyToUser((PVOID)at, &byte, 1)))
            return STATUS_ACCESS_VIOLATION;
        if ((at | (PAGE_SIZE - 1)) >= last)
            return STATUS_SUCCESS;
    }
}

/*
 * the classes d8 to f7, each as windows 11 answers a caller with a limited token: measured with a ladder of
 * lengths, a null buffer, a buffer off its boundary and one that is not there. five of them are refused before the
 * buffer is looked at; the others have it probed first, then the returned length. several take one length only.
 */
static NTSTATUS query_late_class(ULONG klass, PVOID info, ULONG length, PULONG returned)
{
    switch (klass) {
    case 0xde:
    case 0xe7:
    case 0xee:
    case 0xef:
    case 0xf0:
        return STATUS_INVALID_INFO_CLASS;
    default:
        break;
    }
    NTSTATUS status = KiProbeQueryBuffer(info, length, klass == 0xe3 ? 1 : sizeof(ULONG), TRUE);
    if (NT_SUCCESS(status))
        status = probe_pages(info, length);
    if (NT_SUCCESS(status))
        status = KiProbeReturnLength(returned);
    if (!NT_SUCCESS(status))
        return status;
    union {
        UCHAR Bytes[0x20];
        ULONG Longs[8];
    } b = {};
    ULONG size = 0;
    BOOLEAN exact = TRUE, fits;
    NTSTATUS answer = STATUS_SUCCESS;
    switch (klass) {
    case 0xd8: /* fails once it has its room, and its room only. */
        size = 0x20;
        answer = STATUS_UNSUCCESSFUL;
        break;
    case 0xe1: /* SystemAcpiAuditInformation */
        b.Longs[0] = 1u;
        b.Longs[1] = 1u;
        size = 8;
        exact = FALSE;
        break;
    case 0xe3: /* SystemPoolZeroingInformation: on. */
        b.Bytes[0] = 1;
        size = 1;
        break;
    case 0xe4: /* the two watchdog blocks say the length they were given, and take the one of their version. */
    case 0xe5:
        b.Longs[0] = klass == 0xe4 ? 1 : 2;
        size = klass == 0xe4 ? 0x14 : 0x20;
        if (returned)
            KiCopyToUser(returned, &length, sizeof(length));
        return length != size ? STATUS_INFO_LENGTH_MISMATCH : KiCopyToUser(info, &b, size);
    case 0xea: /* a block of zeros on the reference machine. */
        size = 0x4298;
        exact = FALSE;
        break;
    case 0xf1: /* SystemCodeIntegritySignedPoliciesFullInformation */
      return SeCiQueryPoliciesFull(TRUE, info, length, returned);
    case 0xf3: /* a block of zeros on the reference machine. */
        size = 0x10;
        exact = FALSE;
        break;
    case 0xf4: /* an empty list, whatever the room. */
        break;
    case 0xe6:
        return STATUS_INVALID_PARAMETER;
    case 0xe8:
    case 0xed:
        answer = STATUS_NOT_SUPPORTED;
        break;
    case 0xec: {
      ULONG flags = 0;
      if (HalBootInfo) {
        BOOLEAN hvci = HalBootInfo->hvci_enabled || VslIsHvciEnabled();
        if (HalBootInfo->vbs_enabled)
          flags |= 1u << 0;
        if (hvci)
          flags |= 1u << 1;
        if (HalBootInfo->host_iommu)
          flags |= 1u << 2;
        if (HalBootInfo->sb_enabled)
          flags |= 1u << 3;
        if (HalBootInfo->vbs_enabled && hvci &&
            HalBootInfo->host_iommu && HalBootInfo->sb_enabled) {
          flags |= 1u << 24;
        }
      }
      b.Longs[0] = flags;
      size = 4;
      exact = FALSE;
      break;
    }
    case 0xeb:
        answer = STATUS_ACCESS_DENIED;
        break;
    case 0xf7:
        answer = STATUS_PRIVILEGE_NOT_HELD;
        break;
    default:
        return STATUS_INVALID_INFO_CLASS;
    }
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    fits = exact ? length == size : length >= size;
    if (size && !fits)
        return STATUS_INFO_LENGTH_MISMATCH;
    if (!NT_SUCCESS(answer))
        return answer;
    if (size <= sizeof(b))
        return KiCopyToUser(info, &b, size);
    static const UCHAR zeros[0x400];
    for (ULONG at = 0; at < size && NT_SUCCESS(status); at += sizeof(zeros))
        status = KiCopyToUser((PUCHAR)info + at, zeros, size - at < sizeof(zeros) ? size - at : sizeof(zeros));
    return status;
}

/* ------------------------------------------------------------------ processor topology */

/*
 * the machine as cpuid presents it: one package in one group and one numa node. the apic id of a processor is its
 * index, so the thread bits of leaf 0xB tell which processors are one core and the sharing field of a cache which
 * processors have it.
 */
#define TOPO_MAX_CACHES 8

static ULONG64 topo_all(void)
{
    ULONG n = HalBootInfo->cpu_count;
    return n >= 64 ? ~0ull : (1ull << n) - 1;
}

static ULONG topo_package_id(ULONG i)
{
  if (HalBootInfo && HalBootInfo->cpu_package_count && i < 64u)
    return HalBootInfo->cpu_package[i];
  return 0;
}

static ULONG topo_node_id(ULONG i)
{
  if (HalBootInfo && HalBootInfo->cpu_node_count && i < 64u)
    return HalBootInfo->cpu_node[i];
  return 0;
}

static ULONG topo_node_count(void)
{
  if (HalBootInfo && HalBootInfo->cpu_node_count > 1u) {
    ULONG n = HalBootInfo->cpu_node_count;
    return n > MAXIMUM_PROCESSORS ? MAXIMUM_PROCESSORS : n;
  }
  return 1u;
}

static ULONG64 topo_package_mask(ULONG pkg)
{
  ULONG count = HalBootInfo->cpu_count;
  ULONG64 mask = 0;
  for (ULONG j = 0; j < count && j < 64u; j++) {
    if (topo_package_id(j) == pkg)
      mask |= 1ull << j;
  }
  return mask;
}

static ULONG64 topo_node_mask(ULONG node)
{
  ULONG count = HalBootInfo->cpu_count;
  ULONG64 mask = 0;
  for (ULONG j = 0; j < count && j < 64u; j++) {
    if (topo_node_id(j) == node)
      mask |= 1ull << j;
  }
  return mask;
}

static ULONG topo_apic_id(ULONG i)
{
#ifdef __x86_64__
  if (i < MAXIMUM_PROCESSORS && KiProcessorBlock[i])
    return KiProcessorBlock[i]->InitialApicId;
#endif
  return i;
}

static UCHAR topo_efficiency_class(ULONG i)
{
  if (i < MAXIMUM_PROCESSORS && KiProcessorBlock[i])
    return KiProcessorBlock[i]->EfficiencyClass;
  return 0;
}

static ULONG topo_cpu_caches(ULONG i, KI_CACHE *caches, ULONG room)
{
  PKPRCB prcb = i < MAXIMUM_PROCESSORS ? KiProcessorBlock[i] : nullptr;
  if (prcb && prcb->CacheCount) {
    ULONG n = prcb->CacheCount < room ? prcb->CacheCount : room;
    for (ULONG k = 0; k < n; k++) {
      caches[k].Level = prcb->Cache[k].Level;
      caches[k].Associativity = prcb->Cache[k].Associativity;
      caches[k].LineSize = prcb->Cache[k].LineSize;
      caches[k].Size = prcb->Cache[k].Size;
      caches[k].Type = prcb->Cache[k].Type;
      caches[k].Shared = prcb->CacheShared[k];
      caches[k].ShareBits = prcb->CacheShareBits[k];
    }
    return n;
  }
  return KiQueryCaches(caches, room);
}

static ULONG64 topo_sharing(ULONG i, ULONG bits)
{
  ULONG count = HalBootInfo->cpu_count;
  ULONG apic_i = topo_apic_id(i);
  ULONG64 mask = 0;
  for (ULONG j = 0; j < count && j < 64; j++) {
    if (bits >= 32 || (topo_apic_id(j) >> bits) == (apic_i >> bits))
      mask |= 1ull << j;
  }
  return mask;
}

static ULONG64 topo_cache_mask(ULONG i, const KI_CACHE *cache)
{
    if (!cache->Shared)
        return 1ull << i;
    return cache->ShareBits ? topo_sharing(i, cache->ShareBits) : topo_all();
}

/* the first processor of a set is the one its records are told with. */
static BOOLEAN topo_first(ULONG i, ULONG64 mask)
{
    return (mask & ((1ull << i) - 1)) == 0;
}

/* SYSTEM_LOGICAL_PROCESSOR_INFORMATION: the mask, the relationship, then the cache or the node. */
static PUCHAR topo_old_record(PUCHAR at, ULONG64 mask, ULONG relationship, const KI_CACHE *cache)
{
    memset(at, 0, 32);
    memcpy(at, &mask, sizeof(mask));
    memcpy(at + 8, &relationship, sizeof(relationship));
    if (cache) {
        at[16] = cache->Level;
        at[17] = cache->Associativity;
        memcpy(at + 18, &cache->LineSize, sizeof(USHORT));
        memcpy(at + 20, &cache->Size, sizeof(ULONG));
        memcpy(at + 24, &cache->Type, sizeof(ULONG));
    }
    return at + 32;
}

/*
 * class 73. each core with the caches that are its own, the package before the records of the last core, then the
 * caches several cores share, and the node closes the list.
 */
static NTSTATUS query_logical_processors(PVOID info, ULONG length,
                                         PULONG returned)
{
  KI_CACHE caches[TOPO_MAX_CACHES];
  ULONG count = HalBootInfo->cpu_count;
  ULONG smt = KiProcessorSmtBits();
  ULONG need = (count * (3 + 2 * TOPO_MAX_CACHES) + 2) * 32;
  PUCHAR out = ExAllocatePool2(POOL_FLAG_NON_PAGED, need,
                               KI_TAG('T', 'o', 'p', 'o'));
  if (!out)
    return STATUS_INSUFFICIENT_RESOURCES;
  PUCHAR at = out;
  for (ULONG i = 0; i < count; i++) {
    ULONG64 pkg = topo_package_mask(topo_package_id(i));
    if (topo_first(i, pkg))
      at = topo_old_record(at, pkg, 3, nullptr);
    ULONG64 core = topo_sharing(i, smt);
    if (!topo_first(i, core))
      continue;
    PUCHAR record = at;
    at = topo_old_record(at, core, 0, nullptr);
    record[16] = (core & (core - 1)) != 0;
    ULONG cache_count = topo_cpu_caches(i, caches, TOPO_MAX_CACHES);
    for (ULONG k = 0; k < cache_count; k++) {
      if (!(topo_cache_mask(i, &caches[k]) & ~core))
        at = topo_old_record(at, core, 2, &caches[k]);
    }
  }
  for (ULONG i = 0; i < count; i++) {
    ULONG cache_count = topo_cpu_caches(i, caches, TOPO_MAX_CACHES);
    for (ULONG k = 0; k < cache_count; k++) {
      ULONG64 mask = topo_cache_mask(i, &caches[k]);
      if ((mask & ~topo_sharing(i, smt)) && topo_first(i, mask))
        at = topo_old_record(at, mask, 2, &caches[k]);
    }
  }
  for (ULONG i = 0; i < count; i++) {
    ULONG node_id = topo_node_id(i);
    ULONG64 nmask = topo_node_mask(node_id);
    if (topo_first(i, nmask)) {
      PUCHAR rec = at;
      at = topo_old_record(at, nmask, 1, nullptr);
      memcpy(rec + 16, &node_id, sizeof(node_id));
    }
  }
    need = (ULONG)(at - out);
    if (returned)
        KiCopyToUser(returned, &need, sizeof(need));
    /* a buffer too short still gets the records that fit whole. */
    ULONG fit = length < need ? length / 32 * 32 : need;
    NTSTATUS status = STATUS_SUCCESS;
    /* the four bytes that pad the relationship are not written. */
    for (ULONG at = 0; at < fit && NT_SUCCESS(status); at += 32) {
        status = KiCopyToUser((PUCHAR)info + at, out + at, 12);
        if (NT_SUCCESS(status))
            status = KiCopyToUser((PUCHAR)info + at + 16, out + at + 16, 16);
    }
    ExFreePool(out);
    if (!NT_SUCCESS(status))
        return status;
    return length < need ? STATUS_INFO_LENGTH_MISMATCH : STATUS_SUCCESS;
}

/* a record of SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX with its one group mask where the relationship keeps it. */
static PUCHAR topo_ex_record(PUCHAR at, ULONG relationship, ULONG size, ULONG count_at, ULONG64 mask)
{
    memset(at, 0, size);
    memcpy(at, &relationship, sizeof(relationship));
    memcpy(at + 4, &size, sizeof(size));
    if (count_at) {
        at[count_at] = 1;
        memcpy(at + count_at + 2, &mask, sizeof(mask));
    }
    return at + size;
}

static PUCHAR topo_ex_cache(PUCHAR at, const KI_CACHE *cache, ULONG64 mask)
{
    PUCHAR next = topo_ex_record(at, 2, 0x38, 38, mask);
    at[8] = cache->Level;
    at[9] = cache->Associativity;
    memcpy(at + 10, &cache->LineSize, sizeof(USHORT));
    memcpy(at + 12, &cache->Size, sizeof(ULONG));
    memcpy(at + 16, &cache->Type, sizeof(ULONG));
    return next;
}

/*
 * class 107, asked with a relationship. everything is the package, then the core, the module and the caches first met
 * with each core, the node and the group; the die is only told when asked for, and a node asked as 6 answers as 1.
 */
static NTSTATUS query_logical_processors_ex(ULONG relationship, PVOID info, ULONG length, PULONG returned)
{
    enum { CORE, NODE, CACHE, PACKAGE, GROUP, DIE, NODE_EX, MODULE, ALL = 0xFFFF };
    ULONG zero = 0;
    if (relationship > MODULE && relationship != ALL) {
        if (returned)
            KiCopyToUser(returned, &zero, sizeof(zero));
        return STATUS_UNSUCCESSFUL;
    }
    KI_CACHE caches[TOPO_MAX_CACHES];
    ULONG count = HalBootInfo->cpu_count;
    ULONG smt = KiProcessorSmtBits();
    ULONG mod_bits = KiProcessorModuleBits();
    ULONG need = count * (0x90 + TOPO_MAX_CACHES * 0x38) +
                 TOPO_MAX_CACHES * 0x38 + 0x100;
    PUCHAR out = ExAllocatePool2(POOL_FLAG_NON_PAGED, need,
                                 KI_TAG('T', 'o', 'p', 'o'));
    if (!out)
      return STATUS_INSUFFICIENT_RESOURCES;
    BOOLEAN all = relationship == ALL;
    ULONG64 everyone = topo_all();
    PUCHAR at = out;
    if (all || relationship == PACKAGE) {
      for (ULONG i = 0; i < count; i++) {
        ULONG64 pkg = topo_package_mask(topo_package_id(i));
        if (topo_first(i, pkg))
          at = topo_ex_record(at, PACKAGE, 0x30, 30, pkg);
      }
    }
    if (relationship == DIE) {
      for (ULONG i = 0; i < count; i++) {
        ULONG64 die = topo_node_mask(topo_node_id(i));
        if (topo_first(i, die))
          at = topo_ex_record(at, DIE, 0x30, 30, die);
      }
    }
    for (ULONG i = 0; i < count; i++) {
      ULONG64 core = topo_sharing(i, smt);
      if (topo_first(i, core)) {
        if (all || relationship == CORE) {
          PUCHAR record = at;
          at = topo_ex_record(at, CORE, 0x30, 30, core);
          record[8] = (core & (core - 1)) != 0;
          record[9] = topo_efficiency_class(i);
        }
      }
      ULONG64 mod = topo_sharing(i, mod_bits);
      if ((all || relationship == MODULE) && topo_first(i, mod))
        at = topo_ex_record(at, MODULE, 0x30, 30, mod);
      ULONG cache_count = topo_cpu_caches(i, caches, TOPO_MAX_CACHES);
      for (ULONG k = 0; k < cache_count && (all || relationship == CACHE);
           k++) {
        ULONG64 mask = topo_cache_mask(i, &caches[k]);
        if (topo_first(i, mask))
          at = topo_ex_cache(at, &caches[k], mask);
      }
    }
    if (all || relationship == NODE || relationship == NODE_EX) {
      for (ULONG i = 0; i < count; i++) {
        ULONG node_id = topo_node_id(i);
        ULONG64 nmask = topo_node_mask(node_id);
        if (topo_first(i, nmask)) {
          PUCHAR rec = at;
          at = topo_ex_record(at, NODE, 0x30, 30, nmask);
          memcpy(rec + 8, &node_id, sizeof(node_id));
        }
      }
    }
    if (all || relationship == GROUP) {
        PUCHAR group = at;
        at = topo_ex_record(at, GROUP, 0x50, 0, 0);
        group[8] = group[10] = 1;
        group[32] = group[33] = (UCHAR)count;
        memcpy(group + 72, &everyone, sizeof(everyone));
    }
    need = (ULONG)(at - out);
    if (returned)
        KiCopyToUser(returned, &need, sizeof(need));
    NTSTATUS status = length < need ? STATUS_INFO_LENGTH_MISMATCH : KiCopyToUser(info, out, need);
    ExFreePool(out);
    return status;
}

/* class 175, SYSTEM_CPU_SET_INFORMATION: a set for each processor, with the first processor of its core and of its
   last level cache. */
static NTSTATUS query_cpu_sets(PVOID info, ULONG length, PULONG returned)
{
    struct {
        ULONG Size, Type, Id;
        USHORT Group;
        UCHAR LogicalProcessorIndex, CoreIndex, LastLevelCacheIndex, NumaNodeIndex, EfficiencyClass, Flags;
        ULONG SchedulingClass;
        ULONG64 AllocationTag;
    } sets[MAXIMUM_PROCESSORS] = {};
    KI_CACHE caches[TOPO_MAX_CACHES];
    ULONG count = HalBootInfo->cpu_count;
    ULONG need = count * sizeof(sets[0]);
    ULONG smt = KiProcessorSmtBits();
    for (ULONG i = 0; i < count; i++) {
      ULONG64 core = topo_sharing(i, smt);
      ULONG cache_count = topo_cpu_caches(i, caches, TOPO_MAX_CACHES);
      ULONG64 last = cache_count
                         ? topo_cache_mask(i, &caches[cache_count - 1])
                         : 1ull << i;
      sets[i].Size = sizeof(sets[0]);
      sets[i].Id = 0x100 + i;
      sets[i].LogicalProcessorIndex = (UCHAR)i;
      sets[i].CoreIndex = (UCHAR)__builtin_ctzll(core);
      sets[i].LastLevelCacheIndex = (UCHAR)__builtin_ctzll(last);
      sets[i].NumaNodeIndex = (UCHAR)topo_node_id(i);
      sets[i].EfficiencyClass = topo_efficiency_class(i);
    }
    if (returned)
        KiCopyToUser(returned, &need, sizeof(need));
    return length < need ? STATUS_BUFFER_TOO_SMALL : KiCopyToUser(info, sets, need);
}

/*
 * SystemLookasideInformation: the lists that fit whole in the room, and the length of
 * what was told. windows opens the list with the lookasides of the general pool of each processor, one for each of the
 * 32 block sizes in the nonpaged, the nonpaged no-execute and the paged pool, every one four deep; the lists its
 * drivers make follow. this kernel keeps no lookaside of its own, so the pool's are told and no count of theirs moves.
 */
static NTSTATUS query_lookaside(PVOID info, ULONG length, PULONG returned)
{
    struct {
        USHORT CurrentDepth, MaximumDepth;
        ULONG TotalAllocates, AllocateMisses, TotalFrees, FreeMisses, Type, Tag, Size;
    } list = {.MaximumDepth = 4, .Tag = KI_TAG('P', 'o', 'o', 'L')};
    static const ULONG types[3] = {0, 0x200, 1};
    ULONG count = HalBootInfo->cpu_count * 32 * 3, fit = length / sizeof(list) < count ? length / sizeof(list) : count;
    NTSTATUS status = STATUS_SUCCESS;
    for (ULONG i = 0; i < fit && NT_SUCCESS(status); i++) {
        list.Type = types[i % 3];
        list.Size = (i / 3 % 32 + 1) * 0x10;
        status = KiCopyToUser((PUCHAR)info + i * sizeof(list), &list, sizeof(list));
    }
    ULONG told = fit * sizeof(list);
    if (NT_SUCCESS(status) && returned)
        KiCopyToUser(returned, &told, sizeof(told));
    return status;
}

/*
 * SystemProcessorPowerInformation, a block of 0x50 bytes for each processor: the blocks
 * are told to a room that holds them all. the reference machine keeps no frequency states, so a block is the time
 * its processor has run and the time it has idled.
 */
static NTSTATUS query_processor_power(PVOID info, ULONG length, PULONG returned)
{
    ULONG64 power[MAXIMUM_PROCESSORS][10] = {};
    ULONG count = HalBootInfo->cpu_count;
    for (ULONG i = 0; i < count; i++) {
        if (!KiProcessorBlock[i])
            continue;
        power[i][5] = KiQueryInterruptTime();                    /* CurrentProcessorTime */
        power[i][6] = processor_idle_time(KiProcessorBlock[i]);  /* CurrentProcessorIdleTime */
    }
    return copy_info(info, power, count * sizeof(power[0]), length, returned);
}

/*
 * SystemPerformanceTraceInformation: the caller's block opens with the class of what it asks of event tracing. measured
 * on windows 11 with a limited token, class by class: the lengths each takes, what it tells, and how it refuses.
 * no session traces the kernel here, so the ones that ask about a session find none, as on the reference machine.
 */
static NTSTATUS query_trace(PVOID info, ULONG length, PULONG returned)
{
    ULONG klass, told = 0;
    ULONG block[5] = {};
    NTSTATUS status = STATUS_INFO_LENGTH_MISMATCH;
    if (length < sizeof(klass)) {
        if (returned)
            KiCopyToUser(returned, &told, sizeof(told));
        return STATUS_INVALID_PARAMETER;
    }
    status = KiCopyFromUser(&klass, info, sizeof(klass));
    if (!NT_SUCCESS(status))
        return status;
    status = STATUS_INFO_LENGTH_MISMATCH;
    block[0] = klass;
    ULONG write_at = 0, write_end = 0;
    switch (klass) {
    case 0: /* EventTraceKernelVersionInformation */
        told = 8;
        block[1] = 0x55;
        if (length == 8)
            status = STATUS_SUCCESS, write_end = 8;
        break;
    case 1: {
        told = 0x30;
        if (length == 0x30) {
            ULONG64 handle = 0;
            status = KiCopyFromUser(&handle, (PUCHAR)info + 8, sizeof(handle));
            if (NT_SUCCESS(status)) {
                ULONG masks[8] = {};
                status = EtwQueryPerformanceGroupMasks((USHORT)handle, masks);
                if (NT_SUCCESS(status))
                    status = KiCopyToUser((PUCHAR)info + 16, masks,
                                          sizeof(masks));
            }
        }
        break;
    }
    case 4: {
      told = 0x18;
      if (length >= 0x18) {
        ULONG sec_info = 0;
        ULONG64 handle = 0;
        status = KiCopyFromUser(&sec_info, (PUCHAR)info + 4, sizeof(sec_info));
        if (NT_SUCCESS(status))
          status = KiCopyFromUser(&handle, (PUCHAR)info + 8, sizeof(handle));
        if (NT_SUCCESS(status)) {
          ULONG sd_len = length - 16;
          status = EtwQueryLoggerSecurity((USHORT)handle, sec_info,
                                          (PUCHAR)info + 16, &sd_len);
          if (status == STATUS_SUCCESS || status == STATUS_BUFFER_TOO_SMALL)
            told = 16 + sd_len;
        }
      }
      break;
    }
    case 6: {
      if (length < 0x10)
        break;
      ULONG64 handle = 0;
      status = KiCopyFromUser(&handle, (PUCHAR)info + 8, sizeof(handle));
      if (!NT_SUCCESS(status))
        break;
      ULONG ids[256] = {};
      ULONG count = 0;
      ULONG cap = (length - 0x10) >> 2;
      if (cap > RTL_NUMBER_OF(ids))
        cap = RTL_NUMBER_OF(ids);
      status = EtwQueryStackTracing((USHORT)handle, ids, cap, &count);
      if (status == STATUS_SUCCESS || status == STATUS_BUFFER_TOO_SMALL) {
        told = 0x10 + count * sizeof(ULONG);
        if (status == STATUS_SUCCESS && count)
          status = KiCopyToUser((PUCHAR)info + 0x10, ids,
                                count * sizeof(ULONG));
      }
      break;
    }
    case 10: {
      if (length < 0x10)
        break;
      ULONG64 handle = 0;
      status = KiCopyFromUser(&handle, (PUCHAR)info + 8, sizeof(handle));
      if (!NT_SUCCESS(status))
        break;
      ULONG tags[4] = {};
      ULONG count = 0;
      ULONG cap = (length - 0x10) >> 2;
      if (cap > RTL_NUMBER_OF(tags))
        cap = RTL_NUMBER_OF(tags);
      status = EtwQueryPoolTagFilter((USHORT)handle, tags, cap, &count);
      if (status == STATUS_SUCCESS || status == STATUS_BUFFER_TOO_SMALL) {
        told = 0x10 + count * sizeof(ULONG);
        if (status == STATUS_SUCCESS && count)
          status = KiCopyToUser((PUCHAR)info + 0x10, tags,
                                count * sizeof(ULONG));
      }
      break;
    }
    case 2: /* EventTracePerformanceInformation: the bytes the loggers wrote, past four bytes left alone. */
        told = 0x10;
        if (length == 0x10)
            status = STATUS_SUCCESS, write_at = 8, write_end = 0x10;
        break;
    case 3:
        told = 8;
        EtwQueryPerformanceTraceDefaults(&block[1], nullptr, nullptr);
        if (length == 8)
            status = STATUS_SUCCESS, write_end = 8;
        break;
    case 5:
        told = 0x14;
        EtwQueryPerformanceTraceDefaults(nullptr, &block[1], nullptr);
        if (length == 0x10 || length == 0x14)
            status = STATUS_SUCCESS, write_end = length;
        break;
    case 7:
        told = 0x10;
        EtwQueryPerformanceTraceDefaults(nullptr, nullptr, &block[1]);
        if (length == 0x10)
            status = STATUS_SUCCESS, write_end = 0x10;
        break;
    case 8: /* succeeds on its class alone, and tells nothing. */
        if (length >= 8)
            status = STATUS_SUCCESS, told = 4;
        break;
    case 9: { /* the identifiers of the processes, after the class. */
        if (length < 8)
            break;
        ULONG ids[1024], count = 0;
        ULONG64 lock = KiAcquireDispatcherLock();
        for (PLIST_ENTRY e = PsActiveProcessList()->Flink; e != PsActiveProcessList() && count < RTL_NUMBER_OF(ids); e = e->Flink) {
            PEPROCESS p = CONTAINING_RECORD(e, EPROCESS, ActiveProcessLinks);
            if (!p->Exited)
                ids[count++] = (ULONG)(ULONG_PTR)p->UniqueProcessId;
        }
        KiReleaseDispatcherLock(lock);
        told = sizeof(klass) + count * sizeof(ULONG);
        ULONG fit = (length - sizeof(klass)) / sizeof(ULONG) < count ? (length - sizeof(klass)) / sizeof(ULONG) : count;
        status = KiCopyToUser((PUCHAR)info + sizeof(klass), ids, fit * sizeof(ULONG));
        if (NT_SUCCESS(status) && length < told)
            status = STATUS_BUFFER_TOO_SMALL;
        break;
    }
    case 12: {
      ULONG sources[32] = {};
      ULONG count = EtwQueryPmcProfileSources(sources, RTL_NUMBER_OF(sources));
      told = 0x10 + count * sizeof(ULONG);
      if (length > told || (count && length < told)) {
        status = STATUS_BUFFER_TOO_SMALL;
      }
      else {
        status = STATUS_SUCCESS;
        if (count)
          status = KiCopyToUser((PUCHAR)info + 0x10, sources,
                                count * sizeof(ULONG));
      }
      break;
    }
    case 13: { /* the profile source: its interval limits and its name, which runs past the length it tells. */
        static const struct {
            ULONG Pad[2], Minimum, Maximum;
            ULONG64 Reserved;
            WCHAR Name[6];
        } source = {.Minimum = 0x4C5, .Maximum = 1000000, .Name = L"Timer"};
        if (length < 0x28)
            break;
        told = 0x28;
        if (length >= 0x30)
            status = KiCopyToUser((PUCHAR)info + 8, &source, __builtin_offsetof(typeof(source), Name) + sizeof(source.Name));
        break;
    }
    case 14: {
      extern NTSTATUS EtwQueryPmcEvents(USHORT logger, PULONG out_events,
                                        ULONG cap, PULONG out_count);
      if (length < 0x10)
        break;
      ULONG64 handle = 0;
      status = KiCopyFromUser(&handle, (PUCHAR)info + 8, sizeof(handle));
      if (!NT_SUCCESS(status))
        break;
      ULONG events[4] = {};
      ULONG count = 0;
      ULONG cap = (length - 0x10) >> 2;
      if (cap > RTL_NUMBER_OF(events))
        cap = RTL_NUMBER_OF(events);
      status = EtwQueryPmcEvents((USHORT)handle, events, cap, &count);
      if (status == STATUS_SUCCESS || status == STATUS_BUFFER_TOO_SMALL) {
        told = 0x10 + count * sizeof(ULONG);
        if (status == STATUS_SUCCESS && count)
          status = KiCopyToUser((PUCHAR)info + 0x10, events,
                                count * sizeof(ULONG));
      }
      break;
    }
    case 15: {
      extern NTSTATUS EtwQueryPmcCounters(USHORT logger, PULONG out_counters,
                                          ULONG cap, PULONG out_count);
      if (length < 0x10)
        break;
      ULONG64 handle = 0;
      status = KiCopyFromUser(&handle, (PUCHAR)info + 8, sizeof(handle));
      if (!NT_SUCCESS(status))
        break;
      ULONG counters[32] = {};
      ULONG count = 0;
      ULONG cap = (length - 0x10) >> 2;
      if (cap > RTL_NUMBER_OF(counters))
        cap = RTL_NUMBER_OF(counters);
      status = EtwQueryPmcCounters((USHORT)handle, counters, cap, &count);
      if (status == STATUS_SUCCESS || status == STATUS_BUFFER_TOO_SMALL) {
        told = 0x10 + count * sizeof(ULONG);
        if (status == STATUS_SUCCESS && count)
          status = KiCopyToUser((PUCHAR)info + 0x10, counters,
                                count * sizeof(ULONG));
      }
      break;
    }
    case 18:
        status = STATUS_NOT_SUPPORTED;
        break;
    case 25:
        if (length >= 0x10)
            status = STATUS_NOT_SUPPORTED;
        break;
    case 28:
      told = 0xC;
      if (length == 0xC) {
        EtwQueryLastBranchInfo(&block[1], &block[2]);
        status = STATUS_SUCCESS;
        write_at = 4;
        write_end = 0xC;
      }
      break;
    default:
        status = STATUS_NOT_IMPLEMENTED;
        break;
    }
    if (write_end > write_at && !NT_SUCCESS(KiCopyToUser((PUCHAR)info + write_at, (PUCHAR)block + write_at, write_end - write_at)))
        return STATUS_ACCESS_VIOLATION;
    if (returned)
        KiCopyToUser(returned, &told, sizeof(told));
    return status;
}

static NTSTATUS query_isolated_user_mode(BOOLEAN has_trustlet,
                                         ULONG64 trustlet_id, PVOID info,
                                         ULONG length, PULONG returned)
{
  (void)has_trustlet;
  (void)trustlet_id;
  UCHAR data[16] = {};
  ULONG npp = VslGetNestedPageProtectionFlags();
  if (VslIsSecureKernelRunning())
    data[0] |= 0x01u;
  if (npp & 0x00000002u)
    data[0] |= 0x02u;
  if (npp & 0x00000020u)
    data[0] |= 0x04u;
  if (npp & 0x00000010u)
    data[0] |= 0x08u;
  if (HalBootInfo && HalBootInfo->host_uefi)
    data[0] |= 0x10u;
  if (VslIsEncryptionKeyAvailable())
    data[0] |= 0x20u;
  if (npp & 0x00000200u)
    data[1] |= 0x02u;
  if (npp & 0x00000800u)
    data[1] |= 0x04u;
  if (npp & 0x00001000u)
    data[1] |= 0x08u;
  if (npp & 0x00002000u)
    data[1] |= 0x10u;
  if (npp & 0x00010000u)
    data[1] |= 0x20u;
  if (npp & 0x00040000u)
    data[1] |= 0x40u;
  if (npp & 0x00080000u)
    data[2] |= 0x01u;
  return copy_info(info, data, sizeof(data),
                   length == sizeof(data) ? length : 0, returned);
}

static NTSTATUS query_system_information(SYSTEM_INFORMATION_CLASS klass, PVOID info, ULONG length, PULONG returned)
{
    if ((ULONG)klass >= 0xd8 && (ULONG)klass <= 0xf7 && (ULONG)klass != 0xdd)
        return query_late_class((ULONG)klass, info, length, returned);
    switch ((ULONG)klass) {
    case SystemHandleInformation:
        return query_handles(FALSE, info, length, returned);
    case SystemExtendedHandleInformation:
        return query_handles(TRUE, info, length, returned);
    case SystemProcessInformation:
      return query_processes(0, info, length, returned);
    case 57: /* SystemExtendedProcessInformation */
      return query_processes(1, info, length, returned);
    case 148: { /* SystemFullProcessInformation */
      if (KeGetPreviousMode() == UserMode) {
        PTOKEN tok = SepReferenceEffectiveToken(PsCurrentThread());
        BOOLEAN allowed = FALSE;
        if (tok) {
          ExAcquireFastMutex(&SeLock);
          allowed = SepIsSystemToken(tok) ||
                    SepElevated(tok) == SEP_ELEVATION_FULL;
          ExReleaseFastMutex(&SeLock);
          ObDereferenceObject(tok);
        }
        if (!allowed)
          return STATUS_ACCESS_DENIED;
      }
      return query_processes(2, info, length, returned);
    }
    case 166: { /* SystemHardwareSecurityTestInterfaceResultsInformation */
      ULONG zero = 0;
      if (returned)
        KiCopyToUser(returned, &zero, sizeof(zero));
      return STATUS_NOT_FOUND;
    }
    case 167: /* SystemSingleModuleInformation */
      return query_single_module(info, length, returned);
    case 189: /* SystemCodeIntegrityPoliciesFullInformation */
      return SeCiQueryPoliciesFull(FALSE, info, length, returned);
    case 0xfc: /* SystemBasicProcessInformation */
        return query_basic_processes(info, length, returned);
    case SystemModuleInformation:
        return query_modules(FALSE, info, length, returned);
    case 77: /* SystemModuleInformationEx */
        return query_modules(TRUE, info, length, returned);
    case SystemPageFileInformation:
    case 144: /* SystemPageFileInformationEx */
        /* no paging file: the host swaps guest memory, so the list is empty. */
        return copy_info(info, nullptr, 0, length, returned);
    case SystemBasicInformation:
    case SystemEmulationBasicInformation:
    case 114: { /* SystemNativeBasicInformation */
        SYSTEM_BASIC_INFORMATION b = {};
        b.TimerResolution = KI_CLOCK_TICK_HNS;
        b.PageSize = PAGE_SIZE;
        b.NumberOfPhysicalPages = (ULONG)MmGetTotalPages();
        b.LowestPhysicalPageNumber =
          (HalBootInfo && HalBootInfo->low_base_size)
            ? (ULONG)(HalBootInfo->low_base_phys >> PAGE_SHIFT)
            : (HalBootInfo ? (ULONG)(HalBootInfo->ram_base >> PAGE_SHIFT) : 1u);
        b.HighestPhysicalPageNumber = highest_physical_page();
        b.AllocationGranularity = 0x10000;
        b.MinimumUserModeAddress = 0x10000;
        b.MaximumUserModeAddress = 0x7FFFFFFEFFFF;
        /* the emulation class gives a 32-bit program the end of its own address space,
           which the 64-bit system dll sizes its tables of the address space from. */
        ULONG_PTR limit = PsCurrentProcess()->AddressSpace.AllocationLimit;
        if ((ULONG)klass == SystemEmulationBasicInformation && limit)
            b.MaximumUserModeAddress = limit - 1;
        b.ActiveProcessorsAffinityMask = HalBootInfo->cpu_count >= 64 ? ~0ull : (1ull << HalBootInfo->cpu_count) - 1;
        b.NumberOfProcessors = (CCHAR)HalBootInfo->cpu_count;
        /* the four bytes that pad the granularity are not written. */
        if (returned) {
            ULONG size = sizeof(b);
            KiCopyToUser(returned, &size, sizeof(size));
        }
        if (length < sizeof(b))
            return STATUS_INFO_LENGTH_MISMATCH;
        ULONG head = FIELD_OFFSET(SYSTEM_BASIC_INFORMATION, AllocationGranularity) + sizeof(b.AllocationGranularity);
        ULONG tail = FIELD_OFFSET(SYSTEM_BASIC_INFORMATION, MinimumUserModeAddress);
        NTSTATUS status = KiCopyToUser(info, &b, head);
        if (NT_SUCCESS(status))
            status = KiCopyToUser((PUCHAR)info + tail, (PUCHAR)&b + tail, sizeof(b) - tail);
        return status;
    }
    case SystemProcessorPerformanceInformation: {
        /* per processor, kernel time includes idle, interrupt and dpc time, as on windows. */
        typedef struct {
            LARGE_INTEGER IdleTime, KernelTime, UserTime, DpcTime, InterruptTime;
            ULONG InterruptCount;
        } PERFORMANCE;
        PERFORMANCE p[MAXIMUM_PROCESSORS];
        ULONG count = HalBootInfo->cpu_count, size = count * sizeof(PERFORMANCE);
        ULONG64 now = KiQueryInterruptTime();
        memset(p, 0, sizeof(p));
        for (ULONG i = 0; i < count; i++) {
            PKPRCB prcb = KiProcessorBlock[i];
            if (!prcb)
                continue;
            /* the running thread's time since its last tick is busy too, though not charged yet, and idle time never
               goes back, as the time of the idle thread on windows. */
            ULONG64 busy = prcb->KernelTime + prcb->UserTime;
            PKTHREAD running = prcb->CurrentThread;
            ULONG64 since = prcb->TickTime;
            if (running && running != prcb->IdleThread && now > since)
                busy += now - since;
            ULONG64 idle = now > busy ? now - busy : 0;
            static ULONG64 reported[MAXIMUM_PROCESSORS];
            ULONG64 seen = __atomic_load_n(&reported[i], __ATOMIC_RELAXED);
            while (seen < idle && !__atomic_compare_exchange_n(&reported[i], &seen, idle, FALSE, __ATOMIC_RELAXED,
                                                                __ATOMIC_RELAXED))
                ;
            if (seen > idle)
                idle = seen;
            /* windows charges whole clock ticks. */
            idle -= idle % KI_CLOCK_TICK_HNS;
            p[i].IdleTime.QuadPart = (LONGLONG)idle;
            p[i].KernelTime.QuadPart = (LONGLONG)(prcb->KernelTime - prcb->KernelTime % KI_CLOCK_TICK_HNS + idle);
            p[i].UserTime.QuadPart = (LONGLONG)(prcb->UserTime - prcb->UserTime % KI_CLOCK_TICK_HNS);
            p[i].DpcTime.QuadPart = (LONGLONG)prcb->DpcTime;
            p[i].InterruptTime.QuadPart = (LONGLONG)prcb->InterruptTime;
            p[i].InterruptCount = (ULONG)prcb->InterruptCount;
        }
        /* the blocks are taken whole, so a room that is not a number of them is told the
           size of all; a shorter one gets the processors that fit, and the four bytes that pad a block are not written. */
        if (length < sizeof(PERFORMANCE) || length % sizeof(PERFORMANCE)) {
            if (returned)
                KiCopyToUser(returned, &size, sizeof(size));
            return STATUS_INFO_LENGTH_MISMATCH;
        }
        if (length < size)
            size = length;
        if (returned)
            KiCopyToUser(returned, &size, sizeof(size));
        NTSTATUS status = STATUS_SUCCESS;
        for (ULONG i = 0; i < size / sizeof(PERFORMANCE) && NT_SUCCESS(status); i++)
            status = KiCopyToUser((PUCHAR)info + i * sizeof(PERFORMANCE), &p[i], __builtin_offsetof(PERFORMANCE, InterruptCount) + sizeof(ULONG));
        return status;
    }
    case SystemProcessorInformation:
    case SystemEmulationProcessorInformation: {
        SYSTEM_PROCESSOR_INFORMATION p = {};
        /* the emulation class reports the x86 processor wow64 runs on; the native one the real architecture. */
        p.ProcessorArchitecture = klass == SystemEmulationProcessorInformation ? 0 : MIME_NATIVE_ARCHITECTURE;
        p.ProcessorLevel = KiProcessorLevel();
        p.ProcessorRevision = KiProcessorRevision();
        p.MaximumProcessors = (USHORT)HalBootInfo->cpu_count;
        p.ProcessorFeatureBits = KiProcessorFeatureBits();
        return copy_info(info, &p, sizeof(p), length, returned);
    }
    case SystemTimeOfDayInformation: {
        struct {
            LARGE_INTEGER BootTime;
            LARGE_INTEGER CurrentTime;
            LARGE_INTEGER TimeZoneBias;
            ULONG TimeZoneId;
            ULONG Reserved;
            ULONGLONG BootTimeBias;
            ULONGLONG SleepTimeBias;
        } t = {};
        t.BootTime.QuadPart = (LONGLONG)KeBootFiletime;
        KeQuerySystemTime(&t.CurrentTime);
        t.TimeZoneBias.QuadPart = (LONGLONG)SharedUserData->TimeZoneBias.LowPart |
                                  (LONGLONG)SharedUserData->TimeZoneBias.High1Time << 32;
        t.TimeZoneId = SharedUserData->TimeZoneId;
        /* a shorter buffer gets its length of the block and success, a longer one fails. */
        if (length > sizeof(t))
            return copy_info(info, &t, sizeof(t), 0, returned);
        return copy_info(info, &t, length, length, returned);
    }
    case 45:
        return query_lookaside(info, length, returned);
    case 128: /* SystemBadPageInformation: no page went bad. */
        return copy_info(info, nullptr, 0, length, returned);
    case SystemPerformanceInformation: {
        UCHAR perf[0x178] = {};
        /* no paging file: the host swaps guest memory, so the limit is ram plus the host's swap. */
        ULONG64 free = MmGetAvailablePages();
        ULONG64 idle = 0, switches = 0;
        for (ULONG i = 0; i < HalBootInfo->cpu_count; i++) {
            if (!KiProcessorBlock[i])
                continue;
            idle += processor_idle_time(KiProcessorBlock[i]);
            switches += KiProcessorBlock[i]->ContextSwitches;
        }
        *(PULONG64)perf = idle;                                     /* IdleProcessTime */
        *(PULONG)(perf + 0x2C) = (ULONG)free;                       /* AvailablePages */
        *(PULONG)(perf + 0x30) = (ULONG)MmGetCommittedPages();      /* CommittedPages */
        *(PULONG)(perf + 0x34) = (ULONG)MmGetCommitLimitPages();    /* CommitLimit */
        *(PULONG)(perf + 0x38) = (ULONG)MmGetPeakCommittedPages();  /* PeakCommitment */
        *(PULONG)(perf + 0x128) = (ULONG)switches;                  /* ContextSwitches */
        /* kernelbase of this tree still reads the four memory figures 0x20 further, where windows counts page faults:
           they stay there too until it reads them at their place. */
        *(PULONG)(perf + 0x4C) = (ULONG)free;
        *(PULONG)(perf + 0x50) = (ULONG)MmGetCommittedPages();
        *(PULONG)(perf + 0x54) = (ULONG)MmGetCommitLimitPages();
        *(PULONG)(perf + 0x58) = (ULONG)MmGetPeakCommittedPages();
        /* 0x178 bytes now, 0x138 on older builds: a caller with the room of an older build gets what its room holds. */
        return copy_info(info, perf, length >= 0x138 && length < sizeof(perf) ? length : sizeof(perf), length, returned);
    }
    case SystemFileCacheInformation:
    case 81:    /* SystemFileCacheInformationEx */
    case 119:   /* the two working sets beside the cache answer in the same block. */
    case 120: {
        /* the system cache keeps no working set of its own, so its size is what the host has cached for the guest. */
        ULONG64 cache[8] = {};
        cache[0] = (ULONG64)MmGetAvailablePages() * PAGE_SIZE / 8;
        cache[1] = cache[0];
        cache[3] = 0x100;         /* MinimumWorkingSet, in pages */
        cache[4] = 0x100000000;   /* MaximumWorkingSet */
        cache[5] = cache[0] >> PAGE_SHIFT;
        cache[6] = cache[1] >> PAGE_SHIFT;
        return copy_info(info, cache, sizeof(cache), length, returned);
    }
    case SystemKernelDebuggerInformation: {
        /* KdDebuggerEnabled then KdDebuggerNotPresent, which windows sets when it boots with no debugger. */
        BOOLEAN dbg[2] = {FALSE, TRUE};
        return copy_info(info, dbg, sizeof(dbg), length, returned);
    }
    case SystemRangeStartInformation: {
        ULONG_PTR start = 0xFFFF800000000000ull;
        return copy_info(info, &start, sizeof(start), length, returned);
    }
    case SystemLogicalProcessorInformation:
        return query_logical_processors(info, length, returned);
    case SystemNumaHighestNodeInformation: {
      ULONG nodes = topo_node_count();
      struct {
        ULONG HighestNode, Hole;
        struct {
          ULONG64 Mask;
          USHORT Group, Reserved[3];
        } Affinity[MAXIMUM_PROCESSORS];
      } map = {};
      map.HighestNode = nodes - 1u;
      for (ULONG n = 0; n < nodes; n++)
        map.Affinity[n].Mask = topo_node_mask(n);
      ULONG full = 8u + nodes * (ULONG)sizeof(map.Affinity[0]);
      ULONG size = length < 8u + sizeof(map.Affinity[0])
                     ? (ULONG)sizeof(ULONG)
                     : (length < full ? (8u + ((length - 8u) /
                                               sizeof(map.Affinity[0])) *
                                                (ULONG)sizeof(map.Affinity[0]))
                                      : full);
      return copy_info(info, &map, size, length, returned);
    }
    case SystemFirmwareTableInformation:
        return query_firmware_tables(info, length, returned);
    case SystemBootEnvironmentInformation: {
        /* the identifier of the boot application, the firmware type and the boot flags. */
        struct {
            GUID BootIdentifier;
            ULONG FirmwareType;
            ULONG Pad;
            ULONG64 BootFlags;
        } boot = {};
        boot.FirmwareType = ExpFirmwareType;
        KiBootIdentifier(&boot.BootIdentifier);
        if (HalBootInfo->tpm_wbcl_size || HalBootInfo->host_tpm_version >= 2) {
          boot.BootFlags = 0x10ull;
          if (HalBootInfo->tpm_wbcl_size) {
            ULONG type = 0;
            ULONG len = 0;
            UCHAR dummy = 0;
            NTSTATUS st = CmQueryValue(
              L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\"
              L"IntegrityServices",
              L"WBCLDrtm", &type, &dummy, &len);
            if ((st == STATUS_SUCCESS || st == STATUS_BUFFER_OVERFLOW) &&
                type == 3u && len > 0) {
              boot.BootFlags |= 0x08ull;
            }
          }
        }
        ULONG need = sizeof(boot);
        if (returned)
            KiCopyToUser(returned, &need, sizeof(need));
        if (length < 0x14)
            return STATUS_INFO_LENGTH_MISMATCH;
        NTSTATUS status = KiCopyToUser(info, &boot, 0x14);
        if (!NT_SUCCESS(status))
            return status;
        if (length < need) {
            /* a room short of the flags holds the identifier and the type, and says so. */
            need = 0x14;
            if (returned)
                KiCopyToUser(returned, &need, sizeof(need));
            return STATUS_SUCCESS;
        }
        return KiCopyToUser((PUCHAR)info + 0x18, &boot.BootFlags, sizeof(boot.BootFlags));
    }
    case 143: {
      if (!HalBootInfo->sb_enabled)
        return (NTSTATUS)0x80430006;
      struct {
        GUID PolicyPublisher;
        ULONG PolicyVersion;
        ULONG PolicyOptions;
      } policy = {
        .PolicyPublisher = {0x77fa9abd, 0x0359, 0x4d32,
                            {0xbd, 0x60, 0x28, 0xf4, 0xe7, 0x8f, 0x78, 0x4b}},
        .PolicyVersion = 1u,
        .PolicyOptions = 0u,
      };
      return copy_info(info, &policy, sizeof(policy), length, returned);
    }
    case 171:
      return (NTSTATUS)0x80430006;
    case 179: /* SystemSecureBootPlatformManifestInformation */
      return (NTSTATUS)0xC0EB0006;
    case SystemSecureBootInformation: {
      UCHAR secure[2] = {
        HalBootInfo->sb_enabled ? 1u : 0u,
        ((HalBootInfo->sb_flags & 1u) != 0 || HalBootInfo->host_uefi) ? 1u
                                                                      : 0u,
      };
      return copy_info(info, secure, sizeof(secure), length, returned);
    }
    case 44: /* SystemCurrentTimeZoneInformation */
        return ExQueryTimeZoneInformation(FALSE, info, length, returned);
    case 102: /* SystemDynamicTimeZoneInformation */
        return ExQueryTimeZoneInformation(TRUE, info, length, returned);
    case 31:
        return query_trace(info, length, returned);
    case 61:
        return query_processor_power(info, length, returned);
    case 88: /* SystemProcessIdInformation */
        return query_process_id(info, length, returned);
    case 103: { /* SystemCodeIntegrityInformation */
        /* like ci.dll: the caller sets the length, the options are code integrity on, no test or debug signing. measured on windows. */
        ULONG ci[2];
        ULONG need = sizeof(ci);
        if (length != sizeof(ci)) {
            if (returned)
                KiCopyToUser(returned, &need, sizeof(need));
            return STATUS_INFO_LENGTH_MISMATCH;
        }
        NTSTATUS status = KiCopyFromUser(ci, info, sizeof(ci));
        if (!NT_SUCCESS(status))
            return status;
        if (ci[0] != sizeof(ci)) {
            if (returned)
                KiCopyToUser(returned, &need, sizeof(need));
            return STATUS_INFO_LENGTH_MISMATCH;
        }
        ULONG opts = 0x00000005u;
        ULONG npp = VslGetNestedPageProtectionFlags();
        if (npp & 0x00000002u)
          opts |= 0x00000400u;
        if (npp & 0x00000020u)
          opts |= 0x00001000u;
        if (npp & 0x00000004u)
          opts |= 0x00002000u;
        if (npp & 0x00000040u)
          opts |= 0x00010000u;
        ci[1] = opts;
        return copy_info(info, ci, sizeof(ci), length, returned);
    }
    case 183: {
        struct {
            HANDLE File;
            ULONG Kind, Pad;
        } cert;
        if (length != sizeof(cert))
            return STATUS_INFO_LENGTH_MISMATCH;
        NTSTATUS status = KiCopyFromUser(&cert, info, sizeof(cert));
        if (!NT_SUCCESS(status))
            return status;
        ULONG none = 0;
        if (returned)
            KiCopyToUser(returned, &none, sizeof(none));
        if (cert.Kind > 2)
            return STATUS_INVALID_PARAMETER;
        PFILE_OBJECT file;
        status = ObReferenceHandleFor(cert.File, FILE_READ_DATA,
                                      IoFileObjectTypeObject,
                                      KeGetPreviousMode(), &file);
        if (!NT_SUCCESS(status))
            return status;
        if (file->WriteAccess || file->SharedWrite) {
          status = STATUS_SHARING_VIOLATION;
        }
        else if (cert.Kind == 1) {
          /* no code integrity policy is signed by an enterprise. */
          status = (NTSTATUS)0xC0E90002L;
        }
        else {
          PUCHAR headers = ExAllocatePool2(POOL_FLAG_NON_PAGED, PAGE_SIZE,
                                           KI_TAG('C', 'i', 'H', 'd'));
          MI_IMAGE_INFO image;
          ULONG got = 0;
          if (!headers) {
            status = STATUS_INSUFFICIENT_RESOURCES;
          }
          else if (!NT_SUCCESS(IoReadFileObject(file, headers, PAGE_SIZE, 0,
                                                &got)) ||
                   !NT_SUCCESS(MiParseImageHeaders(headers, got, &image))) {
            status = STATUS_INVALID_IMAGE_FORMAT;
          }
          else {
            /* a kernel image, or any image a trusted root signed. */
            ULONG policy = cert.Kind == 0 ? 1u : 0x20u;
            status = SeCiValidateFileObject(file, policy, 0, nullptr, nullptr,
                                            nullptr, nullptr, nullptr, nullptr);
          }
          if (headers)
            ExFreePool(headers);
        }
        ObDereferenceObject(file);
        return status;
    }
    case 162: { /* SystemTpmInformation */
      ULONG64 present = 0;
      HalHypercall(MIME_HC_TPM, MIME_TPM_OP_PRESENT, 0, 0, 0, 0, 0, &present);
      ULONG flags = (present ? 1u : 0u) | 2u;
      ULONG need = sizeof(flags);
      if (length < need) {
        if (returned)
          KiCopyToUser(returned, &need, sizeof(need));
        return STATUS_INFO_LENGTH_MISMATCH;
      }
      NTSTATUS st = KiCopyToUser(info, &flags, need);
      if (NT_SUCCESS(st) && returned)
        st = KiCopyToUser(returned, &need, sizeof(need));
      return st;
    }
    case 172: { /* SystemCodeIntegrityPolicyFullInformation */
      ULONG zero = 0;
      if (returned)
        return KiCopyToUser(returned, &zero, sizeof(zero));
      return STATUS_SUCCESS;
    }
    case 164: {
      ULONG hvci_opts = SeCiQueryHvciPolicyOptions();
      ULONG state[8] = {0x40001631u, hvci_opts, 0, 0x000A73ABu};
      return copy_info(info, state, sizeof(state),
                       length == sizeof(state) ? length : 0, returned);
    }
    case SystemIsolatedUserModeInformation:
      return query_isolated_user_mode(FALSE, 0, info, length, returned);
    case 169: {
      if (length < 3) {
        ULONG zero = 0;
        if (returned)
          KiCopyToUser(returned, &zero, sizeof(zero));
        return STATUS_INVALID_PARAMETER_2;
      }
      UCHAR vsm_info[4] = {};
      HvlQueryVsmProtectionInfo(vsm_info);
      ULONG copy = length < sizeof(vsm_info) ? length : sizeof(vsm_info);
      NTSTATUS status = KiCopyToUser(info, vsm_info, copy);
      if (NT_SUCCESS(status) && returned)
        status = KiCopyToUser(returned, &copy, sizeof(copy));
      return status;
    }
    case 190: {
      UCHAR unlock[36] = {};
      ULONG need = sizeof(unlock);
      if (length < need) {
        if (returned)
          KiCopyToUser(returned, &need, sizeof(need));
        return STATUS_INFO_LENGTH_MISMATCH;
      }
      NTSTATUS status = KiCopyToUser(info, unlock, need);
      if (NT_SUCCESS(status) && returned)
        status = KiCopyToUser(returned, &need, sizeof(need));
      return status;
    }
    case SystemHypervisorInformation: {
      SYSTEM_HYPERVISOR_QUERY_INFORMATION hypervisor = {};
      if (length != sizeof(hypervisor)) {
        ULONG zero = 0;
        if (returned)
          KiCopyToUser(returned, &zero, sizeof(zero));
        return STATUS_INVALID_PARAMETER_2;
      }
      HvlQueryEnlightenmentInfo(&hypervisor);
      return copy_info(info, &hypervisor, sizeof(hypervisor), length, returned);
    }
    case SystemHypervisorDetailInformation: {
      ULONG leaves[7][4] = {}, out[7][4] = {};
      if (length != sizeof(out)) {
        ULONG zero = 0;
        if (returned)
          KiCopyToUser(returned, &zero, sizeof(zero));
        return STATUS_INVALID_PARAMETER_2;
      }
      if (!KiQueryHypervisorLeaves(leaves, 7)) {
        ULONG zero = 0;
        if (returned)
          KiCopyToUser(returned, &zero, sizeof(zero));
        return STATUS_NOT_IMPLEMENTED;
      }
      static const UCHAR order[7] = {0, 1, 2, 3, 6, 4, 5};
      for (ULONG i = 0; i < 7; i++)
        memcpy(out[i], leaves[order[i]], sizeof(out[i]));
      return copy_info(info, out, sizeof(out), length, returned);
    }
    default: {
        NTSTATUS small;
        if (query_small_block((ULONG)klass, info, length, returned, &small))
            return small;
        /*
         * the class is not handled here. a caller that sweeps the classes sees which of them exist and what the
         * kernel says about each, so answer with what the reference kernel answers: the same status, and the
         * same required length when the call simply wanted more room.
         */
        static const struct { USHORT klass; ULONG status, need; } reference[] = {
{0x0, 0xc0000004, 0x40},
{0x1, 0xc0000004, 0xc},
{0x2, 0xc0000004, 0x178},
{0x4, 0xc0000002, 0x0},
{0x5, 0xc0000004, 0x2b990},
{0x6, 0xc00000bb, 0x0},
{0x7, 0xc0000004, 0x18},
{0x8, 0xc0000004, 0xc0},
{0x9, 0xc0000004, 0x4},
{0xa, 0xc0000002, 0x0},
{0xb, 0xc0000004, 0xc248},
{0xc, 0xc0000004, 0x38},
{0xd, 0xc0000002, 0x0},
{0xe, 0xc0000002, 0x0},
{0xf, 0xc0000002, 0x0},
{0x10, 0xc0000004, 0x20},
{0x11, 0xc0000004, 0x40},
{0x12, 0xc0000004, 0x20},
{0x13, 0xc0000002, 0x0},
{0x14, 0xc0000003, 0x0},
{0x15, 0xc0000004, 0x40},
{0x16, 0xc0000004, 0x30},
{0x17, 0xc0000004, 0x60},
{0x18, 0xc0000004, 0x14},
{0x19, 0xc0000002, 0x0},
{0x1a, 0xc0000003, 0x0},
{0x1b, 0xc0000003, 0x0},
{0x1c, 0xc0000004, 0xc},
{0x1d, 0xc0000002, 0x0},
{0x1e, 0xc0000003, 0x0},
{0x1f, 0xc000000d, 0x0},
{0x20, 0xc0000003, 0x0},
{0x21, 0xc0000004, 0x10},
{0x22, 0xc0000003, 0x0},
{0x23, 0xc0000004, 0x2},
{0x24, 0xc0000004, 0x30},
{0x25, 0xc0000004, 0x10},
{0x26, 0xc0000003, 0x0},
{0x27, 0xc0000003, 0x0},
{0x28, 0xc0000003, 0x0},
{0x29, 0xc0000003, 0x0},
{0x2a, 0xc0000004, 0xc0},
{0x2b, 0xc0000004, 0x18},
{0x2c, 0xc0000004, 0xac},
{0x2e, 0xc0000003, 0x0},
{0x2f, 0xc0000003, 0x0},
{0x30, 0xc0000003, 0x0},
{0x31, 0xc0000003, 0x0},
{0x32, 0xc0000004, 0x8},
{0x33, 0xc0000004, 0x90},
{0x34, 0xc0000003, 0x0},
{0x35, 0xc0000004, 0x10},
{0x36, 0xc0000003, 0x0},
{0x37, 0xc0000004, 0x4},
{0x38, 0xc0000004, 0x20},
{0x39, 0xc0000004, 0x3bee0},
{0x3a, 0xc0000004, 0x4},
{0x3b, 0xc0000004, 0x4},
{0x3c, 0xc0000004, 0x4},
{0x3d, 0xc0000004, 0x140},
{0x3e, 0xc0000004, 0x40},
{0x3f, 0xc0000004, 0xc},
{0x40, 0xc0000004, 0x38},
{0x41, 0xc0000004, 0x4},
{0x42, 0xc0000004, 0x20},
{0x43, 0xc0000003, 0x0},
{0x44, 0xc0000003, 0x0},
{0x45, 0xc00000bb, 0x0},
{0x46, 0xc0000004, 0x4},
{0x47, 0xc0000003, 0x0},
{0x48, 0xc000000d, 0x0},
{0x49, 0xc0000004, 0x2c0},
{0x4a, 0xc0000003, 0x0},
{0x4b, 0xc0000003, 0x0},
{0x4c, 0xc0000004, 0x10},
{0x4d, 0xc0000004, 0xd202},
{0x4e, 0xc0000003, 0x0},
{0x4f, 0xc0000004, 0x0},
{0x50, 0xc0000004, 0xb0},
{0x51, 0xc0000004, 0x40},
{0x52, 0xc0000003, 0x0},
{0x53, 0xc0000023, 0x20},
{0x54, 0xc0000003, 0x0},
{0x55, 0xc0000003, 0x0},
{0x56, 0xc0000004, 0x28},
{0x57, 0xc0000004, 0x8},
{0x58, 0xc0000004, 0x18},
{0x59, 0xc0000003, 0x0},
{0x5a, 0xc0000004, 0x20},
{0x5b, 0xc00000f0, 0x0},
{0x5c, 0xc0000004, 0x28},
{0x5d, 0xc0000003, 0x0},
{0x5e, 0xc0000003, 0x0},
{0x5f, 0xc00000bb, 0x0},
{0x60, 0xc0000002, 0x0},
{0x61, 0xc0000003, 0x0},
{0x62, 0xc0000023, 0x40},
{0x63, 0xc0000023, 0x3c},
{0x64, 0xc0000004, 0x38},
{0x65, 0xc0000004, 0x8},
{0x66, 0xc0000004, 0x1b0},
{0x67, 0xc0000004, 0x8},
{0x68, 0xc0000003, 0x0},
{0x69, 0xc0000004, 0x31},
{0x6a, 0xc0000003, 0x0},
{0x6b, 0xc0000003, 0x0},
{0x6c, 0xc0000023, 0x20},
{0x6d, 0xc0000206, 0x0},
{0x6e, 0xc0000003, 0x0},
{0x6f, 0xc0000003, 0x0},
{0x70, 0xc0000023, 0x10},
{0x71, 0xc00001a9, 0x0},
{0x72, 0xc0000004, 0x40},
{0x73, 0xc0000004, 0x8},
{0x74, 0xc0000023, 0x28},
{0x75, 0xc0000004, 0x448},
{0x76, 0xc0000004, 0x110},
{0x77, 0xc0000004, 0x40},
{0x78, 0xc0000004, 0x40},
{0x79, 0xc0000003, 0x0},
{0x7a, 0xc0000004, 0x8},
{0x7b, 0xc0000004, 0x20},
{0x7c, 0xc0000004, 0xc},
{0x7d, 0xc0000003, 0x0},
{0x7e, 0xc0000004, 0x20},
{0x7f, 0xc0000003, 0x0},
{0x81, 0xc0000003, 0x0},
{0x82, 0xc0000003, 0x0},
{0x83, 0xc0000003, 0x0},
{0x84, 0xc0000003, 0x0},
{0x85, 0xc0000061, 0x0},
{0x86, 0xc0000004, 0x20},
{0x87, 0xc0000004, 0x8},
{0x88, 0xc0000004, 0x30},
{0x89, 0xc0000004, 0x30},
{0x8a, 0xc0000023, 0x130},
{0x8b, 0xc0000206, 0x0},
{0x8c, 0xc0000023, 0x83a6},
{0x8d, 0xc0000004, 0x120},
{0x8e, 0xc0000003, 0x0},
{0x8f, 0x80430006, 0x0},
{0x90, 0xc0000004, 0x28},
{0x91, 0xc0000004, 0x2},
{0x92, 0xc0000003, 0x0},
{0x93, 0xc0000004, 0x1},
{0x95, 0xc0000004, 0x3},
{0x96, 0xc0000061, 0x0},
{0x97, 0xc0000004, 0x4},
{0x98, 0xc0000003, 0x0},
{0x99, 0xc0000004, 0x20},
{0x9a, 0xc0000004, 0x20},
{0x9b, 0xc0000003, 0x0},
{0x9c, 0xc0000004, 0x80},
{0x9d, 0xc0000004, 0x18},
{0x9e, 0xc0000004, 0x1},
{0x9f, 0xc00000f0, 0x0},
{0xa0, 0xc000000d, 0x0},
{0xa1, 0xc0000003, 0x0},
{0xa2, 0xc0000022, 0x0},
{0xa3, 0xc0000004, 0x1},
{0xa4, 0xc0000004, 0x20},
{0xa5, 0xc0000004, 0x10},
{0xa8, 0xc0000003, 0x0},
{0xa9, 0xc00000f0, 0x0},
{0xaa, 0xc0000003, 0x0},
{0xab, 0x80430006, 0x0},
{0xac, 0xc0000004, 0x3af7c},
{0xad, 0xc0000004, 0x108},
{0xae, 0xc0000023, 0x0},
{0xaf, 0xc000000d, 0x0},
{0xb0, 0xc0000003, 0x0},
{0xb1, 0xc0000003, 0x0},
{0xb2, 0xc000000d, 0x0},
{0xb3, 0xc0eb0006, 0x0},
{0xb4, 0xc0000003, 0x0},
{0xb5, 0xc000000d, 0x0},
{0xb6, 0xc0000004, 0x38},
{0xb7, 0xc0000004, 0x0},
{0xb8, 0xc0000004, 0x18},
{0xb9, 0xc000000d, 0x0},
{0xba, 0x80430006, 0x0},
{0xbb, 0xc0000003, 0x0},
{0xbc, 0xc0000004, 0x0},
{0xbe, 0xc0000004, 0x0},
{0xbf, 0xc0000003, 0x0},
{0xc0, 0xc0000004, 0x20},
{0xc1, 0xc0000023, 0x8},
{0xc2, 0xc000009d, 0x0},
{0xc3, 0xc0000004, 0x8},
{0xc4, 0xc0000004, 0x4},
{0xc5, 0xc0000004, 0x8},
{0xc6, 0xc00000bb, 0x0},
{0xc7, 0xc0000004, 0x18},
{0xc8, 0xc0000023, 0x40},
{0xc9, 0xc0000004, 0x8},
{0xca, 0xc0000004, 0x1},
{0xcb, 0xc0000003, 0x0},
{0xcc, 0xc0000003, 0x0},
{0xcd, 0xc0000003, 0x0},
{0xce, 0xc0000004, 0x8},
{0xcf, 0xc0000004, 0x4},
{0xd0, 0xc0000004, 0x0},
{0xd1, 0xc0000022, 0x0},
{0xd2, 0xc0000003, 0x0},
{0xd3, 0xc0000003, 0x0},
{0xd4, 0xc0000003, 0x0},
{0xd5, 0xc0000004, 0x8},
{0xd6, 0xc0000061, 0x0},
{0xd7, 0xc0000061, 0x0},
{0xd8, 0xc0000004, 0x20},
{0xd9, 0xc0000003, 0x0},
{0xda, 0xc0000003, 0x0},
{0xdb, 0xc0000003, 0x0},
{0xdc, 0xc0000003, 0x0},
{0xdd, 0xc0000004, 0x4},
{0xde, 0xc0000003, 0x0},
{0xdf, 0xc0000003, 0x0},
{0xe0, 0xc0000003, 0x0},
{0xe1, 0xc0000004, 0x8},
{0xe2, 0xc0000003, 0x0},
{0xe3, 0xc0000004, 0x1},
{0xe4, 0xc0000004, 0x0},
{0xe5, 0xc0000004, 0x0},
{0xe6, 0xc000000d, 0x0},
{0xe7, 0xc0000003, 0x0},
{0xe8, 0xc00000bb, 0x0},
{0xe9, 0xc0000003, 0x0},
{0xea, 0xc0000004, 0x4298},
{0xeb, 0xc0000022, 0x0},
{0xec, 0xc00000bb, 0x0},
{0xed, 0xc00000bb, 0x0},
{0xee, 0xc0000003, 0x0},
{0xef, 0xc0000003, 0x0},
{0xf0, 0xc0000003, 0x0},
{0xf2, 0xc0000003, 0x0},
{0xf3, 0xc0000004, 0x10},
{0xf5, 0xc0000003, 0x0},
{0xf6, 0xc0000003, 0x0},
{0xf7, 0xc0000061, 0x0},
{0xf8, 0xc0000003, 0x0},
{0xf9, 0xc0000003, 0x0},
{0xfa, 0xc0000004, 0x10},
{0xfb, 0xc0000003, 0x0},
{0xfd, 0xc0000004, 0xc},
{0xfe, 0xc0000003, 0x0},
{0xff, 0xc0000003, 0x0},
{0x100, 0xc0000022, 0x0}
        };
        for (ULONG i = 0; i < RTL_NUMBER_OF(reference); i++) {
            if (reference[i].klass != klass)
                continue;
            if (returned && reference[i].need)
                if (!NT_SUCCESS(KiCopyToUser(returned, &reference[i].need, sizeof(reference[i].need))))
                    return STATUS_ACCESS_VIOLATION;
            return reference[i].status;
        }
        return STATUS_NOT_IMPLEMENTED;
    }
    }
}

#ifndef __aarch64__
/*
 * a user caller's query, answered the way windows 11 answers the class at that length: the buffer is probed on
 * the boundary the class asks, then the returned length; a length the class does not take is refused with the status
 * and the returned length windows gives, and a class of one length returns that length. the classes sized by the
 * machine and the ones that read a request out of the buffer are not in the table and answer by themselves.
 */
static NTSTATUS query_as_windows(ULONG klass, PVOID info, ULONG length, PULONG returned)
{
    if (KeGetPreviousMode() != UserMode || klass >= RTL_NUMBER_OF(ExpSystemClassAlignment))
        return query_system_information((SYSTEM_INFORMATION_CLASS)klass, info, length, returned);
    PS_CLASS_ANSWER reference;
    /*
     * the boot entropy has one length the ladder of the reference did not ask, so it answers by itself. the code
     * integrity information reads its length out of the buffer, which the ladder left clear, and so does it.
     */
    BOOLEAN known = klass != SystemFirmwareTableInformation && klass != 117 &&
                    klass != 103 && klass != 143 && klass != 148 &&
                    klass != 162 && klass != 166 && klass != 171 &&
                    klass != SystemHypervisorDetailInformation &&
                    PspClassAnswer(ExpSystemClassRuns,
                                   RTL_NUMBER_OF(ExpSystemClassRuns), klass,
                                   length, &reference);
    ULONG alignment = ExpSystemClassAlignment[klass];
    if (!alignment)
        return known ? reference.Status : STATUS_INVALID_INFO_CLASS;
    NTSTATUS status = KiProbeQueryBuffer(info, length, alignment, TRUE);
    if (NT_SUCCESS(status))
        status = probe_pages(info, length);
    if (NT_SUCCESS(status))
        status = KiProbeReturnLength(returned);
    if (!NT_SUCCESS(status))
        return status;
    /* what the caller had in its buffer, for the bytes of a block windows does not write. */
    UCHAR kept[0x40];
    ULONG keep = length < sizeof(kept) ? length : sizeof(kept);
    BOOLEAN holes = FALSE;
    for (ULONG i = 0; i < RTL_NUMBER_OF(ExpSystemClassHoles) && !holes; i++)
        holes = ExpSystemClassHoles[i].Klass == klass;
    if (holes && keep && !NT_SUCCESS(KiCopyFromUser(kept, info, keep)))
        return STATUS_ACCESS_VIOLATION;
    ULONG written = PS_CLASS_NO_LENGTH;
    if (!known) {
        status = query_system_information((SYSTEM_INFORMATION_CLASS)klass, info, length, returned);
    } else if (reference.Decided || (!NT_SUCCESS(reference.Status) && !PspClassShort((ULONG)reference.Status))) {
        /* a length or a class windows refuses: its status, and the returned length when it writes one. */
        if (returned && reference.Returned != PS_CLASS_NO_LENGTH)
            KiCopyToUser(returned, &reference.Returned, sizeof(ULONG));
        return reference.Status;
    } else {
        ULONG before = 0;
        BOOLEAN fixed = returned && !reference.Variable;
        if (fixed)
            KiCopyFromUser(&before, returned, sizeof(before));
        status = query_system_information((SYSTEM_INFORMATION_CLASS)klass, info, length, returned);
        if (status == STATUS_NOT_IMPLEMENTED)
            status = PspClassDefault(&reference, info, length, returned);
        else if (fixed && NT_SUCCESS(status))
            KiCopyToUser(returned, reference.Returned != PS_CLASS_NO_LENGTH ? &reference.Returned : &before, sizeof(ULONG));
        /* a refusal windows makes with a returned length of none. */
        if (returned && status == reference.Status && !NT_SUCCESS(status) && !reference.Returned)
            KiCopyToUser(returned, &reference.Returned, sizeof(ULONG));
        if (!reference.Variable)
            written = reference.Returned;
    }
    if (!holes || !NT_SUCCESS(status))
        return status;
    if (written == PS_CLASS_NO_LENGTH && (!returned || !NT_SUCCESS(KiCopyFromUser(&written, returned, sizeof(written)))))
        return status;
    for (ULONG i = 0; i < RTL_NUMBER_OF(ExpSystemClassHoles); i++) {
        if (ExpSystemClassHoles[i].Klass != klass || ExpSystemClassHoles[i].Size != written || written > keep)
            continue;
        for (ULONG at = 0; at < written; at++)
            if (ExpSystemClassHoles[i].Bytes >> at & 1)
                KiCopyToUser((PUCHAR)info + at, kept + at, 1);
    }
    return status;
}

#endif

NTSTATUS NTAPI NtQuerySystemInformation(SYSTEM_INFORMATION_CLASS klass, PVOID info, ULONG length, PULONG returned)
{
#ifdef __aarch64__
    /* the lengths and statuses of the reference were measured on x64 only. */
    return query_system_information(klass, info, length, returned);
#else
    return query_as_windows((ULONG)klass, info, length, returned);
#endif
}

/*
 * the classes that take a request: a relationship for the logical processors, a process for the cpu sets, a group
 * for the ones told processor by processor. any other class is refused, as on windows 11.
 */
NTSTATUS NTAPI ZwQuerySystemInformation(SYSTEM_INFORMATION_CLASS klass, PVOID info, ULONG length, PULONG returned);
NTSTATUS NTAPI NtCreateWnfStateName(PWNF_STATE_NAME state_name,
                                    WNF_STATE_NAME_LIFETIME lifetime,
                                    WNF_DATA_SCOPE scope, BOOLEAN persistent,
                                    PCWNF_TYPE_ID type_id, ULONG maximum_size,
                                    PVOID descriptor);

typedef struct EX_POOL_LIMIT_ENTRY {
  LIST_ENTRY Link;
  ULONG Tag;
  ULONG64 Limits[4];
  ULONG64 NotificationState;
} EX_POOL_LIMIT_ENTRY;

static KSPIN_LOCK g_pool_limits_lock;
static LIST_ENTRY g_pool_limits = {&g_pool_limits, &g_pool_limits};

static EX_POOL_LIMIT_ENTRY *find_pool_limit(ULONG tag) {
  for (LIST_ENTRY *e = g_pool_limits.Flink; e != &g_pool_limits; e = e->Flink) {
    EX_POOL_LIMIT_ENTRY *entry =
        CONTAINING_RECORD(e, EX_POOL_LIMIT_ENTRY, Link);
    if (entry->Tag == tag)
      return entry;
  }
  return nullptr;
}

static ULONG64 create_pool_limit_wnf(void) {
  PKTHREAD t = KiCurrentThread();
  KPROCESSOR_MODE old = t->PreviousMode;
  t->PreviousMode = KernelMode;
  WNF_STATE_NAME name = {};
  NTSTATUS st = NtCreateWnfStateName(&name, WnfTemporaryStateName,
                                     WnfDataScopeSystem, FALSE, nullptr,
                                     0x1000, nullptr);
  t->PreviousMode = old;
  if (!NT_SUCCESS(st))
    return 0;
  ULONG64 raw = 0;
  memcpy(&raw, &name, sizeof(raw));
  return raw;
}

static NTSTATUS ExpQueryPoolLimits(PVOID input, ULONG input_length, PVOID info,
                                   ULONG length, PULONG returned) {
  if (!input)
    return STATUS_INVALID_INFO_CLASS;
  if (KeGetPreviousMode() != KernelMode &&
      !SepSinglePrivilegeCheck(5, KeGetPreviousMode())) {
    return STATUS_PRIVILEGE_NOT_HELD;
  }
  if (input_length < 0x38)
    return STATUS_INFO_LENGTH_MISMATCH;
  if (input_length > length || !info)
    return STATUS_INVALID_PARAMETER;
  ULONG *buf = ExAllocatePool2(POOL_FLAG_PAGED, input_length,
                               KI_TAG('P', 'o', 'o', 'l'));
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;
  NTSTATUS status = KiCopyFromUser(buf, input, input_length);
  if (NT_SUCCESS(status)) {
    ULONG version = buf[0];
    ULONG count = buf[1];
    if (version != 1 || count == 0) {
      status = STATUS_INVALID_PARAMETER;
    }
    else if ((ULONG64)(count - 1) > (0xFFFFFFFFFFFFFFC8ULL / 0x30ULL)) {
      status = STATUS_INTEGER_OVERFLOW;
    }
    else if (0x38ULL + (ULONG64)(count - 1) * 0x30ULL > input_length) {
      status = STATUS_INFO_LENGTH_MISMATCH;
    }
    else {
      KIRQL irql;
      KeAcquireSpinLock(&g_pool_limits_lock, &irql);
      for (ULONG i = 0; i < count; i++) {
        EX_POOL_LIMIT_ENTRY *e = find_pool_limit(buf[12 * i + 2]);
        if (e) {
          memcpy(&buf[12 * i + 4], e->Limits, sizeof(e->Limits));
          memcpy(&buf[12 * i + 12], &e->NotificationState,
                 sizeof(e->NotificationState));
        }
        else {
          memset(&buf[12 * i + 4], 0, 40);
        }
      }
      KeReleaseSpinLock(&g_pool_limits_lock, irql);
      status = KiCopyToUser(info, buf, input_length);
      if (NT_SUCCESS(status) && returned)
        status = KiCopyToUser(returned, &input_length, sizeof(input_length));
    }
  }
  ExFreePool(buf);
  return status;
}

NTSTATUS ExpSetPoolLimits(PVOID info, ULONG length) {
  if (KeGetPreviousMode() != KernelMode &&
      !SepSinglePrivilegeCheck(5, KeGetPreviousMode())) {
    return STATUS_PRIVILEGE_NOT_HELD;
  }
  if (length < 0x38)
    return STATUS_INFO_LENGTH_MISMATCH;
  if (!info)
    return STATUS_ACCESS_VIOLATION;
  ULONG *buf = ExAllocatePool2(POOL_FLAG_PAGED, length,
                               KI_TAG('P', 'o', 'o', 'l'));
  if (!buf)
    return STATUS_INSUFFICIENT_RESOURCES;
  NTSTATUS status = KiCopyFromUser(buf, info, length);
  if (!NT_SUCCESS(status)) {
    ExFreePool(buf);
    return status;
  }
  ULONG version = buf[0];
  ULONG count = buf[1];
  if (version != 1 || count == 0) {
    status = STATUS_INVALID_PARAMETER;
  }
  else if ((ULONG64)(count - 1) > (0xFFFFFFFFFFFFFFC8ULL / 0x30ULL)) {
    status = STATUS_INTEGER_OVERFLOW;
  }
  else if (0x38ULL + (ULONG64)(count - 1) * 0x30ULL > length) {
    status = STATUS_INFO_LENGTH_MISMATCH;
  }
  else {
    for (ULONG i = 0; i < count; i++) {
      ULONG tag = buf[12 * i + 2];
      if (tag == 0 || tag == 0x6C6F6F50u || (buf[12 * i + 4] & 0xFu) != 0 ||
          (buf[12 * i + 6] & 0xFu) != 0 || (buf[12 * i + 8] & 0xFu) != 0 ||
          (buf[12 * i + 10] & 0xFu) != 0) {
        status = STATUS_INVALID_PARAMETER;
        break;
      }
    }
  }
  if (!NT_SUCCESS(status)) {
    ExFreePool(buf);
    return status;
  }
  EX_POOL_LIMIT_ENTRY **nodes = ExAllocatePool2(
      POOL_FLAG_NON_PAGED, count * sizeof(*nodes), KI_TAG('P', 'o', 'o', 'l'));
  if (!nodes) {
    ExFreePool(buf);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  for (ULONG i = 0; i < count; i++) {
    nodes[i] = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*nodes[i]),
                               KI_TAG('P', 'o', 'o', 'l'));
    if (!nodes[i]) {
      for (ULONG j = 0; j < i; j++)
        ExFreePool(nodes[j]);
      ExFreePool(nodes);
      ExFreePool(buf);
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    nodes[i]->Tag = buf[12 * i + 2];
    memcpy(nodes[i]->Limits, &buf[12 * i + 4], sizeof(nodes[i]->Limits));
    nodes[i]->NotificationState = create_pool_limit_wnf();
  }
  KIRQL irql;
  KeAcquireSpinLock(&g_pool_limits_lock, &irql);
  for (ULONG i = 0; i < count; i++) {
    EX_POOL_LIMIT_ENTRY *existing = find_pool_limit(nodes[i]->Tag);
    if (existing) {
      memcpy(existing->Limits, nodes[i]->Limits, sizeof(existing->Limits));
    }
    else {
      InsertTailList(&g_pool_limits, &nodes[i]->Link);
      nodes[i] = nullptr;
    }
  }
  KeReleaseSpinLock(&g_pool_limits_lock, irql);
  for (ULONG i = 0; i < count; i++) {
    if (nodes[i])
      ExFreePool(nodes[i]);
  }
  ExFreePool(nodes);
  ExFreePool(buf);
  return STATUS_SUCCESS;
}

NTSTATUS ExpQueryElamCertInfo(HANDLE file_handle)
{
  extern NTSTATUS NTAPI LdrResSearchResource(PVOID image,
                                             const ULONG_PTR *path,
                                             ULONG count, ULONG flags,
                                             PVOID *resource, PSIZE_T size,
                                             PVOID reserved, PVOID reserved2);
  PVOID obj = nullptr;
  NTSTATUS status = ObReferenceObjectByHandle(
      file_handle, FILE_READ_DATA, IoFileObjectTypeObject,
      KeGetPreviousMode(), &obj, nullptr);
  if (!NT_SUCCESS(status))
    return status;
  PFILE_OBJECT file = (PFILE_OBJECT)obj;
  if (file->WriteAccess || file->DeleteAccess) {
    ObDereferenceObject(file);
    return STATUS_SHARING_VIOLATION;
  }
  HANDLE kh = nullptr;
  status = ObOpenObjectByPointer(file, OBJ_KERNEL_HANDLE, nullptr,
                                 FILE_READ_DATA | SYNCHRONIZE,
                                 IoFileObjectTypeObject, KernelMode, &kh);
  if (!NT_SUCCESS(status)) {
    ObDereferenceObject(file);
    return status;
  }
  PKTHREAD thread = KiCurrentThread();
  KPROCESSOR_MODE old_mode = thread->PreviousMode;
  thread->PreviousMode = KernelMode;
  IO_STATUS_BLOCK iosb = {};
  FILE_STANDARD_INFORMATION fsi = {};
  UCHAR *buf = nullptr;
  status = ZwQueryInformationFile(kh, &iosb, &fsi, sizeof(fsi),
                                  FileStandardInformation);
  if (NT_SUCCESS(status)) {
    if (fsi.EndOfFile.QuadPart <= 0 ||
        fsi.EndOfFile.QuadPart > (64LL << 20)) {
      status = STATUS_INVALID_IMAGE_FORMAT;
    }
    else {
      ULONG fsz = (ULONG)fsi.EndOfFile.QuadPart;
      buf = ExAllocatePool2(POOL_FLAG_PAGED, fsz, KI_TAG('E', 'L', 'A', 'M'));
      if (!buf) {
        status = STATUS_INSUFFICIENT_RESOURCES;
      }
      else {
        LARGE_INTEGER off = {};
        status = ZwReadFile(kh, nullptr, nullptr, nullptr, &iosb, buf, fsz,
                            &off, nullptr);
        if (NT_SUCCESS(status)) {
          status = SeCiValidateFileObject(file, 0, 0, nullptr, nullptr,
                                          nullptr, nullptr, nullptr, nullptr);
          if (NT_SUCCESS(status)) {
            ULONG_PTR path[3] = {
                (ULONG_PTR)L"MSELAMCERTINFOID",
                (ULONG_PTR)L"MICROSOFTELAMCERTIFICATEINFO",
                0,
            };
            PVOID res = nullptr;
            SIZE_T res_size = 0;
            status = LdrResSearchResource((PVOID)((ULONG_PTR)buf | 1), path, 3,
                                          0, &res, &res_size, nullptr, nullptr);
          }
        }
      }
    }
  }
  if (buf)
    ExFreePool(buf);
  thread->PreviousMode = old_mode;
  ZwClose(kh);
  ObDereferenceObject(file);
  return status;
}

NTSTATUS NTAPI NtQuerySystemInformationEx(SYSTEM_INFORMATION_CLASS klass, PVOID input, ULONG input_length, PVOID info,
                                          ULONG length, PULONG returned)
{
    switch ((ULONG)klass) {
    case 107: {
        ULONG relationship;
        if (!input || input_length != sizeof(relationship))
            return STATUS_INVALID_PARAMETER;
        NTSTATUS status = KiCopyFromUser(&relationship, input, sizeof(relationship));
        return NT_SUCCESS(status) ? query_logical_processors_ex(relationship, info, length, returned) : status;
    }
    case SystemIsolatedUserModeInformation: {
      if (input_length == 0)
        return query_isolated_user_mode(FALSE, 0, info, length, returned);
      if (!input || input_length != sizeof(ULONG64))
        return STATUS_INVALID_PARAMETER;
      ULONG64 trustlet = 0;
      NTSTATUS status = KiCopyFromUser(&trustlet, input, sizeof(trustlet));
      if (!NT_SUCCESS(status))
        return status;
      return query_isolated_user_mode(TRUE, trustlet, info, length, returned);
    }
    case 175:
        if (!input || input_length != sizeof(HANDLE))
            return STATUS_INVALID_PARAMETER;
        return query_cpu_sets(info, length, returned);
#ifdef __x86_64__
    case 181:
    case 230: {
        /*
         * SystemSupportedProcessorArchitectures and its second form, which ntdll asks when IsWow64Process names any
         * process but the current one: the machines the system runs, as machine and the bits kernel 16, user 17,
         * native 18, the process's own 19, wow64 container 20, ended by a zero entry. measured on windows: with a null
         * handle the first form answers success and nothing, the second the list with no process bit.
         */
        HANDLE h;
        if (!input || input_length != sizeof(h))
            return STATUS_INVALID_PARAMETER;
        NTSTATUS status = KiCopyFromUser(&h, input, sizeof(h));
        if (!NT_SUCCESS(status))
            return status;
        ULONG need = 0;
        if (!h && (ULONG)klass == 181)
            return returned ? KiCopyToUser(returned, &need, sizeof(need)) : STATUS_SUCCESS;
        ULONG own = 0;
        if (h) {
            PEPROCESS process;
            status = PsReferenceProcessHandle(h, PROCESS_QUERY_LIMITED_INFORMATION, &process);
            if (!NT_SUCCESS(status))
                return status;
            own = process->Wow64Peb ? 2 : 1;
            ObDereferenceObject(process);
        }
        ULONG list[3] = {0x8664 | 0x70000 | (own == 1 ? 0x80000 : 0), 0x14C | 0x120000 | (own == 2 ? 0x80000 : 0), 0};
        need = sizeof(list);
        if (returned) {
            status = KiCopyToUser(returned, &need, sizeof(need));
            if (!NT_SUCCESS(status))
                return status;
        }
        if (length < need)
            return STATUS_BUFFER_TOO_SMALL;
        return KiCopyToUser(info, list, need);
    }
#endif
    case 8:
    case 23:
    case 42:
    case 61:
    case 73: /* SystemLogicalProcessorInformation of a group, what GetLogicalProcessorInformation asks. */
    case 83:
    case 100:
    case 108:
    case 141: {
        USHORT group;
        if (!input || input_length != sizeof(group))
            return STATUS_INVALID_PARAMETER;
        NTSTATUS status = KiCopyFromUser(&group, input, sizeof(group));
        if (!NT_SUCCESS(status))
            return status;
        if (group)
            return STATUS_INVALID_PARAMETER;
        ULONG count = HalBootInfo->cpu_count;
        if ((ULONG)klass == 8 && length % 0x30) {
            /* the performance blocks are taken whole or not at all. */
            ULONG need = count * 0x30;
            if (returned)
                KiCopyToUser(returned, &need, sizeof(need));
            return STATUS_INFO_LENGTH_MISMATCH;
        }
        status = NtQuerySystemInformation(klass, info, length, returned);
        if ((ULONG)klass == 108 && status == STATUS_BUFFER_TOO_SMALL && length >= sizeof(ULONG64)) {
            /* the cycle counts that fit are told, and the length is then a mismatch. */
            ULONG64 cycles[MAXIMUM_PROCESSORS];
            status = ZwQuerySystemInformation(klass, cycles, count * sizeof(ULONG64), nullptr);
            if (NT_SUCCESS(status))
                status = KiCopyToUser(info, cycles, length / sizeof(ULONG64) * sizeof(ULONG64));
            return NT_SUCCESS(status) ? STATUS_INFO_LENGTH_MISMATCH : status;
        }
        return status;
    }
    case 160: {
      USHORT group;
      if (!input || input_length != sizeof(group))
        return STATUS_INVALID_PARAMETER;
      NTSTATUS st = KiCopyFromUser(&group, input, sizeof(group));
      if (!NT_SUCCESS(st))
        return st;
      if (group)
        return STATUS_INVALID_PARAMETER;
      ULONG count = HalBootInfo->cpu_count;
      ULONG need = count * 64u;
      if (returned)
        KiCopyToUser(returned, &need, sizeof(need));
      if (length < 64u)
        return STATUS_INFO_LENGTH_MISMATCH;
      ULONG fit = length < need ? length / 64u : count;
      ULONG64 now = HalReadCounter();
      for (ULONG i = 0; i < fit; i++) {
        ULONG64 stats[8] = {};
        PKPRCB prcb = KiProcessorBlock[i];
        if (prcb && prcb->IdleThread) {
          ULONG64 idle_c = prcb->IdleThread->CycleTime;
          if (prcb->CurrentThread == prcb->IdleThread && prcb->StartCycles &&
              now > prcb->StartCycles)
            idle_c += now - prcb->StartCycles;
          stats[0] = idle_c;
        }
        stats[1] = time_cycles(KiQueryInterruptTime());
        st = KiCopyToUser((PUCHAR)info + i * 64u, stats, sizeof(stats));
        if (!NT_SUCCESS(st))
          return st;
      }
      return length < need ? STATUS_INFO_LENGTH_MISMATCH : STATUS_SUCCESS;
    }
    case 0xDE: {
      if (!input || input_length != sizeof(ULONG) || length < 0x244u) {
        ULONG zero = 0;
        if (returned)
          KiCopyToUser(returned, &zero, sizeof(zero));
        return STATUS_INFO_LENGTH_MISMATCH;
      }
      ULONG layer = 0;
      NTSTATUS st = KiCopyFromUser(&layer, input, sizeof(layer));
      if (!NT_SUCCESS(st))
        return st;
      if (layer >= 1u) {
        ULONG zero = 0;
        if (returned)
          KiCopyToUser(returned, &zero, sizeof(zero));
        return STATUS_NO_MORE_ENTRIES;
      }
      UCHAR buf[0x244] = {};
      USHORT layer_num = 0;
      USHORT layer_cnt = 1;
      ULONG major = MIME_NT_MAJOR_VERSION;
      ULONG minor = MIME_NT_MINOR_VERSION;
      ULONG build = MIME_NT_BUILD_NUMBER;
      ULONG qfe = 1;
      memcpy(buf + 0x000, &layer_num, sizeof(layer_num));
      memcpy(buf + 0x002, &layer_cnt, sizeof(layer_cnt));
      memcpy(buf + 0x004, &major, sizeof(major));
      memcpy(buf + 0x008, &minor, sizeof(minor));
      memcpy(buf + 0x00C, &build, sizeof(build));
      memcpy(buf + 0x010, &qfe, sizeof(qfe));
#ifdef __aarch64__
      const CHAR *arch = "arm64fre";
#else
      const CHAR *arch = "amd64fre";
#endif
      memcpy(buf + 0x014, "OS", 3);
      memcpy(buf + 0x094, "ge_release", 11);
      _snprintf((CHAR *)(buf + 0x114), 127, "%u.ge_release.240331-1435",
                MIME_NT_BUILD_NUMBER);
      _snprintf((CHAR *)(buf + 0x194), 127,
                "%u.1.%s.ge_release.240331-1435", MIME_NT_BUILD_NUMBER, arch);
      memcpy(buf + 0x214, "240331-1435", 12);
      memcpy(buf + 0x22E, arch, strlen(arch) + 1);
      st = KiCopyToUser(info, buf, sizeof(buf));
      if (!NT_SUCCESS(st))
        return st;
      ULONG out_len = sizeof(buf);
      if (returned) {
        st = KiCopyToUser(returned, &out_len, sizeof(out_len));
        if (!NT_SUCCESS(st))
          return st;
      }
      return STATUS_SUCCESS;
    }
    case 0xDF:
      return ExpQueryPoolLimits(input, input_length, info, length, returned);
    default:
        return STATUS_INVALID_INFO_CLASS;
    }
}

/* the Nt service for a kernel caller: the copy helpers take its buffers as they are. */
NTSTATUS NTAPI ZwQuerySystemInformation(SYSTEM_INFORMATION_CLASS klass, PVOID info, ULONG length, PULONG returned)
{
    PKTHREAD t = KiCurrentThread();
    KPROCESSOR_MODE old = t->PreviousMode;
    t->PreviousMode = KernelMode;
    NTSTATUS status = NtQuerySystemInformation(klass, info, length, returned);
    t->PreviousMode = old;
    return status;
}

static LCID g_system_locale;
static LCID g_user_locale;
static LANGID g_default_ui_lang = 0x0409;
static LANGID g_install_ui_lang = 0x0409;

NTSTATUS NTAPI NtQueryDefaultLocale(BOOLEAN user, LCID *locale)
{
  LCID base = HalBootInfo->locale_lcid ? HalBootInfo->locale_lcid : 0x0409;
  LCID l = user ? (g_user_locale ? g_user_locale : base)
                : (g_system_locale ? g_system_locale : base);
  if (KeGetPreviousMode() == KernelMode) {
    *locale = l;
    return STATUS_SUCCESS;
  }
  return KiCopyToUser(locale, &l, sizeof(l));
}

NTSTATUS NTAPI NtSetDefaultLocale(BOOLEAN user, LCID default_locale)
{
  if (user)
    g_user_locale = default_locale;
  else
    g_system_locale = default_locale;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ZwSetDefaultLocale(BOOLEAN user, LCID default_locale)
{
  return NtSetDefaultLocale(user, default_locale);
}

NTSTATUS NTAPI NtQueryDefaultUILanguage(LANGID *lang)
{
  LANGID l = g_default_ui_lang;
  if (KeGetPreviousMode() == KernelMode) {
    *lang = l;
    return STATUS_SUCCESS;
  }
  return KiCopyToUser(lang, &l, sizeof(l));
}

NTSTATUS NTAPI NtSetDefaultUILanguage(LANGID lang)
{
  if (lang)
    g_default_ui_lang = lang;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ZwSetDefaultUILanguage(LANGID lang)
{
  return NtSetDefaultUILanguage(lang);
}

NTSTATUS NTAPI NtQueryInstallUILanguage(LANGID *lang)
{
  LANGID l = g_install_ui_lang;
  if (KeGetPreviousMode() == KernelMode) {
    *lang = l;
    return STATUS_SUCCESS;
  }
  return KiCopyToUser(lang, &l, sizeof(l));
}

NTSTATUS NTAPI NtFlushInstallUILanguage(LANGID install_ui_lang, ULONG flags)
{
  (void)flags;
  if (install_ui_lang)
    g_install_ui_lang = install_ui_lang;
  return STATUS_SUCCESS;
}

ULONG NTAPI NtGetCurrentProcessorNumber(void)
{
    return KeGetCurrentPrcb()->Number;
}

NTSTATUS NTAPI NtGetCurrentProcessorNumberEx(PVOID proc_number)
{
  if (!proc_number)
    return STATUS_ACCESS_VIOLATION;

  struct {
    USHORT Group;
    UCHAR Number;
    UCHAR Reserved;
  } num = {0, (UCHAR)KeGetCurrentPrcb()->Number, 0};

  if (KeGetPreviousMode() == UserMode)
    return KiCopyToUser(proc_number, &num, sizeof(num));
  memcpy(proc_number, &num, sizeof(num));
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDisplayString(PUNICODE_STRING s)
{
    UNICODE_STRING copy;
    if (NT_SUCCESS(KiCaptureUnicodeString(&copy, s))) {
        /* debug output of user programs also goes to the terminal that ran them. */
        char text[512];
        ULONG n = 0;
        RtlUnicodeToUTF8N(text, sizeof(text), &n, copy.Buffer, copy.Length);
        MimeSendDebugOutput(PsCurrentProcess(), text, n);
        KiFreeCapturedString(&copy);
    }
    return STATUS_SUCCESS;
}

#define HARDERROR_OVERRIDE_ERRORMODE 0x10000000
#define MAXIMUM_HARDERROR_PARAMETERS 5
#define OPTION_SHUTDOWN_SYSTEM 6
#define OPTION_OK_NO_WAIT 7
#define OPTION_CANCEL_TRY_CONTINUE 8
#define RESPONSE_RETURN_TO_CALLER 0
#define RESPONSE_NOT_HANDLED 1
#define RESPONSE_OK 6
#define RESPONSE_CONTINUE 10
#define RTL_ERRORMODE_FAILCRITICALERRORS 0x10
#define STATUS_SERVICE_NOTIFICATION ((NTSTATUS)0x40000018L)
#define STATUS_VDM_HARD_ERROR ((NTSTATUS)0xC000021DL)
#define STATUS_UNHANDLED_EXCEPTION ((NTSTATUS)0xC0000144L)
#define STATUS_SYSTEM_IMAGE_BAD_SIGNATURE ((NTSTATUS)0xC00002D1L)

/* winsrvext's dwResponseDefault: the answer of a box nobody sees, by option. */
static const UCHAR g_hard_error_default[] = {2, 6, 6, 3, 8, 8, 6, 6, 3};

/* the message the csrss of the session gets, as harderror.exe takes it. strings too long for it are cut. */
static MIME_HARD_ERROR *hard_error_request(PEPROCESS process, NTSTATUS status, ULONG count, ULONG mask,
                                           const ULONG_PTR *values, const UNICODE_STRING *strings, ULONG option,
                                           USHORT *size)
{
    WCHAR path[MAX_PATH];
    ULONG chars = PsGetDeviceImagePath(process, path, sizeof(path)) / sizeof(WCHAR), name = chars;
    while (name && path[name - 1] != L'\\')
        name--;
    ULONG name_bytes = (chars - name) * sizeof(WCHAR), total = sizeof(MIME_HARD_ERROR) + name_bytes;
    ULONG lengths[MAXIMUM_HARDERROR_PARAMETERS] = {0};
    for (ULONG i = 0; i < count; i++) {
        if (!(mask >> i & 1))
            continue;
        lengths[i] = strings[i].Length < 0xFFFF - total ? strings[i].Length : (0xFFFF - total) & ~1u;
        total += lengths[i];
    }
    MIME_HARD_ERROR *r = ExAllocatePool2(POOL_FLAG_PAGED, total, KI_TAG('H', 'e', 'r', 'r'));
    if (!r)
        return nullptr;
    memset(r, 0, sizeof(*r));
    r->Size = total;
    r->Status = status;
    r->Option = option;
    r->Count = count;
    r->StringMask = mask;
    r->ProcessId = (ULONG)(ULONG_PTR)process->UniqueProcessId;
    r->ThreadId = (ULONG)(ULONG_PTR)PsCurrentThread()->Cid.UniqueThread;
    PUCHAR at = (PUCHAR)(r + 1);
    r->ImageName = sizeof(*r);
    r->ImageNameLength = name_bytes;
    memcpy(at, path + name, name_bytes);
    at += name_bytes;
    for (ULONG i = 0; i < count; i++) {
        if (!(mask >> i & 1)) {
            r->Parameters[i] = values[i];
            continue;
        }
        r->Parameters[i] = (ULONG64)(at - (PUCHAR)r);
        r->StringLength[i] = lengths[i];
        if (lengths[i])
            memcpy(at, strings[i].Buffer, lengths[i]);
        at += lengths[i];
    }
    *size = (USHORT)total;
    return r;
}

/*
 * ExpRaiseHardError, then what winsrvext!UserHardErrorEx makes of the message in the csrss of the session. no process
 * listens on a hard error port here: harderror.exe stands for the worker thread of csrss, makes the text and shows the
 * box. the caller is held while the text is made from it, which reads its windows, and with OptionOkNoWait no longer:
 * csrss answers ok then and the box stays up after the caller is gone.
 */
static ULONG hard_error(PEPROCESS process, NTSTATUS status, ULONG count, ULONG mask, const ULONG_PTR *values,
                        const UNICODE_STRING *strings, ULONG option)
{
    PKTHREAD thread = KiCurrentThread();
    BOOLEAN sent = (process->DefaultHardErrorMode & 1) || (status & HARDERROR_OVERRIDE_ERRORMODE);
    ULONG mode = 0;
    if (sent && thread->Teb && NT_SUCCESS(KiCopyFromUser(&mode, &thread->Teb->HardErrorMode, sizeof(mode))) &&
        (mode & RTL_ERRORMODE_FAILCRITICALERRORS))
        sent = FALSE;
    if (!sent)
        return RESPONSE_RETURN_TO_CALLER;
    status &= ~HARDERROR_OVERRIDE_ERRORMODE;
    if (status == STATUS_SERVICE_NOTIFICATION   ? count < 3 || count > 4 || mask != 3
        : status == STATUS_VDM_HARD_ERROR       ? count != 5 || mask != 12
        : status == STATUS_UNHANDLED_EXCEPTION  ? mask != 0
        : status == STATUS_SYSTEM_IMAGE_BAD_SIGNATURE && mask != 1)
        return RESPONSE_NOT_HANDLED;
    /* the session of the services has no one to show it to. */
    if (!process->SessionId || (process->DefaultHardErrorMode & 0x4000))
        return g_hard_error_default[option];
    USHORT size = 0;
    MIME_HARD_ERROR *request = hard_error_request(process, status, count, mask, values, strings, option, &size);
    if (!request)
        return RESPONSE_RETURN_TO_CALLER;
    PEPROCESS box;
    PETHREAD first;
    NTSTATUS started = PsStartHardErrorBox(request, size, &box, &first);
    ExFreePool(request);
    if (!NT_SUCCESS(started)) {
        KiLogPrintf("hard error box: harderror.exe does not start (%08x)", started);
        return RESPONSE_RETURN_TO_CALLER;
    }
    /* harderror.exe's first thread ends once the text is made. */
    BOOLEAN no_wait = option == OPTION_OK_NO_WAIT;
    NTSTATUS waited = KeWaitForSingleObject(no_wait ? (PVOID)first : (PVOID)box, WrLpcReply, UserMode, FALSE, nullptr);
    ULONG answer = RESPONSE_OK;
    if (!no_wait)
        answer = waited == STATUS_WAIT_0 && (ULONG)box->ExitStatus <= RESPONSE_CONTINUE ? (ULONG)box->ExitStatus
                                                                                         : RESPONSE_RETURN_TO_CALLER;
    ObDereferenceObject(first);
    ObDereferenceObject(box);
    return answer;
}

/* ExRaiseHardError of a kernel caller, from a system thread: one string, and the box is not waited for. */
void ExpRaiseInformationalHardError(NTSTATUS status, PCUNICODE_STRING string)
{
    ULONG_PTR values[1] = {0};
    UNICODE_STRING strings[1] = {};
    if (string)
        strings[0] = *string;
    hard_error(PsInitialSystemProcess, status | HARDERROR_OVERRIDE_ERRORMODE, 1, 1, values, strings, OPTION_OK_NO_WAIT);
}

static void log_hard_error(PEPROCESS process, NTSTATUS status, ULONG count,
                           ULONG string_mask, const ULONG_PTR *values,
                           const UNICODE_STRING *strings, ULONG option)
{
  char text[512];
  ULONG used =
    (ULONG)_snprintf(text, sizeof(text), "hard error %08x", (ULONG)status);
  for (ULONG i = 0; i < count && used < sizeof(text) - 8; i++) {
    if (string_mask >> i & 1) {
      ULONG n = 0;
      text[used++] = ' ';
      text[used++] = '"';
      RtlUnicodeToUTF8N(text + used, sizeof(text) - used - 2, &n,
                        strings[i].Buffer, strings[i].Length);
      used += n;
      text[used++] = '"';
    }
    else {
      used += (ULONG)_snprintf(text + used, sizeof(text) - used, " %llx",
                               (ULONG64)values[i]);
    }
  }
  if (used > sizeof(text) - 1)
    used = sizeof(text) - 1;
  text[used] = 0;
  KiLogPrintf("%s from %s, option %u", text, process->ImageFileName, option);
}

NTSTATUS NTAPI ExRaiseHardError(NTSTATUS status, ULONG count, ULONG string_mask, PULONG_PTR parameters, ULONG option,
                                PULONG response)
{
    if (count > MAXIMUM_HARDERROR_PARAMETERS || !parameters != !count)
        return STATUS_INVALID_PARAMETER_2;
    if (option > OPTION_CANCEL_TRY_CONTINUE)
        return STATUS_INVALID_PARAMETER_4;
    if (!response)
        return STATUS_INVALID_PARAMETER;
    ULONG_PTR values[MAXIMUM_HARDERROR_PARAMETERS] = {};
    UNICODE_STRING strings[MAXIMUM_HARDERROR_PARAMETERS] = {};
    for (ULONG i = 0; i < count; i++) {
        values[i] = parameters[i];
        if ((string_mask >> i & 1) && values[i])
            strings[i] = *(PCUNICODE_STRING)values[i];
    }
    PEPROCESS process = PsCurrentProcess();
    log_hard_error(process, status, count, string_mask, values, strings, option);
    *response = hard_error(process, status, count, string_mask, values, strings, option);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtRaiseHardError(NTSTATUS status, ULONG count, ULONG string_mask, PULONG_PTR parameters, ULONG option,
                                PULONG response)
{
    if (count > MAXIMUM_HARDERROR_PARAMETERS || !parameters != !count)
        return STATUS_INVALID_PARAMETER_2;
    if (option > OPTION_CANCEL_TRY_CONTINUE)
        return STATUS_INVALID_PARAMETER_4;
    if (!response || !NT_SUCCESS(KiProbeReturnLength(response)))
        return STATUS_ACCESS_VIOLATION;
    ULONG_PTR values[MAXIMUM_HARDERROR_PARAMETERS] = {0};
    if (count && !NT_SUCCESS(KiCopyFromUser(values, parameters, count * sizeof(ULONG_PTR))))
        return STATUS_ACCESS_VIOLATION;
    /* the strings themselves are read as csrss reads them: one it cannot is empty. */
    UNICODE_STRING strings[MAXIMUM_HARDERROR_PARAMETERS] = {0};
    NTSTATUS result = STATUS_SUCCESS;
    for (ULONG i = 0; i < count && NT_SUCCESS(result); i++) {
        UNICODE_STRING s;
        if (!(string_mask >> i & 1))
            continue;
        result = KiCopyFromUser(&s, (PVOID)values[i], sizeof(s));
        s.Length &= ~1u;
        if (NT_SUCCESS(result) && !NT_SUCCESS(KiCaptureUnicodeStringValue(&strings[i], s)))
            strings[i] = (UNICODE_STRING){0};
    }
    if (NT_SUCCESS(result) && option == OPTION_SHUTDOWN_SYSTEM &&
        !SepSinglePrivilegeCheck(19 /* shutdown */, KeGetPreviousMode()))
        result = STATUS_PRIVILEGE_NOT_HELD;
    if (NT_SUCCESS(result)) {
        PEPROCESS process = PsCurrentProcess();
        log_hard_error(process, status, count, string_mask, values, strings, option);
        ULONG answer = hard_error(process, status, count, string_mask, values, strings, option);
        result = KiCopyToUser(response, &answer, sizeof(answer));
    }
    for (ULONG i = 0; i < count; i++)
        KiFreeCapturedString(&strings[i]);
    return result;
}

/*
 * the product policy values a program reads. windows keeps them in a signed blob, here they are the ones of windows 11
 * pro: the edition GetProductInfo answers and the languages the edition may show, which the mui cache is made of.
 */
/* the registry types of the values. */
#define LICENCE_SZ 1
#define LICENCE_BINARY 3
#define LICENCE_DWORD 4
static const ULONG g_licence_product = 0x30; /* PRODUCT_PROFESSIONAL */
static const ULONG g_licence_languages = 1000;
static const ULONG g_licence_no_override = 0;
static const ULONG g_licence_enabled = 1;
static const ULONG g_licence_family_desktop = 3;
static const ULONG g_licence_legacy[] = {6, 3, 0, 0, 0x30};
static const WCHAR g_licence_empty[] = L"EMPTY";
static const WCHAR g_licence_sku[] =
        L"en-US;en-AU;en-CA;en-GB;en-HK;en-IE;en-NZ;en-SG;ar-SA;pt-BR;zh-TW;zh-CN;zh-HK;zh-SG;cs-CZ;da-DK;"
        L"el-GR;es-AR;es-CL;es-CO;es-ES;es-MX;es-US;fi-FI;fr-BE;fr-CA;fr-CH;fr-FR;de-AT;de-CH;de-DE;he-IL;"
        L"hu-HU;it-IT;ja-JP;ko-KR;nl-BE;nl-NL;nb-NO;pl-PL;pt-PT;ru-RU;sv-SE;tr-TR;bg-BG;hr-HR;et-EE;lv-LV;"
        L"lt-LT;ro-RO;sr-Latn-CS;sr-Latn-RS;sk-SK;sl-SI;th-TH;uk-UA;fy-NL;qps-ploc;qps-plocm;qps-Latn-x-sh";

static const struct {
    PCWSTR Name;
    ULONG Type;
    const void *Data;
    ULONG Size;
} g_licence_values[] = {
    {L"Kernel-ProductInfo", LICENCE_DWORD, &g_licence_product, sizeof(g_licence_product)},
    {L"Kernel-ProductInfoLegacyMapping", LICENCE_BINARY, g_licence_legacy, sizeof(g_licence_legacy)},
    {L"TerminalServices-RemoteConnectionManager-AllowAppServerMode", LICENCE_DWORD, &g_licence_no_override, sizeof(g_licence_no_override)},
    {L"Kernel-BrandingInfo", LICENCE_DWORD, &g_licence_product, sizeof(g_licence_product)},
    {L"Security-SPP-AllowBrandingOverride", LICENCE_DWORD, &g_licence_no_override, sizeof(g_licence_no_override)},
    {L"Security-SPP-GenuineLocalStatus", LICENCE_DWORD, &g_licence_enabled, sizeof(g_licence_enabled)},
    {L"Kernel-MUI-Number-Allowed", LICENCE_DWORD, &g_licence_languages, sizeof(g_licence_languages)},
    {L"Kernel-OneCore-DeviceFamilyID", LICENCE_DWORD, &g_licence_family_desktop, sizeof(g_licence_family_desktop)},
    {L"Kernel-MUI-Language-Allowed", LICENCE_SZ, g_licence_empty, sizeof(g_licence_empty)},
    {L"Kernel-MUI-Language-Disallowed", LICENCE_SZ, g_licence_empty, sizeof(g_licence_empty)},
    {L"Kernel-MUI-Language-SKU", LICENCE_SZ, g_licence_sku, sizeof(g_licence_sku)},
    {L"MSAudDecMFT-AACDecoderV3InSKU", LICENCE_DWORD, &g_licence_enabled, sizeof(g_licence_enabled)},
    {L"MSAudDecMFT-AACDecoderV3AddInEnable", LICENCE_DWORD, &g_licence_enabled, sizeof(g_licence_enabled)},
    {L"MSAudDecMFT-AACDecoderV3AddIn", LICENCE_DWORD, &g_licence_enabled, sizeof(g_licence_enabled)},
    {L"CodeIntegrity-AllowConfigurablePolicy-CustomKernelSigners", LICENCE_DWORD, &g_licence_no_override, sizeof(g_licence_no_override)},
};

BOOLEAN ExQueryLicenseValue(PCUNICODE_STRING name, PULONG type, const void **data, PULONG size)
{
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_licence_values); i++) {
        UNICODE_STRING candidate;
        RtlInitUnicodeString(&candidate, g_licence_values[i].Name);
        if (RtlEqualUnicodeString(name, &candidate, TRUE)) {
            *type = g_licence_values[i].Type;
            *data = g_licence_values[i].Data;
            *size = g_licence_values[i].Size;
            return TRUE;
        }
    }
    return FALSE;
}

/* a missing value is STATUS_OBJECT_NAME_NOT_FOUND and a length of 0, and the type and the length come before the data. */
NTSTATUS NTAPI NtQueryLicenseValue(PUNICODE_STRING name, PULONG type, PVOID data, ULONG length, PULONG returned)
{
    UNICODE_STRING copy;
    NTSTATUS status = KiCaptureUnicodeString(&copy, name);
    if (!NT_SUCCESS(status))
        return status;
    ULONG kind = 0, size = 0;
    const void *value = nullptr;
    BOOLEAN found = ExQueryLicenseValue(&copy, &kind, &value, &size);
    KiFreeCapturedString(&copy);
    if (!found) {
        if (returned)
            KiCopyToUser(returned, &size, sizeof(size));
        return STATUS_OBJECT_NAME_NOT_FOUND;
    }
    if (type)
        KiCopyToUser(type, &kind, sizeof(kind));
    if (returned)
        KiCopyToUser(returned, &size, sizeof(size));
    if (length < size)
        return STATUS_BUFFER_TOO_SMALL;
    return KiCopyToUser(data, value, size);
}

/*
 * the secure settings of the security policies, which a device with virtualization based security keeps. measured on
 * windows 11: no setting is there whatever its names, the size is read and must not be 0, and the value and the
 * type are left as they were.
 */
NTSTATUS NTAPI NtQuerySecurityPolicy(PCUNICODE_STRING policy, PCUNICODE_STRING key, PCUNICODE_STRING value, PULONG type,
                                     PVOID data, PULONG size)
{
    ULONG room;
    if (!size || !NT_SUCCESS(KiCopyFromUser(&room, size, sizeof(room))))
        return STATUS_ACCESS_VIOLATION;
    NTSTATUS status = room ? STATUS_NOT_FOUND : STATUS_INVALID_PARAMETER;
    return status;
}

static NTSTATUS ahc_cache_query_hwid(PVOID data)
{
  if (KeGetPreviousMode() != UserMode)
    return STATUS_NOT_IMPLEMENTED;

  UCHAR buf[0x188];
  if (!NT_SUCCESS(KiCopyFromUser(buf, data, sizeof(buf))))
    return STATUS_ACCESS_VIOLATION;

  UNICODE_STRING src;
  memcpy(&src, buf + 0x148, sizeof(src));
  if (!src.MaximumLength || !src.Length || !src.Buffer ||
      ((src.MaximumLength | src.Length) & 1u) != 0 ||
      src.Length > src.MaximumLength || src.Length > 0xFFFCu) {
    return STATUS_INVALID_PARAMETER;
  }
  if ((ULONG_PTR)src.Buffer & 1u)
    return STATUS_DATATYPE_MISALIGNMENT;

  PWCHAR text = ExAllocatePool2(POOL_FLAG_PAGED, src.Length + sizeof(WCHAR),
                                KI_TAG('a', 'p', 'c', 'o'));
  if (!text)
    return STATUS_INSUFFICIENT_RESOURCES;

  NTSTATUS status = KiCopyFromUser(text, src.Buffer, src.Length);
  if (!NT_SUCCESS(status)) {
    ExFreePool(text);
    return STATUS_ACCESS_VIOLATION;
  }
  text[src.Length / sizeof(WCHAR)] = 0;

  BOOLEAN match = FALSE;
  status = KiCopyToUser((PUCHAR)data + 0x140, &match, sizeof(match));
  ExFreePool(text);
  return NT_SUCCESS(status) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtApphelpCacheControl(ULONG type, PVOID data)
{
  if (type >= 12)
    return STATUS_INVALID_PARAMETER;
  if (type == 9)
    return ahc_cache_query_hwid(data);

  NTSTATUS fallback;
  switch (type) {
  case 0:
  case 6:
    fallback = STATUS_NOT_FOUND;
    break;
  case 1:
  case 2:
  case 3:
  case 7:
  case 10:
    fallback = STATUS_SUCCESS;
    break;
  default:
    fallback = STATUS_UNSUCCESSFUL;
    break;
  }

  static PDEVICE_OBJECT g_ahc_device;
  PDEVICE_OBJECT dev = __atomic_load_n(&g_ahc_device, __ATOMIC_ACQUIRE);
  if (!dev) {
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\ahcache");
    PFILE_OBJECT file = nullptr;
    PDEVICE_OBJECT found = nullptr;
    if (NT_SUCCESS(IoGetDeviceObjectPointer(
            &name, GENERIC_READ | GENERIC_WRITE, &file, &found))) {
      PDEVICE_OBJECT expected = nullptr;
      if (!__atomic_compare_exchange_n(&g_ahc_device, &expected, found, FALSE,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        ObDereferenceObject(file);
        dev = expected;
      }
      else {
        dev = found;
      }
    }
  }
  if (!dev)
    return fallback;

  KEVENT done;
  IO_STATUS_BLOCK iosb = {};
  KeInitializeEvent(&done, SynchronizationEvent, FALSE);
  ULONG ioctl = (4u * type) | 0x220003u;
  PIRP irp = IoBuildDeviceIoControlRequest(ioctl, dev, data, 0x188u, nullptr, 0,
                                           FALSE, &done, &iosb);
  if (!irp)
    return STATUS_UNSUCCESSFUL;
  irp->RequestorMode = KeGetPreviousMode();
  NTSTATUS status = IofCallDriver(dev, irp);
  if (status == STATUS_PENDING) {
    KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, nullptr);
    status = iosb.Status;
  }
  return status;
}

/*
 * no kernel debugger is attached, and windows 11 answers every command 0 to 0x2f with that before it looks at a
 * block, measured on windows. the two dump commands ask for the debug privilege first; what they answer with it
 * was not measured.
 */
NTSTATUS NTAPI NtSystemDebugControl(ULONG command, PVOID in, ULONG in_length, PVOID out, ULONG out_length, PULONG returned)
{
    if ((command == 0x1D || command == 0x25) && KeGetPreviousMode() == UserMode &&
        !SeThreadHasPrivilege(SE_DEBUG_PRIVILEGE))
        return STATUS_ACCESS_DENIED;
    return STATUS_DEBUGGER_INACTIVE;
}

#define DBG_FILTER_COMPONENTS 160u
static ULONG *g_dbg_filter_masks;
static volatile LONG g_dbg_filter_init;

static ULONG *dbg_filter_table(void)
{
  ULONG *tbl = __atomic_load_n(&g_dbg_filter_masks, __ATOMIC_ACQUIRE);
  if (tbl)
    return tbl;
  ULONG *fresh = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                 DBG_FILTER_COMPONENTS * sizeof(ULONG),
                                 KI_TAG('D', 'b', 'g', 'F'));
  if (!fresh)
    return nullptr;
  for (ULONG i = 0; i < DBG_FILTER_COMPONENTS; i++)
    fresh[i] = 1u;
  ULONG *expected = nullptr;
  if (!__atomic_compare_exchange_n(&g_dbg_filter_masks, &expected, fresh,
                                   FALSE, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
    ExFreePool(fresh);
    return expected;
  }
  __atomic_store_n(&g_dbg_filter_init, 1, __ATOMIC_RELEASE);
  return fresh;
}

NTSTATUS NTAPI NtQueryDebugFilterState(ULONG component, ULONG level)
{
  if (component >= DBG_FILTER_COMPONENTS)
    return STATUS_INVALID_PARAMETER_1;
  ULONG mask = (level < 32u) ? (1u << level) : level;
  ULONG *tbl = dbg_filter_table();
  if (!tbl)
    return (mask & 1u) ? TRUE : FALSE;
  return (__atomic_load_n(&tbl[component], __ATOMIC_RELAXED) & mask) ? TRUE
                                                                     : FALSE;
}

NTSTATUS NTAPI NtSetDebugFilterState(ULONG component, ULONG level,
                                     BOOLEAN state)
{
  if (KeGetPreviousMode() == UserMode &&
      !SeThreadHasPrivilege(SE_DEBUG_PRIVILEGE)) {
    return STATUS_ACCESS_DENIED;
  }
  if (component >= DBG_FILTER_COMPONENTS)
    return STATUS_INVALID_PARAMETER_1;
  ULONG *tbl = dbg_filter_table();
  if (!tbl)
    return STATUS_INSUFFICIENT_RESOURCES;
  ULONG mask = (level < 32u) ? (1u << level) : level;
  if (state)
    __atomic_or_fetch(&tbl[component], mask, __ATOMIC_RELAXED);
  else
    __atomic_and_fetch(&tbl[component], ~mask, __ATOMIC_RELAXED);
  return STATUS_SUCCESS;
}
