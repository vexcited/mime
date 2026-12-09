#include "../ntos.h"

/*
 * the crash dump areas of the hypervisor: memory the hypervisor, or the secure kernel under vsm, fills when it
 * crashes, which the kernel maps and hands to a dump as secondary data. HvlPhase1Initialize sets them up for the root
 * partition or under vsm, from the areas the loader found; mime is neither, so nothing calls the set up here either.
 * its first part is arch/x64/crashdump.S, which keeps windows' code where drivers look for it.
 */
#define HVL_TAG KI_TAG('H', 'V', 'L', ' ')
#define FEATURE_OFFLINE_DUMP_REDACTION 0x02A7E568
#define FEATURE_ENABLED_STATE(bits) (((bits) >> 4) & 3)
#define FEATURE_ENABLED 2
#define HYPERVISOR_ERROR 0x20001
#define OFFLINE_AREA_SIZE_OFFSET 0x32C

/* KBUGCHECK_SECONDARY_DUMP_DATA and KBUGCHECK_ADD_PAGES of the wdk. */
typedef struct {
    PVOID InBuffer;
    ULONG InBufferLength;
    ULONG MaximumAllowed;
    GUID Guid;
    PVOID OutBuffer;
    ULONG OutBufferLength;
} SECONDARY_DUMP_DATA;

typedef struct {
    PVOID Context;
    ULONG Flags;
    ULONG BugCheckCode;
    ULONG_PTR Address;
    ULONG_PTR Count;
} ADD_PAGES;

/* what the set up takes: the page counts and physical addresses of the two areas. */
ULONG HvlpOfflineAreaPages, HvlpCrashdumpAreaPages;
ULONG64 HvlpOfflineAreaBase, HvlpCrashdumpAreaBase;
PULONG HvlpCrashdumpArea;
PVOID HvlpFallbackScratchPage;
/* the handle of the nmi callback, as windows keeps it. */
PVOID HvlpCrashdumpData;

static PUCHAR g_offline_area, g_local_area;
static ULONG g_local_area_size;
static BOOLEAN g_offline_dump;
static PVOID g_dump_window;
static KBUGCHECK_REASON_CALLBACK_RECORD g_dump_data_record, g_add_pages_record;

static const GUID g_crashdump_guid = {0x0E9E28DC, 0xD108, 0x44FE, {0xB8, 0xF1, 0x3A, 0xD9, 0x14, 0xE5, 0x9A, 0x34}};

/* the area holds a crash once the hypervisor set the low bit of its second word. */
static BOOLEAN area_is_filled(void)
{
    return HvlpCrashdumpArea && (HvlpCrashdumpArea[1] & 1);
}

static void NTAPI dump_data_callback(KBUGCHECK_CALLBACK_REASON reason, PKBUGCHECK_REASON_CALLBACK_RECORD record,
                                     PVOID data, ULONG length)
{
    SECONDARY_DUMP_DATA *d = data;
    if (!area_is_filled())
        return;
    d->Guid = g_crashdump_guid;
    d->OutBuffer = HvlpCrashdumpArea;
    d->OutBufferLength = HvlpCrashdumpAreaPages << PAGE_SHIFT;
}

/*
 * the hypervisor's own pages for the dump. windows asks the hypervisor for their list page by page, calls only the
 * root partition may make, so none are added here.
 */
static void NTAPI add_pages_callback(KBUGCHECK_CALLBACK_REASON reason, PKBUGCHECK_REASON_CALLBACK_RECORD record,
                                     PVOID data, ULONG length)
{
    ADD_PAGES *a = data;
    a->Count = 0;
    a->Flags = 0;
}

/* an nmi after the hypervisor crashed: the offline copy is taken, and a filled area stops the system with its codes. */
static BOOLEAN NTAPI nmi_callback(PVOID context, BOOLEAN handled)
{
    if (g_offline_dump && g_offline_area && g_local_area)
        memcpy(g_local_area, g_offline_area, g_local_area_size);
    if (area_is_filled()) {
        const ULONG64 *codes = (const ULONG64 *)HvlpCrashdumpArea;
        KeBugCheckEx(HYPERVISOR_ERROR, codes[23], codes[24], codes[25], codes[26]);
    }
    return FALSE;
}

static BOOLEAN offline_dump_enabled(void)
{
    ULONG configuration[3] = {};
    ULONG64 stamp;
    return NT_SUCCESS(RtlQueryFeatureConfiguration(FEATURE_OFFLINE_DUMP_REDACTION, 0, &stamp, configuration)) &&
           FEATURE_ENABLED_STATE(configuration[1]) == FEATURE_ENABLED;
}

/*
 * the rest of HvlpInitializeHvCrashdump, once the area is mapped and the scratch page made: the offline copy when its
 * feature is on, the two bug check callbacks, the nmi callback and a page of address space to map dump pages at.
 * windows registers the secure kernel's callbacks the same way under vsm, which mime never runs.
 */
NTSTATUS HvlpRegisterCrashdump(void)
{
    g_offline_dump = offline_dump_enabled();
    if (g_offline_dump && HvlpOfflineAreaPages) {
        g_offline_area = MmMapIoSpaceEx(HvlpOfflineAreaBase, (SIZE_T)HvlpOfflineAreaPages << PAGE_SHIFT, PAGE_READWRITE);
        if (!g_offline_area)
            return STATUS_UNSUCCESSFUL;
        g_local_area_size = *(PULONG)(g_offline_area + OFFLINE_AREA_SIZE_OFFSET);
        g_local_area = ExAllocatePool2(POOL_FLAG_NON_PAGED, g_local_area_size, HVL_TAG);
        if (!g_local_area)
            return STATUS_UNSUCCESSFUL;
    }
    g_dump_data_record.State = 0;
    if (!KeRegisterBugCheckReasonCallback(&g_dump_data_record, (PVOID)dump_data_callback, KbCallbackSecondaryDumpData,
                                          (PUCHAR) "HypervisorCrashdumpArea"))
        return STATUS_UNSUCCESSFUL;
    g_add_pages_record.State = 0;
    if (!KeRegisterBugCheckReasonCallback(&g_add_pages_record, (PVOID)add_pages_callback, KbCallbackAddPages,
                                          (PUCHAR) "HypervisorCrashdumpArea2"))
        return STATUS_UNSUCCESSFUL;
    HvlpCrashdumpData = KeRegisterNmiCallback((PVOID)nmi_callback, nullptr);
    g_dump_window = MmAllocateMappingAddress(PAGE_SIZE, HVL_TAG);
    return g_dump_window ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}
