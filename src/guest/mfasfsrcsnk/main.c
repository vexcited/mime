#include <mime/nt.h>
#include <mime/win32/winbase.h>
#include <rtl.h>

typedef struct ASF_GUID {
  DWORD Data1;
  WORD Data2;
  WORD Data3;
  BYTE Data4[8];
} ASF_GUID;

static const ASF_GUID g_iid_iunknown = {
  0x00000000u, 0x0000u, 0x0000u,
  { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};

static const ASF_GUID g_iid_asf_profile = {
  0xD267BF6Au, 0x028Bu, 0x4E0Du,
  { 0x90u, 0x3Du, 0x43u, 0xA0u, 0xEFu, 0x82u, 0x0Du, 0x47u }
};

static const ASF_GUID g_iid_asf_content_info = {
  0xB1DCA5CDu, 0xD5DAu, 0x44DBu,
  { 0x8Eu, 0x57u, 0xDBu, 0x0Bu, 0x0Bu, 0x1Eu, 0xF3u, 0x2Eu }
};

static const ASF_GUID g_iid_asf_splitter = {
  0x12558295u, 0xE399u, 0x11D5u,
  { 0xBCu, 0x2Au, 0x00u, 0xB0u, 0xD0u, 0xF3u, 0xF4u, 0xABu }
};

static const ASF_GUID g_iid_asf_mux = {
  0x57BDD80Au, 0x9B38u, 0x4838u,
  { 0xB7u, 0x37u, 0xC5u, 0x8Fu, 0x67u, 0x0Du, 0x7Du, 0x4Fu }
};

static const ASF_GUID g_iid_asf_indexer = {
  0x53590F48u, 0xDC3Bu, 0x4297u,
  { 0x81u, 0x3Fu, 0x78u, 0x77u, 0x61u, 0xADu, 0x7Bu, 0x3Eu }
};

static const ASF_GUID g_iid_asf_selector = {
  0xD01BAD4Au, 0x4FA0u, 0x4A60u,
  { 0x93u, 0x49u, 0xC2u, 0x7Eu, 0x62u, 0xDAu, 0x9Du, 0x04u }
};

static const ASF_GUID g_iid_media_sink = {
  0x6EF2A660u, 0x47C0u, 0x4666u,
  { 0xB1u, 0x3Du, 0xCBu, 0xB7u, 0x17u, 0xF2u, 0xFAu, 0x2Cu }
};

static const ASF_GUID g_iid_activate = {
  0x7FEE9E9Au, 0x4A89u, 0x47A6u,
  { 0x89u, 0x9Cu, 0xB6u, 0xA5u, 0x3Au, 0x70u, 0xFBu, 0x67u }
};

static const BYTE g_asf_header_guid[16] = {
  0x30u, 0x26u, 0xB2u, 0x75u, 0x8Eu, 0x66u, 0xCFu, 0x11u,
  0xA6u, 0xD9u, 0x00u, 0xAAu, 0x00u, 0x62u, 0xCEu, 0x6Cu
};

typedef struct ASF_OBJ {
  void *const *Vtbl;
  LONG RefCount;
  ASF_GUID PrimaryIid;
  SRWLOCK Lock;
  DWORD Flags;
  DWORD StreamCount;
  WORD StreamNums[16];
  void *Streams[16];
  void *Profile;
  void *ByteStream;
  UINT64 HeaderSize;
  WCHAR FileName[MAX_PATH];
} ASF_OBJ;

extern HRESULT WINAPI MFCreatePresentationDescriptor(
    DWORD count, void **streams, void **out_pd);

static BOOL asf_guid_eq(const ASF_GUID *a, const ASF_GUID *b) {
  return memcmp(a, b, sizeof(ASF_GUID)) == 0;
}

static HRESULT WINAPI asf_qi(void *self, const ASF_GUID *riid, void **ppv) {
  ASF_OBJ *obj = (ASF_OBJ *)self;
  if (!riid || !ppv) {
    return (HRESULT)0x80004003u;
  }
  *ppv = NULL;
  if (asf_guid_eq(riid, &g_iid_iunknown) ||
      asf_guid_eq(riid, &obj->PrimaryIid)) {
    InterlockedIncrement(&obj->RefCount);
    *ppv = obj;
    return S_OK;
  }
  return (HRESULT)0x80004002u;
}

static ULONG WINAPI asf_addref(void *self) {
  ASF_OBJ *obj = (ASF_OBJ *)self;
  return (ULONG)InterlockedIncrement(&obj->RefCount);
}

static ULONG WINAPI asf_release(void *self) {
  ASF_OBJ *obj = (ASF_OBJ *)self;
  LONG ref = InterlockedDecrement(&obj->RefCount);
  if (ref <= 0) {
    if (obj->Profile) {
      asf_release(obj->Profile);
    }
    HeapFree(GetProcessHeap(), 0, obj);
    return 0;
  }
  return (ULONG)ref;
}

static HRESULT WINAPI asf_profile_get_stream_count(void *self, DWORD *count) {
  ASF_OBJ *obj = (ASF_OBJ *)self;
  if (!count) {
    return (HRESULT)0x80004003u;
  }
  AcquireSRWLockShared(&obj->Lock);
  *count = obj->StreamCount;
  ReleaseSRWLockShared(&obj->Lock);
  return S_OK;
}

static HRESULT WINAPI asf_profile_get_stream(
    void *self, DWORD index, WORD *stream_num, void **out_stream) {
  ASF_OBJ *obj = (ASF_OBJ *)self;
  if (!stream_num || !out_stream) {
    return (HRESULT)0x80004003u;
  }
  AcquireSRWLockShared(&obj->Lock);
  if (index >= obj->StreamCount) {
    ReleaseSRWLockShared(&obj->Lock);
    return (HRESULT)0x80070057u;
  }
  *stream_num = obj->StreamNums[index];
  *out_stream = obj->Streams[index];
  ReleaseSRWLockShared(&obj->Lock);
  return S_OK;
}

static HRESULT WINAPI asf_profile_set_stream(void *self, void *stream) {
  ASF_OBJ *obj = (ASF_OBJ *)self;
  if (!stream) {
    return (HRESULT)0x80004003u;
  }
  AcquireSRWLockExclusive(&obj->Lock);
  if (obj->StreamCount >= 16u) {
    ReleaseSRWLockExclusive(&obj->Lock);
    return (HRESULT)0x8007000Eu;
  }
  DWORD idx = obj->StreamCount++;
  obj->StreamNums[idx] = (WORD)(idx + 1u);
  obj->Streams[idx] = stream;
  ReleaseSRWLockExclusive(&obj->Lock);
  return S_OK;
}

static HRESULT WINAPI asf_cinfo_get_hdr_size(
    void *self, void *buf, UINT64 *cb_hdr) {
  ASF_OBJ *obj = (ASF_OBJ *)self;
  (void)buf;
  if (!cb_hdr) {
    return (HRESULT)0x80004003u;
  }
  AcquireSRWLockShared(&obj->Lock);
  *cb_hdr = obj->HeaderSize ? obj->HeaderSize : 30u;
  ReleaseSRWLockShared(&obj->Lock);
  return S_OK;
}

static HRESULT WINAPI asf_cinfo_parse_hdr(
    void *self, void *buf, UINT64 offset) {
  ASF_OBJ *obj = (ASF_OBJ *)self;
  (void)offset;
  if (!buf) {
    return (HRESULT)0x80004003u;
  }
  AcquireSRWLockExclusive(&obj->Lock);
  obj->HeaderSize = 30u;
  ReleaseSRWLockExclusive(&obj->Lock);
  return S_OK;
}

static HRESULT WINAPI asf_cinfo_gen_hdr(
    void *self, void *buf, DWORD *pcb_hdr) {
  ASF_OBJ *obj = (ASF_OBJ *)self;
  if (!pcb_hdr) {
    return (HRESULT)0x80004003u;
  }
  if (!buf) {
    *pcb_hdr = 30u;
    return S_OK;
  }
  BYTE hdr[30];
  memset(hdr, 0, sizeof(hdr));
  memcpy(hdr, g_asf_header_guid, 16u);
  hdr[16] = 30u;
  hdr[28] = 1u;
  hdr[29] = 2u;
  AcquireSRWLockExclusive(&obj->Lock);
  obj->HeaderSize = 30u;
  ReleaseSRWLockExclusive(&obj->Lock);
  *pcb_hdr = 30u;
  return S_OK;
}

static HRESULT WINAPI asf_generic_set_flags(void *self, DWORD flags) {
  ASF_OBJ *obj = (ASF_OBJ *)self;
  AcquireSRWLockExclusive(&obj->Lock);
  obj->Flags = flags;
  ReleaseSRWLockExclusive(&obj->Lock);
  return S_OK;
}

static HRESULT WINAPI asf_generic_get_flags(void *self, DWORD *flags) {
  ASF_OBJ *obj = (ASF_OBJ *)self;
  if (!flags) {
    return (HRESULT)0x80004003u;
  }
  AcquireSRWLockShared(&obj->Lock);
  *flags = obj->Flags;
  ReleaseSRWLockShared(&obj->Lock);
  return S_OK;
}

static void *const g_asf_profile_vtbl[16] = {
  (void *)asf_qi, (void *)asf_addref, (void *)asf_release,
  (void *)asf_profile_get_stream_count, (void *)asf_profile_get_stream,
  (void *)asf_profile_set_stream, (void *)asf_generic_get_flags,
  (void *)asf_generic_set_flags, (void *)asf_generic_get_flags,
  (void *)asf_generic_set_flags, (void *)asf_generic_get_flags,
  (void *)asf_generic_set_flags, (void *)asf_generic_get_flags,
  (void *)asf_generic_set_flags, (void *)asf_generic_get_flags,
  (void *)asf_generic_set_flags
};

static void *const g_asf_cinfo_vtbl[16] = {
  (void *)asf_qi, (void *)asf_addref, (void *)asf_release,
  (void *)asf_cinfo_get_hdr_size, (void *)asf_cinfo_parse_hdr,
  (void *)asf_cinfo_gen_hdr, (void *)asf_generic_get_flags,
  (void *)asf_generic_set_flags, (void *)asf_generic_get_flags,
  (void *)asf_generic_set_flags, (void *)asf_generic_get_flags,
  (void *)asf_generic_set_flags, (void *)asf_generic_get_flags,
  (void *)asf_generic_set_flags, (void *)asf_generic_get_flags,
  (void *)asf_generic_set_flags
};

static ASF_OBJ *asf_alloc_obj(const ASF_GUID *iid, void *const *vtbl) {
  ASF_OBJ *obj = (ASF_OBJ *)HeapAlloc(
      GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(ASF_OBJ));
  if (!obj) {
    return NULL;
  }
  obj->Vtbl = vtbl;
  obj->RefCount = 1;
  obj->PrimaryIid = *iid;
  InitializeSRWLock(&obj->Lock);
  return obj;
}

static SIZE_T asf_wlen(const WCHAR *s) {
  SIZE_T n = 0;
  while (s[n]) {
    n++;
  }
  return n;
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFProfile(void **out_profile) {
  if (!out_profile) {
    return (HRESULT)0x80004003u;
  }
  ASF_OBJ *obj = asf_alloc_obj(&g_iid_asf_profile, g_asf_profile_vtbl);
  if (!obj) {
    return (HRESULT)0x8007000Eu;
  }
  *out_profile = obj;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFContentInfo(
    void **out_content_info) {
  if (!out_content_info) {
    return (HRESULT)0x80004003u;
  }
  ASF_OBJ *obj = asf_alloc_obj(&g_iid_asf_content_info, g_asf_cinfo_vtbl);
  if (!obj) {
    return (HRESULT)0x8007000Eu;
  }
  *out_content_info = obj;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFSplitter(void **out_splitter) {
  if (!out_splitter) {
    return (HRESULT)0x80004003u;
  }
  ASF_OBJ *obj = asf_alloc_obj(&g_iid_asf_splitter, g_asf_cinfo_vtbl);
  if (!obj) {
    return (HRESULT)0x8007000Eu;
  }
  *out_splitter = obj;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFMultiplexer(void **out_mux) {
  if (!out_mux) {
    return (HRESULT)0x80004003u;
  }
  ASF_OBJ *obj = asf_alloc_obj(&g_iid_asf_mux, g_asf_cinfo_vtbl);
  if (!obj) {
    return (HRESULT)0x8007000Eu;
  }
  *out_mux = obj;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFIndexer(void **out_indexer) {
  if (!out_indexer) {
    return (HRESULT)0x80004003u;
  }
  ASF_OBJ *obj = asf_alloc_obj(&g_iid_asf_indexer, g_asf_cinfo_vtbl);
  if (!obj) {
    return (HRESULT)0x8007000Eu;
  }
  *out_indexer = obj;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFIndexerByteStream(
    void *content_stream, UINT64 index_start_offset, void **out_stream) {
  (void)index_start_offset;

  if (!content_stream || !out_stream) {
    return (HRESULT)0x80004003u;
  }
  ASF_OBJ *obj = asf_alloc_obj(&g_iid_asf_indexer, g_asf_cinfo_vtbl);
  if (!obj) {
    return (HRESULT)0x8007000Eu;
  }
  obj->ByteStream = content_stream;
  *out_stream = obj;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFStreamSelector(
    void *asf_header_info, void **out_selector) {
  if (!asf_header_info || !out_selector) {
    return (HRESULT)0x80004003u;
  }
  ASF_OBJ *obj = asf_alloc_obj(&g_iid_asf_selector, g_asf_cinfo_vtbl);
  if (!obj) {
    return (HRESULT)0x8007000Eu;
  }
  *out_selector = obj;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFMediaSink(
    void *byte_stream, void **out_sink) {
  if (!byte_stream || !out_sink) {
    return (HRESULT)0x80004003u;
  }
  ASF_OBJ *obj = asf_alloc_obj(&g_iid_media_sink, g_asf_cinfo_vtbl);
  if (!obj) {
    return (HRESULT)0x8007000Eu;
  }
  obj->ByteStream = byte_stream;
  *out_sink = obj;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFStreamingMediaSink(
    void *byte_stream, void **out_sink) {
  return MFCreateASFMediaSink(byte_stream, out_sink);
}

static HRESULT asf_create_sink_activate(
    PCWSTR file_name, void *content_info, void **out_activate) {
  if (!content_info || !out_activate) {
    return (HRESULT)0x80004003u;
  }
  ASF_OBJ *obj = asf_alloc_obj(&g_iid_activate, g_asf_cinfo_vtbl);
  if (!obj) {
    return (HRESULT)0x8007000Eu;
  }
  if (file_name) {
    SIZE_T len = asf_wlen(file_name);
    if (len >= MAX_PATH) {
      len = MAX_PATH - 1u;
    }
    memcpy(obj->FileName, file_name, len * sizeof(WCHAR));
    obj->FileName[len] = 0;
  }
  *out_activate = obj;
  return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFMediaSinkActivate(
    PCWSTR file_name, void *content_info, void **out_activate) {
  return asf_create_sink_activate(file_name, content_info, out_activate);
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFMediaSinkActivateNoInit(
    PCWSTR file_name, void *content_info, void **out_activate) {
  return asf_create_sink_activate(file_name, content_info, out_activate);
}

__declspec(dllexport) HRESULT WINAPI MFCreateASFStreamingMediaSinkActivate(
    void *byte_stream_activate, void *content_info, void **out_activate) {
  if (!byte_stream_activate || !content_info || !out_activate) {
    return (HRESULT)0x80004003u;
  }
  return asf_create_sink_activate(NULL, content_info, out_activate);
}

__declspec(dllexport) HRESULT WINAPI
MFCreateASFStreamingMediaSinkActivateNoInit(
    void *byte_stream_activate, void *content_info, void **out_activate) {
  return MFCreateASFStreamingMediaSinkActivate(
      byte_stream_activate, content_info, out_activate);
}

__declspec(dllexport) HRESULT WINAPI
MFCreateASFProfileFromPresentationDescriptor(void *pd, void **out_profile) {
  if (!pd || !out_profile) {
    return (HRESULT)0x80004003u;
  }
  return MFCreateASFProfile(out_profile);
}

__declspec(dllexport) HRESULT WINAPI
MFCreatePresentationDescriptorFromASFProfile(void *profile, void **out_pd) {
  if (!profile || !out_pd) {
    return (HRESULT)0x80004003u;
  }
  return MFCreatePresentationDescriptor(0, NULL, out_pd);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}
