#ifndef MIME_CERTTOOL_H
#define MIME_CERTTOOL_H

#include "tool.h"
#include <mime/win32/wincrypt.h>
#include <mime/win32/bcrypt.h>
#include <mime/win32/ncrypt.h>

#ifndef CERT_REQUEST_V1
#define CERT_REQUEST_V1 0
#endif

#ifndef X509_EXTENSIONS
#define X509_EXTENSIONS ((LPCSTR)5)
#endif

#ifndef X509_OCTET_STRING
#define X509_OCTET_STRING ((LPCSTR)25)
#endif

#ifndef X509_KEY_USAGE
#define X509_KEY_USAGE ((LPCSTR)14)
#endif

#ifndef X509_BASIC_CONSTRAINTS2
#define X509_BASIC_CONSTRAINTS2 ((LPCSTR)15)
#endif

#ifndef X509_ENHANCED_KEY_USAGE
#define X509_ENHANCED_KEY_USAGE ((LPCSTR)36)
#endif

#ifndef X509_ALTERNATE_NAME
#define X509_ALTERNATE_NAME ((LPCSTR)12)
#endif

#ifndef szOID_KEY_USAGE
#define szOID_KEY_USAGE "2.5.29.15"
#endif

#ifndef szOID_SUBJECT_ALT_NAME2
#define szOID_SUBJECT_ALT_NAME2 "2.5.29.17"
#endif

#ifndef szOID_ISSUER_ALT_NAME2
#define szOID_ISSUER_ALT_NAME2 "2.5.29.18"
#endif

#ifndef szOID_BASIC_CONSTRAINTS2
#define szOID_BASIC_CONSTRAINTS2 "2.5.29.19"
#endif

#ifndef szOID_ENHANCED_KEY_USAGE
#define szOID_ENHANCED_KEY_USAGE "2.5.29.37"
#endif

#ifndef szOID_RSA_certExtensions
#define szOID_RSA_certExtensions "1.2.840.113549.1.9.14"
#endif

#ifndef szOID_NT_PRINCIPAL_NAME
#define szOID_NT_PRINCIPAL_NAME "1.3.6.1.4.1.311.20.2.3"
#endif

#ifndef CERT_NCRYPT_KEY_SPEC
#define CERT_NCRYPT_KEY_SPEC 0xFFFFFFFF
#endif

#ifndef REPORT_NO_PRIVATE_KEY
#define REPORT_NO_PRIVATE_KEY 0x0001
#define REPORT_NOT_ABLE_TO_EXPORT_PRIVATE_KEY 0x0002
#define EXPORT_PRIVATE_KEYS 0x0004
#define PKCS12_INCLUDE_EXTENDED_PROPERTIES 0x0010
#endif

#ifndef CERT_STORE_READONLY_FLAG
#define CERT_STORE_READONLY_FLAG 0x00008000
#endif

#ifndef CERT_STORE_OPEN_EXISTING_FLAG
#define CERT_STORE_OPEN_EXISTING_FLAG 0x00004000
#endif

#ifndef CERT_STORE_CREATE_NEW_FLAG
#define CERT_STORE_CREATE_NEW_FLAG 0x00002000
#endif

#ifndef CERT_STORE_NO_CRYPT_RELEASE_FLAG
#define CERT_STORE_NO_CRYPT_RELEASE_FLAG 0x00000001
#endif

#ifndef CERT_STORE_PROV_PKCS7
#define CERT_STORE_PROV_PKCS7 ((LPCSTR)5)
#endif

#ifndef CERT_STORE_PROV_FILENAME_W
#define CERT_STORE_PROV_FILENAME_W ((LPCSTR)8)
#endif

#ifndef CERT_QUERY_CONTENT_CRL
#define CERT_QUERY_CONTENT_CRL 2
#define CERT_QUERY_CONTENT_CTL 3
#define CERT_QUERY_CONTENT_SERIALIZED_STORE 4
#define CERT_QUERY_CONTENT_SERIALIZED_CERT 5
#define CERT_QUERY_CONTENT_SERIALIZED_CRL 6
#define CERT_QUERY_CONTENT_SERIALIZED_CTL 7
#define CERT_QUERY_CONTENT_PKCS10 11
#define CERT_QUERY_CONTENT_PFX 12
#define CERT_QUERY_CONTENT_CERT_PAIR 13
#define CERT_QUERY_CONTENT_FLAG_ALL 0x00003FFE
#endif

#ifndef CERT_FIND_PUBLIC_KEY
#define CERT_FIND_PUBLIC_KEY (6 << 16)
#endif

#ifndef CRYPT_ENCODE_ALLOC_FLAG
#define CRYPT_ENCODE_ALLOC_FLAG 0x8000
#endif

