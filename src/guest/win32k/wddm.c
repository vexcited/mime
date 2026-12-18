#include "win32k.h"

NTKERNELAPI extern MimeBootInfo *HalBootInfo;
NTKERNELAPI NTSTATUS NTAPI KeDelayExecutionThread(KPROCESSOR_MODE mode, BOOLEAN alertable, PLARGE_INTEGER interval);
NTKERNELAPI LARGE_INTEGER NTAPI KeQueryPerformanceCounter(PLARGE_INTEGER freq);
NTKERNELAPI NTSTATUS NTAPI ZwClose(HANDLE handle);
NTKERNELAPI NTSTATUS NTAPI ZwDuplicateObject(
  HANDLE source_process,
  HANDLE source_handle,
  HANDLE target_process,
  PHANDLE target_handle,
  ACCESS_MASK desired_access,
  ULONG handle_attributes,
  ULONG options);

#define WDDM_TAG 'mddW'

/* Handle namespaces (non-overlapping with KMT_HANDLE_BASE 0x40000000 in kmt.c). */
#define WDDM_H_DEV_BASE   0x40010000u
#define WDDM_H_CTX_BASE   0x40020000u
#define WDDM_H_PQ_BASE    0x40030000u
#define WDDM_H_RES_BASE   0x40040000u
#define WDDM_H_ALLOC_BASE 0x40050000u
#define WDDM_H_SYNC_BASE  0x40060000u
#define WDDM_H_KM_BASE    0x40070000u
#define WDDM_H_HWCTX_BASE 0x40080000u
#define WDDM_H_HWQ_BASE   0x40090000u
#define WDDM_H_DB_BASE    0x400A0000u
#define WDDM_H_OVL_BASE   0x400B0000u
#define WDDM_H_PSESS_BASE 0x400C0000u
#define WDDM_H_TW_BASE    0x400D0000u
#define WDDM_H_SWAP_BASE  0x400E0000u
#define WDDM_H_SHARE_BASE 0x80000000u
#define WDDM_H_STEP       0x40u

#define WDDM_CMD_BUF_SIZE   (64u * 1024u)
#define WDDM_ALLOC_LIST_LEN 256u
#define WDDM_PATCH_LIST_LEN 256u
#define WDDM_ALLOC_LIST_ELEM_SIZE 16u /* sizeof(D3DDDI_ALLOCATIONLIST) */
#define WDDM_PATCH_LIST_ELEM_SIZE 24u /* sizeof(D3DDDI_PATCHLOCATIONLIST) */

/* Helpers from kmt.c. */
BOOLEAN KmtLookupAdapter(UINT handle, LUID *luid, ULONG *type, ULONG64 *dedicated);
UINT KmtDefaultAdapterHandle(void);

/* -------------------------------------------------------------------------
 * Windows 11 x64 D3DKMT ABI structures (with size assertions).
 * ------------------------------------------------------------------------- */

typedef UINT D3DKMT_HANDLE;
typedef ULONG64 D3DGPU_VIRTUAL_ADDRESS;

typedef struct WDDM_CREATEDEVICE {
    union {
        D3DKMT_HANDLE hAdapter;
        VOID *pAdapter;
    };
    UINT Flags;
    D3DKMT_HANDLE hDevice;
    VOID *pCommandBuffer;
    UINT CommandBufferSize;
    UINT _pad0;
    VOID *pAllocationList;
    UINT AllocationListSize;
    UINT _pad1;
    VOID *pPatchLocationList;
    UINT PatchLocationListSize;
    UINT _pad2;
} WDDM_CREATEDEVICE;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEDEVICE) == 0x40, "D3DKMT_CREATEDEVICE");

typedef struct WDDM_DESTROYDEVICE {
    D3DKMT_HANDLE hDevice;
} WDDM_DESTROYDEVICE;

typedef struct WDDM_CREATECONTEXT {
    D3DKMT_HANDLE hDevice;
    UINT NodeOrdinal;
    UINT EngineAffinity;
    UINT Flags;
    VOID *pPrivateDriverData;
    UINT PrivateDriverDataSize;
    UINT ClientHint;
    D3DKMT_HANDLE hContext;
    UINT _pad0;
    VOID *pCommandBuffer;
    UINT CommandBufferSize;
    UINT _pad1;
    VOID *pAllocationList;
    UINT AllocationListSize;
    UINT _pad2;
    VOID *pPatchLocationList;
    UINT PatchLocationListSize;
    UINT _pad3;
    D3DGPU_VIRTUAL_ADDRESS CommandBuffer;
} WDDM_CREATECONTEXT;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATECONTEXT) == 0x60, "D3DKMT_CREATECONTEXT");

typedef struct WDDM_CREATECONTEXTVIRTUAL {
    D3DKMT_HANDLE hDevice;
    UINT NodeOrdinal;
    UINT EngineAffinity;
    UINT Flags;
    VOID *pPrivateDriverData;
    UINT PrivateDriverDataSize;
    UINT ClientHint;
    D3DKMT_HANDLE hContext;
    UINT _pad0;
} WDDM_CREATECONTEXTVIRTUAL;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATECONTEXTVIRTUAL) == 0x28, "D3DKMT_CREATECONTEXTVIRTUAL");

typedef struct WDDM_DESTROYCONTEXT {
    D3DKMT_HANDLE hContext;
} WDDM_DESTROYCONTEXT;

typedef struct WDDM_CREATEPAGINGQUEUE {
    D3DKMT_HANDLE hDevice;
    UINT Priority;
    D3DKMT_HANDLE hPagingQueue;
    D3DKMT_HANDLE hSyncObject;
    VOID *FenceValueCPUVirtualAddress;
    UINT PhysicalAdapterIndex;
    UINT _pad0;
} WDDM_CREATEPAGINGQUEUE;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEPAGINGQUEUE) == 0x20, "D3DKMT_CREATEPAGINGQUEUE");

typedef struct WDDM_DESTROYPAGINGQUEUE {
    D3DKMT_HANDLE hPagingQueue;
} WDDM_DESTROYPAGINGQUEUE;

/* D3DDDI_ALLOCATIONINFO2 (96 bytes on x64). */
typedef struct WDDM_ALLOCATIONINFO2 {
    D3DKMT_HANDLE hAllocation;
    UINT _pad0;
    union {
        HANDLE hSection;
        const VOID *pSystemMem;
    };
    VOID *pPrivateDriverData;
    UINT PrivateDriverDataSize;
    UINT VidPnSourceId;
    UINT Flags;
    UINT _pad1;
    D3DGPU_VIRTUAL_ADDRESS GpuVirtualAddress;
    union {
        UINT Priority;
        ULONG_PTR Unused;
    };
    ULONG_PTR Reserved[5];
} WDDM_ALLOCATIONINFO2;
MIME_STATIC_ASSERT(sizeof(WDDM_ALLOCATIONINFO2) == 0x60, "D3DDDI_ALLOCATIONINFO2");

/* D3DKMT_CREATEALLOCATION (0x48 bytes on x64). */
typedef struct WDDM_CREATEALLOCATION {
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hResource;
    D3DKMT_HANDLE hGlobalShare;
    UINT _pad0;
    const VOID *pPrivateRuntimeData;
    UINT PrivateRuntimeDataSize;
    UINT _pad1;
    union {
        VOID *pStandardAllocation;
        const VOID *pPrivateDriverData;
    };
    UINT PrivateDriverDataSize;
    UINT NumAllocations;
    WDDM_ALLOCATIONINFO2 *pAllocationInfo2;
    UINT Flags;
    UINT _pad2;
    HANDLE hPrivateRuntimeResourceHandle;
} WDDM_CREATEALLOCATION;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEALLOCATION) == 0x48, "D3DKMT_CREATEALLOCATION");

#define WDDM_CA_CREATE_RESOURCE      0x00000001u
#define WDDM_CA_CREATE_SHARED        0x00000002u
#define WDDM_CA_NT_SECURITY_SHARING  0x00000800u
#define WDDM_CA_STANDARD_ALLOCATION  0x00010000u
#define WDDM_CA_EXISTING_SYSMEM      0x00020000u
#define WDDM_CA_EXISTING_SECTION     0x00040000u

typedef struct WDDM_CREATESTANDARDALLOCATION {
    UINT Type;
    UINT _pad0;
    union {
        struct {
            ULONG64 Size;
        } ExistingHeapData;
        struct {
            UINT Width;
            UINT Height;
            UINT Format;
            UINT RefreshNum;
            UINT RefreshDen;
            UINT VidPnSourceId;
        } SharedPrimary;
        struct {
            UINT Width;
            UINT Height;
            UINT Format;
            UINT Pitch;
        } Surface;
    };
    UINT Flags;
    UINT _pad1;
} WDDM_CREATESTANDARDALLOCATION;

typedef struct WDDM_DESTROYALLOCATION {
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hResource;
    const D3DKMT_HANDLE *phAllocationList;
    UINT AllocationCount;
    UINT _pad0;
} WDDM_DESTROYALLOCATION;
MIME_STATIC_ASSERT(sizeof(WDDM_DESTROYALLOCATION) == 0x18, "D3DKMT_DESTROYALLOCATION");

typedef struct WDDM_DESTROYALLOCATION2 {
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hResource;
    const D3DKMT_HANDLE *phAllocationList;
    UINT AllocationCount;
    UINT Flags;
} WDDM_DESTROYALLOCATION2;
MIME_STATIC_ASSERT(sizeof(WDDM_DESTROYALLOCATION2) == 0x18, "D3DKMT_DESTROYALLOCATION2");

/* D3DDDI_SYNCHRONIZATIONOBJECTINFO2 (0x50 bytes on x64). */
typedef struct WDDM_SYNCOBJECTINFO2 {
    UINT Type;
    UINT Flags;
    union {
        struct {
            BOOL InitialState;
        } SynchronizationMutex;
        struct {
            UINT MaxCount;
            UINT InitialCount;
        } Semaphore;
        struct {
            ULONG64 FenceValue;
        } Fence;
        struct {
            HANDLE Event;
        } CPUNotification;
        struct {
            ULONG64 InitialFenceValue;
            VOID *FenceValueCPUVirtualAddress;
            D3DGPU_VIRTUAL_ADDRESS FenceValueGPUVirtualAddress;
            UINT EngineAffinity;
            UINT Padding;
        } MonitoredFence;
        struct {
            D3DKMT_HANDLE hAdapter;
            UINT VidPnTargetId;
            ULONG64 Time;
            VOID *FenceValueCPUVirtualAddress;
            D3DGPU_VIRTUAL_ADDRESS FenceValueGPUVirtualAddress;
            UINT EngineAffinity;
            UINT Padding;
        } PeriodicMonitoredFence;
        struct {
            ULONG64 Reserved[8];
        } Reserved;
    };
    D3DKMT_HANDLE SharedHandle;
    UINT _pad0;
} WDDM_SYNCOBJECTINFO2;
MIME_STATIC_ASSERT(sizeof(WDDM_SYNCOBJECTINFO2) == 0x50, "D3DDDI_SYNCHRONIZATIONOBJECTINFO2");

#define WDDM_SYNC_FENCE                    3u
#define WDDM_SYNC_CPU_NOTIFICATION         4u
#define WDDM_SYNC_MONITORED_FENCE          5u
#define WDDM_SYNC_PERIODIC_MONITORED_FENCE 7u
#define WDDM_SYNC_NATIVE_FENCE             8u

typedef struct WDDM_CREATESYNCOBJECT2 {
    D3DKMT_HANDLE hDevice;
    UINT _pad0;
    WDDM_SYNCOBJECTINFO2 Info;
    D3DKMT_HANDLE hSyncObject;
    UINT _pad1;
} WDDM_CREATESYNCOBJECT2;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATESYNCOBJECT2) == 0x60, "D3DKMT_CREATESYNCHRONIZATIONOBJECT2");

typedef struct WDDM_DESTROYSYNCOBJECT {
    D3DKMT_HANDLE hSyncObject;
} WDDM_DESTROYSYNCOBJECT;

typedef struct WDDM_OPENSYNCOBJECT {
    D3DKMT_HANDLE hSharedHandle;
    D3DKMT_HANDLE hSyncObject;
    ULONG64 Reserved[8];
} WDDM_OPENSYNCOBJECT;

typedef struct WDDM_OPENSYNCOBJECTFROMNTHANDLE2 {
    HANDLE hNtHandle;
    D3DKMT_HANDLE hDevice;
    UINT Flags;
    D3DKMT_HANDLE hSyncObject;
    UINT _pad0;
    union {
        struct {
            VOID *FenceValueCPUVirtualAddress;
            D3DGPU_VIRTUAL_ADDRESS FenceValueGPUVirtualAddress;
            UINT EngineAffinity;
            UINT _pad1;
        } MonitoredFence;
        ULONG64 Reserved[8];
    };
} WDDM_OPENSYNCOBJECTFROMNTHANDLE2;
MIME_STATIC_ASSERT(sizeof(WDDM_OPENSYNCOBJECTFROMNTHANDLE2) == 0x58, "D3DKMT_OPENSYNCOBJECTFROMNTHANDLE2");

typedef struct WDDM_SIGNALSYNC_CPU {
    D3DKMT_HANDLE hDevice;
    UINT ObjectCount;
    const D3DKMT_HANDLE *ObjectHandleArray;
    const ULONG64 *FenceValueArray;
} WDDM_SIGNALSYNC_CPU;
MIME_STATIC_ASSERT(sizeof(WDDM_SIGNALSYNC_CPU) == 0x18, "D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMCPU");

typedef struct WDDM_WAITSYNC_CPU {
    D3DKMT_HANDLE hDevice;
    UINT ObjectCount;
    const D3DKMT_HANDLE *ObjectHandleArray;
    const ULONG64 *FenceValueArray;
    HANDLE hAsyncEvent;
    UINT Flags;
    UINT _pad0;
} WDDM_WAITSYNC_CPU;
MIME_STATIC_ASSERT(sizeof(WDDM_WAITSYNC_CPU) == 0x28, "D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMCPU");

typedef struct WDDM_SIGNALSYNC_GPU {
    D3DKMT_HANDLE hContext;
    UINT ObjectCount;
    const D3DKMT_HANDLE *ObjectHandleArray;
    union {
        const ULONG64 *MonitoredFenceValueArray;
        ULONG64 Reserved[8];
    };
} WDDM_SIGNALSYNC_GPU;
MIME_STATIC_ASSERT(sizeof(WDDM_SIGNALSYNC_GPU) == 0x50, "D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU");

typedef struct WDDM_SIGNALSYNC_GPU2 {
    UINT ObjectCount;
    UINT _pad0;
    const D3DKMT_HANDLE *ObjectHandleArray;
    UINT Flags;
    UINT ContextCount;
    const D3DKMT_HANDLE *Contexts;
    union {
        ULONG64 FenceValue;
        HANDLE CpuEventHandle;
        const ULONG64 *MonitoredFenceValueArray;
        ULONG64 Reserved[8];
    };
} WDDM_SIGNALSYNC_GPU2;
MIME_STATIC_ASSERT(sizeof(WDDM_SIGNALSYNC_GPU2) == 0x60, "D3DKMT_SIGNALSYNCHRONIZATIONOBJECTFROMGPU2");

typedef struct WDDM_WAITSYNC_GPU {
    D3DKMT_HANDLE hContext;
    UINT ObjectCount;
    const D3DKMT_HANDLE *ObjectHandleArray;
    union {
        const ULONG64 *MonitoredFenceValueArray;
        ULONG64 FenceValue;
        ULONG64 Reserved[8];
    };
} WDDM_WAITSYNC_GPU;
MIME_STATIC_ASSERT(sizeof(WDDM_WAITSYNC_GPU) == 0x50, "D3DKMT_WAITFORSYNCHRONIZATIONOBJECTFROMGPU");

typedef struct WDDM_LOCK {
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hAllocation;
    UINT PrivateDriverData;
    UINT NumPages;
    const UINT *pPages;
    VOID *pData;
    UINT Flags;
    UINT _pad0;
    D3DGPU_VIRTUAL_ADDRESS GpuVirtualAddress;
} WDDM_LOCK;
MIME_STATIC_ASSERT(sizeof(WDDM_LOCK) == 0x30, "D3DKMT_LOCK");

typedef struct WDDM_LOCK2 {
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hAllocation;
    UINT Flags;
    UINT _pad0;
    VOID *pData;
} WDDM_LOCK2;
MIME_STATIC_ASSERT(sizeof(WDDM_LOCK2) == 0x18, "D3DKMT_LOCK2");

typedef struct WDDM_UNLOCK {
    D3DKMT_HANDLE hDevice;
    UINT NumAllocations;
    const D3DKMT_HANDLE *phAllocations;
} WDDM_UNLOCK;
MIME_STATIC_ASSERT(sizeof(WDDM_UNLOCK) == 0x10, "D3DKMT_UNLOCK");

typedef struct WDDM_UNLOCK2 {
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hAllocation;
} WDDM_UNLOCK2;
MIME_STATIC_ASSERT(sizeof(WDDM_UNLOCK2) == 0x08, "D3DKMT_UNLOCK2");

typedef struct WDDM_MAKERESIDENT {
    D3DKMT_HANDLE hPagingQueue;
    UINT NumAllocations;
    const D3DKMT_HANDLE *AllocationList;
    const UINT *PriorityList;
    UINT Flags;
    UINT _pad0;
    ULONG64 PagingFenceValue;
    ULONG64 NumBytesToTrim;
} WDDM_MAKERESIDENT;
MIME_STATIC_ASSERT(sizeof(WDDM_MAKERESIDENT) == 0x30, "D3DDDI_MAKERESIDENT");

typedef struct WDDM_EVICT {
    D3DKMT_HANDLE hDevice;
    UINT NumAllocations;
    const D3DKMT_HANDLE *AllocationList;
    UINT Flags;
    UINT _pad0;
    ULONG64 NumBytesToTrim;
} WDDM_EVICT;
MIME_STATIC_ASSERT(sizeof(WDDM_EVICT) == 0x20, "D3DKMT_EVICT");

typedef struct WDDM_MAPGPUVA {
    D3DKMT_HANDLE hPagingQueue;
    UINT _pad0;
    D3DGPU_VIRTUAL_ADDRESS BaseAddress;
    D3DGPU_VIRTUAL_ADDRESS MinimumAddress;
    D3DGPU_VIRTUAL_ADDRESS MaximumAddress;
    D3DKMT_HANDLE hAllocation;
    UINT _pad1;
    ULONG64 OffsetInPages;
    ULONG64 SizeInPages;
    ULONG64 Protection;
    ULONG64 DriverProtection;
    UINT Reserved0;
    UINT _pad2;
    ULONG64 Reserved1;
    D3DGPU_VIRTUAL_ADDRESS VirtualAddress;
    ULONG64 PagingFenceValue;
} WDDM_MAPGPUVA;
MIME_STATIC_ASSERT(sizeof(WDDM_MAPGPUVA) == 0x68, "D3DDDI_MAPGPUVIRTUALADDRESS");

typedef struct WDDM_RESERVEGPUVA {
    union {
        D3DKMT_HANDLE hPagingQueue;
        D3DKMT_HANDLE hAdapter;
    };
    UINT _pad0;
    D3DGPU_VIRTUAL_ADDRESS BaseAddress;
    D3DGPU_VIRTUAL_ADDRESS MinimumAddress;
    D3DGPU_VIRTUAL_ADDRESS MaximumAddress;
    ULONG64 Size;
    UINT ReservationType;
    UINT _pad1;
    ULONG64 DriverProtection;
    D3DGPU_VIRTUAL_ADDRESS VirtualAddress;
    ULONG64 PagingFenceValue;
} WDDM_RESERVEGPUVA;
MIME_STATIC_ASSERT(sizeof(WDDM_RESERVEGPUVA) == 0x48, "D3DDDI_RESERVEGPUVIRTUALADDRESS");

typedef struct WDDM_FREEGPUVA {
    D3DKMT_HANDLE hAdapter;
    UINT _pad0;
    D3DGPU_VIRTUAL_ADDRESS BaseAddress;
    ULONG64 Size;
} WDDM_FREEGPUVA;
MIME_STATIC_ASSERT(sizeof(WDDM_FREEGPUVA) == 0x18, "D3DDDI_FREEGPUVIRTUALADDRESS");

typedef struct WDDM_UPDATEGPUVA {
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hContext;
    D3DKMT_HANDLE hFenceObject;
    UINT NumOperations;
    VOID *Operations;
    UINT Reserved0;
    UINT _pad0;
    ULONG64 Reserved1;
    ULONG64 FenceValue;
    UINT Flags;
    UINT _pad1;
} WDDM_UPDATEGPUVA;
MIME_STATIC_ASSERT(sizeof(WDDM_UPDATEGPUVA) == 0x38, "D3DKMT_UPDATEGPUVIRTUALADDRESS");

typedef struct WDDM_RENDER {
    union {
        D3DKMT_HANDLE hDevice;
        D3DKMT_HANDLE hContext;
    };
    UINT CommandOffset;
    UINT CommandLength;
    UINT AllocationCount;
    UINT PatchLocationCount;
    UINT _pad0;
    VOID *pNewCommandBuffer;
    UINT NewCommandBufferSize;
    UINT _pad1;
    VOID *pNewAllocationList;
    UINT NewAllocationListSize;
    UINT _pad2;
    VOID *pNewPatchLocationList;
    UINT NewPatchLocationListSize;
    UINT Flags;
    ULONG64 PresentHistoryToken;
    UINT BroadcastContextCount;
    D3DKMT_HANDLE BroadcastContext[64];
    UINT QueuedBufferCount;
    D3DGPU_VIRTUAL_ADDRESS NewCommandBuffer;
    VOID *pPrivateDriverData;
    UINT PrivateDriverDataSize;
    UINT _pad4;
} WDDM_RENDER;
MIME_STATIC_ASSERT(sizeof(WDDM_RENDER) == 0x170, "D3DKMT_RENDER");

typedef struct WDDM_SUBMITCOMMAND {
    D3DGPU_VIRTUAL_ADDRESS Commands;
    UINT CommandLength;
    UINT Flags;
    ULONG64 PresentHistoryToken;
    UINT BroadcastContextCount;
    D3DKMT_HANDLE BroadcastContext[64];
    VOID *pPrivateDriverData;
    UINT PrivateDriverDataSize;
    UINT NumPrimaries;
    D3DKMT_HANDLE WrittenPrimaries[16];
    UINT NumHistoryBuffers;
    UINT _pad0;
    D3DKMT_HANDLE *HistoryBufferArray;
} WDDM_SUBMITCOMMAND;
MIME_STATIC_ASSERT(sizeof(WDDM_SUBMITCOMMAND) == 0x180, "D3DKMT_SUBMITCOMMAND");

typedef struct WDDM_PRESENT {
    union {
        D3DKMT_HANDLE hDevice;
        D3DKMT_HANDLE hContext;
    };
    UINT _pad0;
    HWND hWindow;
    UINT VidPnSourceId;
    D3DKMT_HANDLE hSource;
    D3DKMT_HANDLE hDestination;
    UINT Color;
    RECT DstRect;
    RECT SrcRect;
    UINT SubRectCnt;
    UINT _pad1;
    const RECT *pSrcSubRects;
    UINT PresentCount;
    UINT FlipInterval;
    UINT Flags;
    UINT BroadcastContextCount;
    D3DKMT_HANDLE BroadcastContext[64];
    HANDLE PresentLimitSemaphore;
    UCHAR PresentHistoryToken[1080];
    VOID *pPresentRegions;
    union {
        D3DKMT_HANDLE hAdapter;
        D3DKMT_HANDLE hIndirectContext;
    };
    UINT Duration;
    D3DKMT_HANDLE *BroadcastSrcAllocation;
    D3DKMT_HANDLE *BroadcastDstAllocation;
    UINT PrivateDriverDataSize;
    UINT _pad2;
    VOID *pPrivateDriverData;
    UCHAR bOptimizeForComposition;
    UCHAR _pad3[7];
} WDDM_PRESENT;
MIME_STATIC_ASSERT(sizeof(WDDM_PRESENT) == 0x5D8, "D3DKMT_PRESENT");

typedef struct WDDM_QUERYVIDEOMEMORYINFO {
    HANDLE hProcess;
    D3DKMT_HANDLE hAdapter;
    UINT MemorySegmentGroup;
    ULONG64 Budget;
    ULONG64 CurrentUsage;
    ULONG64 CurrentReservation;
    ULONG64 AvailableForReservation;
} WDDM_QUERYVIDEOMEMORYINFO;
MIME_STATIC_ASSERT(sizeof(WDDM_QUERYVIDEOMEMORYINFO) == 0x30, "D3DKMT_QUERYVIDEOMEMORYINFO");

typedef struct WDDM_DISPLAYMODE {
    UINT Width;
    UINT Height;
    UINT Format;
    UINT IntegerRefreshRate;
    UINT RefreshRateNum;
    UINT RefreshRateDen;
    UINT ScanLineOrdering;
    UINT DisplayOrientation;
    UINT DisplayFixedOutput;
    UINT Flags;
    UINT Flags2;
} WDDM_DISPLAYMODE;
MIME_STATIC_ASSERT(sizeof(WDDM_DISPLAYMODE) == 0x2C, "D3DKMT_DISPLAYMODE");

typedef struct WDDM_GETDISPLAYMODELIST {
    D3DKMT_HANDLE hAdapter;
    UINT VidPnSourceId;
    WDDM_DISPLAYMODE *pModeList;
    UINT ModeCount;
    UINT _pad0;
} WDDM_GETDISPLAYMODELIST;
MIME_STATIC_ASSERT(sizeof(WDDM_GETDISPLAYMODELIST) == 0x18, "D3DKMT_GETDISPLAYMODELIST");

typedef struct WDDM_GETDEVICESTATE {
    D3DKMT_HANDLE hDevice;
    UINT StateType;
    union {
        UINT ExecutionState;
        UCHAR Raw[48];
    };
} WDDM_GETDEVICESTATE;
MIME_STATIC_ASSERT(sizeof(WDDM_GETDEVICESTATE) == 0x38, "D3DKMT_GETDEVICESTATE");

typedef struct WDDM_OPENADAPTERFROMHDC {
    HDC hDc;
    D3DKMT_HANDLE hAdapter;
    LUID AdapterLuid;
    UINT VidPnSourceId;
} WDDM_OPENADAPTERFROMHDC;

typedef struct WDDM_QUERYRESOURCEINFO {
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hGlobalShare;
    VOID *pPrivateRuntimeData;
    UINT PrivateRuntimeDataSize;
    UINT TotalPrivateDriverDataSize;
    UINT ResourcePrivateDriverDataSize;
    UINT NumAllocations;
} WDDM_QUERYRESOURCEINFO;
MIME_STATIC_ASSERT(sizeof(WDDM_QUERYRESOURCEINFO) == 0x20, "D3DKMT_QUERYRESOURCEINFO");

typedef struct WDDM_QUERYRESOURCEINFO_NT {
    D3DKMT_HANDLE hDevice;
    UINT _pad0;
    HANDLE hNtHandle;
    VOID *pPrivateRuntimeData;
    UINT PrivateRuntimeDataSize;
    UINT TotalPrivateDriverDataSize;
    UINT ResourcePrivateDriverDataSize;
    UINT NumAllocations;
    UINT _pad1;
} WDDM_QUERYRESOURCEINFO_NT;

typedef struct WDDM_OPENALLOCATIONINFO2 {
    D3DKMT_HANDLE hAllocation;
    UINT _pad0;
    const VOID *pPrivateDriverData;
    UINT PrivateDriverDataSize;
    UINT _pad1;
    D3DGPU_VIRTUAL_ADDRESS GpuVirtualAddress;
    ULONG_PTR Reserved[6];
} WDDM_OPENALLOCATIONINFO2;

typedef struct WDDM_OPENRESOURCE {
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hGlobalShare;
    UINT NumAllocations;
    UINT _pad0;
    WDDM_OPENALLOCATIONINFO2 *pOpenAllocationInfo2;
    VOID *pPrivateRuntimeData;
    UINT PrivateRuntimeDataSize;
    UINT _pad1;
    VOID *pResourcePrivateDriverData;
    UINT ResourcePrivateDriverDataSize;
    UINT _pad2;
    VOID *pTotalPrivateDriverDataBuffer;
    UINT TotalPrivateDriverDataSize;
    D3DKMT_HANDLE hResource;
} WDDM_OPENRESOURCE;
MIME_STATIC_ASSERT(sizeof(WDDM_OPENRESOURCE) == 0x48, "D3DKMT_OPENRESOURCE");

typedef struct WDDM_OPENRESOURCE_NT {
    D3DKMT_HANDLE hDevice;
    UINT _pad0;
    HANDLE hNtHandle;
    UINT NumAllocations;
    UINT _pad1;
    WDDM_OPENALLOCATIONINFO2 *pOpenAllocationInfo2;
    UINT PrivateRuntimeDataSize;
    UINT _pad2;
    VOID *pPrivateRuntimeData;
    UINT ResourcePrivateDriverDataSize;
    UINT _pad3;
    VOID *pResourcePrivateDriverData;
    UINT TotalPrivateDriverDataSize;
    UINT _pad4;
    VOID *pTotalPrivateDriverDataBuffer;
    D3DKMT_HANDLE hResource;
    D3DKMT_HANDLE hKeyedMutex;
    VOID *pKeyedMutexPrivateRuntimeData;
    UINT KeyedMutexPrivateRuntimeDataSize;
    D3DKMT_HANDLE hSyncObject;
} WDDM_OPENRESOURCE_NT;
MIME_STATIC_ASSERT(sizeof(WDDM_OPENRESOURCE_NT) == 0x68, "D3DKMT_OPENRESOURCEFROMNTHANDLE");

typedef struct WDDM_CREATEKEYEDMUTEX {
    ULONG64 InitialValue;
    D3DKMT_HANDLE hSharedHandle;
    D3DKMT_HANDLE hKeyedMutex;
} WDDM_CREATEKEYEDMUTEX;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEKEYEDMUTEX) == 0x10, "D3DKMT_CREATEKEYEDMUTEX");

typedef struct WDDM_CREATEKEYEDMUTEX2 {
    ULONG64 InitialValue;
    D3DKMT_HANDLE hSharedHandle;
    D3DKMT_HANDLE hKeyedMutex;
    VOID *pPrivateRuntimeData;
    UINT PrivateRuntimeDataSize;
    UINT Flags;
} WDDM_CREATEKEYEDMUTEX2;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEKEYEDMUTEX2) == 0x20, "D3DKMT_CREATEKEYEDMUTEX2");

typedef struct WDDM_ESCAPE {
    D3DKMT_HANDLE hAdapter;
    D3DKMT_HANDLE hDevice;
    UINT Type;
    UINT Flags;
    VOID *pPrivateDriverData;
    UINT PrivateDriverDataSize;
    D3DKMT_HANDLE hContext;
} WDDM_ESCAPE;
MIME_STATIC_ASSERT(sizeof(WDDM_ESCAPE) == 0x20, "D3DKMT_ESCAPE");

typedef struct WDDM_WAITVBLANK {
    D3DKMT_HANDLE hAdapter;
    D3DKMT_HANDLE hDevice;
    UINT VidPnSourceId;
} WDDM_WAITVBLANK;
MIME_STATIC_ASSERT(sizeof(WDDM_WAITVBLANK) == 0x0C, "D3DKMT_WAITFORVERTICALBLANKEVENT");

typedef struct WDDM_WAITVBLANK2 {
    D3DKMT_HANDLE hAdapter;
    D3DKMT_HANDLE hDevice;
    UINT VidPnSourceId;
    UINT NumObjects;
    HANDLE ObjectHandleArray[8];
} WDDM_WAITVBLANK2;
MIME_STATIC_ASSERT(sizeof(WDDM_WAITVBLANK2) == 0x50, "D3DKMT_WAITFORVERTICALBLANKEVENT2");

typedef struct WDDM_GETMULTISAMPLE {
    D3DKMT_HANDLE hAdapter;
    UINT VidPnSourceId;
    UINT Width;
    UINT Height;
    UINT Format;
    UINT _pad0;
    VOID *pMethodList;
    UINT MethodCount;
    UINT _pad1;
} WDDM_GETMULTISAMPLE;
MIME_STATIC_ASSERT(sizeof(WDDM_GETMULTISAMPLE) == 0x28, "D3DKMT_GETMULTISAMPLEMETHODLIST");

typedef struct WDDM_SETDISPLAYMODE {
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hPrimaryAllocation;
    UINT ScanLineOrdering;
    UINT DisplayOrientation;
    UINT PrivateDriverFormatAttribute;
    UINT Flags;
    UINT ModeChangeId;
} WDDM_SETDISPLAYMODE;
MIME_STATIC_ASSERT(sizeof(WDDM_SETDISPLAYMODE) == 0x1C, "D3DKMT_SETDISPLAYMODE");

/* -------------------------------------------------------------------------
 * Internal WDDM kernel objects.
 * ------------------------------------------------------------------------- */

typedef struct WDDM_DEVICE {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE Adapter;
    LUID AdapterLuid;
    PVOID CmdBuf;
    PVOID AllocList;
    PVOID PatchList;
    PVOID WarpSharedPage;
    ULONG64 NextGpuVa;
} WDDM_DEVICE;

typedef struct WDDM_CONTEXT {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE Device;
    PVOID CmdBuf;
    PVOID AllocList;
    PVOID PatchList;
    PVOID WarpSharedPage;
    HANDLE WarpStartEvents[16];
    HANDLE WarpFinishEvents[16];
    UINT WarpEventCount;
    INT Priority;
    INT InProcessPriority;
} WDDM_CONTEXT;

