/* the menu objects. the bar of a window is drawn in menubar.c, the popups are shown and tracked in menuloop.c. */
#include "menu.h"

static LIST_ENTRY g_menus = {&g_menus, &g_menus};

#define ITEM_STATE_MASK (MFS_GRAYED | MFS_CHECKED | MFS_HILITE | MFS_DEFAULT)
#define ITEM_TYPE_MASK (MFT_BITMAP | MFT_MENUBARBREAK | MFT_MENUBREAK | MFT_OWNERDRAW | MFT_RADIOCHECK | \
                        MFT_SEPARATOR | MFT_RIGHTORDER | MFT_RIGHTJUSTIFY)

MENU *MenuLookup(HMENU h)
{
    return (MENU *)UserLookup(h, USER_TYPE_MENU);
}

static MENU *menu_lookup(HMENU h)
{
    return MenuLookup(h);
}

/* a bar of any window shown with the menu is stale after an edit, and so is what the desktop heap shows of it. */
static void touch(MENU *m)
{
    if (m) {
        m->Serial++;
        DeskTouchObject(&m->Header);
    }
}

BOOLEAN MenuCommandEnabled(WND *w, UINT command)
{
    if (command == SC_SIZE && (!(w->Style & WS_THICKFRAME) || (w->Style & (WS_MAXIMIZE | WS_MINIMIZE))))
        return FALSE;
    MENU *menu = menu_lookup(w->SystemMenu);
    if (!menu)
        return TRUE;
    for (ULONG i = 0; i < menu->Count; i++)
        if (menu->Items[i].Id == command)
            return !(menu->Items[i].State & (MFS_DISABLED | MFS_GRAYED));
    return FALSE;
}

static MENU *menu_create(BOOLEAN popup)
{
    MENU *m = W32Alloc(sizeof(MENU));
    if (!m)
        return nullptr;
    if (!UserCreateHandle(&m->Header, USER_TYPE_MENU)) {
        W32Free(m);
        return nullptr;
    }
    *MenuEdit(m, Popup) = popup;
    m->OwnerPid = PsGetCurrentProcessId();
    InsertTailList(&g_menus, &m->Links);
    return m;
}

static void free_item(MENU_ITEM *it)
{
    W32Free(it->Text);
    it->Text = nullptr;
    it->TextLength = 0;
}

static void menu_destroy(MENU *m);

/* the handle of the menu goes: it is no menu any more for the programs, though a window may still hold it. */
static void menu_unlist(MENU *m)
{
    m->Header.Destroyed = TRUE;
    DeskTouchAll();
    RemoveEntryList(&m->Links);
}

static void menu_free_items(MENU *m)
{
    for (ULONG i = 0; i < m->Count; i++) {
        MENU_ITEM *it = &m->Items[i];
        if (it->SubMenu)
            menu_destroy(menu_lookup(it->SubMenu));
        free_item(it);
    }
    W32Free(m->Items);
    *MenuEdit(m, Items) = nullptr;
    *MenuEdit(m, Count) = 0;
    if (m->SystemOf && m->SystemOf->SystemMenu == (HMENU)m->Header.Handle)
        m->SystemOf->SystemMenu = nullptr;
    UserDereference(&m->Header);
}

static void menu_destroy(MENU *m)
{
    if (!m || m->Header.Destroyed)
        return;
    menu_unlist(m);
    menu_free_items(m);
}

/* the system menu decides whether the caption close button is enabled. */
static void sync_close_button(MENU *m)
{
    WND *w = m->SystemOf;
    if (!w || w->Header.Destroyed)
        return;
    BOOLEAN enabled = FALSE;
    for (ULONG i = 0; i < m->Count; i++)
        if (m->Items[i].Id == SC_CLOSE && !(m->Items[i].Type & MFT_SEPARATOR))
            enabled = !(m->Items[i].State & MFS_GRAYED);
    ULONG old = w->Flags;
    if (enabled)
        *WndEdit(w, Flags) &= ~WNDF_NOCLOSE;
    else
        *WndEdit(w, Flags) |= WNDF_NOCLOSE;
    if (old != w->Flags && FrameHasCaption(w->Style, w->ExStyle)) {
        *WndEdit(w, Flags) |= WNDF_FRAME_DIRTY;
        WndInvalidateRegion(w, nullptr, RDW_FRAME | RDW_INVALIDATE);
    }
}

/* command lookup also searches submenus. */
static MENU_ITEM *find_item(MENU *m, UINT item, BOOLEAN by_position, MENU **owner, ULONG *index, int depth)
{
    if (!m || depth > 16)
        return nullptr;
    if (by_position) {
        if (item >= m->Count)
            return nullptr;
        if (owner)
            *owner = m;
        if (index)
            *index = item;
        return &m->Items[item];
    }
    for (ULONG i = 0; i < m->Count; i++) {
        MENU_ITEM *it = &m->Items[i];
        if (it->SubMenu) {
            MENU_ITEM *found = find_item(menu_lookup(it->SubMenu), item, FALSE, owner, index, depth + 1);
            if (found)
                return found;
            /* a popup item matches its own id only when the command is not in the submenu. */
        }
        if (it->Id == item && !(it->Type & MFT_SEPARATOR && !it->Id)) {
            if (owner)
                *owner = m;
            if (index)
                *index = i;
            return it;
        }
    }
    return nullptr;
}