#ifndef CRYPT_DECODE_ALLOC_FLAG
#define CRYPT_DECODE_ALLOC_FLAG 0x8000
#endif

#ifndef CERT_CHAIN_POLICY_BASE
#define CERT_CHAIN_POLICY_BASE ((LPCSTR)1)
#endif

#ifndef CERT_TRUST_NO_ERROR
#define CERT_TRUST_NO_ERROR 0x00000000
#endif

typedef struct CT_CERT_REQUEST_INFO {
  DWORD dwVersion;
  CERT_NAME_BLOB Subject;
  CERT_PUBLIC_KEY_INFO SubjectPublicKeyInfo;
  DWORD cAttribute;
  PCRYPT_ATTRIBUTE rgAttribute;
} CT_CERT_REQUEST_INFO;

enum {
  CT_KIND_UNKNOWN = 0,
  CT_KIND_CERT = 1,
  CT_KIND_CRL = 2,
  CT_KIND_PKCS7 = 3,
  CT_KIND_PFX = 4,
  CT_KIND_SERIALIZED = 5,
  CT_KIND_PKCS10 = 6,
};

typedef BOOL(WINAPI *CT_PFX_EXPORT_EX)(
  HCERTSTORE store,
  CRYPT_DATA_BLOB *pfx,
  LPCWSTR password,
  void *reserved,
  DWORD flags
);

BOOL ct_read_file(const WCHAR *path, BYTE **out_data, DWORD *out_size);

BOOL ct_write_file(
  const WCHAR *path,
  const BYTE *data,
  DWORD size,
  BOOL force
);

BOOL ct_file_exists(const WCHAR *path);

BOOL ct_is_switch(const WCHAR *arg);

BOOL ct_switch_eq(const WCHAR *arg, const WCHAR *name);

BOOL ct_switch_prefix(
  const WCHAR *arg,
  const WCHAR *prefix,
  const WCHAR **rest
);

HCERTSTORE ct_open_system_store(
  DWORD location,
  const WCHAR *name,
  BOOL readonly,
  BOOL open_existing
);

BOOL ct_parse_location(const WCHAR *name, DWORD *out_location);

const WCHAR *ct_location_name(DWORD location);

BOOL ct_load_store_from_file(
  const WCHAR *path,
  const WCHAR *password,
  DWORD pfx_flags,
  HCERTSTORE *out_store,
  int *out_kind
);

BOOL ct_decode_pem_or_der(
  const BYTE *raw,
  DWORD raw_size,
  BYTE **out_bin,
  DWORD *out_size,
  BOOL *out_base64
);

BOOL ct_cert_is_self_signed(PCCERT_CONTEXT cert);

BOOL ct_cert_is_ca(PCCERT_CONTEXT cert);

BOOL ct_cert_has_private_key(PCCERT_CONTEXT cert);

BOOL ct_cert_hash(
  PCCERT_CONTEXT cert,
  LPCWSTR alg,
  BYTE *out_hash,
  DWORD *io_size
);

void ct_format_hex(
  const BYTE *data,
  DWORD size,
  BOOL spaced,
  BOOL reverse,
  TU_STR *out
);

void ct_format_filetime(const FILETIME *ft, TU_STR *out);

WCHAR *ct_cert_name_dn(const CERT_NAME_BLOB *blob);

WCHAR *ct_cert_simple_name(PCCERT_CONTEXT cert, BOOL issuer);

BOOL ct_cert_matches_id(
  PCCERT_CONTEXT cert,
  DWORD index,
  const WCHAR *id
);

BOOL ct_cert_matches_sha1(PCCERT_CONTEXT cert, const WCHAR *hex);

BOOL ct_cert_matches_name(PCCERT_CONTEXT cert, const WCHAR *name);

void ct_print_cert(PCCERT_CONTEXT cert, int index, BOOL verbose);

void ct_print_crl(PCCRL_CONTEXT crl, int index, BOOL verbose);

BOOL ct_print_pkcs10(const BYTE *der, DWORD size);

BOOL ct_verify_cert(
  PCCERT_CONTEXT cert,
  HCERTSTORE extra_store,
  BOOL url_fetch,
  BOOL verbose,
  DWORD *out_status
);

BOOL ct_encode_extension(
  const char *oid,
  const WCHAR *text,
  BOOL *out_critical,
  BYTE **out_data,
  DWORD *out_size
);

BOOL ct_hash_buffer(
  LPCWSTR alg,
  const BYTE *data,
  DWORD size,
  BYTE *out_hash,
  DWORD *io_size
);

void ct_print_error(const WCHAR *tool, const WCHAR *verb, DWORD err);

CT_PFX_EXPORT_EX ct_get_pfx_export_ex(void);

#endif
