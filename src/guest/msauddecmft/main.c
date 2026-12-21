/*
 * Dual-entry AAC Media Foundation Transform (CLSID_CMSAACDecMFT) backed by host libavcodec.
 * On disk, Windows sees Microsoft's genuine signed MSAudDecMFT.dll; SEC_IMAGE executes this MFT
 * cleanly without Warbird DRM / SL_E_VALUE_NOT_FOUND.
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

MIME_DEFINE_GUID(CLSID_CMSAACDecMFT, 0x32D186A7, 0x218F, 0x4C75, 0x88, 0x76, 0xDD, 0x77, 0x27, 0x3A, 0x89, 0x99);
MIME_MF_FORMAT_GUID(MEDIASUBTYPE_RAW_AAC1_LOCAL, 0x00FF);
MIME_MF_FORMAT_GUID(MFAudioFormat_ADTS_LOCAL, 0x1600);
MIME_MF_FORMAT_GUID(MEDIASUBTYPE_MPEG_LOAS_LOCAL, 0x1602);

static BOOL is_aac_subtype(const GUID *sub)
{
    return IsEqualGUID(sub, &MFAudioFormat_AAC) || IsEqualGUID(sub, &MEDIASUBTYPE_RAW_AAC1_LOCAL) ||
           IsEqualGUID(sub, &MFAudioFormat_ADTS_LOCAL) || IsEqualGUID(sub, &MEDIASUBTYPE_MPEG_LOAS_LOCAL);
}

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

typedef struct AacMft {
    IMFTransform iface;
    LONG refs;
    CRITICAL_SECTION lock;
    HANDLE dev;
    ULONG codec;
    IMFAttributes *attrs;
    IMFMediaType *in_type;
    IMFMediaType *out_type;
    UINT32 sample_rate;
    UINT32 channels;
    UINT32 out_rate;
    UINT32 out_channels;
    BOOL out_float;
    BOOL has_pending;
    MimeCodecFrameInfo pending_info;
    BYTE *scratch;
    DWORD scratch_cap;
    BYTE *send_buf;
    DWORD send_cap;
} AacMft;

static inline AacMft *from_mft(IMFTransform *p) { return (AacMft *)p; }

static BOOL ensure_scratch(BYTE **buf, DWORD *cap, DWORD need)
{
    if (need <= *cap)
        return TRUE;
    DWORD ncap = *cap ? *cap : 65536u;
    while (ncap < need)
        ncap *= 2;
    BYTE *p = *buf ? HeapReAlloc(GetProcessHeap(), 0, *buf, ncap) : HeapAlloc(GetProcessHeap(), 0, ncap);
    if (!p)
        return FALSE;
    *buf = p;
    *cap = ncap;
    return TRUE;
}

static void close_codec(AacMft *m)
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
extern LONG WINAPI mime_aac_nt_create_file(
  HANDLE *handle, ULONG access, CODEC_OBJECT_ATTRIBUTES *oa,
  CODEC_IO_STATUS_BLOCK *iosb, LARGE_INTEGER *alloc, ULONG attrs,
  ULONG share, ULONG disp, ULONG opts, void *ea, ULONG ea_len);
__asm__(
  ".text\n"
  "mime_aac_nt_create_file:\n"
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
  st = mime_aac_nt_create_file(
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

static HRESULT open_codec(AacMft *m)
{
    close_codec(m);
    if (!m->in_type)
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    if (m->dev == INVALID_HANDLE_VALUE) {
        m->dev = open_codec_device();
        if (m->dev == INVALID_HANDLE_VALUE)
            return E_FAIL;
    }
    UINT32 ud_len = 0;
    m->in_type->lpVtbl->GetBlobSize(m->in_type, &MF_MT_USER_DATA, &ud_len);
    if (ud_len > 4096)
        ud_len = 0;
    BYTE ud[4096];
    UINT32 asc_len = 0;
    const BYTE *asc = nullptr;
    if (ud_len > 0) {
        UINT32 got_len = 0;
        if (SUCCEEDED(m->in_type->lpVtbl->GetBlob(m->in_type, &MF_MT_USER_DATA, ud, ud_len, &got_len))) {
            GUID sub = {};
            m->in_type->lpVtbl->GetGUID(m->in_type, &MF_MT_SUBTYPE, &sub);
            if (IsEqualGUID(&sub, &MEDIASUBTYPE_RAW_AAC1_LOCAL)) {
                asc = ud;
                asc_len = got_len;
            } else if (got_len > 12) {
                /* HEAACWAVEINFO starts with a 12-byte header before AudioSpecificConfig. */
                asc = ud + 12;
                asc_len = got_len - 12;
            }
        }
    }
    DWORD total = (DWORD)sizeof(MimeCodecConfig) + asc_len;
    BYTE *req = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
    if (!req)
        return E_OUTOFMEMORY;
    MimeCodecConfig *cfg = (MimeCodecConfig *)req;
    cfg->codec_id = MIME_CODEC_ID_AAC;
    cfg->sample_rate = m->sample_rate ? m->sample_rate : 48000;
    cfg->channels = m->channels ? m->channels : 2;
    cfg->out_float = m->out_float ? 1 : 0;
    cfg->extradata_len = asc_len;
    if (asc_len)
        memcpy(req + sizeof(*cfg), asc, asc_len);

    ULONG handle = 0;
    DWORD got = 0;
    BOOL ok = DeviceIoControl(m->dev, IOCTL_MIME_CODEC_OPEN, req, total, &handle, sizeof(handle), &got, nullptr);
    HeapFree(GetProcessHeap(), 0, req);
    if (!ok || !handle)
        return E_FAIL;
    m->codec = handle;
    return S_OK;
}

