#pragma once

/*
 * the tables of a keyboard layout file, as kbd.h of the driver kit lays them out. the pointers are 64 bits wide in
 * the 32-bit files too, since the window manager reads the file whatever process loaded it. the window manager sees
 * them as the addresses the file holds, KBD_FILE_VIEW.
 */
#if defined(KBD_FILE_VIEW)
#define KBD_POINTER(type, name) ULONGLONG name
#elif defined(__i386__)
#define KBD_POINTER(type, name) \
    union { \
        type *name; \
        ULONGLONG name##Wide; \
    }
#define KBD_PTR(value) {value}
#else
#define KBD_POINTER(type, name) type *name
#define KBD_PTR(value) value
#endif

#define KBDBASE 0
#define KBDSHIFT 1
#define KBDCTRL 2
#define KBDALT 4
#define KBDKANA 8
#define KBDROYA 0x10
#define KBDLOYA 0x20
#define KBDGRPSELTAP 0x80

#define SHFT_INVALID 0x0F

#define WCH_NONE 0xF000
#define WCH_DEAD 0xF001
#define WCH_LGTR 0xF002

#define CAPLOK 0x01
#define SGCAPS 0x02
#define CAPLOKALTGR 0x04
#define KANALOK 0x08
#define GRPSELTAP 0x80

#define KBDEXT 0x0100
#define KBDMULTIVK 0x0200
#define KBDSPECIAL 0x0400
#define KBDNUMPAD 0x0800
#define KBDUNICODE 0x1000
#define KBDINJECTEDVK 0x2000
#define KBDMAPPEDVK 0x4000
#define KBDBREAK 0x8000

#define KLLF_ALTGR 0x0001
#define KLLF_SHIFTLOCK 0x0002
#define KLLF_LRM_RLM 0x0004

#define NLSKBD_INFO_SEND_IME_NOTIFICATION 0x01
#define NLSKBD_INFO_ACCESSIBILITY_KEYMAP 0x02
#define NLSKBD_INFO_EMURATE_101_LAYOUT 0x10
#define NLSKBD_INFO_EMURATE_106_LAYOUT 0x20

typedef struct _VK_TO_BIT {
    BYTE Vk;
    BYTE ModBits;
} VK_TO_BIT;

typedef struct _MODIFIERS {
    KBD_POINTER(const VK_TO_BIT, pVkToBit);
    WORD wMaxModBits;
    BYTE ModNumber[64];
} MODIFIERS;

#define KBD_VK_TO_WCHARS(count) \
    typedef struct _VK_TO_WCHARS##count { \
        BYTE VirtualKey; \
        BYTE Attributes; \
        WCHAR wch[count]; \
    } VK_TO_WCHARS##count
KBD_VK_TO_WCHARS(1);
KBD_VK_TO_WCHARS(2);
KBD_VK_TO_WCHARS(3);
KBD_VK_TO_WCHARS(4);
KBD_VK_TO_WCHARS(5);
KBD_VK_TO_WCHARS(6);
KBD_VK_TO_WCHARS(7);
KBD_VK_TO_WCHARS(8);
KBD_VK_TO_WCHARS(9);
KBD_VK_TO_WCHARS(10);

typedef struct _VK_TO_WCHAR_TABLE {
    KBD_POINTER(const void, pVkToWchars);
    BYTE nModifications;
    BYTE cbSize;
} VK_TO_WCHAR_TABLE;

typedef struct _DEADKEY {
    DWORD dwBoth;
    WCHAR wchComposed;
    USHORT uFlags;
} DEADKEY;

#define KBD_LIGATURE(count) \
    typedef struct _LIGATURE##count { \
        BYTE VirtualKey; \
        WORD ModificationNumber; \
        WCHAR wch[count]; \
    } LIGATURE##count
KBD_LIGATURE(1);
KBD_LIGATURE(2);
KBD_LIGATURE(3);
KBD_LIGATURE(4);
KBD_LIGATURE(5);

typedef struct _VSC_LPWSTR {
    BYTE vsc;
    KBD_POINTER(const WCHAR, pwsz);
} VSC_LPWSTR;

typedef struct _DEADKEY_LPWSTR {
    KBD_POINTER(const WCHAR, pwsz);
} DEADKEY_LPWSTR;

typedef struct _VSC_VK {
    BYTE Vsc;
    USHORT Vk;
} VSC_VK;

typedef struct tagKbdLayer {
    KBD_POINTER(const MODIFIERS, pCharModifiers);
    KBD_POINTER(const VK_TO_WCHAR_TABLE, pVkToWcharTable);
    KBD_POINTER(const DEADKEY, pDeadKey);
    KBD_POINTER(const VSC_LPWSTR, pKeyNames);
    KBD_POINTER(const VSC_LPWSTR, pKeyNamesExt);
    KBD_POINTER(const DEADKEY_LPWSTR, pKeyNamesDead);
    KBD_POINTER(const USHORT, pusVSCtoVK);
    BYTE bMaxVSCtoVK;
    KBD_POINTER(const VSC_VK, pVSCtoVK_E0);
    KBD_POINTER(const VSC_VK, pVSCtoVK_E1);
    DWORD fLocaleFlags;
    BYTE nLgMax;
    BYTE cbLgEntry;
    KBD_POINTER(const void, pLigature);
    DWORD dwType;
    DWORD dwSubType;
} KBDTABLES;

typedef struct _VK_FUNCTION_PARAM {
    BYTE NLSFEProcIndex;
    ULONG NLSFEProcParam;
} VK_FPARAM;

typedef struct _VK_TO_FUNCTION_TABLE {
    BYTE Vk;
    BYTE NLSFEProcType;
    BYTE NLSFEProcCurrent;
    BYTE NLSFEProcSwitch;
    VK_FPARAM NLSFEProc[8];
    VK_FPARAM NLSFEProcAlt[8];
} VK_F;

typedef struct tagKbdNlsLayer {
    USHORT OEMIdentifier;
    USHORT LayoutInformation;
    UINT NumOfVkToF;
    KBD_POINTER(const VK_F, pVkToF);
    INT NumOfMouseVKey;
    KBD_POINTER(const USHORT, pusMouseVKey);
} KBDNLSTABLES;

/* the files a layout names for the keyboards that may be plugged, KbdLayerMultiDescriptor. */
#define KBDTABLE_MULTI_MAX 8
typedef struct _KBDTABLE_DESC {
    WCHAR wszDllName[32];
    DWORD dwType;
    DWORD dwSubType;
} KBDTABLE_DESC;

typedef struct _KBDTABLE_MULTI {
    UINT nTables;
    KBDTABLE_DESC aKbdTables[KBDTABLE_MULTI_MAX];
} KBDTABLE_MULTI;

/* the keyboard of the client of a remote session, which KbdLayerRealDllFile is given there. */
typedef struct _CLIENTKEYBOARDTYPE {
    ULONG Type;
    ULONG SubType;
    ULONG FunctionKey;
} CLIENTKEYBOARDTYPE;
