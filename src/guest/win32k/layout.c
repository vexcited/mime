/*
 * the keyboard layouts a session has loaded: the one of the host, which is always there, and the ones programs load
 * from layout files. each thread has one of them active, and the layout of the foreground thread is the one whose
 * tables answer for the keyboard. LoadKeyboardLayout of user32 opens the file and names the place of its tables, and
 * the tables are read here out of the file, as win32kbase 26300 does.
 */
#define KBD_FILE_VIEW
#include "win32k.h"
#include <mime/kbd.h>

#define KL_UNLOADED 0x20000000

#define KLF_ACTIVATE 0x00000001
#define KLF_REORDER 0x00000008
#define KLF_SETFORPROCESS 0x00000100
#define KLF_LOAD_INVALID 0x1F00FC60

#define FILE_LIMIT (1u << 20)
#define CHARS_LIMIT 1024
#define DEAD_LIMIT 4096
#define NAMES_LIMIT 256
#define LIGATURES_LIMIT 256
#define FUNCTIONS_LIMIT 64

struct KEYBOARD_LAYOUT {
    LIST_ENTRY Links;
    HKL Handle;
    ULONG Flags;
    ULONG Id; /* the number its name spells, 0x00000411. */
    LAYOUT_TABLES *Tables; /* the tables in use, of the file of the layout or of one of the others. */
    LAYOUT_TABLES *Primary;
    /* the files KbdLayerMultiDescriptor names for the keyboards that may be plugged, and the keyboard seen last. */
    LAYOUT_TABLES *Extra[KBDTABLE_MULTI_MAX];
    ULONG ExtraCount;
    ULONG Type, Subtype;
    ULONG OverrideType;
};

/* what user32 gives with a layout: the files of KbdLayerMultiDescriptor, each open, and the type the registry sets. */
typedef struct LAYOUT_FILES {
    KBDTABLE_MULTI Multi;
    WCHAR Name[32];
    struct {
        HANDLE File;
        ULONG TableOffset;
        ULONG MakerOffset;
    } Files[KBDTABLE_MULTI_MAX];
    ULONG Flags;
    ULONG OverrideType;
    ULONG OverrideSubtype;
} LAYOUT_FILES;

/* the layout of the host: its handle and its keys follow the host, keyboard.c, and it has no tables. */
static KEYBOARD_LAYOUT g_host;
static LIST_ENTRY g_layouts;
static KEYBOARD_LAYOUT *g_foreground;

static void layouts_ready(void)
{
    if (g_layouts.Flink)
        return;
    InitializeListHead(&g_layouts);
    InsertTailList(&g_layouts, &g_host.Links);
    g_foreground = &g_host;
}

static HKL layout_handle(const KEYBOARD_LAYOUT *layout)
{
    return layout == &g_host ? KeyboardHostLayout() : layout->Handle;
}

static KEYBOARD_LAYOUT *thread_layout(const W32THREAD *t)
{
    return t && t->Layout ? t->Layout : &g_host;
}

static KEYBOARD_LAYOUT *layout_next(KEYBOARD_LAYOUT *layout, BOOLEAN forward)
{
    PLIST_ENTRY e = forward ? layout->Links.Flink : layout->Links.Blink;
    if (e == &g_layouts)
        e = forward ? e->Flink : e->Blink;
    return CONTAINING_RECORD(e, KEYBOARD_LAYOUT, Links);
}

/* ------------------------------------------------------------------ the tables of a file */

typedef struct IMAGE_VIEW {
    PUCHAR Image;
    ULONG Size;
    ULONG64 Base;
} IMAGE_VIEW;

static const void *image_at(const IMAGE_VIEW *view, ULONG64 address, ULONG size)
{
    if (address < view->Base || address - view->Base > view->Size || size > view->Size - (address - view->Base))
        return nullptr;
    return view->Image + (address - view->Base);
}

/* the file as the loader would lay it out, sections at their addresses, so that the pointers of the tables resolve. */
static BOOLEAN image_map(HANDLE file, IMAGE_VIEW *view)
{
    IO_STATUS_BLOCK iosb;
    FILE_STANDARD_INFORMATION info;
    if (!NT_SUCCESS(ZwQueryInformationFile(file, &iosb, &info, sizeof(info), FileStandardInformation)) ||
        info.EndOfFile.QuadPart < 0x200 || info.EndOfFile.QuadPart > FILE_LIMIT)
        return FALSE;
    ULONG length = (ULONG)info.EndOfFile.QuadPart;
    PUCHAR data = W32Alloc(length);
    if (!data)
        return FALSE;
    LARGE_INTEGER offset = {};
    BOOLEAN ok = FALSE;
    if (!NT_SUCCESS(ZwReadFile(file, nullptr, nullptr, nullptr, &iosb, data, length, &offset, nullptr)) ||
        iosb.Information != length)
        goto done;
    ULONG pe = *(ULONG *)(data + 0x3C);
    if (data[0] != 'M' || data[1] != 'Z' || pe > length - 0x108 || *(ULONG *)(data + pe) != 0x4550)
        goto done;
    USHORT sections = *(USHORT *)(data + pe + 6), optional_size = *(USHORT *)(data + pe + 20);
    USHORT magic = *(USHORT *)(data + pe + 24);
    if (magic != 0x10B && magic != 0x20B)
        goto done;
    view->Base = magic == 0x20B ? *(ULONG64 *)(data + pe + 24 + 24) : *(ULONG *)(data + pe + 24 + 28);
    view->Size = *(ULONG *)(data + pe + 24 + 56);
    ULONG headers = pe + 24 + optional_size;
    if (!view->Size || view->Size > FILE_LIMIT || sections > 32 || headers > length ||
        sections * 40u > length - headers)
        goto done;
    view->Image = W32Alloc(view->Size);
    if (!view->Image)
        goto done;
    ok = TRUE;
    for (ULONG i = 0; i < sections; i++) {
        const UCHAR *section = data + headers + 40 * i;
        ULONG address = *(ULONG *)(section + 12), raw_size = *(ULONG *)(section + 16), raw = *(ULONG *)(section + 20);
        if (address > view->Size || raw > length)
            continue;
        ULONG count = min(raw_size, min(view->Size - address, length - raw));
        memcpy(view->Image + address, data + raw, count);
    }
done:
    W32Free(data);
    return ok;
}

static void tables_free(LAYOUT_TABLES *tables)
{
    if (!tables)
        return;
    W32Free(tables->Chars);
    W32Free(tables->Dead);
    W32Free(tables->Ligatures);
    W32Free(tables->Names);
    W32Free(tables->Extended);
    W32Free(tables->DeadNames);
    W32Free(tables->Functions);
    W32Free(tables);
}

static ULONG read_names(const IMAGE_VIEW *view, ULONG64 address, LAYOUT_NAME **out)
{
    if (!address)
        return 0;
    LAYOUT_NAME *names = W32Alloc(NAMES_LIMIT * sizeof(LAYOUT_NAME));
    if (!names)
        return 0;
    ULONG count = 0;
    for (; count < NAMES_LIMIT; count++) {
        const VSC_LPWSTR *entry = image_at(view, address + count * sizeof(VSC_LPWSTR), sizeof(VSC_LPWSTR));
        if (!entry || !entry->vsc)
            break;
        names[count].Scan = entry->vsc;
        for (ULONG i = 0; i + 1 < RTL_NUMBER_OF(names[count].Text); i++) {
            const WCHAR *c = image_at(view, entry->pwsz + i * sizeof(WCHAR), sizeof(WCHAR));
            if (!c || !*c)
                break;
            names[count].Text[i] = *c;
        }
    }
    *out = names;
    return count;
}

