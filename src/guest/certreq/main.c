#include "certtool.h"

#ifndef RPC_S_SERVER_UNAVAILABLE
#define RPC_S_SERVER_UNAVAILABLE 1722L
#endif

typedef struct CR_EXT_ENTRY {
  char *oid;
  TU_STR value;
} CR_EXT_ENTRY;

typedef struct CR_INF {
  WCHAR *subject;
  WCHAR *key_alg;
  WCHAR *hash_alg;
  WCHAR *provider_name;
  WCHAR *key_container;
  WCHAR *friendly_name;
  WCHAR *request_type;
  WCHAR *validity_period;
  DWORD validity_units;
  DWORD key_length;
  DWORD key_spec;
  DWORD key_usage;
  BOOL has_key_usage;
  BOOL machine_keyset;
  BOOL has_machine_keyset;
  BOOL exportable;
  CR_EXT_ENTRY *exts;
  DWORD ext_count;
  DWORD ext_cap;
  char **ekus;
  DWORD eku_count;
  DWORD eku_cap;
} CR_INF;

typedef struct CR_OPTS {
  const WCHAR *verb;
  const WCHAR *args[8];
  int argc;
  BOOL force;
  BOOL quiet;
  BOOL verbose;
  BOOL binary;
  BOOL force_user;
  BOOL force_machine;
  const WCHAR *cert_id;
  const WCHAR *password;
} CR_OPTS;

static const WCHAR kUsage[] =
  L"Usage:\n"
  L"  certreq -new [Options] <PolicyFile.inf> [RequestOutFile]\n"
  L"  certreq -accept [Options] <CertOrChainFile>\n"
  L"  certreq -sign [Options] <InRequestFile> [OutCertFile]\n"
  L"\n"
  L"Options:\n"
  L"  -f                  Force overwrite\n"
  L"  -q                  Quiet mode\n"
  L"  -user               Use CurrentUser store and keys\n"
  L"  -machine            Use LocalMachine store and keys\n"
  L"  -binary             Output binary DER instead of Base64\n"
  L"  -cert <CertId>      Signing certificate id for -sign\n"
  L"  -p <Password>       Password for PFX files\n"
  L"  -v                  Verbose output\n"
  L"  -?                  Display this usage message\n";

static int fail_err(const WCHAR *verb, DWORD err)
{
  TU_STR v = {};
  if (verb && *verb) {
    tu_str_putc(&v, L'-');
    tu_str_puts(&v, verb);
  }

  ct_print_error(L"CertReq", verb ? tu_str_text(&v) : nullptr, err);
  tu_str_free(&v);
  return err ? (int)err : 1;
}

static void inf_free(CR_INF *inf)
{
  tu_free(inf->subject);
  tu_free(inf->key_alg);
  tu_free(inf->hash_alg);
  tu_free(inf->provider_name);
  tu_free(inf->key_container);
  tu_free(inf->friendly_name);
  tu_free(inf->request_type);
  tu_free(inf->validity_period);

  for (DWORD i = 0; i < inf->ext_count; i++) {
    tu_free(inf->exts[i].oid);
    tu_str_free(&inf->exts[i].value);
  }

  tu_free(inf->exts);

  for (DWORD i = 0; i < inf->eku_count; i++) {
    tu_free(inf->ekus[i]);
  }

  tu_free(inf->ekus);
}

static WCHAR *read_text_wide(const WCHAR *path)
{
  BYTE *raw = nullptr;
  DWORD size = 0;
  if (!ct_read_file(path, &raw, &size)) {
    return nullptr;
  }

  if (size >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
    DWORD chars = (size - 2) / 2;
    WCHAR *out = tu_alloc((chars + 1) * sizeof(WCHAR));
    memcpy(out, raw + 2, chars * sizeof(WCHAR));
    tu_free(raw);
    return out;
  }

  const BYTE *start = raw;
  DWORD len = size;
  UINT cp = CP_UTF8;
  if (len >= 3 && start[0] == 0xEF && start[1] == 0xBB && start[2] == 0xBF) {
    start += 3;
    len -= 3;
  }

  int chars = MultiByteToWideChar(cp, 0, (LPCSTR)start, (int)len, nullptr, 0);
  if (chars <= 0 && len > 0) {
    cp = CP_ACP;
    chars = MultiByteToWideChar(cp, 0, (LPCSTR)start, (int)len, nullptr, 0);
  }

  WCHAR *out = tu_alloc(((SIZE_T)chars + 1) * sizeof(WCHAR));
  if (chars > 0) {
    MultiByteToWideChar(cp, 0, (LPCSTR)start, (int)len, out, chars);
  }

  tu_free(raw);
  return out;
}

static WCHAR *trim_and_unquote(const WCHAR *start, const WCHAR *end)
{
  while (start < end && tu_is_space(*start)) {
    start++;
  }

  while (end > start && tu_is_space(end[-1])) {
    end--;
  }

  if (end - start >= 2 && start[0] == L'"' && end[-1] == L'"') {
    start++;
    end--;
  }

  return tu_dup_n(start, (SIZE_T)(end - start));
}

static BOOL parse_bool(const WCHAR *val)
{
  return tu_eq(val, L"true") || tu_eq(val, L"1") || tu_eq(val, L"yes");
}

static char *wide_to_ascii(const WCHAR *w)
{
  SIZE_T len = wcslen(w);
  char *a = tu_alloc(len + 1);
  for (SIZE_T i = 0; i < len; i++) {
    a[i] = (char)(w[i] & 0x7F);
  }

  return a;
}

