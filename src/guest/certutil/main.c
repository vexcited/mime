#include "certtool.h"

typedef struct CU_OPTS {
  DWORD location;
  BOOL force;
  BOOL verbose;
  BOOL url_fetch;
  BOOL no_root;
  BOOL silent;
  const WCHAR *password;
  const WCHAR *verb;
  const WCHAR *args[16];
  int argc;
} CU_OPTS;

static const WCHAR kUsage[] =
  L"Usage:\n"
  L"  certutil [Options] -addstore <StoreName> <InFile>\n"
  L"  certutil [Options] -delstore <StoreName> <CertId>\n"
  L"  certutil [Options] -store [StoreName [CertId [OutFile]]]\n"
  L"  certutil [Options] -viewstore [StoreName [CertId [OutFile]]]\n"
  L"  certutil [Options] -verifystore <StoreName> [CertId]\n"
  L"  certutil [Options] -verify <CertFile> [CACertFile]\n"
  L"  certutil [Options] -importpfx [StoreName] <InFile> [Flags]\n"
  L"  certutil [Options] -exportpfx <StoreName> <CertId> <OutFile> [Flags]\n"
  L"  certutil [Options] -importcert <InFile>\n"
  L"  certutil [Options] -repairstore <StoreName> <CertId>\n"
  L"  certutil [Options] -dump <File>\n"
  L"  certutil [Options] -encode <InFile> <OutFile>\n"
  L"  certutil [Options] -decode <InFile> <OutFile>\n"
  L"  certutil [Options] -encodehex <InFile> <OutFile> [Type]\n"
  L"  certutil [Options] -decodehex <InFile> <OutFile> [Type]\n"
  L"  certutil [Options] -hashfile <InFile> [HashAlgorithm]\n"
  L"  certutil [Options] -error <ErrorCode>\n"
  L"\n"
  L"Options:\n"
  L"  -f                  Force overwrite\n"
  L"  -user               Use the HKEY_CURRENT_USER store\n"
  L"  -enterprise         Use the LocalMachine Enterprise store\n"
  L"  -grouppolicy        Use the Group Policy store\n"
  L"  -p <Password>       Specify PFX password\n"
  L"  -v                  Verbose output\n"
  L"  -urlfetch           Fetch AIA and CRL URLs during verification\n"
  L"  -?                  Display this usage message\n";

static int done_ok(const WCHAR *verb)
{
  if (verb && *verb) {
    tu_print(L"CertUtil: -%s command completed successfully.\n", verb);
  }
  else {
    tu_print(L"CertUtil: command completed successfully.\n");
  }

  return 0;
}

static int fail_err(const WCHAR *verb, DWORD err)
{
  TU_STR v = {};
  if (verb && *verb) {
    tu_str_putc(&v, L'-');
    tu_str_puts(&v, verb);
  }

  ct_print_error(L"CertUtil", verb ? tu_str_text(&v) : nullptr, err);
  tu_str_free(&v);
  return err ? (int)err : 1;
}

static BOOL WINAPI enum_store_cb(
  const void *store_ptr,
  DWORD flags,
  PCERT_SYSTEM_STORE_INFO info,
  void *reserved,
  void *arg
)
{
  (void)flags;
  (void)info;
  (void)reserved;
  DWORD *count = arg;
  const WCHAR *name = store_ptr;
  tu_print(L"  %s\n", name ? name : L"");
  (*count)++;
  return TRUE;
}

static int cmd_addstore(const CU_OPTS *o)
{
  if (o->argc < 2) {
    tu_eprint(L"Expected store name and input file.\n");
    return fail_err(L"addstore", ERROR_INVALID_PARAMETER);
  }

  const WCHAR *store_name = o->args[0];
  const WCHAR *file = o->args[1];

  HCERTSTORE src = nullptr;
  int kind = CT_KIND_UNKNOWN;
  if (!ct_load_store_from_file(file, o->password, 0, &src, &kind)) {
    return fail_err(L"addstore", GetLastError());
  }

  HCERTSTORE dst = ct_open_system_store(o->location, store_name, FALSE, FALSE);
  if (!dst) {
    DWORD err = GetLastError();
    CertCloseStore(src, 0);
    return fail_err(L"addstore", err);
  }

  DWORD disp = CERT_STORE_ADD_REPLACE_EXISTING;
  DWORD added_certs = 0;
  DWORD added_crls = 0;
  DWORD last_err = ERROR_SUCCESS;

  for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(src, nullptr);
       c;
       c = CertEnumCertificatesInStore(src, c)) {
    WCHAR *name = ct_cert_simple_name(c, FALSE);
    if (CertAddCertificateContextToStore(dst, c, disp, nullptr)) {
      tu_print(L"Certificate \"%s\" added to store.\n", name);
      added_certs++;
    }
    else {
      last_err = GetLastError();
      tu_free(name);
      CertFreeCertificateContext(c);
      break;
    }

    tu_free(name);
  }

  if (last_err == ERROR_SUCCESS) {
    for (PCCRL_CONTEXT r = CertEnumCRLsInStore(src, nullptr);
         r;
         r = CertEnumCRLsInStore(src, r)) {
      if (CertAddCRLContextToStore(dst, r, disp, nullptr)) {
        tu_print(L"CRL added to store.\n");
        added_crls++;
      }
      else {
        last_err = GetLastError();
        CertFreeCRLContext(r);
        break;
      }
    }
  }

  CertCloseStore(dst, 0);
  CertCloseStore(src, 0);

  if (last_err != ERROR_SUCCESS) {
    return fail_err(L"addstore", last_err);
  }

  if (added_certs == 0 && added_crls == 0) {
    return fail_err(L"addstore", (DWORD)CRYPT_E_NOT_FOUND);
  }

  return done_ok(L"addstore");
}

