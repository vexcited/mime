#include "misc.h"

#define TICKS_PER_SECOND 10000000ll
#define TICKS_PER_MILLISECOND 10000ll
#define SECONDS_1601_TO_1970 0x2B6109100ll
#define SECONDS_1601_TO_1980 0x2C8DF3700ll

static const USHORT g_days_before_month[2][13] = {
    {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365},
    {0, 31, 60, 91, 121, 152, 182, 213, 244, 274, 305, 335, 366},
};

static BOOLEAN is_leap(ULONG year)
{
    return year % 400 == 0 || (year % 100 != 0 && year % 4 == 0);
}

/* the kernel keeps no leap seconds, so the fields map straight to the time. */
BOOLEAN NTAPI RtlTimeFieldsToTime(PTIME_FIELDS fields, PLARGE_INTEGER time)
{
    ULONG year = (ULONG)(LONG)fields->Year, month = (ULONG)(LONG)fields->Month - 1;
    ULONG hour = (ULONG)(LONG)fields->Hour, minute = (ULONG)(LONG)fields->Minute;
    ULONG second = (ULONG)(LONG)fields->Second, milliseconds = (ULONG)(LONG)fields->Milliseconds;
    SHORT day = (SHORT)(fields->Day - 1);
    if (fields->Month < 1 || fields->Day < 1 || year - 1601 > 30827 - 1601 || month > 11)
        return FALSE;
    const USHORT *before = g_days_before_month[is_leap(year)];
    if (day >= before[month + 1] - before[month] || hour > 23 || minute > 59 || second > 59 || milliseconds > 999)
        return FALSE;
    ULONG years = year - 1601;
    ULONG days = years * 365 + years / 4 - years / 100 + years / 400 + before[month] + (ULONG)day;
    time->QuadPart = ((((LONGLONG)days * 24 + hour) * 60 + minute) * 60 + second) * TICKS_PER_SECOND +
                     (LONGLONG)milliseconds * TICKS_PER_MILLISECOND;
    return TRUE;
}

void NTAPI RtlSecondsSince1970ToTime(ULONG seconds, PLARGE_INTEGER time)
{
    time->QuadPart = ((LONGLONG)seconds + SECONDS_1601_TO_1970) * TICKS_PER_SECOND;
}

void NTAPI RtlSecondsSince1980ToTime(ULONG seconds, PLARGE_INTEGER time)
{
    time->QuadPart = ((LONGLONG)seconds + SECONDS_1601_TO_1980) * TICKS_PER_SECOND;
}

/* the time in whole seconds, rounded toward zero, which must fit in 32 bits past the epoch. */
static BOOLEAN seconds_since(PLARGE_INTEGER time, LONGLONG epoch, PULONG seconds)
{
    LONGLONG since = time->QuadPart / TICKS_PER_SECOND - epoch;
    if ((ULONG64)since >> 32)
        return FALSE;
    *seconds = (ULONG)since;
    return TRUE;
}

BOOLEAN NTAPI RtlTimeToSecondsSince1970(PLARGE_INTEGER time, PULONG seconds)
{
    return seconds_since(time, SECONDS_1601_TO_1970, seconds);
}

BOOLEAN NTAPI RtlTimeToSecondsSince1980(PLARGE_INTEGER time, PULONG seconds)
{
    return seconds_since(time, SECONDS_1601_TO_1980, seconds);
}

