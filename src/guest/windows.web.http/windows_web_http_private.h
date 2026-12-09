#ifndef MIME_WINDOWS_WEB_HTTP_PRIVATE_H
#define MIME_WINDOWS_WEB_HTTP_PRIVATE_H

#include <winrt/winrt.h>
#include <mime/win32/roapi.h>
#include <mime/win32/wininet.h>
#include "values_iids.h"

MIME_DEFINE_GUID(IID_IHttpBaseProtocolFilter, 0x71C89B09, 0xE131, 0x4B54, 0xA5, 0x3C, 0xEB, 0x43, 0xFF, 0x37, 0xE9,
                 0xBB);
MIME_DEFINE_GUID(IID_IHttpBaseProtocolFilter2, 0x2EC30013, 0x9427, 0x4900, 0xA0, 0x17, 0xFA, 0x7D, 0xA3, 0xB5, 0xC9,
                 0xAE);
MIME_DEFINE_GUID(IID_IHttpBaseProtocolFilter3, 0xD43F4D4C, 0xBD42, 0x43AE, 0x87, 0x17, 0xAD, 0x2C, 0x8F, 0x4B, 0x29,
                 0x37);
MIME_DEFINE_GUID(IID_IHttpBaseProtocolFilter4, 0x9FE36CCF, 0x2983, 0x4893, 0x94, 0x1F, 0xEB, 0x51, 0x8C, 0xA8, 0xCE,
                 0xF9);
MIME_DEFINE_GUID(IID_IHttpBaseProtocolFilter5, 0x416E4993, 0x31E3, 0x4816, 0xBF, 0x09, 0xE0, 0x18, 0xEE, 0x8D, 0xC1,
                 0xF5);
MIME_DEFINE_GUID(IID_IInitializeWithCoreWindow, 0x188F20D6, 0x9873, 0x464A, 0xAC, 0xE5, 0x57, 0xE0, 0x10, 0xF4, 0x65,
                 0xE6);
MIME_DEFINE_GUID(IID_IInitializeWithWindow, 0x3E68D4BD, 0x7135, 0x4D10, 0x80, 0x18, 0x9F, 0xB6, 0xD9, 0xF3, 0x3F, 0xA1);
MIME_DEFINE_GUID(IID_ICoreWindowInterop, 0x45D64A29, 0xA63E, 0x4CB6, 0xB4, 0x98, 0x57, 0x81, 0xD2, 0x98, 0xCB, 0x4F);
MIME_DEFINE_GUID(IID_IHttpFilter, 0xA4CB6DD5, 0x0902, 0x439E, 0xBF, 0xD7, 0xE1, 0x25, 0x52, 0xB1, 0x65, 0xCE);
MIME_DEFINE_GUID(IID_IHttpCacheControl, 0xC77E1CB4, 0x3CEA, 0x4EB5, 0xAC, 0x85, 0x04, 0xE1, 0x86, 0xE6, 0x3A, 0xB7);
MIME_DEFINE_GUID(IID_IHttpClient, 0x7FDA1151, 0x3574, 0x4880, 0xA8, 0xBA, 0xE6, 0xB1, 0xE0, 0x06, 0x1F, 0x3D);
MIME_DEFINE_GUID(IID_IHttpClientFactory, 0xC30C4ECA, 0xE3FA, 0x4F99, 0xAF, 0xB4, 0x63, 0xCC, 0x65, 0x00, 0x94, 0x62);
MIME_DEFINE_GUID(IID_IHttpMethod, 0x728D4022, 0x700D, 0x4FE0, 0xAF, 0xA5, 0x40, 0x29, 0x9C, 0x58, 0xDB, 0xFD);
MIME_DEFINE_GUID(IID_IHttpMethodFactory, 0x3C51D10D, 0x36D7, 0x40F8, 0xA8, 0x6D, 0xE7, 0x59, 0xCA, 0xF2, 0xF8, 0x3F);
MIME_DEFINE_GUID(IID_IHttpMethodStatics, 0x64D171F0, 0xD99A, 0x4153, 0x8D, 0xC6, 0xD6, 0x8C, 0xC4, 0xCC, 0xE3, 0x17);
MIME_DEFINE_GUID(IID_IHttpRequestMessage, 0xF5762B3C, 0x74D4, 0x4811, 0xB5, 0xDC, 0x9F, 0x8B, 0x4E, 0x2F, 0x9A, 0xBF);
MIME_DEFINE_GUID(IID_IHttpRequestMessageFactory, 0x5BAC994E, 0x3886, 0x412E, 0xAE, 0xC3, 0x52, 0xEC, 0x7F, 0x25, 0x61,
                 0x6F);
MIME_DEFINE_GUID(IID_IHttpResponseMessage, 0xFEE200FB, 0x8664, 0x44E0, 0x95, 0xD9, 0x42, 0x69, 0x61, 0x99, 0xBF, 0xFC);
MIME_DEFINE_GUID(IID_IHttpResponseMessageFactory, 0x52A8AF99, 0xF095, 0x43DA, 0xB6, 0x0F, 0x7C, 0xFC, 0x2B, 0xC7, 0xEA,
                 0x2F);
MIME_DEFINE_GUID(IID_IHttpContent, 0x6B14A441, 0xFBA7, 0x4BD2, 0xAF, 0x0A, 0x83, 0x9D, 0xE7, 0xC2, 0x95, 0xDA);
MIME_DEFINE_GUID(IID_IHttpContentHeaderCollection, 0x40612A44, 0x47AE, 0x4B7E, 0x91, 0x24, 0x69, 0x62, 0x8B, 0x64, 0xAA,
                 0x18);
