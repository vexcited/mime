#ifndef MIME_WINDOWS_SYSTEM_DIAGNOSTICS_PRIVATE_H
#define MIME_WINDOWS_SYSTEM_DIAGNOSTICS_PRIVATE_H

#include <winrt/winrt.h>
#include <mime/win32/roapi.h>

MIME_DEFINE_GUID(IID_IProcessDiagnosticInfo, 0xE830B04B, 0x300E, 0x4EE6, 0xA0, 0xAB, 0x5B, 0x5F, 0x52, 0x31, 0xB4,
                 0x34);
MIME_DEFINE_GUID(IID_IProcessDiagnosticInfo2, 0x9558CB1A, 0x3D0B, 0x49EC, 0xAB, 0x70, 0x4F, 0x7A, 0x11, 0x28, 0x05,
                 0xDE);
MIME_DEFINE_GUID(IID_IProcessDiagnosticInfoStatics, 0x2F41B260, 0xB49F, 0x428C, 0xAA, 0x0E, 0x84, 0x74, 0x4F, 0x49,
                 0xCA, 0x95);
MIME_DEFINE_GUID(IID_IProcessDiagnosticInfoStatics2, 0x4A869897, 0x9899, 0x4A44, 0xA2, 0x9B, 0x09, 0x16, 0x63, 0xBE,
                 0x09, 0xB6);
MIME_DEFINE_GUID(IID_IProcessCpuUsage, 0x0BBB2472, 0xC8BF, 0x423A, 0xA8, 0x10, 0xB5, 0x59, 0xAE, 0x43, 0x54, 0xE2);
MIME_DEFINE_GUID(IID_IProcessCpuUsageReport, 0x8A6D9CAC, 0x3987, 0x4E2F, 0xA1, 0x19, 0x6B, 0x5F, 0xA2, 0x14, 0xF1,
                 0xB4);
MIME_DEFINE_GUID(IID_IProcessDiskUsage, 0x5AD78BFD, 0x7E51, 0x4E53, 0xBF, 0xAA, 0x5A, 0x6E, 0xE1, 0xAA, 0xBB, 0xF8);
MIME_DEFINE_GUID(IID_IProcessDiskUsageReport, 0x401627FD, 0x535D, 0x4C1F, 0x81, 0xB8, 0xDA, 0x54, 0xE1, 0xBE, 0x63,
                 0x5E);
MIME_DEFINE_GUID(IID_IProcessMemoryUsage, 0xF50B229B, 0x827C, 0x42B7, 0xB0, 0x7C, 0x0E, 0x32, 0x62, 0x7E, 0x6B, 0x3E);
MIME_DEFINE_GUID(IID_IProcessMemoryUsageReport, 0xC2C77CBA, 0x1951, 0x4685, 0x85, 0x32, 0x7E, 0x74, 0x9E, 0xCF, 0x8E,
                 0xEB);
/* IVector, IVectorView, IIterable and IIterator of ProcessDiagnosticInfo. */
MIME_DEFINE_GUID(IID_IVector_ProcessDiagnosticInfo, 0xF62E2D01, 0xC1DD, 0x5B60, 0xB5, 0xDA, 0x16, 0x51, 0x8C, 0xBA,
                 0x0B, 0xB0);
MIME_DEFINE_GUID(IID_IVectorView_ProcessDiagnosticInfo, 0x74AB2473, 0x9624, 0x5A06, 0x90, 0x25, 0x6D, 0x91, 0xE6,
                 0x22, 0xBF, 0x8E);
MIME_DEFINE_GUID(IID_IIterable_ProcessDiagnosticInfo, 0x97B73627, 0xB296, 0x5076, 0xB8, 0xCD, 0x6B, 0xD8, 0xA2, 0x40,
                 0xE9, 0x66);
MIME_DEFINE_GUID(IID_IIterator_ProcessDiagnosticInfo, 0xA89B4418, 0x4C3B, 0x5F49, 0xB9, 0x57, 0x78, 0x56, 0x97, 0xC9,
                 0x9A, 0xBF);

MIME_DEFINE_GUID(IID_ISystemDiagnosticInfo, 0xA290FE05, 0xDFF3, 0x407F, 0x9A, 0x1B, 0x0B, 0x2B, 0x31, 0x7C, 0xA8, 0x00);
MIME_DEFINE_GUID(IID_ISystemDiagnosticInfoStatics, 0xD404AC21, 0xFC7D, 0x45F0, 0x9A, 0x3F, 0x39, 0x20, 0x3A, 0xED,
                 0x9F, 0x7E);
