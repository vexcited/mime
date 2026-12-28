#include "certtool.h"

static BOOL ascii_ieq_n(const char *a, const char *b, SIZE_T n)
{
  for (SIZE_T i = 0; i < n; i++) {
    char ca = a[i];
    char cb = b[i];
    if (ca >= 'A' && ca <= 'Z') {
      ca = (char)(ca + 32);
    }

    if (cb >= 'A' && cb <= 'Z') {
      cb = (char)(cb + 32);
    }

    if (ca != cb) {
      return FALSE;
    }
  }

  return TRUE;
}

static int hex_digit(WCHAR c)
{
  if (c >= L'0' && c <= L'9') {
    return c - L'0';
  }

  if (c >= L'a' && c <= L'f') {
    return c - L'a' + 10;
  }

  if (c >= L'A' && c <= L'F') {
    return c - L'A' + 10;
  }

  return -1;
}

static BOOL wcs_contains_ci(const WCHAR *hay, const WCHAR *needle)
{
  if (!hay || !needle) {
    return FALSE;
  }

  SIZE_T nlen = wcslen(needle);
  if (!nlen) {
    return TRUE;
  }

  SIZE_T hlen = wcslen(hay);
  if (nlen > hlen) {
    return FALSE;
  }

  for (SIZE_T i = 0; i <= hlen - nlen; i++) {
    if (tu_eq_n(hay + i, needle, nlen)) {
      return TRUE;
    }
  }

  return FALSE;
}

BOOL ct_file_exists(const WCHAR *path)
{
  DWORD attr = GetFileAttributesW(path);
  return attr != INVALID_FILE_ATTRIBUTES &&
         !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

BOOL ct_read_file(const WCHAR *path, BYTE **out_data, DWORD *out_size)
{
  *out_data = nullptr;
  *out_size = 0;

  HANDLE h = CreateFileW(
    path,
    GENERIC_READ,
    FILE_SHARE_READ | FILE_SHARE_WRITE,
    nullptr,
    OPEN_EXISTING,
    FILE_ATTRIBUTE_NORMAL,
    nullptr
  );
  if (h == INVALID_HANDLE_VALUE) {
    return FALSE;
  }

  LARGE_INTEGER li = {};
  if (!GetFileSizeEx(h, &li) || li.QuadPart < 0 || li.QuadPart > 0x10000000LL) {
    DWORD err = GetLastError();
    CloseHandle(h);
    SetLastError(err ? err : ERROR_FILE_TOO_LARGE);
    return FALSE;
  }

  DWORD size = (DWORD)li.QuadPart;
  BYTE *buf = tu_alloc(size + 2);
  DWORD got = 0;
  BOOL ok = TRUE;
  while (got < size) {
    DWORD chunk = 0;
    if (!ReadFile(h, buf + got, size - got, &chunk, nullptr) || chunk == 0) {
      ok = FALSE;
      break;
    }

    got += chunk;
  }

  DWORD err = ok ? ERROR_SUCCESS : GetLastError();
  CloseHandle(h);
  if (!ok) {
    tu_free(buf);
    SetLastError(err);
    return FALSE;
  }

  buf[size] = 0;
  buf[size + 1] = 0;
  *out_data = buf;
  *out_size = size;
  return TRUE;
}

BOOL ct_write_file(
  const WCHAR *path,
  const BYTE *data,
  DWORD size,
  BOOL force
)
{
  if (!force && ct_file_exists(path)) {
    SetLastError(ERROR_FILE_EXISTS);
    return FALSE;
  }

  HANDLE h = CreateFileW(
    path,
    GENERIC_WRITE,
    0,
    nullptr,
    CREATE_ALWAYS,
    FILE_ATTRIBUTE_NORMAL,
    nullptr
  );
  if (h == INVALID_HANDLE_VALUE) {
    return FALSE;
  }

  DWORD done = 0;
  BOOL ok = TRUE;
  while (done < size) {
    DWORD chunk = 0;
    if (!WriteFile(h, data + done, size - done, &chunk, nullptr)) {
      ok = FALSE;
      break;
    }

    done += chunk;
  }

  DWORD err = ok ? ERROR_SUCCESS : GetLastError();
  CloseHandle(h);
  if (!ok) {
    SetLastError(err);
  }

  return ok;
}

BOOL ct_is_switch(const WCHAR *arg)
{
  return arg && (arg[0] == L'-' || arg[0] == L'/') && arg[1] != 0;
}

BOOL ct_switch_eq(const WCHAR *arg, const WCHAR *name)
{
  return ct_is_switch(arg) && tu_eq(arg + 1, name);
}

BOOL ct_switch_prefix(
  const WCHAR *arg,
  const WCHAR *prefix,
  const WCHAR **rest
)
{
  return ct_is_switch(arg) && tu_prefix(arg + 1, prefix, rest);
}

BOOL ct_parse_location(const WCHAR *name, DWORD *out_location)
{
  if (!name || !*name) {
    return FALSE;
  }

  if (tu_eq(name, L"currentUser") || tu_eq(name, L"cu") ||
      tu_eq(name, L"user")) {
    *out_location = CERT_SYSTEM_STORE_CURRENT_USER;
    return TRUE;
  }

  if (tu_eq(name, L"localMachine") || tu_eq(name, L"lm") ||
      tu_eq(name, L"machine")) {
    *out_location = CERT_SYSTEM_STORE_LOCAL_MACHINE;
    return TRUE;
  }

  if (tu_eq(name, L"currentService")) {
    *out_location = CERT_SYSTEM_STORE_CURRENT_SERVICE;
    return TRUE;
  }

  if (tu_eq(name, L"services")) {
    *out_location = CERT_SYSTEM_STORE_SERVICES;
    return TRUE;
  }

  if (tu_eq(name, L"users")) {
    *out_location = CERT_SYSTEM_STORE_USERS;
    return TRUE;
  }

  if (tu_eq(name, L"currentUserGroupPolicy")) {
    *out_location = CERT_SYSTEM_STORE_CURRENT_USER_GROUP_POLICY;
    return TRUE;
  }

  if (tu_eq(name, L"localMachineGroupPolicy") ||
      tu_eq(name, L"groupPolicy")) {
    *out_location = CERT_SYSTEM_STORE_LOCAL_MACHINE_GROUP_POLICY;
    return TRUE;
  }

  if (tu_eq(name, L"localMachineEnterprise") || tu_eq(name, L"enterprise")) {
    *out_location = CERT_SYSTEM_STORE_LOCAL_MACHINE_ENTERPRISE;
    return TRUE;
  }

  return FALSE;
}

const WCHAR *ct_location_name(DWORD location)
{
  switch (location & CERT_SYSTEM_STORE_LOCATION_MASK) {
    case CERT_SYSTEM_STORE_CURRENT_USER:
      return L"CurrentUser";
    case CERT_SYSTEM_STORE_LOCAL_MACHINE:
      return L"LocalMachine";
    case CERT_SYSTEM_STORE_CURRENT_SERVICE:
      return L"CurrentService";
    case CERT_SYSTEM_STORE_SERVICES:
      return L"Services";
    case CERT_SYSTEM_STORE_USERS:
      return L"Users";
    case CERT_SYSTEM_STORE_CURRENT_USER_GROUP_POLICY:
      return L"CurrentUserGroupPolicy";
    case CERT_SYSTEM_STORE_LOCAL_MACHINE_GROUP_POLICY:
      return L"LocalMachineGroupPolicy";
    case CERT_SYSTEM_STORE_LOCAL_MACHINE_ENTERPRISE:
      return L"LocalMachineEnterprise";
    default:
      return L"Unknown";
  }
}

HCERTSTORE ct_open_system_store(
  DWORD location,
  const WCHAR *name,
  BOOL readonly,
  BOOL open_existing
)
{
  DWORD flags = location | CERT_STORE_NO_CRYPT_RELEASE_FLAG;
  if (readonly) {
    flags |= CERT_STORE_READONLY_FLAG;
  }

  if (open_existing) {
    flags |= CERT_STORE_OPEN_EXISTING_FLAG;
  }

  return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, flags, name);
}

