#include <mime/ddk.h>
#include "rtl.h"

#define BTAMPM_TAG 'mpmB'
#define BTAMPM_MAGIC 0x4D504D42u

#ifndef STATUS_INVALID_DEVICE_STATE
#define STATUS_INVALID_DEVICE_STATE ((NTSTATUS)0xC0000184L)
#endif

typedef struct _BTA_MPM_CLIENT {
  LIST_ENTRY Link;
  ULONG Magic;
  ULONG ProfileType;
  PVOID Context;
  PVOID Callbacks;
  PVOID PnpContext;
  PVOID PnpCallback;
  BOOLEAN PnpRegistered;
  ULONG ConnectionStatus;
  LONG PlayStatus;
  ULONG SuspendStatus;
  ULONG SuspendFlags;
  USHORT RemoteVersion;
  ULONG Generation;
} BTA_MPM_CLIENT, *PBTA_MPM_CLIENT;

typedef struct _BTA_MPM_HANDLE_BOX {
  PBTA_MPM_CLIENT Client;
} BTA_MPM_HANDLE_BOX, *PBTA_MPM_HANDLE_BOX;

static KSPIN_LOCK g_mpm_lock = 0;
static LIST_ENTRY g_mpm_clients = { &g_mpm_clients, &g_mpm_clients };
static LONG g_mpm_generation = 0;

static PBTA_MPM_CLIENT mpm_resolve_handle(PVOID handle_slot) {
  PBTA_MPM_HANDLE_BOX box = (PBTA_MPM_HANDLE_BOX)handle_slot;
  PBTA_MPM_CLIENT client;

  if (!box) {
    return NULL;
  }

  client = box->Client;
  if (!client || client->Magic != BTAMPM_MAGIC) {
    return NULL;
  }

  return client;
}

static ULONG mpm_append_wstr(
  PWSTR dst,
  ULONG dst_cap,
  ULONG pos,
  PCWSTR src,
  ULONG src_chars
) {
  ULONG i;

  for (i = 0; i < src_chars; i++) {
    if (pos + 1 < dst_cap) {
      dst[pos] = src[i];
    }
    pos++;
  }

  return pos;
}

static ULONG mpm_append_ulong(
  PWSTR dst,
  ULONG dst_cap,
  ULONG pos,
  ULONG val
) {
  WCHAR digits[12];
  ULONG count = 0;

  if (val == 0) {
    digits[count++] = L'0';
  }
  else {
    while (val > 0 && count < 12) {
      digits[count++] = (WCHAR)(L'0' + (val % 10));
      val /= 10;
    }
  }

  while (count > 0) {
    count--;
    if (pos + 1 < dst_cap) {
      dst[pos] = digits[count];
    }
    pos++;
  }

  return pos;
}