static int cmd_delstore(const CU_OPTS *o)
{
  if (o->argc < 2) {
    tu_eprint(L"Expected store name and certificate id.\n");
    return fail_err(L"delstore", ERROR_INVALID_PARAMETER);
  }

  const WCHAR *store_name = o->args[0];
  const WCHAR *cert_id = o->args[1];

  HCERTSTORE store = ct_open_system_store(o->location, store_name, FALSE, TRUE);
  if (!store) {
    return fail_err(L"delstore", GetLastError());
  }

  DWORD idx = 0;
  DWORD deleted = 0;
  DWORD last_err = ERROR_SUCCESS;

  PCCERT_CONTEXT *matches = nullptr;
  DWORD match_count = 0;
  DWORD match_cap = 0;

  for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(store, nullptr);
       c;
       c = CertEnumCertificatesInStore(store, c), idx++) {
    if (ct_cert_matches_id(c, idx, cert_id)) {
      if (match_count == match_cap) {
        match_cap = match_cap ? match_cap * 2 : 8;
        matches = tu_realloc(matches, match_cap * sizeof(PCCERT_CONTEXT));
      }

      matches[match_count++] = CertDuplicateCertificateContext(c);
    }
  }

  for (DWORD i = 0; i < match_count; i++) {
    WCHAR *name = ct_cert_simple_name(matches[i], FALSE);
    tu_print(L"Deleting Certificate %u: %s\n", (unsigned)i, name);
    tu_free(name);

    if (CertDeleteCertificateFromStore(matches[i])) {
      deleted++;
    }
    else {
      last_err = GetLastError();
      break;
    }
  }

  tu_free(matches);
  CertCloseStore(store, 0);

  if (last_err != ERROR_SUCCESS) {
    return fail_err(L"delstore", last_err);
  }

  if (deleted == 0) {
    return fail_err(L"delstore", (DWORD)CRYPT_E_NOT_FOUND);
  }

  return done_ok(L"delstore");
}

static int cmd_store(const CU_OPTS *o, const WCHAR *verb)
{
  if (o->argc == 0) {
    tu_print(L"%s stores:\n", ct_location_name(o->location));
    DWORD count = 0;
    if (!CertEnumSystemStore(o->location, nullptr, &count, enum_store_cb)) {
      return fail_err(verb, GetLastError());
    }

    return done_ok(verb);
  }

  const WCHAR *store_name = o->args[0];
  const WCHAR *cert_id = o->argc >= 2 ? o->args[1] : nullptr;
  const WCHAR *out_file = o->argc >= 3 ? o->args[2] : nullptr;

  HCERTSTORE store = ct_open_system_store(o->location, store_name, TRUE, TRUE);
  if (!store) {
    return fail_err(verb, GetLastError());
  }

  tu_print(L"%s \"%s\"\n", store_name, ct_location_name(o->location));

  DWORD idx = 0;
  DWORD shown = 0;
  BOOL exported = FALSE;
  DWORD last_err = ERROR_SUCCESS;

  for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(store, nullptr);
       c;
       c = CertEnumCertificatesInStore(store, c), idx++) {
    if (cert_id && !ct_cert_matches_id(c, idx, cert_id)) {
      continue;
    }

    ct_print_cert(c, (int)idx, o->verbose);
    shown++;

    if (out_file && !exported) {
      if (!ct_write_file(out_file, c->pbCertEncoded, c->cbCertEncoded, o->force)) {
        last_err = GetLastError();
        CertFreeCertificateContext(c);
        break;
      }

      exported = TRUE;
    }
  }

  if (last_err == ERROR_SUCCESS && !cert_id) {
    DWORD cidx = 0;
    for (PCCRL_CONTEXT r = CertEnumCRLsInStore(store, nullptr);
         r;
         r = CertEnumCRLsInStore(store, r), cidx++) {
      ct_print_crl(r, (int)cidx, o->verbose);
    }
  }

  CertCloseStore(store, 0);

  if (last_err != ERROR_SUCCESS) {
    return fail_err(verb, last_err);
  }

  if (out_file && !exported) {
    return fail_err(verb, (DWORD)CRYPT_E_NOT_FOUND);
  }

  if (cert_id && shown == 0) {
    return fail_err(verb, (DWORD)CRYPT_E_NOT_FOUND);
  }

  return done_ok(verb);
}