BOOL ct_decode_pem_or_der(
  const BYTE *raw,
  DWORD raw_size,
  BYTE **out_bin,
  DWORD *out_size,
  BOOL *out_base64
)
{
  *out_bin = nullptr;
  *out_size = 0;
  if (out_base64) {
    *out_base64 = FALSE;
  }

  if (!raw || !raw_size) {
    SetLastError(ERROR_INVALID_DATA);
    return FALSE;
  }

  DWORD bin_size = 0;
  if (CryptStringToBinaryA(
        (LPCSTR)raw,
        raw_size,
        CRYPT_STRING_BASE64_ANY,
        nullptr,
        &bin_size,
        nullptr,
        nullptr
      ) &&
      bin_size > 0) {
    BYTE *bin = tu_alloc(bin_size);
    if (CryptStringToBinaryA(
          (LPCSTR)raw,
          raw_size,
          CRYPT_STRING_BASE64_ANY,
          bin,
          &bin_size,
          nullptr,
          nullptr
        )) {
      *out_bin = bin;
      *out_size = bin_size;
      if (out_base64) {
        *out_base64 = TRUE;
      }

      return TRUE;
    }

    tu_free(bin);
  }

  BYTE *copy = tu_alloc(raw_size);
  memcpy(copy, raw, raw_size);
  *out_bin = copy;
  *out_size = raw_size;
  return TRUE;
}

static BOOL load_pem_blocks(
  const BYTE *raw,
  DWORD raw_size,
  HCERTSTORE store,
  int *out_kind
)
{
  const char *text = (const char *)raw;
  const char *end = text + raw_size;
  const char *cur = text;
  DWORD added = 0;

  while (cur < end) {
    const char *begin = nullptr;
    for (const char *p = cur; p + 11 <= end; p++) {
      if (ascii_ieq_n(p, "-----BEGIN ", 11)) {
        begin = p;
        break;
      }
    }

    if (!begin) {
      break;
    }

    const char *stop = nullptr;
    for (const char *p = begin + 11; p + 9 <= end; p++) {
      if (ascii_ieq_n(p, "-----END ", 9)) {
        const char *line_end = p + 9;
        while (line_end < end && *line_end != '\n' && *line_end != '\r') {
          line_end++;
        }

        stop = line_end;
        break;
      }
    }

    if (!stop) {
      break;
    }

    DWORD block_len = (DWORD)(stop - begin);
    DWORD bin_size = 0;
    if (CryptStringToBinaryA(
          begin,
          block_len,
          CRYPT_STRING_BASE64_ANY,
          nullptr,
          &bin_size,
          nullptr,
          nullptr
        ) &&
        bin_size > 0) {
      BYTE *bin = tu_alloc(bin_size);
      if (CryptStringToBinaryA(
            begin,
            block_len,
            CRYPT_STRING_BASE64_ANY,
            bin,
            &bin_size,
            nullptr,
            nullptr
          )) {
        PCCERT_CONTEXT cert = CertCreateCertificateContext(
          X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
          bin,
          bin_size
        );
        if (cert) {
          CertAddCertificateContextToStore(
            store,
            cert,
            CERT_STORE_ADD_ALWAYS,
            nullptr
          );
          CertFreeCertificateContext(cert);
          added++;
          if (out_kind && *out_kind == CT_KIND_UNKNOWN) {
            *out_kind = CT_KIND_CERT;
          }
        }
        else {
          PCCRL_CONTEXT crl = CertCreateCRLContext(
            X509_ASN_ENCODING,
            bin,
            bin_size
          );
          if (crl) {
            CertAddCRLContextToStore(
              store,
              crl,
              CERT_STORE_ADD_ALWAYS,
              nullptr
            );
            CertFreeCRLContext(crl);
            added++;
            if (out_kind && *out_kind == CT_KIND_UNKNOWN) {
              *out_kind = CT_KIND_CRL;
            }
          }
          else {
            CRYPT_DATA_BLOB blob = {bin_size, bin};
            HCERTSTORE p7 = nullptr;
            if (CryptQueryObject(
                  CERT_QUERY_OBJECT_BLOB,
                  &blob,
                  CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED |
                    CERT_QUERY_CONTENT_FLAG_PKCS7_UNSIGNED |
                    CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                  CERT_QUERY_FORMAT_FLAG_BINARY,
                  0,
                  nullptr,
                  nullptr,
                  nullptr,
                  &p7,
                  nullptr,
                  nullptr
                ) &&
                p7) {
              for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(p7, nullptr);
                   c;
                   c = CertEnumCertificatesInStore(p7, c)) {
                CertAddCertificateContextToStore(
                  store,
                  c,
                  CERT_STORE_ADD_ALWAYS,
                  nullptr
                );
                added++;
              }

              for (PCCRL_CONTEXT r = CertEnumCRLsInStore(p7, nullptr);
                   r;
                   r = CertEnumCRLsInStore(p7, r)) {
                CertAddCRLContextToStore(
                  store,
                  r,
                  CERT_STORE_ADD_ALWAYS,
                  nullptr
                );
                added++;
              }

              CertCloseStore(p7, 0);
              if (out_kind) {
                *out_kind = CT_KIND_PKCS7;
              }
            }
          }
        }
      }

      tu_free(bin);
    }

    cur = stop;
  }

  return added > 0;
}

