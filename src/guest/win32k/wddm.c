/*
 * WDDM (Windows Display Driver Model) kernel subsystem for win32k.sys.
 *
 * Implements the NtGdiDdDDI* and NtDxgk* kernel thunks consumed by genuine Windows 11
 * dxgi.dll, d3d11.dll, and d3d10warp.dll (via gdi32.dll -> gdi32full.dll -> win32u.dll).
 * Struct layouts and sizes are verified against Windows 11 26300.9457 dxgkrnl.sys.
 */
#include "win32k.h"

NTKERNELAPI extern MimeBootInfo *HalBootInfo;
NTKERNELAPI NTSTATUS NTAPI KeDelayExecutionThread(KPROCESSOR_MODE mode, BOOLEAN alertable, PLARGE_INTEGER interval);
NTKERNELAPI LARGE_INTEGER NTAPI KeQueryPerformanceCounter(PLARGE_INTEGER freq);
NTKERNELAPI NTSTATUS NTAPI ZwClose(HANDLE handle);

#define WDDM_TAG 'mddW'

/* Handle namespaces (non-overlapping with KMT_HANDLE_BASE 0x40000000 in kmt.c). */
#define WDDM_H_DEV_BASE   0x40010000u
#define WDDM_H_CTX_BASE   0x40020000u
#define WDDM_H_PQ_BASE    0x40030000u
#define WDDM_H_RES_BASE   0x40040000u
#define WDDM_H_ALLOC_BASE 0x40050000u
#define WDDM_H_SYNC_BASE  0x40060000u
#define WDDM_H_KM_BASE    0x40070000u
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
 * Windows 11 26300.9457 x64 D3DKMT ABI structures (with size assertions).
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
#define WDDM_CA_NON_SECURE           0x00000004u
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

#define WDDM_SYNC_MUTEX                    1u
#define WDDM_SYNC_SEMAPHORE                2u
#define WDDM_SYNC_FENCE                    3u
#define WDDM_SYNC_CPU_NOTIFICATION         4u
#define WDDM_SYNC_MONITORED_FENCE          5u
#define WDDM_SYNC_PERIODIC_MONITORED_FENCE 7u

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
} WDDM_KEYED_MUTEX;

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
    UINT NextDevId;
    UINT NextCtxId;
    UINT NextPqId;
    UINT NextResId;
    UINT NextAllocId;
    UINT NextSyncId;
    UINT NextKmId;
    ULONG64 NextGpuVa;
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
    BOOLEAN IsSync;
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
    /* Sync payload */
    UINT SyncType;
    ULONG64 FenceValue;
} WDDM_SHARED_OBJ;

static LIST_ENTRY g_wddm_procs = {&g_wddm_procs, &g_wddm_procs};
static LIST_ENTRY g_wddm_shared = {&g_wddm_shared, &g_wddm_shared};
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

static WDDM_PROCESS *wddm_proc(BOOLEAN create)
{
    PEPROCESS cur = PsGetCurrentProcess();
    for (LIST_ENTRY *e = g_wddm_procs.Flink; e != &g_wddm_procs; e = e->Flink) {
        WDDM_PROCESS *wp = CONTAINING_RECORD(e, WDDM_PROCESS, Link);
        if (wp->Process == cur)
            return wp;
    }
    if (!create)
        return nullptr;
    WDDM_PROCESS *wp = wddm_alloc(sizeof(*wp));
    if (!wp)
        return nullptr;
    wp->Process = cur;
    InitializeListHead(&wp->Devices);
    InitializeListHead(&wp->Contexts);
    InitializeListHead(&wp->PagingQueues);
    InitializeListHead(&wp->Resources);
    InitializeListHead(&wp->Allocs);
    InitializeListHead(&wp->Syncs);
    InitializeListHead(&wp->KeyedMutexes);
    wp->NextDevId = 1;
    wp->NextCtxId = 1;
    wp->NextPqId = 1;
    wp->NextResId = 1;
    wp->NextAllocId = 1;
    wp->NextSyncId = 1;
    wp->NextKmId = 1;
    wp->NextGpuVa = 0x0000010000000000ull;
    InsertTailList(&g_wddm_procs, &wp->Link);
    return wp;
}

