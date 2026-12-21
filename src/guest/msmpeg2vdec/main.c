/*
 * Dual-entry H.264 Media Foundation Transform (CLSID_CMSH264DecoderMFT) backed by host libavcodec.
 * On disk, Windows sees Microsoft's genuine signed msmpeg2vdec.dll; SEC_IMAGE executes this MFT
 * cleanly without Warbird DRM.
 */
#include <mime/abi.h>
#include <mime/win32/evr.h>
#include <mime/win32/mfapi.h>
#include <mime/win32/mfobjects.h>

#define IOCTL_MIME_CODEC_OPEN  0x00222100u
#define IOCTL_MIME_CODEC_CLOSE 0x00222104u
#define IOCTL_MIME_CODEC_FLUSH 0x00222108u
#define IOCTL_MIME_CODEC_DRAIN 0x0022210Cu
#define IOCTL_MIME_CODEC_SEND  0x00222110u
#define IOCTL_MIME_CODEC_RECV  0x00222114u
#define IOCTL_MIME_CODEC_READ  0x00222118u

#define MF_E_TRANSFORM_TYPE_NOT_SET     ((HRESULT)0xC00D6D60L)
#define MF_E_TRANSFORM_STREAM_CHANGE    ((HRESULT)0xC00D6D61L)
#define MF_E_TRANSFORM_NEED_MORE_INPUT  ((HRESULT)0xC00D6D72L)
#define MF_E_NOTACCEPTING               ((HRESULT)0xC00D36B5L)
#define MF_E_NO_MORE_TYPES              ((HRESULT)0xC00D36B9L)
#define MF_E_INVALIDMEDIATYPE           ((HRESULT)0xC00D36B4L)
#define MF_E_INVALIDSTREAMNUMBER        ((HRESULT)0xC00D36B3L)
#define MFT_OUTPUT_STREAM_PROVIDES_SAMPLES 0x00000100u
#define MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE 0x00000100u

MIME_DEFINE_GUID(CLSID_CMSH264DecoderMFT, 0x62CE7E72, 0x4C71, 0x4D20, 0xB1, 0x5D, 0x45, 0x28, 0x31, 0xA8, 0x7D, 0x9D);
MIME_DEFINE_GUID(MF_MT_MINIMUM_DISPLAY_APERTURE_LOCAL, 0xD7388766, 0x18FE, 0x48C6, 0xA1, 0x77, 0xEE, 0x89, 0x48, 0x67,
                 0xC8, 0xC4);
MIME_DEFINE_GUID(MF_SA_D3D_AWARE_LOCAL, 0xEAA35C29, 0x775E, 0x488E, 0x9B, 0x61, 0xB3, 0x28, 0x3E, 0x49, 0x58, 0x3B);

typedef struct MIME_CODEC_SEND_IN {
    ULONG Handle;
    ULONG Reserved;
    LONGLONG Pts;
    LONGLONG Duration;
} MIME_CODEC_SEND_IN;

typedef struct MIME_CODEC_RECV_OUT {
    ULONG Status;
    ULONG Reserved;
    MimeCodecFrameInfo Info;
} MIME_CODEC_RECV_OUT;

typedef struct H264Mft {
    IMFTransform iface;
    LONG refs;
    CRITICAL_SECTION lock;
    HANDLE dev;
    ULONG codec;
    IMFAttributes *attrs;
    IMFMediaType *in_type;
    IMFMediaType *out_type;
    UINT32 width;
    UINT32 height;
    UINT32 out_width;
    UINT32 out_height;
    UINT64 frame_rate;
    BOOL has_pending;
    MimeCodecFrameInfo pending_info;
    BYTE *scratch;
    DWORD scratch_cap;
    BYTE *send_buf;
    DWORD send_cap;
} H264Mft;

static inline H264Mft *from_mft(IMFTransform *p) { return (H264Mft *)p; }

static BOOL ensure_scratch(BYTE **buf, DWORD *cap, DWORD need)
{
    if (need <= *cap)
        return TRUE;
    DWORD ncap = *cap ? *cap : 262144u;
    while (ncap < need)
        ncap *= 2;
    BYTE *p = *buf ? HeapReAlloc(GetProcessHeap(), 0, *buf, ncap) : HeapAlloc(GetProcessHeap(), 0, ncap);
    if (!p)
        return FALSE;
    *buf = p;
    *cap = ncap;
    return TRUE;
}