MIME_DEFINE_GUID(IID_IHttpRequestHeaderCollection, 0xAF40329B, 0xB544, 0x469B, 0x86, 0xB9, 0xAC, 0x3D, 0x46, 0x6F, 0xEA,
                 0x36);
MIME_DEFINE_GUID(IID_IHttpResponseHeaderCollection, 0x7A990969, 0xFA3F, 0x41ED, 0xAA, 0xC6, 0xBF, 0x95, 0x79, 0x75,
                 0xC1, 0x6B);
MIME_DEFINE_GUID(IID_IHttpContentRangeHeaderValue, 0x04D967D3, 0xA4F6, 0x495C, 0x95, 0x30, 0x85, 0x79, 0xFC, 0xBA, 0x8A,
                 0xA9);
MIME_DEFINE_GUID(IID_IInputStream, 0x905A0FE2, 0xBC53, 0x11DF, 0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA);
MIME_DEFINE_GUID(IID_IBuffer, 0x905A0FE0, 0xBC53, 0x11DF, 0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA);
MIME_DEFINE_GUID(IID_IBufferByteAccess, 0x905A0FEF, 0xBC53, 0x11DF, 0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA);
MIME_DEFINE_GUID(IID_IWrtStringable, 0x96369F54, 0x8EB6, 0x48F0, 0xAB, 0xCE, 0xC1, 0xB2, 0x11, 0xE6, 0x27, 0xC3);
MIME_DEFINE_GUID(IID_IReference_UInt64, 0x6755E376, 0x53BB, 0x568B, 0xA1, 0x1D, 0x17, 0x23, 0x98, 0x68, 0x30, 0x9E);
MIME_DEFINE_GUID(IID_IPropertyValueStatics_, 0x629BDBC8, 0xD932, 0x4FF4, 0x96, 0xB9, 0x8D, 0x96, 0xC5, 0xC1, 0xE8,
                 0x58);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_Response, 0x5D144364, 0x77D7, 0x5ECA, 0x8B, 0x09, 0x93, 0x6A, 0x69,
                 0x44, 0x66, 0x52);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_InputStream_UInt64, 0x455AA601, 0xF13E, 0x5DEE, 0xB9, 0xCB, 0x16, 0xB5,
                 0x31, 0x99, 0x63, 0x27);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_Buffer_UInt64, 0xAD960E7F, 0xD73B, 0x56E4, 0xA5, 0x8C, 0x6E, 0xC7,
                 0x67, 0x8C, 0xFD, 0x88);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_String_UInt64, 0xC8BBCB29, 0x6B64, 0x5CE2, 0xA8, 0x31, 0x03, 0x8F,
                 0x6E, 0x02, 0x19, 0x9E);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_UInt64_UInt64, 0x8F1DB6E3, 0x6556, 0x5516, 0x82, 0x5C, 0x10, 0x21,
                 0xEE, 0x27, 0xCD, 0x0C);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_Buffer_UInt32, 0xD26B2819, 0x897F, 0x5C7D, 0x84, 0xD6, 0x56, 0xD7,
                 0x96, 0x56, 0x14, 0x31);
MIME_DEFINE_GUID(IID_IMap_String_String, 0xF6D1F700, 0x49C2, 0x52AE, 0x81, 0x54, 0x82, 0x6F, 0x99, 0x08, 0x77, 0x3C);
MIME_DEFINE_GUID(IID_IIterable_Pair_String_String, 0xE9BDAAF0, 0xCBF6, 0x5C72, 0xBE, 0x90, 0x29, 0xCB, 0xF3, 0xA1, 0x31,
                 0x9B);
MIME_DEFINE_GUID(IID_IIterator_Pair_String_String, 0x05EB86F1, 0x7140, 0x5517, 0xB8, 0x8D, 0xCB, 0xAE, 0xBE, 0x57, 0xE6,
                 0xB1);
MIME_DEFINE_GUID(IID_IKeyValuePair_String_String, 0x60310303, 0x49C5, 0x52E6, 0xAB, 0xC6, 0xA9, 0xB3, 0x6E, 0xCC, 0xC7,
                 0x16);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_Buffer_HttpProgress, 0x88D9BB75, 0xAFB4, 0x5F32, 0x9D, 0x7E, 0xD3,
                 0xBF, 0x37, 0x85, 0x35, 0x4C);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_InputStream_HttpProgress, 0x0B97C784, 0xDF17, 0x571F, 0x83, 0x37, 0x44,
                 0x7D, 0xFF, 0x06, 0x8A, 0x9C);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_String_HttpProgress, 0x91ECBE45, 0xE889, 0x5518, 0xBD, 0x8D, 0xC5,
                 0xBD, 0xE1, 0x63, 0x10, 0x9B);

MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_RequestResult, 0x97388336, 0x2EAC, 0x5D76, 0xB2, 0x28, 0xD3, 0x2E,
                 0xF9, 0xA3, 0x81, 0x75);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_GetBufferResult, 0xB128FBC4, 0x19C0, 0x5FE1, 0xAE, 0xC6, 0xD2, 0xE6,
                 0x4B, 0xD2, 0x28, 0x62);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_GetInputStreamResult, 0x6E1CE5AC, 0xC10B, 0x5D09, 0xAD, 0x43, 0xF4,
                 0xDD, 0xEA, 0xDA, 0x85, 0x7A);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_GetStringResult, 0x7382F299, 0xBBBD, 0x5BD3, 0xB1, 0x43, 0x88, 0x87,
                 0xC6, 0x27, 0x92, 0x9B);
