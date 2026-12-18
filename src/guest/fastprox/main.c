#include <mime/win32/winbase.h>
#include <mime/win32/winnls.h>
#include <rtl.h>

#ifdef __i386__
#define FP_THISCALL __attribute__((thiscall))
#else
#define FP_THISCALL WINAPI
#endif

typedef struct FP_CSTR {
  BYTE Flags;
  BYTE Data[1];
} FP_CSTR;

typedef struct FP_ISTR {
  FP_CSTR *Str;
} FP_ISTR;

typedef struct FP_WSTR {
  PWSTR Str;
} FP_WSTR;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
  (void)instance;
  (void)reason;
  (void)reserved;
  return TRUE;
}

static BOOL is_ascii_wide(LPCWSTR s, int *out_len)
{
  int n = 0;
  BOOL ascii = TRUE;
  if (s) {
    while (s[n]) {
      if (s[n] >= 0x80) {
        ascii = FALSE;
      }

      n++;
    }
  }

  *out_len = n;
  return ascii;
}

int WINAPI fp_cstr_compute_space(LPCWSTR s)
{
  int len = 0;
  BOOL ascii = is_ascii_wide(s, &len);
  return ascii ? (1 + len + 1) : (1 + (len + 1) * 2);
}

void FP_THISCALL fp_cstr_set_from_unicode(FP_CSTR *self, LPCWSTR s)
{
  if (!self) {
    return;
  }

  int len = 0;
  if (is_ascii_wide(s, &len)) {
    self->Flags = 0;
    for (int i = 0; i < len; i++) {
      self->Data[i] = (BYTE)s[i];
    }

    self->Data[len] = 0;
  }
  else {
    self->Flags = 1;
    memcpy(self->Data, s, (SIZE_T)(len + 1) * sizeof(WCHAR));
  }
}

int FP_THISCALL fp_cstr_get_length(const FP_CSTR *self)
{
  if (!self) {
    return 0;
  }

  if (self->Flags == 0) {
    return (int)strlen((const char *)self->Data);
  }

  int n = 0;
  const BYTE *p = self->Data;
  for (;;) {
    WCHAR c = (WCHAR)(p[0] | (p[1] << 8));
    if (!c) {
      break;
    }

    n++;
    p += 2;
  }

  return n;
}

static WCHAR cstr_char_at(const FP_CSTR *s, int idx)
{
  if (!s) {
    return 0;
  }

  if (s->Flags == 0) {
    return (WCHAR)s->Data[idx];
  }

  const BYTE *p = s->Data + (SIZE_T)idx * 2;
  return (WCHAR)(p[0] | (p[1] << 8));
}

static WCHAR to_lower_ascii(WCHAR c)
{
  if (c >= L'A' && c <= L'Z') {
    return (WCHAR)(c + (L'a' - L'A'));
  }

  return c;
}

int FP_THISCALL fp_cstr_cheap_compare(
  const FP_CSTR *self, const FP_CSTR *other
) {
  if (self == other) {
    return 0;
  }

  if (!self) {
    return -1;
  }

  if (!other) {
    return 1;
  }

  for (int i = 0;; i++) {
    WCHAR a = cstr_char_at(self, i);
    WCHAR b = cstr_char_at(other, i);
    if (a != b) {
      return a < b ? -1 : 1;
    }

    if (!a) {
      return 0;
    }
  }
}

int FP_THISCALL fp_cstr_compare_nocase(
  const FP_CSTR *self, const FP_CSTR *other
) {
  if (self == other) {
    return 0;
  }

  if (!self) {
    return -1;
  }

  if (!other) {
    return 1;
  }

  for (int i = 0;; i++) {
    WCHAR a = to_lower_ascii(cstr_char_at(self, i));
    WCHAR b = to_lower_ascii(cstr_char_at(other, i));
    if (a != b) {
      return a < b ? -1 : 1;
    }

    if (!a) {
      return 0;
    }
  }
}

static PWSTR cstr_dup_wide(const FP_CSTR *self)
{
  int len = fp_cstr_get_length(self);
  PWSTR out = HeapAlloc(GetProcessHeap(), 0, ((SIZE_T)len + 1) * sizeof(WCHAR));
  if (!out) {
    return nullptr;
  }

  for (int i = 0; i < len; i++) {
    out[i] = cstr_char_at(self, i);
  }

  out[len] = 0;
  return out;
}

PWSTR FP_THISCALL fp_cstr_create_bstr(const FP_CSTR *self)
{
  int len = fp_cstr_get_length(self);
  PWSTR tmp = cstr_dup_wide(self);
  if (!tmp) {
    return nullptr;
  }

  HMODULE oleaut = LoadLibraryW(L"oleaut32.dll");
  if (oleaut) {
    typedef PWSTR (WINAPI *PFN_SYS_ALLOC)(LPCWSTR, UINT);
    PFN_SYS_ALLOC fn = (PFN_SYS_ALLOC)(void *)GetProcAddress(
      oleaut, "SysAllocStringLen"
    );
    if (fn) {
      PWSTR bstr = fn(tmp, (UINT)len);
      HeapFree(GetProcessHeap(), 0, tmp);
      FreeLibrary(oleaut);
      return bstr;
    }

    FreeLibrary(oleaut);
  }

  HeapFree(GetProcessHeap(), 0, tmp);
  return nullptr;
}

