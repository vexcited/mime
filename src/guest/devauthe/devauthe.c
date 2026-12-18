#include <mime/ddk.h>
#include "rtl.h"

#define DEVAUTH_TAG 'htAD'
#define DEVAUTH_KEY_MIN 16u
#define DEVAUTH_KEY_MAX 512u
#define DEVAUTH_KEY_BYTES 64u

typedef struct _DEVAUTH_SESSION {
  LIST_ENTRY Link;
  PVOID DeviceId;
  PVOID Config;
  ULONG State;
  ULONG HostMsgCount;
  ULONG DeviceMsgCount;
  ULONG LastError;
  UCHAR SessionKey[DEVAUTH_KEY_BYTES];
  UCHAR Nonce[16];
} DEVAUTH_SESSION, *PDEVAUTH_SESSION;

typedef struct _DEVAUTH_DEVICE_INFO {
  ULONG Version;
  ULONG State;
  ULONG Flags;
  ULONG Reserved;
  ULONGLONG DeviceId;
} DEVAUTH_DEVICE_INFO, *PDEVAUTH_DEVICE_INFO;

typedef struct _DEVAUTH_TELEMETRY_INFO {
  ULONG Version;
  ULONG State;
  ULONG HostMsgCount;
  ULONG DeviceMsgCount;
  ULONG LastError;
} DEVAUTH_TELEMETRY_INFO, *PDEVAUTH_TELEMETRY_INFO;

static KSPIN_LOCK g_auth_lock = 0;
static LIST_ENTRY g_auth_sessions = { &g_auth_sessions, &g_auth_sessions };

static PDEVAUTH_SESSION devauth_find_locked(PVOID device_id) {
  PLIST_ENTRY entry;

  for (entry = g_auth_sessions.Flink; entry != &g_auth_sessions;
    entry = entry->Flink) {
    PDEVAUTH_SESSION s = CONTAINING_RECORD(entry, DEVAUTH_SESSION, Link);
    if (s->DeviceId == device_id) {
      return s;
    }
  }

  return NULL;
}

static void devauth_mix_bytes(
  PUCHAR dst,
  ULONG dst_len,
  const UCHAR *src,
  ULONG src_len
) {
  ULONG i;
  UCHAR acc = 0x5Au;

  for (i = 0; i < src_len; i++) {
    acc = (UCHAR)((acc * 33u) ^ src[i] ^ (UCHAR)i);
    dst[i % dst_len] ^= acc;
  }
}