/* the names of the dead keys: each text starts with the accent and goes on with its name. */
static ULONG read_dead_names(const IMAGE_VIEW *view, ULONG64 address, LAYOUT_NAME **out)
{
    if (!address)
        return 0;
    LAYOUT_NAME *names = W32Alloc(NAMES_LIMIT * sizeof(LAYOUT_NAME));
    if (!names)
        return 0;
    ULONG count = 0;
    for (; count < NAMES_LIMIT; count++) {
        const DEADKEY_LPWSTR *entry = image_at(view, address + count * sizeof(DEADKEY_LPWSTR), sizeof(DEADKEY_LPWSTR));
        const WCHAR *accent = entry && entry->pwsz ? image_at(view, entry->pwsz, sizeof(WCHAR)) : nullptr;
        if (!accent || !*accent)
            break;
        names[count].Scan = *accent;
        for (ULONG i = 0; i + 1 < RTL_NUMBER_OF(names[count].Text); i++) {
            const WCHAR *c = image_at(view, entry->pwsz + (i + 1) * sizeof(WCHAR), sizeof(WCHAR));
            if (!c || !*c)
                break;
            names[count].Text[i] = *c;
        }
    }
    *out = names;
    return count;
}

static ULONG read_scans(const IMAGE_VIEW *view, ULONG64 address, LAYOUT_SCAN *out, ULONG limit)
{
    ULONG count = 0;
    for (; address && count < limit; count++) {
        const VSC_VK *entry = image_at(view, address + count * sizeof(VSC_VK), sizeof(VSC_VK));
        if (!entry || !entry->Vsc)
            break;
        out[count] = (LAYOUT_SCAN){entry->Vsc, entry->Vk};
    }
    return count;
}

/* the tables at an offset of the file, copied out and checked: every pointer and every count is the file's word. */
static LAYOUT_TABLES *tables_read(HANDLE file, ULONG table_offset, ULONG maker_offset)
{
    IMAGE_VIEW view = {};
    if (!image_map(file, &view))
        return nullptr;
    LAYOUT_TABLES *tables = W32Alloc(sizeof(*tables));
    const KBDTABLES *layer = image_at(&view, view.Base + table_offset, sizeof(KBDTABLES));
    BOOLEAN ok = FALSE;
    if (!tables || !layer)
        goto done;
    tables->Type = layer->dwType;
    tables->Subtype = layer->dwSubType;
    tables->LocaleFlags = layer->fLocaleFlags;

    const MODIFIERS *modifiers = image_at(&view, layer->pCharModifiers, FIELD_OFFSET(MODIFIERS, ModNumber));
    if (!modifiers || modifiers->wMaxModBits >= RTL_NUMBER_OF(tables->ModNumber))
        goto done;
    tables->MaxBits = modifiers->wMaxModBits;
    const UCHAR *numbers = image_at(&view, layer->pCharModifiers + FIELD_OFFSET(MODIFIERS, ModNumber),
                                    tables->MaxBits + 1u);
    if (!numbers)
        goto done;
    memcpy(tables->ModNumber, numbers, tables->MaxBits + 1u);
    for (; tables->BitCount < RTL_NUMBER_OF(tables->Bits); tables->BitCount++) {
        const VK_TO_BIT *bit = image_at(&view, modifiers->pVkToBit + tables->BitCount * sizeof(VK_TO_BIT),
                                        sizeof(VK_TO_BIT));
        if (!bit || !bit->Vk)
            break;
        tables->Bits[tables->BitCount].Vk = bit->Vk;
        tables->Bits[tables->BitCount].ModBits = bit->ModBits;
    }

    tables->Chars = W32Alloc(CHARS_LIMIT * sizeof(LAYOUT_CHARS));
    if (!tables->Chars)
        goto done;
    for (ULONG t = 0; t < 32; t++) {
        const VK_TO_WCHAR_TABLE *table = image_at(&view, layer->pVkToWcharTable + t * sizeof(VK_TO_WCHAR_TABLE),
                                                  sizeof(VK_TO_WCHAR_TABLE));
        if (!table || !table->pVkToWchars)
            break;
        ULONG columns = table->nModifications, size = table->cbSize;
        if (columns > RTL_NUMBER_OF(tables->Chars[0].Chars) || size < 2 + columns * sizeof(WCHAR))
            goto done;
        for (ULONG row = 0; tables->CharCount < CHARS_LIMIT; row++) {
            const UCHAR *entry = image_at(&view, table->pVkToWchars + row * size, size);
            if (!entry || !entry[0])
                break;
            LAYOUT_CHARS *chars = &tables->Chars[tables->CharCount++];
            chars->Vk = entry[0];
            chars->Attributes = entry[1];
            chars->Count = (UCHAR)columns;
            memcpy(chars->Chars, entry + 2, columns * sizeof(WCHAR));
        }
    }

    if (layer->pDeadKey) {
        tables->Dead = W32Alloc(DEAD_LIMIT * sizeof(LAYOUT_DEAD));
        for (; tables->Dead && tables->DeadCount < DEAD_LIMIT; tables->DeadCount++) {
            const DEADKEY *dead = image_at(&view, layer->pDeadKey + tables->DeadCount * sizeof(DEADKEY),
                                           sizeof(DEADKEY));
            if (!dead || !dead->dwBoth)
                break;
            tables->Dead[tables->DeadCount] = (LAYOUT_DEAD){dead->dwBoth, dead->wchComposed, dead->uFlags};
        }
    }
    if (layer->pLigature && layer->nLgMax && layer->nLgMax <= RTL_NUMBER_OF(tables->Ligatures[0].Chars) &&
        layer->cbLgEntry >= 4 + layer->nLgMax * sizeof(WCHAR)) {
        tables->LigatureMax = layer->nLgMax;
        tables->Ligatures = W32Alloc(LIGATURES_LIMIT * sizeof(LAYOUT_LIGATURE));
        for (; tables->Ligatures && tables->LigatureCount < LIGATURES_LIMIT; tables->LigatureCount++) {
            const UCHAR *entry = image_at(&view, layer->pLigature + tables->LigatureCount * layer->cbLgEntry,
                                          layer->cbLgEntry);
            if (!entry || !entry[0])
                break;
            LAYOUT_LIGATURE *ligature = &tables->Ligatures[tables->LigatureCount];
            ligature->Vk = entry[0];
            ligature->Modification = *(const USHORT *)(entry + 2);
            memcpy(ligature->Chars, entry + 4, layer->nLgMax * sizeof(WCHAR));
        }
    }
    tables->NameCount = read_names(&view, layer->pKeyNames, &tables->Names);
    tables->ExtendedCount = read_names(&view, layer->pKeyNamesExt, &tables->Extended);
    tables->DeadNameCount = read_dead_names(&view, layer->pKeyNamesDead, &tables->DeadNames);

    tables->ScanCount = layer->bMaxVSCtoVK;
    const USHORT *scans = image_at(&view, layer->pusVSCtoVK, tables->ScanCount * sizeof(USHORT));
    if (!scans)
        goto done;
    memcpy(tables->ScanToVk, scans, tables->ScanCount * sizeof(USHORT));
    tables->E0Count = read_scans(&view, layer->pVSCtoVK_E0, tables->E0, RTL_NUMBER_OF(tables->E0));
    tables->E1Count = read_scans(&view, layer->pVSCtoVK_E1, tables->E1, RTL_NUMBER_OF(tables->E1));

    if (maker_offset) {
        const KBDNLSTABLES *maker = image_at(&view, view.Base + maker_offset, sizeof(KBDNLSTABLES));
        if (!maker)
            goto done;
        tables->Maker = TRUE;
        tables->MakerId = maker->OEMIdentifier;
        tables->MakerInformation = maker->LayoutInformation;
        ULONG functions = min(maker->NumOfVkToF, FUNCTIONS_LIMIT);
        const VK_F *keys = functions && maker->pVkToF ? image_at(&view, maker->pVkToF, functions * sizeof(VK_F))
                                                      : nullptr;
        if (keys)
            tables->Functions = W32Alloc(functions * sizeof(LAYOUT_FUNCTION));
        for (ULONG i = 0; tables->Functions && i < functions; i++) {
            LAYOUT_FUNCTION *function = &tables->Functions[tables->FunctionCount++];
            function->Vk = keys[i].Vk;
            function->Type = keys[i].NLSFEProcType;
            function->Current = keys[i].NLSFEProcCurrent;
            function->Switch = keys[i].NLSFEProcSwitch;
            for (ULONG j = 0; j < 8; j++) {
                function->Procedures[j].Index = keys[i].NLSFEProc[j].NLSFEProcIndex;
                function->Procedures[j].Parameter = keys[i].NLSFEProc[j].NLSFEProcParam;
                function->Alternate[j].Index = keys[i].NLSFEProcAlt[j].NLSFEProcIndex;
                function->Alternate[j].Parameter = keys[i].NLSFEProcAlt[j].NLSFEProcParam;
            }
        }
    }
    ok = TRUE;
done:
    W32Free(view.Image);
    if (!ok) {
        tables_free(tables);
        tables = nullptr;
    }
    return tables;
}

