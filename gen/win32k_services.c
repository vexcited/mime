#if defined(__x86_64__)
#define REGISTER_ARGS 4
#else
#define REGISTER_ARGS 8
#endif
#define STACK_ARGS(n) ((n) > REGISTER_ARGS ? (n) - REGISTER_ARGS : 0)
#include "mime_svc_win32k.h"

typedef struct { void *Routine; unsigned char StackArgs, Implemented; unsigned short Reserved; } SERVICE;
void NtGdiAbortPath(void);
void NtGdiAddFontMemResourceEx(void);
void NtGdiAddFontResourceW(void);
void NtGdiAlphaBlend(void);
void NtGdiBeginPath(void);
void NtGdiBitBlt(void);
void NtGdiCloseFigure(void);
void NtGdiCombineRgn(void);
void NtGdiCreateBitmap(void);
void NtGdiCreateCompatibleBitmap(void);
void NtGdiCreateCompatibleDC(void);
void NtGdiCreateDIBSection(void);
void NtGdiCreateMetafileDC(void);
void NtGdiCreatePen(void);
void NtGdiCreateRectRgn(void);
void NtGdiCreateRoundRectRgn(void);
void NtGdiCreateSolidBrush(void);
void NtGdiDdDDICreateDCFromMemory(void);
void NtDxgkEnumAdapters3(void);
void NtDxgkIsFeatureEnabled(void);
void NtGdiDdDDIOpenAdapterFromLuid(void);
void NtGdiDdDDIOpenAdapterFromDeviceName(void);
void NtGdiDdDDIEnumAdapters2(void);
void NtGdiDdDDIEnumAdapters(void);
void NtGdiCreateClientObj(void);
void NtUserEnableNonClientDpiScaling(void);
void NtUserIsTopLevelWindow(void);
void NtUserSetDialogControlDpiChangeBehavior(void);
void NtGdiDeleteClientObj(void);
void NtUserSetShellWindowEx(void);
void NtUserGetTitleBarInfo(void);
void NtUserShowCursor(void);
void NtUserDisableProcessWindowsGhosting(void);
void NtUserReplyMessage(void);
void NtUserSetMessageExtraInfo(void);
void NtUserRealChildWindowFromPoint(void);
void NtUserSetProcessMousewheelRoutingMode(void);
void NtGdiDdDDICloseAdapter(void);
void NtGdiDdDDIQueryAdapterInfo(void);
void NtGdiDdDDIQueryStatistics(void);
void NtGdiDdDDIDestroyDCFromMemory(void);
void NtGdiDdDDICreateDevice(void);
void NtGdiDdDDIDestroyDevice(void);
void NtGdiDdDDICreateContext(void);
void NtGdiDdDDICreateContextVirtual(void);
void NtGdiDdDDIDestroyContext(void);
void NtGdiDdDDICreatePagingQueue(void);
void NtGdiDdDDIDestroyPagingQueue(void);
void NtGdiDdDDICreateAllocation(void);
void NtGdiDdDDIDestroyAllocation(void);
void NtGdiDdDDIDestroyAllocation2(void);
void NtGdiDdDDILock(void);
void NtGdiDdDDILock2(void);
void NtGdiDdDDIUnlock(void);
void NtGdiDdDDIUnlock2(void);
void NtGdiDdDDIMakeResident(void);
void NtGdiDdDDIEvict(void);
void NtGdiDdDDIMapGpuVirtualAddress(void);
void NtGdiDdDDIReserveGpuVirtualAddress(void);
void NtGdiDdDDIFreeGpuVirtualAddress(void);
void NtGdiDdDDIUpdateGpuVirtualAddress(void);
void NtGdiDdDDICreateSynchronizationObject(void);
void NtGdiDdDDIDestroySynchronizationObject(void);
void NtGdiDdDDISignalSynchronizationObjectFromCpu(void);
void NtGdiDdDDIWaitForSynchronizationObjectFromCpu(void);
void NtGdiDdDDISignalSynchronizationObjectFromGpu(void);
void NtGdiDdDDISignalSynchronizationObjectFromGpu2(void);
void NtGdiDdDDIWaitForSynchronizationObjectFromGpu(void);
void NtGdiDdDDISignalSynchronizationObject(void);
void NtGdiDdDDIWaitForSynchronizationObject(void);
void NtGdiDdDDIRender(void);
void NtGdiDdDDISubmitCommand(void);
void NtGdiDdDDIPresent(void);
void NtGdiDdDDIPresentMultiPlaneOverlay(void);
void NtGdiDdDDIPresentMultiPlaneOverlay2(void);
void NtGdiDdDDIPresentMultiPlaneOverlay3(void);
void NtGdiDdDDIPresentRedirected(void);
void NtGdiDdDDIShareObjects(void);
void NtGdiDdDDIQueryResourceInfo(void);
void NtGdiDdDDIQueryResourceInfoFromNtHandle(void);
void NtGdiDdDDIOpenResource(void);
void NtGdiDdDDIOpenResourceFromNtHandle(void);
void NtGdiDdDDIOpenSynchronizationObject(void);
void NtGdiDdDDIOpenSyncObjectFromNtHandle2(void);
void NtGdiDdDDIOpenSyncObjectFromNtHandle(void);
void NtGdiDdDDIGetSharedResourceAdapterLuid(void);
void NtGdiDdDDICreateKeyedMutex(void);
void NtGdiDdDDICreateKeyedMutex2(void);
void NtGdiDdDDIDestroyKeyedMutex(void);
void NtGdiDdDDIAcquireKeyedMutex(void);
void NtGdiDdDDIAcquireKeyedMutex2(void);
void NtGdiDdDDIReleaseKeyedMutex(void);
void NtGdiDdDDIReleaseKeyedMutex2(void);
void NtGdiDdDDIOpenAdapterFromHdc(void);
void NtGdiDdDDIQueryVideoMemoryInfo(void);
void NtGdiDdDDIGetDisplayModeList(void);
void NtGdiDdDDIGetDeviceState(void);
void NtGdiDdDDIGetMultisampleMethodList(void);
void NtGdiDdDDIEscape(void);
void NtGdiDdDDIWaitForVerticalBlankEvent(void);
void NtGdiDdDDIWaitForVerticalBlankEvent2(void);
void NtGdiDdDDIGetScanLine(void);
void NtGdiDdDDIQueryAllocationResidency(void);
void NtGdiDdDDISetAllocationPriority(void);
void NtGdiDdDDIGetAllocationPriority(void);
void NtGdiDdDDIOfferAllocations(void);
void NtGdiDdDDIReclaimAllocations(void);
void NtGdiDdDDIReclaimAllocations2(void);
void NtGdiDdDDIFlushHeapTransitions(void);
void NtGdiDdDDIChangeVideoMemoryReservation(void);
void NtGdiDdDDISetContextSchedulingPriority(void);
void NtGdiDdDDIGetContextSchedulingPriority(void);
void NtGdiDdDDISetContextInProcessSchedulingPriority(void);
void NtGdiDdDDIGetContextInProcessSchedulingPriority(void);
void NtGdiDdDDISetQueuedLimit(void);
void NtGdiDdDDISetDisplayMode(void);
void NtGdiDdDDISetGammaRamp(void);
void NtGdiDdDDISetVidPnSourceOwner(void);
void NtGdiDdDDICheckVidPnExclusiveOwnership(void);
void NtGdiDdDDIQueryVidPnExclusiveOwnership(void);
void NtGdiDdDDICheckOcclusion(void);
void NtGdiDdDDICheckExclusiveOwnership(void);
void NtGdiDdDDICheckMonitorPowerState(void);
void NtGdiDdDDISetProcessDeviceRemovalSupport(void);
void NtGdiDdDDIGetProcessDeviceRemovalSupport(void);
void NtGdiDdDDIMarkDeviceAsError(void);
void NtGdiDdDDIWaitForIdle(void);
void NtGdiDdDDISetStablePowerState(void);
void NtGdiDdDDISetStereoEnabled(void);
void NtGdiDdDDIInvalidateCache(void);
void NtGdiDdDDIUpdateAllocationProperty(void);
void NtGdiDdDDIGetRuntimeData(void);
void NtGdiDdDDIGetSharedPrimaryHandle(void);
void NtGdiDdDDIGetResourcePresentPrivateDriverData(void);
void NtGdiDdDDICheckMultiPlaneOverlaySupport(void);
void NtGdiDdDDICheckMultiPlaneOverlaySupport2(void);
void NtGdiDdDDICheckMultiPlaneOverlaySupport3(void);
void NtGdiDdDDIGetMultiPlaneOverlayCaps(void);
void NtGdiDdDDIGetPostCompositionCaps(void);
void NtGdiDdDDIQueryClockCalibration(void);
void NtGdiDdDDIGetCachedHybridQueryValue(void);
void NtGdiDdDDICacheHybridQueryValue(void);
void NtGdiDdDDISetProcessSchedulingPriorityClass(void);
void NtGdiDdDDIGetProcessSchedulingPriorityClass(void);
void NtGdiDdDDIGetDWMVerticalBlankEvent(void);
void NtGdiDdDDISetSyncRefreshCountWaitTarget(void);
void NtGdiDdDDIGetProcessSchedulingPriorityBand(void);
void NtGdiDdDDISetProcessSchedulingPriorityBand(void);
void NtGdiDdDDIAdjustFullscreenGamma(void);
void NtGdiDdDDIConfigureSharedResource(void);
void NtGdiDdDDICheckSharedResourceAccess(void);
void NtGdiDdDDIReleaseProcessVidPnSourceOwners(void);
void NtDxgkGetProperties(void);
void NtDxgkSetProperties(void);
void NtBindCompositionSurface(void);
void NtUnBindCompositionSurface(void);
void NtGdiDeleteObjectApp(void);
void NtGdiDoPalette(void);
void NtGdiGetTextExtent(void);
void NtGdiGetDCDpiScaleValue(void);
void NtGdiFontIsLinked(void);
void NtGdiGetCharWidthInfo(void);
void NtGdiGetRealizationInfo(void);
void NtGdiAnyLinkedFonts(void);
void NtGdiQueryFontAssocInfo(void);
void NtGdiGetTextCharsetInfo(void);
void NtGdiGetCharSet(void);
void NtGdiGetEntry(void);
void NtGdiRectVisible(void);
void NtGdiPtVisible(void);
void NtGdiOffsetClipRgn(void);
void NtGdiCreateEllipticRgn(void);
void NtGdiSetBrushOrg(void);
void NtGdiCreateDIBBrush(void);
void NtGdiCreatePatternBrushInternal(void);
void NtGdiCreateHatchBrushInternal(void);
void NtGdiPolyPatBlt(void);
void NtGdiUnrealizeObject(void);
void NtGdiSetSystemPaletteUse(void);
void NtGdiGetSystemPaletteUse(void);
void NtGdiGetNearestColor(void);
void NtGdiGetNearestPaletteIndex(void);
void NtGdiResizePalette(void);
void NtGdiCreateHalftonePalette(void);
void NtGdiCreatePaletteInternal(void);
void NtGdiCreateDIBitmapInternal(void);
void NtGdiEllipse(void);
void NtGdiEndPath(void);
void NtGdiEnumFonts(void);
void NtGdiEqualRgn(void);
void NtGdiExcludeClipRect(void);
void NtGdiExtCreatePen(void);
void NtGdiExtCreateRegion(void);
void NtGdiExtGetObjectW(void);
void NtGdiExtSelectClipRgn(void);
void NtGdiExtTextOutW(void);
void NtGdiFillPath(void);
void NtGdiFillRgn(void);
void NtGdiFlattenPath(void);
void NtGdiFlush(void);
void NtGdiFrameRgn(void);
void NtGdiGetAndSetDCDword(void);
void NtGdiGetAppClipBox(void);
void NtGdiGetBitmapBits(void);
void NtGdiGetBoundsRect(void);
void NtGdiGetCharABCWidthsW(void);
void NtGdiGetCharWidthW(void);
void NtGdiGetDCforBitmap(void);
void NtGdiGetDCDword(void);
void NtGdiSetLayout(void);
void NtGdiGetDCObject(void);
void NtGdiGetDCPoint(void);
void NtGdiGetDIBitsInternal(void);
void NtGdiGetDeviceCaps(void);
void NtGdiGetFontData(void);
void NtGdiGetKerningPairs(void);
void NtGdiGetRasterizerCaps(void);
void NtGdiExtFloodFill(void);
void NtGdiPolyTextOutW(void);
void NtGdiGetFontUnicodeRanges(void);
void NtGdiGetGlyphIndicesW(void);
void NtGdiGetGlyphOutline(void);
void NtGdiGetMiterLimit(void);
void NtGdiGetOutlineTextMetricsInternalW(void);
void NtGdiGetPath(void);
void NtGdiGetPixel(void);
void NtGdiGetRandomRgn(void);
void NtGdiGetRegionData(void);
void NtGdiGetRgnBox(void);
void NtGdiGetStockObject(void);
void NtGdiInit2(void);
void NtGdiGetTextExtentExW(void);
void NtGdiGetTextFaceW(void);
void NtGdiGetTextMetricsW(void);
void NtGdiGetTransform(void);
void NtGdiHfontCreate(void);
void NtGdiIntersectClipRect(void);
void NtGdiInvertRgn(void);
void NtGdiLineTo(void);
void NtGdiMimeAudioControl(void);
void NtGdiMimeAudioCreate(void);
void NtGdiMimeGamma(void);
void NtGdiMimeGfxShare(void);
void NtGdiMimeGpuAddBlock(void);
void NtGdiMimeGpuGetSurface(void);
void NtGdiMimeGpuKick(void);
void NtGdiMimeGpuOpen(void);
void NtGdiMimeGpuWait(void);
void NtGdiMimeSetExtent(void);
void NtGdiMimeVkAlloc(void);
void NtGdiMimeVkFree(void);
void NtGdiMimeVkKick(void);
void NtGdiMimeVkOpen(void);
void NtGdiMimeVkWait(void);
void NtGdiModifyWorldTransform(void);
void NtGdiMoveTo(void);
void NtGdiOffsetRgn(void);
void NtGdiOpenDCW(void);
void NtGdiPatBlt(void);
void NtGdiPathToRegion(void);
void NtGdiPolyPolyDraw(void);
void NtGdiArcInternal(void);
void NtGdiAngleArc(void);
void NtGdiPolyDraw(void);
void NtGdiGradientFill(void);
void NtGdiTransparentBlt(void);
void NtGdiMaskBlt(void);
void NtGdiComputeXformCoefficients(void);
void NtGdiUpdateTransform(void);
void NtGdiScaleViewportExtEx(void);
void NtGdiScaleWindowExtEx(void);
void NtGdiCombineTransform(void);
void NtGdiGetDeviceWidth(void);
void NtGdiMirrorWindowOrg(void);
void NtGdiPtInRegion(void);
void NtGdiRectInRegion(void);
void NtGdiRectangle(void);
void NtGdiRemoveFontMemResourceEx(void);
void NtGdiRemoveFontResourceW(void);
void NtGdiRestoreDC(void);
void NtGdiRoundRect(void);
void NtGdiSaveDC(void);
void NtGdiSelectBitmap(void);
void NtGdiSelectBrush(void);
void NtGdiSelectClipPath(void);
void NtGdiSelectFont(void);
void NtGdiSelectPen(void);
void NtGdiSetBitmapBits(void);
void NtGdiSetBoundsRect(void);
void NtGdiSetDIBitsToDeviceInternal(void);
void NtGdiSetMetaRgn(void);
void NtGdiSetMiterLimit(void);
void NtGdiSetPixel(void);
void NtGdiSetPixelFormat(void);
void NtGdiSetRectRgn(void);
void NtGdiSetViewportOrgEx(void);
void NtGdiSetVirtualResolution(void);
void NtGdiSetSizeDevice(void);
void NtGdiGetDeviceCapsAll(void);
void NtGdiConvertMetafileRect(void);
void NtUserEnableMouseInPointer(void);
void NtUserIsMouseInPointerEnabled(void);
void NtUserGetCurrentInputMessageSource(void);
void NtUserBlockInput(void);
void NtUserDragDetect(void);
void NtUserGetPointerInfoList(void);
void NtUserGetPointerInputTransform(void);
void NtUserSetMenuContextHelpId(void);
void NtGdiSetWindowOrgEx(void);
void NtGdiStretchBlt(void);
void NtGdiStretchDIBitsInternal(void);
void NtGdiStrokeAndFillPath(void);
void NtGdiStrokePath(void);
void NtGdiTransformPoints(void);
void NtGdiWidenPath(void);
void NtUserAddClipboardFormatListener(void);
void NtUserAttachThreadInput(void);
void NtUserBeginPaint(void);
void NtUserBuildHwndList(void);
void NtUserQueryWindow(void);
void NtUserBuildNameList(void);
void NtUserBuildPropList(void);
void NtUserCallHwnd(void);
void NtUserCallHwndParam(void);
void NtUserCallNextHookEx(void);
void NtUserCallNoParam(void);
void NtUserCallOneParam(void);
void NtUserCallTwoParam(void);
void NtUserChangeClipboardChain(void);
void NtUserChangeDisplaySettings(void);
void NtUserCheckMenuItem(void);
void NtUserClearWindowState(void);
void NtUserClipCursor(void);
void NtUserCloseClipboard(void);
void NtUserCloseDesktop(void);
void NtUserCloseWindowStation(void);
void NtUserCountClipboardFormats(void);
void NtUserConvertMemHandle(void);
void NtGdiCreateColorSpace(void);
void NtGdiDeleteColorSpace(void);
void NtGdiSetColorSpace(void);
void NtUserCreateLocalMemHandle(void);
void NtUserCreateDesktopEx(void);
void NtUserCreateMenu(void);
void NtUserCreatePopupMenu(void);
void NtUserCreateWindowEx(void);
void NtUserCreateWindowStation(void);
void NtUserCreateWindowStationEx(void);
void NtUserDefSetText(void);
void NtUserDeferWindowDpiChanges(void);
void NtUserDeleteMenu(void);
void NtUserDestroyCursor(void);
void NtUserDestroyMenu(void);
void NtUserDestroyWindow(void);
void NtUserDispatchMessage(void);
void NtUserDrawIconEx(void);
void NtUserDrawMenuBar(void);
void NtUserEmptyClipboard(void);
void NtUserEnableChildWindowDpiMessage(void);
void NtUserEnableMenuItem(void);
void NtUserEnableWindow(void);
void NtUserEndMenu(void);
void NtUserTrackPopupMenuEx(void);
void NtUserGetMenuBarInfo(void);
void NtUserGetMenuItemRect(void);
void NtUserMenuItemFromPoint(void);
void NtUserHiliteMenuItem(void);
void NtUserSetMenuFlagRtoL(void);
void NtUserMNDragOver(void);
void NtUserMNDragLeave(void);
void NtUserEndPaint(void);
void NtUserEnumClipboardFormats(void);
void NtUserEnumDisplayDevices(void);
void NtUserLoadUserApiHook(void);
void NtUserGetDpiForCurrentProcess(void);
void NtUserInternalGetWindowIcon(void);
void NtUserEnumDisplaySettings(void);
void NtUserEnumDisplayMonitors(void);
void NtUserMapVirtualKeyEx(void);
void NtUserToUnicodeEx(void);
void NtUserVkKeyScanEx(void);
void NtUserGetKeyNameText(void);
void NtUserActivateKeyboardLayout(void);
void NtUserBitBltSysBmp(void);
void NtUserGetOemBitmapSize(void);
void NtUserSetForegroundWindow(void);
void NtUserAllowSetForegroundWindow(void);
void NtUserLockSetForegroundWindow(void);
void NtUserWindowFromPoint(void);
void NtUserGetHDevName(void);
void NtUserGetDpiForMonitor(void);
void NtUserGetAutoRotationState(void);
void NtUserGetDisplayAutoRotationPreferences(void);
void NtUserSetDisplayAutoRotationPreferences(void);
void NtUserWindowFromDC(void);
void NtUserSetProcessDpiAwarenessContext(void);
void NtUserGetProcessDpiAwarenessContext(void);
void NtUserGetSystemDpiForProcess(void);
void NtUserGetDisplayConfigBufferSizes(void);
void NtUserQueryDisplayConfig(void);
void NtUserDisplayConfigGetDeviceInfo(void);
void NtUserFindWindowEx(void);
void NtUserForceWindowToDpiForTest(void);
void NtUserGetAncestor(void);
void NtUserMapDesktopObject(void);
void NtUserSetWindowWord(void);
void NtUserSetWindowContextHelpId(void);
void NtUserGetWindowContextHelpId(void);
void NtUserGetAsyncKeyState(void);
void NtUserGetClassInfoEx(void);
void NtUserGetClassName(void);
void NtUserGetCPD(void);
void NtUserFlashWindowEx(void);
void NtGdiGetMonitorID(void);
void NtGdiSetIcmMode(void);
void NtUserSetGestureConfig(void);
void NtUserGetPointerDeviceRects(void);
void NtUserPhysicalToLogicalPoint(void);
void NtUserLogicalToPhysicalPoint(void);
void NtGdiPlgBlt(void);
void NtUserRegisterShellHookWindow(void);
void NtUserDeregisterShellHookWindow(void);
void NtUserExcludeUpdateRgn(void);
void NtUserScrollDC(void);
void NtUserScrollWindowEx(void);
void NtUserGetProcessDefaultLayout(void);
void NtUserSetProcessDefaultLayout(void);
void NtUserGetClipCursor(void);
void NtUserGetProp2(void);
void NtUserGetComboBoxInfo(void);
void NtUserGetClipboardData(void);
void NtUserGetClipboardFormatName(void);
void NtUserGetClipboardOwner(void);
void NtUserGetClipboardSequenceNumber(void);
void NtUserGetClipboardViewer(void);
void NtUserGetCursorInfo(void);
void NtUserGetCursorPos(void);
void NtUserGetDC(void);
void NtUserGetDCEx(void);
void NtUserGetForegroundWindow(void);
void NtUserGetGUIThreadInfo(void);
void NtUserGetSendMessageReceiver(void);
void NtUserGetGuiResources(void);
void NtUserGetIconInfo(void);
void NtUserGetKeyState(void);
void NtUserGetQueueStatus(void);
void NtUserGetQueueStatusReadonly(void);
void NtUserGetKeyboardState(void);
void NtUserGetLayeredWindowAttributes(void);
void NtUserGetMessage(void);
void NtUserGetMessagePos(void);
void NtUserGetObjectInformation(void);
void NtUserGetOpenClipboardWindow(void);
void NtUserGetProcessWindowStation(void);
void NtUserGetProp(void);
void NtUserGetRawInputBuffer(void);
void NtUserGetRawInputData(void);
void NtUserGetRawInputDeviceInfo(void);
void NtUserGetRawInputDeviceList(void);
void NtUserGetRegisteredRawInputDevices(void);
void NtUserGetSystemMenu(void);
void NtUserGetThreadDesktop(void);
void NtUserGetThreadState(void);
void NtUserGetUpdateRect(void);
void NtUserGetUpdateRgn(void);
void NtUserGetUpdatedClipboardFormats(void);
void NtUserGetWindowDC(void);
void NtUserGetWindowPlacement(void);
void NtUserGetWindowRgnEx(void);
void NtUserInitializeClientPfnArrays(void);
void NtUserInternalGetWindowText(void);
void NtUserInheritWindowMonitor(void);
void NtUserAlterWindowStyle(void);
void NtUserSetSysColors(void);
void NtUserEnsureDpiDepSysMetCacheForPlateau(void);
void NtGdiEnsureDpiDepDefaultGuiFontForPlateau(void);
void NtUserInvalidateRect(void);
void NtUserIsChildWindowDpiMessageEnabled(void);
void NtUserIsClipboardFormatAvailable(void);
void NtUserIsTouchWindow(void);
void NtUserIsWindowBroadcastingDpiToChildren(void);
void NtUserKillTimer(void);
void NtUserMessageBeep(void);
void NtUserMessageCall(void);
void NtUserMimeCallMenu(void);
void NtUserMimeCapture(void);
void NtUserMimeDnd(void);
void NtUserMimeDndData(void);
void NtUserMimeDndProvide(void);
void NtUserMimeExitWindows(void);
void NtUserMimeGetMenuItemInfo(void);
void NtUserMimeIme(void);
void NtUserMimeShell(void);
void NtUserMimeTray(void);
void NtUserMsgWaitForMultipleObjectsEx(void);
void NtUserOpenClipboard(void);
void NtUserOpenDesktop(void);
void NtUserOpenInputDesktop(void);
void NtUserOpenWindowStation(void);
void NtUserPeekMessage(void);
void NtUserPostMessage(void);
void NtUserPostThreadMessage(void);
void NtUserPrepareForLogoff(void);
void NtUserRedrawWindow(void);
void NtUserRegisterClassExWOW(void);
void NtUserRegisterRawInputDevices(void);
void NtUserRegisterWindowMessage(void);
void NtUserReleaseCapture(void);
void NtUserReleaseDC(void);
void NtUserRemoveClipboardFormatListener(void);
void NtUserRemoveMenu(void);
void NtUserRemoveProp(void);
void NtUserRestoreWindowDpiChanges(void);
void NtUserSendInput(void);
void NtUserSetActiveWindow(void);
void NtUserSetCapture(void);
void NtUserSetClassLong(void);
void NtUserSetClassLongPtr(void);
void NtUserSetClassWord(void);
void NtUserSetClipboardData(void);
void NtUserSetClipboardViewer(void);
void NtUserSetCursor(void);
void NtUserSetCursorPos(void);
void NtUserSetCursorIconData(void);
void NtUserGetDoubleClickTime(void);
void NtUserSetThreadState(void);
void NtUserSetMsgBox(void);
void NtUserSetDialogSystemMenu(void);
void NtUserNotifyWinEvent(void);
void NtUserSetWinEventHook(void);
void NtUserUnhookWinEvent(void);
void NtUserGetControlColor(void);
void NtUserGetControlBrush(void);
void NtUserSetDialogPointer(void);
void NtUserSetWindowFNID(void);
void NtUserGetAtomName(void);
void NtUserFillWindow(void);
void NtUserModifyUserStartupInfoFlags(void);
void NtUserGetKeyboardLayoutList(void);
void NtUserGetKeyboardLayout(void);
void NtUserTranslateAccelerator(void);
void NtUserCopyAcceleratorTable(void);
void NtUserDestroyAcceleratorTable(void);
void NtUserCreateAcceleratorTable(void);
void NtUserGetScrollBarInfo(void);
void NtUserEnableScrollBar(void);
void NtUserShowScrollBar(void);
void NtUserSBGetParms(void);
void NtUserSetScrollInfo(void);
void NtUserSetCaretBlinkTime(void);
void NtUserGetCaretBlinkTime(void);
void NtUserGetCaretPos(void);
void NtUserSetCaretPos(void);
void NtUserShowCaret(void);
void NtUserHideCaret(void);
void NtUserDestroyCaret(void);
void NtUserCreateCaret(void);
void NtUserGetProcessUIContextInformation(void);
void NtUserRegisterLPK(void);
void NtUserRemoteConnectState(void);
void NtUserTransformRect(void);
void NtUserTransformPoint(void);
void NtUserPrintWindow(void);
void NtUserMoveWindow(void);
void NtUserUpdateWindow(void);
void NtUserRealizePalette(void);
void NtUserSelectPalette(void);
void NtUserGetCursor(void);
void NtUserGetClassIcoCur(void);
void NtUserLinkDpiCursor(void);
void NtUserGetRequiredCursorSizes(void);
void NtUserGetCursorFrameInfo(void);
void NtUserGetIconSize(void);
void NtUserFindExistingCursorIcon(void);
void NtUserSetCursorIconDataEx(void);
void NtUserCreateEmptyCursorObject(void);
void NtUserSetDpiForWindow(void);
void NtUserSetFocus(void);
void NtUserSetKeyboardState(void);
void NtUserSetLayeredWindowAttributes(void);
void NtUserSetMenu(void);
void NtUserSetMenuDefaultItem(void);
void NtUserSetObjectInformation(void);
void NtUserSetParent(void);
void NtUserSetProp2(void);
void NtUserSetProcessWindowStation(void);
void NtUserSetProp(void);
void NtUserSetThreadDesktop(void);
void NtUserSetTimer(void);
void NtUserSetWindowLong(void);
void NtUserSetWindowLongPtr(void);
void NtUserSetWindowPlacement(void);
void NtUserSetWindowPos(void);
void NtUserSetWindowRgn(void);
void NtUserSetWindowState(void);
void NtUserSetWindowsHookEx(void);
void NtUserShowWindow(void);
void NtUserShowWindowAsync(void);
void NtUserShutdownBlockReasonCreate(void);
void NtUserShutdownBlockReasonQuery(void);
void NtUserShutdownReasonDestroy(void);
void NtUserSwitchDesktop(void);
void NtUserSystemParametersInfo(void);
void NtUserSystemParametersInfoForDpi(void);
void NtUserThunkedMenuInfo(void);
void NtUserThunkedMenuItemInfo(void);
void NtUserTrackMouseEvent(void);
void NtUserTranslateMessage(void);
void NtUserUnhookWindowsHookEx(void);
void NtUserUnregisterClass(void);
void NtUserUpdateLayeredWindow(void);
void NtUserValidateRect(void);
void NtUserInvalidateRgn(void);
void NtUserValidateRgn(void);
void NtUserValidateTimerCallback(void);
void NtUserBeginDeferWindowPos(void);
void NtUserDeferWindowPosAndBand(void);
void NtUserEndDeferWindowPosEx(void);
void NtUserLockWindowUpdate(void);
void NtUserLogicalToPhysicalDpiPointForWindow(void);
void NtUserPhysicalToLogicalDpiPointForWindow(void);
void NtUserTraceLoggingSendMixedModeTelemetry(void);
void NtUserCompositionInputSinkLuidFromPoint(void);
void NtUserLogicalToPerMonitorDPIPhysicalPoint(void);
void NtUserPerMonitorDPIPhysicalToLogicalPoint(void);
void NtUserShowOwnedPopups(void);
void NtUserModifyWindowTouchCapability(void);
void NtUserWaitForInputIdle(void);
void NtUserWaitMessage(void);
void NtGdiGetPublicFontTableChangeCookie(void);
void NtUserChangeWindowMessageFilterEx(void);
void NtUserChildWindowFromPointEx(void);
void NtUserGetKeyboardLayoutName(void);
void NtUserGetKeyboardType(void);
void NtUserLoadKeyboardLayoutEx(void);
void NtUserSetImeHotKey(void);
void NtUserGetImeHotKey(void);
void NtUserUnloadKeyboardLayout(void);
void NtUserGetPointerDevices(void);
void NtUserGetWindowDisplayAffinity(void);
void NtUserPostQuitMessage(void);
void NtUserRegisterPointerDeviceNotifications(void);
void NtUserSetAdditionalForegroundBoostProcesses(void);
void NtUserSetProcessLaunchForegroundPolicy(void);
void NtUserSetWindowDisplayAffinity(void);
void NtUserThreadMessageQueueAttached(void);
void NtUserZapActiveAndFocus(void);
void NtGdiConfigureOPMProtectedOutput(void);
void NtGdiCreateOPMProtectedOutput(void);
void NtGdiCreateOPMProtectedOutputs(void);
void NtGdiDDCCIGetCapabilitiesString(void);
void NtGdiDDCCIGetCapabilitiesStringLength(void);
void NtGdiDDCCIGetTimingReport(void);
void NtGdiDDCCIGetVCPFeature(void);
void NtGdiDDCCISaveCurrentSettings(void);
void NtGdiDDCCISetVCPFeature(void);
void NtGdiDestroyOPMProtectedOutput(void);
void NtGdiDestroyPhysicalMonitor(void);
void NtGdiGetCOPPCompatibleOPMInformation(void);
void NtGdiGetCertificate(void);
void NtGdiGetCertificateByHandle(void);
void NtGdiGetCertificateSize(void);
void NtGdiGetCertificateSizeByHandle(void);
void NtGdiGetNumberOfPhysicalMonitors(void);
void NtGdiGetOPMInformation(void);
void NtGdiGetOPMRandomNumber(void);
void NtGdiGetPhysicalMonitorDescription(void);
void NtGdiGetPhysicalMonitorFromTarget(void);
void NtGdiGetPhysicalMonitors(void);
void NtGdiGetSuggestedOPMProtectedOutputArraySize(void);
void NtGdiSetOPMSigningKeyAndSequenceNumbers(void);
void NtUserDrainThreadCoreMessagingCompletions(void);
void NtUserDrainThreadCoreMessagingCompletions2(void);
void NtUserInitThreadCoreMessagingIocp(void);
void NtUserInitThreadCoreMessagingIocp2(void);
void NtUserScheduleDispatchNotification(void);

void NtGdiAbortDoc(void);
void NtGdiAddInitialFonts(void);
void NtGdiCLIPOBJ_bEnum(void);
void NtGdiCLIPOBJ_cEnumStart(void);
void NtGdiCLIPOBJ_ppoGetPath(void);
void NtGdiCancelDC(void);
void NtGdiClearBitmapAttributes(void);
void NtGdiClearBrushAttributes(void);
void NtGdiDescribePixelFormat(void);
void NtGdiDrawEscape(void);
void NtGdiDrawStream(void);
void NtGdiEndDoc(void);
void NtGdiEndPage(void);
void NtGdiEngAlphaBlend(void);
void NtGdiEngAssociateSurface(void);
void NtGdiEngBitBlt(void);
void NtGdiEngCheckAbort(void);
void NtGdiEngComputeGlyphSet(void);
void NtGdiEngCopyBits(void);
void NtGdiEngCreateBitmap(void);
void NtGdiEngCreateClip(void);
void NtGdiEngCreateDeviceBitmap(void);
void NtGdiEngCreateDeviceSurface(void);
void NtGdiEngCreatePalette(void);
void NtGdiEngDeleteClip(void);
void NtGdiEngDeletePalette(void);
void NtGdiEngDeletePath(void);
void NtGdiEngDeleteSurface(void);
void NtGdiEngEraseSurface(void);
void NtGdiEngFillPath(void);
void NtGdiEngGradientFill(void);
void NtGdiEngLineTo(void);
void NtGdiEngLockSurface(void);
void NtGdiEngMarkBandingSurface(void);
void NtGdiEngPaint(void);
void NtGdiEngPlgBlt(void);
void NtGdiEngStretchBlt(void);
void NtGdiEngStretchBltROP(void);
void NtGdiEngStrokeAndFillPath(void);
void NtGdiEngStrokePath(void);
void NtGdiEngTextOut(void);
void NtGdiEngTransparentBlt(void);
void NtGdiEngUnlockSurface(void);
void NtGdiEnumObjects(void);
void NtGdiExtEscape(void);
void NtGdiGetBitmapDimension(void);
void NtGdiGetBitmapDpiScaleValue(void);
void NtGdiGetCharacterPlacementW(void);
void NtGdiGetColorAdjustment(void);
void NtGdiGetCurrentDpiInfo(void);
void NtGdiGetETM(void);
void NtGdiGetFontFileData(void);
void NtGdiGetFontFileInfo(void);
void NtGdiGetFontResourceInfoInternalW(void);
void NtGdiGetGlyphIndicesWInternal(void);
void NtGdiGetObjectBitmapHandle(void);
void NtGdiGetProcessSessionFonts(void);
void NtGdiGetWidthTable(void);
void NtGdiHT_Get8BPPFormatPalette(void);
void NtGdiHT_Get8BPPMaskPalette(void);
void NtGdiMakeInfoDC(void);
void NtGdiMonoBitmap(void);
void NtGdiPATHOBJ_bEnum(void);
void NtGdiPATHOBJ_bEnumClipLines(void);
void NtGdiPATHOBJ_vEnumStart(void);
void NtGdiPATHOBJ_vEnumStartClipLines(void);
void NtGdiPATHOBJ_vGetBounds(void);
void NtGdiQueryFonts(void);
void NtGdiResetDC(void);
void NtGdiScaleRgn(void);
void NtGdiScaleValues(void);
void NtGdiSetBitmapAttributes(void);
void NtGdiSetBitmapDimension(void);
void NtGdiSetBrushAttributes(void);
void NtGdiSetColorAdjustment(void);
void NtGdiSetFontEnumeration(void);
void NtGdiSetFontXform(void);
void NtGdiSetTextJustification(void);
void NtGdiStartDoc(void);
void NtGdiStartPage(void);
void NtGdiSwapBuffers(void);
void NtGdiUpdateColors(void);
void NtGdiWaitForTextReady(void);
void NtGdiXLATEOBJ_cGetPalette(void);
void NtGdiXLATEOBJ_hGetColorTransform(void);
void NtGdiXLATEOBJ_iXlate(void);
void NtRIMAddInputObserver(void);
void NtRIMAreSiblingDevices(void);
void NtRIMDeviceIoControl(void);
void NtRIMEnableMonitorMappingForDevice(void);
void NtRIMFreeInputBuffer(void);
void NtRIMGetDevicePreparsedData(void);
void NtRIMGetDevicePreparsedDataLockfree(void);
void NtRIMGetDeviceProperties(void);
void NtRIMGetDevicePropertiesLockfree(void);
void NtRIMGetPhysicalDeviceRect(void);
void NtRIMGetSourceProcessId(void);
void NtRIMObserveNextInput(void);
void NtRIMOnAsyncPnpWorkNotification(void);
void NtRIMOnPnpNotification(void);
void NtRIMOnTimerNotification(void);
void NtRIMQueryDevicePath(void);
void NtRIMReadInput(void);
void NtRIMRegisterForInputEx(void);
void NtRIMRemoveInputObserver(void);
void NtRIMSetDeadzoneRotation(void);
void NtRIMSetExtendedDeviceProperty(void);
void NtRIMSetTestModeStatus(void);
void NtRIMUnregisterForInput(void);
void NtRIMUpdateInputObserverRegistration(void);
void NtUserArrangeIconicWindows(void);
void NtUserAssociateInputContext(void);
void NtUserAutoPromoteMouseInPointer(void);
void NtUserAutoRotateScreen(void);
void NtUserBroadcastImeShowStatusChange(void);
void NtUserBroadcastThemeChangeEvent(void);
void NtUserBuildHimcList(void);
void NtUserCalcMenuBar(void);
void NtUserCalculatePopupWindowPosition(void);
void NtUserCallMsgFilter(void);
void NtUserCanCurrentThreadChangeForeground(void);
void NtUserCancelQueueEventCompletionPacket(void);
void NtUserChangeWindowMessageFilter(void);
void NtUserCheckImeShowStatusInThread(void);
void NtUserCheckProcessForClipboardAccess(void);
void NtUserCheckProcessSession(void);
void NtUserCheckWindowThreadDesktop(void);
void NtUserClearForeground(void);
void NtUserClearWakeMask(void);
void NtUserConsoleControl(void);
void NtUserCreateDCompositionHwndTarget(void);
void NtUserCreateInputContext(void);
void NtUserCsDdeUninitialize(void);
void NtUserDWP_GetEnabledPopupOffset(void);
void NtUserDdeInitialize(void);
void NtUserDestroyDCompositionHwndTarget(void);
void NtUserDestroyInputContext(void);
void NtUserDisableProcessWindowFiltering(void);
void NtUserDisableThreadIme(void);
void NtUserDiscardPointerFrameMessages(void);
void NtUserDisplayConfigSetDeviceInfo(void);
void NtUserDoInitMessagePumpHook(void);
void NtUserDoMenuOperation(void);
void NtUserDoSoundConnect(void);
void NtUserDoSoundDisconnect(void);
void NtUserDoUninitMessagePumpHook(void);
void NtUserDragObject(void);
void NtUserDrawAnimatedRects(void);
void NtUserDrawCaption(void);
void NtUserDrawCaptionTemp(void);
void NtUserDrawMenuBarTemp(void);
void NtUserDwmGetRemoteSessionOcclusionEvent(void);
void NtUserDwmGetRemoteSessionOcclusionState(void);
void NtUserDwmKernelShutdown(void);
void NtUserDwmKernelStartup(void);
void NtUserDwmLockScreenUpdates(void);
void NtUserDwmValidateWindow(void);
void NtUserDwmWindowNotificationsEnabled(void);
void NtUserEnableMouseInPointerForThread(void);
void NtUserEnableMouseInPointerForWindow(void);
void NtUserEnableMouseInputForCursorSuppression(void);
void NtUserEnableShellWindowManagementBehavior(void);
void NtUserEnableWindowGDIScaledDpiMessage(void);
void NtUserEnableWindowShellWindowManagementBehavior(void);
void NtUserEnsureDpiMetricsForDpi(void);
void NtUserEnsureDpiServerInfoForDpi(void);
void NtUserEnsureOemBitmapInfoForDpi(void);
void NtUserEnterMoveSizeLoop(void);
void NtUserFrostCrashedWindow(void);
void NtUserFunctionalizeDisplayConfig(void);
void NtUserGetActiveProcessesDpis(void);
void NtUserGetAppImeLevel(void);
void NtUserGetCIMSSM(void);
void NtUserGetClipboardAccessToken(void);
void NtUserGetClipboardMetadata(void);
void NtUserGetCurrentDpiInfoForWindow(void);
void NtUserGetDCompositionHwndBitmap(void);
void NtUserGetDesktopID(void);
void NtUserGetDesktopVisualTransform(void);
void NtUserGetDeviceChangeInfo(void);
void NtUserGetDisplayAutoRotationPreferencesByProcessId(void);
void NtUserGetDwmCursorShape(void);
void NtUserGetExtendedPointerDeviceProperty(void);
void NtUserGetGestureConfig(void);
void NtUserGetGestureInfo(void);
void NtUserGetHimetricScaleFactorFromPixelLocation(void);
void NtUserGetIMEShowStatus(void);
void NtUserGetImeInfoEx(void);
void NtUserGetInputContainerId(void);
void NtUserGetInputDesktop(void);
void NtUserGetInputEvent(void);
void NtUserGetInputLocaleInfo(void);
void NtUserGetKeyboardInputThreadId(void);
void NtUserGetLatestInputMessageData(void);
void NtUserGetListBoxInfo(void);
void NtUserGetMenuIndex(void);
void NtUserGetMouseMovePointsEx(void);
void NtUserGetOwnerTransformedMonitorRect(void);
void NtUserGetPhysicalDeviceRect(void);
void NtUserGetPointerCursorId(void);
void NtUserGetPointerDevice(void);
void NtUserGetPointerDeviceCursors(void);
void NtUserGetPointerDeviceOrientation(void);
void NtUserGetPointerDeviceProperties(void);
void NtUserGetPointerFrameTimes(void);
void NtUserGetPointerIdForPromotion(void);
void NtUserGetPointerProprietaryId(void);
void NtUserGetPointerType(void);
void NtUserGetPriorityClipboardFormat(void);
void NtUserGetQueueIocp(void);
void NtUserGetRawPointerDeviceData(void);
void NtUserGetResizeDCompositionSynchronizationObject(void);
void NtUserGetSysMenuOffset(void);
void NtUserGetTopLevelWindow(void);
void NtUserGetTouchInputInfo(void);
void NtUserGetTouchValidationStatus(void);
void NtUserGetUniformSpaceMapping(void);
void NtUserGetUnpredictedMessagePos(void);
void NtUserGetWinStationInfo(void);
void NtUserGetWindowBand(void);
void NtUserGetWindowCompositionAttribute(void);
void NtUserGetWindowCompositionInfo(void);
void NtUserGetWindowFeedbackSetting(void);
void NtUserGetWindowMinimizeRect(void);
void NtUserGetWindowProcessHandle(void);
void NtUserGetWindowThreadProcessId(void);
void NtUserGhostWindowFromHungWindow(void);
void NtUserHardErrorControl(void);
void NtUserHideCursorNoCapture(void);
void NtUserHungWindowFromGhostWindow(void);
void NtUserHwndQueryRedirectionInfo(void);
void NtUserHwndSetRedirectionInfo(void);
void NtUserImpersonateDdeClientWindow(void);
void NtUserInternalToUnicode(void);
void NtUserIsMouseInputEnabled(void);
void NtUserIsNonClientDpiScalingEnabled(void);
void NtUserIsUtilitySession(void);
void NtUserIsWindowGDIScaledDpiMessageEnabled(void);
void NtUserKillSystemTimer(void);
void NtUserLockCursor(void);
void NtUserLockWindowStation(void);
void NtUserLockWorkStation(void);
void NtUserMarkWindowForRawMouse(void);
void NtUserMinMaximize(void);
void NtUserNotifyProcessCreate(void);
void NtUserOpenThreadDesktop(void);
void NtUserPaintDesktop(void);
void NtUserPaintMenuBar(void);
void NtUserPaintMonitor(void);
void NtUserProcessConnect(void);
void NtUserPromoteMouseInPointer(void);
void NtUserQueryInformationThread(void);
void NtUserQueryInputContext(void);
void NtUserRaiseLowerShellWindow(void);
void NtUserRealInternalGetMessage(void);
void NtUserRealWaitMessageEx(void);
void NtUserReassociateQueueEventCompletionPacket(void);
void NtUserRedrawFrame(void);
void NtUserRedrawFrameAndHook(void);
void NtUserRedrawTitle(void);
void NtUserRegisterCoreMessagingEndPoint(void);
void NtUserRegisterErrorReportingDialog(void);
void NtUserRegisterGhostWindow(void);
void NtUserRegisterHotKey(void);
void NtUserRegisterLogonProcess(void);
void NtUserRegisterServicesProcess(void);
void NtUserRegisterSessionPort(void);
void NtUserRegisterSystemThread(void);
void NtUserRegisterTasklist(void);
void NtUserRegisterUserApiHook(void);
void NtUserRemoveQueueCompletion(void);
void NtUserResetDblClk(void);
void NtUserScaleSystemMetricForDPIWithoutCache(void);
void NtUserSetActiveProcessForMonitor(void);
void NtUserSetAdditionalPowerThrottlingProcess(void);
void NtUserSetAppImeLevel(void);
void NtUserSetAutoRotation(void);
void NtUserSetChildWindowNoActivate(void);
void NtUserSetDesktopColorTransform(void);
void NtUserSetDisplayConfig(void);
void NtUserSetDisplayMapping(void);
void NtUserSetDoubleClickTime(void);
void NtUserSetImeInfoEx(void);
void NtUserSetImeOwnerWindow(void);
void NtUserSetInformationThread(void);
void NtUserSetInternalWindowPos(void);
void NtUserSetJobUILimits(void);
void NtUserSetMonitorWorkArea(void);
void NtUserSetProcessInteractionFlags(void);
void NtUserSetProcessRestrictionExemption(void);
void NtUserSetProcessUIAccessZorder(void);
void NtUserSetProcessWin32Capabilities(void);
void NtUserSetProgmanWindow(void);
void NtUserSetShellChangeNotifyHWND(void);
void NtUserSetShellSpecialWindow(void);
void NtUserSetSysMenu(void);
void NtUserSetSystemCursor(void);
void NtUserSetSystemMenu(void);
void NtUserSetSystemTimer(void);
void NtUserSetTaskmanWindow(void);
void NtUserSetThreadInputBlocked(void);
void NtUserSetThreadLayoutHandles(void);
void NtUserSetUserObjectCapability(void);
void NtUserSetVisible(void);
void NtUserSetWindowBand(void);
void NtUserSetWindowCompositionAttribute(void);
void NtUserSetWindowCompositionTransition(void);
void NtUserSetWindowFeedbackSetting(void);
void NtUserSetWindowMessageCapability(void);
void NtUserSetWindowRgnEx(void);
void NtUserSetWindowShowState(void);
void NtUserSetWindowsHookAW(void);
void NtUserShellForegroundBoostProcess(void);
void NtUserShellMigrateWindow(void);
void NtUserShellRegisterHotKey(void);
void NtUserShellSetWindowPos(void);
void NtUserShowSystemCursor(void);
void NtUserSignalRedirectionStartComplete(void);
void NtUserSoundSentry(void);
void NtUserSwapMouseButton(void);
void NtUserSwitchToThisWindow(void);
void NtUserTestForInteractiveUser(void);
void NtUserUnhookWindowsHook(void);
void NtUserUnlockWindowStation(void);
void NtUserUnregisterHotKey(void);
void NtUserUnregisterSessionPort(void);
void NtUserUnregisterUserApiHook(void);
void NtUserUpdateClientRect(void);
void NtUserUpdateDefaultDesktopThumbnail(void);
void NtUserUpdateInputContext(void);
void NtUserUpdatePerUserImmEnabling(void);
void NtUserUpdatePerUserSystemParameters(void);
void NtUserUpdateWindows(void);
void NtUserUserHandleGrantAccess(void);
void NtUserUserPowerCalloutWorker(void);
void NtUserValidateHandleSecure(void);
void NtUserWaitAvailableMessageEx(void);
void NtUserWaitForRedirectionStartComplete(void);
void NtUserWakeRITForShutdown(void);
void NtUserWindowFromPhysicalPoint(void);

void NtDCompositionAddCrossDeviceVisualChild(void);
void NtDCompositionBeginFrame(void);
void NtDCompositionBoostCompositorClock(void);
void NtDCompositionCommitChannel(void);
void NtDCompositionCommitSynchronizationObject(void);
void NtDCompositionConfirmFrame(void);
void NtDCompositionConnectPipe(void);
void NtDCompositionCreateAndBindSharedSection(void);
void NtDCompositionCreateBufferCollection(void);
void NtDCompositionCreateChannel(void);
void NtDCompositionCreateConnection(void);
void NtDCompositionCreateSharedResourceHandle(void);
void NtDCompositionCreateSynchronizationObject(void);
void NtDCompositionDestroyChannel(void);
void NtDCompositionDestroyConnection(void);
void NtDCompositionDuplicateHandleToProcess(void);
void NtDCompositionDuplicateSwapchainHandleToDwm(void);
void NtDCompositionEnableMMCSS(void);
void NtDCompositionGetBatchId(void);
void NtDCompositionGetChannels(void);
void NtDCompositionGetConnectionBatch(void);
void NtDCompositionGetDeletedResources(void);
void NtDCompositionGetFrameId(void);
void NtDCompositionGetFrameIdFromBatchId(void);
void NtDCompositionGetFrameLegacyTokens(void);
void NtDCompositionGetFrameStatistics(void);
void NtDCompositionGetFrameSurfaceUpdates(void);
void NtDCompositionGetStatistics(void);
void NtDCompositionGetTargetStatistics(void);
void NtDCompositionNotifySuperWetInkWork(void);
void NtDCompositionProcessChannelBatchBuffer(void);
void NtDCompositionRegisterThumbnailVisual(void);
void NtDCompositionRegisterVirtualDesktopVisual(void);
void NtDCompositionReleaseAllResources(void);
void NtDCompositionRemoveCrossDeviceVisualChild(void);
void NtDCompositionSendDwmLpcMessage(void);
void NtDCompositionSetBlurredWallpaperSurface(void);
void NtDCompositionSetChannelCommitCompletionEvent(void);
void NtDCompositionSetChannelConnectionId(void);
void NtDCompositionSetChildRootVisual(void);
void NtDCompositionSetDebugCounter(void);
void NtDCompositionSuspendAnimations(void);
void NtDCompositionSyncWait(void);
void NtDCompositionSynchronize(void);
void NtDCompositionTelemetrySetApplicationId(void);
void NtDCompositionUpdatePointerCapture(void);
void NtDCompositionWaitForChannel(void);
void NtDCompositionWaitForCompositorClock(void);
void NtFlipObjectAddContent(void);
void NtFlipObjectAddPoolBuffer(void);
void NtFlipObjectConsumerAcquirePresent(void);
void NtFlipObjectConsumerAdjustUsageReference(void);
void NtFlipObjectConsumerBeginProcessPresent(void);
void NtFlipObjectConsumerEndProcessPresent(void);
void NtFlipObjectConsumerPostMessage(void);
void NtFlipObjectConsumerQueryBufferInfo(void);
void NtFlipObjectCreate(void);
void NtFlipObjectDisconnectEndpoint(void);
void NtFlipObjectEnablePresentStatisticsType(void);
void NtFlipObjectOpen(void);
void NtFlipObjectPresentCancel(void);
void NtFlipObjectQueryBufferAvailableEvent(void);
void NtFlipObjectQueryEndpointConnected(void);
void NtFlipObjectQueryLostEvent(void);
void NtFlipObjectQueryNextMessageToProducer(void);
void NtFlipObjectReadNextMessageToProducer(void);
void NtFlipObjectRemoveContent(void);
void NtFlipObjectRemovePoolBuffer(void);
void NtFlipObjectSetContent(void);

void NtDxgkAcquireExclusiveEngineAccess(void);
void NtDxgkCancelPresents(void);
void NtDxgkCheckEngineAccess(void);
void NtDxgkCheckSinglePlaneForMultiPlaneOverlaySupport(void);
void NtDxgkConnectDoorbell(void);
void NtDxgkCreateDoorbell(void);
void NtDxgkCreateNativeFence(void);
void NtDxgkCreateTrackedWorkload(void);
void NtDxgkDDisplayEnum2(void);
void NtDxgkDestroyDoorbell(void);
void NtDxgkDestroyTrackedWorkload(void);
void NtDxgkDisableProcessDebugBlobCollection(void);
void NtDxgkDispMgrOperation(void);
void NtDxgkDisplayMuxSwitchExecute(void);
void NtDxgkDisplayMuxSwitchFinish(void);
void NtDxgkDisplayMuxSwitchPrepare(void);
void NtDxgkDisplayPortOperation(void);
void NtDxgkDuplicateHandle(void);
void NtDxgkEnableProcessDebugBlobCollection(void);
void NtDxgkEnumProcesses(void);
void NtDxgkGetAvailableTrackedWorkloadIndex(void);
void NtDxgkGetNativeFenceLogDetail(void);
void NtDxgkGetProcessList(void);
void NtDxgkGetTrackedWorkloadStatistics(void);
void NtDxgkMapProcessDebugBlob(void);
void NtDxgkNotifyWorkSubmission(void);
void NtDxgkOpenNativeFenceFromNtHandle(void);
void NtDxgkOutputDuplPresentToHwQueue(void);
void NtDxgkPinResources(void);
void NtDxgkRegisterVailProcess(void);
void NtDxgkResetTrackedWorkloadStatistics(void);
void NtDxgkSubmitPresentBltToHwQueue(void);
void NtDxgkSubmitPresentToHwQueue(void);
void NtDxgkUnmapProcessDebugBlob(void);
void NtDxgkUnpinResources(void);
void NtDxgkUpdateTrackedWorkload(void);
void NtDxgkVailConnect(void);
void NtDxgkVailDisconnect(void);
void NtDxgkVailPromoteCompositionSurface(void);
void NtGdiDdDDIAbandonSwapChain(void);
void NtGdiDdDDIAcquireSwapChain(void);
void NtGdiDdDDIAddSurfaceToSwapChain(void);
void NtGdiDdDDICreateBundleObject(void);
void NtGdiDdDDICreateHwContext(void);
void NtGdiDdDDICreateHwQueue(void);
void NtGdiDdDDICreateOutputDupl(void);
void NtGdiDdDDICreateOverlay(void);
void NtGdiDdDDICreateProtectedSession(void);
void NtGdiDdDDICreateSwapChain(void);
void NtGdiDdDDIDDisplayEnum(void);
void NtGdiDdDDIDestroyHwContext(void);
void NtGdiDdDDIDestroyHwQueue(void);
void NtGdiDdDDIDestroyOutputDupl(void);
void NtGdiDdDDIDestroyOverlay(void);
void NtGdiDdDDIDestroyProtectedSession(void);
void NtGdiDdDDIDispMgrCreate(void);
void NtGdiDdDDIDispMgrSourceOperation(void);
void NtGdiDdDDIDispMgrTargetOperation(void);
void NtGdiDdDDIExtractBundleObject(void);
void NtGdiDdDDIFlipOverlay(void);
void NtGdiDdDDIGetMemoryBudgetTarget(void);
void NtGdiDdDDIGetOverlayState(void);
void NtGdiDdDDIGetPresentHistory(void);
void NtGdiDdDDIGetPresentQueueEvent(void);
void NtGdiDdDDIGetSetSwapChainMetadata(void);
void NtGdiDdDDIGetSharedResourceAdapterLuidFlipManager(void);
void NtGdiDdDDIGetSwapChainSurfacePhysicalAddress(void);
void NtGdiDdDDIGetYieldPercentage(void);
void NtGdiDdDDIInvalidateActiveVidPn(void);
void NtGdiDdDDINetDispGetNextChunkInfo(void);
void NtGdiDdDDINetDispQueryMiracastDisplayDeviceStatus(void);
void NtGdiDdDDINetDispQueryMiracastDisplayDeviceSupport(void);
void NtGdiDdDDINetDispStartMiracastDisplayDevice(void);
void NtGdiDdDDINetDispStopMiracastDisplayDevice(void);
void NtGdiDdDDIOpenBundleObjectNtHandleFromName(void);
void NtGdiDdDDIOpenKeyedMutex(void);
void NtGdiDdDDIOpenKeyedMutex2(void);
void NtGdiDdDDIOpenKeyedMutexFromNtHandle(void);
void NtGdiDdDDIOpenNtHandleFromName(void);
void NtGdiDdDDIOpenProtectedSessionFromNtHandle(void);
void NtGdiDdDDIOpenSwapChain(void);
void NtGdiDdDDIOpenSyncObjectNtHandleFromName(void);
void NtGdiDdDDIOutputDuplGetFrameInfo(void);
void NtGdiDdDDIOutputDuplGetMetaData(void);
void NtGdiDdDDIOutputDuplGetPointerShapeData(void);
void NtGdiDdDDIOutputDuplPresent(void);
void NtGdiDdDDIOutputDuplReleaseFrame(void);
void NtGdiDdDDIPollDisplayChildren(void);
void NtGdiDdDDIQueryFSEBlock(void);
void NtGdiDdDDIQueryProcessOfferInfo(void);
void NtGdiDdDDIQueryProtectedSessionInfoFromNtHandle(void);
void NtGdiDdDDIQueryProtectedSessionStatus(void);
void NtGdiDdDDIQueryRemoteVidPnSourceFromGdiDisplayName(void);
void NtGdiDdDDIReleaseSwapChain(void);
void NtGdiDdDDIRemoveSurfaceFromSwapChain(void);
void NtGdiDdDDISetDodIndirectSwapchain(void);
void NtGdiDdDDISetFSEBlock(void);
void NtGdiDdDDISetHwProtectionTeardownRecovery(void);
void NtGdiDdDDISetMemoryBudgetTarget(void);
void NtGdiDdDDISetMonitorColorSpaceTransform(void);
void NtGdiDdDDISetVidPnSourceHwProtection(void);
void NtGdiDdDDISetYieldPercentage(void);
void NtGdiDdDDISharedPrimaryLockNotification(void);
void NtGdiDdDDISharedPrimaryUnLockNotification(void);
void NtGdiDdDDISubmitCommandToHwQueue(void);
void NtGdiDdDDISubmitSignalSyncObjectsToHwQueue(void);
void NtGdiDdDDISubmitWaitForSyncObjectsToHwQueue(void);
void NtGdiDdDDITrimProcessCommitment(void);
void NtGdiDdDDIUnOrderedPresentSwapChain(void);
void NtGdiDdDDIUpdateOverlay(void);

void NtUserAcquireIAMKey(void);
void NtUserAcquireInteractiveControlBackgroundAccess(void);
void NtUserAddVisualIdentifier(void);
void NtUserApplyWindowAction(void);
void NtUserBeginLayoutUpdate(void);
void NtUserCitSetInfo(void);
void NtUserCompositionInputSinkViewInstanceIdFromPoint(void);
void NtUserConfigureActivationObject(void);
void NtUserConfirmResizeCommit(void);
void NtUserConvertPrimaryPointerToMouseDrag(void);
void NtUserConvertToInterceptWindow(void);
void NtUserCreateActivationObject(void);
void NtUserCreateBaseWindow(void);
void NtUserCreateLayoutSyncForHwnd(void);
void NtUserCreatePalmRejectionDelayZone(void);
void NtUserCreateSyntheticPointerDevice2(void);
void NtUserCreateSystemThreads(void);
void NtUserCtxDisplayIOCtl(void);
void NtUserDeferredDesktopRotation(void);
void NtUserDelegateCapturePointers(void);
void NtUserDelegateInput(void);
void NtUserDestroyActivationObject(void);
void NtUserDestroyPalmRejectionDelayZone(void);
void NtUserDisableImmersiveOwner(void);
void NtUserDownlevelTouchpad(void);
void NtUserEnableIAMAccess(void);
void NtUserEnableModernAppWindowKeyboardIntercept(void);
void NtUserEnableResizeLayoutSynchronization(void);
void NtUserEnableSessionForMMCSS(void);
void NtUserEnableSoftwareCursorForScreenCapture(void);
void NtUserEnableSynchronizedLayout(void);
void NtUserEnableTouchPad(void);
void NtUserEnableWindowResizeOptimization(void);
void NtUserEvent(void);
void NtUserForceEnableNumpadTranslation(void);
void NtUserGetDManipHookInitFunction(void);
void NtUserGetGestureExtArgs(void);
void NtUserGetInteractiveControlDeviceInfo(void);
void NtUserGetInteractiveControlInfo(void);
void NtUserGetInteractiveCtrlSupportedWaveforms(void);
void NtUserGetMinuserIdForBaseWindow(void);
void NtUserGetModernAppWindow(void);
void NtUserGetPointerDeviceInputSpace(void);
void NtUserGetSharedWindowData(void);
void NtUserGetSystemContentRects(void);
void NtUserGetWOWClass(void);
void NtUserGetWindowTrackInfoAsync(void);
void NtUserHandleDelegatedInput(void);
void NtUserHandleSystemThreadCreationFailure(void);
void NtUserHidePointerContactVisualization(void);
void NtUserInitAnsiOem(void);
void NtUserInitialize(void);
void NtUserInitializeGenericHidInjection(void);
void NtUserInitializeInputDeviceInjection(void);
void NtUserInitializeTouchInjection(void);
void NtUserInitializeUserModeMenus(void);
void NtUserInjectDeviceInput(void);
void NtUserInjectGenericHidInput(void);
void NtUserInjectGesture(void);
void NtUserInjectKeyboardInput(void);
void NtUserInjectMouseInput(void);
void NtUserInjectPointerInput(void);
void NtUserInjectTouchInput(void);
void NtUserInjectTouchpadAction(void);
void NtUserInteractiveControlQueryUsage(void);
void NtUserIsInterceptWindow(void);
void NtUserIsResizeLayoutSynchronizationEnabled(void);
void NtUserIsWindowDisplayChangeSuppressed(void);
void NtUserLW_LoadFonts(void);
void NtUserLayoutCompleted(void);
void NtUserLoadCursorsAndIcons(void);
void NtUserMagControl(void);
void NtUserMagGetContextInformation(void);
void NtUserMagSetContextInformation(void);
void NtUserMapPointsByVisualIdentifier(void);
void NtUserMinInitialize(void);
void NtUserNavigateFocus(void);
void NtUserNlsKbdSendIMENotification(void);
void NtUserNotifyIMEStatus(void);
void NtUserNotifyOverlayWindow(void);
void NtUserPlayEventSound(void);
void NtUserPostKeyboardInputMessage(void);
void NtUserProcessInkFeedbackCommand(void);
void NtUserPromotePointer(void);
void NtUserQueryBSDRWindow(void);
void NtUserRegisterBSDRWindow(void);
void NtUserRegisterCloakedNotification(void);
void NtUserRegisterDManipHook(void);
void NtUserRegisterEdgy(void);
void NtUserRegisterForCustomDockTargets(void);
void NtUserRegisterForTooltipDismissNotification(void);
void NtUserRegisterManipulationThread(void);
void NtUserRegisterPointerInputTarget(void);
void NtUserRegisterSiblingFrostWindow(void);
void NtUserRegisterTouchHitTestingWindow(void);
void NtUserRegisterTouchPadCapable(void);
void NtUserRegisterTouchpadCapableWindow(void);
void NtUserRegisterWindowArrangementCallout(void);
void NtUserReleaseDwmHitTestWaiters(void);
void NtUserRemoteConnect(void);
void NtUserRemoteConsoleShadowStop(void);
void NtUserRemoteDisconnect(void);
void NtUserRemoteNotify(void);
void NtUserRemotePassthruDisable(void);
void NtUserRemotePassthruEnable(void);
void NtUserRemoteReconnect(void);
void NtUserRemoteRedrawRectangle(void);
void NtUserRemoteRedrawScreen(void);
void NtUserRemoteShadowCleanup(void);
void NtUserRemoteShadowSetup(void);
void NtUserRemoteShadowStart(void);
void NtUserRemoteShadowStop(void);
void NtUserRemoteStopScreenUpdates(void);
void NtUserRemoteThinwireStats(void);
void NtUserRemoveInjectionDevice(void);
void NtUserRemoveVisualIdentifier(void);
void NtUserReportInertia(void);
void NtUserRequestLowLatencyProfile(void);
void NtUserResolveDesktopForWOW(void);
void NtUserSendEventMessage(void);
void NtUserSendInteractiveControlHapticsReport(void);
void NtUserSetActivationFilter(void);
void NtUserSetBridgeWindowChild(void);
void NtUserSetBrokeredForeground(void);
void NtUserSetCalibrationData(void);
void NtUserSetCancelRotationDelayHintWindow(void);
void NtUserSetCoreWindow(void);
void NtUserSetCoreWindowPartner(void);
void NtUserSetCoveredWindowStates(void);
void NtUserSetDesktopVisualInputSink(void);
void NtUserSetFeatureReportResponse(void);
void NtUserSetForegroundRedirectionForActivationObject(void);
void NtUserSetForegroundWindowForApplication(void);
void NtUserSetFullscreenMagnifierOffsetsDWMUpdated(void);
void NtUserSetGUISystemInformation(void);
void NtUserSetInputServiceState(void);
void NtUserSetInteractiveControlFocus(void);
void NtUserSetInteractiveCtrlRotationAngle(void);
void NtUserSetMagnificationDesktopMagnifierOffsetsDWMUpdated(void);
void NtUserSetManipulationInputTarget(void);
void NtUserSetMaxTouchpadSensitivity(void);
void NtUserSetMirrorRendering(void);
void NtUserSetModernAppWindow(void);
void NtUserSetSensorPresence(void);
void NtUserSetSharedWindowData(void);
void NtUserSetSystemContentRects(void);
void NtUserSetTSFEventState(void);
void NtUserSetTargetForResourceBrokering(void);
void NtUserSetThreadQueueMergeSetting(void);
void NtUserSetWaitForQueueAttach(void);
void NtUserSetWatermarkStrings(void);
void NtUserSetWindowStationUser(void);
void NtUserShellHandwritingDelegateInput(void);
void NtUserShellHandwritingHandleDelegatedInput(void);
void NtUserShellHandwritingUndelegateInput(void);
void NtUserShowStartGlass(void);
void NtUserSlicerControl(void);
void NtUserStopAndEndInertia(void);
void NtUserSuppressWindowDisplayChange(void);
void NtUserUndelegateInput(void);
void NtUserUpdateInstance(void);
void NtUserUpdateWindowInputSinkHints(void);
void NtUserUpdateWindowTrackingInfo(void);

void NtCloseCompositionInputSink(void);
void NtCompositionSetDropTarget(void);
void NtCompositorNotifyExitWindows(void);
void NtConfigureInputSpace(void);
void NtConfirmCompositionSurfaceIndependentFlipEntry(void);
void NtCreateCompositionInputSink(void);
void NtCreateCompositionSurfaceHandle(void);
void NtCreateImplicitCompositionInputSink(void);
void NtDesktopCaptureBits(void);
void NtDuplicateCompositionInputSink(void);
void NtEnableOneCoreTransformMode(void);
void NtHWCursorUpdatePointer(void);
void NtInputSpaceRegionFromPoint(void);
void NtIsOneCoreTransformMode(void);
void NtKSTInitialize(void);
void NtKSTWait(void);
void NtMITAccessibilityTimerNotification(void);
void NtMITActivateInputProcessing(void);
void NtMITConfigureVirtualTouchpad(void);
void NtMITCoreMsgKOpenConnectionTo(void);
void NtMITDeactivateInputProcessing(void);
void NtMITDisableMouseIntercept(void);
void NtMITDispatchCompletion(void);
void NtMITEnableMouseIntercept(void);
void NtMITGetCursorUpdateHandle(void);
void NtMITInitMinuserThread(void);
void NtMITMinuserSetInputTransformOffset(void);
void NtMITMinuserWindowDestroyed(void);
void NtMITPostMouseInputMessage(void);
void NtMITPostThreadEventMessage(void);
void NtMITPostWindowEventMessage(void);
void NtMITPrepareReceiveInputMessage(void);
void NtMITPrepareSendInputMessage(void);
void NtMITProcessDelegateCapturedPointers(void);
void NtMITSetInputCallbacks(void);
void NtMITSetInputDelegationMode(void);
void NtMITSetInputObservationState(void);
void NtMITSetKeyboardInputRoutingPolicy(void);
void NtMITSetKeyboardOverriderState(void);
void NtMITSetLastInputRecipient(void);
void NtMITSynthesizeKeyboardInput(void);
void NtMITSynthesizeMouseInput(void);
void NtMITSynthesizeTouchInput(void);
void NtMITUninitMinuserThread(void);
void NtMITUpdateInputGlobals(void);
void NtMapVisualRelativePoints(void);
void NtMinGetInputTransform(void);
void NtMinInteropCoreMessagingWithInput(void);
void NtMinQPeekForInput(void);
void NtMinQSuspendInputProcessing(void);
void NtMinQUpdateWakeMask(void);
void NtModerncoreBeginLayoutUpdate(void);
void NtModerncoreCreateDCompositionHwndTarget(void);
void NtModerncoreCreateGDIHwndTarget(void);
void NtModerncoreDestroyDCompositionHwndTarget(void);
void NtModerncoreDestroyGDIHwndTarget(void);
void NtModerncoreEnableResizeLayoutSynchronization(void);
void NtModerncoreGetNavigationWindowVisual(void);
void NtModerncoreGetResizeDCompositionSynchronizationObject(void);
void NtModerncoreGetWindowContentVisual(void);
void NtModerncoreIdleTimerThread(void);
void NtModerncoreIsResizeLayoutSynchronizationEnabled(void);
void NtModerncoreProcessConnect(void);
void NtModerncoreRegisterEnhancedNavigationWindowHandle(void);
void NtModerncoreRegisterNavigationWindowHandle(void);
void NtModerncoreSetNavigationServiceSid(void);
void NtModerncoreUnregisterNavigationWindowHandle(void);
void NtNotifyPresentToCompositionSurface(void);
void NtOpenCompositionSurfaceDirtyRegion(void);
void NtOpenCompositionSurfaceRealizationInfo(void);
void NtOpenCompositionSurfaceSectionInfo(void);
void NtQueryCompositionInputIsImplicit(void);
void NtQueryCompositionInputQueueAndTransform(void);
void NtQueryCompositionInputSink(void);
void NtQueryCompositionInputSinkLuid(void);
void NtQueryCompositionInputSinkViewId(void);
void NtQueryCompositionSurfaceBinding(void);
void NtQueryCompositionSurfaceFrameRate(void);
void NtQueryCompositionSurfaceHDRMetaData(void);
void NtQueryCompositionSurfaceRenderingRealization(void);
void NtQueryCompositionSurfaceStatistics(void);
void NtSetCompositionSurfaceAnalogExclusive(void);
void NtSetCompositionSurfaceBufferUsage(void);
void NtSetCompositionSurfaceDirectFlipState(void);
void NtSetCompositionSurfaceIndependentFlipInfo(void);
void NtSetCompositionSurfaceStatistics(void);
void NtSetCursorInputSpace(void);
void NtSetPointerDeviceInputSpace(void);
void NtSetShellCursorState(void);
void NtTokenManagerConfirmOutstandingAnalogToken(void);
void NtTokenManagerCreateCompositionTokenHandle(void);
void NtTokenManagerCreateFlipObjectReturnTokenHandle(void);
void NtTokenManagerCreateFlipObjectTokenHandle(void);
void NtTokenManagerGetAnalogExclusiveSurfaceUpdates(void);
void NtTokenManagerGetAnalogExclusiveTokenEvent(void);
void NtTokenManagerOpenSectionAndEvents(void);
void NtTokenManagerThread(void);
void NtUpdateInputSinkTransforms(void);
void NtValidateCompositionSurfaceHandle(void);
void NtVisualCaptureBits(void);

void NtGdiAddEmbFontToDC(void);
void NtGdiAddRemoteFontToDC(void);
void NtGdiAddRemoteMMInstanceToDC(void);
void NtGdiBRUSHOBJ_DeleteRbrush(void);
void NtGdiBRUSHOBJ_hGetColorTransform(void);
void NtGdiBRUSHOBJ_pvAllocRbrush(void);
void NtGdiBRUSHOBJ_pvGetRbrush(void);
void NtGdiBRUSHOBJ_ulGetBrushColor(void);
void NtGdiBeginGdiRendering(void);
void NtGdiChangeGhostFont(void);
void NtGdiCheckBitmapBits(void);
void NtGdiColorCorrectPalette(void);
void NtGdiCreateBitmapFromDxSurface(void);
void NtGdiCreateBitmapFromDxSurface2(void);
void NtGdiCreateColorTransform(void);
void NtGdiCreateServerMetaFile(void);
void NtGdiCreateSessionMappedDIBSection(void);
void NtGdiDdCreateFullscreenSprite(void);
void NtGdiDdDestroyFullscreenSprite(void);
void NtGdiDdNotifyFullscreenSpriteUpdate(void);
void NtGdiDdQueryVisRgnUniqueness(void);
void NtGdiDeleteColorTransform(void);
void NtGdiDisableUMPDSandboxing(void);
void NtGdiDoBanding(void);
void NtGdiDwmCreatedBitmapRemotingOutput(void);
void NtGdiEnableEudc(void);
void NtGdiEndGdiRendering(void);
void NtGdiEudcLoadUnloadLink(void);
void NtGdiFONTOBJ_cGetAllGlyphHandles(void);
void NtGdiFONTOBJ_cGetGlyphs(void);
void NtGdiFONTOBJ_pQueryGlyphAttrs(void);
void NtGdiFONTOBJ_pfdg(void);
void NtGdiFONTOBJ_pifi(void);
void NtGdiFONTOBJ_pvTrueTypeFontFile(void);
void NtGdiFONTOBJ_pxoGetXform(void);
void NtGdiFONTOBJ_vGetInfo(void);
void NtGdiForceUFIMapping(void);
void NtGdiFullscreenControl(void);
void NtGdiGetColorSpaceforBitmap(void);
void NtGdiGetDhpdev(void);
void NtGdiGetEmbUFI(void);
void NtGdiGetEmbedFonts(void);
void NtGdiGetEudcTimeStampEx(void);
void NtGdiGetLinkedUFIs(void);
void NtGdiGetPerBandInfo(void);
void NtGdiGetServerMetaFileBits(void);
void NtGdiGetSpoolMessage(void);
void NtGdiGetStats(void);
void NtGdiGetStringBitmapW(void);
void NtGdiGetUFI(void);
void NtGdiGetUFIPathname(void);
void NtGdiHLSurfGetInformation(void);
void NtGdiHLSurfSetInformation(void);
void NtGdiIcmBrushInfo(void);
void NtGdiInit(void);
void NtGdiInitSpool(void);
void NtGdiMakeFontDir(void);
void NtGdiMakeObjectUnXferable(void);
void NtGdiMakeObjectXferable(void);
void NtGdiRemoveMergeFont(void);
void NtGdiSTROBJ_bEnum(void);
void NtGdiSTROBJ_bEnumPositionsOnly(void);
void NtGdiSTROBJ_bGetAdvanceWidths(void);
void NtGdiSTROBJ_dwGetCodePage(void);
void NtGdiSTROBJ_vEnumStart(void);
void NtGdiSetLinkedUFIs(void);
void NtGdiSetMagicColors(void);
void NtGdiSetPUMPDOBJ(void);
void NtGdiSetUMPDSandboxState(void);
void NtGdiUMPDEngFreeUserMem(void);
void NtGdiUnloadPrinterDriver(void);
void NtGdiUnmapMemFont(void);
void NtGdiXFORMOBJ_bApplyXform(void);
void NtGdiXFORMOBJ_iGetXform(void);

void Win32kInitializeServices(SERVICE *table)
{
#ifdef MIME_SVC_NtGdiAbortPath
    table[MIME_SVC_NtGdiAbortPath & 0xFFF] = (SERVICE){(void *)NtGdiAbortPath, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiAbortPath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiAddFontMemResourceEx
    table[MIME_SVC_NtGdiAddFontMemResourceEx & 0xFFF] = (SERVICE){(void *)NtGdiAddFontMemResourceEx, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiAddFontMemResourceEx has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiAddFontResourceW
    table[MIME_SVC_NtGdiAddFontResourceW & 0xFFF] = (SERVICE){(void *)NtGdiAddFontResourceW, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiAddFontResourceW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiAlphaBlend
    table[MIME_SVC_NtGdiAlphaBlend & 0xFFF] = (SERVICE){(void *)NtGdiAlphaBlend, STACK_ARGS(12), 1, 0};
#else
#warning "NtGdiAlphaBlend has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiBeginPath
    table[MIME_SVC_NtGdiBeginPath & 0xFFF] = (SERVICE){(void *)NtGdiBeginPath, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiBeginPath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiBitBlt
    table[MIME_SVC_NtGdiBitBlt & 0xFFF] = (SERVICE){(void *)NtGdiBitBlt, STACK_ARGS(11), 1, 0};
#else
#warning "NtGdiBitBlt has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCloseFigure
    table[MIME_SVC_NtGdiCloseFigure & 0xFFF] = (SERVICE){(void *)NtGdiCloseFigure, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiCloseFigure has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCombineRgn
    table[MIME_SVC_NtGdiCombineRgn & 0xFFF] = (SERVICE){(void *)NtGdiCombineRgn, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiCombineRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateBitmap
    table[MIME_SVC_NtGdiCreateBitmap & 0xFFF] = (SERVICE){(void *)NtGdiCreateBitmap, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiCreateBitmap has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateCompatibleBitmap
    table[MIME_SVC_NtGdiCreateCompatibleBitmap & 0xFFF] = (SERVICE){(void *)NtGdiCreateCompatibleBitmap, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiCreateCompatibleBitmap has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateCompatibleDC
    table[MIME_SVC_NtGdiCreateCompatibleDC & 0xFFF] = (SERVICE){(void *)NtGdiCreateCompatibleDC, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiCreateCompatibleDC has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateDIBSection
    table[MIME_SVC_NtGdiCreateDIBSection & 0xFFF] = (SERVICE){(void *)NtGdiCreateDIBSection, STACK_ARGS(9), 1, 0};
#else
#warning "NtGdiCreateDIBSection has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateMetafileDC
    table[MIME_SVC_NtGdiCreateMetafileDC & 0xFFF] = (SERVICE){(void *)NtGdiCreateMetafileDC, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiCreateMetafileDC has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreatePen
    table[MIME_SVC_NtGdiCreatePen & 0xFFF] = (SERVICE){(void *)NtGdiCreatePen, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiCreatePen has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateRectRgn
    table[MIME_SVC_NtGdiCreateRectRgn & 0xFFF] = (SERVICE){(void *)NtGdiCreateRectRgn, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiCreateRectRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateRoundRectRgn
    table[MIME_SVC_NtGdiCreateRoundRectRgn & 0xFFF] = (SERVICE){(void *)NtGdiCreateRoundRectRgn, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiCreateRoundRectRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateSolidBrush
    table[MIME_SVC_NtGdiCreateSolidBrush & 0xFFF] = (SERVICE){(void *)NtGdiCreateSolidBrush, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiCreateSolidBrush has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkEnumAdapters3
    table[MIME_SVC_NtDxgkEnumAdapters3 & 0xFFF] = (SERVICE){(void *)NtDxgkEnumAdapters3, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkEnumAdapters3 has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkIsFeatureEnabled
    table[MIME_SVC_NtDxgkIsFeatureEnabled & 0xFFF] = (SERVICE){(void *)NtDxgkIsFeatureEnabled, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkIsFeatureEnabled has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenAdapterFromLuid
    table[MIME_SVC_NtGdiDdDDIOpenAdapterFromLuid & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenAdapterFromLuid, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenAdapterFromLuid has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICloseAdapter
    table[MIME_SVC_NtGdiDdDDICloseAdapter & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICloseAdapter, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICloseAdapter has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryAdapterInfo
    table[MIME_SVC_NtGdiDdDDIQueryAdapterInfo & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryAdapterInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryAdapterInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryStatistics
    table[MIME_SVC_NtGdiDdDDIQueryStatistics & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryStatistics, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryStatistics has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateDCFromMemory
    table[MIME_SVC_NtGdiDdDDICreateDCFromMemory & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateDCFromMemory, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateDCFromMemory has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyDCFromMemory
    table[MIME_SVC_NtGdiDdDDIDestroyDCFromMemory & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyDCFromMemory, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyDCFromMemory has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDeleteObjectApp
    table[MIME_SVC_NtGdiDeleteObjectApp & 0xFFF] = (SERVICE){(void *)NtGdiDeleteObjectApp, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDeleteObjectApp has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateDIBitmapInternal
    table[MIME_SVC_NtGdiCreateDIBitmapInternal & 0xFFF] = (SERVICE){(void *)NtGdiCreateDIBitmapInternal, STACK_ARGS(11), 1, 0};
#else
#warning "NtGdiCreateDIBitmapInternal has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreatePaletteInternal
    table[MIME_SVC_NtGdiCreatePaletteInternal & 0xFFF] = (SERVICE){(void *)NtGdiCreatePaletteInternal, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiCreatePaletteInternal has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateHalftonePalette
    table[MIME_SVC_NtGdiCreateHalftonePalette & 0xFFF] = (SERVICE){(void *)NtGdiCreateHalftonePalette, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiCreateHalftonePalette has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiResizePalette
    table[MIME_SVC_NtGdiResizePalette & 0xFFF] = (SERVICE){(void *)NtGdiResizePalette, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiResizePalette has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetNearestPaletteIndex
    table[MIME_SVC_NtGdiGetNearestPaletteIndex & 0xFFF] = (SERVICE){(void *)NtGdiGetNearestPaletteIndex, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetNearestPaletteIndex has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetNearestColor
    table[MIME_SVC_NtGdiGetNearestColor & 0xFFF] = (SERVICE){(void *)NtGdiGetNearestColor, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetNearestColor has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetSystemPaletteUse
    table[MIME_SVC_NtGdiGetSystemPaletteUse & 0xFFF] = (SERVICE){(void *)NtGdiGetSystemPaletteUse, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiGetSystemPaletteUse has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetSystemPaletteUse
    table[MIME_SVC_NtGdiSetSystemPaletteUse & 0xFFF] = (SERVICE){(void *)NtGdiSetSystemPaletteUse, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSetSystemPaletteUse has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiUnrealizeObject
    table[MIME_SVC_NtGdiUnrealizeObject & 0xFFF] = (SERVICE){(void *)NtGdiUnrealizeObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiUnrealizeObject has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPolyPatBlt
    table[MIME_SVC_NtGdiPolyPatBlt & 0xFFF] = (SERVICE){(void *)NtGdiPolyPatBlt, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiPolyPatBlt has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateHatchBrushInternal
    table[MIME_SVC_NtGdiCreateHatchBrushInternal & 0xFFF] = (SERVICE){(void *)NtGdiCreateHatchBrushInternal, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiCreateHatchBrushInternal has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreatePatternBrushInternal
    table[MIME_SVC_NtGdiCreatePatternBrushInternal & 0xFFF] = (SERVICE){(void *)NtGdiCreatePatternBrushInternal, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiCreatePatternBrushInternal has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateDIBBrush
    table[MIME_SVC_NtGdiCreateDIBBrush & 0xFFF] = (SERVICE){(void *)NtGdiCreateDIBBrush, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiCreateDIBBrush has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetBrushOrg
    table[MIME_SVC_NtGdiSetBrushOrg & 0xFFF] = (SERVICE){(void *)NtGdiSetBrushOrg, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiSetBrushOrg has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateEllipticRgn
    table[MIME_SVC_NtGdiCreateEllipticRgn & 0xFFF] = (SERVICE){(void *)NtGdiCreateEllipticRgn, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiCreateEllipticRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiOffsetClipRgn
    table[MIME_SVC_NtGdiOffsetClipRgn & 0xFFF] = (SERVICE){(void *)NtGdiOffsetClipRgn, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiOffsetClipRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPtVisible
    table[MIME_SVC_NtGdiPtVisible & 0xFFF] = (SERVICE){(void *)NtGdiPtVisible, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiPtVisible has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiRectVisible
    table[MIME_SVC_NtGdiRectVisible & 0xFFF] = (SERVICE){(void *)NtGdiRectVisible, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiRectVisible has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetEntry
    table[MIME_SVC_NtGdiGetEntry & 0xFFF] = (SERVICE){(void *)NtGdiGetEntry, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetEntry has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetCharSet
    table[MIME_SVC_NtGdiGetCharSet & 0xFFF] = (SERVICE){(void *)NtGdiGetCharSet, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiGetCharSet has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetTextCharsetInfo
    table[MIME_SVC_NtGdiGetTextCharsetInfo & 0xFFF] = (SERVICE){(void *)NtGdiGetTextCharsetInfo, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetTextCharsetInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiQueryFontAssocInfo
    table[MIME_SVC_NtGdiQueryFontAssocInfo & 0xFFF] = (SERVICE){(void *)NtGdiQueryFontAssocInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiQueryFontAssocInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiAnyLinkedFonts
    table[MIME_SVC_NtGdiAnyLinkedFonts & 0xFFF] = (SERVICE){(void *)NtGdiAnyLinkedFonts, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiAnyLinkedFonts has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetRealizationInfo
    table[MIME_SVC_NtGdiGetRealizationInfo & 0xFFF] = (SERVICE){(void *)NtGdiGetRealizationInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetRealizationInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetCharWidthInfo
    table[MIME_SVC_NtGdiGetCharWidthInfo & 0xFFF] = (SERVICE){(void *)NtGdiGetCharWidthInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetCharWidthInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFontIsLinked
    table[MIME_SVC_NtGdiFontIsLinked & 0xFFF] = (SERVICE){(void *)NtGdiFontIsLinked, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiFontIsLinked has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetDCDpiScaleValue
    table[MIME_SVC_NtGdiGetDCDpiScaleValue & 0xFFF] = (SERVICE){(void *)NtGdiGetDCDpiScaleValue, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiGetDCDpiScaleValue has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetTextExtent
    table[MIME_SVC_NtGdiGetTextExtent & 0xFFF] = (SERVICE){(void *)NtGdiGetTextExtent, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiGetTextExtent has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDoPalette
    table[MIME_SVC_NtGdiDoPalette & 0xFFF] = (SERVICE){(void *)NtGdiDoPalette, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiDoPalette has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEllipse
    table[MIME_SVC_NtGdiEllipse & 0xFFF] = (SERVICE){(void *)NtGdiEllipse, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiEllipse has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEndPath
    table[MIME_SVC_NtGdiEndPath & 0xFFF] = (SERVICE){(void *)NtGdiEndPath, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEndPath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEnumFonts
    table[MIME_SVC_NtGdiEnumFonts & 0xFFF] = (SERVICE){(void *)NtGdiEnumFonts, STACK_ARGS(8), 1, 0};
#else
#warning "NtGdiEnumFonts has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEqualRgn
    table[MIME_SVC_NtGdiEqualRgn & 0xFFF] = (SERVICE){(void *)NtGdiEqualRgn, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiEqualRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiExcludeClipRect
    table[MIME_SVC_NtGdiExcludeClipRect & 0xFFF] = (SERVICE){(void *)NtGdiExcludeClipRect, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiExcludeClipRect has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiExtCreatePen
    table[MIME_SVC_NtGdiExtCreatePen & 0xFFF] = (SERVICE){(void *)NtGdiExtCreatePen, STACK_ARGS(11), 1, 0};
#else
#warning "NtGdiExtCreatePen has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiExtCreateRegion
    table[MIME_SVC_NtGdiExtCreateRegion & 0xFFF] = (SERVICE){(void *)NtGdiExtCreateRegion, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiExtCreateRegion has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiExtGetObjectW
    table[MIME_SVC_NtGdiExtGetObjectW & 0xFFF] = (SERVICE){(void *)NtGdiExtGetObjectW, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiExtGetObjectW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiExtSelectClipRgn
    table[MIME_SVC_NtGdiExtSelectClipRgn & 0xFFF] = (SERVICE){(void *)NtGdiExtSelectClipRgn, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiExtSelectClipRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiExtTextOutW
    table[MIME_SVC_NtGdiExtTextOutW & 0xFFF] = (SERVICE){(void *)NtGdiExtTextOutW, STACK_ARGS(9), 1, 0};
#else
#warning "NtGdiExtTextOutW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFillPath
    table[MIME_SVC_NtGdiFillPath & 0xFFF] = (SERVICE){(void *)NtGdiFillPath, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiFillPath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFillRgn
    table[MIME_SVC_NtGdiFillRgn & 0xFFF] = (SERVICE){(void *)NtGdiFillRgn, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiFillRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFlattenPath
    table[MIME_SVC_NtGdiFlattenPath & 0xFFF] = (SERVICE){(void *)NtGdiFlattenPath, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiFlattenPath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFlush
    table[MIME_SVC_NtGdiFlush & 0xFFF] = (SERVICE){(void *)NtGdiFlush, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiFlush has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFrameRgn
    table[MIME_SVC_NtGdiFrameRgn & 0xFFF] = (SERVICE){(void *)NtGdiFrameRgn, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiFrameRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetAndSetDCDword
    table[MIME_SVC_NtGdiGetAndSetDCDword & 0xFFF] = (SERVICE){(void *)NtGdiGetAndSetDCDword, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiGetAndSetDCDword has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetAppClipBox
    table[MIME_SVC_NtGdiGetAppClipBox & 0xFFF] = (SERVICE){(void *)NtGdiGetAppClipBox, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetAppClipBox has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetBoundsRect
    table[MIME_SVC_NtGdiGetBoundsRect & 0xFFF] = (SERVICE){(void *)NtGdiGetBoundsRect, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetBoundsRect has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetBitmapBits
    table[MIME_SVC_NtGdiGetBitmapBits & 0xFFF] = (SERVICE){(void *)NtGdiGetBitmapBits, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetBitmapBits has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetCharABCWidthsW
    table[MIME_SVC_NtGdiGetCharABCWidthsW & 0xFFF] = (SERVICE){(void *)NtGdiGetCharABCWidthsW, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiGetCharABCWidthsW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetCharWidthW
    table[MIME_SVC_NtGdiGetCharWidthW & 0xFFF] = (SERVICE){(void *)NtGdiGetCharWidthW, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiGetCharWidthW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetLayout
    table[MIME_SVC_NtGdiSetLayout & 0xFFF] = (SERVICE){(void *)NtGdiSetLayout, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSetLayout has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetDCforBitmap
    table[MIME_SVC_NtGdiGetDCforBitmap & 0xFFF] = (SERVICE){(void *)NtGdiGetDCforBitmap, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiGetDCforBitmap has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetDCDword
    table[MIME_SVC_NtGdiGetDCDword & 0xFFF] = (SERVICE){(void *)NtGdiGetDCDword, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetDCDword has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetDCObject
    table[MIME_SVC_NtGdiGetDCObject & 0xFFF] = (SERVICE){(void *)NtGdiGetDCObject, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetDCObject has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetDCPoint
    table[MIME_SVC_NtGdiGetDCPoint & 0xFFF] = (SERVICE){(void *)NtGdiGetDCPoint, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetDCPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetDIBitsInternal
    table[MIME_SVC_NtGdiGetDIBitsInternal & 0xFFF] = (SERVICE){(void *)NtGdiGetDIBitsInternal, STACK_ARGS(9), 1, 0};
#else
#warning "NtGdiGetDIBitsInternal has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetDeviceCaps
    table[MIME_SVC_NtGdiGetDeviceCaps & 0xFFF] = (SERVICE){(void *)NtGdiGetDeviceCaps, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetDeviceCaps has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiExtFloodFill
    table[MIME_SVC_NtGdiExtFloodFill & 0xFFF] = (SERVICE){(void *)NtGdiExtFloodFill, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiExtFloodFill has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPolyTextOutW
    table[MIME_SVC_NtGdiPolyTextOutW & 0xFFF] = (SERVICE){(void *)NtGdiPolyTextOutW, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiPolyTextOutW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetRasterizerCaps
    table[MIME_SVC_NtGdiGetRasterizerCaps & 0xFFF] = (SERVICE){(void *)NtGdiGetRasterizerCaps, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetRasterizerCaps has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetKerningPairs
    table[MIME_SVC_NtGdiGetKerningPairs & 0xFFF] = (SERVICE){(void *)NtGdiGetKerningPairs, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetKerningPairs has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetFontData
    table[MIME_SVC_NtGdiGetFontData & 0xFFF] = (SERVICE){(void *)NtGdiGetFontData, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiGetFontData has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetFontUnicodeRanges
    table[MIME_SVC_NtGdiGetFontUnicodeRanges & 0xFFF] = (SERVICE){(void *)NtGdiGetFontUnicodeRanges, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetFontUnicodeRanges has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetGlyphIndicesW
    table[MIME_SVC_NtGdiGetGlyphIndicesW & 0xFFF] = (SERVICE){(void *)NtGdiGetGlyphIndicesW, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiGetGlyphIndicesW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetGlyphOutline
    table[MIME_SVC_NtGdiGetGlyphOutline & 0xFFF] = (SERVICE){(void *)NtGdiGetGlyphOutline, STACK_ARGS(8), 1, 0};
#else
#warning "NtGdiGetGlyphOutline has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetMiterLimit
    table[MIME_SVC_NtGdiGetMiterLimit & 0xFFF] = (SERVICE){(void *)NtGdiGetMiterLimit, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetMiterLimit has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetOutlineTextMetricsInternalW
    table[MIME_SVC_NtGdiGetOutlineTextMetricsInternalW & 0xFFF] = (SERVICE){(void *)NtGdiGetOutlineTextMetricsInternalW, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiGetOutlineTextMetricsInternalW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetPath
    table[MIME_SVC_NtGdiGetPath & 0xFFF] = (SERVICE){(void *)NtGdiGetPath, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiGetPath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetPixel
    table[MIME_SVC_NtGdiGetPixel & 0xFFF] = (SERVICE){(void *)NtGdiGetPixel, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetPixel has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetRandomRgn
    table[MIME_SVC_NtGdiGetRandomRgn & 0xFFF] = (SERVICE){(void *)NtGdiGetRandomRgn, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetRandomRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetRegionData
    table[MIME_SVC_NtGdiGetRegionData & 0xFFF] = (SERVICE){(void *)NtGdiGetRegionData, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetRegionData has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetRgnBox
    table[MIME_SVC_NtGdiGetRgnBox & 0xFFF] = (SERVICE){(void *)NtGdiGetRgnBox, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetRgnBox has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiInit2
    table[MIME_SVC_NtGdiInit2 & 0xFFF] = (SERVICE){(void *)NtGdiInit2, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiInit2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetStockObject
    table[MIME_SVC_NtGdiGetStockObject & 0xFFF] = (SERVICE){(void *)NtGdiGetStockObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiGetStockObject has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetTextExtentExW
    table[MIME_SVC_NtGdiGetTextExtentExW & 0xFFF] = (SERVICE){(void *)NtGdiGetTextExtentExW, STACK_ARGS(8), 1, 0};
#else
#warning "NtGdiGetTextExtentExW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetTextFaceW
    table[MIME_SVC_NtGdiGetTextFaceW & 0xFFF] = (SERVICE){(void *)NtGdiGetTextFaceW, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiGetTextFaceW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetTextMetricsW
    table[MIME_SVC_NtGdiGetTextMetricsW & 0xFFF] = (SERVICE){(void *)NtGdiGetTextMetricsW, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetTextMetricsW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetTransform
    table[MIME_SVC_NtGdiGetTransform & 0xFFF] = (SERVICE){(void *)NtGdiGetTransform, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiHfontCreate
    table[MIME_SVC_NtGdiHfontCreate & 0xFFF] = (SERVICE){(void *)NtGdiHfontCreate, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiHfontCreate has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiIntersectClipRect
    table[MIME_SVC_NtGdiIntersectClipRect & 0xFFF] = (SERVICE){(void *)NtGdiIntersectClipRect, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiIntersectClipRect has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiInvertRgn
    table[MIME_SVC_NtGdiInvertRgn & 0xFFF] = (SERVICE){(void *)NtGdiInvertRgn, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiInvertRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiLineTo
    table[MIME_SVC_NtGdiLineTo & 0xFFF] = (SERVICE){(void *)NtGdiLineTo, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiLineTo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeAudioControl
    table[MIME_SVC_NtGdiMimeAudioControl & 0xFFF] = (SERVICE){(void *)NtGdiMimeAudioControl, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiMimeAudioControl has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeAudioCreate
    table[MIME_SVC_NtGdiMimeAudioCreate & 0xFFF] = (SERVICE){(void *)NtGdiMimeAudioCreate, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiMimeAudioCreate has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeGamma
    table[MIME_SVC_NtGdiMimeGamma & 0xFFF] = (SERVICE){(void *)NtGdiMimeGamma, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiMimeGamma has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeGfxShare
    table[MIME_SVC_NtGdiMimeGfxShare & 0xFFF] = (SERVICE){(void *)NtGdiMimeGfxShare, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiMimeGfxShare has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeGpuAddBlock
    table[MIME_SVC_NtGdiMimeGpuAddBlock & 0xFFF] = (SERVICE){(void *)NtGdiMimeGpuAddBlock, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiMimeGpuAddBlock has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeGpuGetSurface
    table[MIME_SVC_NtGdiMimeGpuGetSurface & 0xFFF] = (SERVICE){(void *)NtGdiMimeGpuGetSurface, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiMimeGpuGetSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeGpuKick
    table[MIME_SVC_NtGdiMimeGpuKick & 0xFFF] = (SERVICE){(void *)NtGdiMimeGpuKick, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiMimeGpuKick has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeGpuOpen
    table[MIME_SVC_NtGdiMimeGpuOpen & 0xFFF] = (SERVICE){(void *)NtGdiMimeGpuOpen, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiMimeGpuOpen has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeGpuWait
    table[MIME_SVC_NtGdiMimeGpuWait & 0xFFF] = (SERVICE){(void *)NtGdiMimeGpuWait, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiMimeGpuWait has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeSetExtent
    table[MIME_SVC_NtGdiMimeSetExtent & 0xFFF] = (SERVICE){(void *)NtGdiMimeSetExtent, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiMimeSetExtent has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeVkAlloc
    table[MIME_SVC_NtGdiMimeVkAlloc & 0xFFF] = (SERVICE){(void *)NtGdiMimeVkAlloc, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiMimeVkAlloc has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeVkFree
    table[MIME_SVC_NtGdiMimeVkFree & 0xFFF] = (SERVICE){(void *)NtGdiMimeVkFree, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiMimeVkFree has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeVkKick
    table[MIME_SVC_NtGdiMimeVkKick & 0xFFF] = (SERVICE){(void *)NtGdiMimeVkKick, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiMimeVkKick has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeVkOpen
    table[MIME_SVC_NtGdiMimeVkOpen & 0xFFF] = (SERVICE){(void *)NtGdiMimeVkOpen, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiMimeVkOpen has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMimeVkWait
    table[MIME_SVC_NtGdiMimeVkWait & 0xFFF] = (SERVICE){(void *)NtGdiMimeVkWait, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiMimeVkWait has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiModifyWorldTransform
    table[MIME_SVC_NtGdiModifyWorldTransform & 0xFFF] = (SERVICE){(void *)NtGdiModifyWorldTransform, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiModifyWorldTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMoveTo
    table[MIME_SVC_NtGdiMoveTo & 0xFFF] = (SERVICE){(void *)NtGdiMoveTo, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiMoveTo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiOffsetRgn
    table[MIME_SVC_NtGdiOffsetRgn & 0xFFF] = (SERVICE){(void *)NtGdiOffsetRgn, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiOffsetRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiOpenDCW
    table[MIME_SVC_NtGdiOpenDCW & 0xFFF] = (SERVICE){(void *)NtGdiOpenDCW, STACK_ARGS(9), 1, 0};
#else
#warning "NtGdiOpenDCW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPatBlt
    table[MIME_SVC_NtGdiPatBlt & 0xFFF] = (SERVICE){(void *)NtGdiPatBlt, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiPatBlt has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPathToRegion
    table[MIME_SVC_NtGdiPathToRegion & 0xFFF] = (SERVICE){(void *)NtGdiPathToRegion, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiPathToRegion has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPolyPolyDraw
    table[MIME_SVC_NtGdiPolyPolyDraw & 0xFFF] = (SERVICE){(void *)NtGdiPolyPolyDraw, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiPolyPolyDraw has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiArcInternal
    table[MIME_SVC_NtGdiArcInternal & 0xFFF] = (SERVICE){(void *)NtGdiArcInternal, STACK_ARGS(10), 1, 0};
#else
#warning "NtGdiArcInternal has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiAngleArc
    table[MIME_SVC_NtGdiAngleArc & 0xFFF] = (SERVICE){(void *)NtGdiAngleArc, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiAngleArc has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPolyDraw
    table[MIME_SVC_NtGdiPolyDraw & 0xFFF] = (SERVICE){(void *)NtGdiPolyDraw, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiPolyDraw has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGradientFill
    table[MIME_SVC_NtGdiGradientFill & 0xFFF] = (SERVICE){(void *)NtGdiGradientFill, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiGradientFill has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiTransparentBlt
    table[MIME_SVC_NtGdiTransparentBlt & 0xFFF] = (SERVICE){(void *)NtGdiTransparentBlt, STACK_ARGS(11), 1, 0};
#else
#warning "NtGdiTransparentBlt has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMaskBlt
    table[MIME_SVC_NtGdiMaskBlt & 0xFFF] = (SERVICE){(void *)NtGdiMaskBlt, STACK_ARGS(13), 1, 0};
#else
#warning "NtGdiMaskBlt has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiComputeXformCoefficients
    table[MIME_SVC_NtGdiComputeXformCoefficients & 0xFFF] = (SERVICE){(void *)NtGdiComputeXformCoefficients, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiComputeXformCoefficients has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiUpdateTransform
    table[MIME_SVC_NtGdiUpdateTransform & 0xFFF] = (SERVICE){(void *)NtGdiUpdateTransform, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiUpdateTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiScaleViewportExtEx
    table[MIME_SVC_NtGdiScaleViewportExtEx & 0xFFF] = (SERVICE){(void *)NtGdiScaleViewportExtEx, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiScaleViewportExtEx has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiScaleWindowExtEx
    table[MIME_SVC_NtGdiScaleWindowExtEx & 0xFFF] = (SERVICE){(void *)NtGdiScaleWindowExtEx, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiScaleWindowExtEx has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCombineTransform
    table[MIME_SVC_NtGdiCombineTransform & 0xFFF] = (SERVICE){(void *)NtGdiCombineTransform, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiCombineTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetDeviceWidth
    table[MIME_SVC_NtGdiGetDeviceWidth & 0xFFF] = (SERVICE){(void *)NtGdiGetDeviceWidth, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiGetDeviceWidth has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMirrorWindowOrg
    table[MIME_SVC_NtGdiMirrorWindowOrg & 0xFFF] = (SERVICE){(void *)NtGdiMirrorWindowOrg, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiMirrorWindowOrg has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPtInRegion
    table[MIME_SVC_NtGdiPtInRegion & 0xFFF] = (SERVICE){(void *)NtGdiPtInRegion, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiPtInRegion has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiRectInRegion
    table[MIME_SVC_NtGdiRectInRegion & 0xFFF] = (SERVICE){(void *)NtGdiRectInRegion, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiRectInRegion has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiRectangle
    table[MIME_SVC_NtGdiRectangle & 0xFFF] = (SERVICE){(void *)NtGdiRectangle, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiRectangle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiRemoveFontMemResourceEx
    table[MIME_SVC_NtGdiRemoveFontMemResourceEx & 0xFFF] = (SERVICE){(void *)NtGdiRemoveFontMemResourceEx, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiRemoveFontMemResourceEx has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiRemoveFontResourceW
    table[MIME_SVC_NtGdiRemoveFontResourceW & 0xFFF] = (SERVICE){(void *)NtGdiRemoveFontResourceW, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiRemoveFontResourceW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiRestoreDC
    table[MIME_SVC_NtGdiRestoreDC & 0xFFF] = (SERVICE){(void *)NtGdiRestoreDC, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiRestoreDC has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiRoundRect
    table[MIME_SVC_NtGdiRoundRect & 0xFFF] = (SERVICE){(void *)NtGdiRoundRect, STACK_ARGS(7), 1, 0};
#else
#warning "NtGdiRoundRect has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSaveDC
    table[MIME_SVC_NtGdiSaveDC & 0xFFF] = (SERVICE){(void *)NtGdiSaveDC, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiSaveDC has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSelectBitmap
    table[MIME_SVC_NtGdiSelectBitmap & 0xFFF] = (SERVICE){(void *)NtGdiSelectBitmap, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSelectBitmap has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSelectBrush
    table[MIME_SVC_NtGdiSelectBrush & 0xFFF] = (SERVICE){(void *)NtGdiSelectBrush, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSelectBrush has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSelectClipPath
    table[MIME_SVC_NtGdiSelectClipPath & 0xFFF] = (SERVICE){(void *)NtGdiSelectClipPath, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSelectClipPath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSelectFont
    table[MIME_SVC_NtGdiSelectFont & 0xFFF] = (SERVICE){(void *)NtGdiSelectFont, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSelectFont has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSelectPen
    table[MIME_SVC_NtGdiSelectPen & 0xFFF] = (SERVICE){(void *)NtGdiSelectPen, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSelectPen has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetBoundsRect
    table[MIME_SVC_NtGdiSetBoundsRect & 0xFFF] = (SERVICE){(void *)NtGdiSetBoundsRect, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSetBoundsRect has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetBitmapBits
    table[MIME_SVC_NtGdiSetBitmapBits & 0xFFF] = (SERVICE){(void *)NtGdiSetBitmapBits, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSetBitmapBits has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetDIBitsToDeviceInternal
    table[MIME_SVC_NtGdiSetDIBitsToDeviceInternal & 0xFFF] = (SERVICE){(void *)NtGdiSetDIBitsToDeviceInternal, STACK_ARGS(16), 1, 0};
#else
#warning "NtGdiSetDIBitsToDeviceInternal has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetMetaRgn
    table[MIME_SVC_NtGdiSetMetaRgn & 0xFFF] = (SERVICE){(void *)NtGdiSetMetaRgn, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiSetMetaRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetMiterLimit
    table[MIME_SVC_NtGdiSetMiterLimit & 0xFFF] = (SERVICE){(void *)NtGdiSetMiterLimit, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSetMiterLimit has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetPixel
    table[MIME_SVC_NtGdiSetPixel & 0xFFF] = (SERVICE){(void *)NtGdiSetPixel, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiSetPixel has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetPixelFormat
    table[MIME_SVC_NtGdiSetPixelFormat & 0xFFF] = (SERVICE){(void *)NtGdiSetPixelFormat, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSetPixelFormat has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetRectRgn
    table[MIME_SVC_NtGdiSetRectRgn & 0xFFF] = (SERVICE){(void *)NtGdiSetRectRgn, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiSetRectRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetViewportOrgEx
    table[MIME_SVC_NtGdiSetViewportOrgEx & 0xFFF] = (SERVICE){(void *)NtGdiSetViewportOrgEx, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiSetViewportOrgEx has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetVirtualResolution
    table[MIME_SVC_NtGdiSetVirtualResolution & 0xFFF] = (SERVICE){(void *)NtGdiSetVirtualResolution, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiSetVirtualResolution has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetSizeDevice
    table[MIME_SVC_NtGdiSetSizeDevice & 0xFFF] = (SERVICE){(void *)NtGdiSetSizeDevice, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSetSizeDevice has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetDeviceCapsAll
    table[MIME_SVC_NtGdiGetDeviceCapsAll & 0xFFF] = (SERVICE){(void *)NtGdiGetDeviceCapsAll, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetDeviceCapsAll has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiConvertMetafileRect
    table[MIME_SVC_NtGdiConvertMetafileRect & 0xFFF] = (SERVICE){(void *)NtGdiConvertMetafileRect, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiConvertMetafileRect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableMouseInPointer
    table[MIME_SVC_NtUserEnableMouseInPointer & 0xFFF] = (SERVICE){(void *)NtUserEnableMouseInPointer, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnableMouseInPointer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsMouseInPointerEnabled
    table[MIME_SVC_NtUserIsMouseInPointerEnabled & 0xFFF] = (SERVICE){(void *)NtUserIsMouseInPointerEnabled, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserIsMouseInPointerEnabled has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetCurrentInputMessageSource
    table[MIME_SVC_NtUserGetCurrentInputMessageSource & 0xFFF] = (SERVICE){(void *)NtUserGetCurrentInputMessageSource, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetCurrentInputMessageSource has no syscall number"
#endif
#ifdef MIME_SVC_NtUserBlockInput
    table[MIME_SVC_NtUserBlockInput & 0xFFF] = (SERVICE){(void *)NtUserBlockInput, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserBlockInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDragDetect
    table[MIME_SVC_NtUserDragDetect & 0xFFF] = (SERVICE){(void *)NtUserDragDetect, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserDragDetect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerInfoList
    table[MIME_SVC_NtUserGetPointerInfoList & 0xFFF] = (SERVICE){(void *)NtUserGetPointerInfoList, STACK_ARGS(8), 1, 0};
#else
#warning "NtUserGetPointerInfoList has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerInputTransform
    table[MIME_SVC_NtUserGetPointerInputTransform & 0xFFF] = (SERVICE){(void *)NtUserGetPointerInputTransform, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetPointerInputTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetMenuContextHelpId
    table[MIME_SVC_NtUserSetMenuContextHelpId & 0xFFF] = (SERVICE){(void *)NtUserSetMenuContextHelpId, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetMenuContextHelpId has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetWindowOrgEx
    table[MIME_SVC_NtGdiSetWindowOrgEx & 0xFFF] = (SERVICE){(void *)NtGdiSetWindowOrgEx, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiSetWindowOrgEx has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiStretchBlt
    table[MIME_SVC_NtGdiStretchBlt & 0xFFF] = (SERVICE){(void *)NtGdiStretchBlt, STACK_ARGS(12), 1, 0};
#else
#warning "NtGdiStretchBlt has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiStretchDIBitsInternal
    table[MIME_SVC_NtGdiStretchDIBitsInternal & 0xFFF] = (SERVICE){(void *)NtGdiStretchDIBitsInternal, STACK_ARGS(16), 1, 0};
#else
#warning "NtGdiStretchDIBitsInternal has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiStrokeAndFillPath
    table[MIME_SVC_NtGdiStrokeAndFillPath & 0xFFF] = (SERVICE){(void *)NtGdiStrokeAndFillPath, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiStrokeAndFillPath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiStrokePath
    table[MIME_SVC_NtGdiStrokePath & 0xFFF] = (SERVICE){(void *)NtGdiStrokePath, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiStrokePath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiTransformPoints
    table[MIME_SVC_NtGdiTransformPoints & 0xFFF] = (SERVICE){(void *)NtGdiTransformPoints, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiTransformPoints has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiWidenPath
    table[MIME_SVC_NtGdiWidenPath & 0xFFF] = (SERVICE){(void *)NtGdiWidenPath, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiWidenPath has no syscall number"
#endif
#ifdef MIME_SVC_NtUserAddClipboardFormatListener
    table[MIME_SVC_NtUserAddClipboardFormatListener & 0xFFF] = (SERVICE){(void *)NtUserAddClipboardFormatListener, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserAddClipboardFormatListener has no syscall number"
#endif
#ifdef MIME_SVC_NtUserAttachThreadInput
    table[MIME_SVC_NtUserAttachThreadInput & 0xFFF] = (SERVICE){(void *)NtUserAttachThreadInput, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserAttachThreadInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserBeginPaint
    table[MIME_SVC_NtUserBeginPaint & 0xFFF] = (SERVICE){(void *)NtUserBeginPaint, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserBeginPaint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserQueryWindow
    table[MIME_SVC_NtUserQueryWindow & 0xFFF] = (SERVICE){(void *)NtUserQueryWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserQueryWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserBuildHwndList
    table[MIME_SVC_NtUserBuildHwndList & 0xFFF] = (SERVICE){(void *)NtUserBuildHwndList, STACK_ARGS(8), 1, 0};
#else
#warning "NtUserBuildHwndList has no syscall number"
#endif
#ifdef MIME_SVC_NtUserBuildNameList
    table[MIME_SVC_NtUserBuildNameList & 0xFFF] = (SERVICE){(void *)NtUserBuildNameList, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserBuildNameList has no syscall number"
#endif
#ifdef MIME_SVC_NtUserBuildPropList
    table[MIME_SVC_NtUserBuildPropList & 0xFFF] = (SERVICE){(void *)NtUserBuildPropList, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserBuildPropList has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCallHwnd
    table[MIME_SVC_NtUserCallHwnd & 0xFFF] = (SERVICE){(void *)NtUserCallHwnd, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserCallHwnd has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCallHwndParam
    table[MIME_SVC_NtUserCallHwndParam & 0xFFF] = (SERVICE){(void *)NtUserCallHwndParam, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserCallHwndParam has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCallNextHookEx
    table[MIME_SVC_NtUserCallNextHookEx & 0xFFF] = (SERVICE){(void *)NtUserCallNextHookEx, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserCallNextHookEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCallNoParam
    table[MIME_SVC_NtUserCallNoParam & 0xFFF] = (SERVICE){(void *)NtUserCallNoParam, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserCallNoParam has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCallOneParam
    table[MIME_SVC_NtUserCallOneParam & 0xFFF] = (SERVICE){(void *)NtUserCallOneParam, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserCallOneParam has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCallTwoParam
    table[MIME_SVC_NtUserCallTwoParam & 0xFFF] = (SERVICE){(void *)NtUserCallTwoParam, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserCallTwoParam has no syscall number"
#endif
#ifdef MIME_SVC_NtUserChangeClipboardChain
    table[MIME_SVC_NtUserChangeClipboardChain & 0xFFF] = (SERVICE){(void *)NtUserChangeClipboardChain, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserChangeClipboardChain has no syscall number"
#endif
#ifdef MIME_SVC_NtUserChangeDisplaySettings
    table[MIME_SVC_NtUserChangeDisplaySettings & 0xFFF] = (SERVICE){(void *)NtUserChangeDisplaySettings, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserChangeDisplaySettings has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCheckMenuItem
    table[MIME_SVC_NtUserCheckMenuItem & 0xFFF] = (SERVICE){(void *)NtUserCheckMenuItem, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserCheckMenuItem has no syscall number"
#endif
#ifdef MIME_SVC_NtUserClearWindowState
    table[MIME_SVC_NtUserClearWindowState & 0xFFF] = (SERVICE){(void *)NtUserClearWindowState, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserClearWindowState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserClipCursor
    table[MIME_SVC_NtUserClipCursor & 0xFFF] = (SERVICE){(void *)NtUserClipCursor, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserClipCursor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCloseClipboard
    table[MIME_SVC_NtUserCloseClipboard & 0xFFF] = (SERVICE){(void *)NtUserCloseClipboard, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserCloseClipboard has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCloseDesktop
    table[MIME_SVC_NtUserCloseDesktop & 0xFFF] = (SERVICE){(void *)NtUserCloseDesktop, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserCloseDesktop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCloseWindowStation
    table[MIME_SVC_NtUserCloseWindowStation & 0xFFF] = (SERVICE){(void *)NtUserCloseWindowStation, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserCloseWindowStation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCountClipboardFormats
    table[MIME_SVC_NtUserCountClipboardFormats & 0xFFF] = (SERVICE){(void *)NtUserCountClipboardFormats, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserCountClipboardFormats has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateColorSpace
    table[MIME_SVC_NtGdiCreateColorSpace & 0xFFF] = (SERVICE){(void *)NtGdiCreateColorSpace, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiCreateColorSpace has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDeleteColorSpace
    table[MIME_SVC_NtGdiDeleteColorSpace & 0xFFF] = (SERVICE){(void *)NtGdiDeleteColorSpace, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDeleteColorSpace has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetColorSpace
    table[MIME_SVC_NtGdiSetColorSpace & 0xFFF] = (SERVICE){(void *)NtGdiSetColorSpace, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSetColorSpace has no syscall number"
#endif
#ifdef MIME_SVC_NtUserConvertMemHandle
    table[MIME_SVC_NtUserConvertMemHandle & 0xFFF] = (SERVICE){(void *)NtUserConvertMemHandle, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserConvertMemHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateLocalMemHandle
    table[MIME_SVC_NtUserCreateLocalMemHandle & 0xFFF] = (SERVICE){(void *)NtUserCreateLocalMemHandle, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserCreateLocalMemHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateDesktopEx
    table[MIME_SVC_NtUserCreateDesktopEx & 0xFFF] = (SERVICE){(void *)NtUserCreateDesktopEx, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserCreateDesktopEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateMenu
    table[MIME_SVC_NtUserCreateMenu & 0xFFF] = (SERVICE){(void *)NtUserCreateMenu, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserCreateMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreatePopupMenu
    table[MIME_SVC_NtUserCreatePopupMenu & 0xFFF] = (SERVICE){(void *)NtUserCreatePopupMenu, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserCreatePopupMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateWindowEx
    table[MIME_SVC_NtUserCreateWindowEx & 0xFFF] = (SERVICE){(void *)NtUserCreateWindowEx, STACK_ARGS(17), 1, 0};
#else
#warning "NtUserCreateWindowEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateWindowStation
    table[MIME_SVC_NtUserCreateWindowStation & 0xFFF] = (SERVICE){(void *)NtUserCreateWindowStation, STACK_ARGS(7), 1, 0};
#else
#warning "NtUserCreateWindowStation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateWindowStationEx
    table[MIME_SVC_NtUserCreateWindowStationEx & 0xFFF] = (SERVICE){(void *)NtUserCreateWindowStationEx, STACK_ARGS(7), 1, 0};
#else
#warning "NtUserCreateWindowStationEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDefSetText
    table[MIME_SVC_NtUserDefSetText & 0xFFF] = (SERVICE){(void *)NtUserDefSetText, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserDefSetText has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDeferWindowDpiChanges
    table[MIME_SVC_NtUserDeferWindowDpiChanges & 0xFFF] = (SERVICE){(void *)NtUserDeferWindowDpiChanges, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDeferWindowDpiChanges has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDeleteMenu
    table[MIME_SVC_NtUserDeleteMenu & 0xFFF] = (SERVICE){(void *)NtUserDeleteMenu, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserDeleteMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDestroyCursor
    table[MIME_SVC_NtUserDestroyCursor & 0xFFF] = (SERVICE){(void *)NtUserDestroyCursor, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserDestroyCursor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDestroyMenu
    table[MIME_SVC_NtUserDestroyMenu & 0xFFF] = (SERVICE){(void *)NtUserDestroyMenu, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDestroyMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDestroyWindow
    table[MIME_SVC_NtUserDestroyWindow & 0xFFF] = (SERVICE){(void *)NtUserDestroyWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDestroyWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDispatchMessage
    table[MIME_SVC_NtUserDispatchMessage & 0xFFF] = (SERVICE){(void *)NtUserDispatchMessage, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDispatchMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDrawIconEx
    table[MIME_SVC_NtUserDrawIconEx & 0xFFF] = (SERVICE){(void *)NtUserDrawIconEx, STACK_ARGS(11), 1, 0};
#else
#warning "NtUserDrawIconEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDrawMenuBar
    table[MIME_SVC_NtUserDrawMenuBar & 0xFFF] = (SERVICE){(void *)NtUserDrawMenuBar, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDrawMenuBar has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEmptyClipboard
    table[MIME_SVC_NtUserEmptyClipboard & 0xFFF] = (SERVICE){(void *)NtUserEmptyClipboard, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserEmptyClipboard has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableChildWindowDpiMessage
    table[MIME_SVC_NtUserEnableChildWindowDpiMessage & 0xFFF] = (SERVICE){(void *)NtUserEnableChildWindowDpiMessage, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserEnableChildWindowDpiMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableMenuItem
    table[MIME_SVC_NtUserEnableMenuItem & 0xFFF] = (SERVICE){(void *)NtUserEnableMenuItem, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserEnableMenuItem has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableWindow
    table[MIME_SVC_NtUserEnableWindow & 0xFFF] = (SERVICE){(void *)NtUserEnableWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserEnableWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEndMenu
    table[MIME_SVC_NtUserEndMenu & 0xFFF] = (SERVICE){(void *)NtUserEndMenu, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserEndMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserTrackPopupMenuEx
    table[MIME_SVC_NtUserTrackPopupMenuEx & 0xFFF] = (SERVICE){(void *)NtUserTrackPopupMenuEx, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserTrackPopupMenuEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetMenuBarInfo
    table[MIME_SVC_NtUserGetMenuBarInfo & 0xFFF] = (SERVICE){(void *)NtUserGetMenuBarInfo, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetMenuBarInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetMenuItemRect
    table[MIME_SVC_NtUserGetMenuItemRect & 0xFFF] = (SERVICE){(void *)NtUserGetMenuItemRect, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetMenuItemRect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMenuItemFromPoint
    table[MIME_SVC_NtUserMenuItemFromPoint & 0xFFF] = (SERVICE){(void *)NtUserMenuItemFromPoint, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserMenuItemFromPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserHiliteMenuItem
    table[MIME_SVC_NtUserHiliteMenuItem & 0xFFF] = (SERVICE){(void *)NtUserHiliteMenuItem, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserHiliteMenuItem has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetMenuFlagRtoL
    table[MIME_SVC_NtUserSetMenuFlagRtoL & 0xFFF] = (SERVICE){(void *)NtUserSetMenuFlagRtoL, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetMenuFlagRtoL has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMNDragOver
    table[MIME_SVC_NtUserMNDragOver & 0xFFF] = (SERVICE){(void *)NtUserMNDragOver, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserMNDragOver has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMNDragLeave
    table[MIME_SVC_NtUserMNDragLeave & 0xFFF] = (SERVICE){(void *)NtUserMNDragLeave, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserMNDragLeave has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEndPaint
    table[MIME_SVC_NtUserEndPaint & 0xFFF] = (SERVICE){(void *)NtUserEndPaint, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserEndPaint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnumClipboardFormats
    table[MIME_SVC_NtUserEnumClipboardFormats & 0xFFF] = (SERVICE){(void *)NtUserEnumClipboardFormats, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnumClipboardFormats has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInternalGetWindowIcon
    table[MIME_SVC_NtUserInternalGetWindowIcon & 0xFFF] = (SERVICE){(void *)NtUserInternalGetWindowIcon, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserInternalGetWindowIcon has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDpiForCurrentProcess
    table[MIME_SVC_NtUserGetDpiForCurrentProcess & 0xFFF] = (SERVICE){(void *)NtUserGetDpiForCurrentProcess, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetDpiForCurrentProcess has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLoadUserApiHook
    table[MIME_SVC_NtUserLoadUserApiHook & 0xFFF] = (SERVICE){(void *)NtUserLoadUserApiHook, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserLoadUserApiHook has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnumDisplayDevices
    table[MIME_SVC_NtUserEnumDisplayDevices & 0xFFF] = (SERVICE){(void *)NtUserEnumDisplayDevices, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserEnumDisplayDevices has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnumDisplaySettings
    table[MIME_SVC_NtUserEnumDisplaySettings & 0xFFF] = (SERVICE){(void *)NtUserEnumDisplaySettings, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserEnumDisplaySettings has no syscall number"
#endif
#ifdef MIME_SVC_NtUserAllowSetForegroundWindow
    table[MIME_SVC_NtUserAllowSetForegroundWindow & 0xFFF] = (SERVICE){(void *)NtUserAllowSetForegroundWindow, STACK_ARGS(1), 1, 0};
#endif
#ifdef MIME_SVC_NtUserLockSetForegroundWindow
    table[MIME_SVC_NtUserLockSetForegroundWindow & 0xFFF] = (SERVICE){(void *)NtUserLockSetForegroundWindow, STACK_ARGS(1), 1, 0};
#endif
#ifdef MIME_SVC_NtUserSetForegroundWindow
    table[MIME_SVC_NtUserSetForegroundWindow & 0xFFF] = (SERVICE){(void *)NtUserSetForegroundWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetForegroundWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserWindowFromPoint
    table[MIME_SVC_NtUserWindowFromPoint & 0xFFF] = (SERVICE){(void *)NtUserWindowFromPoint, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserWindowFromPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMapVirtualKeyEx
    table[MIME_SVC_NtUserMapVirtualKeyEx & 0xFFF] = (SERVICE){(void *)NtUserMapVirtualKeyEx, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserMapVirtualKeyEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserToUnicodeEx
    table[MIME_SVC_NtUserToUnicodeEx & 0xFFF] = (SERVICE){(void *)NtUserToUnicodeEx, STACK_ARGS(7), 1, 0};
#else
#warning "NtUserToUnicodeEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserVkKeyScanEx
    table[MIME_SVC_NtUserVkKeyScanEx & 0xFFF] = (SERVICE){(void *)NtUserVkKeyScanEx, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserVkKeyScanEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetKeyNameText
    table[MIME_SVC_NtUserGetKeyNameText & 0xFFF] = (SERVICE){(void *)NtUserGetKeyNameText, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetKeyNameText has no syscall number"
#endif
#ifdef MIME_SVC_NtUserActivateKeyboardLayout
    table[MIME_SVC_NtUserActivateKeyboardLayout & 0xFFF] = (SERVICE){(void *)NtUserActivateKeyboardLayout, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserActivateKeyboardLayout has no syscall number"
#endif
#ifdef MIME_SVC_NtUserBitBltSysBmp
    table[MIME_SVC_NtUserBitBltSysBmp & 0xFFF] = (SERVICE){(void *)NtUserBitBltSysBmp, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserBitBltSysBmp has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetOemBitmapSize
    table[MIME_SVC_NtUserGetOemBitmapSize & 0xFFF] = (SERVICE){(void *)NtUserGetOemBitmapSize, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetOemBitmapSize has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnumDisplayMonitors
    table[MIME_SVC_NtUserEnumDisplayMonitors & 0xFFF] = (SERVICE){(void *)NtUserEnumDisplayMonitors, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserEnumDisplayMonitors has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetHDevName
    table[MIME_SVC_NtUserGetHDevName & 0xFFF] = (SERVICE){(void *)NtUserGetHDevName, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetHDevName has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDpiForMonitor
    table[MIME_SVC_NtUserGetDpiForMonitor & 0xFFF] = (SERVICE){(void *)NtUserGetDpiForMonitor, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetDpiForMonitor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetAutoRotationState
    table[MIME_SVC_NtUserGetAutoRotationState & 0xFFF] = (SERVICE){(void *)NtUserGetAutoRotationState, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetAutoRotationState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDisplayAutoRotationPreferences
    table[MIME_SVC_NtUserGetDisplayAutoRotationPreferences & 0xFFF] = (SERVICE){(void *)NtUserGetDisplayAutoRotationPreferences, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetDisplayAutoRotationPreferences has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetDisplayAutoRotationPreferences
    table[MIME_SVC_NtUserSetDisplayAutoRotationPreferences & 0xFFF] = (SERVICE){(void *)NtUserSetDisplayAutoRotationPreferences, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetDisplayAutoRotationPreferences has no syscall number"
#endif
#ifdef MIME_SVC_NtUserWindowFromDC
    table[MIME_SVC_NtUserWindowFromDC & 0xFFF] = (SERVICE){(void *)NtUserWindowFromDC, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserWindowFromDC has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProcessDpiAwarenessContext
    table[MIME_SVC_NtUserSetProcessDpiAwarenessContext & 0xFFF] = (SERVICE){(void *)NtUserSetProcessDpiAwarenessContext, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetProcessDpiAwarenessContext has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetProcessDpiAwarenessContext
    table[MIME_SVC_NtUserGetProcessDpiAwarenessContext & 0xFFF] = (SERVICE){(void *)NtUserGetProcessDpiAwarenessContext, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetProcessDpiAwarenessContext has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetSystemDpiForProcess
    table[MIME_SVC_NtUserGetSystemDpiForProcess & 0xFFF] = (SERVICE){(void *)NtUserGetSystemDpiForProcess, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetSystemDpiForProcess has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDisplayConfigBufferSizes
    table[MIME_SVC_NtUserGetDisplayConfigBufferSizes & 0xFFF] = (SERVICE){(void *)NtUserGetDisplayConfigBufferSizes, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetDisplayConfigBufferSizes has no syscall number"
#endif
#ifdef MIME_SVC_NtUserQueryDisplayConfig
    table[MIME_SVC_NtUserQueryDisplayConfig & 0xFFF] = (SERVICE){(void *)NtUserQueryDisplayConfig, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserQueryDisplayConfig has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDisplayConfigGetDeviceInfo
    table[MIME_SVC_NtUserDisplayConfigGetDeviceInfo & 0xFFF] = (SERVICE){(void *)NtUserDisplayConfigGetDeviceInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDisplayConfigGetDeviceInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserFindWindowEx
    table[MIME_SVC_NtUserFindWindowEx & 0xFFF] = (SERVICE){(void *)NtUserFindWindowEx, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserFindWindowEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserForceWindowToDpiForTest
    table[MIME_SVC_NtUserForceWindowToDpiForTest & 0xFFF] = (SERVICE){(void *)NtUserForceWindowToDpiForTest, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserForceWindowToDpiForTest has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetAncestor
    table[MIME_SVC_NtUserGetAncestor & 0xFFF] = (SERVICE){(void *)NtUserGetAncestor, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetAncestor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowContextHelpId
    table[MIME_SVC_NtUserSetWindowContextHelpId & 0xFFF] = (SERVICE){(void *)NtUserSetWindowContextHelpId, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetWindowContextHelpId has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowContextHelpId
    table[MIME_SVC_NtUserGetWindowContextHelpId & 0xFFF] = (SERVICE){(void *)NtUserGetWindowContextHelpId, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetWindowContextHelpId has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowWord
    table[MIME_SVC_NtUserSetWindowWord & 0xFFF] = (SERVICE){(void *)NtUserSetWindowWord, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetWindowWord has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMapDesktopObject
    table[MIME_SVC_NtUserMapDesktopObject & 0xFFF] = (SERVICE){(void *)NtUserMapDesktopObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserMapDesktopObject has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetAsyncKeyState
    table[MIME_SVC_NtUserGetAsyncKeyState & 0xFFF] = (SERVICE){(void *)NtUserGetAsyncKeyState, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetAsyncKeyState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetClassInfoEx
    table[MIME_SVC_NtUserGetClassInfoEx & 0xFFF] = (SERVICE){(void *)NtUserGetClassInfoEx, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserGetClassInfoEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetProcessDefaultLayout
    table[MIME_SVC_NtUserGetProcessDefaultLayout & 0xFFF] = (SERVICE){(void *)NtUserGetProcessDefaultLayout, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetProcessDefaultLayout has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProcessDefaultLayout
    table[MIME_SVC_NtUserSetProcessDefaultLayout & 0xFFF] = (SERVICE){(void *)NtUserSetProcessDefaultLayout, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetProcessDefaultLayout has no syscall number"
#endif
#ifdef MIME_SVC_NtUserScrollDC
    table[MIME_SVC_NtUserScrollDC & 0xFFF] = (SERVICE){(void *)NtUserScrollDC, STACK_ARGS(7), 1, 0};
#else
#warning "NtUserScrollDC has no syscall number"
#endif
#ifdef MIME_SVC_NtUserScrollWindowEx
    table[MIME_SVC_NtUserScrollWindowEx & 0xFFF] = (SERVICE){(void *)NtUserScrollWindowEx, STACK_ARGS(8), 1, 0};
#else
#warning "NtUserScrollWindowEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserExcludeUpdateRgn
    table[MIME_SVC_NtUserExcludeUpdateRgn & 0xFFF] = (SERVICE){(void *)NtUserExcludeUpdateRgn, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserExcludeUpdateRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterShellHookWindow
    table[MIME_SVC_NtUserRegisterShellHookWindow & 0xFFF] = (SERVICE){(void *)NtUserRegisterShellHookWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRegisterShellHookWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDeregisterShellHookWindow
    table[MIME_SVC_NtUserDeregisterShellHookWindow & 0xFFF] = (SERVICE){(void *)NtUserDeregisterShellHookWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDeregisterShellHookWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPlgBlt
    table[MIME_SVC_NtGdiPlgBlt & 0xFFF] = (SERVICE){(void *)NtGdiPlgBlt, STACK_ARGS(11), 1, 0};
#else
#warning "NtGdiPlgBlt has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPhysicalToLogicalPoint
    table[MIME_SVC_NtUserPhysicalToLogicalPoint & 0xFFF] = (SERVICE){(void *)NtUserPhysicalToLogicalPoint, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserPhysicalToLogicalPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLogicalToPhysicalPoint
    table[MIME_SVC_NtUserLogicalToPhysicalPoint & 0xFFF] = (SERVICE){(void *)NtUserLogicalToPhysicalPoint, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserLogicalToPhysicalPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetGestureConfig
    table[MIME_SVC_NtUserSetGestureConfig & 0xFFF] = (SERVICE){(void *)NtUserSetGestureConfig, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserSetGestureConfig has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerDeviceRects
    table[MIME_SVC_NtUserGetPointerDeviceRects & 0xFFF] = (SERVICE){(void *)NtUserGetPointerDeviceRects, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetPointerDeviceRects has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetIcmMode
    table[MIME_SVC_NtGdiSetIcmMode & 0xFFF] = (SERVICE){(void *)NtGdiSetIcmMode, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSetIcmMode has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetMonitorID
    table[MIME_SVC_NtGdiGetMonitorID & 0xFFF] = (SERVICE){(void *)NtGdiGetMonitorID, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetMonitorID has no syscall number"
#endif
#ifdef MIME_SVC_NtUserFlashWindowEx
    table[MIME_SVC_NtUserFlashWindowEx & 0xFFF] = (SERVICE){(void *)NtUserFlashWindowEx, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserFlashWindowEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetCPD
    table[MIME_SVC_NtUserGetCPD & 0xFFF] = (SERVICE){(void *)NtUserGetCPD, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetCPD has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetClassName
    table[MIME_SVC_NtUserGetClassName & 0xFFF] = (SERVICE){(void *)NtUserGetClassName, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetClassName has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetClipCursor
    table[MIME_SVC_NtUserGetClipCursor & 0xFFF] = (SERVICE){(void *)NtUserGetClipCursor, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetClipCursor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetComboBoxInfo
    table[MIME_SVC_NtUserGetComboBoxInfo & 0xFFF] = (SERVICE){(void *)NtUserGetComboBoxInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetComboBoxInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetClipboardData
    table[MIME_SVC_NtUserGetClipboardData & 0xFFF] = (SERVICE){(void *)NtUserGetClipboardData, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetClipboardData has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetClipboardFormatName
    table[MIME_SVC_NtUserGetClipboardFormatName & 0xFFF] = (SERVICE){(void *)NtUserGetClipboardFormatName, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetClipboardFormatName has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetClipboardOwner
    table[MIME_SVC_NtUserGetClipboardOwner & 0xFFF] = (SERVICE){(void *)NtUserGetClipboardOwner, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetClipboardOwner has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetClipboardSequenceNumber
    table[MIME_SVC_NtUserGetClipboardSequenceNumber & 0xFFF] = (SERVICE){(void *)NtUserGetClipboardSequenceNumber, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetClipboardSequenceNumber has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetClipboardViewer
    table[MIME_SVC_NtUserGetClipboardViewer & 0xFFF] = (SERVICE){(void *)NtUserGetClipboardViewer, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetClipboardViewer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetCursorInfo
    table[MIME_SVC_NtUserGetCursorInfo & 0xFFF] = (SERVICE){(void *)NtUserGetCursorInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetCursorInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetCursorPos
    table[MIME_SVC_NtUserGetCursorPos & 0xFFF] = (SERVICE){(void *)NtUserGetCursorPos, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetCursorPos has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDC
    table[MIME_SVC_NtUserGetDC & 0xFFF] = (SERVICE){(void *)NtUserGetDC, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetDC has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDCEx
    table[MIME_SVC_NtUserGetDCEx & 0xFFF] = (SERVICE){(void *)NtUserGetDCEx, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetDCEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetForegroundWindow
    table[MIME_SVC_NtUserGetForegroundWindow & 0xFFF] = (SERVICE){(void *)NtUserGetForegroundWindow, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetForegroundWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetGUIThreadInfo
    table[MIME_SVC_NtUserGetGUIThreadInfo & 0xFFF] = (SERVICE){(void *)NtUserGetGUIThreadInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetGUIThreadInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetGuiResources
    table[MIME_SVC_NtUserGetGuiResources & 0xFFF] = (SERVICE){(void *)NtUserGetGuiResources, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetGuiResources has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetIconInfo
    table[MIME_SVC_NtUserGetIconInfo & 0xFFF] = (SERVICE){(void *)NtUserGetIconInfo, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserGetIconInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetKeyState
    table[MIME_SVC_NtUserGetKeyState & 0xFFF] = (SERVICE){(void *)NtUserGetKeyState, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetKeyState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetQueueStatus
    table[MIME_SVC_NtUserGetQueueStatus & 0xFFF] = (SERVICE){(void *)NtUserGetQueueStatus, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetQueueStatus has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetQueueStatusReadonly
    table[MIME_SVC_NtUserGetQueueStatusReadonly & 0xFFF] = (SERVICE){(void *)NtUserGetQueueStatusReadonly, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetQueueStatusReadonly has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetKeyboardState
    table[MIME_SVC_NtUserGetKeyboardState & 0xFFF] = (SERVICE){(void *)NtUserGetKeyboardState, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetKeyboardState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetLayeredWindowAttributes
    table[MIME_SVC_NtUserGetLayeredWindowAttributes & 0xFFF] = (SERVICE){(void *)NtUserGetLayeredWindowAttributes, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetLayeredWindowAttributes has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetMessage
    table[MIME_SVC_NtUserGetMessage & 0xFFF] = (SERVICE){(void *)NtUserGetMessage, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetMessagePos
    table[MIME_SVC_NtUserGetMessagePos & 0xFFF] = (SERVICE){(void *)NtUserGetMessagePos, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetMessagePos has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetObjectInformation
    table[MIME_SVC_NtUserGetObjectInformation & 0xFFF] = (SERVICE){(void *)NtUserGetObjectInformation, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserGetObjectInformation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetOpenClipboardWindow
    table[MIME_SVC_NtUserGetOpenClipboardWindow & 0xFFF] = (SERVICE){(void *)NtUserGetOpenClipboardWindow, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetOpenClipboardWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetProcessWindowStation
    table[MIME_SVC_NtUserGetProcessWindowStation & 0xFFF] = (SERVICE){(void *)NtUserGetProcessWindowStation, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetProcessWindowStation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetProp2
    table[MIME_SVC_NtUserGetProp2 & 0xFFF] = (SERVICE){(void *)NtUserGetProp2, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetProp2 has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetProp
    table[MIME_SVC_NtUserGetProp & 0xFFF] = (SERVICE){(void *)NtUserGetProp, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetProp has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetRawInputBuffer
    table[MIME_SVC_NtUserGetRawInputBuffer & 0xFFF] = (SERVICE){(void *)NtUserGetRawInputBuffer, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetRawInputBuffer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetRawInputData
    table[MIME_SVC_NtUserGetRawInputData & 0xFFF] = (SERVICE){(void *)NtUserGetRawInputData, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserGetRawInputData has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetRawInputDeviceInfo
    table[MIME_SVC_NtUserGetRawInputDeviceInfo & 0xFFF] = (SERVICE){(void *)NtUserGetRawInputDeviceInfo, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetRawInputDeviceInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetRawInputDeviceList
    table[MIME_SVC_NtUserGetRawInputDeviceList & 0xFFF] = (SERVICE){(void *)NtUserGetRawInputDeviceList, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetRawInputDeviceList has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetRegisteredRawInputDevices
    table[MIME_SVC_NtUserGetRegisteredRawInputDevices & 0xFFF] = (SERVICE){(void *)NtUserGetRegisteredRawInputDevices, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetRegisteredRawInputDevices has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetSystemMenu
    table[MIME_SVC_NtUserGetSystemMenu & 0xFFF] = (SERVICE){(void *)NtUserGetSystemMenu, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetSystemMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetThreadDesktop
    table[MIME_SVC_NtUserGetThreadDesktop & 0xFFF] = (SERVICE){(void *)NtUserGetThreadDesktop, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetThreadDesktop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetThreadState
    table[MIME_SVC_NtUserGetThreadState & 0xFFF] = (SERVICE){(void *)NtUserGetThreadState, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetThreadState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetUpdateRect
    table[MIME_SVC_NtUserGetUpdateRect & 0xFFF] = (SERVICE){(void *)NtUserGetUpdateRect, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetUpdateRect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetUpdateRgn
    table[MIME_SVC_NtUserGetUpdateRgn & 0xFFF] = (SERVICE){(void *)NtUserGetUpdateRgn, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetUpdateRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetUpdatedClipboardFormats
    table[MIME_SVC_NtUserGetUpdatedClipboardFormats & 0xFFF] = (SERVICE){(void *)NtUserGetUpdatedClipboardFormats, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetUpdatedClipboardFormats has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowDC
    table[MIME_SVC_NtUserGetWindowDC & 0xFFF] = (SERVICE){(void *)NtUserGetWindowDC, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetWindowDC has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowPlacement
    table[MIME_SVC_NtUserGetWindowPlacement & 0xFFF] = (SERVICE){(void *)NtUserGetWindowPlacement, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetWindowPlacement has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowRgnEx
    table[MIME_SVC_NtUserGetWindowRgnEx & 0xFFF] = (SERVICE){(void *)NtUserGetWindowRgnEx, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetWindowRgnEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInitializeClientPfnArrays
    table[MIME_SVC_NtUserInitializeClientPfnArrays & 0xFFF] = (SERVICE){(void *)NtUserInitializeClientPfnArrays, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserInitializeClientPfnArrays has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnsureDpiDepSysMetCacheForPlateau
    table[MIME_SVC_NtUserEnsureDpiDepSysMetCacheForPlateau & 0xFFF] = (SERVICE){(void *)NtUserEnsureDpiDepSysMetCacheForPlateau, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnsureDpiDepSysMetCacheForPlateau has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEnsureDpiDepDefaultGuiFontForPlateau
    table[MIME_SVC_NtGdiEnsureDpiDepDefaultGuiFontForPlateau & 0xFFF] = (SERVICE){(void *)NtGdiEnsureDpiDepDefaultGuiFontForPlateau, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEnsureDpiDepDefaultGuiFontForPlateau has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetSysColors
    table[MIME_SVC_NtUserSetSysColors & 0xFFF] = (SERVICE){(void *)NtUserSetSysColors, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetSysColors has no syscall number"
#endif
#ifdef MIME_SVC_NtUserAlterWindowStyle
    table[MIME_SVC_NtUserAlterWindowStyle & 0xFFF] = (SERVICE){(void *)NtUserAlterWindowStyle, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserAlterWindowStyle has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInheritWindowMonitor
    table[MIME_SVC_NtUserInheritWindowMonitor & 0xFFF] = (SERVICE){(void *)NtUserInheritWindowMonitor, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserInheritWindowMonitor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInternalGetWindowText
    table[MIME_SVC_NtUserInternalGetWindowText & 0xFFF] = (SERVICE){(void *)NtUserInternalGetWindowText, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserInternalGetWindowText has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInvalidateRect
    table[MIME_SVC_NtUserInvalidateRect & 0xFFF] = (SERVICE){(void *)NtUserInvalidateRect, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserInvalidateRect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsChildWindowDpiMessageEnabled
    table[MIME_SVC_NtUserIsChildWindowDpiMessageEnabled & 0xFFF] = (SERVICE){(void *)NtUserIsChildWindowDpiMessageEnabled, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserIsChildWindowDpiMessageEnabled has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsClipboardFormatAvailable
    table[MIME_SVC_NtUserIsClipboardFormatAvailable & 0xFFF] = (SERVICE){(void *)NtUserIsClipboardFormatAvailable, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserIsClipboardFormatAvailable has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsTouchWindow
    table[MIME_SVC_NtUserIsTouchWindow & 0xFFF] = (SERVICE){(void *)NtUserIsTouchWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserIsTouchWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsWindowBroadcastingDpiToChildren
    table[MIME_SVC_NtUserIsWindowBroadcastingDpiToChildren & 0xFFF] = (SERVICE){(void *)NtUserIsWindowBroadcastingDpiToChildren, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserIsWindowBroadcastingDpiToChildren has no syscall number"
#endif
#ifdef MIME_SVC_NtUserKillTimer
    table[MIME_SVC_NtUserKillTimer & 0xFFF] = (SERVICE){(void *)NtUserKillTimer, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserKillTimer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMessageBeep
    table[MIME_SVC_NtUserMessageBeep & 0xFFF] = (SERVICE){(void *)NtUserMessageBeep, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserMessageBeep has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMessageCall
    table[MIME_SVC_NtUserMessageCall & 0xFFF] = (SERVICE){(void *)NtUserMessageCall, STACK_ARGS(7), 1, 0};
#else
#warning "NtUserMessageCall has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMimeCallMenu
    table[MIME_SVC_NtUserMimeCallMenu & 0xFFF] = (SERVICE){(void *)NtUserMimeCallMenu, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserMimeCallMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMimeCapture
    table[MIME_SVC_NtUserMimeCapture & 0xFFF] = (SERVICE){(void *)NtUserMimeCapture, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserMimeCapture has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMimeDnd
    table[MIME_SVC_NtUserMimeDnd & 0xFFF] = (SERVICE){(void *)NtUserMimeDnd, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserMimeDnd has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMimeDndData
    table[MIME_SVC_NtUserMimeDndData & 0xFFF] = (SERVICE){(void *)NtUserMimeDndData, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserMimeDndData has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMimeDndProvide
    table[MIME_SVC_NtUserMimeDndProvide & 0xFFF] = (SERVICE){(void *)NtUserMimeDndProvide, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserMimeDndProvide has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMimeExitWindows
    table[MIME_SVC_NtUserMimeExitWindows & 0xFFF] = (SERVICE){(void *)NtUserMimeExitWindows, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserMimeExitWindows has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMimeGetMenuItemInfo
    table[MIME_SVC_NtUserMimeGetMenuItemInfo & 0xFFF] = (SERVICE){(void *)NtUserMimeGetMenuItemInfo, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserMimeGetMenuItemInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMimeIme
    table[MIME_SVC_NtUserMimeIme & 0xFFF] = (SERVICE){(void *)NtUserMimeIme, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserMimeIme has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMimeShell
    table[MIME_SVC_NtUserMimeShell & 0xFFF] = (SERVICE){(void *)NtUserMimeShell, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserMimeShell has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMimeTray
    table[MIME_SVC_NtUserMimeTray & 0xFFF] = (SERVICE){(void *)NtUserMimeTray, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserMimeTray has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMsgWaitForMultipleObjectsEx
    table[MIME_SVC_NtUserMsgWaitForMultipleObjectsEx & 0xFFF] = (SERVICE){(void *)NtUserMsgWaitForMultipleObjectsEx, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserMsgWaitForMultipleObjectsEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserOpenClipboard
    table[MIME_SVC_NtUserOpenClipboard & 0xFFF] = (SERVICE){(void *)NtUserOpenClipboard, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserOpenClipboard has no syscall number"
#endif
#ifdef MIME_SVC_NtUserOpenDesktop
    table[MIME_SVC_NtUserOpenDesktop & 0xFFF] = (SERVICE){(void *)NtUserOpenDesktop, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserOpenDesktop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserOpenInputDesktop
    table[MIME_SVC_NtUserOpenInputDesktop & 0xFFF] = (SERVICE){(void *)NtUserOpenInputDesktop, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserOpenInputDesktop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserOpenWindowStation
    table[MIME_SVC_NtUserOpenWindowStation & 0xFFF] = (SERVICE){(void *)NtUserOpenWindowStation, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserOpenWindowStation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPeekMessage
    table[MIME_SVC_NtUserPeekMessage & 0xFFF] = (SERVICE){(void *)NtUserPeekMessage, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserPeekMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPostMessage
    table[MIME_SVC_NtUserPostMessage & 0xFFF] = (SERVICE){(void *)NtUserPostMessage, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserPostMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPostThreadMessage
    table[MIME_SVC_NtUserPostThreadMessage & 0xFFF] = (SERVICE){(void *)NtUserPostThreadMessage, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserPostThreadMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPrepareForLogoff
    table[MIME_SVC_NtUserPrepareForLogoff & 0xFFF] = (SERVICE){(void *)NtUserPrepareForLogoff, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserPrepareForLogoff has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRedrawWindow
    table[MIME_SVC_NtUserRedrawWindow & 0xFFF] = (SERVICE){(void *)NtUserRedrawWindow, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserRedrawWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterClassExWOW
    table[MIME_SVC_NtUserRegisterClassExWOW & 0xFFF] = (SERVICE){(void *)NtUserRegisterClassExWOW, STACK_ARGS(7), 1, 0};
#else
#warning "NtUserRegisterClassExWOW has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterRawInputDevices
    table[MIME_SVC_NtUserRegisterRawInputDevices & 0xFFF] = (SERVICE){(void *)NtUserRegisterRawInputDevices, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserRegisterRawInputDevices has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterWindowMessage
    table[MIME_SVC_NtUserRegisterWindowMessage & 0xFFF] = (SERVICE){(void *)NtUserRegisterWindowMessage, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRegisterWindowMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserReleaseCapture
    table[MIME_SVC_NtUserReleaseCapture & 0xFFF] = (SERVICE){(void *)NtUserReleaseCapture, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserReleaseCapture has no syscall number"
#endif
#ifdef MIME_SVC_NtUserReleaseDC
    table[MIME_SVC_NtUserReleaseDC & 0xFFF] = (SERVICE){(void *)NtUserReleaseDC, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserReleaseDC has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoveClipboardFormatListener
    table[MIME_SVC_NtUserRemoveClipboardFormatListener & 0xFFF] = (SERVICE){(void *)NtUserRemoveClipboardFormatListener, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRemoveClipboardFormatListener has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoveMenu
    table[MIME_SVC_NtUserRemoveMenu & 0xFFF] = (SERVICE){(void *)NtUserRemoveMenu, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserRemoveMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoveProp
    table[MIME_SVC_NtUserRemoveProp & 0xFFF] = (SERVICE){(void *)NtUserRemoveProp, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRemoveProp has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRestoreWindowDpiChanges
    table[MIME_SVC_NtUserRestoreWindowDpiChanges & 0xFFF] = (SERVICE){(void *)NtUserRestoreWindowDpiChanges, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRestoreWindowDpiChanges has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSendInput
    table[MIME_SVC_NtUserSendInput & 0xFFF] = (SERVICE){(void *)NtUserSendInput, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSendInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetActiveWindow
    table[MIME_SVC_NtUserSetActiveWindow & 0xFFF] = (SERVICE){(void *)NtUserSetActiveWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetActiveWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCapture
    table[MIME_SVC_NtUserSetCapture & 0xFFF] = (SERVICE){(void *)NtUserSetCapture, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetCapture has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetClassLong
    table[MIME_SVC_NtUserSetClassLong & 0xFFF] = (SERVICE){(void *)NtUserSetClassLong, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetClassLong has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetClassLongPtr
    table[MIME_SVC_NtUserSetClassLongPtr & 0xFFF] = (SERVICE){(void *)NtUserSetClassLongPtr, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetClassLongPtr has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetClassWord
    table[MIME_SVC_NtUserSetClassWord & 0xFFF] = (SERVICE){(void *)NtUserSetClassWord, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetClassWord has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetClipboardData
    table[MIME_SVC_NtUserSetClipboardData & 0xFFF] = (SERVICE){(void *)NtUserSetClipboardData, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetClipboardData has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetClipboardViewer
    table[MIME_SVC_NtUserSetClipboardViewer & 0xFFF] = (SERVICE){(void *)NtUserSetClipboardViewer, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetClipboardViewer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCursorPos
    table[MIME_SVC_NtUserSetCursorPos & 0xFFF] = (SERVICE){(void *)NtUserSetCursorPos, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetCursorPos has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCursor
    table[MIME_SVC_NtUserSetCursor & 0xFFF] = (SERVICE){(void *)NtUserSetCursor, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetCursor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateEmptyCursorObject
    table[MIME_SVC_NtUserCreateEmptyCursorObject & 0xFFF] = (SERVICE){(void *)NtUserCreateEmptyCursorObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserCreateEmptyCursorObject has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCursorIconDataEx
    table[MIME_SVC_NtUserSetCursorIconDataEx & 0xFFF] = (SERVICE){(void *)NtUserSetCursorIconDataEx, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserSetCursorIconDataEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserFindExistingCursorIcon
    table[MIME_SVC_NtUserFindExistingCursorIcon & 0xFFF] = (SERVICE){(void *)NtUserFindExistingCursorIcon, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserFindExistingCursorIcon has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetIconSize
    table[MIME_SVC_NtUserGetIconSize & 0xFFF] = (SERVICE){(void *)NtUserGetIconSize, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetIconSize has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetCursorFrameInfo
    table[MIME_SVC_NtUserGetCursorFrameInfo & 0xFFF] = (SERVICE){(void *)NtUserGetCursorFrameInfo, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetCursorFrameInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetRequiredCursorSizes
    table[MIME_SVC_NtUserGetRequiredCursorSizes & 0xFFF] = (SERVICE){(void *)NtUserGetRequiredCursorSizes, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetRequiredCursorSizes has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLinkDpiCursor
    table[MIME_SVC_NtUserLinkDpiCursor & 0xFFF] = (SERVICE){(void *)NtUserLinkDpiCursor, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserLinkDpiCursor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetClassIcoCur
    table[MIME_SVC_NtUserGetClassIcoCur & 0xFFF] = (SERVICE){(void *)NtUserGetClassIcoCur, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetClassIcoCur has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetCursor
    table[MIME_SVC_NtUserGetCursor & 0xFFF] = (SERVICE){(void *)NtUserGetCursor, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetCursor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSelectPalette
    table[MIME_SVC_NtUserSelectPalette & 0xFFF] = (SERVICE){(void *)NtUserSelectPalette, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSelectPalette has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRealizePalette
    table[MIME_SVC_NtUserRealizePalette & 0xFFF] = (SERVICE){(void *)NtUserRealizePalette, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRealizePalette has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUpdateWindow
    table[MIME_SVC_NtUserUpdateWindow & 0xFFF] = (SERVICE){(void *)NtUserUpdateWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserUpdateWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMoveWindow
    table[MIME_SVC_NtUserMoveWindow & 0xFFF] = (SERVICE){(void *)NtUserMoveWindow, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserMoveWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPrintWindow
    table[MIME_SVC_NtUserPrintWindow & 0xFFF] = (SERVICE){(void *)NtUserPrintWindow, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserPrintWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserTransformPoint
    table[MIME_SVC_NtUserTransformPoint & 0xFFF] = (SERVICE){(void *)NtUserTransformPoint, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserTransformPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserTransformRect
    table[MIME_SVC_NtUserTransformRect & 0xFFF] = (SERVICE){(void *)NtUserTransformRect, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserTransformRect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteConnectState
    table[MIME_SVC_NtUserRemoteConnectState & 0xFFF] = (SERVICE){(void *)NtUserRemoteConnectState, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserRemoteConnectState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterLPK
    table[MIME_SVC_NtUserRegisterLPK & 0xFFF] = (SERVICE){(void *)NtUserRegisterLPK, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRegisterLPK has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetProcessUIContextInformation
    table[MIME_SVC_NtUserGetProcessUIContextInformation & 0xFFF] = (SERVICE){(void *)NtUserGetProcessUIContextInformation, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetProcessUIContextInformation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateCaret
    table[MIME_SVC_NtUserCreateCaret & 0xFFF] = (SERVICE){(void *)NtUserCreateCaret, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserCreateCaret has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDestroyCaret
    table[MIME_SVC_NtUserDestroyCaret & 0xFFF] = (SERVICE){(void *)NtUserDestroyCaret, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDestroyCaret has no syscall number"
#endif
#ifdef MIME_SVC_NtUserHideCaret
    table[MIME_SVC_NtUserHideCaret & 0xFFF] = (SERVICE){(void *)NtUserHideCaret, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserHideCaret has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShowCaret
    table[MIME_SVC_NtUserShowCaret & 0xFFF] = (SERVICE){(void *)NtUserShowCaret, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserShowCaret has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCaretPos
    table[MIME_SVC_NtUserSetCaretPos & 0xFFF] = (SERVICE){(void *)NtUserSetCaretPos, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetCaretPos has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetCaretPos
    table[MIME_SVC_NtUserGetCaretPos & 0xFFF] = (SERVICE){(void *)NtUserGetCaretPos, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetCaretPos has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetCaretBlinkTime
    table[MIME_SVC_NtUserGetCaretBlinkTime & 0xFFF] = (SERVICE){(void *)NtUserGetCaretBlinkTime, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetCaretBlinkTime has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCaretBlinkTime
    table[MIME_SVC_NtUserSetCaretBlinkTime & 0xFFF] = (SERVICE){(void *)NtUserSetCaretBlinkTime, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetCaretBlinkTime has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetScrollInfo
    table[MIME_SVC_NtUserSetScrollInfo & 0xFFF] = (SERVICE){(void *)NtUserSetScrollInfo, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetScrollInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSBGetParms
    table[MIME_SVC_NtUserSBGetParms & 0xFFF] = (SERVICE){(void *)NtUserSBGetParms, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSBGetParms has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShowScrollBar
    table[MIME_SVC_NtUserShowScrollBar & 0xFFF] = (SERVICE){(void *)NtUserShowScrollBar, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserShowScrollBar has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableScrollBar
    table[MIME_SVC_NtUserEnableScrollBar & 0xFFF] = (SERVICE){(void *)NtUserEnableScrollBar, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserEnableScrollBar has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetScrollBarInfo
    table[MIME_SVC_NtUserGetScrollBarInfo & 0xFFF] = (SERVICE){(void *)NtUserGetScrollBarInfo, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetScrollBarInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateAcceleratorTable
    table[MIME_SVC_NtUserCreateAcceleratorTable & 0xFFF] = (SERVICE){(void *)NtUserCreateAcceleratorTable, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserCreateAcceleratorTable has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDestroyAcceleratorTable
    table[MIME_SVC_NtUserDestroyAcceleratorTable & 0xFFF] = (SERVICE){(void *)NtUserDestroyAcceleratorTable, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDestroyAcceleratorTable has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCopyAcceleratorTable
    table[MIME_SVC_NtUserCopyAcceleratorTable & 0xFFF] = (SERVICE){(void *)NtUserCopyAcceleratorTable, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserCopyAcceleratorTable has no syscall number"
#endif
#ifdef MIME_SVC_NtUserTranslateAccelerator
    table[MIME_SVC_NtUserTranslateAccelerator & 0xFFF] = (SERVICE){(void *)NtUserTranslateAccelerator, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserTranslateAccelerator has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetKeyboardLayout
    table[MIME_SVC_NtUserGetKeyboardLayout & 0xFFF] = (SERVICE){(void *)NtUserGetKeyboardLayout, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetKeyboardLayout has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetKeyboardLayoutList
    table[MIME_SVC_NtUserGetKeyboardLayoutList & 0xFFF] = (SERVICE){(void *)NtUserGetKeyboardLayoutList, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetKeyboardLayoutList has no syscall number"
#endif
#ifdef MIME_SVC_NtUserModifyUserStartupInfoFlags
    table[MIME_SVC_NtUserModifyUserStartupInfoFlags & 0xFFF] = (SERVICE){(void *)NtUserModifyUserStartupInfoFlags, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserModifyUserStartupInfoFlags has no syscall number"
#endif
#ifdef MIME_SVC_NtUserFillWindow
    table[MIME_SVC_NtUserFillWindow & 0xFFF] = (SERVICE){(void *)NtUserFillWindow, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserFillWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetAtomName
    table[MIME_SVC_NtUserGetAtomName & 0xFFF] = (SERVICE){(void *)NtUserGetAtomName, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetAtomName has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowFNID
    table[MIME_SVC_NtUserSetWindowFNID & 0xFFF] = (SERVICE){(void *)NtUserSetWindowFNID, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetWindowFNID has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetDialogPointer
    table[MIME_SVC_NtUserSetDialogPointer & 0xFFF] = (SERVICE){(void *)NtUserSetDialogPointer, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetDialogPointer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetControlBrush
    table[MIME_SVC_NtUserGetControlBrush & 0xFFF] = (SERVICE){(void *)NtUserGetControlBrush, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetControlBrush has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetControlColor
    table[MIME_SVC_NtUserGetControlColor & 0xFFF] = (SERVICE){(void *)NtUserGetControlColor, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetControlColor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserNotifyWinEvent
    table[MIME_SVC_NtUserNotifyWinEvent & 0xFFF] = (SERVICE){(void *)NtUserNotifyWinEvent, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserNotifyWinEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWinEventHook
    table[MIME_SVC_NtUserSetWinEventHook & 0xFFF] = (SERVICE){(void *)NtUserSetWinEventHook, STACK_ARGS(8), 1, 0};
#else
#warning "NtUserSetWinEventHook has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUnhookWinEvent
    table[MIME_SVC_NtUserUnhookWinEvent & 0xFFF] = (SERVICE){(void *)NtUserUnhookWinEvent, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserUnhookWinEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetDialogSystemMenu
    table[MIME_SVC_NtUserSetDialogSystemMenu & 0xFFF] = (SERVICE){(void *)NtUserSetDialogSystemMenu, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetDialogSystemMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetMsgBox
    table[MIME_SVC_NtUserSetMsgBox & 0xFFF] = (SERVICE){(void *)NtUserSetMsgBox, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetMsgBox has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetThreadState
    table[MIME_SVC_NtUserSetThreadState & 0xFFF] = (SERVICE){(void *)NtUserSetThreadState, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetThreadState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDoubleClickTime
    table[MIME_SVC_NtUserGetDoubleClickTime & 0xFFF] = (SERVICE){(void *)NtUserGetDoubleClickTime, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetDoubleClickTime has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCursorIconData
    table[MIME_SVC_NtUserSetCursorIconData & 0xFFF] = (SERVICE){(void *)NtUserSetCursorIconData, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetCursorIconData has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetDpiForWindow
    table[MIME_SVC_NtUserSetDpiForWindow & 0xFFF] = (SERVICE){(void *)NtUserSetDpiForWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetDpiForWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetFocus
    table[MIME_SVC_NtUserSetFocus & 0xFFF] = (SERVICE){(void *)NtUserSetFocus, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetFocus has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetKeyboardState
    table[MIME_SVC_NtUserSetKeyboardState & 0xFFF] = (SERVICE){(void *)NtUserSetKeyboardState, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetKeyboardState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetLayeredWindowAttributes
    table[MIME_SVC_NtUserSetLayeredWindowAttributes & 0xFFF] = (SERVICE){(void *)NtUserSetLayeredWindowAttributes, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetLayeredWindowAttributes has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetMenu
    table[MIME_SVC_NtUserSetMenu & 0xFFF] = (SERVICE){(void *)NtUserSetMenu, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetMenuDefaultItem
    table[MIME_SVC_NtUserSetMenuDefaultItem & 0xFFF] = (SERVICE){(void *)NtUserSetMenuDefaultItem, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetMenuDefaultItem has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetObjectInformation
    table[MIME_SVC_NtUserSetObjectInformation & 0xFFF] = (SERVICE){(void *)NtUserSetObjectInformation, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetObjectInformation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetParent
    table[MIME_SVC_NtUserSetParent & 0xFFF] = (SERVICE){(void *)NtUserSetParent, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetParent has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProcessWindowStation
    table[MIME_SVC_NtUserSetProcessWindowStation & 0xFFF] = (SERVICE){(void *)NtUserSetProcessWindowStation, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetProcessWindowStation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProp2
    table[MIME_SVC_NtUserSetProp2 & 0xFFF] = (SERVICE){(void *)NtUserSetProp2, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetProp2 has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProp
    table[MIME_SVC_NtUserSetProp & 0xFFF] = (SERVICE){(void *)NtUserSetProp, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetProp has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetThreadDesktop
    table[MIME_SVC_NtUserSetThreadDesktop & 0xFFF] = (SERVICE){(void *)NtUserSetThreadDesktop, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetThreadDesktop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetTimer
    table[MIME_SVC_NtUserSetTimer & 0xFFF] = (SERVICE){(void *)NtUserSetTimer, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserSetTimer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowLong
    table[MIME_SVC_NtUserSetWindowLong & 0xFFF] = (SERVICE){(void *)NtUserSetWindowLong, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetWindowLong has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowLongPtr
    table[MIME_SVC_NtUserSetWindowLongPtr & 0xFFF] = (SERVICE){(void *)NtUserSetWindowLongPtr, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetWindowLongPtr has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowPlacement
    table[MIME_SVC_NtUserSetWindowPlacement & 0xFFF] = (SERVICE){(void *)NtUserSetWindowPlacement, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetWindowPlacement has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowPos
    table[MIME_SVC_NtUserSetWindowPos & 0xFFF] = (SERVICE){(void *)NtUserSetWindowPos, STACK_ARGS(7), 1, 0};
#else
#warning "NtUserSetWindowPos has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowRgn
    table[MIME_SVC_NtUserSetWindowRgn & 0xFFF] = (SERVICE){(void *)NtUserSetWindowRgn, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetWindowRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowState
    table[MIME_SVC_NtUserSetWindowState & 0xFFF] = (SERVICE){(void *)NtUserSetWindowState, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetWindowState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowsHookEx
    table[MIME_SVC_NtUserSetWindowsHookEx & 0xFFF] = (SERVICE){(void *)NtUserSetWindowsHookEx, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserSetWindowsHookEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShowWindow
    table[MIME_SVC_NtUserShowWindow & 0xFFF] = (SERVICE){(void *)NtUserShowWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserShowWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShowWindowAsync
    table[MIME_SVC_NtUserShowWindowAsync & 0xFFF] = (SERVICE){(void *)NtUserShowWindowAsync, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserShowWindowAsync has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShutdownBlockReasonCreate
    table[MIME_SVC_NtUserShutdownBlockReasonCreate & 0xFFF] = (SERVICE){(void *)NtUserShutdownBlockReasonCreate, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserShutdownBlockReasonCreate has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShutdownBlockReasonQuery
    table[MIME_SVC_NtUserShutdownBlockReasonQuery & 0xFFF] = (SERVICE){(void *)NtUserShutdownBlockReasonQuery, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserShutdownBlockReasonQuery has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShutdownReasonDestroy
    table[MIME_SVC_NtUserShutdownReasonDestroy & 0xFFF] = (SERVICE){(void *)NtUserShutdownReasonDestroy, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserShutdownReasonDestroy has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSwitchDesktop
    table[MIME_SVC_NtUserSwitchDesktop & 0xFFF] = (SERVICE){(void *)NtUserSwitchDesktop, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSwitchDesktop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSystemParametersInfo
    table[MIME_SVC_NtUserSystemParametersInfo & 0xFFF] = (SERVICE){(void *)NtUserSystemParametersInfo, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSystemParametersInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSystemParametersInfoForDpi
    table[MIME_SVC_NtUserSystemParametersInfoForDpi & 0xFFF] = (SERVICE){(void *)NtUserSystemParametersInfoForDpi, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserSystemParametersInfoForDpi has no syscall number"
#endif
#ifdef MIME_SVC_NtUserThunkedMenuInfo
    table[MIME_SVC_NtUserThunkedMenuInfo & 0xFFF] = (SERVICE){(void *)NtUserThunkedMenuInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserThunkedMenuInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserThunkedMenuItemInfo
    table[MIME_SVC_NtUserThunkedMenuItemInfo & 0xFFF] = (SERVICE){(void *)NtUserThunkedMenuItemInfo, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserThunkedMenuItemInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserTrackMouseEvent
    table[MIME_SVC_NtUserTrackMouseEvent & 0xFFF] = (SERVICE){(void *)NtUserTrackMouseEvent, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserTrackMouseEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtUserTranslateMessage
    table[MIME_SVC_NtUserTranslateMessage & 0xFFF] = (SERVICE){(void *)NtUserTranslateMessage, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserTranslateMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUnhookWindowsHookEx
    table[MIME_SVC_NtUserUnhookWindowsHookEx & 0xFFF] = (SERVICE){(void *)NtUserUnhookWindowsHookEx, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserUnhookWindowsHookEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUnregisterClass
    table[MIME_SVC_NtUserUnregisterClass & 0xFFF] = (SERVICE){(void *)NtUserUnregisterClass, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserUnregisterClass has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUpdateLayeredWindow
    table[MIME_SVC_NtUserUpdateLayeredWindow & 0xFFF] = (SERVICE){(void *)NtUserUpdateLayeredWindow, STACK_ARGS(10), 1, 0};
#else
#warning "NtUserUpdateLayeredWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserValidateRect
    table[MIME_SVC_NtUserValidateRect & 0xFFF] = (SERVICE){(void *)NtUserValidateRect, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserValidateRect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInvalidateRgn
    table[MIME_SVC_NtUserInvalidateRgn & 0xFFF] = (SERVICE){(void *)NtUserInvalidateRgn, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserInvalidateRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtUserValidateRgn
    table[MIME_SVC_NtUserValidateRgn & 0xFFF] = (SERVICE){(void *)NtUserValidateRgn, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserValidateRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtUserValidateTimerCallback
    table[MIME_SVC_NtUserValidateTimerCallback & 0xFFF] =
        (SERVICE){(void *)NtUserValidateTimerCallback, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserValidateTimerCallback has no syscall number"
#endif
#ifdef MIME_SVC_NtUserBeginDeferWindowPos
    table[MIME_SVC_NtUserBeginDeferWindowPos & 0xFFF] = (SERVICE){(void *)NtUserBeginDeferWindowPos, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserBeginDeferWindowPos has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDeferWindowPosAndBand
    table[MIME_SVC_NtUserDeferWindowPosAndBand & 0xFFF] = (SERVICE){(void *)NtUserDeferWindowPosAndBand, STACK_ARGS(10), 1, 0};
#else
#warning "NtUserDeferWindowPosAndBand has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEndDeferWindowPosEx
    table[MIME_SVC_NtUserEndDeferWindowPosEx & 0xFFF] = (SERVICE){(void *)NtUserEndDeferWindowPosEx, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserEndDeferWindowPosEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLockWindowUpdate
    table[MIME_SVC_NtUserLockWindowUpdate & 0xFFF] = (SERVICE){(void *)NtUserLockWindowUpdate, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserLockWindowUpdate has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLogicalToPhysicalDpiPointForWindow
    table[MIME_SVC_NtUserLogicalToPhysicalDpiPointForWindow & 0xFFF] = (SERVICE){(void *)NtUserLogicalToPhysicalDpiPointForWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserLogicalToPhysicalDpiPointForWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPhysicalToLogicalDpiPointForWindow
    table[MIME_SVC_NtUserPhysicalToLogicalDpiPointForWindow & 0xFFF] = (SERVICE){(void *)NtUserPhysicalToLogicalDpiPointForWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserPhysicalToLogicalDpiPointForWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserTraceLoggingSendMixedModeTelemetry
    table[MIME_SVC_NtUserTraceLoggingSendMixedModeTelemetry & 0xFFF] = (SERVICE){(void *)NtUserTraceLoggingSendMixedModeTelemetry, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserTraceLoggingSendMixedModeTelemetry has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCompositionInputSinkLuidFromPoint
    table[MIME_SVC_NtUserCompositionInputSinkLuidFromPoint & 0xFFF] = (SERVICE){(void *)NtUserCompositionInputSinkLuidFromPoint, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserCompositionInputSinkLuidFromPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLogicalToPerMonitorDPIPhysicalPoint
    table[MIME_SVC_NtUserLogicalToPerMonitorDPIPhysicalPoint & 0xFFF] = (SERVICE){(void *)NtUserLogicalToPerMonitorDPIPhysicalPoint, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserLogicalToPerMonitorDPIPhysicalPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPerMonitorDPIPhysicalToLogicalPoint
    table[MIME_SVC_NtUserPerMonitorDPIPhysicalToLogicalPoint & 0xFFF] = (SERVICE){(void *)NtUserPerMonitorDPIPhysicalToLogicalPoint, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserPerMonitorDPIPhysicalToLogicalPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShowOwnedPopups
    table[MIME_SVC_NtUserShowOwnedPopups & 0xFFF] = (SERVICE){(void *)NtUserShowOwnedPopups, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserShowOwnedPopups has no syscall number"
#endif
#ifdef MIME_SVC_NtUserModifyWindowTouchCapability
    table[MIME_SVC_NtUserModifyWindowTouchCapability & 0xFFF] = (SERVICE){(void *)NtUserModifyWindowTouchCapability, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserModifyWindowTouchCapability has no syscall number"
#endif
#ifdef MIME_SVC_NtUserWaitForInputIdle
    table[MIME_SVC_NtUserWaitForInputIdle & 0xFFF] = (SERVICE){(void *)NtUserWaitForInputIdle, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserWaitForInputIdle has no syscall number"
#endif
#ifdef MIME_SVC_NtUserWaitMessage
    table[MIME_SVC_NtUserWaitMessage & 0xFFF] = (SERVICE){(void *)NtUserWaitMessage, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserWaitMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetPublicFontTableChangeCookie
    table[MIME_SVC_NtGdiGetPublicFontTableChangeCookie & 0xFFF] = (SERVICE){(void *)NtGdiGetPublicFontTableChangeCookie, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiGetPublicFontTableChangeCookie has no syscall number"
#endif
#ifdef MIME_SVC_NtUserChangeWindowMessageFilterEx
    table[MIME_SVC_NtUserChangeWindowMessageFilterEx & 0xFFF] = (SERVICE){(void *)NtUserChangeWindowMessageFilterEx, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserChangeWindowMessageFilterEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserChildWindowFromPointEx
    table[MIME_SVC_NtUserChildWindowFromPointEx & 0xFFF] = (SERVICE){(void *)NtUserChildWindowFromPointEx, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserChildWindowFromPointEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetKeyboardLayoutName
    table[MIME_SVC_NtUserGetKeyboardLayoutName & 0xFFF] = (SERVICE){(void *)NtUserGetKeyboardLayoutName, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetKeyboardLayoutName has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetKeyboardType
    table[MIME_SVC_NtUserGetKeyboardType & 0xFFF] = (SERVICE){(void *)NtUserGetKeyboardType, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetKeyboardType has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLoadKeyboardLayoutEx
    table[MIME_SVC_NtUserLoadKeyboardLayoutEx & 0xFFF] = (SERVICE){(void *)NtUserLoadKeyboardLayoutEx, STACK_ARGS(8), 1, 0};
#else
#warning "NtUserLoadKeyboardLayoutEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUnloadKeyboardLayout
    table[MIME_SVC_NtUserUnloadKeyboardLayout & 0xFFF] = (SERVICE){(void *)NtUserUnloadKeyboardLayout, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserUnloadKeyboardLayout has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetImeHotKey
    table[MIME_SVC_NtUserSetImeHotKey & 0xFFF] = (SERVICE){(void *)NtUserSetImeHotKey, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserSetImeHotKey has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetImeHotKey
    table[MIME_SVC_NtUserGetImeHotKey & 0xFFF] = (SERVICE){(void *)NtUserGetImeHotKey, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetImeHotKey has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerDevices
    table[MIME_SVC_NtUserGetPointerDevices & 0xFFF] = (SERVICE){(void *)NtUserGetPointerDevices, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetPointerDevices has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowDisplayAffinity
    table[MIME_SVC_NtUserGetWindowDisplayAffinity & 0xFFF] = (SERVICE){(void *)NtUserGetWindowDisplayAffinity, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetWindowDisplayAffinity has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPostQuitMessage
    table[MIME_SVC_NtUserPostQuitMessage & 0xFFF] = (SERVICE){(void *)NtUserPostQuitMessage, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserPostQuitMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterPointerDeviceNotifications
    table[MIME_SVC_NtUserRegisterPointerDeviceNotifications & 0xFFF] = (SERVICE){(void *)NtUserRegisterPointerDeviceNotifications, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterPointerDeviceNotifications has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetAdditionalForegroundBoostProcesses
    table[MIME_SVC_NtUserSetAdditionalForegroundBoostProcesses & 0xFFF] = (SERVICE){(void *)NtUserSetAdditionalForegroundBoostProcesses, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetAdditionalForegroundBoostProcesses has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProcessLaunchForegroundPolicy
    table[MIME_SVC_NtUserSetProcessLaunchForegroundPolicy & 0xFFF] = (SERVICE){(void *)NtUserSetProcessLaunchForegroundPolicy, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetProcessLaunchForegroundPolicy has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowDisplayAffinity
    table[MIME_SVC_NtUserSetWindowDisplayAffinity & 0xFFF] = (SERVICE){(void *)NtUserSetWindowDisplayAffinity, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetWindowDisplayAffinity has no syscall number"
#endif
#ifdef MIME_SVC_NtUserThreadMessageQueueAttached
    table[MIME_SVC_NtUserThreadMessageQueueAttached & 0xFFF] = (SERVICE){(void *)NtUserThreadMessageQueueAttached, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserThreadMessageQueueAttached has no syscall number"
#endif
#ifdef MIME_SVC_NtUserZapActiveAndFocus
    table[MIME_SVC_NtUserZapActiveAndFocus & 0xFFF] = (SERVICE){(void *)NtUserZapActiveAndFocus, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserZapActiveAndFocus has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetSendMessageReceiver
    table[MIME_SVC_NtUserGetSendMessageReceiver & 0xFFF] =
        (SERVICE){(void *)NtUserGetSendMessageReceiver, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetSendMessageReceiver has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenAdapterFromDeviceName
    table[MIME_SVC_NtGdiDdDDIOpenAdapterFromDeviceName & 0xFFF] =
        (SERVICE){(void *)NtGdiDdDDIOpenAdapterFromDeviceName, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenAdapterFromDeviceName has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIEnumAdapters2
    table[MIME_SVC_NtGdiDdDDIEnumAdapters2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIEnumAdapters2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIEnumAdapters2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIEnumAdapters
    table[MIME_SVC_NtGdiDdDDIEnumAdapters & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIEnumAdapters, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIEnumAdapters has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableNonClientDpiScaling
    table[MIME_SVC_NtUserEnableNonClientDpiScaling & 0xFFF] = (SERVICE){(void *)NtUserEnableNonClientDpiScaling, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnableNonClientDpiScaling has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsTopLevelWindow
    table[MIME_SVC_NtUserIsTopLevelWindow & 0xFFF] = (SERVICE){(void *)NtUserIsTopLevelWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserIsTopLevelWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetDialogControlDpiChangeBehavior
    table[MIME_SVC_NtUserSetDialogControlDpiChangeBehavior & 0xFFF] = (SERVICE){(void *)NtUserSetDialogControlDpiChangeBehavior, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetDialogControlDpiChangeBehavior has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateClientObj
    table[MIME_SVC_NtGdiCreateClientObj & 0xFFF] = (SERVICE){(void *)NtGdiCreateClientObj, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiCreateClientObj has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDeleteClientObj
    table[MIME_SVC_NtGdiDeleteClientObj & 0xFFF] = (SERVICE){(void *)NtGdiDeleteClientObj, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDeleteClientObj has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetShellWindowEx
    table[MIME_SVC_NtUserSetShellWindowEx & 0xFFF] = (SERVICE){(void *)NtUserSetShellWindowEx, STACK_ARGS(2), 2, 0};
#else
#warning "NtUserSetShellWindowEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetTitleBarInfo
    table[MIME_SVC_NtUserGetTitleBarInfo & 0xFFF] = (SERVICE){(void *)NtUserGetTitleBarInfo, STACK_ARGS(2), 2, 0};
#else
#warning "NtUserGetTitleBarInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShowCursor
    table[MIME_SVC_NtUserShowCursor & 0xFFF] = (SERVICE){(void *)NtUserShowCursor, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserShowCursor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDisableProcessWindowsGhosting
    table[MIME_SVC_NtUserDisableProcessWindowsGhosting & 0xFFF] = (SERVICE){(void *)NtUserDisableProcessWindowsGhosting, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDisableProcessWindowsGhosting has no syscall number"
#endif
#ifdef MIME_SVC_NtUserReplyMessage
    table[MIME_SVC_NtUserReplyMessage & 0xFFF] = (SERVICE){(void *)NtUserReplyMessage, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserReplyMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetMessageExtraInfo
    table[MIME_SVC_NtUserSetMessageExtraInfo & 0xFFF] = (SERVICE){(void *)NtUserSetMessageExtraInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetMessageExtraInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRealChildWindowFromPoint
    table[MIME_SVC_NtUserRealChildWindowFromPoint & 0xFFF] = (SERVICE){(void *)NtUserRealChildWindowFromPoint, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRealChildWindowFromPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProcessMousewheelRoutingMode
    table[MIME_SVC_NtUserSetProcessMousewheelRoutingMode & 0xFFF] = (SERVICE){(void *)NtUserSetProcessMousewheelRoutingMode, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetProcessMousewheelRoutingMode has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateDevice
    table[MIME_SVC_NtGdiDdDDICreateDevice & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateDevice, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateDevice has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyDevice
    table[MIME_SVC_NtGdiDdDDIDestroyDevice & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyDevice, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyDevice has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateContext
    table[MIME_SVC_NtGdiDdDDICreateContext & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateContext, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateContext has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateContextVirtual
    table[MIME_SVC_NtGdiDdDDICreateContextVirtual & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateContextVirtual, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateContextVirtual has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyContext
    table[MIME_SVC_NtGdiDdDDIDestroyContext & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyContext, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyContext has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreatePagingQueue
    table[MIME_SVC_NtGdiDdDDICreatePagingQueue & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreatePagingQueue, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreatePagingQueue has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyPagingQueue
    table[MIME_SVC_NtGdiDdDDIDestroyPagingQueue & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyPagingQueue, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyPagingQueue has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateAllocation
    table[MIME_SVC_NtGdiDdDDICreateAllocation & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateAllocation, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateAllocation has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyAllocation
    table[MIME_SVC_NtGdiDdDDIDestroyAllocation & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyAllocation, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyAllocation has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyAllocation2
    table[MIME_SVC_NtGdiDdDDIDestroyAllocation2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyAllocation2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyAllocation2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDILock
    table[MIME_SVC_NtGdiDdDDILock & 0xFFF] = (SERVICE){(void *)NtGdiDdDDILock, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDILock has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDILock2
    table[MIME_SVC_NtGdiDdDDILock2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDILock2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDILock2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIUnlock
    table[MIME_SVC_NtGdiDdDDIUnlock & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIUnlock, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIUnlock has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIUnlock2
    table[MIME_SVC_NtGdiDdDDIUnlock2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIUnlock2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIUnlock2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIMakeResident
    table[MIME_SVC_NtGdiDdDDIMakeResident & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIMakeResident, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIMakeResident has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIEvict
    table[MIME_SVC_NtGdiDdDDIEvict & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIEvict, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIEvict has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIMapGpuVirtualAddress
    table[MIME_SVC_NtGdiDdDDIMapGpuVirtualAddress & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIMapGpuVirtualAddress, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIMapGpuVirtualAddress has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIReserveGpuVirtualAddress
    table[MIME_SVC_NtGdiDdDDIReserveGpuVirtualAddress & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIReserveGpuVirtualAddress, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIReserveGpuVirtualAddress has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIFreeGpuVirtualAddress
    table[MIME_SVC_NtGdiDdDDIFreeGpuVirtualAddress & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIFreeGpuVirtualAddress, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIFreeGpuVirtualAddress has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIUpdateGpuVirtualAddress
    table[MIME_SVC_NtGdiDdDDIUpdateGpuVirtualAddress & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIUpdateGpuVirtualAddress, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIUpdateGpuVirtualAddress has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateSynchronizationObject
    table[MIME_SVC_NtGdiDdDDICreateSynchronizationObject & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateSynchronizationObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateSynchronizationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroySynchronizationObject
    table[MIME_SVC_NtGdiDdDDIDestroySynchronizationObject & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroySynchronizationObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroySynchronizationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISignalSynchronizationObjectFromCpu
    table[MIME_SVC_NtGdiDdDDISignalSynchronizationObjectFromCpu & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISignalSynchronizationObjectFromCpu, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISignalSynchronizationObjectFromCpu has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIWaitForSynchronizationObjectFromCpu
    table[MIME_SVC_NtGdiDdDDIWaitForSynchronizationObjectFromCpu & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIWaitForSynchronizationObjectFromCpu, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIWaitForSynchronizationObjectFromCpu has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISignalSynchronizationObjectFromGpu
    table[MIME_SVC_NtGdiDdDDISignalSynchronizationObjectFromGpu & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISignalSynchronizationObjectFromGpu, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISignalSynchronizationObjectFromGpu has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISignalSynchronizationObjectFromGpu2
    table[MIME_SVC_NtGdiDdDDISignalSynchronizationObjectFromGpu2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISignalSynchronizationObjectFromGpu2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISignalSynchronizationObjectFromGpu2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIWaitForSynchronizationObjectFromGpu
    table[MIME_SVC_NtGdiDdDDIWaitForSynchronizationObjectFromGpu & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIWaitForSynchronizationObjectFromGpu, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIWaitForSynchronizationObjectFromGpu has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISignalSynchronizationObject
    table[MIME_SVC_NtGdiDdDDISignalSynchronizationObject & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISignalSynchronizationObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISignalSynchronizationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIWaitForSynchronizationObject
    table[MIME_SVC_NtGdiDdDDIWaitForSynchronizationObject & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIWaitForSynchronizationObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIWaitForSynchronizationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIRender
    table[MIME_SVC_NtGdiDdDDIRender & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIRender, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIRender has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISubmitCommand
    table[MIME_SVC_NtGdiDdDDISubmitCommand & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISubmitCommand, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISubmitCommand has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIPresent
    table[MIME_SVC_NtGdiDdDDIPresent & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIPresent, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIPresent has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIPresentMultiPlaneOverlay
    table[MIME_SVC_NtGdiDdDDIPresentMultiPlaneOverlay & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIPresentMultiPlaneOverlay, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIPresentMultiPlaneOverlay has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIPresentMultiPlaneOverlay2
    table[MIME_SVC_NtGdiDdDDIPresentMultiPlaneOverlay2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIPresentMultiPlaneOverlay2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIPresentMultiPlaneOverlay2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIPresentMultiPlaneOverlay3
    table[MIME_SVC_NtGdiDdDDIPresentMultiPlaneOverlay3 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIPresentMultiPlaneOverlay3, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIPresentMultiPlaneOverlay3 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIPresentRedirected
    table[MIME_SVC_NtGdiDdDDIPresentRedirected & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIPresentRedirected, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIPresentRedirected has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIShareObjects
    table[MIME_SVC_NtGdiDdDDIShareObjects & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIShareObjects, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiDdDDIShareObjects has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryResourceInfo
    table[MIME_SVC_NtGdiDdDDIQueryResourceInfo & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryResourceInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryResourceInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryResourceInfoFromNtHandle
    table[MIME_SVC_NtGdiDdDDIQueryResourceInfoFromNtHandle & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryResourceInfoFromNtHandle, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryResourceInfoFromNtHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenResource
    table[MIME_SVC_NtGdiDdDDIOpenResource & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenResource, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenResource has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenResourceFromNtHandle
    table[MIME_SVC_NtGdiDdDDIOpenResourceFromNtHandle & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenResourceFromNtHandle, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenResourceFromNtHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenSynchronizationObject
    table[MIME_SVC_NtGdiDdDDIOpenSynchronizationObject & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenSynchronizationObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenSynchronizationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenSyncObjectFromNtHandle2
    table[MIME_SVC_NtGdiDdDDIOpenSyncObjectFromNtHandle2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenSyncObjectFromNtHandle2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenSyncObjectFromNtHandle2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenSyncObjectFromNtHandle
    table[MIME_SVC_NtGdiDdDDIOpenSyncObjectFromNtHandle & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenSyncObjectFromNtHandle, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenSyncObjectFromNtHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetSharedResourceAdapterLuid
    table[MIME_SVC_NtGdiDdDDIGetSharedResourceAdapterLuid & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetSharedResourceAdapterLuid, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetSharedResourceAdapterLuid has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateKeyedMutex
    table[MIME_SVC_NtGdiDdDDICreateKeyedMutex & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateKeyedMutex, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateKeyedMutex has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateKeyedMutex2
    table[MIME_SVC_NtGdiDdDDICreateKeyedMutex2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateKeyedMutex2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateKeyedMutex2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyKeyedMutex
    table[MIME_SVC_NtGdiDdDDIDestroyKeyedMutex & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyKeyedMutex, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyKeyedMutex has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIAcquireKeyedMutex
    table[MIME_SVC_NtGdiDdDDIAcquireKeyedMutex & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIAcquireKeyedMutex, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIAcquireKeyedMutex has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIAcquireKeyedMutex2
    table[MIME_SVC_NtGdiDdDDIAcquireKeyedMutex2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIAcquireKeyedMutex2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIAcquireKeyedMutex2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIReleaseKeyedMutex
    table[MIME_SVC_NtGdiDdDDIReleaseKeyedMutex & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIReleaseKeyedMutex, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIReleaseKeyedMutex has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIReleaseKeyedMutex2
    table[MIME_SVC_NtGdiDdDDIReleaseKeyedMutex2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIReleaseKeyedMutex2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIReleaseKeyedMutex2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenAdapterFromHdc
    table[MIME_SVC_NtGdiDdDDIOpenAdapterFromHdc & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenAdapterFromHdc, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenAdapterFromHdc has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryVideoMemoryInfo
    table[MIME_SVC_NtGdiDdDDIQueryVideoMemoryInfo & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryVideoMemoryInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryVideoMemoryInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetDisplayModeList
    table[MIME_SVC_NtGdiDdDDIGetDisplayModeList & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetDisplayModeList, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetDisplayModeList has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetDeviceState
    table[MIME_SVC_NtGdiDdDDIGetDeviceState & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetDeviceState, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetDeviceState has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetMultisampleMethodList
    table[MIME_SVC_NtGdiDdDDIGetMultisampleMethodList & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetMultisampleMethodList, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetMultisampleMethodList has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIEscape
    table[MIME_SVC_NtGdiDdDDIEscape & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIEscape, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIEscape has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIWaitForVerticalBlankEvent
    table[MIME_SVC_NtGdiDdDDIWaitForVerticalBlankEvent & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIWaitForVerticalBlankEvent, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIWaitForVerticalBlankEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIWaitForVerticalBlankEvent2
    table[MIME_SVC_NtGdiDdDDIWaitForVerticalBlankEvent2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIWaitForVerticalBlankEvent2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIWaitForVerticalBlankEvent2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetScanLine
    table[MIME_SVC_NtGdiDdDDIGetScanLine & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetScanLine, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetScanLine has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryAllocationResidency
    table[MIME_SVC_NtGdiDdDDIQueryAllocationResidency & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryAllocationResidency, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryAllocationResidency has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetAllocationPriority
    table[MIME_SVC_NtGdiDdDDISetAllocationPriority & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetAllocationPriority, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetAllocationPriority has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetAllocationPriority
    table[MIME_SVC_NtGdiDdDDIGetAllocationPriority & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetAllocationPriority, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetAllocationPriority has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOfferAllocations
    table[MIME_SVC_NtGdiDdDDIOfferAllocations & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOfferAllocations, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOfferAllocations has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIReclaimAllocations
    table[MIME_SVC_NtGdiDdDDIReclaimAllocations & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIReclaimAllocations, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIReclaimAllocations has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIReclaimAllocations2
    table[MIME_SVC_NtGdiDdDDIReclaimAllocations2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIReclaimAllocations2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIReclaimAllocations2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIFlushHeapTransitions
    table[MIME_SVC_NtGdiDdDDIFlushHeapTransitions & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIFlushHeapTransitions, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIFlushHeapTransitions has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIChangeVideoMemoryReservation
    table[MIME_SVC_NtGdiDdDDIChangeVideoMemoryReservation & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIChangeVideoMemoryReservation, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIChangeVideoMemoryReservation has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetContextSchedulingPriority
    table[MIME_SVC_NtGdiDdDDISetContextSchedulingPriority & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetContextSchedulingPriority, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetContextSchedulingPriority has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetContextSchedulingPriority
    table[MIME_SVC_NtGdiDdDDIGetContextSchedulingPriority & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetContextSchedulingPriority, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetContextSchedulingPriority has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetContextInProcessSchedulingPriority
    table[MIME_SVC_NtGdiDdDDISetContextInProcessSchedulingPriority & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetContextInProcessSchedulingPriority, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetContextInProcessSchedulingPriority has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetContextInProcessSchedulingPriority
    table[MIME_SVC_NtGdiDdDDIGetContextInProcessSchedulingPriority & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetContextInProcessSchedulingPriority, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetContextInProcessSchedulingPriority has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetQueuedLimit
    table[MIME_SVC_NtGdiDdDDISetQueuedLimit & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetQueuedLimit, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetQueuedLimit has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetDisplayMode
    table[MIME_SVC_NtGdiDdDDISetDisplayMode & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetDisplayMode, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetDisplayMode has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetGammaRamp
    table[MIME_SVC_NtGdiDdDDISetGammaRamp & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetGammaRamp, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetGammaRamp has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetVidPnSourceOwner
    table[MIME_SVC_NtGdiDdDDISetVidPnSourceOwner & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetVidPnSourceOwner, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetVidPnSourceOwner has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICheckVidPnExclusiveOwnership
    table[MIME_SVC_NtGdiDdDDICheckVidPnExclusiveOwnership & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICheckVidPnExclusiveOwnership, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICheckVidPnExclusiveOwnership has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryVidPnExclusiveOwnership
    table[MIME_SVC_NtGdiDdDDIQueryVidPnExclusiveOwnership & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryVidPnExclusiveOwnership, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryVidPnExclusiveOwnership has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICheckOcclusion
    table[MIME_SVC_NtGdiDdDDICheckOcclusion & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICheckOcclusion, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICheckOcclusion has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICheckExclusiveOwnership
    table[MIME_SVC_NtGdiDdDDICheckExclusiveOwnership & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICheckExclusiveOwnership, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICheckExclusiveOwnership has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICheckMonitorPowerState
    table[MIME_SVC_NtGdiDdDDICheckMonitorPowerState & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICheckMonitorPowerState, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICheckMonitorPowerState has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetProcessDeviceRemovalSupport
    table[MIME_SVC_NtGdiDdDDISetProcessDeviceRemovalSupport & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetProcessDeviceRemovalSupport, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetProcessDeviceRemovalSupport has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetProcessDeviceRemovalSupport
    table[MIME_SVC_NtGdiDdDDIGetProcessDeviceRemovalSupport & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetProcessDeviceRemovalSupport, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetProcessDeviceRemovalSupport has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIMarkDeviceAsError
    table[MIME_SVC_NtGdiDdDDIMarkDeviceAsError & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIMarkDeviceAsError, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIMarkDeviceAsError has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIWaitForIdle
    table[MIME_SVC_NtGdiDdDDIWaitForIdle & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIWaitForIdle, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIWaitForIdle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetStablePowerState
    table[MIME_SVC_NtGdiDdDDISetStablePowerState & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetStablePowerState, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetStablePowerState has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetStereoEnabled
    table[MIME_SVC_NtGdiDdDDISetStereoEnabled & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetStereoEnabled, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetStereoEnabled has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIInvalidateCache
    table[MIME_SVC_NtGdiDdDDIInvalidateCache & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIInvalidateCache, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIInvalidateCache has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIUpdateAllocationProperty
    table[MIME_SVC_NtGdiDdDDIUpdateAllocationProperty & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIUpdateAllocationProperty, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIUpdateAllocationProperty has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetRuntimeData
    table[MIME_SVC_NtGdiDdDDIGetRuntimeData & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetRuntimeData, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetRuntimeData has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetSharedPrimaryHandle
    table[MIME_SVC_NtGdiDdDDIGetSharedPrimaryHandle & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetSharedPrimaryHandle, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetSharedPrimaryHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetResourcePresentPrivateDriverData
    table[MIME_SVC_NtGdiDdDDIGetResourcePresentPrivateDriverData & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetResourcePresentPrivateDriverData, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetResourcePresentPrivateDriverData has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICheckMultiPlaneOverlaySupport
    table[MIME_SVC_NtGdiDdDDICheckMultiPlaneOverlaySupport & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICheckMultiPlaneOverlaySupport, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICheckMultiPlaneOverlaySupport has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICheckMultiPlaneOverlaySupport2
    table[MIME_SVC_NtGdiDdDDICheckMultiPlaneOverlaySupport2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICheckMultiPlaneOverlaySupport2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICheckMultiPlaneOverlaySupport2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICheckMultiPlaneOverlaySupport3
    table[MIME_SVC_NtGdiDdDDICheckMultiPlaneOverlaySupport3 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICheckMultiPlaneOverlaySupport3, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICheckMultiPlaneOverlaySupport3 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetMultiPlaneOverlayCaps
    table[MIME_SVC_NtGdiDdDDIGetMultiPlaneOverlayCaps & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetMultiPlaneOverlayCaps, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetMultiPlaneOverlayCaps has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetPostCompositionCaps
    table[MIME_SVC_NtGdiDdDDIGetPostCompositionCaps & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetPostCompositionCaps, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetPostCompositionCaps has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryClockCalibration
    table[MIME_SVC_NtGdiDdDDIQueryClockCalibration & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryClockCalibration, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryClockCalibration has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetCachedHybridQueryValue
    table[MIME_SVC_NtGdiDdDDIGetCachedHybridQueryValue & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetCachedHybridQueryValue, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetCachedHybridQueryValue has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICacheHybridQueryValue
    table[MIME_SVC_NtGdiDdDDICacheHybridQueryValue & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICacheHybridQueryValue, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICacheHybridQueryValue has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetProcessSchedulingPriorityClass
    table[MIME_SVC_NtGdiDdDDISetProcessSchedulingPriorityClass & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetProcessSchedulingPriorityClass, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiDdDDISetProcessSchedulingPriorityClass has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetProcessSchedulingPriorityClass
    table[MIME_SVC_NtGdiDdDDIGetProcessSchedulingPriorityClass & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetProcessSchedulingPriorityClass, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiDdDDIGetProcessSchedulingPriorityClass has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetDWMVerticalBlankEvent
    table[MIME_SVC_NtGdiDdDDIGetDWMVerticalBlankEvent & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetDWMVerticalBlankEvent, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetDWMVerticalBlankEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetSyncRefreshCountWaitTarget
    table[MIME_SVC_NtGdiDdDDISetSyncRefreshCountWaitTarget & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetSyncRefreshCountWaitTarget, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetSyncRefreshCountWaitTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetProcessSchedulingPriorityBand
    table[MIME_SVC_NtGdiDdDDIGetProcessSchedulingPriorityBand & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetProcessSchedulingPriorityBand, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetProcessSchedulingPriorityBand has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetProcessSchedulingPriorityBand
    table[MIME_SVC_NtGdiDdDDISetProcessSchedulingPriorityBand & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetProcessSchedulingPriorityBand, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetProcessSchedulingPriorityBand has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIAdjustFullscreenGamma
    table[MIME_SVC_NtGdiDdDDIAdjustFullscreenGamma & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIAdjustFullscreenGamma, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIAdjustFullscreenGamma has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIConfigureSharedResource
    table[MIME_SVC_NtGdiDdDDIConfigureSharedResource & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIConfigureSharedResource, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIConfigureSharedResource has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICheckSharedResourceAccess
    table[MIME_SVC_NtGdiDdDDICheckSharedResourceAccess & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICheckSharedResourceAccess, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICheckSharedResourceAccess has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIReleaseProcessVidPnSourceOwners
    table[MIME_SVC_NtGdiDdDDIReleaseProcessVidPnSourceOwners & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIReleaseProcessVidPnSourceOwners, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIReleaseProcessVidPnSourceOwners has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkGetProperties
    table[MIME_SVC_NtDxgkGetProperties & 0xFFF] = (SERVICE){(void *)NtDxgkGetProperties, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkGetProperties has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkSetProperties
    table[MIME_SVC_NtDxgkSetProperties & 0xFFF] = (SERVICE){(void *)NtDxgkSetProperties, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkSetProperties has no syscall number"
#endif
#ifdef MIME_SVC_NtBindCompositionSurface
    table[MIME_SVC_NtBindCompositionSurface & 0xFFF] = (SERVICE){(void *)NtBindCompositionSurface, STACK_ARGS(6), 1, 0};
#else
#warning "NtBindCompositionSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtUnBindCompositionSurface
    table[MIME_SVC_NtUnBindCompositionSurface & 0xFFF] = (SERVICE){(void *)NtUnBindCompositionSurface, STACK_ARGS(2), 1, 0};
#else
#warning "NtUnBindCompositionSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiConfigureOPMProtectedOutput
    table[MIME_SVC_NtGdiConfigureOPMProtectedOutput & 0xFFF] = (SERVICE){(void *)NtGdiConfigureOPMProtectedOutput, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiConfigureOPMProtectedOutput has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateOPMProtectedOutput
    table[MIME_SVC_NtGdiCreateOPMProtectedOutput & 0xFFF] = (SERVICE){(void *)NtGdiCreateOPMProtectedOutput, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiCreateOPMProtectedOutput has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateOPMProtectedOutputs
    table[MIME_SVC_NtGdiCreateOPMProtectedOutputs & 0xFFF] = (SERVICE){(void *)NtGdiCreateOPMProtectedOutputs, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiCreateOPMProtectedOutputs has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDDCCIGetCapabilitiesString
    table[MIME_SVC_NtGdiDDCCIGetCapabilitiesString & 0xFFF] = (SERVICE){(void *)NtGdiDDCCIGetCapabilitiesString, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiDDCCIGetCapabilitiesString has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDDCCIGetCapabilitiesStringLength
    table[MIME_SVC_NtGdiDDCCIGetCapabilitiesStringLength & 0xFFF] = (SERVICE){(void *)NtGdiDDCCIGetCapabilitiesStringLength, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiDDCCIGetCapabilitiesStringLength has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDDCCIGetTimingReport
    table[MIME_SVC_NtGdiDDCCIGetTimingReport & 0xFFF] = (SERVICE){(void *)NtGdiDDCCIGetTimingReport, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiDDCCIGetTimingReport has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDDCCIGetVCPFeature
    table[MIME_SVC_NtGdiDDCCIGetVCPFeature & 0xFFF] = (SERVICE){(void *)NtGdiDDCCIGetVCPFeature, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiDDCCIGetVCPFeature has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDDCCISaveCurrentSettings
    table[MIME_SVC_NtGdiDDCCISaveCurrentSettings & 0xFFF] = (SERVICE){(void *)NtGdiDDCCISaveCurrentSettings, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDDCCISaveCurrentSettings has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDDCCISetVCPFeature
    table[MIME_SVC_NtGdiDDCCISetVCPFeature & 0xFFF] = (SERVICE){(void *)NtGdiDDCCISetVCPFeature, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiDDCCISetVCPFeature has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDestroyOPMProtectedOutput
    table[MIME_SVC_NtGdiDestroyOPMProtectedOutput & 0xFFF] = (SERVICE){(void *)NtGdiDestroyOPMProtectedOutput, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDestroyOPMProtectedOutput has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDestroyPhysicalMonitor
    table[MIME_SVC_NtGdiDestroyPhysicalMonitor & 0xFFF] = (SERVICE){(void *)NtGdiDestroyPhysicalMonitor, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDestroyPhysicalMonitor has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetCOPPCompatibleOPMInformation
    table[MIME_SVC_NtGdiGetCOPPCompatibleOPMInformation & 0xFFF] = (SERVICE){(void *)NtGdiGetCOPPCompatibleOPMInformation, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetCOPPCompatibleOPMInformation has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetCertificate
    table[MIME_SVC_NtGdiGetCertificate & 0xFFF] = (SERVICE){(void *)NtGdiGetCertificate, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiGetCertificate has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetCertificateByHandle
    table[MIME_SVC_NtGdiGetCertificateByHandle & 0xFFF] = (SERVICE){(void *)NtGdiGetCertificateByHandle, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiGetCertificateByHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetCertificateSize
    table[MIME_SVC_NtGdiGetCertificateSize & 0xFFF] = (SERVICE){(void *)NtGdiGetCertificateSize, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetCertificateSize has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetCertificateSizeByHandle
    table[MIME_SVC_NtGdiGetCertificateSizeByHandle & 0xFFF] = (SERVICE){(void *)NtGdiGetCertificateSizeByHandle, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetCertificateSizeByHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetNumberOfPhysicalMonitors
    table[MIME_SVC_NtGdiGetNumberOfPhysicalMonitors & 0xFFF] = (SERVICE){(void *)NtGdiGetNumberOfPhysicalMonitors, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetNumberOfPhysicalMonitors has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetOPMInformation
    table[MIME_SVC_NtGdiGetOPMInformation & 0xFFF] = (SERVICE){(void *)NtGdiGetOPMInformation, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetOPMInformation has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetOPMRandomNumber
    table[MIME_SVC_NtGdiGetOPMRandomNumber & 0xFFF] = (SERVICE){(void *)NtGdiGetOPMRandomNumber, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetOPMRandomNumber has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetPhysicalMonitorDescription
    table[MIME_SVC_NtGdiGetPhysicalMonitorDescription & 0xFFF] = (SERVICE){(void *)NtGdiGetPhysicalMonitorDescription, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetPhysicalMonitorDescription has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetPhysicalMonitorFromTarget
    table[MIME_SVC_NtGdiGetPhysicalMonitorFromTarget & 0xFFF] = (SERVICE){(void *)NtGdiGetPhysicalMonitorFromTarget, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetPhysicalMonitorFromTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetPhysicalMonitors
    table[MIME_SVC_NtGdiGetPhysicalMonitors & 0xFFF] = (SERVICE){(void *)NtGdiGetPhysicalMonitors, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiGetPhysicalMonitors has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetSuggestedOPMProtectedOutputArraySize
    table[MIME_SVC_NtGdiGetSuggestedOPMProtectedOutputArraySize & 0xFFF] = (SERVICE){(void *)NtGdiGetSuggestedOPMProtectedOutputArraySize, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetSuggestedOPMProtectedOutputArraySize has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetOPMSigningKeyAndSequenceNumbers
    table[MIME_SVC_NtGdiSetOPMSigningKeyAndSequenceNumbers & 0xFFF] = (SERVICE){(void *)NtGdiSetOPMSigningKeyAndSequenceNumbers, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSetOPMSigningKeyAndSequenceNumbers has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDrainThreadCoreMessagingCompletions
    table[MIME_SVC_NtUserDrainThreadCoreMessagingCompletions & 0xFFF] = (SERVICE){(void *)NtUserDrainThreadCoreMessagingCompletions, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDrainThreadCoreMessagingCompletions has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDrainThreadCoreMessagingCompletions2
    table[MIME_SVC_NtUserDrainThreadCoreMessagingCompletions2 & 0xFFF] = (SERVICE){(void *)NtUserDrainThreadCoreMessagingCompletions2, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDrainThreadCoreMessagingCompletions2 has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInitThreadCoreMessagingIocp
    table[MIME_SVC_NtUserInitThreadCoreMessagingIocp & 0xFFF] = (SERVICE){(void *)NtUserInitThreadCoreMessagingIocp, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserInitThreadCoreMessagingIocp has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInitThreadCoreMessagingIocp2
    table[MIME_SVC_NtUserInitThreadCoreMessagingIocp2 & 0xFFF] = (SERVICE){(void *)NtUserInitThreadCoreMessagingIocp2, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserInitThreadCoreMessagingIocp2 has no syscall number"
#endif
#ifdef MIME_SVC_NtUserScheduleDispatchNotification
    table[MIME_SVC_NtUserScheduleDispatchNotification & 0xFFF] = (SERVICE){(void *)NtUserScheduleDispatchNotification, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserScheduleDispatchNotification has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiAbortDoc
    table[MIME_SVC_NtGdiAbortDoc & 0xFFF] = (SERVICE){(void *)NtGdiAbortDoc, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiAbortDoc has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiAddInitialFonts
    table[MIME_SVC_NtGdiAddInitialFonts & 0xFFF] = (SERVICE){(void *)NtGdiAddInitialFonts, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiAddInitialFonts has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCLIPOBJ_bEnum
    table[MIME_SVC_NtGdiCLIPOBJ_bEnum & 0xFFF] = (SERVICE){(void *)NtGdiCLIPOBJ_bEnum, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiCLIPOBJ_bEnum has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCLIPOBJ_cEnumStart
    table[MIME_SVC_NtGdiCLIPOBJ_cEnumStart & 0xFFF] = (SERVICE){(void *)NtGdiCLIPOBJ_cEnumStart, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiCLIPOBJ_cEnumStart has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCLIPOBJ_ppoGetPath
    table[MIME_SVC_NtGdiCLIPOBJ_ppoGetPath & 0xFFF] = (SERVICE){(void *)NtGdiCLIPOBJ_ppoGetPath, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiCLIPOBJ_ppoGetPath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCancelDC
    table[MIME_SVC_NtGdiCancelDC & 0xFFF] = (SERVICE){(void *)NtGdiCancelDC, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiCancelDC has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiClearBitmapAttributes
    table[MIME_SVC_NtGdiClearBitmapAttributes & 0xFFF] = (SERVICE){(void *)NtGdiClearBitmapAttributes, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiClearBitmapAttributes has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiClearBrushAttributes
    table[MIME_SVC_NtGdiClearBrushAttributes & 0xFFF] = (SERVICE){(void *)NtGdiClearBrushAttributes, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiClearBrushAttributes has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDescribePixelFormat
    table[MIME_SVC_NtGdiDescribePixelFormat & 0xFFF] = (SERVICE){(void *)NtGdiDescribePixelFormat, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiDescribePixelFormat has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDrawEscape
    table[MIME_SVC_NtGdiDrawEscape & 0xFFF] = (SERVICE){(void *)NtGdiDrawEscape, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiDrawEscape has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDrawStream
    table[MIME_SVC_NtGdiDrawStream & 0xFFF] = (SERVICE){(void *)NtGdiDrawStream, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiDrawStream has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEndDoc
    table[MIME_SVC_NtGdiEndDoc & 0xFFF] = (SERVICE){(void *)NtGdiEndDoc, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEndDoc has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEndPage
    table[MIME_SVC_NtGdiEndPage & 0xFFF] = (SERVICE){(void *)NtGdiEndPage, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEndPage has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngAlphaBlend
    table[MIME_SVC_NtGdiEngAlphaBlend & 0xFFF] = (SERVICE){(void *)NtGdiEngAlphaBlend, STACK_ARGS(7), 1, 0};
#else
#warning "NtGdiEngAlphaBlend has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngAssociateSurface
    table[MIME_SVC_NtGdiEngAssociateSurface & 0xFFF] = (SERVICE){(void *)NtGdiEngAssociateSurface, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiEngAssociateSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngBitBlt
    table[MIME_SVC_NtGdiEngBitBlt & 0xFFF] = (SERVICE){(void *)NtGdiEngBitBlt, STACK_ARGS(11), 1, 0};
#else
#warning "NtGdiEngBitBlt has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngCheckAbort
    table[MIME_SVC_NtGdiEngCheckAbort & 0xFFF] = (SERVICE){(void *)NtGdiEngCheckAbort, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEngCheckAbort has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngComputeGlyphSet
    table[MIME_SVC_NtGdiEngComputeGlyphSet & 0xFFF] = (SERVICE){(void *)NtGdiEngComputeGlyphSet, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiEngComputeGlyphSet has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngCopyBits
    table[MIME_SVC_NtGdiEngCopyBits & 0xFFF] = (SERVICE){(void *)NtGdiEngCopyBits, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiEngCopyBits has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngCreateBitmap
    table[MIME_SVC_NtGdiEngCreateBitmap & 0xFFF] = (SERVICE){(void *)NtGdiEngCreateBitmap, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiEngCreateBitmap has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngCreateClip
    table[MIME_SVC_NtGdiEngCreateClip & 0xFFF] = (SERVICE){(void *)NtGdiEngCreateClip, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiEngCreateClip has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngCreateDeviceBitmap
    table[MIME_SVC_NtGdiEngCreateDeviceBitmap & 0xFFF] = (SERVICE){(void *)NtGdiEngCreateDeviceBitmap, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiEngCreateDeviceBitmap has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngCreateDeviceSurface
    table[MIME_SVC_NtGdiEngCreateDeviceSurface & 0xFFF] = (SERVICE){(void *)NtGdiEngCreateDeviceSurface, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiEngCreateDeviceSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngCreatePalette
    table[MIME_SVC_NtGdiEngCreatePalette & 0xFFF] = (SERVICE){(void *)NtGdiEngCreatePalette, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiEngCreatePalette has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngDeleteClip
    table[MIME_SVC_NtGdiEngDeleteClip & 0xFFF] = (SERVICE){(void *)NtGdiEngDeleteClip, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEngDeleteClip has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngDeletePalette
    table[MIME_SVC_NtGdiEngDeletePalette & 0xFFF] = (SERVICE){(void *)NtGdiEngDeletePalette, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEngDeletePalette has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngDeletePath
    table[MIME_SVC_NtGdiEngDeletePath & 0xFFF] = (SERVICE){(void *)NtGdiEngDeletePath, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEngDeletePath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngDeleteSurface
    table[MIME_SVC_NtGdiEngDeleteSurface & 0xFFF] = (SERVICE){(void *)NtGdiEngDeleteSurface, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEngDeleteSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngEraseSurface
    table[MIME_SVC_NtGdiEngEraseSurface & 0xFFF] = (SERVICE){(void *)NtGdiEngEraseSurface, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiEngEraseSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngFillPath
    table[MIME_SVC_NtGdiEngFillPath & 0xFFF] = (SERVICE){(void *)NtGdiEngFillPath, STACK_ARGS(7), 1, 0};
#else
#warning "NtGdiEngFillPath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngGradientFill
    table[MIME_SVC_NtGdiEngGradientFill & 0xFFF] = (SERVICE){(void *)NtGdiEngGradientFill, STACK_ARGS(10), 1, 0};
#else
#warning "NtGdiEngGradientFill has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngLineTo
    table[MIME_SVC_NtGdiEngLineTo & 0xFFF] = (SERVICE){(void *)NtGdiEngLineTo, STACK_ARGS(9), 1, 0};
#else
#warning "NtGdiEngLineTo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngLockSurface
    table[MIME_SVC_NtGdiEngLockSurface & 0xFFF] = (SERVICE){(void *)NtGdiEngLockSurface, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEngLockSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngMarkBandingSurface
    table[MIME_SVC_NtGdiEngMarkBandingSurface & 0xFFF] = (SERVICE){(void *)NtGdiEngMarkBandingSurface, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEngMarkBandingSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngPaint
    table[MIME_SVC_NtGdiEngPaint & 0xFFF] = (SERVICE){(void *)NtGdiEngPaint, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiEngPaint has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngPlgBlt
    table[MIME_SVC_NtGdiEngPlgBlt & 0xFFF] = (SERVICE){(void *)NtGdiEngPlgBlt, STACK_ARGS(11), 1, 0};
#else
#warning "NtGdiEngPlgBlt has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngStretchBlt
    table[MIME_SVC_NtGdiEngStretchBlt & 0xFFF] = (SERVICE){(void *)NtGdiEngStretchBlt, STACK_ARGS(11), 1, 0};
#else
#warning "NtGdiEngStretchBlt has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngStretchBltROP
    table[MIME_SVC_NtGdiEngStretchBltROP & 0xFFF] = (SERVICE){(void *)NtGdiEngStretchBltROP, STACK_ARGS(13), 1, 0};
#else
#warning "NtGdiEngStretchBltROP has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngStrokeAndFillPath
    table[MIME_SVC_NtGdiEngStrokeAndFillPath & 0xFFF] = (SERVICE){(void *)NtGdiEngStrokeAndFillPath, STACK_ARGS(10), 1, 0};
#else
#warning "NtGdiEngStrokeAndFillPath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngStrokePath
    table[MIME_SVC_NtGdiEngStrokePath & 0xFFF] = (SERVICE){(void *)NtGdiEngStrokePath, STACK_ARGS(8), 1, 0};
#else
#warning "NtGdiEngStrokePath has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngTextOut
    table[MIME_SVC_NtGdiEngTextOut & 0xFFF] = (SERVICE){(void *)NtGdiEngTextOut, STACK_ARGS(10), 1, 0};
#else
#warning "NtGdiEngTextOut has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngTransparentBlt
    table[MIME_SVC_NtGdiEngTransparentBlt & 0xFFF] = (SERVICE){(void *)NtGdiEngTransparentBlt, STACK_ARGS(8), 1, 0};
#else
#warning "NtGdiEngTransparentBlt has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEngUnlockSurface
    table[MIME_SVC_NtGdiEngUnlockSurface & 0xFFF] = (SERVICE){(void *)NtGdiEngUnlockSurface, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEngUnlockSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEnumObjects
    table[MIME_SVC_NtGdiEnumObjects & 0xFFF] = (SERVICE){(void *)NtGdiEnumObjects, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiEnumObjects has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiExtEscape
    table[MIME_SVC_NtGdiExtEscape & 0xFFF] = (SERVICE){(void *)NtGdiExtEscape, STACK_ARGS(8), 1, 0};
#else
#warning "NtGdiExtEscape has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetBitmapDimension
    table[MIME_SVC_NtGdiGetBitmapDimension & 0xFFF] = (SERVICE){(void *)NtGdiGetBitmapDimension, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetBitmapDimension has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetBitmapDpiScaleValue
    table[MIME_SVC_NtGdiGetBitmapDpiScaleValue & 0xFFF] = (SERVICE){(void *)NtGdiGetBitmapDpiScaleValue, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiGetBitmapDpiScaleValue has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetCharacterPlacementW
    table[MIME_SVC_NtGdiGetCharacterPlacementW & 0xFFF] = (SERVICE){(void *)NtGdiGetCharacterPlacementW, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiGetCharacterPlacementW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetColorAdjustment
    table[MIME_SVC_NtGdiGetColorAdjustment & 0xFFF] = (SERVICE){(void *)NtGdiGetColorAdjustment, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetColorAdjustment has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetCurrentDpiInfo
    table[MIME_SVC_NtGdiGetCurrentDpiInfo & 0xFFF] = (SERVICE){(void *)NtGdiGetCurrentDpiInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetCurrentDpiInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetETM
    table[MIME_SVC_NtGdiGetETM & 0xFFF] = (SERVICE){(void *)NtGdiGetETM, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetETM has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetFontFileData
    table[MIME_SVC_NtGdiGetFontFileData & 0xFFF] = (SERVICE){(void *)NtGdiGetFontFileData, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiGetFontFileData has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetFontFileInfo
    table[MIME_SVC_NtGdiGetFontFileInfo & 0xFFF] = (SERVICE){(void *)NtGdiGetFontFileInfo, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiGetFontFileInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetFontResourceInfoInternalW
    table[MIME_SVC_NtGdiGetFontResourceInfoInternalW & 0xFFF] = (SERVICE){(void *)NtGdiGetFontResourceInfoInternalW, STACK_ARGS(7), 1, 0};
#else
#warning "NtGdiGetFontResourceInfoInternalW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetGlyphIndicesWInternal
    table[MIME_SVC_NtGdiGetGlyphIndicesWInternal & 0xFFF] = (SERVICE){(void *)NtGdiGetGlyphIndicesWInternal, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiGetGlyphIndicesWInternal has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetObjectBitmapHandle
    table[MIME_SVC_NtGdiGetObjectBitmapHandle & 0xFFF] = (SERVICE){(void *)NtGdiGetObjectBitmapHandle, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetObjectBitmapHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetProcessSessionFonts
    table[MIME_SVC_NtGdiGetProcessSessionFonts & 0xFFF] = (SERVICE){(void *)NtGdiGetProcessSessionFonts, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiGetProcessSessionFonts has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetWidthTable
    table[MIME_SVC_NtGdiGetWidthTable & 0xFFF] = (SERVICE){(void *)NtGdiGetWidthTable, STACK_ARGS(7), 1, 0};
#else
#warning "NtGdiGetWidthTable has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiHT_Get8BPPFormatPalette
    table[MIME_SVC_NtGdiHT_Get8BPPFormatPalette & 0xFFF] = (SERVICE){(void *)NtGdiHT_Get8BPPFormatPalette, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiHT_Get8BPPFormatPalette has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiHT_Get8BPPMaskPalette
    table[MIME_SVC_NtGdiHT_Get8BPPMaskPalette & 0xFFF] = (SERVICE){(void *)NtGdiHT_Get8BPPMaskPalette, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiHT_Get8BPPMaskPalette has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMakeInfoDC
    table[MIME_SVC_NtGdiMakeInfoDC & 0xFFF] = (SERVICE){(void *)NtGdiMakeInfoDC, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiMakeInfoDC has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMonoBitmap
    table[MIME_SVC_NtGdiMonoBitmap & 0xFFF] = (SERVICE){(void *)NtGdiMonoBitmap, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiMonoBitmap has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPATHOBJ_bEnum
    table[MIME_SVC_NtGdiPATHOBJ_bEnum & 0xFFF] = (SERVICE){(void *)NtGdiPATHOBJ_bEnum, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiPATHOBJ_bEnum has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPATHOBJ_bEnumClipLines
    table[MIME_SVC_NtGdiPATHOBJ_bEnumClipLines & 0xFFF] = (SERVICE){(void *)NtGdiPATHOBJ_bEnumClipLines, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiPATHOBJ_bEnumClipLines has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPATHOBJ_vEnumStart
    table[MIME_SVC_NtGdiPATHOBJ_vEnumStart & 0xFFF] = (SERVICE){(void *)NtGdiPATHOBJ_vEnumStart, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiPATHOBJ_vEnumStart has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPATHOBJ_vEnumStartClipLines
    table[MIME_SVC_NtGdiPATHOBJ_vEnumStartClipLines & 0xFFF] = (SERVICE){(void *)NtGdiPATHOBJ_vEnumStartClipLines, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiPATHOBJ_vEnumStartClipLines has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiPATHOBJ_vGetBounds
    table[MIME_SVC_NtGdiPATHOBJ_vGetBounds & 0xFFF] = (SERVICE){(void *)NtGdiPATHOBJ_vGetBounds, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiPATHOBJ_vGetBounds has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiQueryFonts
    table[MIME_SVC_NtGdiQueryFonts & 0xFFF] = (SERVICE){(void *)NtGdiQueryFonts, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiQueryFonts has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiResetDC
    table[MIME_SVC_NtGdiResetDC & 0xFFF] = (SERVICE){(void *)NtGdiResetDC, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiResetDC has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiScaleRgn
    table[MIME_SVC_NtGdiScaleRgn & 0xFFF] = (SERVICE){(void *)NtGdiScaleRgn, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiScaleRgn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiScaleValues
    table[MIME_SVC_NtGdiScaleValues & 0xFFF] = (SERVICE){(void *)NtGdiScaleValues, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiScaleValues has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetBitmapAttributes
    table[MIME_SVC_NtGdiSetBitmapAttributes & 0xFFF] = (SERVICE){(void *)NtGdiSetBitmapAttributes, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSetBitmapAttributes has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetBitmapDimension
    table[MIME_SVC_NtGdiSetBitmapDimension & 0xFFF] = (SERVICE){(void *)NtGdiSetBitmapDimension, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiSetBitmapDimension has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetBrushAttributes
    table[MIME_SVC_NtGdiSetBrushAttributes & 0xFFF] = (SERVICE){(void *)NtGdiSetBrushAttributes, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSetBrushAttributes has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetColorAdjustment
    table[MIME_SVC_NtGdiSetColorAdjustment & 0xFFF] = (SERVICE){(void *)NtGdiSetColorAdjustment, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiSetColorAdjustment has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetFontEnumeration
    table[MIME_SVC_NtGdiSetFontEnumeration & 0xFFF] = (SERVICE){(void *)NtGdiSetFontEnumeration, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiSetFontEnumeration has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetFontXform
    table[MIME_SVC_NtGdiSetFontXform & 0xFFF] = (SERVICE){(void *)NtGdiSetFontXform, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSetFontXform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetTextJustification
    table[MIME_SVC_NtGdiSetTextJustification & 0xFFF] = (SERVICE){(void *)NtGdiSetTextJustification, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSetTextJustification has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiStartDoc
    table[MIME_SVC_NtGdiStartDoc & 0xFFF] = (SERVICE){(void *)NtGdiStartDoc, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiStartDoc has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiStartPage
    table[MIME_SVC_NtGdiStartPage & 0xFFF] = (SERVICE){(void *)NtGdiStartPage, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiStartPage has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSwapBuffers
    table[MIME_SVC_NtGdiSwapBuffers & 0xFFF] = (SERVICE){(void *)NtGdiSwapBuffers, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiSwapBuffers has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiUpdateColors
    table[MIME_SVC_NtGdiUpdateColors & 0xFFF] = (SERVICE){(void *)NtGdiUpdateColors, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiUpdateColors has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiWaitForTextReady
    table[MIME_SVC_NtGdiWaitForTextReady & 0xFFF] = (SERVICE){(void *)NtGdiWaitForTextReady, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiWaitForTextReady has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiXLATEOBJ_cGetPalette
    table[MIME_SVC_NtGdiXLATEOBJ_cGetPalette & 0xFFF] = (SERVICE){(void *)NtGdiXLATEOBJ_cGetPalette, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiXLATEOBJ_cGetPalette has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiXLATEOBJ_hGetColorTransform
    table[MIME_SVC_NtGdiXLATEOBJ_hGetColorTransform & 0xFFF] = (SERVICE){(void *)NtGdiXLATEOBJ_hGetColorTransform, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiXLATEOBJ_hGetColorTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiXLATEOBJ_iXlate
    table[MIME_SVC_NtGdiXLATEOBJ_iXlate & 0xFFF] = (SERVICE){(void *)NtGdiXLATEOBJ_iXlate, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiXLATEOBJ_iXlate has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMAddInputObserver
    table[MIME_SVC_NtRIMAddInputObserver & 0xFFF] = (SERVICE){(void *)NtRIMAddInputObserver, STACK_ARGS(8), 1, 0};
#else
#warning "NtRIMAddInputObserver has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMAreSiblingDevices
    table[MIME_SVC_NtRIMAreSiblingDevices & 0xFFF] = (SERVICE){(void *)NtRIMAreSiblingDevices, STACK_ARGS(3), 1, 0};
#else
#warning "NtRIMAreSiblingDevices has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMDeviceIoControl
    table[MIME_SVC_NtRIMDeviceIoControl & 0xFFF] = (SERVICE){(void *)NtRIMDeviceIoControl, STACK_ARGS(9), 1, 0};
#else
#warning "NtRIMDeviceIoControl has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMEnableMonitorMappingForDevice
    table[MIME_SVC_NtRIMEnableMonitorMappingForDevice & 0xFFF] = (SERVICE){(void *)NtRIMEnableMonitorMappingForDevice, STACK_ARGS(3), 1, 0};
#else
#warning "NtRIMEnableMonitorMappingForDevice has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMFreeInputBuffer
    table[MIME_SVC_NtRIMFreeInputBuffer & 0xFFF] = (SERVICE){(void *)NtRIMFreeInputBuffer, STACK_ARGS(2), 1, 0};
#else
#warning "NtRIMFreeInputBuffer has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMGetDevicePreparsedData
    table[MIME_SVC_NtRIMGetDevicePreparsedData & 0xFFF] = (SERVICE){(void *)NtRIMGetDevicePreparsedData, STACK_ARGS(4), 1, 0};
#else
#warning "NtRIMGetDevicePreparsedData has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMGetDevicePreparsedDataLockfree
    table[MIME_SVC_NtRIMGetDevicePreparsedDataLockfree & 0xFFF] = (SERVICE){(void *)NtRIMGetDevicePreparsedDataLockfree, STACK_ARGS(3), 1, 0};
#else
#warning "NtRIMGetDevicePreparsedDataLockfree has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMGetDeviceProperties
    table[MIME_SVC_NtRIMGetDeviceProperties & 0xFFF] = (SERVICE){(void *)NtRIMGetDeviceProperties, STACK_ARGS(3), 1, 0};
#else
#warning "NtRIMGetDeviceProperties has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMGetDevicePropertiesLockfree
    table[MIME_SVC_NtRIMGetDevicePropertiesLockfree & 0xFFF] = (SERVICE){(void *)NtRIMGetDevicePropertiesLockfree, STACK_ARGS(2), 1, 0};
#else
#warning "NtRIMGetDevicePropertiesLockfree has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMGetPhysicalDeviceRect
    table[MIME_SVC_NtRIMGetPhysicalDeviceRect & 0xFFF] = (SERVICE){(void *)NtRIMGetPhysicalDeviceRect, STACK_ARGS(3), 1, 0};
#else
#warning "NtRIMGetPhysicalDeviceRect has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMGetSourceProcessId
    table[MIME_SVC_NtRIMGetSourceProcessId & 0xFFF] = (SERVICE){(void *)NtRIMGetSourceProcessId, STACK_ARGS(3), 1, 0};
#else
#warning "NtRIMGetSourceProcessId has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMObserveNextInput
    table[MIME_SVC_NtRIMObserveNextInput & 0xFFF] = (SERVICE){(void *)NtRIMObserveNextInput, STACK_ARGS(1), 1, 0};
#else
#warning "NtRIMObserveNextInput has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMOnAsyncPnpWorkNotification
    table[MIME_SVC_NtRIMOnAsyncPnpWorkNotification & 0xFFF] = (SERVICE){(void *)NtRIMOnAsyncPnpWorkNotification, STACK_ARGS(1), 1, 0};
#else
#warning "NtRIMOnAsyncPnpWorkNotification has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMOnPnpNotification
    table[MIME_SVC_NtRIMOnPnpNotification & 0xFFF] = (SERVICE){(void *)NtRIMOnPnpNotification, STACK_ARGS(1), 1, 0};
#else
#warning "NtRIMOnPnpNotification has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMOnTimerNotification
    table[MIME_SVC_NtRIMOnTimerNotification & 0xFFF] = (SERVICE){(void *)NtRIMOnTimerNotification, STACK_ARGS(1), 1, 0};
#else
#warning "NtRIMOnTimerNotification has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMQueryDevicePath
    table[MIME_SVC_NtRIMQueryDevicePath & 0xFFF] = (SERVICE){(void *)NtRIMQueryDevicePath, STACK_ARGS(2), 1, 0};
#else
#warning "NtRIMQueryDevicePath has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMReadInput
    table[MIME_SVC_NtRIMReadInput & 0xFFF] = (SERVICE){(void *)NtRIMReadInput, STACK_ARGS(7), 1, 0};
#else
#warning "NtRIMReadInput has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMRegisterForInputEx
    table[MIME_SVC_NtRIMRegisterForInputEx & 0xFFF] = (SERVICE){(void *)NtRIMRegisterForInputEx, STACK_ARGS(10), 1, 0};
#else
#warning "NtRIMRegisterForInputEx has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMRemoveInputObserver
    table[MIME_SVC_NtRIMRemoveInputObserver & 0xFFF] = (SERVICE){(void *)NtRIMRemoveInputObserver, STACK_ARGS(1), 1, 0};
#else
#warning "NtRIMRemoveInputObserver has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMSetDeadzoneRotation
    table[MIME_SVC_NtRIMSetDeadzoneRotation & 0xFFF] = (SERVICE){(void *)NtRIMSetDeadzoneRotation, STACK_ARGS(1), 1, 0};
#else
#warning "NtRIMSetDeadzoneRotation has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMSetExtendedDeviceProperty
    table[MIME_SVC_NtRIMSetExtendedDeviceProperty & 0xFFF] = (SERVICE){(void *)NtRIMSetExtendedDeviceProperty, STACK_ARGS(3), 1, 0};
#else
#warning "NtRIMSetExtendedDeviceProperty has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMSetTestModeStatus
    table[MIME_SVC_NtRIMSetTestModeStatus & 0xFFF] = (SERVICE){(void *)NtRIMSetTestModeStatus, STACK_ARGS(1), 1, 0};
#else
#warning "NtRIMSetTestModeStatus has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMUnregisterForInput
    table[MIME_SVC_NtRIMUnregisterForInput & 0xFFF] = (SERVICE){(void *)NtRIMUnregisterForInput, STACK_ARGS(1), 1, 0};
#else
#warning "NtRIMUnregisterForInput has no syscall number"
#endif
#ifdef MIME_SVC_NtRIMUpdateInputObserverRegistration
    table[MIME_SVC_NtRIMUpdateInputObserverRegistration & 0xFFF] = (SERVICE){(void *)NtRIMUpdateInputObserverRegistration, STACK_ARGS(4), 1, 0};
#else
#warning "NtRIMUpdateInputObserverRegistration has no syscall number"
#endif
#ifdef MIME_SVC_NtUserArrangeIconicWindows
    table[MIME_SVC_NtUserArrangeIconicWindows & 0xFFF] = (SERVICE){(void *)NtUserArrangeIconicWindows, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserArrangeIconicWindows has no syscall number"
#endif
#ifdef MIME_SVC_NtUserAssociateInputContext
    table[MIME_SVC_NtUserAssociateInputContext & 0xFFF] = (SERVICE){(void *)NtUserAssociateInputContext, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserAssociateInputContext has no syscall number"
#endif
#ifdef MIME_SVC_NtUserAutoPromoteMouseInPointer
    table[MIME_SVC_NtUserAutoPromoteMouseInPointer & 0xFFF] = (SERVICE){(void *)NtUserAutoPromoteMouseInPointer, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserAutoPromoteMouseInPointer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserAutoRotateScreen
    table[MIME_SVC_NtUserAutoRotateScreen & 0xFFF] = (SERVICE){(void *)NtUserAutoRotateScreen, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserAutoRotateScreen has no syscall number"
#endif
#ifdef MIME_SVC_NtUserBroadcastImeShowStatusChange
    table[MIME_SVC_NtUserBroadcastImeShowStatusChange & 0xFFF] = (SERVICE){(void *)NtUserBroadcastImeShowStatusChange, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserBroadcastImeShowStatusChange has no syscall number"
#endif
#ifdef MIME_SVC_NtUserBroadcastThemeChangeEvent
    table[MIME_SVC_NtUserBroadcastThemeChangeEvent & 0xFFF] = (SERVICE){(void *)NtUserBroadcastThemeChangeEvent, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserBroadcastThemeChangeEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtUserBuildHimcList
    table[MIME_SVC_NtUserBuildHimcList & 0xFFF] = (SERVICE){(void *)NtUserBuildHimcList, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserBuildHimcList has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCalcMenuBar
    table[MIME_SVC_NtUserCalcMenuBar & 0xFFF] = (SERVICE){(void *)NtUserCalcMenuBar, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserCalcMenuBar has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCalculatePopupWindowPosition
    table[MIME_SVC_NtUserCalculatePopupWindowPosition & 0xFFF] = (SERVICE){(void *)NtUserCalculatePopupWindowPosition, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserCalculatePopupWindowPosition has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCallMsgFilter
    table[MIME_SVC_NtUserCallMsgFilter & 0xFFF] = (SERVICE){(void *)NtUserCallMsgFilter, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserCallMsgFilter has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCanCurrentThreadChangeForeground
    table[MIME_SVC_NtUserCanCurrentThreadChangeForeground & 0xFFF] = (SERVICE){(void *)NtUserCanCurrentThreadChangeForeground, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserCanCurrentThreadChangeForeground has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCancelQueueEventCompletionPacket
    table[MIME_SVC_NtUserCancelQueueEventCompletionPacket & 0xFFF] = (SERVICE){(void *)NtUserCancelQueueEventCompletionPacket, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserCancelQueueEventCompletionPacket has no syscall number"
#endif
#ifdef MIME_SVC_NtUserChangeWindowMessageFilter
    table[MIME_SVC_NtUserChangeWindowMessageFilter & 0xFFF] = (SERVICE){(void *)NtUserChangeWindowMessageFilter, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserChangeWindowMessageFilter has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCheckImeShowStatusInThread
    table[MIME_SVC_NtUserCheckImeShowStatusInThread & 0xFFF] = (SERVICE){(void *)NtUserCheckImeShowStatusInThread, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserCheckImeShowStatusInThread has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCheckProcessForClipboardAccess
    table[MIME_SVC_NtUserCheckProcessForClipboardAccess & 0xFFF] = (SERVICE){(void *)NtUserCheckProcessForClipboardAccess, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserCheckProcessForClipboardAccess has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCheckProcessSession
    table[MIME_SVC_NtUserCheckProcessSession & 0xFFF] = (SERVICE){(void *)NtUserCheckProcessSession, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserCheckProcessSession has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCheckWindowThreadDesktop
    table[MIME_SVC_NtUserCheckWindowThreadDesktop & 0xFFF] = (SERVICE){(void *)NtUserCheckWindowThreadDesktop, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserCheckWindowThreadDesktop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserClearForeground
    table[MIME_SVC_NtUserClearForeground & 0xFFF] = (SERVICE){(void *)NtUserClearForeground, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserClearForeground has no syscall number"
#endif
#ifdef MIME_SVC_NtUserClearWakeMask
    table[MIME_SVC_NtUserClearWakeMask & 0xFFF] = (SERVICE){(void *)NtUserClearWakeMask, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserClearWakeMask has no syscall number"
#endif
#ifdef MIME_SVC_NtUserConsoleControl
    table[MIME_SVC_NtUserConsoleControl & 0xFFF] = (SERVICE){(void *)NtUserConsoleControl, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserConsoleControl has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateDCompositionHwndTarget
    table[MIME_SVC_NtUserCreateDCompositionHwndTarget & 0xFFF] = (SERVICE){(void *)NtUserCreateDCompositionHwndTarget, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserCreateDCompositionHwndTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateInputContext
    table[MIME_SVC_NtUserCreateInputContext & 0xFFF] = (SERVICE){(void *)NtUserCreateInputContext, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserCreateInputContext has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCsDdeUninitialize
    table[MIME_SVC_NtUserCsDdeUninitialize & 0xFFF] = (SERVICE){(void *)NtUserCsDdeUninitialize, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserCsDdeUninitialize has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDWP_GetEnabledPopupOffset
    table[MIME_SVC_NtUserDWP_GetEnabledPopupOffset & 0xFFF] = (SERVICE){(void *)NtUserDWP_GetEnabledPopupOffset, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDWP_GetEnabledPopupOffset has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDdeInitialize
    table[MIME_SVC_NtUserDdeInitialize & 0xFFF] = (SERVICE){(void *)NtUserDdeInitialize, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserDdeInitialize has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDestroyDCompositionHwndTarget
    table[MIME_SVC_NtUserDestroyDCompositionHwndTarget & 0xFFF] = (SERVICE){(void *)NtUserDestroyDCompositionHwndTarget, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserDestroyDCompositionHwndTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDestroyInputContext
    table[MIME_SVC_NtUserDestroyInputContext & 0xFFF] = (SERVICE){(void *)NtUserDestroyInputContext, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDestroyInputContext has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDisableProcessWindowFiltering
    table[MIME_SVC_NtUserDisableProcessWindowFiltering & 0xFFF] = (SERVICE){(void *)NtUserDisableProcessWindowFiltering, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDisableProcessWindowFiltering has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDisableThreadIme
    table[MIME_SVC_NtUserDisableThreadIme & 0xFFF] = (SERVICE){(void *)NtUserDisableThreadIme, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDisableThreadIme has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDiscardPointerFrameMessages
    table[MIME_SVC_NtUserDiscardPointerFrameMessages & 0xFFF] = (SERVICE){(void *)NtUserDiscardPointerFrameMessages, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDiscardPointerFrameMessages has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDisplayConfigSetDeviceInfo
    table[MIME_SVC_NtUserDisplayConfigSetDeviceInfo & 0xFFF] = (SERVICE){(void *)NtUserDisplayConfigSetDeviceInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDisplayConfigSetDeviceInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDoInitMessagePumpHook
    table[MIME_SVC_NtUserDoInitMessagePumpHook & 0xFFF] = (SERVICE){(void *)NtUserDoInitMessagePumpHook, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDoInitMessagePumpHook has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDoMenuOperation
    table[MIME_SVC_NtUserDoMenuOperation & 0xFFF] = (SERVICE){(void *)NtUserDoMenuOperation, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDoMenuOperation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDoSoundConnect
    table[MIME_SVC_NtUserDoSoundConnect & 0xFFF] = (SERVICE){(void *)NtUserDoSoundConnect, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDoSoundConnect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDoSoundDisconnect
    table[MIME_SVC_NtUserDoSoundDisconnect & 0xFFF] = (SERVICE){(void *)NtUserDoSoundDisconnect, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDoSoundDisconnect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDoUninitMessagePumpHook
    table[MIME_SVC_NtUserDoUninitMessagePumpHook & 0xFFF] = (SERVICE){(void *)NtUserDoUninitMessagePumpHook, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDoUninitMessagePumpHook has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDragObject
    table[MIME_SVC_NtUserDragObject & 0xFFF] = (SERVICE){(void *)NtUserDragObject, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserDragObject has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDrawAnimatedRects
    table[MIME_SVC_NtUserDrawAnimatedRects & 0xFFF] = (SERVICE){(void *)NtUserDrawAnimatedRects, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserDrawAnimatedRects has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDrawCaption
    table[MIME_SVC_NtUserDrawCaption & 0xFFF] = (SERVICE){(void *)NtUserDrawCaption, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserDrawCaption has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDrawCaptionTemp
    table[MIME_SVC_NtUserDrawCaptionTemp & 0xFFF] = (SERVICE){(void *)NtUserDrawCaptionTemp, STACK_ARGS(7), 1, 0};
#else
#warning "NtUserDrawCaptionTemp has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDrawMenuBarTemp
    table[MIME_SVC_NtUserDrawMenuBarTemp & 0xFFF] = (SERVICE){(void *)NtUserDrawMenuBarTemp, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserDrawMenuBarTemp has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDwmGetRemoteSessionOcclusionEvent
    table[MIME_SVC_NtUserDwmGetRemoteSessionOcclusionEvent & 0xFFF] = (SERVICE){(void *)NtUserDwmGetRemoteSessionOcclusionEvent, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDwmGetRemoteSessionOcclusionEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDwmGetRemoteSessionOcclusionState
    table[MIME_SVC_NtUserDwmGetRemoteSessionOcclusionState & 0xFFF] = (SERVICE){(void *)NtUserDwmGetRemoteSessionOcclusionState, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDwmGetRemoteSessionOcclusionState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDwmKernelShutdown
    table[MIME_SVC_NtUserDwmKernelShutdown & 0xFFF] = (SERVICE){(void *)NtUserDwmKernelShutdown, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDwmKernelShutdown has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDwmKernelStartup
    table[MIME_SVC_NtUserDwmKernelStartup & 0xFFF] = (SERVICE){(void *)NtUserDwmKernelStartup, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDwmKernelStartup has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDwmLockScreenUpdates
    table[MIME_SVC_NtUserDwmLockScreenUpdates & 0xFFF] = (SERVICE){(void *)NtUserDwmLockScreenUpdates, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDwmLockScreenUpdates has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDwmValidateWindow
    table[MIME_SVC_NtUserDwmValidateWindow & 0xFFF] = (SERVICE){(void *)NtUserDwmValidateWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserDwmValidateWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDwmWindowNotificationsEnabled
    table[MIME_SVC_NtUserDwmWindowNotificationsEnabled & 0xFFF] = (SERVICE){(void *)NtUserDwmWindowNotificationsEnabled, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDwmWindowNotificationsEnabled has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableMouseInPointerForThread
    table[MIME_SVC_NtUserEnableMouseInPointerForThread & 0xFFF] = (SERVICE){(void *)NtUserEnableMouseInPointerForThread, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserEnableMouseInPointerForThread has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableMouseInPointerForWindow
    table[MIME_SVC_NtUserEnableMouseInPointerForWindow & 0xFFF] = (SERVICE){(void *)NtUserEnableMouseInPointerForWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserEnableMouseInPointerForWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableMouseInputForCursorSuppression
    table[MIME_SVC_NtUserEnableMouseInputForCursorSuppression & 0xFFF] = (SERVICE){(void *)NtUserEnableMouseInputForCursorSuppression, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnableMouseInputForCursorSuppression has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableShellWindowManagementBehavior
    table[MIME_SVC_NtUserEnableShellWindowManagementBehavior & 0xFFF] = (SERVICE){(void *)NtUserEnableShellWindowManagementBehavior, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserEnableShellWindowManagementBehavior has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableWindowGDIScaledDpiMessage
    table[MIME_SVC_NtUserEnableWindowGDIScaledDpiMessage & 0xFFF] = (SERVICE){(void *)NtUserEnableWindowGDIScaledDpiMessage, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserEnableWindowGDIScaledDpiMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableWindowShellWindowManagementBehavior
    table[MIME_SVC_NtUserEnableWindowShellWindowManagementBehavior & 0xFFF] = (SERVICE){(void *)NtUserEnableWindowShellWindowManagementBehavior, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserEnableWindowShellWindowManagementBehavior has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnsureDpiMetricsForDpi
    table[MIME_SVC_NtUserEnsureDpiMetricsForDpi & 0xFFF] = (SERVICE){(void *)NtUserEnsureDpiMetricsForDpi, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnsureDpiMetricsForDpi has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnsureDpiServerInfoForDpi
    table[MIME_SVC_NtUserEnsureDpiServerInfoForDpi & 0xFFF] = (SERVICE){(void *)NtUserEnsureDpiServerInfoForDpi, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnsureDpiServerInfoForDpi has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnsureOemBitmapInfoForDpi
    table[MIME_SVC_NtUserEnsureOemBitmapInfoForDpi & 0xFFF] = (SERVICE){(void *)NtUserEnsureOemBitmapInfoForDpi, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnsureOemBitmapInfoForDpi has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnterMoveSizeLoop
    table[MIME_SVC_NtUserEnterMoveSizeLoop & 0xFFF] = (SERVICE){(void *)NtUserEnterMoveSizeLoop, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserEnterMoveSizeLoop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserFrostCrashedWindow
    table[MIME_SVC_NtUserFrostCrashedWindow & 0xFFF] = (SERVICE){(void *)NtUserFrostCrashedWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserFrostCrashedWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserFunctionalizeDisplayConfig
    table[MIME_SVC_NtUserFunctionalizeDisplayConfig & 0xFFF] = (SERVICE){(void *)NtUserFunctionalizeDisplayConfig, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserFunctionalizeDisplayConfig has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetActiveProcessesDpis
    table[MIME_SVC_NtUserGetActiveProcessesDpis & 0xFFF] = (SERVICE){(void *)NtUserGetActiveProcessesDpis, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetActiveProcessesDpis has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetAppImeLevel
    table[MIME_SVC_NtUserGetAppImeLevel & 0xFFF] = (SERVICE){(void *)NtUserGetAppImeLevel, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetAppImeLevel has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetCIMSSM
    table[MIME_SVC_NtUserGetCIMSSM & 0xFFF] = (SERVICE){(void *)NtUserGetCIMSSM, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetCIMSSM has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetClipboardAccessToken
    table[MIME_SVC_NtUserGetClipboardAccessToken & 0xFFF] = (SERVICE){(void *)NtUserGetClipboardAccessToken, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetClipboardAccessToken has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetClipboardMetadata
    table[MIME_SVC_NtUserGetClipboardMetadata & 0xFFF] = (SERVICE){(void *)NtUserGetClipboardMetadata, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetClipboardMetadata has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetCurrentDpiInfoForWindow
    table[MIME_SVC_NtUserGetCurrentDpiInfoForWindow & 0xFFF] = (SERVICE){(void *)NtUserGetCurrentDpiInfoForWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetCurrentDpiInfoForWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDCompositionHwndBitmap
    table[MIME_SVC_NtUserGetDCompositionHwndBitmap & 0xFFF] = (SERVICE){(void *)NtUserGetDCompositionHwndBitmap, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetDCompositionHwndBitmap has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDesktopID
    table[MIME_SVC_NtUserGetDesktopID & 0xFFF] = (SERVICE){(void *)NtUserGetDesktopID, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetDesktopID has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDesktopVisualTransform
    table[MIME_SVC_NtUserGetDesktopVisualTransform & 0xFFF] = (SERVICE){(void *)NtUserGetDesktopVisualTransform, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetDesktopVisualTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDeviceChangeInfo
    table[MIME_SVC_NtUserGetDeviceChangeInfo & 0xFFF] = (SERVICE){(void *)NtUserGetDeviceChangeInfo, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetDeviceChangeInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDisplayAutoRotationPreferencesByProcessId
    table[MIME_SVC_NtUserGetDisplayAutoRotationPreferencesByProcessId & 0xFFF] = (SERVICE){(void *)NtUserGetDisplayAutoRotationPreferencesByProcessId, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetDisplayAutoRotationPreferencesByProcessId has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDwmCursorShape
    table[MIME_SVC_NtUserGetDwmCursorShape & 0xFFF] = (SERVICE){(void *)NtUserGetDwmCursorShape, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetDwmCursorShape has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetExtendedPointerDeviceProperty
    table[MIME_SVC_NtUserGetExtendedPointerDeviceProperty & 0xFFF] = (SERVICE){(void *)NtUserGetExtendedPointerDeviceProperty, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetExtendedPointerDeviceProperty has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetGestureConfig
    table[MIME_SVC_NtUserGetGestureConfig & 0xFFF] = (SERVICE){(void *)NtUserGetGestureConfig, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserGetGestureConfig has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetGestureInfo
    table[MIME_SVC_NtUserGetGestureInfo & 0xFFF] = (SERVICE){(void *)NtUserGetGestureInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetGestureInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetHimetricScaleFactorFromPixelLocation
    table[MIME_SVC_NtUserGetHimetricScaleFactorFromPixelLocation & 0xFFF] = (SERVICE){(void *)NtUserGetHimetricScaleFactorFromPixelLocation, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserGetHimetricScaleFactorFromPixelLocation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetIMEShowStatus
    table[MIME_SVC_NtUserGetIMEShowStatus & 0xFFF] = (SERVICE){(void *)NtUserGetIMEShowStatus, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetIMEShowStatus has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetImeInfoEx
    table[MIME_SVC_NtUserGetImeInfoEx & 0xFFF] = (SERVICE){(void *)NtUserGetImeInfoEx, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetImeInfoEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetInputContainerId
    table[MIME_SVC_NtUserGetInputContainerId & 0xFFF] = (SERVICE){(void *)NtUserGetInputContainerId, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetInputContainerId has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetInputDesktop
    table[MIME_SVC_NtUserGetInputDesktop & 0xFFF] = (SERVICE){(void *)NtUserGetInputDesktop, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetInputDesktop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetInputEvent
    table[MIME_SVC_NtUserGetInputEvent & 0xFFF] = (SERVICE){(void *)NtUserGetInputEvent, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetInputEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetInputLocaleInfo
    table[MIME_SVC_NtUserGetInputLocaleInfo & 0xFFF] = (SERVICE){(void *)NtUserGetInputLocaleInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetInputLocaleInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetKeyboardInputThreadId
    table[MIME_SVC_NtUserGetKeyboardInputThreadId & 0xFFF] = (SERVICE){(void *)NtUserGetKeyboardInputThreadId, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetKeyboardInputThreadId has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetLatestInputMessageData
    table[MIME_SVC_NtUserGetLatestInputMessageData & 0xFFF] = (SERVICE){(void *)NtUserGetLatestInputMessageData, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetLatestInputMessageData has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetListBoxInfo
    table[MIME_SVC_NtUserGetListBoxInfo & 0xFFF] = (SERVICE){(void *)NtUserGetListBoxInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetListBoxInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetMenuIndex
    table[MIME_SVC_NtUserGetMenuIndex & 0xFFF] = (SERVICE){(void *)NtUserGetMenuIndex, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetMenuIndex has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetMouseMovePointsEx
    table[MIME_SVC_NtUserGetMouseMovePointsEx & 0xFFF] = (SERVICE){(void *)NtUserGetMouseMovePointsEx, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserGetMouseMovePointsEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetOwnerTransformedMonitorRect
    table[MIME_SVC_NtUserGetOwnerTransformedMonitorRect & 0xFFF] = (SERVICE){(void *)NtUserGetOwnerTransformedMonitorRect, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetOwnerTransformedMonitorRect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPhysicalDeviceRect
    table[MIME_SVC_NtUserGetPhysicalDeviceRect & 0xFFF] = (SERVICE){(void *)NtUserGetPhysicalDeviceRect, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetPhysicalDeviceRect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerCursorId
    table[MIME_SVC_NtUserGetPointerCursorId & 0xFFF] = (SERVICE){(void *)NtUserGetPointerCursorId, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetPointerCursorId has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerDevice
    table[MIME_SVC_NtUserGetPointerDevice & 0xFFF] = (SERVICE){(void *)NtUserGetPointerDevice, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetPointerDevice has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerDeviceCursors
    table[MIME_SVC_NtUserGetPointerDeviceCursors & 0xFFF] = (SERVICE){(void *)NtUserGetPointerDeviceCursors, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetPointerDeviceCursors has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerDeviceOrientation
    table[MIME_SVC_NtUserGetPointerDeviceOrientation & 0xFFF] = (SERVICE){(void *)NtUserGetPointerDeviceOrientation, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetPointerDeviceOrientation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerDeviceProperties
    table[MIME_SVC_NtUserGetPointerDeviceProperties & 0xFFF] = (SERVICE){(void *)NtUserGetPointerDeviceProperties, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetPointerDeviceProperties has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerFrameTimes
    table[MIME_SVC_NtUserGetPointerFrameTimes & 0xFFF] = (SERVICE){(void *)NtUserGetPointerFrameTimes, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetPointerFrameTimes has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerIdForPromotion
    table[MIME_SVC_NtUserGetPointerIdForPromotion & 0xFFF] = (SERVICE){(void *)NtUserGetPointerIdForPromotion, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetPointerIdForPromotion has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerProprietaryId
    table[MIME_SVC_NtUserGetPointerProprietaryId & 0xFFF] = (SERVICE){(void *)NtUserGetPointerProprietaryId, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetPointerProprietaryId has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerType
    table[MIME_SVC_NtUserGetPointerType & 0xFFF] = (SERVICE){(void *)NtUserGetPointerType, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetPointerType has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPriorityClipboardFormat
    table[MIME_SVC_NtUserGetPriorityClipboardFormat & 0xFFF] = (SERVICE){(void *)NtUserGetPriorityClipboardFormat, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetPriorityClipboardFormat has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetQueueIocp
    table[MIME_SVC_NtUserGetQueueIocp & 0xFFF] = (SERVICE){(void *)NtUserGetQueueIocp, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetQueueIocp has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetRawPointerDeviceData
    table[MIME_SVC_NtUserGetRawPointerDeviceData & 0xFFF] = (SERVICE){(void *)NtUserGetRawPointerDeviceData, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserGetRawPointerDeviceData has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetResizeDCompositionSynchronizationObject
    table[MIME_SVC_NtUserGetResizeDCompositionSynchronizationObject & 0xFFF] = (SERVICE){(void *)NtUserGetResizeDCompositionSynchronizationObject, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetResizeDCompositionSynchronizationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetSysMenuOffset
    table[MIME_SVC_NtUserGetSysMenuOffset & 0xFFF] = (SERVICE){(void *)NtUserGetSysMenuOffset, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetSysMenuOffset has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetTopLevelWindow
    table[MIME_SVC_NtUserGetTopLevelWindow & 0xFFF] = (SERVICE){(void *)NtUserGetTopLevelWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetTopLevelWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetTouchInputInfo
    table[MIME_SVC_NtUserGetTouchInputInfo & 0xFFF] = (SERVICE){(void *)NtUserGetTouchInputInfo, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetTouchInputInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetTouchValidationStatus
    table[MIME_SVC_NtUserGetTouchValidationStatus & 0xFFF] = (SERVICE){(void *)NtUserGetTouchValidationStatus, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetTouchValidationStatus has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetUniformSpaceMapping
    table[MIME_SVC_NtUserGetUniformSpaceMapping & 0xFFF] = (SERVICE){(void *)NtUserGetUniformSpaceMapping, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetUniformSpaceMapping has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetUnpredictedMessagePos
    table[MIME_SVC_NtUserGetUnpredictedMessagePos & 0xFFF] = (SERVICE){(void *)NtUserGetUnpredictedMessagePos, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserGetUnpredictedMessagePos has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWinStationInfo
    table[MIME_SVC_NtUserGetWinStationInfo & 0xFFF] = (SERVICE){(void *)NtUserGetWinStationInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetWinStationInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowBand
    table[MIME_SVC_NtUserGetWindowBand & 0xFFF] = (SERVICE){(void *)NtUserGetWindowBand, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetWindowBand has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowCompositionAttribute
    table[MIME_SVC_NtUserGetWindowCompositionAttribute & 0xFFF] = (SERVICE){(void *)NtUserGetWindowCompositionAttribute, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetWindowCompositionAttribute has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowCompositionInfo
    table[MIME_SVC_NtUserGetWindowCompositionInfo & 0xFFF] = (SERVICE){(void *)NtUserGetWindowCompositionInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetWindowCompositionInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowFeedbackSetting
    table[MIME_SVC_NtUserGetWindowFeedbackSetting & 0xFFF] = (SERVICE){(void *)NtUserGetWindowFeedbackSetting, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserGetWindowFeedbackSetting has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowMinimizeRect
    table[MIME_SVC_NtUserGetWindowMinimizeRect & 0xFFF] = (SERVICE){(void *)NtUserGetWindowMinimizeRect, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetWindowMinimizeRect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowProcessHandle
    table[MIME_SVC_NtUserGetWindowProcessHandle & 0xFFF] = (SERVICE){(void *)NtUserGetWindowProcessHandle, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetWindowProcessHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowThreadProcessId
    table[MIME_SVC_NtUserGetWindowThreadProcessId & 0xFFF] = (SERVICE){(void *)NtUserGetWindowThreadProcessId, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetWindowThreadProcessId has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGhostWindowFromHungWindow
    table[MIME_SVC_NtUserGhostWindowFromHungWindow & 0xFFF] = (SERVICE){(void *)NtUserGhostWindowFromHungWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGhostWindowFromHungWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserHardErrorControl
    table[MIME_SVC_NtUserHardErrorControl & 0xFFF] = (SERVICE){(void *)NtUserHardErrorControl, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserHardErrorControl has no syscall number"
#endif
#ifdef MIME_SVC_NtUserHideCursorNoCapture
    table[MIME_SVC_NtUserHideCursorNoCapture & 0xFFF] = (SERVICE){(void *)NtUserHideCursorNoCapture, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserHideCursorNoCapture has no syscall number"
#endif
#ifdef MIME_SVC_NtUserHungWindowFromGhostWindow
    table[MIME_SVC_NtUserHungWindowFromGhostWindow & 0xFFF] = (SERVICE){(void *)NtUserHungWindowFromGhostWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserHungWindowFromGhostWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserHwndQueryRedirectionInfo
    table[MIME_SVC_NtUserHwndQueryRedirectionInfo & 0xFFF] = (SERVICE){(void *)NtUserHwndQueryRedirectionInfo, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserHwndQueryRedirectionInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserHwndSetRedirectionInfo
    table[MIME_SVC_NtUserHwndSetRedirectionInfo & 0xFFF] = (SERVICE){(void *)NtUserHwndSetRedirectionInfo, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserHwndSetRedirectionInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserImpersonateDdeClientWindow
    table[MIME_SVC_NtUserImpersonateDdeClientWindow & 0xFFF] = (SERVICE){(void *)NtUserImpersonateDdeClientWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserImpersonateDdeClientWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInternalToUnicode
    table[MIME_SVC_NtUserInternalToUnicode & 0xFFF] = (SERVICE){(void *)NtUserInternalToUnicode, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserInternalToUnicode has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsMouseInputEnabled
    table[MIME_SVC_NtUserIsMouseInputEnabled & 0xFFF] = (SERVICE){(void *)NtUserIsMouseInputEnabled, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserIsMouseInputEnabled has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsNonClientDpiScalingEnabled
    table[MIME_SVC_NtUserIsNonClientDpiScalingEnabled & 0xFFF] = (SERVICE){(void *)NtUserIsNonClientDpiScalingEnabled, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserIsNonClientDpiScalingEnabled has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsUtilitySession
    table[MIME_SVC_NtUserIsUtilitySession & 0xFFF] = (SERVICE){(void *)NtUserIsUtilitySession, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserIsUtilitySession has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsWindowGDIScaledDpiMessageEnabled
    table[MIME_SVC_NtUserIsWindowGDIScaledDpiMessageEnabled & 0xFFF] = (SERVICE){(void *)NtUserIsWindowGDIScaledDpiMessageEnabled, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserIsWindowGDIScaledDpiMessageEnabled has no syscall number"
#endif
#ifdef MIME_SVC_NtUserKillSystemTimer
    table[MIME_SVC_NtUserKillSystemTimer & 0xFFF] = (SERVICE){(void *)NtUserKillSystemTimer, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserKillSystemTimer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLockCursor
    table[MIME_SVC_NtUserLockCursor & 0xFFF] = (SERVICE){(void *)NtUserLockCursor, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserLockCursor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLockWindowStation
    table[MIME_SVC_NtUserLockWindowStation & 0xFFF] = (SERVICE){(void *)NtUserLockWindowStation, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserLockWindowStation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLockWorkStation
    table[MIME_SVC_NtUserLockWorkStation & 0xFFF] = (SERVICE){(void *)NtUserLockWorkStation, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserLockWorkStation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMarkWindowForRawMouse
    table[MIME_SVC_NtUserMarkWindowForRawMouse & 0xFFF] = (SERVICE){(void *)NtUserMarkWindowForRawMouse, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserMarkWindowForRawMouse has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMinMaximize
    table[MIME_SVC_NtUserMinMaximize & 0xFFF] = (SERVICE){(void *)NtUserMinMaximize, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserMinMaximize has no syscall number"
#endif
#ifdef MIME_SVC_NtUserNotifyProcessCreate
    table[MIME_SVC_NtUserNotifyProcessCreate & 0xFFF] = (SERVICE){(void *)NtUserNotifyProcessCreate, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserNotifyProcessCreate has no syscall number"
#endif
#ifdef MIME_SVC_NtUserOpenThreadDesktop
    table[MIME_SVC_NtUserOpenThreadDesktop & 0xFFF] = (SERVICE){(void *)NtUserOpenThreadDesktop, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserOpenThreadDesktop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPaintDesktop
    table[MIME_SVC_NtUserPaintDesktop & 0xFFF] = (SERVICE){(void *)NtUserPaintDesktop, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserPaintDesktop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPaintMenuBar
    table[MIME_SVC_NtUserPaintMenuBar & 0xFFF] = (SERVICE){(void *)NtUserPaintMenuBar, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserPaintMenuBar has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPaintMonitor
    table[MIME_SVC_NtUserPaintMonitor & 0xFFF] = (SERVICE){(void *)NtUserPaintMonitor, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserPaintMonitor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserProcessConnect
    table[MIME_SVC_NtUserProcessConnect & 0xFFF] = (SERVICE){(void *)NtUserProcessConnect, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserProcessConnect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPromoteMouseInPointer
    table[MIME_SVC_NtUserPromoteMouseInPointer & 0xFFF] = (SERVICE){(void *)NtUserPromoteMouseInPointer, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserPromoteMouseInPointer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserQueryInformationThread
    table[MIME_SVC_NtUserQueryInformationThread & 0xFFF] = (SERVICE){(void *)NtUserQueryInformationThread, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserQueryInformationThread has no syscall number"
#endif
#ifdef MIME_SVC_NtUserQueryInputContext
    table[MIME_SVC_NtUserQueryInputContext & 0xFFF] = (SERVICE){(void *)NtUserQueryInputContext, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserQueryInputContext has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRaiseLowerShellWindow
    table[MIME_SVC_NtUserRaiseLowerShellWindow & 0xFFF] = (SERVICE){(void *)NtUserRaiseLowerShellWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRaiseLowerShellWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRealInternalGetMessage
    table[MIME_SVC_NtUserRealInternalGetMessage & 0xFFF] = (SERVICE){(void *)NtUserRealInternalGetMessage, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserRealInternalGetMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRealWaitMessageEx
    table[MIME_SVC_NtUserRealWaitMessageEx & 0xFFF] = (SERVICE){(void *)NtUserRealWaitMessageEx, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRealWaitMessageEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserReassociateQueueEventCompletionPacket
    table[MIME_SVC_NtUserReassociateQueueEventCompletionPacket & 0xFFF] = (SERVICE){(void *)NtUserReassociateQueueEventCompletionPacket, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserReassociateQueueEventCompletionPacket has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRedrawFrame
    table[MIME_SVC_NtUserRedrawFrame & 0xFFF] = (SERVICE){(void *)NtUserRedrawFrame, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRedrawFrame has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRedrawFrameAndHook
    table[MIME_SVC_NtUserRedrawFrameAndHook & 0xFFF] = (SERVICE){(void *)NtUserRedrawFrameAndHook, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRedrawFrameAndHook has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRedrawTitle
    table[MIME_SVC_NtUserRedrawTitle & 0xFFF] = (SERVICE){(void *)NtUserRedrawTitle, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRedrawTitle has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterCoreMessagingEndPoint
    table[MIME_SVC_NtUserRegisterCoreMessagingEndPoint & 0xFFF] = (SERVICE){(void *)NtUserRegisterCoreMessagingEndPoint, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterCoreMessagingEndPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterErrorReportingDialog
    table[MIME_SVC_NtUserRegisterErrorReportingDialog & 0xFFF] = (SERVICE){(void *)NtUserRegisterErrorReportingDialog, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterErrorReportingDialog has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterGhostWindow
    table[MIME_SVC_NtUserRegisterGhostWindow & 0xFFF] = (SERVICE){(void *)NtUserRegisterGhostWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterGhostWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterHotKey
    table[MIME_SVC_NtUserRegisterHotKey & 0xFFF] = (SERVICE){(void *)NtUserRegisterHotKey, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserRegisterHotKey has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterLogonProcess
    table[MIME_SVC_NtUserRegisterLogonProcess & 0xFFF] = (SERVICE){(void *)NtUserRegisterLogonProcess, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterLogonProcess has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterServicesProcess
    table[MIME_SVC_NtUserRegisterServicesProcess & 0xFFF] = (SERVICE){(void *)NtUserRegisterServicesProcess, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRegisterServicesProcess has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterSessionPort
    table[MIME_SVC_NtUserRegisterSessionPort & 0xFFF] = (SERVICE){(void *)NtUserRegisterSessionPort, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRegisterSessionPort has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterSystemThread
    table[MIME_SVC_NtUserRegisterSystemThread & 0xFFF] = (SERVICE){(void *)NtUserRegisterSystemThread, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRegisterSystemThread has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterTasklist
    table[MIME_SVC_NtUserRegisterTasklist & 0xFFF] = (SERVICE){(void *)NtUserRegisterTasklist, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRegisterTasklist has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterUserApiHook
    table[MIME_SVC_NtUserRegisterUserApiHook & 0xFFF] = (SERVICE){(void *)NtUserRegisterUserApiHook, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserRegisterUserApiHook has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoveQueueCompletion
    table[MIME_SVC_NtUserRemoveQueueCompletion & 0xFFF] = (SERVICE){(void *)NtUserRemoveQueueCompletion, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserRemoveQueueCompletion has no syscall number"
#endif
#ifdef MIME_SVC_NtUserResetDblClk
    table[MIME_SVC_NtUserResetDblClk & 0xFFF] = (SERVICE){(void *)NtUserResetDblClk, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserResetDblClk has no syscall number"
#endif
#ifdef MIME_SVC_NtUserScaleSystemMetricForDPIWithoutCache
    table[MIME_SVC_NtUserScaleSystemMetricForDPIWithoutCache & 0xFFF] = (SERVICE){(void *)NtUserScaleSystemMetricForDPIWithoutCache, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserScaleSystemMetricForDPIWithoutCache has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetActiveProcessForMonitor
    table[MIME_SVC_NtUserSetActiveProcessForMonitor & 0xFFF] = (SERVICE){(void *)NtUserSetActiveProcessForMonitor, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetActiveProcessForMonitor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetAdditionalPowerThrottlingProcess
    table[MIME_SVC_NtUserSetAdditionalPowerThrottlingProcess & 0xFFF] = (SERVICE){(void *)NtUserSetAdditionalPowerThrottlingProcess, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetAdditionalPowerThrottlingProcess has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetAppImeLevel
    table[MIME_SVC_NtUserSetAppImeLevel & 0xFFF] = (SERVICE){(void *)NtUserSetAppImeLevel, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetAppImeLevel has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetAutoRotation
    table[MIME_SVC_NtUserSetAutoRotation & 0xFFF] = (SERVICE){(void *)NtUserSetAutoRotation, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetAutoRotation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetChildWindowNoActivate
    table[MIME_SVC_NtUserSetChildWindowNoActivate & 0xFFF] = (SERVICE){(void *)NtUserSetChildWindowNoActivate, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetChildWindowNoActivate has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetDesktopColorTransform
    table[MIME_SVC_NtUserSetDesktopColorTransform & 0xFFF] = (SERVICE){(void *)NtUserSetDesktopColorTransform, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetDesktopColorTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetDisplayConfig
    table[MIME_SVC_NtUserSetDisplayConfig & 0xFFF] = (SERVICE){(void *)NtUserSetDisplayConfig, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserSetDisplayConfig has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetDisplayMapping
    table[MIME_SVC_NtUserSetDisplayMapping & 0xFFF] = (SERVICE){(void *)NtUserSetDisplayMapping, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetDisplayMapping has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetDoubleClickTime
    table[MIME_SVC_NtUserSetDoubleClickTime & 0xFFF] = (SERVICE){(void *)NtUserSetDoubleClickTime, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetDoubleClickTime has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetImeInfoEx
    table[MIME_SVC_NtUserSetImeInfoEx & 0xFFF] = (SERVICE){(void *)NtUserSetImeInfoEx, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetImeInfoEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetImeOwnerWindow
    table[MIME_SVC_NtUserSetImeOwnerWindow & 0xFFF] = (SERVICE){(void *)NtUserSetImeOwnerWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetImeOwnerWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetInformationThread
    table[MIME_SVC_NtUserSetInformationThread & 0xFFF] = (SERVICE){(void *)NtUserSetInformationThread, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetInformationThread has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetInternalWindowPos
    table[MIME_SVC_NtUserSetInternalWindowPos & 0xFFF] = (SERVICE){(void *)NtUserSetInternalWindowPos, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetInternalWindowPos has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetJobUILimits
    table[MIME_SVC_NtUserSetJobUILimits & 0xFFF] = (SERVICE){(void *)NtUserSetJobUILimits, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetJobUILimits has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetMonitorWorkArea
    table[MIME_SVC_NtUserSetMonitorWorkArea & 0xFFF] = (SERVICE){(void *)NtUserSetMonitorWorkArea, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetMonitorWorkArea has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProcessInteractionFlags
    table[MIME_SVC_NtUserSetProcessInteractionFlags & 0xFFF] = (SERVICE){(void *)NtUserSetProcessInteractionFlags, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetProcessInteractionFlags has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProcessRestrictionExemption
    table[MIME_SVC_NtUserSetProcessRestrictionExemption & 0xFFF] = (SERVICE){(void *)NtUserSetProcessRestrictionExemption, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetProcessRestrictionExemption has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProcessUIAccessZorder
    table[MIME_SVC_NtUserSetProcessUIAccessZorder & 0xFFF] = (SERVICE){(void *)NtUserSetProcessUIAccessZorder, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserSetProcessUIAccessZorder has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProcessWin32Capabilities
    table[MIME_SVC_NtUserSetProcessWin32Capabilities & 0xFFF] = (SERVICE){(void *)NtUserSetProcessWin32Capabilities, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetProcessWin32Capabilities has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetProgmanWindow
    table[MIME_SVC_NtUserSetProgmanWindow & 0xFFF] = (SERVICE){(void *)NtUserSetProgmanWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetProgmanWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetShellChangeNotifyHWND
    table[MIME_SVC_NtUserSetShellChangeNotifyHWND & 0xFFF] = (SERVICE){(void *)NtUserSetShellChangeNotifyHWND, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetShellChangeNotifyHWND has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetShellSpecialWindow
    table[MIME_SVC_NtUserSetShellSpecialWindow & 0xFFF] = (SERVICE){(void *)NtUserSetShellSpecialWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetShellSpecialWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetSysMenu
    table[MIME_SVC_NtUserSetSysMenu & 0xFFF] = (SERVICE){(void *)NtUserSetSysMenu, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetSysMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetSystemCursor
    table[MIME_SVC_NtUserSetSystemCursor & 0xFFF] = (SERVICE){(void *)NtUserSetSystemCursor, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetSystemCursor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetSystemMenu
    table[MIME_SVC_NtUserSetSystemMenu & 0xFFF] = (SERVICE){(void *)NtUserSetSystemMenu, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetSystemMenu has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetSystemTimer
    table[MIME_SVC_NtUserSetSystemTimer & 0xFFF] = (SERVICE){(void *)NtUserSetSystemTimer, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetSystemTimer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetTaskmanWindow
    table[MIME_SVC_NtUserSetTaskmanWindow & 0xFFF] = (SERVICE){(void *)NtUserSetTaskmanWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetTaskmanWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetThreadInputBlocked
    table[MIME_SVC_NtUserSetThreadInputBlocked & 0xFFF] = (SERVICE){(void *)NtUserSetThreadInputBlocked, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetThreadInputBlocked has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetThreadLayoutHandles
    table[MIME_SVC_NtUserSetThreadLayoutHandles & 0xFFF] = (SERVICE){(void *)NtUserSetThreadLayoutHandles, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetThreadLayoutHandles has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetUserObjectCapability
    table[MIME_SVC_NtUserSetUserObjectCapability & 0xFFF] = (SERVICE){(void *)NtUserSetUserObjectCapability, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetUserObjectCapability has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetVisible
    table[MIME_SVC_NtUserSetVisible & 0xFFF] = (SERVICE){(void *)NtUserSetVisible, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetVisible has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowBand
    table[MIME_SVC_NtUserSetWindowBand & 0xFFF] = (SERVICE){(void *)NtUserSetWindowBand, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetWindowBand has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowCompositionAttribute
    table[MIME_SVC_NtUserSetWindowCompositionAttribute & 0xFFF] = (SERVICE){(void *)NtUserSetWindowCompositionAttribute, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetWindowCompositionAttribute has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowCompositionTransition
    table[MIME_SVC_NtUserSetWindowCompositionTransition & 0xFFF] = (SERVICE){(void *)NtUserSetWindowCompositionTransition, STACK_ARGS(7), 1, 0};
#else
#warning "NtUserSetWindowCompositionTransition has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowFeedbackSetting
    table[MIME_SVC_NtUserSetWindowFeedbackSetting & 0xFFF] = (SERVICE){(void *)NtUserSetWindowFeedbackSetting, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserSetWindowFeedbackSetting has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowMessageCapability
    table[MIME_SVC_NtUserSetWindowMessageCapability & 0xFFF] = (SERVICE){(void *)NtUserSetWindowMessageCapability, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetWindowMessageCapability has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowRgnEx
    table[MIME_SVC_NtUserSetWindowRgnEx & 0xFFF] = (SERVICE){(void *)NtUserSetWindowRgnEx, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetWindowRgnEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowShowState
    table[MIME_SVC_NtUserSetWindowShowState & 0xFFF] = (SERVICE){(void *)NtUserSetWindowShowState, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetWindowShowState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowsHookAW
    table[MIME_SVC_NtUserSetWindowsHookAW & 0xFFF] = (SERVICE){(void *)NtUserSetWindowsHookAW, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetWindowsHookAW has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShellForegroundBoostProcess
    table[MIME_SVC_NtUserShellForegroundBoostProcess & 0xFFF] = (SERVICE){(void *)NtUserShellForegroundBoostProcess, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserShellForegroundBoostProcess has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShellMigrateWindow
    table[MIME_SVC_NtUserShellMigrateWindow & 0xFFF] = (SERVICE){(void *)NtUserShellMigrateWindow, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserShellMigrateWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShellRegisterHotKey
    table[MIME_SVC_NtUserShellRegisterHotKey & 0xFFF] = (SERVICE){(void *)NtUserShellRegisterHotKey, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserShellRegisterHotKey has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShellSetWindowPos
    table[MIME_SVC_NtUserShellSetWindowPos & 0xFFF] = (SERVICE){(void *)NtUserShellSetWindowPos, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserShellSetWindowPos has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShowSystemCursor
    table[MIME_SVC_NtUserShowSystemCursor & 0xFFF] = (SERVICE){(void *)NtUserShowSystemCursor, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserShowSystemCursor has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSignalRedirectionStartComplete
    table[MIME_SVC_NtUserSignalRedirectionStartComplete & 0xFFF] = (SERVICE){(void *)NtUserSignalRedirectionStartComplete, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserSignalRedirectionStartComplete has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSoundSentry
    table[MIME_SVC_NtUserSoundSentry & 0xFFF] = (SERVICE){(void *)NtUserSoundSentry, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserSoundSentry has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSwapMouseButton
    table[MIME_SVC_NtUserSwapMouseButton & 0xFFF] = (SERVICE){(void *)NtUserSwapMouseButton, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSwapMouseButton has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSwitchToThisWindow
    table[MIME_SVC_NtUserSwitchToThisWindow & 0xFFF] = (SERVICE){(void *)NtUserSwitchToThisWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSwitchToThisWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserTestForInteractiveUser
    table[MIME_SVC_NtUserTestForInteractiveUser & 0xFFF] = (SERVICE){(void *)NtUserTestForInteractiveUser, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserTestForInteractiveUser has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUnhookWindowsHook
    table[MIME_SVC_NtUserUnhookWindowsHook & 0xFFF] = (SERVICE){(void *)NtUserUnhookWindowsHook, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserUnhookWindowsHook has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUnlockWindowStation
    table[MIME_SVC_NtUserUnlockWindowStation & 0xFFF] = (SERVICE){(void *)NtUserUnlockWindowStation, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserUnlockWindowStation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUnregisterHotKey
    table[MIME_SVC_NtUserUnregisterHotKey & 0xFFF] = (SERVICE){(void *)NtUserUnregisterHotKey, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserUnregisterHotKey has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUnregisterSessionPort
    table[MIME_SVC_NtUserUnregisterSessionPort & 0xFFF] = (SERVICE){(void *)NtUserUnregisterSessionPort, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserUnregisterSessionPort has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUnregisterUserApiHook
    table[MIME_SVC_NtUserUnregisterUserApiHook & 0xFFF] = (SERVICE){(void *)NtUserUnregisterUserApiHook, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserUnregisterUserApiHook has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUpdateClientRect
    table[MIME_SVC_NtUserUpdateClientRect & 0xFFF] = (SERVICE){(void *)NtUserUpdateClientRect, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserUpdateClientRect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUpdateDefaultDesktopThumbnail
    table[MIME_SVC_NtUserUpdateDefaultDesktopThumbnail & 0xFFF] = (SERVICE){(void *)NtUserUpdateDefaultDesktopThumbnail, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserUpdateDefaultDesktopThumbnail has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUpdateInputContext
    table[MIME_SVC_NtUserUpdateInputContext & 0xFFF] = (SERVICE){(void *)NtUserUpdateInputContext, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserUpdateInputContext has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUpdatePerUserImmEnabling
    table[MIME_SVC_NtUserUpdatePerUserImmEnabling & 0xFFF] = (SERVICE){(void *)NtUserUpdatePerUserImmEnabling, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserUpdatePerUserImmEnabling has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUpdatePerUserSystemParameters
    table[MIME_SVC_NtUserUpdatePerUserSystemParameters & 0xFFF] = (SERVICE){(void *)NtUserUpdatePerUserSystemParameters, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserUpdatePerUserSystemParameters has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUpdateWindows
    table[MIME_SVC_NtUserUpdateWindows & 0xFFF] = (SERVICE){(void *)NtUserUpdateWindows, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserUpdateWindows has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUserHandleGrantAccess
    table[MIME_SVC_NtUserUserHandleGrantAccess & 0xFFF] = (SERVICE){(void *)NtUserUserHandleGrantAccess, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserUserHandleGrantAccess has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUserPowerCalloutWorker
    table[MIME_SVC_NtUserUserPowerCalloutWorker & 0xFFF] = (SERVICE){(void *)NtUserUserPowerCalloutWorker, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserUserPowerCalloutWorker has no syscall number"
#endif
#ifdef MIME_SVC_NtUserValidateHandleSecure
    table[MIME_SVC_NtUserValidateHandleSecure & 0xFFF] = (SERVICE){(void *)NtUserValidateHandleSecure, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserValidateHandleSecure has no syscall number"
#endif
#ifdef MIME_SVC_NtUserWaitAvailableMessageEx
    table[MIME_SVC_NtUserWaitAvailableMessageEx & 0xFFF] = (SERVICE){(void *)NtUserWaitAvailableMessageEx, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserWaitAvailableMessageEx has no syscall number"
#endif
#ifdef MIME_SVC_NtUserWaitForRedirectionStartComplete
    table[MIME_SVC_NtUserWaitForRedirectionStartComplete & 0xFFF] = (SERVICE){(void *)NtUserWaitForRedirectionStartComplete, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserWaitForRedirectionStartComplete has no syscall number"
#endif
#ifdef MIME_SVC_NtUserWakeRITForShutdown
    table[MIME_SVC_NtUserWakeRITForShutdown & 0xFFF] = (SERVICE){(void *)NtUserWakeRITForShutdown, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserWakeRITForShutdown has no syscall number"
#endif
#ifdef MIME_SVC_NtUserWindowFromPhysicalPoint
    table[MIME_SVC_NtUserWindowFromPhysicalPoint & 0xFFF] = (SERVICE){(void *)NtUserWindowFromPhysicalPoint, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserWindowFromPhysicalPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionAddCrossDeviceVisualChild
    table[MIME_SVC_NtDCompositionAddCrossDeviceVisualChild & 0xFFF] = (SERVICE){(void *)NtDCompositionAddCrossDeviceVisualChild, STACK_ARGS(7), 1, 0};
#else
#warning "NtDCompositionAddCrossDeviceVisualChild has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionBeginFrame
    table[MIME_SVC_NtDCompositionBeginFrame & 0xFFF] = (SERVICE){(void *)NtDCompositionBeginFrame, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionBeginFrame has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionBoostCompositorClock
    table[MIME_SVC_NtDCompositionBoostCompositorClock & 0xFFF] = (SERVICE){(void *)NtDCompositionBoostCompositorClock, STACK_ARGS(1), 1, 0};
#else
#warning "NtDCompositionBoostCompositorClock has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionCommitChannel
    table[MIME_SVC_NtDCompositionCommitChannel & 0xFFF] = (SERVICE){(void *)NtDCompositionCommitChannel, STACK_ARGS(8), 1, 0};
#else
#warning "NtDCompositionCommitChannel has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionCommitSynchronizationObject
    table[MIME_SVC_NtDCompositionCommitSynchronizationObject & 0xFFF] = (SERVICE){(void *)NtDCompositionCommitSynchronizationObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtDCompositionCommitSynchronizationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionConfirmFrame
    table[MIME_SVC_NtDCompositionConfirmFrame & 0xFFF] = (SERVICE){(void *)NtDCompositionConfirmFrame, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionConfirmFrame has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionConnectPipe
    table[MIME_SVC_NtDCompositionConnectPipe & 0xFFF] = (SERVICE){(void *)NtDCompositionConnectPipe, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionConnectPipe has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionCreateAndBindSharedSection
    table[MIME_SVC_NtDCompositionCreateAndBindSharedSection & 0xFFF] = (SERVICE){(void *)NtDCompositionCreateAndBindSharedSection, STACK_ARGS(4), 1, 0};
#else
#warning "NtDCompositionCreateAndBindSharedSection has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionCreateBufferCollection
    table[MIME_SVC_NtDCompositionCreateBufferCollection & 0xFFF] = (SERVICE){(void *)NtDCompositionCreateBufferCollection, STACK_ARGS(5), 1, 0};
#else
#warning "NtDCompositionCreateBufferCollection has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionCreateChannel
    table[MIME_SVC_NtDCompositionCreateChannel & 0xFFF] = (SERVICE){(void *)NtDCompositionCreateChannel, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionCreateChannel has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionCreateConnection
    table[MIME_SVC_NtDCompositionCreateConnection & 0xFFF] = (SERVICE){(void *)NtDCompositionCreateConnection, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionCreateConnection has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionCreateSharedResourceHandle
    table[MIME_SVC_NtDCompositionCreateSharedResourceHandle & 0xFFF] = (SERVICE){(void *)NtDCompositionCreateSharedResourceHandle, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionCreateSharedResourceHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionCreateSynchronizationObject
    table[MIME_SVC_NtDCompositionCreateSynchronizationObject & 0xFFF] = (SERVICE){(void *)NtDCompositionCreateSynchronizationObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtDCompositionCreateSynchronizationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionDestroyChannel
    table[MIME_SVC_NtDCompositionDestroyChannel & 0xFFF] = (SERVICE){(void *)NtDCompositionDestroyChannel, STACK_ARGS(1), 1, 0};
#else
#warning "NtDCompositionDestroyChannel has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionDestroyConnection
    table[MIME_SVC_NtDCompositionDestroyConnection & 0xFFF] = (SERVICE){(void *)NtDCompositionDestroyConnection, STACK_ARGS(1), 1, 0};
#else
#warning "NtDCompositionDestroyConnection has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionDuplicateHandleToProcess
    table[MIME_SVC_NtDCompositionDuplicateHandleToProcess & 0xFFF] = (SERVICE){(void *)NtDCompositionDuplicateHandleToProcess, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionDuplicateHandleToProcess has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionDuplicateSwapchainHandleToDwm
    table[MIME_SVC_NtDCompositionDuplicateSwapchainHandleToDwm & 0xFFF] = (SERVICE){(void *)NtDCompositionDuplicateSwapchainHandleToDwm, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionDuplicateSwapchainHandleToDwm has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionEnableMMCSS
    table[MIME_SVC_NtDCompositionEnableMMCSS & 0xFFF] = (SERVICE){(void *)NtDCompositionEnableMMCSS, STACK_ARGS(1), 1, 0};
#else
#warning "NtDCompositionEnableMMCSS has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionGetBatchId
    table[MIME_SVC_NtDCompositionGetBatchId & 0xFFF] = (SERVICE){(void *)NtDCompositionGetBatchId, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionGetBatchId has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionGetChannels
    table[MIME_SVC_NtDCompositionGetChannels & 0xFFF] = (SERVICE){(void *)NtDCompositionGetChannels, STACK_ARGS(4), 1, 0};
#else
#warning "NtDCompositionGetChannels has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionGetConnectionBatch
    table[MIME_SVC_NtDCompositionGetConnectionBatch & 0xFFF] = (SERVICE){(void *)NtDCompositionGetConnectionBatch, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionGetConnectionBatch has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionGetDeletedResources
    table[MIME_SVC_NtDCompositionGetDeletedResources & 0xFFF] = (SERVICE){(void *)NtDCompositionGetDeletedResources, STACK_ARGS(4), 1, 0};
#else
#warning "NtDCompositionGetDeletedResources has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionGetFrameId
    table[MIME_SVC_NtDCompositionGetFrameId & 0xFFF] = (SERVICE){(void *)NtDCompositionGetFrameId, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionGetFrameId has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionGetFrameIdFromBatchId
    table[MIME_SVC_NtDCompositionGetFrameIdFromBatchId & 0xFFF] = (SERVICE){(void *)NtDCompositionGetFrameIdFromBatchId, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionGetFrameIdFromBatchId has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionGetFrameLegacyTokens
    table[MIME_SVC_NtDCompositionGetFrameLegacyTokens & 0xFFF] = (SERVICE){(void *)NtDCompositionGetFrameLegacyTokens, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionGetFrameLegacyTokens has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionGetFrameStatistics
    table[MIME_SVC_NtDCompositionGetFrameStatistics & 0xFFF] = (SERVICE){(void *)NtDCompositionGetFrameStatistics, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionGetFrameStatistics has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionGetFrameSurfaceUpdates
    table[MIME_SVC_NtDCompositionGetFrameSurfaceUpdates & 0xFFF] = (SERVICE){(void *)NtDCompositionGetFrameSurfaceUpdates, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionGetFrameSurfaceUpdates has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionGetStatistics
    table[MIME_SVC_NtDCompositionGetStatistics & 0xFFF] = (SERVICE){(void *)NtDCompositionGetStatistics, STACK_ARGS(5), 1, 0};
#else
#warning "NtDCompositionGetStatistics has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionGetTargetStatistics
    table[MIME_SVC_NtDCompositionGetTargetStatistics & 0xFFF] = (SERVICE){(void *)NtDCompositionGetTargetStatistics, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionGetTargetStatistics has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionNotifySuperWetInkWork
    table[MIME_SVC_NtDCompositionNotifySuperWetInkWork & 0xFFF] = (SERVICE){(void *)NtDCompositionNotifySuperWetInkWork, STACK_ARGS(1), 1, 0};
#else
#warning "NtDCompositionNotifySuperWetInkWork has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionProcessChannelBatchBuffer
    table[MIME_SVC_NtDCompositionProcessChannelBatchBuffer & 0xFFF] = (SERVICE){(void *)NtDCompositionProcessChannelBatchBuffer, STACK_ARGS(4), 1, 0};
#else
#warning "NtDCompositionProcessChannelBatchBuffer has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionRegisterThumbnailVisual
    table[MIME_SVC_NtDCompositionRegisterThumbnailVisual & 0xFFF] = (SERVICE){(void *)NtDCompositionRegisterThumbnailVisual, STACK_ARGS(9), 1, 0};
#else
#warning "NtDCompositionRegisterThumbnailVisual has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionRegisterVirtualDesktopVisual
    table[MIME_SVC_NtDCompositionRegisterVirtualDesktopVisual & 0xFFF] = (SERVICE){(void *)NtDCompositionRegisterVirtualDesktopVisual, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionRegisterVirtualDesktopVisual has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionReleaseAllResources
    table[MIME_SVC_NtDCompositionReleaseAllResources & 0xFFF] = (SERVICE){(void *)NtDCompositionReleaseAllResources, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionReleaseAllResources has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionRemoveCrossDeviceVisualChild
    table[MIME_SVC_NtDCompositionRemoveCrossDeviceVisualChild & 0xFFF] = (SERVICE){(void *)NtDCompositionRemoveCrossDeviceVisualChild, STACK_ARGS(4), 1, 0};
#else
#warning "NtDCompositionRemoveCrossDeviceVisualChild has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionSendDwmLpcMessage
    table[MIME_SVC_NtDCompositionSendDwmLpcMessage & 0xFFF] = (SERVICE){(void *)NtDCompositionSendDwmLpcMessage, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionSendDwmLpcMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionSetBlurredWallpaperSurface
    table[MIME_SVC_NtDCompositionSetBlurredWallpaperSurface & 0xFFF] = (SERVICE){(void *)NtDCompositionSetBlurredWallpaperSurface, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionSetBlurredWallpaperSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionSetChannelCommitCompletionEvent
    table[MIME_SVC_NtDCompositionSetChannelCommitCompletionEvent & 0xFFF] = (SERVICE){(void *)NtDCompositionSetChannelCommitCompletionEvent, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionSetChannelCommitCompletionEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionSetChannelConnectionId
    table[MIME_SVC_NtDCompositionSetChannelConnectionId & 0xFFF] = (SERVICE){(void *)NtDCompositionSetChannelConnectionId, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionSetChannelConnectionId has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionSetChildRootVisual
    table[MIME_SVC_NtDCompositionSetChildRootVisual & 0xFFF] = (SERVICE){(void *)NtDCompositionSetChildRootVisual, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionSetChildRootVisual has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionSetDebugCounter
    table[MIME_SVC_NtDCompositionSetDebugCounter & 0xFFF] = (SERVICE){(void *)NtDCompositionSetDebugCounter, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionSetDebugCounter has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionSuspendAnimations
    table[MIME_SVC_NtDCompositionSuspendAnimations & 0xFFF] = (SERVICE){(void *)NtDCompositionSuspendAnimations, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionSuspendAnimations has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionSyncWait
    table[MIME_SVC_NtDCompositionSyncWait & 0xFFF] = (SERVICE){(void *)NtDCompositionSyncWait, STACK_ARGS(1), 1, 0};
#else
#warning "NtDCompositionSyncWait has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionSynchronize
    table[MIME_SVC_NtDCompositionSynchronize & 0xFFF] = (SERVICE){(void *)NtDCompositionSynchronize, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionSynchronize has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionTelemetrySetApplicationId
    table[MIME_SVC_NtDCompositionTelemetrySetApplicationId & 0xFFF] = (SERVICE){(void *)NtDCompositionTelemetrySetApplicationId, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionTelemetrySetApplicationId has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionUpdatePointerCapture
    table[MIME_SVC_NtDCompositionUpdatePointerCapture & 0xFFF] = (SERVICE){(void *)NtDCompositionUpdatePointerCapture, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionUpdatePointerCapture has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionWaitForChannel
    table[MIME_SVC_NtDCompositionWaitForChannel & 0xFFF] = (SERVICE){(void *)NtDCompositionWaitForChannel, STACK_ARGS(2), 1, 0};
#else
#warning "NtDCompositionWaitForChannel has no syscall number"
#endif
#ifdef MIME_SVC_NtDCompositionWaitForCompositorClock
    table[MIME_SVC_NtDCompositionWaitForCompositorClock & 0xFFF] = (SERVICE){(void *)NtDCompositionWaitForCompositorClock, STACK_ARGS(3), 1, 0};
#else
#warning "NtDCompositionWaitForCompositorClock has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectAddContent
    table[MIME_SVC_NtFlipObjectAddContent & 0xFFF] = (SERVICE){(void *)NtFlipObjectAddContent, STACK_ARGS(4), 1, 0};
#else
#warning "NtFlipObjectAddContent has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectAddPoolBuffer
    table[MIME_SVC_NtFlipObjectAddPoolBuffer & 0xFFF] = (SERVICE){(void *)NtFlipObjectAddPoolBuffer, STACK_ARGS(6), 1, 0};
#else
#warning "NtFlipObjectAddPoolBuffer has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectConsumerAcquirePresent
    table[MIME_SVC_NtFlipObjectConsumerAcquirePresent & 0xFFF] = (SERVICE){(void *)NtFlipObjectConsumerAcquirePresent, STACK_ARGS(5), 1, 0};
#else
#warning "NtFlipObjectConsumerAcquirePresent has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectConsumerAdjustUsageReference
    table[MIME_SVC_NtFlipObjectConsumerAdjustUsageReference & 0xFFF] = (SERVICE){(void *)NtFlipObjectConsumerAdjustUsageReference, STACK_ARGS(3), 1, 0};
#else
#warning "NtFlipObjectConsumerAdjustUsageReference has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectConsumerBeginProcessPresent
    table[MIME_SVC_NtFlipObjectConsumerBeginProcessPresent & 0xFFF] = (SERVICE){(void *)NtFlipObjectConsumerBeginProcessPresent, STACK_ARGS(3), 1, 0};
#else
#warning "NtFlipObjectConsumerBeginProcessPresent has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectConsumerEndProcessPresent
    table[MIME_SVC_NtFlipObjectConsumerEndProcessPresent & 0xFFF] = (SERVICE){(void *)NtFlipObjectConsumerEndProcessPresent, STACK_ARGS(2), 1, 0};
#else
#warning "NtFlipObjectConsumerEndProcessPresent has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectConsumerPostMessage
    table[MIME_SVC_NtFlipObjectConsumerPostMessage & 0xFFF] = (SERVICE){(void *)NtFlipObjectConsumerPostMessage, STACK_ARGS(3), 1, 0};
#else
#warning "NtFlipObjectConsumerPostMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectConsumerQueryBufferInfo
    table[MIME_SVC_NtFlipObjectConsumerQueryBufferInfo & 0xFFF] = (SERVICE){(void *)NtFlipObjectConsumerQueryBufferInfo, STACK_ARGS(4), 1, 0};
#else
#warning "NtFlipObjectConsumerQueryBufferInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectCreate
    table[MIME_SVC_NtFlipObjectCreate & 0xFFF] = (SERVICE){(void *)NtFlipObjectCreate, STACK_ARGS(4), 1, 0};
#else
#warning "NtFlipObjectCreate has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectDisconnectEndpoint
    table[MIME_SVC_NtFlipObjectDisconnectEndpoint & 0xFFF] = (SERVICE){(void *)NtFlipObjectDisconnectEndpoint, STACK_ARGS(2), 1, 0};
#else
#warning "NtFlipObjectDisconnectEndpoint has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectEnablePresentStatisticsType
    table[MIME_SVC_NtFlipObjectEnablePresentStatisticsType & 0xFFF] = (SERVICE){(void *)NtFlipObjectEnablePresentStatisticsType, STACK_ARGS(3), 1, 0};
#else
#warning "NtFlipObjectEnablePresentStatisticsType has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectOpen
    table[MIME_SVC_NtFlipObjectOpen & 0xFFF] = (SERVICE){(void *)NtFlipObjectOpen, STACK_ARGS(4), 1, 0};
#else
#warning "NtFlipObjectOpen has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectPresentCancel
    table[MIME_SVC_NtFlipObjectPresentCancel & 0xFFF] = (SERVICE){(void *)NtFlipObjectPresentCancel, STACK_ARGS(2), 1, 0};
#else
#warning "NtFlipObjectPresentCancel has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectQueryBufferAvailableEvent
    table[MIME_SVC_NtFlipObjectQueryBufferAvailableEvent & 0xFFF] = (SERVICE){(void *)NtFlipObjectQueryBufferAvailableEvent, STACK_ARGS(3), 1, 0};
#else
#warning "NtFlipObjectQueryBufferAvailableEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectQueryEndpointConnected
    table[MIME_SVC_NtFlipObjectQueryEndpointConnected & 0xFFF] = (SERVICE){(void *)NtFlipObjectQueryEndpointConnected, STACK_ARGS(2), 1, 0};
#else
#warning "NtFlipObjectQueryEndpointConnected has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectQueryLostEvent
    table[MIME_SVC_NtFlipObjectQueryLostEvent & 0xFFF] = (SERVICE){(void *)NtFlipObjectQueryLostEvent, STACK_ARGS(2), 1, 0};
#else
#warning "NtFlipObjectQueryLostEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectQueryNextMessageToProducer
    table[MIME_SVC_NtFlipObjectQueryNextMessageToProducer & 0xFFF] = (SERVICE){(void *)NtFlipObjectQueryNextMessageToProducer, STACK_ARGS(2), 1, 0};
#else
#warning "NtFlipObjectQueryNextMessageToProducer has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectReadNextMessageToProducer
    table[MIME_SVC_NtFlipObjectReadNextMessageToProducer & 0xFFF] = (SERVICE){(void *)NtFlipObjectReadNextMessageToProducer, STACK_ARGS(3), 1, 0};
#else
#warning "NtFlipObjectReadNextMessageToProducer has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectRemoveContent
    table[MIME_SVC_NtFlipObjectRemoveContent & 0xFFF] = (SERVICE){(void *)NtFlipObjectRemoveContent, STACK_ARGS(2), 1, 0};
#else
#warning "NtFlipObjectRemoveContent has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectRemovePoolBuffer
    table[MIME_SVC_NtFlipObjectRemovePoolBuffer & 0xFFF] = (SERVICE){(void *)NtFlipObjectRemovePoolBuffer, STACK_ARGS(2), 1, 0};
#else
#warning "NtFlipObjectRemovePoolBuffer has no syscall number"
#endif
#ifdef MIME_SVC_NtFlipObjectSetContent
    table[MIME_SVC_NtFlipObjectSetContent & 0xFFF] = (SERVICE){(void *)NtFlipObjectSetContent, STACK_ARGS(5), 1, 0};
#else
#warning "NtFlipObjectSetContent has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkAcquireExclusiveEngineAccess
    table[MIME_SVC_NtDxgkAcquireExclusiveEngineAccess & 0xFFF] = (SERVICE){(void *)NtDxgkAcquireExclusiveEngineAccess, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkAcquireExclusiveEngineAccess has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkCancelPresents
    table[MIME_SVC_NtDxgkCancelPresents & 0xFFF] = (SERVICE){(void *)NtDxgkCancelPresents, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkCancelPresents has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkCheckEngineAccess
    table[MIME_SVC_NtDxgkCheckEngineAccess & 0xFFF] = (SERVICE){(void *)NtDxgkCheckEngineAccess, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkCheckEngineAccess has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkCheckSinglePlaneForMultiPlaneOverlaySupport
    table[MIME_SVC_NtDxgkCheckSinglePlaneForMultiPlaneOverlaySupport & 0xFFF] = (SERVICE){(void *)NtDxgkCheckSinglePlaneForMultiPlaneOverlaySupport, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkCheckSinglePlaneForMultiPlaneOverlaySupport has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkConnectDoorbell
    table[MIME_SVC_NtDxgkConnectDoorbell & 0xFFF] = (SERVICE){(void *)NtDxgkConnectDoorbell, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkConnectDoorbell has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkCreateDoorbell
    table[MIME_SVC_NtDxgkCreateDoorbell & 0xFFF] = (SERVICE){(void *)NtDxgkCreateDoorbell, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkCreateDoorbell has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkCreateNativeFence
    table[MIME_SVC_NtDxgkCreateNativeFence & 0xFFF] = (SERVICE){(void *)NtDxgkCreateNativeFence, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkCreateNativeFence has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkCreateTrackedWorkload
    table[MIME_SVC_NtDxgkCreateTrackedWorkload & 0xFFF] = (SERVICE){(void *)NtDxgkCreateTrackedWorkload, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkCreateTrackedWorkload has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkDDisplayEnum2
    table[MIME_SVC_NtDxgkDDisplayEnum2 & 0xFFF] = (SERVICE){(void *)NtDxgkDDisplayEnum2, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkDDisplayEnum2 has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkDestroyDoorbell
    table[MIME_SVC_NtDxgkDestroyDoorbell & 0xFFF] = (SERVICE){(void *)NtDxgkDestroyDoorbell, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkDestroyDoorbell has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkDestroyTrackedWorkload
    table[MIME_SVC_NtDxgkDestroyTrackedWorkload & 0xFFF] = (SERVICE){(void *)NtDxgkDestroyTrackedWorkload, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkDestroyTrackedWorkload has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkDisableProcessDebugBlobCollection
    table[MIME_SVC_NtDxgkDisableProcessDebugBlobCollection & 0xFFF] = (SERVICE){(void *)NtDxgkDisableProcessDebugBlobCollection, STACK_ARGS(0), 1, 0};
#else
#warning "NtDxgkDisableProcessDebugBlobCollection has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkDispMgrOperation
    table[MIME_SVC_NtDxgkDispMgrOperation & 0xFFF] = (SERVICE){(void *)NtDxgkDispMgrOperation, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkDispMgrOperation has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkDisplayMuxSwitchExecute
    table[MIME_SVC_NtDxgkDisplayMuxSwitchExecute & 0xFFF] = (SERVICE){(void *)NtDxgkDisplayMuxSwitchExecute, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkDisplayMuxSwitchExecute has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkDisplayMuxSwitchFinish
    table[MIME_SVC_NtDxgkDisplayMuxSwitchFinish & 0xFFF] = (SERVICE){(void *)NtDxgkDisplayMuxSwitchFinish, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkDisplayMuxSwitchFinish has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkDisplayMuxSwitchPrepare
    table[MIME_SVC_NtDxgkDisplayMuxSwitchPrepare & 0xFFF] = (SERVICE){(void *)NtDxgkDisplayMuxSwitchPrepare, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkDisplayMuxSwitchPrepare has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkDisplayPortOperation
    table[MIME_SVC_NtDxgkDisplayPortOperation & 0xFFF] = (SERVICE){(void *)NtDxgkDisplayPortOperation, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkDisplayPortOperation has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkDuplicateHandle
    table[MIME_SVC_NtDxgkDuplicateHandle & 0xFFF] = (SERVICE){(void *)NtDxgkDuplicateHandle, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkDuplicateHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkEnableProcessDebugBlobCollection
    table[MIME_SVC_NtDxgkEnableProcessDebugBlobCollection & 0xFFF] = (SERVICE){(void *)NtDxgkEnableProcessDebugBlobCollection, STACK_ARGS(0), 1, 0};
#else
#warning "NtDxgkEnableProcessDebugBlobCollection has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkEnumProcesses
    table[MIME_SVC_NtDxgkEnumProcesses & 0xFFF] = (SERVICE){(void *)NtDxgkEnumProcesses, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkEnumProcesses has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkGetAvailableTrackedWorkloadIndex
    table[MIME_SVC_NtDxgkGetAvailableTrackedWorkloadIndex & 0xFFF] = (SERVICE){(void *)NtDxgkGetAvailableTrackedWorkloadIndex, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkGetAvailableTrackedWorkloadIndex has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkGetNativeFenceLogDetail
    table[MIME_SVC_NtDxgkGetNativeFenceLogDetail & 0xFFF] = (SERVICE){(void *)NtDxgkGetNativeFenceLogDetail, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkGetNativeFenceLogDetail has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkGetProcessList
    table[MIME_SVC_NtDxgkGetProcessList & 0xFFF] = (SERVICE){(void *)NtDxgkGetProcessList, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkGetProcessList has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkGetTrackedWorkloadStatistics
    table[MIME_SVC_NtDxgkGetTrackedWorkloadStatistics & 0xFFF] = (SERVICE){(void *)NtDxgkGetTrackedWorkloadStatistics, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkGetTrackedWorkloadStatistics has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkMapProcessDebugBlob
    table[MIME_SVC_NtDxgkMapProcessDebugBlob & 0xFFF] = (SERVICE){(void *)NtDxgkMapProcessDebugBlob, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkMapProcessDebugBlob has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkNotifyWorkSubmission
    table[MIME_SVC_NtDxgkNotifyWorkSubmission & 0xFFF] = (SERVICE){(void *)NtDxgkNotifyWorkSubmission, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkNotifyWorkSubmission has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkOpenNativeFenceFromNtHandle
    table[MIME_SVC_NtDxgkOpenNativeFenceFromNtHandle & 0xFFF] = (SERVICE){(void *)NtDxgkOpenNativeFenceFromNtHandle, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkOpenNativeFenceFromNtHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkOutputDuplPresentToHwQueue
    table[MIME_SVC_NtDxgkOutputDuplPresentToHwQueue & 0xFFF] = (SERVICE){(void *)NtDxgkOutputDuplPresentToHwQueue, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkOutputDuplPresentToHwQueue has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkPinResources
    table[MIME_SVC_NtDxgkPinResources & 0xFFF] = (SERVICE){(void *)NtDxgkPinResources, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkPinResources has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkRegisterVailProcess
    table[MIME_SVC_NtDxgkRegisterVailProcess & 0xFFF] = (SERVICE){(void *)NtDxgkRegisterVailProcess, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkRegisterVailProcess has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkResetTrackedWorkloadStatistics
    table[MIME_SVC_NtDxgkResetTrackedWorkloadStatistics & 0xFFF] = (SERVICE){(void *)NtDxgkResetTrackedWorkloadStatistics, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkResetTrackedWorkloadStatistics has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkSubmitPresentBltToHwQueue
    table[MIME_SVC_NtDxgkSubmitPresentBltToHwQueue & 0xFFF] = (SERVICE){(void *)NtDxgkSubmitPresentBltToHwQueue, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkSubmitPresentBltToHwQueue has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkSubmitPresentToHwQueue
    table[MIME_SVC_NtDxgkSubmitPresentToHwQueue & 0xFFF] = (SERVICE){(void *)NtDxgkSubmitPresentToHwQueue, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkSubmitPresentToHwQueue has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkUnmapProcessDebugBlob
    table[MIME_SVC_NtDxgkUnmapProcessDebugBlob & 0xFFF] = (SERVICE){(void *)NtDxgkUnmapProcessDebugBlob, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkUnmapProcessDebugBlob has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkUnpinResources
    table[MIME_SVC_NtDxgkUnpinResources & 0xFFF] = (SERVICE){(void *)NtDxgkUnpinResources, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkUnpinResources has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkUpdateTrackedWorkload
    table[MIME_SVC_NtDxgkUpdateTrackedWorkload & 0xFFF] = (SERVICE){(void *)NtDxgkUpdateTrackedWorkload, STACK_ARGS(1), 1, 0};
#else
#warning "NtDxgkUpdateTrackedWorkload has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkVailConnect
    table[MIME_SVC_NtDxgkVailConnect & 0xFFF] = (SERVICE){(void *)NtDxgkVailConnect, STACK_ARGS(0), 1, 0};
#else
#warning "NtDxgkVailConnect has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkVailDisconnect
    table[MIME_SVC_NtDxgkVailDisconnect & 0xFFF] = (SERVICE){(void *)NtDxgkVailDisconnect, STACK_ARGS(0), 1, 0};
#else
#warning "NtDxgkVailDisconnect has no syscall number"
#endif
#ifdef MIME_SVC_NtDxgkVailPromoteCompositionSurface
    table[MIME_SVC_NtDxgkVailPromoteCompositionSurface & 0xFFF] = (SERVICE){(void *)NtDxgkVailPromoteCompositionSurface, STACK_ARGS(2), 1, 0};
#else
#warning "NtDxgkVailPromoteCompositionSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIAbandonSwapChain
    table[MIME_SVC_NtGdiDdDDIAbandonSwapChain & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIAbandonSwapChain, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIAbandonSwapChain has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIAcquireSwapChain
    table[MIME_SVC_NtGdiDdDDIAcquireSwapChain & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIAcquireSwapChain, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIAcquireSwapChain has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIAddSurfaceToSwapChain
    table[MIME_SVC_NtGdiDdDDIAddSurfaceToSwapChain & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIAddSurfaceToSwapChain, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIAddSurfaceToSwapChain has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateBundleObject
    table[MIME_SVC_NtGdiDdDDICreateBundleObject & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateBundleObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateBundleObject has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateHwContext
    table[MIME_SVC_NtGdiDdDDICreateHwContext & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateHwContext, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateHwContext has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateHwQueue
    table[MIME_SVC_NtGdiDdDDICreateHwQueue & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateHwQueue, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateHwQueue has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateOutputDupl
    table[MIME_SVC_NtGdiDdDDICreateOutputDupl & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateOutputDupl, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateOutputDupl has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateOverlay
    table[MIME_SVC_NtGdiDdDDICreateOverlay & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateOverlay, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateOverlay has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateProtectedSession
    table[MIME_SVC_NtGdiDdDDICreateProtectedSession & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateProtectedSession, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateProtectedSession has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDICreateSwapChain
    table[MIME_SVC_NtGdiDdDDICreateSwapChain & 0xFFF] = (SERVICE){(void *)NtGdiDdDDICreateSwapChain, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDICreateSwapChain has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDDisplayEnum
    table[MIME_SVC_NtGdiDdDDIDDisplayEnum & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDDisplayEnum, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDDisplayEnum has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyHwContext
    table[MIME_SVC_NtGdiDdDDIDestroyHwContext & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyHwContext, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyHwContext has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyHwQueue
    table[MIME_SVC_NtGdiDdDDIDestroyHwQueue & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyHwQueue, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyHwQueue has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyOutputDupl
    table[MIME_SVC_NtGdiDdDDIDestroyOutputDupl & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyOutputDupl, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyOutputDupl has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyOverlay
    table[MIME_SVC_NtGdiDdDDIDestroyOverlay & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyOverlay, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyOverlay has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDestroyProtectedSession
    table[MIME_SVC_NtGdiDdDDIDestroyProtectedSession & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDestroyProtectedSession, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDestroyProtectedSession has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDispMgrCreate
    table[MIME_SVC_NtGdiDdDDIDispMgrCreate & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDispMgrCreate, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDispMgrCreate has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDispMgrSourceOperation
    table[MIME_SVC_NtGdiDdDDIDispMgrSourceOperation & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDispMgrSourceOperation, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDispMgrSourceOperation has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIDispMgrTargetOperation
    table[MIME_SVC_NtGdiDdDDIDispMgrTargetOperation & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIDispMgrTargetOperation, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIDispMgrTargetOperation has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIExtractBundleObject
    table[MIME_SVC_NtGdiDdDDIExtractBundleObject & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIExtractBundleObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIExtractBundleObject has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIFlipOverlay
    table[MIME_SVC_NtGdiDdDDIFlipOverlay & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIFlipOverlay, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIFlipOverlay has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetMemoryBudgetTarget
    table[MIME_SVC_NtGdiDdDDIGetMemoryBudgetTarget & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetMemoryBudgetTarget, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetMemoryBudgetTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetOverlayState
    table[MIME_SVC_NtGdiDdDDIGetOverlayState & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetOverlayState, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetOverlayState has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetPresentHistory
    table[MIME_SVC_NtGdiDdDDIGetPresentHistory & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetPresentHistory, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetPresentHistory has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetPresentQueueEvent
    table[MIME_SVC_NtGdiDdDDIGetPresentQueueEvent & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetPresentQueueEvent, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiDdDDIGetPresentQueueEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetSetSwapChainMetadata
    table[MIME_SVC_NtGdiDdDDIGetSetSwapChainMetadata & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetSetSwapChainMetadata, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetSetSwapChainMetadata has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetSharedResourceAdapterLuidFlipManager
    table[MIME_SVC_NtGdiDdDDIGetSharedResourceAdapterLuidFlipManager & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetSharedResourceAdapterLuidFlipManager, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetSharedResourceAdapterLuidFlipManager has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetSwapChainSurfacePhysicalAddress
    table[MIME_SVC_NtGdiDdDDIGetSwapChainSurfacePhysicalAddress & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetSwapChainSurfacePhysicalAddress, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetSwapChainSurfacePhysicalAddress has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIGetYieldPercentage
    table[MIME_SVC_NtGdiDdDDIGetYieldPercentage & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIGetYieldPercentage, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIGetYieldPercentage has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIInvalidateActiveVidPn
    table[MIME_SVC_NtGdiDdDDIInvalidateActiveVidPn & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIInvalidateActiveVidPn, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIInvalidateActiveVidPn has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDINetDispGetNextChunkInfo
    table[MIME_SVC_NtGdiDdDDINetDispGetNextChunkInfo & 0xFFF] = (SERVICE){(void *)NtGdiDdDDINetDispGetNextChunkInfo, STACK_ARGS(7), 1, 0};
#else
#warning "NtGdiDdDDINetDispGetNextChunkInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDINetDispQueryMiracastDisplayDeviceStatus
    table[MIME_SVC_NtGdiDdDDINetDispQueryMiracastDisplayDeviceStatus & 0xFFF] = (SERVICE){(void *)NtGdiDdDDINetDispQueryMiracastDisplayDeviceStatus, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiDdDDINetDispQueryMiracastDisplayDeviceStatus has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDINetDispQueryMiracastDisplayDeviceSupport
    table[MIME_SVC_NtGdiDdDDINetDispQueryMiracastDisplayDeviceSupport & 0xFFF] = (SERVICE){(void *)NtGdiDdDDINetDispQueryMiracastDisplayDeviceSupport, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDINetDispQueryMiracastDisplayDeviceSupport has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDINetDispStartMiracastDisplayDevice
    table[MIME_SVC_NtGdiDdDDINetDispStartMiracastDisplayDevice & 0xFFF] = (SERVICE){(void *)NtGdiDdDDINetDispStartMiracastDisplayDevice, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDINetDispStartMiracastDisplayDevice has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDINetDispStopMiracastDisplayDevice
    table[MIME_SVC_NtGdiDdDDINetDispStopMiracastDisplayDevice & 0xFFF] = (SERVICE){(void *)NtGdiDdDDINetDispStopMiracastDisplayDevice, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiDdDDINetDispStopMiracastDisplayDevice has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenBundleObjectNtHandleFromName
    table[MIME_SVC_NtGdiDdDDIOpenBundleObjectNtHandleFromName & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenBundleObjectNtHandleFromName, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenBundleObjectNtHandleFromName has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenKeyedMutex
    table[MIME_SVC_NtGdiDdDDIOpenKeyedMutex & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenKeyedMutex, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenKeyedMutex has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenKeyedMutex2
    table[MIME_SVC_NtGdiDdDDIOpenKeyedMutex2 & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenKeyedMutex2, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenKeyedMutex2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenKeyedMutexFromNtHandle
    table[MIME_SVC_NtGdiDdDDIOpenKeyedMutexFromNtHandle & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenKeyedMutexFromNtHandle, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenKeyedMutexFromNtHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenNtHandleFromName
    table[MIME_SVC_NtGdiDdDDIOpenNtHandleFromName & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenNtHandleFromName, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenNtHandleFromName has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenProtectedSessionFromNtHandle
    table[MIME_SVC_NtGdiDdDDIOpenProtectedSessionFromNtHandle & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenProtectedSessionFromNtHandle, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenProtectedSessionFromNtHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenSwapChain
    table[MIME_SVC_NtGdiDdDDIOpenSwapChain & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenSwapChain, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenSwapChain has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOpenSyncObjectNtHandleFromName
    table[MIME_SVC_NtGdiDdDDIOpenSyncObjectNtHandleFromName & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOpenSyncObjectNtHandleFromName, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOpenSyncObjectNtHandleFromName has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOutputDuplGetFrameInfo
    table[MIME_SVC_NtGdiDdDDIOutputDuplGetFrameInfo & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOutputDuplGetFrameInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOutputDuplGetFrameInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOutputDuplGetMetaData
    table[MIME_SVC_NtGdiDdDDIOutputDuplGetMetaData & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOutputDuplGetMetaData, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOutputDuplGetMetaData has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOutputDuplGetPointerShapeData
    table[MIME_SVC_NtGdiDdDDIOutputDuplGetPointerShapeData & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOutputDuplGetPointerShapeData, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOutputDuplGetPointerShapeData has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOutputDuplPresent
    table[MIME_SVC_NtGdiDdDDIOutputDuplPresent & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOutputDuplPresent, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOutputDuplPresent has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIOutputDuplReleaseFrame
    table[MIME_SVC_NtGdiDdDDIOutputDuplReleaseFrame & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIOutputDuplReleaseFrame, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIOutputDuplReleaseFrame has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIPollDisplayChildren
    table[MIME_SVC_NtGdiDdDDIPollDisplayChildren & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIPollDisplayChildren, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIPollDisplayChildren has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryFSEBlock
    table[MIME_SVC_NtGdiDdDDIQueryFSEBlock & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryFSEBlock, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryFSEBlock has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryProcessOfferInfo
    table[MIME_SVC_NtGdiDdDDIQueryProcessOfferInfo & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryProcessOfferInfo, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryProcessOfferInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryProtectedSessionInfoFromNtHandle
    table[MIME_SVC_NtGdiDdDDIQueryProtectedSessionInfoFromNtHandle & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryProtectedSessionInfoFromNtHandle, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryProtectedSessionInfoFromNtHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryProtectedSessionStatus
    table[MIME_SVC_NtGdiDdDDIQueryProtectedSessionStatus & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryProtectedSessionStatus, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryProtectedSessionStatus has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIQueryRemoteVidPnSourceFromGdiDisplayName
    table[MIME_SVC_NtGdiDdDDIQueryRemoteVidPnSourceFromGdiDisplayName & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIQueryRemoteVidPnSourceFromGdiDisplayName, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIQueryRemoteVidPnSourceFromGdiDisplayName has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIReleaseSwapChain
    table[MIME_SVC_NtGdiDdDDIReleaseSwapChain & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIReleaseSwapChain, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIReleaseSwapChain has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIRemoveSurfaceFromSwapChain
    table[MIME_SVC_NtGdiDdDDIRemoveSurfaceFromSwapChain & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIRemoveSurfaceFromSwapChain, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIRemoveSurfaceFromSwapChain has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetDodIndirectSwapchain
    table[MIME_SVC_NtGdiDdDDISetDodIndirectSwapchain & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetDodIndirectSwapchain, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetDodIndirectSwapchain has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetFSEBlock
    table[MIME_SVC_NtGdiDdDDISetFSEBlock & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetFSEBlock, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetFSEBlock has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetHwProtectionTeardownRecovery
    table[MIME_SVC_NtGdiDdDDISetHwProtectionTeardownRecovery & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetHwProtectionTeardownRecovery, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetHwProtectionTeardownRecovery has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetMemoryBudgetTarget
    table[MIME_SVC_NtGdiDdDDISetMemoryBudgetTarget & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetMemoryBudgetTarget, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetMemoryBudgetTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetMonitorColorSpaceTransform
    table[MIME_SVC_NtGdiDdDDISetMonitorColorSpaceTransform & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetMonitorColorSpaceTransform, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetMonitorColorSpaceTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetVidPnSourceHwProtection
    table[MIME_SVC_NtGdiDdDDISetVidPnSourceHwProtection & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetVidPnSourceHwProtection, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetVidPnSourceHwProtection has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISetYieldPercentage
    table[MIME_SVC_NtGdiDdDDISetYieldPercentage & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISetYieldPercentage, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISetYieldPercentage has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISharedPrimaryLockNotification
    table[MIME_SVC_NtGdiDdDDISharedPrimaryLockNotification & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISharedPrimaryLockNotification, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISharedPrimaryLockNotification has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISharedPrimaryUnLockNotification
    table[MIME_SVC_NtGdiDdDDISharedPrimaryUnLockNotification & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISharedPrimaryUnLockNotification, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISharedPrimaryUnLockNotification has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISubmitCommandToHwQueue
    table[MIME_SVC_NtGdiDdDDISubmitCommandToHwQueue & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISubmitCommandToHwQueue, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISubmitCommandToHwQueue has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISubmitSignalSyncObjectsToHwQueue
    table[MIME_SVC_NtGdiDdDDISubmitSignalSyncObjectsToHwQueue & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISubmitSignalSyncObjectsToHwQueue, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISubmitSignalSyncObjectsToHwQueue has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDISubmitWaitForSyncObjectsToHwQueue
    table[MIME_SVC_NtGdiDdDDISubmitWaitForSyncObjectsToHwQueue & 0xFFF] = (SERVICE){(void *)NtGdiDdDDISubmitWaitForSyncObjectsToHwQueue, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDISubmitWaitForSyncObjectsToHwQueue has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDITrimProcessCommitment
    table[MIME_SVC_NtGdiDdDDITrimProcessCommitment & 0xFFF] = (SERVICE){(void *)NtGdiDdDDITrimProcessCommitment, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDITrimProcessCommitment has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIUnOrderedPresentSwapChain
    table[MIME_SVC_NtGdiDdDDIUnOrderedPresentSwapChain & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIUnOrderedPresentSwapChain, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIUnOrderedPresentSwapChain has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDDIUpdateOverlay
    table[MIME_SVC_NtGdiDdDDIUpdateOverlay & 0xFFF] = (SERVICE){(void *)NtGdiDdDDIUpdateOverlay, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiDdDDIUpdateOverlay has no syscall number"
#endif
#ifdef MIME_SVC_NtUserAcquireIAMKey
    table[MIME_SVC_NtUserAcquireIAMKey & 0xFFF] = (SERVICE){(void *)NtUserAcquireIAMKey, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserAcquireIAMKey has no syscall number"
#endif
#ifdef MIME_SVC_NtUserAcquireInteractiveControlBackgroundAccess
    table[MIME_SVC_NtUserAcquireInteractiveControlBackgroundAccess & 0xFFF] = (SERVICE){(void *)NtUserAcquireInteractiveControlBackgroundAccess, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserAcquireInteractiveControlBackgroundAccess has no syscall number"
#endif
#ifdef MIME_SVC_NtUserAddVisualIdentifier
    table[MIME_SVC_NtUserAddVisualIdentifier & 0xFFF] = (SERVICE){(void *)NtUserAddVisualIdentifier, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserAddVisualIdentifier has no syscall number"
#endif
#ifdef MIME_SVC_NtUserApplyWindowAction
    table[MIME_SVC_NtUserApplyWindowAction & 0xFFF] = (SERVICE){(void *)NtUserApplyWindowAction, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserApplyWindowAction has no syscall number"
#endif
#ifdef MIME_SVC_NtUserBeginLayoutUpdate
    table[MIME_SVC_NtUserBeginLayoutUpdate & 0xFFF] = (SERVICE){(void *)NtUserBeginLayoutUpdate, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserBeginLayoutUpdate has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCitSetInfo
    table[MIME_SVC_NtUserCitSetInfo & 0xFFF] = (SERVICE){(void *)NtUserCitSetInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserCitSetInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCompositionInputSinkViewInstanceIdFromPoint
    table[MIME_SVC_NtUserCompositionInputSinkViewInstanceIdFromPoint & 0xFFF] = (SERVICE){(void *)NtUserCompositionInputSinkViewInstanceIdFromPoint, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserCompositionInputSinkViewInstanceIdFromPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtUserConfigureActivationObject
    table[MIME_SVC_NtUserConfigureActivationObject & 0xFFF] = (SERVICE){(void *)NtUserConfigureActivationObject, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserConfigureActivationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtUserConfirmResizeCommit
    table[MIME_SVC_NtUserConfirmResizeCommit & 0xFFF] = (SERVICE){(void *)NtUserConfirmResizeCommit, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserConfirmResizeCommit has no syscall number"
#endif
#ifdef MIME_SVC_NtUserConvertPrimaryPointerToMouseDrag
    table[MIME_SVC_NtUserConvertPrimaryPointerToMouseDrag & 0xFFF] = (SERVICE){(void *)NtUserConvertPrimaryPointerToMouseDrag, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserConvertPrimaryPointerToMouseDrag has no syscall number"
#endif
#ifdef MIME_SVC_NtUserConvertToInterceptWindow
    table[MIME_SVC_NtUserConvertToInterceptWindow & 0xFFF] = (SERVICE){(void *)NtUserConvertToInterceptWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserConvertToInterceptWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateActivationObject
    table[MIME_SVC_NtUserCreateActivationObject & 0xFFF] = (SERVICE){(void *)NtUserCreateActivationObject, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserCreateActivationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateBaseWindow
    table[MIME_SVC_NtUserCreateBaseWindow & 0xFFF] = (SERVICE){(void *)NtUserCreateBaseWindow, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserCreateBaseWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateLayoutSyncForHwnd
    table[MIME_SVC_NtUserCreateLayoutSyncForHwnd & 0xFFF] = (SERVICE){(void *)NtUserCreateLayoutSyncForHwnd, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserCreateLayoutSyncForHwnd has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreatePalmRejectionDelayZone
    table[MIME_SVC_NtUserCreatePalmRejectionDelayZone & 0xFFF] = (SERVICE){(void *)NtUserCreatePalmRejectionDelayZone, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserCreatePalmRejectionDelayZone has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateSyntheticPointerDevice2
    table[MIME_SVC_NtUserCreateSyntheticPointerDevice2 & 0xFFF] = (SERVICE){(void *)NtUserCreateSyntheticPointerDevice2, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserCreateSyntheticPointerDevice2 has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCreateSystemThreads
    table[MIME_SVC_NtUserCreateSystemThreads & 0xFFF] = (SERVICE){(void *)NtUserCreateSystemThreads, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserCreateSystemThreads has no syscall number"
#endif
#ifdef MIME_SVC_NtUserCtxDisplayIOCtl
    table[MIME_SVC_NtUserCtxDisplayIOCtl & 0xFFF] = (SERVICE){(void *)NtUserCtxDisplayIOCtl, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserCtxDisplayIOCtl has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDeferredDesktopRotation
    table[MIME_SVC_NtUserDeferredDesktopRotation & 0xFFF] = (SERVICE){(void *)NtUserDeferredDesktopRotation, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserDeferredDesktopRotation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDelegateCapturePointers
    table[MIME_SVC_NtUserDelegateCapturePointers & 0xFFF] = (SERVICE){(void *)NtUserDelegateCapturePointers, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserDelegateCapturePointers has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDelegateInput
    table[MIME_SVC_NtUserDelegateInput & 0xFFF] = (SERVICE){(void *)NtUserDelegateInput, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserDelegateInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDestroyActivationObject
    table[MIME_SVC_NtUserDestroyActivationObject & 0xFFF] = (SERVICE){(void *)NtUserDestroyActivationObject, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDestroyActivationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDestroyPalmRejectionDelayZone
    table[MIME_SVC_NtUserDestroyPalmRejectionDelayZone & 0xFFF] = (SERVICE){(void *)NtUserDestroyPalmRejectionDelayZone, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDestroyPalmRejectionDelayZone has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDisableImmersiveOwner
    table[MIME_SVC_NtUserDisableImmersiveOwner & 0xFFF] = (SERVICE){(void *)NtUserDisableImmersiveOwner, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserDisableImmersiveOwner has no syscall number"
#endif
#ifdef MIME_SVC_NtUserDownlevelTouchpad
    table[MIME_SVC_NtUserDownlevelTouchpad & 0xFFF] = (SERVICE){(void *)NtUserDownlevelTouchpad, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserDownlevelTouchpad has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableIAMAccess
    table[MIME_SVC_NtUserEnableIAMAccess & 0xFFF] = (SERVICE){(void *)NtUserEnableIAMAccess, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserEnableIAMAccess has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableModernAppWindowKeyboardIntercept
    table[MIME_SVC_NtUserEnableModernAppWindowKeyboardIntercept & 0xFFF] = (SERVICE){(void *)NtUserEnableModernAppWindowKeyboardIntercept, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserEnableModernAppWindowKeyboardIntercept has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableResizeLayoutSynchronization
    table[MIME_SVC_NtUserEnableResizeLayoutSynchronization & 0xFFF] = (SERVICE){(void *)NtUserEnableResizeLayoutSynchronization, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserEnableResizeLayoutSynchronization has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableSessionForMMCSS
    table[MIME_SVC_NtUserEnableSessionForMMCSS & 0xFFF] = (SERVICE){(void *)NtUserEnableSessionForMMCSS, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnableSessionForMMCSS has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableSoftwareCursorForScreenCapture
    table[MIME_SVC_NtUserEnableSoftwareCursorForScreenCapture & 0xFFF] = (SERVICE){(void *)NtUserEnableSoftwareCursorForScreenCapture, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnableSoftwareCursorForScreenCapture has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableSynchronizedLayout
    table[MIME_SVC_NtUserEnableSynchronizedLayout & 0xFFF] = (SERVICE){(void *)NtUserEnableSynchronizedLayout, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnableSynchronizedLayout has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableTouchPad
    table[MIME_SVC_NtUserEnableTouchPad & 0xFFF] = (SERVICE){(void *)NtUserEnableTouchPad, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEnableTouchPad has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEnableWindowResizeOptimization
    table[MIME_SVC_NtUserEnableWindowResizeOptimization & 0xFFF] = (SERVICE){(void *)NtUserEnableWindowResizeOptimization, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserEnableWindowResizeOptimization has no syscall number"
#endif
#ifdef MIME_SVC_NtUserEvent
    table[MIME_SVC_NtUserEvent & 0xFFF] = (SERVICE){(void *)NtUserEvent, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtUserForceEnableNumpadTranslation
    table[MIME_SVC_NtUserForceEnableNumpadTranslation & 0xFFF] = (SERVICE){(void *)NtUserForceEnableNumpadTranslation, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserForceEnableNumpadTranslation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetDManipHookInitFunction
    table[MIME_SVC_NtUserGetDManipHookInitFunction & 0xFFF] = (SERVICE){(void *)NtUserGetDManipHookInitFunction, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetDManipHookInitFunction has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetGestureExtArgs
    table[MIME_SVC_NtUserGetGestureExtArgs & 0xFFF] = (SERVICE){(void *)NtUserGetGestureExtArgs, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetGestureExtArgs has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetInteractiveControlDeviceInfo
    table[MIME_SVC_NtUserGetInteractiveControlDeviceInfo & 0xFFF] = (SERVICE){(void *)NtUserGetInteractiveControlDeviceInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetInteractiveControlDeviceInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetInteractiveControlInfo
    table[MIME_SVC_NtUserGetInteractiveControlInfo & 0xFFF] = (SERVICE){(void *)NtUserGetInteractiveControlInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetInteractiveControlInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetInteractiveCtrlSupportedWaveforms
    table[MIME_SVC_NtUserGetInteractiveCtrlSupportedWaveforms & 0xFFF] = (SERVICE){(void *)NtUserGetInteractiveCtrlSupportedWaveforms, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserGetInteractiveCtrlSupportedWaveforms has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetMinuserIdForBaseWindow
    table[MIME_SVC_NtUserGetMinuserIdForBaseWindow & 0xFFF] = (SERVICE){(void *)NtUserGetMinuserIdForBaseWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetMinuserIdForBaseWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetModernAppWindow
    table[MIME_SVC_NtUserGetModernAppWindow & 0xFFF] = (SERVICE){(void *)NtUserGetModernAppWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetModernAppWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetPointerDeviceInputSpace
    table[MIME_SVC_NtUserGetPointerDeviceInputSpace & 0xFFF] = (SERVICE){(void *)NtUserGetPointerDeviceInputSpace, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetPointerDeviceInputSpace has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetSharedWindowData
    table[MIME_SVC_NtUserGetSharedWindowData & 0xFFF] = (SERVICE){(void *)NtUserGetSharedWindowData, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserGetSharedWindowData has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetSystemContentRects
    table[MIME_SVC_NtUserGetSystemContentRects & 0xFFF] = (SERVICE){(void *)NtUserGetSystemContentRects, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetSystemContentRects has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWOWClass
    table[MIME_SVC_NtUserGetWOWClass & 0xFFF] = (SERVICE){(void *)NtUserGetWOWClass, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserGetWOWClass has no syscall number"
#endif
#ifdef MIME_SVC_NtUserGetWindowTrackInfoAsync
    table[MIME_SVC_NtUserGetWindowTrackInfoAsync & 0xFFF] = (SERVICE){(void *)NtUserGetWindowTrackInfoAsync, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserGetWindowTrackInfoAsync has no syscall number"
#endif
#ifdef MIME_SVC_NtUserHandleDelegatedInput
    table[MIME_SVC_NtUserHandleDelegatedInput & 0xFFF] = (SERVICE){(void *)NtUserHandleDelegatedInput, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserHandleDelegatedInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserHandleSystemThreadCreationFailure
    table[MIME_SVC_NtUserHandleSystemThreadCreationFailure & 0xFFF] = (SERVICE){(void *)NtUserHandleSystemThreadCreationFailure, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserHandleSystemThreadCreationFailure has no syscall number"
#endif
#ifdef MIME_SVC_NtUserHidePointerContactVisualization
    table[MIME_SVC_NtUserHidePointerContactVisualization & 0xFFF] = (SERVICE){(void *)NtUserHidePointerContactVisualization, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserHidePointerContactVisualization has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInitAnsiOem
    table[MIME_SVC_NtUserInitAnsiOem & 0xFFF] = (SERVICE){(void *)NtUserInitAnsiOem, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserInitAnsiOem has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInitialize
    table[MIME_SVC_NtUserInitialize & 0xFFF] = (SERVICE){(void *)NtUserInitialize, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserInitialize has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInitializeGenericHidInjection
    table[MIME_SVC_NtUserInitializeGenericHidInjection & 0xFFF] = (SERVICE){(void *)NtUserInitializeGenericHidInjection, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserInitializeGenericHidInjection has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInitializeInputDeviceInjection
    table[MIME_SVC_NtUserInitializeInputDeviceInjection & 0xFFF] = (SERVICE){(void *)NtUserInitializeInputDeviceInjection, STACK_ARGS(7), 1, 0};
#else
#warning "NtUserInitializeInputDeviceInjection has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInitializeTouchInjection
    table[MIME_SVC_NtUserInitializeTouchInjection & 0xFFF] = (SERVICE){(void *)NtUserInitializeTouchInjection, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserInitializeTouchInjection has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInitializeUserModeMenus
    table[MIME_SVC_NtUserInitializeUserModeMenus & 0xFFF] = (SERVICE){(void *)NtUserInitializeUserModeMenus, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserInitializeUserModeMenus has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInjectDeviceInput
    table[MIME_SVC_NtUserInjectDeviceInput & 0xFFF] = (SERVICE){(void *)NtUserInjectDeviceInput, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserInjectDeviceInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInjectGenericHidInput
    table[MIME_SVC_NtUserInjectGenericHidInput & 0xFFF] = (SERVICE){(void *)NtUserInjectGenericHidInput, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserInjectGenericHidInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInjectGesture
    table[MIME_SVC_NtUserInjectGesture & 0xFFF] = (SERVICE){(void *)NtUserInjectGesture, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserInjectGesture has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInjectKeyboardInput
    table[MIME_SVC_NtUserInjectKeyboardInput & 0xFFF] = (SERVICE){(void *)NtUserInjectKeyboardInput, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserInjectKeyboardInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInjectMouseInput
    table[MIME_SVC_NtUserInjectMouseInput & 0xFFF] = (SERVICE){(void *)NtUserInjectMouseInput, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserInjectMouseInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInjectPointerInput
    table[MIME_SVC_NtUserInjectPointerInput & 0xFFF] = (SERVICE){(void *)NtUserInjectPointerInput, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserInjectPointerInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInjectTouchInput
    table[MIME_SVC_NtUserInjectTouchInput & 0xFFF] = (SERVICE){(void *)NtUserInjectTouchInput, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserInjectTouchInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInjectTouchpadAction
    table[MIME_SVC_NtUserInjectTouchpadAction & 0xFFF] = (SERVICE){(void *)NtUserInjectTouchpadAction, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserInjectTouchpadAction has no syscall number"
#endif
#ifdef MIME_SVC_NtUserInteractiveControlQueryUsage
    table[MIME_SVC_NtUserInteractiveControlQueryUsage & 0xFFF] = (SERVICE){(void *)NtUserInteractiveControlQueryUsage, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserInteractiveControlQueryUsage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsInterceptWindow
    table[MIME_SVC_NtUserIsInterceptWindow & 0xFFF] = (SERVICE){(void *)NtUserIsInterceptWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserIsInterceptWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsResizeLayoutSynchronizationEnabled
    table[MIME_SVC_NtUserIsResizeLayoutSynchronizationEnabled & 0xFFF] = (SERVICE){(void *)NtUserIsResizeLayoutSynchronizationEnabled, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserIsResizeLayoutSynchronizationEnabled has no syscall number"
#endif
#ifdef MIME_SVC_NtUserIsWindowDisplayChangeSuppressed
    table[MIME_SVC_NtUserIsWindowDisplayChangeSuppressed & 0xFFF] = (SERVICE){(void *)NtUserIsWindowDisplayChangeSuppressed, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserIsWindowDisplayChangeSuppressed has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLW_LoadFonts
    table[MIME_SVC_NtUserLW_LoadFonts & 0xFFF] = (SERVICE){(void *)NtUserLW_LoadFonts, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserLW_LoadFonts has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLayoutCompleted
    table[MIME_SVC_NtUserLayoutCompleted & 0xFFF] = (SERVICE){(void *)NtUserLayoutCompleted, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserLayoutCompleted has no syscall number"
#endif
#ifdef MIME_SVC_NtUserLoadCursorsAndIcons
    table[MIME_SVC_NtUserLoadCursorsAndIcons & 0xFFF] = (SERVICE){(void *)NtUserLoadCursorsAndIcons, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserLoadCursorsAndIcons has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMagControl
    table[MIME_SVC_NtUserMagControl & 0xFFF] = (SERVICE){(void *)NtUserMagControl, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserMagControl has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMagGetContextInformation
    table[MIME_SVC_NtUserMagGetContextInformation & 0xFFF] = (SERVICE){(void *)NtUserMagGetContextInformation, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserMagGetContextInformation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMagSetContextInformation
    table[MIME_SVC_NtUserMagSetContextInformation & 0xFFF] = (SERVICE){(void *)NtUserMagSetContextInformation, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserMagSetContextInformation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMapPointsByVisualIdentifier
    table[MIME_SVC_NtUserMapPointsByVisualIdentifier & 0xFFF] = (SERVICE){(void *)NtUserMapPointsByVisualIdentifier, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserMapPointsByVisualIdentifier has no syscall number"
#endif
#ifdef MIME_SVC_NtUserMinInitialize
    table[MIME_SVC_NtUserMinInitialize & 0xFFF] = (SERVICE){(void *)NtUserMinInitialize, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserMinInitialize has no syscall number"
#endif
#ifdef MIME_SVC_NtUserNavigateFocus
    table[MIME_SVC_NtUserNavigateFocus & 0xFFF] = (SERVICE){(void *)NtUserNavigateFocus, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserNavigateFocus has no syscall number"
#endif
#ifdef MIME_SVC_NtUserNlsKbdSendIMENotification
    table[MIME_SVC_NtUserNlsKbdSendIMENotification & 0xFFF] = (SERVICE){(void *)NtUserNlsKbdSendIMENotification, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserNlsKbdSendIMENotification has no syscall number"
#endif
#ifdef MIME_SVC_NtUserNotifyIMEStatus
    table[MIME_SVC_NtUserNotifyIMEStatus & 0xFFF] = (SERVICE){(void *)NtUserNotifyIMEStatus, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserNotifyIMEStatus has no syscall number"
#endif
#ifdef MIME_SVC_NtUserNotifyOverlayWindow
    table[MIME_SVC_NtUserNotifyOverlayWindow & 0xFFF] = (SERVICE){(void *)NtUserNotifyOverlayWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserNotifyOverlayWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPlayEventSound
    table[MIME_SVC_NtUserPlayEventSound & 0xFFF] = (SERVICE){(void *)NtUserPlayEventSound, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserPlayEventSound has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPostKeyboardInputMessage
    table[MIME_SVC_NtUserPostKeyboardInputMessage & 0xFFF] = (SERVICE){(void *)NtUserPostKeyboardInputMessage, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserPostKeyboardInputMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserProcessInkFeedbackCommand
    table[MIME_SVC_NtUserProcessInkFeedbackCommand & 0xFFF] = (SERVICE){(void *)NtUserProcessInkFeedbackCommand, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserProcessInkFeedbackCommand has no syscall number"
#endif
#ifdef MIME_SVC_NtUserPromotePointer
    table[MIME_SVC_NtUserPromotePointer & 0xFFF] = (SERVICE){(void *)NtUserPromotePointer, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserPromotePointer has no syscall number"
#endif
#ifdef MIME_SVC_NtUserQueryBSDRWindow
    table[MIME_SVC_NtUserQueryBSDRWindow & 0xFFF] = (SERVICE){(void *)NtUserQueryBSDRWindow, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserQueryBSDRWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterBSDRWindow
    table[MIME_SVC_NtUserRegisterBSDRWindow & 0xFFF] = (SERVICE){(void *)NtUserRegisterBSDRWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterBSDRWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterCloakedNotification
    table[MIME_SVC_NtUserRegisterCloakedNotification & 0xFFF] = (SERVICE){(void *)NtUserRegisterCloakedNotification, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterCloakedNotification has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterDManipHook
    table[MIME_SVC_NtUserRegisterDManipHook & 0xFFF] = (SERVICE){(void *)NtUserRegisterDManipHook, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserRegisterDManipHook has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterEdgy
    table[MIME_SVC_NtUserRegisterEdgy & 0xFFF] = (SERVICE){(void *)NtUserRegisterEdgy, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserRegisterEdgy has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterForCustomDockTargets
    table[MIME_SVC_NtUserRegisterForCustomDockTargets & 0xFFF] = (SERVICE){(void *)NtUserRegisterForCustomDockTargets, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRegisterForCustomDockTargets has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterForTooltipDismissNotification
    table[MIME_SVC_NtUserRegisterForTooltipDismissNotification & 0xFFF] = (SERVICE){(void *)NtUserRegisterForTooltipDismissNotification, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterForTooltipDismissNotification has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterManipulationThread
    table[MIME_SVC_NtUserRegisterManipulationThread & 0xFFF] = (SERVICE){(void *)NtUserRegisterManipulationThread, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRegisterManipulationThread has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterPointerInputTarget
    table[MIME_SVC_NtUserRegisterPointerInputTarget & 0xFFF] = (SERVICE){(void *)NtUserRegisterPointerInputTarget, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserRegisterPointerInputTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterSiblingFrostWindow
    table[MIME_SVC_NtUserRegisterSiblingFrostWindow & 0xFFF] = (SERVICE){(void *)NtUserRegisterSiblingFrostWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterSiblingFrostWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterTouchHitTestingWindow
    table[MIME_SVC_NtUserRegisterTouchHitTestingWindow & 0xFFF] = (SERVICE){(void *)NtUserRegisterTouchHitTestingWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterTouchHitTestingWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterTouchPadCapable
    table[MIME_SVC_NtUserRegisterTouchPadCapable & 0xFFF] = (SERVICE){(void *)NtUserRegisterTouchPadCapable, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRegisterTouchPadCapable has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterTouchpadCapableWindow
    table[MIME_SVC_NtUserRegisterTouchpadCapableWindow & 0xFFF] = (SERVICE){(void *)NtUserRegisterTouchpadCapableWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterTouchpadCapableWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRegisterWindowArrangementCallout
    table[MIME_SVC_NtUserRegisterWindowArrangementCallout & 0xFFF] = (SERVICE){(void *)NtUserRegisterWindowArrangementCallout, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRegisterWindowArrangementCallout has no syscall number"
#endif
#ifdef MIME_SVC_NtUserReleaseDwmHitTestWaiters
    table[MIME_SVC_NtUserReleaseDwmHitTestWaiters & 0xFFF] = (SERVICE){(void *)NtUserReleaseDwmHitTestWaiters, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserReleaseDwmHitTestWaiters has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteConnect
    table[MIME_SVC_NtUserRemoteConnect & 0xFFF] = (SERVICE){(void *)NtUserRemoteConnect, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserRemoteConnect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteConsoleShadowStop
    table[MIME_SVC_NtUserRemoteConsoleShadowStop & 0xFFF] = (SERVICE){(void *)NtUserRemoteConsoleShadowStop, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserRemoteConsoleShadowStop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteDisconnect
    table[MIME_SVC_NtUserRemoteDisconnect & 0xFFF] = (SERVICE){(void *)NtUserRemoteDisconnect, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserRemoteDisconnect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteNotify
    table[MIME_SVC_NtUserRemoteNotify & 0xFFF] = (SERVICE){(void *)NtUserRemoteNotify, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRemoteNotify has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemotePassthruDisable
    table[MIME_SVC_NtUserRemotePassthruDisable & 0xFFF] = (SERVICE){(void *)NtUserRemotePassthruDisable, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserRemotePassthruDisable has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemotePassthruEnable
    table[MIME_SVC_NtUserRemotePassthruEnable & 0xFFF] = (SERVICE){(void *)NtUserRemotePassthruEnable, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserRemotePassthruEnable has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteReconnect
    table[MIME_SVC_NtUserRemoteReconnect & 0xFFF] = (SERVICE){(void *)NtUserRemoteReconnect, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRemoteReconnect has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteRedrawRectangle
    table[MIME_SVC_NtUserRemoteRedrawRectangle & 0xFFF] = (SERVICE){(void *)NtUserRemoteRedrawRectangle, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserRemoteRedrawRectangle has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteRedrawScreen
    table[MIME_SVC_NtUserRemoteRedrawScreen & 0xFFF] = (SERVICE){(void *)NtUserRemoteRedrawScreen, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserRemoteRedrawScreen has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteShadowCleanup
    table[MIME_SVC_NtUserRemoteShadowCleanup & 0xFFF] = (SERVICE){(void *)NtUserRemoteShadowCleanup, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRemoteShadowCleanup has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteShadowSetup
    table[MIME_SVC_NtUserRemoteShadowSetup & 0xFFF] = (SERVICE){(void *)NtUserRemoteShadowSetup, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserRemoteShadowSetup has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteShadowStart
    table[MIME_SVC_NtUserRemoteShadowStart & 0xFFF] = (SERVICE){(void *)NtUserRemoteShadowStart, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRemoteShadowStart has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteShadowStop
    table[MIME_SVC_NtUserRemoteShadowStop & 0xFFF] = (SERVICE){(void *)NtUserRemoteShadowStop, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserRemoteShadowStop has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteStopScreenUpdates
    table[MIME_SVC_NtUserRemoteStopScreenUpdates & 0xFFF] = (SERVICE){(void *)NtUserRemoteStopScreenUpdates, STACK_ARGS(0), 1, 0};
#else
#warning "NtUserRemoteStopScreenUpdates has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoteThinwireStats
    table[MIME_SVC_NtUserRemoteThinwireStats & 0xFFF] = (SERVICE){(void *)NtUserRemoteThinwireStats, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRemoteThinwireStats has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoveInjectionDevice
    table[MIME_SVC_NtUserRemoveInjectionDevice & 0xFFF] = (SERVICE){(void *)NtUserRemoveInjectionDevice, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRemoveInjectionDevice has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRemoveVisualIdentifier
    table[MIME_SVC_NtUserRemoveVisualIdentifier & 0xFFF] = (SERVICE){(void *)NtUserRemoveVisualIdentifier, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserRemoveVisualIdentifier has no syscall number"
#endif
#ifdef MIME_SVC_NtUserReportInertia
    table[MIME_SVC_NtUserReportInertia & 0xFFF] = (SERVICE){(void *)NtUserReportInertia, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserReportInertia has no syscall number"
#endif
#ifdef MIME_SVC_NtUserRequestLowLatencyProfile
    table[MIME_SVC_NtUserRequestLowLatencyProfile & 0xFFF] = (SERVICE){(void *)NtUserRequestLowLatencyProfile, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserRequestLowLatencyProfile has no syscall number"
#endif
#ifdef MIME_SVC_NtUserResolveDesktopForWOW
    table[MIME_SVC_NtUserResolveDesktopForWOW & 0xFFF] = (SERVICE){(void *)NtUserResolveDesktopForWOW, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserResolveDesktopForWOW has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSendEventMessage
    table[MIME_SVC_NtUserSendEventMessage & 0xFFF] = (SERVICE){(void *)NtUserSendEventMessage, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSendEventMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSendInteractiveControlHapticsReport
    table[MIME_SVC_NtUserSendInteractiveControlHapticsReport & 0xFFF] = (SERVICE){(void *)NtUserSendInteractiveControlHapticsReport, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSendInteractiveControlHapticsReport has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetActivationFilter
    table[MIME_SVC_NtUserSetActivationFilter & 0xFFF] = (SERVICE){(void *)NtUserSetActivationFilter, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetActivationFilter has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetBridgeWindowChild
    table[MIME_SVC_NtUserSetBridgeWindowChild & 0xFFF] = (SERVICE){(void *)NtUserSetBridgeWindowChild, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetBridgeWindowChild has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetBrokeredForeground
    table[MIME_SVC_NtUserSetBrokeredForeground & 0xFFF] = (SERVICE){(void *)NtUserSetBrokeredForeground, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetBrokeredForeground has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCalibrationData
    table[MIME_SVC_NtUserSetCalibrationData & 0xFFF] = (SERVICE){(void *)NtUserSetCalibrationData, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetCalibrationData has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCancelRotationDelayHintWindow
    table[MIME_SVC_NtUserSetCancelRotationDelayHintWindow & 0xFFF] = (SERVICE){(void *)NtUserSetCancelRotationDelayHintWindow, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetCancelRotationDelayHintWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCoreWindow
    table[MIME_SVC_NtUserSetCoreWindow & 0xFFF] = (SERVICE){(void *)NtUserSetCoreWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetCoreWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCoreWindowPartner
    table[MIME_SVC_NtUserSetCoreWindowPartner & 0xFFF] = (SERVICE){(void *)NtUserSetCoreWindowPartner, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetCoreWindowPartner has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetCoveredWindowStates
    table[MIME_SVC_NtUserSetCoveredWindowStates & 0xFFF] = (SERVICE){(void *)NtUserSetCoveredWindowStates, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetCoveredWindowStates has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetDesktopVisualInputSink
    table[MIME_SVC_NtUserSetDesktopVisualInputSink & 0xFFF] = (SERVICE){(void *)NtUserSetDesktopVisualInputSink, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetDesktopVisualInputSink has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetFeatureReportResponse
    table[MIME_SVC_NtUserSetFeatureReportResponse & 0xFFF] = (SERVICE){(void *)NtUserSetFeatureReportResponse, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetFeatureReportResponse has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetForegroundRedirectionForActivationObject
    table[MIME_SVC_NtUserSetForegroundRedirectionForActivationObject & 0xFFF] = (SERVICE){(void *)NtUserSetForegroundRedirectionForActivationObject, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetForegroundRedirectionForActivationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetForegroundWindowForApplication
    table[MIME_SVC_NtUserSetForegroundWindowForApplication & 0xFFF] = (SERVICE){(void *)NtUserSetForegroundWindowForApplication, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetForegroundWindowForApplication has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetFullscreenMagnifierOffsetsDWMUpdated
    table[MIME_SVC_NtUserSetFullscreenMagnifierOffsetsDWMUpdated & 0xFFF] = (SERVICE){(void *)NtUserSetFullscreenMagnifierOffsetsDWMUpdated, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetFullscreenMagnifierOffsetsDWMUpdated has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetGUISystemInformation
    table[MIME_SVC_NtUserSetGUISystemInformation & 0xFFF] = (SERVICE){(void *)NtUserSetGUISystemInformation, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetGUISystemInformation has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetInputServiceState
    table[MIME_SVC_NtUserSetInputServiceState & 0xFFF] = (SERVICE){(void *)NtUserSetInputServiceState, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetInputServiceState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetInteractiveControlFocus
    table[MIME_SVC_NtUserSetInteractiveControlFocus & 0xFFF] = (SERVICE){(void *)NtUserSetInteractiveControlFocus, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetInteractiveControlFocus has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetInteractiveCtrlRotationAngle
    table[MIME_SVC_NtUserSetInteractiveCtrlRotationAngle & 0xFFF] = (SERVICE){(void *)NtUserSetInteractiveCtrlRotationAngle, STACK_ARGS(5), 1, 0};
#else
#warning "NtUserSetInteractiveCtrlRotationAngle has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetMagnificationDesktopMagnifierOffsetsDWMUpdated
    table[MIME_SVC_NtUserSetMagnificationDesktopMagnifierOffsetsDWMUpdated & 0xFFF] = (SERVICE){(void *)NtUserSetMagnificationDesktopMagnifierOffsetsDWMUpdated, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetMagnificationDesktopMagnifierOffsetsDWMUpdated has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetManipulationInputTarget
    table[MIME_SVC_NtUserSetManipulationInputTarget & 0xFFF] = (SERVICE){(void *)NtUserSetManipulationInputTarget, STACK_ARGS(6), 1, 0};
#else
#warning "NtUserSetManipulationInputTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetMaxTouchpadSensitivity
    table[MIME_SVC_NtUserSetMaxTouchpadSensitivity & 0xFFF] = (SERVICE){(void *)NtUserSetMaxTouchpadSensitivity, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetMaxTouchpadSensitivity has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetMirrorRendering
    table[MIME_SVC_NtUserSetMirrorRendering & 0xFFF] = (SERVICE){(void *)NtUserSetMirrorRendering, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetMirrorRendering has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetModernAppWindow
    table[MIME_SVC_NtUserSetModernAppWindow & 0xFFF] = (SERVICE){(void *)NtUserSetModernAppWindow, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetModernAppWindow has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetSensorPresence
    table[MIME_SVC_NtUserSetSensorPresence & 0xFFF] = (SERVICE){(void *)NtUserSetSensorPresence, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetSensorPresence has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetSharedWindowData
    table[MIME_SVC_NtUserSetSharedWindowData & 0xFFF] = (SERVICE){(void *)NtUserSetSharedWindowData, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserSetSharedWindowData has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetSystemContentRects
    table[MIME_SVC_NtUserSetSystemContentRects & 0xFFF] = (SERVICE){(void *)NtUserSetSystemContentRects, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetSystemContentRects has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetTSFEventState
    table[MIME_SVC_NtUserSetTSFEventState & 0xFFF] = (SERVICE){(void *)NtUserSetTSFEventState, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetTSFEventState has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetTargetForResourceBrokering
    table[MIME_SVC_NtUserSetTargetForResourceBrokering & 0xFFF] = (SERVICE){(void *)NtUserSetTargetForResourceBrokering, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetTargetForResourceBrokering has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetThreadQueueMergeSetting
    table[MIME_SVC_NtUserSetThreadQueueMergeSetting & 0xFFF] = (SERVICE){(void *)NtUserSetThreadQueueMergeSetting, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSetThreadQueueMergeSetting has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWaitForQueueAttach
    table[MIME_SVC_NtUserSetWaitForQueueAttach & 0xFFF] = (SERVICE){(void *)NtUserSetWaitForQueueAttach, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetWaitForQueueAttach has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWatermarkStrings
    table[MIME_SVC_NtUserSetWatermarkStrings & 0xFFF] = (SERVICE){(void *)NtUserSetWatermarkStrings, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserSetWatermarkStrings has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSetWindowStationUser
    table[MIME_SVC_NtUserSetWindowStationUser & 0xFFF] = (SERVICE){(void *)NtUserSetWindowStationUser, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSetWindowStationUser has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShellHandwritingDelegateInput
    table[MIME_SVC_NtUserShellHandwritingDelegateInput & 0xFFF] = (SERVICE){(void *)NtUserShellHandwritingDelegateInput, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserShellHandwritingDelegateInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShellHandwritingHandleDelegatedInput
    table[MIME_SVC_NtUserShellHandwritingHandleDelegatedInput & 0xFFF] = (SERVICE){(void *)NtUserShellHandwritingHandleDelegatedInput, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserShellHandwritingHandleDelegatedInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShellHandwritingUndelegateInput
    table[MIME_SVC_NtUserShellHandwritingUndelegateInput & 0xFFF] = (SERVICE){(void *)NtUserShellHandwritingUndelegateInput, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserShellHandwritingUndelegateInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserShowStartGlass
    table[MIME_SVC_NtUserShowStartGlass & 0xFFF] = (SERVICE){(void *)NtUserShowStartGlass, STACK_ARGS(1), 1, 0};
#else
#warning "NtUserShowStartGlass has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSlicerControl
    table[MIME_SVC_NtUserSlicerControl & 0xFFF] = (SERVICE){(void *)NtUserSlicerControl, STACK_ARGS(4), 1, 0};
#else
#warning "NtUserSlicerControl has no syscall number"
#endif
#ifdef MIME_SVC_NtUserStopAndEndInertia
    table[MIME_SVC_NtUserStopAndEndInertia & 0xFFF] = (SERVICE){(void *)NtUserStopAndEndInertia, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserStopAndEndInertia has no syscall number"
#endif
#ifdef MIME_SVC_NtUserSuppressWindowDisplayChange
    table[MIME_SVC_NtUserSuppressWindowDisplayChange & 0xFFF] = (SERVICE){(void *)NtUserSuppressWindowDisplayChange, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserSuppressWindowDisplayChange has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUndelegateInput
    table[MIME_SVC_NtUserUndelegateInput & 0xFFF] = (SERVICE){(void *)NtUserUndelegateInput, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserUndelegateInput has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUpdateInstance
    table[MIME_SVC_NtUserUpdateInstance & 0xFFF] = (SERVICE){(void *)NtUserUpdateInstance, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserUpdateInstance has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUpdateWindowInputSinkHints
    table[MIME_SVC_NtUserUpdateWindowInputSinkHints & 0xFFF] = (SERVICE){(void *)NtUserUpdateWindowInputSinkHints, STACK_ARGS(2), 1, 0};
#else
#warning "NtUserUpdateWindowInputSinkHints has no syscall number"
#endif
#ifdef MIME_SVC_NtUserUpdateWindowTrackingInfo
    table[MIME_SVC_NtUserUpdateWindowTrackingInfo & 0xFFF] = (SERVICE){(void *)NtUserUpdateWindowTrackingInfo, STACK_ARGS(3), 1, 0};
#else
#warning "NtUserUpdateWindowTrackingInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtCloseCompositionInputSink
    table[MIME_SVC_NtCloseCompositionInputSink & 0xFFF] = (SERVICE){(void *)NtCloseCompositionInputSink, STACK_ARGS(1), 1, 0};
#else
#warning "NtCloseCompositionInputSink has no syscall number"
#endif
#ifdef MIME_SVC_NtCompositionSetDropTarget
    table[MIME_SVC_NtCompositionSetDropTarget & 0xFFF] = (SERVICE){(void *)NtCompositionSetDropTarget, STACK_ARGS(3), 1, 0};
#else
#warning "NtCompositionSetDropTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtCompositorNotifyExitWindows
    table[MIME_SVC_NtCompositorNotifyExitWindows & 0xFFF] = (SERVICE){(void *)NtCompositorNotifyExitWindows, STACK_ARGS(0), 1, 0};
#else
#warning "NtCompositorNotifyExitWindows has no syscall number"
#endif
#ifdef MIME_SVC_NtConfigureInputSpace
    table[MIME_SVC_NtConfigureInputSpace & 0xFFF] = (SERVICE){(void *)NtConfigureInputSpace, STACK_ARGS(3), 1, 0};
#else
#warning "NtConfigureInputSpace has no syscall number"
#endif
#ifdef MIME_SVC_NtConfirmCompositionSurfaceIndependentFlipEntry
    table[MIME_SVC_NtConfirmCompositionSurfaceIndependentFlipEntry & 0xFFF] = (SERVICE){(void *)NtConfirmCompositionSurfaceIndependentFlipEntry, STACK_ARGS(5), 1, 0};
#else
#warning "NtConfirmCompositionSurfaceIndependentFlipEntry has no syscall number"
#endif
#ifdef MIME_SVC_NtCreateCompositionInputSink
    table[MIME_SVC_NtCreateCompositionInputSink & 0xFFF] = (SERVICE){(void *)NtCreateCompositionInputSink, STACK_ARGS(2), 1, 0};
#else
#warning "NtCreateCompositionInputSink has no syscall number"
#endif
#ifdef MIME_SVC_NtCreateCompositionSurfaceHandle
    table[MIME_SVC_NtCreateCompositionSurfaceHandle & 0xFFF] = (SERVICE){(void *)NtCreateCompositionSurfaceHandle, STACK_ARGS(3), 1, 0};
#else
#warning "NtCreateCompositionSurfaceHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtCreateImplicitCompositionInputSink
    table[MIME_SVC_NtCreateImplicitCompositionInputSink & 0xFFF] = (SERVICE){(void *)NtCreateImplicitCompositionInputSink, STACK_ARGS(2), 1, 0};
#else
#warning "NtCreateImplicitCompositionInputSink has no syscall number"
#endif
#ifdef MIME_SVC_NtDesktopCaptureBits
    table[MIME_SVC_NtDesktopCaptureBits & 0xFFF] = (SERVICE){(void *)NtDesktopCaptureBits, STACK_ARGS(8), 1, 0};
#else
#warning "NtDesktopCaptureBits has no syscall number"
#endif
#ifdef MIME_SVC_NtDuplicateCompositionInputSink
    table[MIME_SVC_NtDuplicateCompositionInputSink & 0xFFF] = (SERVICE){(void *)NtDuplicateCompositionInputSink, STACK_ARGS(2), 1, 0};
#else
#warning "NtDuplicateCompositionInputSink has no syscall number"
#endif
#ifdef MIME_SVC_NtEnableOneCoreTransformMode
    table[MIME_SVC_NtEnableOneCoreTransformMode & 0xFFF] = (SERVICE){(void *)NtEnableOneCoreTransformMode, STACK_ARGS(0), 1, 0};
#else
#warning "NtEnableOneCoreTransformMode has no syscall number"
#endif
#ifdef MIME_SVC_NtHWCursorUpdatePointer
    table[MIME_SVC_NtHWCursorUpdatePointer & 0xFFF] = (SERVICE){(void *)NtHWCursorUpdatePointer, STACK_ARGS(2), 1, 0};
#else
#warning "NtHWCursorUpdatePointer has no syscall number"
#endif
#ifdef MIME_SVC_NtInputSpaceRegionFromPoint
    table[MIME_SVC_NtInputSpaceRegionFromPoint & 0xFFF] = (SERVICE){(void *)NtInputSpaceRegionFromPoint, STACK_ARGS(5), 1, 0};
#else
#warning "NtInputSpaceRegionFromPoint has no syscall number"
#endif
#ifdef MIME_SVC_NtIsOneCoreTransformMode
    table[MIME_SVC_NtIsOneCoreTransformMode & 0xFFF] = (SERVICE){(void *)NtIsOneCoreTransformMode, STACK_ARGS(0), 1, 0};
#else
#warning "NtIsOneCoreTransformMode has no syscall number"
#endif
#ifdef MIME_SVC_NtKSTInitialize
    table[MIME_SVC_NtKSTInitialize & 0xFFF] = (SERVICE){(void *)NtKSTInitialize, STACK_ARGS(2), 1, 0};
#else
#warning "NtKSTInitialize has no syscall number"
#endif
#ifdef MIME_SVC_NtKSTWait
    table[MIME_SVC_NtKSTWait & 0xFFF] = (SERVICE){(void *)NtKSTWait, STACK_ARGS(0), 1, 0};
#else
#warning "NtKSTWait has no syscall number"
#endif
#ifdef MIME_SVC_NtMITAccessibilityTimerNotification
    table[MIME_SVC_NtMITAccessibilityTimerNotification & 0xFFF] = (SERVICE){(void *)NtMITAccessibilityTimerNotification, STACK_ARGS(1), 1, 0};
#else
#warning "NtMITAccessibilityTimerNotification has no syscall number"
#endif
#ifdef MIME_SVC_NtMITActivateInputProcessing
    table[MIME_SVC_NtMITActivateInputProcessing & 0xFFF] = (SERVICE){(void *)NtMITActivateInputProcessing, STACK_ARGS(2), 1, 0};
#else
#warning "NtMITActivateInputProcessing has no syscall number"
#endif
#ifdef MIME_SVC_NtMITConfigureVirtualTouchpad
    table[MIME_SVC_NtMITConfigureVirtualTouchpad & 0xFFF] = (SERVICE){(void *)NtMITConfigureVirtualTouchpad, STACK_ARGS(2), 1, 0};
#else
#warning "NtMITConfigureVirtualTouchpad has no syscall number"
#endif
#ifdef MIME_SVC_NtMITCoreMsgKOpenConnectionTo
    table[MIME_SVC_NtMITCoreMsgKOpenConnectionTo & 0xFFF] = (SERVICE){(void *)NtMITCoreMsgKOpenConnectionTo, STACK_ARGS(2), 1, 0};
#else
#warning "NtMITCoreMsgKOpenConnectionTo has no syscall number"
#endif
#ifdef MIME_SVC_NtMITDeactivateInputProcessing
    table[MIME_SVC_NtMITDeactivateInputProcessing & 0xFFF] = (SERVICE){(void *)NtMITDeactivateInputProcessing, STACK_ARGS(0), 1, 0};
#else
#warning "NtMITDeactivateInputProcessing has no syscall number"
#endif
#ifdef MIME_SVC_NtMITDisableMouseIntercept
    table[MIME_SVC_NtMITDisableMouseIntercept & 0xFFF] = (SERVICE){(void *)NtMITDisableMouseIntercept, STACK_ARGS(0), 1, 0};
#else
#warning "NtMITDisableMouseIntercept has no syscall number"
#endif
#ifdef MIME_SVC_NtMITDispatchCompletion
    table[MIME_SVC_NtMITDispatchCompletion & 0xFFF] = (SERVICE){(void *)NtMITDispatchCompletion, STACK_ARGS(2), 1, 0};
#else
#warning "NtMITDispatchCompletion has no syscall number"
#endif
#ifdef MIME_SVC_NtMITEnableMouseIntercept
    table[MIME_SVC_NtMITEnableMouseIntercept & 0xFFF] = (SERVICE){(void *)NtMITEnableMouseIntercept, STACK_ARGS(1), 1, 0};
#else
#warning "NtMITEnableMouseIntercept has no syscall number"
#endif
#ifdef MIME_SVC_NtMITGetCursorUpdateHandle
    table[MIME_SVC_NtMITGetCursorUpdateHandle & 0xFFF] = (SERVICE){(void *)NtMITGetCursorUpdateHandle, STACK_ARGS(0), 1, 0};
#else
#warning "NtMITGetCursorUpdateHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtMITInitMinuserThread
    table[MIME_SVC_NtMITInitMinuserThread & 0xFFF] = (SERVICE){(void *)NtMITInitMinuserThread, STACK_ARGS(1), 1, 0};
#else
#warning "NtMITInitMinuserThread has no syscall number"
#endif
#ifdef MIME_SVC_NtMITMinuserSetInputTransformOffset
    table[MIME_SVC_NtMITMinuserSetInputTransformOffset & 0xFFF] = (SERVICE){(void *)NtMITMinuserSetInputTransformOffset, STACK_ARGS(3), 1, 0};
#else
#warning "NtMITMinuserSetInputTransformOffset has no syscall number"
#endif
#ifdef MIME_SVC_NtMITMinuserWindowDestroyed
    table[MIME_SVC_NtMITMinuserWindowDestroyed & 0xFFF] = (SERVICE){(void *)NtMITMinuserWindowDestroyed, STACK_ARGS(1), 1, 0};
#else
#warning "NtMITMinuserWindowDestroyed has no syscall number"
#endif
#ifdef MIME_SVC_NtMITPostMouseInputMessage
    table[MIME_SVC_NtMITPostMouseInputMessage & 0xFFF] = (SERVICE){(void *)NtMITPostMouseInputMessage, STACK_ARGS(4), 1, 0};
#else
#warning "NtMITPostMouseInputMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtMITPostThreadEventMessage
    table[MIME_SVC_NtMITPostThreadEventMessage & 0xFFF] = (SERVICE){(void *)NtMITPostThreadEventMessage, STACK_ARGS(5), 1, 0};
#else
#warning "NtMITPostThreadEventMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtMITPostWindowEventMessage
    table[MIME_SVC_NtMITPostWindowEventMessage & 0xFFF] = (SERVICE){(void *)NtMITPostWindowEventMessage, STACK_ARGS(5), 1, 0};
#else
#warning "NtMITPostWindowEventMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtMITPrepareReceiveInputMessage
    table[MIME_SVC_NtMITPrepareReceiveInputMessage & 0xFFF] = (SERVICE){(void *)NtMITPrepareReceiveInputMessage, STACK_ARGS(6), 1, 0};
#else
#warning "NtMITPrepareReceiveInputMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtMITPrepareSendInputMessage
    table[MIME_SVC_NtMITPrepareSendInputMessage & 0xFFF] = (SERVICE){(void *)NtMITPrepareSendInputMessage, STACK_ARGS(3), 1, 0};
#else
#warning "NtMITPrepareSendInputMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtMITProcessDelegateCapturedPointers
    table[MIME_SVC_NtMITProcessDelegateCapturedPointers & 0xFFF] = (SERVICE){(void *)NtMITProcessDelegateCapturedPointers, STACK_ARGS(1), 1, 0};
#else
#warning "NtMITProcessDelegateCapturedPointers has no syscall number"
#endif
#ifdef MIME_SVC_NtMITSetInputCallbacks
    table[MIME_SVC_NtMITSetInputCallbacks & 0xFFF] = (SERVICE){(void *)NtMITSetInputCallbacks, STACK_ARGS(1), 1, 0};
#else
#warning "NtMITSetInputCallbacks has no syscall number"
#endif
#ifdef MIME_SVC_NtMITSetInputDelegationMode
    table[MIME_SVC_NtMITSetInputDelegationMode & 0xFFF] = (SERVICE){(void *)NtMITSetInputDelegationMode, STACK_ARGS(4), 1, 0};
#else
#warning "NtMITSetInputDelegationMode has no syscall number"
#endif
#ifdef MIME_SVC_NtMITSetInputObservationState
    table[MIME_SVC_NtMITSetInputObservationState & 0xFFF] = (SERVICE){(void *)NtMITSetInputObservationState, STACK_ARGS(3), 1, 0};
#else
#warning "NtMITSetInputObservationState has no syscall number"
#endif
#ifdef MIME_SVC_NtMITSetKeyboardInputRoutingPolicy
    table[MIME_SVC_NtMITSetKeyboardInputRoutingPolicy & 0xFFF] = (SERVICE){(void *)NtMITSetKeyboardInputRoutingPolicy, STACK_ARGS(1), 1, 0};
#else
#warning "NtMITSetKeyboardInputRoutingPolicy has no syscall number"
#endif
#ifdef MIME_SVC_NtMITSetKeyboardOverriderState
    table[MIME_SVC_NtMITSetKeyboardOverriderState & 0xFFF] = (SERVICE){(void *)NtMITSetKeyboardOverriderState, STACK_ARGS(1), 1, 0};
#else
#warning "NtMITSetKeyboardOverriderState has no syscall number"
#endif
#ifdef MIME_SVC_NtMITSetLastInputRecipient
    table[MIME_SVC_NtMITSetLastInputRecipient & 0xFFF] = (SERVICE){(void *)NtMITSetLastInputRecipient, STACK_ARGS(1), 1, 0};
#else
#warning "NtMITSetLastInputRecipient has no syscall number"
#endif
#ifdef MIME_SVC_NtMITSynthesizeKeyboardInput
    table[MIME_SVC_NtMITSynthesizeKeyboardInput & 0xFFF] = (SERVICE){(void *)NtMITSynthesizeKeyboardInput, STACK_ARGS(3), 1, 0};
#else
#warning "NtMITSynthesizeKeyboardInput has no syscall number"
#endif
#ifdef MIME_SVC_NtMITSynthesizeMouseInput
    table[MIME_SVC_NtMITSynthesizeMouseInput & 0xFFF] = (SERVICE){(void *)NtMITSynthesizeMouseInput, STACK_ARGS(3), 1, 0};
#else
#warning "NtMITSynthesizeMouseInput has no syscall number"
#endif
#ifdef MIME_SVC_NtMITSynthesizeTouchInput
    table[MIME_SVC_NtMITSynthesizeTouchInput & 0xFFF] = (SERVICE){(void *)NtMITSynthesizeTouchInput, STACK_ARGS(1), 1, 0};
#else
#warning "NtMITSynthesizeTouchInput has no syscall number"
#endif
#ifdef MIME_SVC_NtMITUninitMinuserThread
    table[MIME_SVC_NtMITUninitMinuserThread & 0xFFF] = (SERVICE){(void *)NtMITUninitMinuserThread, STACK_ARGS(0), 1, 0};
#else
#warning "NtMITUninitMinuserThread has no syscall number"
#endif
#ifdef MIME_SVC_NtMITUpdateInputGlobals
    table[MIME_SVC_NtMITUpdateInputGlobals & 0xFFF] = (SERVICE){(void *)NtMITUpdateInputGlobals, STACK_ARGS(5), 1, 0};
#else
#warning "NtMITUpdateInputGlobals has no syscall number"
#endif
#ifdef MIME_SVC_NtMapVisualRelativePoints
    table[MIME_SVC_NtMapVisualRelativePoints & 0xFFF] = (SERVICE){(void *)NtMapVisualRelativePoints, STACK_ARGS(7), 1, 0};
#else
#warning "NtMapVisualRelativePoints has no syscall number"
#endif
#ifdef MIME_SVC_NtMinGetInputTransform
    table[MIME_SVC_NtMinGetInputTransform & 0xFFF] = (SERVICE){(void *)NtMinGetInputTransform, STACK_ARGS(3), 1, 0};
#else
#warning "NtMinGetInputTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtMinInteropCoreMessagingWithInput
    table[MIME_SVC_NtMinInteropCoreMessagingWithInput & 0xFFF] = (SERVICE){(void *)NtMinInteropCoreMessagingWithInput, STACK_ARGS(1), 1, 0};
#else
#warning "NtMinInteropCoreMessagingWithInput has no syscall number"
#endif
#ifdef MIME_SVC_NtMinQPeekForInput
    table[MIME_SVC_NtMinQPeekForInput & 0xFFF] = (SERVICE){(void *)NtMinQPeekForInput, STACK_ARGS(9), 1, 0};
#else
#warning "NtMinQPeekForInput has no syscall number"
#endif
#ifdef MIME_SVC_NtMinQSuspendInputProcessing
    table[MIME_SVC_NtMinQSuspendInputProcessing & 0xFFF] = (SERVICE){(void *)NtMinQSuspendInputProcessing, STACK_ARGS(1), 1, 0};
#else
#warning "NtMinQSuspendInputProcessing has no syscall number"
#endif
#ifdef MIME_SVC_NtMinQUpdateWakeMask
    table[MIME_SVC_NtMinQUpdateWakeMask & 0xFFF] = (SERVICE){(void *)NtMinQUpdateWakeMask, STACK_ARGS(1), 1, 0};
#else
#warning "NtMinQUpdateWakeMask has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreBeginLayoutUpdate
    table[MIME_SVC_NtModerncoreBeginLayoutUpdate & 0xFFF] = (SERVICE){(void *)NtModerncoreBeginLayoutUpdate, STACK_ARGS(2), 1, 0};
#else
#warning "NtModerncoreBeginLayoutUpdate has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreCreateDCompositionHwndTarget
    table[MIME_SVC_NtModerncoreCreateDCompositionHwndTarget & 0xFFF] = (SERVICE){(void *)NtModerncoreCreateDCompositionHwndTarget, STACK_ARGS(4), 1, 0};
#else
#warning "NtModerncoreCreateDCompositionHwndTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreCreateGDIHwndTarget
    table[MIME_SVC_NtModerncoreCreateGDIHwndTarget & 0xFFF] = (SERVICE){(void *)NtModerncoreCreateGDIHwndTarget, STACK_ARGS(3), 1, 0};
#else
#warning "NtModerncoreCreateGDIHwndTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreDestroyDCompositionHwndTarget
    table[MIME_SVC_NtModerncoreDestroyDCompositionHwndTarget & 0xFFF] = (SERVICE){(void *)NtModerncoreDestroyDCompositionHwndTarget, STACK_ARGS(3), 1, 0};
#else
#warning "NtModerncoreDestroyDCompositionHwndTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreDestroyGDIHwndTarget
    table[MIME_SVC_NtModerncoreDestroyGDIHwndTarget & 0xFFF] = (SERVICE){(void *)NtModerncoreDestroyGDIHwndTarget, STACK_ARGS(2), 1, 0};
#else
#warning "NtModerncoreDestroyGDIHwndTarget has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreEnableResizeLayoutSynchronization
    table[MIME_SVC_NtModerncoreEnableResizeLayoutSynchronization & 0xFFF] = (SERVICE){(void *)NtModerncoreEnableResizeLayoutSynchronization, STACK_ARGS(3), 1, 0};
#else
#warning "NtModerncoreEnableResizeLayoutSynchronization has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreGetNavigationWindowVisual
    table[MIME_SVC_NtModerncoreGetNavigationWindowVisual & 0xFFF] = (SERVICE){(void *)NtModerncoreGetNavigationWindowVisual, STACK_ARGS(3), 1, 0};
#else
#warning "NtModerncoreGetNavigationWindowVisual has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreGetResizeDCompositionSynchronizationObject
    table[MIME_SVC_NtModerncoreGetResizeDCompositionSynchronizationObject & 0xFFF] = (SERVICE){(void *)NtModerncoreGetResizeDCompositionSynchronizationObject, STACK_ARGS(3), 1, 0};
#else
#warning "NtModerncoreGetResizeDCompositionSynchronizationObject has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreGetWindowContentVisual
    table[MIME_SVC_NtModerncoreGetWindowContentVisual & 0xFFF] = (SERVICE){(void *)NtModerncoreGetWindowContentVisual, STACK_ARGS(4), 1, 0};
#else
#warning "NtModerncoreGetWindowContentVisual has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreIdleTimerThread
    table[MIME_SVC_NtModerncoreIdleTimerThread & 0xFFF] = (SERVICE){(void *)NtModerncoreIdleTimerThread, STACK_ARGS(0), 1, 0};
#else
#warning "NtModerncoreIdleTimerThread has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreIsResizeLayoutSynchronizationEnabled
    table[MIME_SVC_NtModerncoreIsResizeLayoutSynchronizationEnabled & 0xFFF] = (SERVICE){(void *)NtModerncoreIsResizeLayoutSynchronizationEnabled, STACK_ARGS(2), 1, 0};
#else
#warning "NtModerncoreIsResizeLayoutSynchronizationEnabled has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreProcessConnect
    table[MIME_SVC_NtModerncoreProcessConnect & 0xFFF] = (SERVICE){(void *)NtModerncoreProcessConnect, STACK_ARGS(2), 1, 0};
#else
#warning "NtModerncoreProcessConnect has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreRegisterEnhancedNavigationWindowHandle
    table[MIME_SVC_NtModerncoreRegisterEnhancedNavigationWindowHandle & 0xFFF] = (SERVICE){(void *)NtModerncoreRegisterEnhancedNavigationWindowHandle, STACK_ARGS(2), 1, 0};
#else
#warning "NtModerncoreRegisterEnhancedNavigationWindowHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreRegisterNavigationWindowHandle
    table[MIME_SVC_NtModerncoreRegisterNavigationWindowHandle & 0xFFF] = (SERVICE){(void *)NtModerncoreRegisterNavigationWindowHandle, STACK_ARGS(2), 1, 0};
#else
#warning "NtModerncoreRegisterNavigationWindowHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreSetNavigationServiceSid
    table[MIME_SVC_NtModerncoreSetNavigationServiceSid & 0xFFF] = (SERVICE){(void *)NtModerncoreSetNavigationServiceSid, STACK_ARGS(1), 1, 0};
#else
#warning "NtModerncoreSetNavigationServiceSid has no syscall number"
#endif
#ifdef MIME_SVC_NtModerncoreUnregisterNavigationWindowHandle
    table[MIME_SVC_NtModerncoreUnregisterNavigationWindowHandle & 0xFFF] = (SERVICE){(void *)NtModerncoreUnregisterNavigationWindowHandle, STACK_ARGS(2), 1, 0};
#else
#warning "NtModerncoreUnregisterNavigationWindowHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtNotifyPresentToCompositionSurface
    table[MIME_SVC_NtNotifyPresentToCompositionSurface & 0xFFF] = (SERVICE){(void *)NtNotifyPresentToCompositionSurface, STACK_ARGS(2), 1, 0};
#else
#warning "NtNotifyPresentToCompositionSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtOpenCompositionSurfaceDirtyRegion
    table[MIME_SVC_NtOpenCompositionSurfaceDirtyRegion & 0xFFF] = (SERVICE){(void *)NtOpenCompositionSurfaceDirtyRegion, STACK_ARGS(4), 1, 0};
#else
#warning "NtOpenCompositionSurfaceDirtyRegion has no syscall number"
#endif
#ifdef MIME_SVC_NtOpenCompositionSurfaceRealizationInfo
    table[MIME_SVC_NtOpenCompositionSurfaceRealizationInfo & 0xFFF] = (SERVICE){(void *)NtOpenCompositionSurfaceRealizationInfo, STACK_ARGS(3), 1, 0};
#else
#warning "NtOpenCompositionSurfaceRealizationInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtOpenCompositionSurfaceSectionInfo
    table[MIME_SVC_NtOpenCompositionSurfaceSectionInfo & 0xFFF] = (SERVICE){(void *)NtOpenCompositionSurfaceSectionInfo, STACK_ARGS(4), 1, 0};
#else
#warning "NtOpenCompositionSurfaceSectionInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtQueryCompositionInputIsImplicit
    table[MIME_SVC_NtQueryCompositionInputIsImplicit & 0xFFF] = (SERVICE){(void *)NtQueryCompositionInputIsImplicit, STACK_ARGS(2), 1, 0};
#else
#warning "NtQueryCompositionInputIsImplicit has no syscall number"
#endif
#ifdef MIME_SVC_NtQueryCompositionInputQueueAndTransform
    table[MIME_SVC_NtQueryCompositionInputQueueAndTransform & 0xFFF] = (SERVICE){(void *)NtQueryCompositionInputQueueAndTransform, STACK_ARGS(4), 1, 0};
#else
#warning "NtQueryCompositionInputQueueAndTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtQueryCompositionInputSink
    table[MIME_SVC_NtQueryCompositionInputSink & 0xFFF] = (SERVICE){(void *)NtQueryCompositionInputSink, STACK_ARGS(2), 1, 0};
#else
#warning "NtQueryCompositionInputSink has no syscall number"
#endif
#ifdef MIME_SVC_NtQueryCompositionInputSinkLuid
    table[MIME_SVC_NtQueryCompositionInputSinkLuid & 0xFFF] = (SERVICE){(void *)NtQueryCompositionInputSinkLuid, STACK_ARGS(2), 1, 0};
#else
#warning "NtQueryCompositionInputSinkLuid has no syscall number"
#endif
#ifdef MIME_SVC_NtQueryCompositionInputSinkViewId
    table[MIME_SVC_NtQueryCompositionInputSinkViewId & 0xFFF] = (SERVICE){(void *)NtQueryCompositionInputSinkViewId, STACK_ARGS(2), 1, 0};
#else
#warning "NtQueryCompositionInputSinkViewId has no syscall number"
#endif
#ifdef MIME_SVC_NtQueryCompositionSurfaceBinding
    table[MIME_SVC_NtQueryCompositionSurfaceBinding & 0xFFF] = (SERVICE){(void *)NtQueryCompositionSurfaceBinding, STACK_ARGS(3), 1, 0};
#else
#warning "NtQueryCompositionSurfaceBinding has no syscall number"
#endif
#ifdef MIME_SVC_NtQueryCompositionSurfaceFrameRate
    table[MIME_SVC_NtQueryCompositionSurfaceFrameRate & 0xFFF] = (SERVICE){(void *)NtQueryCompositionSurfaceFrameRate, STACK_ARGS(2), 1, 0};
#else
#warning "NtQueryCompositionSurfaceFrameRate has no syscall number"
#endif
#ifdef MIME_SVC_NtQueryCompositionSurfaceHDRMetaData
    table[MIME_SVC_NtQueryCompositionSurfaceHDRMetaData & 0xFFF] = (SERVICE){(void *)NtQueryCompositionSurfaceHDRMetaData, STACK_ARGS(5), 1, 0};
#else
#warning "NtQueryCompositionSurfaceHDRMetaData has no syscall number"
#endif
#ifdef MIME_SVC_NtQueryCompositionSurfaceRenderingRealization
    table[MIME_SVC_NtQueryCompositionSurfaceRenderingRealization & 0xFFF] = (SERVICE){(void *)NtQueryCompositionSurfaceRenderingRealization, STACK_ARGS(2), 1, 0};
#else
#warning "NtQueryCompositionSurfaceRenderingRealization has no syscall number"
#endif
#ifdef MIME_SVC_NtQueryCompositionSurfaceStatistics
    table[MIME_SVC_NtQueryCompositionSurfaceStatistics & 0xFFF] = (SERVICE){(void *)NtQueryCompositionSurfaceStatistics, STACK_ARGS(3), 1, 0};
#else
#warning "NtQueryCompositionSurfaceStatistics has no syscall number"
#endif
#ifdef MIME_SVC_NtSetCompositionSurfaceAnalogExclusive
    table[MIME_SVC_NtSetCompositionSurfaceAnalogExclusive & 0xFFF] = (SERVICE){(void *)NtSetCompositionSurfaceAnalogExclusive, STACK_ARGS(2), 1, 0};
#else
#warning "NtSetCompositionSurfaceAnalogExclusive has no syscall number"
#endif
#ifdef MIME_SVC_NtSetCompositionSurfaceBufferUsage
    table[MIME_SVC_NtSetCompositionSurfaceBufferUsage & 0xFFF] = (SERVICE){(void *)NtSetCompositionSurfaceBufferUsage, STACK_ARGS(5), 1, 0};
#else
#warning "NtSetCompositionSurfaceBufferUsage has no syscall number"
#endif
#ifdef MIME_SVC_NtSetCompositionSurfaceDirectFlipState
    table[MIME_SVC_NtSetCompositionSurfaceDirectFlipState & 0xFFF] = (SERVICE){(void *)NtSetCompositionSurfaceDirectFlipState, STACK_ARGS(3), 1, 0};
#else
#warning "NtSetCompositionSurfaceDirectFlipState has no syscall number"
#endif
#ifdef MIME_SVC_NtSetCompositionSurfaceIndependentFlipInfo
    table[MIME_SVC_NtSetCompositionSurfaceIndependentFlipInfo & 0xFFF] = (SERVICE){(void *)NtSetCompositionSurfaceIndependentFlipInfo, STACK_ARGS(8), 1, 0};
#else
#warning "NtSetCompositionSurfaceIndependentFlipInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtSetCompositionSurfaceStatistics
    table[MIME_SVC_NtSetCompositionSurfaceStatistics & 0xFFF] = (SERVICE){(void *)NtSetCompositionSurfaceStatistics, STACK_ARGS(3), 1, 0};
#else
#warning "NtSetCompositionSurfaceStatistics has no syscall number"
#endif
#ifdef MIME_SVC_NtSetCursorInputSpace
    table[MIME_SVC_NtSetCursorInputSpace & 0xFFF] = (SERVICE){(void *)NtSetCursorInputSpace, STACK_ARGS(1), 1, 0};
#else
#warning "NtSetCursorInputSpace has no syscall number"
#endif
#ifdef MIME_SVC_NtSetPointerDeviceInputSpace
    table[MIME_SVC_NtSetPointerDeviceInputSpace & 0xFFF] = (SERVICE){(void *)NtSetPointerDeviceInputSpace, STACK_ARGS(3), 1, 0};
#else
#warning "NtSetPointerDeviceInputSpace has no syscall number"
#endif
#ifdef MIME_SVC_NtSetShellCursorState
    table[MIME_SVC_NtSetShellCursorState & 0xFFF] = (SERVICE){(void *)NtSetShellCursorState, STACK_ARGS(3), 1, 0};
#else
#warning "NtSetShellCursorState has no syscall number"
#endif
#ifdef MIME_SVC_NtTokenManagerConfirmOutstandingAnalogToken
    table[MIME_SVC_NtTokenManagerConfirmOutstandingAnalogToken & 0xFFF] = (SERVICE){(void *)NtTokenManagerConfirmOutstandingAnalogToken, STACK_ARGS(0), 1, 0};
#else
#warning "NtTokenManagerConfirmOutstandingAnalogToken has no syscall number"
#endif
#ifdef MIME_SVC_NtTokenManagerCreateCompositionTokenHandle
    table[MIME_SVC_NtTokenManagerCreateCompositionTokenHandle & 0xFFF] = (SERVICE){(void *)NtTokenManagerCreateCompositionTokenHandle, STACK_ARGS(6), 1, 0};
#else
#warning "NtTokenManagerCreateCompositionTokenHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtTokenManagerCreateFlipObjectReturnTokenHandle
    table[MIME_SVC_NtTokenManagerCreateFlipObjectReturnTokenHandle & 0xFFF] = (SERVICE){(void *)NtTokenManagerCreateFlipObjectReturnTokenHandle, STACK_ARGS(4), 1, 0};
#else
#warning "NtTokenManagerCreateFlipObjectReturnTokenHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtTokenManagerCreateFlipObjectTokenHandle
    table[MIME_SVC_NtTokenManagerCreateFlipObjectTokenHandle & 0xFFF] = (SERVICE){(void *)NtTokenManagerCreateFlipObjectTokenHandle, STACK_ARGS(9), 1, 0};
#else
#warning "NtTokenManagerCreateFlipObjectTokenHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtTokenManagerGetAnalogExclusiveSurfaceUpdates
    table[MIME_SVC_NtTokenManagerGetAnalogExclusiveSurfaceUpdates & 0xFFF] = (SERVICE){(void *)NtTokenManagerGetAnalogExclusiveSurfaceUpdates, STACK_ARGS(5), 1, 0};
#else
#warning "NtTokenManagerGetAnalogExclusiveSurfaceUpdates has no syscall number"
#endif
#ifdef MIME_SVC_NtTokenManagerGetAnalogExclusiveTokenEvent
    table[MIME_SVC_NtTokenManagerGetAnalogExclusiveTokenEvent & 0xFFF] = (SERVICE){(void *)NtTokenManagerGetAnalogExclusiveTokenEvent, STACK_ARGS(1), 1, 0};
#else
#warning "NtTokenManagerGetAnalogExclusiveTokenEvent has no syscall number"
#endif
#ifdef MIME_SVC_NtTokenManagerOpenSectionAndEvents
    table[MIME_SVC_NtTokenManagerOpenSectionAndEvents & 0xFFF] = (SERVICE){(void *)NtTokenManagerOpenSectionAndEvents, STACK_ARGS(3), 1, 0};
#else
#warning "NtTokenManagerOpenSectionAndEvents has no syscall number"
#endif
#ifdef MIME_SVC_NtTokenManagerThread
    table[MIME_SVC_NtTokenManagerThread & 0xFFF] = (SERVICE){(void *)NtTokenManagerThread, STACK_ARGS(1), 1, 0};
#else
#warning "NtTokenManagerThread has no syscall number"
#endif
#ifdef MIME_SVC_NtUpdateInputSinkTransforms
    table[MIME_SVC_NtUpdateInputSinkTransforms & 0xFFF] = (SERVICE){(void *)NtUpdateInputSinkTransforms, STACK_ARGS(2), 1, 0};
#else
#warning "NtUpdateInputSinkTransforms has no syscall number"
#endif
#ifdef MIME_SVC_NtValidateCompositionSurfaceHandle
    table[MIME_SVC_NtValidateCompositionSurfaceHandle & 0xFFF] = (SERVICE){(void *)NtValidateCompositionSurfaceHandle, STACK_ARGS(2), 1, 0};
#else
#warning "NtValidateCompositionSurfaceHandle has no syscall number"
#endif
#ifdef MIME_SVC_NtVisualCaptureBits
    table[MIME_SVC_NtVisualCaptureBits & 0xFFF] = (SERVICE){(void *)NtVisualCaptureBits, STACK_ARGS(9), 1, 0};
#else
#warning "NtVisualCaptureBits has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiAddEmbFontToDC
    table[MIME_SVC_NtGdiAddEmbFontToDC & 0xFFF] = (SERVICE){(void *)NtGdiAddEmbFontToDC, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiAddEmbFontToDC has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiAddRemoteFontToDC
    table[MIME_SVC_NtGdiAddRemoteFontToDC & 0xFFF] = (SERVICE){(void *)NtGdiAddRemoteFontToDC, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiAddRemoteFontToDC has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiAddRemoteMMInstanceToDC
    table[MIME_SVC_NtGdiAddRemoteMMInstanceToDC & 0xFFF] = (SERVICE){(void *)NtGdiAddRemoteMMInstanceToDC, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiAddRemoteMMInstanceToDC has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiBRUSHOBJ_DeleteRbrush
    table[MIME_SVC_NtGdiBRUSHOBJ_DeleteRbrush & 0xFFF] = (SERVICE){(void *)NtGdiBRUSHOBJ_DeleteRbrush, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiBRUSHOBJ_DeleteRbrush has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiBRUSHOBJ_hGetColorTransform
    table[MIME_SVC_NtGdiBRUSHOBJ_hGetColorTransform & 0xFFF] = (SERVICE){(void *)NtGdiBRUSHOBJ_hGetColorTransform, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiBRUSHOBJ_hGetColorTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiBRUSHOBJ_pvAllocRbrush
    table[MIME_SVC_NtGdiBRUSHOBJ_pvAllocRbrush & 0xFFF] = (SERVICE){(void *)NtGdiBRUSHOBJ_pvAllocRbrush, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiBRUSHOBJ_pvAllocRbrush has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiBRUSHOBJ_pvGetRbrush
    table[MIME_SVC_NtGdiBRUSHOBJ_pvGetRbrush & 0xFFF] = (SERVICE){(void *)NtGdiBRUSHOBJ_pvGetRbrush, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiBRUSHOBJ_pvGetRbrush has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiBRUSHOBJ_ulGetBrushColor
    table[MIME_SVC_NtGdiBRUSHOBJ_ulGetBrushColor & 0xFFF] = (SERVICE){(void *)NtGdiBRUSHOBJ_ulGetBrushColor, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiBRUSHOBJ_ulGetBrushColor has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiBeginGdiRendering
    table[MIME_SVC_NtGdiBeginGdiRendering & 0xFFF] = (SERVICE){(void *)NtGdiBeginGdiRendering, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiBeginGdiRendering has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiChangeGhostFont
    table[MIME_SVC_NtGdiChangeGhostFont & 0xFFF] = (SERVICE){(void *)NtGdiChangeGhostFont, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiChangeGhostFont has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCheckBitmapBits
    table[MIME_SVC_NtGdiCheckBitmapBits & 0xFFF] = (SERVICE){(void *)NtGdiCheckBitmapBits, STACK_ARGS(8), 1, 0};
#else
#warning "NtGdiCheckBitmapBits has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiColorCorrectPalette
    table[MIME_SVC_NtGdiColorCorrectPalette & 0xFFF] = (SERVICE){(void *)NtGdiColorCorrectPalette, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiColorCorrectPalette has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateBitmapFromDxSurface
    table[MIME_SVC_NtGdiCreateBitmapFromDxSurface & 0xFFF] = (SERVICE){(void *)NtGdiCreateBitmapFromDxSurface, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiCreateBitmapFromDxSurface has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateBitmapFromDxSurface2
    table[MIME_SVC_NtGdiCreateBitmapFromDxSurface2 & 0xFFF] = (SERVICE){(void *)NtGdiCreateBitmapFromDxSurface2, STACK_ARGS(7), 1, 0};
#else
#warning "NtGdiCreateBitmapFromDxSurface2 has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateColorTransform
    table[MIME_SVC_NtGdiCreateColorTransform & 0xFFF] = (SERVICE){(void *)NtGdiCreateColorTransform, STACK_ARGS(8), 1, 0};
#else
#warning "NtGdiCreateColorTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateServerMetaFile
    table[MIME_SVC_NtGdiCreateServerMetaFile & 0xFFF] = (SERVICE){(void *)NtGdiCreateServerMetaFile, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiCreateServerMetaFile has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiCreateSessionMappedDIBSection
    table[MIME_SVC_NtGdiCreateSessionMappedDIBSection & 0xFFF] = (SERVICE){(void *)NtGdiCreateSessionMappedDIBSection, STACK_ARGS(8), 1, 0};
#else
#warning "NtGdiCreateSessionMappedDIBSection has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdCreateFullscreenSprite
    table[MIME_SVC_NtGdiDdCreateFullscreenSprite & 0xFFF] = (SERVICE){(void *)NtGdiDdCreateFullscreenSprite, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiDdCreateFullscreenSprite has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdDestroyFullscreenSprite
    table[MIME_SVC_NtGdiDdDestroyFullscreenSprite & 0xFFF] = (SERVICE){(void *)NtGdiDdDestroyFullscreenSprite, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiDdDestroyFullscreenSprite has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdNotifyFullscreenSpriteUpdate
    table[MIME_SVC_NtGdiDdNotifyFullscreenSpriteUpdate & 0xFFF] = (SERVICE){(void *)NtGdiDdNotifyFullscreenSpriteUpdate, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiDdNotifyFullscreenSpriteUpdate has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDdQueryVisRgnUniqueness
    table[MIME_SVC_NtGdiDdQueryVisRgnUniqueness & 0xFFF] = (SERVICE){(void *)NtGdiDdQueryVisRgnUniqueness, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiDdQueryVisRgnUniqueness has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDeleteColorTransform
    table[MIME_SVC_NtGdiDeleteColorTransform & 0xFFF] = (SERVICE){(void *)NtGdiDeleteColorTransform, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiDeleteColorTransform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDisableUMPDSandboxing
    table[MIME_SVC_NtGdiDisableUMPDSandboxing & 0xFFF] = (SERVICE){(void *)NtGdiDisableUMPDSandboxing, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiDisableUMPDSandboxing has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDoBanding
    table[MIME_SVC_NtGdiDoBanding & 0xFFF] = (SERVICE){(void *)NtGdiDoBanding, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiDoBanding has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiDwmCreatedBitmapRemotingOutput
    table[MIME_SVC_NtGdiDwmCreatedBitmapRemotingOutput & 0xFFF] = (SERVICE){(void *)NtGdiDwmCreatedBitmapRemotingOutput, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiDwmCreatedBitmapRemotingOutput has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEnableEudc
    table[MIME_SVC_NtGdiEnableEudc & 0xFFF] = (SERVICE){(void *)NtGdiEnableEudc, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiEnableEudc has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEndGdiRendering
    table[MIME_SVC_NtGdiEndGdiRendering & 0xFFF] = (SERVICE){(void *)NtGdiEndGdiRendering, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiEndGdiRendering has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiEudcLoadUnloadLink
    table[MIME_SVC_NtGdiEudcLoadUnloadLink & 0xFFF] = (SERVICE){(void *)NtGdiEudcLoadUnloadLink, STACK_ARGS(7), 1, 0};
#else
#warning "NtGdiEudcLoadUnloadLink has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFONTOBJ_cGetAllGlyphHandles
    table[MIME_SVC_NtGdiFONTOBJ_cGetAllGlyphHandles & 0xFFF] = (SERVICE){(void *)NtGdiFONTOBJ_cGetAllGlyphHandles, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiFONTOBJ_cGetAllGlyphHandles has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFONTOBJ_cGetGlyphs
    table[MIME_SVC_NtGdiFONTOBJ_cGetGlyphs & 0xFFF] = (SERVICE){(void *)NtGdiFONTOBJ_cGetGlyphs, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiFONTOBJ_cGetGlyphs has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFONTOBJ_pQueryGlyphAttrs
    table[MIME_SVC_NtGdiFONTOBJ_pQueryGlyphAttrs & 0xFFF] = (SERVICE){(void *)NtGdiFONTOBJ_pQueryGlyphAttrs, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiFONTOBJ_pQueryGlyphAttrs has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFONTOBJ_pfdg
    table[MIME_SVC_NtGdiFONTOBJ_pfdg & 0xFFF] = (SERVICE){(void *)NtGdiFONTOBJ_pfdg, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiFONTOBJ_pfdg has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFONTOBJ_pifi
    table[MIME_SVC_NtGdiFONTOBJ_pifi & 0xFFF] = (SERVICE){(void *)NtGdiFONTOBJ_pifi, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiFONTOBJ_pifi has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFONTOBJ_pvTrueTypeFontFile
    table[MIME_SVC_NtGdiFONTOBJ_pvTrueTypeFontFile & 0xFFF] = (SERVICE){(void *)NtGdiFONTOBJ_pvTrueTypeFontFile, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiFONTOBJ_pvTrueTypeFontFile has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFONTOBJ_pxoGetXform
    table[MIME_SVC_NtGdiFONTOBJ_pxoGetXform & 0xFFF] = (SERVICE){(void *)NtGdiFONTOBJ_pxoGetXform, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiFONTOBJ_pxoGetXform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFONTOBJ_vGetInfo
    table[MIME_SVC_NtGdiFONTOBJ_vGetInfo & 0xFFF] = (SERVICE){(void *)NtGdiFONTOBJ_vGetInfo, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiFONTOBJ_vGetInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiForceUFIMapping
    table[MIME_SVC_NtGdiForceUFIMapping & 0xFFF] = (SERVICE){(void *)NtGdiForceUFIMapping, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiForceUFIMapping has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiFullscreenControl
    table[MIME_SVC_NtGdiFullscreenControl & 0xFFF] = (SERVICE){(void *)NtGdiFullscreenControl, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiFullscreenControl has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetColorSpaceforBitmap
    table[MIME_SVC_NtGdiGetColorSpaceforBitmap & 0xFFF] = (SERVICE){(void *)NtGdiGetColorSpaceforBitmap, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiGetColorSpaceforBitmap has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetDhpdev
    table[MIME_SVC_NtGdiGetDhpdev & 0xFFF] = (SERVICE){(void *)NtGdiGetDhpdev, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiGetDhpdev has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetEmbUFI
    table[MIME_SVC_NtGdiGetEmbUFI & 0xFFF] = (SERVICE){(void *)NtGdiGetEmbUFI, STACK_ARGS(7), 1, 0};
#else
#warning "NtGdiGetEmbUFI has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetEmbedFonts
    table[MIME_SVC_NtGdiGetEmbedFonts & 0xFFF] = (SERVICE){(void *)NtGdiGetEmbedFonts, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiGetEmbedFonts has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetEudcTimeStampEx
    table[MIME_SVC_NtGdiGetEudcTimeStampEx & 0xFFF] = (SERVICE){(void *)NtGdiGetEudcTimeStampEx, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetEudcTimeStampEx has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetLinkedUFIs
    table[MIME_SVC_NtGdiGetLinkedUFIs & 0xFFF] = (SERVICE){(void *)NtGdiGetLinkedUFIs, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiGetLinkedUFIs has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetPerBandInfo
    table[MIME_SVC_NtGdiGetPerBandInfo & 0xFFF] = (SERVICE){(void *)NtGdiGetPerBandInfo, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiGetPerBandInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetServerMetaFileBits
    table[MIME_SVC_NtGdiGetServerMetaFileBits & 0xFFF] = (SERVICE){(void *)NtGdiGetServerMetaFileBits, STACK_ARGS(7), 1, 0};
#else
#warning "NtGdiGetServerMetaFileBits has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetSpoolMessage
    table[MIME_SVC_NtGdiGetSpoolMessage & 0xFFF] = (SERVICE){(void *)NtGdiGetSpoolMessage, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiGetSpoolMessage has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetStats
    table[MIME_SVC_NtGdiGetStats & 0xFFF] = (SERVICE){(void *)NtGdiGetStats, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiGetStats has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetStringBitmapW
    table[MIME_SVC_NtGdiGetStringBitmapW & 0xFFF] = (SERVICE){(void *)NtGdiGetStringBitmapW, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiGetStringBitmapW has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetUFI
    table[MIME_SVC_NtGdiGetUFI & 0xFFF] = (SERVICE){(void *)NtGdiGetUFI, STACK_ARGS(6), 1, 0};
#else
#warning "NtGdiGetUFI has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiGetUFIPathname
    table[MIME_SVC_NtGdiGetUFIPathname & 0xFFF] = (SERVICE){(void *)NtGdiGetUFIPathname, STACK_ARGS(10), 1, 0};
#else
#warning "NtGdiGetUFIPathname has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiHLSurfGetInformation
    table[MIME_SVC_NtGdiHLSurfGetInformation & 0xFFF] = (SERVICE){(void *)NtGdiHLSurfGetInformation, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiHLSurfGetInformation has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiHLSurfSetInformation
    table[MIME_SVC_NtGdiHLSurfSetInformation & 0xFFF] = (SERVICE){(void *)NtGdiHLSurfSetInformation, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiHLSurfSetInformation has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiIcmBrushInfo
    table[MIME_SVC_NtGdiIcmBrushInfo & 0xFFF] = (SERVICE){(void *)NtGdiIcmBrushInfo, STACK_ARGS(8), 1, 0};
#else
#warning "NtGdiIcmBrushInfo has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiInit
    table[MIME_SVC_NtGdiInit & 0xFFF] = (SERVICE){(void *)NtGdiInit, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiInit has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiInitSpool
    table[MIME_SVC_NtGdiInitSpool & 0xFFF] = (SERVICE){(void *)NtGdiInitSpool, STACK_ARGS(0), 1, 0};
#else
#warning "NtGdiInitSpool has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMakeFontDir
    table[MIME_SVC_NtGdiMakeFontDir & 0xFFF] = (SERVICE){(void *)NtGdiMakeFontDir, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiMakeFontDir has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMakeObjectUnXferable
    table[MIME_SVC_NtGdiMakeObjectUnXferable & 0xFFF] = (SERVICE){(void *)NtGdiMakeObjectUnXferable, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiMakeObjectUnXferable has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiMakeObjectXferable
    table[MIME_SVC_NtGdiMakeObjectXferable & 0xFFF] = (SERVICE){(void *)NtGdiMakeObjectXferable, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiMakeObjectXferable has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiRemoveMergeFont
    table[MIME_SVC_NtGdiRemoveMergeFont & 0xFFF] = (SERVICE){(void *)NtGdiRemoveMergeFont, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiRemoveMergeFont has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSTROBJ_bEnum
    table[MIME_SVC_NtGdiSTROBJ_bEnum & 0xFFF] = (SERVICE){(void *)NtGdiSTROBJ_bEnum, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSTROBJ_bEnum has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSTROBJ_bEnumPositionsOnly
    table[MIME_SVC_NtGdiSTROBJ_bEnumPositionsOnly & 0xFFF] = (SERVICE){(void *)NtGdiSTROBJ_bEnumPositionsOnly, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSTROBJ_bEnumPositionsOnly has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSTROBJ_bGetAdvanceWidths
    table[MIME_SVC_NtGdiSTROBJ_bGetAdvanceWidths & 0xFFF] = (SERVICE){(void *)NtGdiSTROBJ_bGetAdvanceWidths, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiSTROBJ_bGetAdvanceWidths has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSTROBJ_dwGetCodePage
    table[MIME_SVC_NtGdiSTROBJ_dwGetCodePage & 0xFFF] = (SERVICE){(void *)NtGdiSTROBJ_dwGetCodePage, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiSTROBJ_dwGetCodePage has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSTROBJ_vEnumStart
    table[MIME_SVC_NtGdiSTROBJ_vEnumStart & 0xFFF] = (SERVICE){(void *)NtGdiSTROBJ_vEnumStart, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiSTROBJ_vEnumStart has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetLinkedUFIs
    table[MIME_SVC_NtGdiSetLinkedUFIs & 0xFFF] = (SERVICE){(void *)NtGdiSetLinkedUFIs, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSetLinkedUFIs has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetMagicColors
    table[MIME_SVC_NtGdiSetMagicColors & 0xFFF] = (SERVICE){(void *)NtGdiSetMagicColors, STACK_ARGS(3), 1, 0};
#else
#warning "NtGdiSetMagicColors has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetPUMPDOBJ
    table[MIME_SVC_NtGdiSetPUMPDOBJ & 0xFFF] = (SERVICE){(void *)NtGdiSetPUMPDOBJ, STACK_ARGS(4), 1, 0};
#else
#warning "NtGdiSetPUMPDOBJ has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiSetUMPDSandboxState
    table[MIME_SVC_NtGdiSetUMPDSandboxState & 0xFFF] = (SERVICE){(void *)NtGdiSetUMPDSandboxState, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiSetUMPDSandboxState has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiUMPDEngFreeUserMem
    table[MIME_SVC_NtGdiUMPDEngFreeUserMem & 0xFFF] = (SERVICE){(void *)NtGdiUMPDEngFreeUserMem, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiUMPDEngFreeUserMem has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiUnloadPrinterDriver
    table[MIME_SVC_NtGdiUnloadPrinterDriver & 0xFFF] = (SERVICE){(void *)NtGdiUnloadPrinterDriver, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiUnloadPrinterDriver has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiUnmapMemFont
    table[MIME_SVC_NtGdiUnmapMemFont & 0xFFF] = (SERVICE){(void *)NtGdiUnmapMemFont, STACK_ARGS(1), 1, 0};
#else
#warning "NtGdiUnmapMemFont has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiXFORMOBJ_bApplyXform
    table[MIME_SVC_NtGdiXFORMOBJ_bApplyXform & 0xFFF] = (SERVICE){(void *)NtGdiXFORMOBJ_bApplyXform, STACK_ARGS(5), 1, 0};
#else
#warning "NtGdiXFORMOBJ_bApplyXform has no syscall number"
#endif
#ifdef MIME_SVC_NtGdiXFORMOBJ_iGetXform
    table[MIME_SVC_NtGdiXFORMOBJ_iGetXform & 0xFFF] = (SERVICE){(void *)NtGdiXFORMOBJ_iGetXform, STACK_ARGS(2), 1, 0};
#else
#warning "NtGdiXFORMOBJ_iGetXform has no syscall number"
#endif
}