static void inf_add_eku(CR_INF *inf, const WCHAR *val)
{
  const WCHAR *p = val;
  while (*p && tu_is_space(*p)) {
    p++;
  }

  const WCHAR *end = p;
  while (*end && ((*end >= L'0' && *end <= L'9') || *end == L'.')) {
    end++;
  }

  if (end == p) {
    return;
  }

  WCHAR *w = tu_dup_n(p, (SIZE_T)(end - p));
  if (inf->eku_count == inf->eku_cap) {
    inf->eku_cap = inf->eku_cap ? inf->eku_cap * 2 : 8;
    inf->ekus = tu_realloc(inf->ekus, inf->eku_cap * sizeof(char *));
  }

  inf->ekus[inf->eku_count++] = wide_to_ascii(w);
  tu_free(w);
}

static BOOL parse_inf(const WCHAR *path, CR_INF *inf)
{
  memset(inf, 0, sizeof(*inf));
  inf->key_length = 2048;
  inf->key_spec = 1;
  inf->validity_units = 1;

  WCHAR *text = read_text_wide(path);
  if (!text) {
    return FALSE;
  }

  enum {
    SEC_NONE = 0,
    SEC_NEWREQ = 1,
    SEC_EXT = 2,
    SEC_EKU = 3,
  };

  int section = SEC_NONE;
  const WCHAR *p = text;

  while (*p) {
    const WCHAR *line = p;
    while (*p && *p != L'\r' && *p != L'\n') {
      p++;
    }

    const WCHAR *line_end = p;
    while (*p == L'\r' || *p == L'\n') {
      p++;
    }

    const WCHAR *scan = line;
    BOOL in_quote = FALSE;
    while (scan < line_end) {
      if (*scan == L'"') {
        in_quote = !in_quote;
      }
      else if (*scan == L';' && !in_quote) {
        line_end = scan;
        break;
      }

      scan++;
    }

    while (line < line_end && tu_is_space(*line)) {
      line++;
    }

    while (line_end > line && tu_is_space(line_end[-1])) {
      line_end--;
    }

    if (line >= line_end) {
      continue;
    }

    if (*line == L'[' && line_end[-1] == L']') {
      WCHAR *sec = trim_and_unquote(line + 1, line_end - 1);
      if (tu_eq(sec, L"NewRequest")) {
        section = SEC_NEWREQ;
      }
      else if (tu_eq(sec, L"Extensions")) {
        section = SEC_EXT;
      }
      else if (tu_eq(sec, L"EnhancedKeyUsageExtension")) {
        section = SEC_EKU;
      }
      else {
        section = SEC_NONE;
      }

      tu_free(sec);
      continue;
    }

    const WCHAR *eq = line;
    while (eq < line_end && *eq != L'=') {
      eq++;
    }

    if (eq == line_end) {
      continue;
    }

    WCHAR *key = trim_and_unquote(line, eq);
    WCHAR *val = trim_and_unquote(eq + 1, line_end);

    if (section == SEC_NEWREQ) {
      if (tu_eq(key, L"Subject")) {
        tu_free(inf->subject);
        inf->subject = val;
        val = nullptr;
      }
      else if (tu_eq(key, L"KeyAlgorithm")) {
        tu_free(inf->key_alg);
        inf->key_alg = val;
        val = nullptr;
      }
      else if (tu_eq(key, L"HashAlgorithm")) {
        tu_free(inf->hash_alg);
        inf->hash_alg = val;
        val = nullptr;
      }
      else if (tu_eq(key, L"ProviderName")) {
        tu_free(inf->provider_name);
        inf->provider_name = val;
        val = nullptr;
      }
      else if (tu_eq(key, L"KeyContainer")) {
        tu_free(inf->key_container);
        inf->key_container = val;
        val = nullptr;
      }
      else if (tu_eq(key, L"FriendlyName")) {
        tu_free(inf->friendly_name);
        inf->friendly_name = val;
        val = nullptr;
      }
      else if (tu_eq(key, L"RequestType")) {
        tu_free(inf->request_type);
        inf->request_type = val;
        val = nullptr;
      }
      else if (tu_eq(key, L"ValidityPeriod")) {
        tu_free(inf->validity_period);
        inf->validity_period = val;
        val = nullptr;
      }
      else if (tu_eq(key, L"ValidityPeriodUnits")) {
        DWORD n = 0;
        if (tu_parse_u32(val, &n) && n > 0) {
          inf->validity_units = n;
        }
      }
      else if (tu_eq(key, L"KeyLength")) {
        DWORD n = 0;
        if (tu_parse_u32(val, &n) && n >= 256) {
          inf->key_length = n;
        }
      }
      else if (tu_eq(key, L"KeySpec")) {
        DWORD n = 0;
        if (tu_parse_u32(val, &n)) {
          inf->key_spec = n;
        }
      }
      else if (tu_eq(key, L"KeyUsage")) {
        DWORD n = 0;
        if (tu_parse_number(val, &n)) {
          inf->key_usage = n;
          inf->has_key_usage = TRUE;
        }
      }
      else if (tu_eq(key, L"MachineKeySet")) {
        inf->machine_keyset = parse_bool(val);
        inf->has_machine_keyset = TRUE;
      }
      else if (tu_eq(key, L"Exportable")) {
        inf->exportable = parse_bool(val);
      }
    }
    else if (section == SEC_EXT) {
      if (tu_eq(key, L"_continue_") && inf->ext_count > 0) {
        tu_str_puts(&inf->exts[inf->ext_count - 1].value, val);
      }
      else {
        if (inf->ext_count == inf->ext_cap) {
          inf->ext_cap = inf->ext_cap ? inf->ext_cap * 2 : 8;
          inf->exts = tu_realloc(inf->exts, inf->ext_cap * sizeof(CR_EXT_ENTRY));
        }

        CR_EXT_ENTRY *e = &inf->exts[inf->ext_count++];
        memset(e, 0, sizeof(*e));
        e->oid = wide_to_ascii(key);
        tu_str_puts(&e->value, val);
      }
    }
    else if (section == SEC_EKU) {
      if (tu_eq(key, L"OID")) {
        inf_add_eku(inf, val);
      }
    }

    tu_free(key);
    tu_free(val);
  }

  tu_free(text);
  return TRUE;
}

