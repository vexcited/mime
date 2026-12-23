#include "../ntos.h"

typedef void(NTAPI *PCALLBACK_FUNCTION)(PVOID context, PVOID argument1, PVOID argument2);

/* the callback object and its registrations as windows lays them out, which drivers find through the name. */
typedef struct _CALLBACK_OBJECT {
    ULONG Signature;
    KSPIN_LOCK Lock;
    LIST_ENTRY RegisteredCallbacks;
    BOOLEAN AllowMultipleCallbacks;
    LIST_ENTRY Entry;
} CALLBACK_OBJECT, *PCALLBACK_OBJECT;
MIME_STATIC_ASSERT(sizeof(CALLBACK_OBJECT) == 0x38, "CALLBACK_OBJECT");

typedef struct _CALLBACK_REGISTRATION {
    LIST_ENTRY Link;
    PCALLBACK_OBJECT CallbackObject;
    PCALLBACK_FUNCTION CallbackFunction;
    PVOID CallbackContext;
    ULONG Busy;
    BOOLEAN UnregisterWaiting;
} CALLBACK_REGISTRATION, *PCALLBACK_REGISTRATION;
MIME_STATIC_ASSERT(sizeof(CALLBACK_REGISTRATION) == 0x30, "CALLBACK_REGISTRATION");

#define CALLBACK_SIGNATURE 0x6C6C6143 /* "Call" */
#define CALLBACK_ALL_ACCESS 0x1F0001

POBJECT_TYPE ExCallbackObjectType;
PCALLBACK_OBJECT ExCbSetSystemTime;
PCALLBACK_OBJECT ExCbSetSystemState;
PCALLBACK_OBJECT ExCbPowerState;
PCALLBACK_OBJECT ExCbProcessorAdd;
PCALLBACK_OBJECT ExCbSeImageVerificationDriverInfo;
PCALLBACK_OBJECT ExCbSeImageVerificationBlockInfo;

static LIST_ENTRY g_objects = {&g_objects, &g_objects};
static KSPIN_LOCK g_objects_lock;
static KEVENT g_unregistered;

static void callback_delete(PVOID object)
{
    PCALLBACK_OBJECT callback = object;
    KIRQL irql;
    KeAcquireSpinLock(&g_objects_lock, &irql);
    if (callback->Entry.Flink)
        RemoveEntryList(&callback->Entry);
    KeReleaseSpinLock(&g_objects_lock, irql);
}

void ExpInitializeCallbacks(void)
{
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = CALLBACK_ALL_ACCESS;
    init.DeleteProcedure = callback_delete;
    ObSetGenericMapping(&init, 0x20001, 0x120000, 0x20000, CALLBACK_ALL_ACCESS);
    ExCallbackObjectType = ObCreateObjectType(L"Callback", &init);
    KeInitializeSpinLock(&g_objects_lock);
    KeInitializeEvent(&g_unregistered, NotificationEvent, FALSE);
}

NTSTATUS NTAPI ExCreateCallback(PCALLBACK_OBJECT *out, POBJECT_ATTRIBUTES attributes, BOOLEAN create,
                                BOOLEAN multiple)
{
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    PVOID object;
    if (attributes->ObjectName) {
        status = ObReferenceObjectByName(attributes->ObjectName, attributes->Attributes | OBJ_KERNEL_HANDLE, nullptr,
                                         0, ExCallbackObjectType, KernelMode, nullptr, &object);
        if (NT_SUCCESS(status)) {
            *out = object;
            return status;
        }
    }
    if (!create)
        return status;
    status = ObCreateObject(ExCallbackObjectType, attributes, KernelMode, sizeof(CALLBACK_OBJECT), &object);
    if (!NT_SUCCESS(status))
        return status;
    PCALLBACK_OBJECT callback = object;
    memset(callback, 0, sizeof(*callback));
    callback->Signature = CALLBACK_SIGNATURE;
    callback->AllowMultipleCallbacks = multiple;
    InitializeListHead(&callback->RegisteredCallbacks);
    KIRQL irql;
    KeAcquireSpinLock(&g_objects_lock, &irql);
    InsertTailList(&g_objects, &callback->Entry);
    KeReleaseSpinLock(&g_objects_lock, irql);
    /* the reference the caller gets, the one of the creation goes with the insertion as no handle is asked for. */
    ObReferenceObject(callback);
    OBJECT_ATTRIBUTES oa = *attributes;
    oa.Attributes |= OBJ_KERNEL_HANDLE;
    status = ObInsertObjectNamed(callback, &oa, FILE_READ_DATA, KernelMode, nullptr);
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(callback);
        return status;
    }
    *out = callback;
    return STATUS_SUCCESS;
}