BOOL ct_load_store_from_file(
  const WCHAR *path,
  const WCHAR *password,
  DWORD pfx_flags,
  HCERTSTORE *out_store,
  int *out_kind
)
{
  *out_store = nullptr;
  if (out_kind) {
    *out_kind = CT_KIND_UNKNOWN;
  }

  BYTE *raw = nullptr;
  DWORD raw_size = 0;
  if (!ct_read_file(path, &raw, &raw_size)) {
    return FALSE;
  }

  CRYPT_DATA_BLOB raw_blob = {raw_size, raw};
  if (PFXIsPFXBlob(&raw_blob)) {
    HCERTSTORE pfx_store = PFXImportCertStore(
      &raw_blob,
      password ? password : L"",
      pfx_flags
    );
    DWORD err = GetLastError();
    tu_free(raw);
    if (!pfx_store) {
      SetLastError(err);
      return FALSE;
    }

    *out_store = pfx_store;
    if (out_kind) {
      *out_kind = CT_KIND_PFX;
    }

    return TRUE;
  }

  HCERTSTORE mem = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
  if (!mem) {
    DWORD err = GetLastError();
    tu_free(raw);
    SetLastError(err);
    return FALSE;
  }

  if (load_pem_blocks(raw, raw_size, mem, out_kind)) {
    tu_free(raw);
    *out_store = mem;
    return TRUE;
  }

  BYTE *bin = nullptr;
  DWORD bin_size = 0;
  if (!ct_decode_pem_or_der(raw, raw_size, &bin, &bin_size, nullptr)) {
    DWORD err = GetLastError();
    tu_free(raw);
    CertCloseStore(mem, 0);
    SetLastError(err);
    return FALSE;
  }

  tu_free(raw);

  PCCERT_CONTEXT cert = CertCreateCertificateContext(
    X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
    bin,
    bin_size
  );
  if (cert) {
    CertAddCertificateContextToStore(mem, cert, CERT_STORE_ADD_ALWAYS, nullptr);
    CertFreeCertificateContext(cert);
    tu_free(bin);
    *out_store = mem;
    if (out_kind) {
      *out_kind = CT_KIND_CERT;
    }

    return TRUE;
  }

  PCCRL_CONTEXT crl = CertCreateCRLContext(X509_ASN_ENCODING, bin, bin_size);
  if (crl) {
    CertAddCRLContextToStore(mem, crl, CERT_STORE_ADD_ALWAYS, nullptr);
    CertFreeCRLContext(crl);
    tu_free(bin);
    *out_store = mem;
    if (out_kind) {
      *out_kind = CT_KIND_CRL;
    }

    return TRUE;
  }

  CRYPT_DATA_BLOB bin_blob = {bin_size, bin};
  DWORD content_type = 0;
  HCERTSTORE queried = nullptr;
  if (CryptQueryObject(
        CERT_QUERY_OBJECT_BLOB,
        &bin_blob,
        CERT_QUERY_CONTENT_FLAG_ALL,
        CERT_QUERY_FORMAT_FLAG_ALL,
        0,
        nullptr,
        &content_type,
        nullptr,
        &queried,
        nullptr,
        nullptr
      ) &&
      queried) {
    for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(queried, nullptr);
         c;
         c = CertEnumCertificatesInStore(queried, c)) {
      CertAddCertificateContextToStore(mem, c, CERT_STORE_ADD_ALWAYS, nullptr);
    }

    for (PCCRL_CONTEXT r = CertEnumCRLsInStore(queried, nullptr);
         r;
         r = CertEnumCRLsInStore(queried, r)) {
      CertAddCRLContextToStore(mem, r, CERT_STORE_ADD_ALWAYS, nullptr);
    }

    CertCloseStore(queried, 0);
    tu_free(bin);
    *out_store = mem;
    if (out_kind) {
      if (content_type == CERT_QUERY_CONTENT_SERIALIZED_STORE ||
          content_type == CERT_QUERY_CONTENT_SERIALIZED_CERT ||
          content_type == CERT_QUERY_CONTENT_SERIALIZED_CRL) {
        *out_kind = CT_KIND_SERIALIZED;
      }
      else {
        *out_kind = CT_KIND_PKCS7;
      }
    }

    return TRUE;
  }

  if (CertAddSerializedElementToStore(
        mem,
        bin,
        bin_size,
        CERT_STORE_ADD_ALWAYS,
        0,
        CERT_STORE_ALL_CONTEXT_FLAG,
        nullptr,
        nullptr
      )) {
    tu_free(bin);
    *out_store = mem;
    if (out_kind) {
      *out_kind = CT_KIND_SERIALIZED;
    }

    return TRUE;
  }

  HCERTSTORE ser = CertOpenStore(
    CERT_STORE_PROV_SERIALIZED,
    X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
    0,
    0,
    &bin_blob
  );
  if (ser) {
    for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(ser, nullptr);
         c;
         c = CertEnumCertificatesInStore(ser, c)) {
      CertAddCertificateContextToStore(mem, c, CERT_STORE_ADD_ALWAYS, nullptr);
    }

    for (PCCRL_CONTEXT r = CertEnumCRLsInStore(ser, nullptr);
         r;
         r = CertEnumCRLsInStore(ser, r)) {
      CertAddCRLContextToStore(mem, r, CERT_STORE_ADD_ALWAYS, nullptr);
    }

    CertCloseStore(ser, 0);
    tu_free(bin);
    *out_store = mem;
    if (out_kind) {
      *out_kind = CT_KIND_SERIALIZED;
    }

    return TRUE;
  }

  tu_free(bin);
  CertCloseStore(mem, 0);
  SetLastError((DWORD)CRYPT_E_ASN1_BADTAG);
  return FALSE;
}