NTSTATUS NTAPI RtlSystemTimeToLocalTime(PLARGE_INTEGER system, PLARGE_INTEGER local)
{
    LARGE_INTEGER copy = *system;
    ExSystemTimeToLocalTime(&copy, local);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlLocalTimeToSystemTime(PLARGE_INTEGER local, PLARGE_INTEGER system)
{
    LARGE_INTEGER copy = *local;
    ExLocalTimeToSystemTime(&copy, system);
    return STATUS_SUCCESS;
}

/* a duration as days and the time of the day, the year and month left zero and the weekday untouched. */
void NTAPI RtlTimeToElapsedTimeFields(PLARGE_INTEGER time, PTIME_FIELDS fields)
{
    LONGLONG milliseconds = time->QuadPart / TICKS_PER_MILLISECOND;
    LONGLONG days = milliseconds / 86400000;
    ULONG rest = (ULONG)(milliseconds - days * 86400000);
    fields->Year = 0;
    fields->Month = 0;
    fields->Day = (SHORT)days;
    fields->Milliseconds = (SHORT)(rest % 1000);
    ULONG minutes = rest / 1000 / 60;
    fields->Hour = (SHORT)(minutes / 60);
    fields->Minute = (SHORT)(minutes % 60);
    fields->Second = (SHORT)(rest / 1000 % 60);
}

#define RTL_MULTI_TIME_QPC 1
#define RTL_MULTI_TIME_HOST_QPC 2
#define RTL_MULTI_TIME_SYSTEM_TIME 4

/*
 * the performance counter, the counter of the host and the precise system time read at one instant. the host's
 * counter comes from the shared page of microsoft's hypervisor, which this machine has not, so it is never in the
 * answer, as on a machine without that page.
 */
NTSTATUS NTAPI RtlGetMultiTimePrecise(PLARGE_INTEGER times, ULONG flags, PULONG returned)
{
    if (!flags) {
        *returned = 0;
        return STATUS_SUCCESS;
    }
    volatile KUSER_SHARED_DATA *k = SharedUserData;
    ULONG64 baseline = 0, increment = 0, system = 0;
    UCHAR shift = 0;
    LARGE_INTEGER counter;
    for (;;) {
        ULONG64 lock;
        while ((lock = __atomic_load_n(&k->TimeUpdateLock, __ATOMIC_ACQUIRE)) & 1)
            KiPause();
        if (flags & RTL_MULTI_TIME_SYSTEM_TIME) {
            baseline = k->BaselineSystemTimeQpc;
            increment = k->QpcSystemTimeIncrement;
            shift = k->QpcSystemTimeIncrementShift;
            system = (ULONG64)(ULONG)k->SystemTime.High1Time << 32 | k->SystemTime.LowPart;
        }
        counter = KeQueryPerformanceCounter(nullptr);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&k->TimeUpdateLock, __ATOMIC_RELAXED) == lock)
            break;
        KiPause();
    }
    ULONG got = 0;
    if (flags & RTL_MULTI_TIME_QPC) {
        times[0] = counter;
        got |= RTL_MULTI_TIME_QPC;
    }
    if (flags & RTL_MULTI_TIME_SYSTEM_TIME) {
        ULONG64 since = 0;
        if ((ULONG64)counter.QuadPart > baseline) {
            ULONG64 elapsed = ((ULONG64)counter.QuadPart - baseline - 1) << shift;
            since = (ULONG64)(((unsigned __int128)elapsed * increment) >> 64);
        }
        times[2].QuadPart = (LONGLONG)(system + since);
        got |= RTL_MULTI_TIME_SYSTEM_TIME;
    }
    *returned = got;
    return STATUS_SUCCESS;
}

/* a counter value of the host as one of this machine, which needs the host's counter: never there, see above. */
NTSTATUS NTAPI RtlConvertHostPerfCounterToPerfCounter(LARGE_INTEGER host, ULONG64 tolerance, PLARGE_INTEGER counter)
{
    if (!counter)
        return STATUS_INVALID_PARAMETER;
    LARGE_INTEGER times[3] = {};
    ULONG got = 0;
    NTSTATUS status = RtlGetMultiTimePrecise(times, RTL_MULTI_TIME_QPC | RTL_MULTI_TIME_HOST_QPC, &got);
    if (!NT_SUCCESS(status))
        return status;
    if ((got & 3) != 3)
        return STATUS_UNSUCCESSFUL;
    ULONG64 distance = (ULONG64)host.QuadPart >= (ULONG64)times[1].QuadPart
                               ? (ULONG64)host.QuadPart - (ULONG64)times[1].QuadPart
                               : (ULONG64)times[1].QuadPart - (ULONG64)host.QuadPart;
    if (tolerance != ~0ull && distance >= tolerance)
        return STATUS_UNSUCCESSFUL;
    counter->QuadPart = host.QuadPart + times[0].QuadPart - times[1].QuadPart;
    return STATUS_SUCCESS;
}