static BOOLEAN insert_slot(MENU *m, ULONG pos)
{
    touch(m);
    if (m->Count == m->Capacity) {
        ULONG cap = m->Capacity ? m->Capacity * 2 : 8;
        MENU_ITEM *items = W32Alloc(cap * sizeof(MENU_ITEM));
        if (!items)
            return FALSE;
        if (m->Count)
            memcpy(items, m->Items, m->Count * sizeof(MENU_ITEM));
        W32Free(m->Items);
        *MenuEdit(m, Items) = items;
        m->Capacity = cap;
    }
    if (pos > m->Count)
        pos = m->Count;
    memmove(&m->Items[pos + 1], &m->Items[pos], (m->Count - pos) * sizeof(MENU_ITEM));
    memset(&m->Items[pos], 0, sizeof(MENU_ITEM));
    (*MenuEdit(m, Count))++;
    return TRUE;
}

static void remove_slot(MENU *m, ULONG pos, BOOLEAN destroy_submenu)
{
    touch(m);
    MENU_ITEM *it = &m->Items[pos];
    if (destroy_submenu && it->SubMenu)
        menu_destroy(menu_lookup(it->SubMenu));
    free_item(it);
    memmove(&m->Items[pos], &m->Items[pos + 1], (m->Count - pos - 1) * sizeof(MENU_ITEM));
    (*MenuEdit(m, Count))--;
}

static void set_text(MENU_ITEM *it, PWSTR text, SIZE_T chars)
{
    free_item(it);
    it->Text = text;
    it->TextLength = (ULONG)chars;
}

/* applies the fields of a MENUITEMINFOW selected by fMask. text is owned by the item afterwards. */
static BOOLEAN apply_info(MENU *m, MENU_ITEM *it, const MENUITEMINFOW *mii, PWSTR text, SIZE_T chars)
{
    touch(m);
    if (mii->fMask & MIIM_TYPE) {
        it->Type = (it->Type & ~ITEM_TYPE_MASK) | (mii->fType & ITEM_TYPE_MASK);
        if (mii->fType & MFT_BITMAP) {
            it->Bitmap = (HBITMAP)(ULONG_PTR)(DWORD)(ULONG_PTR)mii->dwTypeData;
            set_text(it, nullptr, 0);
            W32Free(text);
            text = nullptr;
        } else if (mii->fType & MFT_SEPARATOR) {
            set_text(it, nullptr, 0);
        } else {
            set_text(it, text, chars);
            text = nullptr;
        }
    }
    if (mii->fMask & MIIM_FTYPE)
        it->Type = mii->fType & ITEM_TYPE_MASK & ~MFT_BITMAP;
    if (mii->fMask & MIIM_STRING) {
        set_text(it, text, chars);
        text = nullptr;
    }
    if (mii->fMask & MIIM_BITMAP) {
        it->Bitmap = mii->hbmpItem;
        it->SystemBitmap = (ULONG_PTR)mii->hbmpItem - 1 <= 10;
    }
    if (mii->fMask & MIIM_STATE) {
        it->State = mii->fState & ITEM_STATE_MASK;
        it->StateExplicit = TRUE;
        /* one default item per menu. */
        if (it->State & MFS_DEFAULT)
            for (ULONG i = 0; i < m->Count; i++)
                if (&m->Items[i] != it)
                    m->Items[i].State &= ~MFS_DEFAULT;
    }
    if (mii->fMask & MIIM_ID)
        it->Id = mii->wID;
    if (mii->fMask & MIIM_SUBMENU) {
        MENU *sub = mii->hSubMenu ? menu_lookup(mii->hSubMenu) : nullptr;
        if (mii->hSubMenu && (!sub || sub == m)) {
            W32Free(text);
            return FALSE;
        }
        it->SubMenu = mii->hSubMenu;
        if (sub)
            *MenuEdit(sub, Popup) = TRUE;
    }
    if (mii->fMask & MIIM_CHECKMARKS) {
        it->Checked = mii->hbmpChecked;
        it->Unchecked = mii->hbmpUnchecked;
    }
    if (mii->fMask & MIIM_DATA)
        it->Data = mii->dwItemData;
    W32Free(text);
    return TRUE;
}

/* cleanup. */

void MenuFreeProcess(W32PROCESS *p)
{
    PLIST_ENTRY e = g_menus.Flink;
    while (e != &g_menus) {
        MENU *m = CONTAINING_RECORD(e, MENU, Links);
        e = e->Flink;
        if (m->OwnerPid == p->Pid && !m->SystemOf) {
            /* submenus may be next in the list; restart after a recursive destroy. */
            menu_destroy(m);
            e = g_menus.Flink;
        }
    }
}

static MENU *system_menu(WND *w, BOOLEAN create);

/* the holder lets go of the system menu before it goes, which its owner destroys. */
static void drop_holder(WND *w)
{
    MENU *holder = w->SystemMenuHolder ? menu_lookup(w->SystemMenuHolder) : nullptr;
    w->SystemMenuHolder = nullptr;
    if (holder) {
        if (holder->Count)
            holder->Items[0].SubMenu = nullptr;
        menu_destroy(holder);
    }
}

/* an mdi child has its system menu from the start, for the frame to show when it is maximized. */
void MenuWindowCreated(WND *w)
{
    if ((w->ExStyle & WS_EX_MDICHILD) && (w->Style & WS_SYSMENU))
        system_menu(w, TRUE);
}