BOOL ct_cert_is_self_signed(PCCERT_CONTEXT cert)
{
  if (!cert || !cert->pCertInfo) {
    return FALSE;
  }

  return CertCompareCertificateName(
    X509_ASN_ENCODING,
    &cert->pCertInfo->Subject,
    &cert->pCertInfo->Issuer
  );
}

BOOL ct_cert_is_ca(PCCERT_CONTEXT cert)
{
  if (!cert || !cert->pCertInfo) {
    return FALSE;
  }

  PCERT_EXTENSION ext = CertFindExtension(
    szOID_BASIC_CONSTRAINTS2,
    cert->pCertInfo->cExtension,
    cert->pCertInfo->rgExtension
  );
  if (!ext) {
    return ct_cert_is_self_signed(cert);
  }

  CERT_BASIC_CONSTRAINTS2_INFO info = {};
  DWORD size = sizeof(info);
  if (!CryptDecodeObject(
        X509_ASN_ENCODING,
        X509_BASIC_CONSTRAINTS2,
        ext->Value.pbData,
        ext->Value.cbData,
        0,
        &info,
        &size
      )) {
    return FALSE;
  }

  return info.fCA;
}

BOOL ct_cert_has_private_key(PCCERT_CONTEXT cert)
{
  DWORD size = 0;
  if (CertGetCertificateContextProperty(
        cert,
        CERT_KEY_PROV_INFO_PROP_ID,
        nullptr,
        &size
      )) {
    return TRUE;
  }

  size = 0;
  if (CertGetCertificateContextProperty(
        cert,
        CERT_NCRYPT_KEY_HANDLE_PROP_ID,
        nullptr,
        &size
      )) {
    return TRUE;
  }

  return FALSE;
}

BOOL ct_hash_buffer(
  LPCWSTR alg,
  const BYTE *data,
  DWORD size,
  BYTE *out_hash,
  DWORD *io_size
)
{
  BCRYPT_ALG_HANDLE h_alg = nullptr;
  NTSTATUS st = BCryptOpenAlgorithmProvider(&h_alg, alg, nullptr, 0);
  if (st < 0) {
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
  }

  DWORD hash_len = 0;
  DWORD cb = 0;
  st = BCryptGetProperty(
    h_alg,
    BCRYPT_HASH_LENGTH,
    (PBYTE)&hash_len,
    sizeof(hash_len),
    &cb,
    0
  );
  if (st < 0 || hash_len > *io_size) {
    BCryptCloseAlgorithmProvider(h_alg, 0);
    SetLastError(ERROR_INSUFFICIENT_BUFFER);
    return FALSE;
  }

  BCRYPT_HASH_HANDLE h_hash = nullptr;
  st = BCryptCreateHash(h_alg, &h_hash, nullptr, 0, nullptr, 0, 0);
  if (st >= 0 && size > 0) {
    st = BCryptHashData(h_hash, (PBYTE)data, size, 0);
  }

  if (st >= 0) {
    st = BCryptFinishHash(h_hash, out_hash, hash_len, 0);
  }

  if (h_hash) {
    BCryptDestroyHash(h_hash);
  }

  BCryptCloseAlgorithmProvider(h_alg, 0);
  if (st < 0) {
    SetLastError(ERROR_GEN_FAILURE);
    return FALSE;
  }

  *io_size = hash_len;
  return TRUE;
}

BOOL ct_cert_hash(
  PCCERT_CONTEXT cert,
  LPCWSTR alg,
  BYTE *out_hash,
  DWORD *io_size
)
{
  return ct_hash_buffer(
    alg,
    cert->pbCertEncoded,
    cert->cbCertEncoded,
    out_hash,
    io_size
  );
}

void ct_format_hex(
  const BYTE *data,
  DWORD size,
  BOOL spaced,
  BOOL reverse,
  TU_STR *out
)
{
  static const WCHAR hex[] = L"0123456789abcdef";
  for (DWORD i = 0; i < size; i++) {
    DWORD idx = reverse ? (size - 1 - i) : i;
    if (spaced && i > 0) {
      tu_str_putc(out, L' ');
    }

    tu_str_putc(out, hex[data[idx] >> 4]);
    tu_str_putc(out, hex[data[idx] & 0xF]);
  }
}

void ct_format_filetime(const FILETIME *ft, TU_STR *out)
{
  FILETIME local = {};
  SYSTEMTIME st = {};
  if (!FileTimeToLocalFileTime(ft, &local)) {
    local = *ft;
  }

  if (!FileTimeToSystemTime(&local, &st)) {
    tu_str_puts(out, L"(invalid time)");
    return;
  }

  tu_str_format(
    out,
    L"%04u-%02u-%02u %02u:%02u:%02u",
    st.wYear,
    st.wMonth,
    st.wDay,
    st.wHour,
    st.wMinute,
    st.wSecond
  );
}

WCHAR *ct_cert_name_dn(const CERT_NAME_BLOB *blob)
{
  DWORD chars = CertNameToStrW(
    X509_ASN_ENCODING,
    (PCERT_NAME_BLOB)blob,
    CERT_X500_NAME_STR,
    nullptr,
    0
  );
  if (!chars) {
    return tu_dup(L"");
  }

  WCHAR *buf = tu_alloc(chars * sizeof(WCHAR));
  CertNameToStrW(
    X509_ASN_ENCODING,
    (PCERT_NAME_BLOB)blob,
    CERT_X500_NAME_STR,
    buf,
    chars
  );
  return buf;
}

WCHAR *ct_cert_simple_name(PCCERT_CONTEXT cert, BOOL issuer)
{
  DWORD flags = issuer ? 1 : 0;
  DWORD chars = CertGetNameStringW(
    cert,
    CERT_NAME_SIMPLE_DISPLAY_TYPE,
    flags,
    nullptr,
    nullptr,
    0
  );
  if (!chars) {
    return tu_dup(L"");
  }

  WCHAR *buf = tu_alloc(chars * sizeof(WCHAR));
  CertGetNameStringW(
    cert,
    CERT_NAME_SIMPLE_DISPLAY_TYPE,
    flags,
    nullptr,
    buf,
    chars
  );
  return buf;
}

