#include "../ntos.h"

/*
 * the kernel's interface to microsoft's hypervisor. windows runs here as a guest, never as the root partition, so
 * what only the root has, its logical processors and their regions, answers as windows answers without it. the
 * hypercalls go to the hypervisor when the processor presents one, and get the answer of the stub windows keeps
 * for none when it does not.
 */
#define HV_NO_HYPERVISOR_RESULT 0x1000
#define HV_FAST_CALL (1ull << 16)
#define HV_CALL_UPDATE_PERFORMANCE_STATE_COUNTERS 0xEE
#define HV_CALL_GET_NUMA_DISTANCE 0x78
#define HV_STATUS_INSUFFICIENT_MEMORY 11
#define HV_STATUS_INSUFFICIENT_BUFFERS 29
#define HV_STATUS_ACKNOWLEDGED 89

static BOOLEAN hv_connected(void)
{
    static volatile UCHAR known; /* 1 present, 2 absent. */
    UCHAR state = __atomic_load_n(&known, __ATOMIC_RELAXED);
    if (!state) {
        ULONG leaves[1][4];
        state = KiQueryHypervisorLeaves(leaves, 1) ? 1 : 2;
        __atomic_store_n(&known, state, __ATOMIC_RELAXED);
    }
    return state == 1;
}

/* a hypercall with its control word and two arguments: guest physical addresses, or the input of a fast one. */
static ULONG64 hv_call(ULONG64 control, ULONG64 input, ULONG64 output)
{
    if (!hv_connected())
        return HV_NO_HYPERVISOR_RESULT;
#ifdef __x86_64__
    static volatile UCHAR amd; /* 1 vmmcall, 2 vmcall. */
    if (!amd)
        __atomic_store_n(&amd, !strcmp(KiProcessorVendor(), "AuthenticAMD") ? 1 : 2, __ATOMIC_RELAXED);
    ULONG64 result;
    register ULONG64 r8 __asm__("r8") = output;
    if (amd == 1)
        __asm__ volatile("vmmcall" : "=a"(result), "+c"(control), "+d"(input), "+r"(r8) : : "r9", "r10", "r11", "memory");
    else
        __asm__ volatile("vmcall" : "=a"(result), "+c"(control), "+d"(input), "+r"(r8) : : "r9", "r10", "r11", "memory");
    return result;
#else
    return HalHyperVCall(control, input, output);
#endif
}

static NTSTATUS hv_to_nt_status(USHORT status)
{
    if (status == 0)
        return STATUS_SUCCESS;
    if (status == HV_STATUS_INSUFFICIENT_MEMORY || status == HV_STATUS_INSUFFICIENT_BUFFERS)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (status == HV_STATUS_ACKNOWLEDGED)
        return (NTSTATUS)0x00350059;
    return (NTSTATUS)(0xC0350000u | status);
}

/* the control word, the guest physical addresses of the input and the output, and the result of the call. */
ULONG64 NTAPI HvlInvokeHypercall(ULONG64 control, ULONG64 input, ULONG64 output)
{
    return hv_call(control, input, output);
}

/*
 * a fast hypercall with its input in registers: rdx, r8, then xmm0 to xmm5, 112 bytes; its output follows in the
 * registers past the 16 byte blocks of the input.
 */
ULONG64 NTAPI HvlInvokeFastExtendedHypercall(ULONG64 control, const void *input, ULONG input_size, PVOID output,
                                             ULONG output_size)
{
    if (!hv_connected())
        return HV_NO_HYPERVISOR_RESULT;
#ifdef __x86_64__
    ULONG64 regs[14] = {};
    ULONG in = input_size < sizeof(regs) ? input_size : sizeof(regs);
    memcpy(regs, input, in);
    ULONG64 result, call = control | HV_FAST_CALL;
    BOOLEAN amd = !strcmp(KiProcessorVendor(), "AuthenticAMD");
    __asm__ volatile("movq (%[r]), %%rdx\n\t"
                     "movq 8(%[r]), %%r8\n\t"
                     "movdqu 16(%[r]), %%xmm0\n\t"
                     "movdqu 32(%[r]), %%xmm1\n\t"
                     "movdqu 48(%[r]), %%xmm2\n\t"
                     "movdqu 64(%[r]), %%xmm3\n\t"
                     "movdqu 80(%[r]), %%xmm4\n\t"
                     "movdqu 96(%[r]), %%xmm5\n\t"
                     "testb %[amd], %[amd]\n\t"
                     "jz 1f\n\t"
                     "vmmcall\n\t"
                     "jmp 2f\n"
                     "1:\n\t"
                     "vmcall\n"
                     "2:\n\t"
                     "movq %%rdx, (%[r])\n\t"
                     "movq %%r8, 8(%[r])\n\t"
                     "movdqu %%xmm0, 16(%[r])\n\t"
                     "movdqu %%xmm1, 32(%[r])\n\t"
                     "movdqu %%xmm2, 48(%[r])\n\t"
                     "movdqu %%xmm3, 64(%[r])\n\t"
                     "movdqu %%xmm4, 80(%[r])\n\t"
                     "movdqu %%xmm5, 96(%[r])"
                     : "=a"(result), "+c"(call)
                     : [r] "r"(regs), [amd] "q"(amd)
                     : "rdx", "r8", "r9", "r10", "r11", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "memory");
    if (output_size) {
        ULONG at = (input_size + 15) & ~15u;
        ULONG out = at < sizeof(regs) ? sizeof(regs) - at : 0;
        memcpy(output, (PUCHAR)regs + at, output_size < out ? output_size : out);
    }
    return result;
#else
    return HV_NO_HYPERVISOR_RESULT;
#endif
}

