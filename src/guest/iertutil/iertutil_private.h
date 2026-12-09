#ifndef MIME_IERTUTIL_PRIVATE_H
#define MIME_IERTUTIL_PRIVATE_H

#include <winrt/winrt.h>
#include <mime/win32/roapi.h>
#include <mime/win32/winbase.h>
#include <mime/win32/winnls.h>
#include <mime/win32/winuser.h>
#include <mime/win32/shlobj.h>
#include <rtl.h>
#include <stdarg.h>

MIME_DEFINE_GUID(IID_IUriRuntimeClass, 0x9E365E57, 0x48B2, 0x4160, 0x95, 0x6F, 0xC7, 0x38, 0x51, 0x20, 0xBB, 0xFC);
MIME_DEFINE_GUID(IID_IUriRuntimeClassWithAbsoluteCanonicalUri, 0x758D9661, 0x221C, 0x480F, 0xA3, 0x39, 0x50, 0x65,
                 0x66, 0x73, 0xF4, 0x6F);
MIME_DEFINE_GUID(IID_IUriRuntimeClassFactory, 0x44A9796F, 0x723E, 0x4FDF, 0xA2, 0x18, 0x03, 0x3E, 0x75, 0xB0, 0xC0,
                 0x84);
MIME_DEFINE_GUID(IID_IUriEscapeStatics, 0xC1D432BA, 0xC824, 0x4452, 0xA7, 0xFD, 0x51, 0x2B, 0xC3, 0xBB, 0xE9, 0xA1);
MIME_DEFINE_GUID(IID_IWrtStringable, 0x96369F54, 0x8EB6, 0x48F0, 0xAB, 0xCE, 0xC1, 0xB2, 0x11, 0xE6, 0x27, 0xC3);

MIME_DEFINE_GUID(IID_IWwwFormUrlDecoderEntry, 0x125E7431, 0xF678, 0x4E8E, 0xB6, 0x70, 0x20, 0xA9, 0xB0, 0x6C, 0x51,
                 0x2D);
MIME_DEFINE_GUID(IID_IWwwFormUrlDecoderRuntimeClass, 0xD45A0451, 0xF225, 0x4542, 0x92, 0x96, 0x0E, 0x1D, 0xF5, 0xD2,
                 0x54, 0xDF);
MIME_DEFINE_GUID(IID_IWwwFormUrlDecoderRuntimeClassFactory, 0x5B8C6B3D, 0x24AE, 0x41B5, 0xA1, 0xBF, 0xF0, 0xC3, 0xD5,
                 0x44, 0x84, 0x5B);
MIME_DEFINE_GUID(IID_IVectorView_WwwFormUrlDecoderEntry, 0xB1F00D3B, 0x1F06, 0x5117, 0x93, 0xEA, 0x2A, 0x0D, 0x79, 0x11,
                 0x67, 0x01);
MIME_DEFINE_GUID(IID_IIterable_WwwFormUrlDecoderEntry, 0x876BE83B, 0x7218, 0x5BFB, 0xA1, 0x69, 0x83, 0x15, 0x2E, 0xF7,
                 0xE1, 0x46);
MIME_DEFINE_GUID(IID_IIterator_WwwFormUrlDecoderEntry, 0x32E54295, 0x373C, 0x50CB, 0x80, 0xA1, 0x46, 0x8A, 0x99, 0x0C,
                 0xA7, 0x80);

#define E_BOUNDS_ ((HRESULT)0x8000000BL)

/* the setting store of the browser settings wininet reads, after the schema of windows' iertutil. */
typedef struct IE_DEFAULT {
    DWORD Mask;
    DWORD Number;
    const char *Data;
    DWORD Size;
} IE_DEFAULT;

typedef struct IE_PATH {
    const char *Format;
    BYTE Hives;
    USHORT FirstDefault, DefaultCount;
} IE_PATH;

typedef struct IE_VALUE {
    GUID Id;
    DWORD Word;
    USHORT FirstPath, PathCount;
} IE_VALUE;

typedef struct IE_VALUE_PATH {
    const char *Path;
    USHORT Value;
} IE_VALUE_PATH;

typedef struct IE_FILE_PATH {
    DWORD Environment, Flags;
    GUID Folder;
    DWORD FolderFlags;
    const WCHAR *Path;
} IE_FILE_PATH;

typedef struct IE_FILE {
    GUID Id;
    BYTE AppRoot;
    USHORT First, Count;
} IE_FILE;

typedef struct IE_FEATURE {
    GUID Id;
    const WCHAR *Name;
    DWORD Flags;
    BYTE Defaults[54];
} IE_FEATURE;

typedef struct IE_MIME {
    const char *Type;
    DWORD Length;
    const char *Extension;
    DWORD ExtensionSize, Flag;
} IE_MIME;

#define IE_TYPE_BOOL 0
#define IE_TYPE_DWORD 1
#define IE_TYPE_STRING 2
#define IE_TYPE_EXPAND 3
#define IE_TYPE_MULTI 4
#define IE_TYPE_BINARY 5

#define IE_CONFIG_PROCESS_KIND 0x1000002D
#define IE_CONFIG_APP_CONTAINER 0x20000003
#define IE_CONFIG_LOW 0x20000004
#define IE_CONFIG_MEDIUM 0x20000005
#define IE_CONFIG_HIGH 0x20000006

DWORD WINAPI IeConfigDword(DWORD id);
BOOLEAN WINAPI IeConfigBool(DWORD id);
HRESULT IeFromWin32(LONG status);

HRESULT IeUriFactory(IActivationFactory **out);
HRESULT IeDecoderFactory(IActivationFactory **out);
/* the decoder of the fields of a query, its leading "?" skipped. */
HRESULT IeDecoderNew(const WCHAR *query, SIZE_T length, void **out);

#endif