MIME_DEFINE_GUID(IID_IIterable_IHttpContent, 0xF102157F, 0xB482, 0x5736, 0x9D, 0x12, 0xC6, 0x83, 0xBC, 0x49, 0x49,
                 0x42);
MIME_DEFINE_GUID(IID_IIterator_IHttpContent, 0x59F44F31, 0x695E, 0x5AF7, 0xA3, 0xC5, 0x85, 0xC0, 0x19, 0x39, 0xCE,
                 0xC8);
MIME_DEFINE_GUID(IID_IAsyncOperationWithProgress_UInt32_UInt32, 0xECCB574A, 0xC684, 0x5572, 0xA6, 0x79, 0x6B, 0x08,
                 0x42, 0xCF, 0xB5, 0x7F);
MIME_DEFINE_GUID(IID_IHttpStringContentFactory, 0x46649D5B, 0x2E93, 0x48EB, 0x8E, 0x61, 0x19, 0x67, 0x78, 0x78, 0xE5,
                 0x7F);
MIME_DEFINE_GUID(IID_IHttpBufferContentFactory, 0xBC20C193, 0xC41F, 0x4FF7, 0x91, 0x23, 0x64, 0x35, 0x73, 0x6E, 0xAD,
                 0xC2);
MIME_DEFINE_GUID(IID_IHttpStreamContentFactory, 0xF3E64D9D, 0xF725, 0x407E, 0x94, 0x2F, 0x0E, 0xDA, 0x18, 0x98, 0x09,
                 0xF4);
MIME_DEFINE_GUID(IID_IHttpFormUrlEncodedContentFactory, 0x43F0138C, 0x2F73, 0x4302, 0xB5, 0xF3, 0xEA, 0xE9, 0x23, 0x8A,
                 0x5E, 0x01);
MIME_DEFINE_GUID(IID_IHttpMultipartContent, 0xDF916AFF, 0x9926, 0x4AC9, 0xAA, 0xF1, 0xE0, 0xD0, 0x4E, 0xF0, 0x9B, 0xB9);
MIME_DEFINE_GUID(IID_IHttpMultipartContentFactory, 0x7EB42E62, 0x0222, 0x4F20, 0xB3, 0x72, 0x47, 0xD5, 0xDB, 0x5D, 0x33,
                 0xB4);
MIME_DEFINE_GUID(IID_IHttpMultipartFormDataContent, 0x64D337E2, 0xE967, 0x4624, 0xB6, 0xD1, 0xCF, 0x74, 0x60, 0x4A,
                 0x4A, 0x42);
MIME_DEFINE_GUID(IID_IHttpMultipartFormDataContentFactory, 0xA04D7311, 0x5017, 0x4622, 0x93, 0xA8, 0x49, 0xB2, 0x4A,
                 0x4F, 0xCB, 0xFC);
MIME_DEFINE_GUID(IID_IHttpRequestResult, 0x6ACF4DA8, 0xB5EB, 0x4A35, 0xA9, 0x02, 0x42, 0x17, 0xFB, 0xE8, 0x20, 0xC5);
MIME_DEFINE_GUID(IID_IHttpGetBufferResult, 0x53D08E7C, 0xE209, 0x404E, 0x9A, 0x49, 0x74, 0x2D, 0x82, 0x36, 0xFD, 0x3A);
MIME_DEFINE_GUID(IID_IHttpGetInputStreamResult, 0xD5D63463, 0x13AA, 0x4EE0, 0xBE, 0x95, 0xA0, 0xC3, 0x9F, 0xE9, 0x12,
                 0x03);
MIME_DEFINE_GUID(IID_IHttpGetStringResult, 0x9BAC466D, 0x8509, 0x4775, 0xB1, 0x6D, 0x89, 0x53, 0xF4, 0x7A, 0x7F, 0x5F);
MIME_DEFINE_GUID(IID_IHttpClient2, 0xCDD83348, 0xE8B7, 0x4CEC, 0xB1, 0xB0, 0xDC, 0x45, 0x5F, 0xE7, 0x2C, 0x92);
MIME_DEFINE_GUID(IID_IHttpClient3, 0x1172FD01, 0x9899, 0x4194, 0x96, 0x3F, 0x8F, 0x9D, 0x72, 0xA7, 0xEC, 0x15);
MIME_DEFINE_GUID(IID_IHttpRequestMessage2, 0xC3C60489, 0x62C2, 0x4A3F, 0x95, 0x54, 0x22, 0x6E, 0x7C, 0x60, 0xBD, 0x96);
MIME_DEFINE_GUID(IID_IOutputStream, 0x905A0FE6, 0xBC53, 0x11DF, 0x8C, 0x49, 0x00, 0x1E, 0x4F, 0xC6, 0x86, 0xDA);
MIME_DEFINE_GUID(IID_IUriRuntimeClassFactory_, 0x44A9796F, 0x723E, 0x4FDF, 0xA2, 0x18, 0x03, 0x3E, 0x75, 0xB0, 0xC0,
                 0x84);