static int cmd_verifystore(const CU_OPTS *o)
{
  if (o->argc < 1) {
    tu_eprint(L"Expected store name.\n");
    return fail_err(L"verifystore", ERROR_INVALID_PARAMETER);
  }

  const WCHAR *store_name = o->args[0];
  const WCHAR *cert_id = o->argc >= 2 ? o->args[1] : nullptr;

  HCERTSTORE store = ct_open_system_store(o->location, store_name, TRUE, TRUE);
  if (!store) {
    return fail_err(L"verifystore", GetLastError());
  }

  DWORD idx = 0;
  DWORD matched = 0;
  DWORD failed = 0;

  for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(store, nullptr);
       c;
       c = CertEnumCertificatesInStore(store, c), idx++) {
    if (cert_id && !ct_cert_matches_id(c, idx, cert_id)) {
      continue;
    }

    ct_print_cert(c, (int)idx, o->verbose);
    DWORD status = ERROR_SUCCESS;
    if (!ct_verify_cert(c, store, o->url_fetch, o->verbose, &status) ||
        status != ERROR_SUCCESS) {
      failed++;
    }

    matched++;
  }

  CertCloseStore(store, 0);

  if (cert_id && matched == 0) {
    return fail_err(L"verifystore", (DWORD)CRYPT_E_NOT_FOUND);
  }

  if (failed > 0) {
    return fail_err(L"verifystore", (DWORD)CERT_E_CHAINING);
  }

  return done_ok(L"verifystore");
}

static int cmd_verify(const CU_OPTS *o)
{
  if (o->argc < 1) {
    tu_eprint(L"Expected certificate file.\n");
    return fail_err(L"verify", ERROR_INVALID_PARAMETER);
  }

  HCERTSTORE leaf_store = nullptr;
  if (!ct_load_store_from_file(o->args[0], o->password, 0, &leaf_store, nullptr)) {
    return fail_err(L"verify", GetLastError());
  }

  HCERTSTORE extra = nullptr;
  if (o->argc >= 2) {
    if (!ct_load_store_from_file(o->args[1], o->password, 0, &extra, nullptr)) {
      DWORD err = GetLastError();
      CertCloseStore(leaf_store, 0);
      return fail_err(L"verify", err);
    }
  }

  PCCERT_CONTEXT cert = CertEnumCertificatesInStore(leaf_store, nullptr);
  if (!cert) {
    if (extra) {
      CertCloseStore(extra, 0);
    }

    CertCloseStore(leaf_store, 0);
    return fail_err(L"verify", (DWORD)CRYPT_E_NOT_FOUND);
  }

  DWORD status = ERROR_SUCCESS;
  BOOL ok = ct_verify_cert(cert, extra, o->url_fetch, TRUE, &status);
  DWORD err = ok ? status : GetLastError();

  CertFreeCertificateContext(cert);
  if (extra) {
    CertCloseStore(extra, 0);
  }

  CertCloseStore(leaf_store, 0);

  if (err != ERROR_SUCCESS) {
    return fail_err(L"verify", err);
  }

  return done_ok(L"verify");
}

static BOOL flag_token_present(const WCHAR *flags_str, const WCHAR *want)
{
  if (!flags_str || !*flags_str) {
    return FALSE;
  }

  const WCHAR *p = flags_str;
  while (*p) {
    while (*p == L',' || *p == L' ' || *p == L'\t') {
      p++;
    }

    const WCHAR *start = p;
    while (*p && *p != L',') {
      p++;
    }

    SIZE_T len = (SIZE_T)(p - start);
    while (len > 0 && tu_is_space(start[len - 1])) {
      len--;
    }

    if (len == wcslen(want) && tu_eq_n(start, want, len)) {
      return TRUE;
    }
  }

  return FALSE;
}

