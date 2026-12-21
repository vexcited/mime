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

/* below dispatch level each routine runs with the lock let go, counted busy so it is not freed under it. */
void NTAPI ExNotifyCallback(PVOID object, PVOID argument1, PVOID argument2)
{
    PCALLBACK_OBJECT callback = object;
    if (!callback || IsListEmpty(&callback->RegisteredCallbacks))
        return;
    KIRQL irql = KeAcquireSpinLockRaiseToDpc(&callback->Lock);
    for (PLIST_ENTRY e = callback->RegisteredCallbacks.Flink; e != &callback->RegisteredCallbacks; e = e->Flink) {
        PCALLBACK_REGISTRATION r = CONTAINING_RECORD(e, CALLBACK_REGISTRATION, Link);
        if (irql == DISPATCH_LEVEL) {
            r->CallbackFunction(r->CallbackContext, argument1, argument2);
            continue;
        }
        if (r->UnregisterWaiting)
            continue;
        r->Busy++;
        KeReleaseSpinLock(&callback->Lock, irql);
        r->CallbackFunction(r->CallbackContext, argument1, argument2);
        irql = KeAcquireSpinLockRaiseToDpc(&callback->Lock);
        if (--r->Busy == 0 && r->UnregisterWaiting)
            KeSetEvent(&g_unregistered, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseSpinLock(&callback->Lock, irql);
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

typedef struct _SE_IMAGE_VERIFICATION_BLOCK_INFO {
  ULONG Version;
  ULONG Size;
  NTSTATUS Status;
  ULONG Flags;
  PFILE_OBJECT FileObject;
  UNICODE_STRING ImagePath;
} SE_IMAGE_VERIFICATION_BLOCK_INFO;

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

static void build_service_reg_path(PCUNICODE_STRING image_name, PWSTR buf,
                                   ULONG cap, PUNICODE_STRING out)
{
  static const WCHAR prefix[] =
    L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\";
  const ULONG prefix_len = RTL_NUMBER_OF(prefix) - 1u;
  if (!image_name || !image_name->Buffer || !image_name->Length ||
      cap <= prefix_len + 1u)
    return;
  ULONG chars = image_name->Length / sizeof(WCHAR);
  ULONG start = chars;
  while (start > 0 && image_name->Buffer[start - 1] != L'\\')
    start--;
  ULONG end = chars;
  for (ULONG i = chars; i > start; i--) {
    if (image_name->Buffer[i - 1] == L'.') {
      end = i - 1;
      break;
    }
  }
  if (end <= start)
    return;
  ULONG stem_len = end - start;
  if (prefix_len + stem_len + 1u > cap)
    stem_len = cap - prefix_len - 1u;
  memcpy(buf, prefix, prefix_len * sizeof(WCHAR));
  memcpy(buf + prefix_len, image_name->Buffer + start,
         stem_len * sizeof(WCHAR));
  ULONG total = prefix_len + stem_len;
  buf[total] = 0;
  out->Buffer = buf;
  out->Length = (USHORT)(total * sizeof(WCHAR));
  out->MaximumLength = (USHORT)((total + 1u) * sizeof(WCHAR));
}

void SeNotifyImageVerificationDriverInfo(PCUNICODE_STRING path, PVOID base,
                                         SIZE_T size, PFILE_OBJECT file,
                                         UCHAR sig_level, UCHAR sig_type)
{
  (void)base;
  (void)size;
  (void)sig_level;
  (void)sig_type;
  if (!ExCbSeImageVerificationDriverInfo ||
      IsListEmpty(&ExCbSeImageVerificationDriverInfo->RegisteredCallbacks))
    return;

  typedef struct _BDCB_SCRATCH {
    WCHAR RegPath[260];
    WCHAR Publisher[256];
    WCHAR Issuer[256];
    UCHAR ImageHash[64];
  } BDCB_SCRATCH;
  BDCB_SCRATCH *scratch = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*scratch),
                                          KI_TAG('B', 'd', 'C', 'b'));
  if (!scratch)
    return;

  BDCB_IMAGE_INFORMATION bdcb = {};
  if (path && path->Buffer && path->Length)
    bdcb.ImageName = *path;
  else if (file && file->FileName.Buffer && file->FileName.Length)
    bdcb.ImageName = file->FileName;
  build_service_reg_path(&bdcb.ImageName, scratch->RegPath,
                         RTL_NUMBER_OF(scratch->RegPath), &bdcb.RegistryPath);

  CI_POLICY_INFO_ policy = {};
  if (file) {
    ULONG hash_len = sizeof(scratch->ImageHash);
    ULONG hash_alg = 0;
    NTSTATUS st = SeCiValidateFileObject(file, 0, 0, &policy, nullptr, nullptr,
                                         scratch->ImageHash, &hash_len,
                                         &hash_alg);
    if (NT_SUCCESS(st)) {
      if (hash_len && hash_len <= sizeof(scratch->ImageHash)) {
        bdcb.ImageHash = scratch->ImageHash;
        bdcb.ImageHashLength = hash_len;
        bdcb.ImageHashAlgorithm = hash_alg;
      }
      CI_CHAIN_INFO_HEADER_ *hdr = policy.CertChainInfo;
      if (hdr && hdr->PtrToCertChainMembers && hdr->NumberOfCertChainMembers) {
        const CI_CHAIN_MEMBER_ *leaf = &hdr->PtrToCertChainMembers[0];
        if (leaf->DigestSize && leaf->DigestSize <= sizeof(leaf->DigestBuffer)) {
          bdcb.CertificateThumbprint = (PVOID)leaf->DigestBuffer;
          bdcb.CertificateThumbprintLength = leaf->DigestSize;
          bdcb.ThumbprintHashAlgorithm = leaf->DigestId;
        }
        ci_string_to_unicode(&leaf->SubjectName, scratch->Publisher,
                             RTL_NUMBER_OF(scratch->Publisher),
                             &bdcb.CertificatePublisher);
        ci_string_to_unicode(&leaf->IssuerName, scratch->Issuer,
                             RTL_NUMBER_OF(scratch->Issuer),
                             &bdcb.CertificateIssuer);
      }
    }
  }

  ExNotifyCallback(ExCbSeImageVerificationDriverInfo,
                   (PVOID)(ULONG_PTR)SE_IMAGE_TYPE_DRIVER, &bdcb);
  if (policy.CertChainInfo)
    ExFreePool(policy.CertChainInfo);
  ExFreePool(scratch);
}

void SeNotifyImageVerificationBlockInfo(PFILE_OBJECT file, NTSTATUS status)
{
  if (!ExCbSeImageVerificationBlockInfo)
    return;
  SE_IMAGE_VERIFICATION_BLOCK_INFO info = {};
  info.Version = 1;
  info.Size = sizeof(info);
  info.Status = status;
  info.FileObject = file;
  if (file)
    info.ImagePath = file->FileName;
  ExNotifyCallback(ExCbSeImageVerificationBlockInfo, &info, nullptr);
}