typedef struct WDDM_SYNC {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE Device;
    D3DKMT_HANDLE SharedHandle;
    UINT Type;
    UINT Flags;
    ULONG64 FenceValue;
    PVOID CpuVa;         /* user-mode 4KB page holding monitored fence ULONG64 */
    ULONG64 GpuVa;
    ULONG64 MonitoredGpuVa;
    BOOLEAN IsNativeFence;
    KEVENT Event;        /* kernel notification event woken on fence advance */
    HANDLE AsyncEvent;   /* optional user event for CPU notification */
} WDDM_SYNC;

typedef struct WDDM_PAGING_QUEUE {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE Device;
    D3DKMT_HANDLE SyncHandle;
    WDDM_SYNC *Sync;
} WDDM_PAGING_QUEUE;

typedef struct WDDM_ALLOC {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE Device;
    D3DKMT_HANDLE Resource;
    PVOID UserMem;        /* backing buffer in current process */
    SIZE_T Size;
    BOOLEAN OwnedMem;     /* TRUE if allocated via ZwAllocateVirtualMemory by WDDM */
    ULONG64 GpuVa;
    UINT Width;
    UINT Height;
    UINT Pitch;
    UINT Format;
    UINT Priority;
    HWND BoundHwnd;
    PVOID PrivData;
    UINT PrivSize;
} WDDM_ALLOC;

typedef struct WDDM_RESOURCE {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE Device;
    D3DKMT_HANDLE GlobalShare;
    PVOID RuntimeData;
    UINT RuntimeSize;
    PVOID ResPrivData;
    UINT ResPrivSize;
    UINT NumAllocations;
} WDDM_RESOURCE;

typedef struct WDDM_KEYED_MUTEX {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE SharedHandle;
    ULONG64 Value;
    BOOLEAN Acquired;
    PVOID RuntimeData;
    UINT RuntimeSize;
} WDDM_KEYED_MUTEX;

typedef struct WDDM_HWCONTEXT {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE Device;
    UINT NodeOrdinal;
    UINT EngineAffinity;
    UINT Flags;
} WDDM_HWCONTEXT;

typedef struct WDDM_HWQUEUE {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE HwContext;
    D3DKMT_HANDLE Device;
    UINT Flags;
    WDDM_SYNC *ProgressFence;
} WDDM_HWQUEUE;

typedef struct WDDM_DOORBELL {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE HwQueue;
    UINT Flags;
    PVOID CpuVa;
    PVOID SecondaryCpuVa;
    PVOID StatusCpuVa;
    PVOID LastQueuedCpuVa;
    BOOLEAN Connected;
} WDDM_DOORBELL;

typedef struct WDDM_OVERLAY {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE Device;
    D3DKMT_HANDLE Allocation;
    UINT VidPnSourceId;
    RECT DstRect;
    RECT SrcRect;
    UINT Flags;
    BOOLEAN Enabled;
} WDDM_OVERLAY;

typedef struct WDDM_OUTPUT_DUPL {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Adapter;
    UINT VidPnSourceId;
    D3DKMT_HANDLE KeyedMutexes[4];
    UINT KeyedMutexCount;
    BOOLEAN FrameAcquired;
    ULONG64 LastPresentTime;
    ULONG64 LastMouseTime;
    UINT AccumulatedFrames;
} WDDM_OUTPUT_DUPL;

typedef struct WDDM_PROTECTED_SESSION {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE Device;
    D3DKMT_HANDLE SharedHandle;
    UINT Status;
    PVOID RuntimeData;
    UINT RuntimeSize;
    PVOID DriverData;
    UINT DriverSize;
} WDDM_PROTECTED_SESSION;

typedef struct WDDM_TRACKED_WORKLOAD {
    LIST_ENTRY Link;
    D3DKMT_HANDLE Handle;
    D3DKMT_HANDLE Device;
    UINT MaxInstances;
    UINT NextIndex;
    ULONG64 CompletedCount;
    ULONG64 TotalDurationUs;
    ULONG64 MinDurationUs;
    ULONG64 MaxDurationUs;
} WDDM_TRACKED_WORKLOAD;

typedef struct WDDM_DEBUG_BLOB {
    LIST_ENTRY Link;
    UINT TargetPid;
    PVOID MappedVa;
    SIZE_T Size;
} WDDM_DEBUG_BLOB;

enum {
  WDDM_HT_DEV = 1,
  WDDM_HT_CTX = 2,
  WDDM_HT_PQ = 3,
  WDDM_HT_RES = 4,
  WDDM_HT_ALLOC = 5,
  WDDM_HT_SYNC = 6,
  WDDM_HT_KM = 7,
  WDDM_HT_HWCTX = 8,
  WDDM_HT_HWQ = 9,
  WDDM_HT_DB = 10,
  WDDM_HT_OVL = 11,
  WDDM_HT_PSESS = 12,
  WDDM_HT_TW = 13,
};

typedef struct WDDM_HT_ENTRY {
  D3DKMT_HANDLE Handle;
  UCHAR Kind;
  PVOID Obj;
} WDDM_HT_ENTRY;

typedef struct WDDM_PROCESS {
    LIST_ENTRY Link;
    PEPROCESS Process;
    LIST_ENTRY Devices;
    LIST_ENTRY Contexts;
    LIST_ENTRY PagingQueues;
    LIST_ENTRY Resources;
    LIST_ENTRY Allocs;
    LIST_ENTRY Syncs;
    LIST_ENTRY KeyedMutexes;
    LIST_ENTRY HwContexts;
    LIST_ENTRY HwQueues;
    LIST_ENTRY Doorbells;
    LIST_ENTRY Overlays;
    LIST_ENTRY OutputDupls;
    LIST_ENTRY ProtectedSessions;
    LIST_ENTRY TrackedWorkloads;
    LIST_ENTRY DebugBlobs;
    UINT NextDevId;
    UINT NextCtxId;
    UINT NextPqId;
    UINT NextResId;
    UINT NextAllocId;
    UINT NextSyncId;
    UINT NextKmId;
    UINT NextHwCtxId;
    UINT NextHwQId;
    UINT NextDbId;
    UINT NextOvlId;
    UINT NextPsessId;
    UINT NextTwId;
    ULONG64 NextGpuVa;
    UINT BudgetTargetFg;
    UINT BudgetTargetBg;
    UINT YieldPctFg;
    UINT YieldPctBg;
    BOOLEAN DebugBlobEnabled;
    BOOLEAN VailConnected;
    LUID VailSessionLuid;
    BOOLEAN HasExclusiveEngine;
    D3DKMT_HANDLE ExclusiveEngineAdapter;
    UINT ExclusiveEngineNode;
    WDDM_HT_ENTRY *HtEntries;
    ULONG HtCap;
    ULONG HtCount;
    BOOLEAN HtFallback;
    BOOLEAN FseBlockActive;
    LUID FseBlockLuid;
    UINT FseBlockSource;
} WDDM_PROCESS;

/* Global shared resource/sync registry (supports legacy GlobalShare & NT handles). */
typedef struct WDDM_SHARED_ALLOC_DATA {
    PVOID PrivData;
    UINT PrivSize;
    SIZE_T BackingSize;
    UINT Width;
    UINT Height;
    UINT Pitch;
    UINT Format;
} WDDM_SHARED_ALLOC_DATA;

typedef struct WDDM_SHARED_OBJ {
    LIST_ENTRY Link;
    D3DKMT_HANDLE GlobalHandle;
    PVOID NtObject; /* referenced PKEVENT when shared via NtGdiDdDDIShareObjects */
    PWSTR Name;
    BOOLEAN IsSync;
    BOOLEAN IsKeyedMutex;
    BOOLEAN IsProtectedSession;
    BOOLEAN IsNativeFence;
    LUID AdapterLuid;
    PEPROCESS OwnerProcess;
    WDDM_ALLOC *OwnerAlloc;
    /* Resource payload */
    PVOID RuntimeData;
    UINT RuntimeSize;
    PVOID ResPrivData;
    UINT ResPrivSize;
    UINT NumAllocations;
    WDDM_SHARED_ALLOC_DATA *Allocs;
    /* Sync / KeyedMutex / ProtectedSession payload */
    UINT SyncType;
    ULONG64 FenceValue;
    ULONG64 KeyedMutexValue;
    UINT ProtectedStatus;
} WDDM_SHARED_OBJ;

typedef struct WDDM_SWAPCHAIN_SURF {
    HANDLE NtSurface;
    ULONG64 PhysicalAddress;
    UINT Attributes;
    BOOLEAN InUse;
} WDDM_SWAPCHAIN_SURF;

typedef struct WDDM_SWAPCHAIN {
    LIST_ENTRY Link;
    PVOID NtObject;
    LUID AdapterLuid;
    UINT Flags;
    BOOLEAN Abandoned;
    UINT SurfaceCount;
    UINT SurfaceCap;
    WDDM_SWAPCHAIN_SURF *Surfaces;
    UINT NextAcquireIdx;
    ULONG64 PresentId;
    PVOID MetaData;
    UINT MetaDataSize;
    PVOID GlobalMetaData;
    UINT GlobalMetaDataSize;
} WDDM_SWAPCHAIN;

typedef struct WDDM_BUNDLE {
    LIST_ENTRY Link;
    PVOID NtObject;
    PWSTR Name;
    UINT Count;
    PVOID *Objects;
} WDDM_BUNDLE;

typedef struct WDDM_DISPMGR {
    LIST_ENTRY Link;
    PVOID NtObject;
    UINT Flags;
    UINT SourceOwnerPid;
    BOOLEAN TargetAcquired;
} WDDM_DISPMGR;

static LIST_ENTRY g_wddm_procs = {&g_wddm_procs, &g_wddm_procs};
static WDDM_PROCESS *g_wddm_proc_mru;
static LIST_ENTRY g_wddm_shared = {&g_wddm_shared, &g_wddm_shared};
static LIST_ENTRY g_wddm_swapchains = {&g_wddm_swapchains, &g_wddm_swapchains};
static LIST_ENTRY g_wddm_bundles = {&g_wddm_bundles, &g_wddm_bundles};
static LIST_ENTRY g_wddm_dispmgrs = {&g_wddm_dispmgrs, &g_wddm_dispmgrs};
static UINT g_wddm_next_share_id = 1;

static PVOID wddm_alloc(SIZE_T size)
{
    PVOID p = ExAllocatePool2(POOL_FLAG_NON_PAGED, size ? size : 1, WDDM_TAG);
    if (p)
        memset(p, 0, size ? size : 1);
    return p;
}

static void wddm_free(PVOID p)
{
    if (p)
        ExFreePool(p);
}

static PVOID wddm_alloc_user(SIZE_T size)
{
    PVOID base = nullptr;
    SIZE_T bytes = (size + 0xFFFull) & ~0xFFFull;
    if (!bytes)
        bytes = 0x1000;
    if (!NT_SUCCESS(ZwAllocateVirtualMemory(NtCurrentProcess(), &base, 0, &bytes, MEM_RESERVE | MEM_COMMIT,
                                            PAGE_READWRITE)))
        return nullptr;
    return base;
}

static void wddm_free_user(PVOID base)
{
    if (!base)
        return;
    SIZE_T zero = 0;
    ZwFreeVirtualMemory(NtCurrentProcess(), &base, &zero, MEM_RELEASE);
}

static inline ULONG wddm_ht_hash(D3DKMT_HANDLE h, UCHAR kind, ULONG mask)
{
  ULONG v = (h ^ ((ULONG)kind * 0x9E3779B1u)) * 0x85EBCA6Bu;
  return (v ^ (v >> 16)) & mask;
}

static BOOLEAN wddm_ht_grow(WDDM_PROCESS *wp)
{
  ULONG new_cap = wp->HtCap ? (wp->HtCap * 2u) : 128u;
  WDDM_HT_ENTRY *arr = wddm_alloc((SIZE_T)new_cap * sizeof(WDDM_HT_ENTRY));
  if (!arr) {
    wp->HtFallback = TRUE;
    return FALSE;
  }

  ULONG mask = new_cap - 1u;
  for (ULONG i = 0; i < wp->HtCap; i++) {
    if (!wp->HtEntries[i].Obj) {
      continue;
    }
    ULONG idx = wddm_ht_hash(wp->HtEntries[i].Handle, wp->HtEntries[i].Kind,
                             mask);
    while (arr[idx].Obj) {
      idx = (idx + 1u) & mask;
    }
    arr[idx] = wp->HtEntries[i];
  }

  wddm_free(wp->HtEntries);
  wp->HtEntries = arr;
  wp->HtCap = new_cap;
  return TRUE;
}

static void wddm_ht_put(WDDM_PROCESS *wp, D3DKMT_HANDLE h, UCHAR kind,
                        PVOID obj)
{
  if (!wp || !h || !obj) {
    return;
  }

  if (!wp->HtCap || (wp->HtCount + 1u) * 10u >= wp->HtCap * 6u) {
    if (!wddm_ht_grow(wp)) {
      return;
    }
  }

  ULONG mask = wp->HtCap - 1u;
  ULONG idx = wddm_ht_hash(h, kind, mask);
  while (wp->HtEntries[idx].Obj) {
    if (wp->HtEntries[idx].Handle == h && wp->HtEntries[idx].Kind == kind) {
      wp->HtEntries[idx].Obj = obj;
      return;
    }
    idx = (idx + 1u) & mask;
  }

  wp->HtEntries[idx].Handle = h;
  wp->HtEntries[idx].Kind = kind;
  wp->HtEntries[idx].Obj = obj;
  wp->HtCount++;
}

static void wddm_ht_del(WDDM_PROCESS *wp, D3DKMT_HANDLE h, UCHAR kind)
{
  if (!wp || !wp->HtEntries || !wp->HtCap || !h) {
    return;
  }

  ULONG mask = wp->HtCap - 1u;
  ULONG idx = wddm_ht_hash(h, kind, mask);
  while (wp->HtEntries[idx].Obj) {
    if (wp->HtEntries[idx].Handle == h && wp->HtEntries[idx].Kind == kind) {
      ULONG hole = idx;
      ULONG cur = (hole + 1u) & mask;
      while (wp->HtEntries[cur].Obj) {
        ULONG home = wddm_ht_hash(wp->HtEntries[cur].Handle,
                                  wp->HtEntries[cur].Kind, mask);
        if (((cur - home) & mask) >= ((cur - hole) & mask)) {
          wp->HtEntries[hole] = wp->HtEntries[cur];
          hole = cur;
        }
        cur = (cur + 1u) & mask;
      }
      wp->HtEntries[hole].Obj = nullptr;
      wp->HtEntries[hole].Handle = 0;
      wp->HtEntries[hole].Kind = 0;
      wp->HtCount--;
      return;
    }
    idx = (idx + 1u) & mask;
  }
}

static PVOID wddm_ht_get(WDDM_PROCESS *wp, D3DKMT_HANDLE h, UCHAR kind)
{
  if (!wp || !wp->HtEntries || !wp->HtCap || !h) {
    return nullptr;
  }

  ULONG mask = wp->HtCap - 1u;
  ULONG idx = wddm_ht_hash(h, kind, mask);
  while (wp->HtEntries[idx].Obj) {
    if (wp->HtEntries[idx].Handle == h && wp->HtEntries[idx].Kind == kind) {
      return wp->HtEntries[idx].Obj;
    }
    idx = (idx + 1u) & mask;
  }

  return nullptr;
}

static WDDM_PROCESS *wddm_proc(BOOLEAN create)
{
  PEPROCESS cur = PsGetCurrentProcess();
  if (g_wddm_proc_mru && g_wddm_proc_mru->Process == cur) {
    return g_wddm_proc_mru;
  }

  for (LIST_ENTRY *e = g_wddm_procs.Flink; e != &g_wddm_procs; e = e->Flink) {
    WDDM_PROCESS *wp = CONTAINING_RECORD(e, WDDM_PROCESS, Link);
    if (wp->Process == cur) {
      g_wddm_proc_mru = wp;
      return wp;
    }
  }
  if (!create) {
    return nullptr;
  }

  WDDM_PROCESS *wp = wddm_alloc(sizeof(*wp));
  if (!wp) {
    return nullptr;
  }
  wp->Process = cur;
  InitializeListHead(&wp->Devices);
  InitializeListHead(&wp->Contexts);
  InitializeListHead(&wp->PagingQueues);
  InitializeListHead(&wp->Resources);
  InitializeListHead(&wp->Allocs);
  InitializeListHead(&wp->Syncs);
  InitializeListHead(&wp->KeyedMutexes);
  InitializeListHead(&wp->HwContexts);
  InitializeListHead(&wp->HwQueues);
  InitializeListHead(&wp->Doorbells);
  InitializeListHead(&wp->Overlays);
  InitializeListHead(&wp->OutputDupls);
  InitializeListHead(&wp->ProtectedSessions);
  InitializeListHead(&wp->TrackedWorkloads);
  InitializeListHead(&wp->DebugBlobs);
  wp->NextDevId = 1;
  wp->NextCtxId = 1;
  wp->NextPqId = 1;
  wp->NextResId = 1;
  wp->NextAllocId = 1;
  wp->NextSyncId = 1;
  wp->NextKmId = 1;
  wp->NextHwCtxId = 1;
  wp->NextHwQId = 1;
  wp->NextDbId = 1;
  wp->NextOvlId = 1;
  wp->NextPsessId = 1;
  wp->NextTwId = 1;
  wp->NextGpuVa = 0x0000010000000000ull;
  wp->BudgetTargetFg = 100;
  wp->BudgetTargetBg = 100;
  wp->YieldPctFg = 0;
  wp->YieldPctBg = 0;
  InsertTailList(&g_wddm_procs, &wp->Link);
  g_wddm_proc_mru = wp;
  return wp;
}

static WDDM_DEVICE *find_device(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_DEV);
  if (obj || !wp->HtFallback) {
    return (WDDM_DEVICE *)obj;
  }
  for (LIST_ENTRY *e = wp->Devices.Flink; e != &wp->Devices; e = e->Flink) {
    WDDM_DEVICE *d = CONTAINING_RECORD(e, WDDM_DEVICE, Link);
    if (d->Handle == h) {
      return d;
    }
  }
  return nullptr;
}

static WDDM_CONTEXT *find_context(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_CTX);
  if (obj || !wp->HtFallback) {
    return (WDDM_CONTEXT *)obj;
  }
  for (LIST_ENTRY *e = wp->Contexts.Flink; e != &wp->Contexts; e = e->Flink) {
    WDDM_CONTEXT *c = CONTAINING_RECORD(e, WDDM_CONTEXT, Link);
    if (c->Handle == h) {
      return c;
    }
  }
  return nullptr;
}

static WDDM_PAGING_QUEUE *find_pq(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_PQ);
  if (obj || !wp->HtFallback) {
    return (WDDM_PAGING_QUEUE *)obj;
  }
  for (LIST_ENTRY *e = wp->PagingQueues.Flink; e != &wp->PagingQueues;
       e = e->Flink) {
    WDDM_PAGING_QUEUE *pq = CONTAINING_RECORD(e, WDDM_PAGING_QUEUE, Link);
    if (pq->Handle == h) {
      return pq;
    }
  }
  return nullptr;
}

static WDDM_RESOURCE *find_resource(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_RES);
  if (obj || !wp->HtFallback) {
    return (WDDM_RESOURCE *)obj;
  }
  for (LIST_ENTRY *e = wp->Resources.Flink; e != &wp->Resources; e = e->Flink) {
    WDDM_RESOURCE *r = CONTAINING_RECORD(e, WDDM_RESOURCE, Link);
    if (r->Handle == h) {
      return r;
    }
  }
  return nullptr;
}

static WDDM_ALLOC *find_alloc(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_ALLOC);
  if (obj || !wp->HtFallback) {
    return (WDDM_ALLOC *)obj;
  }
  for (LIST_ENTRY *e = wp->Allocs.Flink; e != &wp->Allocs; e = e->Flink) {
    WDDM_ALLOC *a = CONTAINING_RECORD(e, WDDM_ALLOC, Link);
    if (a->Handle == h) {
      return a;
    }
  }
  return nullptr;
}

static WDDM_SYNC *find_sync(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_SYNC);
  if (obj || !wp->HtFallback) {
    return (WDDM_SYNC *)obj;
  }
  for (LIST_ENTRY *e = wp->Syncs.Flink; e != &wp->Syncs; e = e->Flink) {
    WDDM_SYNC *s = CONTAINING_RECORD(e, WDDM_SYNC, Link);
    if (s->Handle == h) {
      return s;
    }
  }
  return nullptr;
}

static WDDM_KEYED_MUTEX *find_km(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_KM);
  if (obj || !wp->HtFallback) {
    return (WDDM_KEYED_MUTEX *)obj;
  }
  for (LIST_ENTRY *e = wp->KeyedMutexes.Flink; e != &wp->KeyedMutexes;
       e = e->Flink) {
    WDDM_KEYED_MUTEX *km = CONTAINING_RECORD(e, WDDM_KEYED_MUTEX, Link);
    if (km->Handle == h) {
      return km;
    }
  }
  return nullptr;
}

static WDDM_HWCONTEXT *find_hwctx(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_HWCTX);
  if (obj || !wp->HtFallback) {
    return (WDDM_HWCONTEXT *)obj;
  }
  for (LIST_ENTRY *e = wp->HwContexts.Flink; e != &wp->HwContexts;
       e = e->Flink) {
    WDDM_HWCONTEXT *hc = CONTAINING_RECORD(e, WDDM_HWCONTEXT, Link);
    if (hc->Handle == h) {
      return hc;
    }
  }
  return nullptr;
}

static WDDM_HWQUEUE *find_hwq(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_HWQ);
  if (obj || !wp->HtFallback) {
    return (WDDM_HWQUEUE *)obj;
  }
  for (LIST_ENTRY *e = wp->HwQueues.Flink; e != &wp->HwQueues; e = e->Flink) {
    WDDM_HWQUEUE *hq = CONTAINING_RECORD(e, WDDM_HWQUEUE, Link);
    if (hq->Handle == h) {
      return hq;
    }
  }
  return nullptr;
}

static WDDM_DOORBELL *find_doorbell(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_DB);
  if (obj || !wp->HtFallback) {
    return (WDDM_DOORBELL *)obj;
  }
  for (LIST_ENTRY *e = wp->Doorbells.Flink; e != &wp->Doorbells; e = e->Flink) {
    WDDM_DOORBELL *db = CONTAINING_RECORD(e, WDDM_DOORBELL, Link);
    if (db->Handle == h) {
      return db;
    }
  }
  return nullptr;
}

static WDDM_OVERLAY *find_overlay(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_OVL);
  if (obj || !wp->HtFallback) {
    return (WDDM_OVERLAY *)obj;
  }
  for (LIST_ENTRY *e = wp->Overlays.Flink; e != &wp->Overlays; e = e->Flink) {
    WDDM_OVERLAY *ov = CONTAINING_RECORD(e, WDDM_OVERLAY, Link);
    if (ov->Handle == h) {
      return ov;
    }
  }
  return nullptr;
}

static WDDM_OUTPUT_DUPL *find_output_dupl(
  WDDM_PROCESS *wp,
  D3DKMT_HANDLE adapter,
  UINT vidpn_source)
{
  for (LIST_ENTRY *e = wp->OutputDupls.Flink; e != &wp->OutputDupls;
       e = e->Flink) {
    WDDM_OUTPUT_DUPL *od = CONTAINING_RECORD(e, WDDM_OUTPUT_DUPL, Link);
    if (od->Adapter == adapter && od->VidPnSourceId == vidpn_source) {
      return od;
    }
  }
  return nullptr;
}

static WDDM_PROTECTED_SESSION *find_psess(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_PSESS);
  if (obj || !wp->HtFallback) {
    return (WDDM_PROTECTED_SESSION *)obj;
  }
  for (LIST_ENTRY *e = wp->ProtectedSessions.Flink;
       e != &wp->ProtectedSessions; e = e->Flink) {
    WDDM_PROTECTED_SESSION *ps =
        CONTAINING_RECORD(e, WDDM_PROTECTED_SESSION, Link);
    if (ps->Handle == h) {
      return ps;
    }
  }
  return nullptr;
}

static WDDM_TRACKED_WORKLOAD *find_tw(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
  PVOID obj = wddm_ht_get(wp, h, WDDM_HT_TW);
  if (obj || !wp->HtFallback) {
    return (WDDM_TRACKED_WORKLOAD *)obj;
  }
  for (LIST_ENTRY *e = wp->TrackedWorkloads.Flink;
       e != &wp->TrackedWorkloads; e = e->Flink) {
    WDDM_TRACKED_WORKLOAD *tw =
        CONTAINING_RECORD(e, WDDM_TRACKED_WORKLOAD, Link);
    if (tw->Handle == h) {
      return tw;
    }
  }
  return nullptr;
}

static WDDM_SWAPCHAIN *find_swapchain_by_nt(HANDLE nt_handle)
{
  PVOID obj = nullptr;
  if (!nt_handle ||
      !NT_SUCCESS(ObReferenceObjectByHandle(
        nt_handle, 0, nullptr, UserMode, &obj, nullptr)))
    return nullptr;
  WDDM_SWAPCHAIN *found = nullptr;
  for (LIST_ENTRY *e = g_wddm_swapchains.Flink; e != &g_wddm_swapchains;
       e = e->Flink) {
    WDDM_SWAPCHAIN *sc = CONTAINING_RECORD(e, WDDM_SWAPCHAIN, Link);
    if (sc->NtObject == obj) {
      found = sc;
      break;
    }
  }
  ObDereferenceObject(obj);
  return found;
}

static WDDM_BUNDLE *find_bundle_by_nt(HANDLE nt_handle)
{
  PVOID obj = nullptr;
  if (!nt_handle ||
      !NT_SUCCESS(ObReferenceObjectByHandle(
        nt_handle, 0, nullptr, UserMode, &obj, nullptr)))
    return nullptr;
  WDDM_BUNDLE *found = nullptr;
  for (LIST_ENTRY *e = g_wddm_bundles.Flink; e != &g_wddm_bundles;
       e = e->Flink) {
    WDDM_BUNDLE *b = CONTAINING_RECORD(e, WDDM_BUNDLE, Link);
    if (b->NtObject == obj) {
      found = b;
      break;
    }
  }
  ObDereferenceObject(obj);
  return found;
}

static WDDM_DISPMGR *find_dispmgr_by_nt(HANDLE nt_handle)
{
  PVOID obj = nullptr;
  if (!nt_handle ||
      !NT_SUCCESS(ObReferenceObjectByHandle(
        nt_handle, 0, nullptr, UserMode, &obj, nullptr)))
    return nullptr;
  WDDM_DISPMGR *found = nullptr;
  for (LIST_ENTRY *e = g_wddm_dispmgrs.Flink; e != &g_wddm_dispmgrs;
       e = e->Flink) {
    WDDM_DISPMGR *dm = CONTAINING_RECORD(e, WDDM_DISPMGR, Link);
    if (dm->NtObject == obj) {
      found = dm;
      break;
    }
  }
  ObDereferenceObject(obj);
  return found;
}

static PWSTR wddm_copy_user_oa_name(POBJECT_ATTRIBUTES user_oa)
{
  if (!user_oa)
    return nullptr;
  OBJECT_ATTRIBUTES oa = {};
  if (!NT_SUCCESS(MimeCopyFromUser(&oa, user_oa, sizeof(oa))) ||
      !oa.ObjectName)
    return nullptr;
  UNICODE_STRING us = {};
  if (!NT_SUCCESS(MimeCopyFromUser(&us, oa.ObjectName, sizeof(us))) ||
      !us.Buffer || !us.Length || us.Length > 1024)
    return nullptr;
  SIZE_T chars = us.Length / sizeof(WCHAR);
  PWSTR buf = wddm_alloc((chars + 1) * sizeof(WCHAR));
  if (!buf)
    return nullptr;
  if (!NT_SUCCESS(MimeCopyFromUser(buf, us.Buffer, chars * sizeof(WCHAR)))) {
    wddm_free(buf);
    return nullptr;
  }
  buf[chars] = 0;
  return buf;
}

static NTSTATUS wddm_create_nt_event_obj(
  ACCESS_MASK access,
  HANDLE *out_handle,
  PVOID *out_obj)
{
  OBJECT_ATTRIBUTES oa = {};
  InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
  HANDLE h = nullptr;
  NTSTATUS st = ZwCreateEvent(
    &h, access ? access : EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE);
  if (!NT_SUCCESS(st))
    return st;
  PVOID obj = nullptr;
  st = ObReferenceObjectByHandle(h, 0, nullptr, KernelMode, &obj, nullptr);
  if (!NT_SUCCESS(st)) {
    ZwClose(h);
    return st;
  }
  *out_handle = h;
  *out_obj = obj;
  return STATUS_SUCCESS;
}

static WDDM_SHARED_OBJ *find_shared_by_global(D3DKMT_HANDLE gh)
{
    for (LIST_ENTRY *e = g_wddm_shared.Flink; e != &g_wddm_shared; e = e->Flink) {
        WDDM_SHARED_OBJ *o = CONTAINING_RECORD(e, WDDM_SHARED_OBJ, Link);
        if (o->GlobalHandle == gh)
            return o;
    }
    return nullptr;
}

static WDDM_SHARED_OBJ *find_shared_by_nt(HANDLE nt_handle)
{
    PVOID obj = nullptr;
    if (!NT_SUCCESS(ObReferenceObjectByHandle(nt_handle, 0, nullptr, UserMode, &obj, nullptr)))
        return nullptr;
    WDDM_SHARED_OBJ *found = nullptr;
    for (LIST_ENTRY *e = g_wddm_shared.Flink; e != &g_wddm_shared; e = e->Flink) {
        WDDM_SHARED_OBJ *o = CONTAINING_RECORD(e, WDDM_SHARED_OBJ, Link);
        if (o->NtObject == obj) {
            found = o;
            break;
        }
    }
    ObDereferenceObject(obj);
    return found;
}

static ULONG64 alloc_gpu_va(WDDM_PROCESS *wp, ULONG64 requested_base, ULONG64 min_addr, ULONG64 max_addr, ULONG64 size)
{
    if (!size)
        size = 0x10000;
    ULONG64 aligned_size = (size + 0xFFFFull) & ~0xFFFFull;
    if (requested_base)
        return requested_base;
    ULONG64 base = wp->NextGpuVa;
    if (min_addr && base < min_addr)
        base = (min_addr + 0xFFFFull) & ~0xFFFFull;
    if (max_addr && base + aligned_size > max_addr)
        base = min_addr ? ((min_addr + 0xFFFFull) & ~0xFFFFull) : 0x10000000ull;
    wp->NextGpuVa = base + aligned_size;
    return base;
}

static void sync_advance_fence(WDDM_SYNC *s, ULONG64 value)
{
    if (!s)
        return;
    if (value > s->FenceValue)
        s->FenceValue = value;
    if (s->CpuVa)
        MimeCopyToUser(s->CpuVa, &s->FenceValue, sizeof(ULONG64));
    KeSetEvent(&s->Event, 0, FALSE);
}

static WDDM_SYNC *create_sync_internal(WDDM_PROCESS *wp, D3DKMT_HANDLE dev, UINT type, UINT flags,
                                       ULONG64 initial_fence, HANDLE cpu_event)
{
    WDDM_SYNC *s = wddm_alloc(sizeof(*s));
    if (!s)
        return nullptr;
    s->Handle = WDDM_H_SYNC_BASE + (wp->NextSyncId++) * WDDM_H_STEP;
    s->Device = dev;
    s->Type = type;
    s->Flags = flags;
    s->FenceValue = initial_fence;
    s->AsyncEvent = cpu_event;
    KeInitializeEvent(&s->Event, NotificationEvent, FALSE);
    if (type == WDDM_SYNC_MONITORED_FENCE ||
        type == WDDM_SYNC_PERIODIC_MONITORED_FENCE ||
        type == WDDM_SYNC_FENCE ||
        type == WDDM_SYNC_NATIVE_FENCE) {
        s->CpuVa = wddm_alloc_user(0x1000);
        if (!s->CpuVa) {
            wddm_free(s);
            return nullptr;
        }
        MimeCopyToUser(s->CpuVa, &s->FenceValue, sizeof(ULONG64));
        s->GpuVa = alloc_gpu_va(wp, 0, 0, 0, 0x10000);
        if (type == WDDM_SYNC_NATIVE_FENCE) {
            s->IsNativeFence = TRUE;
            s->MonitoredGpuVa = alloc_gpu_va(wp, 0, 0, 0, 0x10000);
        }
    }
    InsertTailList(&wp->Syncs, &s->Link);
    wddm_ht_put(wp, s->Handle, WDDM_HT_SYNC, s);
    return s;
}