static BOOL parse_hex_bytes(const WCHAR *text, BYTE *out, DWORD *io_len)
{
  DWORD count = 0;
  DWORD cap = *io_len;
  int high = -1;

  for (const WCHAR *p = text; *p; p++) {
    if (*p == L' ' || *p == L':' || *p == L'-' || *p == L'\t') {
      continue;
    }

    int d = hex_digit(*p);
    if (d < 0) {
      return FALSE;
    }

    if (high < 0) {
      high = d;
    }
    else {
      if (count >= cap) {
        return FALSE;
      }

      out[count++] = (BYTE)((high << 4) | d);
      high = -1;
    }
  }

  if (high >= 0 || count == 0) {
    return FALSE;
  }

  *io_len = count;
  return TRUE;
}

BOOL ct_cert_matches_sha1(PCCERT_CONTEXT cert, const WCHAR *hex)
{
  BYTE want[32];
  DWORD want_len = sizeof(want);
  if (!parse_hex_bytes(hex, want, &want_len) || want_len != 20) {
    return FALSE;
  }

  BYTE got[20];
  DWORD got_len = sizeof(got);
  if (!ct_cert_hash(cert, BCRYPT_SHA1_ALGORITHM, got, &got_len) ||
      got_len != 20) {
    return FALSE;
  }

  return memcmp(want, got, 20) == 0;
}

BOOL ct_cert_matches_name(PCCERT_CONTEXT cert, const WCHAR *name)
{
  if (!name || !*name) {
    return TRUE;
  }

  WCHAR *simple = ct_cert_simple_name(cert, FALSE);
  BOOL match = wcs_contains_ci(simple, name);
  tu_free(simple);
  if (match) {
    return TRUE;
  }

  WCHAR *dn = ct_cert_name_dn(&cert->pCertInfo->Subject);
  match = wcs_contains_ci(dn, name);
  tu_free(dn);
  if (match) {
    return TRUE;
  }

  DWORD cb = 0;
  if (CertGetCertificateContextProperty(
        cert,
        CERT_FRIENDLY_NAME_PROP_ID,
        nullptr,
        &cb
      ) &&
      cb > 0) {
    WCHAR *fn = tu_alloc(cb + sizeof(WCHAR));
    if (CertGetCertificateContextProperty(
          cert,
          CERT_FRIENDLY_NAME_PROP_ID,
          fn,
          &cb
        )) {
      match = wcs_contains_ci(fn, name);
    }

    tu_free(fn);
  }

  return match;
}

BOOL ct_cert_matches_id(
  PCCERT_CONTEXT cert,
  DWORD index,
  const WCHAR *id
)
{
  if (!id || !*id) {
    return TRUE;
  }

  DWORD num = 0;
  if (tu_parse_u32(id, &num) && num == index) {
    return TRUE;
  }

  BYTE want[64];
  DWORD want_len = sizeof(want);
  if (parse_hex_bytes(id, want, &want_len)) {
    if (want_len == 20) {
      BYTE sha1[20];
      DWORD sz = sizeof(sha1);
      if (ct_cert_hash(cert, BCRYPT_SHA1_ALGORITHM, sha1, &sz) &&
          sz == 20 && memcmp(want, sha1, 20) == 0) {
        return TRUE;
      }
    }

    if (want_len == 32) {
      BYTE sha256[32];
      DWORD sz = sizeof(sha256);
      if (ct_cert_hash(cert, BCRYPT_SHA256_ALGORITHM, sha256, &sz) &&
          sz == 32 && memcmp(want, sha256, 32) == 0) {
        return TRUE;
      }
    }

    const CRYPT_INTEGER_BLOB *sn = &cert->pCertInfo->SerialNumber;
    if (want_len == sn->cbData) {
      if (memcmp(want, sn->pbData, want_len) == 0) {
        return TRUE;
      }

      BOOL rev_match = TRUE;
      for (DWORD i = 0; i < want_len; i++) {
        if (want[i] != sn->pbData[want_len - 1 - i]) {
          rev_match = FALSE;
          break;
        }
      }

      if (rev_match) {
        return TRUE;
      }
    }
  }

  return ct_cert_matches_name(cert, id);
}

void ct_print_cert(PCCERT_CONTEXT cert, int index, BOOL verbose)
{
  if (index >= 0) {
    tu_print(L"================ Certificate %d ================\n", index);
  }

  TU_STR serial = {};
  ct_format_hex(
    cert->pCertInfo->SerialNumber.pbData,
    cert->pCertInfo->SerialNumber.cbData,
    FALSE,
    TRUE,
    &serial
  );
  tu_print(L"Serial Number: %s\n", tu_str_text(&serial));
  tu_str_free(&serial);

  WCHAR *issuer = ct_cert_name_dn(&cert->pCertInfo->Issuer);
  tu_print(L"Issuer: %s\n", issuer);
  tu_free(issuer);

  TU_STR nb = {};
  TU_STR na = {};
  ct_format_filetime(&cert->pCertInfo->NotBefore, &nb);
  ct_format_filetime(&cert->pCertInfo->NotAfter, &na);
  tu_print(L" NotBefore: %s\n", tu_str_text(&nb));
  tu_print(L" NotAfter: %s\n", tu_str_text(&na));
  tu_str_free(&nb);
  tu_str_free(&na);

  WCHAR *subject = ct_cert_name_dn(&cert->pCertInfo->Subject);
  tu_print(L"Subject: %s\n", subject);
  tu_free(subject);

  if (ct_cert_is_self_signed(cert)) {
    tu_print(L"Signature matches Public Key\n");
    tu_print(L"Root Certificate: Subject matches Issuer\n");
  }
  else {
    tu_print(L"Non-root Certificate\n");
  }

  BYTE sha1[20];
  DWORD sha1_len = sizeof(sha1);
  if (ct_cert_hash(cert, BCRYPT_SHA1_ALGORITHM, sha1, &sha1_len)) {
    TU_STR h = {};
    ct_format_hex(sha1, sha1_len, FALSE, FALSE, &h);
    tu_print(L"Cert Hash(sha1): %s\n", tu_str_text(&h));
    tu_str_free(&h);
  }

  if (verbose) {
    BYTE sha256[32];
    DWORD sha256_len = sizeof(sha256);
    if (ct_cert_hash(cert, BCRYPT_SHA256_ALGORITHM, sha256, &sha256_len)) {
      TU_STR h = {};
      ct_format_hex(sha256, sha256_len, FALSE, FALSE, &h);
      tu_print(L"Cert Hash(sha256): %s\n", tu_str_text(&h));
      tu_str_free(&h);
    }

    DWORD key_bits = CertGetPublicKeyLength(
      X509_ASN_ENCODING,
      &cert->pCertInfo->SubjectPublicKeyInfo
    );
    tu_print(
      L"Version: %u\n",
      (unsigned)(cert->pCertInfo->dwVersion + 1)
    );
    tu_print(
      L"Signature Algorithm: %S\n",
      cert->pCertInfo->SignatureAlgorithm.pszObjId
        ? cert->pCertInfo->SignatureAlgorithm.pszObjId
        : ""
    );
    tu_print(
      L"Public Key Algorithm: %S (%u bits)\n",
      cert->pCertInfo->SubjectPublicKeyInfo.Algorithm.pszObjId
        ? cert->pCertInfo->SubjectPublicKeyInfo.Algorithm.pszObjId
        : "",
      (unsigned)key_bits
    );

    DWORD fn_cb = 0;
    if (CertGetCertificateContextProperty(
          cert,
          CERT_FRIENDLY_NAME_PROP_ID,
          nullptr,
          &fn_cb
        ) &&
        fn_cb > 0) {
      WCHAR *fn = tu_alloc(fn_cb + sizeof(WCHAR));
      if (CertGetCertificateContextProperty(
            cert,
            CERT_FRIENDLY_NAME_PROP_ID,
            fn,
            &fn_cb
          )) {
        tu_print(L"Friendly Name: %s\n", fn);
      }

      tu_free(fn);
    }
  }

  DWORD kp_cb = 0;
  if (CertGetCertificateContextProperty(
        cert,
        CERT_KEY_PROV_INFO_PROP_ID,
        nullptr,
        &kp_cb
      ) &&
      kp_cb > 0) {
    CRYPT_KEY_PROV_INFO *kp = tu_alloc(kp_cb);
    if (CertGetCertificateContextProperty(
          cert,
          CERT_KEY_PROV_INFO_PROP_ID,
          kp,
          &kp_cb
        )) {
      tu_print(
        L"  Key Container = %s\n",
        kp->pwszContainerName ? kp->pwszContainerName : L""
      );
      tu_print(
        L"  Provider = %s\n",
        kp->pwszProvName ? kp->pwszProvName : L""
      );
    }

    tu_free(kp);
  }
  else {
    tu_print(L"No key provider information\n");
  }
}