static WCHAR *make_container_name(void)
{
  BYTE rnd[16];
  BCryptGenRandom(nullptr, rnd, sizeof(rnd), 0x00000002);
  TU_STR s = {};
  tu_str_puts(&s, L"mime-certreq-");
  ct_format_hex(rnd, sizeof(rnd), FALSE, FALSE, &s);
  WCHAR *out = tu_dup(tu_str_text(&s));
  tu_str_free(&s);
  return out;
}

static LPCWSTR resolve_ncrypt_alg(const WCHAR *name)
{
  if (!name || tu_eq(name, L"RSA")) {
    return NCRYPT_RSA_ALGORITHM;
  }

  if (tu_eq(name, L"ECDSA_P256") || tu_eq(name, L"ECDH_P256")) {
    return NCRYPT_ECDSA_P256_ALGORITHM;
  }

  if (tu_eq(name, L"ECDSA_P384") || tu_eq(name, L"ECDH_P384")) {
    return NCRYPT_ECDSA_P384_ALGORITHM;
  }

  return NCRYPT_RSA_ALGORITHM;
}

static LPSTR resolve_sig_oid(const WCHAR *key_alg, const WCHAR *hash_alg)
{
  BOOL ecdsa = key_alg &&
               (tu_eq(key_alg, L"ECDSA_P256") || tu_eq(key_alg, L"ECDSA_P384"));
  if (ecdsa) {
    if (hash_alg && tu_eq(hash_alg, L"SHA384")) {
      return (LPSTR)szOID_ECDSA_SHA384;
    }

    if (hash_alg && tu_eq(hash_alg, L"SHA512")) {
      return (LPSTR)szOID_ECDSA_SHA512;
    }

    if (hash_alg && tu_eq(hash_alg, L"SHA1")) {
      return (LPSTR)szOID_ECDSA_SHA1;
    }

    return (LPSTR)szOID_ECDSA_SHA256;
  }

  if (hash_alg && tu_eq(hash_alg, L"SHA384")) {
    return (LPSTR)szOID_RSA_SHA384RSA;
  }

  if (hash_alg && tu_eq(hash_alg, L"SHA512")) {
    return (LPSTR)szOID_RSA_SHA512RSA;
  }

  if (hash_alg && tu_eq(hash_alg, L"SHA1")) {
    return (LPSTR)szOID_RSA_SHA1RSA;
  }

  return (LPSTR)szOID_RSA_SHA256RSA;
}

static void compute_end_time(
  const SYSTEMTIME *start,
  const WCHAR *period,
  DWORD units,
  SYSTEMTIME *end
)
{
  FILETIME ft = {};
  SystemTimeToFileTime(start, &ft);
  ULARGE_INTEGER ui = {};
  ui.LowPart = ft.dwLowDateTime;
  ui.HighPart = ft.dwHighDateTime;

  ULONGLONG seconds = 365ULL * 86400ULL;
  if (period && tu_eq(period, L"Months")) {
    seconds = 30ULL * 86400ULL;
  }
  else if (period && tu_eq(period, L"Weeks")) {
    seconds = 7ULL * 86400ULL;
  }
  else if (period && tu_eq(period, L"Days")) {
    seconds = 86400ULL;
  }
  else if (period && tu_eq(period, L"Hours")) {
    seconds = 3600ULL;
  }

  ui.QuadPart += seconds * (ULONGLONG)(units ? units : 1) * 10000000ULL;
  ft.dwLowDateTime = ui.LowPart;
  ft.dwHighDateTime = ui.HighPart;
  FileTimeToSystemTime(&ft, end);
}

static BOOL build_extensions(
  const CR_INF *inf,
  CERT_EXTENSION **out_exts,
  DWORD *out_count
)
{
  DWORD cap = inf->ext_count + 4;
  CERT_EXTENSION *list = tu_alloc(cap * sizeof(CERT_EXTENSION));
  DWORD count = 0;

  if (inf->has_key_usage) {
    BYTE ku_bytes[2];
    ku_bytes[0] = (BYTE)(inf->key_usage & 0xFF);
    ku_bytes[1] = (BYTE)((inf->key_usage >> 8) & 0xFF);
    CRYPT_BIT_BLOB bits = {};
    bits.cbData = ku_bytes[1] ? 2 : 1;
    bits.pbData = ku_bytes;
    BYTE *enc = nullptr;
    DWORD enc_len = 0;
    if (CryptEncodeObjectEx(
          X509_ASN_ENCODING,
          X509_KEY_USAGE,
          &bits,
          CRYPT_ENCODE_ALLOC_FLAG,
          nullptr,
          &enc,
          &enc_len
        )) {
      list[count].pszObjId = (LPSTR)szOID_KEY_USAGE;
      list[count].fCritical = TRUE;
      list[count].Value.cbData = enc_len;
      list[count].Value.pbData = tu_alloc(enc_len);
      memcpy(list[count].Value.pbData, enc, enc_len);
      LocalFree(enc);
      count++;
    }
  }

  if (inf->eku_count > 0) {
    CERT_ENHKEY_USAGE usage = {inf->eku_count, inf->ekus};
    BYTE *enc = nullptr;
    DWORD enc_len = 0;
    if (CryptEncodeObjectEx(
          X509_ASN_ENCODING,
          X509_ENHANCED_KEY_USAGE,
          &usage,
          CRYPT_ENCODE_ALLOC_FLAG,
          nullptr,
          &enc,
          &enc_len
        )) {
      list[count].pszObjId = (LPSTR)szOID_ENHANCED_KEY_USAGE;
      list[count].fCritical = FALSE;
      list[count].Value.cbData = enc_len;
      list[count].Value.pbData = tu_alloc(enc_len);
      memcpy(list[count].Value.pbData, enc, enc_len);
      LocalFree(enc);
      count++;
    }
  }

  for (DWORD i = 0; i < inf->ext_count; i++) {
    BOOL crit = FALSE;
    BYTE *data = nullptr;
    DWORD size = 0;
    if (!ct_encode_extension(
          inf->exts[i].oid,
          tu_str_text((TU_STR *)&inf->exts[i].value),
          &crit,
          &data,
          &size
        )) {
      for (DWORD j = 0; j < count; j++) {
        tu_free(list[j].Value.pbData);
      }

      tu_free(list);
      return FALSE;
    }

    list[count].pszObjId = inf->exts[i].oid;
    list[count].fCritical = crit;
    list[count].Value.cbData = size;
    list[count].Value.pbData = data;
    count++;
  }

  *out_exts = list;
  *out_count = count;
  return TRUE;
}