/* ------------------------------------------------------------------ the list */

/*
 * the layout of a handle, as HKLtoPKL finds it: 0 and 1 are the ones before and after the layout of the thread that
 * are still loaded, a handle with a high word is that very layout and one without is the first of its language.
 */
static KEYBOARD_LAYOUT *layout_find(W32THREAD *t, HKL handle)
{
    KEYBOARD_LAYOUT *active = thread_layout(t);
    ULONG_PTR value = (ULONG_PTR)handle;
    if (value <= 1) {
        for (KEYBOARD_LAYOUT *l = layout_next(active, value == 1);; l = layout_next(l, value == 1)) {
            if (!(l->Flags & KL_UNLOADED))
                return l;
            if (l == active)
                return nullptr;
        }
    }
    for (PLIST_ENTRY e = g_layouts.Flink; e != &g_layouts; e = e->Flink) {
        KEYBOARD_LAYOUT *l = CONTAINING_RECORD(e, KEYBOARD_LAYOUT, Links);
        ULONG found = (ULONG)(ULONG_PTR)layout_handle(l);
        if ((value & 0xFFFF0000) ? found == (ULONG)value : LOWORD(found) == LOWORD(value))
            return l;
    }
    return nullptr;
}

/* an unloaded layout goes once no thread has it. */
static void layout_release(KEYBOARD_LAYOUT *layout)
{
    if (layout == &g_host || !(layout->Flags & KL_UNLOADED))
        return;
    for (W32THREAD *t = W32NextThread(nullptr); t; t = W32NextThread(t))
        if (t->Layout == layout)
            return;
    if (g_foreground == layout)
        g_foreground = &g_host;
    RemoveEntryList(&layout->Links);
    tables_free(layout->Primary);
    for (ULONG i = 0; i < layout->ExtraCount; i++)
        tables_free(layout->Extra[i]);
    W32Free(layout);
}

static void thread_set(W32THREAD *t, KEYBOARD_LAYOUT *layout)
{
    KEYBOARD_LAYOUT *old = thread_layout(t);
    t->Layout = layout == &g_host ? nullptr : layout;
    t->DeadChar = 0;
    if (old != layout)
        layout_release(old);
}

static BOOLEAN thread_is_foreground(const W32THREAD *t)
{
    return InputForeground && InputForeground->Thread == t;
}

/* the character set windows names with WM_INPUTLANGCHANGE: the one of the ansi code page of the language. */
static UINT language_charset(USHORT language)
{
    switch (language & 0x3FF) {
    case 0x11:
        return SHIFTJIS_CHARSET;
    case 0x12:
        return HANGUL_CHARSET;
    case 0x04:
        return (language >> 10) == 2 || (language >> 10) == 4 ? GB2312_CHARSET : CHINESEBIG5_CHARSET;
    case 0x08:
        return GREEK_CHARSET;
    case 0x1F:
    case 0x2C:
        return TURKISH_CHARSET;
    case 0x0D:
        return HEBREW_CHARSET;
    case 0x01:
    case 0x20:
    case 0x29:
        return ARABIC_CHARSET;
    case 0x25:
    case 0x26:
    case 0x27:
        return BALTIC_CHARSET;
    case 0x02:
    case 0x19:
    case 0x22:
    case 0x23:
    case 0x2F:
        return RUSSIAN_CHARSET;
    case 0x1E:
        return THAI_CHARSET;
    case 0x2A:
        return VIETNAMESE_CHARSET;
    case 0x05:
    case 0x0E:
    case 0x15:
    case 0x18:
    case 0x1A:
    case 0x1B:
    case 0x1C:
    case 0x24:
        return EASTEUROPE_CHARSET;
    default:
        return ANSI_CHARSET;
    }
}

/*
 * xxxInternalActivateKeyboardLayout: the layout becomes the one of the thread, or of every thread of its process.
 * when the thread is in the foreground the tables of the keyboard change with it, and the window with the focus, or
 * else the active one, is told with WM_INPUTLANGCHANGE. the handle of the layout before is the answer.
 */
static HKL layout_activate(W32THREAD *t, KEYBOARD_LAYOUT *layout, ULONG flags)
{
    KEYBOARD_LAYOUT *old = thread_layout(t);
    HKL before = layout_handle(old);
    if (!(flags & KLF_SETFORPROCESS) && old == layout)
        return before;
    if (flags & KLF_SETFORPROCESS) {
        BOOLEAN changed = FALSE;
        for (W32THREAD *other = W32NextThread(nullptr); other; other = W32NextThread(other))
            if (other->Process == t->Process && !other->Destroying && thread_layout(other) != layout) {
                other->Layout = layout == &g_host ? nullptr : layout;
                other->DeadChar = 0;
                changed = TRUE;
            }
        if (!changed)
            return before;
        layout_release(old);
    } else {
        thread_set(t, layout);
    }
    if (thread_is_foreground(t))
        g_foreground = layout;
    HKL handle = layout_handle(layout);
    WND *w = WndLookup(t->Focus);
    if (!w)
        w = WndLookup(t->Active);
    if (w)
        MsgSend(w, WM_INPUTLANGCHANGE, language_charset(LOWORD((ULONG_PTR)handle)), (LPARAM)handle);
    return before;
}

