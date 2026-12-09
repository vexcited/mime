#include "iertutil_private.h"
#include "iertutil_tld.h"

/* a utf-8 name of the list against a name of the caller, by their code points. */
static int compare(const char *list, const WCHAR *name)
{
    const unsigned char *c = (const unsigned char *)list;
    for (;; name++) {
        DWORD point = *c;
        if (point >= 0xE0) {
            point = ((point & 0x0F) << 12) | ((c[1] & 0x3F) << 6) | (c[2] & 0x3F);
            c += 3;
        } else if (point >= 0xC0) {
            point = ((point & 0x1F) << 6) | (c[1] & 0x3F);
            c += 2;
        } else
            c++;
        if (point != *name)
            return point < *name ? -1 : 1;
        if (!point)
            return 0;
    }
}

static BOOL listed(const char *const *list, SIZE_T count, const WCHAR *name)
{
    SIZE_T low = 0, high = count;
    while (low < high) {
        SIZE_T middle = (low + high) / 2;
        int order = compare(list[middle], name);
        if (!order)
            return TRUE;
        if (order < 0)
            low = middle + 1;
        else
            high = middle;
    }
    return FALSE;
}

#define LISTED(list, name) listed(list, sizeof(list) / sizeof(list[0]), name)

/*
 * InternetIsSuffixTld: a name of one label is a suffix, and so is a listed one or one right under a wildcard of the
 * list, unless the list makes it an exception. names are matched as given, in the case they are in.
 */
HRESULT WINAPI IeInternetIsSuffixTld(const WCHAR *name, DWORD *suffix)
{
    if (suffix)
        *suffix = 0;
    if (!name || !*name || !suffix)
        return ERROR_INVALID_PARAMETER;
    const WCHAR *dot = wcschr(name, '.');
    BOOL result;
    if (!dot)
        result = TRUE;
    else if (LISTED(g_ie_tld_exceptions, name))
        result = FALSE;
    else
        result = LISTED(g_ie_tld_wildcards, dot + 1) || LISTED(g_ie_tld_rules, name);
    *suffix = result;
    return S_OK;
}