static void free_extensions(CERT_EXTENSION *exts, DWORD count)
{
  for (DWORD i = 0; i < count; i++) {
    tu_free(exts[i].Value.pbData);
  }

  tu_free(exts);
}

static BOOL write_cert_or_req(
  const WCHAR *path,
  const BYTE *der,
  DWORD der_size,
  DWORD pem_type,
  BOOL binary,
  BOOL force
)
{
  if (binary) {
    return ct_write_file(path, der, der_size, force);
  }

  DWORD chars = 0;
  if (!CryptBinaryToStringA(der, der_size, pem_type, nullptr, &chars)) {
    return FALSE;
  }

  char *text = tu_alloc(chars + 1);
  if (!CryptBinaryToStringA(der, der_size, pem_type, text, &chars)) {
    DWORD err = GetLastError();
    tu_free(text);
    SetLastError(err);
    return FALSE;
  }

  BOOL ok = ct_write_file(path, (const BYTE *)text, chars, force);
  DWORD err = ok ? ERROR_SUCCESS : GetLastError();
  tu_free(text);
  if (!ok) {
    SetLastError(err);
  }

  return ok;
}

static int cmd_new(const CR_OPTS *o)
{
  if (o->argc < 1) {
    tu_eprint(L"Expected policy .inf file.\n");
    return fail_err(L"new", ERROR_INVALID_PARAMETER);
  }

  const WCHAR *inf_path = o->args[0];
  const WCHAR *out_path = o->argc >= 2 ? o->args[1] : nullptr;

  CR_INF inf = {};
  if (!parse_inf(inf_path, &inf)) {
    return fail_err(L"new", GetLastError());
  }

  BOOL is_cert = inf.request_type && tu_eq(inf.request_type, L"Cert");
  if (!is_cert && !out_path) {
    inf_free(&inf);
    tu_eprint(L"Expected output request file.\n");
    return fail_err(L"new", ERROR_INVALID_PARAMETER);
  }

  BOOL machine = inf.has_machine_keyset ? inf.machine_keyset : FALSE;
  if (o->force_machine) {
    machine = TRUE;
  }
  else if (o->force_user) {
    machine = FALSE;
  }

  DWORD store_loc = machine
    ? CERT_SYSTEM_STORE_LOCAL_MACHINE
    : CERT_SYSTEM_STORE_CURRENT_USER;

  const WCHAR *subject_str = inf.subject ? inf.subject : L"CN=localhost";
  DWORD name_len = 0;
  if (!CertStrToNameW(
        X509_ASN_ENCODING,
        subject_str,
        CERT_X500_NAME_STR,
        nullptr,
        nullptr,
        &name_len,
        nullptr
      )) {
    DWORD err = GetLastError();
    inf_free(&inf);
    return fail_err(L"new", err);
  }

  BYTE *name_buf = tu_alloc(name_len);
  if (!CertStrToNameW(
        X509_ASN_ENCODING,
        subject_str,
        CERT_X500_NAME_STR,
        nullptr,
        name_buf,
        &name_len,
        nullptr
      )) {
    DWORD err = GetLastError();
    tu_free(name_buf);
    inf_free(&inf);
    return fail_err(L"new", err);
  }

  CERT_NAME_BLOB subject_blob = {name_len, name_buf};

  CERT_EXTENSION *exts = nullptr;
  DWORD ext_count = 0;
  if (!build_extensions(&inf, &exts, &ext_count)) {
    DWORD err = GetLastError();
    tu_free(name_buf);
    inf_free(&inf);
    return fail_err(L"new", err);
  }

  LPCWSTR prov_name = MS_KEY_STORAGE_PROVIDER;
  LPCWSTR alg_name = resolve_ncrypt_alg(inf.key_alg);
  WCHAR *container = inf.key_container
    ? tu_dup(inf.key_container)
    : make_container_name();

  NCRYPT_PROV_HANDLE prov = 0;
  SECURITY_STATUS st = NCryptOpenStorageProvider(&prov, prov_name, 0);
  if (st != 0) {
    free_extensions(exts, ext_count);
    tu_free(container);
    tu_free(name_buf);
    inf_free(&inf);
    return fail_err(L"new", (DWORD)st);
  }

  DWORD key_flags = NCRYPT_OVERWRITE_KEY_FLAG;
  if (machine) {
    key_flags |= NCRYPT_MACHINE_KEY_FLAG;
  }

  NCRYPT_KEY_HANDLE key = 0;
  st = NCryptCreatePersistedKey(prov, &key, alg_name, container, 0, key_flags);
  if (st == 0 && tu_eq(alg_name, NCRYPT_RSA_ALGORITHM)) {
    DWORD bits = inf.key_length ? inf.key_length : 2048;
    st = NCryptSetProperty(
      key,
      NCRYPT_LENGTH_PROPERTY,
      (PBYTE)&bits,
      sizeof(bits),
      0
    );
  }

  if (st == 0 && inf.exportable) {
    DWORD policy = NCRYPT_ALLOW_EXPORT_FLAG | NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG;
    st = NCryptSetProperty(
      key,
      NCRYPT_EXPORT_POLICY_PROPERTY,
      (PBYTE)&policy,
      sizeof(policy),
      0
    );
  }

  if (st == 0) {
    st = NCryptFinalizeKey(key, 0);
  }

  if (st != 0) {
    if (key) {
      NCryptFreeObject(key);
    }

    NCryptFreeObject(prov);
    free_extensions(exts, ext_count);
    tu_free(container);
    tu_free(name_buf);
    inf_free(&inf);
    return fail_err(L"new", (DWORD)st);
  }

  CRYPT_KEY_PROV_INFO kpi = {};
  kpi.pwszContainerName = container;
  kpi.pwszProvName = (LPWSTR)prov_name;
  kpi.dwProvType = 0;
  kpi.dwFlags = machine ? CRYPT_MACHINE_KEYSET : 0;
  kpi.dwKeySpec = 0;

  CRYPT_ALGORITHM_IDENTIFIER sig_alg = {};
  sig_alg.pszObjId = resolve_sig_oid(inf.key_alg, inf.hash_alg);

  SYSTEMTIME start_time = {};
  SYSTEMTIME end_time = {};
  GetSystemTime(&start_time);
  compute_end_time(&start_time, inf.validity_period, inf.validity_units, &end_time);

  CERT_EXTENSIONS cert_exts = {ext_count, exts};
  DWORD err = ERROR_SUCCESS;

  if (is_cert) {
    PCCERT_CONTEXT cert = CertCreateSelfSignCertificate(
      (ULONG_PTR)key,
      &subject_blob,
      0,
      &kpi,
      &sig_alg,
      &start_time,
      &end_time,
      ext_count ? &cert_exts : nullptr
    );
    if (!cert) {
      err = GetLastError();
    }
    else {
      if (inf.friendly_name && *inf.friendly_name) {
        CRYPT_DATA_BLOB fn = {
          (DWORD)((wcslen(inf.friendly_name) + 1) * sizeof(WCHAR)),
          (BYTE *)inf.friendly_name,
        };
        CertSetCertificateContextProperty(cert, CERT_FRIENDLY_NAME_PROP_ID, 0, &fn);
      }

      HCERTSTORE my = ct_open_system_store(store_loc, L"MY", FALSE, FALSE);
      if (!my || !CertAddCertificateContextToStore(
                   my,
                   cert,
                   CERT_STORE_ADD_REPLACE_EXISTING,
                   nullptr
                 )) {
        err = GetLastError();
      }

      if (my) {
        CertCloseStore(my, 0);
      }

      if (err == ERROR_SUCCESS && out_path) {
        if (!write_cert_or_req(
              out_path,
              cert->pbCertEncoded,
              cert->cbCertEncoded,
              CRYPT_STRING_BASE64HEADER,
              o->binary,
              o->force
            )) {
          err = GetLastError();
        }
      }

      CertFreeCertificateContext(cert);
    }
  }
  else {
    DWORD pub_len = 0;
    if (!CryptExportPublicKeyInfoEx(
          (ULONG_PTR)key,
          CERT_NCRYPT_KEY_SPEC,
          X509_ASN_ENCODING,
          nullptr,
          0,
          nullptr,
          nullptr,
          &pub_len
        )) {
      err = GetLastError();
    }
    else {
      CERT_PUBLIC_KEY_INFO *pub = tu_alloc(pub_len);
      if (!CryptExportPublicKeyInfoEx(
            (ULONG_PTR)key,
            CERT_NCRYPT_KEY_SPEC,
            X509_ASN_ENCODING,
            nullptr,
            0,
            nullptr,
            pub,
            &pub_len
          )) {
        err = GetLastError();
      }
      else {
        CT_CERT_REQUEST_INFO req = {};
        req.dwVersion = CERT_REQUEST_V1;
        req.Subject = subject_blob;
        req.SubjectPublicKeyInfo = *pub;

        CRYPT_ATTRIBUTE attr = {};
        CRYPT_ATTR_BLOB attr_val = {};
        BYTE *ext_der = nullptr;
        DWORD ext_der_len = 0;
        if (ext_count > 0 &&
            CryptEncodeObjectEx(
              X509_ASN_ENCODING,
              X509_EXTENSIONS,
              &cert_exts,
              CRYPT_ENCODE_ALLOC_FLAG,
              nullptr,
              &ext_der,
              &ext_der_len
            )) {
          attr_val.cbData = ext_der_len;
          attr_val.pbData = ext_der;
          attr.pszObjId = (LPSTR)szOID_RSA_certExtensions;
          attr.cValue = 1;
          attr.rgValue = &attr_val;
          req.cAttribute = 1;
          req.rgAttribute = &attr;
        }

        DWORD req_der_len = 0;
        if (!CryptSignAndEncodeCertificate(
              (ULONG_PTR)key,
              CERT_NCRYPT_KEY_SPEC,
              X509_ASN_ENCODING,
              X509_CERT_REQUEST_TO_BE_SIGNED,
              &req,
              &sig_alg,
              nullptr,
              nullptr,
              &req_der_len
            )) {
          err = GetLastError();
        }
        else {
          BYTE *req_der = tu_alloc(req_der_len);
          if (!CryptSignAndEncodeCertificate(
                (ULONG_PTR)key,
                CERT_NCRYPT_KEY_SPEC,
                X509_ASN_ENCODING,
                X509_CERT_REQUEST_TO_BE_SIGNED,
                &req,
                &sig_alg,
                nullptr,
                req_der,
                &req_der_len
              )) {
            err = GetLastError();
          }
          else if (!write_cert_or_req(
                     out_path,
                     req_der,
                     req_der_len,
                     CRYPT_STRING_BASE64REQUESTHEADER,
                     o->binary,
                     o->force
                   )) {
            err = GetLastError();
          }
          else {
            PCCERT_CONTEXT pending = CertCreateSelfSignCertificate(
              (ULONG_PTR)key,
              &subject_blob,
              0,
              &kpi,
              &sig_alg,
              &start_time,
              &end_time,
              nullptr
            );
            if (pending) {
              if (inf.friendly_name && *inf.friendly_name) {
                CRYPT_DATA_BLOB fn = {
                  (DWORD)((wcslen(inf.friendly_name) + 1) * sizeof(WCHAR)),
                  (BYTE *)inf.friendly_name,
                };
                CertSetCertificateContextProperty(
                  pending,
                  CERT_FRIENDLY_NAME_PROP_ID,
                  0,
                  &fn
                );
              }

              HCERTSTORE req_store = ct_open_system_store(
                store_loc,
                L"REQUEST",
                FALSE,
                FALSE
              );
              if (req_store) {
                CertAddCertificateContextToStore(
                  req_store,
                  pending,
                  CERT_STORE_ADD_REPLACE_EXISTING,
                  nullptr
                );
                CertCloseStore(req_store, 0);
              }

              CertFreeCertificateContext(pending);
            }
          }

          tu_free(req_der);
        }

        if (ext_der) {
          LocalFree(ext_der);
        }
      }

      tu_free(pub);
    }
  }

  NCryptFreeObject(key);
  NCryptFreeObject(prov);
  free_extensions(exts, ext_count);
  tu_free(container);
  tu_free(name_buf);
  inf_free(&inf);

  if (err != ERROR_SUCCESS) {
    return fail_err(L"new", err);
  }

  if (!o->quiet) {
    if (is_cert) {
      tu_print(L"Certificate created and installed in %s\\MY.\n", ct_location_name(store_loc));
    }
    else {
      tu_print(L"Certificate request written to %s.\n", out_path);
    }
  }

  return 0;
}