static void layout_reorder(KEYBOARD_LAYOUT *layout)
{
    RemoveEntryList(&layout->Links);
    InsertHeadList(&g_layouts, &layout->Links);
}

static ULONG hex_number(const WCHAR *text)
{
    ULONG value = 0;
    for (; *text; text++) {
        WCHAR c = *text;
        ULONG digit = c >= L'0' && c <= L'9' ? c - L'0' : (c | 0x20) >= L'a' && (c | 0x20) <= L'f' ? (c | 0x20) - L'a' + 10 : 16;
        if (digit == 16)
            break;
        value = value * 16 + digit;
    }
    return value;
}

/*
 * LoadKeyboardLayout, the part of the window manager. user32 gives the layout file open, the offsets in it of the
 * tables KbdLayerDescriptor and KbdNlsLayerDescriptor answer, the handle the layout is to have and its name. a
 * layout of that handle that is there already is the one, a new one is read from the file and goes last in the list.
 */
HKL NTAPI NtUserLoadKeyboardLayoutEx(HANDLE file, ULONG table_offset, ULONG maker_offset, PVOID user_tables,
                                     HKL replace, PUNICODE_STRING user_name, HKL handle, ULONG flags)
{
    if (flags & KLF_LOAD_INVALID) {
        W32SetLastError(ERROR_INVALID_FLAGS);
        return nullptr;
    }
    UNICODE_STRING name;
    WCHAR text[9] = {};
    if (!NT_SUCCESS(MimeCopyFromUser(&name, user_name, sizeof(name))) || (name.Length & 1) ||
        name.Length > name.MaximumLength)
        return nullptr;
    ULONG chars = min(name.Length / sizeof(WCHAR), RTL_NUMBER_OF(text) - 1u);
    if (chars && !NT_SUCCESS(MimeCopyFromUser(text, name.Buffer, chars * sizeof(WCHAR))))
        return nullptr;
    /* user32 gives the handle as 32 bits: a handle is those, sign extended. */
    handle = (HKL)(LONG_PTR)(LONG)(ULONG_PTR)handle;
    if (!handle)
        return nullptr;
    LAYOUT_FILES files = {};
    if (user_tables && !NT_SUCCESS(MimeCopyFromUser(&files, user_tables, sizeof(files))))
        return nullptr;
    /* read before the lock is taken: the files are the caller's and reading them may wait. */
    LAYOUT_TABLES *tables = file ? tables_read(file, table_offset, maker_offset) : nullptr;
    LAYOUT_TABLES *extra[KBDTABLE_MULTI_MAX] = {};
    ULONG extras = 0;
    for (ULONG i = 0; tables && i < min(files.Multi.nTables, KBDTABLE_MULTI_MAX); i++) {
        if (!files.Files[i].File)
            continue;
        extra[extras] = tables_read(files.Files[i].File, files.Files[i].TableOffset, files.Files[i].MakerOffset);
        if (!extra[extras])
            break;
        extras++;
    }
    HKL result = nullptr;
    UserEnter();
    layouts_ready();
    W32THREAD *t = W32GetThread();
    KEYBOARD_LAYOUT *replaced = nullptr;
    if (!t)
        goto done;
    if (replace) {
        replaced = layout_find(t, replace);
        if (!replaced)
            goto done;
        if ((ULONG)(ULONG_PTR)replace == (ULONG)(ULONG_PTR)handle) {
            result = layout_handle(replaced);
            goto done;
        }
    }
    KEYBOARD_LAYOUT *layout = nullptr;
    for (PLIST_ENTRY e = g_layouts.Flink; e != &g_layouts && !layout; e = e->Flink) {
        KEYBOARD_LAYOUT *l = CONTAINING_RECORD(e, KEYBOARD_LAYOUT, Links);
        if ((ULONG)(ULONG_PTR)layout_handle(l) == (ULONG)(ULONG_PTR)handle)
            layout = l;
    }
    if (layout) {
        layout->Flags &= ~KL_UNLOADED;
    } else {
        if (!tables)
            goto done;
        layout = W32Alloc(sizeof(*layout));
        if (!layout)
            goto done;
        layout->Handle = handle;
        layout->Id = hex_number(text);
        layout->Tables = layout->Primary = tables;
        layout->OverrideType = files.OverrideType;
        layout->Type = files.OverrideType ? files.OverrideType : tables->Type;
        layout->Subtype = files.OverrideSubtype ? files.OverrideSubtype : tables->Subtype;
        for (ULONG i = 0; i < extras; i++)
            layout->Extra[i] = extra[i];
        layout->ExtraCount = extras;
        extras = 0;
        tables = nullptr;
        InsertTailList(&g_layouts, &layout->Links);
    }
    if (replaced && replaced != layout && replaced != &g_host) {
        for (W32THREAD *other = W32NextThread(nullptr); other; other = W32NextThread(other))
            if (other->Layout == replaced) {
                other->Layout = layout == &g_host ? nullptr : layout;
                other->DeadChar = 0;
            }
        if (g_foreground == replaced)
            g_foreground = layout;
        replaced->Flags |= KL_UNLOADED;
        layout_release(replaced);
    }
    if (flags & KLF_REORDER)
        layout_reorder(layout);
    if (flags & KLF_ACTIVATE)
        layout_activate(t, layout, flags);
    result = layout_handle(layout);
done:
    UserLeave();
    tables_free(tables);
    for (ULONG i = 0; i < extras; i++)
        tables_free(extra[i]);
    return result;
}

HKL NTAPI NtUserActivateKeyboardLayout(HKL handle, ULONG flags)
{
    HKL result = nullptr;
    UserEnter();
    layouts_ready();
    W32THREAD *t = W32GetThread();
    KEYBOARD_LAYOUT *layout = t ? layout_find(t, handle) : nullptr;
    if (layout) {
        if (flags & KLF_REORDER)
            layout_reorder(layout);
        result = layout_activate(t, layout, flags);
    }
    UserLeave();
    return result;
}

/*
 * UnloadKeyboardLayout. the layout the session started with stays. the thread that unloads its own layout goes on to
 * the next one, and other threads keep the layout until they change.
 */
BOOL NTAPI NtUserUnloadKeyboardLayout(HKL handle)
{
    BOOL result = FALSE;
    UserEnter();
    layouts_ready();
    W32THREAD *t = W32GetThread();
    KEYBOARD_LAYOUT *layout = t ? layout_find(t, handle) : nullptr;
    if (layout && layout != &g_host) {
        layout->Flags |= KL_UNLOADED;
        if (thread_layout(t) == layout) {
            KEYBOARD_LAYOUT *next = layout_find(t, (HKL)1);
            if (next)
                layout_activate(t, next, 0);
        }
        layout_release(layout);
        result = TRUE;
    }
    UserLeave();
    return result;
}

HKL NTAPI NtUserGetKeyboardLayout(DWORD thread)
{
    HKL result = nullptr;
    UserEnter();
    layouts_ready();
    W32THREAD *t = thread ? W32LookupThread((HANDLE)(ULONG_PTR)thread) : W32GetThread();
    if (t)
        result = layout_handle(thread_layout(t));
    UserLeave();
    return result;
}