NTSTATUS NTAPI DevAuthRegister(PVOID device_id, PVOID config) {
  PDEVAUTH_SESSION session;
  KIRQL old_irql;
  LARGE_INTEGER now;
  ULONGLONG id_val;
  ULONG i;

  if (!device_id) {
    return STATUS_INVALID_PARAMETER;
  }


  KeAcquireSpinLock(&g_auth_lock, &old_irql);
  if (devauth_find_locked(device_id)) {
    KeReleaseSpinLock(&g_auth_lock, old_irql);
    return STATUS_OBJECT_NAME_COLLISION;
  }
  KeReleaseSpinLock(&g_auth_lock, old_irql);

  session = (PDEVAUTH_SESSION)ExAllocatePoolWithTag(
    NonPagedPoolNx,
    sizeof(*session),
    DEVAUTH_TAG
  );
  if (!session) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memset(session, 0, sizeof(*session));
  session->DeviceId = device_id;
  session->Config = config;
  session->State = 1u;

  KeQuerySystemTime(&now);
  id_val = (ULONGLONG)(ULONG_PTR)device_id ^ (ULONGLONG)now.QuadPart;

  for (i = 0; i < sizeof(session->Nonce); i++) {
    id_val = id_val * 6364136223846793005ULL + 1442695040888963407ULL;
    session->Nonce[i] = (UCHAR)(id_val >> 56);
  }
  for (i = 0; i < DEVAUTH_KEY_BYTES; i++) {
    id_val = id_val * 6364136223846793005ULL + 1442695040888963407ULL;
    session->SessionKey[i] = (UCHAR)(id_val >> 56);
  }

  KeAcquireSpinLock(&g_auth_lock, &old_irql);
  InsertTailList(&g_auth_sessions, &session->Link);
  KeReleaseSpinLock(&g_auth_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DevAuthUnregister(PVOID device_id, PVOID reserved) {
  PDEVAUTH_SESSION session;
  KIRQL old_irql;

  (void)reserved;

  KeAcquireSpinLock(&g_auth_lock, &old_irql);
  session = devauth_find_locked(device_id);
  if (session) {
    RemoveEntryList(&session->Link);
  }
  KeReleaseSpinLock(&g_auth_lock, old_irql);

  if (!session) {
    return STATUS_NOT_FOUND;
  }

  memset(session->SessionKey, 0, sizeof(session->SessionKey));
  ExFreePoolWithTag(session, DEVAUTH_TAG);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DevAuthGetHostMessage(
  PVOID device_id,
  PVOID out_buffer,
  PULONG out_length,
  PULONG out_state
) {
  PDEVAUTH_SESSION session;
  KIRQL old_irql;
  ULONG msg_len = 24u;
  UCHAR msg[24];

  if (!out_length) {
    return STATUS_INVALID_PARAMETER;
  }


  KeAcquireSpinLock(&g_auth_lock, &old_irql);
  session = devauth_find_locked(device_id);
  if (!session) {
    KeReleaseSpinLock(&g_auth_lock, old_irql);
    return STATUS_NOT_FOUND;
  }

  if (!out_buffer || *out_length < msg_len) {
    *out_length = msg_len;
    KeReleaseSpinLock(&g_auth_lock, old_irql);
    return STATUS_BUFFER_TOO_SMALL;
  }

  session->HostMsgCount++;
  if (session->State < 2u) {
    session->State = 2u;
  }

  memset(msg, 0, sizeof(msg));
  msg[0] = 0x01u;
  msg[1] = (UCHAR)session->State;
  msg[2] = (UCHAR)(msg_len & 0xFFu);
  msg[3] = 0x00u;
  memcpy(msg + 8, session->Nonce, 16);

  memcpy(out_buffer, msg, msg_len);
  *out_length = msg_len;
  if (out_state) {
    *out_state = session->State;
  }
  KeReleaseSpinLock(&g_auth_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DevAuthProcessDeviceMessage(
  PVOID device_id,
  const void *in_buffer,
  ULONG in_length,
  PULONG out_state
) {
  PDEVAUTH_SESSION session;
  KIRQL old_irql;

  if (!in_buffer || in_length == 0) {
    return STATUS_INVALID_PARAMETER;
  }


  KeAcquireSpinLock(&g_auth_lock, &old_irql);
  session = devauth_find_locked(device_id);
  if (!session) {
    KeReleaseSpinLock(&g_auth_lock, old_irql);
    return STATUS_NOT_FOUND;
  }

  session->DeviceMsgCount++;
  devauth_mix_bytes(
    session->SessionKey,
    DEVAUTH_KEY_BYTES,
    (const UCHAR *)in_buffer,
    in_length
  );
  session->State = 3u;

  if (out_state) {
    *out_state = session->State;
  }
  KeReleaseSpinLock(&g_auth_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DevAuthExportKey(
  PVOID device_id,
  PVOID out_key,
  ULONG key_length,
  PULONG out_written
) {
  PDEVAUTH_SESSION session;
  KIRQL old_irql;
  ULONG i;
  PUCHAR dst = (PUCHAR)out_key;

  if (!out_key || key_length < DEVAUTH_KEY_MIN ||
    key_length > DEVAUTH_KEY_MAX) {
    return STATUS_INVALID_PARAMETER;
  }


  KeAcquireSpinLock(&g_auth_lock, &old_irql);
  session = devauth_find_locked(device_id);
  if (!session) {
    KeReleaseSpinLock(&g_auth_lock, old_irql);
    return STATUS_NOT_FOUND;
  }

  for (i = 0; i < key_length; i++) {
    dst[i] = (UCHAR)(session->SessionKey[i % DEVAUTH_KEY_BYTES] ^ (UCHAR)i);
  }
  KeReleaseSpinLock(&g_auth_lock, old_irql);

  if (out_written) {
    *out_written = key_length;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DevAuthGetDeviceInfo(
  PVOID device_id,
  PDEVAUTH_DEVICE_INFO out_info
) {
  PDEVAUTH_SESSION session;
  KIRQL old_irql;

  if (!out_info) {
    return STATUS_INVALID_PARAMETER;
  }

  out_info->Version = 1u;

  KeAcquireSpinLock(&g_auth_lock, &old_irql);
  session = devauth_find_locked(device_id);
  if (!session) {
    KeReleaseSpinLock(&g_auth_lock, old_irql);
    return STATUS_NOT_FOUND;
  }

  out_info->State = session->State;
  out_info->Flags = (session->State >= 3u) ? 1u : 0u;
  out_info->Reserved = 0u;
  out_info->DeviceId = (ULONGLONG)(ULONG_PTR)session->DeviceId;
  KeReleaseSpinLock(&g_auth_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DevAuthGetTelemetryInfo(
  PVOID device_id,
  PDEVAUTH_TELEMETRY_INFO out_info
) {
  PDEVAUTH_SESSION session;
  KIRQL old_irql;

  if (!out_info) {
    return STATUS_INVALID_PARAMETER;
  }


  KeAcquireSpinLock(&g_auth_lock, &old_irql);
  session = devauth_find_locked(device_id);
  if (!session) {
    KeReleaseSpinLock(&g_auth_lock, old_irql);
    return STATUS_NOT_FOUND;
  }

  out_info->Version = 1u;
  out_info->State = session->State;
  out_info->HostMsgCount = session->HostMsgCount;
  out_info->DeviceMsgCount = session->DeviceMsgCount;
  out_info->LastError = session->LastError;
  KeReleaseSpinLock(&g_auth_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(
  PDRIVER_OBJECT driver_object,
  PUNICODE_STRING registry_path
) {
  (void)driver_object;
  (void)registry_path;
  return STATUS_SUCCESS;
}