static int cmd_importpfx(const CU_OPTS *o)
{
  if (o->argc < 1) {
    tu_eprint(L"Expected PFX file.\n");
    return fail_err(L"importpfx", ERROR_INVALID_PARAMETER);
  }

  const WCHAR *store_name = nullptr;
  const WCHAR *file = nullptr;
  const WCHAR *flags_str = nullptr;

  if (o->argc == 1) {
    file = o->args[0];
  }
  else if (o->argc == 2) {
    if (ct_file_exists(o->args[0])) {
      file = o->args[0];
      flags_str = o->args[1];
    }
    else {
      store_name = o->args[0];
      file = o->args[1];
    }
  }
  else {
    store_name = o->args[0];
    file = o->args[1];
    flags_str = o->args[2];
  }

  BOOL no_export = flag_token_present(flags_str, L"NoExport");
  BOOL no_root = o->no_root || flag_token_present(flags_str, L"NoRoot");

  DWORD pfx_flags = 0;
  if ((o->location & CERT_SYSTEM_STORE_LOCATION_MASK) ==
      CERT_SYSTEM_STORE_CURRENT_USER) {
    pfx_flags |= CRYPT_USER_KEYSET;
  }
  else {
    pfx_flags |= CRYPT_MACHINE_KEYSET;
  }

  if (!no_export) {
    pfx_flags |= CRYPT_EXPORTABLE;
  }

  BYTE *raw = nullptr;
  DWORD raw_size = 0;
  if (!ct_read_file(file, &raw, &raw_size)) {
    return fail_err(L"importpfx", GetLastError());
  }

  CRYPT_DATA_BLOB blob = {raw_size, raw};
  if (!PFXIsPFXBlob(&blob)) {
    tu_free(raw);
    return fail_err(L"importpfx", (DWORD)CRYPT_E_BAD_ENCODE);
  }

  HCERTSTORE pfx = PFXImportCertStore(
    &blob,
    o->password ? o->password : L"",
    pfx_flags
  );
  DWORD err = GetLastError();
  tu_free(raw);
  if (!pfx) {
    return fail_err(L"importpfx", err);
  }

  const WCHAR *my_name = store_name ? store_name : L"MY";
  HCERTSTORE my_store = ct_open_system_store(o->location, my_name, FALSE, FALSE);
  if (!my_store) {
    err = GetLastError();
    CertCloseStore(pfx, 0);
    return fail_err(L"importpfx", err);
  }

  HCERTSTORE ca_store = nullptr;
  HCERTSTORE root_store = nullptr;
  DWORD count = 0;
  err = ERROR_SUCCESS;

  for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(pfx, nullptr);
       c;
       c = CertEnumCertificatesInStore(pfx, c)) {
    HCERTSTORE target = my_store;
    const WCHAR *target_name = my_name;

    if (!store_name && !ct_cert_has_private_key(c)) {
      if (ct_cert_is_self_signed(c)) {
        if (no_root) {
          continue;
        }

        if (!root_store) {
          root_store = ct_open_system_store(o->location, L"ROOT", FALSE, FALSE);
        }

        if (root_store) {
          target = root_store;
          target_name = L"ROOT";
        }
      }
      else if (ct_cert_is_ca(c)) {
        if (!ca_store) {
          ca_store = ct_open_system_store(o->location, L"CA", FALSE, FALSE);
        }

        if (ca_store) {
          target = ca_store;
          target_name = L"CA";
        }
      }
    }

    WCHAR *name = ct_cert_simple_name(c, FALSE);
    if (CertAddCertificateContextToStore(
          target,
          c,
          CERT_STORE_ADD_REPLACE_EXISTING,
          nullptr
        )) {
      tu_print(L"Certificate \"%s\" added to store \"%s\".\n", name, target_name);
      count++;
    }
    else {
      err = GetLastError();
      tu_free(name);
      CertFreeCertificateContext(c);
      break;
    }

    tu_free(name);
  }

  if (root_store) {
    CertCloseStore(root_store, 0);
  }

  if (ca_store) {
    CertCloseStore(ca_store, 0);
  }

  CertCloseStore(my_store, 0);
  CertCloseStore(pfx, 0);

  if (err != ERROR_SUCCESS) {
    return fail_err(L"importpfx", err);
  }

  if (count == 0) {
    return fail_err(L"importpfx", (DWORD)CRYPT_E_NOT_FOUND);
  }

  return done_ok(L"importpfx");
}