PVOID NTAPI ExRegisterCallback(PCALLBACK_OBJECT callback, PCALLBACK_FUNCTION function, PVOID context)
{
    ObReferenceObject(callback);
    PCALLBACK_REGISTRATION r = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*r), KI_TAG('C', 'B', 'R', 'e'));
    if (!r) {
        ObDereferenceObject(callback);
        return nullptr;
    }
    r->CallbackObject = callback;
    r->CallbackFunction = function;
    r->CallbackContext = context;
    r->Busy = 0;
    r->UnregisterWaiting = FALSE;
    BOOLEAN added = FALSE;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&callback->Lock);
    if (callback->AllowMultipleCallbacks || IsListEmpty(&callback->RegisteredCallbacks)) {
        InsertTailList(&callback->RegisteredCallbacks, &r->Link);
        added = TRUE;
    }
    KeReleaseSpinLock(&callback->Lock, irql);
    if (!added) {
        ExFreePool(r);
        ObDereferenceObject(callback);
        return nullptr;
    }
    return r;
}

/* a routine still running on another thread is waited for, so its driver may unload once this returns. */
void NTAPI ExUnregisterCallback(PVOID registration)
{
    PCALLBACK_REGISTRATION r = registration;
    PCALLBACK_OBJECT callback = r->CallbackObject;
    KIRQL irql;
    for (;;) {
        irql = KeAcquireSpinLockRaiseToDpc(&callback->Lock);
        if (!r->Busy)
            break;
        r->UnregisterWaiting = TRUE;
        KeClearEvent(&g_unregistered);
        KeReleaseSpinLock(&callback->Lock, irql);
        KeWaitForSingleObject(&g_unregistered, Executive, KernelMode, FALSE, nullptr);
    }
    RemoveEntryList(&r->Link);
    KeReleaseSpinLock(&callback->Lock, irql);
    ExFreePool(r);
    ObDereferenceObject(callback);
}

typedef void (*REFRESH_ARGUMENT)(PVOID argument, const void *source);

/*
 * below dispatch level each routine runs with the lock let go, counted busy so
 * it is not freed under it. refresh makes the second argument again before
 * each routine, so none sees what another wrote there.
 */
static void notify_each(PCALLBACK_OBJECT callback, PVOID argument1,
                        PVOID argument2, REFRESH_ARGUMENT refresh,
                        const void *source)
{
  if (!callback || IsListEmpty(&callback->RegisteredCallbacks))
    return;
  KIRQL irql = KeAcquireSpinLockRaiseToDpc(&callback->Lock);
  for (PLIST_ENTRY e = callback->RegisteredCallbacks.Flink;
       e != &callback->RegisteredCallbacks; e = e->Flink) {
    PCALLBACK_REGISTRATION r = CONTAINING_RECORD(e, CALLBACK_REGISTRATION,
                                                 Link);
    if (irql < DISPATCH_LEVEL) {
      if (r->UnregisterWaiting)
        continue;
      r->Busy++;
      KeReleaseSpinLock(&callback->Lock, irql);
    }

    if (refresh)
      refresh(argument2, source);
    KiInvokeCallback4((PVOID)r->CallbackFunction, FALSE,
                      (ULONG_PTR)r->CallbackContext, (ULONG_PTR)argument1,
                      (ULONG_PTR)argument2, 0);

    if (irql < DISPATCH_LEVEL) {
      irql = KeAcquireSpinLockRaiseToDpc(&callback->Lock);
      if (--r->Busy == 0 && r->UnregisterWaiting)
        KeSetEvent(&g_unregistered, IO_NO_INCREMENT, FALSE);
    }
  }
  KeReleaseSpinLock(&callback->Lock, irql);
}