MIME_DEFINE_GUID(IID_IBufferFactory_, 0x71AF914D, 0xC10F, 0x484B, 0xBC, 0x50, 0x14, 0xBC, 0x62, 0x3B, 0x3A, 0x27);

MIME_DEFINE_GUID(IID_IVector_ChainValidationResult, 0xD7828CF7, 0x4301, 0x58D3, 0xAA, 0xB5, 0x06, 0xE5, 0xEE, 0xFC,
                 0xF7, 0x9F);
MIME_DEFINE_GUID(IID_IVectorView_ChainValidationResult, 0xCB383486, 0xC2BC, 0x5756, 0x91, 0x2D, 0x6A, 0x70, 0x8A, 0x07,
                 0xE5, 0xBD);
MIME_DEFINE_GUID(IID_IIterable_ChainValidationResult, 0x2628F58F, 0x3F02, 0x54F2, 0x80, 0x8F, 0xE1, 0x11, 0x77, 0x09,
                 0xD6, 0xD0);
MIME_DEFINE_GUID(IID_IIterator_ChainValidationResult, 0x8BCAD2B7, 0x0E3B, 0x5EAE, 0xBF, 0x69, 0xE1, 0xF6, 0xD9, 0xC8,
                 0x88, 0xF8);
MIME_DEFINE_GUID(IID_IVectorView_Certificate, 0x963F7013, 0x77C2, 0x51C5, 0x80, 0x38, 0xB5, 0xBC, 0xEF, 0x63, 0x3E,
                 0xDB);
MIME_DEFINE_GUID(IID_IIterable_Certificate, 0x0C7D1423, 0xE8FD, 0x5A91, 0xB5, 0x5C, 0x8B, 0xFB, 0xE7, 0xAC, 0x2D, 0x40);
MIME_DEFINE_GUID(IID_IHttpTransportInformation, 0x70127198, 0xC6A7, 0x4ED0, 0x83, 0x3A, 0x83, 0xFD, 0x8B, 0x8F, 0x17,
                 0x8D);
MIME_DEFINE_GUID(IID_IPasswordCredential, 0x6AB18989, 0xC720, 0x41A7, 0xA6, 0xC1, 0xFE, 0xAD, 0xB3, 0x63, 0x29, 0xA0);
MIME_DEFINE_GUID(IID_IIterator_Certificate, 0x676FC159, 0xF15C, 0x58BD, 0x91, 0xA7, 0x28, 0xF7, 0xE7, 0x95, 0xC7, 0x56);
MIME_DEFINE_GUID(IID_IHttpCookie, 0x1F5488E2, 0xCC2D, 0x4779, 0x86, 0xA7, 0x88, 0xF1, 0x06, 0x87, 0xD2, 0x49);
MIME_DEFINE_GUID(IID_IHttpCookieFactory, 0x6A0585A9, 0x931C, 0x4CD1, 0xA9, 0x6D, 0xC2, 0x17, 0x01, 0x78, 0x5C, 0x5F);
MIME_DEFINE_GUID(IID_IHttpCookieManager, 0x7A431780, 0xCD4F, 0x4E57, 0xA8, 0x4A, 0x5B, 0x0A, 0x53, 0xD6, 0xBB, 0x96);
MIME_DEFINE_GUID(IID_IVectorView_HttpCookie, 0x0064C4F6, 0x3FCA, 0x5823, 0x9D, 0x92, 0x86, 0xC4, 0x0B, 0x28, 0xAD,
                 0xBC);
MIME_DEFINE_GUID(IID_IIterable_HttpCookie, 0x0EB9FA36, 0x88DE, 0x590D, 0x8E, 0xA0, 0xB6, 0x13, 0xD0, 0xAB, 0x01, 0x5F);
MIME_DEFINE_GUID(IID_IIterator_HttpCookie, 0x626BC177, 0x8403, 0x5030, 0xA8, 0x8C, 0x74, 0x85, 0xCC, 0x89, 0xD7, 0x30);
MIME_DEFINE_GUID(IID_IReference_DateTime, 0x5541D8A7, 0x497C, 0x5AA4, 0x86, 0xFC, 0x77, 0x13, 0xAD, 0xBF, 0x2A, 0x2C);
MIME_DEFINE_GUID(IID_IReference_TimeSpan, 0x604D0C4C, 0x91DE, 0x5C2A, 0x93, 0x5F, 0x36, 0x2F, 0x13, 0xEA, 0xF8, 0x00);
MIME_DEFINE_GUID(IID_IReference_UInt32, 0x513EF3AF, 0xE784, 0x5325, 0xA9, 0x1E, 0x97, 0xC2, 0xB8, 0x11, 0x1C, 0xF3);
MIME_DEFINE_GUID(IID_IReference_Double, 0x2F2D6C29, 0x5473, 0x5F3E, 0x92, 0xE7, 0x96, 0x57, 0x2B, 0xB9, 0x90, 0xE2);
MIME_DEFINE_GUID(IID_IMap_String_Object, 0x1B0D3570, 0x0877, 0x5EC2, 0x8A, 0x2C, 0x3B, 0x95, 0x39, 0x50, 0x6A, 0xCA);
MIME_DEFINE_GUID(IID_IMapView_String_String, 0xAC7F26F2, 0xFEB7, 0x5B2A, 0x8A, 0xC4, 0x34, 0x5B, 0xC6,
                 0x2C, 0xAE, 0xDE);