NTSTATUS NTAPI BtaMpmRegister(
  PVOID context,
  ULONG profile_type,
  PVOID callbacks,
  PVOID *out_handle
) {
  PBTA_MPM_CLIENT client;
  PBTA_MPM_HANDLE_BOX box;
  KIRQL old_irql;

  if (!out_handle) {
    return STATUS_INVALID_PARAMETER;
  }


  client = (PBTA_MPM_CLIENT)ExAllocatePoolWithTag(
    NonPagedPoolNx,
    sizeof(*client),
    BTAMPM_TAG
  );
  if (!client) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  box = (PBTA_MPM_HANDLE_BOX)ExAllocatePoolWithTag(
    NonPagedPoolNx,
    sizeof(*box),
    BTAMPM_TAG
  );
  if (!box) {
    ExFreePoolWithTag(client, BTAMPM_TAG);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memset(client, 0, sizeof(*client));
  client->Magic = BTAMPM_MAGIC;
  client->ProfileType = profile_type;
  client->Context = context;
  client->Callbacks = callbacks;
  client->RemoteVersion = 0x0103u;
  client->Generation = (ULONG)__atomic_add_fetch(
    &g_mpm_generation,
    1,
    __ATOMIC_SEQ_CST
  );

  box->Client = client;

  KeAcquireSpinLock(&g_mpm_lock, &old_irql);
  InsertTailList(&g_mpm_clients, &client->Link);
  KeReleaseSpinLock(&g_mpm_lock, old_irql);

  *out_handle = box;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BtaMpmUnregister(PVOID handle_slot) {
  PBTA_MPM_HANDLE_BOX box = (PBTA_MPM_HANDLE_BOX)handle_slot;
  PBTA_MPM_CLIENT client;
  KIRQL old_irql;

  client = mpm_resolve_handle(handle_slot);
  if (!client) {
    return STATUS_INVALID_PARAMETER;
  }

  KeAcquireSpinLock(&g_mpm_lock, &old_irql);
  RemoveEntryList(&client->Link);
  client->Magic = 0;
  box->Client = NULL;
  KeReleaseSpinLock(&g_mpm_lock, old_irql);

  ExFreePoolWithTag(client, BTAMPM_TAG);
  ExFreePoolWithTag(box, BTAMPM_TAG);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BtaMpmRegisterPnp(
  PVOID handle_slot,
  PVOID pnp_context,
  PVOID pnp_callback
) {
  PBTA_MPM_CLIENT client;
  KIRQL old_irql;

  client = mpm_resolve_handle(handle_slot);
  if (!client) {
    return STATUS_INVALID_PARAMETER;
  }

  KeAcquireSpinLock(&g_mpm_lock, &old_irql);
  client->PnpContext = pnp_context;
  client->PnpCallback = pnp_callback;
  client->PnpRegistered = TRUE;
  KeReleaseSpinLock(&g_mpm_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BtaMpmUnregisterPnp(PVOID handle_slot) {
  PBTA_MPM_CLIENT client;
  KIRQL old_irql;

  client = mpm_resolve_handle(handle_slot);
  if (!client || !client->PnpRegistered) {
    return STATUS_INVALID_DEVICE_STATE;
  }

  KeAcquireSpinLock(&g_mpm_lock, &old_irql);
  client->PnpRegistered = FALSE;
  client->PnpContext = NULL;
  client->PnpCallback = NULL;
  KeReleaseSpinLock(&g_mpm_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BtaMpmConnectionRequest(
  PVOID handle_slot,
  ULONG request_type,
  ULONG flags
) {
  PBTA_MPM_CLIENT client;
  KIRQL old_irql;

  client = mpm_resolve_handle(handle_slot);
  if (!client) {
    return STATUS_INVALID_PARAMETER;
  }

  KeAcquireSpinLock(&g_mpm_lock, &old_irql);
  client->ConnectionStatus = request_type;
  client->SuspendFlags = flags;
  client->Generation = (ULONG)__atomic_add_fetch(
    &g_mpm_generation,
    1,
    __ATOMIC_SEQ_CST
  );
  KeReleaseSpinLock(&g_mpm_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BtaMpmSuspendRequest(
  PVOID handle_slot,
  ULONG reason,
  ULONG flags
) {
  PBTA_MPM_CLIENT client;
  KIRQL old_irql;

  client = mpm_resolve_handle(handle_slot);
  if (!client) {
    return STATUS_INVALID_PARAMETER;
  }

  KeAcquireSpinLock(&g_mpm_lock, &old_irql);
  client->SuspendStatus = reason;
  client->SuspendFlags = flags;
  client->Generation = (ULONG)__atomic_add_fetch(
    &g_mpm_generation,
    1,
    __ATOMIC_SEQ_CST
  );
  KeReleaseSpinLock(&g_mpm_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BtaMpmUpdateConnectionStatus(
  PVOID handle_slot,
  ULONG status,
  ULONG flags
) {
  PBTA_MPM_CLIENT client;
  KIRQL old_irql;

  client = mpm_resolve_handle(handle_slot);
  if (!client) {
    return STATUS_INVALID_PARAMETER;
  }

  KeAcquireSpinLock(&g_mpm_lock, &old_irql);
  client->ConnectionStatus = status;
  client->SuspendFlags = flags;
  client->Generation = (ULONG)__atomic_add_fetch(
    &g_mpm_generation,
    1,
    __ATOMIC_SEQ_CST
  );
  KeReleaseSpinLock(&g_mpm_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BtaMpmUpdatePlayStatus(
  PVOID handle_slot,
  LONG play_status
) {
  PBTA_MPM_CLIENT client;
  KIRQL old_irql;

  client = mpm_resolve_handle(handle_slot);
  if (!client) {
    return STATUS_INVALID_PARAMETER;
  }

  KeAcquireSpinLock(&g_mpm_lock, &old_irql);
  client->PlayStatus = play_status;
  client->Generation = (ULONG)__atomic_add_fetch(
    &g_mpm_generation,
    1,
    __ATOMIC_SEQ_CST
  );
  KeReleaseSpinLock(&g_mpm_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BtaMpmUpdateSuspendStatus(
  PVOID handle_slot,
  ULONG suspend_status,
  ULONG flags
) {
  PBTA_MPM_CLIENT client;
  KIRQL old_irql;

  client = mpm_resolve_handle(handle_slot);
  if (!client) {
    return STATUS_INVALID_PARAMETER;
  }

  KeAcquireSpinLock(&g_mpm_lock, &old_irql);
  client->SuspendStatus = suspend_status;
  client->SuspendFlags = flags;
  client->Generation = (ULONG)__atomic_add_fetch(
    &g_mpm_generation,
    1,
    __ATOMIC_SEQ_CST
  );
  KeReleaseSpinLock(&g_mpm_lock, old_irql);

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BtaMpmGetRemoteDeviceProfileVersionAndAttribute(
  PVOID device_context,
  ULONG profile_id,
  PUSHORT out_version,
  PVOID out_attribute,
  PULONG out_attribute_len
) {
  KIRQL old_irql;
  PLIST_ENTRY entry;
  USHORT version = 0x0103u;

  if (!out_version) {
    return STATUS_INVALID_PARAMETER;
  }


  KeAcquireSpinLock(&g_mpm_lock, &old_irql);
  for (entry = g_mpm_clients.Flink; entry != &g_mpm_clients;
    entry = entry->Flink) {
    PBTA_MPM_CLIENT c = CONTAINING_RECORD(entry, BTA_MPM_CLIENT, Link);
    if (c->Context == device_context || c->ProfileType == profile_id) {
      version = c->RemoteVersion;
      break;
    }
  }
  KeReleaseSpinLock(&g_mpm_lock, old_irql);

  *out_version = version;

  if (out_attribute && out_attribute_len && *out_attribute_len >= 2) {
    memset(out_attribute, 0, *out_attribute_len);
    *(PUSHORT)out_attribute = version;
    *out_attribute_len = sizeof(USHORT);
  }
  else if (out_attribute_len) {
    *out_attribute_len = 0;
  }

  return STATUS_SUCCESS;
}

NTSTATUS NTAPI BtaMpmBuildIndirectStringFromMessageWithSingleUTF8Arg(
  PCUNICODE_STRING module_path,
  ULONG message_id,
  PCSTR utf8_arg,
  ULONG utf8_len,
  PWSTR out_buffer,
  ULONG out_chars
) {
  ULONG pos = 0;
  ULONG i;
  WCHAR at_sign = L'@';
  WCHAR comma_minus[2] = { L',', L'-' };
  WCHAR sep_open[2] = { L';', L'(' };
  WCHAR close_paren = L')';

  if (!module_path || !module_path->Buffer || !out_buffer || out_chars < 2) {
    return STATUS_INVALID_PARAMETER;
  }

  pos = mpm_append_wstr(out_buffer, out_chars, pos, &at_sign, 1);
  pos = mpm_append_wstr(
    out_buffer,
    out_chars,
    pos,
    module_path->Buffer,
    module_path->Length / sizeof(WCHAR)
  );
  pos = mpm_append_wstr(out_buffer, out_chars, pos, comma_minus, 2);
  pos = mpm_append_ulong(out_buffer, out_chars, pos, message_id);

  if (utf8_arg && utf8_len > 0) {
    pos = mpm_append_wstr(out_buffer, out_chars, pos, sep_open, 2);
    for (i = 0; i < utf8_len && utf8_arg[i] != '\0'; i++) {
      WCHAR ch = (WCHAR)(UCHAR)utf8_arg[i];
      pos = mpm_append_wstr(out_buffer, out_chars, pos, &ch, 1);
    }
    pos = mpm_append_wstr(out_buffer, out_chars, pos, &close_paren, 1);
  }

  if (pos >= out_chars) {
    out_buffer[out_chars - 1] = L'\0';
    return STATUS_BUFFER_TOO_SMALL;
  }

  out_buffer[pos] = L'\0';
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