static BOOL match_pending_request(
  DWORD location,
  PCCERT_CONTEXT target,
  DWORD *out_matched_location
)
{
  HCERTSTORE req = ct_open_system_store(location, L"REQUEST", FALSE, TRUE);
  if (!req) {
    return FALSE;
  }

  BOOL found = FALSE;
  for (PCCERT_CONTEXT p = CertEnumCertificatesInStore(req, nullptr);
       p;
       p = CertEnumCertificatesInStore(req, p)) {
    if (!CertComparePublicKeyInfo(
          X509_ASN_ENCODING,
          &p->pCertInfo->SubjectPublicKeyInfo,
          &target->pCertInfo->SubjectPublicKeyInfo
        )) {
      continue;
    }

    DWORD kp_cb = 0;
    if (CertGetCertificateContextProperty(
          p,
          CERT_KEY_PROV_INFO_PROP_ID,
          nullptr,
          &kp_cb
        ) &&
        kp_cb > 0) {
      BYTE *kp = tu_alloc(kp_cb);
      if (CertGetCertificateContextProperty(
            p,
            CERT_KEY_PROV_INFO_PROP_ID,
            kp,
            &kp_cb
          )) {
        CertSetCertificateContextProperty(
          target,
          CERT_KEY_PROV_INFO_PROP_ID,
          0,
          kp
        );
      }

      tu_free(kp);
    }

    DWORD fn_cb = 0;
    if (CertGetCertificateContextProperty(
          p,
          CERT_FRIENDLY_NAME_PROP_ID,
          nullptr,
          &fn_cb
        ) &&
        fn_cb > 0) {
      BYTE *fn = tu_alloc(fn_cb);
      if (CertGetCertificateContextProperty(
            p,
            CERT_FRIENDLY_NAME_PROP_ID,
            fn,
            &fn_cb
          )) {
        CRYPT_DATA_BLOB blob = {fn_cb, fn};
        CertSetCertificateContextProperty(
          target,
          CERT_FRIENDLY_NAME_PROP_ID,
          0,
          &blob
        );
      }

      tu_free(fn);
    }

    PCCERT_CONTEXT dup = CertDuplicateCertificateContext(p);
    CertFreeCertificateContext(p);
    CertDeleteCertificateFromStore(dup);
    found = TRUE;
    if (out_matched_location) {
      *out_matched_location = location;
    }

    break;
  }

  CertCloseStore(req, 0);
  return found;
}