static void close_codec(H264Mft *m)
{
    if (m->codec && m->dev != INVALID_HANDLE_VALUE) {
        DWORD got = 0;
        DeviceIoControl(m->dev, IOCTL_MIME_CODEC_CLOSE, &m->codec, sizeof(m->codec), nullptr, 0, &got, nullptr);
    }
    m->codec = 0;
    m->has_pending = FALSE;
}

typedef struct CODEC_UNICODE_STRING {
  USHORT Length;
  USHORT MaximumLength;
  PWSTR Buffer;
} CODEC_UNICODE_STRING;

typedef struct CODEC_OBJECT_ATTRIBUTES {
  ULONG Length;
  HANDLE RootDirectory;
  CODEC_UNICODE_STRING *ObjectName;
  ULONG Attributes;
  PVOID SecurityDescriptor;
  PVOID SecurityQualityOfService;
} CODEC_OBJECT_ATTRIBUTES;

typedef struct CODEC_IO_STATUS_BLOCK {
  union {
    LONG Status;
    PVOID Pointer;
  };
  ULONG_PTR Information;
} CODEC_IO_STATUS_BLOCK;

#ifdef __x86_64__
extern LONG WINAPI mime_h264_nt_create_file(
  HANDLE *handle, ULONG access, CODEC_OBJECT_ATTRIBUTES *oa,
  CODEC_IO_STATUS_BLOCK *iosb, LARGE_INTEGER *alloc, ULONG attrs,
  ULONG share, ULONG disp, ULONG opts, void *ea, ULONG ea_len);
__asm__(
  ".text\n"
  "mime_h264_nt_create_file:\n"
  "  movq %rcx, %r10\n"
  "  movl $0x55, %eax\n"
  "  syscall\n"
  "  ret\n"
);
#endif

static HANDLE open_codec_device(void)
{
  static WCHAR path[] = L"\\Device\\Null";
  CODEC_UNICODE_STRING name = {
    (USHORT)(sizeof(path) - sizeof(WCHAR)),
    (USHORT)sizeof(path),
    path,
  };
  CODEC_OBJECT_ATTRIBUTES oa = {
    (ULONG)sizeof(oa), nullptr, &name, 0x40u, nullptr, nullptr,
  };
  struct {
    ULONG NextEntryOffset;
    UCHAR Flags;
    UCHAR EaNameLength;
    USHORT EaValueLength;
    CHAR EaName[8];
  } ea = {0, 0, 7, 0, "MFCodec"};
  CODEC_IO_STATUS_BLOCK iosb = {};
  HANDLE h = nullptr;
  LONG st = -1;
#ifdef __x86_64__
  st = mime_h264_nt_create_file(
    &h, GENERIC_READ | GENERIC_WRITE | 0x00100000u, &oa, &iosb, nullptr, 0,
    FILE_SHARE_READ | FILE_SHARE_WRITE, 1u, 0x20u, &ea, (ULONG)sizeof(ea));
#else
  typedef LONG(WINAPI *NT_CREATE_FILE_FN)(
    HANDLE *, ULONG, CODEC_OBJECT_ATTRIBUTES *, CODEC_IO_STATUS_BLOCK *,
    LARGE_INTEGER *, ULONG, ULONG, ULONG, ULONG, void *, ULONG);
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  NT_CREATE_FILE_FN fn = ntdll
    ? (NT_CREATE_FILE_FN)GetProcAddress(ntdll, "NtCreateFile")
    : nullptr;
  if (fn) {
    st = fn(&h, GENERIC_READ | GENERIC_WRITE | 0x00100000u, &oa, &iosb,
            nullptr, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, 1u, 0x20u, &ea,
            (ULONG)sizeof(ea));
  }
#endif
  return st >= 0 && h ? h : INVALID_HANDLE_VALUE;
}