NTSTATUS NTAPI HvlUpdatePerformanceStateCountersForLp(ULONG lp)
{
    ULONG64 result = hv_call(HV_CALL_UPDATE_PERFORMANCE_STATE_COUNTERS | HV_FAST_CALL, lp, 0);
    return hv_to_nt_status((USHORT)result);
}

/*
 * the distance between the proximity domains of two nodes as the hypervisor measures it, -1 when it does not tell.
 * the one node of the machine is domain 0.
 */
NTSTATUS NTAPI HvlQueryNumaDistance(USHORT node1, USHORT node2, PULONG64 distance)
{
    ULONG64 page = MmAllocatePage();
    if (!page) {
        *distance = ~0ull;
        return STATUS_UNSUCCESSFUL;
    }
    PULONG input = HalPhysmap(page);
    input[0] = 0;
    input[1] = 0;
    ULONG64 result = hv_call(HV_CALL_GET_NUMA_DISTANCE, page, page + PAGE_SIZE / 2);
    *distance = (USHORT)result ? ~0ull : *(PULONG64)((PUCHAR)input + PAGE_SIZE / 2);
    MmFreePage(page);
    return (USHORT)result ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}

/* the counters a logical processor's region keeps: there are no regions outside the root. */
void NTAPI HvlReadPerformanceStateCounters(ULONG lp, ULONG which, PULONG64 first, PULONG64 second)
{
    *first = 0;
    *second = 0;
}

/* the root's logical processors, which a guest does not see. */
NTSTATUS NTAPI HvlQueryActiveProcessors(PULONG count, PULONG lps)
{
    return STATUS_ACCESS_DENIED;
}

NTSTATUS NTAPI HvlQueryStartedProcessors(PULONG count, PULONG lps)
{
    return STATUS_ACCESS_DENIED;
}

NTSTATUS NTAPI HvlQueryProcessorTopologyEx(ULONG lp, PUSHORT node, PULONG package, PULONG core, PULONG processor)
{
    return STATUS_ACCESS_DENIED;
}

NTSTATUS NTAPI HvlQueryProcessorTopology(ULONG lp, PUSHORT node, PULONG package, PULONG core)
{
    return HvlQueryProcessorTopologyEx(lp, node, package, core, nullptr);
}

NTSTATUS NTAPI HvlQueryProcessorTopologyHighestId(PULONG package, PULONG core)
{
    return STATUS_ACCESS_DENIED;
}

NTSTATUS NTAPI HvlQueryActiveHypervisorProcessorCount(PULONG count)
{
    return STATUS_UNSUCCESSFUL;
}

NTSTATUS NTAPI HvlQueryHypervisorProcessorNodeNumber(ULONG lp, PUSHORT node)
{
    return STATUS_UNSUCCESSFUL;
}

ULONG NTAPI HvlGetLpIndexFromApicId(ULONG apic_id)
{
    return 0xFFFFFFFF;
}

/* outside the root a logical processor's index is the processor's own. */
ULONG NTAPI HvlGetLpIndexFromProcessorIndex(ULONG index)
{
    return index;
}

BOOLEAN NTAPI HvlIsSchedulerAssistAvailable(void)
{
    return FALSE;
}

/* the events go to the processor's scheduler assist page, which no processor has without the feature. */
void NTAPI HvlSchedulerAssistAcknowledgeEvents(ULONG64 events)
{
}

/*
 * the routines of the five synthetic interrupt vectors from 48, one each, which the hypervisor raises. the vector is
 * told to the caller.
 */
#define HV_INTERRUPT_CALLBACKS 5
#define HV_INTERRUPT_VECTOR_BASE 48

static PVOID volatile g_interrupt_callbacks[HV_INTERRUPT_CALLBACKS];

NTSTATUS NTAPI HvlRegisterInterruptCallback(ULONG index, PVOID routine, PULONG vector)
{
    if (index >= HV_INTERRUPT_CALLBACKS)
        return STATUS_INVALID_PARAMETER;
    if (!hv_connected())
        return STATUS_NOT_SUPPORTED;
    PVOID expected = nullptr;
    if (!__atomic_compare_exchange_n(&g_interrupt_callbacks[index], &expected, routine, FALSE, __ATOMIC_SEQ_CST,
                                     __ATOMIC_SEQ_CST))
        return STATUS_UNSUCCESSFUL;
    if (vector)
        *vector = HV_INTERRUPT_VECTOR_BASE + index;
    return STATUS_SUCCESS;
}

