#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

#define IC_MAGIC 0x49435458u
#define IC_MAX_CONFIGS 16u
#define IC_MAX_PROPS 16u

typedef struct IC_CONFIG {
  DWORD InteractionId;
  DWORD Enable;
} IC_CONFIG;

typedef struct IC_OUTPUT_CALLBACK_INFO {
  DWORD InteractionId;
  DWORD InteractionFlags;
  DWORD InputType;
  float X;
  float Y;
  DWORD Extra[12];
} IC_OUTPUT_CALLBACK_INFO;

typedef void (CALLBACK *IC_OUTPUT_CALLBACK)(
    void *client_data, const IC_OUTPUT_CALLBACK_INFO *output);

typedef struct IC_OBJECT {
  DWORD Magic;
  SRWLOCK Lock;
  IC_OUTPUT_CALLBACK Callback;
  void *ClientData;
  IC_CONFIG Configs[IC_MAX_CONFIGS];
  DWORD ConfigCount;
  DWORD Properties[IC_MAX_PROPS];
  BOOL Active;
  DWORD LastPointerId;
} IC_OBJECT;

static IC_OBJECT *ic_validate(HANDLE ctx) {
  if (!ctx) {
    return NULL;
  }
  IC_OBJECT *obj = (IC_OBJECT *)ctx;
  if (obj->Magic != IC_MAGIC) {
    return NULL;
  }
  return obj;
}

__declspec(dllexport) HRESULT WINAPI CreateInteractionContext(
    HANDLE *interaction_context) {
  if (!interaction_context) {
    return (HRESULT)0x80070057u;
  }

  *interaction_context = NULL;
  IC_OBJECT *obj = (IC_OBJECT *)HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(IC_OBJECT));
  if (!obj) {
    return (HRESULT)0x8007000Eu;
  }

  obj->Magic = IC_MAGIC;
  InitializeSRWLock(&obj->Lock);
  obj->Properties[1] = 1u;
  *interaction_context = (HANDLE)obj;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI DestroyInteractionContext(
    HANDLE interaction_context) {
  IC_OBJECT *obj = ic_validate(interaction_context);
  if (!obj) {
    return (HRESULT)0x80070006u;
  }

  obj->Magic = 0;
  HeapFree(GetProcessHeap(), 0, obj);
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI RegisterOutputCallbackInteractionContext(
    HANDLE interaction_context, IC_OUTPUT_CALLBACK callback,
    void *client_data) {
  IC_OBJECT *obj = ic_validate(interaction_context);
  if (!obj) {
    return (HRESULT)0x80070006u;
  }

  AcquireSRWLockExclusive(&obj->Lock);
  obj->Callback = callback;
  obj->ClientData = client_data;
  ReleaseSRWLockExclusive(&obj->Lock);
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI
SetInteractionConfigurationInteractionContext(
    HANDLE interaction_context, UINT32 configuration_count,
    const IC_CONFIG *configuration) {
  IC_OBJECT *obj = ic_validate(interaction_context);
  if (!obj) {
    return (HRESULT)0x80070006u;
  }
  if (configuration_count > 0 && !configuration) {
    return (HRESULT)0x80070057u;
  }
  if (configuration_count > IC_MAX_CONFIGS) {
    return (HRESULT)0x80070057u;
  }

  AcquireSRWLockExclusive(&obj->Lock);
  for (UINT32 i = 0; i < configuration_count; i++) {
    BOOL updated = FALSE;
    for (DWORD j = 0; j < obj->ConfigCount; j++) {
      if (obj->Configs[j].InteractionId == configuration[i].InteractionId) {
        obj->Configs[j].Enable = configuration[i].Enable;
        updated = TRUE;
        break;
      }
    }
    if (!updated && obj->ConfigCount < IC_MAX_CONFIGS) {
      obj->Configs[obj->ConfigCount++] = configuration[i];
    }
  }
  ReleaseSRWLockExclusive(&obj->Lock);
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI SetPropertyInteractionContext(
    HANDLE interaction_context, UINT32 context_property, UINT32 value) {
  IC_OBJECT *obj = ic_validate(interaction_context);
  if (!obj) {
    return (HRESULT)0x80070006u;
  }
  if (context_property >= IC_MAX_PROPS) {
    return (HRESULT)0x80070057u;
  }

  AcquireSRWLockExclusive(&obj->Lock);
  obj->Properties[context_property] = value;
  ReleaseSRWLockExclusive(&obj->Lock);
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI ProcessPointerFramesInteractionContext(
    HANDLE interaction_context, UINT32 entries_count, UINT32 pointer_count,
    const void *pointer_info) {
  IC_OBJECT *obj = ic_validate(interaction_context);
  if (!obj) {
    return (HRESULT)0x80070006u;
  }
  if (entries_count == 0 || pointer_count == 0 || !pointer_info) {
    return (HRESULT)0x80070057u;
  }

  const DWORD *pi = (const DWORD *)pointer_info;
  DWORD input_type = pi[0];
  DWORD pointer_id = pi[1];
  DWORD flags = pi[3];

  AcquireSRWLockExclusive(&obj->Lock);
  obj->Active = TRUE;
  obj->LastPointerId = pointer_id;
  IC_OUTPUT_CALLBACK cb = obj->Callback;
  void *client_data = obj->ClientData;
  ReleaseSRWLockExclusive(&obj->Lock);

  if (cb && (flags & 0x00010000u)) {
    IC_OUTPUT_CALLBACK_INFO out;
    memset(&out, 0, sizeof(out));
    out.InteractionId = 1u;
    out.InteractionFlags = 1u;
    out.InputType = input_type;
    cb(client_data, &out);
  }
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI StopInteractionContext(
    HANDLE interaction_context) {
  IC_OBJECT *obj = ic_validate(interaction_context);
  if (!obj) {
    return (HRESULT)0x80070006u;
  }

  AcquireSRWLockExclusive(&obj->Lock);
  obj->Active = FALSE;
  ReleaseSRWLockExclusive(&obj->Lock);
  return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