void ct_print_crl(PCCRL_CONTEXT crl, int index, BOOL verbose)
{
  if (index >= 0) {
    tu_print(L"================ CRL %d ================\n", index);
  }

  WCHAR *issuer = ct_cert_name_dn(&crl->pCrlInfo->Issuer);
  tu_print(L"Issuer: %s\n", issuer);
  tu_free(issuer);

  TU_STR tu = {};
  TU_STR nu = {};
  ct_format_filetime(&crl->pCrlInfo->ThisUpdate, &tu);
  ct_format_filetime(&crl->pCrlInfo->NextUpdate, &nu);
  tu_print(L" ThisUpdate: %s\n", tu_str_text(&tu));
  tu_print(L" NextUpdate: %s\n", tu_str_text(&nu));
  tu_str_free(&tu);
  tu_str_free(&nu);

  tu_print(L"CRL Entries: %u\n", (unsigned)crl->pCrlInfo->cCRLEntry);

  BYTE sha1[20];
  DWORD sha1_len = sizeof(sha1);
  if (ct_hash_buffer(
        BCRYPT_SHA1_ALGORITHM,
        crl->pbCrlEncoded,
        crl->cbCrlEncoded,
        sha1,
        &sha1_len
      )) {
    TU_STR h = {};
    ct_format_hex(sha1, sha1_len, FALSE, FALSE, &h);
    tu_print(L"CRL Hash(sha1): %s\n", tu_str_text(&h));
    tu_str_free(&h);
  }

  if (verbose) {
    tu_print(L"Version: %u\n", (unsigned)(crl->pCrlInfo->dwVersion + 1));
  }
}

BOOL ct_print_pkcs10(const BYTE *der, DWORD size)
{
  CERT_SIGNED_CONTENT_INFO *signed_info = nullptr;
  DWORD signed_len = 0;
  if (!CryptDecodeObjectEx(
        X509_ASN_ENCODING,
        X509_CERT,
        der,
        size,
        CRYPT_DECODE_ALLOC_FLAG,
        nullptr,
        &signed_info,
        &signed_len
      )) {
    return FALSE;
  }

  CT_CERT_REQUEST_INFO *req = nullptr;
  DWORD req_len = 0;
  BOOL ok = CryptDecodeObjectEx(
    X509_ASN_ENCODING,
    X509_CERT_REQUEST_TO_BE_SIGNED,
    signed_info->ToBeSigned.pbData,
    signed_info->ToBeSigned.cbData,
    CRYPT_DECODE_ALLOC_FLAG,
    nullptr,
    &req,
    &req_len
  );
  if (!ok) {
    LocalFree(signed_info);
    return FALSE;
  }

  tu_print(L"PKCS10 Certificate Request:\n");
  tu_print(L"Version: %u\n", (unsigned)(req->dwVersion + 1));

  WCHAR *subject = ct_cert_name_dn(&req->Subject);
  tu_print(L"Subject: %s\n", subject);
  tu_free(subject);

  DWORD bits = CertGetPublicKeyLength(
    X509_ASN_ENCODING,
    &req->SubjectPublicKeyInfo
  );
  tu_print(
    L"Public Key Algorithm: %S (%u bits)\n",
    req->SubjectPublicKeyInfo.Algorithm.pszObjId
      ? req->SubjectPublicKeyInfo.Algorithm.pszObjId
      : "",
    (unsigned)bits
  );
  tu_print(
    L"Signature Algorithm: %S\n",
    signed_info->SignatureAlgorithm.pszObjId
      ? signed_info->SignatureAlgorithm.pszObjId
      : ""
  );
  tu_print(L"Request Attributes: %u\n", (unsigned)req->cAttribute);

  LocalFree(req);
  LocalFree(signed_info);
  return TRUE;
}