static WDDM_DEVICE *find_device(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
    for (LIST_ENTRY *e = wp->Devices.Flink; e != &wp->Devices; e = e->Flink) {
        WDDM_DEVICE *d = CONTAINING_RECORD(e, WDDM_DEVICE, Link);
        if (d->Handle == h)
            return d;
    }
    return nullptr;
}

static WDDM_CONTEXT *find_context(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
    for (LIST_ENTRY *e = wp->Contexts.Flink; e != &wp->Contexts; e = e->Flink) {
        WDDM_CONTEXT *c = CONTAINING_RECORD(e, WDDM_CONTEXT, Link);
        if (c->Handle == h)
            return c;
    }
    return nullptr;
}

static WDDM_PAGING_QUEUE *find_pq(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
    for (LIST_ENTRY *e = wp->PagingQueues.Flink; e != &wp->PagingQueues; e = e->Flink) {
        WDDM_PAGING_QUEUE *pq = CONTAINING_RECORD(e, WDDM_PAGING_QUEUE, Link);
        if (pq->Handle == h)
            return pq;
    }
    return nullptr;
}

static WDDM_RESOURCE *find_resource(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
    for (LIST_ENTRY *e = wp->Resources.Flink; e != &wp->Resources; e = e->Flink) {
        WDDM_RESOURCE *r = CONTAINING_RECORD(e, WDDM_RESOURCE, Link);
        if (r->Handle == h)
            return r;
    }
    return nullptr;
}

static WDDM_ALLOC *find_alloc(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
    for (LIST_ENTRY *e = wp->Allocs.Flink; e != &wp->Allocs; e = e->Flink) {
        WDDM_ALLOC *a = CONTAINING_RECORD(e, WDDM_ALLOC, Link);
        if (a->Handle == h)
            return a;
    }
    return nullptr;
}

static WDDM_SYNC *find_sync(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
    for (LIST_ENTRY *e = wp->Syncs.Flink; e != &wp->Syncs; e = e->Flink) {
        WDDM_SYNC *s = CONTAINING_RECORD(e, WDDM_SYNC, Link);
        if (s->Handle == h)
            return s;
    }
    return nullptr;
}