void MenuWindowDestroyed(WND *w)
{
    drop_holder(w);
    if (w->SystemMenu) {
        MENU *m = menu_lookup(w->SystemMenu);
        w->SystemMenu = nullptr;
        if (m) {
            m->SystemOf = nullptr;
            menu_destroy(m);
        }
    }
    if (!(w->Style & WS_CHILD) && w->Id) {
        /*
         * measured on windows 11: the window destroys its menu, whose handle goes at once. another window that has
         * it holds it, and its popups with it, until that window goes too.
         */
        MENU *m = menu_lookup((HMENU)w->Id);
        *WndEdit(w, Id) = 0;
        if (m && m->Users > 0 && --m->Users == 0) {
            menu_destroy(m);
        } else if (m) {
            menu_unlist(m);
            for (WND *o = WndDesktop() ? WndDesktop()->FirstChild : nullptr; o; o = o->Next)
                if (o != w && o->Id == (UINT_PTR)m->Header.Handle && !(o->Style & WS_CHILD)) {
                    *WndEdit(o, Id) = 0;
                    o->HeldMenu = m;
                }
        }
    }
    if (w->HeldMenu) {
        MENU *m = w->HeldMenu;
        w->HeldMenu = nullptr;
        if (m->Users > 0 && --m->Users == 0)
            menu_free_items(m);
    }
    MenuBarFree(w);
}

void MenuWindowSetMenu(WND *w, HMENU menu)
{
    MENU *old = w->Id ? menu_lookup((HMENU)w->Id) : nullptr;
    MENU *m = menu ? menu_lookup(menu) : nullptr;
    if (old == m && w->Id == (UINT_PTR)menu)
        return;
    if (old && old->Users > 0)
        old->Users--;
    if (m)
        m->Users++;
    *WndEdit(w, Id) = (UINT_PTR)menu;
    w->MenuHot = w->MenuPushed = 0;
}

/* the system menu. */

typedef struct SYSMENU_ENTRY {
    UINT Id;
    PCWSTR Text;
} SYSMENU_ENTRY;

/* default system menu strings; tabs separate accelerator text. */
static const SYSMENU_ENTRY g_sysmenu[] = {
    {SC_RESTORE, L"&Restore"}, {SC_MOVE, L"&Move"},          {SC_SIZE, L"&Size"}, {SC_MINIMIZE, L"Mi&nimize"},
    {SC_MAXIMIZE, L"Ma&ximize"}, {0, nullptr},                  {SC_CLOSE, L"&Close\tAlt+F4"},
};

/* the system menu of an mdi child, CHILDSYSMENU of user32, whose close and next keys are those of the frame. */
static const SYSMENU_ENTRY g_child_sysmenu[] = {
    {SC_RESTORE, L"&Restore"}, {SC_MOVE, L"&Move"},   {SC_SIZE, L"&Size"},
    {SC_MINIMIZE, L"Mi&nimize"}, {SC_MAXIMIZE, L"Ma&ximize"}, {0, nullptr},
    {SC_CLOSE, L"&Close\tCtrl+F4"}, {0, nullptr}, {SC_NEXTWINDOW, L"Nex&t\tCtrl+F6"},
};

static void append_item(MENU *m, UINT id, PCWSTR text, UINT type, UINT state)
{
    if (!insert_slot(m, m->Count))
        return;
    MENU_ITEM *it = &m->Items[m->Count - 1];
    it->Id = id;
    it->Type = type;
    it->State = state;
    if (text) {
        it->TextLength = (ULONG)wcslen(text);
        it->Text = W32StrDup(text, it->TextLength);
    }
}

void MenuRefreshWindowState(WND *w)
{
    MENU *m = menu_lookup(w->SystemMenu);
    if (!m)
        return;
    for (ULONG i = 0; i < m->Count; i++) {
        MENU_ITEM *it = &m->Items[i];
        if (it->StateExplicit)
            continue;
        BOOLEAN grey = FALSE;
        switch (it->Id) {
        case SC_MINIMIZE:
            grey = !(w->Style & WS_MINIMIZEBOX) || (w->Style & WS_MINIMIZE) || !WndCanMinimize(w);
            break;
        case SC_MAXIMIZE:
            grey = !(w->Style & WS_MAXIMIZEBOX) || (w->Style & WS_MAXIMIZE);
            break;
        case SC_RESTORE:
            grey = !(w->Style & (WS_MAXIMIZE | WS_MINIMIZE));
            break;
        case SC_SIZE:
            grey = !(w->Style & WS_THICKFRAME) || (w->Style & (WS_MAXIMIZE | WS_MINIMIZE));
            break;
        case SC_MOVE:
            grey = (w->Style & WS_MAXIMIZE) != 0;
            break;
        case SC_CLOSE:
            grey = (w->Flags & WNDF_NOCLOSE) != 0;
            break;
        }
        UINT state = (it->State & ~MFS_GRAYED) | (grey ? MFS_GRAYED : 0);
        if (state != it->State) {
            it->State = state;
            touch(m);
        }
    }
}

static MENU *system_menu(WND *w, BOOLEAN create)
{
    MENU *m = w->SystemMenu ? menu_lookup(w->SystemMenu) : nullptr;
    if (m || !create)
        return m;
    m = menu_create(TRUE);
    if (!m)
        return nullptr;
    BOOLEAN mdi = (w->ExStyle & WS_EX_MDICHILD) != 0;
    const SYSMENU_ENTRY *entries = mdi ? g_child_sysmenu : g_sysmenu;
    ULONG count = mdi ? RTL_NUMBER_OF(g_child_sysmenu) : RTL_NUMBER_OF(g_sysmenu);
    /*
     * measured on windows 11: the menu of an mdi child comes as user32's resource has it, its separators and
     * Minimize grayed and no default, until the child's menu is shown.
     */
    for (ULONG i = 0; i < count; i++) {
        UINT state = entries[i].Id == SC_CLOSE ? MFS_DEFAULT : 0;
        if (mdi)
            state = !entries[i].Text ? MFS_GRAYED : entries[i].Id == SC_MINIMIZE ? MF_GRAYED : 0;
        append_item(m, entries[i].Id, entries[i].Text, entries[i].Text ? MFT_STRING : MFT_SEPARATOR, state);
    }
    m->SystemOf = w;
    m->OwnerPid = w->Thread ? w->Thread->Process->Pid : m->OwnerPid;
    w->SystemMenu = (HMENU)m->Header.Handle;
    /* MDIAddSysMenu of user32 takes the first item of the holder as the system menu to put in the frame's bar. */
    MENU *holder = w->SystemMenuHolder ? menu_lookup(w->SystemMenuHolder) : nullptr;
    if (!holder && (holder = menu_create(FALSE))) {
        append_item(holder, 0, nullptr, MFT_STRING, 0);
        holder->OwnerPid = m->OwnerPid;
        w->SystemMenuHolder = (HMENU)holder->Header.Handle;
    }
    if (holder && holder->Count) {
        holder->Items[0].SubMenu = w->SystemMenu;
        touch(holder);
    }
    DeskTouchObject(&w->Header);
    if (!mdi)
        MenuRefreshWindowState(w);
    return m;
}

