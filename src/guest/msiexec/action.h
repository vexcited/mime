#pragma once

#include <mime/win32/objbase.h>

MIME_DEFINE_GUID(CLSID_MsiInstaller, 0x000c1090, 0, 0,
  0xc0, 0, 0, 0, 0, 0, 0, 0x46);
MIME_DEFINE_GUID(IID_MsiActionFactory, 0x0c68c9cb, 0xc630, 0x4079,
  0xa3, 0xbd, 0x09, 0xe2, 0x85, 0xf1, 0x1d, 0xe3);

typedef struct {
  IClassFactoryVtbl base;
  UINT (WINAPI *Run)(IClassFactory *self, LPCWSTR pipe);
} MSI_ACTION_FACTORY_VTBL;