static int cmd_accept(const CR_OPTS *o)
{
  if (o->argc < 1) {
    tu_eprint(L"Expected certificate or response file.\n");
    return fail_err(L"accept", ERROR_INVALID_PARAMETER);
  }

  HCERTSTORE src = nullptr;
  if (!ct_load_store_from_file(o->args[0], o->password, 0, &src, nullptr)) {
    return fail_err(L"accept", GetLastError());
  }

  DWORD default_loc = o->force_machine
    ? CERT_SYSTEM_STORE_LOCAL_MACHINE
    : CERT_SYSTEM_STORE_CURRENT_USER;

  DWORD total_certs = 0;
  for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(src, nullptr);
       c;
       c = CertEnumCertificatesInStore(src, c)) {
    total_certs++;
  }

  if (total_certs == 0) {
    CertCloseStore(src, 0);
    return fail_err(L"accept", (DWORD)CRYPT_E_NOT_FOUND);
  }

  DWORD installed = 0;
  DWORD err = ERROR_SUCCESS;

  for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(src, nullptr);
       c;
       c = CertEnumCertificatesInStore(src, c)) {
    DWORD loc = default_loc;
    BOOL matched_req = FALSE;

    if (!o->force_machine) {
      matched_req = match_pending_request(
        CERT_SYSTEM_STORE_CURRENT_USER,
        c,
        &loc
      );
    }

    if (!matched_req && !o->force_user) {
      matched_req = match_pending_request(
        CERT_SYSTEM_STORE_LOCAL_MACHINE,
        c,
        &loc
      );
    }

    const WCHAR *target_name = L"MY";
    if (!matched_req && !ct_cert_has_private_key(c) && total_certs > 1) {
      if (ct_cert_is_self_signed(c)) {
        target_name = L"ROOT";
      }
      else if (ct_cert_is_ca(c)) {
        target_name = L"CA";
      }
    }

    HCERTSTORE dst = ct_open_system_store(loc, target_name, FALSE, FALSE);
    if (!dst || !CertAddCertificateContextToStore(
                  dst,
                  c,
                  CERT_STORE_ADD_REPLACE_EXISTING,
                  nullptr
                )) {
      err = GetLastError();
      if (dst) {
        CertCloseStore(dst, 0);
      }

      CertFreeCertificateContext(c);
      break;
    }

    if (!o->quiet) {
      WCHAR *name = ct_cert_simple_name(c, FALSE);
      tu_print(
        L"Certificate \"%s\" installed in %s\\%s.\n",
        name,
        ct_location_name(loc),
        target_name
      );
      tu_free(name);
    }

    CertCloseStore(dst, 0);
    installed++;
  }

  CertCloseStore(src, 0);
  if (err != ERROR_SUCCESS) {
    return fail_err(L"accept", err);
  }

  if (installed == 0) {
    return fail_err(L"accept", (DWORD)CRYPT_E_NOT_FOUND);
  }

  return 0;
}

