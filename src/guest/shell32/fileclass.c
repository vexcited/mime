#include "shell32_private.h"

WINBASEAPI HRESULT WINAPI AssocGetPerceivedType(LPCWSTR extension, int *type, DWORD *flags, LPWSTR *name);

enum {
    CLASS_NEVER_SHOWS = 1,
    CLASS_ALWAYS_SHOWS = 2,
};

static BOOL has_value(HKEY key, LPCWSTR value)
{
    return !RegQueryValueExW(key, value, nullptr, nullptr, nullptr, nullptr);
}

/* mime's classes root is the machine's alone, so the classes of the user are asked beside it. */
static BOOL class_flags(LPCWSTR name, DWORD *flags)
{
    WCHAR path[MAX_PATH + 32];
    HKEY keys[2];
    UINT count = 0;
    if (wcslen(name) >= MAX_PATH)
        return FALSE;
    _snwprintf(path, RTL_NUMBER_OF(path), L"Software\\Classes\\%ls", name);
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_QUERY_VALUE, &keys[count]))
        count++;
    if (!RegOpenKeyExW(HKEY_CLASSES_ROOT, name, 0, KEY_QUERY_VALUE, &keys[count]))
        count++;
    for (UINT i = 0; i < count; i++) {
        if (has_value(keys[i], L"NeverShowExt"))
            *flags |= CLASS_NEVER_SHOWS;
        if (has_value(keys[i], L"AlwaysShowExt"))
            *flags |= CLASS_ALWAYS_SHOWS;
        RegCloseKey(keys[i]);
    }
    return count != 0;
}

static BOOL read_text(HKEY root, LPCWSTR path, LPCWSTR value, LPWSTR text)
{
    DWORD bytes = MAX_PATH * sizeof(WCHAR);
    return !RegGetValueW(root, path, value, RRF_RT_REG_SZ, nullptr, text, &bytes) && text[0];
}

/* the class an extension names, the choice of the user before the default value of its key. */
static BOOL named_class(LPCWSTR extension, DWORD *flags)
{
    WCHAR path[MAX_PATH + 96], name[MAX_PATH];
    _snwprintf(path, RTL_NUMBER_OF(path),
               L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\%ls\\UserChoice", extension);
    if (read_text(HKEY_CURRENT_USER, path, L"ProgId", name) && class_flags(name, flags))
        return TRUE;
    _snwprintf(path, RTL_NUMBER_OF(path), L"Software\\Classes\\%ls", extension);
    if (!read_text(HKEY_CURRENT_USER, path, nullptr, name) && !read_text(HKEY_CLASSES_ROOT, extension, nullptr, name))
        return FALSE;
    return class_flags(name, flags);
}

/*
 * measured on windows 11. the class the extension names decides alone, and its CurVer is not followed. with no such
 * class the key of the extension and the Unknown class decide, which is how an unknown type shows its extension. the
 * SystemFileAssociations keys of the extension and of its perceived type count in both cases. NeverShowExt wins over
 * AlwaysShowExt, and both win over the setting of the user.
 */
static BOOL shows_extension(LPCWSTR extension)
{
    WCHAR path[MAX_PATH + 32];
    DWORD flags = 0;
    if (wcslen(extension) >= MAX_PATH)
        return TRUE;
    if (!named_class(extension, &flags)) {
        class_flags(extension, &flags);
        class_flags(L"Unknown", &flags);
    }
    _snwprintf(path, RTL_NUMBER_OF(path), L"SystemFileAssociations\\%ls", extension);
    class_flags(path, &flags);
    int type;
    DWORD perceived;
    LPWSTR kind = nullptr;
    if (SUCCEEDED(AssocGetPerceivedType(extension, &type, &perceived, &kind)) && kind && wcslen(kind) < MAX_PATH) {
        _snwprintf(path, RTL_NUMBER_OF(path), L"SystemFileAssociations\\%ls", kind);
        class_flags(path, &flags);
    }
    ShFree(kind);
    if (flags & CLASS_NEVER_SHOWS)
        return FALSE;
    return (flags & CLASS_ALWAYS_SHOWS) || ShShowExtensions();
}

/* cuts the extension off the name of a file when its display name does not show it.
   a name that is all extension keeps it. */
void ShDisplayFileName(LPWSTR name)
{
    LPWSTR dot = wcsrchr(name, L'.');
    if (!dot || dot == name || !dot[1] || wcschr(dot, L' '))
        return;
    if (!shows_extension(dot))
        *dot = 0;
}
