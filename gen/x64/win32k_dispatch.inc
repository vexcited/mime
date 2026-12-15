.macro w32_services emit
  \emit 0000, NtUserGetThreadState, 0, 0, slot, \
    0x78, 0x28, session, rdx, 0x20, keep, 32
  \emit 0001, NtUserPeekMessage, 8, 0, slot, \
    0x150, 0x928, session, r10, 0x40, keep, 64, 64, 32, 32, 32, 32
  \emit 0002, NtUserGetKeyState, 0, 0, slot, \
    0x198, 0xe8, session, rdx, 0x20, keep, 32
  \emit 0003, NtUserInvalidateRect, 0, 0, slot, \
    0x150, 0x7a0, session, r9, 0x20, keep, 64, 64, 32
  \emit 0004, NtUserGetMessage, 0, 0, slot, \
    0x150, 0x570, session, r10, 0x30, keep, 64, 64, 32, 32
  \emit 0005, NtUserMessageCall, 12, 0, slot, \
    0x150, 0x870, session, r10, 0x40, keep, 64, 32, 64, 64, 64, 32, 32
  \emit 0006, NtGdiBitBlt, 28, 1, slot, \
    0x138, 0x70, session, r10, 0x60, status32, 64, 32, 32, 32, 32, 64, 32, 32, \
    32, 32, 32
  \emit 0007, NtGdiGetCharSet, 0, 0, slot, \
    0x138, 0x448, session, rdx, 0x20, keep, 64
  \emit 0008, NtUserGetDC, 0, 0, slot, \
    0x270, 0x18, session, rdx, 0x20, keep, 64
  \emit 0009, NtGdiSelectBitmap, 0, 1, slot, \
    0x138, 0x7a8, session, r8, 0x20, status64, 64, 64
  \emit 000a, NtUserWaitMessage, 0, 0, slot, \
    0x150, 0xf58, session, rcx, 0x28, keep
  \emit 000b, NtUserTranslateMessage, 0, 0, slot, \
    0x150, 0xe98, state, r8, 0x20, keep, 64, 32
  \emit 000c, NtUserGetProp, 0, 0, slot, \
    0x150, 0x5d8, session, r8, 0x20, keep, 64, 16
  \emit 000d, NtUserPostMessage, 0, 0, slot, \
    0x150, 0x948, session, r10, 0x30, keep, 64, 32, 64, 64
  \emit 000e, NtUserQueryWindow, 0, 0, slot, \
    0x150, 0x9a0, session, r8, 0x20, keep, 64, 32
  \emit 000f, NtUserTranslateAccelerator, 0, 0, slot, \
    0x150, 0xe90, state, r9, 0x20, keep, 64, 64, 64
  \emit 0010, NtGdiFlush, 0, 1, slot, \
    0x180, 0x30, session, rcx, 0x28, status32
  \emit 0011, NtUserRedrawWindow, 0, 0, slot, \
    0x150, 0x9c0, session, r10, 0x30, keep, 64, 64, 64, 32
  \emit 0012, NtUserWindowFromPoint, 0, 0, slot, \
    0x150, 0xf70, session, rcx, 0x20, keep, 64
  \emit 0013, NtUserCallMsgFilter, 0, 0, slot, \
    0x150, 0xd0, session, r8, 0x20, keep, 64, 32
  \emit 0014, NtUserValidateTimerCallback, 0, 0, slot, \
    0x150, 0xf38, session, rdx, 0x20, keep, 64
  \emit 0015, NtUserBeginPaint, 0, 0, slot, \
    0x150, 0x80, session, r8, 0x20, keep, 64, 64
  \emit 0016, NtUserSetTimer, 4, 0, slot, \
    0x150, 0xd40, session, r10, 0x30, keep, 64, 64, 32, 64, 32
  \emit 0017, NtUserEndPaint, 0, 0, slot, \
    0x150, 0x320, session, r8, 0x20, keep, 64, 64
  \emit 0018, NtUserSetCursor, 0, 0, slot, \
    0x150, 0xbb0, session, rdx, 0x20, keep, 64
  \emit 0019, NtUserKillTimer, 0, 0, slot, \
    0x150, 0x7f0, session, r8, 0x20, keep, 64, 64
  \emit 001a, NtUserBuildHwndList, 16, 1, slot, \
    0x150, 0xa8, session, rax, 0x50, status32, 64, 64, 32, 32, 32, 32, 64, 64
  \emit 001b, NtUserSelectPalette, 0, 0, slot, \
    0x150, 0xae8, session, r9, 0x20, keep, 64, 64, 32
  \emit 001c, NtUserCallNextHookEx, 0, 0, slot, \
    0x150, 0xd8, session, r10, 0x30, keep, 32, 64, 64, 32
  \emit 001d, NtUserHideCaret, 0, 0, slot, \
    0x150, 0x720, state, rdx, 0x20, keep, 64
  \emit 001e, NtGdiIntersectClipRect, 4, 1, slot, \
    0x138, 0x658, session, r10, 0x30, status32, 64, 32, 32, 32, 32
  \emit 001f, NtUserGetProcessWindowStation, 0, 0, slot, \
    0x168, 0x60, state, rcx, 0x28, keep
  \emit 0020, NtGdiDeleteObjectApp, 0, 1, slot, \
    0x180, 0x18, session, rdx, 0x20, status32, 64
  \emit 0021, NtUserSetWindowPos, 12, 0, slot, \
    0x150, 0xd88, session, r10, 0x40, keep, 64, 64, 32, 32, 32, 32, 32
  \emit 0022, NtUserShowCaret, 0, 0, slot, \
    0x150, 0xdd8, state, rdx, 0x20, keep, 64
  \emit 0023, NtUserEndDeferWindowPosEx, 0, 0, slot, \
    0x150, 0x310, state, r8, 0x20, keep, 64, 32
  \emit 0024, NtUserVkKeyScanEx, 0, 255, slot, \
    0x270, 0xc8, state, r9, 0x20, minus64, 16, 64, 32
  \emit 0025, NtGdiSetDIBitsToDeviceInternal, 48, 1, slot, \
    0x138, 0x810, session, r10, 0x90, status32, 64, 32, 32, 32, 32, 32, 32, \
    32, 32, 64, 64, 32, 32, 32, 32, 64
  \emit 0026, NtGdiGetRandomRgn, 0, 1, slot, \
    0x138, 0x590, session, r9, 0x20, status32, 64, 64, 32
  \emit 0027, NtUserCopyAcceleratorTable, 0, 0, slot, \
    0x150, 0x160, state, r9, 0x20, keep, 64, 64, 32
  \emit 0028, NtUserNotifyWinEvent, 0, 0, slot, \
    0x150, 0x8e8, session, r10, 0x30, keep, 32, 64, 32, 32
  \emit 0029, NtGdiExtSelectClipRgn, 0, 1, slot, \
    0x138, 0x380, session, r9, 0x20, status32, 64, 64, 32
  \emit 002a, NtUserIsClipboardFormatAvailable, 0, 0, slot, \
    0x150, 0x7b8, session, rdx, 0x20, keep, 32
  \emit 002b, NtUserSetScrollInfo, 0, 0, slot, \
    0x150, 0xcc0, state, r10, 0x30, keep, 64, 32, 64, 32
  \emit 002c, NtGdiStretchBlt, 32, 1, slot, \
    0x138, 0x8a8, session, r10, 0x70, status32, 64, 32, 32, 32, 32, 64, 32, \
    32, 32, 32, 32, 32
  \emit 002d, NtUserCreateCaret, 0, 0, slot, \
    0x150, 0x178, state, r10, 0x30, keep, 64, 64, 32, 32
  \emit 002e, NtGdiRectVisible, 0, 1, slot, \
    0x138, 0x740, state, r8, 0x20, status32, 64, 64
  \emit 002f, NtGdiCombineRgn, 0, 1, slot, \
    0x180, 0x0, session, r10, 0x30, status32, 64, 64, 64, 32
  \emit 0030, NtGdiGetDCObject, 0, 1, slot, \
    0x138, 0x488, session, r8, 0x20, status64, 64, 32
  \emit 0031, NtUserDispatchMessage, 0, 0, slot, \
    0x150, 0x238, session, rdx, 0x20, keep, 64
  \emit 0032, NtUserRegisterWindowMessage, 0, 0, slot, \
    0x150, 0xa28, session, rdx, 0x20, keep, 64
  \emit 0033, NtGdiExtTextOutW, 20, 0, slot, \
    0x138, 0x388, session, r10, 0x50, keep, 64, 32, 32, 32, 64, 64, 32, 64, \
    32
  \emit 0034, NtGdiSelectFont, 0, 0, slot, \
    0x138, 0x7c0, session, r8, 0x20, keep, 64, 64
  \emit 0035, NtGdiRestoreDC, 0, 1, slot, \
    0x138, 0x770, session, r8, 0x20, status32, 64, 32
  \emit 0036, NtGdiSaveDC, 0, 1, slot, \
    0x138, 0x780, session, rdx, 0x20, status32, 64
  \emit 0037, NtUserGetForegroundWindow, 0, 0, slot, \
    0x150, 0x4a0, session, rcx, 0x28, keep
  \emit 0038, NtUserShowScrollBar, 0, 0, slot, \
    0x150, 0xde8, state, r9, 0x20, keep, 64, 32, 32
  \emit 0039, NtUserFindExistingCursorIcon, 0, 0, slot, \
    0x150, 0x340, session, r9, 0x20, keep, 64, 64, 64
  \emit 003a, NtGdiGetDCDword, 0, 1, slot, \
    0x138, 0x478, session, r9, 0x20, status32, 64, 32, 64
  \emit 003b, NtGdiGetRegionData, 0, 1, slot, \
    0x180, 0x58, session, r9, 0x20, status32, 64, 32, 64
  \emit 003c, NtGdiLineTo, 0, 1, slot, \
    0x138, 0x668, session, r9, 0x20, status32, 64, 32, 32
  \emit 003d, NtUserSystemParametersInfo, 0, 0, slot, \
    0x270, 0xb0, session, r10, 0x30, keep, 32, 32, 64, 32
  \emit 003e, NtGdiGetAppClipBox, 0, 1, slot, \
    0x138, 0x410, session, r8, 0x20, status32, 64, 64
  \emit 003f, NtUserGetAsyncKeyState, 0, 0, slot, \
    0x198, 0xa8, session, rdx, 0x20, keep, 32
  \emit 0040, NtUserGetCPD, 0, 0, slot, \
    0x150, 0x420, session, r9, 0x20, keep, 64, 32, 64
  \emit 0041, NtUserRemoveProp, 0, 0, slot, \
    0x150, 0xab8, session, r8, 0x20, keep, 64, 32
  \emit 0042, NtGdiDoPalette, 8, 1, slot, \
    0x138, 0x200, state, r10, 0x40, status32, 64, 16, 16, 64, 32, 32
  \emit 0043, NtGdiPolyPolyDraw, 4, 1, slot, \
    0x180, 0x88, session, r10, 0x30, status64, 64, 64, 64, 32, 32
  \emit 0044, NtUserSetCapture, 0, 0, slot, \
    0x150, 0xb58, state, rdx, 0x20, keep, 64
  \emit 0045, NtUserEnumDisplayMonitors, 0, 0, slot, \
    0x288, 0x20, state, r10, 0x30, keep, 64, 64, 64, 64
  \emit 0046, NtGdiCreateCompatibleBitmap, 0, 1, slot, \
    0x138, 0x138, session, r9, 0x20, status64, 64, 32, 32
  \emit 0047, NtUserSetProp, 0, 0, slot, \
    0x150, 0xcb0, state, r9, 0x20, keep, 64, 32, 64
  \emit 0048, NtGdiGetTextCharsetInfo, 0, 255, slot, \
    0x138, 0x5d0, session, r9, 0x20, ones32, 64, 64, 32
  \emit 0049, NtUserSBGetParms, 0, 0, slot, \
    0x150, 0xad0, state, r10, 0x30, keep, 64, 32, 64, 64
  \emit 004a, NtUserGetIconInfo, 8, 0, slot, \
    0x150, 0x4e8, session, r10, 0x40, keep, 64, 64, 64, 64, 64, 32
  \emit 004b, NtUserExcludeUpdateRgn, 0, 0, slot, \
    0x150, 0x330, state, r8, 0x20, keep, 64, 64
  \emit 004c, NtUserSetFocus, 0, 0, slot, \
    0x150, 0xc00, state, rdx, 0x20, keep, 64
  \emit 004d, NtGdiExtGetObjectW, 0, 1, slot, \
    0x138, 0x378, session, r9, 0x20, status32, 64, 32, 64
  \emit 004e, NtUserGetUpdateRect, 0, 0, slot, \
    0x150, 0x690, state, r9, 0x20, keep, 64, 64, 32
  \emit 004f, NtGdiCreateCompatibleDC, 0, 1, slot, \
    0x138, 0x140, session, rdx, 0x20, status64, 64
  \emit 0050, NtUserGetClipboardSequenceNumber, 0, 0, slot, \
    0x150, 0x3f8, state, rcx, 0x28, keep
  \emit 0051, NtGdiCreatePen, 0, 1, slot, \
    0x138, 0x190, session, r10, 0x30, status64, 32, 32, 32, 64
  \emit 0052, NtUserShowWindow, 0, 0, slot, \
    0x150, 0xdf8, session, r8, 0x20, keep, 64, 32
  \emit 0053, NtUserGetKeyboardLayoutList, 0, 0, slot, \
    0x198, 0xd0, state, r8, 0x20, keep, 32, 64
  \emit 0054, NtGdiPatBlt, 8, 1, slot, \
    0x138, 0x6c0, session, r10, 0x40, status32, 64, 32, 32, 32, 32, 32
  \emit 0055, NtUserMapVirtualKeyEx, 0, 0, slot, \
    0x270, 0x90, state, r10, 0x30, keep, 32, 32, 64, 32
  \emit 0056, NtUserSetWindowLong, 0, 0, slot, \
    0x150, 0xd78, session, r10, 0x30, keep, 64, 32, 32, 32
  \emit 0057, NtGdiHfontCreate, 4, 0, slot, \
    0x138, 0x620, session, r10, 0x30, keep, 64, 32, 32, 32, 64
  \emit 0058, NtUserMoveWindow, 8, 0, slot, \
    0x150, 0x8b0, state, r10, 0x40, keep, 64, 32, 32, 32, 32, 32
  \emit 0059, NtUserPostThreadMessage, 0, 0, slot, \
    0x150, 0x950, session, r10, 0x30, keep, 32, 32, 64, 64
  \emit 005a, NtUserDrawIconEx, 28, 0, slot, \
    0x150, 0x278, state, r10, 0x60, zero, 64, 32, 32, 64, 32, 32, 32, 64, 32, \
    32, 64
  \emit 005b, NtUserGetSystemMenu, 0, 0, slot, \
    0x150, 0x660, state, r8, 0x20, keep, 64, 32
  \emit 005c, NtGdiDrawStream, 0, 1, slot, \
    0x138, 0x210, session, r9, 0x20, status32, 64, 32, 64
  \emit 005d, NtUserInternalGetWindowText, 0, 0, slot, \
    0x150, 0x798, session, r9, 0x20, keep, 64, 64, 32
  \emit 005e, NtUserGetWindowDC, 0, 0, slot, \
    0x150, 0x6b8, state, rdx, 0x20, keep, 64
  \emit 005f, NtGdiInvertRgn, 0, 1, slot, \
    0x138, 0x660, state, r8, 0x20, status32, 64, 64
  \emit 0060, NtGdiGetRgnBox, 0, 1, slot, \
    0x180, 0x60, state, r8, 0x20, status32, 64, 64
  \emit 0061, NtGdiGetAndSetDCDword, 0, 1, slot, \
    0x138, 0x408, state, r10, 0x30, status32, 64, 32, 32, 64
  \emit 0062, NtGdiMaskBlt, 36, 1, slot, \
    0x138, 0x690, state, r10, 0x70, status32, 64, 32, 32, 32, 32, 64, 32, 32, \
    64, 32, 32, 32, 32
  \emit 0063, NtGdiGetWidthTable, 12, 255, slot, \
    0x138, 0x610, state, r10, 0x40, minus32, 64, 32, 64, 32, 64, 64, 64
  \emit 0064, NtUserScrollDC, 12, 0, slot, \
    0x150, 0xad8, state, r10, 0x40, keep, 64, 32, 32, 64, 64, 64, 64
  \emit 0065, NtUserGetObjectInformation, 4, 0, slot, \
    0x270, 0x128, session, r10, 0x30, keep, 64, 32, 64, 32, 64
  \emit 0066, NtGdiCreateBitmap, 4, 1, slot, \
    0x138, 0x108, session, r10, 0x30, status64, 32, 32, 32, 32, 64
  \emit 0067, NtUserFindWindowEx, 4, 0, slot, \
    0x150, 0x348, session, r10, 0x30, keep, 64, 64, 64, 64, 32
  \emit 0068, NtGdiPolyPatBlt, 4, 1, slot, \
    0x138, 0x708, session, r10, 0x30, status32, 64, 32, 64, 32, 32
  \emit 0069, NtUserUnhookWindowsHookEx, 0, 0, slot, \
    0x150, 0xec0, state, rdx, 0x20, keep, 64
  \emit 006a, NtGdiGetNearestColor, 0, 1, slot, \
    0x138, 0x530, session, r8, 0x20, status32, 64, 32
  \emit 006b, NtGdiTransformPoints, 4, 1, slot, \
    0x138, 0x8f8, state, r10, 0x30, status32, 64, 64, 64, 32, 32
  \emit 006c, NtGdiGetDCPoint, 0, 1, slot, \
    0x138, 0x490, session, r9, 0x20, status32, 64, 32, 64
  \emit 006d, NtGdiCreateDIBBrush, 8, 1, slot, \
    0x138, 0x148, state, r10, 0x40, status64, 64, 32, 32, 32, 32, 64
  \emit 006e, NtGdiGetTextMetricsW, 0, 0, slot, \
    0x138, 0x5f0, session, r9, 0x20, keep, 64, 64, 32
  \emit 006f, NtUserCreateWindowEx, 52, 0, slot, \
    0x150, 0x1a0, state, r10, 0x90, zero, 32, 64, 64, 64, 32, 32, 32, 32, 32, \
    64, 64, 64, 64, 32, 32, 32, 64
  \emit 0070, NtUserSetParent, 0, 0, slot, \
    0x150, 0xc90, state, r8, 0x20, keep, 64, 64
  \emit 0071, NtUserGetKeyboardState, 0, 0, slot, \
    0x198, 0xd8, session, rdx, 0x20, keep, 64
  \emit 0072, NtUserToUnicodeEx, 12, 0, slot, \
    0x270, 0xb8, session, r10, 0x40, keep, 32, 32, 64, 64, 32, 32, 64
  \emit 0073, NtUserGetControlBrush, 0, 0, slot, \
    0x150, 0x410, state, r9, 0x20, keep, 64, 64, 32
  \emit 0074, NtUserGetClassName, 0, 0, slot, \
    0x150, 0x3d0, session, r9, 0x20, keep, 64, 32, 64
  \emit 0075, NtGdiAlphaBlend, 32, 1, slot, \
    0x138, 0x40, session, r10, 0x70, status32, 64, 32, 32, 32, 32, 64, 32, 32, \
    32, 32, 32, 64
  \emit 0076, NtGdiOffsetRgn, 0, 1, slot, \
    0x180, 0x78, state, r9, 0x20, status32, 64, 32, 32
  \emit 0077, NtUserDefSetText, 0, 0, slot, \
    0x150, 0x1c8, state, r8, 0x20, keep, 64, 64
  \emit 0078, NtGdiGetTextFaceW, 0, 0, slot, \
    0x138, 0x5e8, session, r10, 0x30, keep, 64, 32, 64, 32
  \emit 0079, NtGdiStretchDIBitsInternal, 48, 1, slot, \
    0x138, 0x8b0, session, r10, 0x90, status32, 64, 32, 32, 32, 32, 32, 32, \
    32, 32, 64, 64, 32, 32, 32, 32, 64
  \emit 007a, NtUserSendInput, 0, 0, slot, \
    0x150, 0xb08, state, r9, 0x20, keep, 32, 64, 32
  \emit 007b, NtUserGetThreadDesktop, 0, 0, slot, \
    0x270, 0x120, session, rdx, 0x20, keep, 32
  \emit 007c, NtGdiCreateRectRgn, 0, 1, slot, \
    0x180, 0x10, session, r10, 0x30, status64, 32, 32, 32, 32
  \emit 007d, NtGdiGetDIBitsInternal, 20, 1, slot, \
    0x138, 0x4a8, session, r10, 0x50, status32, 64, 64, 32, 32, 64, 64, 32, \
    32, 32
  \emit 007e, NtUserGetUpdateRgn, 0, 0, slot, \
    0x150, 0x698, state, r9, 0x20, keep, 64, 64, 32
  \emit 007f, NtGdiDeleteClientObj, 0, 1, slot, \
    0x138, 0x1d8, state, rdx, 0x20, status32, 64
  \emit 0080, NtUserGetIconSize, 0, 0, slot, \
    0x150, 0x4f0, state, r10, 0x30, keep, 64, 32, 64, 64
  \emit 0081, NtUserFillWindow, 0, 0, slot, \
    0x150, 0x338, state, r10, 0x30, keep, 64, 64, 64, 64
  \emit 0082, NtGdiExtCreateRegion, 0, 1, slot, \
    0x180, 0x28, state, r9, 0x20, status64, 64, 32, 64
  \emit 0083, NtGdiComputeXformCoefficients, 0, 1, slot, \
    0x138, 0xf8, state, rdx, 0x20, status32, 64
  \emit 0084, NtUserSetWindowsHookEx, 8, 0, slot, \
    0x150, 0xdb0, state, r10, 0x40, keep, 64, 64, 32, 32, 64, 32
  \emit 0085, NtUserNotifyProcessCreate, 0, 0, slot, \
    0x150, 0x8e0, state, r10, 0x30, keep, 32, 32, 64, 32
  \emit 0086, NtGdiUnrealizeObject, 0, 1, slot, \
    0x138, 0x920, state, rdx, 0x20, status32, 64
  \emit 0087, NtUserGetTitleBarInfo, 0, 0, slot, \
    0x150, 0x668, state, r8, 0x20, keep, 64, 64
  \emit 0088, NtGdiRectangle, 4, 1, slot, \
    0x138, 0x738, state, r10, 0x30, status32, 64, 32, 32, 32, 32
  \emit 0089, NtUserSetThreadDesktop, 0, 0, slot, \
    0x150, 0xd18, state, rdx, 0x20, keep, 64
  \emit 008a, NtUserGetDCEx, 0, 0, slot, \
    0x150, 0x458, state, r9, 0x20, keep, 64, 64, 32
  \emit 008b, NtUserGetScrollBarInfo, 0, 0, slot, \
    0x150, 0x658, state, r9, 0x20, keep, 64, 32, 64
  \emit 008c, NtGdiGetTextExtent, 4, 0, slot, \
    0x138, 0x5d8, state, r10, 0x30, keep, 64, 64, 32, 64, 32
  \emit 008d, NtUserSetWindowFNID, 0, 0, slot, \
    0x150, 0xd70, state, r8, 0x20, keep, 64, 16
  \emit 008e, NtGdiSetLayout, 0, 1, slot, \
    0x138, 0x830, state, r9, 0x20, status32, 64, 32, 32
  \emit 008f, NtUserCalcMenuBar, 4, 0, slot, \
    0x150, 0xc0, state, r10, 0x30, keep, 64, 32, 32, 32, 64
  \emit 0090, NtUserThunkedMenuItemInfo, 8, 0, slot, \
    0x150, 0xe60, session, r10, 0x40, keep, 64, 32, 32, 32, 64, 64
  \emit 0091, NtGdiExcludeClipRect, 4, 1, slot, \
    0x138, 0x358, state, r10, 0x30, status32, 64, 32, 32, 32, 32
  \emit 0092, NtGdiCreateDIBSection, 20, 1, slot, \
    0x138, 0x158, session, r10, 0x50, status64, 64, 64, 32, 64, 32, 32, 32, \
    64, 64
  \emit 0093, NtGdiGetDCforBitmap, 0, 1, slot, \
    0x138, 0x480, session, rdx, 0x20, status64, 64
  \emit 0094, NtUserDestroyCursor, 0, 0, slot, \
    0x150, 0x1e0, session, r8, 0x20, keep, 64, 32
  \emit 0095, NtUserDestroyWindow, 0, 0, slot, \
    0x150, 0x208, state, rdx, 0x20, keep, 64
  \emit 0096, NtGdiCreateDIBitmapInternal, 28, 1, slot, \
    0x138, 0x150, session, r10, 0x60, status64, 64, 32, 32, 32, 64, 64, 32, \
    32, 32, 32, 64
  \emit 0097, NtUserOpenWindowStation, 0, 0, slot, \
    0x150, 0x908, state, r8, 0x20, keep, 64, 32
  \emit 0098, NtUserSetCursorIconData, 0, 0, slot, \
    0x150, 0xbb8, state, r10, 0x30, keep, 64, 64, 64, 64
  \emit 0099, NtUserCloseDesktop, 0, 0, slot, \
    0x270, 0x118, state, rdx, 0x20, keep, 64
  \emit 009a, NtUserOpenDesktop, 0, 0, slot, \
    0x150, 0x8f8, state, r9, 0x20, keep, 64, 32, 32
  \emit 009b, NtUserSetProcessWindowStation, 0, 0, slot, \
    0x168, 0x68, state, rdx, 0x20, keep, 64
  \emit 009c, NtUserGetAtomName, 0, 0, slot, \
    0x150, 0x390, state, r8, 0x20, keep, 16, 64
  \emit 009d, NtGdiExtCreatePen, 28, 1, slot, \
    0x138, 0x360, state, r10, 0x60, status64, 32, 32, 32, 32, 64, 64, 32, 64, \
    32, 32, 64
  \emit 009e, NtGdiCreatePaletteInternal, 0, 1, slot, \
    0x138, 0x180, state, r8, 0x20, status64, 64, 32
  \emit 009f, NtGdiSetBrushOrg, 0, 1, slot, \
    0x138, 0x7f8, state, r10, 0x30, status32, 64, 32, 32, 64
  \emit 00a0, NtUserBuildNameList, 0, 1, slot, \
    0x150, 0xb0, state, r10, 0x30, status32, 64, 32, 64, 64
  \emit 00a1, NtGdiSetPixel, 0, 1, slot, \
    0x138, 0x858, session, r10, 0x30, status32, 64, 32, 32, 32
  \emit 00a2, NtUserRegisterClassExWOW, 12, 0, slot, \
    0x150, 0x9d0, state, r10, 0x40, keep, 64, 64, 64, 64, 16, 32, 64
  \emit 00a3, NtGdiCreatePatternBrushInternal, 0, 1, slot, \
    0x138, 0x188, state, r9, 0x20, status64, 64, 32, 32
  \emit 00a4, NtUserGetAncestor, 0, 0, slot, \
    0x150, 0x380, session, r8, 0x20, keep, 64, 32
  \emit 00a5, NtGdiGetOutlineTextMetricsInternalW, 0, 1, slot, \
    0x138, 0x550, state, r10, 0x30, status32, 64, 32, 64, 64
  \emit 00a6, NtGdiSetBitmapBits, 0, 1, slot, \
    0x138, 0x7d8, session, r9, 0x20, status32, 64, 32, 64
  \emit 00a7, NtUserCloseWindowStation, 0, 0, slot, \
    0x168, 0x58, state, rdx, 0x20, keep, 64
  \emit 00a8, NtUserGetDoubleClickTime, 0, 0, slot, \
    0x168, 0x28, state, rcx, 0x28, keep
  \emit 00a9, NtUserEnableScrollBar, 0, 0, slot, \
    0x150, 0x2e8, state, r9, 0x20, keep, 64, 32, 32
  \emit 00aa, NtGdiCreateSolidBrush, 0, 1, slot, \
    0x138, 0x1b0, state, r8, 0x20, status64, 32, 64
  \emit 00ab, NtUserGetClassInfoEx, 4, 0, slot, \
    0x150, 0x3c8, state, r10, 0x30, keep, 64, 64, 64, 64, 32
  \emit 00ac, NtGdiCreateClientObj, 0, 1, slot, \
    0x138, 0x120, state, rdx, 0x20, status64, 32
  \emit 00ad, NtUserUnregisterClass, 0, 0, slot, \
    0x150, 0xed8, session, r9, 0x20, keep, 64, 64, 64
  \emit 00ae, NtUserDeleteMenu, 0, 0, slot, \
    0x150, 0x1d0, state, r9, 0x20, keep, 64, 32, 32
  \emit 00af, NtGdiRectInRegion, 0, 1, slot, \
    0x180, 0x90, session, r8, 0x20, status32, 64, 64
  \emit 00b0, NtUserScrollWindowEx, 16, 0, slot, \
    0x150, 0xae0, state, r10, 0x50, keep, 64, 32, 32, 64, 64, 64, 64, 32
  \emit 00b1, NtGdiGetPixel, 0, 1, slot, \
    0x138, 0x578, session, r9, 0x20, status32, 64, 32, 32
  \emit 00b2, NtUserSetClassLong, 0, 0, slot, \
    0x150, 0xb68, state, r10, 0x30, keep, 64, 32, 32, 32
  \emit 00b3, NtUserGetMenuBarInfo, 0, 0, slot, \
    0x150, 0x550, state, r10, 0x30, keep, 64, 32, 32, 64
  \emit 00b4, NtGdiGetNearestPaletteIndex, 0, 1, slot, \
    0x138, 0x538, state, r8, 0x20, status32, 64, 32
  \emit 00b5, NtGdiGetCharWidthW, 8, 0, slot, \
    0x138, 0x458, state, r10, 0x40, keep, 64, 32, 32, 64, 32, 64
  \emit 00b6, NtUserInvalidateRgn, 0, 0, slot, \
    0x150, 0x7a8, state, r9, 0x20, keep, 64, 64, 32
  \emit 00b7, NtUserGetClipboardOwner, 0, 0, slot, \
    0x150, 0x3f0, state, rcx, 0x28, keep
  \emit 00b8, NtUserSetWindowRgn, 0, 0, slot, \
    0x150, 0xd90, state, r9, 0x20, keep, 64, 64, 32
  \emit 00b9, NtUserBitBltSysBmp, 4, 0, slot, \
    0x150, 0x88, state, r10, 0x30, keep, 64, 32, 32, 32, 32
  \emit 00ba, NtGdiGetCharWidthInfo, 0, 0, slot, \
    0x138, 0x450, state, r8, 0x20, keep, 64, 64
  \emit 00bb, NtUserValidateRect, 0, 0, slot, \
    0x150, 0xf30, state, r8, 0x20, keep, 64, 64
  \emit 00bc, NtUserCloseClipboard, 0, 0, slot, \
    0x150, 0x128, session, rcx, 0x28, keep
  \emit 00bd, NtUserOpenClipboard, 0, 0, slot, \
    0x150, 0x8f0, session, r8, 0x20, keep, 64, 64
  \emit 00be, NtUserSetClipboardData, 0, 0, slot, \
    0x150, 0xb78, state, r9, 0x20, keep, 32, 64, 64
  \emit 00bf, NtUserEnableMenuItem, 0, 255, slot, \
    0x150, 0x2d0, state, r9, 0x20, minus64, 64, 32, 32
  \emit 00c0, NtUserAlterWindowStyle, 0, 0, slot, \
    0x150, 0x20, state, r9, 0x20, keep, 64, 32, 32
  \emit 00c1, NtGdiFillRgn, 0, 1, slot, \
    0x138, 0x398, state, r9, 0x20, status32, 64, 64, 64
  \emit 00c2, NtUserGetWindowPlacement, 0, 0, slot, \
    0x150, 0x6d8, session, r8, 0x20, keep, 64, 64
  \emit 00c3, NtGdiModifyWorldTransform, 0, 0, slot, \
    0x138, 0x6a0, session, r9, 0x20, keep, 64, 64, 32
  \emit 00c4, NtGdiGetFontData, 4, 255, slot, \
    0x138, 0x4d0, session, r10, 0x30, ones32, 64, 32, 32, 64, 32
  \emit 00c5, NtUserGetOpenClipboardWindow, 0, 0, slot, \
    0x150, 0x5a0, state, rcx, 0x28, keep
  \emit 00c6, NtUserSetThreadState, 0, 0, slot, \
    0x150, 0xd30, state, r8, 0x20, keep, 32, 32
  \emit 00c7, NtGdiOpenDCW, 20, 1, slot, \
    0x180, 0x80, session, r10, 0x50, status64, 64, 64, 64, 32, 32, 32, 64, 64, \
    64
  \emit 00c8, NtUserTrackMouseEvent, 0, 0, slot, \
    0x150, 0xe68, session, rdx, 0x20, keep, 64
  \emit 00c9, NtGdiGetTransform, 0, 0, slot, \
    0x138, 0x5f8, session, r9, 0x20, keep, 64, 32, 64
  \emit 00ca, NtUserDestroyMenu, 0, 0, slot, \
    0x150, 0x1f0, state, rdx, 0x20, keep, 64
  \emit 00cb, NtGdiGetBitmapBits, 0, 1, slot, \
    0x138, 0x418, state, r9, 0x20, status32, 64, 32, 64
  \emit 00cc, NtUserConsoleControl, 0, 1, slot, \
    0x150, 0x148, state, r9, 0x20, status32, 32, 64, 32
  \emit 00cd, NtUserSetActiveWindow, 0, 0, slot, \
    0x150, 0xb28, state, rdx, 0x20, keep, 64
  \emit 00ce, NtUserSetInformationThread, 0, 1, slot, \
    0x150, 0xc38, state, r10, 0x30, status32, 64, 32, 64, 32
  \emit 00cf, NtUserSetWindowPlacement, 0, 0, slot, \
    0x150, 0xd80, state, r8, 0x20, keep, 64, 64
  \emit 00d0, NtUserGetControlColor, 0, 0, slot, \
    0x150, 0x418, state, r10, 0x30, keep, 64, 64, 64, 32
  \emit 00d1, NtGdiSetMetaRgn, 0, 1, slot, \
    0x138, 0x848, state, rdx, 0x20, status32, 64
  \emit 00d2, NtGdiSetMiterLimit, 0, 1, slot, \
    0x138, 0x850, state, r9, 0x20, status32, 64, 32, 64
  \emit 00d3, NtGdiSetVirtualResolution, 4, 1, slot, \
    0x138, 0x890, state, r10, 0x30, status32, 64, 32, 32, 32, 32
  \emit 00d4, NtGdiGetRasterizerCaps, 0, 1, slot, \
    0x138, 0x598, state, r8, 0x20, status32, 64, 32
  \emit 00d5, NtUserSetWindowWord, 0, 0, slot, \
    0x150, 0xdc8, state, r9, 0x20, keep, 64, 32, 16
  \emit 00d6, NtUserGetClipboardFormatName, 0, 0, slot, \
    0x150, 0x3e8, state, r9, 0x20, keep, 32, 64, 32
  \emit 00d7, NtUserRealInternalGetMessage, 8, 0, slot, \
    0x150, 0x9b0, session, r10, 0x40, keep, 64, 64, 32, 32, 32, 32
  \emit 00d8, NtUserCreateLocalMemHandle, 0, 1, slot, \
    0x150, 0x198, state, r10, 0x30, status32, 64, 64, 32, 64
  \emit 00d9, NtUserAttachThreadInput, 0, 0, slot, \
    0x150, 0x30, state, r9, 0x20, keep, 32, 32, 32
  \emit 00da, NtGdiCreateHalftonePalette, 0, 1, slot, \
    0x138, 0x168, state, rdx, 0x20, status64, 64
  \emit 00db, NtUserPaintMenuBar, 8, 0, slot, \
    0x150, 0x918, state, r10, 0x40, keep, 64, 64, 32, 32, 32, 32
  \emit 00dc, NtUserSetKeyboardState, 0, 0, slot, \
    0x198, 0x150, state, rdx, 0x20, keep, 64
  \emit 00dd, NtGdiCombineTransform, 0, 1, slot, \
    0x138, 0xf0, state, r9, 0x20, status32, 64, 64, 64
  \emit 00de, NtUserCreateAcceleratorTable, 0, 0, slot, \
    0x150, 0x170, state, r8, 0x20, keep, 64, 32
  \emit 00df, NtUserGetCursorFrameInfo, 0, 0, slot, \
    0x150, 0x448, state, r10, 0x30, keep, 64, 32, 64, 64
  \emit 00e0, NtUserGetCaretBlinkTime, 0, 0, slot, \
    0x150, 0x3a0, state, rcx, 0x28, keep
  \emit 00e1, NtGdiQueryFontAssocInfo, 0, 0, slot, \
    0x138, 0x728, state, rdx, 0x20, keep, 64
  \emit 00e2, NtUserProcessConnect, 0, 1, slot, \
    0x150, 0x968, state, r9, 0x20, status32, 64, 32, 64
  \emit 00e3, NtUserEnumDisplayDevices, 0, 1, slot, \
    0x288, 0x18, session, r10, 0x30, status32, 64, 32, 64, 32
  \emit 00e4, NtUserEmptyClipboard, 0, 0, slot, \
    0x150, 0x2b0, state, rcx, 0x28, keep
  \emit 00e5, NtUserGetClipboardData, 0, 0, slot, \
    0x150, 0x3e0, session, r8, 0x20, keep, 32, 64
  \emit 00e6, NtUserRemoveMenu, 0, 0, slot, \
    0x150, 0xab0, state, r9, 0x20, keep, 64, 32, 32
  \emit 00e7, NtGdiSetBoundsRect, 0, 1, slot, \
    0x138, 0x7e8, state, r9, 0x20, status32, 64, 64, 32
  \emit 00e8, NtGdiGetBitmapDimension, 0, 1, slot, \
    0x138, 0x420, state, r8, 0x20, status32, 64, 64
  \emit 00e9, NtUserConvertMemHandle, 0, 0, slot, \
    0x150, 0x158, state, r8, 0x20, keep, 64, 32
  \emit 00ea, NtUserDestroyAcceleratorTable, 0, 0, slot, \
    0x150, 0x1d8, state, rdx, 0x20, keep, 64
  \emit 00eb, NtUserGetGUIThreadInfo, 0, 0, slot, \
    0x150, 0x4d8, session, r8, 0x20, keep, 32, 64
  \emit 00ec, NtGdiCloseFigure, 0, 1, slot, \
    0x138, 0xe0, state, rdx, 0x20, status32, 64
  \emit 00ed, NtUserSetWindowsHookAW, 0, 0, slot, \
    0x150, 0xda8, state, r9, 0x20, keep, 32, 64, 32
  \emit 00ee, NtUserSetMenuDefaultItem, 0, 0, slot, \
    0x150, 0xc70, state, r9, 0x20, keep, 64, 32, 32
  \emit 00ef, NtUserCheckMenuItem, 0, 255, slot, \
    0x150, 0x100, state, r9, 0x20, minus32, 64, 32, 32
  \emit 00f0, NtUserSetWinEventHook, 16, 0, slot, \
    0x150, 0xdd0, state, r10, 0x50, keep, 32, 32, 64, 64, 64, 32, 32, 32
  \emit 00f1, NtUserUnhookWinEvent, 0, 0, slot, \
    0x150, 0xec8, state, rdx, 0x20, keep, 64
  \emit 00f2, NtUserLockWindowUpdate, 0, 0, slot, \
    0x150, 0x820, state, rdx, 0x20, keep, 64
  \emit 00f3, NtUserSetSystemMenu, 0, 0, slot, \
    0x150, 0xcf8, state, r8, 0x20, keep, 64, 64
  \emit 00f4, NtUserThunkedMenuInfo, 0, 0, slot, \
    0x150, 0xe58, state, r8, 0x20, keep, 64, 64
  \emit 00f5, NtGdiBeginPath, 0, 1, slot, \
    0x138, 0x68, state, rdx, 0x20, status32, 64
  \emit 00f6, NtGdiEndPath, 0, 1, slot, \
    0x138, 0x240, state, rdx, 0x20, status32, 64
  \emit 00f7, NtGdiFillPath, 0, 1, slot, \
    0x138, 0x390, state, rdx, 0x20, status32, 64
  \emit 00f8, NtUserDdeInitialize, 4, 1, slot, \
    0x150, 0x1b0, state, r10, 0x30, status32, 64, 64, 64, 32, 64
  \emit 00f9, NtUserModifyUserStartupInfoFlags, 0, 0, slot, \
    0x150, 0x890, state, r8, 0x20, keep, 32, 32
  \emit 00fa, NtUserCountClipboardFormats, 0, 0, slot, \
    0x150, 0x168, state, rcx, 0x28, keep
  \emit 00fb, NtGdiAddFontMemResourceEx, 4, 0, slot, \
    0x138, 0x18, state, r10, 0x30, keep, 64, 32, 64, 32, 64
  \emit 00fc, NtGdiEqualRgn, 0, 1, slot, \
    0x180, 0x20, session, r8, 0x20, status32, 64, 64
  \emit 00fd, NtGdiGetSystemPaletteUse, 0, 1, slot, \
    0x138, 0x5c8, state, rdx, 0x20, status32, 64
  \emit 00fe, NtGdiRemoveFontMemResourceEx, 0, 0, slot, \
    0x138, 0x748, state, rdx, 0x20, keep, 64
  \emit 00ff, NtUserEnumDisplaySettings, 0, 1, slot, \
    0x288, 0x28, session, r10, 0x30, status32, 64, 32, 64, 32
  \emit 0100, NtUserPaintDesktop, 0, 0, slot, \
    0x150, 0x910, state, rdx, 0x20, keep, 64
  \emit 0101, NtGdiExtEscape, 16, 1, slot, \
    0x138, 0x368, session, r10, 0x50, status32, 64, 64, 32, 32, 32, 64, 32, \
    64
  \emit 0102, NtGdiSetBitmapDimension, 0, 1, slot, \
    0x138, 0x7e0, state, r10, 0x30, status32, 64, 32, 32, 64
  \emit 0103, NtGdiSetFontEnumeration, 0, 0, slot, \
    0x138, 0x818, state, rdx, 0x20, keep, 32
  \emit 0104, NtUserChangeClipboardChain, 0, 0, slot, \
    0x150, 0xe8, state, r8, 0x20, keep, 64, 64
  \emit 0105, NtUserSetClipboardViewer, 0, 0, slot, \
    0x150, 0xb80, state, rdx, 0x20, keep, 64
  \emit 0106, NtUserShowWindowAsync, 0, 0, slot, \
    0x150, 0xe00, state, r8, 0x20, keep, 64, 32
  \emit 0107, NtGdiCreateColorSpace, 0, 1, slot, \
    0x138, 0x128, state, rdx, 0x20, status64, 64
  \emit 0108, NtGdiDeleteColorSpace, 0, 1, slot, \
    0x138, 0x1e0, state, rdx, 0x20, status32, 64
  \emit 0109, NtUserActivateKeyboardLayout, 0, 0, slot, \
    0x270, 0x0, state, r8, 0x20, keep, 64, 32
  \emit 010a, NtBindCompositionSurface, 8, 1, iat
  \emit 010b, NtCloseCompositionInputSink, 0, 1, slot, \
    0x198, 0x0, session, rdx, 0x20, status32, 64
  \emit 010c, NtCompositionSetDropTarget, 0, 1, slot, \
    0x198, 0x8, state, r9, 0x20, status32, 64, 64, 64
  \emit 010d, NtCompositorNotifyExitWindows, 0, 0, slot, \
    0x1f8, 0x0, state, rcx, 0x28, keep
  \emit 010e, NtConfigureInputSpace, 0, 0, slot, \
    0x198, 0x10, state, r9, 0x20, keep, 64, 64, 32
  \emit 010f, NtConfirmCompositionSurfaceIndependentFlipEntry, 4, 1, iat
  \emit 0110, NtCreateCompositionInputSink, 0, 1, slot, \
    0x198, 0x20, state, r8, 0x20, status32, 64, 64
  \emit 0111, NtCreateCompositionSurfaceHandle, 0, 1, iat
  \emit 0112, NtCreateImplicitCompositionInputSink, 0, 1, slot, \
    0x198, 0x28, state, r8, 0x20, status32, 64, 64
  \emit 0113, NtDCompositionAddCrossDeviceVisualChild, 12, 1, slot, \
    0x90, 0x8, state, r10, 0x40, status32, 32, 32, 32, 32, 32, 32, 32
  \emit 0114, NtDCompositionBeginFrame, 0, 1, slot, \
    0x90, 0x10, session, r9, 0x20, status32, 64, 64, 64
  \emit 0115, NtDCompositionBoostCompositorClock, 0, 1, slot, \
    0x90, 0x140, state, rdx, 0x20, status32, 32
  \emit 0116, NtDCompositionCommitChannel, 16, 1, slot, \
    0x90, 0x18, session, r10, 0x50, status32, 32, 64, 64, 32, 64, 64, 64, 32
  \emit 0117, NtDCompositionCommitSynchronizationObject, 0, 1, slot, \
    0x90, 0x20, state, rdx, 0x20, status32, 64
  \emit 0118, NtDCompositionConfirmFrame, 0, 1, slot, \
    0x90, 0x28, session, r8, 0x20, status32, 64, 64
  \emit 0119, NtDCompositionConnectPipe, 0, 1, slot, \
    0x90, 0x30, state, r9, 0x20, status32, 64, 32, 64
  \emit 011a, NtDCompositionCreateAndBindSharedSection, 0, 1, slot, \
    0x90, 0x38, state, r10, 0x30, status32, 32, 32, 64, 64
  \emit 011b, NtDCompositionCreateBufferCollection, 4, 1, slot, \
    0x90, 0x168, state, r8, 0x30, status32, 32, 64, 64, 64, 64
  \emit 011c, NtDCompositionCreateChannel, 0, 1, slot, \
    0x90, 0x40, state, r9, 0x20, status32, 64, 64, 64
  \emit 011d, NtDCompositionCreateConnection, 0, 1, slot, \
    0x90, 0x48, state, r9, 0x20, status32, 32, 64, 64
  \emit 011e, NtDCompositionCreateSharedResourceHandle, 0, 1, slot, \
    0x90, 0x0, state, r8, 0x20, status32, 32, 64
  \emit 011f, NtDCompositionCreateSynchronizationObject, 0, 1, slot, \
    0x90, 0x50, state, rdx, 0x20, status32, 64
  \emit 0120, NtDCompositionDestroyChannel, 0, 1, slot, \
    0x90, 0x58, state, rdx, 0x20, status32, 32
  \emit 0121, NtDCompositionDestroyConnection, 0, 1, slot, \
    0x90, 0x60, state, rdx, 0x20, status32, 64
  \emit 0122, NtDCompositionDuplicateHandleToProcess, 0, 1, slot, \
    0x90, 0x68, state, r9, 0x20, status32, 64, 32, 64
  \emit 0123, NtDCompositionDuplicateSwapchainHandleToDwm, 0, 1, slot, \
    0x108, 0x0, state, r8, 0x20, status32, 64, 64
  \emit 0124, NtDCompositionEnableMMCSS, 0, 1, slot, \
    0x90, 0x70, state, rdx, 0x20, status32, 32
  \emit 0125, NtDCompositionGetBatchId, 0, 1, slot, \
    0x90, 0x78, session, r9, 0x20, status32, 32, 32, 64
  \emit 0126, NtDCompositionGetChannels, 0, 1, slot, \
    0x90, 0x88, state, r10, 0x30, status32, 64, 32, 64, 64
  \emit 0127, NtDCompositionGetConnectionBatch, 0, 1, slot, \
    0x90, 0x90, session, r9, 0x20, status32, 64, 64, 64
  \emit 0128, NtDCompositionGetDeletedResources, 0, 1, slot, \
    0x90, 0x98, state, r10, 0x30, status32, 32, 32, 64, 64
  \emit 0129, NtDCompositionGetFrameId, 0, 1, slot, \
    0x90, 0x128, state, r8, 0x20, status32, 32, 64
  \emit 012a, NtDCompositionGetFrameIdFromBatchId, 0, 1, slot, \
    0x90, 0x80, state, r9, 0x20, status32, 32, 32, 64
  \emit 012b, NtDCompositionGetFrameLegacyTokens, 0, 1, slot, \
    0x90, 0xa0, session, r9, 0x20, status32, 64, 64, 64
  \emit 012c, NtDCompositionGetFrameStatistics, 0, 1, slot, \
    0x90, 0xa8, session, r8, 0x20, status32, 64, 64
  \emit 012d, NtDCompositionGetFrameSurfaceUpdates, 0, 1, slot, \
    0x90, 0xb0, session, r9, 0x20, status32, 64, 64, 64
  \emit 012e, NtDCompositionGetStatistics, 4, 1, slot, \
    0x90, 0x130, session, r10, 0x30, status32, 64, 64, 32, 64, 64
  \emit 012f, NtDCompositionGetTargetStatistics, 0, 1, slot, \
    0x90, 0x138, session, r9, 0x20, status32, 64, 64, 64
  \emit 0130, NtDCompositionNotifySuperWetInkWork, 0, 1, slot, \
    0x90, 0x158, state, rdx, 0x20, status32, 32
  \emit 0131, NtDCompositionProcessChannelBatchBuffer, 0, 1, slot, \
    0x90, 0xb8, session, r10, 0x30, status32, 32, 32, 64, 64
  \emit 0132, NtDCompositionRegisterThumbnailVisual, 20, 1, slot, \
    0x90, 0xc0, state, r10, 0x50, status32, 64, 64, 32, 32, 64, 64, 8, 64, 64
  \emit 0133, NtDCompositionRegisterVirtualDesktopVisual, 0, 1, slot, \
    0x108, 0x8, state, r9, 0x20, status32, 64, 64, 64
  \emit 0134, NtDCompositionReleaseAllResources, 0, 1, slot, \
    0x90, 0xc8, state, r8, 0x20, status32, 32, 64
  \emit 0135, NtDCompositionRemoveCrossDeviceVisualChild, 0, 1, slot, \
    0x90, 0xd0, state, r10, 0x30, status32, 32, 32, 32, 32
  \emit 0136, NtDCompositionSendDwmLpcMessage, 0, 1, slot, \
    0x108, 0x18, state, r8, 0x20, status32, 64, 64
  \emit 0137, NtDCompositionSetBlurredWallpaperSurface, 0, 1, slot, \
    0x90, 0x150, state, r8, 0x20, status32, 64, 64
  \emit 0138, NtDCompositionSetChannelCommitCompletionEvent, 0, 1, slot, \
    0x90, 0xd8, state, r9, 0x20, status32, 32, 64, 32
  \emit 0139, NtDCompositionSetChannelConnectionId, 0, 1, slot, \
    0x90, 0xe0, state, r9, 0x20, status32, 32, 32, 64
  \emit 013a, NtDCompositionSetChildRootVisual, 0, 1, slot, \
    0x108, 0x10, state, r8, 0x20, status32, 64, 64
  \emit 013b, NtDCompositionSetDebugCounter, 0, 1, slot, \
    0x90, 0xe8, state, r8, 0x20, status32, 32, 32
  \emit 013c, NtDCompositionSuspendAnimations, 0, 1, slot, \
    0x90, 0xf0, state, r8, 0x20, status32, 32, 32
  \emit 013d, NtDCompositionSyncWait, 0, 1, slot, \
    0x90, 0x160, state, rdx, 0x20, status32, 32
  \emit 013e, NtDCompositionSynchronize, 0, 1, slot, \
    0x90, 0xf8, session, r8, 0x20, status32, 32, 64
  \emit 013f, NtDCompositionTelemetrySetApplicationId, 0, 1, slot, \
    0x90, 0x100, state, r9, 0x20, status32, 32, 64, 64
  \emit 0140, NtDCompositionUpdatePointerCapture, 0, 1, slot, \
    0x90, 0x108, state, r8, 0x20, status32, 32, 32
  \emit 0141, NtDCompositionWaitForChannel, 0, 1, slot, \
    0x90, 0x110, state, r8, 0x20, status32, 32, 32
  \emit 0142, NtDCompositionWaitForCompositorClock, 0, 1, slot, \
    0x90, 0x148, session, r9, 0x20, status32, 32, 64, 32
  \emit 0143, NtDesktopCaptureBits, 16, 1, slot, \
    0x90, 0x118, state, r10, 0x50, status32, 64, 32, 32, 32, 32, 32, 64, 64
  \emit 0144, NtDuplicateCompositionInputSink, 0, 1, slot, \
    0x198, 0x30, state, r8, 0x20, status32, 64, 64
  \emit 0145, NtDxgkAcquireExclusiveEngineAccess, 0, 1, iat
  \emit 0146, NtDxgkCancelPresents, 0, 1, iat
  \emit 0147, NtDxgkCheckEngineAccess, 0, 1, iat
  \emit 0148, NtDxgkCheckSinglePlaneForMultiPlaneOverlaySupport, 0, 1, iat
  \emit 0149, NtDxgkConnectDoorbell, 0, 1, iat
  \emit 014a, NtDxgkCreateDoorbell, 0, 1, iat
  \emit 014b, NtDxgkCreateNativeFence, 0, 1, iat
  \emit 014c, NtDxgkCreateTrackedWorkload, 0, 1, iat
  \emit 014d, NtDxgkDDisplayEnum2, 0, 1, iat
  \emit 014e, NtDxgkDestroyDoorbell, 0, 1, iat
  \emit 014f, NtDxgkDestroyTrackedWorkload, 0, 1, iat
  \emit 0150, NtDxgkDisableProcessDebugBlobCollection, 0, 1, iat
  \emit 0151, NtDxgkDispMgrOperation, 0, 1, iat
  \emit 0152, NtDxgkDisplayMuxSwitchExecute, 0, 1, iat
  \emit 0153, NtDxgkDisplayMuxSwitchFinish, 0, 1, iat
  \emit 0154, NtDxgkDisplayMuxSwitchPrepare, 0, 1, iat
  \emit 0155, NtDxgkDisplayPortOperation, 0, 1, iat
  \emit 0156, NtDxgkDuplicateHandle, 0, 1, iat
  \emit 0157, NtDxgkEnableProcessDebugBlobCollection, 0, 1, iat
  \emit 0158, NtDxgkEnumAdapters3, 0, 1, iat
  \emit 0159, NtDxgkEnumProcesses, 0, 1, iat
  \emit 015a, NtDxgkGetAvailableTrackedWorkloadIndex, 0, 1, iat
  \emit 015b, NtDxgkGetNativeFenceLogDetail, 0, 1, iat
  \emit 015c, NtDxgkGetProcessList, 0, 1, iat
  \emit 015d, NtDxgkGetProperties, 0, 1, iat
  \emit 015e, NtDxgkGetTrackedWorkloadStatistics, 0, 1, iat
  \emit 015f, NtDxgkIsFeatureEnabled, 0, 1, iat
  \emit 0160, NtDxgkMapProcessDebugBlob, 0, 1, iat
  \emit 0161, NtDxgkNotifyWorkSubmission, 0, 1, iat
  \emit 0162, NtDxgkOpenNativeFenceFromNtHandle, 0, 1, iat
  \emit 0163, NtDxgkOutputDuplPresentToHwQueue, 0, 1, iat
  \emit 0164, NtDxgkPinResources, 0, 1, iat
  \emit 0165, NtDxgkRegisterVailProcess, 0, 1, iat
  \emit 0166, NtDxgkResetTrackedWorkloadStatistics, 0, 1, iat
  \emit 0167, NtDxgkSetProperties, 0, 1, iat
  \emit 0168, NtDxgkSubmitPresentBltToHwQueue, 0, 1, iat
  \emit 0169, NtDxgkSubmitPresentToHwQueue, 0, 1, iat
  \emit 016a, NtDxgkUnmapProcessDebugBlob, 0, 1, iat
  \emit 016b, NtDxgkUnpinResources, 0, 1, iat
  \emit 016c, NtDxgkUpdateTrackedWorkload, 0, 1, iat
  \emit 016d, NtDxgkVailConnect, 0, 1, iat
  \emit 016e, NtDxgkVailDisconnect, 0, 1, iat
  \emit 016f, NtDxgkVailPromoteCompositionSurface, 0, 1, iat
  \emit 0170, NtEnableOneCoreTransformMode, 0, 0, slot, \
    0x198, 0x38, state, rcx, 0x28, keep
  \emit 0171, NtFlipObjectAddContent, 0, 1, iat
  \emit 0172, NtFlipObjectAddPoolBuffer, 8, 1, iat
  \emit 0173, NtFlipObjectConsumerAcquirePresent, 4, 1, iat
  \emit 0174, NtFlipObjectConsumerAdjustUsageReference, 0, 1, iat
  \emit 0175, NtFlipObjectConsumerBeginProcessPresent, 0, 1, iat
  \emit 0176, NtFlipObjectConsumerEndProcessPresent, 0, 1, iat
  \emit 0177, NtFlipObjectConsumerPostMessage, 0, 1, iat
  \emit 0178, NtFlipObjectConsumerQueryBufferInfo, 0, 1, iat
  \emit 0179, NtFlipObjectCreate, 0, 1, iat
  \emit 017a, NtFlipObjectDisconnectEndpoint, 0, 1, iat
  \emit 017b, NtFlipObjectEnablePresentStatisticsType, 0, 1, iat
  \emit 017c, NtFlipObjectOpen, 0, 1, iat
  \emit 017d, NtFlipObjectPresentCancel, 0, 1, iat
  \emit 017e, NtFlipObjectQueryBufferAvailableEvent, 0, 1, iat
  \emit 017f, NtFlipObjectQueryEndpointConnected, 0, 1, iat
  \emit 0180, NtFlipObjectQueryLostEvent, 0, 1, iat
  \emit 0181, NtFlipObjectQueryNextMessageToProducer, 0, 1, iat
  \emit 0182, NtFlipObjectReadNextMessageToProducer, 0, 1, iat
  \emit 0183, NtFlipObjectRemoveContent, 0, 1, iat
  \emit 0184, NtFlipObjectRemovePoolBuffer, 0, 1, iat
  \emit 0185, NtFlipObjectSetContent, 4, 1, iat
  \emit 0186, NtGdiAbortDoc, 0, 1, slot, \
    0x138, 0x0, state, rdx, 0x20, status32, 64
  \emit 0187, NtGdiAbortPath, 0, 1, slot, \
    0x138, 0x8, state, rdx, 0x20, status32, 64
  \emit 0188, NtGdiAddEmbFontToDC, 0, 0, slot, \
    0x138, 0x10, state, r8, 0x20, keep, 64, 64
  \emit 0189, NtGdiAddFontResourceW, 8, 0, slot, \
    0x138, 0x20, state, r10, 0x40, keep, 64, 32, 32, 32, 32, 64
  \emit 018a, NtGdiAddInitialFonts, 0, 1, slot, \
    0x138, 0x28, state, rcx, 0x28, status32
  \emit 018b, NtGdiAddRemoteFontToDC, 0, 0, slot, \
    0x138, 0x30, state, r10, 0x30, keep, 64, 64, 32, 64
  \emit 018c, NtGdiAddRemoteMMInstanceToDC, 0, 0, slot, \
    0x138, 0x38, state, r9, 0x20, keep, 64, 64, 32
  \emit 018d, NtGdiAngleArc, 8, 1, slot, \
    0x138, 0x48, state, r10, 0x40, status32, 64, 32, 32, 32, 32, 32
  \emit 018e, NtGdiAnyLinkedFonts, 0, 0, slot, \
    0x138, 0x50, state, rcx, 0x28, keep
  \emit 018f, NtGdiArcInternal, 24, 1, slot, \
    0x138, 0x58, state, r10, 0x60, status32, 32, 64, 32, 32, 32, 32, 32, 32, \
    32, 32
  \emit 0190, NtGdiBRUSHOBJ_DeleteRbrush, 0, 1, slot, \
    0x138, 0x78, state, r8, 0x20, status32, 64, 64
  \emit 0191, NtGdiBRUSHOBJ_hGetColorTransform, 0, 1, slot, \
    0x138, 0x80, state, rdx, 0x20, status64, 64
  \emit 0192, NtGdiBRUSHOBJ_pvAllocRbrush, 0, 1, slot, \
    0x138, 0x88, state, r8, 0x20, status64, 64, 32
  \emit 0193, NtGdiBRUSHOBJ_pvGetRbrush, 0, 1, slot, \
    0x138, 0x90, state, rdx, 0x20, status64, 64
  \emit 0194, NtGdiBRUSHOBJ_ulGetBrushColor, 0, 1, slot, \
    0x138, 0x98, state, rdx, 0x20, status32, 64
  \emit 0195, NtGdiBeginGdiRendering, 0, 1, slot, \
    0x138, 0x60, state, r9, 0x20, status32, 64, 32, 64
  \emit 0196, NtGdiCLIPOBJ_bEnum, 0, 1, slot, \
    0x138, 0xc8, state, r9, 0x20, status32, 64, 32, 64
  \emit 0197, NtGdiCLIPOBJ_cEnumStart, 4, 1, slot, \
    0x138, 0xd0, state, r10, 0x30, status32, 64, 32, 32, 32, 32
  \emit 0198, NtGdiCLIPOBJ_ppoGetPath, 0, 1, slot, \
    0x138, 0xd8, state, rdx, 0x20, status64, 64
  \emit 0199, NtGdiCancelDC, 0, 1, slot, \
    0x138, 0xa0, state, rdx, 0x20, status32, 64
  \emit 019a, NtGdiChangeGhostFont, 0, 0, slot, \
    0x138, 0xa8, state, r8, 0x20, keep, 64, 32
  \emit 019b, NtGdiCheckBitmapBits, 16, 1, slot, \
    0x138, 0xb0, state, r10, 0x50, status32, 64, 64, 64, 32, 32, 32, 32, 64
  \emit 019c, NtGdiClearBitmapAttributes, 0, 1, slot, \
    0x138, 0xb8, state, r8, 0x20, status64, 64, 32
  \emit 019d, NtGdiClearBrushAttributes, 0, 1, slot, \
    0x138, 0xc0, state, r8, 0x20, status64, 64, 32
  \emit 019e, NtGdiColorCorrectPalette, 8, 1, slot, \
    0x138, 0xe8, state, r10, 0x40, status32, 64, 64, 32, 32, 64, 32
  \emit 019f, NtGdiConfigureOPMProtectedOutput, 0, 1, slot, \
    0x180, 0x8, state, r10, 0x30, status32, 64, 64, 32, 64
  \emit 01a0, NtGdiConvertMetafileRect, 0, 1, slot, \
    0x138, 0x100, state, r8, 0x20, status32, 64, 64
  \emit 01a1, NtGdiCreateBitmapFromDxSurface, 4, 1, slot, \
    0x138, 0x110, state, r10, 0x30, status64, 64, 32, 32, 32, 64
  \emit 01a2, NtGdiCreateBitmapFromDxSurface2, 12, 1, slot, \
    0x138, 0x118, state, r10, 0x40, status64, 64, 32, 32, 32, 32, 32, 64
  \emit 01a3, NtGdiCreateColorTransform, 16, 1, slot, \
    0x138, 0x130, state, r10, 0x50, status64, 64, 64, 64, 32, 64, 32, 64, 32
  \emit 01a4, NtGdiCreateEllipticRgn, 0, 1, slot, \
    0x138, 0x160, state, r10, 0x30, status64, 32, 32, 32, 32
  \emit 01a5, NtGdiCreateHatchBrushInternal, 0, 1, slot, \
    0x138, 0x170, state, r9, 0x20, status64, 32, 32, 32
  \emit 01a6, NtGdiCreateMetafileDC, 0, 1, slot, \
    0x138, 0x178, state, rdx, 0x20, status64, 64
  \emit 01a7, NtGdiCreateOPMProtectedOutput, 0, 1, slot, \
    0x258, 0x0, state, r8, 0x20, status32, 64, 64
  \emit 01a8, NtGdiCreateOPMProtectedOutputs, 4, 1, slot, \
    0x258, 0x8, state, r10, 0x30, status32, 64, 32, 32, 64, 64
  \emit 01a9, NtGdiCreateRoundRectRgn, 8, 1, slot, \
    0x138, 0x198, state, r10, 0x40, status64, 32, 32, 32, 32, 32, 32
  \emit 01aa, NtGdiCreateServerMetaFile, 8, 1, slot, \
    0x138, 0x1a0, state, r10, 0x40, status64, 32, 32, 64, 32, 32, 32
  \emit 01ab, NtGdiCreateSessionMappedDIBSection, 16, 1, slot, \
    0x138, 0x1a8, state, r10, 0x50, status64, 64, 64, 32, 64, 32, 32, 32, 64
  \emit 01ac, NtGdiDDCCIGetCapabilitiesString, 0, 1, slot, \
    0xa8, 0x0, state, r9, 0x20, status32, 64, 64, 32
  \emit 01ad, NtGdiDDCCIGetCapabilitiesStringLength, 0, 1, slot, \
    0xa8, 0x8, state, r8, 0x20, status32, 64, 64
  \emit 01ae, NtGdiDDCCIGetTimingReport, 0, 1, slot, \
    0xa8, 0x10, state, r8, 0x20, status32, 64, 64
  \emit 01af, NtGdiDDCCIGetVCPFeature, 4, 1, slot, \
    0xa8, 0x18, state, r10, 0x30, status32, 64, 32, 64, 64, 64
  \emit 01b0, NtGdiDDCCISaveCurrentSettings, 0, 1, slot, \
    0xa8, 0x20, state, rdx, 0x20, status32, 64
  \emit 01b1, NtGdiDDCCISetVCPFeature, 0, 1, slot, \
    0xa8, 0x28, state, r9, 0x20, status32, 64, 32, 32
  \emit 01b2, NtGdiDdCreateFullscreenSprite, 0, 1, slot, \
    0x138, 0x1b8, state, r10, 0x30, status32, 64, 32, 64, 64
  \emit 01b3, NtGdiDdDDIAbandonSwapChain, 0, 1, iat
  \emit 01b4, NtGdiDdDDIAcquireKeyedMutex, 0, 1, iat
  \emit 01b5, NtGdiDdDDIAcquireKeyedMutex2, 0, 1, iat
  \emit 01b6, NtGdiDdDDIAcquireSwapChain, 0, 1, iat
  \emit 01b7, NtGdiDdDDIAddSurfaceToSwapChain, 0, 1, iat
  \emit 01b8, NtGdiDdDDIAdjustFullscreenGamma, 0, 1, iat
  \emit 01b9, NtGdiDdDDICacheHybridQueryValue, 0, 1, iat
  \emit 01ba, NtGdiDdDDIChangeVideoMemoryReservation, 0, 1, iat
  \emit 01bb, NtGdiDdDDICheckExclusiveOwnership, 0, 0, iat
  \emit 01bc, NtGdiDdDDICheckMonitorPowerState, 0, 1, iat
  \emit 01bd, NtGdiDdDDICheckMultiPlaneOverlaySupport, 0, 1, iat
  \emit 01be, NtGdiDdDDICheckMultiPlaneOverlaySupport2, 0, 1, iat
  \emit 01bf, NtGdiDdDDICheckMultiPlaneOverlaySupport3, 0, 1, iat
  \emit 01c0, NtGdiDdDDICheckOcclusion, 0, 1, iat
  \emit 01c1, NtGdiDdDDICheckSharedResourceAccess, 0, 1, iat
  \emit 01c2, NtGdiDdDDICheckVidPnExclusiveOwnership, 0, 1, iat
  \emit 01c3, NtGdiDdDDICloseAdapter, 0, 1, iat
  \emit 01c4, NtGdiDdDDIConfigureSharedResource, 0, 1, iat
  \emit 01c5, NtGdiDdDDICreateAllocation, 0, 1, iat
  \emit 01c6, NtGdiDdDDICreateBundleObject, 0, 1, iat
  \emit 01c7, NtGdiDdDDICreateContext, 0, 1, iat
  \emit 01c8, NtGdiDdDDICreateContextVirtual, 0, 1, iat
  \emit 01c9, NtGdiDdDDICreateDCFromMemory, 0, 1, slot, \
    0xc0, 0x8, state, rdx, 0x20, status32, 64
  \emit 01ca, NtGdiDdDDICreateDevice, 0, 1, iat
  \emit 01cb, NtGdiDdDDICreateHwContext, 0, 1, iat
  \emit 01cc, NtGdiDdDDICreateHwQueue, 0, 1, iat
  \emit 01cd, NtGdiDdDDICreateKeyedMutex, 0, 1, iat
  \emit 01ce, NtGdiDdDDICreateKeyedMutex2, 0, 1, iat
  \emit 01cf, NtGdiDdDDICreateOutputDupl, 0, 1, iat
  \emit 01d0, NtGdiDdDDICreateOverlay, 0, 1, iat
  \emit 01d1, NtGdiDdDDICreatePagingQueue, 0, 1, iat
  \emit 01d2, NtGdiDdDDICreateProtectedSession, 0, 1, iat
  \emit 01d3, NtGdiDdDDICreateSwapChain, 0, 1, iat
  \emit 01d4, NtGdiDdDDICreateSynchronizationObject, 0, 1, iat
  \emit 01d5, NtGdiDdDDIDDisplayEnum, 0, 1, iat
  \emit 01d6, NtGdiDdDDIDestroyAllocation, 0, 1, iat
  \emit 01d7, NtGdiDdDDIDestroyAllocation2, 0, 1, iat
  \emit 01d8, NtGdiDdDDIDestroyContext, 0, 1, iat
  \emit 01d9, NtGdiDdDDIDestroyDCFromMemory, 0, 1, slot, \
    0xc0, 0x10, state, rdx, 0x20, status32, 64
  \emit 01da, NtGdiDdDDIDestroyDevice, 0, 1, iat
  \emit 01db, NtGdiDdDDIDestroyHwContext, 0, 1, iat
  \emit 01dc, NtGdiDdDDIDestroyHwQueue, 0, 1, iat
  \emit 01dd, NtGdiDdDDIDestroyKeyedMutex, 0, 1, iat
  \emit 01de, NtGdiDdDDIDestroyOutputDupl, 0, 1, iat
  \emit 01df, NtGdiDdDDIDestroyOverlay, 0, 1, iat
  \emit 01e0, NtGdiDdDDIDestroyPagingQueue, 0, 1, iat
  \emit 01e1, NtGdiDdDDIDestroyProtectedSession, 0, 1, iat
  \emit 01e2, NtGdiDdDDIDestroySynchronizationObject, 0, 1, iat
  \emit 01e3, NtGdiDdDDIDispMgrCreate, 0, 1, iat
  \emit 01e4, NtGdiDdDDIDispMgrSourceOperation, 0, 1, iat
  \emit 01e5, NtGdiDdDDIDispMgrTargetOperation, 0, 1, iat
  \emit 01e6, NtGdiDdDDIEnumAdapters, 0, 1, iat
  \emit 01e7, NtGdiDdDDIEnumAdapters2, 0, 1, iat
  \emit 01e8, NtGdiDdDDIEscape, 0, 1, iat
  \emit 01e9, NtGdiDdDDIEvict, 0, 1, iat
  \emit 01ea, NtGdiDdDDIExtractBundleObject, 0, 1, iat
  \emit 01eb, NtGdiDdDDIFlipOverlay, 0, 1, iat
  \emit 01ec, NtGdiDdDDIFlushHeapTransitions, 0, 1, iat
  \emit 01ed, NtGdiDdDDIFreeGpuVirtualAddress, 0, 1, iat
  \emit 01ee, NtGdiDdDDIGetAllocationPriority, 0, 1, iat
  \emit 01ef, NtGdiDdDDIGetCachedHybridQueryValue, 0, 1, iat
  \emit 01f0, NtGdiDdDDIGetContextInProcessSchedulingPriority, 0, 1, iat
  \emit 01f1, NtGdiDdDDIGetContextSchedulingPriority, 0, 1, iat
  \emit 01f2, NtGdiDdDDIGetDWMVerticalBlankEvent, 0, 1, iat
  \emit 01f3, NtGdiDdDDIGetDeviceState, 0, 1, iat
  \emit 01f4, NtGdiDdDDIGetDisplayModeList, 0, 1, iat
  \emit 01f5, NtGdiDdDDIGetMemoryBudgetTarget, 0, 1, iat
  \emit 01f6, NtGdiDdDDIGetMultiPlaneOverlayCaps, 0, 1, iat
  \emit 01f7, NtGdiDdDDIGetMultisampleMethodList, 0, 1, iat
  \emit 01f8, NtGdiDdDDIGetOverlayState, 0, 1, iat
  \emit 01f9, NtGdiDdDDIGetPostCompositionCaps, 0, 1, iat
  \emit 01fa, NtGdiDdDDIGetPresentHistory, 0, 1, iat
  \emit 01fb, NtGdiDdDDIGetPresentQueueEvent, 0, 1, slot, \
    0xc0, 0x0, state, r8, 0x20, status32, 32, 64
  \emit 01fc, NtGdiDdDDIGetProcessDeviceRemovalSupport, 0, 1, iat
  \emit 01fd, NtGdiDdDDIGetProcessSchedulingPriorityBand, 0, 1, iat
  \emit 01fe, NtGdiDdDDIGetProcessSchedulingPriorityClass, 0, 1, iat
  \emit 01ff, NtGdiDdDDIGetResourcePresentPrivateDriverData, 0, 1, iat
  \emit 0200, NtGdiDdDDIGetRuntimeData, 0, 1, iat
  \emit 0201, NtGdiDdDDIGetScanLine, 0, 1, iat
  \emit 0202, NtGdiDdDDIGetSetSwapChainMetadata, 0, 1, iat
  \emit 0203, NtGdiDdDDIGetSharedPrimaryHandle, 0, 1, iat
  \emit 0204, NtGdiDdDDIGetSharedResourceAdapterLuid, 0, 1, iat
  \emit 0205, NtGdiDdDDIGetSharedResourceAdapterLuidFlipManager, 0, 1, iat
  \emit 0206, NtGdiDdDDIGetSwapChainSurfacePhysicalAddress, 0, 1, iat
  \emit 0207, NtGdiDdDDIGetYieldPercentage, 0, 1, iat
  \emit 0208, NtGdiDdDDIInvalidateActiveVidPn, 0, 1, iat
  \emit 0209, NtGdiDdDDIInvalidateCache, 0, 1, iat
  \emit 020a, NtGdiDdDDILock, 0, 1, iat
  \emit 020b, NtGdiDdDDILock2, 0, 1, iat
  \emit 020c, NtGdiDdDDIMakeResident, 0, 1, iat
  \emit 020d, NtGdiDdDDIMapGpuVirtualAddress, 0, 1, iat
  \emit 020e, NtGdiDdDDIMarkDeviceAsError, 0, 1, iat
  \emit 020f, NtGdiDdDDINetDispGetNextChunkInfo, 12, 1, iat
  \emit 0210, NtGdiDdDDINetDispQueryMiracastDisplayDeviceStatus, 0, 1, iat
  \emit 0211, NtGdiDdDDINetDispQueryMiracastDisplayDeviceSupport, 0, 1, iat
  \emit 0212, NtGdiDdDDINetDispStartMiracastDisplayDevice, 0, 1, iat
  \emit 0213, NtGdiDdDDINetDispStopMiracastDisplayDevice, 0, 1, iat
  \emit 0214, NtGdiDdDDIOfferAllocations, 0, 1, iat
  \emit 0215, NtGdiDdDDIOpenAdapterFromDeviceName, 0, 1, iat
  \emit 0216, NtGdiDdDDIOpenAdapterFromHdc, 0, 1, iat
  \emit 0217, NtGdiDdDDIOpenAdapterFromLuid, 0, 1, iat
  \emit 0218, NtGdiDdDDIOpenBundleObjectNtHandleFromName, 0, 1, iat
  \emit 0219, NtGdiDdDDIOpenKeyedMutex, 0, 1, iat
  \emit 021a, NtGdiDdDDIOpenKeyedMutex2, 0, 1, iat
  \emit 021b, NtGdiDdDDIOpenKeyedMutexFromNtHandle, 0, 1, iat
  \emit 021c, NtGdiDdDDIOpenNtHandleFromName, 0, 1, iat
  \emit 021d, NtGdiDdDDIOpenProtectedSessionFromNtHandle, 0, 1, iat
  \emit 021e, NtGdiDdDDIOpenResource, 0, 1, iat
  \emit 021f, NtGdiDdDDIOpenResourceFromNtHandle, 0, 1, iat
  \emit 0220, NtGdiDdDDIOpenSwapChain, 0, 1, iat
  \emit 0221, NtGdiDdDDIOpenSyncObjectFromNtHandle, 0, 1, iat
  \emit 0222, NtGdiDdDDIOpenSyncObjectFromNtHandle2, 0, 1, iat
  \emit 0223, NtGdiDdDDIOpenSyncObjectNtHandleFromName, 0, 1, iat
  \emit 0224, NtGdiDdDDIOpenSynchronizationObject, 0, 1, iat
  \emit 0225, NtGdiDdDDIOutputDuplGetFrameInfo, 0, 1, iat
  \emit 0226, NtGdiDdDDIOutputDuplGetMetaData, 0, 1, iat
  \emit 0227, NtGdiDdDDIOutputDuplGetPointerShapeData, 0, 1, iat
  \emit 0228, NtGdiDdDDIOutputDuplPresent, 0, 1, iat
  \emit 0229, NtGdiDdDDIOutputDuplReleaseFrame, 0, 1, iat
  \emit 022a, NtGdiDdDDIPollDisplayChildren, 0, 1, iat
  \emit 022b, NtGdiDdDDIPresent, 0, 1, iat
  \emit 022c, NtGdiDdDDIPresentMultiPlaneOverlay, 0, 1, iat
  \emit 022d, NtGdiDdDDIPresentMultiPlaneOverlay2, 0, 1, iat
  \emit 022e, NtGdiDdDDIPresentMultiPlaneOverlay3, 0, 1, iat
  \emit 022f, NtGdiDdDDIPresentRedirected, 0, 1, iat
  \emit 0230, NtGdiDdDDIQueryAdapterInfo, 0, 1, iat
  \emit 0231, NtGdiDdDDIQueryAllocationResidency, 0, 1, iat
  \emit 0232, NtGdiDdDDIQueryClockCalibration, 0, 1, iat
  \emit 0233, NtGdiDdDDIQueryFSEBlock, 0, 1, iat
  \emit 0234, NtGdiDdDDIQueryProcessOfferInfo, 0, 1, iat
  \emit 0235, NtGdiDdDDIQueryProtectedSessionInfoFromNtHandle, 0, 1, iat
  \emit 0236, NtGdiDdDDIQueryProtectedSessionStatus, 0, 1, iat
  \emit 0237, NtGdiDdDDIQueryRemoteVidPnSourceFromGdiDisplayName, 0, 1, iat
  \emit 0238, NtGdiDdDDIQueryResourceInfo, 0, 1, iat
  \emit 0239, NtGdiDdDDIQueryResourceInfoFromNtHandle, 0, 1, iat
  \emit 023a, NtGdiDdDDIQueryStatistics, 0, 1, iat
  \emit 023b, NtGdiDdDDIQueryVidPnExclusiveOwnership, 0, 1, iat
  \emit 023c, NtGdiDdDDIQueryVideoMemoryInfo, 0, 1, iat
  \emit 023d, NtGdiDdDDIReclaimAllocations, 0, 1, iat
  \emit 023e, NtGdiDdDDIReclaimAllocations2, 0, 1, iat
  \emit 023f, NtGdiDdDDIReleaseKeyedMutex, 0, 1, iat
  \emit 0240, NtGdiDdDDIReleaseKeyedMutex2, 0, 1, iat
  \emit 0241, NtGdiDdDDIReleaseProcessVidPnSourceOwners, 0, 1, iat
  \emit 0242, NtGdiDdDDIReleaseSwapChain, 0, 1, iat
  \emit 0243, NtGdiDdDDIRemoveSurfaceFromSwapChain, 0, 1, iat
  \emit 0244, NtGdiDdDDIRender, 0, 1, iat
  \emit 0245, NtGdiDdDDIReserveGpuVirtualAddress, 0, 1, iat
  \emit 0246, NtGdiDdDDISetAllocationPriority, 0, 1, iat
  \emit 0247, NtGdiDdDDISetContextInProcessSchedulingPriority, 0, 1, iat
  \emit 0248, NtGdiDdDDISetContextSchedulingPriority, 0, 1, iat
  \emit 0249, NtGdiDdDDISetDisplayMode, 0, 1, iat
  \emit 024a, NtGdiDdDDISetDodIndirectSwapchain, 0, 1, iat
  \emit 024b, NtGdiDdDDISetFSEBlock, 0, 1, iat
  \emit 024c, NtGdiDdDDISetGammaRamp, 0, 1, iat
  \emit 024d, NtGdiDdDDISetHwProtectionTeardownRecovery, 0, 1, iat
  \emit 024e, NtGdiDdDDISetMemoryBudgetTarget, 0, 1, iat
  \emit 024f, NtGdiDdDDISetMonitorColorSpaceTransform, 0, 1, iat
  \emit 0250, NtGdiDdDDISetProcessDeviceRemovalSupport, 0, 1, iat
  \emit 0251, NtGdiDdDDISetProcessSchedulingPriorityBand, 0, 1, iat
  \emit 0252, NtGdiDdDDISetProcessSchedulingPriorityClass, 0, 1, iat
  \emit 0253, NtGdiDdDDISetQueuedLimit, 0, 1, iat
  \emit 0254, NtGdiDdDDISetStablePowerState, 0, 1, iat
  \emit 0255, NtGdiDdDDISetStereoEnabled, 0, 1, iat
  \emit 0256, NtGdiDdDDISetSyncRefreshCountWaitTarget, 0, 1, iat
  \emit 0257, NtGdiDdDDISetVidPnSourceHwProtection, 0, 1, iat
  \emit 0258, NtGdiDdDDISetVidPnSourceOwner, 0, 1, iat
  \emit 0259, NtGdiDdDDISetYieldPercentage, 0, 1, iat
  \emit 025a, NtGdiDdDDIShareObjects, 4, 1, iat
  \emit 025b, NtGdiDdDDISharedPrimaryLockNotification, 0, 1, slot, \
    0xc0, 0x18, state, rdx, 0x20, status32, 64
  \emit 025c, NtGdiDdDDISharedPrimaryUnLockNotification, 0, 1, slot, \
    0xc0, 0x20, state, rdx, 0x20, status32, 64
  \emit 025d, NtGdiDdDDISignalSynchronizationObject, 0, 1, iat
  \emit 025e, NtGdiDdDDISignalSynchronizationObjectFromCpu, 0, 1, iat
  \emit 025f, NtGdiDdDDISignalSynchronizationObjectFromGpu, 0, 1, iat
  \emit 0260, NtGdiDdDDISignalSynchronizationObjectFromGpu2, 0, 1, iat
  \emit 0261, NtGdiDdDDISubmitCommand, 0, 1, iat
  \emit 0262, NtGdiDdDDISubmitCommandToHwQueue, 0, 1, iat
  \emit 0263, NtGdiDdDDISubmitSignalSyncObjectsToHwQueue, 0, 1, iat
  \emit 0264, NtGdiDdDDISubmitWaitForSyncObjectsToHwQueue, 0, 1, iat
  \emit 0265, NtGdiDdDDITrimProcessCommitment, 0, 1, iat
  \emit 0266, NtGdiDdDDIUnOrderedPresentSwapChain, 0, 1, iat
  \emit 0267, NtGdiDdDDIUnlock, 0, 1, iat
  \emit 0268, NtGdiDdDDIUnlock2, 0, 1, iat
  \emit 0269, NtGdiDdDDIUpdateAllocationProperty, 0, 1, iat
  \emit 026a, NtGdiDdDDIUpdateGpuVirtualAddress, 0, 1, iat
  \emit 026b, NtGdiDdDDIUpdateOverlay, 0, 1, iat
  \emit 026c, NtGdiDdDDIWaitForIdle, 0, 1, iat
  \emit 026d, NtGdiDdDDIWaitForSynchronizationObject, 0, 1, iat
  \emit 026e, NtGdiDdDDIWaitForSynchronizationObjectFromCpu, 0, 1, iat
  \emit 026f, NtGdiDdDDIWaitForSynchronizationObjectFromGpu, 0, 1, iat
  \emit 0270, NtGdiDdDDIWaitForVerticalBlankEvent, 0, 1, iat
  \emit 0271, NtGdiDdDDIWaitForVerticalBlankEvent2, 0, 1, iat
  \emit 0272, NtGdiDdDestroyFullscreenSprite, 0, 1, slot, \
    0x138, 0x1c0, state, r8, 0x20, status32, 64, 64
  \emit 0273, NtGdiDdNotifyFullscreenSpriteUpdate, 0, 1, slot, \
    0x138, 0x1c8, state, r8, 0x20, status32, 64, 64
  \emit 0274, NtGdiDdQueryVisRgnUniqueness, 0, 1, slot, \
    0x138, 0x1d0, state, rcx, 0x28, status32
  \emit 0275, NtGdiDeleteColorTransform, 0, 1, slot, \
    0x138, 0x1e8, state, r8, 0x20, status32, 64, 64
  \emit 0276, NtGdiDescribePixelFormat, 0, 1, slot, \
    0x138, 0x1f0, state, r10, 0x30, status32, 64, 32, 32, 64
  \emit 0277, NtGdiDestroyOPMProtectedOutput, 0, 1, slot, \
    0x258, 0x10, state, rdx, 0x20, status32, 64
  \emit 0278, NtGdiDestroyPhysicalMonitor, 0, 1, slot, \
    0xa8, 0x30, state, rdx, 0x20, status32, 64
  \emit 0279, NtGdiDisableUMPDSandboxing, 0, 0, slot, \
    0x138, 0x978, state, rcx, 0x28, keep
  \emit 027a, NtGdiDoBanding, 0, 1, slot, \
    0x138, 0x1f8, state, r10, 0x30, status32, 64, 32, 64, 64
  \emit 027b, NtGdiDrawEscape, 0, 1, slot, \
    0x138, 0x208, state, r10, 0x30, status32, 64, 32, 32, 64
  \emit 027c, NtGdiDwmCreatedBitmapRemotingOutput, 0, 0, slot, \
    0x138, 0x968, state, rcx, 0x28, keep
  \emit 027d, NtGdiEllipse, 4, 1, slot, \
    0x138, 0x218, state, r10, 0x30, status32, 64, 32, 32, 32, 32
  \emit 027e, NtGdiEnableEudc, 0, 1, slot, \
    0x138, 0x220, state, rdx, 0x20, status32, 32
  \emit 027f, NtGdiEndDoc, 0, 1, slot, \
    0x138, 0x228, state, rdx, 0x20, status32, 64
  \emit 0280, NtGdiEndGdiRendering, 0, 1, slot, \
    0x138, 0x230, state, r10, 0x30, status32, 64, 32, 64, 64
  \emit 0281, NtGdiEndPage, 0, 1, slot, \
    0x138, 0x238, state, rdx, 0x20, status32, 64
  \emit 0282, NtGdiEngAlphaBlend, 12, 1, slot, \
    0x138, 0x248, state, r10, 0x40, status32, 64, 64, 64, 64, 64, 64, 64
  \emit 0283, NtGdiEngAssociateSurface, 0, 1, slot, \
    0x138, 0x250, state, r9, 0x20, status32, 64, 64, 32
  \emit 0284, NtGdiEngBitBlt, 28, 1, slot, \
    0x138, 0x258, state, r10, 0x60, status32, 64, 64, 64, 64, 64, 64, 64, 64, \
    64, 64, 32
  \emit 0285, NtGdiEngCheckAbort, 0, 1, slot, \
    0x138, 0x260, state, rdx, 0x20, status32, 64
  \emit 0286, NtGdiEngComputeGlyphSet, 0, 1, slot, \
    0x138, 0x268, state, r9, 0x20, status64, 32, 32, 32
  \emit 0287, NtGdiEngCopyBits, 8, 1, slot, \
    0x138, 0x270, state, r10, 0x40, status32, 64, 64, 64, 64, 64, 64
  \emit 0288, NtGdiEngCreateBitmap, 8, 1, slot, \
    0x138, 0x278, state, rcx, 0x30, status64, 64, 32, 32, 32, 64, 64
  \emit 0289, NtGdiEngCreateClip, 0, 1, slot, \
    0x138, 0x280, state, rcx, 0x28, status64
  \emit 028a, NtGdiEngCreateDeviceBitmap, 0, 1, slot, \
    0x138, 0x288, state, rdx, 0x20, status64, 64, 64, 32
  \emit 028b, NtGdiEngCreateDeviceSurface, 0, 1, slot, \
    0x138, 0x290, state, rdx, 0x20, status64, 64, 64, 32
  \emit 028c, NtGdiEngCreatePalette, 8, 1, slot, \
    0x138, 0x298, state, r10, 0x40, status64, 32, 32, 64, 32, 32, 32
  \emit 028d, NtGdiEngDeleteClip, 0, 1, slot, \
    0x138, 0x2a0, state, rdx, 0x20, status32, 64
  \emit 028e, NtGdiEngDeletePalette, 0, 1, slot, \
    0x138, 0x2a8, state, rdx, 0x20, status32, 64
  \emit 028f, NtGdiEngDeletePath, 0, 1, slot, \
    0x138, 0x2b0, state, rdx, 0x20, status32, 64
  \emit 0290, NtGdiEngDeleteSurface, 0, 1, slot, \
    0x138, 0x2b8, state, rdx, 0x20, status32, 64
  \emit 0291, NtGdiEngEraseSurface, 0, 1, slot, \
    0x138, 0x2c0, state, r9, 0x20, status32, 64, 64, 32
  \emit 0292, NtGdiEngFillPath, 12, 1, slot, \
    0x138, 0x2c8, state, r10, 0x40, status32, 64, 64, 64, 64, 64, 32, 32
  \emit 0293, NtGdiEngGradientFill, 24, 1, slot, \
    0x138, 0x2d0, state, r10, 0x60, status32, 64, 64, 64, 64, 32, 64, 32, 64, \
    64, 32
  \emit 0294, NtGdiEngLineTo, 20, 1, slot, \
    0x138, 0x2d8, state, r10, 0x50, status32, 64, 64, 64, 32, 32, 32, 32, 64, \
    32
  \emit 0295, NtGdiEngLockSurface, 0, 1, slot, \
    0x138, 0x2e0, state, rdx, 0x20, status64, 64
  \emit 0296, NtGdiEngMarkBandingSurface, 0, 1, slot, \
    0x138, 0x2e8, state, rdx, 0x20, status32, 64
  \emit 0297, NtGdiEngPaint, 4, 1, slot, \
    0x138, 0x2f0, state, r10, 0x30, status32, 64, 64, 64, 64, 32
  \emit 0298, NtGdiEngPlgBlt, 28, 1, slot, \
    0x138, 0x2f8, state, r10, 0x60, status32, 64, 64, 64, 64, 64, 64, 64, 64, \
    64, 64, 32
  \emit 0299, NtGdiEngStretchBlt, 28, 1, slot, \
    0x138, 0x300, state, r10, 0x60, status32, 64, 64, 64, 64, 64, 64, 64, 64, \
    64, 64, 32
  \emit 029a, NtGdiEngStretchBltROP, 36, 1, slot, \
    0x138, 0x308, state, r10, 0x70, status32, 64, 64, 64, 64, 64, 64, 64, 64, \
    64, 64, 32, 64, 32
  \emit 029b, NtGdiEngStrokeAndFillPath, 24, 1, slot, \
    0x138, 0x310, state, r10, 0x60, status32, 64, 64, 64, 64, 64, 64, 64, 64, \
    32, 32
  \emit 029c, NtGdiEngStrokePath, 16, 1, slot, \
    0x138, 0x318, state, r10, 0x50, status32, 64, 64, 64, 64, 64, 64, 64, 32
  \emit 029d, NtGdiEngTextOut, 24, 0, slot, \
    0x138, 0x320, state, r10, 0x60, zero, 64, 64, 64, 64, 64, 64, 64, 64, 64, \
    32
  \emit 029e, NtGdiEngTransparentBlt, 16, 1, slot, \
    0x138, 0x328, state, r10, 0x50, status32, 64, 64, 64, 64, 64, 64, 32, 32
  \emit 029f, NtGdiEngUnlockSurface, 0, 1, slot, \
    0x138, 0x330, state, rdx, 0x20, status32, 64
  \emit 02a0, NtGdiEnsureDpiDepDefaultGuiFontForPlateau, 0, 1, slot, \
    0x138, 0x338, state, rdx, 0x20, status32, 32
  \emit 02a1, NtGdiEnumFonts, 16, 0, slot, \
    0x138, 0x340, state, r10, 0x50, keep, 64, 32, 32, 32, 64, 32, 64, 64
  \emit 02a2, NtGdiEnumObjects, 0, 1, slot, \
    0x138, 0x348, state, r10, 0x30, status32, 64, 32, 32, 64
  \emit 02a3, NtGdiEudcLoadUnloadLink, 12, 0, slot, \
    0x138, 0x350, state, r10, 0x40, keep, 64, 32, 64, 32, 32, 32, 32
  \emit 02a4, NtGdiExtFloodFill, 4, 1, slot, \
    0x138, 0x370, state, r10, 0x30, status32, 64, 32, 32, 32, 32
  \emit 02a5, NtGdiFONTOBJ_cGetAllGlyphHandles, 0, 1, slot, \
    0x138, 0x3b0, state, r8, 0x20, status32, 64, 64
  \emit 02a6, NtGdiFONTOBJ_cGetGlyphs, 4, 1, slot, \
    0x138, 0x3b8, state, r10, 0x30, status32, 64, 32, 32, 64, 64
  \emit 02a7, NtGdiFONTOBJ_pQueryGlyphAttrs, 0, 1, slot, \
    0x138, 0x3d0, state, r8, 0x20, status64, 64, 32
  \emit 02a8, NtGdiFONTOBJ_pfdg, 0, 1, slot, \
    0x138, 0x3c0, state, rdx, 0x20, status64, 64
  \emit 02a9, NtGdiFONTOBJ_pifi, 0, 1, slot, \
    0x138, 0x3c8, state, rdx, 0x20, status64, 64
  \emit 02aa, NtGdiFONTOBJ_pvTrueTypeFontFile, 0, 1, slot, \
    0x138, 0x3d8, state, r8, 0x20, status64, 64, 64
  \emit 02ab, NtGdiFONTOBJ_pxoGetXform, 0, 1, slot, \
    0x138, 0x3e0, state, rdx, 0x20, status64, 64
  \emit 02ac, NtGdiFONTOBJ_vGetInfo, 0, 1, slot, \
    0x138, 0x3e8, state, r9, 0x20, status32, 64, 32, 64
  \emit 02ad, NtGdiFlattenPath, 0, 1, slot, \
    0x138, 0x3a0, state, rdx, 0x20, status32, 64
  \emit 02ae, NtGdiFontIsLinked, 0, 0, slot, \
    0x138, 0x3a8, state, rdx, 0x20, keep, 64
  \emit 02af, NtGdiForceUFIMapping, 0, 0, slot, \
    0x138, 0x3f0, state, r8, 0x20, keep, 64, 64
  \emit 02b0, NtGdiFrameRgn, 4, 1, slot, \
    0x138, 0x3f8, state, r10, 0x30, status32, 64, 64, 64, 32, 32
  \emit 02b1, NtGdiFullscreenControl, 4, 1, slot, \
    0x138, 0x400, state, r10, 0x30, status32, 32, 64, 32, 64, 64
  \emit 02b2, NtGdiGetBitmapDpiScaleValue, 0, 1, slot, \
    0x138, 0x428, state, rdx, 0x20, status32, 64
  \emit 02b3, NtGdiGetBoundsRect, 0, 1, slot, \
    0x138, 0x430, session, r9, 0x20, status32, 64, 64, 32
  \emit 02b4, NtGdiGetCOPPCompatibleOPMInformation, 0, 1, slot, \
    0x258, 0x38, state, r9, 0x20, status32, 64, 64, 64
  \emit 02b5, NtGdiGetCertificate, 0, 1, slot, \
    0x258, 0x18, state, r10, 0x30, status32, 64, 32, 64, 32
  \emit 02b6, NtGdiGetCertificateByHandle, 0, 1, slot, \
    0x258, 0x20, state, r10, 0x30, status32, 64, 32, 64, 32
  \emit 02b7, NtGdiGetCertificateSize, 0, 1, slot, \
    0x258, 0x28, state, r9, 0x20, status32, 64, 32, 64
  \emit 02b8, NtGdiGetCertificateSizeByHandle, 0, 1, slot, \
    0x258, 0x30, state, r9, 0x20, status32, 64, 32, 64
  \emit 02b9, NtGdiGetCharABCWidthsW, 8, 0, slot, \
    0x138, 0x438, session, r10, 0x40, keep, 64, 32, 32, 64, 32, 64
  \emit 02ba, NtGdiGetCharacterPlacementW, 8, 0, slot, \
    0x138, 0x440, state, r10, 0x40, keep, 64, 64, 32, 32, 64, 32
  \emit 02bb, NtGdiGetColorAdjustment, 0, 1, slot, \
    0x138, 0x460, state, r8, 0x20, status32, 64, 64
  \emit 02bc, NtGdiGetColorSpaceforBitmap, 0, 1, slot, \
    0x138, 0x468, state, rdx, 0x20, status64, 64
  \emit 02bd, NtGdiGetCurrentDpiInfo, 0, 1, slot, \
    0x180, 0x38, state, r8, 0x20, status32, 64, 64
  \emit 02be, NtGdiGetDCDpiScaleValue, 0, 1, slot, \
    0x138, 0x470, state, rdx, 0x20, status32, 64
  \emit 02bf, NtGdiGetDeviceCaps, 0, 1, slot, \
    0x180, 0x40, session, r8, 0x20, status32, 64, 32
  \emit 02c0, NtGdiGetDeviceCapsAll, 0, 1, slot, \
    0x180, 0x48, state, r8, 0x20, status32, 64, 64
  \emit 02c1, NtGdiGetDeviceWidth, 0, 1, slot, \
    0x138, 0x498, state, rdx, 0x20, status32, 64
  \emit 02c2, NtGdiGetDhpdev, 0, 1, slot, \
    0x138, 0x4a0, state, rdx, 0x20, status64, 64
  \emit 02c3, NtGdiGetETM, 0, 0, slot, \
    0x138, 0x4c0, state, r8, 0x20, keep, 64, 64
  \emit 02c4, NtGdiGetEmbUFI, 12, 0, slot, \
    0x138, 0x4b8, state, r10, 0x40, keep, 64, 64, 64, 64, 64, 64, 64
  \emit 02c5, NtGdiGetEmbedFonts, 0, 255, slot, \
    0x138, 0x4b0, state, rcx, 0x28, minus32
  \emit 02c6, NtGdiGetEntry, 0, 1, slot, \
    0x180, 0x50, state, r8, 0x20, status32, 32, 64
  \emit 02c7, NtGdiGetEudcTimeStampEx, 0, 0, slot, \
    0x138, 0x4c8, state, r9, 0x20, keep, 64, 32, 32
  \emit 02c8, NtGdiGetFontFileData, 4, 1, slot, \
    0x138, 0x4d8, state, r10, 0x30, status32, 32, 32, 64, 64, 64
  \emit 02c9, NtGdiGetFontFileInfo, 4, 1, slot, \
    0x138, 0x4e0, state, r10, 0x30, status32, 32, 32, 64, 64, 64
  \emit 02ca, NtGdiGetFontResourceInfoInternalW, 12, 0, slot, \
    0x138, 0x4e8, state, r10, 0x40, keep, 64, 32, 32, 32, 64, 64, 32
  \emit 02cb, NtGdiGetFontUnicodeRanges, 0, 0, slot, \
    0x138, 0x4f0, state, r8, 0x20, keep, 64, 64
  \emit 02cc, NtGdiGetGlyphIndicesW, 4, 255, slot, \
    0x138, 0x4f8, state, r10, 0x30, minus32, 64, 64, 32, 64, 32
  \emit 02cd, NtGdiGetGlyphIndicesWInternal, 8, 255, slot, \
    0x138, 0x500, state, r10, 0x40, minus32, 64, 64, 32, 64, 32, 32
  \emit 02ce, NtGdiGetGlyphOutline, 16, 255, slot, \
    0x138, 0x508, session, r10, 0x50, minus32, 64, 16, 32, 64, 32, 64, 64, 32
  \emit 02cf, NtGdiGetKerningPairs, 0, 0, slot, \
    0x138, 0x510, state, r9, 0x20, keep, 64, 32, 64
  \emit 02d0, NtGdiGetLinkedUFIs, 0, 0, slot, \
    0x138, 0x518, state, r9, 0x20, keep, 64, 64, 32
  \emit 02d1, NtGdiGetMiterLimit, 0, 1, slot, \
    0x138, 0x520, state, r8, 0x20, status32, 64, 64
  \emit 02d2, NtGdiGetMonitorID, 0, 0, slot, \
    0x138, 0x528, state, r9, 0x20, keep, 64, 32, 64
  \emit 02d3, NtGdiGetNumberOfPhysicalMonitors, 0, 1, slot, \
    0x138, 0x540, state, r8, 0x20, status32, 64, 64
  \emit 02d4, NtGdiGetOPMInformation, 0, 1, slot, \
    0x258, 0x40, state, r9, 0x20, status32, 64, 64, 64
  \emit 02d5, NtGdiGetOPMRandomNumber, 0, 1, slot, \
    0x258, 0x48, state, r8, 0x20, status32, 64, 64
  \emit 02d6, NtGdiGetObjectBitmapHandle, 0, 1, slot, \
    0x138, 0x548, state, r8, 0x20, status64, 64, 64
  \emit 02d7, NtGdiGetPath, 0, 1, slot, \
    0x138, 0x558, state, r10, 0x30, status32, 64, 64, 64, 32
  \emit 02d8, NtGdiGetPerBandInfo, 0, 1, slot, \
    0x138, 0x560, state, r8, 0x20, status32, 64, 64
  \emit 02d9, NtGdiGetPhysicalMonitorDescription, 0, 1, slot, \
    0x138, 0x568, state, r9, 0x20, status32, 64, 32, 64
  \emit 02da, NtGdiGetPhysicalMonitorFromTarget, 0, 1, slot, \
    0xa8, 0x38, state, rcx, 0x20, status32, 64, 32, 64
  \emit 02db, NtGdiGetPhysicalMonitors, 0, 1, slot, \
    0x138, 0x570, state, r10, 0x30, status32, 64, 32, 64, 64
  \emit 02dc, NtGdiGetProcessSessionFonts, 4, 1, slot, \
    0x138, 0x580, state, r10, 0x30, status32, 64, 64, 64, 64, 64
  \emit 02dd, NtGdiGetPublicFontTableChangeCookie, 0, 0, slot, \
    0x138, 0x588, state, rcx, 0x28, keep
  \emit 02de, NtGdiGetRealizationInfo, 0, 1, slot, \
    0x138, 0x5a0, session, r8, 0x20, status32, 64, 64
  \emit 02df, NtGdiGetServerMetaFileBits, 12, 1, slot, \
    0x138, 0x5a8, state, r10, 0x40, status32, 64, 32, 64, 64, 64, 64, 64
  \emit 02e0, NtGdiGetSpoolMessage, 0, 1, slot, \
    0x138, 0x5b0, state, r10, 0x30, status32, 64, 32, 64, 32
  \emit 02e1, NtGdiGetStats, 4, 1, slot, \
    0x138, 0x5b8, state, r10, 0x30, status32, 64, 32, 32, 64, 32
  \emit 02e2, NtGdiGetStringBitmapW, 4, 1, slot, \
    0x138, 0x5c0, state, r10, 0x30, status32, 64, 64, 32, 32, 64
  \emit 02e3, NtGdiGetSuggestedOPMProtectedOutputArraySize, 0, 1, slot, \
    0x258, 0x50, state, r8, 0x20, status32, 64, 64
  \emit 02e4, NtGdiGetTextExtentExW, 16, 0, slot, \
    0x138, 0x5e0, session, r10, 0x50, keep, 64, 64, 32, 32, 64, 64, 64, 32
  \emit 02e5, NtGdiGetUFI, 8, 0, slot, \
    0x138, 0x600, state, r10, 0x40, keep, 64, 64, 64, 64, 64, 64
  \emit 02e6, NtGdiGetUFIPathname, 24, 0, slot, \
    0x138, 0x608, state, r10, 0x60, zero, 64, 64, 64, 64, 32, 64, 64, 64, 64, \
    64
  \emit 02e7, NtGdiGradientFill, 8, 1, slot, \
    0x138, 0x618, state, r10, 0x40, status32, 64, 64, 32, 64, 32, 32
  \emit 02e8, NtGdiHLSurfGetInformation, 0, 0, slot, \
    0x138, 0x628, session, r10, 0x30, keep, 64, 32, 64, 64
  \emit 02e9, NtGdiHLSurfSetInformation, 0, 0, slot, \
    0x138, 0x630, state, r10, 0x30, keep, 64, 32, 64, 32
  \emit 02ea, NtGdiHT_Get8BPPFormatPalette, 0, 1, slot, \
    0x138, 0x638, state, r10, 0x30, status32, 64, 16, 16, 16
  \emit 02eb, NtGdiHT_Get8BPPMaskPalette, 8, 1, slot, \
    0x138, 0x640, state, r10, 0x40, status32, 64, 32, 8, 16, 16, 16
  \emit 02ec, NtGdiIcmBrushInfo, 16, 1, slot, \
    0x138, 0x648, state, r10, 0x50, status32, 64, 64, 64, 64, 64, 64, 64, 32
  \emit 02ed, NtGdiInit, 0, 0, slot, \
    0x180, 0x68, state, rcx, 0x28, keep
  \emit 02ee, NtGdiInit2, 0, 0, slot, \
    0x180, 0x70, state, rcx, 0x28, keep
  \emit 02ef, NtGdiInitSpool, 0, 1, slot, \
    0x138, 0x650, state, rcx, 0x28, status32
  \emit 02f0, NtGdiMakeFontDir, 4, 0, slot, \
    0x138, 0x670, state, r10, 0x30, keep, 32, 64, 32, 64, 32
  \emit 02f1, NtGdiMakeInfoDC, 0, 1, slot, \
    0x138, 0x678, state, r8, 0x20, status32, 64, 32
  \emit 02f2, NtGdiMakeObjectUnXferable, 0, 0, slot, \
    0x138, 0x680, state, rdx, 0x20, keep, 64
  \emit 02f3, NtGdiMakeObjectXferable, 0, 0, slot, \
    0x138, 0x688, state, r8, 0x20, keep, 64, 32
  \emit 02f4, NtGdiMirrorWindowOrg, 0, 1, slot, \
    0x138, 0x698, state, rdx, 0x20, status32, 64
  \emit 02f5, NtGdiMonoBitmap, 0, 1, slot, \
    0x138, 0x6a8, state, rdx, 0x20, status32, 64
  \emit 02f6, NtGdiMoveTo, 0, 1, slot, \
    0x138, 0x6b0, state, r10, 0x30, status32, 64, 32, 32, 64
  \emit 02f7, NtGdiOffsetClipRgn, 0, 1, slot, \
    0x138, 0x6b8, state, r9, 0x20, status32, 64, 32, 32
  \emit 02f8, NtGdiPATHOBJ_bEnum, 0, 1, slot, \
    0x138, 0x6c8, state, r8, 0x20, status32, 64, 64
  \emit 02f9, NtGdiPATHOBJ_bEnumClipLines, 0, 1, slot, \
    0x138, 0x6d0, state, r9, 0x20, status32, 64, 32, 64
  \emit 02fa, NtGdiPATHOBJ_vEnumStart, 0, 1, slot, \
    0x138, 0x6d8, state, rdx, 0x20, status32, 64
  \emit 02fb, NtGdiPATHOBJ_vEnumStartClipLines, 0, 1, slot, \
    0x138, 0x6e0, state, r10, 0x30, status32, 64, 64, 64, 64
  \emit 02fc, NtGdiPATHOBJ_vGetBounds, 0, 1, slot, \
    0x138, 0x6e8, state, r8, 0x20, status32, 64, 64
  \emit 02fd, NtGdiPathToRegion, 0, 1, slot, \
    0x138, 0x6f0, state, rdx, 0x20, status64, 64
  \emit 02fe, NtGdiPlgBlt, 28, 1, slot, \
    0x138, 0x6f8, state, r10, 0x60, status32, 64, 64, 64, 32, 32, 32, 32, 64, \
    32, 32, 32
  \emit 02ff, NtGdiPolyDraw, 0, 1, slot, \
    0x138, 0x700, state, r10, 0x30, status32, 64, 64, 64, 32
  \emit 0300, NtGdiPolyTextOutW, 0, 1, slot, \
    0x138, 0x710, state, r10, 0x30, status32, 64, 64, 32, 32
  \emit 0301, NtGdiPtInRegion, 0, 1, slot, \
    0x138, 0x718, state, r9, 0x20, status32, 64, 32, 32
  \emit 0302, NtGdiPtVisible, 0, 1, slot, \
    0x138, 0x720, state, r9, 0x20, status32, 64, 32, 32
  \emit 0303, NtGdiQueryFonts, 0, 0, slot, \
    0x138, 0x730, state, r9, 0x20, keep, 64, 32, 64
  \emit 0304, NtGdiRemoveFontResourceW, 8, 0, slot, \
    0x138, 0x750, state, r10, 0x40, keep, 64, 32, 32, 32, 32, 64
  \emit 0305, NtGdiRemoveMergeFont, 0, 0, slot, \
    0x138, 0x758, state, r8, 0x20, keep, 64, 64
  \emit 0306, NtGdiResetDC, 4, 1, slot, \
    0x138, 0x760, state, r10, 0x30, status32, 64, 64, 64, 64, 64
  \emit 0307, NtGdiResizePalette, 0, 1, slot, \
    0x138, 0x768, state, r8, 0x20, status32, 64, 32
  \emit 0308, NtGdiRoundRect, 12, 1, slot, \
    0x138, 0x778, state, r10, 0x40, status32, 64, 32, 32, 32, 32, 32, 32
  \emit 0309, NtGdiSTROBJ_bEnum, 0, 1, slot, \
    0x138, 0x8b8, state, r9, 0x20, status32, 64, 64, 64
  \emit 030a, NtGdiSTROBJ_bEnumPositionsOnly, 0, 1, slot, \
    0x138, 0x8c0, state, r9, 0x20, status32, 64, 64, 64
  \emit 030b, NtGdiSTROBJ_bGetAdvanceWidths, 0, 1, slot, \
    0x138, 0x8c8, state, r10, 0x30, status32, 64, 32, 32, 64
  \emit 030c, NtGdiSTROBJ_dwGetCodePage, 0, 1, slot, \
    0x138, 0x8d0, state, rdx, 0x20, status32, 64
  \emit 030d, NtGdiSTROBJ_vEnumStart, 0, 1, slot, \
    0x138, 0x8d8, state, rdx, 0x20, status32, 64
  \emit 030e, NtGdiScaleRgn, 0, 1, slot, \
    0x138, 0x788, state, r8, 0x20, status32, 64, 64
  \emit 030f, NtGdiScaleValues, 0, 1, slot, \
    0x138, 0x790, state, r9, 0x20, status32, 64, 64, 32
  \emit 0310, NtGdiScaleViewportExtEx, 8, 1, slot, \
    0x138, 0x798, state, r10, 0x40, status32, 64, 32, 32, 32, 32, 64
  \emit 0311, NtGdiScaleWindowExtEx, 8, 1, slot, \
    0x138, 0x7a0, state, r10, 0x40, status32, 64, 32, 32, 32, 32, 64
  \emit 0312, NtGdiSelectBrush, 0, 1, slot, \
    0x138, 0x7b0, state, r8, 0x20, status64, 64, 64
  \emit 0313, NtGdiSelectClipPath, 0, 1, slot, \
    0x138, 0x7b8, state, r8, 0x20, status32, 64, 32
  \emit 0314, NtGdiSelectPen, 0, 1, slot, \
    0x138, 0x7c8, state, r8, 0x20, status64, 64, 64
  \emit 0315, NtGdiSetBitmapAttributes, 0, 1, slot, \
    0x138, 0x7d0, state, r8, 0x20, status64, 64, 32
  \emit 0316, NtGdiSetBrushAttributes, 0, 1, slot, \
    0x138, 0x7f0, state, r8, 0x20, status64, 64, 32
  \emit 0317, NtGdiSetColorAdjustment, 0, 1, slot, \
    0x138, 0x800, state, r8, 0x20, status32, 64, 64
  \emit 0318, NtGdiSetColorSpace, 0, 1, slot, \
    0x138, 0x808, state, r8, 0x20, status32, 64, 64
  \emit 0319, NtGdiSetFontXform, 0, 0, slot, \
    0x138, 0x820, state, r9, 0x20, keep, 64, 32, 32
  \emit 031a, NtGdiSetIcmMode, 0, 1, slot, \
    0x138, 0x828, session, r9, 0x20, status32, 64, 32, 32
  \emit 031b, NtGdiSetLinkedUFIs, 0, 0, slot, \
    0x138, 0x838, state, r9, 0x20, keep, 64, 64, 32
  \emit 031c, NtGdiSetMagicColors, 0, 1, slot, \
    0x138, 0x840, state, rdx, 0x20, status32, 64, 32, 32
  \emit 031d, NtGdiSetOPMSigningKeyAndSequenceNumbers, 0, 1, slot, \
    0x180, 0x98, state, r8, 0x20, status32, 64, 64
  \emit 031e, NtGdiSetPUMPDOBJ, 0, 0, slot, \
    0x138, 0x868, state, r10, 0x30, keep, 64, 32, 64, 64
  \emit 031f, NtGdiSetPixelFormat, 0, 1, slot, \
    0x138, 0x860, state, r8, 0x20, status32, 64, 32
  \emit 0320, NtGdiSetRectRgn, 4, 1, slot, \
    0x180, 0xa0, state, r10, 0x30, status32, 64, 32, 32, 32, 32
  \emit 0321, NtGdiSetSizeDevice, 0, 1, slot, \
    0x138, 0x870, state, r9, 0x20, status32, 64, 32, 32
  \emit 0322, NtGdiSetSystemPaletteUse, 0, 1, slot, \
    0x138, 0x878, state, r8, 0x20, status32, 64, 32
  \emit 0323, NtGdiSetTextJustification, 0, 0, slot, \
    0x138, 0x880, state, r9, 0x20, keep, 64, 32, 32
  \emit 0324, NtGdiSetUMPDSandboxState, 0, 1, slot, \
    0x138, 0x888, state, rdx, 0x20, status32, 32
  \emit 0325, NtGdiStartDoc, 0, 1, slot, \
    0x138, 0x898, state, r10, 0x30, status32, 64, 64, 64, 32
  \emit 0326, NtGdiStartPage, 0, 1, slot, \
    0x138, 0x8a0, state, rdx, 0x20, status32, 64
  \emit 0327, NtGdiStrokeAndFillPath, 0, 1, slot, \
    0x138, 0x8e0, state, rdx, 0x20, status32, 64
  \emit 0328, NtGdiStrokePath, 0, 1, slot, \
    0x138, 0x8e8, state, rdx, 0x20, status32, 64
  \emit 0329, NtGdiSwapBuffers, 0, 1, slot, \
    0x138, 0x8f0, state, rdx, 0x20, status32, 64
  \emit 032a, NtGdiTransparentBlt, 28, 1, slot, \
    0x138, 0x900, state, r10, 0x60, status32, 64, 32, 32, 32, 32, 64, 32, 32, \
    32, 32, 32
  \emit 032b, NtGdiUMPDEngFreeUserMem, 0, 1, slot, \
    0x138, 0x908, state, rdx, 0x20, status32, 64
  \emit 032c, NtGdiUnloadPrinterDriver, 0, 1, slot, \
    0x138, 0x910, state, r8, 0x20, status32, 64, 32
  \emit 032d, NtGdiUnmapMemFont, 0, 1, slot, \
    0x138, 0x918, state, rdx, 0x20, status32, 64
  \emit 032e, NtGdiUpdateColors, 0, 1, slot, \
    0x138, 0x928, state, rdx, 0x20, status32, 64
  \emit 032f, NtGdiUpdateTransform, 0, 1, slot, \
    0x138, 0x930, state, rdx, 0x20, status32, 64
  \emit 0330, NtGdiWaitForTextReady, 0, 0, slot, \
    0x138, 0x970, state, rcx, 0x28, keep
  \emit 0331, NtGdiWidenPath, 0, 1, slot, \
    0x138, 0x938, state, rdx, 0x20, status32, 64
  \emit 0332, NtGdiXFORMOBJ_bApplyXform, 4, 1, slot, \
    0x138, 0x940, state, r10, 0x30, status32, 64, 32, 32, 64, 64
  \emit 0333, NtGdiXFORMOBJ_iGetXform, 0, 1, slot, \
    0x138, 0x948, state, r8, 0x20, status32, 64, 64
  \emit 0334, NtGdiXLATEOBJ_cGetPalette, 0, 1, slot, \
    0x138, 0x950, state, r10, 0x30, status32, 64, 32, 32, 64
  \emit 0335, NtGdiXLATEOBJ_hGetColorTransform, 0, 1, slot, \
    0x138, 0x958, state, rdx, 0x20, status64, 64
  \emit 0336, NtUserGetOwnerTransformedMonitorRect, 0, 0, slot, \
    0x150, 0x5a8, state, r10, 0x30, keep, 64, 64, 32, 64
  \emit 0337, NtGdiXLATEOBJ_iXlate, 0, 1, slot, \
    0x138, 0x960, state, r8, 0x20, status32, 64, 32
  \emit 0338, NtHWCursorUpdatePointer, 0, 0, slot, \
    0x78, 0x0, state, r8, 0x20, keep, 64, 64
  \emit 0339, NtInputSpaceRegionFromPoint, 4, 0, slot, \
    0x198, 0x18, state, rcx, 0x20, keep, 64, 64, 64, 64, 64
  \emit 033a, NtIsOneCoreTransformMode, 0, 0, slot, \
    0x198, 0x40, session, rcx, 0x28, keep
  \emit 033b, NtKSTInitialize, 0, 255, slot, \
    0x1b0, 0x18, state, r8, 0x20, minus32, 64, 64
  \emit 033c, NtKSTWait, 0, 255, slot, \
    0x1b0, 0x48, state, rcx, 0x28, minus32
  \emit 033d, NtMITAccessibilityTimerNotification, 0, 0, slot, \
    0x1b0, 0x20, state, rdx, 0x20, keep, 32
  \emit 033e, NtMITActivateInputProcessing, 0, 255, slot, \
    0x1b0, 0x10, state, r8, 0x20, minus32, 64, 64
  \emit 033f, NtMITConfigureVirtualTouchpad, 0, 0, slot, \
    0x1b0, 0xd0, state, r8, 0x20, keep, 64, 64
  \emit 0340, NtMITCoreMsgKOpenConnectionTo, 0, 255, slot, \
    0x1b0, 0x28, state, r8, 0x20, minus32, 32, 64
  \emit 0341, NtMITDeactivateInputProcessing, 0, 255, slot, \
    0x1b0, 0x30, state, rcx, 0x28, minus32
  \emit 0342, NtMITDisableMouseIntercept, 0, 0, slot, \
    0x1b0, 0x38, state, rcx, 0x28, keep
  \emit 0343, NtMITDispatchCompletion, 0, 255, slot, \
    0x1b0, 0x40, session, r8, 0x20, ones32, 64, 64
  \emit 0344, NtMITEnableMouseIntercept, 0, 0, slot, \
    0x1b0, 0x50, state, rdx, 0x20, keep, 32
  \emit 0345, NtMITGetCursorUpdateHandle, 0, 255, slot, \
    0x1b0, 0x58, state, rcx, 0x28, minus64
  \emit 0346, NtMITInitMinuserThread, 0, 255, slot, \
    0x228, 0x0, state, rdx, 0x20, minus64, 64
  \emit 0347, NtMITMinuserSetInputTransformOffset, 0, 0, slot, \
    0x210, 0x0, state, r9, 0x20, keep, 64, 32, 32
  \emit 0348, NtMITMinuserWindowDestroyed, 0, 255, slot, \
    0x228, 0x20, state, rdx, 0x20, minus64, 64
  \emit 0349, NtMITPostMouseInputMessage, 0, 0, slot, \
    0x1b0, 0xb8, state, r10, 0x30, keep, 64, 32, 64, 64
  \emit 034a, NtMITPostThreadEventMessage, 4, 0, slot, \
    0x1b0, 0xc0, state, r10, 0x30, keep, 32, 64, 32, 32, 32
  \emit 034b, NtMITPostWindowEventMessage, 4, 0, slot, \
    0x1b0, 0xc8, state, r10, 0x30, keep, 64, 64, 32, 32, 32
  \emit 034c, NtMITPrepareReceiveInputMessage, 8, 255, slot, \
    0x210, 0x8, state, r10, 0x40, minus64, 64, 64, 32, 64, 64, 64
  \emit 034d, NtMITPrepareSendInputMessage, 0, 255, slot, \
    0x210, 0x10, state, r9, 0x20, minus64, 64, 32, 64
  \emit 034e, NtMITProcessDelegateCapturedPointers, 0, 0, slot, \
    0x210, 0x18, state, rdx, 0x20, keep, 64
  \emit 034f, NtMITSetInputCallbacks, 0, 255, slot, \
    0x1b0, 0x60, state, rdx, 0x20, minus64, 64
  \emit 0350, NtMITSetInputDelegationMode, 0, 0, slot, \
    0x1b0, 0x68, state, r10, 0x30, keep, 32, 32, 32, 32
  \emit 0351, NtMITSetInputObservationState, 0, 1, slot, \
    0x1b0, 0x70, state, r9, 0x20, status32, 32, 32, 32
  \emit 0352, NtMITSetKeyboardInputRoutingPolicy, 0, 1, slot, \
    0x1b0, 0x78, state, rdx, 0x20, status32, 32
  \emit 0353, NtMITSetKeyboardOverriderState, 0, 255, slot, \
    0x1b0, 0x8, state, rdx, 0x20, minus64, 32
  \emit 0354, NtMITSetLastInputRecipient, 0, 0, slot, \
    0x1b0, 0x80, state, rdx, 0x20, keep, 32
  \emit 0355, NtMITSynthesizeKeyboardInput, 0, 255, slot, \
    0x1b0, 0x0, state, r9, 0x20, minus32, 32, 64, 64
  \emit 0356, NtMITSynthesizeMouseInput, 0, 0, slot, \
    0x1b0, 0x88, state, r9, 0x20, keep, 64, 32, 64
  \emit 0357, NtMITSynthesizeTouchInput, 0, 0, slot, \
    0x1b0, 0x90, state, rdx, 0x20, keep, 64
  \emit 0358, NtMITUninitMinuserThread, 0, 255, slot, \
    0x228, 0x28, state, rcx, 0x28, minus64
  \emit 0359, NtMITUpdateInputGlobals, 4, 0, slot, \
    0x1b0, 0x98, state, r10, 0x30, keep, 32, 32, 16, 32, 32
  \emit 035a, NtMapVisualRelativePoints, 12, 0, slot, \
    0x270, 0xd0, state, r10, 0x30, keep, 64, 64, 32, 64, 64, 64, 64
  \emit 035b, NtMinGetInputTransform, 0, 0, slot, \
    0x1f8, 0x38, state, r9, 0x20, keep, 64, 64, 64
  \emit 035c, NtMinInteropCoreMessagingWithInput, 0, 0, slot, \
    0x1f8, 0x28, state, rdx, 0x20, keep, 64
  \emit 035d, NtMinQPeekForInput, 20, 0, slot, \
    0x1f8, 0x18, state, r10, 0x50, keep, 64, 64, 32, 32, 32, 64, 64, 64, 64
  \emit 035e, NtMinQSuspendInputProcessing, 0, 0, slot, \
    0x1f8, 0x30, state, rdx, 0x20, keep, 32
  \emit 035f, NtMinQUpdateWakeMask, 0, 0, slot, \
    0x1f8, 0x20, state, rdx, 0x20, keep, 32
  \emit 0360, NtModerncoreBeginLayoutUpdate, 0, 0, slot, \
    0x1e0, 0x0, state, r8, 0x20, keep, 64, 32
  \emit 0361, NtModerncoreCreateDCompositionHwndTarget, 0, 0, slot, \
    0x1e0, 0x8, state, r10, 0x30, keep, 64, 32, 32, 64
  \emit 0362, NtModerncoreCreateGDIHwndTarget, 0, 0, slot, \
    0x240, 0x10, state, r9, 0x20, keep, 64, 32, 64
  \emit 0363, NtModerncoreDestroyDCompositionHwndTarget, 0, 0, slot, \
    0x1e0, 0x10, state, r9, 0x20, keep, 64, 32, 32
  \emit 0364, NtModerncoreDestroyGDIHwndTarget, 0, 0, slot, \
    0x240, 0x18, state, r8, 0x20, keep, 64, 32
  \emit 0365, NtModerncoreEnableResizeLayoutSynchronization, 0, 0, slot, \
    0x1e0, 0x18, state, r9, 0x20, keep, 64, 32, 32
  \emit 0366, NtModerncoreGetNavigationWindowVisual, 0, 0, slot, \
    0x240, 0x0, state, r9, 0x20, keep, 64, 32, 64
  \emit 0367, NtModerncoreGetResizeDCompositionSynchronizationObject, 0, 0, \
    slot, \
    0x1e0, 0x20, state, r9, 0x20, keep, 64, 32, 64
  \emit 0368, NtModerncoreGetWindowContentVisual, 0, 0, slot, \
    0x240, 0x20, state, r10, 0x30, keep, 64, 32, 32, 64
  \emit 0369, NtModerncoreIdleTimerThread, 0, 0, slot, \
    0x240, 0x28, state, rcx, 0x28, keep
  \emit 036a, NtModerncoreIsResizeLayoutSynchronizationEnabled, 0, 0, slot, \
    0x1e0, 0x28, state, r8, 0x20, keep, 64, 32
  \emit 036b, NtModerncoreProcessConnect, 0, 1, slot, \
    0x240, 0x30, state, r8, 0x20, status32, 64, 64
  \emit 036c, NtModerncoreRegisterEnhancedNavigationWindowHandle, 0, 0, slot, \
    0x240, 0x8, state, r8, 0x20, keep, 64, 32
  \emit 036d, NtModerncoreRegisterNavigationWindowHandle, 0, 0, slot, \
    0x240, 0x38, state, r8, 0x20, keep, 64, 32
  \emit 036e, NtModerncoreSetNavigationServiceSid, 0, 0, slot, \
    0x240, 0x40, state, rdx, 0x20, keep, 64
  \emit 036f, NtModerncoreUnregisterNavigationWindowHandle, 0, 0, slot, \
    0x240, 0x48, state, r8, 0x20, keep, 64, 32
  \emit 0370, NtNotifyPresentToCompositionSurface, 0, 1, iat
  \emit 0371, NtOpenCompositionSurfaceDirtyRegion, 0, 1, iat
  \emit 0372, NtOpenCompositionSurfaceRealizationInfo, 0, 1, iat
  \emit 0373, NtOpenCompositionSurfaceSectionInfo, 0, 1, iat
  \emit 0374, NtQueryCompositionInputIsImplicit, 0, 1, slot, \
    0x198, 0x48, state, r8, 0x20, status32, 64, 64
  \emit 0375, NtQueryCompositionInputQueueAndTransform, 0, 1, slot, \
    0x198, 0x50, session, r10, 0x30, status32, 64, 32, 64, 64
  \emit 0376, NtQueryCompositionInputSink, 0, 1, slot, \
    0x198, 0x58, state, r8, 0x20, status32, 64, 64
  \emit 0377, NtQueryCompositionInputSinkLuid, 0, 1, slot, \
    0x198, 0x60, session, r8, 0x20, status32, 64, 64
  \emit 0378, NtQueryCompositionInputSinkViewId, 0, 1, slot, \
    0x198, 0x68, state, r8, 0x20, status32, 64, 64
  \emit 0379, NtQueryCompositionSurfaceBinding, 0, 1, iat
  \emit 037a, NtQueryCompositionSurfaceFrameRate, 0, 1, iat
  \emit 037b, NtQueryCompositionSurfaceHDRMetaData, 4, 1, iat
  \emit 037c, NtQueryCompositionSurfaceRenderingRealization, 0, 1, iat
  \emit 037d, NtQueryCompositionSurfaceStatistics, 0, 1, iat
  \emit 037e, NtRIMAddInputObserver, 16, 0, slot, \
    0x1c8, 0x0, state, r10, 0x50, keep, 64, 32, 64, 32, 32, 32, 32, 64
  \emit 037f, NtRIMAreSiblingDevices, 0, 0, slot, \
    0x1c8, 0x8, state, r9, 0x20, keep, 64, 64, 64
  \emit 0380, NtRIMDeviceIoControl, 20, 0, slot, \
    0x1c8, 0x10, state, r10, 0x50, keep, 64, 64, 32, 64, 32, 64, 32, 64, 32
  \emit 0381, NtRIMEnableMonitorMappingForDevice, 0, 0, slot, \
    0x1c8, 0x18, state, r9, 0x20, keep, 64, 64, 64
  \emit 0382, NtRIMFreeInputBuffer, 0, 0, slot, \
    0x1c8, 0x20, state, r8, 0x20, keep, 64, 64
  \emit 0383, NtRIMGetDevicePreparsedData, 0, 0, slot, \
    0x1c8, 0x28, state, r10, 0x30, keep, 64, 64, 64, 64
  \emit 0384, NtRIMGetDevicePreparsedDataLockfree, 0, 0, slot, \
    0x1c8, 0x30, state, r9, 0x20, keep, 64, 64, 64
  \emit 0385, NtRIMGetDeviceProperties, 0, 0, slot, \
    0x1c8, 0x38, state, r9, 0x20, keep, 64, 64, 64
  \emit 0386, NtRIMGetDevicePropertiesLockfree, 0, 0, slot, \
    0x1c8, 0x40, state, r8, 0x20, keep, 64, 64
  \emit 0387, NtRIMGetPhysicalDeviceRect, 0, 0, slot, \
    0x1c8, 0x48, state, r9, 0x20, keep, 64, 64, 64
  \emit 0388, NtRIMGetSourceProcessId, 0, 0, slot, \
    0x1c8, 0x50, state, r9, 0x20, keep, 64, 64, 64
  \emit 0389, NtRIMObserveNextInput, 0, 0, slot, \
    0x1c8, 0x58, state, rdx, 0x20, keep, 64
  \emit 038a, NtRIMOnAsyncPnpWorkNotification, 0, 0, slot, \
    0x1c8, 0x68, state, rdx, 0x20, keep, 64
  \emit 038b, NtRIMOnPnpNotification, 0, 0, slot, \
    0x1c8, 0x60, state, rdx, 0x20, keep, 64
  \emit 038c, NtRIMOnTimerNotification, 0, 0, slot, \
    0x1c8, 0x70, state, rdx, 0x20, keep, 64
  \emit 038d, NtRIMQueryDevicePath, 0, 0, slot, \
    0x1c8, 0xa8, state, r8, 0x20, keep, 64, 64
  \emit 038e, NtRIMReadInput, 12, 0, slot, \
    0x1c8, 0x78, state, r10, 0x40, keep, 64, 64, 32, 64, 64, 64, 64
  \emit 038f, NtRIMRegisterForInputEx, 24, 0, slot, \
    0x60, 0x0, state, r10, 0x60, zero, 32, 64, 32, 64, 64, 64, 64, 64, 64, 64
  \emit 0390, NtRIMRemoveInputObserver, 0, 0, slot, \
    0x1c8, 0x80, state, rdx, 0x20, keep, 64
  \emit 0391, NtRIMSetDeadzoneRotation, 0, 0, slot, \
    0x1c8, 0xb0, state, rdx, 0x20, keep, 32
  \emit 0392, NtRIMSetExtendedDeviceProperty, 0, 0, slot, \
    0x1c8, 0x88, state, r9, 0x20, keep, 64, 64, 32
  \emit 0393, NtRIMSetTestModeStatus, 0, 0, slot, \
    0x1c8, 0x90, state, rdx, 0x20, keep, 32
  \emit 0394, NtRIMUnregisterForInput, 0, 0, slot, \
    0x1c8, 0x98, state, rdx, 0x20, keep, 64
  \emit 0395, NtRIMUpdateInputObserverRegistration, 0, 0, slot, \
    0x1c8, 0xa0, state, r10, 0x30, keep, 64, 32, 64, 32
  \emit 0396, NtSetCompositionSurfaceAnalogExclusive, 0, 1, iat
  \emit 0397, NtSetCompositionSurfaceBufferUsage, 4, 1, iat
  \emit 0398, NtSetCompositionSurfaceDirectFlipState, 0, 1, iat
  \emit 0399, NtSetCompositionSurfaceIndependentFlipInfo, 16, 1, iat
  \emit 039a, NtSetCompositionSurfaceStatistics, 0, 1, iat
  \emit 039b, NtSetCursorInputSpace, 0, 0, slot, \
    0x198, 0x70, state, rcx, 0x20, keep, 64
  \emit 039c, NtSetPointerDeviceInputSpace, 0, 0, slot, \
    0x198, 0x78, state, r9, 0x20, keep, 64, 64, 64
  \emit 039d, NtSetShellCursorState, 0, 0, slot, \
    0x198, 0x80, state, r9, 0x20, keep, 32, 64, 32
  \emit 039e, NtTokenManagerConfirmOutstandingAnalogToken, 0, 1, iat
  \emit 039f, NtTokenManagerCreateCompositionTokenHandle, 8, 1, iat
  \emit 03a0, NtTokenManagerCreateFlipObjectReturnTokenHandle, 0, 1, iat
  \emit 03a1, NtTokenManagerCreateFlipObjectTokenHandle, 20, 1, iat
  \emit 03a2, NtTokenManagerGetAnalogExclusiveSurfaceUpdates, 4, 1, iat
  \emit 03a3, NtTokenManagerGetAnalogExclusiveTokenEvent, 0, 1, iat
  \emit 03a4, NtTokenManagerOpenSectionAndEvents, 0, 1, iat
  \emit 03a5, NtTokenManagerThread, 0, 1, iat
  \emit 03a6, NtUnBindCompositionSurface, 0, 1, iat
  \emit 03a7, NtUpdateInputSinkTransforms, 0, 1, slot, \
    0x198, 0x88, state, r8, 0x20, status32, 64, 32
  \emit 03a8, NtUserAcquireIAMKey, 0, 0, slot, \
    0x150, 0x0, state, rdx, 0x20, keep, 64
  \emit 03a9, NtUserAcquireInteractiveControlBackgroundAccess, 0, 0, slot, \
    0x150, 0x8, state, r9, 0x20, keep, 32, 32, 64
  \emit 03aa, NtUserAddClipboardFormatListener, 0, 0, slot, \
    0x150, 0x18, state, rdx, 0x20, keep, 64
  \emit 03ab, NtUserAddVisualIdentifier, 0, 0, slot, \
    0x270, 0xf0, state, r8, 0x20, keep, 64, 64
  \emit 03ac, NtUserAllowSetForegroundWindow, 0, 0, slot, \
    0x150, 0x4b0, state, rdx, 0x20, keep, 32
  \emit 03ad, NtUserApplyWindowAction, 0, 0, slot, \
    0x150, 0x1198, state, r8, 0x20, keep, 64, 64
  \emit 03ae, NtUserArrangeIconicWindows, 0, 0, slot, \
    0x150, 0x1118, state, rdx, 0x20, keep, 64
  \emit 03af, NtUserAssociateInputContext, 0, 1, slot, \
    0x150, 0x28, state, r9, 0x20, status32, 64, 64, 32
  \emit 03b0, NtUserAutoPromoteMouseInPointer, 0, 0, slot, \
    0x150, 0x60, state, rdx, 0x20, keep, 32
  \emit 03b1, NtUserAutoRotateScreen, 0, 0, slot, \
    0x150, 0x70, state, rdx, 0x20, keep, 32
  \emit 03b2, NtUserBeginDeferWindowPos, 0, 0, slot, \
    0x150, 0x308, state, rdx, 0x20, keep, 32
  \emit 03b3, NtUserBeginLayoutUpdate, 0, 0, slot, \
    0x150, 0x78, state, rdx, 0x20, keep, 64
  \emit 03b4, NtUserBlockInput, 0, 0, slot, \
    0x150, 0x90, state, rdx, 0x20, keep, 32
  \emit 03b5, NtUserBroadcastImeShowStatusChange, 0, 0, slot, \
    0x150, 0xfe8, state, r8, 0x20, keep, 64, 32
  \emit 03b6, NtUserBroadcastThemeChangeEvent, 0, 0, slot, \
    0x150, 0x98, state, r8, 0x20, keep, 64, 64
  \emit 03b7, NtUserBuildHimcList, 0, 1, slot, \
    0x150, 0xa0, state, r9, 0x30, status32, 32, 32, 64, 64
  \emit 03b8, NtUserBuildPropList, 0, 1, slot, \
    0x150, 0xb8, state, r10, 0x30, status32, 64, 32, 64, 64
  \emit 03b9, NtUserCalculatePopupWindowPosition, 4, 0, slot, \
    0x150, 0xc8, state, r10, 0x30, keep, 64, 64, 32, 64, 64
  \emit 03ba, NtUserCanCurrentThreadChangeForeground, 0, 0, slot, \
    0x150, 0xe0, state, rcx, 0x28, keep
  \emit 03bb, NtUserCancelQueueEventCompletionPacket, 0, 0, slot, \
    0x150, 0x618, state, rcx, 0x28, keep
  \emit 03bc, NtUserChangeDisplaySettings, 0, 255, slot, \
    0x288, 0x0, state, r10, 0x30, minus32, 64, 64, 32, 64
  \emit 03bd, NtUserChangeWindowMessageFilter, 0, 0, slot, \
    0x150, 0xf8, state, r8, 0x20, keep, 32, 32
  \emit 03be, NtUserChangeWindowMessageFilterEx, 0, 0, slot, \
    0x150, 0xf0, state, r10, 0x30, keep, 64, 32, 32, 64
  \emit 03bf, NtUserCheckImeShowStatusInThread, 0, 0, slot, \
    0x150, 0x1108, state, rdx, 0x20, keep, 64
  \emit 03c0, NtUserCheckProcessForClipboardAccess, 0, 0, slot, \
    0x150, 0x108, state, r8, 0x20, keep, 32, 64
  \emit 03c1, NtUserCheckProcessSession, 0, 0, slot, \
    0x270, 0x8, state, rdx, 0x20, keep, 32
  \emit 03c2, NtUserCheckWindowThreadDesktop, 0, 0, slot, \
    0x150, 0x110, state, r8, 0x20, keep, 64, 32
  \emit 03c3, NtUserChildWindowFromPointEx, 0, 0, slot, \
    0x150, 0x118, state, rdx, 0x20, keep, 64, 64, 32
  \emit 03c4, NtUserCitSetInfo, 0, 0, slot, \
    0x270, 0x150, state, r8, 0x20, keep, 64, 64
  \emit 03c5, NtUserClearForeground, 0, 0, slot, \
    0x150, 0x120, state, rcx, 0x28, keep
  \emit 03c6, NtUserClearWakeMask, 0, 0, slot, \
    0x150, 0x610, state, rcx, 0x28, keep
  \emit 03c7, NtUserClearWindowState, 0, 0, slot, \
    0x150, 0x1050, state, r8, 0x20, keep, 64, 32
  \emit 03c8, NtUserClipCursor, 0, 0, slot, \
    0x270, 0x10, state, rdx, 0x20, keep, 64
  \emit 03c9, NtUserCompositionInputSinkLuidFromPoint, 4, 0, slot, \
    0x150, 0x130, state, r10, 0x30, keep, 32, 64, 64, 64, 64
  \emit 03ca, NtUserCompositionInputSinkViewInstanceIdFromPoint, 0, 0, slot, \
    0x150, 0x138, state, r8, 0x20, keep, 64, 64
  \emit 03cb, NtUserConfigureActivationObject, 4, 255, slot, \
    0x168, 0x10, state, r10, 0x30, minus64, 64, 32, 32, 32, 32
  \emit 03cc, NtUserConfirmResizeCommit, 0, 0, slot, \
    0x150, 0x140, state, rdx, 0x20, keep, 64
  \emit 03cd, NtUserConvertPrimaryPointerToMouseDrag, 0, 0, slot, \
    0x150, 0x1200, state, rcx, 0x28, keep
  \emit 03ce, NtUserConvertToInterceptWindow, 0, 0, slot, \
    0x150, 0x1168, state, rdx, 0x20, keep, 64
  \emit 03cf, NtUserCreateActivationObject, 0, 255, slot, \
    0x168, 0x0, state, r9, 0x20, minus64, 64, 64, 64
  \emit 03d0, NtUserCreateBaseWindow, 0, 0, slot, \
    0x228, 0x8, state, r9, 0x20, keep, 64, 32, 32
  \emit 03d1, NtUserCreateDCompositionHwndTarget, 0, 0, slot, \
    0x120, 0x0, state, r9, 0x20, keep, 64, 32, 64
  \emit 03d2, NtUserCreateDesktopEx, 8, 0, slot, \
    0x270, 0x108, state, r10, 0x40, keep, 64, 64, 64, 32, 32, 32
  \emit 03d3, NtUserCreateEmptyCursorObject, 0, 0, slot, \
    0x150, 0x188, session, rdx, 0x20, keep, 32
  \emit 03d4, NtUserCreateInputContext, 0, 0, slot, \
    0x150, 0x190, state, rdx, 0x20, keep, 64
  \emit 03d5, NtUserCreateLayoutSyncForHwnd, 0, 0, slot, \
    0x150, 0x1248, state, r8, 0x20, keep, 64, 64
  \emit 03d6, NtUserCreateMenu, 0, 0, slot, \
    0x150, 0x200, state, rcx, 0x28, keep
  \emit 03d7, NtUserCreatePalmRejectionDelayZone, 4, 0, slot, \
    0x198, 0x90, state, r10, 0x30, keep, 64, 64, 64, 64, 32
  \emit 03d8, NtUserCreatePopupMenu, 0, 0, slot, \
    0x150, 0x1f8, state, rcx, 0x28, keep
  \emit 03d9, NtUserCreateSyntheticPointerDevice2, 0, 0, slot, \
    0x198, 0x100, state, r8, 0x20, keep, 64, 64
  \emit 03da, NtUserCreateSystemThreads, 0, 0, slot, \
    0x198, 0x170, state, rcx, 0x28, keep
  \emit 03db, NtUserCreateWindowStation, 16, 0, slot, \
    0x168, 0x48, state, r10, 0x50, keep, 64, 32, 64, 32, 32, 64, 64, 32
  \emit 03dc, NtUserCreateWindowStationEx, 20, 0, slot, \
    0x168, 0x50, state, r10, 0x50, keep, 64, 32, 64, 32, 32, 64, 64, 32, 32
  \emit 03dd, NtUserCsDdeUninitialize, 0, 0, slot, \
    0x150, 0x1000, state, rdx, 0x20, keep, 64
  \emit 03de, NtUserCtxDisplayIOCtl, 0, 1, slot, \
    0x150, 0x1a8, state, r9, 0x20, status32, 32, 64, 32
  \emit 03df, NtUserDWP_GetEnabledPopupOffset, 0, 0, slot, \
    0x150, 0x10a8, state, rdx, 0x20, keep, 64
  \emit 03e0, NtUserDeferWindowDpiChanges, 0, 0, slot, \
    0x150, 0x1b8, state, rdx, 0x20, keep, 64
  \emit 03e1, NtUserDeferWindowPosAndBand, 24, 0, slot, \
    0x150, 0x1c0, state, r10, 0x60, zero, 64, 64, 64, 32, 32, 32, 32, 32, 32, \
    32
  \emit 03e2, NtUserDeferredDesktopRotation, 0, 0, slot, \
    0x150, 0x470, state, rcx, 0x28, keep
  \emit 03e3, NtUserDelegateCapturePointers, 0, 0, slot, \
    0x48, 0x0, state, r9, 0x20, keep, 32, 64, 64
  \emit 03e4, NtUserDelegateInput, 8, 0, slot, \
    0x48, 0x8, state, r10, 0x40, keep, 32, 64, 64, 64, 32, 32
  \emit 03e5, NtUserDeregisterShellHookWindow, 0, 0, slot, \
    0x150, 0x10b0, state, rdx, 0x20, keep, 64
  \emit 03e6, NtUserDestroyActivationObject, 0, 255, slot, \
    0x168, 0x8, state, rdx, 0x20, minus64, 64
  \emit 03e7, NtUserDestroyCaret, 0, 0, slot, \
    0x150, 0x180, state, rcx, 0x28, keep
  \emit 03e8, NtUserDestroyDCompositionHwndTarget, 0, 0, slot, \
    0x120, 0x8, state, r8, 0x20, keep, 64, 32
  \emit 03e9, NtUserDestroyInputContext, 0, 0, slot, \
    0x150, 0x1e8, state, rdx, 0x20, keep, 64
  \emit 03ea, NtUserDestroyPalmRejectionDelayZone, 0, 0, slot, \
    0x198, 0x98, state, rdx, 0x20, keep, 32
  \emit 03eb, NtUserDisableImmersiveOwner, 0, 0, slot, \
    0x150, 0x210, state, rdx, 0x20, keep, 64
  \emit 03ec, NtUserDisableProcessWindowFiltering, 0, 0, slot, \
    0x150, 0x218, state, rcx, 0x28, keep
  \emit 03ed, NtUserDisableProcessWindowsGhosting, 0, 0, slot, \
    0x150, 0x710, state, rcx, 0x28, keep
  \emit 03ee, NtUserDisableThreadIme, 0, 0, slot, \
    0x150, 0x220, state, rdx, 0x20, keep, 32
  \emit 03ef, NtUserDiscardPointerFrameMessages, 0, 0, slot, \
    0x150, 0x230, state, rdx, 0x20, keep, 32
  \emit 03f0, NtUserDisplayConfigGetDeviceInfo, 0, 1, slot, \
    0x288, 0x8, session, rdx, 0x20, status32, 64
  \emit 03f1, NtUserDisplayConfigSetDeviceInfo, 0, 1, slot, \
    0x288, 0x10, state, rdx, 0x20, status32, 64
  \emit 03f2, NtUserDoInitMessagePumpHook, 0, 0, slot, \
    0x150, 0xea0, state, rcx, 0x28, keep
  \emit 03f3, NtUserDoMenuOperation, 0, 0, slot, \
    0x150, 0x1240, state, rdx, 0x20, keep, 64
  \emit 03f4, NtUserDoSoundConnect, 0, 1, slot, \
    0x150, 0x240, state, rcx, 0x28, status32
  \emit 03f5, NtUserDoSoundDisconnect, 0, 1, slot, \
    0x150, 0x248, state, rcx, 0x28, status32
  \emit 03f6, NtUserDoUninitMessagePumpHook, 0, 0, slot, \
    0x150, 0xea8, state, rcx, 0x28, keep
  \emit 03f7, NtUserDownlevelTouchpad, 0, 0, slot, \
    0x270, 0xd8, state, r8, 0x20, keep, 32, 64
  \emit 03f8, NtUserDragDetect, 0, 0, slot, \
    0x150, 0x250, state, rdx, 0x20, keep, 64, 64
  \emit 03f9, NtUserDragObject, 4, 0, slot, \
    0x150, 0x258, state, r10, 0x30, keep, 64, 64, 32, 64, 64
  \emit 03fa, NtUserDrainThreadCoreMessagingCompletions, 0, 0, slot, \
    0x150, 0x38, state, rcx, 0x28, keep
  \emit 03fb, NtUserDrainThreadCoreMessagingCompletions2, 0, 0, slot, \
    0x150, 0x40, session, rdx, 0x20, keep, 64
  \emit 03fc, NtUserDrawAnimatedRects, 0, 0, slot, \
    0x150, 0x260, state, r10, 0x30, keep, 64, 32, 64, 64
  \emit 03fd, NtUserDrawCaption, 0, 0, slot, \
    0x150, 0x268, state, r10, 0x30, keep, 64, 64, 64, 32
  \emit 03fe, NtUserDrawCaptionTemp, 12, 0, slot, \
    0x150, 0x270, state, r10, 0x40, keep, 64, 64, 64, 64, 64, 64, 32
  \emit 03ff, NtUserDrawMenuBar, 0, 0, slot, \
    0x150, 0x1110, state, rdx, 0x20, keep, 64
  \emit 0400, NtUserDrawMenuBarTemp, 4, 0, slot, \
    0x150, 0x280, state, r10, 0x30, keep, 64, 64, 64, 64, 64
  \emit 0401, NtUserDwmGetRemoteSessionOcclusionEvent, 0, 0, slot, \
    0x150, 0x298, state, rcx, 0x28, keep
  \emit 0402, NtUserDwmGetRemoteSessionOcclusionState, 0, 0, slot, \
    0x150, 0x2a0, state, rcx, 0x28, keep
  \emit 0403, NtUserDwmKernelShutdown, 0, 0, slot, \
    0x120, 0x18, state, rcx, 0x28, keep
  \emit 0404, NtUserDwmKernelStartup, 0, 0, slot, \
    0x120, 0x20, state, rcx, 0x28, keep
  \emit 0405, NtUserDwmLockScreenUpdates, 0, 0, slot, \
    0x150, 0x848, state, rdx, 0x20, keep, 32
  \emit 0406, NtUserDwmValidateWindow, 0, 0, slot, \
    0x150, 0x2a8, state, r8, 0x20, keep, 64, 32
  \emit 0407, NtUserDwmWindowNotificationsEnabled, 0, 0, slot, \
    0x150, 0x1190, state, rdx, 0x20, keep, 32
  \emit 0408, NtUserEnableChildWindowDpiMessage, 0, 0, slot, \
    0x150, 0x2c0, state, r8, 0x20, keep, 64, 32
  \emit 0409, NtUserEnableIAMAccess, 0, 0, slot, \
    0x150, 0x2c8, state, r8, 0x20, keep, 64, 32
  \emit 040a, NtUserEnableModernAppWindowKeyboardIntercept, 0, 0, slot, \
    0x150, 0xff8, state, r8, 0x20, keep, 64, 32
  \emit 040b, NtUserEnableMouseInPointer, 0, 0, slot, \
    0x198, 0xb0, state, rdx, 0x20, keep, 32
  \emit 040c, NtUserEnableMouseInPointerForThread, 0, 0, slot, \
    0x150, 0x58, state, rcx, 0x28, keep
  \emit 040d, NtUserEnableMouseInPointerForWindow, 0, 0, slot, \
    0x150, 0x68, state, r8, 0x20, keep, 64, 32
  \emit 040e, NtUserEnableMouseInputForCursorSuppression, 0, 0, slot, \
    0x150, 0x2d8, state, rdx, 0x20, keep, 32
  \emit 040f, NtUserEnableNonClientDpiScaling, 0, 0, slot, \
    0x150, 0x2e0, state, rdx, 0x20, keep, 64
  \emit 0410, NtUserEnableResizeLayoutSynchronization, 0, 0, slot, \
    0x120, 0x28, state, r8, 0x20, keep, 64, 32
  \emit 0411, NtUserEnableSessionForMMCSS, 0, 0, slot, \
    0x150, 0x288, state, rdx, 0x20, keep, 32
  \emit 0412, NtUserEnableShellWindowManagementBehavior, 0, 0, slot, \
    0x150, 0xce0, state, r8, 0x20, keep, 32, 32
  \emit 0413, NtUserEnableSoftwareCursorForScreenCapture, 0, 0, slot, \
    0x150, 0x2f0, state, rdx, 0x20, keep, 32
  \emit 0414, NtUserEnableSynchronizedLayout, 0, 0, slot, \
    0x150, 0x1250, state, rdx, 0x20, keep, 64
  \emit 0415, NtUserEnableTouchPad, 0, 0, slot, \
    0x198, 0xa0, state, rdx, 0x20, keep, 32
  \emit 0416, NtUserEnableWindow, 0, 0, slot, \
    0x150, 0x6f8, session, r8, 0x20, keep, 64, 32
  \emit 0417, NtUserEnableWindowGDIScaledDpiMessage, 0, 0, slot, \
    0x150, 0x2f8, state, r8, 0x20, keep, 64, 32
  \emit 0418, NtUserEnableWindowResizeOptimization, 0, 0, slot, \
    0x150, 0x300, state, r9, 0x20, keep, 32, 32, 32
  \emit 0419, NtUserEnableWindowShellWindowManagementBehavior, 0, 0, slot, \
    0x150, 0x11b8, state, r9, 0x20, keep, 64, 32, 32
  \emit 041a, NtUserSetSensorPresence, 0, 0, slot, \
    0x150, 0xcc8, state, rdx, 0x20, keep, 32
  \emit 041b, NtUserEndMenu, 0, 0, slot, \
    0x150, 0x318, state, rcx, 0x28, keep
  \emit 041c, NtUserEnsureDpiDepSysMetCacheForPlateau, 0, 0, slot, \
    0x150, 0x2b8, state, rdx, 0x20, keep, 32
  \emit 041d, NtUserEnsureDpiMetricsForDpi, 0, 0, slot, \
    0x150, 0x1210, state, rdx, 0x20, keep, 16
  \emit 041e, NtUserEnsureDpiServerInfoForDpi, 0, 0, slot, \
    0x150, 0x1218, state, rdx, 0x20, keep, 16
  \emit 041f, NtUserEnsureOemBitmapInfoForDpi, 0, 0, slot, \
    0x150, 0x1220, state, rdx, 0x20, keep, 16
  \emit 0420, NtUserEnterMoveSizeLoop, 0, 0, slot, \
    0x150, 0x11c0, state, rdx, 0x20, keep, 64, 64, 32
  \emit 0421, NtUserEnumClipboardFormats, 0, 0, slot, \
    0x150, 0x10, state, rdx, 0x20, keep, 32
  \emit 0422, NtUserEvent, 0, 0, slot, \
    0x150, 0x328, state, rdx, 0x20, keep, 64
  \emit 0423, NtUserFlashWindowEx, 0, 0, slot, \
    0x150, 0x350, state, rdx, 0x20, keep, 64
  \emit 0424, NtUserForceEnableNumpadTranslation, 0, 0, slot, \
    0x150, 0xfa8, state, rdx, 0x20, keep, 32
  \emit 0425, NtUserForceWindowToDpiForTest, 0, 0, slot, \
    0x150, 0x358, state, r8, 0x20, keep, 64, 32
  \emit 0426, NtUserFrostCrashedWindow, 0, 0, slot, \
    0x150, 0x368, state, r8, 0x20, keep, 64, 64
  \emit 0427, NtUserFunctionalizeDisplayConfig, 8, 1, slot, \
    0x288, 0x30, state, r10, 0x40, status32, 32, 64, 64, 64, 64, 64
  \emit 0428, NtUserGetActiveProcessesDpis, 0, 0, slot, \
    0x150, 0x378, state, rcx, 0x28, keep
  \emit 0429, NtUserGetAppImeLevel, 0, 0, slot, \
    0x150, 0x388, state, rdx, 0x20, keep, 64
  \emit 042a, NtUserGetAutoRotationState, 0, 0, slot, \
    0x150, 0x398, state, rdx, 0x20, keep, 64
  \emit 042b, NtUserGetCIMSSM, 0, 0, slot, \
    0x150, 0x3c0, state, rdx, 0x20, keep, 64
  \emit 042c, NtUserGetCaretPos, 0, 0, slot, \
    0x150, 0x3b0, state, rdx, 0x20, keep, 64
  \emit 042d, NtUserGetClassIcoCur, 0, 0, slot, \
    0x150, 0x1058, state, r8, 0x20, keep, 64, 32
  \emit 042e, NtUserGetClipCursor, 0, 0, slot, \
    0x168, 0x20, state, rdx, 0x20, keep, 64
  \emit 042f, NtUserGetClipboardAccessToken, 0, 0, slot, \
    0x150, 0x3d8, state, r8, 0x20, keep, 64, 32
  \emit 0430, NtUserGetClipboardMetadata, 0, 0, slot, \
    0x150, 0x1140, state, r8, 0x20, keep, 32, 64
  \emit 0431, NtUserGetClipboardViewer, 0, 0, slot, \
    0x150, 0x400, state, rcx, 0x28, keep
  \emit 0432, NtUserGetComboBoxInfo, 0, 0, slot, \
    0x150, 0x408, state, r8, 0x20, keep, 64, 64
  \emit 0433, NtUserGetCurrentDpiInfoForWindow, 0, 0, slot, \
    0x150, 0x428, state, r8, 0x20, keep, 64, 64
  \emit 0434, NtUserGetCurrentInputMessageSource, 0, 0, slot, \
    0x150, 0x430, session, rdx, 0x20, keep, 64
  \emit 0435, NtUserGetCursor, 0, 0, slot, \
    0x150, 0x438, state, rcx, 0x28, keep
  \emit 0436, NtUserGetCursorInfo, 0, 0, slot, \
    0x150, 0x450, session, rdx, 0x20, keep, 64
  \emit 0437, NtUserGetCursorPos, 0, 0, slot, \
    0x150, 0x440, session, r8, 0x20, keep, 64, 32
  \emit 0438, NtUserGetDCompositionHwndBitmap, 0, 0, slot, \
    0x120, 0x10, state, r8, 0x20, keep, 64, 64
  \emit 0439, NtUserGetDManipHookInitFunction, 0, 0, slot, \
    0x150, 0x488, state, r8, 0x20, keep, 64, 64
  \emit 043a, NtUserGetDesktopID, 0, 0, slot, \
    0x150, 0x460, state, r8, 0x20, keep, 32, 64
  \emit 043b, NtUserGetDesktopVisualTransform, 0, 0, slot, \
    0x240, 0x70, state, rdx, 0x20, keep, 64
  \emit 043c, NtUserGetDeviceChangeInfo, 0, 0, slot, \
    0x150, 0x5b8, state, rcx, 0x28, keep
  \emit 043d, NtUserGetDisplayAutoRotationPreferences, 0, 0, slot, \
    0x150, 0x478, state, rdx, 0x20, keep, 64
  \emit 043e, NtUserGetDisplayAutoRotationPreferencesByProcessId, 0, 0, slot, \
    0x150, 0x480, state, r9, 0x20, keep, 32, 64, 64
  \emit 043f, NtUserGetDisplayConfigBufferSizes, 0, 1, slot, \
    0x288, 0x38, session, r8, 0x20, status32, 32, 64
  \emit 0440, NtUserGetDpiForCurrentProcess, 0, 0, slot, \
    0x150, 0x490, state, rcx, 0x28, keep
  \emit 0441, NtUserGetDpiForMonitor, 0, 0, slot, \
    0x270, 0x20, session, r10, 0x30, keep, 64, 32, 64, 64
  \emit 0442, NtUserGetDwmCursorShape, 0, 0, slot, \
    0x48, 0x20, state, r10, 0x30, keep, 32, 64, 32, 64
  \emit 0443, NtUserGetExtendedPointerDeviceProperty, 0, 0, slot, \
    0x270, 0x88, state, r8, 0x20, keep, 64, 64
  \emit 0444, NtUserGetGestureConfig, 8, 0, slot, \
    0x150, 0x4b8, state, r10, 0x40, keep, 64, 32, 32, 64, 64, 32
  \emit 0445, NtUserGetGestureExtArgs, 0, 0, slot, \
    0x150, 0x4c0, state, r9, 0x20, keep, 64, 32, 64
  \emit 0446, NtUserGetGestureInfo, 0, 0, slot, \
    0x150, 0x4c8, state, r8, 0x20, keep, 64, 64
  \emit 0447, NtUserGetGuiResources, 0, 0, slot, \
    0x150, 0x4d0, session, r8, 0x20, keep, 64, 32
  \emit 0448, NtUserGetHDevName, 0, 0, slot, \
    0x288, 0x40, session, r8, 0x20, keep, 64, 64
  \emit 0449, NtUserGetHimetricScaleFactorFromPixelLocation, 4, 0, slot, \
    0x150, 0x4e0, state, rdx, 0x30, keep, 64, 64, 64, 64, 64
  \emit 044a, NtUserGetIMEShowStatus, 0, 0, slot, \
    0x150, 0x228, state, rcx, 0x28, keep
  \emit 044b, NtUserGetImeHotKey, 0, 0, slot, \
    0x150, 0x4f8, state, r10, 0x30, keep, 32, 64, 64, 64
  \emit 044c, NtUserGetImeInfoEx, 0, 0, slot, \
    0x150, 0x500, state, r8, 0x20, keep, 64, 32
  \emit 044d, NtUserGetInputContainerId, 0, 0, slot, \
    0x198, 0xc0, state, r10, 0x30, keep, 64, 64, 64, 64
  \emit 044e, NtUserGetInputDesktop, 0, 0, slot, \
    0x150, 0x468, state, rcx, 0x28, keep
  \emit 044f, NtUserGetInputEvent, 0, 0, slot, \
    0x150, 0xb00, state, rdx, 0x20, keep, 32
  \emit 0450, NtUserGetInputLocaleInfo, 0, 0, slot, \
    0x168, 0x78, state, r8, 0x20, keep, 64, 64
  \emit 0451, NtUserGetInteractiveControlDeviceInfo, 0, 0, slot, \
    0x150, 0x508, state, r8, 0x20, keep, 32, 64
  \emit 0452, NtUserGetInteractiveControlInfo, 0, 0, slot, \
    0x150, 0x510, state, r8, 0x20, keep, 32, 64
  \emit 0453, NtUserGetInteractiveCtrlSupportedWaveforms, 0, 0, slot, \
    0x150, 0x518, state, r9, 0x20, keep, 32, 64, 64
  \emit 0454, NtUserGetKeyNameText, 0, 0, slot, \
    0x150, 0x538, state, r9, 0x20, keep, 32, 64, 32
  \emit 0455, NtUserGetKeyboardInputThreadId, 0, 0, slot, \
    0x168, 0x88, state, rcx, 0x28, keep
  \emit 0456, NtUserGetKeyboardLayout, 0, 0, slot, \
    0x198, 0xc8, session, rdx, 0x20, keep, 32
  \emit 0457, NtUserGetKeyboardLayoutName, 0, 0, slot, \
    0x150, 0x530, state, rdx, 0x20, keep, 64
  \emit 0458, NtUserGetKeyboardType, 0, 0, slot, \
    0x198, 0xe0, state, rdx, 0x20, keep, 32
  \emit 0459, NtUserGetLatestInputMessageData, 0, 0, slot, \
    0x150, 0x11f0, state, rdx, 0x20, keep, 64
  \emit 045a, NtUserGetLayeredWindowAttributes, 0, 0, slot, \
    0x150, 0x540, state, r10, 0x30, keep, 64, 64, 64, 64
  \emit 045b, NtUserGetListBoxInfo, 0, 0, slot, \
    0x150, 0x548, state, rdx, 0x20, keep, 64
  \emit 045c, NtUserGetMenuIndex, 0, 0, slot, \
    0x150, 0x558, state, r8, 0x20, keep, 64, 64
  \emit 045d, NtUserGetMenuItemRect, 0, 0, slot, \
    0x150, 0x560, state, r10, 0x30, keep, 64, 64, 32, 64
  \emit 045e, NtUserGetMessagePos, 0, 0, slot, \
    0x150, 0xeb8, session, rcx, 0x28, keep
  \emit 045f, NtUserGetMinuserIdForBaseWindow, 0, 0, slot, \
    0x228, 0x10, state, rdx, 0x20, keep, 64
  \emit 0460, NtUserGetModernAppWindow, 0, 0, slot, \
    0x150, 0x10a0, session, rdx, 0x20, keep, 64
  \emit 0461, NtUserGetMouseMovePointsEx, 4, 255, slot, \
    0x150, 0x590, state, r10, 0x30, minus32, 32, 64, 64, 32, 32
  \emit 0462, NtUserGetOemBitmapSize, 0, 0, slot, \
    0x150, 0x598, state, r8, 0x20, keep, 32, 64
  \emit 0463, NtUserGetPhysicalDeviceRect, 0, 0, slot, \
    0x150, 0x5b0, state, r8, 0x20, keep, 64, 64
  \emit 0464, NtUserGetPointerCursorId, 0, 0, slot, \
    0x270, 0x28, state, r8, 0x20, keep, 32, 64
  \emit 0465, NtUserGetPointerDevice, 0, 0, slot, \
    0x78, 0x8, state, r8, 0x20, keep, 64, 64
  \emit 0466, NtUserGetPointerDeviceCursors, 0, 0, slot, \
    0x150, 0x5c0, state, r9, 0x20, keep, 64, 64, 64
  \emit 0467, NtUserGetPointerDeviceInputSpace, 0, 0, slot, \
    0x270, 0x38, state, r8, 0x20, keep, 64, 64
  \emit 0468, NtUserGetPointerDeviceOrientation, 0, 0, slot, \
    0x270, 0x30, state, r8, 0x20, keep, 64, 64
  \emit 0469, NtUserGetPointerDeviceProperties, 0, 0, slot, \
    0x78, 0x10, state, r9, 0x20, keep, 64, 64, 64
  \emit 046a, NtUserGetPointerDeviceRects, 0, 0, slot, \
    0x78, 0x18, session, r9, 0x20, keep, 64, 64, 64
  \emit 046b, NtUserGetPointerDevices, 0, 0, slot, \
    0x78, 0x20, state, r8, 0x20, keep, 64, 64
  \emit 046c, NtUserGetPointerFrameTimes, 0, 0, slot, \
    0x270, 0x40, state, r9, 0x20, keep, 32, 32, 64
  \emit 046d, NtUserGetPointerIdForPromotion, 0, 0, slot, \
    0x150, 0x11f8, state, rcx, 0x28, keep
  \emit 046e, NtUserGetPointerInfoList, 16, 0, slot, \
    0x270, 0x48, session, r10, 0x50, keep, 32, 32, 32, 32, 32, 64, 64, 64
  \emit 046f, NtUserGetPointerInputTransform, 0, 0, slot, \
    0x270, 0x50, session, r9, 0x20, keep, 32, 32, 64
  \emit 0470, NtUserGetPointerProprietaryId, 0, 0, slot, \
    0x270, 0x68, state, r8, 0x20, keep, 32, 64
  \emit 0471, NtUserGetPointerType, 0, 0, slot, \
    0x270, 0x58, state, r8, 0x20, keep, 32, 64
  \emit 0472, NtUserGetPriorityClipboardFormat, 0, 0, slot, \
    0x150, 0x5c8, state, r8, 0x20, keep, 64, 32
  \emit 0473, NtUserGetProcessDefaultLayout, 0, 0, slot, \
    0x150, 0x528, state, rdx, 0x20, keep, 64
  \emit 0474, NtUserGetProcessDpiAwarenessContext, 0, 0, slot, \
    0x270, 0x78, state, rdx, 0x20, keep, 64
  \emit 0475, NtUserGetProcessUIContextInformation, 0, 0, slot, \
    0x150, 0x5d0, session, r8, 0x20, keep, 64, 64
  \emit 0476, NtUserGetProp2, 0, 0, slot, \
    0x150, 0x5e0, session, r8, 0x20, keep, 64, 64
  \emit 0477, NtUserGetQueueIocp, 0, 0, slot, \
    0x150, 0x608, state, rcx, 0x28, keep
  \emit 0478, NtUserGetQueueStatus, 0, 0, slot, \
    0x78, 0x40, session, rdx, 0x20, keep, 32
  \emit 0479, NtUserGetQueueStatusReadonly, 0, 0, slot, \
    0x150, 0x5f0, session, rdx, 0x20, keep, 32
  \emit 047a, NtUserGetRawInputBuffer, 0, 255, slot, \
    0x150, 0x620, state, r9, 0x20, minus32, 64, 64, 32
  \emit 047b, NtUserGetRawInputData, 4, 255, slot, \
    0x150, 0x628, session, r10, 0x30, ones32, 64, 32, 64, 64, 32
  \emit 047c, NtUserGetRawInputDeviceInfo, 0, 255, slot, \
    0x150, 0x630, state, r10, 0x30, minus32, 64, 32, 64, 64
  \emit 047d, NtUserGetRawInputDeviceList, 0, 255, slot, \
    0x150, 0x638, state, r9, 0x20, minus32, 64, 64, 32
  \emit 047e, NtUserGetRawPointerDeviceData, 4, 0, slot, \
    0x270, 0x80, state, r10, 0x30, keep, 32, 32, 32, 64, 64
  \emit 047f, NtUserGetRegisteredRawInputDevices, 0, 255, slot, \
    0x150, 0x648, state, r9, 0x20, minus32, 64, 64, 32
  \emit 0480, NtUserGetRequiredCursorSizes, 0, 0, slot, \
    0x150, 0x650, state, r8, 0x20, keep, 64, 64
  \emit 0481, NtUserGetResizeDCompositionSynchronizationObject, 0, 0, slot, \
    0x120, 0x30, state, r8, 0x20, keep, 64, 64
  \emit 0482, NtUserGetSendMessageReceiver, 0, 0, slot, \
    0x150, 0x568, state, rdx, 0x20, keep, 32
  \emit 0483, NtUserGetSharedWindowData, 0, 0, slot, \
    0x240, 0x68, state, r10, 0x30, keep, 64, 32, 64, 32
  \emit 0484, NtUserGetSysMenuOffset, 0, 0, slot, \
    0x150, 0x1100, state, rdx, 0x20, keep, 64
  \emit 0485, NtUserGetSystemContentRects, 0, 0, slot, \
    0x270, 0x140, state, r8, 0x20, keep, 64, 64
  \emit 0486, NtUserGetSystemDpiForProcess, 0, 0, slot, \
    0x168, 0x30, state, rdx, 0x20, keep, 64
  \emit 0487, NtUserGetTopLevelWindow, 0, 0, slot, \
    0x150, 0x670, state, rdx, 0x20, keep, 64
  \emit 0488, NtUserGetTouchInputInfo, 0, 0, slot, \
    0x150, 0x678, state, r10, 0x30, keep, 64, 32, 64, 32
  \emit 0489, NtUserGetTouchValidationStatus, 0, 0, slot, \
    0x150, 0x680, state, rdx, 0x20, keep, 64
  \emit 048a, NtUserGetUniformSpaceMapping, 0, 0, slot, \
    0x270, 0xe0, state, r8, 0x20, keep, 64, 64
  \emit 048b, NtUserGetUnpredictedMessagePos, 0, 0, slot, \
    0x150, 0xeb0, state, rcx, 0x28, keep
  \emit 048c, NtUserGetUpdatedClipboardFormats, 0, 0, slot, \
    0x150, 0x688, state, r9, 0x20, keep, 64, 32, 64
  \emit 048d, NtUserGetWOWClass, 0, 0, slot, \
    0x150, 0x6f0, state, r8, 0x20, keep, 64, 64
  \emit 048e, NtUserGetWinStationInfo, 0, 0, slot, \
    0x150, 0x150, state, rdx, 0x20, keep, 64
  \emit 048f, NtUserGetWindowBand, 0, 0, slot, \
    0x150, 0x6a0, state, r8, 0x20, keep, 64, 64
  \emit 0490, NtUserGetWindowCompositionAttribute, 0, 0, slot, \
    0x150, 0x6a8, session, r8, 0x20, keep, 64, 64
  \emit 0491, NtUserGetWindowCompositionInfo, 0, 0, slot, \
    0x150, 0x6b0, state, r8, 0x20, keep, 64, 64
  \emit 0492, NtUserGetWindowContextHelpId, 0, 0, slot, \
    0x150, 0x1098, state, rdx, 0x20, keep, 64
  \emit 0493, NtUserGetWindowDisplayAffinity, 0, 0, slot, \
    0x150, 0x6c0, state, r8, 0x20, keep, 64, 64
  \emit 0494, NtUserGetWindowFeedbackSetting, 4, 0, slot, \
    0x150, 0x6c8, state, r10, 0x30, keep, 64, 32, 32, 64, 64
  \emit 0495, NtUserGetWindowMinimizeRect, 0, 1, slot, \
    0x150, 0x6d0, state, r8, 0x20, status64, 64, 64
  \emit 0496, NtUserGetWindowProcessHandle, 0, 0, slot, \
    0x150, 0x6e0, state, r8, 0x20, keep, 64, 32
  \emit 0497, NtUserGetWindowRgnEx, 0, 0, slot, \
    0x150, 0x6e8, state, r9, 0x20, keep, 64, 64, 32
  \emit 0498, NtUserGetWindowThreadProcessId, 0, 0, slot, \
    0x228, 0x18, state, r8, 0x20, keep, 64, 64
  \emit 0499, NtUserGetWindowTrackInfoAsync, 0, 0, slot, \
    0x150, 0x10b8, state, rdx, 0x20, keep, 64
  \emit 049a, NtUserGhostWindowFromHungWindow, 0, 0, slot, \
    0x150, 0x700, state, rdx, 0x20, keep, 64
  \emit 049b, NtUserHandleDelegatedInput, 0, 0, slot, \
    0x48, 0x10, state, r8, 0x20, keep, 64, 32
  \emit 049c, NtUserHandleSystemThreadCreationFailure, 0, 0, slot, \
    0x150, 0xd38, state, rcx, 0x28, keep
  \emit 049d, NtUserHardErrorControl, 0, 1, slot, \
    0x150, 0x718, state, r9, 0x20, status32, 32, 64, 64
  \emit 049e, NtUserHideCursorNoCapture, 0, 0, slot, \
    0x150, 0xba8, state, rcx, 0x28, keep
  \emit 049f, NtUserHidePointerContactVisualization, 0, 0, slot, \
    0x150, 0x728, state, rdx, 0x20, keep, 32
  \emit 04a0, NtUserHiliteMenuItem, 0, 0, slot, \
    0x150, 0x730, state, r10, 0x30, keep, 64, 64, 32, 32
  \emit 04a1, NtUserHungWindowFromGhostWindow, 0, 0, slot, \
    0x150, 0x738, state, rdx, 0x20, keep, 64
  \emit 04a2, NtUserHwndQueryRedirectionInfo, 0, 1, slot, \
    0x150, 0x740, session, r10, 0x30, status64, 64, 32, 64, 64
  \emit 04a3, NtUserHwndSetRedirectionInfo, 0, 1, slot, \
    0x150, 0x748, state, r10, 0x30, status64, 64, 32, 64, 32
  \emit 04a4, NtUserImpersonateDdeClientWindow, 0, 0, slot, \
    0x150, 0x750, state, r8, 0x20, keep, 64, 64
  \emit 04a5, NtUserInheritWindowMonitor, 0, 0, slot, \
    0x150, 0x758, state, r8, 0x20, keep, 64, 64
  \emit 04a6, NtUserInitAnsiOem, 0, 0, slot, \
    0x150, 0xf80, state, r8, 0x20, keep, 64, 64
  \emit 04a7, NtUserInitThreadCoreMessagingIocp, 0, 0, slot, \
    0x150, 0x1078, state, rdx, 0x20, keep, 64
  \emit 04a8, NtUserInitThreadCoreMessagingIocp2, 0, 0, slot, \
    0x150, 0x1080, state, r8, 0x20, keep, 64, 64
  \emit 04a9, NtUserInitialize, 0, 1, slot, \
    0x18, 0x28, state, r8, 0x20, keep, 64, 64
  \emit 04aa, NtUserInitializeClientPfnArrays, 0, 1, slot, \
    0x150, 0x768, state, r10, 0x30, status32, 64, 64, 64, 64
  \emit 04ab, NtUserInitializeGenericHidInjection, 0, 0, slot, \
    0x198, 0xf0, state, r8, 0x20, keep, 64, 64
  \emit 04ac, NtUserInitializeInputDeviceInjection, 12, 0, slot, \
    0x198, 0xf8, state, r10, 0x40, keep, 16, 16, 64, 32, 64, 32, 64
  \emit 04ad, NtUserInitializeTouchInjection, 0, 0, slot, \
    0x150, 0x770, state, r8, 0x20, keep, 32, 32
  \emit 04ae, NtUserInitializeUserModeMenus, 0, 0, slot, \
    0x150, 0x1238, state, rcx, 0x28, keep
  \emit 04af, NtUserInjectDeviceInput, 0, 0, slot, \
    0x198, 0x108, state, r9, 0x20, keep, 64, 64, 32
  \emit 04b0, NtUserInjectGenericHidInput, 0, 0, slot, \
    0x198, 0x110, state, r9, 0x20, keep, 64, 64, 32
  \emit 04b1, NtUserInjectGesture, 4, 0, slot, \
    0x150, 0x778, state, r10, 0x30, keep, 64, 32, 64, 64, 64
  \emit 04b2, NtUserInjectKeyboardInput, 0, 0, slot, \
    0x198, 0x118, state, r8, 0x20, keep, 64, 32
  \emit 04b3, NtUserInjectMouseInput, 0, 0, slot, \
    0x198, 0x120, state, r8, 0x20, keep, 64, 32
  \emit 04b4, NtUserInjectPointerInput, 0, 0, slot, \
    0x198, 0x128, state, r9, 0x20, keep, 64, 64, 32
  \emit 04b5, NtUserInjectTouchInput, 0, 0, slot, \
    0x150, 0x780, state, r8, 0x20, keep, 32, 64
  \emit 04b6, NtUserInjectTouchpadAction, 0, 0, slot, \
    0x150, 0x8a8, state, r8, 0x20, keep, 64, 32
  \emit 04b7, NtUserInteractiveControlQueryUsage, 4, 0, slot, \
    0x150, 0x788, state, r10, 0x30, keep, 32, 16, 16, 16, 64
  \emit 04b8, NtUserInternalGetWindowIcon, 0, 0, slot, \
    0x150, 0x790, state, r8, 0x20, keep, 64, 32
  \emit 04b9, NtUserInternalToUnicode, 8, 0, slot, \
    0x1f8, 0x10, state, r10, 0x40, keep, 32, 32, 64, 32, 64, 64
  \emit 04ba, NtUserIsChildWindowDpiMessageEnabled, 0, 0, slot, \
    0x150, 0x7b0, session, rdx, 0x20, keep, 64
  \emit 04bb, NtUserIsInterceptWindow, 0, 0, slot, \
    0x150, 0x1170, state, r8, 0x20, keep, 64, 64
  \emit 04bc, NtUserIsMouseInPointerEnabled, 0, 0, slot, \
    0x198, 0xb8, state, rcx, 0x28, keep
  \emit 04bd, NtUserIsMouseInputEnabled, 0, 0, slot, \
    0x150, 0x7c0, state, rcx, 0x28, keep
  \emit 04be, NtUserIsNonClientDpiScalingEnabled, 0, 0, slot, \
    0x150, 0x7c8, session, rdx, 0x20, keep, 64
  \emit 04bf, NtUserIsResizeLayoutSynchronizationEnabled, 0, 0, slot, \
    0x120, 0x38, state, rdx, 0x20, keep, 64
  \emit 04c0, NtUserIsTopLevelWindow, 0, 0, slot, \
    0x150, 0x7d0, session, rdx, 0x20, keep, 64
  \emit 04c1, NtUserIsTouchWindow, 0, 0, slot, \
    0x150, 0x7d8, state, r8, 0x20, keep, 64, 64
  \emit 04c2, NtUserIsUtilitySession, 0, 0, slot, \
    0x150, 0x1258, state, rcx, 0x28, keep
  \emit 04c3, NtUserIsWindowBroadcastingDpiToChildren, 0, 0, slot, \
    0x150, 0x7e0, state, rdx, 0x20, keep, 64
  \emit 04c4, NtUserIsWindowDisplayChangeSuppressed, 0, 0, slot, \
    0x150, 0x11b0, state, rdx, 0x20, keep, 64
  \emit 04c5, NtUserIsWindowGDIScaledDpiMessageEnabled, 0, 0, slot, \
    0x150, 0x7e8, state, rdx, 0x20, keep, 64
  \emit 04c6, NtUserKillSystemTimer, 0, 0, slot, \
    0x150, 0x1048, state, r8, 0x20, keep, 64, 64
  \emit 04c7, NtUserLW_LoadFonts, 0, 0, slot, \
    0x150, 0xff0, state, rdx, 0x20, keep, 32
  \emit 04c8, NtUserLayoutCompleted, 0, 0, slot, \
    0x150, 0x7f8, state, rdx, 0x20, keep, 64
  \emit 04c9, NtUserLinkDpiCursor, 0, 0, slot, \
    0x150, 0x810, state, r9, 0x20, keep, 64, 64, 32
  \emit 04ca, NtUserLoadCursorsAndIcons, 0, 0, slot, \
    0x150, 0xba0, state, rcx, 0x28, keep
  \emit 04cb, NtUserLoadKeyboardLayoutEx, 16, 0, slot, \
    0x198, 0x130, state, r10, 0x50, keep, 64, 32, 32, 64, 64, 64, 32, 32
  \emit 04cc, NtUserLoadUserApiHook, 0, 0, slot, \
    0x150, 0x1020, state, rcx, 0x28, keep
  \emit 04cd, NtUserLockCursor, 0, 0, slot, \
    0x198, 0x138, state, rdx, 0x20, keep, 64
  \emit 04ce, NtUserLockSetForegroundWindow, 0, 0, slot, \
    0x150, 0x4a8, state, rdx, 0x20, keep, 32
  \emit 04cf, NtUserLockWindowStation, 0, 0, slot, \
    0x150, 0x818, state, rdx, 0x20, keep, 64
  \emit 04d0, NtUserLockWorkStation, 0, 0, slot, \
    0x150, 0x828, state, rcx, 0x28, keep
  \emit 04d1, NtUserLogicalToPerMonitorDPIPhysicalPoint, 0, 0, slot, \
    0x150, 0x830, state, r8, 0x20, keep, 64, 64
  \emit 04d2, NtUserLogicalToPhysicalDpiPointForWindow, 0, 0, slot, \
    0x150, 0x838, state, r8, 0x20, keep, 64, 64
  \emit 04d3, NtUserLogicalToPhysicalPoint, 0, 0, slot, \
    0x150, 0x840, state, r8, 0x20, keep, 64, 64
  \emit 04d4, NtUserMNDragLeave, 0, 0, slot, \
    0x150, 0x880, state, rcx, 0x28, keep
  \emit 04d5, NtUserMNDragOver, 0, 0, slot, \
    0x150, 0x888, state, r8, 0x20, keep, 64, 64
  \emit 04d6, NtUserMagControl, 0, 1, slot, \
    0x150, 0x850, state, r8, 0x20, status64, 32, 64
  \emit 04d7, NtUserMagGetContextInformation, 0, 1, slot, \
    0x150, 0x858, state, r10, 0x30, status64, 64, 32, 64, 64
  \emit 04d8, NtUserMagSetContextInformation, 0, 1, slot, \
    0x150, 0x860, state, r10, 0x30, status64, 64, 32, 64, 32
  \emit 04d9, NtUserMapDesktopObject, 0, 0, slot, \
    0x150, 0xd10, state, rdx, 0x20, keep, 64
  \emit 04da, NtUserMapPointsByVisualIdentifier, 4, 0, slot, \
    0x270, 0x100, state, r10, 0x30, keep, 64, 64, 32, 64, 64
  \emit 04db, NtUserMarkWindowForRawMouse, 0, 0, slot, \
    0x1f8, 0x8, state, rdx, 0x20, keep, 64
  \emit 04dc, NtUserMenuItemFromPoint, 0, 255, slot, \
    0x150, 0x868, state, r8, 0x20, minus32, 64, 64, 64
  \emit 04dd, NtUserMessageBeep, 0, 0, slot, \
    0x150, 0x588, state, rdx, 0x20, keep, 32
  \emit 04de, NtUserMinInitialize, 0, 0, slot, \
    0x240, 0x50, state, rdx, 0x20, keep, 64
  \emit 04df, NtUserMinMaximize, 0, 0, slot, \
    0x150, 0x878, state, r9, 0x20, keep, 64, 32, 32
  \emit 04e0, NtUserModifyWindowTouchCapability, 0, 0, slot, \
    0x150, 0x898, state, r9, 0x20, keep, 64, 32, 32
  \emit 04e1, NtUserMsgWaitForMultipleObjectsEx, 4, 255, slot, \
    0x150, 0x8b8, session, r10, 0x30, ones32, 32, 64, 32, 32, 32
  \emit 04e2, NtUserNavigateFocus, 0, 0, slot, \
    0x150, 0x8c0, state, r8, 0x20, keep, 64, 32
  \emit 04e3, NtUserNlsKbdSendIMENotification, 0, 0, slot, \
    0x150, 0x8d0, state, r8, 0x20, keep, 32, 32
  \emit 04e4, NtUserNotifyIMEStatus, 0, 0, slot, \
    0x150, 0x8c8, state, r9, 0x20, keep, 64, 32, 32
  \emit 04e5, NtUserNotifyOverlayWindow, 0, 0, slot, \
    0x150, 0x1040, state, r8, 0x20, keep, 64, 32
  \emit 04e6, NtUserOpenInputDesktop, 0, 0, slot, \
    0x270, 0x110, state, r9, 0x20, keep, 32, 32, 32
  \emit 04e7, NtUserOpenThreadDesktop, 0, 0, slot, \
    0x150, 0x900, state, r10, 0x30, keep, 32, 32, 32, 32
  \emit 04e8, NtUserPaintMonitor, 0, 0, slot, \
    0x150, 0x920, state, r9, 0x20, keep, 64, 64, 64
  \emit 04e9, NtUserPerMonitorDPIPhysicalToLogicalPoint, 0, 0, slot, \
    0x150, 0x930, state, r8, 0x20, keep, 64, 64
  \emit 04ea, NtUserPhysicalToLogicalDpiPointForWindow, 0, 0, slot, \
    0x150, 0x938, state, r8, 0x20, keep, 64, 64
  \emit 04eb, NtUserPhysicalToLogicalPoint, 0, 0, slot, \
    0x150, 0x940, state, r8, 0x20, keep, 64, 64
  \emit 04ec, NtUserPlayEventSound, 0, 0, slot, \
    0x150, 0xe38, state, rdx, 0x20, keep, 32
  \emit 04ed, NtUserPostKeyboardInputMessage, 0, 0, slot, \
    0x1b0, 0xb0, state, r9, 0x20, keep, 32, 64, 64
  \emit 04ee, NtUserPostQuitMessage, 0, 0, slot, \
    0x150, 0x580, state, rdx, 0x20, keep, 32
  \emit 04ef, NtUserPrepareForLogoff, 0, 0, slot, \
    0x150, 0x48, state, rcx, 0x28, keep
  \emit 04f0, NtUserPrintWindow, 0, 0, slot, \
    0x150, 0x960, state, r9, 0x20, keep, 64, 64, 32
  \emit 04f1, NtUserProcessInkFeedbackCommand, 0, 0, slot, \
    0x150, 0x970, state, r9, 0x20, keep, 32, 64, 32
  \emit 04f2, NtUserPromoteMouseInPointer, 0, 0, slot, \
    0x150, 0x978, state, rdx, 0x20, keep, 32
  \emit 04f3, NtUserPromotePointer, 0, 0, slot, \
    0x150, 0x980, state, r8, 0x20, keep, 32, 32
  \emit 04f4, NtUserQueryBSDRWindow, 0, 0, slot, \
    0x150, 0x988, state, rcx, 0x28, keep
  \emit 04f5, NtUserQueryDisplayConfig, 4, 1, slot, \
    0x288, 0x48, session, r10, 0x30, status32, 32, 64, 64, 64, 64
  \emit 04f6, NtUserQueryInformationThread, 0, 1, slot, \
    0x150, 0x990, state, r10, 0x30, status32, 64, 32, 64, 32
  \emit 04f7, NtUserQueryInputContext, 0, 0, slot, \
    0x150, 0x998, state, r8, 0x20, keep, 64, 32
  \emit 04f8, NtUserRaiseLowerShellWindow, 0, 0, slot, \
    0x150, 0xcd8, state, r8, 0x20, keep, 64, 32
  \emit 04f9, NtUserRealChildWindowFromPoint, 0, 0, slot, \
    0x150, 0x9a8, state, rdx, 0x20, keep, 64, 64
  \emit 04fa, NtUserRealWaitMessageEx, 0, 0, slot, \
    0x150, 0x9b8, state, r8, 0x20, keep, 32, 32
  \emit 04fb, NtUserRealizePalette, 0, 0, slot, \
    0x150, 0xaf0, state, rdx, 0x20, keep, 64
  \emit 04fc, NtUserReassociateQueueEventCompletionPacket, 0, 0, slot, \
    0x150, 0x600, state, rcx, 0x28, keep
  \emit 04fd, NtUserRedrawFrame, 0, 0, slot, \
    0x150, 0x10e8, state, rdx, 0x20, keep, 64
  \emit 04fe, NtUserRedrawFrameAndHook, 0, 0, slot, \
    0x150, 0x10e0, state, rdx, 0x20, keep, 64
  \emit 04ff, NtUserRedrawTitle, 0, 0, slot, \
    0x150, 0xfc8, state, r8, 0x20, keep, 64, 32
  \emit 0500, NtUserRegisterBSDRWindow, 0, 0, slot, \
    0x150, 0x9c8, state, r8, 0x20, keep, 64, 32
  \emit 0501, NtUserRegisterCloakedNotification, 0, 0, slot, \
    0x150, 0x11a0, state, r8, 0x20, keep, 64, 32
  \emit 0502, NtUserRegisterCoreMessagingEndPoint, 0, 0, slot, \
    0x150, 0x11e8, state, r8, 0x20, keep, 32, 64
  \emit 0503, NtUserRegisterDManipHook, 0, 0, slot, \
    0x150, 0x9d8, state, rcx, 0x28, keep
  \emit 0504, NtUserRegisterEdgy, 0, 0, slot, \
    0x150, 0x9e0, state, r9, 0x20, keep, 32, 64, 32
  \emit 0505, NtUserRegisterErrorReportingDialog, 0, 0, slot, \
    0x150, 0x9e8, state, r8, 0x20, keep, 64, 32
  \emit 0506, NtUserRegisterForCustomDockTargets, 0, 0, slot, \
    0x150, 0x1138, state, rdx, 0x20, keep, 64
  \emit 0507, NtUserRegisterForTooltipDismissNotification, 0, 0, slot, \
    0x150, 0x1130, state, r8, 0x20, keep, 64, 32
  \emit 0508, NtUserRegisterGhostWindow, 0, 0, slot, \
    0x150, 0x708, state, r8, 0x20, keep, 64, 64
  \emit 0509, NtUserRegisterHotKey, 0, 0, slot, \
    0x150, 0x9f0, state, r10, 0x30, keep, 64, 32, 32, 32
  \emit 050a, NtUserRegisterLPK, 0, 0, slot, \
    0x150, 0x958, state, rdx, 0x20, keep, 32
  \emit 050b, NtUserRegisterLogonProcess, 0, 0, slot, \
    0x270, 0x148, state, r8, 0x20, keep, 32, 64
  \emit 050c, NtUserRegisterManipulationThread, 0, 0, slot, \
    0x1b0, 0xa0, state, rdx, 0x20, keep, 64
  \emit 050d, NtUserRegisterPointerDeviceNotifications, 0, 0, slot, \
    0x150, 0x9f8, state, r8, 0x20, keep, 64, 32
  \emit 050e, NtUserRegisterPointerInputTarget, 0, 0, slot, \
    0x78, 0x30, state, r10, 0x30, keep, 64, 64, 32, 32
  \emit 050f, NtUserRegisterRawInputDevices, 0, 0, slot, \
    0x150, 0xa00, state, r9, 0x20, keep, 64, 32, 32
  \emit 0510, NtUserRegisterServicesProcess, 0, 0, slot, \
    0x150, 0xa08, state, rdx, 0x20, keep, 32
  \emit 0511, NtUserRegisterSessionPort, 0, 0, slot, \
    0x270, 0x98, state, rdx, 0x20, keep, 64
  \emit 0512, NtUserRegisterShellHookWindow, 0, 0, slot, \
    0x150, 0x1090, state, rdx, 0x20, keep, 64
  \emit 0513, NtUserRegisterSiblingFrostWindow, 0, 0, slot, \
    0x150, 0x370, state, r8, 0x20, keep, 64, 64
  \emit 0514, NtUserRegisterSystemThread, 0, 0, slot, \
    0x150, 0x8d8, state, rdx, 0x20, keep, 32
  \emit 0515, NtUserRegisterTasklist, 0, 0, slot, \
    0x150, 0xa10, state, rdx, 0x20, keep, 64
  \emit 0516, NtUserRegisterTouchHitTestingWindow, 0, 0, slot, \
    0x150, 0xa18, state, r8, 0x20, keep, 64, 32
  \emit 0517, NtUserRegisterTouchPadCapable, 0, 0, slot, \
    0x270, 0x60, state, rdx, 0x20, keep, 32
  \emit 0518, NtUserRegisterTouchpadCapableWindow, 0, 0, slot, \
    0x150, 0x8a0, state, r8, 0x20, keep, 64, 32
  \emit 0519, NtUserRegisterUserApiHook, 0, 0, slot, \
    0x150, 0xa20, state, r10, 0x30, keep, 64, 64, 64, 64
  \emit 051a, NtUserRegisterWindowArrangementCallout, 0, 0, slot, \
    0x150, 0x1008, state, r8, 0x20, keep, 64, 32
  \emit 051b, NtUserReleaseCapture, 0, 0, slot, \
    0x150, 0xb98, state, rcx, 0x28, keep
  \emit 051c, NtUserReleaseDC, 0, 0, slot, \
    0x168, 0x38, session, rdx, 0x20, keep, 64
  \emit 051d, NtUserReleaseDwmHitTestWaiters, 0, 0, slot, \
    0x168, 0x40, state, rcx, 0x28, keep
  \emit 051e, NtUserRemoteConnect, 0, 1, slot, \
    0x150, 0xa30, state, r9, 0x20, status32, 64, 32, 64
  \emit 051f, NtUserRemoteConnectState, 0, 0, slot, \
    0x150, 0x290, state, rcx, 0x28, keep
  \emit 0520, NtUserRemoteConsoleShadowStop, 0, 1, slot, \
    0x150, 0xa68, state, rcx, 0x28, status32
  \emit 0521, NtUserRemoteDisconnect, 0, 1, slot, \
    0x150, 0xa58, state, rcx, 0x28, status32
  \emit 0522, NtUserRemoteNotify, 0, 0, slot, \
    0x150, 0xa38, state, rdx, 0x20, keep, 64
  \emit 0523, NtUserRemotePassthruDisable, 0, 1, slot, \
    0x150, 0xa70, state, rcx, 0x28, status32
  \emit 0524, NtUserRemotePassthruEnable, 0, 1, slot, \
    0x150, 0xa78, state, rcx, 0x28, status32
  \emit 0525, NtUserRemoteReconnect, 0, 0, slot, \
    0x150, 0xa48, state, rdx, 0x20, keep, 64
  \emit 0526, NtUserRemoteRedrawRectangle, 0, 1, slot, \
    0x150, 0xa90, state, r10, 0x30, status32, 32, 32, 32, 32
  \emit 0527, NtUserRemoteRedrawScreen, 0, 1, slot, \
    0x150, 0xa98, state, rcx, 0x28, status32
  \emit 0528, NtUserRemoteShadowCleanup, 0, 1, slot, \
    0x150, 0xa60, state, r8, 0x20, status32, 64, 32
  \emit 0529, NtUserRemoteShadowSetup, 0, 1, slot, \
    0x150, 0xa80, state, rcx, 0x28, status32
  \emit 052a, NtUserRemoteShadowStart, 0, 1, slot, \
    0x150, 0xa50, state, r8, 0x20, status32, 64, 32
  \emit 052b, NtUserRemoteShadowStop, 0, 1, slot, \
    0x150, 0xa88, state, rcx, 0x28, status32
  \emit 052c, NtUserRemoteStopScreenUpdates, 0, 1, slot, \
    0x150, 0xaa0, state, rcx, 0x28, status32
  \emit 052d, NtUserRemoteThinwireStats, 0, 0, slot, \
    0x150, 0xa40, state, rdx, 0x20, keep, 64
  \emit 052e, NtUserRemoveClipboardFormatListener, 0, 0, slot, \
    0x150, 0xaa8, state, rdx, 0x20, keep, 64
  \emit 052f, NtUserRemoveInjectionDevice, 0, 0, slot, \
    0x198, 0x140, state, rdx, 0x20, keep, 64
  \emit 0530, NtUserRemoveQueueCompletion, 0, 0, slot, \
    0x150, 0x5f8, state, rcx, 0x28, keep
  \emit 0531, NtUserRemoveVisualIdentifier, 0, 0, slot, \
    0x270, 0xf8, state, rdx, 0x20, keep, 64
  \emit 0532, NtUserReplyMessage, 0, 0, slot, \
    0x150, 0x578, state, rdx, 0x20, keep, 64
  \emit 0533, NtUserReportInertia, 8, 0, slot, \
    0x270, 0xe8, state, r10, 0x40, keep, 64, 32, 64, 64, 64, 64
  \emit 0534, NtUserRequestLowLatencyProfile, 0, 0, slot, \
    0x150, 0x1228, state, r8, 0x20, keep, 64, 32
  \emit 0535, NtUserResetDblClk, 0, 0, slot, \
    0x150, 0x50, state, rcx, 0x28, keep
  \emit 0536, NtUserResolveDesktopForWOW, 0, 1, slot, \
    0x150, 0xac0, state, rdx, 0x20, status32, 64
  \emit 0537, NtUserRestoreWindowDpiChanges, 0, 0, slot, \
    0x150, 0xac8, state, rdx, 0x20, keep, 64
  \emit 0538, NtUserScaleSystemMetricForDPIWithoutCache, 0, 0, slot, \
    0x150, 0x498, state, r8, 0x20, keep, 32, 32
  \emit 0539, NtUserScheduleDispatchNotification, 0, 0, slot, \
    0x150, 0x1070, session, rdx, 0x20, keep, 64
  \emit 053a, NtUserSendEventMessage, 0, 0, slot, \
    0x150, 0xaf8, state, r10, 0x30, keep, 64, 32, 64, 64
  \emit 053b, NtUserSendInteractiveControlHapticsReport, 0, 0, slot, \
    0x150, 0xb10, state, r9, 0x20, keep, 32, 32, 64
  \emit 053c, NtUserSetActivationFilter, 0, 0, slot, \
    0x150, 0xb18, state, r8, 0x20, keep, 64, 32
  \emit 053d, NtUserSetActiveProcessForMonitor, 0, 0, slot, \
    0x150, 0xb20, state, r8, 0x20, keep, 32, 64
  \emit 053e, NtUserSetAdditionalForegroundBoostProcesses, 0, 0, slot, \
    0x168, 0x80, state, r9, 0x20, keep, 64, 32, 64
  \emit 053f, NtUserSetAdditionalPowerThrottlingProcess, 0, 0, slot, \
    0x150, 0x11d0, state, r9, 0x20, keep, 64, 32, 64
  \emit 0540, NtUserSetAppImeLevel, 0, 0, slot, \
    0x150, 0xb30, state, r8, 0x20, keep, 64, 32
  \emit 0541, NtUserSetAutoRotation, 0, 0, slot, \
    0x150, 0xb38, state, rdx, 0x20, keep, 32
  \emit 0542, NtUserSetBridgeWindowChild, 0, 0, slot, \
    0x150, 0xb40, state, r8, 0x20, keep, 64, 64
  \emit 0543, NtUserSetBrokeredForeground, 0, 0, slot, \
    0x150, 0xb48, state, rdx, 0x20, keep, 64
  \emit 0544, NtUserSetCalibrationData, 0, 0, slot, \
    0x150, 0xb50, state, r10, 0x30, keep, 64, 32, 64, 32
  \emit 0545, NtUserSetCancelRotationDelayHintWindow, 0, 0, slot, \
    0x150, 0x10c0, state, rdx, 0x20, keep, 64
  \emit 0546, NtUserSetCaretBlinkTime, 0, 0, slot, \
    0x150, 0x3a8, state, rdx, 0x20, keep, 32
  \emit 0547, NtUserSetCaretPos, 0, 0, slot, \
    0x150, 0x3b8, state, r8, 0x20, keep, 32, 32
  \emit 0548, NtUserSetChildWindowNoActivate, 0, 0, slot, \
    0x150, 0xb60, state, rdx, 0x20, keep, 64
  \emit 0549, NtUserSetClassWord, 0, 0, slot, \
    0x150, 0xb70, state, r9, 0x20, keep, 64, 32, 16
  \emit 054a, NtUserSetCoreWindow, 0, 0, slot, \
    0x150, 0xb88, state, r8, 0x20, keep, 64, 32
  \emit 054b, NtUserSetCoreWindowPartner, 0, 0, slot, \
    0x150, 0xb90, state, r9, 0x20, keep, 64, 32, 64
  \emit 054c, NtUserSetCoveredWindowStates, 0, 0, slot, \
    0x150, 0x11c8, state, r9, 0x20, keep, 64, 32, 32
  \emit 054d, NtUserSetCursorIconDataEx, 4, 0, slot, \
    0x150, 0xbc0, session, r10, 0x30, keep, 64, 64, 64, 64, 32
  \emit 054e, NtUserSetCursorPos, 0, 0, slot, \
    0x78, 0x38, state, r8, 0x20, keep, 32, 32
  \emit 054f, NtUserSetDesktopColorTransform, 0, 1, slot, \
    0x150, 0xbc8, state, rdx, 0x20, status64, 64
  \emit 0550, NtUserSetDesktopVisualInputSink, 0, 0, slot, \
    0x198, 0x168, state, r8, 0x20, keep, 64, 64
  \emit 0551, NtUserSetDialogControlDpiChangeBehavior, 0, 0, slot, \
    0x150, 0xbe0, state, r9, 0x20, keep, 64, 32, 32
  \emit 0552, NtUserSetDialogPointer, 0, 0, slot, \
    0x150, 0x1038, state, r8, 0x20, keep, 64, 64
  \emit 0553, NtUserSetDialogSystemMenu, 0, 0, slot, \
    0x150, 0x10f8, state, rdx, 0x20, keep, 64
  \emit 0554, NtUserSetDisplayAutoRotationPreferences, 0, 0, slot, \
    0x150, 0xbe8, state, rdx, 0x20, keep, 32
  \emit 0555, NtUserSetDisplayConfig, 4, 1, slot, \
    0x288, 0x50, state, r10, 0x30, status32, 32, 64, 32, 64, 64
  \emit 0556, NtUserSetDisplayMapping, 0, 0, slot, \
    0x150, 0xbf0, state, r8, 0x20, keep, 64, 64
  \emit 0557, NtUserSetDoubleClickTime, 0, 0, slot, \
    0x150, 0x1010, state, rdx, 0x20, keep, 32
  \emit 0558, NtUserSetDpiForWindow, 0, 0, slot, \
    0x150, 0x360, state, r8, 0x20, keep, 64, 32
  \emit 0559, NtUserSetFeatureReportResponse, 0, 0, slot, \
    0x198, 0x148, state, r9, 0x20, keep, 64, 64, 32
  \emit 055a, NtUserSetForegroundRedirectionForActivationObject, 0, 255, slot, \
    0x168, 0x18, state, r8, 0x20, minus64, 64, 64
  \emit 055b, NtUserSetForegroundWindow, 0, 0, slot, \
    0x150, 0x10d8, state, rdx, 0x20, keep, 64
  \emit 055c, NtUserSetForegroundWindowForApplication, 0, 0, slot, \
    0x150, 0xc10, state, rdx, 0x20, keep, 64
  \emit 055d, NtUserSetFullscreenMagnifierOffsetsDWMUpdated, 0, 1, slot, \
    0x150, 0xbd8, state, rdx, 0x40, status64, 32, xmm, xmm
  \emit 055e, NtUserSetGUISystemInformation, 0, 0, slot, \
    0x150, 0x1230, state, r9, 0x20, keep, 32, 64, 32
  \emit 055f, NtUserSetGestureConfig, 4, 0, slot, \
    0x150, 0xc18, state, r10, 0x30, keep, 64, 32, 32, 64, 32
  \emit 0560, NtUserSetImeHotKey, 4, 0, slot, \
    0x150, 0xc20, state, r10, 0x30, keep, 32, 32, 32, 64, 32
  \emit 0561, NtUserSetImeInfoEx, 0, 0, slot, \
    0x150, 0xc28, state, rdx, 0x20, keep, 64
  \emit 0562, NtUserSetImeOwnerWindow, 0, 0, slot, \
    0x150, 0xc30, state, r8, 0x20, keep, 64, 64
  \emit 0563, NtUserSetInputServiceState, 0, 0, slot, \
    0x270, 0x130, state, r8, 0x20, keep, 32, 32
  \emit 0564, NtUserSetInteractiveControlFocus, 0, 0, slot, \
    0x150, 0xc40, state, r9, 0x20, keep, 32, 32, 64
  \emit 0565, NtUserSetInteractiveCtrlRotationAngle, 4, 0, slot, \
    0x150, 0xc48, state, r10, 0x30, keep, 32, 32, 32, 32, 32
  \emit 0566, NtUserSetInternalWindowPos, 0, 0, slot, \
    0x150, 0xc50, state, r10, 0x30, keep, 64, 32, 64, 64
  \emit 0567, NtUserSetJobUILimits, 0, 0, slot, \
    0x150, 0x1208, state, r8, 0x20, keep, 64, 32
  \emit 0568, NtUserSetLayeredWindowAttributes, 0, 0, slot, \
    0x150, 0xc58, session, r10, 0x30, keep, 64, 32, 8, 32
  \emit 0569, NtUserSetMagnificationDesktopMagnifierOffsetsDWMUpdated, 0, 0, \
    slot, \
    0x150, 0xbd0, state, rdx, 0x20, keep, 32
  \emit 056a, NtUserSetManipulationInputTarget, 8, 0, slot, \
    0x198, 0x158, state, r10, 0x40, keep, 32, 64, 32, 64, 64, 32
  \emit 056b, NtUserSetMaxTouchpadSensitivity, 0, 0, slot, \
    0x150, 0x11d8, state, rdx, 0x20, keep, 32
  \emit 056c, NtUserSetMenu, 0, 0, slot, \
    0x150, 0xc60, state, r9, 0x20, keep, 64, 64, 32
  \emit 056d, NtUserSetMenuContextHelpId, 0, 0, slot, \
    0x150, 0xc68, state, r8, 0x20, keep, 64, 32
  \emit 056e, NtUserSetMenuFlagRtoL, 0, 0, slot, \
    0x150, 0xc78, state, rdx, 0x20, keep, 64
  \emit 056f, NtUserSetMessageExtraInfo, 0, 0, slot, \
    0x150, 0xf78, state, rdx, 0x20, keep, 64
  \emit 0570, NtUserSetMirrorRendering, 0, 0, slot, \
    0x150, 0xc80, state, r8, 0x20, keep, 64, 32
  \emit 0571, NtUserSetModernAppWindow, 0, 0, slot, \
    0x150, 0xfd8, state, r8, 0x20, keep, 64, 64
  \emit 0572, NtUserSetMonitorWorkArea, 0, 0, slot, \
    0x240, 0x58, state, r8, 0x20, keep, 64, 64
  \emit 0573, NtUserSetMsgBox, 0, 0, slot, \
    0x150, 0x1088, state, rdx, 0x20, keep, 64
  \emit 0574, NtUserSetObjectInformation, 0, 0, slot, \
    0x150, 0xc88, state, r10, 0x30, keep, 64, 32, 64, 32
  \emit 0575, NtUserSetProcessDefaultLayout, 0, 0, slot, \
    0x150, 0x520, state, rdx, 0x20, keep, 32
  \emit 0576, NtUserSetProcessDpiAwarenessContext, 0, 0, slot, \
    0x270, 0xa0, state, r8, 0x20, keep, 32, 32
  \emit 0577, NtUserSetProcessInteractionFlags, 0, 0, slot, \
    0x150, 0xc98, state, r9, 0x20, keep, 8, 8, 8
  \emit 0578, NtUserSetProcessLaunchForegroundPolicy, 0, 0, slot, \
    0x168, 0x70, state, r8, 0x20, keep, 32, 32
  \emit 0579, NtUserSetProcessMousewheelRoutingMode, 0, 0, slot, \
    0x270, 0x70, state, rdx, 0x20, keep, 32
  \emit 057a, NtUserSetProcessRestrictionExemption, 0, 0, slot, \
    0x150, 0xca0, state, rdx, 0x20, keep, 32
  \emit 057b, NtUserSetProcessUIAccessZorder, 0, 0, slot, \
    0x150, 0xca8, state, rcx, 0x28, keep
  \emit 057c, NtUserSetProcessWin32Capabilities, 0, 0, slot, \
    0x150, 0x11e0, state, r8, 0x20, keep, 64, 32
  \emit 057d, NtUserSetProgmanWindow, 0, 0, slot, \
    0x150, 0x1068, state, rdx, 0x20, keep, 64
  \emit 057e, NtUserSetProp2, 0, 0, slot, \
    0x150, 0xcb8, state, r9, 0x20, keep, 64, 64, 64
  \emit 057f, NtUserSetSharedWindowData, 0, 0, slot, \
    0x240, 0x60, state, r9, 0x20, keep, 64, 64, 32
  \emit 0580, NtUserSetShellChangeNotifyHWND, 0, 0, slot, \
    0x150, 0xce8, state, rdx, 0x20, keep, 64
  \emit 0581, NtUserSetShellSpecialWindow, 0, 0, slot, \
    0x150, 0xbf8, state, r8, 0x20, keep, 64, 32
  \emit 0582, NtUserSetShellWindowEx, 0, 0, slot, \
    0x150, 0xcd0, state, r8, 0x20, keep, 64, 64
  \emit 0583, NtUserSetSysColors, 0, 0, slot, \
    0x270, 0xa8, state, r10, 0x30, keep, 32, 64, 64, 32
  \emit 0584, NtUserSetSysMenu, 0, 0, slot, \
    0x150, 0x10f0, state, rdx, 0x20, keep, 64
  \emit 0585, NtUserSetSystemContentRects, 0, 0, slot, \
    0x270, 0x138, state, r8, 0x20, keep, 32, 64
  \emit 0586, NtUserSetSystemCursor, 0, 0, slot, \
    0x150, 0xcf0, state, r8, 0x20, keep, 64, 32
  \emit 0587, NtUserSetSystemTimer, 0, 0, slot, \
    0x150, 0xd00, state, r9, 0x20, keep, 64, 64, 32
  \emit 0588, NtUserSetTSFEventState, 0, 0, slot, \
    0x150, 0xf88, state, rdx, 0x20, keep, 32
  \emit 0589, NtUserSetTargetForResourceBrokering, 0, 0, slot, \
    0x150, 0xd08, state, r8, 0x20, keep, 32, 32
  \emit 058a, NtUserSetTaskmanWindow, 0, 0, slot, \
    0x150, 0x1060, state, rdx, 0x20, keep, 64
  \emit 058b, NtUserSetThreadInputBlocked, 0, 0, slot, \
    0x150, 0xd20, state, r8, 0x20, keep, 32, 32
  \emit 058c, NtUserSetThreadLayoutHandles, 0, 0, slot, \
    0x150, 0xd28, state, r8, 0x20, keep, 64, 64
  \emit 058d, NtUserSetThreadQueueMergeSetting, 0, 0, slot, \
    0x150, 0x5e8, state, r8, 0x20, keep, 32, 32
  \emit 058e, NtUserSetUserObjectCapability, 0, 0, slot, \
    0x150, 0x1150, state, r10, 0x30, keep, 64, 32, 64, 32
  \emit 058f, NtUserSetVisible, 0, 0, slot, \
    0x150, 0x1030, state, r8, 0x20, keep, 64, 32
  \emit 0590, NtUserSetWaitForQueueAttach, 0, 0, slot, \
    0x150, 0x808, state, rdx, 0x20, keep, 32
  \emit 0591, NtUserSetWatermarkStrings, 0, 0, slot, \
    0x150, 0xfe0, state, rdx, 0x20, keep, 64
  \emit 0592, NtUserSetWindowBand, 0, 0, slot, \
    0x150, 0xd48, state, r9, 0x20, keep, 64, 64, 32
  \emit 0593, NtUserSetWindowCompositionAttribute, 0, 0, slot, \
    0x150, 0xd50, session, r8, 0x20, keep, 64, 64
  \emit 0594, NtUserSetWindowCompositionTransition, 12, 0, slot, \
    0x150, 0xd58, state, r10, 0x40, keep, 64, 32, 64, 64, 64, 64, 64
  \emit 0595, NtUserSetWindowContextHelpId, 0, 0, slot, \
    0x150, 0x1028, state, r8, 0x20, keep, 64, 32
  \emit 0596, NtUserSetWindowDisplayAffinity, 0, 0, slot, \
    0x150, 0xd60, state, r8, 0x20, keep, 64, 32
  \emit 0597, NtUserSetWindowFeedbackSetting, 4, 0, slot, \
    0x150, 0xd68, state, r10, 0x30, keep, 64, 32, 32, 32, 64
  \emit 0598, NtUserSetWindowMessageCapability, 0, 0, slot, \
    0x150, 0x1158, state, r10, 0x30, keep, 64, 32, 64, 32
  \emit 0599, NtUserSetWindowRgnEx, 0, 0, slot, \
    0x150, 0xd98, state, r9, 0x20, keep, 64, 64, 32
  \emit 059a, NtUserSetWindowShowState, 0, 0, slot, \
    0x150, 0xdb8, state, r10, 0x30, keep, 64, 32, 32, 64
  \emit 059b, NtUserSetWindowState, 0, 0, slot, \
    0x150, 0x1018, state, r8, 0x20, keep, 64, 32
  \emit 059c, NtUserSetWindowStationUser, 0, 0, slot, \
    0x150, 0xdc0, state, r10, 0x30, keep, 64, 64, 64, 32
  \emit 059d, NtUserShellForegroundBoostProcess, 0, 0, slot, \
    0x150, 0x1160, state, r8, 0x20, keep, 64, 32
  \emit 059e, NtUserShellHandwritingDelegateInput, 0, 0, slot, \
    0x150, 0x1178, state, r9, 0x20, keep, 32, 64, 64
  \emit 059f, NtUserShellHandwritingHandleDelegatedInput, 0, 0, slot, \
    0x150, 0x1180, state, r8, 0x20, keep, 64, 32
  \emit 05a0, NtUserShellHandwritingUndelegateInput, 0, 0, slot, \
    0x150, 0x1188, state, r8, 0x20, keep, 32, 32
  \emit 05a1, NtUserShellMigrateWindow, 0, 0, slot, \
    0x150, 0x1128, state, r9, 0x20, keep, 64, 64, 32
  \emit 05a2, NtUserShellRegisterHotKey, 4, 0, slot, \
    0x150, 0x1148, state, r10, 0x30, keep, 64, 32, 32, 32, 64
  \emit 05a3, NtUserShellSetWindowPos, 8, 0, slot, \
    0x150, 0x1120, state, r10, 0x40, keep, 64, 64, 64, 32, 32, 32
  \emit 05a4, NtUserShowCursor, 0, 0, slot, \
    0x150, 0xde0, state, rdx, 0x20, keep, 32
  \emit 05a5, NtUserShowOwnedPopups, 0, 0, slot, \
    0x150, 0xfc0, state, r8, 0x20, keep, 64, 32
  \emit 05a6, NtUserShowStartGlass, 0, 0, slot, \
    0x150, 0xfd0, state, rdx, 0x20, keep, 32
  \emit 05a7, NtUserShowSystemCursor, 0, 0, slot, \
    0x150, 0xdf0, state, rdx, 0x20, keep, 32
  \emit 05a8, NtUserShutdownBlockReasonCreate, 0, 0, slot, \
    0x150, 0xe08, state, r9, 0x20, keep, 64, 64, 32
  \emit 05a9, NtUserShutdownBlockReasonQuery, 0, 0, slot, \
    0x150, 0xe10, state, r9, 0x20, keep, 64, 64, 64
  \emit 05aa, NtUserShutdownReasonDestroy, 0, 0, slot, \
    0x150, 0xe18, state, rdx, 0x20, keep, 64
  \emit 05ab, NtUserSignalRedirectionStartComplete, 0, 0, slot, \
    0x150, 0xe20, state, rcx, 0x28, keep
  \emit 05ac, NtUserSlicerControl, 0, 1, slot, \
    0x150, 0xe28, state, r10, 0x30, status64, 64, 32, 64, 32
  \emit 05ad, NtUserSoundSentry, 0, 0, slot, \
    0x150, 0xe30, state, rcx, 0x28, keep
  \emit 05ae, NtUserStopAndEndInertia, 0, 0, slot, \
    0x1b0, 0xa8, state, r8, 0x20, keep, 64, 32
  \emit 05af, NtUserSuppressWindowDisplayChange, 0, 0, slot, \
    0x150, 0x11a8, state, r8, 0x20, keep, 64, 32
  \emit 05b0, NtUserSwapMouseButton, 0, 0, slot, \
    0x150, 0xe70, state, rdx, 0x20, keep, 32
  \emit 05b1, NtUserSwitchDesktop, 0, 0, slot, \
    0x150, 0xe40, state, r9, 0x20, keep, 64, 32, 32
  \emit 05b2, NtUserSwitchToThisWindow, 0, 0, slot, \
    0x150, 0xfb0, state, r8, 0x20, keep, 64, 32
  \emit 05b3, NtUserSystemParametersInfoForDpi, 4, 0, slot, \
    0x150, 0xe48, state, r10, 0x30, keep, 32, 32, 64, 32, 32
  \emit 05b4, NtUserTestForInteractiveUser, 0, 1, slot, \
    0x150, 0xe50, state, rdx, 0x20, status32, 64
  \emit 05b5, NtUserThreadMessageQueueAttached, 0, 0, slot, \
    0x150, 0x800, session, rdx, 0x20, keep, 32
  \emit 05b6, NtUserTraceLoggingSendMixedModeTelemetry, 0, 0, slot, \
    0x150, 0xf98, state, rcx, 0x28, keep
  \emit 05b7, NtUserTrackPopupMenuEx, 8, 0, slot, \
    0x150, 0xe78, state, r10, 0x40, keep, 64, 32, 32, 32, 64, 64
  \emit 05b8, NtUserTransformPoint, 0, 0, slot, \
    0x150, 0xe80, state, r10, 0x30, keep, 64, 32, 32, 64
  \emit 05b9, NtUserTransformRect, 0, 0, slot, \
    0x150, 0xe88, session, r10, 0x30, keep, 64, 32, 32, 64
  \emit 05ba, NtUserUndelegateInput, 0, 0, slot, \
    0x48, 0x18, state, r8, 0x20, keep, 64, 32
  \emit 05bb, NtUserUnhookWindowsHook, 0, 0, slot, \
    0x150, 0xda0, state, r8, 0x20, keep, 32, 64
  \emit 05bc, NtUserUnloadKeyboardLayout, 0, 0, slot, \
    0x198, 0x160, state, rdx, 0x20, keep, 64
  \emit 05bd, NtUserUnlockWindowStation, 0, 0, slot, \
    0x150, 0xed0, state, rdx, 0x20, keep, 64
  \emit 05be, NtUserUnregisterHotKey, 0, 0, slot, \
    0x150, 0xee0, state, r8, 0x20, keep, 64, 32
  \emit 05bf, NtUserUnregisterSessionPort, 0, 0, slot, \
    0x270, 0xc0, state, rcx, 0x28, keep
  \emit 05c0, NtUserUnregisterUserApiHook, 0, 0, slot, \
    0x150, 0xee8, state, rcx, 0x28, keep
  \emit 05c1, NtUserUpdateClientRect, 0, 0, slot, \
    0x150, 0x10d0, state, rdx, 0x20, keep, 64
  \emit 05c2, NtUserUpdateDefaultDesktopThumbnail, 4, 0, slot, \
    0x150, 0xef0, state, r10, 0x30, keep, 64, 64, 64, 8, 32
  \emit 05c3, NtUserUpdateInputContext, 0, 0, slot, \
    0x150, 0xef8, state, r9, 0x20, keep, 64, 32, 64
  \emit 05c4, NtUserUpdateInstance, 0, 1, slot, \
    0x150, 0xf00, state, r9, 0x20, status32, 64, 64, 32
  \emit 05c5, NtUserUpdateLayeredWindow, 24, 0, slot, \
    0x150, 0xf08, state, r10, 0x60, zero, 64, 64, 64, 64, 64, 64, 32, 64, 32, \
    64
  \emit 05c6, NtUserUpdatePerUserImmEnabling, 0, 0, slot, \
    0x150, 0xfb8, state, rcx, 0x28, keep
  \emit 05c7, NtUserUpdatePerUserSystemParameters, 0, 0, slot, \
    0x78, 0x48, state, rdx, 0x20, keep, 32
  \emit 05c8, NtUserUpdateWindow, 0, 0, slot, \
    0x150, 0x10c8, state, rdx, 0x20, keep, 64
  \emit 05c9, NtUserUpdateWindowInputSinkHints, 0, 0, slot, \
    0x150, 0xf10, state, r8, 0x20, keep, 64, 32
  \emit 05ca, NtUserUpdateWindowTrackingInfo, 0, 0, slot, \
    0x150, 0xf18, state, r9, 0x20, keep, 64, 64, 64
  \emit 05cb, NtUserUpdateWindows, 0, 0, slot, \
    0x150, 0xfa0, state, r8, 0x20, keep, 64, 64
  \emit 05cc, NtUserUserHandleGrantAccess, 0, 0, slot, \
    0x150, 0xf20, state, r9, 0x20, keep, 64, 64, 32
  \emit 05cd, NtUserUserPowerCalloutWorker, 0, 0, slot, \
    0x150, 0x760, state, rcx, 0x28, keep
  \emit 05ce, NtUserValidateHandleSecure, 0, 0, slot, \
    0x150, 0xf28, session, rdx, 0x20, keep, 64
  \emit 05cf, NtUserValidateRgn, 0, 0, slot, \
    0x150, 0xf90, state, r8, 0x20, keep, 64, 64
  \emit 05d0, NtUserWaitAvailableMessageEx, 0, 0, slot, \
    0x150, 0xf40, state, r8, 0x20, keep, 32, 32
  \emit 05d1, NtUserWaitForInputIdle, 0, 255, slot, \
    0x150, 0xf48, state, r9, 0x20, minus32, 64, 32, 32
  \emit 05d2, NtUserWaitForRedirectionStartComplete, 0, 0, slot, \
    0x150, 0xf50, state, rcx, 0x28, keep
  \emit 05d3, NtUserWakeRITForShutdown, 0, 1, slot, \
    0x150, 0x640, state, rcx, 0x28, status32
  \emit 05d4, NtUserWindowFromDC, 0, 0, slot, \
    0x150, 0xf60, session, rdx, 0x20, keep, 64
  \emit 05d5, NtUserWindowFromPhysicalPoint, 0, 0, slot, \
    0x150, 0xf68, state, rcx, 0x20, keep, 64
  \emit 05d6, NtUserZapActiveAndFocus, 0, 0, slot, \
    0x150, 0xc08, state, rcx, 0x28, keep
  \emit 05d7, NtValidateCompositionSurfaceHandle, 0, 1, iat
  \emit 05d8, NtVisualCaptureBits, 20, 1, slot, \
    0x90, 0x120, state, r10, 0x50, status32, 32, 32, 32, 32, 32, 32, 32, 64, \
    64
  \emit 05d9, NtUserSetClassLongPtr, 0, 0, slot, \
    0x2a0, 0x0, state, r10, 0x30, keep, 64, 32, 64, 32
  \emit 05da, NtUserSetWindowLongPtr, 0, 0, slot, \
    0x2a0, 0x8, session, r10, 0x30, keep, 64, 32, 64, 32
.endm

.macro w32_helpers
  w32_slot IsWin32KSyscallFiltered, 0x18, 0x20, session, rdx, 0x20, keep, 32
  w32_slot NtUserWin32kSysCallFilterStub, 0x18, 0x18, state, r8, 0x20, keep, \
    64, 32
  w32_kernel KfGetJobIdentity, 2, 0x28, 0
  w32_kernel KfGetJobProvidingUILimit, 3, 0x28, 0
  w32_kernel KfGetProcessAntiTamperIdentity, 6, 0x28, 0
  w32_kernel KfGetProcessAntiTamperUIPolicy, 7, 0x28, 0
  w32_kernel KfGetProcessEffectiveUILimits, 1, 0x28, 0
  w32_kernel KfIsProcessDeepFrozen, 0, 0x28, 1
  w32_kernel KfReportLearningModeViolation, 5, 0x38, 0
  w32_kernel KfSetJobUILimits, 4, 0x28, 0
.endm