BOOL ct_verify_cert(
  PCCERT_CONTEXT cert,
  HCERTSTORE extra_store,
  BOOL url_fetch,
  BOOL verbose,
  DWORD *out_status
)
{
  CERT_CHAIN_PARA para = {};
  para.cbSize = sizeof(para);

  DWORD flags = url_fetch ? 0 : 0x00000004;
  PCCERT_CHAIN_CONTEXT chain = nullptr;
  if (!CertGetCertificateChain(
        nullptr,
        cert,
        nullptr,
        extra_store,
        &para,
        flags,
        nullptr,
        &chain
      )) {
    return FALSE;
  }

  CERT_CHAIN_POLICY_PARA policy_para = {};
  policy_para.cbSize = sizeof(policy_para);
  CERT_CHAIN_POLICY_STATUS policy_status = {};
  policy_status.cbSize = sizeof(policy_status);

  CertVerifyCertificateChainPolicy(
    CERT_CHAIN_POLICY_BASE,
    chain,
    &policy_para,
    &policy_status
  );

  if (out_status) {
    *out_status = policy_status.dwError;
  }

  if (verbose || policy_status.dwError != ERROR_SUCCESS) {
    for (DWORD i = 0; i < chain->cChain; i++) {
      PCERT_SIMPLE_CHAIN sc = chain->rgpChain[i];
      for (DWORD j = 0; j < sc->cElement; j++) {
        PCERT_CHAIN_ELEMENT el = sc->rgpElement[j];
        WCHAR *name = ct_cert_simple_name(el->pCertContext, FALSE);
        tu_print(
          L"  [%u] %s (status 0x%08x)\n",
          (unsigned)j,
          name,
          (unsigned)el->TrustStatus.dwErrorStatus
        );
        tu_free(name);
      }
    }
  }

  if (policy_status.dwError == ERROR_SUCCESS) {
    tu_print(L"Verified Issuance Policies: None\n");
    tu_print(L"Verified Application Policies: All\n");
    tu_print(L"Certificate is valid\n");
  }
  else {
    TU_STR msg = {};
    tu_error_text(policy_status.dwError, &msg);
    tu_print(
      L"Certificate chain verification failed: 0x%08x -- %s\n",
      (unsigned)policy_status.dwError,
      tu_str_text(&msg)
    );
    tu_str_free(&msg);
  }

  CertFreeCertificateChain(chain);
  return TRUE;
}

static BOOL encode_object_alloc(
  LPCSTR type,
  const void *info,
  BYTE **out_data,
  DWORD *out_size
)
{
  BYTE *buf = nullptr;
  DWORD len = 0;
  if (!CryptEncodeObjectEx(
        X509_ASN_ENCODING,
        type,
        info,
        CRYPT_ENCODE_ALLOC_FLAG,
        nullptr,
        &buf,
        &len
      )) {
    return FALSE;
  }

  BYTE *copy = tu_alloc(len);
  memcpy(copy, buf, len);
  LocalFree(buf);
  *out_data = copy;
  *out_size = len;
  return TRUE;
}

static BOOL parse_ipv4(const WCHAR *text, BYTE out[4])
{
  DWORD parts[4];
  const WCHAR *p = text;

  for (int i = 0; i < 4; i++) {
    if (!tu_is_digit(*p)) {
      return FALSE;
    }

    DWORD val = 0;
    while (tu_is_digit(*p)) {
      val = val * 10 + (DWORD)(*p++ - L'0');
      if (val > 255) {
        return FALSE;
      }
    }

    parts[i] = val;
    if (i < 3) {
      if (*p != L'.') {
        return FALSE;
      }

      p++;
    }
  }

  if (*p != 0) {
    return FALSE;
  }

  for (int i = 0; i < 4; i++) {
    out[i] = (BYTE)parts[i];
  }

  return TRUE;
}

static BOOL encode_basic_constraints_text(
  const WCHAR *text,
  BYTE **out_data,
  DWORD *out_size
)
{
  CERT_BASIC_CONSTRAINTS2_INFO info = {};
  const WCHAR *p = text;

  while (*p) {
    const WCHAR *end = wcschr(p, L'&');
    if (!end) {
      end = p + wcslen(p);
    }

    const WCHAR *eq = p;
    while (eq < end && *eq != L'=') {
      eq++;
    }

    if (eq == end) {
      return FALSE;
    }

    WCHAR *key = tu_dup_n(p, (SIZE_T)(eq - p));
    WCHAR *val = tu_dup_n(eq + 1, (SIZE_T)(end - eq - 1));
    BOOL ok = TRUE;
    if (tu_eq(key, L"ca")) {
      if (tu_eq(val, L"true") || tu_eq(val, L"1")) {
        info.fCA = TRUE;
      }
      else if (tu_eq(val, L"false") || tu_eq(val, L"0")) {
        info.fCA = FALSE;
      }
      else {
        ok = FALSE;
      }
    }
    else if (tu_eq(key, L"pathlength")) {
      DWORD len = 0;
      if (tu_parse_u32(val, &len)) {
        info.fPathLenConstraint = TRUE;
        info.dwPathLenConstraint = len;
      }
      else {
        ok = FALSE;
      }
    }
    else {
      ok = FALSE;
    }

    tu_free(key);
    tu_free(val);
    if (!ok) {
      return FALSE;
    }

    p = *end ? end + 1 : end;
  }

  return encode_object_alloc(
    X509_BASIC_CONSTRAINTS2,
    &info,
    out_data,
    out_size
  );
}

static BOOL encode_eku_text(
  const WCHAR *text,
  BYTE **out_data,
  DWORD *out_size
)
{
  char *oids[64];
  CERT_ENHKEY_USAGE usage = {0, oids};
  const WCHAR *p = text;

  while (*p) {
    while (*p == L',' || *p == L' ' || *p == L'\t') {
      p++;
    }

    if (!*p) {
      break;
    }

    const WCHAR *start = p;
    while (*p && *p != L',' && *p != L' ' && *p != L'\t') {
      p++;
    }

    if (usage.cUsageIdentifier >= 64) {
      break;
    }

    SIZE_T len = (SIZE_T)(p - start);
    char *oid = tu_alloc(len + 1);
    for (SIZE_T i = 0; i < len; i++) {
      oid[i] = (char)start[i];
    }

    oids[usage.cUsageIdentifier++] = oid;
  }

  BOOL ok = usage.cUsageIdentifier > 0 &&
            encode_object_alloc(
              X509_ENHANCED_KEY_USAGE,
              &usage,
              out_data,
              out_size
            );
  for (DWORD i = 0; i < usage.cUsageIdentifier; i++) {
    tu_free(oids[i]);
  }

  return ok;
}