#define E_BOUNDS_ ((HRESULT)0x8000000BL)
#define INET_E_SECURITY_PROBLEM ((HRESULT)0x800C000EL)
/* HTTP_E_STATUS_UNEXPECTED, and the base the status codes of 3xx to 5xx are added to. */
#define HTTP_E_STATUS_UNEXPECTED ((HRESULT)0x80190001L)
#define HTTP_E_STATUS_BASE 0x80190000u

#define SLOT(p, i) ((*(void ***)(p))[i])

void HttpRelease(void *p);
void HttpAddRef(void *p);
HRESULT HttpString(const WCHAR *text, SIZE_T length, HSTRING *out);

/* ------------------------------------------------------------------ headers.c */

typedef enum HEADERS_KIND { HEADERS_REQUEST, HEADERS_RESPONSE, HEADERS_CONTENT } HEADERS_KIND;
typedef struct HEADERS HEADERS;

HRESULT HttpHeadersNew(HEADERS_KIND kind, HEADERS **out);
BOOL HttpIsContentHeader(const WCHAR *name, SIZE_T length);
/* the default interface of the collection, which holds its reference. */
IInspectable *HttpHeadersIface(HEADERS *h);
HEADERS *HttpHeadersOf(void *iface);
/* a header set to that value, or removed for nullptr. */
HRESULT HttpHeadersSet(HEADERS *h, const WCHAR *name, const WCHAR *value);
/* a value added to a name already there joins its values with ", ". */
HRESULT HttpHeadersAppend(HEADERS *h, const WCHAR *name, SIZE_T name_length, const WCHAR *value, SIZE_T value_length);
/* the value of a name, a heap string, nullptr when the name is not there. */
WCHAR *HttpHeadersFind(HEADERS *h, const WCHAR *name);
/* every header as "name: value" lines ending in CRLF, a heap string. */
WCHAR *HttpHeadersText(HEADERS *h);
/* the names of one collection that another does not have yet. */
HRESULT HttpHeadersMerge(HEADERS *to, HEADERS *from);
HRESULT HttpBoxUInt64(UINT64 value, void **out);
HRESULT HttpRangeFactory(IActivationFactory **out);
HRESULT HttpContentHeadersFactory(IActivationFactory **out);
/* IReference<DateTime>, IReference<TimeSpan>, IReference<UInt32> and IReference<Double> of the PropertyValue class. */
HRESULT HttpBoxDateTime(INT64 ticks, void **out);
HRESULT HttpBoxTimeSpan(INT64 ticks, void **out);
HRESULT HttpBoxUInt32(UINT32 value, void **out);
HRESULT HttpBoxDouble(double value, void **out);
/* the value of an IReference of a 64-bit or a 32-bit type. */
HRESULT HttpUnbox64(IUnknown *reference, INT64 *out);
HRESULT HttpUnbox32(IUnknown *reference, UINT32 *out);

/* ------------------------------------------------------------------ values.c and bound.c */

/* the kinds of the typed header values; methods and languages are kinds of elements of collections. */
typedef enum VALUE_KIND {
    KIND_NAME_VALUE,
    KIND_MEDIA_TYPE,
    KIND_MEDIA_TYPE_QUALITY,
    KIND_CODING,
    KIND_CODING_QUALITY,
    KIND_LANGUAGE_QUALITY,
    KIND_CREDENTIALS,
    KIND_CHALLENGE,
    KIND_CONNECTION,
    KIND_COOKIE_PAIR,
    KIND_EXPECTATION,
    KIND_TRANSFER,
    KIND_PRODUCT,
    KIND_PRODUCT_INFO,
    KIND_DISPOSITION,
    KIND_DATE_OR_DELTA,
    KIND_LANGUAGE,
    KIND_HOST,
    KIND_METHOD,
} VALUE_KIND;

typedef struct VALUE VALUE;
typedef struct VECTOR VECTOR;

typedef struct VECTOR_TYPE {
    const IID *Vector, *View, *Iterable, *Iterator, *Element;
    LPCWSTR VectorName, ViewName, IteratorName;
} VECTOR_TYPE;

/* the header a collection is bound to. */
typedef struct VECTOR_BINDING {
    HEADERS *Headers;
    const WCHAR *Name;
    BOOL CacheDirectives;
} VECTOR_BINDING;

VALUE *HttpValueNew(VALUE_KIND kind, const WCHAR *a, const WCHAR *b);
VALUE *HttpValueParse(const WCHAR *text, SIZE_T length, VALUE_KIND kind);
HRESULT HttpValueParseList(const WCHAR *text, SIZE_T length, VALUE_KIND kind, VALUE ***out, UINT32 *count);
/* the text of a value, a heap string. */
WCHAR *HttpValueText(VALUE *v);
IInspectable *HttpValueIface(VALUE *v);
/* our value of that kind behind an interface, nullptr for another. */
VALUE *HttpValueOf(void *iface, VALUE_KIND kind);
/* a value of ours for any object of that kind, referenced: another program's is read through its text. */
VALUE *HttpValueFrom(IUnknown *object, VALUE_KIND kind);
const WCHAR *HttpValueName(VALUE *v);
/* the callback a value calls after it changes, one at a time. */
void HttpValueWatch(VALUE *v, void (*callback)(void *context), void *context);
HRESULT HttpValueFactory(const WCHAR *name, IActivationFactory **out);
const VECTOR_TYPE *HttpValueVectorType(VALUE_KIND kind);
const IID *HttpValueIid(VALUE_KIND kind);
WCHAR HttpValueSeparator(VALUE_KIND kind);
void HttpFormatDate(INT64 ticks, WCHAR text[32]);
BOOL HttpParseDate(const WCHAR *text, INT64 *ticks);