void NTAPI ExNotifyCallback(PVOID object, PVOID argument1, PVOID argument2)
{
  notify_each(object, argument1, argument2, nullptr, nullptr);
}

/* the callbacks windows creates at boot and notifies itself, in its order. */
void ExpCreateCallbacks(void)
{
    static const struct {
        PCALLBACK_OBJECT *Object;
        PCWSTR Name;
    } boot[] = {
        {nullptr, L"\\Callback\\EnlightenmentState"},
        {&ExCbSetSystemTime, L"\\Callback\\SetSystemTime"},
        {&ExCbSetSystemState, L"\\Callback\\SetSystemState"},
        {&ExCbPowerState, L"\\Callback\\PowerState"},
        {&ExCbProcessorAdd, L"\\Callback\\ProcessorAdd"},
        {nullptr, L"\\Callback\\Phase1InitComplete"},
        {&ExCbSeImageVerificationDriverInfo, L"\\Callback\\SeImageVerificationDriverInfo"},
        {&ExCbSeImageVerificationBlockInfo, L"\\Callback\\SeImageVerificationBlockInfo"},
        {nullptr, L"\\Callback\\IoSessionNotifications"},
        {nullptr, L"\\Callback\\IoExternalDmaUnblock"},
        {nullptr, L"\\Callback\\LicensingData"},
        {nullptr, L"\\Callback\\NdisBindUnbind"},
        {nullptr, L"\\Callback\\AfdTdxCallback"},
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(boot); i++) {
        UNICODE_STRING name;
        RtlInitUnicodeString(&name, boot[i].Name);
        OBJECT_ATTRIBUTES oa;
        InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE | OBJ_PERMANENT, nullptr, nullptr);
        PCALLBACK_OBJECT callback;
        NTSTATUS status = ExCreateCallback(&callback, &oa, TRUE, TRUE);
        if (!NT_SUCCESS(status))
            KiLogPrintf("cannot create %ls: %08x", boot[i].Name, status);
        else if (boot[i].Object)
            *boot[i].Object = callback;
        else
            ObDereferenceObject(callback);
    }
}

/*
 * the callbacks of image verification ride on the two callback objects, as on windows: drivers hear of the drivers
 * loaded, and of the ones blocked, through the informational kind.
 */
#define SE_IMAGE_TYPE_DRIVER 1
#define SE_IMAGE_TYPE_ALL 4

NTSTATUS NTAPI SeRegisterImageVerificationCallback(ULONG type, ULONG callback_type, PCALLBACK_FUNCTION function,
                                                   PVOID context, PVOID token, PVOID *handle)
{
    BOOLEAN valid;
    if (type == SE_IMAGE_TYPE_DRIVER)
        valid = callback_type == 0;
    else if (type == SE_IMAGE_TYPE_ALL)
        valid = callback_type == 1;
    else
        return STATUS_INVALID_PARAMETER_1;
    if (!valid)
        return STATUS_INVALID_PARAMETER_2;
    if (token)
        return STATUS_INVALID_PARAMETER_5;
    PVOID r = ExRegisterCallback(callback_type ? ExCbSeImageVerificationBlockInfo : ExCbSeImageVerificationDriverInfo,
                                 function, context);
    if (!r)
        return STATUS_INSUFFICIENT_RESOURCES;
    *handle = r;
    return STATUS_SUCCESS;
}

void NTAPI SeUnregisterImageVerificationCallback(PVOID handle)
{
    ExUnregisterCallback(handle);
}

typedef enum _BDCB_CLASSIFICATION {
  BdCbClassificationUnknownImage = 0,
  BdCbClassificationKnownGoodImage,
  BdCbClassificationKnownBadImage,
  BdCbClassificationKnownBadImageBootCritical,
  BdCbClassificationEnd,
} BDCB_CLASSIFICATION;