void NTAPI HvlUnregisterInterruptCallback(ULONG index, PVOID routine)
{
    if (index < HV_INTERRUPT_CALLBACKS) {
        PVOID expected = routine;
        __atomic_compare_exchange_n(&g_interrupt_callbacks[index], &expected, nullptr, FALSE, __ATOMIC_SEQ_CST,
                                    __ATOMIC_SEQ_CST);
    }
}

/* the errors of memory the root partition is told of, which a guest is not. */
NTSTATUS NTAPI HvlRegisterWheaErrorNotification(PVOID callback)
{
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS NTAPI HvlUnregisterWheaErrorNotification(PVOID callback)
{
    return STATUS_UNSUCCESSFUL;
}

#define HV_CALL_MAP_DEVICE_GPA_PAGES 0x108
#define HV_CALL_UNMAP_DEVICE_GPA_PAGES 0x109

/* ranges of 16 bytes passed to the hypervisor in a page, 256 a call; the count it took grows with each. */
static NTSTATUS dma_ranges(ULONG code, ULONG count, const void *ranges, PULONG done)
{
    *done = 0;
    ULONG64 page = MmAllocatePage();
    if (!page)
        return STATUS_INSUFFICIENT_RESOURCES;
    NTSTATUS status = STATUS_SUCCESS;
    while (*done < count) {
        ULONG n = count - *done < 256 ? count - *done : 256;
        memcpy(HalPhysmap(page), (const UCHAR *)ranges + 16 * (SIZE_T)*done, 16 * (SIZE_T)n);
        ULONG64 result = hv_call(code | (ULONG64)n << 32, page, 0);
        *done += (ULONG)(result >> 32) & 0xFFF;
        status = hv_to_nt_status((USHORT)result);
        if (!NT_SUCCESS(status) || !((result >> 32) & 0xFFF))
            break;
    }
    MmFreePage(page);
    return status;
}

NTSTATUS NTAPI HvlMapDmaRanges(ULONG count, PVOID ranges, PULONG mapped)
{
    return dma_ranges(HV_CALL_MAP_DEVICE_GPA_PAGES, count, ranges, mapped);
}

NTSTATUS NTAPI HvlUnmapDmaRanges(ULONG count, PVOID ranges, PULONG unmapped)
{
    return dma_ranges(HV_CALL_UNMAP_DEVICE_GPA_PAGES, count, ranges, unmapped);
}

/*
 * the secure kernel of virtualization based security, which mime never starts: calls into it find no connection,
 * the way windows answers with the feature off.
 */
#define STATUS_NO_VSM_ ((NTSTATUS)0xC000009DL) /* STATUS_DEVICE_NOT_CONNECTED. */

NTSTATUS NTAPI VslQuerySecureDevice(PVOID device, PVOID out)
{
    memset(out, 0, 16);
    return STATUS_NO_VSM_;
}

BOOLEAN NTAPI VslGetSecurePciEnabled(void)
{
    return FALSE;
}

NTSTATUS NTAPI VslExchangeEntropy(PVOID entropy)
{
    return STATUS_NO_VSM_;
}

NTSTATUS NTAPI VslRetrieveMailbox(ULONG64 key, PVOID identity, UCHAR index, PMDL mdl, PSIZE_T size)
{
    const ULONG64 *id = identity;
    if (!(id[0] | id[1]) || *size - 1 > 0x1F9FFF)
        return STATUS_INVALID_PARAMETER;
    return STATUS_NO_VSM_;
}

UCHAR NTAPI VslGetSecurePciDeviceAlternateFunctionNumberForVtl0Dma(ULONG segment, UCHAR bus, UCHAR device,
                                                                  UCHAR function)
{
    return 0xFF;
}

NTSTATUS NTAPI VslGetSecurePciDeviceBootConfiguration(ULONG segment, UCHAR bus, UCHAR device, UCHAR function,
                                                      ULONG count, PVOID resources)
{
    return STATUS_NOT_SUPPORTED;
}

/* the imports of code that runs in both kernels, which only the secure kernel serves. */
NTSTATUS NTAPI SkIsSecureKernel(void)
{
    return STATUS_NOT_IMPLEMENTED;
}

void NTAPI NtosSecureKernelImportBugcheck(void)
{
    KeBugCheckEx(0x123, 0, 0, 0, 0);
}

/* supporting state and helpers for HvlDeleteProcessor (arch/x64/hvl.S). */
ULONG HvlpFlags;

ULONG64 HvlpGetRegister64(ULONG name, PULONG64 value)
{
    (void)name;
    *value = 0;
    return HV_NO_HYPERVISOR_RESULT;
}

ULONG64 HvlpSetRegister64(ULONG name, ULONG64 value)
{
    (void)name, (void)value;
    return HV_NO_HYPERVISOR_RESULT;
}

void HvlpFreeOverlayPages(PVOID base)
{
    MmFreeContiguousMemory(base);
}