static int cmd_exportpfx(const CU_OPTS *o)
{
  if (o->argc < 3) {
    tu_eprint(L"Expected store name, certificate id, and output PFX file.\n");
    return fail_err(L"exportpfx", ERROR_INVALID_PARAMETER);
  }

  CT_PFX_EXPORT_EX export_fn = ct_get_pfx_export_ex();
  if (!export_fn) {
    return fail_err(L"exportpfx", ERROR_PROC_NOT_FOUND);
  }

  const WCHAR *store_name = o->args[0];
  const WCHAR *cert_id = o->args[1];
  const WCHAR *out_file = o->args[2];
  const WCHAR *flags_str = o->argc >= 4 ? o->args[3] : nullptr;

  HCERTSTORE store = ct_open_system_store(o->location, store_name, TRUE, TRUE);
  if (!store) {
    return fail_err(L"exportpfx", GetLastError());
  }

  PCCERT_CONTEXT found = nullptr;
  DWORD idx = 0;
  for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(store, nullptr);
       c;
       c = CertEnumCertificatesInStore(store, c), idx++) {
    if (ct_cert_matches_id(c, idx, cert_id)) {
      found = CertDuplicateCertificateContext(c);
      CertFreeCertificateContext(c);
      break;
    }
  }

  CertCloseStore(store, 0);
  if (!found) {
    return fail_err(L"exportpfx", (DWORD)CRYPT_E_NOT_FOUND);
  }

  HCERTSTORE mem = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
  if (!mem) {
    DWORD err = GetLastError();
    CertFreeCertificateContext(found);
    return fail_err(L"exportpfx", err);
  }

  CertAddCertificateContextToStore(mem, found, CERT_STORE_ADD_ALWAYS, nullptr);

  BOOL no_chain = flag_token_present(flags_str, L"NoChain");
  BOOL no_root = o->no_root || flag_token_present(flags_str, L"NoRoot");
  if (!no_chain) {
    CERT_CHAIN_PARA para = {};
    para.cbSize = sizeof(para);
    PCCERT_CHAIN_CONTEXT chain = nullptr;
    if (CertGetCertificateChain(
          nullptr,
          found,
          nullptr,
          nullptr,
          &para,
          0,
          nullptr,
          &chain
        )) {
      if (chain->cChain > 0) {
        PCERT_SIMPLE_CHAIN sc = chain->rgpChain[0];
        for (DWORD i = 1; i < sc->cElement; i++) {
          PCCERT_CONTEXT el = sc->rgpElement[i]->pCertContext;
          if (no_root && ct_cert_is_self_signed(el)) {
            continue;
          }

          CertAddCertificateContextToStore(
            mem,
            el,
            CERT_STORE_ADD_USE_EXISTING,
            nullptr
          );
        }
      }

      CertFreeCertificateChain(chain);
    }
  }

  CertFreeCertificateContext(found);

  DWORD export_flags = EXPORT_PRIVATE_KEYS | PKCS12_INCLUDE_EXTENDED_PROPERTIES;
  CRYPT_DATA_BLOB pfx_blob = {};
  const WCHAR *pass = o->password ? o->password : L"";
  if (!export_fn(mem, &pfx_blob, pass, nullptr, export_flags)) {
    DWORD err = GetLastError();
    CertCloseStore(mem, 0);
    return fail_err(L"exportpfx", err);
  }

  pfx_blob.pbData = tu_alloc(pfx_blob.cbData);
  BOOL ok = export_fn(mem, &pfx_blob, pass, nullptr, export_flags);
  DWORD err = ok ? ERROR_SUCCESS : GetLastError();
  CertCloseStore(mem, 0);

  if (!ok) {
    tu_free(pfx_blob.pbData);
    return fail_err(L"exportpfx", err);
  }

  ok = ct_write_file(out_file, pfx_blob.pbData, pfx_blob.cbData, o->force);
  err = ok ? ERROR_SUCCESS : GetLastError();
  tu_free(pfx_blob.pbData);
  if (!ok) {
    return fail_err(L"exportpfx", err);
  }

  return done_ok(L"exportpfx");
}

static int cmd_importcert(const CU_OPTS *o)
{
  if (o->argc < 1) {
    tu_eprint(L"Expected certificate file.\n");
    return fail_err(L"importcert", ERROR_INVALID_PARAMETER);
  }

  HCERTSTORE src = nullptr;
  if (!ct_load_store_from_file(o->args[0], o->password, 0, &src, nullptr)) {
    return fail_err(L"importcert", GetLastError());
  }

  HCERTSTORE dst = ct_open_system_store(o->location, L"MY", FALSE, FALSE);
  if (!dst) {
    DWORD err = GetLastError();
    CertCloseStore(src, 0);
    return fail_err(L"importcert", err);
  }

  DWORD count = 0;
  DWORD err = ERROR_SUCCESS;
  for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(src, nullptr);
       c;
       c = CertEnumCertificatesInStore(src, c)) {
    WCHAR *name = ct_cert_simple_name(c, FALSE);
    if (CertAddCertificateContextToStore(
          dst,
          c,
          CERT_STORE_ADD_REPLACE_EXISTING,
          nullptr
        )) {
      tu_print(L"Certificate \"%s\" added to store.\n", name);
      count++;
    }
    else {
      err = GetLastError();
      tu_free(name);
      CertFreeCertificateContext(c);
      break;
    }

    tu_free(name);
  }

  CertCloseStore(dst, 0);
  CertCloseStore(src, 0);
  if (err != ERROR_SUCCESS) {
    return fail_err(L"importcert", err);
  }

  if (count == 0) {
    return fail_err(L"importcert", (DWORD)CRYPT_E_NOT_FOUND);
  }

  return done_ok(L"importcert");
}

