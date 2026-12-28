#include "certtool.h"

enum {
  CM_LIST = 0,
  CM_ADD = 1,
  CM_DEL = 2,
  CM_PUT = 3,
};

typedef struct CM_OPTS {
  int action;
  BOOL want_cert;
  BOOL want_crl;
  BOOL want_all;
  BOOL system_store;
  BOOL save_pkcs7;
  BOOL verbose;
  DWORD location;
  const WCHAR *name_filter;
  const WCHAR *sha1_filter;
  const WCHAR *password;
  const WCHAR *args[8];
  int argc;
} CM_OPTS;

static const WCHAR kUsage[] =
  L"Usage: CertMgr [Options] [SourceName [DestinationName]]\n"
  L"  -add                Add certificates or CRLs to a store\n"
  L"  -del                Delete certificates or CRLs from a store\n"
  L"  -put                Save a certificate or CRL from a store to a file\n"
  L"  -c                  Operate on certificates\n"
  L"  -crl                Operate on certificate revocation lists\n"
  L"  -all                Operate on all entries\n"
  L"  -s                  Store is a system store\n"
  L"  -r <location>       Registry location: currentUser or localMachine\n"
  L"  -n <name>           Common name or subject filter\n"
  L"  -sha1 <hash>        SHA1 thumbprint filter\n"
  L"  -7                  Save output as PKCS#7\n"
  L"  -p <password>       Password for PFX source files\n"
  L"  -v                  Verbose output\n"
  L"  -?                  Display this usage message\n";

static BOOL matches_filter(const CM_OPTS *o, PCCERT_CONTEXT cert)
{
  if (o->sha1_filter && !ct_cert_matches_sha1(cert, o->sha1_filter)) {
    return FALSE;
  }

  if (o->name_filter && !ct_cert_matches_name(cert, o->name_filter)) {
    return FALSE;
  }

  return TRUE;
}

static int cmd_list(const CM_OPTS *o)
{
  if (o->argc < 1) {
    tu_eprint(L"Error: Missing store or file name.\n");
    return 1;
  }

  HCERTSTORE store = nullptr;
  if (o->system_store) {
    store = ct_open_system_store(o->location, o->args[0], TRUE, TRUE);
  }
  else {
    ct_load_store_from_file(
      o->args[0],
      o->password,
      PKCS12_NO_PERSIST_KEY,
      &store,
      nullptr
    );
  }

  if (!store) {
    ct_print_error(L"CertMgr", nullptr, GetLastError());
    return 1;
  }

  DWORD shown = 0;
  if (o->want_cert || !o->want_crl) {
    int idx = 0;
    for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(store, nullptr);
         c;
         c = CertEnumCertificatesInStore(store, c), idx++) {
      if (!matches_filter(o, c)) {
        continue;
      }

      ct_print_cert(c, idx, o->verbose);
      shown++;
    }
  }

  if (o->want_crl) {
    int idx = 0;
    for (PCCRL_CONTEXT r = CertEnumCRLsInStore(store, nullptr);
         r;
         r = CertEnumCRLsInStore(store, r), idx++) {
      ct_print_crl(r, idx, o->verbose);
      shown++;
    }
  }

  CertCloseStore(store, 0);
  if (shown == 0) {
    tu_print(L"Empty\n");
  }

  tu_print(L"CertMgr Succeeded\n");
  return 0;
}

