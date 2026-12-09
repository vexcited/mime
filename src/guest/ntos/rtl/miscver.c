#include "misc.h"

NTSTATUS NTAPI ZwOpenKey(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes);
NTSTATUS NTAPI ZwQueryValueKey(HANDLE key, PUNICODE_STRING name, ULONG klass, PVOID info, ULONG length,
                               PULONG returned);

#ifndef REG_SZ
#define REG_SZ 1
#define REG_BINARY 3
#define REG_DWORD 4
#endif
#ifndef KEY_QUERY_VALUE
#define KEY_QUERY_VALUE 0x0001
#endif

#define VER_MINORVERSION 0x0000001u
#define VER_MAJORVERSION 0x0000002u
#define VER_BUILDNUMBER 0x0000004u
#define VER_PLATFORMID 0x0000008u
#define VER_SERVICEPACKMINOR 0x0000010u
#define VER_SERVICEPACKMAJOR 0x0000020u
#define VER_SUITENAME 0x0000040u
#define VER_PRODUCT_TYPE 0x0000080u

#define VER_EQUAL 1
#define VER_GREATER 2
#define VER_GREATER_EQUAL 3
#define VER_LESS 4
#define VER_LESS_EQUAL 5
#define VER_AND 6
#define VER_OR 7

#define VER_CONDITION_MASK_NEW (1ull << 63)

#ifndef STATUS_REVISION_MISMATCH
#define STATUS_REVISION_MISMATCH ((NTSTATUS)0xC0000059L)
#endif
#ifndef STATUS_UNSUCCESSFUL
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001L)
#endif

/* what windows answers for a ProductType it does not know. */
#define STATUS_PRODUCT_NAME_UNKNOWN ((NTSTATUS)0xC000090BL)
#define PRODUCT_UNLICENSED 0xABCDABCDu

/* each type bit owns three bits of the mask, the lowest bit first. */
static ULONG version_shift(ULONG type)
{
    ULONG n = 0;
    do {
        n++;
        type >>= 1;
    } while (type);
    return 3 * (n - 1);
}

ULONGLONG NTAPI VerSetConditionMask(ULONGLONG mask, ULONG type, UCHAR condition)
{
    if (!type)
        return 0;
    return mask | (ULONGLONG)(condition & 7) << version_shift(type) | VER_CONDITION_MASK_NEW;
}

static ULONG condition_of(ULONGLONG mask, ULONG type)
{
    return (ULONG)(mask >> version_shift(type)) & 7;
}

/* minor versions are compared as their decimal text, as windows does. */
static BOOLEAN version_compare(ULONG condition, LONG wanted, LONG current, BOOLEAN *equal, BOOLEAN as_text)
{
    if (as_text) {
        char a[20], b[20];
        mime_format(a, sizeof(a), "%d", wanted);
        mime_format(b, sizeof(b), "%d", current);
        ULONG i = 0;
        while (a[i] == b[i] && b[i])
            i++;
        wanted = 0;
        current = a[i] == b[i] ? 0 : (UCHAR)b[i] < (UCHAR)a[i] ? -1 : 1;
    }
    *equal = wanted == current;
    switch (condition) {
    case VER_EQUAL:
        return current == wanted;
    case VER_GREATER:
        return current > wanted;
    case VER_GREATER_EQUAL:
        return current >= wanted;
    case VER_LESS:
        return current < wanted;
    case VER_LESS_EQUAL:
        return current <= wanted;
    default:
        return FALSE;
    }
}

/*
 * the condition of the major version carries on to the minor version and the service packs unless it is VER_EQUAL,
 * and a difference in a more significant part decides without looking at the less significant ones.
 */