typedef struct _BDCB_IMAGE_INFORMATION {
  BDCB_CLASSIFICATION Classification;
  ULONG ImageFlags;
  UNICODE_STRING ImageName;
  UNICODE_STRING RegistryPath;
  UNICODE_STRING CertificatePublisher;
  UNICODE_STRING CertificateIssuer;
  PVOID ImageHash;
  PVOID CertificateThumbprint;
  ULONG ImageHashAlgorithm;
  ULONG ThumbprintHashAlgorithm;
  ULONG ImageHashLength;
  ULONG CertificateThumbprintLength;
} BDCB_IMAGE_INFORMATION, *PBDCB_IMAGE_INFORMATION;
MIME_STATIC_ASSERT(sizeof(BDCB_IMAGE_INFORMATION) == 0x68u,
                   "BDCB_IMAGE_INFORMATION");

/* the information with everything it points to. */
typedef struct IMAGE_REPORT {
  BDCB_IMAGE_INFORMATION Info;
  ULONG Size;
  UCHAR ImageHash[64];
  UCHAR Thumbprint[64];
  WCHAR Publisher[256];
  WCHAR Issuer[256];
  WCHAR ImageName[];
} IMAGE_REPORT;

static void ci_string_to_unicode(const CI_STRING_ *src, PWSTR buf, ULONG cap,
                                 PUNICODE_STRING out)
{
  if (!src || !src->Pointer || !src->Length || !buf || cap < 2)
    return;
  ULONG n = 0;
  if (src->Tag == 0x1Eu) {
    ULONG pairs = src->Length / 2u;
    for (ULONG i = 0; i < pairs && n + 1 < cap; i++) {
      buf[n++] = (WCHAR)(((USHORT)src->Pointer[i * 2u] << 8) |
                         src->Pointer[i * 2u + 1u]);
    }
  }
  else {
    ULONG i = 0;
    while (i < src->Length && n + 1 < cap) {
      UCHAR c = src->Pointer[i++];
      if (c < 0x80u) {
        buf[n++] = (WCHAR)c;
      }
      else if ((c & 0xE0u) == 0xC0u && i < src->Length) {
        ULONG cp = ((ULONG)(c & 0x1Fu) << 6) | (src->Pointer[i++] & 0x3Fu);
        buf[n++] = (WCHAR)cp;
      }
      else if ((c & 0xF0u) == 0xE0u && i + 1 < src->Length) {
        ULONG cp = ((ULONG)(c & 0x0Fu) << 12) |
                   ((ULONG)(src->Pointer[i] & 0x3Fu) << 6) |
                   (src->Pointer[i + 1] & 0x3Fu);
        i += 2;
        buf[n++] = (WCHAR)cp;
      }
      else {
        buf[n++] = (WCHAR)c;
      }
    }
  }
  buf[n] = 0;
  out->Buffer = buf;
  out->Length = (USHORT)(n * sizeof(WCHAR));
  out->MaximumLength = (USHORT)((n + 1u) * sizeof(WCHAR));
}

static void refresh_report(PVOID argument, const void *source)
{
  const IMAGE_REPORT *report = source;
  IMAGE_REPORT *copy = argument;
  memcpy(copy, report, report->Size);

  BDCB_IMAGE_INFORMATION *info = &copy->Info;
  if (info->ImageName.Buffer)
    info->ImageName.Buffer = copy->ImageName;
  if (info->CertificatePublisher.Buffer)
    info->CertificatePublisher.Buffer = copy->Publisher;
  if (info->CertificateIssuer.Buffer)
    info->CertificateIssuer.Buffer = copy->Issuer;
  if (info->ImageHash)
    info->ImageHash = copy->ImageHash;
  if (info->CertificateThumbprint)
    info->CertificateThumbprint = copy->Thumbprint;
}