static int cmd_add(const CM_OPTS *o)
{
  if (o->argc < 2) {
    tu_eprint(L"Error: -add requires a source file and destination store.\n");
    return 1;
  }

  const WCHAR *src_path = o->args[0];
  const WCHAR *dst_name = o->args[1];

  DWORD pfx_flags = CRYPT_EXPORTABLE;
  if ((o->location & CERT_SYSTEM_STORE_LOCATION_MASK) ==
      CERT_SYSTEM_STORE_CURRENT_USER) {
    pfx_flags |= CRYPT_USER_KEYSET;
  }
  else {
    pfx_flags |= CRYPT_MACHINE_KEYSET;
  }

  HCERTSTORE src = nullptr;
  if (!ct_load_store_from_file(src_path, o->password, pfx_flags, &src, nullptr)) {
    ct_print_error(L"CertMgr", L"-add", GetLastError());
    return 1;
  }

  HCERTSTORE dst = nullptr;
  if (o->system_store) {
    dst = ct_open_system_store(o->location, dst_name, FALSE, FALSE);
  }
  else {
    dst = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
    if (dst && ct_file_exists(dst_name)) {
      HCERTSTORE existing = nullptr;
      if (ct_load_store_from_file(dst_name, nullptr, 0, &existing, nullptr)) {
        for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(existing, nullptr);
             c;
             c = CertEnumCertificatesInStore(existing, c)) {
          CertAddCertificateContextToStore(dst, c, CERT_STORE_ADD_ALWAYS, nullptr);
        }

        for (PCCRL_CONTEXT r = CertEnumCRLsInStore(existing, nullptr);
             r;
             r = CertEnumCRLsInStore(existing, r)) {
          CertAddCRLContextToStore(dst, r, CERT_STORE_ADD_ALWAYS, nullptr);
        }

        CertCloseStore(existing, 0);
      }
    }
  }

  if (!dst) {
    DWORD err = GetLastError();
    CertCloseStore(src, 0);
    ct_print_error(L"CertMgr", L"-add", err);
    return 1;
  }

  DWORD added = 0;
  DWORD err = ERROR_SUCCESS;

  if (o->want_cert || !o->want_crl) {
    for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(src, nullptr);
         c;
         c = CertEnumCertificatesInStore(src, c)) {
      if (!matches_filter(o, c)) {
        continue;
      }

      if (!CertAddCertificateContextToStore(
            dst,
            c,
            CERT_STORE_ADD_REPLACE_EXISTING,
            nullptr
          )) {
        err = GetLastError();
        CertFreeCertificateContext(c);
        break;
      }

      added++;
      if (!o->want_all && !o->name_filter && !o->sha1_filter &&
          !o->system_store) {
        CertFreeCertificateContext(c);
        break;
      }
    }
  }

  if (err == ERROR_SUCCESS && o->want_crl) {
    for (PCCRL_CONTEXT r = CertEnumCRLsInStore(src, nullptr);
         r;
         r = CertEnumCRLsInStore(src, r)) {
      if (!CertAddCRLContextToStore(
            dst,
            r,
            CERT_STORE_ADD_REPLACE_EXISTING,
            nullptr
          )) {
        err = GetLastError();
        CertFreeCRLContext(r);
        break;
      }

      added++;
    }
  }

  if (err == ERROR_SUCCESS && !o->system_store) {
    DWORD save_as = o->save_pkcs7
      ? CERT_STORE_SAVE_AS_PKCS7
      : CERT_STORE_SAVE_AS_STORE;
    if (!CertSaveStore(
          dst,
          X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
          save_as,
          CERT_STORE_SAVE_TO_FILENAME_W,
          (void *)dst_name,
          0
        )) {
      err = GetLastError();
    }
  }

  CertCloseStore(dst, 0);
  CertCloseStore(src, 0);

  if (err != ERROR_SUCCESS) {
    ct_print_error(L"CertMgr", L"-add", err);
    return 1;
  }

  if (added == 0) {
    ct_print_error(L"CertMgr", L"-add", (DWORD)CRYPT_E_NOT_FOUND);
    return 1;
  }

  tu_print(L"CertMgr Succeeded\n");
  return 0;
}