static HRESULT open_codec(H264Mft *m, IMFMediaType *type)
{
    close_codec(m);
    if (m->dev == INVALID_HANDLE_VALUE) {
        m->dev = open_codec_device();
        if (m->dev == INVALID_HANDLE_VALUE)
            return E_FAIL;
    }
    UINT32 extra_len = 0;
    if (type)
        type->lpVtbl->GetBlobSize(type, &MF_MT_MPEG_SEQUENCE_HEADER, &extra_len);
    if (extra_len > 32768)
        extra_len = 0;
    DWORD total = (DWORD)sizeof(MimeCodecConfig) + extra_len;
    BYTE *req = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
    if (!req)
        return E_OUTOFMEMORY;
    MimeCodecConfig *cfg = (MimeCodecConfig *)req;
    cfg->codec_id = MIME_CODEC_ID_H264;
    cfg->width = m->width;
    cfg->height = m->height;
    cfg->extradata_len = extra_len;
    if (extra_len > 0) {
        UINT32 got_len = 0;
        if (FAILED(type->lpVtbl->GetBlob(type, &MF_MT_MPEG_SEQUENCE_HEADER, req + sizeof(*cfg), extra_len, &got_len)))
            cfg->extradata_len = 0;
        else
            cfg->extradata_len = got_len;
    }
    ULONG handle = 0;
    DWORD got = 0;
    BOOL ok = DeviceIoControl(m->dev, IOCTL_MIME_CODEC_OPEN, req, (DWORD)sizeof(*cfg) + cfg->extradata_len, &handle,
                              sizeof(handle), &got, nullptr);
    HeapFree(GetProcessHeap(), 0, req);
    if (!ok || !handle)
        return E_FAIL;
    m->codec = handle;
    return S_OK;
}