NTSTATUS NTAPI RtlVerifyVersionInfo(PRTL_OSVERSIONINFOEXW info, ULONG type, ULONGLONG mask)
{
    if (!type)
        return STATUS_INVALID_PARAMETER;
    RTL_OSVERSIONINFOEXW current = {};
    current.dwOSVersionInfoSize = sizeof(current);
    NTSTATUS status = RtlGetVersion(&current);
    if (!NT_SUCCESS(status))
        return status;
    BOOLEAN new_style = (mask & VER_CONDITION_MASK_NEW) != 0;

    if ((type & VER_SUITENAME) && info->wSuiteMask) {
        BOOLEAN any = FALSE;
        for (ULONG i = 0; i < 16; i++) {
            USHORT bit = (USHORT)(1u << i);
            if (!(info->wSuiteMask & bit))
                continue;
            if (!new_style)
                return STATUS_INVALID_PARAMETER;
            ULONG condition = condition_of(mask, VER_SUITENAME);
            if (condition == VER_AND) {
                if (!(current.wSuiteMask & bit))
                    return STATUS_REVISION_MISMATCH;
            } else if (condition == VER_OR) {
                if (current.wSuiteMask & bit)
                    any = TRUE;
            } else {
                return STATUS_INVALID_PARAMETER;
            }
        }
        if (condition_of(mask, VER_SUITENAME) == VER_OR && !any)
            return STATUS_REVISION_MISMATCH;
    }

    BOOLEAN equal = TRUE;
    ULONG condition = VER_EQUAL;
    if (type & VER_MAJORVERSION) {
        condition = new_style ? condition_of(mask, VER_MAJORVERSION) : (UCHAR)(mask >> 4);
        LONG wanted = (LONG)info->dwMajorVersion, have = (LONG)current.dwMajorVersion;
        equal = wanted == have;
        BOOLEAN pass;
        switch (condition) {
        case VER_EQUAL:
            pass = equal;
            break;
        case VER_GREATER:
            pass = have > wanted;
            break;
        case VER_GREATER_EQUAL:
            pass = have >= wanted;
            break;
        case VER_LESS:
            pass = have < wanted;
            break;
        case VER_LESS_EQUAL:
            pass = have <= wanted;
            break;
        default:
            pass = FALSE;
            break;
        }
        if (!equal) {
            if (!pass)
                return STATUS_REVISION_MISMATCH;
            goto rest;
        }
    }

    if (type & VER_MINORVERSION) {
        if (condition == VER_EQUAL)
            condition = new_style ? condition_of(mask, VER_MINORVERSION) : (UCHAR)(mask >> 2);
        if (!version_compare(condition, (LONG)info->dwMinorVersion, (LONG)current.dwMinorVersion, &equal, TRUE)) {
            if (!equal)
                return STATUS_REVISION_MISMATCH;
        } else if (!equal) {
            goto rest;
        }
    }

    if (type & VER_SERVICEPACKMAJOR) {
        if (condition == VER_EQUAL)
            condition = new_style ? condition_of(mask, VER_SERVICEPACKMAJOR) : 0;
        if (!version_compare(condition, info->wServicePackMajor, current.wServicePackMajor, &equal, FALSE)) {
            if (!equal)
                return STATUS_REVISION_MISMATCH;
        } else if (!equal) {
            goto rest;
        }
    }

    if (type & VER_SERVICEPACKMINOR) {
        if (condition == VER_EQUAL)
            condition = new_style ? condition_of(mask, VER_SERVICEPACKMINOR) : 0;
        if (!version_compare(condition, info->wServicePackMinor, current.wServicePackMinor, &equal, TRUE))
            return STATUS_REVISION_MISMATCH;
    }

rest:
    if (type & VER_BUILDNUMBER) {
        ULONG c = new_style ? condition_of(mask, VER_BUILDNUMBER) : (UCHAR)(mask >> 16);
        if (!version_compare(c, (LONG)info->dwBuildNumber, (LONG)current.dwBuildNumber, &equal, FALSE))
            return STATUS_REVISION_MISMATCH;
    }
    if (type & VER_PLATFORMID) {
        ULONG c = new_style ? condition_of(mask, VER_PLATFORMID) : 0;
        if (!version_compare(c, (LONG)info->dwPlatformId, (LONG)current.dwPlatformId, &equal, FALSE))
            return STATUS_REVISION_MISMATCH;
    }
    if (type & VER_PRODUCT_TYPE) {
        ULONG c = new_style ? condition_of(mask, VER_PRODUCT_TYPE) : 0;
        UCHAR wanted = info->wProductType, have = current.wProductType;
        BOOLEAN pass;
        switch (c) {
        case VER_EQUAL:
            pass = have == wanted;
            break;
        case VER_GREATER:
            pass = have > wanted;
            break;
        case VER_GREATER_EQUAL:
            pass = have >= wanted;
            break;
        case VER_LESS:
            pass = have < wanted;
            break;
        case VER_LESS_EQUAL:
            pass = have <= wanted;
            break;
        default:
            pass = FALSE;
            break;
        }
        if (!pass)
            return STATUS_REVISION_MISMATCH;
    }
    return STATUS_SUCCESS;
}