static int cmd_sign(const CR_OPTS *o)
{
  if (o->argc < 2 || !o->cert_id) {
    tu_eprint(L"Expected -cert <CertId> <InRequestFile> <OutCertFile>.\n");
    return fail_err(L"sign", ERROR_INVALID_PARAMETER);
  }

  DWORD loc = o->force_machine
    ? CERT_SYSTEM_STORE_LOCAL_MACHINE
    : CERT_SYSTEM_STORE_CURRENT_USER;

  HCERTSTORE my = ct_open_system_store(loc, L"MY", TRUE, TRUE);
  if (!my) {
    return fail_err(L"sign", GetLastError());
  }

  PCCERT_CONTEXT issuer = nullptr;
  DWORD idx = 0;
  for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(my, nullptr);
       c;
       c = CertEnumCertificatesInStore(my, c), idx++) {
    if (ct_cert_matches_id(c, idx, o->cert_id)) {
      issuer = CertDuplicateCertificateContext(c);
      CertFreeCertificateContext(c);
      break;
    }
  }

  CertCloseStore(my, 0);
  if (!issuer) {
    return fail_err(L"sign", (DWORD)CRYPT_E_NOT_FOUND);
  }

  BYTE *raw = nullptr;
  DWORD raw_size = 0;
  if (!ct_read_file(o->args[0], &raw, &raw_size)) {
    DWORD err = GetLastError();
    CertFreeCertificateContext(issuer);
    return fail_err(L"sign", err);
  }

  BYTE *der = nullptr;
  DWORD der_size = 0;
  BOOL decoded = ct_decode_pem_or_der(raw, raw_size, &der, &der_size, nullptr);
  tu_free(raw);
  if (!decoded) {
    DWORD err = GetLastError();
    CertFreeCertificateContext(issuer);
    return fail_err(L"sign", err);
  }

  CERT_SIGNED_CONTENT_INFO *signed_info = nullptr;
  DWORD signed_len = 0;
  CT_CERT_REQUEST_INFO *req = nullptr;
  DWORD req_len = 0;
  BOOL ok = CryptDecodeObjectEx(
              X509_ASN_ENCODING,
              X509_CERT,
              der,
              der_size,
              CRYPT_DECODE_ALLOC_FLAG,
              nullptr,
              &signed_info,
              &signed_len
            ) &&
            CryptDecodeObjectEx(
              X509_ASN_ENCODING,
              X509_CERT_REQUEST_TO_BE_SIGNED,
              signed_info->ToBeSigned.pbData,
              signed_info->ToBeSigned.cbData,
              CRYPT_DECODE_ALLOC_FLAG,
              nullptr,
              &req,
              &req_len
            );
  tu_free(der);
  if (!ok) {
    DWORD err = GetLastError();
    if (signed_info) {
      LocalFree(signed_info);
    }

    CertFreeCertificateContext(issuer);
    return fail_err(L"sign", err);
  }

  HCRYPTPROV_OR_NCRYPT_KEY_HANDLE hkey = 0;
  DWORD key_spec = 0;
  BOOL free_key = FALSE;
  if (!CryptAcquireCertificatePrivateKey(
        issuer,
        CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG,
        nullptr,
        &hkey,
        &key_spec,
        &free_key
      )) {
    DWORD err = GetLastError();
    LocalFree(req);
    LocalFree(signed_info);
    CertFreeCertificateContext(issuer);
    return fail_err(L"sign", err);
  }

  BYTE serial[16];
  BCryptGenRandom(nullptr, serial, sizeof(serial), 0x00000002);
  serial[15] &= 0x7F;
  if (serial[15] == 0) {
    serial[15] = 1;
  }

  SYSTEMTIME st_now = {};
  SYSTEMTIME st_end = {};
  GetSystemTime(&st_now);
  compute_end_time(&st_now, L"Years", 1, &st_end);

  CERT_INFO ci = {};
  ci.dwVersion = 2;
  ci.SerialNumber.cbData = sizeof(serial);
  ci.SerialNumber.pbData = serial;
  ci.SignatureAlgorithm = issuer->pCertInfo->SignatureAlgorithm;
  ci.Issuer = issuer->pCertInfo->Subject;
  SystemTimeToFileTime(&st_now, &ci.NotBefore);
  SystemTimeToFileTime(&st_end, &ci.NotAfter);
  ci.Subject = req->Subject;
  ci.SubjectPublicKeyInfo = req->SubjectPublicKeyInfo;

  DWORD cert_len = 0;
  DWORD err = ERROR_SUCCESS;
  if (!CryptSignAndEncodeCertificate(
        hkey,
        key_spec,
        X509_ASN_ENCODING,
        X509_CERT_TO_BE_SIGNED,
        &ci,
        &ci.SignatureAlgorithm,
        nullptr,
        nullptr,
        &cert_len
      )) {
    err = GetLastError();
  }
  else {
    BYTE *cert_der = tu_alloc(cert_len);
    if (!CryptSignAndEncodeCertificate(
          hkey,
          key_spec,
          X509_ASN_ENCODING,
          X509_CERT_TO_BE_SIGNED,
          &ci,
          &ci.SignatureAlgorithm,
          nullptr,
          cert_der,
          &cert_len
        )) {
      err = GetLastError();
    }
    else if (!write_cert_or_req(
               o->args[1],
               cert_der,
               cert_len,
               CRYPT_STRING_BASE64HEADER,
               o->binary,
               o->force
             )) {
      err = GetLastError();
    }

    tu_free(cert_der);
  }

  if (free_key) {
    if (key_spec == CERT_NCRYPT_KEY_SPEC) {
      NCryptFreeObject((NCRYPT_HANDLE)hkey);
    }
    else {
      typedef BOOL(WINAPI *PFN_RELEASE)(ULONG_PTR, DWORD);
      HMODULE adv = GetModuleHandleW(L"advapi32.dll");
      PFN_RELEASE rel = adv
        ? (PFN_RELEASE)(void *)GetProcAddress(adv, "CryptReleaseContext")
        : nullptr;
      if (rel) {
        rel(hkey, 0);
      }
    }
  }

  LocalFree(req);
  LocalFree(signed_info);
  CertFreeCertificateContext(issuer);

  if (err != ERROR_SUCCESS) {
    return fail_err(L"sign", err);
  }

  if (!o->quiet) {
    tu_print(L"Signed certificate written to %s.\n", o->args[1]);
  }

  return 0;
}

