#include "../ntos.h"
#include <stdarg.h>

/*
 * what the driver verifier's extension calls back into: rule classes and their violations, plugins and their per
 * thread data, and the tracking of objects. the verifier never runs in mime, so no rule class is enabled, no plugin
 * loads and nothing is tracked; the configuration a caller registers is still kept and found.
 */
#define STATUS_VERIFIER_DISABLED_ ((NTSTATUS)0xC0000C74L)
#define CAR_TAG KI_TAG('C', 'a', 'r', 'N')
#define VIOLATION_DETAILS_SIZE 0x58

typedef struct RULE_CLASS {
    struct RULE_CLASS *Next;
    UCHAR Configuration[64];
    ULONG FirstRule, LastRule;
} RULE_CLASS;

static RULE_CLASS *g_classes;
static KSPIN_LOCK g_classes_lock;

NTSTATUS NTAPI CarInitializeRuleViolationDetails(PVOID details)
{
    if (!details)
        return STATUS_INVALID_PARAMETER;
    memset(details, 0, VIOLATION_DETAILS_SIZE);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI CarCreateRuleViolationDetails(PVOID *details)
{
    if (!details)
        return STATUS_INVALID_PARAMETER;
    *details = ExAllocatePool2(POOL_FLAG_NON_PAGED, VIOLATION_DETAILS_SIZE, CAR_TAG);
    return *details ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

void NTAPI CarDeleteRuleViolationDetails(PVOID *details)
{
    if (!details || !*details)
        return;
    ExFreePoolWithTag(*details, CAR_TAG);
    *details = nullptr;
}

static RULE_CLASS **find_class(ULONG id)
{
    RULE_CLASS **at = &g_classes;
    while (*at && ((PULONG)(*at)->Configuration)[1] != id)
        at = &(*at)->Next;
    return at;
}

void NTAPI CarDeregisterRuleClassConfiguration(ULONG id)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_classes_lock, &irql);
    RULE_CLASS **at = find_class(id), *gone = *at;
    if (gone)
        *at = gone->Next;
    KeReleaseSpinLock(&g_classes_lock, irql);
    if (gone)
        ExFreePoolWithTag(gone, CAR_TAG);
}

/* a rule class's configuration of 64 bytes, its id the second word; its rules take the ids of its range. */
NTSTATUS NTAPI CarRegisterRuleClassConfiguration(const UCHAR *configuration)
{
    if (!configuration)
        return STATUS_INVALID_PARAMETER;
    ULONG id = ((const ULONG *)configuration)[1];
    CarDeregisterRuleClassConfiguration(id);
    RULE_CLASS *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), CAR_TAG);
    if (!c)
        return STATUS_NO_MEMORY;
    memcpy(c->Configuration, configuration, sizeof(c->Configuration));
    c->FirstRule = (id << 16) + 0x10000;
    c->LastRule = c->FirstRule | 0xFFFF;
    KIRQL irql;
    KeAcquireSpinLock(&g_classes_lock, &irql);
    c->Next = g_classes;
    g_classes = c;
    KeReleaseSpinLock(&g_classes_lock, irql);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI CarRegisterDefaultRuleClassConfiguration(ULONG type, ULONG id)
{
    ULONG configuration[16] = {type, id, 5, 3};
    return CarRegisterRuleClassConfiguration((const UCHAR *)configuration);
}

NTSTATUS NTAPI CarSetCustomRuleIdRange(ULONG id, ULONG first, ULONG last)
{
    KIRQL irql;
    KeAcquireSpinLock(&g_classes_lock, &irql);
    RULE_CLASS *c = *find_class(id);
    if (c) {
        c->FirstRule = first;
        c->LastRule = last;
    }
    KeReleaseSpinLock(&g_classes_lock, irql);
    return c ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

/* an override of one rule's action, one to six; the actions never run without the verifier. */
NTSTATUS NTAPI CarRegisterRuleOverride(ULONG id, ULONG rule, ULONG action, ULONG flags, ULONG reserved)
{
    if (action - 1 > 5)
        return STATUS_INVALID_PARAMETER;
    KIRQL irql;
    KeAcquireSpinLock(&g_classes_lock, &irql);
    BOOLEAN found = *find_class(id) != nullptr;
    KeReleaseSpinLock(&g_classes_lock, irql);
    return found ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS NTAPI CarReportDifPluginRuleViolation(PVOID plugin, ULONG rule, PVOID context, PVOID details)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DifRegisterPlugin(PVOID plugin, ULONG id, ULONG rule_class, PVOID callbacks)
{
    return STATUS_VERIFIER_DISABLED_;
}

PVOID NTAPI DifGetPluginPerDriverData(ULONG plugin, PVOID driver)
{
    return nullptr;
}

NTSTATUS NTAPI DifRegisterObjectTracking(ULONG rule_class, ULONG flags, PVOID callbacks)
{
    return STATUS_ACCESS_DENIED;
}

NTSTATUS NTAPI DifObjTrkInsertItem(ULONG plugin, PVOID object, ULONG type)
{
    return STATUS_NOT_SUPPORTED;
}

BOOLEAN NTAPI DifObjTrkRemoveItem(ULONG plugin, PVOID object, ULONG type)
{
    return FALSE;
}

void NTAPI DifObjTrkQeuryInvokeDeleteRange(PVOID start, SIZE_T size, PVOID callback, ULONG flags)
{
}

/* the counts at which a plugin samples: all below the start, then one in each tenth power, none past the end. */
BOOLEAN NTAPI DifPluginSimplePerfControl(ULONG count, ULONG start, ULONG end)
{
    if (count > end)
        return FALSE;
    if (count < start)
        return TRUE;
    ULONG step = count >= 10000 * start  ? 100000
                 : count >= 1000 * start ? 10000
                 : count >= 100 * start  ? 1000
                 : count >= 10 * start   ? 100
                                         : 10;
    return count == step * (count / step);
}

BOOLEAN NTAPI DifPopThreadContextData(ULONG plugin, PVOID data, ULONG length)
{
    return FALSE;
}

NTSTATUS NTAPI DifPushThreadContextData(ULONG plugin, const void *data, ULONG length)
{
    return STATUS_INVALID_PARAMETER;
}

PVOID NTAPI DifFindThreadContextData(ULONG plugin)
{
    return nullptr;
}

/* each driver under verification with data of the plugin; there are none. */
NTSTATUS NTAPI DifEnumeratePluginData(ULONG plugin, ULONG max, PVOID callback, PVOID context, PULONG count)
{
    if (!callback || !count)
        return STATUS_INVALID_PARAMETER;
    *count = 0;
    return STATUS_SUCCESS;
}

ULONG vDbgPrintEx(ULONG component, ULONG level, PCSTR format, va_list ap);

/* the verifier's debug output, at passive level only, as windows prints it. */
void __cdecl DifUtilDbgPrint(PCSTR format, ...)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;
    va_list ap;
    va_start(ap, format);
    vDbgPrintEx(101 /* DPFLTR_VERIFIER_ID */, 0, format, ap);
    va_end(ap);
}