static void describe_signer(IMAGE_REPORT *report, const CI_POLICY_INFO_ *policy)
{
  const CI_CHAIN_INFO_HEADER_ *chain = policy->CertChainInfo;
  if (!chain || !chain->PtrToCertChainMembers ||
      !chain->NumberOfCertChainMembers)
    return;

  const CI_CHAIN_MEMBER_ *leaf = &chain->PtrToCertChainMembers[0];
  BDCB_IMAGE_INFORMATION *info = &report->Info;
  if (leaf->DigestSize && leaf->DigestSize <= sizeof(report->Thumbprint)) {
    memcpy(report->Thumbprint, leaf->DigestBuffer, leaf->DigestSize);
    info->CertificateThumbprint = report->Thumbprint;
    info->CertificateThumbprintLength = leaf->DigestSize;
    info->ThumbprintHashAlgorithm = leaf->DigestId;
  }
  ci_string_to_unicode(&leaf->SubjectName, report->Publisher,
                       RTL_NUMBER_OF(report->Publisher),
                       &info->CertificatePublisher);
  ci_string_to_unicode(&leaf->IssuerName, report->Issuer,
                       RTL_NUMBER_OF(report->Issuer),
                       &info->CertificateIssuer);
}

static void describe_file(IMAGE_REPORT *report, PFILE_OBJECT file,
                          BOOLEAN blocked)
{
  ULONG length = sizeof(report->ImageHash);
  ULONG algorithm = 0;
  BOOLEAN hashed = FALSE;
  if (!blocked) {
    CI_POLICY_INFO_ policy = {};
    NTSTATUS status = SeCiValidateFileObject(file, 0, 0, &policy, nullptr,
                                             nullptr, report->ImageHash,
                                             &length, &algorithm);
    if (NT_SUCCESS(status)) {
      hashed = length && length <= sizeof(report->ImageHash);
      describe_signer(report, &policy);
    }
    if (policy.CertChainInfo)
      ExFreePool(policy.CertChainInfo);
  }
  if (!hashed) {
    length = sizeof(report->ImageHash);
    hashed = SeCiComputePeHash(file, report->ImageHash, &length, &algorithm);
  }
  if (hashed) {
    report->Info.ImageHash = report->ImageHash;
    report->Info.ImageHashLength = length;
    report->Info.ImageHashAlgorithm = algorithm;
  }
}

/*
 * code integrity leaves the classification, the flags and the registry path
 * zero, and names no signer of a blocked image.
 */
static void report_image(PCALLBACK_OBJECT callback, ULONG type,
                         PCUNICODE_STRING path, PFILE_OBJECT file)
{
  if (!callback || IsListEmpty(&callback->RegisteredCallbacks))
    return;
  PCUNICODE_STRING name = path;
  if (file && file->FileName.Buffer && file->FileName.Length)
    name = &file->FileName;
  USHORT length = name && name->Buffer ? name->Length : 0;

  ULONG size = (sizeof(IMAGE_REPORT) + length + 15u) & ~15u;
  IMAGE_REPORT *report = ExAllocatePool2(POOL_FLAG_NON_PAGED, size * 2u,
                                         KI_TAG('C', 'I', 's', 'c'));
  if (!report)
    return;
  report->Size = size;
  if (length) {
    memcpy(report->ImageName, name->Buffer, length);
    report->Info.ImageName = (UNICODE_STRING){length, length,
                                              report->ImageName};
  }
  if (file)
    describe_file(report, file, type == SE_IMAGE_TYPE_ALL);

  notify_each(callback, (PVOID)(ULONG_PTR)type, (PUCHAR)report + size,
              refresh_report, report);
  ExFreePool(report);
}

void SeNotifyImageVerificationDriverInfo(PCUNICODE_STRING path, PVOID base,
                                         SIZE_T size, PFILE_OBJECT file,
                                         UCHAR sig_level, UCHAR sig_type)
{
  report_image(ExCbSeImageVerificationDriverInfo, SE_IMAGE_TYPE_DRIVER, path,
               file);
}

void SeNotifyImageVerificationBlockInfo(PFILE_OBJECT file, NTSTATUS status)
{
  report_image(ExCbSeImageVerificationBlockInfo, SE_IMAGE_TYPE_ALL, nullptr,
               file);
}