MIME_DEFINE_GUID(IID_ISystemDiagnosticInfoStatics2, 0x79DED189, 0x6AF9, 0x4DA9, 0xA4, 0x22, 0x15, 0xF7, 0x32, 0x55,
                 0xB3, 0xEB);
MIME_DEFINE_GUID(IID_ISystemCpuUsage, 0x6037B3AC, 0x02D6, 0x4234, 0x83, 0x62, 0x7F, 0xE3, 0xAD, 0xC8, 0x1F, 0x5F);
MIME_DEFINE_GUID(IID_ISystemCpuUsageReport, 0x2C26D0B2, 0x9483, 0x4F62, 0xAB, 0x57, 0x82, 0xB2, 0x9D, 0x97, 0x19,
                 0xB8);
MIME_DEFINE_GUID(IID_ISystemMemoryUsage, 0x17FFC595, 0x1702, 0x49CF, 0xAA, 0x27, 0x2F, 0x0A, 0x32, 0x59, 0x14, 0x04);
MIME_DEFINE_GUID(IID_ISystemMemoryUsageReport, 0x38663C87, 0x2A9F, 0x403A, 0xBD, 0x19, 0x2C, 0xF3, 0xE8, 0x16, 0x95,
                 0x00);

#define E_BOUNDS_ ((HRESULT)0x8000000BL)

ROAPI BOOL WINAPI RoOriginateError(HRESULT error, HSTRING message);
ROAPI BOOL WINAPI RoOriginateErrorW(HRESULT error, UINT length, LPCWSTR message);

/* SYSTEM_PROCESS_INFORMATION, of the size of pointers of the caller. */
typedef struct PROCESS_ENTRY {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    USHORT NameLength, NameMaximumLength;
    PWSTR NameBuffer;
    LONG BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG_PTR UniqueProcessKey;
    SIZE_T PeakVirtualSize;
    SIZE_T VirtualSize;
    ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivatePageCount;
    LARGE_INTEGER ReadOperationCount;
    LARGE_INTEGER WriteOperationCount;
    LARGE_INTEGER OtherOperationCount;
    LARGE_INTEGER ReadTransferCount;
    LARGE_INTEGER WriteTransferCount;
    LARGE_INTEGER OtherTransferCount;
} PROCESS_ENTRY;

/* the processes as they are now, freed with HeapFree. */
BYTE *ProcessSnapshot(void);

HRESULT ProcessFactory(IActivationFactory **out);
HRESULT SystemFactory(IActivationFactory **out);
/* IVector, IVectorView, IIterable and IIterator of AppDiagnosticInfo. */
MIME_DEFINE_GUID(IID_IVector_AppDiagnosticInfo, 0x9CFFA2C3, 0x7EEB, 0x599C, 0xB9, 0x4D, 0xC7, 0x94, 0xB1, 0x1F, 0x80,
                 0x7F);
MIME_DEFINE_GUID(IID_IVectorView_AppDiagnosticInfo, 0xB0C2C7A4, 0x78BA, 0x50FD, 0x84, 0xFE, 0x00, 0xE0, 0x2A, 0x6C,
                 0x1D, 0x42);
MIME_DEFINE_GUID(IID_IIterable_AppDiagnosticInfo, 0x8118DE8F, 0x3AE3, 0x55E1, 0x80, 0xA8, 0x25, 0x45, 0x3C, 0xDB, 0xA8,
                 0x94);
MIME_DEFINE_GUID(IID_IIterator_AppDiagnosticInfo, 0x183F1E4A, 0x2224, 0x5FE4, 0xB0, 0x64, 0x68, 0x86, 0x9C, 0x53, 0xE3,
                 0x61);

/* a vector of a type: its class and its iterator's, the iid of its view and of what it is handed out as, and which
   vtable of the vector, the view, the iterable and the weak source each of the four interfaces of the class takes. */
typedef struct VECTOR_TYPE {
    WRT_CLASS Vector, Iterator;
    const IID *View, *Result;
    int Order[4];
} VECTOR_TYPE;

extern const VECTOR_TYPE ProcessVectorType, AppVectorType;

/* a vector of the objects, each referenced, which the vector takes over. */
HRESULT VectorNew(const VECTOR_TYPE *type, IInspectable **items, UINT32 count, IInspectable **out);
#define ProcessVectorNew(items, count, out) VectorNew(&ProcessVectorType, items, count, out)
HRESULT AppFactory(IActivationFactory **out);

#endif