/* the loaded layouts in the order of the list: their count when no room is given, else as many as fit. */
UINT NTAPI NtUserGetKeyboardLayoutList(int count, HKL *user_list)
{
    HKL handles[64];
    UINT found = 0;
    UserEnter();
    layouts_ready();
    for (PLIST_ENTRY e = g_layouts.Flink; e != &g_layouts && found < RTL_NUMBER_OF(handles); e = e->Flink) {
        KEYBOARD_LAYOUT *l = CONTAINING_RECORD(e, KEYBOARD_LAYOUT, Links);
        if (!(l->Flags & KL_UNLOADED))
            handles[found++] = layout_handle(l);
    }
    UserLeave();
    if (count <= 0 || !user_list)
        return found;
    found = min(found, (UINT)count);
    return NT_SUCCESS(MimeCopyToUser(user_list, handles, found * sizeof(HKL))) ? found : 0;
}

/* ------------------------------------------------------------------ for the rest of the window manager */

/* the layout a session starts with, which SPI_GETDEFAULTINPUTLANG names. */
HKL LayoutDefaultHandle(void)
{
    UserEnter();
    HKL handle = KeyboardHostLayout();
    UserLeave();
    return handle;
}

HKL KeyboardCurrentLayout(void)
{
    UserEnter();
    layouts_ready();
    HKL handle = layout_handle(thread_layout(W32GetThread()));
    UserLeave();
    return handle;
}

/* the number the name of the layout of the calling thread spells, for GetKeyboardLayoutName. */
ULONG LayoutCurrentId(void)
{
    UserEnter();
    layouts_ready();
    KEYBOARD_LAYOUT *layout = thread_layout(W32GetThread());
    ULONG id = layout == &g_host ? LOWORD((ULONG_PTR)KeyboardHostLayout()) : layout->Id;
    UserLeave();
    return id;
}

/* the tables of the layout of a thread, null for the layout of the host. the lock is held. */
const LAYOUT_TABLES *LayoutThreadTables(const W32THREAD *t)
{
    return thread_layout(t)->Tables;
}

/*
 * the tables that answer for the keyboard, the ones of the foreground thread: the ones in use, or the ones of the
 * file of the layout whatever keyboard typed last. the lock is held.
 */
const LAYOUT_TABLES *LayoutForegroundTables(BOOLEAN primary)
{
    layouts_ready();
    return primary ? g_foreground->Primary : g_foreground->Tables;
}

/*
 * a key came from the keyboard, for the layout of a thread. as SearchAndSetKbdTbl of win32kbase 26300: a layout
 * with files for several keyboards goes to the one of the type and subtype of the keyboard that types, and back to
 * its own when none is. a type the registry forces stops this.
 */
void LayoutKeyboardInput(W32THREAD *t)
{
    KEYBOARD_LAYOUT *layout = thread_layout(t);
    if (!layout->ExtraCount || layout->OverrideType)
        return;
    const KEYBOARD_ATTRIBUTES *keyboard = KeyboardAttributes();
    ULONG type = keyboard->KeyboardIdentifier.Type, subtype = keyboard->KeyboardIdentifier.Subtype;
    if (layout->Type == type && layout->Subtype == subtype)
        return;
    LAYOUT_TABLES *tables = layout->Primary;
    if (tables->Type != type || tables->Subtype != subtype)
        for (ULONG i = 0; i < layout->ExtraCount; i++)
            if (layout->Extra[i]->Type == type && layout->Extra[i]->Subtype == subtype) {
                tables = layout->Extra[i];
                break;
            }
    layout->Tables = tables;
    layout->Type = type;
    layout->Subtype = subtype;
}

HKL LayoutForegroundHandle(void)
{
    layouts_ready();
    return layout_handle(g_foreground);
}

/* the tables of a handle a program names, or of the layout of the thread. false when there is no such layout. */
BOOLEAN LayoutTablesOf(W32THREAD *t, HKL handle, BOOL named, const LAYOUT_TABLES **tables)
{
    layouts_ready();
    KEYBOARD_LAYOUT *layout = named ? layout_find(t, handle) : thread_layout(t);
    if (!layout)
        return FALSE;
    *tables = layout->Tables;
    return TRUE;
}

/* the foreground went to another window: the tables of the keyboard are the ones of its thread. */
void LayoutForegroundChanged(void)
{
    layouts_ready();
    if (InputForeground && InputForeground->Thread)
        g_foreground = thread_layout(InputForeground->Thread);
}

void LayoutThreadDestroyed(W32THREAD *t)
{
    if (!g_layouts.Flink)
        return;
    KEYBOARD_LAYOUT *old = thread_layout(t);
    t->Layout = nullptr;
    layout_release(old);
}

/* ------------------------------------------------------------------ translation by the tables of a file */

#define DKF_DEAD 0x0001

static const LAYOUT_CHARS *chars_row(const LAYOUT_TABLES *tables, UINT vk)
{
    for (ULONG i = 0; i < tables->CharCount; i++)
        if (tables->Chars[i].Vk == vk)
            return &tables->Chars[i];
    return nullptr;
}

static UINT modification(const LAYOUT_TABLES *tables, UINT bits)
{
    return bits <= tables->MaxBits ? tables->ModNumber[bits] : SHFT_INVALID;
}

/* the virtual key of a scan code, with the flags the table has on it, or 0. */
static UINT scan_entry(const LAYOUT_TABLES *tables, UINT scan, UINT prefix)
{
    if (prefix == 0xE0 || prefix == 0xE1) {
        const LAYOUT_SCAN *list = prefix == 0xE0 ? tables->E0 : tables->E1;
        ULONG count = prefix == 0xE0 ? tables->E0Count : tables->E1Count;
        for (ULONG i = 0; i < count; i++)
            if (list[i].Vsc == scan)
                return list[i].Vk;
        return 0;
    }
    return scan < tables->ScanCount ? tables->ScanToVk[scan] : 0;
}

/*
 * the virtual key a key has under the layout, 0 for the keys the layout leaves to the keyboard: the number pad and
 * the keys with two virtual keys, which depend on more than the layout. a key with the E0 prefix is looked up in
 * its own table.
 */
UINT LayoutKey(const LAYOUT_TABLES *tables, UINT scan, BOOLEAN extended)
{
    UINT entry = scan_entry(tables, scan, extended ? 0xE0 : 0);
    if (!entry || (entry & 0xFF) == 0xFF || (entry & (KBDMULTIVK | KBDNUMPAD)) ||
        (!extended && (entry & KBDEXT)))
        return 0;
    return entry & 0xFF;
}

static UINT generic_key(UINT vk)
{
    switch (vk) {
    case VK_LSHIFT:
    case VK_RSHIFT:
        return VK_SHIFT;
    case VK_LCONTROL:
    case VK_RCONTROL:
        return VK_CONTROL;
    case VK_LMENU:
    case VK_RMENU:
        return VK_MENU;
    }
    return vk;
}