static int cmd_repairstore(const CU_OPTS *o)
{
  if (o->argc < 2) {
    tu_eprint(L"Expected store name and certificate id.\n");
    return fail_err(L"repairstore", ERROR_INVALID_PARAMETER);
  }

  HCERTSTORE store = ct_open_system_store(o->location, o->args[0], FALSE, TRUE);
  if (!store) {
    return fail_err(L"repairstore", GetLastError());
  }

  typedef BOOL(WINAPI *PFN_FIND_KEY)(PCCERT_CONTEXT, DWORD, void *);
  HMODULE mod = GetModuleHandleW(L"crypt32.dll");
  PFN_FIND_KEY find_key = mod
    ? (PFN_FIND_KEY)(void *)GetProcAddress(mod, "CryptFindCertificateKeyProvInfo")
    : nullptr;

  DWORD idx = 0;
  DWORD matched = 0;
  DWORD err = ERROR_SUCCESS;
  for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(store, nullptr);
       c;
       c = CertEnumCertificatesInStore(store, c), idx++) {
    if (!ct_cert_matches_id(c, idx, o->args[1])) {
      continue;
    }

    matched++;
    ct_print_cert(c, (int)idx, o->verbose);
    if (find_key && !find_key(c, 0, nullptr)) {
      err = GetLastError();
    }
  }

  CertCloseStore(store, 0);
  if (matched == 0) {
    return fail_err(L"repairstore", (DWORD)CRYPT_E_NOT_FOUND);
  }

  if (err != ERROR_SUCCESS) {
    return fail_err(L"repairstore", err);
  }

  return done_ok(L"repairstore");
}

static int cmd_dump(const CU_OPTS *o)
{
  if (o->argc < 1) {
    tu_eprint(L"Expected file to dump.\n");
    return fail_err(L"dump", ERROR_INVALID_PARAMETER);
  }

  const WCHAR *file = o->args[0];
  HCERTSTORE store = nullptr;
  int kind = CT_KIND_UNKNOWN;
  if (ct_load_store_from_file(
        file,
        o->password,
        PKCS12_NO_PERSIST_KEY,
        &store,
        &kind
      )) {
    int idx = 0;
    for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(store, nullptr);
         c;
         c = CertEnumCertificatesInStore(store, c), idx++) {
      ct_print_cert(c, idx, TRUE);
    }

    int cidx = 0;
    for (PCCRL_CONTEXT r = CertEnumCRLsInStore(store, nullptr);
         r;
         r = CertEnumCRLsInStore(store, r), cidx++) {
      ct_print_crl(r, cidx, TRUE);
    }

    CertCloseStore(store, 0);
    return done_ok(L"dump");
  }

  BYTE *raw = nullptr;
  DWORD raw_size = 0;
  if (!ct_read_file(file, &raw, &raw_size)) {
    return fail_err(L"dump", GetLastError());
  }

  BYTE *bin = nullptr;
  DWORD bin_size = 0;
  BOOL decoded = ct_decode_pem_or_der(raw, raw_size, &bin, &bin_size, nullptr);
  tu_free(raw);
  if (decoded) {
    BOOL ok = ct_print_pkcs10(bin, bin_size);
    tu_free(bin);
    if (ok) {
      return done_ok(L"dump");
    }
  }

  return fail_err(L"dump", (DWORD)CRYPT_E_ASN1_BADTAG);
}

static int cmd_encode(const CU_OPTS *o, BOOL hex_mode)
{
  const WCHAR *verb = hex_mode ? L"encodehex" : L"encode";
  if (o->argc < 2) {
    tu_eprint(L"Expected input and output files.\n");
    return fail_err(verb, ERROR_INVALID_PARAMETER);
  }

  DWORD flags = hex_mode ? CRYPT_STRING_HEXASCIIADDR : CRYPT_STRING_BASE64HEADER;
  if (hex_mode && o->argc >= 3) {
    DWORD custom = 0;
    if (tu_parse_number(o->args[2], &custom)) {
      flags = custom;
    }
  }

  BYTE *data = nullptr;
  DWORD size = 0;
  if (!ct_read_file(o->args[0], &data, &size)) {
    return fail_err(verb, GetLastError());
  }

  DWORD out_len = 0;
  if (!CryptBinaryToStringA(data, size, flags, nullptr, &out_len)) {
    DWORD err = GetLastError();
    tu_free(data);
    return fail_err(verb, err);
  }

  char *out = tu_alloc(out_len + 1);
  if (!CryptBinaryToStringA(data, size, flags, out, &out_len)) {
    DWORD err = GetLastError();
    tu_free(out);
    tu_free(data);
    return fail_err(verb, err);
  }

  tu_free(data);
  BOOL ok = ct_write_file(o->args[1], (const BYTE *)out, out_len, o->force);
  DWORD err = ok ? ERROR_SUCCESS : GetLastError();
  tu_free(out);
  if (!ok) {
    return fail_err(verb, err);
  }

  tu_print(
    L"Input Length = %u\nOutput Length = %u\n",
    (unsigned)size,
    (unsigned)out_len
  );
  return done_ok(verb);
}