/* services. */

HMENU NTAPI NtUserCreateMenu(void)
{
    UserEnter();
    MENU *m = menu_create(FALSE);
    HMENU h = m ? (HMENU)m->Header.Handle : nullptr;
    UserLeave();
    if (!h)
        W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return h;
}

HMENU NTAPI NtUserCreatePopupMenu(void)
{
    UserEnter();
    MENU *m = menu_create(TRUE);
    HMENU h = m ? (HMENU)m->Header.Handle : nullptr;
    UserLeave();
    if (!h)
        W32SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return h;
}

BOOL NTAPI NtUserDestroyMenu(HMENU menu)
{
    UserEnter();
    MENU *m = menu_lookup(menu);
    if (m && m->SystemOf)
        m->SystemOf->SystemMenu = nullptr;
    if (m) {
        m->SystemOf = nullptr;
        menu_destroy(m);
    }
    UserLeave();
    if (!m)
        W32SetLastError(ERROR_INVALID_MENU_HANDLE);
    return m != nullptr;
}

BOOL NTAPI NtUserThunkedMenuItemInfo(HMENU menu, UINT item, BOOL by_position, BOOL insert, LPMENUITEMINFOW user_info,
                                     PUNICODE_STRING user_text)
{
    MENUITEMINFOW mii;
    memset(&mii, 0, sizeof(mii));
    /* user32 hands over the whole structure with cbSize left at 0 when it built it, InsertMenuW does. */
    if (!user_info || !NT_SUCCESS(MimeCopyFromUser(&mii, user_info, sizeof(mii)))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    /* ModifyMenuW passes its MF_BYPOSITION bit, 0x400, which a BOOLEAN would lose. */
    by_position = by_position != 0;
    PWSTR text = nullptr;
    SIZE_T chars = 0;
    if (user_text && !NT_SUCCESS(W32CaptureString(user_text, &text, &chars))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    UserEnter();
    MENU *m = menu_lookup(menu);
    BOOL ok = FALSE;
    ULONG error = 0;
    if (!m) {
        error = ERROR_INVALID_MENU_HANDLE;
        W32Free(text);
    } else if (insert) {
        ULONG pos = m->Count;
        MENU *owner = m;
        if (by_position) {
            pos = item > m->Count ? m->Count : item;
        } else if (item != (UINT)-1) {
            ULONG index;
            if (find_item(m, item, FALSE, &owner, &index, 0))
                pos = index;
            else
                owner = m;
        }
        /*
         * xxxInsertMenuItem: in a bar, an item that is not itself an mdi button goes before the buttons a maximized
         * mdi child left at its end, and after the icon of its system menu at the start.
         */
        BOOLEAN mdi_item = (mii.fMask & MIIM_BITMAP) && (ULONG_PTR)mii.hbmpItem - 1 <= 6;
        if (!owner->Popup && owner->Count && !mdi_item) {
            if (pos) {
                while (pos > 1 && (ULONG_PTR)owner->Items[pos - 1].Bitmap - 1 < 6)
                    pos--;
            } else if ((ULONG_PTR)owner->Items[0].Bitmap == 1) {
                pos = 1;
            }
        }
        if (insert_slot(owner, pos)) {
            ok = apply_info(owner, &owner->Items[pos], &mii, text, chars);
            if (!ok) {
                remove_slot(owner, pos, FALSE);
                error = ERROR_INVALID_PARAMETER;
            }
        } else {
            error = ERROR_NOT_ENOUGH_MEMORY;
            W32Free(text);
        }
        if (ok && owner->SystemOf)
            sync_close_button(owner);
    } else {
        MENU *owner = nullptr;
        MENU_ITEM *it = find_item(m, item, by_position, &owner, nullptr, 0);
        if (it) {
            ok = apply_info(owner, it, &mii, text, chars);
            if (!ok)
                error = ERROR_INVALID_PARAMETER;
            else if (owner->SystemOf)
                sync_close_button(owner);
        } else {
            error = ERROR_MENU_ITEM_NOT_FOUND;
            W32Free(text);
        }
    }
    UserLeave();
    if (error)
        W32SetLastError(error);
    return ok;
}

BOOL NTAPI NtUserMimeGetMenuItemInfo(HMENU menu, UINT item, BOOL by_position, LPMENUITEMINFOW user_info)
{
    MENUITEMINFOW mii;
    if (!user_info || !NT_SUCCESS(MimeCopyFromUser(&mii, user_info, offsetof(MENUITEMINFOW, hbmpItem)))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    BOOLEAN full = mii.cbSize >= sizeof(MENUITEMINFOW);
    if (full)
        MimeCopyFromUser(&mii, user_info, sizeof(mii));
    UserEnter();
    MENU *m = menu_lookup(menu);
    MENU_ITEM *it = m ? find_item(m, item, by_position, nullptr, nullptr, 0) : nullptr;
    PWSTR text = nullptr;
    ULONG length = 0;
    BOOLEAN want_text = FALSE;
    if (it) {
        if (mii.fMask & (MIIM_TYPE | MIIM_FTYPE))
            mii.fType = it->Type | (it->Bitmap && (mii.fMask & MIIM_TYPE) && !it->Text ? MFT_BITMAP : 0);
        if (mii.fMask & MIIM_STATE)
            mii.fState = it->State;
        if (mii.fMask & MIIM_ID)
            mii.wID = it->Id;
        if (mii.fMask & MIIM_SUBMENU)
            mii.hSubMenu = it->SubMenu;
        if (mii.fMask & MIIM_CHECKMARKS) {
            mii.hbmpChecked = it->Checked;
            mii.hbmpUnchecked = it->Unchecked;
        }
        if (mii.fMask & MIIM_DATA)
            mii.dwItemData = it->Data;
        if (mii.fMask & MIIM_BITMAP)
            mii.hbmpItem = it->Bitmap;
        if ((mii.fMask & MIIM_TYPE) && (mii.fType & MFT_BITMAP)) {
            mii.dwTypeData = (LPWSTR)it->Bitmap;
        } else if ((mii.fMask & MIIM_STRING) ||
                   ((mii.fMask & MIIM_TYPE) && !(it->Type & (MFT_SEPARATOR | MFT_OWNERDRAW)))) {
            want_text = TRUE;
            length = it->TextLength;
            if (length && mii.dwTypeData && mii.cch)
                text = W32StrDup(it->Text, length);
        }
    }
    UserLeave();
    if (!it) {
        W32SetLastError(m ? ERROR_MENU_ITEM_NOT_FOUND : ERROR_INVALID_MENU_HANDLE);
        return FALSE;
    }
    BOOL ok = TRUE;
    if (want_text) {
        if (!mii.dwTypeData || !mii.cch) {
            mii.cch = length;
        } else {
            ULONG n = length < mii.cch - 1 ? length : mii.cch - 1;
            WCHAR zero = 0;
            if ((n && !NT_SUCCESS(MimeCopyToUser(mii.dwTypeData, text, n * sizeof(WCHAR)))) ||
                !NT_SUCCESS(MimeCopyToUser(mii.dwTypeData + n, &zero, sizeof(zero))))
                ok = FALSE;
            mii.cch = n;
        }
    }
    W32Free(text);
    if (ok)
        ok = NT_SUCCESS(MimeCopyToUser(user_info, &mii, full ? sizeof(mii) : offsetof(MENUITEMINFOW, hbmpItem)));
    if (!ok)
        W32SetLastError(ERROR_NOACCESS);
    return ok;
}

ULONG_PTR NTAPI NtUserMimeCallMenu(HMENU menu, ULONG_PTR param, ULONG routine)
{
    UserEnter();
    MENU *m = menu_lookup(menu);
    ULONG_PTR r = 0;
    ULONG error = m ? 0 : ERROR_INVALID_MENU_HANDLE;
    if (m) {
        switch (routine) {
        case MIME_MENU_ISMENU:
            r = 1;
            break;
        case MIME_MENU_ITEMCOUNT:
            r = m->Count;
            break;
        case MIME_MENU_SYSTEMWINDOW:
            r = (ULONG_PTR)WndHandle(m->SystemOf);
            break;
        case MIME_MENU_SERIAL:
            r = m->Serial;
            break;
        case MIME_MENU_ISPOPUP:
            r = m->Popup;
            break;
        case MIME_MENU_DEFAULTITEM: {
            BOOLEAN by_position = (param & 0x10000) != 0;
            UINT flags = (UINT)(param & 0xFFFF);
            r = (ULONG_PTR)(UINT)-1;
            for (ULONG i = 0; i < m->Count; i++) {
                MENU_ITEM *it = &m->Items[i];
                if (!(it->State & MFS_DEFAULT))
                    continue;
                if ((it->State & MFS_GRAYED) && !(flags & 1 /* GMDI_USEDISABLED */))
                    break;
                MENU *sub = it->SubMenu ? menu_lookup(it->SubMenu) : nullptr;
                if (sub && (flags & 2 /* GMDI_GOINTOPOPUPS */)) {
                    /* the user lock is recursive. */
                    ULONG_PTR inner = NtUserMimeCallMenu(it->SubMenu, param, routine);
                    if (inner != (ULONG_PTR)(UINT)-1) {
                        r = inner;
                        break;
                    }
                }
                r = by_position ? i : it->Id;
                break;
            }
            break;
        }
        case MIME_MENU_GETINFO: {
            MENUINFO mi;
            if (!NT_SUCCESS(MimeCopyFromUser(&mi, (PVOID)param, sizeof(mi))) || mi.cbSize != sizeof(mi)) {
                error = ERROR_INVALID_PARAMETER;
                break;
            }
            if (mi.fMask & MIM_STYLE)
                mi.dwStyle = m->Style;
            if (mi.fMask & MIM_MAXHEIGHT)
                mi.cyMax = m->MaxHeight;
            if (mi.fMask & MIM_BACKGROUND)
                mi.hbrBack = m->Background;
            if (mi.fMask & MIM_HELPID)
                mi.dwContextHelpID = m->HelpId;
            if (mi.fMask & MIM_MENUDATA)
                mi.dwMenuData = m->MenuData;
            r = NT_SUCCESS(MimeCopyToUser((PVOID)param, &mi, sizeof(mi)));
            if (!r)
                error = ERROR_NOACCESS;
            break;
        }
        }
    }
    UserLeave();
    if (error)
        W32SetLastError(error);
    return r;
}

static void apply_menu_info(MENU *m, const MENUINFO *mi, int depth)
{
    touch(m);
    if (mi->fMask & MIM_STYLE)
        *MenuEdit(m, Style) = mi->dwStyle;
    if (mi->fMask & MIM_MAXHEIGHT)
        *MenuEdit(m, MaxHeight) = mi->cyMax;
    if (mi->fMask & MIM_BACKGROUND)
        *MenuEdit(m, Background) = mi->hbrBack;
    if (mi->fMask & MIM_HELPID)
        *MenuEdit(m, HelpId) = mi->dwContextHelpID;
    if (mi->fMask & MIM_MENUDATA)
        *MenuEdit(m, MenuData) = mi->dwMenuData;
    if ((mi->fMask & MIM_APPLYTOSUBMENUS) && depth < 16)
        for (ULONG i = 0; i < m->Count; i++) {
            MENU *sub = m->Items[i].SubMenu ? menu_lookup(m->Items[i].SubMenu) : nullptr;
            if (sub)
                apply_menu_info(sub, mi, depth + 1);
        }
}

BOOL NTAPI NtUserThunkedMenuInfo(HMENU menu, LPCMENUINFO user_info)
{
    MENUINFO mi;
    if (!user_info || !NT_SUCCESS(MimeCopyFromUser(&mi, user_info, sizeof(mi))) || mi.cbSize != sizeof(mi)) {
        W32SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    UserEnter();
    MENU *m = menu_lookup(menu);
    if (m)
        apply_menu_info(m, &mi, 0);
    UserLeave();
    if (!m)
        W32SetLastError(ERROR_INVALID_MENU_HANDLE);
    return m != nullptr;
}

static BOOL remove_item(HMENU menu, UINT position, UINT flags, BOOLEAN destroy)
{
    UserEnter();
    MENU *m = menu_lookup(menu);
    MENU *owner = nullptr;
    ULONG index = 0;
    BOOL ok = FALSE;
    if (m && find_item(m, position, (flags & MF_BYPOSITION) != 0, &owner, &index, 0)) {
        remove_slot(owner, index, destroy);
        if (owner->SystemOf)
            sync_close_button(owner);
        ok = TRUE;
    }
    UserLeave();
    if (!ok)
        W32SetLastError(m ? ERROR_MENU_ITEM_NOT_FOUND : ERROR_INVALID_MENU_HANDLE);
    return ok;
}

BOOL NTAPI NtUserDeleteMenu(HMENU menu, UINT position, UINT flags)
{
    return remove_item(menu, position, flags, TRUE);
}

BOOL NTAPI NtUserRemoveMenu(HMENU menu, UINT position, UINT flags)
{
    return remove_item(menu, position, flags, FALSE);
}

UINT NTAPI NtUserEnableMenuItem(HMENU menu, UINT id, UINT flags)
{
    UserEnter();
    MENU *m = menu_lookup(menu);
    MENU *owner = nullptr;
    MENU_ITEM *it = m ? find_item(m, id, (flags & MF_BYPOSITION) != 0, &owner, nullptr, 0) : nullptr;
    UINT old = (UINT)-1;
    if (it) {
        old = it->State & (MF_GRAYED | MF_DISABLED);
        touch(owner);
        it->State = (it->State & ~(MF_GRAYED | MF_DISABLED)) | (flags & (MF_GRAYED | MF_DISABLED));
        it->StateExplicit = TRUE;
        if (owner->SystemOf)
            sync_close_button(owner);
    }
    UserLeave();
    return old;
}

DWORD NTAPI NtUserCheckMenuItem(HMENU menu, UINT id, UINT flags)
{
    UserEnter();
    MENU *m = menu_lookup(menu);
    MENU *owner = nullptr;
    MENU_ITEM *it = m ? find_item(m, id, (flags & MF_BYPOSITION) != 0, &owner, nullptr, 0) : nullptr;
    DWORD old = (DWORD)-1;
    if (it) {
        old = it->State & MF_CHECKED;
        touch(owner);
        it->State = (it->State & ~MF_CHECKED) | (flags & MF_CHECKED);
    }
    UserLeave();
    return old;
}

BOOL NTAPI NtUserSetMenuDefaultItem(HMENU menu, UINT item, UINT by_position)
{
    UserEnter();
    MENU *m = menu_lookup(menu);
    BOOL ok = FALSE;
    if (m) {
        touch(m);
        if (item == (UINT)-1) {
            for (ULONG i = 0; i < m->Count; i++)
                m->Items[i].State &= ~MFS_DEFAULT;
            ok = TRUE;
        } else {
            /* only this menu, excluding submenus. */
            for (ULONG i = 0; i < m->Count; i++) {
                BOOLEAN match = by_position ? i == item : m->Items[i].Id == item;
                if (match && !ok) {
                    m->Items[i].State |= MFS_DEFAULT;
                    ok = TRUE;
                } else {
                    m->Items[i].State &= ~MFS_DEFAULT;
                }
            }
        }
    }
    UserLeave();
    if (!ok)
        W32SetLastError(m ? ERROR_MENU_ITEM_NOT_FOUND : ERROR_INVALID_MENU_HANDLE);
    return ok;
}

BOOL NTAPI NtUserSetMenu(HWND hwnd, HMENU menu, BOOL repaint)
{
    UserEnter();
    WND *w = WndLookup(hwnd);
    MENU *m = menu ? menu_lookup(menu) : nullptr;
    ULONG error = 0;
    if (!w)
        error = ERROR_INVALID_WINDOW_HANDLE;
    else if (w->Style & WS_CHILD)
        error = ERROR_CHILD_WINDOW_MENU;
    else if (menu && !m)
        error = ERROR_INVALID_MENU_HANDLE;
    else if (m && m->Popup && m->Users == 0 && !m->SystemOf)
        error = ERROR_INVALID_PARAMETER;
    if (!error) {
        MenuWindowSetMenu(w, menu);
        /* the frame is calculated again, which gives the bar its room and the client area its new size. */
        if (repaint && !(w->Style & WS_MINIMIZE))
            WndSetPos(w, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    UserLeave();
    if (error)
        W32SetLastError(error);
    return !error;
}

HMENU NTAPI NtUserGetSystemMenu(HWND hwnd, BOOL revert)
{
    UserEnter();
    WND *w = WndLookup(hwnd);
    HMENU h = nullptr;
    if (w) {
        if (revert) {
            MENU *m = system_menu(w, FALSE);
            drop_holder(w);
            if (m) {
                w->SystemMenu = nullptr;
                m->SystemOf = nullptr;
                menu_destroy(m);
            }
            if (w->Flags & WNDF_NOCLOSE) {
                *WndEdit(w, Flags) &= ~WNDF_NOCLOSE;
                if (FrameHasCaption(w->Style, w->ExStyle))
                    WndInvalidateRegion(w, nullptr, RDW_FRAME | RDW_INVALIDATE);
            }
        } else if (w->Style & WS_SYSMENU || !(w->Style & WS_CHILD)) {
            MENU *m = system_menu(w, TRUE);
            h = m ? (HMENU)m->Header.Handle : nullptr;
        }
    }
    UserLeave();
    if (!w)
        W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return h;
}

BOOL NTAPI NtUserDrawMenuBar(HWND hwnd)
{
    UserEnter();
    WND *w = WndLookup(hwnd);
    if (w && !(w->Style & WS_CHILD))
        WndSetPos(w, nullptr, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    UserLeave();
    if (!w)
        W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
    return w != nullptr;
}

/* a menu loaded for a language written from the right, MFRTL of win32kfull. */
BOOL NTAPI NtUserSetMenuFlagRtoL(HMENU menu)
{
    UserEnter();
    MENU *m = menu_lookup(menu);
    if (m) {
        m->RightToLeft = TRUE;
        touch(m);
    }
    UserLeave();
    if (!m)
        W32SetLastError(ERROR_INVALID_MENU_HANDLE);
    return m != nullptr;
}

/* the highlight HiliteMenuItem gives an item, which stays until it is taken away. */
BOOLEAN MenuSetItemHilite(HMENU menu, UINT item, BOOLEAN by_position, BOOLEAN hilite)
{
    MENU *m = menu_lookup(menu);
    MENU *owner = nullptr;
    MENU_ITEM *it = m ? find_item(m, item, by_position, &owner, nullptr, 0) : nullptr;
    if (!it) {
        W32SetLastError(m ? ERROR_MENU_ITEM_NOT_FOUND : ERROR_INVALID_MENU_HANDLE);
        return FALSE;
    }
    UINT state = (it->State & ~MFS_HILITE) | (hilite ? MFS_HILITE : 0);
    if (state != it->State) {
        it->State = state;
        touch(owner);
    }
    return TRUE;
}

/* menus for the host. */

static void flatten_menu(MENU *menu, ULONG parent, MimeTrayItem *items, ULONG *ids, ULONG *count, ULONG max, ULONG depth)
{
    for (ULONG i = 0; menu && i < menu->Count && *count < max; i++) {
        const MENU_ITEM *it = &menu->Items[i];
        ULONG index = (*count)++;
        MimeTrayItem *out = &items[index];
        memset(out, 0, sizeof(*out));
        out->parent = parent;
        if (it->Type & MFT_SEPARATOR)
            out->flags |= MIME_TRAY_ITEM_SEPARATOR;
        if (it->State & (MFS_GRAYED | MFS_DISABLED))
            out->flags |= MIME_TRAY_ITEM_DISABLED;
        if (it->State & MFS_CHECKED)
            out->flags |= MIME_TRAY_ITEM_CHECKED;
        if (it->Type & MFT_RADIOCHECK)
            out->flags |= MIME_TRAY_ITEM_RADIO;
        if (it->State & MFS_DEFAULT)
            out->flags |= MIME_TRAY_ITEM_DEFAULT;
        for (ULONG c = 0; it->Text && c < it->TextLength && c < RTL_NUMBER_OF(out->label) - 1; c++)
            out->label[c] = it->Text[c];
        ids[index] = it->Id;
        if (it->SubMenu && depth < 8)
            flatten_menu(menu_lookup(it->SubMenu), index + 1, items, ids, count, max, depth + 1);
    }
}

/* lists items and submenus in host display order, retaining application command ids. */
ULONG MenuFlattenForHost(HMENU handle, MimeTrayItem *items, ULONG *ids, ULONG max)
{
    ULONG count = 0;
    flatten_menu(menu_lookup(handle), 0, items, ids, &count, max, 0);
    return count;
}

/* SetMenuContextHelpId: the help context of a menu, which WM_HELP gives for its items. */
BOOL NTAPI NtUserSetMenuContextHelpId(HMENU menu, DWORD id)
{
    UserEnter();
    MENU *m = menu_lookup(menu);
    if (m)
        *MenuEdit(m, HelpId) = id;
    else
        W32SetLastError(ERROR_INVALID_MENU_HANDLE);
    UserLeave();
    return m != nullptr;
}

BOOL NTAPI NtUserSetSystemMenu(HWND hwnd, HMENU menu)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  MENU *m = menu ? menu_lookup(menu) : nullptr;
  ULONG error = 0;

  if (!w) {
    error = ERROR_INVALID_WINDOW_HANDLE;
  }
  else if (!m) {
    error = ERROR_INVALID_MENU_HANDLE;
  }
  else {
    MENU *old = system_menu(w, FALSE);
    if (old && old != m) {
      old->SystemOf = nullptr;
      menu_destroy(old);
    }

    w->SystemMenu = menu;
    m->SystemOf = w;
    sync_close_button(m);
  }

  UserLeave();
  if (error) {
    W32SetLastError(error);
  }
  return !error;
}

BOOL NTAPI NtUserCalculatePopupWindowPosition(const POINT *user_anchor,
                                              const SIZE *user_size, UINT flags,
                                              const RECT *user_exclude,
                                              RECT *user_out)
{
  POINT anchor;
  SIZE size;
  RECT exclude = {0, 0, 0, 0};
  BOOLEAN has_exclude = FALSE;

  if (!user_anchor || !user_size || !user_out ||
      !NT_SUCCESS(MimeCopyFromUser(&anchor, user_anchor, sizeof(anchor))) ||
      !NT_SUCCESS(MimeCopyFromUser(&size, user_size, sizeof(size)))) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  if (size.cx < 0 || size.cy < 0) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  if (user_exclude) {
    NTSTATUS st = MimeCopyFromUser(&exclude, user_exclude, sizeof(exclude));
    if (!NT_SUCCESS(st)) {
      W32SetLastError(ERROR_NOACCESS);
      return FALSE;
    }
    has_exclude = !RectEmpty(&exclude);
  }

  UserEnter();
  RECT bounds = {0, 0, 0, 0};
  if (!ScreenMonitorRect(0, &bounds)) {
    bounds = (RECT){0, 0, MetricsGet(SM_CXSCREEN, 96),
                    MetricsGet(SM_CYSCREEN, 96)};
  }
  UserLeave();

  LONG x = anchor.x;
  if ((flags & TPM_RIGHTALIGN) == TPM_RIGHTALIGN) {
    x -= size.cx;
  }
  else if ((flags & TPM_CENTERALIGN) == TPM_CENTERALIGN) {
    x -= size.cx / 2;
  }

  LONG y = anchor.y;
  if ((flags & TPM_BOTTOMALIGN) == TPM_BOTTOMALIGN) {
    y -= size.cy;
  }
  else if ((flags & TPM_VCENTERALIGN) == TPM_VCENTERALIGN) {
    y -= size.cy / 2;
  }

  RECT r = {x, y, x + size.cx, y + size.cy};

  if (has_exclude) {
    RECT overlap;
    if (RectIntersect(&overlap, &r, &exclude)) {
      if (flags & TPM_VERTICAL) {
        if (exclude.bottom + size.cy <= bounds.bottom) {
          r.top = exclude.bottom;
        }
        else if (exclude.top - size.cy >= bounds.top) {
          r.top = exclude.top - size.cy;
        }
        r.bottom = r.top + size.cy;
      }
      else {
        if (exclude.right + size.cx <= bounds.right) {
          r.left = exclude.right;
        }
        else if (exclude.left - size.cx >= bounds.left) {
          r.left = exclude.left - size.cx;
        }
        r.right = r.left + size.cx;
      }
    }
  }

  if (r.right > bounds.right) {
    r.left = bounds.right - size.cx;
    r.right = bounds.right;
  }
  if (r.left < bounds.left) {
    r.left = bounds.left;
    r.right = bounds.left + size.cx;
  }
  if (r.bottom > bounds.bottom) {
    r.top = bounds.bottom - size.cy;
    r.bottom = bounds.bottom;
  }
  if (r.top < bounds.top) {
    r.top = bounds.top;
    r.bottom = bounds.top + size.cy;
  }

  if (!NT_SUCCESS(MimeCopyToUser(user_out, &r, sizeof(r)))) {
    W32SetLastError(ERROR_NOACCESS);
    return FALSE;
  }

  return TRUE;
}

ULONG_PTR NTAPI NtUserDoMenuOperation(PVOID param)
{
  ULONG op[2];
  if (!param || !NT_SUCCESS(MimeCopyFromUser(op, param, sizeof(op)))) {
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return 0;
  }

  return op[0] != 0;
}

BOOL NTAPI NtUserSetSysMenu(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  BOOL ok = FALSE;

  if (w) {
    MENU *m = system_menu(w, TRUE);
    ok = m != nullptr;
  }
  else {
    W32SetLastError(ERROR_INVALID_WINDOW_HANDLE);
  }

  UserLeave();
  return ok;
}

ULONG NTAPI NtUserGetSysMenuOffset(HWND hwnd)
{
  UserEnter();
  WND *w = WndLookup(hwnd);
  ULONG off = 0;

  if (w) {
    MENU *m = system_menu(w, FALSE);
    if (m) {
      off = m->Header.DeskOffset;
    }
  }

  UserLeave();
  return off;
}

int NTAPI NtUserGetMenuIndex(HMENU menu, HMENU sub)
{
  UserEnter();
  MENU *m = menu_lookup(menu);
  int idx = -1;

  if (m) {
    for (ULONG i = 0; i < m->Count; i++) {
      if (m->Items[i].SubMenu == sub) {
        idx = (int)i;
        break;
      }
    }
  }

  UserLeave();
  return idx;
}