/* MapVirtualKeyEx, as InternalMapVirtualKeyEx does it over the tables of a layout. */
UINT LayoutMapVirtualKey(const LAYOUT_TABLES *tables, UINT code, UINT type)
{
    static constexpr UCHAR numpad_scan[10] = {0x52, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49};
    switch (type) {
    case MAPVK_VK_TO_VSC:
    case MAPVK_VK_TO_VSC_EX: {
        UINT vk = code & 0xFF;
        if (vk == VK_SHIFT)
            vk = VK_LSHIFT;
        else if (vk == VK_CONTROL)
            vk = VK_LCONTROL;
        else if (vk == VK_MENU)
            vk = VK_LMENU;
        if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
            return numpad_scan[vk - VK_NUMPAD0];
        if (vk == VK_DECIMAL)
            return 0x53;
        for (UINT scan = 0; scan < tables->ScanCount; scan++)
            if ((tables->ScanToVk[scan] & 0xFF) == vk)
                return scan;
        for (ULONG i = 0; i < tables->E0Count; i++)
            if ((tables->E0[i].Vk & 0xFF) == vk)
                return type == MAPVK_VK_TO_VSC_EX ? 0xE000 | tables->E0[i].Vsc : tables->E0[i].Vsc;
        /* a key with the E1 prefix has a scan code only in the wide form. */
        for (ULONG i = 0; i < tables->E1Count && type == MAPVK_VK_TO_VSC_EX; i++)
            if ((tables->E1[i].Vk & 0xFF) == vk)
                return 0xE100 | tables->E1[i].Vsc;
        return 0;
    }
    case MAPVK_VSC_TO_VK:
    case MAPVK_VSC_TO_VK_EX: {
        UINT prefix = (code >> 8) & 0xFF;
        UINT vk = scan_entry(tables, code & 0xFF, prefix == 0xE0 || prefix == 0xE1 ? prefix : 0) & 0xFF;
        if (vk == 0xFF)
            return 0;
        return type == MAPVK_VSC_TO_VK ? generic_key(vk) : vk;
    }
    case MAPVK_VK_TO_CHAR: {
        if (code >= 'A' && code <= 'Z')
            return code;
        const LAYOUT_CHARS *row = chars_row(tables, code & 0xFF);
        if (!row || !row->Count || row->Chars[0] == WCH_LGTR || row->Chars[0] == WCH_NONE)
            return 0;
        if (row->Chars[0] == WCH_DEAD)
            return row + 1 < tables->Chars + tables->CharCount ? 0x80000000u | row[1].Chars[0] : 0;
        return row->Chars[0];
    }
    }
    W32SetLastError(ERROR_INVALID_PARAMETER);
    return 0;
}

/*
 * VkKeyScanEx, as InternalVkKeyScanEx does it: the first key that types the character, with the modifiers of its
 * column. a key that types it with ctrl, or with ctrl and shift, only counts when no other does, and a control
 * character no key lists is ctrl with its letter. -1 when nothing types it.
 */
SHORT LayoutVkKeyScan(const LAYOUT_TABLES *tables, WCHAR ch)
{
    UINT ctrl_column = tables->MaxBits >= 2 ? tables->ModNumber[KBDCTRL] : SHFT_INVALID;
    UINT ctrl_shift_column = tables->MaxBits >= 3 ? tables->ModNumber[KBDCTRL | KBDSHIFT] : SHFT_INVALID;
    SHORT with_ctrl = 0, with_ctrl_shift = 0;
    for (ULONG i = 0; i < tables->CharCount; i++) {
        const LAYOUT_CHARS *row = &tables->Chars[i];
        for (UINT column = 0; column < row->Count; column++) {
            if (row->Chars[column] != ch)
                continue;
            /* the row under a dead key holds its accents: the key is the row above. */
            UINT vk = row->Vk == 0xFF && i ? row[-1].Vk : row->Vk;
            if (column == ctrl_column) {
                if (!with_ctrl)
                    with_ctrl = (SHORT)(vk | 0x200);
                continue;
            }
            if (column == ctrl_shift_column) {
                if (!with_ctrl_shift)
                    with_ctrl_shift = (SHORT)(vk | 0x300);
                continue;
            }
            for (UINT bits = 0; bits <= tables->MaxBits; bits++)
                if (tables->ModNumber[bits] == column)
                    return (SHORT)(vk | (bits << 8));
            return -1;
        }
    }
    if (with_ctrl)
        return with_ctrl;
    if (with_ctrl_shift)
        return with_ctrl_shift;
    return ch < 0x20 ? (SHORT)((ch + 0x40) | 0x200) : -1;
}

/*
 * GetKeyNameText: the name the layout has for the scan code, extended or not. a key with none is named by the
 * character it types alone, a dead key by the name of its accent.
 */
const WCHAR *LayoutKeyName(const LAYOUT_TABLES *tables, UINT scan, BOOLEAN extended, WCHAR *single)
{
    const LAYOUT_NAME *names = extended ? tables->Extended : tables->Names;
    ULONG count = extended ? tables->ExtendedCount : tables->NameCount;
    for (ULONG i = 0; i < count; i++)
        if (names[i].Scan == scan)
            return names[i].Text;
    UINT ch = LayoutMapVirtualKey(tables, LayoutMapVirtualKey(tables, scan, MAPVK_VSC_TO_VK), MAPVK_VK_TO_CHAR);
    if (ch & 0x80000000)
        for (ULONG i = 0; i < tables->DeadNameCount; i++)
            if (tables->DeadNames[i].Scan == (ch & 0xFFFF))
                return tables->DeadNames[i].Text;
    if (!(ch & 0xFFFF))
        return nullptr;
    single[0] = (WCHAR)ch;
    single[1] = 0;
    return single;
}

/* an accent and the character typed after it: what the two make, and whether that is an accent again. */
static BOOLEAN compose(const LAYOUT_TABLES *tables, WCHAR accent, WCHAR ch, WCHAR *composed, BOOLEAN *dead)
{
    ULONG both = MAKELONG(ch, accent);
    for (ULONG i = 0; i < tables->DeadCount; i++)
        if (tables->Dead[i].Both == both) {
            *composed = tables->Dead[i].Composed;
            *dead = (tables->Dead[i].Flags & DKF_DEAD) != 0;
            return TRUE;
        }
    return FALSE;
}

/*
 * ToUnicode over the tables of a layout, as xxxInternalToUnicode does it: the modifiers that are down choose a
 * column, caps lock and the kana lock change it for the keys that say so, and an accent waits in *pending for the
 * character it goes on. the count of characters is the answer, -1 for an accent that now waits.
 */