static int cmd_decode(const CU_OPTS *o, BOOL hex_mode)
{
  const WCHAR *verb = hex_mode ? L"decodehex" : L"decode";
  if (o->argc < 2) {
    tu_eprint(L"Expected input and output files.\n");
    return fail_err(verb, ERROR_INVALID_PARAMETER);
  }

  DWORD flags = hex_mode ? CRYPT_STRING_HEX_ANY : CRYPT_STRING_BASE64_ANY;
  if (hex_mode && o->argc >= 3) {
    DWORD custom = 0;
    if (tu_parse_number(o->args[2], &custom)) {
      flags = custom;
    }
  }

  BYTE *data = nullptr;
  DWORD size = 0;
  if (!ct_read_file(o->args[0], &data, &size)) {
    return fail_err(verb, GetLastError());
  }

  DWORD out_len = 0;
  if (!CryptStringToBinaryA(
        (LPCSTR)data,
        size,
        flags,
        nullptr,
        &out_len,
        nullptr,
        nullptr
      )) {
    DWORD err = GetLastError();
    tu_free(data);
    return fail_err(verb, err);
  }

  BYTE *out = tu_alloc(out_len + 1);
  if (!CryptStringToBinaryA(
        (LPCSTR)data,
        size,
        flags,
        out,
        &out_len,
        nullptr,
        nullptr
      )) {
    DWORD err = GetLastError();
    tu_free(out);
    tu_free(data);
    return fail_err(verb, err);
  }

  tu_free(data);
  BOOL ok = ct_write_file(o->args[1], out, out_len, o->force);
  DWORD err = ok ? ERROR_SUCCESS : GetLastError();
  tu_free(out);
  if (!ok) {
    return fail_err(verb, err);
  }

  tu_print(
    L"Input Length = %u\nOutput Length = %u\n",
    (unsigned)size,
    (unsigned)out_len
  );
  return done_ok(verb);
}

static LPCWSTR resolve_hash_alg(const WCHAR *name)
{
  if (!name || tu_eq(name, L"SHA1")) {
    return BCRYPT_SHA1_ALGORITHM;
  }

  if (tu_eq(name, L"MD2")) {
    return BCRYPT_MD2_ALGORITHM;
  }

  if (tu_eq(name, L"MD4")) {
    return BCRYPT_MD4_ALGORITHM;
  }

  if (tu_eq(name, L"MD5")) {
    return BCRYPT_MD5_ALGORITHM;
  }

  if (tu_eq(name, L"SHA256")) {
    return BCRYPT_SHA256_ALGORITHM;
  }

  if (tu_eq(name, L"SHA384")) {
    return BCRYPT_SHA384_ALGORITHM;
  }

  if (tu_eq(name, L"SHA512")) {
    return BCRYPT_SHA512_ALGORITHM;
  }

  return nullptr;
}

static int cmd_hashfile(const CU_OPTS *o)
{
  if (o->argc < 1) {
    tu_eprint(L"Expected input file.\n");
    return fail_err(L"hashfile", ERROR_INVALID_PARAMETER);
  }

  const WCHAR *file = o->args[0];
  const WCHAR *alg_arg = o->argc >= 2 ? o->args[1] : L"SHA1";
  LPCWSTR alg = resolve_hash_alg(alg_arg);
  if (!alg) {
    return fail_err(L"hashfile", ERROR_NOT_SUPPORTED);
  }

  BYTE *data = nullptr;
  DWORD size = 0;
  if (!ct_read_file(file, &data, &size)) {
    return fail_err(L"hashfile", GetLastError());
  }

  BYTE digest[64];
  DWORD dlen = sizeof(digest);
  BOOL ok = ct_hash_buffer(alg, data, size, digest, &dlen);
  DWORD err = ok ? ERROR_SUCCESS : GetLastError();
  tu_free(data);
  if (!ok) {
    return fail_err(L"hashfile", err);
  }

  TU_STR hex = {};
  ct_format_hex(digest, dlen, FALSE, FALSE, &hex);
  tu_print(L"%s hash of %s:\n%s\n", alg, file, tu_str_text(&hex));
  tu_str_free(&hex);
  return done_ok(L"hashfile");
}