static int cmd_del(const CM_OPTS *o)
{
  if (o->argc < 1) {
    tu_eprint(L"Error: -del requires a store name.\n");
    return 1;
  }

  if (!o->want_all && !o->name_filter && !o->sha1_filter) {
    tu_eprint(L"Error: -del requires -all, -n <name>, or -sha1 <hash>.\n");
    return 1;
  }

  const WCHAR *store_name = o->args[0];
  HCERTSTORE store = nullptr;
  if (o->system_store) {
    store = ct_open_system_store(o->location, store_name, FALSE, TRUE);
  }
  else {
    ct_load_store_from_file(store_name, o->password, 0, &store, nullptr);
  }

  if (!store) {
    ct_print_error(L"CertMgr", L"-del", GetLastError());
    return 1;
  }

  DWORD deleted = 0;
  DWORD err = ERROR_SUCCESS;

  if (o->want_cert || !o->want_crl) {
    PCCERT_CONTEXT *list = nullptr;
    DWORD count = 0;
    DWORD cap = 0;

    for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(store, nullptr);
         c;
         c = CertEnumCertificatesInStore(store, c)) {
      if (!matches_filter(o, c)) {
        continue;
      }

      if (count == cap) {
        cap = cap ? cap * 2 : 8;
        list = tu_realloc(list, cap * sizeof(PCCERT_CONTEXT));
      }

      list[count++] = CertDuplicateCertificateContext(c);
    }

    for (DWORD i = 0; i < count; i++) {
      if (!CertDeleteCertificateFromStore(list[i])) {
        err = GetLastError();
        break;
      }

      deleted++;
    }

    tu_free(list);
  }

  if (err == ERROR_SUCCESS && o->want_crl) {
    PCCRL_CONTEXT *list = nullptr;
    DWORD count = 0;
    DWORD cap = 0;

    for (PCCRL_CONTEXT r = CertEnumCRLsInStore(store, nullptr);
         r;
         r = CertEnumCRLsInStore(store, r)) {
      if (count == cap) {
        cap = cap ? cap * 2 : 8;
        list = tu_realloc(list, cap * sizeof(PCCRL_CONTEXT));
      }

      list[count++] = CertDuplicateCRLContext(r);
    }

    for (DWORD i = 0; i < count; i++) {
      if (!CertDeleteCRLFromStore(list[i])) {
        err = GetLastError();
        break;
      }

      deleted++;
    }

    tu_free(list);
  }

  if (err == ERROR_SUCCESS && !o->system_store) {
    if (!CertSaveStore(
          store,
          X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
          CERT_STORE_SAVE_AS_STORE,
          CERT_STORE_SAVE_TO_FILENAME_W,
          (void *)store_name,
          0
        )) {
      err = GetLastError();
    }
  }

  CertCloseStore(store, 0);

  if (err != ERROR_SUCCESS) {
    ct_print_error(L"CertMgr", L"-del", err);
    return 1;
  }

  if (deleted == 0) {
    ct_print_error(L"CertMgr", L"-del", (DWORD)CRYPT_E_NOT_FOUND);
    return 1;
  }

  tu_print(L"CertMgr Succeeded\n");
  return 0;
}

static int cmd_put(const CM_OPTS *o)
{
  if (o->argc < 2) {
    tu_eprint(L"Error: -put requires a source store and destination file.\n");
    return 1;
  }

  const WCHAR *src_name = o->args[0];
  const WCHAR *dst_file = o->args[1];

  HCERTSTORE src = nullptr;
  if (o->system_store) {
    src = ct_open_system_store(o->location, src_name, TRUE, TRUE);
  }
  else {
    ct_load_store_from_file(src_name, o->password, 0, &src, nullptr);
  }

  if (!src) {
    ct_print_error(L"CertMgr", L"-put", GetLastError());
    return 1;
  }

  HCERTSTORE out_store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
  if (!out_store) {
    DWORD err = GetLastError();
    CertCloseStore(src, 0);
    ct_print_error(L"CertMgr", L"-put", err);
    return 1;
  }

  PCCERT_CONTEXT first_cert = nullptr;
  PCCRL_CONTEXT first_crl = nullptr;
  DWORD count = 0;

  if (o->want_cert || !o->want_crl) {
    for (PCCERT_CONTEXT c = CertEnumCertificatesInStore(src, nullptr);
         c;
         c = CertEnumCertificatesInStore(src, c)) {
      if (!matches_filter(o, c)) {
        continue;
      }

      if (!first_cert) {
        first_cert = CertDuplicateCertificateContext(c);
      }

      CertAddCertificateContextToStore(out_store, c, CERT_STORE_ADD_ALWAYS, nullptr);
      count++;
      if (!o->want_all && !o->save_pkcs7) {
        CertFreeCertificateContext(c);
        break;
      }
    }
  }

  if (o->want_crl) {
    for (PCCRL_CONTEXT r = CertEnumCRLsInStore(src, nullptr);
         r;
         r = CertEnumCRLsInStore(src, r)) {
      if (!first_crl) {
        first_crl = CertDuplicateCRLContext(r);
      }

      CertAddCRLContextToStore(out_store, r, CERT_STORE_ADD_ALWAYS, nullptr);
      count++;
      if (!o->want_all && !o->save_pkcs7) {
        CertFreeCRLContext(r);
        break;
      }
    }
  }

  CertCloseStore(src, 0);

  if (count == 0) {
    CertCloseStore(out_store, 0);
    ct_print_error(L"CertMgr", L"-put", (DWORD)CRYPT_E_NOT_FOUND);
    return 1;
  }

  BOOL ok = FALSE;
  if (o->save_pkcs7 || count > 1) {
    DWORD save_as = o->save_pkcs7
      ? CERT_STORE_SAVE_AS_PKCS7
      : CERT_STORE_SAVE_AS_STORE;
    ok = CertSaveStore(
      out_store,
      X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
      save_as,
      CERT_STORE_SAVE_TO_FILENAME_W,
      (void *)dst_file,
      0
    );
  }
  else if (first_cert) {
    ok = ct_write_file(
      dst_file,
      first_cert->pbCertEncoded,
      first_cert->cbCertEncoded,
      TRUE
    );
  }
  else if (first_crl) {
    ok = ct_write_file(
      dst_file,
      first_crl->pbCrlEncoded,
      first_crl->cbCrlEncoded,
      TRUE
    );
  }

  DWORD err = ok ? ERROR_SUCCESS : GetLastError();
  if (first_cert) {
    CertFreeCertificateContext(first_cert);
  }

  if (first_crl) {
    CertFreeCRLContext(first_crl);
  }

  CertCloseStore(out_store, 0);

  if (!ok) {
    ct_print_error(L"CertMgr", L"-put", err);
    return 1;
  }

  tu_print(L"CertMgr Succeeded\n");
  return 0;
}