/* Called from win32k process teardown (main.c). */
void WddmFreeProcess(W32PROCESS *p)
{
    if (!p || !p->Process)
        return;
    UserEnter();
    for (LIST_ENTRY *e = g_wddm_procs.Flink; e != &g_wddm_procs; e = e->Flink) {
        WDDM_PROCESS *wp = CONTAINING_RECORD(e, WDDM_PROCESS, Link);
        if (wp->Process != p->Process)
            continue;
        RemoveEntryList(&wp->Link);
        if (g_wddm_proc_mru == wp) {
            g_wddm_proc_mru = nullptr;
        }
        wddm_free(wp->HtEntries);
        wp->HtEntries = nullptr;
        wp->HtCap = 0;
        wp->HtCount = 0;
        while (!IsListEmpty(&wp->Devices)) {
            WDDM_DEVICE *d = CONTAINING_RECORD(RemoveHeadList(&wp->Devices), WDDM_DEVICE, Link);
            wddm_free(d);
        }
        while (!IsListEmpty(&wp->Contexts)) {
            WDDM_CONTEXT *c = CONTAINING_RECORD(RemoveHeadList(&wp->Contexts), WDDM_CONTEXT, Link);
            wddm_free(c);
        }
        while (!IsListEmpty(&wp->PagingQueues)) {
            WDDM_PAGING_QUEUE *pq = CONTAINING_RECORD(RemoveHeadList(&wp->PagingQueues), WDDM_PAGING_QUEUE, Link);
            wddm_free(pq);
        }
        while (!IsListEmpty(&wp->Resources)) {
            WDDM_RESOURCE *r = CONTAINING_RECORD(RemoveHeadList(&wp->Resources), WDDM_RESOURCE, Link);
            wddm_free(r->RuntimeData);
            wddm_free(r->ResPrivData);
            wddm_free(r);
        }
        while (!IsListEmpty(&wp->Allocs)) {
            WDDM_ALLOC *a = CONTAINING_RECORD(RemoveHeadList(&wp->Allocs), WDDM_ALLOC, Link);
            if (!IsListEmpty(&g_wddm_shared)) {
                for (LIST_ENTRY *se = g_wddm_shared.Flink;
                     se != &g_wddm_shared; se = se->Flink) {
                    WDDM_SHARED_OBJ *sh =
                        CONTAINING_RECORD(se, WDDM_SHARED_OBJ, Link);
                    if (sh->OwnerAlloc == a) {
                        sh->OwnerAlloc = nullptr;
                    }
                }
            }
            wddm_free(a->PrivData);
            wddm_free(a);
        }
        while (!IsListEmpty(&wp->Syncs)) {
            WDDM_SYNC *s = CONTAINING_RECORD(RemoveHeadList(&wp->Syncs), WDDM_SYNC, Link);
            wddm_free(s);
        }
        while (!IsListEmpty(&wp->KeyedMutexes)) {
            WDDM_KEYED_MUTEX *km = CONTAINING_RECORD(RemoveHeadList(&wp->KeyedMutexes), WDDM_KEYED_MUTEX, Link);
            wddm_free(km->RuntimeData);
            wddm_free(km);
        }
        while (!IsListEmpty(&wp->HwContexts)) {
          PLIST_ENTRY e = RemoveHeadList(&wp->HwContexts);
          WDDM_HWCONTEXT *hc = CONTAINING_RECORD(e, WDDM_HWCONTEXT, Link);
          wddm_free(hc);
        }
        while (!IsListEmpty(&wp->HwQueues)) {
          PLIST_ENTRY e = RemoveHeadList(&wp->HwQueues);
          WDDM_HWQUEUE *hq = CONTAINING_RECORD(e, WDDM_HWQUEUE, Link);
          wddm_free(hq);
        }
        while (!IsListEmpty(&wp->Doorbells)) {
          PLIST_ENTRY e = RemoveHeadList(&wp->Doorbells);
          WDDM_DOORBELL *db = CONTAINING_RECORD(e, WDDM_DOORBELL, Link);
          wddm_free(db);
        }
        while (!IsListEmpty(&wp->Overlays)) {
          PLIST_ENTRY e = RemoveHeadList(&wp->Overlays);
          WDDM_OVERLAY *ov = CONTAINING_RECORD(e, WDDM_OVERLAY, Link);
          wddm_free(ov);
        }
        while (!IsListEmpty(&wp->OutputDupls)) {
          PLIST_ENTRY e = RemoveHeadList(&wp->OutputDupls);
          WDDM_OUTPUT_DUPL *od = CONTAINING_RECORD(e, WDDM_OUTPUT_DUPL, Link);
          wddm_free(od);
        }
        while (!IsListEmpty(&wp->ProtectedSessions)) {
          PLIST_ENTRY e = RemoveHeadList(&wp->ProtectedSessions);
          WDDM_PROTECTED_SESSION *ps =
              CONTAINING_RECORD(e, WDDM_PROTECTED_SESSION, Link);
          wddm_free(ps->RuntimeData);
          wddm_free(ps->DriverData);
          wddm_free(ps);
        }
        while (!IsListEmpty(&wp->TrackedWorkloads)) {
          PLIST_ENTRY e = RemoveHeadList(&wp->TrackedWorkloads);
          WDDM_TRACKED_WORKLOAD *tw =
              CONTAINING_RECORD(e, WDDM_TRACKED_WORKLOAD, Link);
          wddm_free(tw);
        }
        while (!IsListEmpty(&wp->DebugBlobs)) {
          PLIST_ENTRY e = RemoveHeadList(&wp->DebugBlobs);
          WDDM_DEBUG_BLOB *bl = CONTAINING_RECORD(e, WDDM_DEBUG_BLOB, Link);
          wddm_free(bl);
        }
        wddm_free(wp);
        break;
    }
    UserLeave();
}

/* -------------------------------------------------------------------------
 * Device / Context / PagingQueue lifecycle
 * ------------------------------------------------------------------------- */