int LayoutToUnicode(const LAYOUT_TABLES *tables, UINT vk, const UCHAR *state, WCHAR *pending, WCHAR *out, int room,
                    BOOLEAN keep)
{
    static const UCHAR none[256];
    if (!state)
        state = none;
    if (room <= 0)
        return 0;
    UINT bits = 0;
    for (ULONG i = 0; i < tables->BitCount; i++)
        if (state[tables->Bits[i].Vk] & 0x80)
            bits |= tables->Bits[i].ModBits;
    BOOLEAN caps = (state[VK_CAPITAL] & 1) != 0;
    /* 0xFF marks the row of accents under a dead key, it types nothing. */
    const LAYOUT_CHARS *row = vk == 0xFF ? nullptr : chars_row(tables, vk);
    const LAYOUT_CHARS *end = tables->Chars + tables->CharCount;
    WCHAR ch = WCH_NONE;
    UINT column = SHFT_INVALID;
    if (row) {
        if ((row->Attributes & CAPLOK) && !(bits & ~KBDSHIFT) && caps)
            bits ^= KBDSHIFT;
        else if ((row->Attributes & CAPLOKALTGR) && (bits & (KBDALT | KBDCTRL)) == (KBDALT | KBDCTRL) && caps)
            bits ^= KBDSHIFT;
        if ((row->Attributes & SGCAPS) && !(bits & ~KBDSHIFT) && caps && row + 1 < end)
            row++;
        if ((row->Attributes & KANALOK) && (state[VK_KANA] & 1))
            bits |= KBDKANA;
        column = modification(tables, bits);
        /* alt alone is the menu's: the key types what it types without it. */
        if (column == SHFT_INVALID && (bits & KBDALT) && !(bits & KBDCTRL))
            column = modification(tables, bits & ~KBDALT);
        if (column != SHFT_INVALID && column < row->Count)
            ch = row->Chars[column];
    }
    if (ch == WCH_NONE) {
        /* ctrl with a letter is its control character, whatever the tables list. */
        if ((bits == KBDCTRL || bits == (KBDCTRL | KBDSHIFT)) && vk >= 'A' && vk <= 'Z') {
            out[0] = (WCHAR)(vk & 0x1F);
            return 1;
        }
        return 0;
    }
    if (ch == WCH_LGTR) {
        for (ULONG i = 0; i < tables->LigatureCount; i++) {
            const LAYOUT_LIGATURE *ligature = &tables->Ligatures[i];
            if (ligature->Vk != vk || ligature->Modification != column)
                continue;
            int count = 0;
            while (count < (int)tables->LigatureMax && count < room && ligature->Chars[count] != WCH_NONE)
                out[count] = ligature->Chars[count], count++;
            return count;
        }
        return 0;
    }
    BOOLEAN dead = FALSE;
    if (ch == WCH_DEAD) {
        if (row + 1 >= end || column >= row[1].Count)
            return 0;
        ch = row[1].Chars[column];
        dead = TRUE;
    }
    WCHAR accent = *pending;
    if (accent) {
        WCHAR composed;
        BOOLEAN again = FALSE;
        if (!keep)
            *pending = 0;
        if (compose(tables, accent, ch, &composed, &again)) {
            ch = composed;
            dead = again;
        } else {
            /* nothing the two make: the accent comes out as it is, then the character, be it an accent too. */
            out[0] = accent;
            if (room < 2)
                return 1;
            out[1] = ch;
            return 2;
        }
    }
    out[0] = ch;
    if (dead) {
        if (!keep)
            *pending = ch;
        return -1;
    }
    return 1;
}

/* ------------------------------------------------------------------ the keys a maker's table gives procedures */

#define VK_DBE_ALPHANUMERIC 0xF0
#define VK_DBE_KATAKANA 0xF1
#define VK_DBE_HIRAGANA 0xF2
#define VK_DBE_SBCSCHAR 0xF3
#define VK_DBE_DBCSCHAR 0xF4
#define VK_DBE_ROMAN 0xF5
#define VK_DBE_NOROMAN 0xF6
#define VK_DBE_CODEINPUT 0xFA
#define VK_DBE_NOCODEINPUT 0xFB

typedef struct FUNCTION_KEY {
    UCHAR *State;  /* the keys of the thread, whose toggles hold the modes. */
    BOOLEAN Commit;
    UINT Vk;
    BOOLEAN Up;
    UINT Before; /* the mode key whose release goes out first, or 0. */
} FUNCTION_KEY;

/* the mode that is on among the keys of a list: the first whose toggle is set, the first of the list when none is. */
static UINT mode_now(const FUNCTION_KEY *key, const UCHAR *modes)
{
    for (const UCHAR *mode = modes; *mode; mode++)
        if (key->State[*mode] & 1)
            return *mode;
    return modes[0];
}

static void mode_ends(FUNCTION_KEY *key, UINT mode)
{
    if (key->Commit)
        key->State[mode] &= ~1;
    key->Before = mode;
}

/* a key that sets one mode of three: the mode before is let go first, unless this one is on already. */
static BOOLEAN mode_key(FUNCTION_KEY *key, UINT mode)
{
    static const UCHAR modes[] = {VK_DBE_ALPHANUMERIC, VK_DBE_HIRAGANA, VK_DBE_KATAKANA, 0};
    if (key->Up)
        return FALSE;
    if (!(key->State[mode] & 1))
        mode_ends(key, mode_now(key, modes));
    key->Vk = mode;
    return TRUE;
}

/* a key that goes between two modes: the one that is on is let go, and the other one is pressed. */
static BOOLEAN mode_toggle(FUNCTION_KEY *key, UINT off, UINT on)
{
    const UCHAR modes[] = {(UCHAR)off, (UCHAR)on, 0};
    if (key->Up)
        return FALSE;
    UINT now = mode_now(key, modes);
    mode_ends(key, now);
    key->Vk = now == on ? off : on;
    return TRUE;
}

/*
 * the procedures of fekbd, by their index in a table: false drops the key. the ones that tell an input method of a
 * mode do not here, the input methods are the host's.
 */
static BOOLEAN function_procedure(FUNCTION_KEY *key, UINT index, ULONG parameter)
{
    switch (index) {
    case 1: /* no event. */
        return FALSE;
    case 3: /* the key of the parameter instead. */
    case 14:
        key->Vk = parameter & 0xFF;
        return TRUE;
    case 4: /* the kana lock: a press lets VK_KANA go when it is on and presses it when it is not. */
        if (key->Up)
            return FALSE;
        key->Up = (key->State[VK_KANA] & 1) != 0;
        key->Vk = VK_KANA;
        return TRUE;
    case 5:
        return mode_key(key, VK_DBE_ALPHANUMERIC);
    case 6:
        return mode_key(key, VK_DBE_HIRAGANA);
    case 7:
        return mode_key(key, VK_DBE_KATAKANA);
    case 8:
        return mode_toggle(key, VK_DBE_SBCSCHAR, VK_DBE_DBCSCHAR);
    case 9:
        return mode_toggle(key, VK_DBE_NOROMAN, VK_DBE_ROMAN);
    case 10:
        return mode_toggle(key, VK_DBE_NOCODEINPUT, VK_DBE_CODEINPUT);
    case 11: /* help or end, by a setting of the NEC keyboards that is off here. */
        key->Vk = VK_HELP;
        return TRUE;
    case 12: /* home or clear, by the same setting. */
        key->Vk = VK_CLEAR;
        return TRUE;
    case 13: { /* the number pad of the NEC keyboards without num lock: its keys move the caret. */
        static const UCHAR moves[] = {VK_INSERT, VK_END, VK_DOWN, VK_NEXT, VK_LEFT, VK_CLEAR, VK_RIGHT, VK_HOME,
                                      VK_UP, VK_PRIOR};
        if (key->State[VK_NUMLOCK] & 1)
            return TRUE;
        if (key->Vk >= VK_NUMPAD0 && key->Vk <= VK_NUMPAD9)
            key->Vk = moves[key->Vk - VK_NUMPAD0];
        else if (key->Vk == VK_DECIMAL)
            key->Vk = VK_DELETE;
        return TRUE;
    }
    default: /* 0 and 2 send the key as it is, 15 tells the input method alone. */
        return TRUE;
    }
}