/* a vector of values of that kind, bound to a header when a binding is given. */
HRESULT HttpValueVectorNew(VALUE_KIND kind, const VECTOR_BINDING *binding, void (*changed)(void *context),
                           void *context, IUnknown **out);
/* the values of a vector, each referenced, in a heap array. */
HRESULT HttpValueVectorItems(IUnknown *vector, VALUE ***items, UINT32 *count);
HRESULT HttpValueVectorAppend(IUnknown *vector, VALUE *value);
HRESULT HttpValueVectorRemove(IUnknown *vector, VALUE *value);

/* ------------------------------------------------------------------ message.c */

typedef struct REQUEST REQUEST;
typedef struct RESPONSE RESPONSE;
typedef struct CONTENT CONTENT;

HRESULT HttpMethodFactory(IActivationFactory **out);
HRESULT HttpRequestFactory(IActivationFactory **out);
HRESULT HttpResponseFactory(IActivationFactory **out);
HRESULT HttpMethodNew(const WCHAR *name, void **out);
HRESULT HttpRequestNew(IUnknown *method, IUnknown *uri, REQUEST **out);
IInspectable *HttpRequestIface(REQUEST *r);
/* our request behind an IHttpRequestMessage, nullptr for another. */
REQUEST *HttpRequestOf(void *iface);
/* what a send needs of a request, each referenced or a heap string. */
HRESULT HttpRequestParts(REQUEST *r, HSTRING *method, HSTRING *url, HEADERS **headers, IUnknown **content);
HRESULT HttpResponseNew(UINT32 status, RESPONSE **out);
IInspectable *HttpResponseIface(RESPONSE *r);
RESPONSE *HttpResponseOf(void *iface);
/* the parts a send fills in; the content and the request are taken over. */
void HttpResponseFill(RESPONSE *r, const WCHAR *reason, INT32 version, IInspectable *request, IInspectable *content);
HEADERS *HttpResponseHeaders(RESPONSE *r);
HEADERS *HttpRequestHeaders(REQUEST *r);
/* the HttpTransportInformation of the message, referenced. */
IUnknown *HttpRequestTransport(REQUEST *r);
/* the url the message is being sent to now, the request uri replaced when a redirect changed it. */
void HttpRequestSending(REQUEST *r, const WCHAR *url);

/* ------------------------------------------------------------------ transport.c */

HRESULT HttpTransportNew(IUnknown **out);
/* what the secure connection of a request being sent to that url tells of the server, or nothing for http. */
void HttpTransportUpdate(IUnknown *transport, HINTERNET request, const WCHAR *url);
/* S_OK for a status of 2xx, else the HTTP_E_STATUS windows fails with. */
HRESULT HttpStatusError(UINT32 status);
UINT32 HttpResponseStatus(RESPONSE *r);
/* the content of a response, referenced, nullptr when there is none. */
IInspectable *HttpResponseContent(RESPONSE *r);

/* ------------------------------------------------------------------ progress.c */

/* HttpProgress and its stages. */
typedef struct HTTP_PROGRESS {
    INT32 Stage;
    UINT64 BytesSent;
    IUnknown *TotalBytesToSend;
    UINT64 BytesReceived;
    IUnknown *TotalBytesToReceive;
    UINT32 Retries;
} HTTP_PROGRESS;

enum {
    STAGE_NONE = 0,
    STAGE_CONNECTING = 30,
    STAGE_SENDING_HEADERS = 50,
    STAGE_SENDING_CONTENT = 60,
    STAGE_WAITING = 70,
    STAGE_RECEIVING_HEADERS = 80,
    STAGE_RECEIVING_CONTENT = 90,
};

/* HttpCompletionOption */
enum { CONTENT_READ, HEADERS_READ };

/* reports to the progress handler of an operation, when there is one. */
void HttpReportProgress(WRT_ASYNC *operation, const HTTP_PROGRESS *progress);
void HttpReportUInt64(WRT_ASYNC *operation, UINT64 value);
void HttpReportUInt32(WRT_ASYNC *operation, UINT32 value);
/* waits for an operation of any kind to end, then gives its results through the GetResults of that slot. */
HRESULT HttpWait(IUnknown *operation, int results_slot, void *result);
/* a Windows.Storage.Streams.Buffer holding the bytes, and the bytes of any IBuffer. */
HRESULT HttpNewBuffer(const BYTE *data, UINT64 size, IUnknown **out);
HRESULT HttpBufferBytes(IUnknown *buffer, BYTE **bytes, UINT32 *capacity, UINT32 *length);

/* ------------------------------------------------------------------ collections.c */

/*
 * a vector of an enumeration, IVector<T> with its IIterable, or the IVectorView of a copy. valid, when given,
 * tells the values a vector takes; the others are refused with E_INVALIDARG.
 */
typedef struct ENUM_VECTOR_TYPE {
    const IID *Vector, *View, *Iterable, *Iterator;
    LPCWSTR VectorName, ViewName, IteratorName;
    BOOL (*Valid)(INT32 value);
} ENUM_VECTOR_TYPE;