NTSTATUS NTAPI NtGdiDdDDICreateDevice(PVOID user)
{
    WDDM_CREATEDEVICE req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    LUID luid = {};
    ULONG type = 0;
    ULONG64 ded = 0;
    if (!KmtLookupAdapter(req.hAdapter, &luid, &type, &ded))
        return STATUS_INVALID_PARAMETER;

    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(TRUE);
    if (!wp) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    WDDM_DEVICE *d = wddm_alloc(sizeof(*d));
    if (!d) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    d->Handle = WDDM_H_DEV_BASE + (wp->NextDevId++) * WDDM_H_STEP;
    d->Adapter = req.hAdapter;
    d->AdapterLuid = luid;
    d->NextGpuVa = 0x0000010000000000ull;

    /* Allocate legacy command/allocation/patch buffers if not DisableGpuTimeout-only / always safe to provide. */
    d->CmdBuf = wddm_alloc_user(WDDM_CMD_BUF_SIZE);
    d->AllocList = wddm_alloc_user(WDDM_ALLOC_LIST_LEN * WDDM_ALLOC_LIST_ELEM_SIZE);
    d->PatchList = wddm_alloc_user(WDDM_PATCH_LIST_LEN * WDDM_PATCH_LIST_ELEM_SIZE);
    if (!d->CmdBuf || !d->AllocList || !d->PatchList) {
        wddm_free_user(d->CmdBuf);
        wddm_free_user(d->AllocList);
        wddm_free_user(d->PatchList);
        wddm_free(d);
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    InsertTailList(&wp->Devices, &d->Link);
    wddm_ht_put(wp, d->Handle, WDDM_HT_DEV, d);

    req.hDevice = d->Handle;
    req.pCommandBuffer = d->CmdBuf;
    req.CommandBufferSize = WDDM_CMD_BUF_SIZE;
    req.pAllocationList = d->AllocList;
    req.AllocationListSize = WDDM_ALLOC_LIST_LEN;
    req.pPatchLocationList = d->PatchList;
    req.PatchLocationListSize = WDDM_PATCH_LIST_LEN;
    UserLeave();

    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIDestroyDevice(PVOID user)
{
    WDDM_DESTROYDEVICE req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    if (!wp) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    WDDM_DEVICE *d = find_device(wp, req.hDevice);
    if (!d) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    RemoveEntryList(&d->Link);
    wddm_ht_del(wp, d->Handle, WDDM_HT_DEV);
    PVOID cmd = d->CmdBuf, al = d->AllocList, pl = d->PatchList;
    wddm_free(d);
    UserLeave();
    wddm_free_user(cmd);
    wddm_free_user(al);
    wddm_free_user(pl);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICreateContext(PVOID user)
{
    WDDM_CREATECONTEXT req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    if (!wp || !find_device(wp, req.hDevice)) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    WDDM_CONTEXT *c = wddm_alloc(sizeof(*c));
    if (!c) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    c->Handle = WDDM_H_CTX_BASE + (wp->NextCtxId++) * WDDM_H_STEP;
    c->Device = req.hDevice;
    c->CmdBuf = wddm_alloc_user(WDDM_CMD_BUF_SIZE);
    c->AllocList = wddm_alloc_user(WDDM_ALLOC_LIST_LEN * WDDM_ALLOC_LIST_ELEM_SIZE);
    c->PatchList = wddm_alloc_user(WDDM_PATCH_LIST_LEN * WDDM_PATCH_LIST_ELEM_SIZE);
    if (!c->CmdBuf || !c->AllocList || !c->PatchList) {
        wddm_free_user(c->CmdBuf);
        wddm_free_user(c->AllocList);
        wddm_free_user(c->PatchList);
        wddm_free(c);
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    InsertTailList(&wp->Contexts, &c->Link);
    wddm_ht_put(wp, c->Handle, WDDM_HT_CTX, c);

    req.hContext = c->Handle;
    req.pCommandBuffer = c->CmdBuf;
    req.CommandBufferSize = WDDM_CMD_BUF_SIZE;
    req.pAllocationList = c->AllocList;
    req.AllocationListSize = WDDM_ALLOC_LIST_LEN;
    req.pPatchLocationList = c->PatchList;
    req.PatchLocationListSize = WDDM_PATCH_LIST_LEN;
    req.CommandBuffer = alloc_gpu_va(wp, 0, 0, 0, WDDM_CMD_BUF_SIZE);
    UserLeave();

    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDICreateContextVirtual(PVOID user)
{
    WDDM_CREATECONTEXTVIRTUAL req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    if (!wp || !find_device(wp, req.hDevice)) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    WDDM_CONTEXT *c = wddm_alloc(sizeof(*c));
    if (!c) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    c->Handle = WDDM_H_CTX_BASE + (wp->NextCtxId++) * WDDM_H_STEP;
    c->Device = req.hDevice;
    InsertTailList(&wp->Contexts, &c->Link);
    wddm_ht_put(wp, c->Handle, WDDM_HT_CTX, c);
    req.hContext = c->Handle;
    UserLeave();

    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIDestroyContext(PVOID user)
{
    WDDM_DESTROYCONTEXT req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    if (!wp) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    WDDM_CONTEXT *c = find_context(wp, req.hContext);
    if (!c) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    RemoveEntryList(&c->Link);
    wddm_ht_del(wp, c->Handle, WDDM_HT_CTX);
    PVOID cmd = c->CmdBuf, al = c->AllocList, pl = c->PatchList;
    wddm_free(c);
    UserLeave();
    wddm_free_user(cmd);
    wddm_free_user(al);
    wddm_free_user(pl);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICreatePagingQueue(PVOID user)
{
    WDDM_CREATEPAGINGQUEUE req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    if (!wp || !find_device(wp, req.hDevice)) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    WDDM_SYNC *s = create_sync_internal(wp, req.hDevice, WDDM_SYNC_MONITORED_FENCE, 0, 0, nullptr);
    if (!s) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    WDDM_PAGING_QUEUE *pq = wddm_alloc(sizeof(*pq));
    if (!pq) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    pq->Handle = WDDM_H_PQ_BASE + (wp->NextPqId++) * WDDM_H_STEP;
    pq->Device = req.hDevice;
    pq->SyncHandle = s->Handle;
    pq->Sync = s;
    InsertTailList(&wp->PagingQueues, &pq->Link);
    wddm_ht_put(wp, pq->Handle, WDDM_HT_PQ, pq);

    req.hPagingQueue = pq->Handle;
    req.hSyncObject = s->Handle;
    req.FenceValueCPUVirtualAddress = s->CpuVa;
    UserLeave();

    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIDestroyPagingQueue(PVOID user)
{
    WDDM_DESTROYPAGINGQUEUE req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    if (!wp) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    WDDM_PAGING_QUEUE *pq = find_pq(wp, req.hPagingQueue);
    if (!pq) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    RemoveEntryList(&pq->Link);
    wddm_ht_del(wp, pq->Handle, WDDM_HT_PQ);
    wddm_free(pq);
    UserLeave();
    return STATUS_SUCCESS;
}

/* -------------------------------------------------------------------------
 * Allocations, Resources, Lock / Unlock, GPU Virtual Addressing, Residency
 * ------------------------------------------------------------------------- */

static SIZE_T estimate_alloc_size(const WDDM_CREATEALLOCATION *req, const WDDM_ALLOCATIONINFO2 *info, UINT *w, UINT *h,
                                  UINT *pitch, UINT *fmt)
{
    *w = 0;
    *h = 0;
    *pitch = 0;
    *fmt = 0;
    if ((req->Flags & WDDM_CA_STANDARD_ALLOCATION) && req->pStandardAllocation) {
        WDDM_CREATESTANDARDALLOCATION sa = {};
        if (NT_SUCCESS(MimeCopyFromUser(&sa, req->pStandardAllocation, sizeof(sa)))) {
            if (sa.Type == 5 && sa.ExistingHeapData.Size) /* EXISTINGHEAP */
                return (SIZE_T)sa.ExistingHeapData.Size;
            if (sa.Type == 1 || sa.Type == 2) { /* SHAREDPRIMARYSURFACE / SHADOWSURFACE */
                *w = sa.SharedPrimary.Width;
                *h = sa.SharedPrimary.Height;
                *fmt = sa.SharedPrimary.Format;
                *pitch = (*w) * 4u;
                if (*w && *h)
                    return (SIZE_T)(*pitch) * (*h);
            }
            if (sa.Type == 3 || sa.Type == 4) { /* STAGINGSURFACE / GDISURFACE */
                *w = sa.Surface.Width;
                *h = sa.Surface.Height;
                *fmt = sa.Surface.Format;
                *pitch = sa.Surface.Pitch ? sa.Surface.Pitch : (*w) * 4u;
                if (*pitch && *h)
                    return (SIZE_T)(*pitch) * (*h);
            }
        }
    }
    /* BasicRender / d3d10warp _WARPALLOCATIONINFO (96 bytes): [1]=Width, [2]=Height, [4]=DXGI_FORMAT, [5]=Pitch, [6]=Size. */
    if (info && info->pPrivateDriverData && info->PrivateDriverDataSize == 96) {
        UINT warp[24];
        if (NT_SUCCESS(MimeCopyFromUser(warp, info->pPrivateDriverData, sizeof(warp))) && warp[6]) {
            *w = warp[1];
            *h = warp[2];
            *fmt = warp[4];
            *pitch = warp[5];
            return (SIZE_T)warp[6];
        }
    }
    return 64u * 1024u;
}

NTSTATUS NTAPI NtGdiDdDDICreateAllocation(PVOID user)
{
    WDDM_CREATEALLOCATION req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    if (req.NumAllocations > 65536)
        return STATUS_INVALID_PARAMETER;

    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_DEVICE *dev = wp ? find_device(wp, req.hDevice) : nullptr;
    if (!dev) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }

    WDDM_RESOURCE *res = nullptr;
    WDDM_SHARED_OBJ *shared = nullptr;
    if (req.Flags & WDDM_CA_CREATE_RESOURCE) {
        res = wddm_alloc(sizeof(*res));
        if (!res) {
            UserLeave();
            return STATUS_NO_MEMORY;
        }
        res->Handle = WDDM_H_RES_BASE + (wp->NextResId++) * WDDM_H_STEP;
        res->Device = req.hDevice;
        res->NumAllocations = req.NumAllocations;
        if (req.pPrivateRuntimeData && req.PrivateRuntimeDataSize && req.PrivateRuntimeDataSize <= 1024 * 1024) {
            res->RuntimeData = wddm_alloc(req.PrivateRuntimeDataSize);
            if (res->RuntimeData &&
                NT_SUCCESS(MimeCopyFromUser(res->RuntimeData, req.pPrivateRuntimeData, req.PrivateRuntimeDataSize)))
                res->RuntimeSize = req.PrivateRuntimeDataSize;
        }
        if (!(req.Flags & WDDM_CA_STANDARD_ALLOCATION) && req.pPrivateDriverData && req.PrivateDriverDataSize &&
            req.PrivateDriverDataSize <= 1024 * 1024) {
            res->ResPrivData = wddm_alloc(req.PrivateDriverDataSize);
            if (res->ResPrivData &&
                NT_SUCCESS(MimeCopyFromUser(res->ResPrivData, req.pPrivateDriverData, req.PrivateDriverDataSize)))
                res->ResPrivSize = req.PrivateDriverDataSize;
        }
        if (req.Flags & WDDM_CA_CREATE_SHARED) {
            shared = wddm_alloc(sizeof(*shared));
            if (shared) {
                shared->GlobalHandle = WDDM_H_SHARE_BASE + (g_wddm_next_share_id++) * WDDM_H_STEP;
                shared->AdapterLuid = dev->AdapterLuid;
                shared->NumAllocations = req.NumAllocations;
                if (res->RuntimeData && res->RuntimeSize) {
                    shared->RuntimeData = wddm_alloc(res->RuntimeSize);
                    if (shared->RuntimeData) {
                        memcpy(shared->RuntimeData, res->RuntimeData, res->RuntimeSize);
                        shared->RuntimeSize = res->RuntimeSize;
                    }
                }
                if (res->ResPrivData && res->ResPrivSize) {
                    shared->ResPrivData = wddm_alloc(res->ResPrivSize);
                    if (shared->ResPrivData) {
                        memcpy(shared->ResPrivData, res->ResPrivData, res->ResPrivSize);
                        shared->ResPrivSize = res->ResPrivSize;
                    }
                }
                if (req.NumAllocations)
                    shared->Allocs = wddm_alloc(sizeof(WDDM_SHARED_ALLOC_DATA) * req.NumAllocations);
                InsertTailList(&g_wddm_shared, &shared->Link);
                res->GlobalShare = shared->GlobalHandle;
                /* NT-security shared resources leave hGlobalShare == 0 until NtGdiDdDDIShareObjects. */
                req.hGlobalShare = (req.Flags & WDDM_CA_NT_SECURITY_SHARING) ? 0 : shared->GlobalHandle;
            }
        }
        InsertTailList(&wp->Resources, &res->Link);
        wddm_ht_put(wp, res->Handle, WDDM_HT_RES, res);
        req.hResource = res->Handle;
    }

    for (UINT i = 0; i < req.NumAllocations; i++) {
        WDDM_ALLOCATIONINFO2 info;
        if (!req.pAllocationInfo2 ||
            !NT_SUCCESS(MimeCopyFromUser(&info, req.pAllocationInfo2 + i, sizeof(info)))) {
            UserLeave();
            return STATUS_ACCESS_VIOLATION;
        }
        WDDM_ALLOC *a = wddm_alloc(sizeof(*a));
        if (!a) {
            UserLeave();
            return STATUS_NO_MEMORY;
        }
        a->Handle = WDDM_H_ALLOC_BASE + (wp->NextAllocId++) * WDDM_H_STEP;
        a->Device = req.hDevice;
        a->Resource = req.hResource;
        a->Priority = info.Priority;
        a->Size = estimate_alloc_size(&req, &info, &a->Width, &a->Height, &a->Pitch, &a->Format);

        if ((req.Flags & WDDM_CA_EXISTING_SYSMEM) || (info.pSystemMem && !(req.Flags & WDDM_CA_EXISTING_SECTION))) {
            a->UserMem = (PVOID)info.pSystemMem;
            a->OwnedMem = FALSE;
        }
        if (info.pPrivateDriverData && info.PrivateDriverDataSize && info.PrivateDriverDataSize <= 1024 * 1024) {
            a->PrivData = wddm_alloc(info.PrivateDriverDataSize);
            if (a->PrivData &&
                NT_SUCCESS(MimeCopyFromUser(a->PrivData, info.pPrivateDriverData, info.PrivateDriverDataSize)))
                a->PrivSize = info.PrivateDriverDataSize;
        }
        a->GpuVa = alloc_gpu_va(wp, info.GpuVirtualAddress, 0, 0, a->Size);

        if (shared && shared->Allocs && i < shared->NumAllocations) {
            if (i == 0) {
                shared->OwnerProcess = PsGetCurrentProcess();
                shared->OwnerAlloc = a;
            }
            shared->Allocs[i].BackingSize = a->Size;
            shared->Allocs[i].Width = a->Width;
            shared->Allocs[i].Height = a->Height;
            shared->Allocs[i].Pitch = a->Pitch;
            shared->Allocs[i].Format = a->Format;
            if (a->PrivData && a->PrivSize) {
                shared->Allocs[i].PrivData = wddm_alloc(a->PrivSize);
                if (shared->Allocs[i].PrivData) {
                    memcpy(shared->Allocs[i].PrivData, a->PrivData, a->PrivSize);
                    shared->Allocs[i].PrivSize = a->PrivSize;
                }
            }
        }
        InsertTailList(&wp->Allocs, &a->Link);
        wddm_ht_put(wp, a->Handle, WDDM_HT_ALLOC, a);

        info.hAllocation = a->Handle;
        info.GpuVirtualAddress = a->GpuVa;
        if (!NT_SUCCESS(MimeCopyToUser(req.pAllocationInfo2 + i, &info, sizeof(info)))) {
            UserLeave();
            return STATUS_ACCESS_VIOLATION;
        }
    }
    UserLeave();

    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

static NTSTATUS destroy_allocations_common(D3DKMT_HANDLE hDevice, D3DKMT_HANDLE hResource,
                                           const D3DKMT_HANDLE *user_list, UINT count)
{
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    if (!wp || !find_device(wp, hDevice)) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    if (hResource) {
        WDDM_RESOURCE *r = find_resource(wp, hResource);
        if (r) {
            RemoveEntryList(&r->Link);
            wddm_ht_del(wp, r->Handle, WDDM_HT_RES);
            wddm_free(r->RuntimeData);
            wddm_free(r->ResPrivData);
            wddm_free(r);
        }
        for (LIST_ENTRY *e = wp->Allocs.Flink; e != &wp->Allocs;) {
            LIST_ENTRY *next = e->Flink;
            WDDM_ALLOC *a = CONTAINING_RECORD(e, WDDM_ALLOC, Link);
            if (a->Resource == hResource) {
                RemoveEntryList(&a->Link);
                wddm_ht_del(wp, a->Handle, WDDM_HT_ALLOC);
                for (LIST_ENTRY *se = g_wddm_shared.Flink; se != &g_wddm_shared; se = se->Flink) {
                    WDDM_SHARED_OBJ *sh = CONTAINING_RECORD(se, WDDM_SHARED_OBJ, Link);
                    if (sh->OwnerAlloc == a)
                        sh->OwnerAlloc = nullptr;
                }
                if (a->OwnedMem && a->UserMem)
                    wddm_free_user(a->UserMem);
                wddm_free(a->PrivData);
                wddm_free(a);
            }
            e = next;
        }
    }
    for (UINT i = 0; i < count && user_list; i++) {
        D3DKMT_HANDLE ha = 0;
        if (!NT_SUCCESS(MimeCopyFromUser(&ha, user_list + i, sizeof(ha))))
            break;
        WDDM_ALLOC *a = find_alloc(wp, ha);
        if (a) {
            RemoveEntryList(&a->Link);
            wddm_ht_del(wp, a->Handle, WDDM_HT_ALLOC);
            for (LIST_ENTRY *se = g_wddm_shared.Flink; se != &g_wddm_shared; se = se->Flink) {
                WDDM_SHARED_OBJ *sh = CONTAINING_RECORD(se, WDDM_SHARED_OBJ, Link);
                if (sh->OwnerAlloc == a)
                    sh->OwnerAlloc = nullptr;
            }
            if (a->OwnedMem && a->UserMem)
                wddm_free_user(a->UserMem);
            wddm_free(a->PrivData);
            wddm_free(a);
        }
    }
    UserLeave();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIDestroyAllocation(PVOID user)
{
    WDDM_DESTROYALLOCATION req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    return destroy_allocations_common(req.hDevice, req.hResource, req.phAllocationList, req.AllocationCount);
}

NTSTATUS NTAPI NtGdiDdDDIDestroyAllocation2(PVOID user)
{
    WDDM_DESTROYALLOCATION2 req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    return destroy_allocations_common(req.hDevice, req.hResource, req.phAllocationList, req.AllocationCount);
}

static PVOID ensure_alloc_user_mem(WDDM_ALLOC *a)
{
    if (!a->UserMem) {
        SIZE_T sz = a->Size ? a->Size : 64u * 1024u;
        a->UserMem = wddm_alloc_user(sz);
        if (a->UserMem) {
            a->Size = sz;
            a->OwnedMem = TRUE;
        }
    }
    return a->UserMem;
}

NTSTATUS NTAPI NtGdiDdDDILock(PVOID user)
{
    WDDM_LOCK req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_ALLOC *a = wp ? find_alloc(wp, req.hAllocation) : nullptr;
    if (!a) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    PVOID ptr = ensure_alloc_user_mem(a);
    ULONG64 gpu_va = a->GpuVa;
    UserLeave();
    if (!ptr)
        return STATUS_NO_MEMORY;
    req.pData = ptr;
    req.GpuVirtualAddress = gpu_va;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDILock2(PVOID user)
{
    WDDM_LOCK2 req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_ALLOC *a = wp ? find_alloc(wp, req.hAllocation) : nullptr;
    if (!a) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    PVOID ptr = ensure_alloc_user_mem(a);
    UserLeave();
    if (!ptr)
        return STATUS_NO_MEMORY;
    req.pData = ptr;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIUnlock(PVOID user)
{
    WDDM_UNLOCK req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIUnlock2(PVOID user)
{
    WDDM_UNLOCK2 req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIMakeResident(PVOID user)
{
    WDDM_MAKERESIDENT req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_PAGING_QUEUE *pq = wp ? find_pq(wp, req.hPagingQueue) : nullptr;
    ULONG64 fence = 0;
    if (pq && pq->Sync) {
        fence = pq->Sync->FenceValue + 1;
        sync_advance_fence(pq->Sync, fence);
    }
    UserLeave();
    req.PagingFenceValue = fence;
    req.NumBytesToTrim = 0;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIEvict(PVOID user)
{
    WDDM_EVICT req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    req.NumBytesToTrim = 0;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIMapGpuVirtualAddress(PVOID user)
{
    WDDM_MAPGPUVA req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    if (!wp) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    WDDM_PAGING_QUEUE *pq = find_pq(wp, req.hPagingQueue);
    WDDM_ALLOC *a = find_alloc(wp, req.hAllocation);
    ULONG64 size = req.SizeInPages ? (req.SizeInPages << 12) : (a && a->Size ? a->Size : 0x10000ull);
    ULONG64 va = alloc_gpu_va(wp, req.BaseAddress, req.MinimumAddress, req.MaximumAddress, size);
    if (a)
        a->GpuVa = va;
    ULONG64 fence = 0;
    if (pq && pq->Sync) {
        fence = pq->Sync->FenceValue + 1;
        sync_advance_fence(pq->Sync, fence);
    }
    UserLeave();
    req.VirtualAddress = va;
    req.PagingFenceValue = fence;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIReserveGpuVirtualAddress(PVOID user)
{
    WDDM_RESERVEGPUVA req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(TRUE);
    if (!wp) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    WDDM_PAGING_QUEUE *pq = find_pq(wp, req.hPagingQueue);
    ULONG64 va = alloc_gpu_va(wp, req.BaseAddress, req.MinimumAddress, req.MaximumAddress, req.Size);
    ULONG64 fence = 0;
    if (pq && pq->Sync) {
        fence = pq->Sync->FenceValue + 1;
        sync_advance_fence(pq->Sync, fence);
    }
    UserLeave();
    req.VirtualAddress = va;
    req.PagingFenceValue = fence;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIFreeGpuVirtualAddress(PVOID user)
{
    WDDM_FREEGPUVA req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIUpdateGpuVirtualAddress(PVOID user)
{
    WDDM_UPDATEGPUVA req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_SYNC *s = wp ? find_sync(wp, req.hFenceObject) : nullptr;
    if (s)
        sync_advance_fence(s, req.FenceValue);
    UserLeave();
    return STATUS_SUCCESS;
}

/* -------------------------------------------------------------------------
 * Synchronization Objects & Monitored Fences
 * ------------------------------------------------------------------------- */

NTSTATUS NTAPI NtGdiDdDDICreateSynchronizationObject(PVOID user)
{
    WDDM_CREATESYNCOBJECT2 req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_DEVICE *dev = wp ? find_device(wp, req.hDevice) : nullptr;
    if (!dev) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    ULONG64 init = 0;
    HANDLE cpu_ev = nullptr;
    if (req.Info.Type == WDDM_SYNC_MONITORED_FENCE)
        init = req.Info.MonitoredFence.InitialFenceValue;
    else if (req.Info.Type == WDDM_SYNC_FENCE)
        init = req.Info.Fence.FenceValue;
    else if (req.Info.Type == WDDM_SYNC_CPU_NOTIFICATION)
        cpu_ev = req.Info.CPUNotification.Event;

    WDDM_SYNC *s = create_sync_internal(wp, req.hDevice, req.Info.Type, req.Info.Flags, init, cpu_ev);
    if (!s) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    req.hSyncObject = s->Handle;
    if (req.Info.Type == WDDM_SYNC_MONITORED_FENCE) {
        req.Info.MonitoredFence.FenceValueCPUVirtualAddress = s->CpuVa;
        req.Info.MonitoredFence.FenceValueGPUVirtualAddress = s->GpuVa;
    } else if (req.Info.Type == WDDM_SYNC_PERIODIC_MONITORED_FENCE) {
        req.Info.PeriodicMonitoredFence.FenceValueCPUVirtualAddress = s->CpuVa;
        req.Info.PeriodicMonitoredFence.FenceValueGPUVirtualAddress = s->GpuVa;
    }
    /* Shared flag (bit 0) -> create global share entry unless NT security sharing (bit 1). */
    if (req.Info.Flags & 0x1u) {
        WDDM_SHARED_OBJ *sh = wddm_alloc(sizeof(*sh));
        if (sh) {
            sh->GlobalHandle = WDDM_H_SHARE_BASE +
      (g_wddm_next_share_id++) * WDDM_H_STEP;
            sh->IsSync = TRUE;
            sh->AdapterLuid = dev->AdapterLuid;
            sh->SyncType = s->Type;
            sh->FenceValue = s->FenceValue;
            InsertTailList(&g_wddm_shared, &sh->Link);
            s->SharedHandle = sh->GlobalHandle;
            if (!(req.Info.Flags & 0x2u))
                req.Info.SharedHandle = sh->GlobalHandle;
        }
    }
    UserLeave();

    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIDestroySynchronizationObject(PVOID user)
{
    WDDM_DESTROYSYNCOBJECT req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    if (!wp) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    WDDM_SYNC *s = find_sync(wp, req.hSyncObject);
    if (!s) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    RemoveEntryList(&s->Link);
    wddm_ht_del(wp, s->Handle, WDDM_HT_SYNC);
    PVOID va = s->CpuVa;
    wddm_free(s);
    UserLeave();
    wddm_free_user(va);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISignalSynchronizationObjectFromCpu(PVOID user)
{
    WDDM_SIGNALSYNC_CPU req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    for (UINT i = 0; wp && i < req.ObjectCount; i++) {
        D3DKMT_HANDLE h = 0;
        ULONG64 val = 0;
        if (!NT_SUCCESS(MimeCopyFromUser(&h, req.ObjectHandleArray + i, sizeof(h))) ||
            !NT_SUCCESS(MimeCopyFromUser(&val, req.FenceValueArray + i, sizeof(val))))
            break;
        WDDM_SYNC *s = find_sync(wp, h);
        if (s)
            sync_advance_fence(s, val);
    }
    UserLeave();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIWaitForSynchronizationObjectFromCpu(PVOID user)
{
    WDDM_WAITSYNC_CPU req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    /* All submitted work executes synchronously in our WDDM model, so advance/signal async event if given. */
    if (req.hAsyncEvent) {
        PVOID ev = nullptr;
        if (NT_SUCCESS(ObReferenceObjectByHandle(req.hAsyncEvent, 0, nullptr, UserMode, &ev, nullptr))) {
            KeSetEvent((PKEVENT)ev, 0, FALSE);
            ObDereferenceObject(ev);
        }
    }
    return STATUS_SUCCESS;
}

static void wddm_signal_user_event(HANDLE h);

NTSTATUS NTAPI NtGdiDdDDISignalSynchronizationObjectFromGpu(PVOID user)
{
    WDDM_SIGNALSYNC_GPU req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    HANDLE events[64];
    UINT n_events = 0;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    for (UINT i = 0; wp && i < req.ObjectCount; i++) {
        D3DKMT_HANDLE h = 0;
        ULONG64 val = 0;
        if (!NT_SUCCESS(MimeCopyFromUser(&h, req.ObjectHandleArray + i, sizeof(h))))
            break;
        WDDM_SYNC *s = find_sync(wp, h);
        if (!s)
            continue;
        if (s->Type == WDDM_SYNC_CPU_NOTIFICATION) {
            if (s->AsyncEvent && n_events < 64)
                events[n_events++] = s->AsyncEvent;
        } else {
            if (req.MonitoredFenceValueArray)
                MimeCopyFromUser(&val, req.MonitoredFenceValueArray + i, sizeof(val));
            sync_advance_fence(s, val);
        }
    }
    UserLeave();
    for (UINT i = 0; i < n_events; i++)
        wddm_signal_user_event(events[i]);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISignalSynchronizationObjectFromGpu2(PVOID user)
{
    WDDM_SIGNALSYNC_GPU2 req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    if (req.Flags & 0x2u) { /* EnqueueCpuEvent */
        wddm_signal_user_event(req.CpuEventHandle);
        return STATUS_SUCCESS;
    }
    HANDLE events[64];
    UINT n_events = 0;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    for (UINT i = 0; wp && i < req.ObjectCount; i++) {
        D3DKMT_HANDLE h = 0;
        if (!NT_SUCCESS(MimeCopyFromUser(&h, req.ObjectHandleArray + i, sizeof(h))))
            break;
        WDDM_SYNC *s = find_sync(wp, h);
        if (!s)
            continue;
        if (s->Type == WDDM_SYNC_CPU_NOTIFICATION) {
            if (s->AsyncEvent && n_events < 64)
                events[n_events++] = s->AsyncEvent;
        } else if (s->Type == WDDM_SYNC_MONITORED_FENCE || s->Type == WDDM_SYNC_PERIODIC_MONITORED_FENCE) {
            ULONG64 val = 0;
            if (req.MonitoredFenceValueArray)
                MimeCopyFromUser(&val, req.MonitoredFenceValueArray + i, sizeof(val));
            sync_advance_fence(s, val);
        } else {
            sync_advance_fence(s, req.FenceValue);
        }
    }
    UserLeave();
    for (UINT i = 0; i < n_events; i++)
        wddm_signal_user_event(events[i]);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIWaitForSynchronizationObjectFromGpu(PVOID user)
{
    WDDM_WAITSYNC_GPU req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISignalSynchronizationObject(PVOID user)
{
    /* D3DKMT_SIGNALSYNCHRONIZATIONOBJECT2: hContext (0), ObjectCount (4), ObjectHandleArray[32] (8),
     * Flags (0x88), BroadcastContextCount (0x8C), BroadcastContext[64] (0x90), union { FenceValue; CpuEventHandle; } (0x190). */
    if (!user)
        return STATUS_INVALID_PARAMETER;
    struct {
        D3DKMT_HANDLE hContext;
        UINT ObjectCount;
        D3DKMT_HANDLE ObjectHandleArray[32];
        UINT Flags;
        UINT BroadcastContextCount;
        D3DKMT_HANDLE BroadcastContext[64];
        union {
            ULONG64 FenceValue;
            HANDLE CpuEventHandle;
        };
    } req;
    if (!NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_ACCESS_VIOLATION;
    if (req.Flags & 0x2u) { /* EnqueueCpuEvent */
        wddm_signal_user_event(req.CpuEventHandle);
        return STATUS_SUCCESS;
    }
    HANDLE events[32];
    UINT n_events = 0;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    UINT cnt = req.ObjectCount <= 32 ? req.ObjectCount : 32;
    for (UINT i = 0; wp && i < cnt; i++) {
        WDDM_SYNC *s = find_sync(wp, req.ObjectHandleArray[i]);
        if (!s)
            continue;
        if (s->Type == WDDM_SYNC_CPU_NOTIFICATION) {
            if (s->AsyncEvent && n_events < 32)
                events[n_events++] = s->AsyncEvent;
        } else {
            sync_advance_fence(s, req.FenceValue);
        }
    }
    UserLeave();
    for (UINT i = 0; i < n_events; i++)
        wddm_signal_user_event(events[i]);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIWaitForSynchronizationObject(PVOID user)
{
    if (!user)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

/* -------------------------------------------------------------------------
 * Command Submission & Presentation
 * ------------------------------------------------------------------------- */

static void wddm_signal_user_event(HANDLE h)
{
    if (!h)
        return;
    PVOID ev = nullptr;
    if (NT_SUCCESS(ObReferenceObjectByHandle(h, 0, nullptr, UserMode, &ev, nullptr))) {
        KeSetEvent((PKEVENT)ev, 0, FALSE);
        ObDereferenceObject(ev);
    }
}

static BOOLEAN wddm_process_warp_sync_cmd(PVOID pcmd, BOOLEAN is_present, const WDDM_PRESENT *pres)
{
    if (!pcmd)
        return FALSE;
    struct {
        UINT Magic;
        UINT Size;
        HANDLE StartEvent;
        HANDLE FinishEvent;
        ULONG64 PresentData;
    } cmd = {};
    if (!NT_SUCCESS(MimeCopyFromUser(&cmd, pcmd, sizeof(cmd))))
        return FALSE;
    if (!((cmd.Magic == 1129208147u && cmd.Size == 24u) || /* 'SYNC' */
          (cmd.Magic == 1414746704u && cmd.Size == 32u)))  /* 'PRST' */
        return FALSE;

    if (is_present && pres && cmd.Magic == 1414746704u && cmd.PresentData) {
        PUCHAR pd = (PUCHAR)(ULONG_PTR)cmd.PresentData;
        UINT pd_size = 0;
        if (NT_SUCCESS(MimeCopyFromUser(&pd_size, pd, sizeof(pd_size)))) {
            if (pd_size >= 0x138u) {
                MimeCopyToUser(pd + 304, &pres->Flags, 4u);
                MimeCopyToUser(pd + 308, &pres->Color, 4u);
            }
            MimeCopyToUser(pd + 8, &pres->SrcRect, sizeof(RECT));
            MimeCopyToUser(pd + 24, &pres->DstRect, sizeof(RECT));
            MimeCopyToUser(pd + 40, &pres->SubRectCnt, sizeof(UINT));
            PVOID sub_ptr = pd + 44;
            if (pres->SubRectCnt && pres->pSrcSubRects) {
                UINT n = pres->SubRectCnt <= 16 ? pres->SubRectCnt : 16;
                RECT tmp[16];
                if (NT_SUCCESS(MimeCopyFromUser(tmp, pres->pSrcSubRects, n * sizeof(RECT))))
                    MimeCopyToUser(sub_ptr, tmp, n * sizeof(RECT));
            }
            MimeCopyToUser(pd, &sub_ptr, sizeof(sub_ptr));
            UINT ack[2] = {1262572112u /* 'PRAK' */, pd_size >= 0x138u ? pd_size : 304u};
            MimeCopyToUser(pcmd, ack, sizeof(ack));
            wddm_signal_user_event(cmd.StartEvent);
            return TRUE;
        }
    }

    UINT ack[2] = {1262573907u /* 'SYAK' */, 8u};
    MimeCopyToUser(pcmd, ack, sizeof(ack));
    wddm_signal_user_event(cmd.StartEvent);
    return TRUE;
}

NTSTATUS NTAPI NtGdiDdDDIRender(PVOID user)
{
    WDDM_RENDER req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_CONTEXT *ctx = wp ? find_context(wp, req.hContext) : nullptr;
    WDDM_DEVICE *dev = (wp && !ctx) ? find_device(wp, req.hDevice) : nullptr;
    if (!ctx && !dev) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    PVOID cmd_buf = ctx ? ctx->CmdBuf : dev->CmdBuf;
    req.pNewCommandBuffer = cmd_buf;
    req.NewCommandBufferSize = WDDM_CMD_BUF_SIZE;
    req.pNewAllocationList = ctx ? ctx->AllocList : dev->AllocList;
    req.NewAllocationListSize = WDDM_ALLOC_LIST_LEN;
    req.pNewPatchLocationList = ctx ? ctx->PatchList : dev->PatchList;
    req.NewPatchLocationListSize = WDDM_PATCH_LIST_LEN;
    req.QueuedBufferCount = 0;
    UserLeave();

    /* BasicRender / d3d10warp WARPGPUCMDSYNC protocol. */
    if (cmd_buf && req.CommandLength >= 24 && req.CommandOffset + 24 <= WDDM_CMD_BUF_SIZE)
        wddm_process_warp_sync_cmd((PUCHAR)cmd_buf + req.CommandOffset, FALSE, nullptr);

    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDISubmitCommand(PVOID user)
{
    WDDM_SUBMITCOMMAND req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;

    /* BasicRender / d3d10warp WarpKMSubmitCommandVirtual protocol (280 or 304 byte private driver data). */
    if (req.pPrivateDriverData && (req.PrivateDriverDataSize == 280 || req.PrivateDriverDataSize == 304)) {
        if (req.PrivateDriverDataSize == 304) {
            wddm_process_warp_sync_cmd((PUCHAR)req.pPrivateDriverData + 280, FALSE, nullptr);
        } else {
            UINT idx = 0;
            if (NT_SUCCESS(MimeCopyFromUser(&idx, (PUCHAR)req.pPrivateDriverData + 256, sizeof(idx)))) {
                HANDLE h_start = nullptr;
                UserEnter();
                WDDM_PROCESS *wp = wddm_proc(FALSE);
                if (wp && req.BroadcastContextCount) {
                    WDDM_CONTEXT *c = find_context(wp, req.BroadcastContext[0]);
                    if (c && idx < c->WarpEventCount)
                        h_start = c->WarpStartEvents[idx];
                }
                UserLeave();
                wddm_signal_user_event(h_start);
            }
        }
    }
    return STATUS_SUCCESS;
}

static void wddm_blit_to_window(HWND hwnd, WDDM_ALLOC *src, const RECT *src_rect, const RECT *dst_rect)
{
    if (!hwnd || !src || !src->UserMem || !src->Width || !src->Height)
        return;
    UserEnter();
    WND *w = WndLookup(hwnd);
    if (!w) {
        UserLeave();
        return;
    }
    WND *top = WndTopLevel(w);
    SURFACE *s = top ? top->Surface : nullptr;
    if (!s || !s->Bits || s->Bpp != 32 || !WndIsVisible(top) || (top->Style & WS_MINIMIZE)) {
        UserLeave();
        return;
    }
    LONG ox = w->ClientRect.left - top->WindowRect.left;
    LONG oy = w->ClientRect.top - top->WindowRect.top;
    BOOLEAN src_valid = src_rect && src_rect->right > src_rect->left && src_rect->bottom > src_rect->top;
    BOOLEAN dst_valid = dst_rect && dst_rect->right > dst_rect->left && dst_rect->bottom > dst_rect->top;
    LONG sx = src_valid ? src_rect->left : 0;
    LONG sy = src_valid ? src_rect->top : 0;
    LONG sw = src_valid ? (src_rect->right - src_rect->left) : (LONG)src->Width;
    LONG sh = src_valid ? (src_rect->bottom - src_rect->top) : (LONG)src->Height;
    LONG dx = ox + (dst_valid ? dst_rect->left : sx);
    LONG dy = oy + (dst_valid ? dst_rect->top : sy);
    LONG dw = dst_valid ? (dst_rect->right - dst_rect->left) : sw;
    LONG dh = dst_valid ? (dst_rect->bottom - dst_rect->top) : sh;
    LONG cw = sw < dw ? sw : dw;
    LONG ch = sh < dh ? sh : dh;

    if (dx < 0) {
        sx -= dx;
        cw += dx;
        dx = 0;
    }
    if (dy < 0) {
        sy -= dy;
        ch += dy;
        dy = 0;
    }
    if (dx + cw > s->Width)
        cw = s->Width - dx;
    if (dy + ch > s->Height)
        ch = s->Height - dy;
    if (sx + cw > (LONG)src->Width)
        cw = (LONG)src->Width - sx;
    if (sy + ch > (LONG)src->Height)
        ch = (LONG)src->Height - sy;

    if (cw > 0 && ch > 0) {
        UINT src_pitch = src->Pitch ? src->Pitch : src->Width * 4u;
        BOOLEAN swap_rb = (src->Format == 28 || src->Format == 29 || src->Format == 27); /* R8G8B8A8_* */
        if (!swap_rb && dx == 0 && sx == 0 && cw == s->Width && s->Stride > 0 && (UINT)s->Stride == src_pitch) {
            /* Fast contiguous single-copy path. */
            const UCHAR *src_base = (const UCHAR *)src->UserMem + (SIZE_T)sy * src_pitch;
            UCHAR *dst_base = s->Bits + (SIZE_T)dy * (SIZE_T)s->Stride;
            MimeCopyFromUser(dst_base, src_base, (SIZE_T)ch * src_pitch);
        } else {
            for (LONG row = 0; row < ch; row++) {
                const UCHAR *src_row = (const UCHAR *)src->UserMem + (SIZE_T)(sy + row) * src_pitch + (SIZE_T)sx * 4u;
                UCHAR *dst_row = s->Bits + (SIZE_T)(dy + row) * (SIZE_T)s->Stride + (SIZE_T)dx * 4u;
                if (!NT_SUCCESS(MimeCopyFromUser(dst_row, src_row, (SIZE_T)cw * 4u)))
                    break;
                if (swap_rb) {
                    for (LONG col = 0; col < cw; col++) {
                        UCHAR *px = dst_row + col * 4;
                        UCHAR tmp = px[0];
                        px[0] = px[2];
                        px[2] = tmp;
                    }
                }
            }
        }
        /* Keep window surface opaque for Wayland host compositing, clear Unpainted on frameless windows,
         * and enable HostPresent for WS_EX_NOREDIRECTIONBITMAP windows composed through WDDM Present. */
        if (s->Alpha) {
            for (LONG row = 0; row < ch; row++)
                memset(s->Alpha + (SIZE_T)(dy + row) * (SIZE_T)s->Width + (SIZE_T)dx, 0xFF, (SIZE_T)cw);
        }
        if ((top->ExStyle & WS_EX_NOREDIRECTIONBITMAP) && !PropGetData(top, MIME_PROP_COMPOSITION)) {
            BOOL NTAPI NtUserSetProp(HWND hwnd, ATOM atom, HANDLE data);
            NtUserSetProp(top->Header.Handle, MIME_PROP_COMPOSITION, (HANDLE)1);
        }
        RECT dirty = {dx, dy, dx + cw, dy + ch};
        SurfaceMarkDrawn(s, &dirty, nullptr);
        PaintPresent(top);
    }
    UserLeave();
}

static HWND find_proc_visible_hwnd_rec(WND *w, PEPROCESS proc, UINT want_w, UINT want_h, HWND *fallback, UINT depth)
{
    if (!w || depth > 8)
        return nullptr;
    for (WND *c = w->FirstChild; c; c = c->Next) {
        if ((c->Style & WS_VISIBLE) && c->Thread && c->Thread->Process && c->Thread->Process->Process == proc) {
            LONG cw = c->ClientRect.right - c->ClientRect.left;
            LONG ch = c->ClientRect.bottom - c->ClientRect.top;
            if (cw > 0 && ch > 0) {
                if (want_w && want_h && (UINT)cw == want_w && (UINT)ch == want_h)
                    return c->Header.Handle;
                if (!*fallback && (!want_w || !want_h))
                    *fallback = c->Header.Handle;
            }
        }
        HWND inner = find_proc_visible_hwnd_rec(c, proc, want_w, want_h, fallback, depth + 1);
        if (inner)
            return inner;
    }
    return nullptr;
}

static HWND find_proc_visible_hwnd(UINT want_w, UINT want_h)
{
    UserEnter();
    WND *desk = WndDesktop();
    HWND fallback = nullptr;
    HWND exact = desk ? find_proc_visible_hwnd_rec(desk, PsGetCurrentProcess(), want_w, want_h, &fallback, 0) : nullptr;
    UserLeave();
    return exact ? exact : fallback;
}

static NTSTATUS wddm_present_internal(WDDM_PRESENT *req)
{
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_ALLOC *src = (wp && req->hSource) ? find_alloc(wp, req->hSource) : nullptr;
    WDDM_ALLOC *dst = (wp && req->hDestination) ? find_alloc(wp, req->hDestination) : nullptr;
    WDDM_CONTEXT *ctx = wp ? find_context(wp, req->hContext) : nullptr;
    WDDM_DEVICE *dev = wp ? find_device(wp, ctx ? ctx->Device : req->hDevice) : nullptr;
    PVOID shared_page = (ctx && ctx->WarpSharedPage) ? ctx->WarpSharedPage : (dev ? dev->WarpSharedPage : nullptr);
    HWND bound = src ? src->BoundHwnd : nullptr;
    UINT sw = src ? src->Width : 0, sh = src ? src->Height : 0;
    UserLeave();

    if (shared_page)
        wddm_process_warp_sync_cmd(shared_page, TRUE, req);

    /* If blitting between two allocations, copy pixels into destination allocation. */
    if (src && dst && src->UserMem && dst->UserMem) {
        SIZE_T copy = src->Size < dst->Size ? src->Size : dst->Size;
        if (copy && copy <= 64u * 1024u * 1024u) {
            UCHAR *tmp = wddm_alloc(copy < 65536u ? copy : 65536u);
            if (tmp) {
                for (SIZE_T off = 0; off < copy; off += 65536u) {
                    SIZE_T chunk = (copy - off) < 65536u ? (copy - off) : 65536u;
                    if (!NT_SUCCESS(MimeCopyFromUser(tmp, (const UCHAR *)src->UserMem + off, chunk)) ||
                        !NT_SUCCESS(MimeCopyToUser((UCHAR *)dst->UserMem + off, tmp, chunk)))
                        break;
                }
                wddm_free(tmp);
            }
        }
    }

    HWND target = req->hWindow ? req->hWindow : bound;
    if (target) {
        UserEnter();
        WND *tw = WndLookup(target);
        if (!tw || !(tw->Style & WS_VISIBLE))
            target = nullptr;
        UserLeave();
    }
    if (!target && src && sw && sh && (req->Flags & 0x9000u)) {
        target = find_proc_visible_hwnd(sw, sh);
        if (target) {
            UserEnter();
            src->BoundHwnd = target;
            UserLeave();
        }
    }
    if (src && target)
        wddm_blit_to_window(target, src, &req->SrcRect, &req->DstRect);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIPresent(PVOID user)
{
    WDDM_PRESENT *req = wddm_alloc(sizeof(*req));
    if (!req)
        return STATUS_NO_MEMORY;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(req, user, sizeof(*req)))) {
        wddm_free(req);
        return STATUS_INVALID_PARAMETER;
    }
    NTSTATUS st = wddm_present_internal(req);
    wddm_free(req);
    return st;
}

NTSTATUS NTAPI NtGdiDdDDIPresentMultiPlaneOverlay(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIPresentMultiPlaneOverlay2(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIPresentMultiPlaneOverlay3(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIPresentRedirected(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

/* -------------------------------------------------------------------------
 * Sharing & Cross-Process Resource / Sync Opening
 * ------------------------------------------------------------------------- */

NTSTATUS NTAPI NtGdiDdDDIShareObjects(UINT cObjects, const D3DKMT_HANDLE *user_objects,
                                      POBJECT_ATTRIBUTES user_oa, ACCESS_MASK access, HANDLE *user_out)
{
    if (!cObjects || cObjects > 64 || !user_objects || !user_out)
        return STATUS_INVALID_PARAMETER;
    D3DKMT_HANDLE first = 0;
    if (!NT_SUCCESS(MimeCopyFromUser(&first, user_objects, sizeof(first))))
        return STATUS_ACCESS_VIOLATION;

    /* Create a real NT event object so DuplicateHandle / CloseHandle / cross-process sharing work natively. */
    PWSTR obj_name = wddm_copy_user_oa_name(user_oa);
    HANDLE h_nt = nullptr;
    PVOID nt_obj = nullptr;
    NTSTATUS st = wddm_create_nt_event_obj(access, &h_nt, &nt_obj);
    if (!NT_SUCCESS(st)) {
        wddm_free(obj_name);
        return st;
    }

    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_SHARED_OBJ *sh = nullptr;
    if (wp) {
        WDDM_RESOURCE *r = find_resource(wp, first);
        if (r && r->GlobalShare)
            sh = find_shared_by_global(r->GlobalShare);
        if (!sh) {
            WDDM_SYNC *s = find_sync(wp, first);
            if (s && s->SharedHandle)
                sh = find_shared_by_global(s->SharedHandle);
        }
        if (!sh) {
            WDDM_KEYED_MUTEX *km = find_km(wp, first);
            if (km && km->SharedHandle)
                sh = find_shared_by_global(km->SharedHandle);
        }
        if (!sh) {
            WDDM_PROTECTED_SESSION *ps = find_psess(wp, first);
            if (ps && ps->SharedHandle)
                sh = find_shared_by_global(ps->SharedHandle);
        }
    }
    if (sh) {
        sh->NtObject = nt_obj; /* keeps the reference alive */
        if (obj_name) {
            wddm_free(sh->Name);
            sh->Name = obj_name;
            obj_name = nullptr;
        }
    } else {
        ObDereferenceObject(nt_obj);
    }
    UserLeave();
    wddm_free(obj_name);

    if (!NT_SUCCESS(MimeCopyToUser(user_out, &h_nt, sizeof(h_nt)))) {
        ZwClose(h_nt);
        return STATUS_ACCESS_VIOLATION;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS query_shared_info_common(WDDM_SHARED_OBJ *sh, VOID *user_rt, UINT *rt_sz, UINT *total_priv,
                                         UINT *res_priv, UINT *num_allocs)
{
    if (!sh || sh->IsSync)
        return STATUS_INVALID_PARAMETER;
    UINT total = 0;
    for (UINT i = 0; i < sh->NumAllocations && sh->Allocs; i++)
        total += sh->Allocs[i].PrivSize;
    if (user_rt && sh->RuntimeData && sh->RuntimeSize) {
        if (*rt_sz < sh->RuntimeSize)
            return STATUS_BUFFER_TOO_SMALL;
        if (!NT_SUCCESS(MimeCopyToUser(user_rt, sh->RuntimeData, sh->RuntimeSize)))
            return STATUS_ACCESS_VIOLATION;
    }
    *rt_sz = sh->RuntimeSize;
    *total_priv = total;
    *res_priv = sh->ResPrivSize;
    *num_allocs = sh->NumAllocations;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIQueryResourceInfo(PVOID user)
{
    WDDM_QUERYRESOURCEINFO req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_SHARED_OBJ *sh = find_shared_by_global(req.hGlobalShare);
    NTSTATUS st = query_shared_info_common(sh, req.pPrivateRuntimeData, &req.PrivateRuntimeDataSize,
                                           &req.TotalPrivateDriverDataSize, &req.ResourcePrivateDriverDataSize,
                                           &req.NumAllocations);
    UserLeave();
    if (!NT_SUCCESS(st))
        return st;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIQueryResourceInfoFromNtHandle(PVOID user)
{
    WDDM_QUERYRESOURCEINFO_NT req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_SHARED_OBJ *sh = find_shared_by_nt(req.hNtHandle);
    NTSTATUS st = query_shared_info_common(sh, req.pPrivateRuntimeData, &req.PrivateRuntimeDataSize,
                                           &req.TotalPrivateDriverDataSize, &req.ResourcePrivateDriverDataSize,
                                           &req.NumAllocations);
    UserLeave();
    if (!NT_SUCCESS(st))
        return st;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

static NTSTATUS open_shared_resource_common(WDDM_PROCESS *wp, D3DKMT_HANDLE hDevice, WDDM_SHARED_OBJ *sh,
                                            UINT num_allocs, WDDM_OPENALLOCATIONINFO2 *user_infos,
                                            VOID *user_rt, UINT rt_sz, VOID *user_res_priv, UINT res_priv_sz,
                                            VOID *user_total_priv, UINT total_priv_sz, D3DKMT_HANDLE *out_res)
{
    if (!sh || sh->IsSync || !find_device(wp, hDevice))
        return STATUS_INVALID_PARAMETER;
    WDDM_RESOURCE *r = wddm_alloc(sizeof(*r));
    if (!r)
        return STATUS_NO_MEMORY;
    r->Handle = WDDM_H_RES_BASE + (wp->NextResId++) * WDDM_H_STEP;
    r->Device = hDevice;
    r->GlobalShare = sh->GlobalHandle;
    r->NumAllocations = sh->NumAllocations;
    InsertTailList(&wp->Resources, &r->Link);
    wddm_ht_put(wp, r->Handle, WDDM_HT_RES, r);

    if (user_rt && sh->RuntimeData && sh->RuntimeSize && rt_sz >= sh->RuntimeSize)
        MimeCopyToUser(user_rt, sh->RuntimeData, sh->RuntimeSize);
    if (user_res_priv && sh->ResPrivData && sh->ResPrivSize && res_priv_sz >= sh->ResPrivSize)
        MimeCopyToUser(user_res_priv, sh->ResPrivData, sh->ResPrivSize);

    PUCHAR priv_cursor = (PUCHAR)user_total_priv;
    UINT priv_rem = total_priv_sz;
    UINT n = num_allocs < sh->NumAllocations ? num_allocs : sh->NumAllocations;
    for (UINT i = 0; i < n; i++) {
        WDDM_ALLOC *a = wddm_alloc(sizeof(*a));
        if (!a)
            return STATUS_NO_MEMORY;
        a->Handle = WDDM_H_ALLOC_BASE + (wp->NextAllocId++) * WDDM_H_STEP;
        a->Device = hDevice;
        a->Resource = r->Handle;
        a->Size = sh->Allocs ? sh->Allocs[i].BackingSize : 64u * 1024u;
        a->Width = sh->Allocs ? sh->Allocs[i].Width : 0;
        a->Height = sh->Allocs ? sh->Allocs[i].Height : 0;
        a->Pitch = sh->Allocs ? sh->Allocs[i].Pitch : 0;
        a->Format = sh->Allocs ? sh->Allocs[i].Format : 0;
        a->GpuVa = alloc_gpu_va(wp, 0, 0, 0, a->Size);
        InsertTailList(&wp->Allocs, &a->Link);
        wddm_ht_put(wp, a->Handle, WDDM_HT_ALLOC, a);

        WDDM_OPENALLOCATIONINFO2 oi = {};
        oi.hAllocation = a->Handle;
        oi.GpuVirtualAddress = a->GpuVa;
        if (sh->Allocs && sh->Allocs[i].PrivData && sh->Allocs[i].PrivSize && priv_cursor &&
            priv_rem >= sh->Allocs[i].PrivSize) {
            MimeCopyToUser(priv_cursor, sh->Allocs[i].PrivData, sh->Allocs[i].PrivSize);
            oi.pPrivateDriverData = priv_cursor;
            oi.PrivateDriverDataSize = sh->Allocs[i].PrivSize;
            priv_cursor += sh->Allocs[i].PrivSize;
            priv_rem -= sh->Allocs[i].PrivSize;
        }
        if (user_infos)
            MimeCopyToUser(user_infos + i, &oi, sizeof(oi));
    }
    *out_res = r->Handle;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIOpenResource(PVOID user)
{
    WDDM_OPENRESOURCE req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_SHARED_OBJ *sh = find_shared_by_global(req.hGlobalShare);
    NTSTATUS st = wp ? open_shared_resource_common(wp, req.hDevice, sh, req.NumAllocations, req.pOpenAllocationInfo2,
                                                   req.pPrivateRuntimeData, req.PrivateRuntimeDataSize,
                                                   req.pResourcePrivateDriverData, req.ResourcePrivateDriverDataSize,
                                                   req.pTotalPrivateDriverDataBuffer, req.TotalPrivateDriverDataSize,
                                                   &req.hResource)
                     : STATUS_INVALID_PARAMETER;
    UserLeave();
    if (!NT_SUCCESS(st))
        return st;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIOpenResourceFromNtHandle(PVOID user)
{
    WDDM_OPENRESOURCE_NT req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_SHARED_OBJ *sh = find_shared_by_nt(req.hNtHandle);
    NTSTATUS st = wp ? open_shared_resource_common(wp, req.hDevice, sh, req.NumAllocations, req.pOpenAllocationInfo2,
                                                   req.pPrivateRuntimeData, req.PrivateRuntimeDataSize,
                                                   req.pResourcePrivateDriverData, req.ResourcePrivateDriverDataSize,
                                                   req.pTotalPrivateDriverDataBuffer, req.TotalPrivateDriverDataSize,
                                                   &req.hResource)
                     : STATUS_INVALID_PARAMETER;
    UserLeave();
    if (!NT_SUCCESS(st))
        return st;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIOpenSynchronizationObject(PVOID user)
{
    WDDM_OPENSYNCOBJECT req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(TRUE);
    WDDM_SHARED_OBJ *sh = find_shared_by_global(req.hSharedHandle);
    if (!wp || !sh || !sh->IsSync) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    WDDM_SYNC *s = create_sync_internal(wp, 0, sh->SyncType, 0, sh->FenceValue, nullptr);
    UserLeave();
    if (!s)
        return STATUS_NO_MEMORY;
    req.hSyncObject = s->Handle;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIOpenSyncObjectFromNtHandle2(PVOID user)
{
    WDDM_OPENSYNCOBJECTFROMNTHANDLE2 req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_SHARED_OBJ *sh = find_shared_by_nt(req.hNtHandle);
    if (!wp || !sh || !sh->IsSync) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    WDDM_SYNC *s = create_sync_internal(wp, req.hDevice, sh->SyncType, req.Flags, sh->FenceValue, nullptr);
    UserLeave();
    if (!s)
        return STATUS_NO_MEMORY;
    req.hSyncObject = s->Handle;
    req.MonitoredFence.FenceValueCPUVirtualAddress = s->CpuVa;
    req.MonitoredFence.FenceValueGPUVirtualAddress = s->GpuVa;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIOpenSyncObjectFromNtHandle(PVOID user)
{
    struct {
        HANDLE hNtHandle;
        D3DKMT_HANDLE hSyncObject;
        UINT _pad;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(TRUE);
    WDDM_SHARED_OBJ *sh = find_shared_by_nt(req.hNtHandle);
    if (!wp || !sh || !sh->IsSync) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    WDDM_SYNC *s = create_sync_internal(wp, 0, sh->SyncType, 0, sh->FenceValue, nullptr);
    UserLeave();
    if (!s)
        return STATUS_NO_MEMORY;
    req.hSyncObject = s->Handle;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIGetSharedResourceAdapterLuid(PVOID user)
{
    struct {
        HANDLE hGlobalShare;
        LUID AdapterLuid;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_SHARED_OBJ *sh = find_shared_by_nt(req.hGlobalShare);
    if (!sh)
        sh = find_shared_by_global((D3DKMT_HANDLE)(ULONG_PTR)req.hGlobalShare);
    if (!sh) {
        UserLeave();
        return STATUS_INVALID_PARAMETER;
    }
    req.AdapterLuid = sh->AdapterLuid;
    UserLeave();
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

/* -------------------------------------------------------------------------
 * Keyed Mutexes
 * ------------------------------------------------------------------------- */

NTSTATUS NTAPI NtGdiDdDDICreateKeyedMutex(PVOID user)
{
    WDDM_CREATEKEYEDMUTEX req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(TRUE);
    if (!wp) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    WDDM_KEYED_MUTEX *km = wddm_alloc(sizeof(*km));
    if (!km) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    km->Handle = WDDM_H_KM_BASE + (wp->NextKmId++) * WDDM_H_STEP;
    km->SharedHandle = WDDM_H_SHARE_BASE + (g_wddm_next_share_id++) * WDDM_H_STEP;
    km->Value = req.InitialValue;
    WDDM_SHARED_OBJ *sh = wddm_alloc(sizeof(*sh));
    if (sh) {
        sh->GlobalHandle = km->SharedHandle;
        sh->IsKeyedMutex = TRUE;
        sh->KeyedMutexValue = km->Value;
        InsertTailList(&g_wddm_shared, &sh->Link);
    }
    InsertTailList(&wp->KeyedMutexes, &km->Link);
    wddm_ht_put(wp, km->Handle, WDDM_HT_KM, km);
    req.hKeyedMutex = km->Handle;
    req.hSharedHandle = km->SharedHandle;
    UserLeave();
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDICreateKeyedMutex2(PVOID user)
{
    WDDM_CREATEKEYEDMUTEX2 req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(TRUE);
    if (!wp) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    WDDM_KEYED_MUTEX *km = wddm_alloc(sizeof(*km));
    if (!km) {
        UserLeave();
        return STATUS_NO_MEMORY;
    }
    km->Handle = WDDM_H_KM_BASE + (wp->NextKmId++) * WDDM_H_STEP;
    km->SharedHandle = WDDM_H_SHARE_BASE + (g_wddm_next_share_id++) * WDDM_H_STEP;
    km->Value = req.InitialValue;
    if (req.pPrivateRuntimeData && req.PrivateRuntimeDataSize &&
        req.PrivateRuntimeDataSize <= 1024 * 1024) {
        km->RuntimeData = wddm_alloc(req.PrivateRuntimeDataSize);
        if (km->RuntimeData &&
            NT_SUCCESS(MimeCopyFromUser(km->RuntimeData,
                                        req.pPrivateRuntimeData,
                                        req.PrivateRuntimeDataSize)))
            km->RuntimeSize = req.PrivateRuntimeDataSize;
    }
    WDDM_SHARED_OBJ *sh = wddm_alloc(sizeof(*sh));
    if (sh) {
        sh->GlobalHandle = km->SharedHandle;
        sh->IsKeyedMutex = TRUE;
        sh->KeyedMutexValue = km->Value;
        if (km->RuntimeData && km->RuntimeSize) {
            sh->RuntimeData = wddm_alloc(km->RuntimeSize);
            if (sh->RuntimeData) {
                memcpy(sh->RuntimeData, km->RuntimeData, km->RuntimeSize);
                sh->RuntimeSize = km->RuntimeSize;
            }
        }
        InsertTailList(&g_wddm_shared, &sh->Link);
    }
    InsertTailList(&wp->KeyedMutexes, &km->Link);
    wddm_ht_put(wp, km->Handle, WDDM_HT_KM, km);
    req.hKeyedMutex = km->Handle;
    req.hSharedHandle = (req.Flags & 0x1u) ? 0 : km->SharedHandle;
    UserLeave();
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIDestroyKeyedMutex(PVOID user)
{
    D3DKMT_HANDLE h = 0;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&h, user, sizeof(h))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_KEYED_MUTEX *km = wp ? find_km(wp, h) : nullptr;
    if (km) {
        RemoveEntryList(&km->Link);
        wddm_ht_del(wp, km->Handle, WDDM_HT_KM);
        wddm_free(km->RuntimeData);
        wddm_free(km);
    }
    UserLeave();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIAcquireKeyedMutex(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIAcquireKeyedMutex2(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIReleaseKeyedMutex(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIReleaseKeyedMutex2(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

/* -------------------------------------------------------------------------
 * Display, Video Memory, Scheduling, Escape & Miscellaneous WDDM Syscalls
 * ------------------------------------------------------------------------- */

extern BOOLEAN KmtAdapterIsIntegrated(UINT handle);

NTSTATUS NTAPI NtGdiDdDDIOpenAdapterFromHdc(PVOID user)
{
  WDDM_OPENADAPTERFROMHDC req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  if (!req.hDc)
    return STATUS_INVALID_PARAMETER;
  UserEnter();
  DC *dc = DcLookup((HDC)req.hDc);
  if (!dc) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }
  UINT source_id = 0;
  if (dc->OfMonitor) {
    source_id = dc->Monitor;
  }
  else if (dc->Window) {
    LONG idx = MonitorFromRectIndex(&dc->Window->WindowRect, TRUE);
    if (idx >= 0)
      source_id = (UINT)idx;
  }
  ULONG mon_cnt = MonitorCount();
  if (mon_cnt && source_id >= mon_cnt)
    source_id = 0;
  UserLeave();
  UINT h = KmtDefaultAdapterHandle();
  LUID luid = {};
  ULONG type = 0;
  ULONG64 ded = 0;
  if (!KmtLookupAdapter(h, &luid, &type, &ded))
    return STATUS_INVALID_PARAMETER;
  req.hAdapter = h;
  req.AdapterLuid = luid;
  req.VidPnSourceId = source_id;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
           ? STATUS_SUCCESS
           : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIQueryVideoMemoryInfo(PVOID user)
{
  WDDM_QUERYVIDEOMEMORYINFO req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  LUID luid = {};
  ULONG type = 0;
  ULONG64 ded = 0;
  if (!KmtLookupAdapter(req.hAdapter, &luid, &type, &ded))
    return STATUS_INVALID_PARAMETER;
  ULONG64 phys_ram = HalBootInfo->phys_ram_size ? HalBootInfo->phys_ram_size
                                                : HalBootInfo->ram_size;
  ULONG64 sys = phys_ram / 2;
  BOOLEAN uma = KmtAdapterIsIntegrated(req.hAdapter);
  ULONG64 budget = 0;
  if (uma)
    budget = req.MemorySegmentGroup == 0 ? sys : 0ull;
  else
    budget = (req.MemorySegmentGroup == 0 && ded) ? ded : sys;
  req.Budget = budget;
  req.CurrentUsage = 0;
  req.CurrentReservation = 0;
  req.AvailableForReservation = budget / 2;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
           ? STATUS_SUCCESS
           : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIGetDisplayModeList(PVOID user)
{
    WDDM_GETDISPLAYMODELIST req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    LUID luid = {};
    ULONG type = 0;
    ULONG64 ded = 0;
    if (!KmtLookupAdapter(req.hAdapter, &luid, &type, &ded))
        return STATUS_INVALID_PARAMETER;
    SURFACE *disp = GdiDisplayBitmap();
    UINT w = disp && disp->Width > 0 ? (UINT)disp->Width : 1920u;
    UINT h = disp && disp->Height > 0 ? (UINT)disp->Height : 1080u;
    WDDM_DISPLAYMODE modes[4] = {
        {w, h, 21 /* D3DDDIFMT_A8R8G8B8 */, 60, 60, 1, 1 /* PROGRESSIVE */, 1 /* IDENTITY */, 0, 1, 0},
        {w, h, 22 /* D3DDDIFMT_X8R8G8B8 */, 60, 60, 1, 1 /* PROGRESSIVE */, 1 /* IDENTITY */, 0, 1, 0},
        {w, h, 32 /* D3DDDIFMT_A8B8G8R8 */, 60, 60, 1, 1 /* PROGRESSIVE */, 1 /* IDENTITY */, 0, 1, 0},
        {w, h, 33 /* D3DDDIFMT_X8B8G8R8 */, 60, 60, 1, 1 /* PROGRESSIVE */, 1 /* IDENTITY */, 0, 1, 0},
    };
    if (!req.pModeList) {
        req.ModeCount = RTL_NUMBER_OF(modes);
        return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
    }
    UINT copy = req.ModeCount < RTL_NUMBER_OF(modes) ? req.ModeCount : RTL_NUMBER_OF(modes);
    if (copy && !NT_SUCCESS(MimeCopyToUser(req.pModeList, modes, copy * sizeof(WDDM_DISPLAYMODE))))
        return STATUS_ACCESS_VIOLATION;
    req.ModeCount = copy;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIGetDeviceState(PVOID user)
{
    WDDM_GETDEVICESTATE req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    if (req.StateType == 1) /* D3DKMT_DEVICESTATE_EXECUTION */
        req.ExecutionState = 1; /* D3DKMT_DEVICEEXECUTION_ACTIVE */
    else
        memset(req.Raw, 0, sizeof(req.Raw));
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIGetMultisampleMethodList(PVOID user)
{
    WDDM_GETMULTISAMPLE req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    req.MethodCount = 0;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIEscape(PVOID user)
{
    WDDM_ESCAPE req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    if (req.Type != 0 /* D3DKMT_ESCAPE_DRIVERPRIVATE */ || !req.pPrivateDriverData || req.PrivateDriverDataSize < 4)
        return STATUS_SUCCESS;

    UINT op = 0;
    if (!NT_SUCCESS(MimeCopyFromUser(&op, req.pPrivateDriverData, sizeof(op))))
        return STATUS_ACCESS_VIOLATION;

    /* BasicRender / d3d10warp escape protocol (WarpKMEscape). */
    switch (op) {
    case 0: /* Device init escape (56 bytes): writes [7]=1, [8]=0, records WarpSharedPage */
        if (req.PrivateDriverDataSize == 56) {
            UINT buf[14];
            if (!NT_SUCCESS(MimeCopyFromUser(buf, req.pPrivateDriverData, sizeof(buf))))
                return STATUS_ACCESS_VIOLATION;
            buf[7] = 1;
            buf[8] = 0;
            UserEnter();
            WDDM_PROCESS *wp = wddm_proc(FALSE);
            WDDM_DEVICE *d = wp ? find_device(wp, req.hDevice) : nullptr;
            if (d)
                d->WarpSharedPage = *(PVOID *)(buf + 4);
            UserLeave();
            return NT_SUCCESS(MimeCopyToUser(req.pPrivateDriverData, buf, sizeof(buf))) ? STATUS_SUCCESS
                                                                                        : STATUS_ACCESS_VIOLATION;
        }
        break;
    case 1: /* QueryPreferredGpuNode (16 bytes) */
        if (req.PrivateDriverDataSize == 16) {
            UINT buf[4];
            if (!NT_SUCCESS(MimeCopyFromUser(buf, req.pPrivateDriverData, sizeof(buf))))
                return STATUS_ACCESS_VIOLATION;
            buf[2] = 0; /* Node 0 */
            buf[3] = 1; /* Engine affinity 1 */
            return NT_SUCCESS(MimeCopyToUser(req.pPrivateDriverData, buf, sizeof(buf))) ? STATUS_SUCCESS
                                                                                        : STATUS_ACCESS_VIOLATION;
        }
        break;
    case 3: /* Query Warp KM version (8 bytes) -> version 2 */
        if (req.PrivateDriverDataSize == 8) {
            UINT buf[2] = {3, 2};
            return NT_SUCCESS(MimeCopyToUser(req.pPrivateDriverData, buf, sizeof(buf))) ? STATUS_SUCCESS
                                                                                        : STATUS_ACCESS_VIOLATION;
        }
        break;
    case 4: /* Context shared page (32 bytes) */
        if (req.PrivateDriverDataSize == 32) {
            UINT buf[8];
            if (!NT_SUCCESS(MimeCopyFromUser(buf, req.pPrivateDriverData, sizeof(buf))))
                return STATUS_ACCESS_VIOLATION;
            UserEnter();
            WDDM_PROCESS *wp = wddm_proc(FALSE);
            WDDM_CONTEXT *c = wp ? find_context(wp, req.hContext) : nullptr;
            if (c)
                c->WarpSharedPage = *(PVOID *)(buf + 4);
            UserLeave();
        }
        break;
    case 5: /* Context virtual DMA + event handle table (304 bytes) */
        if (req.PrivateDriverDataSize == 304) {
            UCHAR buf[304];
            if (!NT_SUCCESS(MimeCopyFromUser(buf, req.pPrivateDriverData, sizeof(buf))))
                return STATUS_ACCESS_VIOLATION;
            UINT cnt = *(UINT *)(buf + 28);
            if (cnt > 16)
                return STATUS_INVALID_PARAMETER;
            UserEnter();
            WDDM_PROCESS *wp = wddm_proc(FALSE);
            WDDM_CONTEXT *c = wp ? find_context(wp, req.hContext) : nullptr;
            if (c) {
                c->WarpSharedPage = *(PVOID *)(buf + 16);
                c->WarpEventCount = cnt;
                memcpy(c->WarpStartEvents, buf + 32, cnt * sizeof(HANDLE));
                memcpy(c->WarpFinishEvents, buf + 160, cnt * sizeof(HANDLE));
            }
            UserLeave();
            *(UINT *)(buf + 296) = 0x1000u; /* DMA buffer size */
            return NT_SUCCESS(MimeCopyToUser(req.pPrivateDriverData, buf, sizeof(buf))) ? STATUS_SUCCESS
                                                                                        : STATUS_ACCESS_VIOLATION;
        }
        break;
    case 7: /* Context virtual DMA page (48 bytes) */
        if (req.PrivateDriverDataSize == 48) {
            UINT buf[12];
            if (!NT_SUCCESS(MimeCopyFromUser(buf, req.pPrivateDriverData, sizeof(buf))))
                return STATUS_ACCESS_VIOLATION;
            UserEnter();
            WDDM_PROCESS *wp = wddm_proc(FALSE);
            WDDM_CONTEXT *c = wp ? find_context(wp, req.hContext) : nullptr;
            if (c)
                c->WarpSharedPage = *(PVOID *)(buf + 4);
            UserLeave();
            buf[10] = 0x1000u;
            return NT_SUCCESS(MimeCopyToUser(req.pPrivateDriverData, buf, sizeof(buf))) ? STATUS_SUCCESS
                                                                                        : STATUS_ACCESS_VIOLATION;
        }
        break;
    case 13: /* Query allocation byte size (8 bytes) */
        if (req.PrivateDriverDataSize == 8) {
            UINT buf[2];
            if (!NT_SUCCESS(MimeCopyFromUser(buf, req.pPrivateDriverData, sizeof(buf))))
                return STATUS_ACCESS_VIOLATION;
            UserEnter();
            WDDM_PROCESS *wp = wddm_proc(FALSE);
            WDDM_ALLOC *a = wp ? find_alloc(wp, buf[1]) : nullptr;
            UINT sz = a ? (UINT)a->Size : 0;
            UserLeave();
            if (!a)
                return STATUS_INVALID_PARAMETER;
            buf[1] = sz;
            return NT_SUCCESS(MimeCopyToUser(req.pPrivateDriverData, buf, sizeof(buf))) ? STATUS_SUCCESS
                                                                                        : STATUS_ACCESS_VIOLATION;
        }
        break;
    default:
        break;
    }
    return STATUS_SUCCESS;
}

static void wddm_wait_vblank(UINT source)
{
  MIME_MONITOR_INFO monitor;
  UINT hz = MonitorGet(source, &monitor) && monitor.RefreshHz
    ? monitor.RefreshHz : W32Display.RefreshHz;
  if (!hz)
    hz = 60;
  LARGE_INTEGER interval = {.QuadPart = -((10000000ll + hz / 2) / hz)};
  KeDelayExecutionThread(UserMode, FALSE, &interval);
}

NTSTATUS NTAPI NtGdiDdDDIWaitForVerticalBlankEvent(PVOID user)
{
    WDDM_WAITVBLANK req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    wddm_wait_vblank(req.VidPnSourceId);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIWaitForVerticalBlankEvent2(PVOID user)
{
    WDDM_WAITVBLANK2 req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    wddm_wait_vblank(req.VidPnSourceId);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetScanLine(PVOID user)
{
    struct {
        D3DKMT_HANDLE hAdapter;
        UINT VidPnSourceId;
        BOOLEAN InVerticalBlank;
        UINT ScanLine;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    req.InVerticalBlank = TRUE;
    req.ScanLine = 0;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIQueryAllocationResidency(PVOID user)
{
    struct {
        D3DKMT_HANDLE hDevice;
        D3DKMT_HANDLE hResource;
        const D3DKMT_HANDLE *phAllocationList;
        UINT AllocationCount;
        UINT _pad0;
        UINT *pResidencyStatus;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UINT resident = 1; /* D3DKMT_ALLOCATIONRESIDENCYSTATUS_RESIDENTINGPUMEMORY */
    for (UINT i = 0; i < req.AllocationCount && req.pResidencyStatus; i++)
        MimeCopyToUser(req.pResidencyStatus + i, &resident, sizeof(resident));
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISetAllocationPriority(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetAllocationPriority(PVOID user)
{
    struct {
        D3DKMT_HANDLE hDevice;
        D3DKMT_HANDLE hResource;
        const D3DKMT_HANDLE *phAllocationList;
        UINT AllocationCount;
        UINT _pad0;
        UINT *pPriorities;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UINT norm = 0x78000000u; /* D3DDDI_ALLOCATIONPRIORITY_NORMAL */
    for (UINT i = 0; i < req.AllocationCount && req.pPriorities; i++)
        MimeCopyToUser(req.pPriorities + i, &norm, sizeof(norm));
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIOfferAllocations(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIReclaimAllocations(PVOID user)
{
    struct {
        D3DKMT_HANDLE hDevice;
        D3DKMT_HANDLE *pResources;
        const D3DKMT_HANDLE *HandleList;
        BOOL *pDiscarded;
        UINT NumAllocations;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    BOOL zero = FALSE;
    for (UINT i = 0; i < req.NumAllocations && req.pDiscarded; i++)
        MimeCopyToUser(req.pDiscarded + i, &zero, sizeof(zero));
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIReclaimAllocations2(PVOID user)
{
    struct {
        D3DKMT_HANDLE hPagingQueue;
        UINT NumAllocations;
        D3DKMT_HANDLE *pResources;
        const D3DKMT_HANDLE *HandleList;
        UINT *pResults;
        ULONG64 PagingFenceValue;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UINT ok = 0; /* D3DDDI_RECLAIM_RESULT_OK */
    for (UINT i = 0; i < req.NumAllocations && req.pResults; i++)
        MimeCopyToUser(req.pResults + i, &ok, sizeof(ok));
    req.PagingFenceValue = 0;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIFlushHeapTransitions(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIChangeVideoMemoryReservation(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISetContextSchedulingPriority(PVOID user)
{
    struct {
        D3DKMT_HANDLE hContext;
        INT Priority;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_CONTEXT *c = wp ? find_context(wp, req.hContext) : nullptr;
    if (c)
        c->Priority = req.Priority;
    UserLeave();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetContextSchedulingPriority(PVOID user)
{
    struct {
        D3DKMT_HANDLE hContext;
        INT Priority;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_CONTEXT *c = wp ? find_context(wp, req.hContext) : nullptr;
    req.Priority = c ? c->Priority : 0;
    UserLeave();
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDISetContextInProcessSchedulingPriority(PVOID user)
{
    struct {
        D3DKMT_HANDLE hContext;
        INT Priority;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_CONTEXT *c = wp ? find_context(wp, req.hContext) : nullptr;
    if (c)
        c->InProcessPriority = req.Priority;
    UserLeave();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetContextInProcessSchedulingPriority(PVOID user)
{
    struct {
        D3DKMT_HANDLE hContext;
        INT Priority;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UserEnter();
    WDDM_PROCESS *wp = wddm_proc(FALSE);
    WDDM_CONTEXT *c = wp ? find_context(wp, req.hContext) : nullptr;
    req.Priority = c ? c->InProcessPriority : 0;
    UserLeave();
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDISetQueuedLimit(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISetDisplayMode(PVOID user)
{
    WDDM_SETDISPLAYMODE req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISetGammaRamp(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISetVidPnSourceOwner(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICheckVidPnExclusiveOwnership(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIQueryVidPnExclusiveOwnership(PVOID user)
{
    if (!user)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICheckOcclusion(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICheckExclusiveOwnership(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICheckMonitorPowerState(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISetProcessDeviceRemovalSupport(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetProcessDeviceRemovalSupport(PVOID user)
{
    if (!user)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIMarkDeviceAsError(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIWaitForIdle(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISetStablePowerState(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISetStereoEnabled(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIInvalidateCache(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIUpdateAllocationProperty(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetRuntimeData(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetSharedPrimaryHandle(PVOID user)
{
    (void)user;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS NTAPI NtGdiDdDDIGetResourcePresentPrivateDriverData(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICheckMultiPlaneOverlaySupport(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICheckMultiPlaneOverlaySupport2(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICheckMultiPlaneOverlaySupport3(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetMultiPlaneOverlayCaps(PVOID user)
{
    if (!user)
        return STATUS_INVALID_PARAMETER;
    /* D3DKMT_GET_MULTIPLANE_OVERLAY_CAPS: hAdapter, VidPnSourceId, MaxPlanes, MaxRGBPlanes, MaxYUVPlanes, OverlayCaps, MaxStretchFactor, MaxShrinkFactor */
    struct {
        D3DKMT_HANDLE hAdapter;
        UINT VidPnSourceId;
        UINT MaxPlanes;
        UINT MaxRGBPlanes;
        UINT MaxYUVPlanes;
        UINT OverlayCaps;
        UINT MaxStretchFactor;
        UINT MaxShrinkFactor;
    } req;
    if (!NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    req.MaxPlanes = 1;
    req.MaxRGBPlanes = 1;
    req.MaxYUVPlanes = 0;
    req.OverlayCaps = 0;
    req.MaxStretchFactor = 0x3F800000u; /* 1.0f */
    req.MaxShrinkFactor = 0x3F800000u;  /* 1.0f */
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIGetPostCompositionCaps(PVOID user)
{
    struct {
        D3DKMT_HANDLE hAdapter;
        UINT VidPnSourceId;
        UINT MaxStretchFactor;
        UINT MaxShrinkFactor;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    req.MaxStretchFactor = 0x3F800000u;
    req.MaxShrinkFactor = 0x3F800000u;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIQueryClockCalibration(PVOID user)
{
    struct {
        D3DKMT_HANDLE hAdapter;
        UINT NodeOrdinal;
        UINT PhysicalAdapterIndex;
        UINT _pad0;
        ULONG64 GpuClockFrequency;
        ULONG64 GpuClockCounter;
        ULONG64 CpuClockCounter;
    } req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    LARGE_INTEGER freq = {}, cnt = KeQueryPerformanceCounter(&freq);
    req.GpuClockFrequency = (ULONG64)(freq.QuadPart ? freq.QuadPart : 10000000ll);
    req.GpuClockCounter = (ULONG64)cnt.QuadPart;
    req.CpuClockCounter = (ULONG64)cnt.QuadPart;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIGetCachedHybridQueryValue(PVOID user)
{
    (void)user;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS NTAPI NtGdiDdDDICacheHybridQueryValue(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISetProcessSchedulingPriorityClass(HANDLE process, UINT priority)
{
    (void)process;
    (void)priority;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetProcessSchedulingPriorityClass(HANDLE process, UINT *priority)
{
    (void)process;
    UINT normal = 2; /* D3DKMT_SCHEDULINGPRIORITYCLASS_NORMAL */
    if (!priority)
        return STATUS_INVALID_PARAMETER;
    return NT_SUCCESS(MimeCopyToUser(priority, &normal, sizeof(normal))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIGetDWMVerticalBlankEvent(PVOID user)
{
    (void)user;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

NTSTATUS NTAPI NtGdiDdDDISetSyncRefreshCountWaitTarget(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetProcessSchedulingPriorityBand(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISetProcessSchedulingPriorityBand(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIAdjustFullscreenGamma(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIConfigureSharedResource(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICheckSharedResourceAccess(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIReleaseProcessVidPnSourceOwners(HANDLE process)
{
    (void)process;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkGetProperties(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkSetProperties(PVOID user)
{
    (void)user;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtBindCompositionSurface(HANDLE surface, UINT flags, UINT buffer_count, UINT reserved, PVOID info,
                                        ULONG64 *out_luid)
{
    (void)surface;
    (void)flags;
    (void)buffer_count;
    (void)reserved;
    static UINT64 next_bind = 1;
    UINT64 id = next_bind++;
    if (info) {
        UCHAR *buf = wddm_alloc(0x520);
        if (buf) {
            if (NT_SUCCESS(MimeCopyFromUser(buf, info, 0x520))) {
                UINT kind = *(UINT *)buf;
                HWND bound_hwnd = (HWND)(ULONG_PTR)*(ULONG64 *)(buf + 0x488);
                if (bound_hwnd) {
                    PEPROCESS cur = PsGetCurrentProcess();
                    UserEnter();
                    if (kind == 2) {
                        UINT cnt = *(UINT *)(buf + 0xA4);
                        if (cnt > 30)
                            cnt = 30;
                        for (UINT i = 0; i < cnt; i++) {
                            HANDLE h = *(HANDLE *)(buf + 0xA8 + 32 * i);
                            if (!h)
                                continue;
                            WDDM_SHARED_OBJ *sh = find_shared_by_nt(h);
                            if (sh && sh->OwnerAlloc && sh->OwnerProcess == cur)
                                sh->OwnerAlloc->BoundHwnd = bound_hwnd;
                        }
                    } else if (kind == 1) {
                        HANDLE h = *(HANDLE *)(buf + 0xA8);
                        if (h) {
                            WDDM_SHARED_OBJ *sh = find_shared_by_nt(h);
                            if (sh && sh->OwnerAlloc && sh->OwnerProcess == cur)
                                sh->OwnerAlloc->BoundHwnd = bound_hwnd;
                        }
                    }
                    UserLeave();
                }
            }
            wddm_free(buf);
        }
    }
    if (out_luid)
        MimeCopyToUser(out_luid, &id, sizeof(id));
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtUnBindCompositionSurface(HANDLE surface, ULONG64 luid)
{
    (void)surface;
    (void)luid;
    return STATUS_SUCCESS;
}

typedef struct WDDM_CREATEHWCONTEXT {
  D3DKMT_HANDLE hDevice;
  UINT NodeOrdinal;
  UINT EngineAffinity;
  UINT Flags;
  UINT PrivateDriverDataSize;
  UINT _pad0;
  VOID *pPrivateDriverData;
  D3DKMT_HANDLE hHwContext;
  UINT _pad1;
} WDDM_CREATEHWCONTEXT;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEHWCONTEXT) == 0x28, "CREATEHWCONTEXT");

typedef struct WDDM_CREATEHWQUEUE {
  D3DKMT_HANDLE hHwContext;
  UINT Flags;
  UINT PrivateDriverDataSize;
  UINT _pad0;
  VOID *pPrivateDriverData;
  D3DKMT_HANDLE hHwQueue;
  D3DKMT_HANDLE hHwQueueProgressFence;
  VOID *HwQueueProgressFenceCPUVirtualAddress;
  D3DGPU_VIRTUAL_ADDRESS HwQueueProgressFenceGPUVirtualAddress;
} WDDM_CREATEHWQUEUE;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEHWQUEUE) == 0x30, "CREATEHWQUEUE");

typedef struct WDDM_SUBMITCMD_HWQ {
  D3DKMT_HANDLE hHwQueue;
  UINT _pad0;
  ULONG64 HwQueueProgressFenceId;
  D3DGPU_VIRTUAL_ADDRESS CommandBuffer;
  UINT CommandLength;
  UINT PrivateDriverDataSize;
  VOID *pPrivateDriverData;
  UINT NumPrimaries;
  UINT _pad1;
  const D3DKMT_HANDLE *WrittenPrimaries;
} WDDM_SUBMITCMD_HWQ;
MIME_STATIC_ASSERT(sizeof(WDDM_SUBMITCMD_HWQ) == 0x38, "SUBMITCMD_HWQ");

typedef struct WDDM_SUBMITSIGNAL_HWQ {
  UINT Flags;
  UINT BroadcastHwQueueCount;
  const D3DKMT_HANDLE *BroadcastHwQueueArray;
  UINT ObjectCount;
  UINT _pad0;
  const D3DKMT_HANDLE *ObjectHandleArray;
  const ULONG64 *FenceValueArray;
} WDDM_SUBMITSIGNAL_HWQ;
MIME_STATIC_ASSERT(sizeof(WDDM_SUBMITSIGNAL_HWQ) == 0x28, "SUBMITSIGNAL_HWQ");

typedef struct WDDM_SUBMITWAIT_HWQ {
  D3DKMT_HANDLE hHwQueue;
  UINT ObjectCount;
  const D3DKMT_HANDLE *ObjectHandleArray;
  const ULONG64 *FenceValueArray;
} WDDM_SUBMITWAIT_HWQ;
MIME_STATIC_ASSERT(sizeof(WDDM_SUBMITWAIT_HWQ) == 0x18, "SUBMITWAIT_HWQ");

typedef struct WDDM_SUBMITPRESENT_HWQ {
  D3DKMT_HANDLE *hHwQueues;
  WDDM_PRESENT PrivatePresentData;
} WDDM_SUBMITPRESENT_HWQ;
MIME_STATIC_ASSERT(sizeof(WDDM_SUBMITPRESENT_HWQ) == 0x5E0,
                   "SUBMITPRESENT_HWQ");

typedef struct WDDM_SUBMITPRESENTBLT_HWQ {
  D3DKMT_HANDLE hHwQueue;
  UINT _pad0;
  ULONG64 HwQueueProgressFenceId;
  WDDM_PRESENT PrivatePresentData;
} WDDM_SUBMITPRESENTBLT_HWQ;
MIME_STATIC_ASSERT(sizeof(WDDM_SUBMITPRESENTBLT_HWQ) == 0x5E8,
                   "SUBMITPRESENTBLT_HWQ");

typedef struct WDDM_OUTPUTDUPL_PRESENT_HWQ {
  D3DKMT_HANDLE hSource;
  UINT VidPnSourceId;
  UINT BroadcastHwQueueCount;
  UINT _pad0;
  D3DKMT_HANDLE *hHwQueues;
  UINT Flags;
  UINT _pad1;
  VOID *pPresentRegions;
  UINT PresentFlags;
  UINT _pad2;
  D3DKMT_HANDLE *BroadcastSrcAllocation;
  ULONG64 Reserved;
} WDDM_OUTPUTDUPL_PRESENT_HWQ;
MIME_STATIC_ASSERT(sizeof(WDDM_OUTPUTDUPL_PRESENT_HWQ) == 0x40,
                   "OUTPUTDUPL_PRESENT_HWQ");

typedef struct WDDM_CANCEL_PRESENTS {
  UINT cbSize;
  D3DKMT_HANDLE hDevice;
  UINT Flags;
  UINT Operation;
  ULONG64 CancelFromPresentId;
  LUID CompSurfaceLuid;
  ULONG64 BindId;
} WDDM_CANCEL_PRESENTS;
MIME_STATIC_ASSERT(sizeof(WDDM_CANCEL_PRESENTS) == 0x28, "CANCEL_PRESENTS");

typedef struct WDDM_NATIVEFENCE_MAP {
  VOID *CurrentValueCpuVa;
  D3DGPU_VIRTUAL_ADDRESS CurrentValueGpuVa;
  D3DGPU_VIRTUAL_ADDRESS MonitoredValueGpuVa;
  ULONG64 Reserved;
} WDDM_NATIVEFENCE_MAP;
MIME_STATIC_ASSERT(sizeof(WDDM_NATIVEFENCE_MAP) == 0x20, "NATIVEFENCE_MAP");

typedef struct WDDM_NATIVEFENCE_INFO {
  ULONG64 InitialFenceValue;
  UINT EngineAffinity;
  UINT Flags;
  WDDM_NATIVEFENCE_MAP NativeFenceMapping;
  ULONG64 Reserved[8];
} WDDM_NATIVEFENCE_INFO;
MIME_STATIC_ASSERT(sizeof(WDDM_NATIVEFENCE_INFO) == 0x70, "NATIVEFENCE_INFO");

typedef struct WDDM_CREATENATIVEFENCE {
  D3DKMT_HANDLE hDevice;
  D3DKMT_HANDLE hSyncObject;
  UCHAR PrivateDriverData[64];
  WDDM_NATIVEFENCE_INFO Info;
  UCHAR Reserved[32];
} WDDM_CREATENATIVEFENCE;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATENATIVEFENCE) == 0xD8, "CREATENATIVEFENCE");

typedef struct WDDM_OPENNATIVEFENCE_NT {
  HANDLE hNtHandle;
  D3DKMT_HANDLE hDevice;
  UINT EngineAffinity;
  UINT Flags;
  D3DKMT_HANDLE hSyncObject;
  WDDM_NATIVEFENCE_MAP NativeFenceMapping;
  UCHAR PrivateDriverData[64];
  UCHAR Reserved[56];
} WDDM_OPENNATIVEFENCE_NT;
MIME_STATIC_ASSERT(sizeof(WDDM_OPENNATIVEFENCE_NT) == 0xB0,
                   "OPENNATIVEFENCE_NT");

typedef struct WDDM_NATIVEFENCE_LOGDETAIL {
  D3DKMT_HANDLE hDevice;
  UINT Flags;
  ULONG64 Reserved[11];
} WDDM_NATIVEFENCE_LOGDETAIL;
MIME_STATIC_ASSERT(sizeof(WDDM_NATIVEFENCE_LOGDETAIL) == 0x60,
                   "NATIVEFENCE_LOGDETAIL");

typedef struct WDDM_CREATEDOORBELL {
  D3DKMT_HANDLE hHwQueue;
  D3DKMT_HANDLE hRingBuffer;
  D3DKMT_HANDLE hRingBufferControl;
  UINT Flags;
  UINT PrivateDriverDataSize;
  UINT _pad0;
  VOID *PrivateDriverData;
  VOID *DoorbellCPUVirtualAddress;
  VOID *DoorbellSecondaryCPUVirtualAddress;
  VOID *DoorbellStatusCPUVirtualAddress;
  VOID *HwQueueProgressFenceLastQueuedValueCPUVirtualAddress;
  D3DKMT_HANDLE hDoorbell;
  UINT _pad1;
} WDDM_CREATEDOORBELL;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEDOORBELL) == 0x48, "CREATEDOORBELL");

typedef struct WDDM_DOORBELL_OP {
  D3DKMT_HANDLE hDoorbell;
  UINT Flags;
} WDDM_DOORBELL_OP;
MIME_STATIC_ASSERT(sizeof(WDDM_DOORBELL_OP) == 0x08, "DOORBELL_OP");

NTSTATUS NTAPI NtGdiDdDDICreateHwContext(PVOID user)
{
  WDDM_CREATEHWCONTEXT req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  if (!wp || !find_device(wp, req.hDevice)) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  WDDM_HWCONTEXT *hc = wddm_alloc(sizeof(*hc));
  if (!hc) {
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  hc->Handle = WDDM_H_HWCTX_BASE + (wp->NextHwCtxId++) * WDDM_H_STEP;
  hc->Device = req.hDevice;
  hc->NodeOrdinal = req.NodeOrdinal;
  hc->EngineAffinity = req.EngineAffinity;
  hc->Flags = req.Flags;
  InsertTailList(&wp->HwContexts, &hc->Link);
  wddm_ht_put(wp, hc->Handle, WDDM_HT_HWCTX, hc);
  req.hHwContext = hc->Handle;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIDestroyHwContext(PVOID user)
{
  D3DKMT_HANDLE h = 0;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&h, user, sizeof(h))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_HWCONTEXT *hc = wp ? find_hwctx(wp, h) : nullptr;
  if (!hc) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  RemoveEntryList(&hc->Link);
  wddm_ht_del(wp, hc->Handle, WDDM_HT_HWCTX);
  wddm_free(hc);
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICreateHwQueue(PVOID user)
{
  WDDM_CREATEHWQUEUE req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  if (!wp) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  WDDM_HWCONTEXT *hc = find_hwctx(wp, req.hHwContext);
  WDDM_CONTEXT *ctx = hc ? nullptr : find_context(wp, req.hHwContext);
  if (!hc && !ctx) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  D3DKMT_HANDLE dev = hc ? hc->Device : ctx->Device;
  WDDM_SYNC *s = create_sync_internal(
    wp, dev, WDDM_SYNC_MONITORED_FENCE, 0, 0, nullptr);
  if (!s) {
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  WDDM_HWQUEUE *hq = wddm_alloc(sizeof(*hq));
  if (!hq) {
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  hq->Handle = WDDM_H_HWQ_BASE + (wp->NextHwQId++) * WDDM_H_STEP;
  hq->HwContext = req.hHwContext;
  hq->Device = dev;
  hq->Flags = req.Flags;
  hq->ProgressFence = s;
  InsertTailList(&wp->HwQueues, &hq->Link);
  wddm_ht_put(wp, hq->Handle, WDDM_HT_HWQ, hq);

  req.hHwQueue = hq->Handle;
  req.hHwQueueProgressFence = s->Handle;
  req.HwQueueProgressFenceCPUVirtualAddress = s->CpuVa;
  req.HwQueueProgressFenceGPUVirtualAddress = s->GpuVa;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIDestroyHwQueue(PVOID user)
{
  D3DKMT_HANDLE h = 0;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&h, user, sizeof(h))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_HWQUEUE *hq = wp ? find_hwq(wp, h) : nullptr;
  if (!hq) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  RemoveEntryList(&hq->Link);
  wddm_ht_del(wp, hq->Handle, WDDM_HT_HWQ);
  wddm_free(hq);
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISubmitCommandToHwQueue(PVOID user)
{
  WDDM_SUBMITCMD_HWQ req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_HWQUEUE *hq = wp ? find_hwq(wp, req.hHwQueue) : nullptr;
  if (!hq) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  if (hq->ProgressFence)
    sync_advance_fence(hq->ProgressFence, req.HwQueueProgressFenceId);
  UserLeave();

  if (req.pPrivateDriverData && req.PrivateDriverDataSize == 304)
    wddm_process_warp_sync_cmd(
      (PUCHAR)req.pPrivateDriverData + 280, FALSE, nullptr);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISubmitSignalSyncObjectsToHwQueue(PVOID user)
{
  WDDM_SUBMITSIGNAL_HWQ req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  HANDLE events[64];
  UINT n_events = 0;
  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  for (UINT i = 0; wp && i < req.ObjectCount; i++) {
    D3DKMT_HANDLE h = 0;
    ULONG64 val = 0;
    if (!req.ObjectHandleArray ||
        !NT_SUCCESS(MimeCopyFromUser(&h, req.ObjectHandleArray + i, sizeof(h))))
      break;
    WDDM_SYNC *s = find_sync(wp, h);
    if (!s)
      continue;
    if (s->Type == WDDM_SYNC_CPU_NOTIFICATION) {
      if (s->AsyncEvent && n_events < 64)
        events[n_events++] = s->AsyncEvent;
    }
    else {
      if (req.FenceValueArray)
        MimeCopyFromUser(&val, req.FenceValueArray + i, sizeof(val));
      sync_advance_fence(s, val);
    }
  }
  UserLeave();

  for (UINT i = 0; i < n_events; i++)
    wddm_signal_user_event(events[i]);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISubmitWaitForSyncObjectsToHwQueue(PVOID user)
{
  WDDM_SUBMITWAIT_HWQ req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_HWQUEUE *hq = wp ? find_hwq(wp, req.hHwQueue) : nullptr;
  UserLeave();
  return hq ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI NtDxgkSubmitPresentToHwQueue(PVOID user)
{
  WDDM_SUBMITPRESENT_HWQ *req = wddm_alloc(sizeof(*req));
  if (!req)
    return STATUS_NO_MEMORY;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(req, user, sizeof(*req)))) {
    wddm_free(req);
    return STATUS_INVALID_PARAMETER;
  }

  NTSTATUS st = wddm_present_internal(&req->PrivatePresentData);
  wddm_free(req);
  return st;
}

NTSTATUS NTAPI NtDxgkSubmitPresentBltToHwQueue(PVOID user)
{
  WDDM_SUBMITPRESENTBLT_HWQ *req = wddm_alloc(sizeof(*req));
  if (!req)
    return STATUS_NO_MEMORY;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(req, user, sizeof(*req)))) {
    wddm_free(req);
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_HWQUEUE *hq = wp ? find_hwq(wp, req->hHwQueue) : nullptr;
  if (hq && hq->ProgressFence)
    sync_advance_fence(hq->ProgressFence, req->HwQueueProgressFenceId);
  UserLeave();

  NTSTATUS st = wddm_present_internal(&req->PrivatePresentData);
  wddm_free(req);
  return st;
}

NTSTATUS NTAPI NtDxgkOutputDuplPresentToHwQueue(PVOID user)
{
  WDDM_OUTPUTDUPL_PRESENT_HWQ req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  if (wp) {
    LARGE_INTEGER now = KeQueryPerformanceCounter(nullptr);
    for (LIST_ENTRY *e = wp->OutputDupls.Flink; e != &wp->OutputDupls;
         e = e->Flink) {
      WDDM_OUTPUT_DUPL *od = CONTAINING_RECORD(e, WDDM_OUTPUT_DUPL, Link);
      if (od->VidPnSourceId == req.VidPnSourceId) {
        od->LastPresentTime = (ULONG64)now.QuadPart;
        od->AccumulatedFrames++;
      }
    }
  }
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkCancelPresents(PVOID user)
{
  UINT cb_size = 0;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&cb_size, user, sizeof(cb_size))))
    return STATUS_INVALID_PARAMETER;
  if (cb_size < 0x10 || cb_size > 0x100)
    return STATUS_INVALID_PARAMETER;

  WDDM_CANCEL_PRESENTS req = {};
  SIZE_T copy_sz = cb_size < sizeof(req) ? cb_size : sizeof(req);
  if (!NT_SUCCESS(MimeCopyFromUser(&req, user, copy_sz)))
    return STATUS_ACCESS_VIOLATION;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  BOOLEAN ok = !req.hDevice || (wp && find_device(wp, req.hDevice) != nullptr);
  UserLeave();
  return ok ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI NtDxgkCreateNativeFence(PVOID user)
{
  WDDM_CREATENATIVEFENCE req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_DEVICE *dev = wp ? find_device(wp, req.hDevice) : nullptr;
  if (!dev) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  WDDM_SYNC *s = create_sync_internal(
    wp, req.hDevice, WDDM_SYNC_NATIVE_FENCE, req.Info.Flags,
    req.Info.InitialFenceValue, nullptr);
  if (!s) {
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  WDDM_SHARED_OBJ *sh = wddm_alloc(sizeof(*sh));
  if (sh) {
    sh->GlobalHandle = WDDM_H_SHARE_BASE +
      (g_wddm_next_share_id++) * WDDM_H_STEP;
    sh->IsSync = TRUE;
    sh->IsNativeFence = TRUE;
    sh->AdapterLuid = dev->AdapterLuid;
    sh->SyncType = WDDM_SYNC_NATIVE_FENCE;
    sh->FenceValue = s->FenceValue;
    InsertTailList(&g_wddm_shared, &sh->Link);
    s->SharedHandle = sh->GlobalHandle;
  }

  req.hSyncObject = s->Handle;
  req.Info.NativeFenceMapping.CurrentValueCpuVa = s->CpuVa;
  req.Info.NativeFenceMapping.CurrentValueGpuVa = s->GpuVa;
  req.Info.NativeFenceMapping.MonitoredValueGpuVa = s->MonitoredGpuVa;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkOpenNativeFenceFromNtHandle(PVOID user)
{
  WDDM_OPENNATIVEFENCE_NT req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_SHARED_OBJ *sh = find_shared_by_nt(req.hNtHandle);
  if (!wp || !find_device(wp, req.hDevice) || !sh || !sh->IsSync) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  WDDM_SYNC *s = create_sync_internal(
    wp, req.hDevice, WDDM_SYNC_NATIVE_FENCE, req.Flags, sh->FenceValue,
    nullptr);
  if (!s) {
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  req.hSyncObject = s->Handle;
  req.NativeFenceMapping.CurrentValueCpuVa = s->CpuVa;
  req.NativeFenceMapping.CurrentValueGpuVa = s->GpuVa;
  req.NativeFenceMapping.MonitoredValueGpuVa = s->MonitoredGpuVa;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkGetNativeFenceLogDetail(PVOID user)
{
  WDDM_NATIVEFENCE_LOGDETAIL req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  memset(req.Reserved, 0, sizeof(req.Reserved));
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkCreateDoorbell(PVOID user)
{
  WDDM_CREATEDOORBELL req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_HWQUEUE *hq = wp ? find_hwq(wp, req.hHwQueue) : nullptr;
  if (!hq) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  WDDM_DOORBELL *db = wddm_alloc(sizeof(*db));
  if (!db) {
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  db->CpuVa = wddm_alloc_user(0x1000);
  db->StatusCpuVa = wddm_alloc_user(0x1000);
  db->LastQueuedCpuVa = wddm_alloc_user(0x1000);
  if (!db->CpuVa || !db->StatusCpuVa || !db->LastQueuedCpuVa) {
    wddm_free_user(db->CpuVa);
    wddm_free_user(db->StatusCpuVa);
    wddm_free_user(db->LastQueuedCpuVa);
    wddm_free(db);
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  UINT status_val = 0;
  MimeCopyToUser(db->StatusCpuVa, &status_val, sizeof(status_val));
  db->Handle = WDDM_H_DB_BASE + (wp->NextDbId++) * WDDM_H_STEP;
  db->HwQueue = req.hHwQueue;
  db->Flags = req.Flags;
  InsertTailList(&wp->Doorbells, &db->Link);
  wddm_ht_put(wp, db->Handle, WDDM_HT_DB, db);

  req.hDoorbell = db->Handle;
  req.DoorbellCPUVirtualAddress = db->CpuVa;
  req.DoorbellSecondaryCPUVirtualAddress = db->SecondaryCpuVa;
  req.DoorbellStatusCPUVirtualAddress = db->StatusCpuVa;
  req.HwQueueProgressFenceLastQueuedValueCPUVirtualAddress =
    db->LastQueuedCpuVa;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkConnectDoorbell(PVOID user)
{
  WDDM_DOORBELL_OP req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_DOORBELL *db = wp ? find_doorbell(wp, req.hDoorbell) : nullptr;
  if (!db) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  db->Connected = TRUE;
  UINT connected_status = 0;
  if (db->StatusCpuVa)
    MimeCopyToUser(
      db->StatusCpuVa, &connected_status, sizeof(connected_status));
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkDestroyDoorbell(PVOID user)
{
  D3DKMT_HANDLE h = 0;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&h, user, sizeof(h))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_DOORBELL *db = wp ? find_doorbell(wp, h) : nullptr;
  if (!db) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  RemoveEntryList(&db->Link);
  wddm_ht_del(wp, db->Handle, WDDM_HT_DB);
  PVOID cpu = db->CpuVa;
  PVOID sec = db->SecondaryCpuVa;
  PVOID st = db->StatusCpuVa;
  PVOID lq = db->LastQueuedCpuVa;
  wddm_free(db);
  UserLeave();

  wddm_free_user(cpu);
  wddm_free_user(sec);
  wddm_free_user(st);
  wddm_free_user(lq);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkNotifyWorkSubmission(PVOID user)
{
  WDDM_DOORBELL_OP req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_DOORBELL *db = wp ? find_doorbell(wp, req.hDoorbell) : nullptr;
  if (!db) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  WDDM_HWQUEUE *hq = find_hwq(wp, db->HwQueue);
  if (hq && hq->ProgressFence && db->LastQueuedCpuVa) {
    ULONG64 queued = 0;
    if (NT_SUCCESS(MimeCopyFromUser(&queued, db->LastQueuedCpuVa,
                                    sizeof(queued))))
      sync_advance_fence(hq->ProgressFence, queued);
  }
  UserLeave();
  return STATUS_SUCCESS;
}

typedef struct WDDM_CREATESWAPCHAIN {
  UINT NewSurfaceCount;
  UINT _pad0;
  VOID *pNewSurfaces;
  UINT MetaDataSize;
  UINT _pad1;
  VOID *pMetaData;
  BOOL bProducer;
  BOOL bCanUseForTearing;
  HANDLE hEvent;
  HANDLE hNtSwapChain;
  UINT Flags;
  UINT _pad2;
} WDDM_CREATESWAPCHAIN;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATESWAPCHAIN) == 0x40, "CREATESWAPCHAIN");

typedef struct WDDM_OPENSWAPCHAIN {
  HANDLE hNtSwapChain;
  HANDLE hEvent;
  BOOL bProducer;
  UINT _pad0;
  LUID AdapterLuid;
  UINT SurfaceCount;
  UINT _pad1;
  VOID *pSurfaces;
  UINT MetaDataSize;
  UINT _pad2;
  VOID *pMetaData;
  UINT Flags;
  UINT _pad3;
  ULONG64 Reserved;
} WDDM_OPENSWAPCHAIN;
MIME_STATIC_ASSERT(sizeof(WDDM_OPENSWAPCHAIN) == 0x50, "OPENSWAPCHAIN");

typedef struct WDDM_ACQUIRESWAPCHAIN {
  HANDLE hNtSwapChain;
  BOOL bProducer;
  BOOL bDeferred;
  UINT WaitTimeout;
  UINT _pad0;
  VOID *pMetaData;
  UINT MetaDataSize;
  UINT _pad1;
  UINT SurfaceIdx;
  UINT _pad2;
  ULONG64 Reserved0[2];
  UINT AcquiredStatus;
  UINT _pad3;
  ULONG64 Reserved1;
  UINT SurfaceAttributes;
  UINT _pad4;
  LUID Luid;
  UINT PresentCount;
  UINT _pad5;
  ULONG64 PresentId;
  ULONG64 Reserved2;
  ULONG64 Reserved3;
} WDDM_ACQUIRESWAPCHAIN;
MIME_STATIC_ASSERT(sizeof(WDDM_ACQUIRESWAPCHAIN) == 0x80, "ACQUIRESWAPCHAIN");

typedef struct WDDM_RELEASESWAPCHAIN {
  HANDLE hNtSwapChain;
  BOOL bProducer;
  UINT ReleaseSurfaceIdx;
  LUID Luid;
  ULONG64 PresentId;
  VOID *pMetaData;
  UINT MetaDataSize;
  UINT _pad0;
  BOOL bDeferred;
  UINT _pad1;
  ULONG64 Reserved;
} WDDM_RELEASESWAPCHAIN;
MIME_STATIC_ASSERT(sizeof(WDDM_RELEASESWAPCHAIN) == 0x40, "RELEASESWAPCHAIN");

typedef struct WDDM_ABANDONSWAPCHAIN {
  HANDLE hNtSwapChain;
} WDDM_ABANDONSWAPCHAIN;
MIME_STATIC_ASSERT(sizeof(WDDM_ABANDONSWAPCHAIN) == 0x08, "ABANDONSWAPCHAIN");

typedef struct WDDM_ADDSURFACETOSWAPCHAIN {
  HANDLE hNtSwapChain;
  HANDLE hNtSurface;
  UINT SurfaceAttributes;
  UINT _pad0;
  UINT NewSurfaceIdx;
  UINT _pad1;
} WDDM_ADDSURFACETOSWAPCHAIN;
MIME_STATIC_ASSERT(sizeof(WDDM_ADDSURFACETOSWAPCHAIN) == 0x20,
                   "ADDSURFACETOSWAPCHAIN");

typedef struct WDDM_REMOVESURFACEFROMSWAPCHAIN {
  HANDLE hNtSwapChain;
  HANDLE hNtSurface;
  UINT SurfaceIdx;
  UINT Flags;
  ULONG64 Reserved;
} WDDM_REMOVESURFACEFROMSWAPCHAIN;
MIME_STATIC_ASSERT(sizeof(WDDM_REMOVESURFACEFROMSWAPCHAIN) == 0x20,
                   "REMOVESURFACEFROMSWAPCHAIN");

typedef struct WDDM_GETSETSWAPCHAINMETADATA {
  HANDLE hNtSwapChain;
  VOID *pBuffer;
  UINT BufferSize;
  BOOL bSetMetaData;
  BOOL bGlobalMetaData;
  UINT _pad0;
  UINT DataCopied;
  UINT _pad1;
} WDDM_GETSETSWAPCHAINMETADATA;
MIME_STATIC_ASSERT(sizeof(WDDM_GETSETSWAPCHAINMETADATA) == 0x28,
                   "GETSETSWAPCHAINMETADATA");

typedef struct WDDM_GETSWAPCHAINSURFPHYS {
  HANDLE hNtSwapChain;
  ULONG64 PhysicalAddress;
} WDDM_GETSWAPCHAINSURFPHYS;
MIME_STATIC_ASSERT(sizeof(WDDM_GETSWAPCHAINSURFPHYS) == 0x10,
                   "GETSWAPCHAINSURFPHYS");

typedef struct WDDM_UNORDEREDPRESENTSWAPCHAIN {
  HANDLE hNtSwapChain;
  UINT SurfaceIdx;
  UINT _pad0;
  LUID Luid;
  ULONG64 PresentId;
  VOID *pMetaData;
  UINT MetaDataSize;
  UINT Flags;
  ULONG64 Reserved;
} WDDM_UNORDEREDPRESENTSWAPCHAIN;
MIME_STATIC_ASSERT(sizeof(WDDM_UNORDEREDPRESENTSWAPCHAIN) == 0x38,
                   "UNORDEREDPRESENTSWAPCHAIN");

typedef struct WDDM_SETDODINDIRECTSWAPCHAIN {
  LUID AdapterLuid;
  UINT VidPnSourceId;
  UINT Flags;
  HANDLE hNtSwapChain;
  ULONG64 Reserved;
} WDDM_SETDODINDIRECTSWAPCHAIN;
MIME_STATIC_ASSERT(sizeof(WDDM_SETDODINDIRECTSWAPCHAIN) == 0x20,
                   "SETDODINDIRECTSWAPCHAIN");

typedef struct WDDM_GETSHAREDRESLUID_FLIPMGR {
  HANDLE hNtSurface;
  LUID AdapterLuid;
  ULONG64 Reserved;
} WDDM_GETSHAREDRESLUID_FLIPMGR;
MIME_STATIC_ASSERT(sizeof(WDDM_GETSHAREDRESLUID_FLIPMGR) == 0x18,
                   "GETSHAREDRESLUID_FLIPMGR");

typedef struct WDDM_OVERLAYINFO {
  D3DKMT_HANDLE hAllocation;
  UINT _pad0;
  ULONG64 PrivateDriverDataSize;
  VOID *pPrivateDriverData;
  RECT DstRect;
  RECT SrcRect;
  UINT Flags;
  UINT ColorKey;
} WDDM_OVERLAYINFO;
MIME_STATIC_ASSERT(sizeof(WDDM_OVERLAYINFO) == 0x40, "OVERLAYINFO");

typedef struct WDDM_CREATEOVERLAY {
  UINT VidPnSourceId;
  D3DKMT_HANDLE hDevice;
  WDDM_OVERLAYINFO OverlayInfo;
  D3DKMT_HANDLE hOverlay;
  UINT _pad0;
} WDDM_CREATEOVERLAY;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEOVERLAY) == 0x50, "CREATEOVERLAY");

typedef struct WDDM_UPDATEOVERLAY {
  D3DKMT_HANDLE hDevice;
  D3DKMT_HANDLE hOverlay;
  UCHAR OverlayInfo[0x38];
} WDDM_UPDATEOVERLAY;
MIME_STATIC_ASSERT(sizeof(WDDM_UPDATEOVERLAY) == 0x40, "UPDATEOVERLAY");

typedef struct WDDM_FLIPOVERLAY {
  D3DKMT_HANDLE hDevice;
  D3DKMT_HANDLE hOverlay;
  D3DKMT_HANDLE hSource;
  UINT _pad0;
  VOID *pPrivateDriverData;
  UINT PrivateDriverDataSize;
  UINT _pad1;
} WDDM_FLIPOVERLAY;
MIME_STATIC_ASSERT(sizeof(WDDM_FLIPOVERLAY) == 0x20, "FLIPOVERLAY");

typedef struct WDDM_DESTROYOVERLAY {
  D3DKMT_HANDLE hDevice;
  D3DKMT_HANDLE hOverlay;
} WDDM_DESTROYOVERLAY;
MIME_STATIC_ASSERT(sizeof(WDDM_DESTROYOVERLAY) == 0x08, "DESTROYOVERLAY");

typedef struct WDDM_GETOVERLAYSTATE {
  D3DKMT_HANDLE hDevice;
  D3DKMT_HANDLE hOverlay;
  BOOLEAN OverlayEnabled;
  UCHAR _pad0[3];
} WDDM_GETOVERLAYSTATE;
MIME_STATIC_ASSERT(sizeof(WDDM_GETOVERLAYSTATE) == 0x0C, "GETOVERLAYSTATE");

typedef struct WDDM_CREATEOUTPUTDUPL {
  D3DKMT_HANDLE hAdapter;
  UINT VidPnSourceId;
  UINT KeyedMutexCount;
  UINT RequiredKeyedMutexCount;
  D3DKMT_HANDLE KeyedMutexes[4];
  UINT Flags;
  UINT _pad0;
  ULONG64 Reserved;
} WDDM_CREATEOUTPUTDUPL;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEOUTPUTDUPL) == 0x30, "CREATEOUTPUTDUPL");

typedef struct WDDM_DESTROYOUTPUTDUPL {
  D3DKMT_HANDLE hAdapter;
  UINT VidPnSourceId;
  BOOL bDestroyAllContexts;
} WDDM_DESTROYOUTPUTDUPL;
MIME_STATIC_ASSERT(sizeof(WDDM_DESTROYOUTPUTDUPL) == 0x0C, "DESTROYOUTPUTDUPL");

typedef struct WDDM_OUTPUTDUPL_FRAMEINFO {
  D3DKMT_HANDLE hAdapter;
  UINT VidPnSourceId;
  ULONG64 LastPresentTime;
  ULONG64 LastMouseUpdateTime;
  UINT AccumulatedFrames;
  BOOL RectsCoalesced;
  BOOL ProtectedContentMaskedOut;
  POINT PointerPosition;
  BOOL PointerVisible;
  UINT TotalMetadataBufferSize;
  UINT PointerShapeBufferSize;
} WDDM_OUTPUTDUPL_FRAMEINFO;
MIME_STATIC_ASSERT(sizeof(WDDM_OUTPUTDUPL_FRAMEINFO) == 0x38,
                   "OUTPUTDUPL_FRAMEINFO");

typedef struct WDDM_OUTPUTDUPL_METADATA {
  D3DKMT_HANDLE hAdapter;
  UINT VidPnSourceId;
  UINT BufferSize;
  UINT _pad0;
  VOID *pBuffer;
  UINT BufferSizeRequired;
  UINT Type;
} WDDM_OUTPUTDUPL_METADATA;
MIME_STATIC_ASSERT(sizeof(WDDM_OUTPUTDUPL_METADATA) == 0x20,
                   "OUTPUTDUPL_METADATA");

typedef struct WDDM_OUTPUTDUPL_POINTERSHAPE {
  D3DKMT_HANDLE hAdapter;
  UINT VidPnSourceId;
  UINT BufferSize;
  UINT _pad0;
  VOID *pBuffer;
  UINT BufferSizeRequired;
  UINT Type;
  UINT Width;
  UINT Height;
  UINT Pitch;
  POINT HotSpot;
  UINT _pad1;
} WDDM_OUTPUTDUPL_POINTERSHAPE;
MIME_STATIC_ASSERT(sizeof(WDDM_OUTPUTDUPL_POINTERSHAPE) == 0x38,
                   "OUTPUTDUPL_POINTERSHAPE");

typedef struct WDDM_OUTPUTDUPL_PRESENT {
  D3DKMT_HANDLE hContext;
  D3DKMT_HANDLE hSource;
  UINT VidPnSourceId;
  UINT BroadcastContextCount;
  D3DKMT_HANDLE BroadcastContext[64];
  UINT PresentInstance;
  UINT Flags;
  VOID *pPresentRegions;
  D3DKMT_HANDLE *BroadcastSrcAllocation;
  UINT PresentFlags;
  UINT _pad0;
  ULONG64 Reserved;
} WDDM_OUTPUTDUPL_PRESENT;
MIME_STATIC_ASSERT(sizeof(WDDM_OUTPUTDUPL_PRESENT) == 0x138,
                   "OUTPUTDUPL_PRESENT");

typedef struct WDDM_OUTPUTDUPL_RELEASE {
  D3DKMT_HANDLE hAdapter;
  UINT VidPnSourceId;
  UINT NextKeyMutexIdx;
} WDDM_OUTPUTDUPL_RELEASE;
MIME_STATIC_ASSERT(sizeof(WDDM_OUTPUTDUPL_RELEASE) == 0x0C,
                   "OUTPUTDUPL_RELEASE");

typedef struct WDDM_DISPMGR_CREATE {
  UINT Flags;
  UINT _pad0;
  POBJECT_ATTRIBUTES pObjectAttributes;
  HANDLE hDispMgr;
} WDDM_DISPMGR_CREATE;
MIME_STATIC_ASSERT(sizeof(WDDM_DISPMGR_CREATE) == 0x18, "DISPMGR_CREATE");

typedef struct WDDM_DISPMGR_SOURCE_OP {
  HANDLE hDispMgr;
  UINT OpCode;
  UINT VidPnSourceId;
  UINT Flags;
  UINT _pad0;
} WDDM_DISPMGR_SOURCE_OP;
MIME_STATIC_ASSERT(sizeof(WDDM_DISPMGR_SOURCE_OP) == 0x18, "DISPMGR_SOURCE_OP");

typedef struct WDDM_DISPMGR_TARGET_OP {
  HANDLE hDispMgr;
  UINT OpCode;
  UINT TargetId;
  LUID AdapterLuid;
  UINT Flags;
  UINT _pad0;
  VOID *pData;
  UINT DataSize;
  UINT _pad1;
  ULONG64 Reserved;
} WDDM_DISPMGR_TARGET_OP;
MIME_STATIC_ASSERT(sizeof(WDDM_DISPMGR_TARGET_OP) == 0x38, "DISPMGR_TARGET_OP");

typedef struct WDDM_DISPMGR_OP {
  UINT OpCode;
  UINT Flags;
  HANDLE hDispMgr;
  LUID AdapterLuid;
  UINT TargetId;
  UINT _pad0;
} WDDM_DISPMGR_OP;
MIME_STATIC_ASSERT(sizeof(WDDM_DISPMGR_OP) == 0x20, "DISPMGR_OP");

typedef struct WDDM_DDISPLAY_ENUM {
  UINT Flags;
  UINT Count;
  VOID *pDevices;
  UINT Size;
  UINT _pad0;
  ULONG64 Reserved;
} WDDM_DDISPLAY_ENUM;
MIME_STATIC_ASSERT(sizeof(WDDM_DDISPLAY_ENUM) == 0x20, "DDISPLAY_ENUM");

typedef struct WDDM_DISPLAYPORT_OP {
  LUID AdapterLuid;
  UINT TargetId;
  UINT OpCode;
} WDDM_DISPLAYPORT_OP;
MIME_STATIC_ASSERT(sizeof(WDDM_DISPLAYPORT_OP) == 0x10, "DISPLAYPORT_OP");

typedef struct WDDM_MUX_PREPARE {
  UCHAR Raw[0xF8];
} WDDM_MUX_PREPARE;
MIME_STATIC_ASSERT(sizeof(WDDM_MUX_PREPARE) == 0xF8, "MUX_PREPARE");

typedef struct WDDM_MUX_EXECUTE {
  UCHAR Raw[0xE8];
} WDDM_MUX_EXECUTE;
MIME_STATIC_ASSERT(sizeof(WDDM_MUX_EXECUTE) == 0xE8, "MUX_EXECUTE");

typedef struct WDDM_MUX_FINISH {
  UCHAR Raw[0xE0];
} WDDM_MUX_FINISH;
MIME_STATIC_ASSERT(sizeof(WDDM_MUX_FINISH) == 0xE0, "MUX_FINISH");

NTSTATUS NTAPI NtGdiDdDDICreateSwapChain(PVOID user)
{
  WDDM_CREATESWAPCHAIN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  if (req.NewSurfaceCount > 64 || req.MetaDataSize > 1024 * 1024)
    return STATUS_INVALID_PARAMETER;

  HANDLE h_nt = nullptr;
  PVOID nt_obj = nullptr;
  NTSTATUS st = wddm_create_nt_event_obj(EVENT_ALL_ACCESS, &h_nt, &nt_obj);
  if (!NT_SUCCESS(st))
    return st;

  WDDM_SWAPCHAIN *sc = wddm_alloc(sizeof(*sc));
  if (!sc) {
    ObDereferenceObject(nt_obj);
    ZwClose(h_nt);
    return STATUS_NO_MEMORY;
  }

  UINT h_def = KmtDefaultAdapterHandle();
  KmtLookupAdapter(h_def, &sc->AdapterLuid, nullptr, nullptr);
  sc->NtObject = nt_obj;
  sc->Flags = req.Flags;
  sc->SurfaceCap = req.NewSurfaceCount > 8 ? req.NewSurfaceCount : 8;
  sc->Surfaces = wddm_alloc(sizeof(WDDM_SWAPCHAIN_SURF) * sc->SurfaceCap);
  if (!sc->Surfaces) {
    ObDereferenceObject(nt_obj);
    ZwClose(h_nt);
    wddm_free(sc);
    return STATUS_NO_MEMORY;
  }

  for (UINT i = 0; i < req.NewSurfaceCount; i++) {
    sc->Surfaces[i].PhysicalAddress = 0x100000000ull + ((ULONG64)i << 20);
    sc->SurfaceCount++;
  }

  if (req.pMetaData && req.MetaDataSize) {
    sc->MetaData = wddm_alloc(req.MetaDataSize);
    if (sc->MetaData &&
        NT_SUCCESS(MimeCopyFromUser(sc->MetaData, req.pMetaData,
                                    req.MetaDataSize)))
      sc->MetaDataSize = req.MetaDataSize;
  }

  UserEnter();
  InsertTailList(&g_wddm_swapchains, &sc->Link);
  UserLeave();

  req.hNtSwapChain = h_nt;
  if (!NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))) {
    ZwClose(h_nt);
    return STATUS_ACCESS_VIOLATION;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIOpenSwapChain(PVOID user)
{
  WDDM_OPENSWAPCHAIN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SWAPCHAIN *sc = find_swapchain_by_nt(req.hNtSwapChain);
  if (!sc || sc->Abandoned) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  req.AdapterLuid = sc->AdapterLuid;
  req.SurfaceCount = sc->SurfaceCount;
  req.Flags = sc->Flags;
  if (req.pMetaData && sc->MetaData && sc->MetaDataSize &&
      req.MetaDataSize >= sc->MetaDataSize) {
    MimeCopyToUser(req.pMetaData, sc->MetaData, sc->MetaDataSize);
    req.MetaDataSize = sc->MetaDataSize;
  }
  else {
    req.MetaDataSize = sc->MetaDataSize;
  }
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIAcquireSwapChain(PVOID user)
{
  WDDM_ACQUIRESWAPCHAIN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SWAPCHAIN *sc = find_swapchain_by_nt(req.hNtSwapChain);
  if (!sc || sc->Abandoned) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  UINT idx = sc->SurfaceCount ? (sc->NextAcquireIdx % sc->SurfaceCount) : 0;
  sc->NextAcquireIdx++;
  if (idx < sc->SurfaceCount)
    sc->Surfaces[idx].InUse = TRUE;

  req.SurfaceIdx = idx;
  req.Luid = sc->AdapterLuid;
  req.PresentId = sc->PresentId;
  req.AcquiredStatus = 0;
  if (req.pMetaData && sc->MetaData && sc->MetaDataSize) {
    UINT copy = req.MetaDataSize < sc->MetaDataSize
      ? req.MetaDataSize : sc->MetaDataSize;
    if (copy)
      MimeCopyToUser(req.pMetaData, sc->MetaData, copy);
    req.MetaDataSize = copy;
  }
  else {
    req.MetaDataSize = 0;
  }
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIReleaseSwapChain(PVOID user)
{
  WDDM_RELEASESWAPCHAIN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SWAPCHAIN *sc = find_swapchain_by_nt(req.hNtSwapChain);
  if (!sc || sc->Abandoned) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  if (req.ReleaseSurfaceIdx < sc->SurfaceCount)
    sc->Surfaces[req.ReleaseSurfaceIdx].InUse = FALSE;
  sc->PresentId++;

  if (req.pMetaData && req.MetaDataSize && req.MetaDataSize <= 1024 * 1024) {
    PVOID buf = wddm_alloc(req.MetaDataSize);
    if (buf && NT_SUCCESS(MimeCopyFromUser(buf, req.pMetaData,
                                           req.MetaDataSize))) {
      wddm_free(sc->MetaData);
      sc->MetaData = buf;
      sc->MetaDataSize = req.MetaDataSize;
    }
    else {
      wddm_free(buf);
    }
  }

  req.Luid = sc->AdapterLuid;
  req.PresentId = sc->PresentId;
  req.bDeferred = FALSE;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIAbandonSwapChain(PVOID user)
{
  WDDM_ABANDONSWAPCHAIN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SWAPCHAIN *sc = find_swapchain_by_nt(req.hNtSwapChain);
  if (sc)
    sc->Abandoned = TRUE;
  UserLeave();
  return sc ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI NtGdiDdDDIAddSurfaceToSwapChain(PVOID user)
{
  WDDM_ADDSURFACETOSWAPCHAIN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SWAPCHAIN *sc = find_swapchain_by_nt(req.hNtSwapChain);
  if (!sc || sc->Abandoned) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  if (sc->SurfaceCount >= sc->SurfaceCap) {
    UINT new_cap = sc->SurfaceCap ? sc->SurfaceCap * 2 : 8;
    if (new_cap > 256) {
      UserLeave();
      return STATUS_NO_MEMORY;
    }
    WDDM_SWAPCHAIN_SURF *arr = wddm_alloc(sizeof(*arr) * new_cap);
    if (!arr) {
      UserLeave();
      return STATUS_NO_MEMORY;
    }
    if (sc->Surfaces && sc->SurfaceCount)
      memcpy(arr, sc->Surfaces, sizeof(*arr) * sc->SurfaceCount);
    wddm_free(sc->Surfaces);
    sc->Surfaces = arr;
    sc->SurfaceCap = new_cap;
  }

  UINT idx = sc->SurfaceCount++;
  sc->Surfaces[idx].NtSurface = req.hNtSurface;
  sc->Surfaces[idx].Attributes = req.SurfaceAttributes;
  sc->Surfaces[idx].PhysicalAddress = 0x100000000ull + ((ULONG64)idx << 20);
  req.NewSurfaceIdx = idx;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIRemoveSurfaceFromSwapChain(PVOID user)
{
  WDDM_REMOVESURFACEFROMSWAPCHAIN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SWAPCHAIN *sc = find_swapchain_by_nt(req.hNtSwapChain);
  if (!sc) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  if (req.SurfaceIdx < sc->SurfaceCount) {
    for (UINT i = req.SurfaceIdx + 1; i < sc->SurfaceCount; i++)
      sc->Surfaces[i - 1] = sc->Surfaces[i];
    sc->SurfaceCount--;
  }
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetSetSwapChainMetadata(PVOID user)
{
  WDDM_GETSETSWAPCHAINMETADATA req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SWAPCHAIN *sc = find_swapchain_by_nt(req.hNtSwapChain);
  if (!sc) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  PVOID *slot = req.bGlobalMetaData ? &sc->GlobalMetaData : &sc->MetaData;
  UINT *slot_sz = req.bGlobalMetaData
    ? &sc->GlobalMetaDataSize : &sc->MetaDataSize;

  if (req.bSetMetaData) {
    if (req.BufferSize > 1024 * 1024) {
      UserLeave();
      return STATUS_INVALID_PARAMETER;
    }
    PVOID buf = req.BufferSize ? wddm_alloc(req.BufferSize) : nullptr;
    if (req.BufferSize && (!buf || !req.pBuffer ||
        !NT_SUCCESS(MimeCopyFromUser(buf, req.pBuffer, req.BufferSize)))) {
      wddm_free(buf);
      UserLeave();
      return STATUS_ACCESS_VIOLATION;
    }
    wddm_free(*slot);
    *slot = buf;
    *slot_sz = req.BufferSize;
    req.DataCopied = req.BufferSize;
  }
  else {
    UINT avail = *slot_sz;
    UINT copy = req.BufferSize < avail ? req.BufferSize : avail;
    if (copy && req.pBuffer && *slot) {
      if (!NT_SUCCESS(MimeCopyToUser(req.pBuffer, *slot, copy))) {
        UserLeave();
        return STATUS_ACCESS_VIOLATION;
      }
    }
    req.DataCopied = copy;
  }
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIGetSwapChainSurfacePhysicalAddress(PVOID user)
{
  WDDM_GETSWAPCHAINSURFPHYS req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SWAPCHAIN *sc = find_swapchain_by_nt(req.hNtSwapChain);
  if (!sc) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  req.PhysicalAddress = sc->SurfaceCount
    ? sc->Surfaces[0].PhysicalAddress : 0x100000000ull;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIUnOrderedPresentSwapChain(PVOID user)
{
  WDDM_UNORDEREDPRESENTSWAPCHAIN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SWAPCHAIN *sc = find_swapchain_by_nt(req.hNtSwapChain);
  if (!sc || sc->Abandoned) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  sc->PresentId++;
  req.Luid = sc->AdapterLuid;
  req.PresentId = sc->PresentId;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDISetDodIndirectSwapchain(PVOID user)
{
  WDDM_SETDODINDIRECTSWAPCHAIN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SWAPCHAIN *sc = req.hNtSwapChain
    ? find_swapchain_by_nt(req.hNtSwapChain) : nullptr;
  if (sc && (req.AdapterLuid.LowPart || req.AdapterLuid.HighPart))
    sc->AdapterLuid = req.AdapterLuid;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetSharedResourceAdapterLuidFlipManager(PVOID user)
{
  WDDM_GETSHAREDRESLUID_FLIPMGR req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SHARED_OBJ *sh = find_shared_by_nt(req.hNtSurface);
  if (sh) {
    req.AdapterLuid = sh->AdapterLuid;
  }
  else {
    UINT h_def = KmtDefaultAdapterHandle();
    if (!KmtLookupAdapter(h_def, &req.AdapterLuid, nullptr, nullptr)) {
      UserLeave();
      return STATUS_INVALID_PARAMETER;
    }
  }
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDICreateOverlay(PVOID user)
{
  struct {
    UINT VidPnSourceId;
    D3DKMT_HANDLE hDevice;
    D3DKMT_HANDLE hAllocation;
    UINT _pad0;
    VOID *pPrivateDriverData;
    UINT PrivateDriverDataSize;
    UINT _pad1;
    RECT DstRect;
    RECT SrcRect;
    UINT Flags;
    D3DKMT_HANDLE hOverlay;
  } req;
  MIME_STATIC_ASSERT(sizeof(req) == 0x48, "CREATEOVERLAY_ABI");

  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  if (!wp || !find_device(wp, req.hDevice)) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  WDDM_OVERLAY *ov = wddm_alloc(sizeof(*ov));
  if (!ov) {
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  ov->Handle = WDDM_H_OVL_BASE + (wp->NextOvlId++) * WDDM_H_STEP;
  ov->Device = req.hDevice;
  ov->Allocation = req.hAllocation;
  ov->VidPnSourceId = req.VidPnSourceId;
  ov->DstRect = req.DstRect;
  ov->SrcRect = req.SrcRect;
  ov->Flags = req.Flags;
  ov->Enabled = TRUE;
  InsertTailList(&wp->Overlays, &ov->Link);
  wddm_ht_put(wp, ov->Handle, WDDM_HT_OVL, ov);
  req.hOverlay = ov->Handle;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIUpdateOverlay(PVOID user)
{
  WDDM_UPDATEOVERLAY req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_OVERLAY *ov = wp ? find_overlay(wp, req.hOverlay) : nullptr;
  if (!ov || ov->Device != req.hDevice) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIFlipOverlay(PVOID user)
{
  WDDM_FLIPOVERLAY req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_OVERLAY *ov = wp ? find_overlay(wp, req.hOverlay) : nullptr;
  if (!ov || ov->Device != req.hDevice) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }
  if (req.hSource)
    ov->Allocation = req.hSource;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIDestroyOverlay(PVOID user)
{
  WDDM_DESTROYOVERLAY req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_OVERLAY *ov = wp ? find_overlay(wp, req.hOverlay) : nullptr;
  if (!ov || (req.hDevice && ov->Device != req.hDevice)) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  RemoveEntryList(&ov->Link);
  wddm_ht_del(wp, ov->Handle, WDDM_HT_OVL);
  wddm_free(ov);
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetOverlayState(PVOID user)
{
  WDDM_GETOVERLAYSTATE req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_OVERLAY *ov = wp ? find_overlay(wp, req.hOverlay) : nullptr;
  if (!ov || (req.hDevice && ov->Device != req.hDevice)) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }
  req.OverlayEnabled = ov->Enabled;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDICreateOutputDupl(PVOID user)
{
  WDDM_CREATEOUTPUTDUPL req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  LUID luid = {};
  if (!KmtLookupAdapter(req.hAdapter, &luid, nullptr, nullptr))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  if (!wp) {
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  WDDM_OUTPUT_DUPL *od = find_output_dupl(wp, req.hAdapter, req.VidPnSourceId);
  if (!od) {
    od = wddm_alloc(sizeof(*od));
    if (!od) {
      UserLeave();
      return STATUS_NO_MEMORY;
    }
    od->Adapter = req.hAdapter;
    od->VidPnSourceId = req.VidPnSourceId;
    InsertTailList(&wp->OutputDupls, &od->Link);
  }

  UINT cnt = req.KeyedMutexCount;
  if (cnt > 4)
    cnt = 4;
  od->KeyedMutexCount = cnt;
  for (UINT i = 0; i < cnt; i++)
    od->KeyedMutexes[i] = req.KeyedMutexes[i];
  req.RequiredKeyedMutexCount = cnt ? cnt : 1;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIDestroyOutputDupl(PVOID user)
{
  WDDM_DESTROYOUTPUTDUPL req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  if (wp) {
    if (req.bDestroyAllContexts) {
      while (!IsListEmpty(&wp->OutputDupls)) {
        WDDM_OUTPUT_DUPL *od = CONTAINING_RECORD(
          RemoveHeadList(&wp->OutputDupls), WDDM_OUTPUT_DUPL, Link);
        wddm_free(od);
      }
    }
    else {
      WDDM_OUTPUT_DUPL *od = find_output_dupl(
        wp, req.hAdapter, req.VidPnSourceId);
      if (od) {
        RemoveEntryList(&od->Link);
        wddm_free(od);
      }
    }
  }
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIOutputDuplGetFrameInfo(PVOID user)
{
  WDDM_OUTPUTDUPL_FRAMEINFO req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_OUTPUT_DUPL *od = wp
    ? find_output_dupl(wp, req.hAdapter, req.VidPnSourceId) : nullptr;
  if (!od) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  LARGE_INTEGER now = KeQueryPerformanceCounter(nullptr);
  od->FrameAcquired = TRUE;
  req.LastPresentTime = od->LastPresentTime
    ? od->LastPresentTime : (ULONG64)now.QuadPart;
  req.LastMouseUpdateTime = od->LastMouseTime;
  req.AccumulatedFrames = od->AccumulatedFrames ? od->AccumulatedFrames : 1;
  od->AccumulatedFrames = 0;
  req.RectsCoalesced = FALSE;
  req.ProtectedContentMaskedOut = FALSE;
  req.PointerPosition = (POINT){0, 0};
  req.PointerVisible = TRUE;
  req.TotalMetadataBufferSize = 0;
  req.PointerShapeBufferSize = 0;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIOutputDuplGetMetaData(PVOID user)
{
  WDDM_OUTPUTDUPL_METADATA req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_OUTPUT_DUPL *od = wp
    ? find_output_dupl(wp, req.hAdapter, req.VidPnSourceId) : nullptr;
  UserLeave();
  if (!od)
    return STATUS_INVALID_PARAMETER;

  req.BufferSizeRequired = 0;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIOutputDuplGetPointerShapeData(PVOID user)
{
  WDDM_OUTPUTDUPL_POINTERSHAPE req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_OUTPUT_DUPL *od = wp
    ? find_output_dupl(wp, req.hAdapter, req.VidPnSourceId) : nullptr;
  UserLeave();
  if (!od)
    return STATUS_INVALID_PARAMETER;

  req.BufferSizeRequired = 0;
  req.Width = 0;
  req.Height = 0;
  req.Pitch = 0;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIOutputDuplPresent(PVOID user)
{
  WDDM_OUTPUTDUPL_PRESENT req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  if (wp) {
    LARGE_INTEGER now = KeQueryPerformanceCounter(nullptr);
    for (LIST_ENTRY *e = wp->OutputDupls.Flink; e != &wp->OutputDupls;
         e = e->Flink) {
      WDDM_OUTPUT_DUPL *od = CONTAINING_RECORD(e, WDDM_OUTPUT_DUPL, Link);
      if (od->VidPnSourceId == req.VidPnSourceId) {
        od->LastPresentTime = (ULONG64)now.QuadPart;
        od->AccumulatedFrames++;
      }
    }
  }
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIOutputDuplReleaseFrame(PVOID user)
{
  WDDM_OUTPUTDUPL_RELEASE req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_OUTPUT_DUPL *od = wp
    ? find_output_dupl(wp, req.hAdapter, req.VidPnSourceId) : nullptr;
  if (!od) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  od->FrameAcquired = FALSE;
  req.NextKeyMutexIdx = 0;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIDispMgrCreate(PVOID user)
{
  WDDM_DISPMGR_CREATE req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  HANDLE h_nt = nullptr;
  PVOID nt_obj = nullptr;
  NTSTATUS st = wddm_create_nt_event_obj(EVENT_ALL_ACCESS, &h_nt, &nt_obj);
  if (!NT_SUCCESS(st))
    return st;

  WDDM_DISPMGR *dm = wddm_alloc(sizeof(*dm));
  if (!dm) {
    ObDereferenceObject(nt_obj);
    ZwClose(h_nt);
    return STATUS_NO_MEMORY;
  }

  dm->NtObject = nt_obj;
  dm->Flags = req.Flags;
  dm->SourceOwnerPid = (UINT)(ULONG_PTR)PsGetCurrentProcessId();

  UserEnter();
  InsertTailList(&g_wddm_dispmgrs, &dm->Link);
  UserLeave();

  req.hDispMgr = h_nt;
  if (!NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))) {
    ZwClose(h_nt);
    return STATUS_ACCESS_VIOLATION;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIDispMgrSourceOperation(PVOID user)
{
  WDDM_DISPMGR_SOURCE_OP req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_DISPMGR *dm = find_dispmgr_by_nt(req.hDispMgr);
  if (dm)
    dm->SourceOwnerPid = (UINT)(ULONG_PTR)PsGetCurrentProcessId();
  UserLeave();
  return dm ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI NtGdiDdDDIDispMgrTargetOperation(PVOID user)
{
  WDDM_DISPMGR_TARGET_OP req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_DISPMGR *dm = find_dispmgr_by_nt(req.hDispMgr);
  if (dm)
    dm->TargetAcquired = (req.OpCode == 1);
  UserLeave();
  return dm ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI NtDxgkDispMgrOperation(PVOID user)
{
  WDDM_DISPMGR_OP req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_DISPMGR *dm = req.hDispMgr ? find_dispmgr_by_nt(req.hDispMgr) : nullptr;
  UserLeave();
  if (req.hDispMgr && !dm)
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIDDisplayEnum(PVOID user)
{
  WDDM_DDISPLAY_ENUM req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  req.Count = 0;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkDDisplayEnum2(PVOID user)
{
  WDDM_DDISPLAY_ENUM req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  req.Count = 0;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkDisplayPortOperation(PVOID user)
{
  WDDM_DISPLAYPORT_OP req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkDisplayMuxSwitchPrepare(PVOID user)
{
  WDDM_MUX_PREPARE *req = wddm_alloc(sizeof(*req));
  if (!req)
    return STATUS_NO_MEMORY;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(req, user, sizeof(*req)))) {
    wddm_free(req);
    return STATUS_INVALID_PARAMETER;
  }
  wddm_free(req);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkDisplayMuxSwitchExecute(PVOID user)
{
  WDDM_MUX_EXECUTE *req = wddm_alloc(sizeof(*req));
  if (!req)
    return STATUS_NO_MEMORY;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(req, user, sizeof(*req)))) {
    wddm_free(req);
    return STATUS_INVALID_PARAMETER;
  }
  wddm_free(req);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkDisplayMuxSwitchFinish(PVOID user)
{
  WDDM_MUX_FINISH *req = wddm_alloc(sizeof(*req));
  if (!req)
    return STATUS_NO_MEMORY;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(req, user, sizeof(*req)))) {
    wddm_free(req);
    return STATUS_INVALID_PARAMETER;
  }
  wddm_free(req);
  return STATUS_SUCCESS;
}

typedef struct WDDM_OPENKEYEDMUTEX {
  D3DKMT_HANDLE hSharedHandle;
  D3DKMT_HANDLE hKeyedMutex;
} WDDM_OPENKEYEDMUTEX;
MIME_STATIC_ASSERT(sizeof(WDDM_OPENKEYEDMUTEX) == 0x08, "OPENKEYEDMUTEX");

typedef struct WDDM_OPENKEYEDMUTEX2 {
  D3DKMT_HANDLE hSharedHandle;
  D3DKMT_HANDLE hKeyedMutex;
  VOID *pPrivateRuntimeData;
  UINT PrivateRuntimeDataSize;
  UINT _pad0;
} WDDM_OPENKEYEDMUTEX2;
MIME_STATIC_ASSERT(sizeof(WDDM_OPENKEYEDMUTEX2) == 0x18, "OPENKEYEDMUTEX2");

typedef struct WDDM_OPENKEYEDMUTEX_NT {
  HANDLE hNtHandle;
  D3DKMT_HANDLE hKeyedMutex;
  UINT _pad0;
  VOID *pPrivateRuntimeData;
  UINT PrivateRuntimeDataSize;
  UINT _pad1;
} WDDM_OPENKEYEDMUTEX_NT;
MIME_STATIC_ASSERT(sizeof(WDDM_OPENKEYEDMUTEX_NT) == 0x20, "OPENKEYEDMUTEX_NT");

typedef struct WDDM_OPENNTHANDLEFROMNAME {
  ACCESS_MASK dwDesiredAccess;
  UINT _pad0;
  POBJECT_ATTRIBUTES pObjAttrib;
  HANDLE hNtHandle;
} WDDM_OPENNTHANDLEFROMNAME;
MIME_STATIC_ASSERT(sizeof(WDDM_OPENNTHANDLEFROMNAME) == 0x18,
                   "OPENNTHANDLEFROMNAME");

typedef struct WDDM_DUPLICATEHANDLE {
  HANDLE hSourceHandle;
  UCHAR TargetGuid[16];
  HANDLE hTargetProcess;
  HANDLE hTargetHandle;
  ACCESS_MASK DesiredAccess;
  UINT Flags;
} WDDM_DUPLICATEHANDLE;
MIME_STATIC_ASSERT(sizeof(WDDM_DUPLICATEHANDLE) == 0x30, "DUPLICATEHANDLE");

typedef struct WDDM_CREATEBUNDLEOBJECT {
  UINT Flags;
  UINT _pad0;
  POBJECT_ATTRIBUTES pObjectAttributes;
  ACCESS_MASK DesiredAccess;
  UINT ObjectCount;
  HANDLE *pObjects;
  HANDLE hBundleObject;
  ULONG64 Reserved[2];
} WDDM_CREATEBUNDLEOBJECT;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEBUNDLEOBJECT) == 0x38,
                   "CREATEBUNDLEOBJECT");

typedef struct WDDM_EXTRACTBUNDLEOBJECT {
  HANDLE hBundleObject;
  UINT ObjectCount;
  UINT _pad0;
  HANDLE *pObjects;
  ACCESS_MASK DesiredAccess;
  UINT Flags;
  ULONG64 Reserved[3];
} WDDM_EXTRACTBUNDLEOBJECT;
MIME_STATIC_ASSERT(sizeof(WDDM_EXTRACTBUNDLEOBJECT) == 0x38,
                   "EXTRACTBUNDLEOBJECT");

typedef struct WDDM_CREATEPROTECTEDSESSION {
  D3DKMT_HANDLE hDevice;
  UINT _pad0;
  const VOID *pPrivateDriverData;
  UINT PrivateDriverDataSize;
  UINT _pad1;
  const VOID *pPrivateRuntimeData;
  UINT PrivateRuntimeDataSize;
  D3DKMT_HANDLE hHandle;
} WDDM_CREATEPROTECTEDSESSION;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATEPROTECTEDSESSION) == 0x28,
                   "CREATEPROTECTEDSESSION");

typedef struct WDDM_OPENPROTECTEDSESSION_NT {
  HANDLE hNtHandle;
  D3DKMT_HANDLE hHandle;
  UINT _pad0;
} WDDM_OPENPROTECTEDSESSION_NT;
MIME_STATIC_ASSERT(sizeof(WDDM_OPENPROTECTEDSESSION_NT) == 0x10,
                   "OPENPROTECTEDSESSION_NT");

typedef struct WDDM_QUERYPROTECTEDSESSION_INFO {
  HANDLE hNtHandle;
  VOID *pPrivateDriverData;
  UINT PrivateDriverDataSize;
  UINT _pad0;
  VOID *pPrivateRuntimeData;
  UINT PrivateRuntimeDataSize;
  UINT _pad1;
} WDDM_QUERYPROTECTEDSESSION_INFO;
MIME_STATIC_ASSERT(sizeof(WDDM_QUERYPROTECTEDSESSION_INFO) == 0x28,
                   "QUERYPROTECTEDSESSION_INFO");

typedef struct WDDM_QUERYPROTECTEDSESSION_STATUS {
  D3DKMT_HANDLE hHandle;
  UINT Status;
} WDDM_QUERYPROTECTEDSESSION_STATUS;
MIME_STATIC_ASSERT(sizeof(WDDM_QUERYPROTECTEDSESSION_STATUS) == 0x08,
                   "QUERYPROTECTEDSESSION_STATUS");

typedef struct WDDM_SETVIDPNSOURCE_HWPROT {
  D3DKMT_HANDLE hAdapter;
  UINT VidPnSourceId;
  BOOL HwProtected;
} WDDM_SETVIDPNSOURCE_HWPROT;
MIME_STATIC_ASSERT(sizeof(WDDM_SETVIDPNSOURCE_HWPROT) == 0x0C,
                   "SETVIDPNSOURCE_HWPROT");

typedef struct WDDM_SETHWPROT_TEARDOWN {
  D3DKMT_HANDLE hAdapter;
  BOOL Recovered;
} WDDM_SETHWPROT_TEARDOWN;
MIME_STATIC_ASSERT(sizeof(WDDM_SETHWPROT_TEARDOWN) == 0x08,
                   "SETHWPROT_TEARDOWN");

static NTSTATUS open_keyed_mutex_common(
  WDDM_SHARED_OBJ *sh,
  VOID *user_rt,
  UINT rt_sz,
  D3DKMT_HANDLE *out_km)
{
  if (!sh || !sh->IsKeyedMutex)
    return STATUS_INVALID_PARAMETER;
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  if (!wp)
    return STATUS_NO_MEMORY;

  WDDM_KEYED_MUTEX *km = wddm_alloc(sizeof(*km));
  if (!km)
    return STATUS_NO_MEMORY;
  km->Handle = WDDM_H_KM_BASE + (wp->NextKmId++) * WDDM_H_STEP;
  km->SharedHandle = sh->GlobalHandle;
  km->Value = sh->KeyedMutexValue;
  if (sh->RuntimeData && sh->RuntimeSize) {
    km->RuntimeData = wddm_alloc(sh->RuntimeSize);
    if (km->RuntimeData) {
      memcpy(km->RuntimeData, sh->RuntimeData, sh->RuntimeSize);
      km->RuntimeSize = sh->RuntimeSize;
    }
    if (user_rt && rt_sz >= sh->RuntimeSize)
      MimeCopyToUser(user_rt, sh->RuntimeData, sh->RuntimeSize);
  }
  InsertTailList(&wp->KeyedMutexes, &km->Link);
  wddm_ht_put(wp, km->Handle, WDDM_HT_KM, km);
  *out_km = km->Handle;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIOpenKeyedMutex(PVOID user)
{
  WDDM_OPENKEYEDMUTEX req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SHARED_OBJ *sh = find_shared_by_global(req.hSharedHandle);
  NTSTATUS st = open_keyed_mutex_common(sh, nullptr, 0, &req.hKeyedMutex);
  UserLeave();
  if (!NT_SUCCESS(st))
    return st;

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIOpenKeyedMutex2(PVOID user)
{
  WDDM_OPENKEYEDMUTEX2 req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SHARED_OBJ *sh = find_shared_by_global(req.hSharedHandle);
  NTSTATUS st = open_keyed_mutex_common(
    sh, req.pPrivateRuntimeData, req.PrivateRuntimeDataSize, &req.hKeyedMutex);
  UserLeave();
  if (!NT_SUCCESS(st))
    return st;

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIOpenKeyedMutexFromNtHandle(PVOID user)
{
  WDDM_OPENKEYEDMUTEX_NT req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SHARED_OBJ *sh = find_shared_by_nt(req.hNtHandle);
  NTSTATUS st = open_keyed_mutex_common(
    sh, req.pPrivateRuntimeData, req.PrivateRuntimeDataSize, &req.hKeyedMutex);
  UserLeave();
  if (!NT_SUCCESS(st))
    return st;

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

static NTSTATUS open_shared_nt_by_name_common(PVOID user, BOOLEAN sync_only)
{
  WDDM_OPENNTHANDLEFROMNAME req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  if (!req.pObjAttrib)
    return STATUS_INVALID_PARAMETER;

  PWSTR name = wddm_copy_user_oa_name(req.pObjAttrib);
  if (!name)
    return STATUS_OBJECT_NAME_INVALID;

  PVOID found_obj = nullptr;
  UserEnter();
  for (LIST_ENTRY *e = g_wddm_shared.Flink; e != &g_wddm_shared; e = e->Flink) {
    WDDM_SHARED_OBJ *sh = CONTAINING_RECORD(e, WDDM_SHARED_OBJ, Link);
    if (!sh->Name || !sh->NtObject)
      continue;
    if (sync_only && !sh->IsSync)
      continue;
    if (!_wcsicmp(sh->Name, name)) {
      found_obj = sh->NtObject;
      break;
    }
  }
  UserLeave();
  wddm_free(name);

  if (!found_obj)
    return STATUS_OBJECT_NAME_NOT_FOUND;

  HANDLE h_out = nullptr;
  NTSTATUS st = ObOpenObjectByPointer(
    found_obj, 0, nullptr,
    req.dwDesiredAccess ? req.dwDesiredAccess : EVENT_ALL_ACCESS,
    nullptr, UserMode, &h_out);
  if (!NT_SUCCESS(st))
    return st;

  req.hNtHandle = h_out;
  if (!NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))) {
    ZwClose(h_out);
    return STATUS_ACCESS_VIOLATION;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIOpenNtHandleFromName(PVOID user)
{
  return open_shared_nt_by_name_common(user, FALSE);
}

NTSTATUS NTAPI NtGdiDdDDIOpenSyncObjectNtHandleFromName(PVOID user)
{
  return open_shared_nt_by_name_common(user, TRUE);
}

NTSTATUS NTAPI NtDxgkDuplicateHandle(PVOID user)
{
  WDDM_DUPLICATEHANDLE req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  if (req.Flags & ~1u)
    return STATUS_INVALID_PARAMETER;
  if ((req.Flags & 1u) && req.DesiredAccess)
    return STATUS_INVALID_PARAMETER;

  HANDLE target_proc = req.hTargetProcess
    ? req.hTargetProcess : NtCurrentProcess();
  ULONG opts = (req.Flags & 1u) ? 0x2u : 0u;
  HANDLE h_dup = nullptr;
  NTSTATUS st = ZwDuplicateObject(
    NtCurrentProcess(), req.hSourceHandle, target_proc, &h_dup,
    req.DesiredAccess, 0, opts);
  if (!NT_SUCCESS(st))
    return st;

  req.hTargetHandle = h_dup;
  if (!NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))) {
    ZwClose(h_dup);
    return STATUS_ACCESS_VIOLATION;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICreateBundleObject(PVOID user)
{
  WDDM_CREATEBUNDLEOBJECT req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  if (req.ObjectCount > 64 || (req.ObjectCount && !req.pObjects))
    return STATUS_INVALID_PARAMETER;

  HANDLE h_nt = nullptr;
  PVOID nt_obj = nullptr;
  NTSTATUS st = wddm_create_nt_event_obj(req.DesiredAccess, &h_nt, &nt_obj);
  if (!NT_SUCCESS(st))
    return st;

  WDDM_BUNDLE *b = wddm_alloc(sizeof(*b));
  if (!b) {
    ObDereferenceObject(nt_obj);
    ZwClose(h_nt);
    return STATUS_NO_MEMORY;
  }

  b->NtObject = nt_obj;
  b->Name = wddm_copy_user_oa_name(req.pObjectAttributes);
  if (req.ObjectCount) {
    b->Objects = wddm_alloc(sizeof(PVOID) * req.ObjectCount);
    if (!b->Objects) {
      wddm_free(b->Name);
      wddm_free(b);
      ObDereferenceObject(nt_obj);
      ZwClose(h_nt);
      return STATUS_NO_MEMORY;
    }
    for (UINT i = 0; i < req.ObjectCount; i++) {
      HANDLE src_h = nullptr;
      if (!NT_SUCCESS(MimeCopyFromUser(&src_h, req.pObjects + i,
                                       sizeof(src_h))))
        break;
      PVOID obj = nullptr;
      if (src_h && NT_SUCCESS(ObReferenceObjectByHandle(
            src_h, 0, nullptr, UserMode, &obj, nullptr)))
        b->Objects[b->Count++] = obj;
    }
  }

  UserEnter();
  InsertTailList(&g_wddm_bundles, &b->Link);
  UserLeave();

  req.hBundleObject = h_nt;
  if (!NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))) {
    ZwClose(h_nt);
    return STATUS_ACCESS_VIOLATION;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIExtractBundleObject(PVOID user)
{
  WDDM_EXTRACTBUNDLEOBJECT req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_BUNDLE *b = find_bundle_by_nt(req.hBundleObject);
  if (!b) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  UINT avail = b->Count;
  if (!req.pObjects || req.ObjectCount < avail) {
    req.ObjectCount = avail;
    UserLeave();
    MimeCopyToUser(user, &req, sizeof(req));
    return STATUS_BUFFER_TOO_SMALL;
  }

  PVOID objs[64];
  UINT cnt = avail <= 64 ? avail : 64;
  for (UINT i = 0; i < cnt; i++)
    objs[i] = b->Objects[i];
  UserLeave();

  for (UINT i = 0; i < cnt; i++) {
    HANDLE h_out = nullptr;
    NTSTATUS st = ObOpenObjectByPointer(
      objs[i], 0, nullptr,
      req.DesiredAccess ? req.DesiredAccess : EVENT_ALL_ACCESS,
      nullptr, UserMode, &h_out);
    if (!NT_SUCCESS(st))
      return st;
    if (!NT_SUCCESS(MimeCopyToUser(req.pObjects + i, &h_out, sizeof(h_out)))) {
      ZwClose(h_out);
      return STATUS_ACCESS_VIOLATION;
    }
  }

  req.ObjectCount = cnt;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIOpenBundleObjectNtHandleFromName(PVOID user)
{
  WDDM_OPENNTHANDLEFROMNAME req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  if (!req.pObjAttrib)
    return STATUS_INVALID_PARAMETER;

  PWSTR name = wddm_copy_user_oa_name(req.pObjAttrib);
  if (!name)
    return STATUS_OBJECT_NAME_INVALID;

  PVOID found_obj = nullptr;
  UserEnter();
  for (LIST_ENTRY *e = g_wddm_bundles.Flink; e != &g_wddm_bundles;
       e = e->Flink) {
    WDDM_BUNDLE *b = CONTAINING_RECORD(e, WDDM_BUNDLE, Link);
    if (b->Name && b->NtObject && !_wcsicmp(b->Name, name)) {
      found_obj = b->NtObject;
      break;
    }
  }
  UserLeave();
  wddm_free(name);

  if (!found_obj)
    return STATUS_OBJECT_NAME_NOT_FOUND;

  HANDLE h_out = nullptr;
  NTSTATUS st = ObOpenObjectByPointer(
    found_obj, 0, nullptr,
    req.dwDesiredAccess ? req.dwDesiredAccess : EVENT_ALL_ACCESS,
    nullptr, UserMode, &h_out);
  if (!NT_SUCCESS(st))
    return st;

  req.hNtHandle = h_out;
  if (!NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))) {
    ZwClose(h_out);
    return STATUS_ACCESS_VIOLATION;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDICreateProtectedSession(PVOID user)
{
  WDDM_CREATEPROTECTEDSESSION req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_DEVICE *dev = wp ? find_device(wp, req.hDevice) : nullptr;
  if (!dev) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  WDDM_PROTECTED_SESSION *ps = wddm_alloc(sizeof(*ps));
  if (!ps) {
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  ps->Handle = WDDM_H_PSESS_BASE + (wp->NextPsessId++) * WDDM_H_STEP;
  ps->Device = req.hDevice;
  ps->Status = 1;
  if (req.pPrivateDriverData && req.PrivateDriverDataSize &&
      req.PrivateDriverDataSize <= 1024 * 1024) {
    ps->DriverData = wddm_alloc(req.PrivateDriverDataSize);
    if (ps->DriverData && NT_SUCCESS(MimeCopyFromUser(
          ps->DriverData, req.pPrivateDriverData, req.PrivateDriverDataSize)))
      ps->DriverSize = req.PrivateDriverDataSize;
  }
  if (req.pPrivateRuntimeData && req.PrivateRuntimeDataSize &&
      req.PrivateRuntimeDataSize <= 1024 * 1024) {
    ps->RuntimeData = wddm_alloc(req.PrivateRuntimeDataSize);
    if (ps->RuntimeData && NT_SUCCESS(MimeCopyFromUser(
          ps->RuntimeData, req.pPrivateRuntimeData,
          req.PrivateRuntimeDataSize)))
      ps->RuntimeSize = req.PrivateRuntimeDataSize;
  }

  WDDM_SHARED_OBJ *sh = wddm_alloc(sizeof(*sh));
  if (sh) {
    sh->GlobalHandle = WDDM_H_SHARE_BASE +
      (g_wddm_next_share_id++) * WDDM_H_STEP;
    sh->IsProtectedSession = TRUE;
    sh->AdapterLuid = dev->AdapterLuid;
    sh->ProtectedStatus = ps->Status;
    if (ps->RuntimeData && ps->RuntimeSize) {
      sh->RuntimeData = wddm_alloc(ps->RuntimeSize);
      if (sh->RuntimeData) {
        memcpy(sh->RuntimeData, ps->RuntimeData, ps->RuntimeSize);
        sh->RuntimeSize = ps->RuntimeSize;
      }
    }
    if (ps->DriverData && ps->DriverSize) {
      sh->ResPrivData = wddm_alloc(ps->DriverSize);
      if (sh->ResPrivData) {
        memcpy(sh->ResPrivData, ps->DriverData, ps->DriverSize);
        sh->ResPrivSize = ps->DriverSize;
      }
    }
    InsertTailList(&g_wddm_shared, &sh->Link);
    ps->SharedHandle = sh->GlobalHandle;
  }

  InsertTailList(&wp->ProtectedSessions, &ps->Link);
  wddm_ht_put(wp, ps->Handle, WDDM_HT_PSESS, ps);
  req.hHandle = ps->Handle;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIDestroyProtectedSession(PVOID user)
{
  D3DKMT_HANDLE h = 0;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&h, user, sizeof(h))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_PROTECTED_SESSION *ps = wp ? find_psess(wp, h) : nullptr;
  if (!ps) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  RemoveEntryList(&ps->Link);
  wddm_ht_del(wp, ps->Handle, WDDM_HT_PSESS);
  wddm_free(ps->RuntimeData);
  wddm_free(ps->DriverData);
  wddm_free(ps);
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIOpenProtectedSessionFromNtHandle(PVOID user)
{
  WDDM_OPENPROTECTEDSESSION_NT req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  WDDM_SHARED_OBJ *sh = find_shared_by_nt(req.hNtHandle);
  if (!wp || !sh || !sh->IsProtectedSession) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  WDDM_PROTECTED_SESSION *ps = wddm_alloc(sizeof(*ps));
  if (!ps) {
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  ps->Handle = WDDM_H_PSESS_BASE + (wp->NextPsessId++) * WDDM_H_STEP;
  ps->SharedHandle = sh->GlobalHandle;
  ps->Status = sh->ProtectedStatus;
  InsertTailList(&wp->ProtectedSessions, &ps->Link);
  wddm_ht_put(wp, ps->Handle, WDDM_HT_PSESS, ps);
  req.hHandle = ps->Handle;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIQueryProtectedSessionInfoFromNtHandle(PVOID user)
{
  WDDM_QUERYPROTECTEDSESSION_INFO req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_SHARED_OBJ *sh = find_shared_by_nt(req.hNtHandle);
  if (!sh || !sh->IsProtectedSession) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  if (req.pPrivateDriverData && sh->ResPrivData && sh->ResPrivSize) {
    if (req.PrivateDriverDataSize < sh->ResPrivSize) {
      req.PrivateDriverDataSize = sh->ResPrivSize;
      req.PrivateRuntimeDataSize = sh->RuntimeSize;
      UserLeave();
      MimeCopyToUser(user, &req, sizeof(req));
      return STATUS_BUFFER_TOO_SMALL;
    }
    MimeCopyToUser(req.pPrivateDriverData, sh->ResPrivData, sh->ResPrivSize);
  }
  if (req.pPrivateRuntimeData && sh->RuntimeData && sh->RuntimeSize) {
    if (req.PrivateRuntimeDataSize < sh->RuntimeSize) {
      req.PrivateDriverDataSize = sh->ResPrivSize;
      req.PrivateRuntimeDataSize = sh->RuntimeSize;
      UserLeave();
      MimeCopyToUser(user, &req, sizeof(req));
      return STATUS_BUFFER_TOO_SMALL;
    }
    MimeCopyToUser(req.pPrivateRuntimeData, sh->RuntimeData, sh->RuntimeSize);
  }

  req.PrivateDriverDataSize = sh->ResPrivSize;
  req.PrivateRuntimeDataSize = sh->RuntimeSize;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIQueryProtectedSessionStatus(PVOID user)
{
  WDDM_QUERYPROTECTEDSESSION_STATUS req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_PROTECTED_SESSION *ps = wp ? find_psess(wp, req.hHandle) : nullptr;
  if (!ps) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }
  req.Status = ps->Status;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDISetVidPnSourceHwProtection(PVOID user)
{
  WDDM_SETVIDPNSOURCE_HWPROT req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISetHwProtectionTeardownRecovery(PVOID user)
{
  WDDM_SETHWPROT_TEARDOWN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

typedef struct WDDM_BUDGET_TARGET {
  UINT Size;
  UINT Flags;
  UINT Foreground;
  UINT Background;
} WDDM_BUDGET_TARGET;
MIME_STATIC_ASSERT(sizeof(WDDM_BUDGET_TARGET) == 0x10, "BUDGET_TARGET");

typedef struct WDDM_YIELD_PCT {
  UINT Size;
  UINT Flags;
  UINT Foreground;
  UINT Background;
} WDDM_YIELD_PCT;
MIME_STATIC_ASSERT(sizeof(WDDM_YIELD_PCT) == 0x10, "YIELD_PCT");

typedef struct WDDM_TRIM_COMMITMENT {
  UINT Size;
  UINT _pad0;
  HANDLE hProcess;
  UINT Flags;
  UINT _pad1;
  ULONG64 TrimLimit;
  ULONG64 NumBytesTrimmed;
} WDDM_TRIM_COMMITMENT;
MIME_STATIC_ASSERT(sizeof(WDDM_TRIM_COMMITMENT) == 0x28, "TRIM_COMMITMENT");

typedef struct WDDM_PROCESS_OFFER_INFO {
  UINT Size;
  UINT _pad0;
  HANDLE hProcess;
  ULONG64 DecommitUniqueness;
  ULONG64 DecommittableBytes;
} WDDM_PROCESS_OFFER_INFO;
MIME_STATIC_ASSERT(sizeof(WDDM_PROCESS_OFFER_INFO) == 0x20,
                   "PROCESS_OFFER_INFO");

typedef struct WDDM_CREATE_TW {
  D3DKMT_HANDLE hDevice;
  UINT MaxInstances;
  UINT Flags;
  D3DKMT_HANDLE hTrackedWorkload;
} WDDM_CREATE_TW;
MIME_STATIC_ASSERT(sizeof(WDDM_CREATE_TW) == 0x10, "CREATE_TW");

typedef struct WDDM_DESTROY_TW {
  D3DKMT_HANDLE hDevice;
  D3DKMT_HANDLE hTrackedWorkload;
} WDDM_DESTROY_TW;
MIME_STATIC_ASSERT(sizeof(WDDM_DESTROY_TW) == 0x08, "DESTROY_TW");

typedef struct WDDM_UPDATE_TW {
  D3DKMT_HANDLE hDevice;
  D3DKMT_HANDLE hTrackedWorkload;
  UINT Flags;
  UINT InstanceIndex;
  UCHAR Payload[0x248];
} WDDM_UPDATE_TW;
MIME_STATIC_ASSERT(sizeof(WDDM_UPDATE_TW) == 0x258, "UPDATE_TW");

typedef struct WDDM_TW_STATS {
  D3DKMT_HANDLE hDevice;
  D3DKMT_HANDLE hTrackedWorkload;
  UCHAR Payload[0x248];
} WDDM_TW_STATS;
MIME_STATIC_ASSERT(sizeof(WDDM_TW_STATS) == 0x250, "TW_STATS");

typedef struct WDDM_TW_AVAIL_IDX {
  D3DKMT_HANDLE hDevice;
  D3DKMT_HANDLE hTrackedWorkload;
  UINT AvailableIndex;
  UINT Flags;
  UCHAR Payload[0x208];
} WDDM_TW_AVAIL_IDX;
MIME_STATIC_ASSERT(sizeof(WDDM_TW_AVAIL_IDX) == 0x218, "TW_AVAIL_IDX");

typedef struct WDDM_PIN_RESOURCES {
  D3DKMT_HANDLE hDevice;
  UINT NumResources;
  const D3DKMT_HANDLE *pResources;
  UINT Flags;
  UINT _pad0;
  ULONG64 Reserved;
} WDDM_PIN_RESOURCES;
MIME_STATIC_ASSERT(sizeof(WDDM_PIN_RESOURCES) == 0x20, "PIN_RESOURCES");

typedef struct WDDM_UNPIN_RESOURCES {
  D3DKMT_HANDLE hDevice;
  UINT NumResources;
  const D3DKMT_HANDLE *pResources;
  UINT Flags;
  UINT _pad0;
} WDDM_UNPIN_RESOURCES;
MIME_STATIC_ASSERT(sizeof(WDDM_UNPIN_RESOURCES) == 0x18, "UNPIN_RESOURCES");

typedef struct WDDM_ACQUIRE_ENGINE_ACCESS {
  D3DKMT_HANDLE hAdapter;
  UINT NodeOrdinal;
  UINT Flags;
  UINT _pad0;
  ULONG64 Reserved;
} WDDM_ACQUIRE_ENGINE_ACCESS;
MIME_STATIC_ASSERT(sizeof(WDDM_ACQUIRE_ENGINE_ACCESS) == 0x18,
                   "ACQUIRE_ENGINE_ACCESS");

typedef struct WDDM_CHECK_ENGINE_ACCESS {
  D3DKMT_HANDLE hAdapter;
  UINT NodeOrdinal;
  BOOL HasAccess;
} WDDM_CHECK_ENGINE_ACCESS;
MIME_STATIC_ASSERT(sizeof(WDDM_CHECK_ENGINE_ACCESS) == 0x0C,
                   "CHECK_ENGINE_ACCESS");

typedef struct WDDM_CHECK_SINGLE_MPO {
  D3DKMT_HANDLE hAdapter;
  UINT VidPnSourceId;
  UCHAR PlaneInfo[0x20];
  BOOL Supported;
  UINT FailureReason;
} WDDM_CHECK_SINGLE_MPO;
MIME_STATIC_ASSERT(sizeof(WDDM_CHECK_SINGLE_MPO) == 0x30, "CHECK_SINGLE_MPO");

typedef struct WDDM_DEBUG_BLOB_OP {
  UINT TargetPid;
  UINT Flags;
  PVOID MappedAddress;
  SIZE_T Size;
} WDDM_DEBUG_BLOB_OP;
MIME_STATIC_ASSERT(sizeof(WDDM_DEBUG_BLOB_OP) == 0x18, "DEBUG_BLOB_OP");

typedef struct WDDM_ENUM_PROCESSES {
  UINT Flags;
  UINT Count;
  ULONG *pPids;
  ULONG64 Reserved;
} WDDM_ENUM_PROCESSES;
MIME_STATIC_ASSERT(sizeof(WDDM_ENUM_PROCESSES) == 0x18, "ENUM_PROCESSES");

typedef struct WDDM_GET_PROCESS_LIST {
  LUID AdapterLuid;
  UINT Count;
  UINT _pad0;
  HANDLE *pProcesses;
} WDDM_GET_PROCESS_LIST;
MIME_STATIC_ASSERT(sizeof(WDDM_GET_PROCESS_LIST) == 0x18, "GET_PROCESS_LIST");

typedef struct WDDM_GET_PRESENT_HISTORY {
  D3DKMT_HANDLE hAdapter;
  UINT ProvidedSize;
  UINT WrittenSize;
  VOID *pTokens;
  UINT NumTokens;
  UINT _pad0;
} WDDM_GET_PRESENT_HISTORY;
MIME_STATIC_ASSERT(sizeof(WDDM_GET_PRESENT_HISTORY) == 0x20,
                   "GET_PRESENT_HISTORY");

typedef struct WDDM_SHARED_PRIMARY_LOCK {
  LUID AdapterLuid;
  UINT VidPnSourceId;
  RECT LockRect;
} WDDM_SHARED_PRIMARY_LOCK;
MIME_STATIC_ASSERT(sizeof(WDDM_SHARED_PRIMARY_LOCK) == 0x1C,
                   "SHARED_PRIMARY_LOCK");

typedef struct WDDM_SHARED_PRIMARY_UNLOCK {
  LUID AdapterLuid;
  UINT VidPnSourceId;
} WDDM_SHARED_PRIMARY_UNLOCK;
MIME_STATIC_ASSERT(sizeof(WDDM_SHARED_PRIMARY_UNLOCK) == 0x0C,
                   "SHARED_PRIMARY_UNLOCK");

typedef struct WDDM_INVALIDATE_VIDPN {
  D3DKMT_HANDLE hAdapter;
  UINT PrivateDriverDataSize;
  VOID *pPrivateDriverData;
  UINT Flags;
  UINT _pad0;
} WDDM_INVALIDATE_VIDPN;
MIME_STATIC_ASSERT(sizeof(WDDM_INVALIDATE_VIDPN) == 0x18, "INVALIDATE_VIDPN");

typedef struct WDDM_POLL_DISPLAY {
  D3DKMT_HANDLE hAdapter;
  UINT Flags;
} WDDM_POLL_DISPLAY;
MIME_STATIC_ASSERT(sizeof(WDDM_POLL_DISPLAY) == 0x08, "POLL_DISPLAY");

typedef struct WDDM_QUERY_REMOTE_VIDPN {
  WCHAR DeviceName[32];
  UINT VidPnSourceId;
} WDDM_QUERY_REMOTE_VIDPN;
MIME_STATIC_ASSERT(sizeof(WDDM_QUERY_REMOTE_VIDPN) == 0x44,
                   "QUERY_REMOTE_VIDPN");

typedef struct WDDM_FSE_BLOCK {
  LUID AdapterLuid;
  D3DKMT_HANDLE hAdapter;
  UINT VidPnSourceId;
  UINT Flags;
} WDDM_FSE_BLOCK;
MIME_STATIC_ASSERT(sizeof(WDDM_FSE_BLOCK) == 0x14, "FSE_BLOCK");

typedef struct WDDM_MIRACAST_SUPPORT {
  BOOL IsSupported;
  UINT Flags;
  UINT Reserved;
} WDDM_MIRACAST_SUPPORT;
MIME_STATIC_ASSERT(sizeof(WDDM_MIRACAST_SUPPORT) == 0x0C, "MIRACAST_SUPPORT");

typedef struct WDDM_REGISTER_VAIL {
  LUID SessionLuid;
  UINT Flags;
  UINT Reserved;
} WDDM_REGISTER_VAIL;
MIME_STATIC_ASSERT(sizeof(WDDM_REGISTER_VAIL) == 0x10, "REGISTER_VAIL");

NTSTATUS NTAPI NtGdiDdDDIGetMemoryBudgetTarget(PVOID user)
{
  UINT sz = 0;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&sz, user, sizeof(sz))))
    return STATUS_INVALID_PARAMETER;
  if (sz < sizeof(WDDM_BUDGET_TARGET))
    return STATUS_INVALID_PARAMETER;

  WDDM_BUDGET_TARGET req = {};
  if (!NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_ACCESS_VIOLATION;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  req.Foreground = wp ? wp->BudgetTargetFg : 100;
  req.Background = wp ? wp->BudgetTargetBg : 100;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDISetMemoryBudgetTarget(PVOID user)
{
  UINT sz = 0;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&sz, user, sizeof(sz))))
    return STATUS_INVALID_PARAMETER;
  if (sz < sizeof(WDDM_BUDGET_TARGET))
    return STATUS_INVALID_PARAMETER;

  WDDM_BUDGET_TARGET req = {};
  if (!NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_ACCESS_VIOLATION;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  if (wp) {
    wp->BudgetTargetFg = req.Foreground;
    wp->BudgetTargetBg = req.Background;
  }
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIGetYieldPercentage(PVOID user)
{
  UINT sz = 0;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&sz, user, sizeof(sz))))
    return STATUS_INVALID_PARAMETER;
  if (sz < sizeof(WDDM_YIELD_PCT))
    return STATUS_INVALID_PARAMETER;

  WDDM_YIELD_PCT req = {};
  if (!NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_ACCESS_VIOLATION;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  req.Foreground = wp ? wp->YieldPctFg : 0;
  req.Background = wp ? wp->YieldPctBg : 0;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDISetYieldPercentage(PVOID user)
{
  UINT sz = 0;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&sz, user, sizeof(sz))))
    return STATUS_INVALID_PARAMETER;
  if (sz < sizeof(WDDM_YIELD_PCT))
    return STATUS_INVALID_PARAMETER;

  WDDM_YIELD_PCT req = {};
  if (!NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_ACCESS_VIOLATION;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  if (wp) {
    wp->YieldPctFg = req.Foreground;
    wp->YieldPctBg = req.Background;
  }
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDITrimProcessCommitment(PVOID user)
{
  UINT sz = 0;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&sz, user, sizeof(sz))))
    return STATUS_INVALID_PARAMETER;
  if (sz < sizeof(WDDM_TRIM_COMMITMENT))
    return STATUS_INVALID_PARAMETER;

  WDDM_TRIM_COMMITMENT req = {};
  if (!NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_ACCESS_VIOLATION;

  req.NumBytesTrimmed = 0;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIQueryProcessOfferInfo(PVOID user)
{
  UINT sz = 0;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&sz, user, sizeof(sz))))
    return STATUS_INVALID_PARAMETER;
  if (sz < sizeof(WDDM_PROCESS_OFFER_INFO))
    return STATUS_INVALID_PARAMETER;

  WDDM_PROCESS_OFFER_INFO req = {};
  if (!NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_ACCESS_VIOLATION;

  req.DecommitUniqueness = 0;
  req.DecommittableBytes = 0;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkCreateTrackedWorkload(PVOID user)
{
  WDDM_CREATE_TW req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  if (!wp || !find_device(wp, req.hDevice)) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  WDDM_TRACKED_WORKLOAD *tw = wddm_alloc(sizeof(*tw));
  if (!tw) {
    UserLeave();
    return STATUS_NO_MEMORY;
  }

  tw->Handle = WDDM_H_TW_BASE + (wp->NextTwId++) * WDDM_H_STEP;
  tw->Device = req.hDevice;
  tw->MaxInstances = req.MaxInstances ? req.MaxInstances : 1;
  InsertTailList(&wp->TrackedWorkloads, &tw->Link);
  wddm_ht_put(wp, tw->Handle, WDDM_HT_TW, tw);
  req.hTrackedWorkload = tw->Handle;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkDestroyTrackedWorkload(PVOID user)
{
  WDDM_DESTROY_TW req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_TRACKED_WORKLOAD *tw = wp
    ? find_tw(wp, req.hTrackedWorkload) : nullptr;
  if (!tw || (req.hDevice && tw->Device != req.hDevice)) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  RemoveEntryList(&tw->Link);
  wddm_ht_del(wp, tw->Handle, WDDM_HT_TW);
  wddm_free(tw);
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkUpdateTrackedWorkload(PVOID user)
{
  WDDM_UPDATE_TW *req = wddm_alloc(sizeof(*req));
  if (!req)
    return STATUS_NO_MEMORY;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(req, user, sizeof(*req)))) {
    wddm_free(req);
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_TRACKED_WORKLOAD *tw = wp
    ? find_tw(wp, req->hTrackedWorkload) : nullptr;
  if (!tw) {
    UserLeave();
    wddm_free(req);
    return STATUS_INVALID_PARAMETER;
  }

  tw->CompletedCount++;
  UserLeave();
  NTSTATUS st = NT_SUCCESS(MimeCopyToUser(user, req, sizeof(*req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
  wddm_free(req);
  return st;
}

NTSTATUS NTAPI NtDxgkGetTrackedWorkloadStatistics(PVOID user)
{
  WDDM_TW_STATS *req = wddm_alloc(sizeof(*req));
  if (!req)
    return STATUS_NO_MEMORY;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(req, user, sizeof(*req)))) {
    wddm_free(req);
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_TRACKED_WORKLOAD *tw = wp
    ? find_tw(wp, req->hTrackedWorkload) : nullptr;
  if (!tw) {
    UserLeave();
    wddm_free(req);
    return STATUS_INVALID_PARAMETER;
  }

  memset(req->Payload, 0, sizeof(req->Payload));
  UserLeave();
  NTSTATUS st = NT_SUCCESS(MimeCopyToUser(user, req, sizeof(*req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
  wddm_free(req);
  return st;
}

NTSTATUS NTAPI NtDxgkResetTrackedWorkloadStatistics(PVOID user)
{
  WDDM_DESTROY_TW req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_TRACKED_WORKLOAD *tw = wp
    ? find_tw(wp, req.hTrackedWorkload) : nullptr;
  if (!tw) {
    UserLeave();
    return STATUS_INVALID_PARAMETER;
  }

  tw->CompletedCount = 0;
  tw->TotalDurationUs = 0;
  tw->MinDurationUs = 0;
  tw->MaxDurationUs = 0;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkGetAvailableTrackedWorkloadIndex(PVOID user)
{
  WDDM_TW_AVAIL_IDX *req = wddm_alloc(sizeof(*req));
  if (!req)
    return STATUS_NO_MEMORY;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(req, user, sizeof(*req)))) {
    wddm_free(req);
    return STATUS_INVALID_PARAMETER;
  }

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  WDDM_TRACKED_WORKLOAD *tw = wp
    ? find_tw(wp, req->hTrackedWorkload) : nullptr;
  if (!tw) {
    UserLeave();
    wddm_free(req);
    return STATUS_INVALID_PARAMETER;
  }

  req->AvailableIndex = tw->MaxInstances
    ? (tw->NextIndex++ % tw->MaxInstances) : 0;
  UserLeave();
  NTSTATUS st = NT_SUCCESS(MimeCopyToUser(user, req, sizeof(*req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
  wddm_free(req);
  return st;
}

NTSTATUS NTAPI NtDxgkPinResources(PVOID user)
{
  WDDM_PIN_RESOURCES req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  BOOLEAN ok = wp && find_device(wp, req.hDevice) != nullptr;
  UserLeave();
  return ok ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI NtDxgkUnpinResources(PVOID user)
{
  WDDM_UNPIN_RESOURCES req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  BOOLEAN ok = wp && find_device(wp, req.hDevice) != nullptr;
  UserLeave();
  return ok ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI NtDxgkAcquireExclusiveEngineAccess(PVOID user)
{
  WDDM_ACQUIRE_ENGINE_ACCESS req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  LUID luid = {};
  if (!KmtLookupAdapter(req.hAdapter, &luid, nullptr, nullptr))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  if (wp) {
    wp->HasExclusiveEngine = TRUE;
    wp->ExclusiveEngineAdapter = req.hAdapter;
    wp->ExclusiveEngineNode = req.NodeOrdinal;
  }
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkCheckEngineAccess(PVOID user)
{
  WDDM_CHECK_ENGINE_ACCESS req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  LUID luid = {};
  if (!KmtLookupAdapter(req.hAdapter, &luid, nullptr, nullptr))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  req.HasAccess = (!wp || !wp->HasExclusiveEngine ||
    (wp->ExclusiveEngineAdapter == req.hAdapter &&
     wp->ExclusiveEngineNode == req.NodeOrdinal)) ? TRUE : FALSE;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkCheckSinglePlaneForMultiPlaneOverlaySupport(PVOID user)
{
  WDDM_CHECK_SINGLE_MPO req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  req.Supported = TRUE;
  req.FailureReason = 0;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkEnableProcessDebugBlobCollection(void)
{
  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  if (wp)
    wp->DebugBlobEnabled = TRUE;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkDisableProcessDebugBlobCollection(void)
{
  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  if (wp)
    wp->DebugBlobEnabled = FALSE;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkMapProcessDebugBlob(PVOID user)
{
  WDDM_DEBUG_BLOB_OP req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  SIZE_T sz = req.Size ? req.Size : 0x1000u;
  if (sz > 1024u * 1024u)
    return STATUS_INVALID_PARAMETER;

  PVOID va = wddm_alloc_user(sz);
  if (!va)
    return STATUS_NO_MEMORY;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  WDDM_DEBUG_BLOB *bl = wp ? wddm_alloc(sizeof(*bl)) : nullptr;
  if (!bl) {
    UserLeave();
    wddm_free_user(va);
    return STATUS_NO_MEMORY;
  }

  bl->TargetPid = req.TargetPid;
  bl->MappedVa = va;
  bl->Size = sz;
  InsertTailList(&wp->DebugBlobs, &bl->Link);
  UserLeave();

  req.MappedAddress = va;
  req.Size = sz;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkUnmapProcessDebugBlob(PVOID user)
{
  WDDM_DEBUG_BLOB_OP req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  if (!req.MappedAddress)
    return STATUS_INVALID_PARAMETER;

  PVOID va = nullptr;
  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  if (wp) {
    for (LIST_ENTRY *e = wp->DebugBlobs.Flink; e != &wp->DebugBlobs;
         e = e->Flink) {
      WDDM_DEBUG_BLOB *bl = CONTAINING_RECORD(e, WDDM_DEBUG_BLOB, Link);
      if (bl->MappedVa == req.MappedAddress) {
        va = bl->MappedVa;
        RemoveEntryList(&bl->Link);
        wddm_free(bl);
        break;
      }
    }
  }
  UserLeave();

  if (!va)
    return STATUS_INVALID_PARAMETER;
  wddm_free_user(va);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkEnumProcesses(PVOID user)
{
  WDDM_ENUM_PROCESSES req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  UINT total = 0;
  for (LIST_ENTRY *e = g_wddm_procs.Flink; e != &g_wddm_procs; e = e->Flink)
    total++;

  if (!req.pPids || req.Count < total) {
    req.Count = total;
    UserLeave();
    MimeCopyToUser(user, &req, sizeof(req));
    return req.pPids ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
  }

  UINT written = 0;
  for (LIST_ENTRY *e = g_wddm_procs.Flink;
       e != &g_wddm_procs && written < req.Count; e = e->Flink) {
    WDDM_PROCESS *wp = CONTAINING_RECORD(e, WDDM_PROCESS, Link);
    ULONG pid = (ULONG)(ULONG_PTR)PsGetProcessId(wp->Process);
    if (!NT_SUCCESS(MimeCopyToUser(req.pPids + written, &pid, sizeof(pid)))) {
      UserLeave();
      return STATUS_ACCESS_VIOLATION;
    }
    written++;
  }
  req.Count = written;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtDxgkGetProcessList(PVOID user)
{
  WDDM_GET_PROCESS_LIST req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  UINT total = 0;
  for (LIST_ENTRY *e = g_wddm_procs.Flink; e != &g_wddm_procs; e = e->Flink)
    total++;

  if (!req.pProcesses || req.Count < total) {
    req.Count = total;
    UserLeave();
    MimeCopyToUser(user, &req, sizeof(req));
    return req.pProcesses ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
  }

  UINT written = 0;
  for (LIST_ENTRY *e = g_wddm_procs.Flink;
       e != &g_wddm_procs && written < req.Count; e = e->Flink) {
    WDDM_PROCESS *wp = CONTAINING_RECORD(e, WDDM_PROCESS, Link);
    HANDLE pid = PsGetProcessId(wp->Process);
    if (!NT_SUCCESS(MimeCopyToUser(req.pProcesses + written, &pid,
                                   sizeof(pid)))) {
      UserLeave();
      return STATUS_ACCESS_VIOLATION;
    }
    written++;
  }
  req.Count = written;
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIGetPresentHistory(PVOID user)
{
  WDDM_GET_PRESENT_HISTORY req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  req.WrittenSize = 0;
  req.NumTokens = 0;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDIGetPresentQueueEvent(
  D3DKMT_HANDLE hAdapter,
  HANDLE *user_event)
{
  if (!user_event)
    return STATUS_INVALID_PARAMETER;
  LUID luid = {};
  if (hAdapter && !KmtLookupAdapter(hAdapter, &luid, nullptr, nullptr))
    return STATUS_INVALID_PARAMETER;

  OBJECT_ATTRIBUTES oa = {};
  InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
  HANDLE ev = nullptr;
  NTSTATUS st = ZwCreateEvent(&ev, EVENT_ALL_ACCESS, &oa, NotificationEvent,
                              TRUE);
  if (!NT_SUCCESS(st))
    return st;

  if (!NT_SUCCESS(MimeCopyToUser(user_event, &ev, sizeof(ev)))) {
    ZwClose(ev);
    return STATUS_ACCESS_VIOLATION;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISharedPrimaryLockNotification(PVOID user)
{
  WDDM_SHARED_PRIMARY_LOCK req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDISharedPrimaryUnLockNotification(PVOID user)
{
  WDDM_SHARED_PRIMARY_UNLOCK req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIInvalidateActiveVidPn(PVOID user)
{
  WDDM_INVALIDATE_VIDPN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  LUID luid = {};
  if (!KmtLookupAdapter(req.hAdapter, &luid, nullptr, nullptr))
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIPollDisplayChildren(PVOID user)
{
  WDDM_POLL_DISPLAY req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  LUID luid = {};
  if (req.hAdapter && !KmtLookupAdapter(req.hAdapter, &luid, nullptr, nullptr))
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIQueryRemoteVidPnSourceFromGdiDisplayName(PVOID user)
{
  WDDM_QUERY_REMOTE_VIDPN req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  req.VidPnSourceId = 0;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDISetMonitorColorSpaceTransform(PVOID user)
{
  LUID luid = {};
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&luid, user, sizeof(luid))))
    return STATUS_INVALID_PARAMETER;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIQueryFSEBlock(PVOID user)
{
  WDDM_FSE_BLOCK req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  if (wp && wp->FseBlockActive) {
    req.AdapterLuid = wp->FseBlockLuid;
    req.VidPnSourceId = wp->FseBlockSource;
    req.Flags = 1;
  }
  else {
    req.Flags = 0;
  }
  UserLeave();

  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDISetFSEBlock(PVOID user)
{
  WDDM_FSE_BLOCK req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  if (wp) {
    wp->FseBlockActive = (req.Flags != 0);
    wp->FseBlockLuid = req.AdapterLuid;
    wp->FseBlockSource = req.VidPnSourceId;
  }
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDINetDispGetNextChunkInfo(
  HANDLE device,
  UINT timeout_ms,
  UINT timing_event_count,
  HANDLE *timing_events,
  UINT *chunk_count,
  PVOID chunk_info,
  UINT *returned_count)
{
  (void)device;
  (void)timeout_ms;
  (void)timing_events;
  (void)chunk_info;
  if (timing_event_count > 4)
    return STATUS_INVALID_PARAMETER;
  UINT zero = 0;
  if (chunk_count && !NT_SUCCESS(MimeCopyToUser(chunk_count, &zero,
                                                sizeof(zero))))
    return STATUS_ACCESS_VIOLATION;
  if (returned_count && !NT_SUCCESS(MimeCopyToUser(returned_count, &zero,
                                                   sizeof(zero))))
    return STATUS_ACCESS_VIOLATION;
  return STATUS_TIMEOUT;
}

NTSTATUS NTAPI NtGdiDdDDINetDispQueryMiracastDisplayDeviceStatus(
  PCWSTR device_name,
  UINT *status_out)
{
  if (!device_name || !status_out)
    return STATUS_INVALID_PARAMETER;
  WCHAR probe = 0;
  if (!NT_SUCCESS(MimeCopyFromUser(&probe, device_name, sizeof(probe))))
    return STATUS_ACCESS_VIOLATION;
  UINT disconnected = 0;
  return NT_SUCCESS(MimeCopyToUser(status_out, &disconnected,
                                   sizeof(disconnected)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDINetDispQueryMiracastDisplayDeviceSupport(PVOID user)
{
  WDDM_MIRACAST_SUPPORT req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  req.IsSupported = FALSE;
  req.Flags = 0;
  return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req)))
    ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
}

NTSTATUS NTAPI NtGdiDdDDINetDispStartMiracastDisplayDevice(PVOID user)
{
  UCHAR *buf = wddm_alloc(0x228);
  if (!buf)
    return STATUS_NO_MEMORY;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(buf, user, 0x228))) {
    wddm_free(buf);
    return STATUS_INVALID_PARAMETER;
  }
  wddm_free(buf);
  return STATUS_DEVICE_NOT_CONNECTED;
}

NTSTATUS NTAPI NtGdiDdDDINetDispStopMiracastDisplayDevice(
  PCWSTR device_name,
  UINT stop_reason)
{
  (void)stop_reason;
  if (!device_name)
    return STATUS_INVALID_PARAMETER;
  WCHAR probe = 0;
  if (!NT_SUCCESS(MimeCopyFromUser(&probe, device_name, sizeof(probe))))
    return STATUS_ACCESS_VIOLATION;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkRegisterVailProcess(PVOID user)
{
  WDDM_REGISTER_VAIL req;
  if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
    return STATUS_INVALID_PARAMETER;

  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  if (wp)
    wp->VailSessionLuid = req.SessionLuid;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkVailConnect(void)
{
  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(TRUE);
  if (wp)
    wp->VailConnected = TRUE;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkVailDisconnect(void)
{
  UserEnter();
  WDDM_PROCESS *wp = wddm_proc(FALSE);
  if (wp)
    wp->VailConnected = FALSE;
  UserLeave();
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtDxgkVailPromoteCompositionSurface(
  HANDLE surface,
  HANDLE *shared_out)
{
  if (!surface || !shared_out)
    return STATUS_INVALID_PARAMETER;

  HANDLE h_dup = nullptr;
  NTSTATUS st = ZwDuplicateObject(
    NtCurrentProcess(), surface, NtCurrentProcess(), &h_dup,
    0, 0, 0x2u);
  if (!NT_SUCCESS(st)) {
    OBJECT_ATTRIBUTES oa = {};
    InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
    st = ZwCreateEvent(&h_dup, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE);
    if (!NT_SUCCESS(st))
      return st;
  }

  if (!NT_SUCCESS(MimeCopyToUser(shared_out, &h_dup, sizeof(h_dup)))) {
    ZwClose(h_dup);
    return STATUS_ACCESS_VIOLATION;
  }
  return STATUS_SUCCESS;
}