/*
 * xxxKENLSProcs: a key the table of the maker lists runs the procedure of the modifiers that are down, shift 1,
 * control 2 and alt 4. the answer is 0 when the key is dropped. else *vk and *up are the key to send, and *before a
 * mode key to let go first. nothing is kept unless commit is set: the toggles of the modes and the set a key of two
 * sets is on.
 */
int LayoutFunctionKey(const LAYOUT_TABLES *tables, UCHAR *state, UINT modifiers, UINT *vk, BOOLEAN *up, UINT *before,
                      BOOLEAN commit)
{
    *before = 0;
    LAYOUT_FUNCTION *function = nullptr;
    for (ULONG i = tables->FunctionCount; i-- > 0 && !function;)
        if (tables->Functions[i].Vk == *vk)
            function = &tables->Functions[i];
    if (!function || !function->Type || function->Type > 2)
        return function && function->Type > 2 ? 0 : 1;
    modifiers &= 7;
    FUNCTION_KEY key = {state, commit, *vk, *up, 0};
    BOOLEAN alternate = function->Type == 2 && function->Current == 2;
    BOOLEAN sent = alternate ? function_procedure(&key, function->Alternate[modifiers].Index,
                                                  function->Alternate[modifiers].Parameter)
                             : function_procedure(&key, function->Procedures[modifiers].Index,
                                                  function->Procedures[modifiers].Parameter);
    /* a key of two sets goes to the second after a press under the modifiers that say so, until it is let go. */
    if (function->Type == 2 && commit) {
        if (*up)
            function->Current = 1;
        else if (function->Switch & (1 << modifiers))
            function->Current = 2;
    }
    if (!sent)
        return 0;
    *vk = key.Vk;
    *up = key.Up;
    *before = key.Before;
    return 1;
}

/* ------------------------------------------------------------------ the hot keys of input methods */

#define ISHK_REMOVE 1
#define ISHK_ADD 2
#define ISHK_CLEAR 3

#define MOD_IGNORE_ALL_MODIFIER 0x0400
#define MOD_SIDES 0xC000

typedef struct IME_HOT_KEY {
    struct IME_HOT_KEY *Next;
    ULONG Id;
    UINT Vk;
    UINT Modifiers;
    HKL Layout;
} IME_HOT_KEY;

static IME_HOT_KEY *g_hot_keys;

/* the language the hot keys of an identifier belong to: 0x10 to 0x8F are four ranges of 0x20, one per language. */
static USHORT hot_key_language(ULONG id)
{
    static const USHORT languages[9] = {0, 0x0804, 0x0804, 0x0411, 0x0411, 0x0412, 0x0412, 0x0404, 0x0404};
    return id - 0x10 <= 0x7F ? languages[id >> 4] : 0;
}

static IME_HOT_KEY *hot_key_by_id(ULONG id)
{
    for (IME_HOT_KEY *key = g_hot_keys; key; key = key->Next)
        if (key->Id == id)
            return key;
    return nullptr;
}

/* a hot key of the same key and modifiers that the language would clash with, as FindImeHotKeyByKeyWithLang. */
static IME_HOT_KEY *hot_key_by_key(UINT modifiers, UINT sides, UINT vk, USHORT language)
{
    for (IME_HOT_KEY *key = g_hot_keys; key; key = key->Next) {
        if (key->Vk != vk)
            continue;
        BOOLEAN any = (key->Modifiers & MOD_IGNORE_ALL_MODIFIER) != 0;
        if (!any && (key->Modifiers & 0xF) != modifiers)
            continue;
        if ((key->Modifiers & MOD_SIDES) != sides && !(sides & key->Modifiers & MOD_SIDES) && !any)
            continue;
        USHORT other = hot_key_language(key->Id);
        if (other == language || !other)
            return key;
    }
    return nullptr;
}

/*
 * ImmSetHotKey and the hot keys user32 sets when a layout loads, as SetImeHotKey of win32kfull 26300 keeps them: a
 * list in the order they were added, one hot key per identifier, and a key no two of one language share.
 */
BOOL NTAPI NtUserSetImeHotKey(ULONG id, UINT modifiers, UINT vk, HKL layout, ULONG action)
{
    BOOL result = FALSE;
    ULONG error = 0;
    UserEnter();
    switch (action) {
    case ISHK_REMOVE: {
        IME_HOT_KEY **link = &g_hot_keys;
        while (*link && (*link)->Id != id)
            link = &(*link)->Next;
        if (!*link) {
            error = ERROR_INVALID_PARAMETER;
            break;
        }
        IME_HOT_KEY *key = *link;
        *link = key->Next;
        W32Free(key);
        result = TRUE;
        break;
    }
    case ISHK_ADD: {
        if ((USHORT)vk == VK_PACKET)
            break;
        IME_HOT_KEY *key = hot_key_by_key(modifiers & 0xF, modifiers & MOD_SIDES, vk, hot_key_language(id));
        if (key && key->Id != id) {
            error = ERROR_HOTKEY_ALREADY_REGISTERED;
            break;
        }
        if (!key)
            key = hot_key_by_id(id);
        if (!key) {
            key = W32Alloc(sizeof(*key));
            if (!key) {
                error = ERROR_OUTOFMEMORY;
                break;
            }
            key->Id = id;
            IME_HOT_KEY **link = &g_hot_keys;
            while (*link)
                link = &(*link)->Next;
            *link = key;
        }
        key->Modifiers = modifiers;
        key->Vk = vk;
        key->Layout = layout;
        result = TRUE;
        break;
    }
    case ISHK_CLEAR:
        while (g_hot_keys) {
            IME_HOT_KEY *key = g_hot_keys;
            g_hot_keys = key->Next;
            W32Free(key);
        }
        result = TRUE;
        break;
    }
    UserLeave();
    if (error)
        W32SetLastError(error);
    return result;
}

BOOL NTAPI NtUserGetImeHotKey(ULONG id, UINT *user_modifiers, UINT *user_vk, HKL *user_layout)
{
    UINT modifiers = 0, vk = 0;
    HKL layout = nullptr;
    ULONG error = 0;
    UserEnter();
    IME_HOT_KEY *key = hot_key_by_id(id);
    if (!key) {
        error = ERROR_HOTKEY_NOT_REGISTERED;
    } else if (!user_layout && key->Layout) {
        error = ERROR_INVALID_PARAMETER;
    } else {
        modifiers = key->Modifiers;
        vk = key->Vk;
        layout = key->Layout;
    }
    UserLeave();
    if (error) {
        W32SetLastError(error);
        return FALSE;
    }
    if (!NT_SUCCESS(MimeCopyToUser(user_modifiers, &modifiers, sizeof(modifiers))) ||
        !NT_SUCCESS(MimeCopyToUser(user_vk, &vk, sizeof(vk))) ||
        (user_layout && !NT_SUCCESS(MimeCopyToUser(user_layout, &layout, sizeof(layout))))) {
        W32SetLastError(ERROR_NOACCESS);
        return FALSE;
    }
    return TRUE;
}
