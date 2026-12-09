#ifndef MIME_NTOS_RTL_SYSTEM_H
#define MIME_NTOS_RTL_SYSTEM_H

#include "../ntos.h"
#include <mime/ntrtlsec.h>

#ifndef KEY_QUERY_VALUE
#define KEY_QUERY_VALUE 0x0001
#endif
#define RTLP_TOKEN_USER 1

#ifndef STATUS_DATA_OVERRUN
#define STATUS_DATA_OVERRUN ((NTSTATUS)0xC000003CL)
#endif

#ifndef REG_NONE
#define REG_NONE 0
#endif
#ifndef REG_SZ
#define REG_SZ 1
#endif
#ifndef REG_EXPAND_SZ
#define REG_EXPAND_SZ 2
#endif
#ifndef REG_BINARY
#define REG_BINARY 3
#endif
#ifndef REG_DWORD
#define REG_DWORD 4
#endif
#ifndef REG_MULTI_SZ
#define REG_MULTI_SZ 7
#endif
#ifndef REG_QWORD
#define REG_QWORD 11
#endif

#define SYSTEM_STRING_TAG KI_TAG('S', 't', 'r', 'g')

/* the nt services the routines call run as the zw forms do, with the kernel as the previous mode. */
#define SYSTEM_KERNEL_CALL(call)                                                                                    \
    ({                                                                                                             \
        PKTHREAD thread_ = KiCurrentThread();                                                                      \
        KPROCESSOR_MODE mode_ = thread_->PreviousMode;                                                             \
        thread_->PreviousMode = KernelMode;                                                                        \
        NTSTATUS status_ = (call);                                                                                 \
        thread_->PreviousMode = mode_;                                                                             \
        status_;                                                                                                   \
    })

/* of the strings group. */
NTSTATUS NTAPI RtlConvertSidToUnicodeString(PUNICODE_STRING string, PSID sid, BOOLEAN allocate);

NTSTATUS NTAPI RtlFormatCurrentUserKeyPath(PUNICODE_STRING path);

#endif
