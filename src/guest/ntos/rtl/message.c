#include "../ntos.h"
#include <stdarg.h>

/*
 * a message of a message table formatted as FormatMessage does it: %1 to %99 with an optional !printf format!, the
 * escapes %n %r %t %b %0 and %% and the rest, and lines wrapped at a width. arguments are a va_list or an array; ansi
 * ones turn %s and %c into their h forms. with the inserts ignored they are copied as they were written.
 */
#define MAX_ARGUMENTS 200

static BOOLEAN blank(WCHAR c)
{
    return c == L' ' || c == L'\t';
}

static NTSTATUS format_message(PCWSTR format, ULONG width, BOOLEAN ignore_inserts, BOOLEAN ansi, BOOLEAN array,
                              va_list *arguments, PWSTR buffer, ULONG length, PULONG returned)
{
    PWSTR out = buffer;
    LONG room = length / sizeof(WCHAR);
    ULONG_PTR cache[MAX_ARGUMENTS];
    ULONG fetched = 0;
    ULONG_PTR *list = (ULONG_PTR *)arguments;
    ULONG column = 0;
    PWSTR space = nullptr;
    for (;;) {
        WCHAR c = *format;
        if (!c)
            break;
        format++;
        PWSTR start = nullptr;
        if (c != L'%') {
            if (c == L'\r' || c == L'\n') {
                if ((c == L'\r' && *format == L'\n') || (c == L'\n' && *format == L'\r'))
                    format++;
                if (!width) {
                    room -= 2;
                    if (room < 0)
                        return STATUS_BUFFER_OVERFLOW;
                    *out++ = L'\r';
                    *out++ = L'\n';
                    column = 0;
                    space = nullptr;
                    continue;
                }
                c = L' ';
            }
            if (--room < 0)
                return STATUS_BUFFER_OVERFLOW;
            if (c == L' ')
                space = out;
            *out++ = c;
            column++;
        } else {
            WCHAR next = *format;
            start = out;
            if (next >= L'1' && next <= L'9') {
                ULONG number = 0;
                for (int i = 0; i < 2 && *format >= L'0' && *format <= L'9'; i++)
                    number = number * 10 + (ULONG)(*format++ - L'0');
                if (*format >= L'0' && *format <= L'9')
                    return STATUS_INVALID_PARAMETER;
                WCHAR spec[32] = L"%";
                ULONG stars = 0, at = 1;
                BOOLEAN plain = TRUE;
                if (*format == L'!') {
                    plain = FALSE;
                    const WCHAR *p = format + 1;
                    for (; *p != L'!'; p++) {
                        if (!*p || at >= RTL_NUMBER_OF(spec) - 2)
                            return STATUS_INVALID_PARAMETER;
                        if (*p == L'*' && stars++ > 1)
                            return STATUS_INVALID_PARAMETER;
                        spec[at++] = *p;
                    }
                    spec[at] = 0;
                    format = p + 1;
                } else {
                    spec[1] = L's';
                    spec[2] = 0;
                    at = 2;
                }
                int n;
                if (ignore_inserts) {
                    if (plain || !wcscmp(spec, L"%s"))
                        n = _snwprintf(out, room, L"%%%u", number);
                    else
                        n = _snwprintf(out, room, L"%%%u!%s!", number, spec + 1);
                } else {
                    ULONG index = number - 1;
                    if (!arguments || stars + index >= MAX_ARGUMENTS)
                        return STATUS_INVALID_PARAMETER;
                    if (ansi) {
                        WCHAR last = spec[at - 1], before = at >= 2 ? spec[at - 2] : 0;
                        BOOLEAN sized = before == L'h' || before == L'l' || before == L'w';
                        if ((last == L'c' || last == L's') && !sized && at + 1 < RTL_NUMBER_OF(spec)) {
                            spec[at - 1] = L'h';
                            spec[at] = last;
                            spec[at + 1] = 0;
                        } else if (last == L'S') {
                            spec[at - 1] = L's';
                        } else if (last == L'C') {
                            spec[at - 1] = L'c';
                        }
                    }
                    while (fetched <= index) {
                        if (array)
                            cache[fetched++] = *list++;
                        else
                            cache[fetched++] = va_arg(*arguments, ULONG_PTR);
                    }
                    ULONG_PTR extra[2] = {};
                    for (ULONG s = 0; s < stars; s++) {
                        ULONG_PTR v = array ? *list++ : va_arg(*arguments, ULONG_PTR);
                        if (fetched < MAX_ARGUMENTS)
                            cache[fetched++] = v;
                        extra[s] = v;
                    }
                    n = _snwprintf(out, room, spec, cache[index], extra[0], extra[1]);
                }
                if (n < 0 || n >= room)
                    return STATUS_BUFFER_OVERFLOW;
                out += n;
                room -= n;
            } else if (next == L'0') {
                break;
            } else if (!next) {
                return STATUS_INVALID_PARAMETER;
            } else if (next == L'r' || next == L'n') {
                room -= next == L'n' ? 2 : 1;
                if (room < 0)
                    return STATUS_BUFFER_OVERFLOW;
                *out++ = L'\r';
                if (next == L'n')
                    *out++ = L'\n';
                format++;
                column = 0;
                space = nullptr;
                continue;
            } else {
                if (next == L't') {
                    if (--room < 0)
                        return STATUS_BUFFER_OVERFLOW;
                    column = column & 7 ? (column + 7) & ~7u : column + 8;
                    space = out;
                    *out = L'\t';
                } else if (next == L'b') {
                    if (--room < 0)
                        return STATUS_BUFFER_OVERFLOW;
                    space = out;
                    *out = L' ';
                } else if (ignore_inserts) {
                    room -= 2;
                    if (room < 0)
                        return STATUS_BUFFER_OVERFLOW;
                    *out++ = L'%';
                    *out = next;
                } else {
                    if (--room < 0)
                        return STATUS_BUFFER_OVERFLOW;
                    *out = next;
                }
                out++;
                format++;
            }
            column += (ULONG)(out - start);
        }
        /* past the width the line breaks at its last blank, the blanks around it dropped, or where it is. */
        if (width - 1 <= 0xFFFFFFFDu && column >= width) {
            if (space) {
                PWSTR after = space;
                while (after != out && blank(*after))
                    after++;
                while (space > buffer && blank(space[-1]))
                    space--;
                LONG dropped = (LONG)(after - space);
                if (dropped == 1) {
                    if (--room < 0)
                        return STATUS_BUFFER_OVERFLOW;
                } else if (dropped > 2) {
                    room += dropped - 2;
                }
                ULONG rest = (ULONG)(out - after);
                memmove(space + 2, after, rest * sizeof(WCHAR));
                space[0] = L'\r';
                space[1] = L'\n';
                out = space + 2 + rest;
                column = rest;
            } else {
                room -= 2;
                if (room < 0)
                    return STATUS_BUFFER_OVERFLOW;
                *out++ = L'\r';
                *out++ = L'\n';
                column = 0;
            }
            space = nullptr;
        }
    }
    if (room < 1)
        return STATUS_BUFFER_OVERFLOW;
    *out = 0;
    if (returned)
        *returned = (ULONG)((out - buffer + 1) * sizeof(WCHAR));
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI RtlFormatMessage(PCWSTR format, ULONG width, BOOLEAN ignore_inserts, BOOLEAN ansi, BOOLEAN array,
                                va_list *arguments, PWSTR buffer, ULONG length, PULONG returned)
{
    return format_message(format, width, ignore_inserts, ansi, array, arguments, buffer, length, returned);
}