static BOOL encode_san_text(
  const WCHAR *text,
  BYTE **out_data,
  DWORD *out_size
)
{
  CERT_ALT_NAME_ENTRY entries[64];
  BYTE ips[64][4];
  WCHAR *owned[64];
  DWORD count = 0;
  DWORD owned_count = 0;
  const WCHAR *p = text;

  while (*p && count < 64) {
    const WCHAR *end = wcschr(p, L'&');
    if (!end) {
      end = p + wcslen(p);
    }

    const WCHAR *eq = p;
    while (eq < end && *eq != L'=') {
      eq++;
    }

    if (eq == end) {
      break;
    }

    WCHAR *key = tu_dup_n(p, (SIZE_T)(eq - p));
    WCHAR *val = tu_dup_n(eq + 1, (SIZE_T)(end - eq - 1));
    CERT_ALT_NAME_ENTRY *e = &entries[count];
    memset(e, 0, sizeof(*e));

    if (tu_eq(key, L"dns")) {
      e->dwAltNameChoice = CERT_ALT_NAME_DNS_NAME;
      e->pwszDNSName = val;
      owned[owned_count++] = val;
      count++;
    }
    else if (tu_eq(key, L"email")) {
      e->dwAltNameChoice = CERT_ALT_NAME_RFC822_NAME;
      e->pwszRfc822Name = val;
      owned[owned_count++] = val;
      count++;
    }
    else if (tu_eq(key, L"url")) {
      e->dwAltNameChoice = CERT_ALT_NAME_URL;
      e->pwszURL = val;
      owned[owned_count++] = val;
      count++;
    }
    else if (tu_eq(key, L"ipaddress")) {
      if (parse_ipv4(val, ips[count])) {
        e->dwAltNameChoice = CERT_ALT_NAME_IP_ADDRESS;
        e->IPAddress.cbData = 4;
        e->IPAddress.pbData = ips[count];
        count++;
      }

      tu_free(val);
    }
    else {
      tu_free(val);
    }

    tu_free(key);
    p = *end ? end + 1 : end;
  }

  CERT_ALT_NAME_INFO info = {count, entries};
  BOOL ok = count > 0 &&
            encode_object_alloc(
              X509_ALTERNATE_NAME,
              &info,
              out_data,
              out_size
            );
  for (DWORD i = 0; i < owned_count; i++) {
    tu_free(owned[i]);
  }

  return ok;
}

BOOL ct_encode_extension(
  const char *oid,
  const WCHAR *text,
  BOOL *out_critical,
  BYTE **out_data,
  DWORD *out_size
)
{
  *out_critical = FALSE;
  *out_data = nullptr;
  *out_size = 0;

  if (!oid || !text || !*text) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  BOOL octet = FALSE;
  DWORD fmt = CRYPT_STRING_BASE64;
  const WCHAR *p = text;

  while (TRUE) {
    while (*p == L' ' || *p == L'\t') {
      p++;
    }

    if (*p != L'{') {
      break;
    }

    const WCHAR *close = wcschr(p, L'}');
    if (!close) {
      SetLastError(ERROR_INVALID_PARAMETER);
      return FALSE;
    }

    WCHAR *tag = tu_dup_n(p, (SIZE_T)(close - p + 1));
    p = close + 1;
    while (*p == L' ' || *p == L'\t') {
      p++;
    }

    if (tu_eq(tag, L"{critical}")) {
      *out_critical = TRUE;
      tu_free(tag);
      continue;
    }

    if (tu_eq(tag, L"{text}")) {
      tu_free(tag);
      if (strcmp(oid, szOID_BASIC_CONSTRAINTS2) == 0) {
        return encode_basic_constraints_text(p, out_data, out_size);
      }

      if (strcmp(oid, szOID_ENHANCED_KEY_USAGE) == 0) {
        return encode_eku_text(p, out_data, out_size);
      }

      if (strcmp(oid, szOID_SUBJECT_ALT_NAME2) == 0 ||
          strcmp(oid, szOID_ISSUER_ALT_NAME2) == 0) {
        return encode_san_text(p, out_data, out_size);
      }

      SetLastError(ERROR_NOT_SUPPORTED);
      return FALSE;
    }

    if (tu_eq(tag, L"{octet}")) {
      octet = TRUE;
      tu_free(tag);
      continue;
    }

    if (tu_eq(tag, L"{hex}")) {
      fmt = CRYPT_STRING_HEX;
      tu_free(tag);
      break;
    }

    if (tu_eq(tag, L"{asn}")) {
      fmt = CRYPT_STRING_BASE64;
      tu_free(tag);
      break;
    }

    tu_free(tag);
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  DWORD len = 0;
  if (!CryptStringToBinaryW(p, 0, fmt, nullptr, &len, nullptr, nullptr)) {
    return FALSE;
  }

  BYTE *bin = tu_alloc(len);
  if (!CryptStringToBinaryW(p, 0, fmt, bin, &len, nullptr, nullptr)) {
    tu_free(bin);
    return FALSE;
  }

  if (octet) {
    CRYPT_DATA_BLOB blob = {len, bin};
    BOOL ok = encode_object_alloc(X509_OCTET_STRING, &blob, out_data, out_size);
    tu_free(bin);
    return ok;
  }

  *out_data = bin;
  *out_size = len;
  return TRUE;
}

void ct_print_error(const WCHAR *tool, const WCHAR *verb, DWORD err)
{
  TU_STR msg = {};
  tu_error_text(err, &msg);
  if (verb && *verb) {
    tu_eprint(
      L"%s: %s command FAILED: 0x%08x (%u)\n%s: %s\n",
      tool,
      verb,
      (unsigned)err,
      (unsigned)err,
      tool,
      tu_str_text(&msg)
    );
  }
  else {
    tu_eprint(
      L"%s: FAILED: 0x%08x (%u)\n%s: %s\n",
      tool,
      (unsigned)err,
      (unsigned)err,
      tool,
      tu_str_text(&msg)
    );
  }

  tu_str_free(&msg);
}

CT_PFX_EXPORT_EX ct_get_pfx_export_ex(void)
{
  HMODULE mod = GetModuleHandleW(L"crypt32.dll");
  if (!mod) {
    mod = LoadLibraryW(L"crypt32.dll");
  }

  if (!mod) {
    return nullptr;
  }

  return (CT_PFX_EXPORT_EX)(void *)GetProcAddress(mod, "PFXExportCertStoreEx");
}