static int cmd_error(const CU_OPTS *o)
{
  if (o->argc < 1) {
    tu_eprint(L"Expected error code.\n");
    return fail_err(L"error", ERROR_INVALID_PARAMETER);
  }

  DWORD code = 0;
  if (!tu_parse_number(o->args[0], &code)) {
    return fail_err(L"error", ERROR_INVALID_PARAMETER);
  }

  TU_STR msg = {};
  tu_error_text(code, &msg);
  tu_print(
    L"0x%08x (%u) -- %s\n",
    (unsigned)code,
    (unsigned)code,
    tu_str_text(&msg)
  );
  tu_str_free(&msg);
  return done_ok(L"error");
}

int tool_main(void)
{
  if (tu_argc <= 1) {
    tu_print(L"%s", kUsage);
    return 0;
  }

  CU_OPTS o = {};
  o.location = CERT_SYSTEM_STORE_LOCAL_MACHINE;
  BOOL want_user = FALSE;
  BOOL want_gp = FALSE;
  BOOL want_ent = FALSE;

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
    else if (ct_switch_eq(a, L"v")) {
      o.verbose = TRUE;
    }
    else if (ct_switch_eq(a, L"user")) {
      want_user = TRUE;
    }
    else if (ct_switch_eq(a, L"enterprise")) {
      want_ent = TRUE;
    }
    else if (ct_switch_eq(a, L"grouppolicy")) {
      want_gp = TRUE;
    }
    else if (ct_switch_eq(a, L"urlfetch")) {
      o.url_fetch = TRUE;
    }
    else if (ct_switch_eq(a, L"noroot")) {
      o.no_root = TRUE;
    }
    else if (ct_switch_eq(a, L"silent") || ct_switch_eq(a, L"split") ||
             ct_switch_eq(a, L"gmt") || ct_switch_eq(a, L"seconds") ||
             ct_switch_eq(a, L"unicode") || ct_switch_eq(a, L"unicodetext")) {
      o.silent = TRUE;
    }
    else if (ct_switch_eq(a, L"p")) {
      if (i + 1 < tu_argc) {
        o.password = tu_argv[++i];
      }
    }
    else if (ct_switch_eq(a, L"csp") || ct_switch_eq(a, L"config") ||
             ct_switch_eq(a, L"dc")) {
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

  if (want_gp) {
    o.location = want_user
      ? CERT_SYSTEM_STORE_CURRENT_USER_GROUP_POLICY
      : CERT_SYSTEM_STORE_LOCAL_MACHINE_GROUP_POLICY;
  }
  else if (want_ent) {
    o.location = CERT_SYSTEM_STORE_LOCAL_MACHINE_ENTERPRISE;
  }
  else if (want_user) {
    o.location = CERT_SYSTEM_STORE_CURRENT_USER;
  }

  if (!o.verb) {
    if (o.argc >= 1) {
      return cmd_dump(&o);
    }

    tu_print(L"%s", kUsage);
    return 0;
  }

  if (tu_eq(o.verb, L"addstore")) {
    return cmd_addstore(&o);
  }

  if (tu_eq(o.verb, L"delstore")) {
    return cmd_delstore(&o);
  }

  if (tu_eq(o.verb, L"store")) {
    return cmd_store(&o, L"store");
  }

  if (tu_eq(o.verb, L"viewstore")) {
    return cmd_store(&o, L"viewstore");
  }

  if (tu_eq(o.verb, L"verifystore")) {
    return cmd_verifystore(&o);
  }

  if (tu_eq(o.verb, L"verify")) {
    return cmd_verify(&o);
  }

  if (tu_eq(o.verb, L"importpfx")) {
    return cmd_importpfx(&o);
  }

  if (tu_eq(o.verb, L"exportpfx")) {
    return cmd_exportpfx(&o);
  }

  if (tu_eq(o.verb, L"importcert")) {
    return cmd_importcert(&o);
  }

  if (tu_eq(o.verb, L"repairstore")) {
    return cmd_repairstore(&o);
  }

  if (tu_eq(o.verb, L"dump")) {
    return cmd_dump(&o);
  }

  if (tu_eq(o.verb, L"encode")) {
    return cmd_encode(&o, FALSE);
  }

  if (tu_eq(o.verb, L"decode")) {
    return cmd_decode(&o, FALSE);
  }

  if (tu_eq(o.verb, L"encodehex")) {
    return cmd_encode(&o, TRUE);
  }

  if (tu_eq(o.verb, L"decodehex")) {
    return cmd_decode(&o, TRUE);
  }

  if (tu_eq(o.verb, L"hashfile")) {
    return cmd_hashfile(&o);
  }

  if (tu_eq(o.verb, L"error")) {
    return cmd_error(&o);
  }

  tu_eprint(L"CertUtil: Unknown verb: -%s\n", o.verb);
  return fail_err(o.verb, ERROR_INVALID_PARAMETER);
}