static HRESULT build_nv12_type(H264Mft *m, IMFMediaType **out)
{
    IMFMediaType *mt = nullptr;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr))
        return hr;
    UINT32 w = m->width ? m->width : 1920;
    UINT32 h = m->height ? m->height : 1080;
    mt->lpVtbl->SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    mt->lpVtbl->SetGUID(mt, &MF_MT_SUBTYPE, &MFVideoFormat_NV12);
    mt->lpVtbl->SetUINT64(mt, &MF_MT_FRAME_SIZE, ((UINT64)w << 32) | h);
    mt->lpVtbl->SetUINT32(mt, &MF_MT_DEFAULT_STRIDE, w);
    mt->lpVtbl->SetUINT32(mt, &MF_MT_SAMPLE_SIZE, w * h + w * ((h + 1) / 2));
    mt->lpVtbl->SetUINT32(mt, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    mt->lpVtbl->SetUINT32(mt, &MF_MT_FIXED_SIZE_SAMPLES, TRUE);
    mt->lpVtbl->SetUINT32(mt, &MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    mt->lpVtbl->SetUINT64(mt, &MF_MT_PIXEL_ASPECT_RATIO, (1ULL << 32) | 1ULL);
    mt->lpVtbl->SetUINT64(mt, &MF_MT_FRAME_RATE, m->frame_rate ? m->frame_rate : ((30ULL << 32) | 1ULL));
    struct {
        INT16 ox_f, ox_v, oy_f, oy_v;
        INT32 cx, cy;
    } area = {0, 0, 0, 0, (INT32)w, (INT32)h};
    mt->lpVtbl->SetBlob(mt, &MF_MT_MINIMUM_DISPLAY_APERTURE_LOCAL, (const UINT8 *)&area, sizeof(area));
    *out = mt;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_qi(IMFTransform *iface, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IMFTransform)) {
        *out = iface;
        iface->lpVtbl->AddRef(iface);
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE h264_addref(IMFTransform *iface)
{
    return (ULONG)InterlockedIncrement(&from_mft(iface)->refs);
}

static ULONG STDMETHODCALLTYPE h264_release(IMFTransform *iface)
{
    H264Mft *m = from_mft(iface);
    ULONG r = (ULONG)InterlockedDecrement(&m->refs);
    if (r == 0) {
        close_codec(m);
        if (m->dev != INVALID_HANDLE_VALUE)
            CloseHandle(m->dev);
        if (m->attrs)
            m->attrs->lpVtbl->Release(m->attrs);
        if (m->in_type)
            m->in_type->lpVtbl->Release(m->in_type);
        if (m->out_type)
            m->out_type->lpVtbl->Release(m->out_type);
        if (m->scratch)
            HeapFree(GetProcessHeap(), 0, m->scratch);
        if (m->send_buf)
            HeapFree(GetProcessHeap(), 0, m->send_buf);
        DeleteCriticalSection(&m->lock);
        HeapFree(GetProcessHeap(), 0, m);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE h264_get_stream_limits(IMFTransform *iface, DWORD *in_min, DWORD *in_max,
                                                        DWORD *out_min, DWORD *out_max)
{
    if (!in_min || !in_max || !out_min || !out_max)
        return E_POINTER;
    *in_min = *in_max = *out_min = *out_max = 1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_get_stream_count(IMFTransform *iface, DWORD *in, DWORD *out)
{
    if (!in || !out)
        return E_POINTER;
    *in = *out = 1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_get_stream_ids(IMFTransform *iface, DWORD in_sz, DWORD *in, DWORD out_sz,
                                                     DWORD *out)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE h264_get_input_stream_info(IMFTransform *iface, DWORD id, MFT_INPUT_STREAM_INFO *info)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!info)
        return E_POINTER;
    memset(info, 0, sizeof(*info));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_get_output_stream_info(IMFTransform *iface, DWORD id,
                                                             MFT_OUTPUT_STREAM_INFO *info)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!info)
        return E_POINTER;
    H264Mft *m = from_mft(iface);
    EnterCriticalSection(&m->lock);
    UINT32 w = m->width ? m->width : 1920;
    UINT32 h = m->height ? m->height : 1080;
    info->dwFlags = MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
    info->cbSize = w * h + w * ((h + 1) / 2);
    info->cbAlignment = 16;
    LeaveCriticalSection(&m->lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_get_attributes(IMFTransform *iface, IMFAttributes **attrs)
{
    if (!attrs)
        return E_POINTER;
    H264Mft *m = from_mft(iface);
    m->attrs->lpVtbl->AddRef(m->attrs);
    *attrs = m->attrs;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_get_input_stream_attrs(IMFTransform *iface, DWORD id, IMFAttributes **attrs)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE h264_get_output_stream_attrs(IMFTransform *iface, DWORD id, IMFAttributes **attrs)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!attrs)
        return E_POINTER;
    return MFCreateAttributes(attrs, 4);
}

static HRESULT STDMETHODCALLTYPE h264_delete_input_stream(IMFTransform *iface, DWORD id) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE h264_add_input_streams(IMFTransform *iface, DWORD count, DWORD *ids)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE h264_get_input_available_type(IMFTransform *iface, DWORD id, DWORD index,
                                                               IMFMediaType **type)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!type)
        return E_POINTER;
    if (index > 0)
        return MF_E_NO_MORE_TYPES;
    IMFMediaType *mt = nullptr;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr))
        return hr;
    mt->lpVtbl->SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    mt->lpVtbl->SetGUID(mt, &MF_MT_SUBTYPE, &MFVideoFormat_H264);
    *type = mt;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_get_output_available_type(IMFTransform *iface, DWORD id, DWORD index,
                                                                IMFMediaType **type)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!type)
        return E_POINTER;
    H264Mft *m = from_mft(iface);
    EnterCriticalSection(&m->lock);
    if (!m->in_type) {
        LeaveCriticalSection(&m->lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    if (index > 0) {
        LeaveCriticalSection(&m->lock);
        return MF_E_NO_MORE_TYPES;
    }
    HRESULT hr = build_nv12_type(m, type);
    LeaveCriticalSection(&m->lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE h264_set_input_type(IMFTransform *iface, DWORD id, IMFMediaType *type, DWORD flags)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    H264Mft *m = from_mft(iface);
    EnterCriticalSection(&m->lock);
    if (!type) {
        if (!(flags & MFT_SET_TYPE_TEST_ONLY)) {
            if (m->in_type) {
                m->in_type->lpVtbl->Release(m->in_type);
                m->in_type = nullptr;
            }
            close_codec(m);
        }
        LeaveCriticalSection(&m->lock);
        return S_OK;
    }
    GUID major = {}, sub = {};
    if (FAILED(type->lpVtbl->GetGUID(type, &MF_MT_MAJOR_TYPE, &major)) || !IsEqualGUID(&major, &MFMediaType_Video) ||
        FAILED(type->lpVtbl->GetGUID(type, &MF_MT_SUBTYPE, &sub)) || !IsEqualGUID(&sub, &MFVideoFormat_H264)) {
        LeaveCriticalSection(&m->lock);
        return MF_E_INVALIDMEDIATYPE;
    }
    if (flags & MFT_SET_TYPE_TEST_ONLY) {
        LeaveCriticalSection(&m->lock);
        return S_OK;
    }
    UINT64 fs = 0;
    if (SUCCEEDED(type->lpVtbl->GetUINT64(type, &MF_MT_FRAME_SIZE, &fs))) {
        m->width = (UINT32)(fs >> 32);
        m->height = (UINT32)(fs & 0xFFFFFFFFu);
    }
    UINT64 fr = 0;
    if (SUCCEEDED(type->lpVtbl->GetUINT64(type, &MF_MT_FRAME_RATE, &fr)))
        m->frame_rate = fr;
    if (m->in_type)
        m->in_type->lpVtbl->Release(m->in_type);
    m->in_type = type;
    m->in_type->lpVtbl->AddRef(m->in_type);
    HRESULT hr = open_codec(m, type);
    LeaveCriticalSection(&m->lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE h264_set_output_type(IMFTransform *iface, DWORD id, IMFMediaType *type, DWORD flags)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    H264Mft *m = from_mft(iface);
    EnterCriticalSection(&m->lock);
    if (!type) {
        if (!(flags & MFT_SET_TYPE_TEST_ONLY) && m->out_type) {
            m->out_type->lpVtbl->Release(m->out_type);
            m->out_type = nullptr;
        }
        LeaveCriticalSection(&m->lock);
        return S_OK;
    }
    GUID major = {}, sub = {};
    if (FAILED(type->lpVtbl->GetGUID(type, &MF_MT_MAJOR_TYPE, &major)) || !IsEqualGUID(&major, &MFMediaType_Video) ||
        FAILED(type->lpVtbl->GetGUID(type, &MF_MT_SUBTYPE, &sub)) || !IsEqualGUID(&sub, &MFVideoFormat_NV12)) {
        LeaveCriticalSection(&m->lock);
        return MF_E_INVALIDMEDIATYPE;
    }
    if (flags & MFT_SET_TYPE_TEST_ONLY) {
        LeaveCriticalSection(&m->lock);
        return S_OK;
    }
    if (m->out_type)
        m->out_type->lpVtbl->Release(m->out_type);
    m->out_type = type;
    m->out_type->lpVtbl->AddRef(m->out_type);
    m->out_width = m->width;
    m->out_height = m->height;
    LeaveCriticalSection(&m->lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_get_input_current_type(IMFTransform *iface, DWORD id, IMFMediaType **type)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!type)
        return E_POINTER;
    H264Mft *m = from_mft(iface);
    EnterCriticalSection(&m->lock);
    if (!m->in_type) {
        LeaveCriticalSection(&m->lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    m->in_type->lpVtbl->AddRef(m->in_type);
    *type = m->in_type;
    LeaveCriticalSection(&m->lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_get_output_current_type(IMFTransform *iface, DWORD id, IMFMediaType **type)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!type)
        return E_POINTER;
    H264Mft *m = from_mft(iface);
    EnterCriticalSection(&m->lock);
    if (!m->out_type) {
        LeaveCriticalSection(&m->lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    HRESULT hr = build_nv12_type(m, type);
    LeaveCriticalSection(&m->lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE h264_get_input_status(IMFTransform *iface, DWORD id, DWORD *flags)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!flags)
        return E_POINTER;
    *flags = MFT_INPUT_STATUS_ACCEPT_DATA;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_get_output_status(IMFTransform *iface, DWORD *flags)
{
    if (!flags)
        return E_POINTER;
    *flags = 0;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE h264_set_output_bounds(IMFTransform *iface, LONGLONG lower, LONGLONG upper)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE h264_process_event(IMFTransform *iface, DWORD id, IMFMediaEvent *event)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE h264_process_message(IMFTransform *iface, MFT_MESSAGE_TYPE msg, ULONG_PTR param)
{
    H264Mft *m = from_mft(iface);
    if (msg == MFT_MESSAGE_SET_D3D_MANAGER)
        return E_NOTIMPL;
    EnterCriticalSection(&m->lock);
    DWORD got = 0;
    if (msg == MFT_MESSAGE_COMMAND_FLUSH && m->codec) {
        DeviceIoControl(m->dev, IOCTL_MIME_CODEC_FLUSH, &m->codec, sizeof(m->codec), nullptr, 0, &got, nullptr);
        m->has_pending = FALSE;
    } else if (msg == MFT_MESSAGE_COMMAND_DRAIN && m->codec) {
        DeviceIoControl(m->dev, IOCTL_MIME_CODEC_DRAIN, &m->codec, sizeof(m->codec), nullptr, 0, &got, nullptr);
    }
    LeaveCriticalSection(&m->lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_process_input(IMFTransform *iface, DWORD id, IMFSample *sample, DWORD flags)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!sample)
        return E_POINTER;
    H264Mft *m = from_mft(iface);
    EnterCriticalSection(&m->lock);
    if (!m->codec) {
        LeaveCriticalSection(&m->lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    IMFMediaBuffer *buf = nullptr;
    HRESULT hr = sample->lpVtbl->ConvertToContiguousBuffer(sample, &buf);
    if (FAILED(hr)) {
        LeaveCriticalSection(&m->lock);
        return hr;
    }
    BYTE *data = nullptr;
    DWORD max_len = 0, cur_len = 0;
    hr = buf->lpVtbl->Lock(buf, &data, &max_len, &cur_len);
    if (FAILED(hr)) {
        buf->lpVtbl->Release(buf);
        LeaveCriticalSection(&m->lock);
        return hr;
    }
    LONGLONG pts = 0, dur = 0;
    sample->lpVtbl->GetSampleTime(sample, &pts);
    sample->lpVtbl->GetSampleDuration(sample, &dur);
    DWORD req_len = (DWORD)sizeof(MIME_CODEC_SEND_IN) + cur_len;
    if (!ensure_scratch(&m->send_buf, &m->send_cap, req_len)) {
        buf->lpVtbl->Unlock(buf);
        buf->lpVtbl->Release(buf);
        LeaveCriticalSection(&m->lock);
        return E_OUTOFMEMORY;
    }
    MIME_CODEC_SEND_IN hdr = {m->codec, 0, pts, dur};
    memcpy(m->send_buf, &hdr, sizeof(hdr));
    if (cur_len)
        memcpy(m->send_buf + sizeof(hdr), data, cur_len);
    buf->lpVtbl->Unlock(buf);
    buf->lpVtbl->Release(buf);

    ULONG res = 0;
    DWORD got = 0;
    BOOL ok = DeviceIoControl(m->dev, IOCTL_MIME_CODEC_SEND, m->send_buf, req_len, &res, sizeof(res), &got, nullptr);
    LeaveCriticalSection(&m->lock);
    if (!ok)
        return E_FAIL;
    return res == 1 ? MF_E_NOTACCEPTING : S_OK;
}

static HRESULT write_nv12_sample(const BYTE *src, const MimeCodecFrameInfo *info, IMFSample **sample_inout)
{
    IMFSample *sample = *sample_inout;
    IMFMediaBuffer *buf = nullptr;
    BOOL own_sample = FALSE;
    HRESULT hr;
    if (!sample) {
        hr = MFCreateSample(&sample);
        if (FAILED(hr))
            return hr;
        hr = MFCreate2DMediaBuffer(info->width, info->height, 0x3231564Eu, FALSE, &buf);
        if (FAILED(hr))
            hr = MFCreateMemoryBuffer(info->data_size, &buf);
        if (FAILED(hr)) {
            sample->lpVtbl->Release(sample);
            return hr;
        }
        sample->lpVtbl->AddBuffer(sample, buf);
        own_sample = TRUE;
    } else {
        hr = sample->lpVtbl->GetBufferByIndex(sample, 0, &buf);
        if (FAILED(hr))
            return hr;
    }

    IMF2DBuffer *b2d = nullptr;
    if (SUCCEEDED(buf->lpVtbl->QueryInterface(buf, &IID_IMF2DBuffer, (void **)&b2d))) {
        BYTE *dst = nullptr;
        LONG pitch = 0;
        hr = b2d->lpVtbl->Lock2D(b2d, &dst, &pitch);
        if (SUCCEEDED(hr)) {
            UINT32 w = info->width, h = info->height, uvh = (h + 1) / 2;
            const BYTE *sy = src;
            const BYTE *suv = src + (size_t)w * h;
            for (UINT32 y = 0; y < h; y++)
                memcpy(dst + (size_t)y * (size_t)pitch, sy + (size_t)y * w, w);
            BYTE *duv = dst + (size_t)h * (size_t)pitch;
            for (UINT32 y = 0; y < uvh; y++)
                memcpy(duv + (size_t)y * (size_t)pitch, suv + (size_t)y * w, w);
            b2d->lpVtbl->Unlock2D(b2d);
            buf->lpVtbl->SetCurrentLength(buf, (DWORD)((size_t)(h + uvh) * (size_t)pitch));
        }
        b2d->lpVtbl->Release(b2d);
    } else {
        BYTE *dst = nullptr;
        DWORD max_len = 0, cur_len = 0;
        hr = buf->lpVtbl->Lock(buf, &dst, &max_len, &cur_len);
        if (SUCCEEDED(hr)) {
            DWORD n = info->data_size <= max_len ? info->data_size : max_len;
            memcpy(dst, src, n);
            buf->lpVtbl->Unlock(buf);
            buf->lpVtbl->SetCurrentLength(buf, n);
        }
    }
    buf->lpVtbl->Release(buf);
    if (FAILED(hr)) {
        if (own_sample)
            sample->lpVtbl->Release(sample);
        return hr;
    }
    sample->lpVtbl->SetSampleTime(sample, info->pts);
    if (info->duration > 0)
        sample->lpVtbl->SetSampleDuration(sample, info->duration);
    *sample_inout = sample;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE h264_process_output(IMFTransform *iface, DWORD flags, DWORD count,
                                                     MFT_OUTPUT_DATA_BUFFER *buffers, DWORD *status)
{
    if (!buffers || !status || count < 1)
        return E_INVALIDARG;
    *status = 0;
    buffers[0].dwStatus = 0;
    buffers[0].pEvents = nullptr;
    H264Mft *m = from_mft(iface);
    EnterCriticalSection(&m->lock);
    if (!m->codec) {
        LeaveCriticalSection(&m->lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }

    MimeCodecFrameInfo info;
    const BYTE *frame_ptr = nullptr;

    if (m->has_pending) {
        info = m->pending_info;
        m->has_pending = FALSE;
        if (!ensure_scratch(&m->scratch, &m->scratch_cap, info.data_size)) {
            LeaveCriticalSection(&m->lock);
            return E_OUTOFMEMORY;
        }
        DWORD got = 0;
        if (!DeviceIoControl(m->dev, IOCTL_MIME_CODEC_READ, &m->codec, sizeof(m->codec), m->scratch, info.data_size,
                             &got, nullptr) ||
            got < info.data_size) {
            LeaveCriticalSection(&m->lock);
            return E_FAIL;
        }
        frame_ptr = m->scratch;
    } else {
        DWORD est_w = m->width ? m->width : 1920;
        DWORD est_h = m->height ? m->height : 1080;
        DWORD est = (DWORD)sizeof(MIME_CODEC_RECV_OUT) + est_w * est_h * 3 / 2 + 65536;
        if (est < 4 * 1024 * 1024)
            est = 4 * 1024 * 1024;
        if (!ensure_scratch(&m->scratch, &m->scratch_cap, est)) {
            LeaveCriticalSection(&m->lock);
            return E_OUTOFMEMORY;
        }
        DWORD got = 0;
        if (!DeviceIoControl(m->dev, IOCTL_MIME_CODEC_RECV, &m->codec, sizeof(m->codec), m->scratch, m->scratch_cap,
                             &got, nullptr) ||
            got < sizeof(MIME_CODEC_RECV_OUT)) {
            LeaveCriticalSection(&m->lock);
            return E_FAIL;
        }
        MIME_CODEC_RECV_OUT *ro = (MIME_CODEC_RECV_OUT *)m->scratch;
        if (ro->Status == 1 || ro->Status == 2) {
            LeaveCriticalSection(&m->lock);
            return MF_E_TRANSFORM_NEED_MORE_INPUT;
        }
        info = ro->Info;
        if (ro->Status == 3) {
            if (!ensure_scratch(&m->scratch, &m->scratch_cap, info.data_size)) {
                LeaveCriticalSection(&m->lock);
                return E_OUTOFMEMORY;
            }
            if (!DeviceIoControl(m->dev, IOCTL_MIME_CODEC_READ, &m->codec, sizeof(m->codec), m->scratch, info.data_size,
                                 &got, nullptr) ||
                got < info.data_size) {
                LeaveCriticalSection(&m->lock);
                return E_FAIL;
            }
            frame_ptr = m->scratch;
        } else {
            frame_ptr = m->scratch + sizeof(MIME_CODEC_RECV_OUT);
        }
        if (info.width && info.height && (info.width != m->out_width || info.height != m->out_height)) {
            m->width = info.width;
            m->height = info.height;
            m->pending_info = info;
            m->has_pending = TRUE;
            buffers[0].dwStatus = MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE;
            LeaveCriticalSection(&m->lock);
            return MF_E_TRANSFORM_STREAM_CHANGE;
        }
    }

    HRESULT hr = write_nv12_sample(frame_ptr, &info, &buffers[0].pSample);
    LeaveCriticalSection(&m->lock);
    return hr;
}

static const IMFTransformVtbl g_h264_vtbl = {
    h264_qi,
    h264_addref,
    h264_release,
    h264_get_stream_limits,
    h264_get_stream_count,
    h264_get_stream_ids,
    h264_get_input_stream_info,
    h264_get_output_stream_info,
    h264_get_attributes,
    h264_get_input_stream_attrs,
    h264_get_output_stream_attrs,
    h264_delete_input_stream,
    h264_add_input_streams,
    h264_get_input_available_type,
    h264_get_output_available_type,
    h264_set_input_type,
    h264_set_output_type,
    h264_get_input_current_type,
    h264_get_output_current_type,
    h264_get_input_status,
    h264_get_output_status,
    h264_set_output_bounds,
    h264_process_event,
    h264_process_message,
    h264_process_input,
    h264_process_output,
};

static HRESULT create_h264_mft(REFIID riid, void **out)
{
    H264Mft *m = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*m));
    if (!m)
        return E_OUTOFMEMORY;
    m->iface.lpVtbl = &g_h264_vtbl;
    m->refs = 1;
    m->dev = INVALID_HANDLE_VALUE;
    InitializeCriticalSection(&m->lock);
    HRESULT hr = MFCreateAttributes(&m->attrs, 4);
    if (FAILED(hr)) {
        DeleteCriticalSection(&m->lock);
        HeapFree(GetProcessHeap(), 0, m);
        return hr;
    }
    m->attrs->lpVtbl->SetUINT32(m->attrs, &MF_SA_D3D11_AWARE, 0);
    m->attrs->lpVtbl->SetUINT32(m->attrs, &MF_SA_D3D_AWARE_LOCAL, 0);
    hr = h264_qi(&m->iface, riid, out);
    h264_release(&m->iface);
    return hr;
}

static HRESULT STDMETHODCALLTYPE cf_qi(IClassFactory *iface, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory)) {
        *out = iface;
        return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE cf_addref(IClassFactory *iface) { return 2; }
static ULONG STDMETHODCALLTYPE cf_release(IClassFactory *iface) { return 1; }
static HRESULT STDMETHODCALLTYPE cf_create(IClassFactory *iface, IUnknown *outer, REFIID riid, void **out)
{
    if (outer)
        return CLASS_E_NOAGGREGATION;
    return create_h264_mft(riid, out);
}
static HRESULT STDMETHODCALLTYPE cf_lock(IClassFactory *iface, BOOL lock) { return S_OK; }

static const IClassFactoryVtbl g_cf_vtbl = {cf_qi, cf_addref, cf_release, cf_create, cf_lock};
static IClassFactory g_cf = {&g_cf_vtbl};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualCLSID(clsid, &CLSID_CMSH264DecoderMFT))
        return cf_qi(&g_cf, riid, out);
    *out = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }
