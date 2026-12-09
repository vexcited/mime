#include "kernelbase_private.h"

ULONG_PTR NTAPI MimeMissingKb(ULONG id)
{
    return 0xC0000002;
}
