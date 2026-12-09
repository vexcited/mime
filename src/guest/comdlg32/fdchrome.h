#ifndef MIME_COMDLG32_FDCHROME_H
#define MIME_COMDLG32_FDCHROME_H

#include "comdlg32_private.h"
#include <mime/win32/commctrl.h>

BOOL FdcRegister(void);

/* a flat button that draws a part of the visual style, with text beside it. it sends BN_CLICKED as a button does. */
enum {
    FDCB_BAR = 1,   /* on the command bar: a frame around it while the pointer is over it. */
    FDCB_DROP = 2,  /* it opens a menu, so it clicks when pressed and stays down until the click is answered. */
    FDCB_ARROW = 4, /* the arrow of a menu after its text. */
    FDCB_BAND = 8,  /* on the face of the dialog, and its picture turns over while it is checked. */
};
/* the pictures: the arrows of the row of the address, then those of the bar of the commands. */
enum { FDCP_BACK = 1, FDCP_FORWARD, FDCP_RECENT, FDCP_UP };
enum { FDCP_VIEWS = 11, FDCP_PANE, FDCP_FOLD };
HWND FdcCreateButton(HWND parent, int id, int part, LPCWSTR text, DWORD flags);
int FdcButtonWidth(HWND button);
void FdcButtonCheck(HWND button, BOOL checked);

/* the bar the commands sit on. the clicks of its buttons go to its parent. */
HWND FdcCreateBar(HWND parent);

/* the address bar: the places that lead to the folder shown, each with the arrow of its folders after it. */
typedef struct _FDC_PLACE {
    WCHAR Label[MAX_PATH];
    WCHAR Path[MAX_PATH];
} FDC_PLACE;

enum {
    FDAN_PLACE = 0x700, /* a place was clicked. */
    FDAN_AFTER,         /* the arrow after a place. */
    FDAN_HIDDEN,        /* the arrow that stands for the places that do not fit. */
    FDAN_TYPED,         /* a path was typed and entered. */
    FDAN_HISTORY,
    FDAN_REFRESH,
};
HWND FdcCreateAddress(HWND parent, int id);
/* the text of the window is the path, as typed when it is edited. */
void FdcAddressSet(HWND address, LPCWSTR path, const FDC_PLACE *places, UINT count, HIMAGELIST images, int icon);
/* what the last notification was about: the place, how many places are hidden, and where a menu drops. */
UINT FdcAddressPlace(HWND address);
UINT FdcAddressHidden(HWND address);
void FdcAddressDrop(HWND address, POINT *screen);
void FdcAddressTyped(HWND address, LPWSTR text, UINT chars);
void FdcAddressEdit(HWND address);

/* the search box. it sends EN_CHANGE, and its window text is what was typed. */
HWND FdcCreateSearch(HWND parent, int id);
void FdcSearchCue(HWND search, LPCWSTR cue);

/* what a picture file holds, no larger than a square of the side. the caller deletes the bitmap. */
HBITMAP FdcReadPicture(LPCWSTR path, int side);

/* the pane that shows what the selected file holds. */
HWND FdcCreatePreview(HWND parent, int id);
/* picture says the file is of a kind that holds one, which the shell is then asked for. any other is read as text. */
void FdcPreviewShow(HWND preview, LPCWSTR path, BOOL picture);

#endif