int tool_main(void)
{
  if (tu_argc <= 1) {
    tu_print(L"%s", kUsage);
    return 0;
  }

  CR_OPTS o = {};
  for (int i = 1; i < tu_argc; i++) {
    const WCHAR *a = tu_argv[i];
    if (ct_switch_eq(a, L"?") || ct_switch_eq(a, L"help") ||
        ct_switch_eq(a, L"h")) {
      tu_print(L"%s", kUsage);
      return 0;
    }
    else if (ct_switch_eq(a, L"f")) {
      o.force = TRUE;
    }
    else if (ct_switch_eq(a, L"q")) {
      o.quiet = TRUE;
    }
    else if (ct_switch_eq(a, L"v")) {
      o.verbose = TRUE;
    }
    else if (ct_switch_eq(a, L"binary")) {
      o.binary = TRUE;
    }
    else if (ct_switch_eq(a, L"user")) {
      o.force_user = TRUE;
    }
    else if (ct_switch_eq(a, L"machine")) {
      o.force_machine = TRUE;
    }
    else if (ct_switch_eq(a, L"cert")) {
      if (i + 1 < tu_argc) {
        o.cert_id = tu_argv[++i];
      }
    }
    else if (ct_switch_eq(a, L"p")) {
      if (i + 1 < tu_argc) {
        o.password = tu_argv[++i];
      }
    }
    else if (ct_switch_eq(a, L"config") || ct_switch_eq(a, L"attrib") ||
             ct_switch_eq(a, L"username") || ct_switch_eq(a, L"policyserver")) {
      if (i + 1 < tu_argc) {
        i++;
      }
    }
    else if (ct_is_switch(a) && !o.verb) {
      o.verb = a + 1;
    }
    else if (o.argc < (int)TU_ARRAY(o.args)) {
      o.args[o.argc++] = a;
    }
  }

  if (!o.verb) {
    tu_print(L"%s", kUsage);
    return 0;
  }

  if (tu_eq(o.verb, L"new")) {
    return cmd_new(&o);
  }

  if (tu_eq(o.verb, L"accept")) {
    return cmd_accept(&o);
  }

  if (tu_eq(o.verb, L"sign")) {
    return cmd_sign(&o);
  }

  if (tu_eq(o.verb, L"submit") || tu_eq(o.verb, L"retrieve") ||
      tu_eq(o.verb, L"enroll") || tu_eq(o.verb, L"policy")) {
    tu_eprint(L"CertReq: No Certification Authority is configured.\n");
    return fail_err(o.verb, RPC_S_SERVER_UNAVAILABLE);
  }

  tu_eprint(L"CertReq: Unknown verb: -%s\n", o.verb);
  return fail_err(o.verb, ERROR_INVALID_PARAMETER);
}
