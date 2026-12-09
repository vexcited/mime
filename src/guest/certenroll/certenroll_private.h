#ifndef MIME_CERTENROLL_PRIVATE_H
#define MIME_CERTENROLL_PRIVATE_H

#include <winrt/winrt.h>
#include <mime/win32/roapi.h>
#include <mime/win32/winbase.h>
#include <mime/win32/wincrypt.h>
#include <mime/win32/winrt_streams.h>
#include <rtl.h>

MIME_DEFINE_GUID(IID_ICertificate, 0x333F740C, 0x04D8, 0x43B3, 0xB2, 0x78, 0x8C, 0x5F, 0xCC, 0x9B, 0xE5, 0xA0);
MIME_DEFINE_GUID(IID_ICertificate2, 0x17B8374C, 0x8A25, 0x4D96, 0xA4, 0x92, 0x8F, 0xC2, 0x9A, 0xC4, 0xFD, 0xA6);
MIME_DEFINE_GUID(IID_ICertificate3, 0xBE51A966, 0xAE5F, 0x4652, 0xAC, 0xE7, 0xC6, 0xD7, 0xE7, 0x72, 0x4C, 0xF3);
MIME_DEFINE_GUID(IID_ICertificateInternal, 0x221B8E36, 0x927F, 0x4F68, 0xB5, 0x9D, 0xBD, 0x0A, 0xD9, 0x70, 0x82, 0xF7);
MIME_DEFINE_GUID(IID_ICertificateInternal2, 0x0D1D910F, 0xD275, 0x472A, 0x81, 0x98, 0xAA, 0x2B, 0x3A, 0x8A, 0x23,
                 0xAA);
MIME_DEFINE_GUID(IID_ICertificateFactory, 0x17B4221C, 0x4BAF, 0x44A2, 0x96, 0x08, 0x04, 0xFB, 0x62, 0xB1, 0x69, 0x42);
MIME_DEFINE_GUID(IID_ICertificateKeyUsages, 0x6AC6206F, 0xE1CF, 0x486A, 0xB4, 0x85, 0xA6, 0x9C, 0x83, 0xE4, 0x6F,
                 0xD1);
MIME_DEFINE_GUID(IID_ICertificateExtension, 0x84CF0656, 0xA9E6, 0x454D, 0x8E, 0x45, 0x2E, 0xA7, 0xC4, 0xBC, 0xD5,
                 0x3B);
MIME_DEFINE_GUID(IID_ISubjectAlternativeNameInfo, 0x582859F1, 0x569D, 0x4C20, 0xBE, 0x7B, 0x4E, 0x1C, 0x9A, 0x0B, 0xC5,
                 0x2B);
MIME_DEFINE_GUID(IID_ISubjectAlternativeNameInfo2, 0x437A78C6, 0x1C51, 0x41EA, 0xB3, 0x4A, 0x3D, 0x65, 0x43, 0x98, 0xA3,
                 0x70);
MIME_DEFINE_GUID(IID_IVectorView_String, 0x2F13C006, 0xA03A, 0x5F69, 0xB0, 0x90, 0x75, 0xA4, 0x3E, 0x33, 0x42, 0x3E);
MIME_DEFINE_GUID(IID_IVector_String, 0x98B9ACC1, 0x4B56, 0x532E, 0xAC, 0x73, 0x03, 0xD5, 0x29, 0x1C, 0xCA, 0x90);
MIME_DEFINE_GUID(IID_IIterable_String, 0xE2FCC7C1, 0x3BFC, 0x5A0B, 0xB2, 0xB0, 0x72, 0xE7, 0x69, 0xD1, 0xCB, 0x7E);
MIME_DEFINE_GUID(IID_IIterator_String, 0x8C304EBB, 0x6615, 0x50A4, 0x88, 0x29, 0x87, 0x9E, 0xCD, 0x44, 0x32, 0x36);

#define E_BOUNDS_ ((HRESULT)0x8000000BL)

void CeRelease(void *p);
HRESULT CeString(const WCHAR *text, HSTRING *out);
/* a copy of the bytes for an out array of the runtime, CoTaskMemAlloc'd. */
HRESULT CeArray(const BYTE *data, UINT32 size, UINT32 *length, BYTE **value);
/* an IBuffer over a copy of the bytes, as the one of windows that holds a CoTaskMemAlloc'd block. */
HRESULT CeBuffer(const BYTE *data, UINT32 size, IUnknown **out);

/* ------------------------------------------------------------------ strings.c */

typedef struct STRINGS STRINGS;

/* IVector<String> with its IIterable; the views it gives are copies. */
HRESULT CeStringsNew(STRINGS **out);
IInspectable *CeStringsIface(STRINGS *s);
HRESULT CeStringsAppend(STRINGS *s, const WCHAR *text);
/* the IVectorView<String> of a copy of the strings. */
HRESULT CeStringsView(STRINGS *s, void **out);
/* the strings, each a heap copy, in a heap array. */
HRESULT CeStringsItems(STRINGS *s, WCHAR ***items, UINT32 *count);
void CeStringsFreeItems(WCHAR **items, UINT32 count);
/* an IVectorView<String> of the strings given. */
HRESULT CeStringViewNew(const WCHAR *const *items, UINT32 count, void **out);

/* ------------------------------------------------------------------ certificate.c */

HRESULT CeCertificateFactory(IActivationFactory **out);
/* a Certificate over its own copy of the context. */
HRESULT CeCertificateNew(PCCERT_CONTEXT context, IInspectable **out);
/* BuildChainAsync of the certificate, helped by an IIterable<Certificate> when given. */
HRESULT CeBuildChain(PCCERT_CONTEXT context, IUnknown *certificates, void **operation);

/* ------------------------------------------------------------------ parts.c */

typedef struct KEY_USAGES KEY_USAGES;
typedef struct ALT_NAMES ALT_NAMES;
typedef struct EXTENSION EXTENSION;

HRESULT CeKeyUsagesFactory(IActivationFactory **out);
HRESULT CeKeyUsagesNew(BYTE bits, void **out);
HRESULT CeAltNamesFactory(IActivationFactory **out);
/* the names of a CERT_ALT_NAME_INFO, or none. */
HRESULT CeAltNamesNew(const CERT_ALT_NAME_INFO *info, void **out);
HRESULT CeExtensionFactory(IActivationFactory **out);
/* the value of an extension of the object identifier from the string certreq would take. */
HRESULT CeEncodeExtension(const char *oid, const WCHAR *text, BOOLEAN *critical, BYTE **out, DWORD *size);

#endif