HRESULT HttpEnumVectorNew(const ENUM_VECTOR_TYPE *type, BOOL read_only, const INT32 *items, UINT32 count, void **out);
/* a copy of the values of one of our vectors, a heap array. */
HRESULT HttpEnumVectorItems(void *vector, INT32 **items, UINT32 *count);
extern const ENUM_VECTOR_TYPE HttpChainValidationResults;
/* an IVectorView<Certificate> of the certificates given, each referenced. */
HRESULT HttpCertificateViewNew(IUnknown *const *items, UINT32 count, void **out);

/* ------------------------------------------------------------------ content.c */

typedef struct TRANSFER {
    volatile LONG Refs;
    HINTERNET Connection;
    HINTERNET volatile Request;
} TRANSFER;

void HttpTransferRelease(TRANSFER *t);
/* closes the request of a transfer, which ends what reads it with ERROR_INTERNET_OPERATION_CANCELLED. */
void HttpTransferAbort(TRANSFER *t);
/* the content of a response read from a transfer, which it takes over. */
HRESULT HttpContentNew(TRANSFER *transfer, CONTENT **out);
IInspectable *HttpContentIface(CONTENT *c);
CONTENT *HttpContentOf(void *iface);
HEADERS *HttpContentHeaders(CONTENT *c);
/*
 * the whole content read into memory, once, reporting to the operation the bytes as they come: as an HttpProgress
 * made from the one given, or as a count when none is.
 */
HRESULT HttpContentBuffer(CONTENT *c, WRT_ASYNC *operation, const HTTP_PROGRESS *progress);
HRESULT HttpContentReadAll(CONTENT *c, BYTE **data, UINT64 *size);
HRESULT HttpContentInputStream(CONTENT *c, void **out);
HRESULT HttpContentBufferObject(CONTENT *c, void **out);
HRESULT HttpContentString(CONTENT *c, HSTRING *out);
/*
 * the bytes and the headers of any IHttpContent, for a body: ours read in place, another's through its
 * ReadAsBufferAsync into a heap copy that *owned says to free. its headers as "name: value" lines, a heap string.
 */
HRESULT HttpContentBody(IUnknown *content, BYTE **data, UINT64 *size, BOOL *owned, WCHAR **headers);
HRESULT HttpStringContentFactory(IActivationFactory **out);
HRESULT HttpBufferContentFactory(IActivationFactory **out);
HRESULT HttpStreamContentFactory(IActivationFactory **out);
HRESULT HttpFormContentFactory(IActivationFactory **out);
HRESULT HttpMultipartContentFactory(IActivationFactory **out);
HRESULT HttpFormDataContentFactory(IActivationFactory **out);

/* ------------------------------------------------------------------ filter.c */

typedef struct FILTER FILTER;

HRESULT HttpFilterFactory(IActivationFactory **out);
HRESULT HttpFilterNew(FILTER **out);
IInspectable *HttpFilterIface(FILTER *f);
/* our filter behind an interface of it, nullptr for another. */
FILTER *HttpFilterOf(void *iface);
/* the certificate errors to ignore and the credentials of the filter, set on a request handle. */
HRESULT HttpFilterApply(FILTER *f, HINTERNET request, DWORD *ignorable);

/* what the operation of a send gives: the response, or its content read one way, or one of those as a result. */
typedef enum SEND_RESULT {
    RESULT_RESPONSE,
    RESULT_BUFFER,
    RESULT_STREAM,
    RESULT_STRING,
    RESULT_TRY_RESPONSE,
    RESULT_TRY_BUFFER,
    RESULT_TRY_STREAM,
    RESULT_TRY_STRING,
} SEND_RESULT;

/* the request sent on the thread pool through the filter; the operation of that result. */
HRESULT HttpSendAsync(FILTER *f, REQUEST *request, INT32 option, SEND_RESULT result, void **out);