FP_WSTR *FP_THISCALL fp_cstr_create_wstring(
  const FP_CSTR *self, FP_WSTR *ret
) {
  if (ret) {
    ret->Str = cstr_dup_wide(self);
  }

  return ret;
}

static FP_CSTR *cstr_alloc_from_wide(LPCWSTR s)
{
  if (!s) {
    return nullptr;
  }

  int space = fp_cstr_compute_space(s);
  FP_CSTR *c = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)space);
  if (c) {
    fp_cstr_set_from_unicode(c, s);
  }

  return c;
}

static FP_CSTR *cstr_clone(const FP_CSTR *src)
{
  if (!src) {
    return nullptr;
  }

  int len = fp_cstr_get_length(src);
  SIZE_T bytes = src->Flags == 0
    ? (SIZE_T)(1 + len + 1)
    : (SIZE_T)(1 + (len + 1) * 2);
  FP_CSTR *copy = HeapAlloc(GetProcessHeap(), 0, bytes);
  if (copy) {
    memcpy(copy, src, bytes);
  }

  return copy;
}

FP_ISTR *FP_THISCALL fp_istr_ctor_empty(FP_ISTR *self)
{
  if (self) {
    self->Str = nullptr;
  }

  return self;
}

FP_ISTR *FP_THISCALL fp_istr_ctor_wide(FP_ISTR *self, LPCWSTR s)
{
  if (self) {
    self->Str = cstr_alloc_from_wide(s);
  }

  return self;
}

FP_ISTR *FP_THISCALL fp_istr_ctor_copy(FP_ISTR *self, const FP_ISTR *other)
{
  if (self) {
    self->Str = other ? cstr_clone(other->Str) : nullptr;
  }

  return self;
}

void FP_THISCALL fp_istr_dtor(FP_ISTR *self)
{
  if (self && self->Str) {
    HeapFree(GetProcessHeap(), 0, self->Str);
    self->Str = nullptr;
  }
}

FP_ISTR *FP_THISCALL fp_istr_assign(FP_ISTR *self, const FP_ISTR *other)
{
  if (self && self != other) {
    if (self->Str) {
      HeapFree(GetProcessHeap(), 0, self->Str);
    }

    self->Str = other ? cstr_clone(other->Str) : nullptr;
  }

  return self;
}

BYTE FP_THISCALL fp_istr_eq(const FP_ISTR *self, const FP_ISTR *other)
{
  const FP_CSTR *a = self ? self->Str : nullptr;
  const FP_CSTR *b = other ? other->Str : nullptr;
  return fp_cstr_compare_nocase(a, b) == 0 ? 1 : 0;
}

BYTE FP_THISCALL fp_istr_lt(const FP_ISTR *self, const FP_ISTR *other)
{
  const FP_CSTR *a = self ? self->Str : nullptr;
  const FP_CSTR *b = other ? other->Str : nullptr;
  return fp_cstr_compare_nocase(a, b) < 0 ? 1 : 0;
}

BYTE FP_THISCALL fp_istr_gt(const FP_ISTR *self, const FP_ISTR *other)
{
  const FP_CSTR *a = self ? self->Str : nullptr;
  const FP_CSTR *b = other ? other->Str : nullptr;
  return fp_cstr_compare_nocase(a, b) > 0 ? 1 : 0;
}

FP_WSTR *FP_THISCALL fp_istr_to_wstring(const FP_ISTR *self, FP_WSTR *ret)
{
  if (ret) {
    ret->Str = cstr_dup_wide(self ? self->Str : nullptr);
  }

  return ret;
}

void FP_THISCALL fp_istr_acquire(FP_ISTR *self, FP_CSTR *pcs)
{
  if (!self) {
    return;
  }

  if (self->Str) {
    HeapFree(GetProcessHeap(), 0, self->Str);
  }

  self->Str = pcs;
}

void FP_THISCALL fp_istr_unbind(FP_ISTR *self)
{
  if (self) {
    self->Str = nullptr;
  }
}

USHORT WINAPI fp_ctype_get_vartype(DWORD cimtype)
{
  USHORT array_flag = (cimtype & 0x2000u) ? 0x2000u : 0u;
  USHORT vt = 0;
  switch (cimtype & 0x0FFFu) {
    case 16: vt = 2; break;
    case 17: vt = 17; break;
    case 2: vt = 2; break;
    case 18: vt = 3; break;
    case 3: vt = 3; break;
    case 19: vt = 3; break;
    case 20: vt = 8; break;
    case 21: vt = 8; break;
    case 4: vt = 4; break;
    case 5: vt = 5; break;
    case 11: vt = 11; break;
    case 8: vt = 8; break;
    case 101: vt = 8; break;
    case 102: vt = 8; break;
    case 103: vt = 2; break;
    case 13: vt = 13; break;
    default: vt = 0; break;
  }

  return (USHORT)(vt | array_flag);
}

FP_CSTR *FP_THISCALL fp_wbem_get_parent(PVOID self, int idx)
{
  (void)self;
  (void)idx;
  return nullptr;
}

PWSTR WINAPI WbemStringCopy(LPCWSTR src)
{
  if (!src) {
    return nullptr;
  }

  SIZE_T bytes = ((SIZE_T)lstrlenW(src) + 1) * sizeof(WCHAR);
  PWSTR copy = HeapAlloc(GetProcessHeap(), 0, bytes);
  if (copy) {
    memcpy(copy, src, bytes);
  }

  return copy;
}
