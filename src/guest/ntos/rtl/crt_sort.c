#include "crt.h"

/*
 * the c runtime quicksort of the kernel: median of three, a selection sort under nine elements, and an explicit
 * stack that always takes the larger side, so at most 62 entries.
 */
typedef int(__cdecl *COMPARE_S)(void *context, const void *a, const void *b);

#define SORT_CUTOFF 8
#define SORT_STACK (8 * sizeof(void *) - 2)

static void swap_items(char *a, char *b, size_t width)
{
    if (a == b)
        return;
    while (width--) {
        char t = *a;
        *a++ = *b;
        *b++ = t;
    }
}

static void short_sort(char *lo, char *hi, size_t width, COMPARE_S compare, void *context)
{
    while (hi > lo) {
        char *max = lo;
        for (char *p = lo + width; p <= hi; p += width)
            if (compare(context, p, max) > 0)
                max = p;
        swap_items(max, hi, width);
        hi -= width;
    }
}

void __cdecl qsort_s(void *base, size_t count, size_t width, COMPARE_S compare, void *context)
{
    char *lostk[SORT_STACK], *histk[SORT_STACK];
    if ((!base && count) || !width || !compare)
        return;
    if (count < 2)
        return;
    int top = 0;
    char *lo = base, *hi = (char *)base + width * (count - 1);
    for (;;) {
        size_t size = (size_t)(hi - lo) / width + 1;
        if (size <= SORT_CUTOFF) {
            short_sort(lo, hi, width, compare, context);
        } else {
            char *mid = lo + size / 2 * width;
            if (compare(context, lo, mid) > 0)
                swap_items(lo, mid, width);
            if (compare(context, lo, hi) > 0)
                swap_items(lo, hi, width);
            if (compare(context, mid, hi) > 0)
                swap_items(mid, hi, width);
            char *loguy = lo, *higuy = hi;
            for (;;) {
                if (mid > loguy) {
                    do
                        loguy += width;
                    while (loguy < mid && compare(context, loguy, mid) <= 0);
                }
                if (mid <= loguy) {
                    do
                        loguy += width;
                    while (loguy <= hi && compare(context, loguy, mid) <= 0);
                }
                do
                    higuy -= width;
                while (higuy > mid && compare(context, higuy, mid) > 0);
                if (higuy < loguy)
                    break;
                swap_items(loguy, higuy, width);
                if (mid == higuy)
                    mid = loguy;
            }
            higuy += width;
            if (mid < higuy) {
                do
                    higuy -= width;
                while (higuy > mid && compare(context, higuy, mid) == 0);
            }
            if (mid >= higuy) {
                do
                    higuy -= width;
                while (higuy > lo && compare(context, higuy, mid) == 0);
            }
            if (higuy - lo >= hi - loguy) {
                if (lo < higuy) {
                    lostk[top] = lo;
                    histk[top++] = higuy;
                }
                if (loguy < hi) {
                    lo = loguy;
                    continue;
                }
            } else {
                if (loguy < hi) {
                    lostk[top] = loguy;
                    histk[top++] = hi;
                }
                if (lo < higuy) {
                    hi = higuy;
                    continue;
                }
            }
        }
        if (--top < 0)
            return;
        lo = lostk[top];
        hi = histk[top];
    }
}

void *__cdecl bsearch_s(const void *key, const void *base, size_t count, size_t width, COMPARE_S compare,
                        void *context)
{
    if ((!base && count) || !width || !compare)
        return nullptr;
    const char *lo = base;
    while (count) {
        size_t half = count / 2;
        if (!half)
            return compare(context, key, lo) ? nullptr : (void *)lo;
        size_t step = count & 1 ? half : half - 1;
        const char *mid = lo + step * width;
        int order = compare(context, key, mid);
        if (!order)
            return (void *)mid;
        if (order < 0) {
            count = step;
        } else {
            lo = mid + width;
            count = half;
        }
    }
    return nullptr;
}