int tool_main(void)
{
  if (tu_argc <= 1) {
    tu_print(L"%s", kUsage);
    return 0;
  }

  CM_OPTS o = {};
  o.location = CERT_SYSTEM_STORE_CURRENT_USER;

  for (int i = 1; i < tu_argc; i++) {
    const WCHAR *a = tu_argv[i];
    if (ct_switch_eq(a, L"?") || ct_switch_eq(a, L"h") ||
        ct_switch_eq(a, L"help")) {
      tu_print(L"%s", kUsage);
      return 0;
    }
    else if (ct_switch_eq(a, L"add")) {
      o.action = CM_ADD;
    }
    else if (ct_switch_eq(a, L"del")) {
      o.action = CM_DEL;
    }
    else if (ct_switch_eq(a, L"put")) {
      o.action = CM_PUT;
    }
    else if (ct_switch_eq(a, L"c")) {
      o.want_cert = TRUE;
    }
    else if (ct_switch_eq(a, L"crl")) {
      o.want_crl = TRUE;
    }
    else if (ct_switch_eq(a, L"all")) {
      o.want_all = TRUE;
    }
    else if (ct_switch_eq(a, L"s")) {
      o.system_store = TRUE;
    }
    else if (ct_switch_eq(a, L"7")) {
      o.save_pkcs7 = TRUE;
    }
    else if (ct_switch_eq(a, L"v")) {
      o.verbose = TRUE;
    }
    else if (ct_switch_eq(a, L"r")) {
      if (i + 1 >= tu_argc || !ct_parse_location(tu_argv[i + 1], &o.location)) {
        tu_eprint(L"Error: Invalid registry location.\n");
        return 1;
      }

      i++;
    }
    else if (ct_switch_eq(a, L"n")) {
      if (i + 1 >= tu_argc) {
        tu_eprint(L"Error: Missing name after -n.\n");
        return 1;
      }

      o.name_filter = tu_argv[++i];
    }
    else if (ct_switch_eq(a, L"sha1")) {
      if (i + 1 >= tu_argc) {
        tu_eprint(L"Error: Missing hash after -sha1.\n");
        return 1;
      }

      o.sha1_filter = tu_argv[++i];
    }
    else if (ct_switch_eq(a, L"p")) {
      if (i + 1 < tu_argc) {
        o.password = tu_argv[++i];
      }
    }
    else if (ct_switch_eq(a, L"e") || ct_switch_eq(a, L"y")) {
      if (i + 1 < tu_argc) {
        i++;
      }
    }
    else if (ct_switch_eq(a, L"6") || ct_switch_eq(a, L"f") ||
             ct_switch_eq(a, L"post") || ct_switch_eq(a, L"ctl")) {
      /* accepted for compatibility. */
    }
    else if (ct_is_switch(a)) {
      tu_eprint(L"Error: Unknown option %s.\n", a);
      return 1;
    }
    else if (o.argc < (int)TU_ARRAY(o.args)) {
      o.args[o.argc++] = a;
    }
  }

  switch (o.action) {
    case CM_ADD:
      return cmd_add(&o);
    case CM_DEL:
      return cmd_del(&o);
    case CM_PUT:
      return cmd_put(&o);
    default:
      return cmd_list(&o);
  }
}