/* the operation type of a send of that result, as the filter and the client hand them out. */
/* the completed and progress handlers of the operations, which the operations keep as agile references. */
MIME_DEFINE_GUID(IID_Completed_U64_U64, 0xD2024E41, 0x5500, 0x5B5A, 0xBA, 0x46, 0xCB, 0x70, 0x09, 0x59, 0x6A, 0x2F);
MIME_DEFINE_GUID(IID_Progress_U64_U64, 0xFFB2B65D, 0x4120, 0x5D13, 0x82, 0x6D, 0x10, 0x78, 0x51, 0xE6, 0xBB, 0x1C);
MIME_DEFINE_GUID(IID_Completed_Buffer_U64, 0xABC81235, 0x39C7, 0x59BF, 0x99, 0x48, 0x2D, 0x14, 0xA9, 0x3D, 0x40, 0xFD);
MIME_DEFINE_GUID(IID_Progress_Buffer_U64, 0xD17F5EB6, 0xB422, 0x5E26, 0xA8, 0x17, 0x7E, 0x0F, 0xD0, 0x8F, 0x75, 0xD5);
MIME_DEFINE_GUID(IID_Completed_Stream_U64, 0x8DB69706, 0x3DD1, 0x5A28, 0x98, 0x6A, 0x93, 0xBE, 0x07, 0x76, 0xD9, 0xC3);
MIME_DEFINE_GUID(IID_Progress_Stream_U64, 0xF9B2E7F6, 0x762F, 0x50DB, 0x95, 0xDD, 0x7F, 0x6C, 0x6E, 0xC4, 0x70, 0x90);
MIME_DEFINE_GUID(IID_Completed_String_U64, 0xBD75EEBE, 0xE7B5, 0x5AF6, 0x84, 0x15, 0xA4, 0xB9, 0xC9, 0x04, 0x52, 0x02);
MIME_DEFINE_GUID(IID_Progress_String_U64, 0x14DA7DE7, 0x40DF, 0x5D4C, 0x82, 0x3F, 0xCF, 0x31, 0x06, 0x25, 0xAD, 0x39);
MIME_DEFINE_GUID(IID_Completed_Buffer_U32, 0x06386A7A, 0xE009, 0x5B0B, 0xAB, 0x68, 0xA8, 0xE4, 0x8B, 0x51, 0x66, 0x47);
MIME_DEFINE_GUID(IID_Progress_Buffer_U32, 0xBF666554, 0x7605, 0x5D9A, 0xB1, 0x4E, 0x18, 0xD8, 0xC8, 0x47, 0x2A, 0xFE);
MIME_DEFINE_GUID(IID_Completed_Response, 0xBEADB572, 0xF9A3, 0x5E93, 0xB6, 0xCA, 0xE3, 0x11, 0xB6, 0x59, 0x33, 0xFC);
MIME_DEFINE_GUID(IID_Progress_Response, 0x68E4606A, 0x76EC, 0x5816, 0xB2, 0xFE, 0xA0, 0x4E, 0xCD, 0xE4, 0x12, 0x6A);
MIME_DEFINE_GUID(IID_Completed_Buffer_HP, 0xB0CF2F85, 0x6992, 0x52BE, 0x8F, 0x0B, 0x93, 0x96, 0x4B, 0x14, 0xD9, 0x63);
MIME_DEFINE_GUID(IID_Progress_Buffer_HP, 0x9EB2B852, 0xE019, 0x5440, 0x8F, 0x88, 0x0D, 0xD7, 0xD5, 0x6F, 0xEA, 0x47);
MIME_DEFINE_GUID(IID_Completed_Stream_HP, 0x504A34EC, 0x5499, 0x5A16, 0xBF, 0xFC, 0x3C, 0xCB, 0x64, 0xA3, 0x54, 0x7A);
MIME_DEFINE_GUID(IID_Progress_Stream_HP, 0x04682E89, 0x6E8B, 0x54B1, 0xA4, 0x66, 0x43, 0x2E, 0x13, 0x0C, 0xF9, 0xA6);
MIME_DEFINE_GUID(IID_Completed_String_HP, 0x98AB9ACB, 0x38DB, 0x588F, 0xA5, 0xF9, 0x9F, 0x48, 0x4B, 0x22, 0x00, 0xCD);
MIME_DEFINE_GUID(IID_Progress_String_HP, 0xCF0A03F6, 0xA80A, 0x5B46, 0x9C, 0x80, 0xF4, 0xAD, 0x9E, 0xD6, 0xE2, 0xD6);
MIME_DEFINE_GUID(IID_Completed_RequestResult, 0xFDFC3D8F, 0x08BB, 0x5D82, 0xBF, 0xDE, 0xAE, 0x09, 0x2E, 0x7E, 0x3F, 0xE1);
MIME_DEFINE_GUID(IID_Progress_RequestResult, 0x167F8EDA, 0x2A7A, 0x56A2, 0xBB, 0xA3, 0x76, 0xD7, 0x8E, 0x24, 0xF1, 0x3D);
MIME_DEFINE_GUID(IID_Completed_GetBufferResult, 0x6BEC534A, 0x1901, 0x5FA2, 0x96, 0x86, 0x9A, 0x51, 0x0F, 0x6B, 0x12, 0x17);
MIME_DEFINE_GUID(IID_Progress_GetBufferResult, 0x43624279, 0x9A68, 0x5052, 0xA9, 0xDE, 0x19, 0x56, 0x9B, 0x54, 0x81, 0x8A);
MIME_DEFINE_GUID(IID_Completed_GetInputStreamResult, 0x789B1519, 0x4AE1, 0x5475, 0xBB, 0x01, 0x67, 0x34, 0xCA, 0xD4, 0x78, 0xFF);
MIME_DEFINE_GUID(IID_Progress_GetInputStreamResult, 0x5D399E45, 0x63AA, 0x52F7, 0xBB, 0xB6, 0xC7, 0x18, 0xCA, 0x64, 0xBD, 0x2A);
MIME_DEFINE_GUID(IID_Completed_GetStringResult, 0x625DF3B5, 0xBFF7, 0x517A, 0x93, 0x59, 0x1D, 0xC2, 0x8F, 0xB0, 0xF5, 0x86);
MIME_DEFINE_GUID(IID_Progress_GetStringResult, 0x43516920, 0xBBFC, 0x5BA6, 0x9D, 0x59, 0x8A, 0xF3, 0x4F, 0xC9, 0x7B, 0x4E);
const WRT_ASYNC_TYPE *HttpSendOperationType(SEND_RESULT result);

/* ------------------------------------------------------------------ cookies.c */

HRESULT HttpCookieFactory(IActivationFactory **out);
/* the cookie manager of a filter, made once. */
HRESULT HttpCookieManagerNew(void **out);

/* ------------------------------------------------------------------ client.c */

HRESULT HttpClientFactory(IActivationFactory **out);
/* HttpRequestResult and the three get results; the request, response and value referenced or taken over. */
HRESULT HttpResultNew(SEND_RESULT kind, HRESULT error, IInspectable *request, IInspectable *response, IUnknown *value,
                      HSTRING text, IUnknown **out);

#endif
