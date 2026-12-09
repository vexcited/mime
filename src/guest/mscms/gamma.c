#include "mscms_private.h"
#include <mime/ntuser.h>

/*
 * the gamma ramps gdi32 sets and reads through mscms. on windows they go to the adapter of a display dc. here they
 * go to the ramp win32k keeps for the session, which the host applies to what it shows.
 */
static BOOL display_dc(HDC dc)
{
    return dc && GetObjectType(dc) == OBJ_DC && GetDeviceCaps(dc, TECHNOLOGY) == DT_RASDISPLAY;
}

BOOL WINAPI InternalGetAppliedGDIGammaRamp(HDC dc, void *ramp)
{
    return display_dc(dc) && ramp && NT_SUCCESS(NtGdiMimeGamma(MIME_GAMMA_GET, ramp));
}

BOOL WINAPI InternalGetAppliedGammaRamp(HDC dc, void *ramp)
{
    return InternalGetAppliedGDIGammaRamp(dc, ramp);
}

BOOL WINAPI InternalSetDeviceGDIGammaRamp(HDC dc, void *ramp, DWORD flags)
{
    (void)flags;
    return display_dc(dc) && ramp && NT_SUCCESS(NtGdiMimeGamma(MIME_GAMMA_SET, ramp));
}

BOOL WINAPI InternalSetDeviceGammaRamp(HDC dc, void *ramp, DWORD flags)
{
    return InternalSetDeviceGDIGammaRamp(dc, ramp, flags);
}

BOOL WINAPI InternalGetDeviceGammaCapability(HDC dc)
{
    return dc != nullptr;
}