static WDDM_KEYED_MUTEX *find_km(WDDM_PROCESS *wp, D3DKMT_HANDLE h)
{
    for (LIST_ENTRY *e = wp->KeyedMutexes.Flink; e != &wp->KeyedMutexes; e = e->Flink) {
        WDDM_KEYED_MUTEX *km = CONTAINING_RECORD(e, WDDM_KEYED_MUTEX, Link);
        if (km->Handle == h)
            return km;
    }
    return nullptr;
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
    if (type == WDDM_SYNC_MONITORED_FENCE || type == WDDM_SYNC_PERIODIC_MONITORED_FENCE || type == WDDM_SYNC_FENCE) {
        s->CpuVa = wddm_alloc_user(0x1000);
        if (!s->CpuVa) {
            wddm_free(s);
            return nullptr;
        }
        MimeCopyToUser(s->CpuVa, &s->FenceValue, sizeof(ULONG64));
        s->GpuVa = alloc_gpu_va(wp, 0, 0, 0, 0x10000);
    }
    InsertTailList(&wp->Syncs, &s->Link);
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
            for (LIST_ENTRY *se = g_wddm_shared.Flink; se != &g_wddm_shared; se = se->Flink) {
                WDDM_SHARED_OBJ *sh = CONTAINING_RECORD(se, WDDM_SHARED_OBJ, Link);
                if (sh->OwnerAlloc == a)
                    sh->OwnerAlloc = nullptr;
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
            wddm_free(km);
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
            wddm_free(r->RuntimeData);
            wddm_free(r->ResPrivData);
            wddm_free(r);
        }
        for (LIST_ENTRY *e = wp->Allocs.Flink; e != &wp->Allocs;) {
            LIST_ENTRY *next = e->Flink;
            WDDM_ALLOC *a = CONTAINING_RECORD(e, WDDM_ALLOC, Link);
            if (a->Resource == hResource) {
                RemoveEntryList(&a->Link);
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
            sh->GlobalHandle = WDDM_H_SHARE_BASE + (g_wddm_next_share_id++) * WDDM_H_STEP;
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

NTSTATUS NTAPI NtGdiDdDDIPresent(PVOID user)
{
    WDDM_PRESENT *req = wddm_alloc(sizeof(*req));
    if (!req)
        return STATUS_NO_MEMORY;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(req, user, sizeof(*req)))) {
        wddm_free(req);
        return STATUS_INVALID_PARAMETER;
    }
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
    wddm_free(req);
    return STATUS_SUCCESS;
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
    OBJECT_ATTRIBUTES oa = {};
    POBJECT_ATTRIBUTES oa_ptr = nullptr;
    if (user_oa) {
        if (!NT_SUCCESS(MimeCopyFromUser(&oa, user_oa, sizeof(oa))))
            return STATUS_ACCESS_VIOLATION;
        oa_ptr = &oa;
    } else {
        InitializeObjectAttributes(&oa, nullptr, 0, nullptr, nullptr);
        oa_ptr = &oa;
    }
    HANDLE h_nt = nullptr;
    NTSTATUS st = ZwCreateEvent(&h_nt, access ? access : EVENT_ALL_ACCESS, oa_ptr, NotificationEvent, FALSE);
    if (!NT_SUCCESS(st))
        return st;
    PVOID nt_obj = nullptr;
    if (!NT_SUCCESS(ObReferenceObjectByHandle(h_nt, 0, nullptr, KernelMode, &nt_obj, nullptr))) {
        ZwClose(h_nt);
        return STATUS_INVALID_HANDLE;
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
    }
    if (sh) {
        sh->NtObject = nt_obj; /* keeps the reference alive */
    } else {
        ObDereferenceObject(nt_obj);
    }
    UserLeave();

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
    InsertTailList(&wp->KeyedMutexes, &km->Link);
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
    InsertTailList(&wp->KeyedMutexes, &km->Link);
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

NTSTATUS NTAPI NtGdiDdDDIOpenAdapterFromHdc(PVOID user)
{
    WDDM_OPENADAPTERFROMHDC req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    UINT h = KmtDefaultAdapterHandle();
    LUID luid = {};
    ULONG type = 0;
    ULONG64 ded = 0;
    if (!KmtLookupAdapter(h, &luid, &type, &ded))
        return STATUS_INVALID_PARAMETER;
    req.hAdapter = h;
    req.AdapterLuid = luid;
    req.VidPnSourceId = 0;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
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
    ULONG64 phys_ram = HalBootInfo->phys_ram_size ? HalBootInfo->phys_ram_size : HalBootInfo->ram_size;
    ULONG64 sys = phys_ram / 2;
    ULONG64 budget = (req.MemorySegmentGroup == 0 && ded) ? ded : sys;
    req.Budget = budget;
    req.CurrentUsage = 0;
    req.CurrentReservation = 0;
    req.AvailableForReservation = budget / 2;
    return NT_SUCCESS(MimeCopyToUser(user, &req, sizeof(req))) ? STATUS_SUCCESS : STATUS_ACCESS_VIOLATION;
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

static void wddm_wait_vblank_60hz(void)
{
    /* Pace callers to 60Hz (~16.667ms) so VSync threads (e.g. Chromium) do not busy-spin. */
    LARGE_INTEGER interval = {.QuadPart = -166667ll};
    KeDelayExecutionThread(UserMode, FALSE, &interval);
}

NTSTATUS NTAPI NtGdiDdDDIWaitForVerticalBlankEvent(PVOID user)
{
    WDDM_WAITVBLANK req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    wddm_wait_vblank_60hz();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtGdiDdDDIWaitForVerticalBlankEvent2(PVOID user)
{
    WDDM_WAITVBLANK2 req;
    if (!user || !NT_SUCCESS(MimeCopyFromUser(&req, user, sizeof(req))))
        return STATUS_INVALID_PARAMETER;
    wddm_wait_vblank_60hz();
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