/* what the kernel reads before the shared page knows the product: ProductType of ProductOptions. */
static NTSTATUS product_type_from_registry(NT_PRODUCT_TYPE *type)
{
    UNICODE_STRING path =
            RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Control\\ProductOptions");
    UNICODE_STRING value = RTL_CONSTANT_STRING(L"ProductType");
    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE key = nullptr;
    NTSTATUS status = ZwOpenKey(&key, KEY_QUERY_VALUE, &attributes);
    if (NT_SUCCESS(status)) {
        struct {
            ULONG TitleIndex;
            ULONG Type;
            ULONG DataLength;
            WCHAR Data[12];
        } info;
        ULONG returned = 0;
        status = ZwQueryValueKey(key, &value, 2, &info, sizeof(info), &returned);
        if (NT_SUCCESS(status)) {
            static const struct {
                PCWSTR Name;
                NT_PRODUCT_TYPE Type;
            } names[] = {{L"WinNt", NtProductWinNt}, {L"LanmanNt", NtProductLanManNt}, {L"ServerNt", NtProductServer}};
            status = STATUS_PRODUCT_NAME_UNKNOWN;
            if (info.Type == REG_SZ && info.DataLength >= sizeof(WCHAR)) {
                UNICODE_STRING text = {(USHORT)(info.DataLength - sizeof(WCHAR)), (USHORT)info.DataLength, info.Data};
                for (ULONG i = 0; i < RTL_NUMBER_OF(names); i++) {
                    UNICODE_STRING name;
                    RtlInitUnicodeString(&name, names[i].Name);
                    if (RtlEqualUnicodeString(&text, &name, TRUE)) {
                        *type = names[i].Type;
                        status = STATUS_SUCCESS;
                        break;
                    }
                }
            }
        }
    }
    if (key)
        ZwClose(key);
    return status;
}

BOOLEAN NTAPI RtlGetNtProductType(NT_PRODUCT_TYPE *type)
{
    if (SharedUserData->ProductTypeIsValid) {
        *type = SharedUserData->NtProductType;
        return TRUE;
    }
    if (KeGetCurrentIrql() <= APC_LEVEL && NT_SUCCESS(product_type_from_registry(type)))
        return TRUE;
    *type = NtProductWinNt;
    return FALSE;
}

ULONG NTAPI RtlGetSuiteMask(void)
{
    return SharedUserData->SuiteMask;
}

static LONG compare_versions(const ULONG *a, const ULONG *b)
{
    for (ULONG i = 0; i < 4; i++) {
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    }
    return 0;
}

/*
 * the edition of the product policy for a version of 6.0 or later: Kernel-ProductInfo, or the last entry of
 * Kernel-ProductInfoLegacyMapping whose version is above the one asked for. records of that list are the four parts
 * of a version and the edition.
 */
BOOLEAN NTAPI RtlGetProductInfo(ULONG major, ULONG minor, ULONG sp_major, ULONG sp_minor, PULONG product)
{
    if (!product)
        return FALSE;
    *product = 0;
    const ULONG asked[4] = {major, minor, sp_major, sp_minor};
    static const ULONG vista[4] = {6, 0, 0, 0};
    if (compare_versions(asked, vista) < 0)
        return FALSE;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"Kernel-ProductInfo");
    ULONG kind = 0, size = 0;
    const void *data = nullptr;
    if (!ExQueryLicenseValue(&name, &kind, &data, &size) || kind != REG_DWORD || size != sizeof(ULONG)) {
        *product = PRODUCT_UNLICENSED;
        return TRUE;
    }
    ULONG edition = *(const ULONG *)data;
    UNICODE_STRING legacy = RTL_CONSTANT_STRING(L"Kernel-ProductInfoLegacyMapping");
    if (!ExQueryLicenseValue(&legacy, &kind, &data, &size) || size > 200) {
        *product = edition;
        return TRUE;
    }
    if (kind != REG_BINARY || size < 20 || size % 20)
        return FALSE;
    ULONG mapped = 0;
    const ULONG *record = data;
    for (ULONG i = 0; i < size / 20; i++, record += 5) {
        if (compare_versions(asked, record) < 0)
            mapped = record[4];
    }
    *product = mapped ? mapped : edition;
    return TRUE;
}

/* NTDDI_WIN10_* and older, with no service pack part: the newest this kernel answers for is 0x0A000010. */
BOOLEAN NTAPI RtlIsNtDdiVersionAvailable(ULONG version)
{
    return (USHORT)version == 0 && version <= 0x0A000010u;
}

BOOLEAN NTAPI RtlIsServicePackVersionInstalled(ULONG version)
{
    return (version & 0xFFFF0000u) == 0x0A000000u && (version & 0xFF00u) == 0;
}