static HRESULT build_pcm_type(AacMft *m, BOOL is_float, IMFMediaType **out)
{
    IMFMediaType *mt = nullptr;
    HRESULT hr = MFCreateMediaType(&mt);
    if (FAILED(hr))
        return hr;
    UINT32 sr = m->sample_rate ? m->sample_rate : 48000;
    UINT32 ch = m->channels ? m->channels : 2;
    UINT32 bits = is_float ? 32 : 16;
    UINT32 align = ch * (bits / 8);
    mt->lpVtbl->SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    mt->lpVtbl->SetGUID(mt, &MF_MT_SUBTYPE, is_float ? &MFAudioFormat_Float : &MFAudioFormat_PCM);
    mt->lpVtbl->SetUINT32(mt, &MF_MT_AUDIO_NUM_CHANNELS, ch);
    mt->lpVtbl->SetUINT32(mt, &MF_MT_AUDIO_SAMPLES_PER_SECOND, sr);
    mt->lpVtbl->SetUINT32(mt, &MF_MT_AUDIO_BITS_PER_SAMPLE, bits);
    mt->lpVtbl->SetUINT32(mt, &MF_MT_AUDIO_BLOCK_ALIGNMENT, align);
    mt->lpVtbl->SetUINT32(mt, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, sr * align);
    mt->lpVtbl->SetUINT32(mt, &MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    *out = mt;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aac_qi(IMFTransform *iface, REFIID riid, void **out)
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

static ULONG STDMETHODCALLTYPE aac_addref(IMFTransform *iface)
{
    return (ULONG)InterlockedIncrement(&from_mft(iface)->refs);
}

static ULONG STDMETHODCALLTYPE aac_release(IMFTransform *iface)
{
    AacMft *m = from_mft(iface);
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

static HRESULT STDMETHODCALLTYPE aac_get_stream_limits(IMFTransform *iface, DWORD *in_min, DWORD *in_max,
                                                       DWORD *out_min, DWORD *out_max)
{
    if (!in_min || !in_max || !out_min || !out_max)
        return E_POINTER;
    *in_min = *in_max = *out_min = *out_max = 1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aac_get_stream_count(IMFTransform *iface, DWORD *in, DWORD *out)
{
    if (!in || !out)
        return E_POINTER;
    *in = *out = 1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aac_get_stream_ids(IMFTransform *iface, DWORD in_sz, DWORD *in, DWORD out_sz,
                                                    DWORD *out)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE aac_get_input_stream_info(IMFTransform *iface, DWORD id, MFT_INPUT_STREAM_INFO *info)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!info)
        return E_POINTER;
    memset(info, 0, sizeof(*info));
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aac_get_output_stream_info(IMFTransform *iface, DWORD id,
                                                            MFT_OUTPUT_STREAM_INFO *info)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!info)
        return E_POINTER;
    AacMft *m = from_mft(iface);
    EnterCriticalSection(&m->lock);
    UINT32 ch = m->channels ? m->channels : 2;
    info->dwFlags = MFT_OUTPUT_STREAM_PROVIDES_SAMPLES;
    info->cbSize = 2048 * ch * (m->out_float ? 4 : 2);
    info->cbAlignment = 16;
    LeaveCriticalSection(&m->lock);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aac_get_attributes(IMFTransform *iface, IMFAttributes **attrs)
{
    if (!attrs)
        return E_POINTER;
    AacMft *m = from_mft(iface);
    m->attrs->lpVtbl->AddRef(m->attrs);
    *attrs = m->attrs;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aac_get_input_stream_attrs(IMFTransform *iface, DWORD id, IMFAttributes **attrs)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE aac_get_output_stream_attrs(IMFTransform *iface, DWORD id, IMFAttributes **attrs)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!attrs)
        return E_POINTER;
    return MFCreateAttributes(attrs, 4);
}

static HRESULT STDMETHODCALLTYPE aac_delete_input_stream(IMFTransform *iface, DWORD id) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE aac_add_input_streams(IMFTransform *iface, DWORD count, DWORD *ids)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE aac_get_input_available_type(IMFTransform *iface, DWORD id, DWORD index,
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
    mt->lpVtbl->SetGUID(mt, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    mt->lpVtbl->SetGUID(mt, &MF_MT_SUBTYPE, &MFAudioFormat_AAC);
    *type = mt;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aac_get_output_available_type(IMFTransform *iface, DWORD id, DWORD index,
                                                               IMFMediaType **type)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!type)
        return E_POINTER;
    AacMft *m = from_mft(iface);
    EnterCriticalSection(&m->lock);
    if (!m->in_type) {
        LeaveCriticalSection(&m->lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    if (index > 1) {
        LeaveCriticalSection(&m->lock);
        return MF_E_NO_MORE_TYPES;
    }
    HRESULT hr = build_pcm_type(m, index == 0, type);
    LeaveCriticalSection(&m->lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE aac_set_input_type(IMFTransform *iface, DWORD id, IMFMediaType *type, DWORD flags)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    AacMft *m = from_mft(iface);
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
    if (FAILED(type->lpVtbl->GetGUID(type, &MF_MT_MAJOR_TYPE, &major)) || !IsEqualGUID(&major, &MFMediaType_Audio) ||
        FAILED(type->lpVtbl->GetGUID(type, &MF_MT_SUBTYPE, &sub)) || !is_aac_subtype(&sub)) {
        LeaveCriticalSection(&m->lock);
        return MF_E_INVALIDMEDIATYPE;
    }
    if (flags & MFT_SET_TYPE_TEST_ONLY) {
        LeaveCriticalSection(&m->lock);
        return S_OK;
    }
    UINT32 sr = 0, ch = 0;
    if (SUCCEEDED(type->lpVtbl->GetUINT32(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr)) && sr)
        m->sample_rate = sr;
    if (SUCCEEDED(type->lpVtbl->GetUINT32(type, &MF_MT_AUDIO_NUM_CHANNELS, &ch)) && ch)
        m->channels = ch;
    if (m->in_type)
        m->in_type->lpVtbl->Release(m->in_type);
    m->in_type = type;
    m->in_type->lpVtbl->AddRef(m->in_type);
    HRESULT hr = open_codec(m);
    LeaveCriticalSection(&m->lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE aac_set_output_type(IMFTransform *iface, DWORD id, IMFMediaType *type, DWORD flags)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    AacMft *m = from_mft(iface);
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
    if (FAILED(type->lpVtbl->GetGUID(type, &MF_MT_MAJOR_TYPE, &major)) || !IsEqualGUID(&major, &MFMediaType_Audio) ||
        FAILED(type->lpVtbl->GetGUID(type, &MF_MT_SUBTYPE, &sub)) ||
        (!IsEqualGUID(&sub, &MFAudioFormat_Float) && !IsEqualGUID(&sub, &MFAudioFormat_PCM))) {
        LeaveCriticalSection(&m->lock);
        return MF_E_INVALIDMEDIATYPE;
    }
    if (flags & MFT_SET_TYPE_TEST_ONLY) {
        LeaveCriticalSection(&m->lock);
        return S_OK;
    }
    BOOL want_float = IsEqualGUID(&sub, &MFAudioFormat_Float);
    BOOL need_reopen = (want_float != m->out_float) && m->codec != 0;
    m->out_float = want_float;
    if (m->out_type)
        m->out_type->lpVtbl->Release(m->out_type);
    m->out_type = type;
    m->out_type->lpVtbl->AddRef(m->out_type);
    m->out_rate = m->sample_rate;
    m->out_channels = m->channels;
    HRESULT hr = need_reopen ? open_codec(m) : S_OK;
    LeaveCriticalSection(&m->lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE aac_get_input_current_type(IMFTransform *iface, DWORD id, IMFMediaType **type)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!type)
        return E_POINTER;
    AacMft *m = from_mft(iface);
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

static HRESULT STDMETHODCALLTYPE aac_get_output_current_type(IMFTransform *iface, DWORD id, IMFMediaType **type)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!type)
        return E_POINTER;
    AacMft *m = from_mft(iface);
    EnterCriticalSection(&m->lock);
    if (!m->out_type) {
        LeaveCriticalSection(&m->lock);
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    }
    HRESULT hr = build_pcm_type(m, m->out_float, type);
    LeaveCriticalSection(&m->lock);
    return hr;
}

static HRESULT STDMETHODCALLTYPE aac_get_input_status(IMFTransform *iface, DWORD id, DWORD *flags)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!flags)
        return E_POINTER;
    *flags = MFT_INPUT_STATUS_ACCEPT_DATA;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE aac_get_output_status(IMFTransform *iface, DWORD *flags)
{
    if (!flags)
        return E_POINTER;
    *flags = 0;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE aac_set_output_bounds(IMFTransform *iface, LONGLONG lower, LONGLONG upper)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE aac_process_event(IMFTransform *iface, DWORD id, IMFMediaEvent *event)
{
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE aac_process_message(IMFTransform *iface, MFT_MESSAGE_TYPE msg, ULONG_PTR param)
{
    AacMft *m = from_mft(iface);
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

static HRESULT STDMETHODCALLTYPE aac_process_input(IMFTransform *iface, DWORD id, IMFSample *sample, DWORD flags)
{
    if (id != 0)
        return MF_E_INVALIDSTREAMNUMBER;
    if (!sample)
        return E_POINTER;
    AacMft *m = from_mft(iface);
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

static HRESULT write_pcm_sample(const BYTE *src, const MimeCodecFrameInfo *info, IMFSample **sample_inout)
{
    IMFSample *sample = *sample_inout;
    IMFMediaBuffer *buf = nullptr;
    BOOL own_sample = FALSE;
    HRESULT hr;
    if (!sample) {
        hr = MFCreateSample(&sample);
        if (FAILED(hr))
            return hr;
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
    BYTE *dst = nullptr;
    DWORD max_len = 0, cur_len = 0;
    hr = buf->lpVtbl->Lock(buf, &dst, &max_len, &cur_len);
    if (SUCCEEDED(hr)) {
        DWORD n = info->data_size <= max_len ? info->data_size : max_len;
        memcpy(dst, src, n);
        buf->lpVtbl->Unlock(buf);
        buf->lpVtbl->SetCurrentLength(buf, n);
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

static HRESULT STDMETHODCALLTYPE aac_process_output(IMFTransform *iface, DWORD flags, DWORD count,
                                                    MFT_OUTPUT_DATA_BUFFER *buffers, DWORD *status)
{
    if (!buffers || !status || count < 1)
        return E_INVALIDARG;
    *status = 0;
    buffers[0].dwStatus = 0;
    buffers[0].pEvents = nullptr;
    AacMft *m = from_mft(iface);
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
        if (!ensure_scratch(&m->scratch, &m->scratch_cap, 262144u)) {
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
        if (info.sample_rate && info.channels &&
            (info.sample_rate != m->out_rate || info.channels != m->out_channels)) {
            m->sample_rate = info.sample_rate;
            m->channels = info.channels;
            m->pending_info = info;
            m->has_pending = TRUE;
            buffers[0].dwStatus = MFT_OUTPUT_DATA_BUFFER_FORMAT_CHANGE;
            LeaveCriticalSection(&m->lock);
            return MF_E_TRANSFORM_STREAM_CHANGE;
        }
    }

    HRESULT hr = write_pcm_sample(frame_ptr, &info, &buffers[0].pSample);
    LeaveCriticalSection(&m->lock);
    return hr;
}

static const IMFTransformVtbl g_aac_vtbl = {
    aac_qi,
    aac_addref,
    aac_release,
    aac_get_stream_limits,
    aac_get_stream_count,
    aac_get_stream_ids,
    aac_get_input_stream_info,
    aac_get_output_stream_info,
    aac_get_attributes,
    aac_get_input_stream_attrs,
    aac_get_output_stream_attrs,
    aac_delete_input_stream,
    aac_add_input_streams,
    aac_get_input_available_type,
    aac_get_output_available_type,
    aac_set_input_type,
    aac_set_output_type,
    aac_get_input_current_type,
    aac_get_output_current_type,
    aac_get_input_status,
    aac_get_output_status,
    aac_set_output_bounds,
    aac_process_event,
    aac_process_message,
    aac_process_input,
    aac_process_output,
};

static HRESULT create_aac_mft(REFIID riid, void **out)
{
    AacMft *m = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*m));
    if (!m)
        return E_OUTOFMEMORY;
    m->iface.lpVtbl = &g_aac_vtbl;
    m->refs = 1;
    m->dev = INVALID_HANDLE_VALUE;
    m->out_float = TRUE;
    m->sample_rate = 48000;
    m->channels = 2;
    InitializeCriticalSection(&m->lock);
    HRESULT hr = MFCreateAttributes(&m->attrs, 4);
    if (FAILED(hr)) {
        DeleteCriticalSection(&m->lock);
        HeapFree(GetProcessHeap(), 0, m);
        return hr;
    }
    hr = aac_qi(&m->iface, riid, out);
    aac_release(&m->iface);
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
    return create_aac_mft(riid, out);
}
static HRESULT STDMETHODCALLTYPE cf_lock(IClassFactory *iface, BOOL lock) { return S_OK; }

static const IClassFactoryVtbl g_cf_vtbl = {cf_qi, cf_addref, cf_release, cf_create, cf_lock};
static IClassFactory g_cf = {&g_cf_vtbl};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualCLSID(clsid, &CLSID_CMSAACDecMFT))
        return cf_qi(&g_cf, riid, out);
    *out = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }
