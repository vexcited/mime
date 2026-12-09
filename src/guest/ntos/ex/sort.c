#include "../ntos.h"

/* the c runtime sort and search of ntoskrnl, which drivers import. a heap sort, so no input deepens the stack. */
typedef int(__cdecl *COMPARE)(const void *a, const void *b);

static void swap_bytes(PUCHAR a, PUCHAR b, SIZE_T width)
{
    while (width--) {
        UCHAR t = *a;
        *a++ = *b;
        *b++ = t;
    }
}

static void sift_down(PUCHAR base, SIZE_T root, SIZE_T count, SIZE_T width, COMPARE compare)
{
    for (;;) {
        SIZE_T child = root * 2 + 1;
        if (child >= count)
            return;
        if (child + 1 < count && compare(base + child * width, base + (child + 1) * width) < 0)
            child++;
        if (compare(base + root * width, base + child * width) >= 0)
            return;
        swap_bytes(base + root * width, base + child * width, width);
        root = child;
    }
}

void __cdecl qsort(void *base, SIZE_T count, SIZE_T width, COMPARE compare)
{
    if (count < 2 || !width)
        return;
    PUCHAR b = base;
    for (SIZE_T i = count / 2; i-- > 0;)
        sift_down(b, i, count, width, compare);
    for (SIZE_T end = count - 1; end > 0; end--) {
        swap_bytes(b, b + end * width, width);
        sift_down(b, 0, end, width, compare);
    }
}

void *__cdecl bsearch(const void *key, const void *base, SIZE_T count, SIZE_T width, COMPARE compare)
{
    const UCHAR *b = base;
    SIZE_T low = 0, high = count;
    while (low < high) {
        SIZE_T mid = low + (high - low) / 2;
        int order = compare(key, b + mid * width);
        if (!order)
            return (void *)(b + mid * width);
        if (order < 0)
            high = mid;
        else
            low = mid + 1;
    }
    return nullptr;
}
