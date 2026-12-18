#include <mime/ddk.h>
#include <mime/afd.h>
#include "rtl.h"

#define WSK_TAG 'ksWM'

#define WSK_AF_UNSPEC 0
#define WSK_AF_INET 2
#define WSK_AF_INET6 23

#define WSK_SOCK_STREAM 1
#define WSK_SOCK_DGRAM 2

#define WSK_FLAG_BASIC_SOCKET 0x00000000u
#define WSK_FLAG_LISTEN_SOCKET 0x00000001u
#define WSK_FLAG_CONNECTION_SOCKET 0x00000002u
#define WSK_FLAG_DATAGRAM_SOCKET 0x00000004u
#define WSK_FLAG_STREAM_SOCKET 0x00000008u

#define WSK_FLAG_WAITALL 0x00000002u
#define WSK_FLAG_ABORTIVE 0x00000001u

#define WSK_MSG_WAITALL 0x0008u

#define WSK_SOL_SOCKET 0xFFFFu
#define WSK_IPPROTO_TCP 6u
#define WSK_SO_REUSEADDR 0x0004u
#define WSK_SO_KEEPALIVE 0x0008u
#define WSK_SO_BROADCAST 0x0020u
#define WSK_SO_SNDBUF 0x1001u
#define WSK_SO_RCVBUF 0x1002u
#define WSK_SO_ERROR 0x1007u
#define WSK_TCP_NODELAY 0x0001u

#define WSK_WORKERS 16
#define WSK_STATUS_CONNECTION_RESET ((NTSTATUS)0xC000020DL)
#define WSK_NORMAL_PAGE_PRIORITY 16

typedef struct _WSK_CLIENT_DISPATCH {
    USHORT Version;
    USHORT Reserved;
    PVOID WskClientEvent;
} WSK_CLIENT_DISPATCH, *PWSK_CLIENT_DISPATCH;

typedef struct _WSK_CLIENT_NPI {
    PVOID ClientContext;
    const WSK_CLIENT_DISPATCH *Dispatch;
} WSK_CLIENT_NPI, *PWSK_CLIENT_NPI;

typedef struct _WSK_REGISTRATION {
    ULONG64 ReservedRegistrationState;
    PVOID ReservedRegistrationContext;
    KSPIN_LOCK ReservedRegistrationLock;
} WSK_REGISTRATION, *PWSK_REGISTRATION;

typedef struct _WSK_SOCKET {
    const void *Dispatch;
} WSK_SOCKET, *PWSK_SOCKET;

typedef struct _WSK_BUF {
    PMDL Mdl;
    ULONG Offset;
    ULONG Pad;
    SIZE_T Length;
} WSK_BUF, *PWSK_BUF;

typedef struct _WSK_ADDRINFOEXW {
    int ai_flags;
    int ai_family;
    int ai_socktype;
    int ai_protocol;
    SIZE_T ai_addrlen;
    PWSTR ai_canonname;
    PVOID ai_addr;
    PVOID ai_blob;
    SIZE_T ai_bloblen;
    PVOID ai_provider;
    struct _WSK_ADDRINFOEXW *ai_next;
} WSK_ADDRINFOEXW, *PWSK_ADDRINFOEXW;

typedef struct _WSK_PROVIDER_DISPATCH {
    USHORT Version;
    USHORT Reserved;
    ULONG Pad;
    NTSTATUS(NTAPI *WskSocket)(PVOID client, USHORT family, USHORT type, ULONG protocol, ULONG flags,
                               PVOID socket_ctx, const void *dispatch, PEPROCESS owning_proc,
                               PETHREAD owning_thread, PVOID sd, PIRP irp);
    NTSTATUS(NTAPI *WskSocketConnect)(PVOID client, USHORT type, ULONG protocol, PVOID local_addr,
                                      PVOID remote_addr, ULONG flags, PVOID socket_ctx, const void *dispatch,
                                      PEPROCESS owning_proc, PETHREAD owning_thread, PVOID sd,
                                      PIRP irp);
    NTSTATUS(NTAPI *WskControlClient)(PVOID client, ULONG code, SIZE_T in_size, PVOID in_buf, SIZE_T out_size,
                                      PVOID out_buf, SIZE_T *out_returned, PIRP irp);
    NTSTATUS(NTAPI *WskGetAddressInfo)(PVOID client, PUNICODE_STRING node_name, PUNICODE_STRING service_name,
                                       ULONG name_space, const GUID *provider, PWSK_ADDRINFOEXW hints,
                                       PWSK_ADDRINFOEXW *result, PEPROCESS owning_proc, PETHREAD owning_thread,
                                       PIRP irp);
    void(NTAPI *WskFreeAddressInfo)(PVOID client, PWSK_ADDRINFOEXW addr_info);
    NTSTATUS(NTAPI *WskGetNameInfo)(PVOID client, PVOID sock_addr, ULONG sock_addr_len, PUNICODE_STRING node_name,
                                    PUNICODE_STRING service_name, ULONG flags, PEPROCESS owning_proc,
                                    PETHREAD owning_thread, PIRP irp);
} WSK_PROVIDER_DISPATCH, *PWSK_PROVIDER_DISPATCH;

typedef struct _WSK_PROVIDER_NPI {
    PVOID Client;
    const WSK_PROVIDER_DISPATCH *Dispatch;
} WSK_PROVIDER_NPI, *PWSK_PROVIDER_NPI;

typedef struct _WSK_PROVIDER_BASIC_DISPATCH {
    NTSTATUS(NTAPI *WskControlSocket)(PWSK_SOCKET sock, ULONG req_type, ULONG code, ULONG level, SIZE_T in_size,
                                      PVOID in_buf, SIZE_T out_size, PVOID out_buf, SIZE_T *out_returned, PIRP irp);
    NTSTATUS(NTAPI *WskCloseSocket)(PWSK_SOCKET sock, PIRP irp);
} WSK_PROVIDER_BASIC_DISPATCH;

typedef struct _WSK_PROVIDER_LISTEN_DISPATCH {
    WSK_PROVIDER_BASIC_DISPATCH Basic;
    NTSTATUS(NTAPI *WskBind)(PWSK_SOCKET sock, PVOID local_addr, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskAccept)(PWSK_SOCKET listen_sock, ULONG flags, PVOID accept_ctx, const void *accept_dispatch,
                               PVOID local_addr, PVOID remote_addr, PIRP irp);
    NTSTATUS(NTAPI *WskInspectComplete)(PWSK_SOCKET listen_sock, PVOID inspect_id, ULONG action, PIRP irp);
    NTSTATUS(NTAPI *WskGetLocalAddress)(PWSK_SOCKET sock, PVOID local_addr, PIRP irp);
} WSK_PROVIDER_LISTEN_DISPATCH;

typedef struct _WSK_PROVIDER_STREAM_DISPATCH {
    WSK_PROVIDER_BASIC_DISPATCH Basic;
    NTSTATUS(NTAPI *WskBind)(PWSK_SOCKET sock, PVOID local_addr, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskAccept)(PWSK_SOCKET listen_sock, ULONG flags, PVOID accept_ctx, const void *accept_dispatch,
                               PVOID local_addr, PVOID remote_addr, PIRP irp);
    NTSTATUS(NTAPI *WskConnect)(PWSK_SOCKET sock, PVOID remote_addr, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskListen)(PWSK_SOCKET sock, PIRP irp);
    NTSTATUS(NTAPI *WskSend)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskReceive)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskDisconnect)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskRelease)(PWSK_SOCKET sock, PVOID data_ind);
    NTSTATUS(NTAPI *WskGetLocalAddress)(PWSK_SOCKET sock, PVOID local_addr, PIRP irp);
    NTSTATUS(NTAPI *WskGetRemoteAddress)(PWSK_SOCKET sock, PVOID remote_addr, PIRP irp);
    NTSTATUS(NTAPI *WskConnectEx)(PWSK_SOCKET sock, PVOID remote_addr, PWSK_BUF buf, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskSendEx)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, ULONG ctrl_len, PVOID ctrl_buf, PIRP irp);
    NTSTATUS(NTAPI *WskReceiveEx)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PULONG ctrl_len, PVOID ctrl_buf,
                                  PULONG ctrl_flags, PIRP irp);
} WSK_PROVIDER_STREAM_DISPATCH;

typedef struct _WSK_PROVIDER_CONNECTION_DISPATCH {
    WSK_PROVIDER_BASIC_DISPATCH Basic;
    NTSTATUS(NTAPI *WskBind)(PWSK_SOCKET sock, PVOID local_addr, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskConnect)(PWSK_SOCKET sock, PVOID remote_addr, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskGetLocalAddress)(PWSK_SOCKET sock, PVOID local_addr, PIRP irp);
    NTSTATUS(NTAPI *WskGetRemoteAddress)(PWSK_SOCKET sock, PVOID remote_addr, PIRP irp);
    NTSTATUS(NTAPI *WskSend)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskReceive)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskDisconnect)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskRelease)(PWSK_SOCKET sock, PVOID data_ind);
    NTSTATUS(NTAPI *WskConnectEx)(PWSK_SOCKET sock, PVOID remote_addr, PWSK_BUF buf, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskSendEx)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, ULONG ctrl_len, PVOID ctrl_buf, PIRP irp);
    NTSTATUS(NTAPI *WskReceiveEx)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PULONG ctrl_len, PVOID ctrl_buf,
                                  PULONG ctrl_flags, PIRP irp);
} WSK_PROVIDER_CONNECTION_DISPATCH;

typedef struct _WSK_PROVIDER_DATAGRAM_DISPATCH {
    WSK_PROVIDER_BASIC_DISPATCH Basic;
    NTSTATUS(NTAPI *WskBind)(PWSK_SOCKET sock, PVOID local_addr, ULONG flags, PIRP irp);
    NTSTATUS(NTAPI *WskSendTo)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PVOID remote_addr, ULONG ctrl_len,
                               PVOID ctrl_buf, PIRP irp);
    NTSTATUS(NTAPI *WskReceiveFrom)(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PVOID remote_addr, PULONG ctrl_len,
                                    PVOID ctrl_buf, PULONG ctrl_flags, PIRP irp);
    NTSTATUS(NTAPI *WskRelease)(PWSK_SOCKET sock, PVOID data_ind);
    NTSTATUS(NTAPI *WskGetLocalAddress)(PWSK_SOCKET sock, PVOID local_addr, PIRP irp);
    NTSTATUS(NTAPI *WskSendMessages)(PWSK_SOCKET sock, PVOID msg_list, ULONG flags, PVOID remote_addr, ULONG ctrl_len,
                                     PVOID ctrl_buf, PIRP irp);
} WSK_PROVIDER_DATAGRAM_DISPATCH;

typedef struct _WSK_REG_CTX {
    PVOID ClientContext;
    const WSK_CLIENT_DISPATCH *ClientDispatch;
    volatile LONG RefCount;
    KEVENT DoneEvent;
} WSK_REG_CTX;

typedef struct _WSK_SOCKET_OBJ {
    WSK_SOCKET Public;
    HANDLE Handle;
    USHORT Family;
    USHORT Type;
    ULONG Protocol;
    ULONG Flags;
    volatile LONG Refs;
    volatile LONG Closed;
} WSK_SOCKET_OBJ;

typedef enum _WSK_OP {
    WSK_OP_SOCKET,
    WSK_OP_SOCKET_CONNECT,
    WSK_OP_BIND,
    WSK_OP_LISTEN,
    WSK_OP_ACCEPT,
    WSK_OP_CONNECT,
    WSK_OP_SEND,
    WSK_OP_RECEIVE,
    WSK_OP_DISCONNECT,
    WSK_OP_CLOSE,
    WSK_OP_GETADDRINFO,
    WSK_OP_GETNAME,
    WSK_OP_CONTROL,
} WSK_OP;

typedef struct _WSK_WORK {
    LIST_ENTRY Links;
    WSK_OP Op;
    PIRP Irp;
    WSK_SOCKET_OBJ *Sock;
    USHORT Family;
    USHORT Type;
    ULONG Protocol;
    ULONG Flags;
    BOOLEAN HasLocal;
    BOOLEAN HasRemote;
    MIME_AFD_ADDRESS LocalAddr;
    MIME_AFD_ADDRESS RemoteAddr;
    PVOID UserAddrOut;
    PVOID AcceptLocalOut;
    PVOID AcceptRemoteOut;
    WSK_BUF Buf;
    BOOLEAN HasBuf;
    ULONG CtrlReqType;
    ULONG CtrlCode;
    ULONG CtrlLevel;
    PVOID CtrlIn;
    SIZE_T CtrlInSize;
    PVOID CtrlOut;
    SIZE_T CtrlOutSize;
    SIZE_T *CtrlOutRet;
    BOOLEAN PeerName;
    CHAR NodeUtf8[256];
    ULONG NodeUtf8Len;
    USHORT ServicePort;
    int HintFamily;
    int HintSockType;
    int HintProtocol;
    PWSK_ADDRINFOEXW *AddrResult;
} WSK_WORK;

static KSPIN_LOCK g_work_lock;
static LIST_ENTRY g_work_queue = {&g_work_queue, &g_work_queue};
static KSEMAPHORE g_work_sem;
static volatile LONG g_workers_started;

static const WSK_PROVIDER_BASIC_DISPATCH g_basic_dispatch;
static const WSK_PROVIDER_LISTEN_DISPATCH g_listen_dispatch;
static const WSK_PROVIDER_CONNECTION_DISPATCH g_conn_dispatch;
static const WSK_PROVIDER_DATAGRAM_DISPATCH g_dgram_dispatch;
static const WSK_PROVIDER_STREAM_DISPATCH g_stream_dispatch;
static const WSK_PROVIDER_DISPATCH g_provider_dispatch;

static ULONG sockaddr_len(USHORT family)
{
    return family == WSK_AF_INET6 ? 28 : 16;
}

static BOOLEAN copy_sockaddr_in(MIME_AFD_ADDRESS *dst, const void *src)
{
    if (!src)
        return FALSE;
    memset(dst, 0, sizeof(*dst));
    USHORT family = *(const USHORT *)src;
    if (family != WSK_AF_INET && family != WSK_AF_INET6)
        return FALSE;
    memcpy(dst, src, sockaddr_len(family));
    return TRUE;
}

static void prepare_irp(PIRP irp)
{
    if (irp->CurrentLocation > irp->StackCount && irp->StackCount > 0) {
        irp->CurrentLocation--;
        irp->Tail.Overlay.CurrentStackLocation--;
    }
}

static NTSTATUS complete_irp(PIRP irp, NTSTATUS status, ULONG_PTR info)
{
    prepare_irp(irp);
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = info;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static void sock_ref(WSK_SOCKET_OBJ *s)
{
    __atomic_add_fetch(&s->Refs, 1, __ATOMIC_RELAXED);
}

static void sock_deref(WSK_SOCKET_OBJ *s)
{
    if (__atomic_sub_fetch(&s->Refs, 1, __ATOMIC_ACQ_REL) == 0) {
        if (s->Handle)
            ZwClose(s->Handle);
        ExFreePool(s);
    }
}

static NTSTATUS open_afd_handle(HANDLE *out)
{
    UNICODE_STRING dev;
    RtlInitUnicodeString(&dev, MIME_AFD_DEVICE);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &dev, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, nullptr, nullptr);
    IO_STATUS_BLOCK iosb = {};
    return ZwCreateFile(out, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &oa, &iosb, nullptr, 0,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, 0, nullptr, 0);
}

static NTSTATUS afd_ioctl_sync(HANDLE handle, ULONG code, PVOID in_buf, ULONG in_len, PVOID out_buf, ULONG out_len,
                               ULONG_PTR *info_out)
{
    HANDLE ev = nullptr;
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, nullptr, OBJ_KERNEL_HANDLE, nullptr, nullptr);
    NTSTATUS status = ZwCreateEvent(&ev, EVENT_ALL_ACCESS, &oa, NotificationEvent, FALSE);
    if (!NT_SUCCESS(status))
        return status;
    IO_STATUS_BLOCK iosb = {};
    status = ZwDeviceIoControlFile(handle, ev, nullptr, nullptr, &iosb, code, in_buf, in_len, out_buf, out_len);
    if (status == STATUS_PENDING) {
        ZwWaitForSingleObject(ev, FALSE, nullptr);
        status = iosb.Status;
    }
    ZwClose(ev);
    if (info_out)
        *info_out = iosb.Information;
    return status;
}

static PVOID mdl_va(PMDL mdl)
{
    if (!mdl)
        return nullptr;
    if (mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL))
        return mdl->MappedSystemVa;
    return MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached, nullptr, FALSE, WSK_NORMAL_PAGE_PRIORITY);
}

static NTSTATUS build_afd_buffers(const WSK_BUF *wbuf, MIME_AFD_BUFFER *out, ULONG max_bufs, ULONG *out_count)
{
    *out_count = 0;
    if (!wbuf || !wbuf->Length)
        return STATUS_SUCCESS;
    PMDL mdl = wbuf->Mdl;
    SIZE_T skip = wbuf->Offset;
    SIZE_T left = wbuf->Length;
    ULONG count = 0;
    while (mdl && left) {
        ULONG mlen = mdl->ByteCount;
        if (skip >= mlen) {
            skip -= mlen;
            mdl = mdl->Next;
            continue;
        }
        PUCHAR va = (PUCHAR)mdl_va(mdl);
        if (!va)
            return STATUS_INSUFFICIENT_RESOURCES;
        ULONG avail = mlen - (ULONG)skip;
        ULONG take = left < avail ? (ULONG)left : avail;
        if (count >= max_bufs)
            return STATUS_BUFFER_OVERFLOW;
        out[count].Length = take;
        out[count].Pad = 0;
        out[count].Data = (ULONG64)(ULONG_PTR)(va + skip);
        count++;
        left -= take;
        skip = 0;
        mdl = mdl->Next;
    }
    if (left)
        return STATUS_INVALID_PARAMETER;
    *out_count = count;
    return STATUS_SUCCESS;
}

static NTSTATUS create_socket_obj(USHORT family, USHORT type, ULONG protocol, ULONG flags, WSK_SOCKET_OBJ **out)
{
    WSK_SOCKET_OBJ *s = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s), WSK_TAG);
    if (!s)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(s, 0, sizeof(*s));
    HANDLE h = nullptr;
    NTSTATUS status = open_afd_handle(&h);
    if (!NT_SUCCESS(status)) {
        ExFreePool(s);
        return status;
    }
    MIME_AFD_CREATE c = {family, type, protocol};
    status = afd_ioctl_sync(h, IOCTL_AFD_CREATE, &c, sizeof(c), nullptr, 0, nullptr);
    if (!NT_SUCCESS(status)) {
        ZwClose(h);
        ExFreePool(s);
        return status;
    }
    s->Handle = h;
    s->Family = family;
    s->Type = type;
    s->Protocol = protocol;
    s->Flags = flags;
    s->Refs = 1;
    if (flags & WSK_FLAG_LISTEN_SOCKET)
        s->Public.Dispatch = &g_listen_dispatch;
    else if (flags & WSK_FLAG_CONNECTION_SOCKET)
        s->Public.Dispatch = &g_conn_dispatch;
    else if (flags & WSK_FLAG_DATAGRAM_SOCKET)
        s->Public.Dispatch = &g_dgram_dispatch;
    else if (flags & WSK_FLAG_STREAM_SOCKET)
        s->Public.Dispatch = &g_stream_dispatch;
    else
        s->Public.Dispatch = &g_basic_dispatch;
    *out = s;
    return STATUS_SUCCESS;
}

static void exec_work(WSK_WORK *w)
{
    NTSTATUS status = STATUS_INVALID_PARAMETER;
    ULONG_PTR info = 0;

    switch (w->Op) {
    case WSK_OP_SOCKET: {
        WSK_SOCKET_OBJ *s = nullptr;
        status = create_socket_obj(w->Family, w->Type, w->Protocol, w->Flags, &s);
        if (NT_SUCCESS(status))
            info = (ULONG_PTR)&s->Public;
        break;
    }
    case WSK_OP_SOCKET_CONNECT: {
        WSK_SOCKET_OBJ *s = nullptr;
        USHORT fam = w->HasRemote ? w->RemoteAddr.Family : w->LocalAddr.Family;
        status = create_socket_obj(fam, w->Type, w->Protocol, WSK_FLAG_CONNECTION_SOCKET, &s);
        if (NT_SUCCESS(status) && w->HasLocal) {
            status = afd_ioctl_sync(s->Handle, IOCTL_AFD_BIND, &w->LocalAddr, sizeof(w->LocalAddr), nullptr, 0, nullptr);
            if (!NT_SUCCESS(status)) {
                /* Windows allows binding to wildcard 0.0.0.0:0; if already bound or harmless, still try connect. */
                USHORT port = (USHORT)((w->LocalAddr.Data[0] << 8) | w->LocalAddr.Data[1]);
                if (port == 0)
                    status = STATUS_SUCCESS;
            }
        }
        if (NT_SUCCESS(status)) {
            MIME_AFD_CONNECT c = {};
            c.Address = w->RemoteAddr;
            c.AfdFlags = MIME_AFD_OVERLAPPED;
            status = afd_ioctl_sync(s->Handle, IOCTL_AFD_CONNECT, &c, sizeof(c), nullptr, 0, nullptr);
        }
        if (NT_SUCCESS(status)) {
            info = (ULONG_PTR)&s->Public;
        } else if (s) {
            sock_deref(s);
        }
        break;
    }
    case WSK_OP_BIND: {
        if (!w->Sock || w->Sock->Closed) {
            status = STATUS_INVALID_HANDLE;
            break;
        }
        status = afd_ioctl_sync(w->Sock->Handle, IOCTL_AFD_BIND, &w->LocalAddr, sizeof(w->LocalAddr), nullptr, 0, nullptr);
        if (NT_SUCCESS(status) && (w->Sock->Flags & WSK_FLAG_LISTEN_SOCKET)) {
            ULONG backlog = 128;
            status = afd_ioctl_sync(w->Sock->Handle, IOCTL_AFD_LISTEN, &backlog, sizeof(backlog), nullptr, 0, nullptr);
        }
        break;
    }
    case WSK_OP_LISTEN: {
        if (!w->Sock || w->Sock->Closed) {
            status = STATUS_INVALID_HANDLE;
            break;
        }
        ULONG backlog = 128;
        status = afd_ioctl_sync(w->Sock->Handle, IOCTL_AFD_LISTEN, &backlog, sizeof(backlog), nullptr, 0, nullptr);
        break;
    }
    case WSK_OP_ACCEPT: {
        if (!w->Sock || w->Sock->Closed) {
            status = STATUS_INVALID_HANDLE;
            break;
        }
        WSK_SOCKET_OBJ *accepted = nullptr;
        status = create_socket_obj(w->Sock->Family, w->Sock->Type, w->Sock->Protocol, WSK_FLAG_CONNECTION_SOCKET, &accepted);
        if (!NT_SUCCESS(status))
            break;
        MIME_AFD_ADDRESS both[2];
        memset(both, 0, sizeof(both));
        MIME_AFD_ACCEPT a = {};
        a.Socket = (ULONG64)(ULONG_PTR)accepted->Handle;
        a.AfdFlags = MIME_AFD_OVERLAPPED;
        a.Addresses = (ULONG64)(ULONG_PTR)both;
        status = afd_ioctl_sync(w->Sock->Handle, IOCTL_AFD_ACCEPT, &a, sizeof(a), nullptr, 0, nullptr);
        if (NT_SUCCESS(status)) {
            if (w->AcceptLocalOut)
                memcpy(w->AcceptLocalOut, &both[0], sockaddr_len(both[0].Family ? both[0].Family : w->Sock->Family));
            if (w->AcceptRemoteOut)
                memcpy(w->AcceptRemoteOut, &both[1], sockaddr_len(both[1].Family ? both[1].Family : w->Sock->Family));
            info = (ULONG_PTR)&accepted->Public;
        } else {
            sock_deref(accepted);
        }
        break;
    }
    case WSK_OP_CONNECT: {
        if (!w->Sock || w->Sock->Closed) {
            status = STATUS_INVALID_HANDLE;
            break;
        }
        MIME_AFD_CONNECT c = {};
        c.Address = w->RemoteAddr;
        c.AfdFlags = MIME_AFD_OVERLAPPED;
        status = afd_ioctl_sync(w->Sock->Handle, IOCTL_AFD_CONNECT, &c, sizeof(c), nullptr, 0, &info);
        break;
    }
    case WSK_OP_SEND:
    case WSK_OP_RECEIVE: {
        if (!w->Sock || w->Sock->Closed) {
            status = STATUS_INVALID_HANDLE;
            break;
        }
        MIME_AFD_BUFFER bufs[32];
        ULONG count = 0;
        status = build_afd_buffers(&w->Buf, bufs, RTL_NUMBER_OF(bufs), &count);
        if (!NT_SUCCESS(status))
            break;
        MIME_AFD_TRANSFER t = {};
        t.Buffers = (ULONG64)(ULONG_PTR)bufs;
        t.BufferCount = count;
        t.AfdFlags = MIME_AFD_OVERLAPPED;
        if (w->Op == WSK_OP_RECEIVE && (w->Flags & WSK_FLAG_WAITALL))
            t.Flags |= WSK_MSG_WAITALL;
        LONG addr_len = (LONG)sockaddr_len(w->Sock->Family);
        if (w->Op == WSK_OP_SEND && w->HasRemote)
            t.Address = (ULONG64)(ULONG_PTR)&w->RemoteAddr;
        if (w->Op == WSK_OP_RECEIVE && w->UserAddrOut) {
            t.Address = (ULONG64)(ULONG_PTR)w->UserAddrOut;
            t.AddressLength = (ULONG64)(ULONG_PTR)&addr_len;
        }
        status = afd_ioctl_sync(w->Sock->Handle, w->Op == WSK_OP_SEND ? IOCTL_AFD_SEND : IOCTL_AFD_RECV, &t, sizeof(t),
                                nullptr, 0, &info);
        break;
    }
    case WSK_OP_DISCONNECT: {
        if (!w->Sock || w->Sock->Closed) {
            status = STATUS_INVALID_HANDLE;
            break;
        }
        if (w->HasBuf && w->Buf.Length) {
            MIME_AFD_BUFFER bufs[32];
            ULONG count = 0;
            if (NT_SUCCESS(build_afd_buffers(&w->Buf, bufs, RTL_NUMBER_OF(bufs), &count)) && count) {
                MIME_AFD_TRANSFER t = {};
                t.Buffers = (ULONG64)(ULONG_PTR)bufs;
                t.BufferCount = count;
                t.AfdFlags = MIME_AFD_OVERLAPPED;
                afd_ioctl_sync(w->Sock->Handle, IOCTL_AFD_SEND, &t, sizeof(t), nullptr, 0, nullptr);
            }
        }
        ULONG how = (w->Flags & WSK_FLAG_ABORTIVE) ? 2 : 1;
        status = afd_ioctl_sync(w->Sock->Handle, IOCTL_AFD_SHUTDOWN, &how, sizeof(how), nullptr, 0, nullptr);
        if (status == STATUS_INVALID_DEVICE_STATE || status == WSK_STATUS_CONNECTION_RESET)
            status = STATUS_SUCCESS;
        break;
    }
    case WSK_OP_CLOSE: {
        if (w->Sock) {
            if (__atomic_exchange_n(&w->Sock->Closed, 1, __ATOMIC_ACQ_REL) == 0) {
                HANDLE h = __atomic_exchange_n(&w->Sock->Handle, nullptr, __ATOMIC_ACQ_REL);
                if (h)
                    ZwClose(h);
                /* drop the creation reference; the work item's own reference drops below. */
                sock_deref(w->Sock);
            }
            status = STATUS_SUCCESS;
        }
        break;
    }
    case WSK_OP_GETNAME: {
        if (!w->Sock || w->Sock->Closed || !w->UserAddrOut) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        ULONG peer = w->PeerName ? 1 : 0;
        MIME_AFD_ADDRESS a = {};
        status = afd_ioctl_sync(w->Sock->Handle, IOCTL_AFD_NAME, &peer, sizeof(peer), &a, sizeof(a), nullptr);
        if (NT_SUCCESS(status))
            memcpy(w->UserAddrOut, &a, sockaddr_len(a.Family));
        break;
    }
    case WSK_OP_CONTROL: {
        if (!w->Sock || w->Sock->Closed) {
            status = STATUS_INVALID_HANDLE;
            break;
        }
        ULONG afd_opt = 0;
        if (w->CtrlLevel == WSK_SOL_SOCKET) {
            if (w->CtrlCode == WSK_SO_REUSEADDR)
                afd_opt = MIME_AFD_OPT_REUSEADDR;
            else if (w->CtrlCode == WSK_SO_KEEPALIVE)
                afd_opt = MIME_AFD_OPT_KEEPALIVE;
            else if (w->CtrlCode == WSK_SO_BROADCAST)
                afd_opt = MIME_AFD_OPT_BROADCAST;
            else if (w->CtrlCode == WSK_SO_SNDBUF)
                afd_opt = MIME_AFD_OPT_SNDBUF;
            else if (w->CtrlCode == WSK_SO_RCVBUF)
                afd_opt = MIME_AFD_OPT_RCVBUF;
            else if (w->CtrlCode == WSK_SO_ERROR)
                afd_opt = MIME_AFD_OPT_ERROR;
        } else if (w->CtrlLevel == WSK_IPPROTO_TCP && w->CtrlCode == WSK_TCP_NODELAY) {
            afd_opt = MIME_AFD_OPT_NODELAY;
        }
        if (afd_opt && (w->CtrlReqType == 0 || w->CtrlReqType == 1)) {
            MIME_AFD_OPTION opt = {};
            opt.Option = afd_opt;
            opt.Set = w->CtrlReqType == 0 ? 1 : 0;
            if (opt.Set && w->CtrlIn && w->CtrlInSize >= sizeof(ULONG))
                opt.Value = *(PULONG)w->CtrlIn;
            ULONG out_val = 0;
            status = afd_ioctl_sync(w->Sock->Handle, IOCTL_AFD_OPTION, &opt, sizeof(opt), &out_val, sizeof(out_val),
                                    nullptr);
            if (NT_SUCCESS(status) && !opt.Set && w->CtrlOut && w->CtrlOutSize >= sizeof(ULONG)) {
                *(PULONG)w->CtrlOut = out_val;
                info = sizeof(ULONG);
                if (w->CtrlOutRet)
                    *w->CtrlOutRet = sizeof(ULONG);
            }
        } else {
            /* Accept unknown socket options / event-mask controls cleanly. */
            if (w->CtrlOutRet)
                *w->CtrlOutRet = 0;
            status = STATUS_SUCCESS;
        }
        break;
    }
    case WSK_OP_GETADDRINFO: {
        if (!w->AddrResult) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        *w->AddrResult = nullptr;
        HANDLE h = nullptr;
        status = open_afd_handle(&h);
        if (!NT_SUCCESS(status))
            break;
        MIME_AFD_RESOLVE q = {};
        q.Family = w->HintFamily ? (ULONG)w->HintFamily : WSK_AF_UNSPEC;
        q.Length = w->NodeUtf8Len;
        memcpy(q.Name, w->NodeUtf8, w->NodeUtf8Len);
        MIME_AFD_ADDRESS answers[32];
        ULONG_PTR got_bytes = 0;
        status = afd_ioctl_sync(h, IOCTL_AFD_RESOLVE, &q, sizeof(q), answers, sizeof(answers), &got_bytes);
        ZwClose(h);
        if (!NT_SUCCESS(status))
            break;
        ULONG count = (ULONG)(got_bytes / sizeof(MIME_AFD_ADDRESS));
        if (!count) {
            status = STATUS_OBJECT_NAME_NOT_FOUND;
            break;
        }
        PWSK_ADDRINFOEXW head = nullptr, tail = nullptr;
        for (ULONG i = 0; i < count; i++) {
            PWSK_ADDRINFOEXW node =
                ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*node) + sizeof(MIME_AFD_ADDRESS), WSK_TAG);
            if (!node) {
                status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            memset(node, 0, sizeof(*node) + sizeof(MIME_AFD_ADDRESS));
            MIME_AFD_ADDRESS *addr = (MIME_AFD_ADDRESS *)(node + 1);
            *addr = answers[i];
            if (w->ServicePort) {
                addr->Data[0] = (UCHAR)(w->ServicePort >> 8);
                addr->Data[1] = (UCHAR)(w->ServicePort & 0xFF);
            }
            node->ai_family = addr->Family;
            node->ai_socktype = w->HintSockType ? w->HintSockType : WSK_SOCK_STREAM;
            node->ai_protocol = w->HintProtocol ? w->HintProtocol : WSK_IPPROTO_TCP;
            node->ai_addrlen = sockaddr_len(addr->Family);
            node->ai_addr = addr;
            if (!head)
                head = node;
            else
                tail->ai_next = node;
            tail = node;
        }
        if (NT_SUCCESS(status)) {
            *w->AddrResult = head;
        } else {
            while (head) {
                PWSK_ADDRINFOEXW next = head->ai_next;
                ExFreePool(head);
                head = next;
            }
        }
        break;
    }
    }

    if (w->Sock)
        sock_deref(w->Sock);
    complete_irp(w->Irp, status, info);
    ExFreePool(w);
}

static void NTAPI wsk_worker(PVOID context)
{
    for (;;) {
        KeWaitForSingleObject(&g_work_sem, Executive, KernelMode, FALSE, nullptr);
        KIRQL irql;
        KeAcquireSpinLock(&g_work_lock, &irql);
        LIST_ENTRY *e = IsListEmpty(&g_work_queue) ? nullptr : RemoveHeadList(&g_work_queue);
        KeReleaseSpinLock(&g_work_lock, irql);
        if (!e)
            continue;
        exec_work(CONTAINING_RECORD(e, WSK_WORK, Links));
    }
}

static void ensure_workers(void)
{
    if (__atomic_exchange_n(&g_workers_started, 1, __ATOMIC_ACQ_REL) != 0)
        return;
    for (ULONG i = 0; i < WSK_WORKERS; i++) {
        HANDLE thread = nullptr;
        if (NT_SUCCESS(PsCreateSystemThread(&thread, THREAD_ALL_ACCESS, nullptr, nullptr, nullptr, wsk_worker, nullptr)))
            ZwClose(thread);
    }
}

static NTSTATUS queue_work(WSK_WORK *w)
{
    ensure_workers();
    prepare_irp(w->Irp);
    IoMarkIrpPending(w->Irp);
    KIRQL irql;
    KeAcquireSpinLock(&g_work_lock, &irql);
    InsertTailList(&g_work_queue, &w->Links);
    KeReleaseSpinLock(&g_work_lock, irql);
    KeReleaseSemaphore(&g_work_sem, IO_NO_INCREMENT, 1, FALSE);
    return STATUS_PENDING;
}

static WSK_WORK *alloc_work(WSK_OP op, WSK_SOCKET_OBJ *sock, PIRP irp)
{
    WSK_WORK *w = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*w), WSK_TAG);
    if (!w)
        return nullptr;
    memset(w, 0, sizeof(*w));
    w->Op = op;
    w->Irp = irp;
    w->Sock = sock;
    if (sock)
        sock_ref(sock);
    return w;
}

/* ------------------------------------------------------------ socket dispatch */

static NTSTATUS NTAPI wsk_control_socket(PWSK_SOCKET sock, ULONG req_type, ULONG code, ULONG level, SIZE_T in_size,
                                         PVOID in_buf, SIZE_T out_size, PVOID out_buf, SIZE_T *out_returned, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    WSK_WORK *w = alloc_work(WSK_OP_CONTROL, CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    w->CtrlReqType = req_type;
    w->CtrlCode = code;
    w->CtrlLevel = level;
    w->CtrlIn = in_buf;
    w->CtrlInSize = in_size;
    w->CtrlOut = out_buf;
    w->CtrlOutSize = out_size;
    w->CtrlOutRet = out_returned;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_close_socket(PWSK_SOCKET sock, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    WSK_WORK *w = alloc_work(WSK_OP_CLOSE, sock ? CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public) : nullptr, irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_bind(PWSK_SOCKET sock, PVOID local_addr, ULONG flags, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    WSK_WORK *w = alloc_work(WSK_OP_BIND, CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    if (!copy_sockaddr_in(&w->LocalAddr, local_addr)) {
        sock_deref(w->Sock);
        ExFreePool(w);
        return complete_irp(irp, STATUS_INVALID_ADDRESS, 0);
    }
    w->HasLocal = TRUE;
    w->Flags = flags;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_connect(PWSK_SOCKET sock, PVOID remote_addr, ULONG flags, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    WSK_WORK *w = alloc_work(WSK_OP_CONNECT, CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    if (!copy_sockaddr_in(&w->RemoteAddr, remote_addr)) {
        sock_deref(w->Sock);
        ExFreePool(w);
        return complete_irp(irp, STATUS_INVALID_ADDRESS, 0);
    }
    w->HasRemote = TRUE;
    w->Flags = flags;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_get_local_address(PWSK_SOCKET sock, PVOID local_addr, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    WSK_WORK *w = alloc_work(WSK_OP_GETNAME, CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    w->UserAddrOut = local_addr;
    w->PeerName = FALSE;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_get_remote_address(PWSK_SOCKET sock, PVOID remote_addr, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    WSK_WORK *w = alloc_work(WSK_OP_GETNAME, CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    w->UserAddrOut = remote_addr;
    w->PeerName = TRUE;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_send(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    if (!buf)
        return complete_irp(irp, STATUS_INVALID_PARAMETER, 0);
    WSK_WORK *w = alloc_work(WSK_OP_SEND, CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    w->Buf = *buf;
    w->HasBuf = TRUE;
    w->Flags = flags;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_receive(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    if (!buf)
        return complete_irp(irp, STATUS_INVALID_PARAMETER, 0);
    WSK_WORK *w = alloc_work(WSK_OP_RECEIVE, CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    w->Buf = *buf;
    w->HasBuf = TRUE;
    w->Flags = flags;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_disconnect(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    WSK_WORK *w = alloc_work(WSK_OP_DISCONNECT, CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    if (buf) {
        w->Buf = *buf;
        w->HasBuf = TRUE;
    }
    w->Flags = flags;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_release(PWSK_SOCKET sock, PVOID data_ind)
{
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI wsk_connect_ex(PWSK_SOCKET sock, PVOID remote_addr, PWSK_BUF buf, ULONG flags, PIRP irp)
{
    return wsk_connect(sock, remote_addr, flags, irp);
}

static NTSTATUS NTAPI wsk_send_ex(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, ULONG ctrl_len, PVOID ctrl_buf, PIRP irp)
{
    return wsk_send(sock, buf, flags, irp);
}

static NTSTATUS NTAPI wsk_receive_ex(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PULONG ctrl_len, PVOID ctrl_buf,
                                     PULONG ctrl_flags, PIRP irp)
{
    return wsk_receive(sock, buf, flags, irp);
}

static NTSTATUS NTAPI wsk_send_to(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PVOID remote_addr, ULONG ctrl_len,
                                  PVOID ctrl_buf, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    if (!buf)
        return complete_irp(irp, STATUS_INVALID_PARAMETER, 0);
    WSK_WORK *w = alloc_work(WSK_OP_SEND, CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    w->Buf = *buf;
    w->HasBuf = TRUE;
    w->Flags = flags;
    if (remote_addr && copy_sockaddr_in(&w->RemoteAddr, remote_addr))
        w->HasRemote = TRUE;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_receive_from(PWSK_SOCKET sock, PWSK_BUF buf, ULONG flags, PVOID remote_addr, PULONG ctrl_len,
                                       PVOID ctrl_buf, PULONG ctrl_flags, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    if (!buf)
        return complete_irp(irp, STATUS_INVALID_PARAMETER, 0);
    WSK_WORK *w = alloc_work(WSK_OP_RECEIVE, CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    w->Buf = *buf;
    w->HasBuf = TRUE;
    w->Flags = flags;
    w->UserAddrOut = remote_addr;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_send_messages(PWSK_SOCKET sock, PVOID msg_list, ULONG flags, PVOID remote_addr,
                                        ULONG ctrl_len, PVOID ctrl_buf, PIRP irp)
{
    return irp ? complete_irp(irp, STATUS_NOT_SUPPORTED, 0) : STATUS_INVALID_PARAMETER;
}

static NTSTATUS NTAPI wsk_accept(PWSK_SOCKET listen_sock, ULONG flags, PVOID accept_ctx, const void *accept_dispatch,
                                 PVOID local_addr, PVOID remote_addr, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    WSK_WORK *w = alloc_work(WSK_OP_ACCEPT, CONTAINING_RECORD(listen_sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    w->Flags = flags;
    w->AcceptLocalOut = local_addr;
    w->AcceptRemoteOut = remote_addr;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_inspect_complete(PWSK_SOCKET listen_sock, PVOID inspect_id, ULONG action, PIRP irp)
{
    return irp ? complete_irp(irp, STATUS_SUCCESS, 0) : STATUS_SUCCESS;
}

static NTSTATUS NTAPI wsk_listen(PWSK_SOCKET sock, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    WSK_WORK *w = alloc_work(WSK_OP_LISTEN, CONTAINING_RECORD(sock, WSK_SOCKET_OBJ, Public), irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    return queue_work(w);
}

static const WSK_PROVIDER_BASIC_DISPATCH g_basic_dispatch = {
    wsk_control_socket,
    wsk_close_socket,
};

static const WSK_PROVIDER_LISTEN_DISPATCH g_listen_dispatch = {
    {wsk_control_socket, wsk_close_socket},
    wsk_bind,
    wsk_accept,
    wsk_inspect_complete,
    wsk_get_local_address,
};

static const WSK_PROVIDER_STREAM_DISPATCH g_stream_dispatch = {
    {wsk_control_socket, wsk_close_socket},
    wsk_bind,
    wsk_accept,
    wsk_connect,
    wsk_listen,
    wsk_send,
    wsk_receive,
    wsk_disconnect,
    wsk_release,
    wsk_get_local_address,
    wsk_get_remote_address,
    wsk_connect_ex,
    wsk_send_ex,
    wsk_receive_ex,
};

static const WSK_PROVIDER_CONNECTION_DISPATCH g_conn_dispatch = {
    {wsk_control_socket, wsk_close_socket},
    wsk_bind,
    wsk_connect,
    wsk_get_local_address,
    wsk_get_remote_address,
    wsk_send,
    wsk_receive,
    wsk_disconnect,
    wsk_release,
    wsk_connect_ex,
    wsk_send_ex,
    wsk_receive_ex,
};

static const WSK_PROVIDER_DATAGRAM_DISPATCH g_dgram_dispatch = {
    {wsk_control_socket, wsk_close_socket},
    wsk_bind,
    wsk_send_to,
    wsk_receive_from,
    wsk_release,
    wsk_get_local_address,
    wsk_send_messages,
};

/* ------------------------------------------------------------ provider dispatch */

static NTSTATUS NTAPI wsk_socket(PVOID client, USHORT family, USHORT type, ULONG protocol, ULONG flags,
                                 PVOID socket_ctx, const void *dispatch, PEPROCESS owning_proc,
                                 PETHREAD owning_thread, PVOID sd, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    WSK_WORK *w = alloc_work(WSK_OP_SOCKET, nullptr, irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    w->Family = family;
    w->Type = type;
    w->Protocol = protocol;
    w->Flags = flags;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_socket_connect(PVOID client, USHORT type, ULONG protocol, PVOID local_addr, PVOID remote_addr,
                                         ULONG flags, PVOID socket_ctx, const void *dispatch, PEPROCESS owning_proc,
                                         PETHREAD owning_thread, PVOID sd, PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    WSK_WORK *w = alloc_work(WSK_OP_SOCKET_CONNECT, nullptr, irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    if (!copy_sockaddr_in(&w->RemoteAddr, remote_addr)) {
        ExFreePool(w);
        return complete_irp(irp, STATUS_INVALID_ADDRESS, 0);
    }
    w->HasRemote = TRUE;
    if (local_addr && copy_sockaddr_in(&w->LocalAddr, local_addr))
        w->HasLocal = TRUE;
    w->Type = type;
    w->Protocol = protocol;
    w->Flags = flags;
    return queue_work(w);
}

static NTSTATUS NTAPI wsk_control_client(PVOID client, ULONG code, SIZE_T in_size, PVOID in_buf, SIZE_T out_size,
                                         PVOID out_buf, SIZE_T *out_returned, PIRP irp)
{
    if (out_returned)
        *out_returned = 0;
    if (irp)
        return complete_irp(irp, STATUS_SUCCESS, 0);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI wsk_get_address_info(PVOID client, PUNICODE_STRING node_name, PUNICODE_STRING service_name,
                                           ULONG name_space, const GUID *provider, PWSK_ADDRINFOEXW hints,
                                           PWSK_ADDRINFOEXW *result, PEPROCESS owning_proc, PETHREAD owning_thread,
                                           PIRP irp)
{
    if (!irp)
        return STATUS_INVALID_PARAMETER;
    if (!result || !node_name || !node_name->Buffer || !node_name->Length)
        return complete_irp(irp, STATUS_INVALID_PARAMETER, 0);
    WSK_WORK *w = alloc_work(WSK_OP_GETADDRINFO, nullptr, irp);
    if (!w)
        return complete_irp(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    ULONG chars = node_name->Length / sizeof(WCHAR);
    if (chars >= sizeof(w->NodeUtf8))
        chars = sizeof(w->NodeUtf8) - 1;
    for (ULONG i = 0; i < chars; i++)
        w->NodeUtf8[i] = node_name->Buffer[i] < 0x80 ? (CHAR)node_name->Buffer[i] : '?';
    w->NodeUtf8[chars] = 0;
    w->NodeUtf8Len = chars;
    if (service_name && service_name->Buffer && service_name->Length) {
        ULONG port = 0;
        ULONG sc = service_name->Length / sizeof(WCHAR);
        for (ULONG i = 0; i < sc; i++) {
            WCHAR c = service_name->Buffer[i];
            if (c >= L'0' && c <= L'9')
                port = port * 10 + (ULONG)(c - L'0');
            else
                break;
        }
        w->ServicePort = (USHORT)port;
    }
    if (hints) {
        w->HintFamily = hints->ai_family;
        w->HintSockType = hints->ai_socktype;
        w->HintProtocol = hints->ai_protocol;
    }
    w->AddrResult = result;
    return queue_work(w);
}

static void NTAPI wsk_free_address_info(PVOID client, PWSK_ADDRINFOEXW addr_info)
{
    while (addr_info) {
        PWSK_ADDRINFOEXW next = addr_info->ai_next;
        ExFreePool(addr_info);
        addr_info = next;
    }
}

static NTSTATUS NTAPI wsk_get_name_info(PVOID client, PVOID sock_addr, ULONG sock_addr_len, PUNICODE_STRING node_name,
                                        PUNICODE_STRING service_name, ULONG flags, PEPROCESS owning_proc,
                                        PETHREAD owning_thread, PIRP irp)
{
    return irp ? complete_irp(irp, STATUS_NOT_SUPPORTED, 0) : STATUS_INVALID_PARAMETER;
}

static const WSK_PROVIDER_DISPATCH g_provider_dispatch = {
    0x0100, /* MAKE_WSK_VERSION(1, 0) */
    0,
    0,
    wsk_socket,
    wsk_socket_connect,
    wsk_control_client,
    wsk_get_address_info,
    wsk_free_address_info,
    wsk_get_name_info,
};

/* ------------------------------------------------------------ exports */

NTSTATUS NTAPI WskRegister(PWSK_CLIENT_NPI client_npi, PWSK_REGISTRATION registration)
{
    if (!client_npi || !client_npi->Dispatch || !registration)
        return STATUS_INVALID_PARAMETER;
    WSK_REG_CTX *ctx = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*ctx), WSK_TAG);
    if (!ctx)
        return STATUS_INSUFFICIENT_RESOURCES;
    memset(ctx, 0, sizeof(*ctx));
    ctx->ClientContext = client_npi->ClientContext;
    ctx->ClientDispatch = client_npi->Dispatch;
    ctx->RefCount = 1;
    KeInitializeEvent(&ctx->DoneEvent, NotificationEvent, FALSE);
    registration->ReservedRegistrationState = 1;
    registration->ReservedRegistrationContext = ctx;
    registration->ReservedRegistrationLock = 0;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI WskCaptureProviderNPI(PWSK_REGISTRATION registration, ULONG wait_timeout, PWSK_PROVIDER_NPI provider_npi)
{
    if (!registration || !provider_npi || !registration->ReservedRegistrationContext)
        return STATUS_INVALID_PARAMETER;
    WSK_REG_CTX *ctx = (WSK_REG_CTX *)registration->ReservedRegistrationContext;
    __atomic_add_fetch(&ctx->RefCount, 1, __ATOMIC_RELAXED);
    provider_npi->Client = ctx;
    provider_npi->Dispatch = &g_provider_dispatch;
    return STATUS_SUCCESS;
}

void NTAPI WskReleaseProviderNPI(PWSK_REGISTRATION registration)
{
    if (!registration || !registration->ReservedRegistrationContext)
        return;
    WSK_REG_CTX *ctx = (WSK_REG_CTX *)registration->ReservedRegistrationContext;
    if (__atomic_sub_fetch(&ctx->RefCount, 1, __ATOMIC_ACQ_REL) == 0)
        KeSetEvent(&ctx->DoneEvent, IO_NO_INCREMENT, FALSE);
}

void NTAPI WskDeregister(PWSK_REGISTRATION registration)
{
    if (!registration || !registration->ReservedRegistrationContext)
        return;
    WSK_REG_CTX *ctx = (WSK_REG_CTX *)registration->ReservedRegistrationContext;
    registration->ReservedRegistrationContext = nullptr;
    registration->ReservedRegistrationState = 0;
    if (__atomic_sub_fetch(&ctx->RefCount, 1, __ATOMIC_ACQ_REL) > 0)
        KeWaitForSingleObject(&ctx->DoneEvent, Executive, KernelMode, FALSE, nullptr);
    ExFreePool(ctx);
}

typedef struct _WSK_PROVIDER_CHARACTERISTICS {
  USHORT HighestVersion;
  USHORT LowestVersion;
} WSK_PROVIDER_CHARACTERISTICS, *PWSK_PROVIDER_CHARACTERISTICS;

NTSTATUS NTAPI WskQueryProviderCharacteristics(
  PWSK_REGISTRATION registration,
  PWSK_PROVIDER_CHARACTERISTICS characteristics
)
{
  if (!registration || !characteristics ||
      !registration->ReservedRegistrationContext) {
    return STATUS_INVALID_PARAMETER;
  }
  characteristics->HighestVersion = 0x0100;
  characteristics->LowestVersion = 0x0100;
  return STATUS_SUCCESS;
}

#define NETIO_NMR_TAG 'rmNN'
#define NETIO_PT_TAG 'tpNN'
#define NETIO_HF_TAG 'fhNN'
#define NETIO_MDP_TAG 'dmNN'
#define NETIO_WQ_TAG 'qwNN'
#define NETIO_NBL_TAG 'bnNN'
#define NETIO_MDL_TAG 'dmMN'
#define NETIO_HASH_TAG 'shNN'
#define NETIO_SB_TAG 'bsNN'
#define NETIO_QOS_TAG 'sqNN'
#define NETIO_STATUS_NOINTERFACE ((NTSTATUS)0xC00002B9L)
#define NETIO_STATUS_NO_MORE_MATCHES ((NTSTATUS)0xC0000273L)

NTKERNELAPI ULONG NTAPI KeQueryMaximumProcessorCountEx(USHORT group_number);
NTKERNELAPI ULONG NTAPI KeQueryActiveProcessorCountEx(USHORT group_number);
NTKERNELAPI PVOID NTAPI KeRegisterProcessorChangeCallback(
  PVOID callback,
  PVOID context,
  ULONG flags
);
NTKERNELAPI void NTAPI KeDeregisterProcessorChangeCallback(PVOID handle);
NTKERNELAPI void NTAPI ExQueueWorkItem(PVOID work_item, ULONG queue_type);
NTKERNELAPI ULONG NTAPI KeGetCurrentProcessorNumberEx(PVOID proc_number);

typedef struct _NETIO_WORK_QUEUE_ITEM {
  LIST_ENTRY List;
  void(NTAPI *WorkerRoutine)(PVOID parameter);
  PVOID Parameter;
} NETIO_WORK_QUEUE_ITEM;

static volatile LONG g_netio_subsys_init = 0;
static KSPIN_LOCK g_nmr_lock;
static LIST_ENTRY g_nmr_providers;
static LIST_ENTRY g_nmr_clients;
static LIST_ENTRY g_nmr_bindings;
static KSPIN_LOCK g_netio_misc_lock;
static LONG g_nbl_lib_refs = 0;
static PVOID g_triage_blocks[16];
static PVOID g_nrt_tracker_device = nullptr;

static void netio_ensure_init(void)
{
  if (__atomic_load_n(&g_netio_subsys_init, __ATOMIC_ACQUIRE) == 2) {
    return;
  }

  LONG expected = 0;
  if (__atomic_compare_exchange_n(
    &g_netio_subsys_init, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE
  )) {
    KeInitializeSpinLock(&g_nmr_lock);
    InitializeListHead(&g_nmr_providers);
    InitializeListHead(&g_nmr_clients);
    InitializeListHead(&g_nmr_bindings);
    KeInitializeSpinLock(&g_netio_misc_lock);
    __atomic_store_n(&g_netio_subsys_init, 2, __ATOMIC_RELEASE);
    return;
  }

  while (__atomic_load_n(&g_netio_subsys_init, __ATOMIC_ACQUIRE) != 2) {
    __asm__ __volatile__("pause");
  }
}

static void *netio_alloc_zero(SIZE_T size, ULONG tag)
{
  void *p = ExAllocatePool2(POOL_FLAG_NON_PAGED, size ? size : 1, tag);
  if (p) {
    memset(p, 0, size ? size : 1);
  }
  return p;
}

typedef struct _NETIO_NPI_MODULEID {
  USHORT Length;
  USHORT Pad;
  ULONG Type;
  GUID Guid;
} NETIO_NPI_MODULEID;

typedef struct _NETIO_NPI_REGISTRATION_INSTANCE {
  USHORT Version;
  USHORT Size;
  const GUID *NpiId;
  const NETIO_NPI_MODULEID *ModuleId;
  ULONG Number;
  ULONG Pad;
  const void *NpiSpecificCharacteristics;
} NETIO_NPI_REGISTRATION_INSTANCE;

typedef NTSTATUS(NTAPI *PFN_NPI_CLIENT_ATTACH_PROVIDER)(
  HANDLE nmr_binding_handle,
  PVOID client_context,
  const NETIO_NPI_REGISTRATION_INSTANCE *provider_reg_instance
);

typedef NTSTATUS(NTAPI *PFN_NPI_CLIENT_DETACH_PROVIDER)(
  PVOID client_binding_context
);

typedef void(NTAPI *PFN_NPI_CLIENT_CLEANUP_BINDING_CONTEXT)(
  PVOID client_binding_context
);

typedef NTSTATUS(NTAPI *PFN_NPI_PROVIDER_ATTACH_CLIENT)(
  HANDLE nmr_binding_handle,
  PVOID provider_context,
  const NETIO_NPI_REGISTRATION_INSTANCE *client_reg_instance,
  PVOID client_binding_context,
  const void *client_dispatch,
  PVOID *provider_binding_context,
  const void **provider_dispatch
);

typedef NTSTATUS(NTAPI *PFN_NPI_PROVIDER_DETACH_CLIENT)(
  PVOID provider_binding_context
);

typedef void(NTAPI *PFN_NPI_PROVIDER_CLEANUP_BINDING_CONTEXT)(
  PVOID provider_binding_context
);

typedef struct _NETIO_NPI_CLIENT_CHARACTERISTICS {
  USHORT Version;
  USHORT Length;
  ULONG Pad;
  PFN_NPI_CLIENT_ATTACH_PROVIDER ClientAttachProvider;
  PFN_NPI_CLIENT_DETACH_PROVIDER ClientDetachProvider;
  PFN_NPI_CLIENT_CLEANUP_BINDING_CONTEXT ClientCleanupBindingContext;
  NETIO_NPI_REGISTRATION_INSTANCE ClientRegistrationInstance;
} NETIO_NPI_CLIENT_CHARACTERISTICS;

typedef struct _NETIO_NPI_PROVIDER_CHARACTERISTICS {
  USHORT Version;
  USHORT Length;
  ULONG Pad;
  PFN_NPI_PROVIDER_ATTACH_CLIENT ProviderAttachClient;
  PFN_NPI_PROVIDER_DETACH_CLIENT ProviderDetachClient;
  PFN_NPI_PROVIDER_CLEANUP_BINDING_CONTEXT ProviderCleanupBindingContext;
  NETIO_NPI_REGISTRATION_INSTANCE ProviderRegistrationInstance;
} NETIO_NPI_PROVIDER_CHARACTERISTICS;

typedef struct _NMR_PROVIDER {
  LIST_ENTRY Link;
  NETIO_NPI_PROVIDER_CHARACTERISTICS Chars;
  GUID NpiIdCopy;
  NETIO_NPI_MODULEID ModuleIdCopy;
  PVOID Context;
  volatile LONG ActiveBindings;
  BOOLEAN Deregistering;
  KEVENT DoneEvent;
} NMR_PROVIDER;

typedef struct _NMR_CLIENT {
  LIST_ENTRY Link;
  NETIO_NPI_CLIENT_CHARACTERISTICS Chars;
  GUID NpiIdCopy;
  NETIO_NPI_MODULEID ModuleIdCopy;
  PVOID Context;
  volatile LONG ActiveBindings;
  BOOLEAN Deregistering;
  KEVENT DoneEvent;
} NMR_CLIENT;

typedef struct _NMR_BINDING {
  LIST_ENTRY Link;
  NMR_PROVIDER *Provider;
  NMR_CLIENT *Client;
  PVOID ClientBindingContext;
  PVOID ProviderBindingContext;
  const void *ClientDispatch;
  const void *ProviderDispatch;
  BOOLEAN Attached;
  BOOLEAN Detaching;
  BOOLEAN ClientDetached;
  BOOLEAN ProviderDetached;
} NMR_BINDING;

static void nmr_finalize_binding(NMR_BINDING *b)
{
  NMR_CLIENT *client = b->Client;
  NMR_PROVIDER *provider = b->Provider;
  PVOID client_ctx = b->ClientBindingContext;
  PVOID provider_ctx = b->ProviderBindingContext;

  if (client && client->Chars.ClientCleanupBindingContext) {
    client->Chars.ClientCleanupBindingContext(client_ctx);
  }
  if (provider && provider->Chars.ProviderCleanupBindingContext) {
    provider->Chars.ProviderCleanupBindingContext(provider_ctx);
  }

  KIRQL irql;
  KeAcquireSpinLock(&g_nmr_lock, &irql);
  RemoveEntryList(&b->Link);
  KeReleaseSpinLock(&g_nmr_lock, irql);

  ExFreePool(b);

  if (
    client &&
    __atomic_sub_fetch(&client->ActiveBindings, 1, __ATOMIC_ACQ_REL) == 0
  ) {
    if (client->Deregistering) {
      KeSetEvent(&client->DoneEvent, IO_NO_INCREMENT, FALSE);
    }
  }
  if (
    provider &&
    __atomic_sub_fetch(&provider->ActiveBindings, 1, __ATOMIC_ACQ_REL) == 0
  ) {
    if (provider->Deregistering) {
      KeSetEvent(&provider->DoneEvent, IO_NO_INCREMENT, FALSE);
    }
  }
}

static void nmr_begin_detach(NMR_BINDING *b)
{
  if (!b->Attached) {
    nmr_finalize_binding(b);
    return;
  }

  NTSTATUS st_client = STATUS_SUCCESS;
  NTSTATUS st_prov = STATUS_SUCCESS;

  if (b->Client && b->Client->Chars.ClientDetachProvider) {
    st_client = b->Client->Chars.ClientDetachProvider(b->ClientBindingContext);
  }
  if (b->Provider && b->Provider->Chars.ProviderDetachClient) {
    st_prov = b->Provider->Chars.ProviderDetachClient(
      b->ProviderBindingContext
    );
  }

  KIRQL irql;
  BOOLEAN complete_now = FALSE;
  KeAcquireSpinLock(&g_nmr_lock, &irql);
  if (st_client != STATUS_PENDING) {
    b->ClientDetached = TRUE;
  }
  if (st_prov != STATUS_PENDING) {
    b->ProviderDetached = TRUE;
  }
  if (b->ClientDetached && b->ProviderDetached) {
    complete_now = TRUE;
  }
  KeReleaseSpinLock(&g_nmr_lock, irql);

  if (complete_now) {
    nmr_finalize_binding(b);
  }
}

static void nmr_try_bind(NMR_CLIENT *client, NMR_PROVIDER *provider)
{
  if (client->Deregistering || provider->Deregistering) {
    return;
  }
  if (memcmp(&client->NpiIdCopy, &provider->NpiIdCopy, sizeof(GUID)) != 0) {
    return;
  }

  NMR_BINDING *b = netio_alloc_zero(sizeof(*b), NETIO_NMR_TAG);
  if (!b) {
    return;
  }
  b->Client = client;
  b->Provider = provider;

  __atomic_add_fetch(&client->ActiveBindings, 1, __ATOMIC_ACQ_REL);
  __atomic_add_fetch(&provider->ActiveBindings, 1, __ATOMIC_ACQ_REL);

  KIRQL irql;
  KeAcquireSpinLock(&g_nmr_lock, &irql);
  InsertTailList(&g_nmr_bindings, &b->Link);
  KeReleaseSpinLock(&g_nmr_lock, irql);

  NTSTATUS st = NETIO_STATUS_NOINTERFACE;
  if (client->Chars.ClientAttachProvider) {
    st = client->Chars.ClientAttachProvider(
      (HANDLE)b, client->Context, &provider->Chars.ProviderRegistrationInstance
    );
  }

  if (!NT_SUCCESS(st) || !b->Attached) {
    KeAcquireSpinLock(&g_nmr_lock, &irql);
    RemoveEntryList(&b->Link);
    KeReleaseSpinLock(&g_nmr_lock, irql);
    ExFreePool(b);
    if (__atomic_sub_fetch(&client->ActiveBindings, 1, __ATOMIC_ACQ_REL) == 0 &&
        client->Deregistering) {
      KeSetEvent(&client->DoneEvent, IO_NO_INCREMENT, FALSE);
    }
    if (
      __atomic_sub_fetch(&provider->ActiveBindings, 1, __ATOMIC_ACQ_REL) == 0 &&
      provider->Deregistering
    ) {
      KeSetEvent(&provider->DoneEvent, IO_NO_INCREMENT, FALSE);
    }
  }
}

NTSTATUS NTAPI NmrClientAttachProvider(
  HANDLE nmr_binding_handle,
  PVOID client_binding_context,
  const void *client_dispatch,
  PVOID *provider_binding_context,
  const void **provider_dispatch
)
{
  if (!nmr_binding_handle || !provider_binding_context || !provider_dispatch) {
    return STATUS_INVALID_PARAMETER;
  }

  NMR_BINDING *b = (NMR_BINDING *)nmr_binding_handle;
  if (!b->Provider || !b->Client || !b->Provider->Chars.ProviderAttachClient) {
    return STATUS_INVALID_PARAMETER;
  }

  b->ClientBindingContext = client_binding_context;
  b->ClientDispatch = client_dispatch;

  PVOID prov_ctx = nullptr;
  const void *prov_disp = nullptr;
  NTSTATUS st = b->Provider->Chars.ProviderAttachClient(
    nmr_binding_handle,
    b->Provider->Context,
    &b->Client->Chars.ClientRegistrationInstance,
    client_binding_context,
    client_dispatch,
    &prov_ctx,
    &prov_disp
  );
  if (!NT_SUCCESS(st)) {
    return st;
  }

  b->ProviderBindingContext = prov_ctx;
  b->ProviderDispatch = prov_disp;
  b->Attached = TRUE;
  *provider_binding_context = prov_ctx;
  *provider_dispatch = prov_disp;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NmrRegisterProvider(
  const NETIO_NPI_PROVIDER_CHARACTERISTICS *provider_chars,
  PVOID provider_context,
  PHANDLE nmr_provider_handle
)
{
  netio_ensure_init();
  if (!provider_chars || !nmr_provider_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  if (
    !provider_chars->ProviderRegistrationInstance.NpiId ||
    !provider_chars->ProviderRegistrationInstance.ModuleId
  ) {
    return STATUS_INVALID_PARAMETER;
  }

  NMR_PROVIDER *prov = netio_alloc_zero(sizeof(*prov), NETIO_NMR_TAG);
  if (!prov) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  prov->Chars = *provider_chars;
  prov->NpiIdCopy = *provider_chars->ProviderRegistrationInstance.NpiId;
  prov->ModuleIdCopy = *provider_chars->ProviderRegistrationInstance.ModuleId;
  prov->Chars.ProviderRegistrationInstance.NpiId = &prov->NpiIdCopy;
  prov->Chars.ProviderRegistrationInstance.ModuleId = &prov->ModuleIdCopy;
  prov->Context = provider_context;
  prov->ActiveBindings = 1;
  KeInitializeEvent(&prov->DoneEvent, NotificationEvent, FALSE);

  NMR_CLIENT *matches[32];
  ULONG match_count = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_nmr_lock, &irql);
  InsertTailList(&g_nmr_providers, &prov->Link);
  for (
    PLIST_ENTRY e = g_nmr_clients.Flink;
    e != &g_nmr_clients && match_count < 32;
    e = e->Flink
  ) {
    NMR_CLIENT *c = CONTAINING_RECORD(e, NMR_CLIENT, Link);
    if (!c->Deregistering &&
        memcmp(&c->NpiIdCopy, &prov->NpiIdCopy, sizeof(GUID)) == 0) {
      matches[match_count++] = c;
    }
  }
  KeReleaseSpinLock(&g_nmr_lock, irql);

  *nmr_provider_handle = (HANDLE)prov;

  for (ULONG i = 0; i < match_count; i++) {
    nmr_try_bind(matches[i], prov);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NmrRegisterClient(
  const NETIO_NPI_CLIENT_CHARACTERISTICS *client_chars,
  PVOID client_context,
  PHANDLE nmr_client_handle
)
{
  netio_ensure_init();
  if (!client_chars || !nmr_client_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  if (
    !client_chars->ClientRegistrationInstance.NpiId ||
    !client_chars->ClientRegistrationInstance.ModuleId
  ) {
    return STATUS_INVALID_PARAMETER;
  }

  NMR_CLIENT *client = netio_alloc_zero(sizeof(*client), NETIO_NMR_TAG);
  if (!client) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  client->Chars = *client_chars;
  client->NpiIdCopy = *client_chars->ClientRegistrationInstance.NpiId;
  client->ModuleIdCopy = *client_chars->ClientRegistrationInstance.ModuleId;
  client->Chars.ClientRegistrationInstance.NpiId = &client->NpiIdCopy;
  client->Chars.ClientRegistrationInstance.ModuleId = &client->ModuleIdCopy;
  client->Context = client_context;
  client->ActiveBindings = 1;
  KeInitializeEvent(&client->DoneEvent, NotificationEvent, FALSE);

  NMR_PROVIDER *matches[32];
  ULONG match_count = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_nmr_lock, &irql);
  InsertTailList(&g_nmr_clients, &client->Link);
  for (
    PLIST_ENTRY e = g_nmr_providers.Flink;
    e != &g_nmr_providers && match_count < 32;
    e = e->Flink
  ) {
    NMR_PROVIDER *p = CONTAINING_RECORD(e, NMR_PROVIDER, Link);
    if (!p->Deregistering &&
        memcmp(&p->NpiIdCopy, &client->NpiIdCopy, sizeof(GUID)) == 0) {
      matches[match_count++] = p;
    }
  }
  KeReleaseSpinLock(&g_nmr_lock, irql);

  *nmr_client_handle = (HANDLE)client;

  for (ULONG i = 0; i < match_count; i++) {
    nmr_try_bind(client, matches[i]);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NmrDeregisterProvider(HANDLE nmr_provider_handle)
{
  netio_ensure_init();
  if (!nmr_provider_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  NMR_PROVIDER *prov = (NMR_PROVIDER *)nmr_provider_handle;

  NMR_BINDING *to_detach[32];
  ULONG detach_count = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_nmr_lock, &irql);
  if (prov->Deregistering) {
    KeReleaseSpinLock(&g_nmr_lock, irql);
    return STATUS_PENDING;
  }
  prov->Deregistering = TRUE;
  RemoveEntryList(&prov->Link);
  for (
    PLIST_ENTRY e = g_nmr_bindings.Flink;
    e != &g_nmr_bindings && detach_count < 32;
    e = e->Flink
  ) {
    NMR_BINDING *b = CONTAINING_RECORD(e, NMR_BINDING, Link);
    if (b->Provider == prov && !b->Detaching) {
      b->Detaching = TRUE;
      to_detach[detach_count++] = b;
    }
  }
  KeReleaseSpinLock(&g_nmr_lock, irql);

  for (ULONG i = 0; i < detach_count; i++) {
    nmr_begin_detach(to_detach[i]);
  }

  if (__atomic_sub_fetch(&prov->ActiveBindings, 1, __ATOMIC_ACQ_REL) == 0) {
    KeSetEvent(&prov->DoneEvent, IO_NO_INCREMENT, FALSE);
  }
  return STATUS_PENDING;
}

NTSTATUS NTAPI NmrDeregisterClient(HANDLE nmr_client_handle)
{
  netio_ensure_init();
  if (!nmr_client_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  NMR_CLIENT *client = (NMR_CLIENT *)nmr_client_handle;

  NMR_BINDING *to_detach[32];
  ULONG detach_count = 0;

  KIRQL irql;
  KeAcquireSpinLock(&g_nmr_lock, &irql);
  if (client->Deregistering) {
    KeReleaseSpinLock(&g_nmr_lock, irql);
    return STATUS_PENDING;
  }
  client->Deregistering = TRUE;
  RemoveEntryList(&client->Link);
  for (
    PLIST_ENTRY e = g_nmr_bindings.Flink;
    e != &g_nmr_bindings && detach_count < 32;
    e = e->Flink
  ) {
    NMR_BINDING *b = CONTAINING_RECORD(e, NMR_BINDING, Link);
    if (b->Client == client && !b->Detaching) {
      b->Detaching = TRUE;
      to_detach[detach_count++] = b;
    }
  }
  KeReleaseSpinLock(&g_nmr_lock, irql);

  for (ULONG i = 0; i < detach_count; i++) {
    nmr_begin_detach(to_detach[i]);
  }

  if (__atomic_sub_fetch(&client->ActiveBindings, 1, __ATOMIC_ACQ_REL) == 0) {
    KeSetEvent(&client->DoneEvent, IO_NO_INCREMENT, FALSE);
  }
  return STATUS_PENDING;
}

NTSTATUS NTAPI NmrWaitForProviderDeregisterComplete(HANDLE nmr_provider_handle)
{
  if (!nmr_provider_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  NMR_PROVIDER *prov = (NMR_PROVIDER *)nmr_provider_handle;
  KeWaitForSingleObject(
    &prov->DoneEvent, Executive, KernelMode, FALSE, nullptr
  );
  ExFreePool(prov);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NmrWaitForClientDeregisterComplete(HANDLE nmr_client_handle)
{
  if (!nmr_client_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  NMR_CLIENT *client = (NMR_CLIENT *)nmr_client_handle;
  KeWaitForSingleObject(
    &client->DoneEvent, Executive, KernelMode, FALSE, nullptr
  );
  ExFreePool(client);
  return STATUS_SUCCESS;
}

void NTAPI NmrClientDetachProviderComplete(HANDLE nmr_binding_handle)
{
  if (!nmr_binding_handle) {
    return;
  }
  NMR_BINDING *b = (NMR_BINDING *)nmr_binding_handle;
  BOOLEAN complete_now = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_nmr_lock, &irql);
  b->ClientDetached = TRUE;
  if (b->ClientDetached && b->ProviderDetached) {
    complete_now = TRUE;
  }
  KeReleaseSpinLock(&g_nmr_lock, irql);

  if (complete_now) {
    nmr_finalize_binding(b);
  }
}

void NTAPI NmrProviderDetachClientComplete(HANDLE nmr_binding_handle)
{
  if (!nmr_binding_handle) {
    return;
  }
  NMR_BINDING *b = (NMR_BINDING *)nmr_binding_handle;
  BOOLEAN complete_now = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_nmr_lock, &irql);
  b->ProviderDetached = TRUE;
  if (b->ClientDetached && b->ProviderDetached) {
    complete_now = TRUE;
  }
  KeReleaseSpinLock(&g_nmr_lock, irql);

  if (complete_now) {
    nmr_finalize_binding(b);
  }
}

static UCHAR *netio_mdl_va(PMDL mdl)
{
  if (!mdl) {
    return nullptr;
  }
  if (mdl->MdlFlags & (MDL_MAPPED_TO_SYSTEM_VA | MDL_SOURCE_IS_NONPAGED_POOL)) {
    return (UCHAR *)mdl->MappedSystemVa;
  }
  return (UCHAR *)MmMapLockedPagesSpecifyCache(
    mdl, KernelMode, MmCached, nullptr, FALSE, WSK_NORMAL_PAGE_PRIORITY
  );
}

NTSTATUS NTAPI RtlCopyBufferToMdl(
  const void *src,
  PMDL dst_mdl,
  SIZE_T dst_offset,
  SIZE_T bytes_to_copy,
  SIZE_T *bytes_copied
)
{
  if (bytes_copied) {
    *bytes_copied = 0;
  }
  if (!bytes_to_copy) {
    return STATUS_SUCCESS;
  }
  if (!src || !dst_mdl) {
    return STATUS_INVALID_PARAMETER;
  }

  PMDL cur = dst_mdl;
  SIZE_T off = dst_offset;
  while (cur && off >= cur->ByteCount) {
    off -= cur->ByteCount;
    cur = cur->Next;
  }

  const UCHAR *in = (const UCHAR *)src;
  SIZE_T remaining = bytes_to_copy;
  SIZE_T copied = 0;

  while (cur && remaining > 0) {
    UCHAR *va = netio_mdl_va(cur);
    if (!va) {
      if (bytes_copied) {
        *bytes_copied = copied;
      }
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    SIZE_T avail = cur->ByteCount - off;
    SIZE_T chunk = remaining < avail ? remaining : avail;
    memcpy(va + off, in + copied, chunk);
    copied += chunk;
    remaining -= chunk;
    off = 0;
    cur = cur->Next;
  }

  if (bytes_copied) {
    *bytes_copied = copied;
  }
  return remaining == 0 ? STATUS_SUCCESS : STATUS_BUFFER_OVERFLOW;
}

NTSTATUS NTAPI RtlCopyMdlToBuffer(
  PMDL src_mdl,
  SIZE_T src_offset,
  void *dst,
  SIZE_T bytes_to_copy,
  SIZE_T *bytes_copied
)
{
  if (bytes_copied) {
    *bytes_copied = 0;
  }
  if (!bytes_to_copy) {
    return STATUS_SUCCESS;
  }
  if (!src_mdl || !dst) {
    return STATUS_INVALID_PARAMETER;
  }

  PMDL cur = src_mdl;
  SIZE_T off = src_offset;
  while (cur && off >= cur->ByteCount) {
    off -= cur->ByteCount;
    cur = cur->Next;
  }

  UCHAR *out = (UCHAR *)dst;
  SIZE_T remaining = bytes_to_copy;
  SIZE_T copied = 0;

  while (cur && remaining > 0) {
    UCHAR *va = netio_mdl_va(cur);
    if (!va) {
      if (bytes_copied) {
        *bytes_copied = copied;
      }
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    SIZE_T avail = cur->ByteCount - off;
    SIZE_T chunk = remaining < avail ? remaining : avail;
    memcpy(out + copied, va + off, chunk);
    copied += chunk;
    remaining -= chunk;
    off = 0;
    cur = cur->Next;
  }

  if (bytes_copied) {
    *bytes_copied = copied;
  }
  return remaining == 0 ? STATUS_SUCCESS : STATUS_BUFFER_OVERFLOW;
}

NTSTATUS NTAPI RtlCopyMdlToMdl(
  PMDL src_mdl,
  SIZE_T src_offset,
  PMDL dst_mdl,
  SIZE_T dst_offset,
  SIZE_T bytes_to_copy,
  SIZE_T *bytes_copied
)
{
  if (bytes_copied) {
    *bytes_copied = 0;
  }
  if (!bytes_to_copy) {
    return STATUS_SUCCESS;
  }
  if (!src_mdl || !dst_mdl) {
    return STATUS_INVALID_PARAMETER;
  }

  PMDL sc = src_mdl;
  SIZE_T so = src_offset;
  while (sc && so >= sc->ByteCount) {
    so -= sc->ByteCount;
    sc = sc->Next;
  }

  PMDL dc = dst_mdl;
  SIZE_T d_off = dst_offset;
  while (dc && d_off >= dc->ByteCount) {
    d_off -= dc->ByteCount;
    dc = dc->Next;
  }

  SIZE_T remaining = bytes_to_copy;
  SIZE_T copied = 0;

  while (sc && dc && remaining > 0) {
    UCHAR *sva = netio_mdl_va(sc);
    UCHAR *dva = netio_mdl_va(dc);
    if (!sva || !dva) {
      if (bytes_copied) {
        *bytes_copied = copied;
      }
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    SIZE_T savail = sc->ByteCount - so;
    SIZE_T davail = dc->ByteCount - d_off;
    SIZE_T chunk = savail < davail ? savail : davail;
    if (chunk > remaining) {
      chunk = remaining;
    }
    memcpy(dva + d_off, sva + so, chunk);
    copied += chunk;
    remaining -= chunk;
    so += chunk;
    d_off += chunk;
    if (so >= sc->ByteCount) {
      so = 0;
      sc = sc->Next;
    }
    if (d_off >= dc->ByteCount) {
      d_off = 0;
      dc = dc->Next;
    }
  }

  if (bytes_copied) {
    *bytes_copied = copied;
  }
  return remaining == 0 ? STATUS_SUCCESS : STATUS_BUFFER_OVERFLOW;
}

NTSTATUS NTAPI RtlCopyMdlToMdlIndirect(
  PMDL src_mdl,
  SIZE_T src_offset,
  PMDL dst_mdl,
  SIZE_T dst_offset,
  SIZE_T bytes_to_copy,
  SIZE_T *bytes_copied
)
{
  return RtlCopyMdlToMdl(
    src_mdl, src_offset, dst_mdl, dst_offset, bytes_to_copy, bytes_copied
  );
}

ULONG NTAPI RtlCompute37Hash(ULONG seed, const UCHAR *data, ULONG length)
{
  for (ULONG i = 0; i < length; i++) {
    seed = seed * 37u + data[i];
  }
  return seed;
}

typedef struct _RTL_TOEPLITZ_HASH {
  ULONG *Table;
  UCHAR *Key;
  ULONG KeyLength;
  ULONG Pad;
} RTL_TOEPLITZ_HASH, *PRTL_TOEPLITZ_HASH;

NTSTATUS NTAPI RtlInitializeToeplitzHash(
  PRTL_TOEPLITZ_HASH hash,
  const UCHAR *key,
  ULONG key_length
)
{
  if (!hash || !key || key_length < 4) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG max_input = key_length - 4;
  SIZE_T table_entries = (SIZE_T)(max_input ? max_input : 1) * 2 * 16;
  ULONG *tbl = netio_alloc_zero(table_entries * sizeof(ULONG), NETIO_HASH_TAG);
  UCHAR *kcopy = netio_alloc_zero(key_length, NETIO_HASH_TAG);
  if (!tbl || !kcopy) {
    if (tbl) {
      ExFreePool(tbl);
    }
    if (kcopy) {
      ExFreePool(kcopy);
    }
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  memcpy(kcopy, key, key_length);

  for (ULONG byte_idx = 0; byte_idx < max_input; byte_idx++) {
    for (ULONG nib = 0; nib < 2; nib++) {
      for (ULONG val = 0; val < 16; val++) {
        ULONG acc = 0;
        for (ULONG bit = 0; bit < 4; bit++) {
          if (val & (1u << (3u - bit))) {
            ULONG bit_pos = byte_idx * 8u + nib * 4u + bit;
            ULONG word = 0;
            for (ULONG k = 0; k < 32; k++) {
              ULONG pos = bit_pos + k;
              ULONG b_i = pos >> 3;
              ULONG b_off = 7u - (pos & 7u);
              if (b_i < key_length && ((kcopy[b_i] >> b_off) & 1u)) {
                word |= 1u << (31u - k);
              }
            }
            acc ^= word;
          }
        }
        tbl[(byte_idx * 2u + nib) * 16u + val] = acc;
      }
    }
  }

  hash->Table = tbl;
  hash->Key = kcopy;
  hash->KeyLength = key_length;
  hash->Pad = 0;
  return STATUS_SUCCESS;
}

ULONG NTAPI RtlComputeToeplitzHash(
  const RTL_TOEPLITZ_HASH *hash,
  const UCHAR *input,
  LONG input_length,
  ULONG input_offset
)
{
  if (!hash || !hash->Table || !input || input_length <= 0) {
    return 0;
  }
  ULONG max_input = hash->KeyLength > 4 ? hash->KeyLength - 4 : 0;
  ULONG res = 0;
  for (LONG i = 0; i < input_length; i++) {
    ULONG idx = input_offset + (ULONG)i;
    if (idx >= max_input) {
      break;
    }
    UCHAR b = input[i];
    res ^= hash->Table[(idx * 2u) * 16u + (b >> 4)];
    res ^= hash->Table[(idx * 2u + 1u) * 16u + (b & 0xFu)];
  }
  return res;
}

void NTAPI RtlCleanupToeplitzHash(PRTL_TOEPLITZ_HASH hash)
{
  if (!hash) {
    return;
  }
  if (hash->Table) {
    ExFreePool(hash->Table);
  }
  if (hash->Key) {
    ExFreePool(hash->Key);
  }
  memset(hash, 0, sizeof(*hash));
}

NTSTATUS NTAPI RtlReinitializeToeplitzHash(
  PRTL_TOEPLITZ_HASH hash,
  const UCHAR *key,
  ULONG key_length
)
{
  if (!hash || !key || key_length < 4) {
    return STATUS_INVALID_PARAMETER;
  }
  RtlCleanupToeplitzHash(hash);
  return RtlInitializeToeplitzHash(hash, key, key_length);
}

typedef struct _RTL_START_STOP_ROUTINE {
  ULONG64 Flag;
  NTSTATUS(NTAPI *Start)(void);
  void(NTAPI *Stop)(void);
} RTL_START_STOP_ROUTINE;

NTSTATUS NTAPI RtlInvokeStartRoutines(
  const RTL_START_STOP_ROUTINE *routines,
  ULONG count,
  ULONG64 *started_mask
)
{
  if (!routines || !started_mask) {
    return STATUS_INVALID_PARAMETER;
  }
  for (ULONG i = 0; i < count; i++) {
    if ((*started_mask & routines[i].Flag) == 0) {
      NTSTATUS st = STATUS_SUCCESS;
      if (routines[i].Start) {
        st = routines[i].Start();
      }
      if (!NT_SUCCESS(st)) {
        return st;
      }
      *started_mask |= routines[i].Flag;
    }
  }
  return STATUS_SUCCESS;
}

void NTAPI RtlInvokeStopRoutines(
  const RTL_START_STOP_ROUTINE *routines,
  ULONG count,
  ULONG64 *started_mask
)
{
  if (!routines || !started_mask) {
    return;
  }
  for (LONG i = (LONG)count - 1; i >= 0; i--) {
    if ((*started_mask & routines[i].Flag) != 0) {
      if (routines[i].Stop) {
        routines[i].Stop();
      }
      *started_mask &= ~routines[i].Flag;
    }
  }
}

typedef struct _RTL_TIMER_WHEEL_SLOT {
  LIST_ENTRY ListHead;
  ULONG MinTick;
  ULONG Pad;
} RTL_TIMER_WHEEL_SLOT;

typedef struct _RTL_TIMER_WHEEL {
  ULONG CurrentProcessedTick;
  ULONG CurrentTick;
  ULONG NextExpirationTick;
  ULONG Pad0;
  PLIST_ENTRY Cursor;
  USHORT SlotMask;
  USHORT TimerCount;
  USHORT Version;
  USHORT Flags;
  ULONG EnumSlotIndex;
  ULONG ActiveCount;
  LIST_ENTRY EnumLink;
  RTL_TIMER_WHEEL_SLOT Slots[1];
} RTL_TIMER_WHEEL, *PRTL_TIMER_WHEEL;

typedef struct _RTL_TIMER_WHEEL_ENTRY {
  LIST_ENTRY Link;
  ULONG EarliestTick;
  ULONG TimerTicks[1];
} RTL_TIMER_WHEEL_ENTRY, *PRTL_TIMER_WHEEL_ENTRY;

MIME_STATIC_ASSERT(sizeof(RTL_TIMER_WHEEL_SLOT) == 0x18, "timer wheel slot");
MIME_FIELD_AT(RTL_TIMER_WHEEL, SlotMask, 0x18);
MIME_FIELD_AT(RTL_TIMER_WHEEL, TimerCount, 0x1A);
MIME_FIELD_AT(RTL_TIMER_WHEEL, EnumLink, 0x28);
MIME_FIELD_AT(RTL_TIMER_WHEEL, Slots, 0x38);

static inline BOOLEAN tick_before(ULONG a, ULONG b)
{
  return (LONG)(a - b) < 0;
}

static inline BOOLEAN tick_le(ULONG a, ULONG b)
{
  return (LONG)(a - b) <= 0;
}

static void tw_recompute_slot_min(
  PRTL_TIMER_WHEEL wheel,
  RTL_TIMER_WHEEL_SLOT *slot
)
{
  ULONG best = 0;
  for (
    PLIST_ENTRY e = slot->ListHead.Flink;
    e != &slot->ListHead;
    e = e->Flink
  ) {
    if (e == &wheel->EnumLink) {
      continue;
    }
    PRTL_TIMER_WHEEL_ENTRY entry =
      CONTAINING_RECORD(e, RTL_TIMER_WHEEL_ENTRY, Link);
    if (!best || tick_before(entry->EarliestTick, best)) {
      best = entry->EarliestTick;
    }
  }
  slot->MinTick = best;
}

static void tw_insert_entry(
  PRTL_TIMER_WHEEL wheel,
  PRTL_TIMER_WHEEL_ENTRY entry,
  ULONG tick
)
{
  ULONG t = tick ? tick : 1;
  if (tick_before(t, wheel->CurrentProcessedTick)) {
    t = wheel->CurrentProcessedTick;
  }
  entry->EarliestTick = t;
  RTL_TIMER_WHEEL_SLOT *slot = &wheel->Slots[t & wheel->SlotMask];
  InsertTailList(&slot->ListHead, &entry->Link);
  wheel->ActiveCount++;
  if (!slot->MinTick || tick_before(t, slot->MinTick)) {
    slot->MinTick = t;
  }
  if (
    (wheel->Flags & 1u) &&
    (!wheel->NextExpirationTick || tick_before(t, wheel->NextExpirationTick))
  ) {
    wheel->NextExpirationTick = t;
  }
}

static void tw_remove_entry_min_update(
  PRTL_TIMER_WHEEL wheel,
  RTL_TIMER_WHEEL_SLOT *slot,
  ULONG old_tick
)
{
  if (wheel->ActiveCount > 0) {
    wheel->ActiveCount--;
  }
  if (slot->ListHead.Flink == &slot->ListHead) {
    slot->MinTick = 0;
  }
  else if (slot->MinTick == old_tick) {
    tw_recompute_slot_min(wheel, slot);
  }
}

BOOLEAN NTAPI RtlInitializeTimerWheel(
  PRTL_TIMER_WHEEL wheel,
  USHORT slot_count,
  USHORT timer_count,
  ULONG max_tick,
  ULONG initial_tick
)
{
  if (!wheel || timer_count < 1 || timer_count > 0x4000) {
    return FALSE;
  }
  if (
    slot_count < 4 ||
    slot_count > 0x8000 ||
    (slot_count & (slot_count - 1))
  ) {
    return FALSE;
  }

  SIZE_T total_size =
    offsetof(RTL_TIMER_WHEEL, Slots) +
    (SIZE_T)slot_count * sizeof(RTL_TIMER_WHEEL_SLOT);
  memset(wheel, 0, total_size);

  ULONG start = initial_tick ? initial_tick : 1;
  wheel->CurrentProcessedTick = start;
  wheel->CurrentTick = start;
  wheel->NextExpirationTick = 0;
  wheel->SlotMask = (USHORT)(slot_count - 1);
  wheel->TimerCount = timer_count;
  wheel->Version = 1;
  wheel->Flags = 1;

  for (ULONG i = 0; i < slot_count; i++) {
    InitializeListHead(&wheel->Slots[i].ListHead);
    wheel->Slots[i].MinTick = 0;
  }
  wheel->Cursor = &wheel->Slots[start & wheel->SlotMask].ListHead;
  InitializeListHead(&wheel->EnumLink);
  return TRUE;
}

void NTAPI RtlCleanupTimerWheel(PRTL_TIMER_WHEEL wheel)
{
  if (!wheel) {
    return;
  }
  if (wheel->EnumLink.Flink && wheel->EnumLink.Flink != &wheel->EnumLink) {
    RemoveEntryList(&wheel->EnumLink);
    InitializeListHead(&wheel->EnumLink);
  }
  wheel->ActiveCount = 0;
  wheel->NextExpirationTick = 0;
  wheel->Flags = 0;
  wheel->Cursor = nullptr;
}

BOOLEAN NTAPI RtlInitializeTimerWheelEntry(
  PRTL_TIMER_WHEEL wheel,
  PRTL_TIMER_WHEEL_ENTRY entry,
  ULONG tick,
  BOOLEAN insert
)
{
  if (!wheel || !entry) {
    return FALSE;
  }
  InitializeListHead(&entry->Link);
  entry->EarliestTick = 0;
  if (!insert) {
    return FALSE;
  }
  tw_insert_entry(wheel, entry, tick);
  return TRUE;
}

void NTAPI RtlCleanupTimerWheelEntry(
  PRTL_TIMER_WHEEL wheel,
  PRTL_TIMER_WHEEL_ENTRY entry,
  BOOLEAN *was_inserted
)
{
  if (was_inserted) {
    *was_inserted = FALSE;
  }
  if (!wheel || !entry) {
    return;
  }
  if (entry->EarliestTick != 0 && entry->Link.Flink != &entry->Link) {
    if (wheel->Cursor == &entry->Link) {
      wheel->Cursor = entry->Link.Blink;
    }
    ULONG old_tick = entry->EarliestTick;
    RemoveEntryList(&entry->Link);
    InitializeListHead(&entry->Link);
    entry->EarliestTick = 0;
    tw_remove_entry_min_update(
      wheel, &wheel->Slots[old_tick & wheel->SlotMask], old_tick
    );
    wheel->Flags &= ~1u;
    if (was_inserted) {
      *was_inserted = TRUE;
    }
  }
}

static ULONG tw_find_min_entry_tick(
  PRTL_TIMER_WHEEL wheel,
  PRTL_TIMER_WHEEL_ENTRY entry
)
{
  ULONG best = 0;
  for (ULONG i = 0; i < wheel->TimerCount; i++) {
    ULONG t = entry->TimerTicks[i];
    if (t && (!best || tick_before(t, best))) {
      best = t;
    }
  }
  return best;
}

void NTAPI RtlIndicateTimerWheelEntryTimerStart(
  PRTL_TIMER_WHEEL wheel,
  PRTL_TIMER_WHEEL_ENTRY entry
)
{
  if (!wheel || !entry) {
    return;
  }

  ULONG best = tw_find_min_entry_tick(wheel, entry);
  if (entry->Link.Flink != &entry->Link) {
    ULONG old_tick = entry->EarliestTick;
    if (best && best == old_tick) {
      return;
    }
    if (wheel->Cursor == &entry->Link) {
      wheel->Cursor = entry->Link.Blink;
    }
    RemoveEntryList(&entry->Link);
    InitializeListHead(&entry->Link);
    entry->EarliestTick = 0;
    tw_remove_entry_min_update(
      wheel, &wheel->Slots[old_tick & wheel->SlotMask], old_tick
    );
  }
  if (best) {
    tw_insert_entry(wheel, entry, best);
  }
}

void NTAPI RtlReturnTimerWheelEntry(
  PRTL_TIMER_WHEEL wheel,
  PRTL_TIMER_WHEEL_ENTRY entry
)
{
  RtlIndicateTimerWheelEntryTimerStart(wheel, entry);
}

PRTL_TIMER_WHEEL_ENTRY NTAPI RtlGetNextExpiredTimerWheelEntry(
  PRTL_TIMER_WHEEL wheel
)
{
  if (!wheel || wheel->CurrentTick == 0 || wheel->ActiveCount == 0) {
    if (wheel && wheel->CurrentTick != 0 &&
        tick_before(wheel->CurrentProcessedTick, wheel->CurrentTick)) {
      wheel->CurrentProcessedTick = wheel->CurrentTick;
      wheel->Cursor =
        &wheel->Slots[wheel->CurrentProcessedTick & wheel->SlotMask].ListHead;
    }
    return nullptr;
  }

  ULONG max_steps = (ULONG)wheel->SlotMask + 2;
  ULONG steps = 0;

  while (tick_le(wheel->CurrentProcessedTick, wheel->CurrentTick) &&
         steps < max_steps) {
    RTL_TIMER_WHEEL_SLOT *slot =
      &wheel->Slots[wheel->CurrentProcessedTick & wheel->SlotMask];
    if (slot->MinTick != 0 && tick_le(slot->MinTick, wheel->CurrentTick)) {
      PLIST_ENTRY cur = wheel->Cursor
        ? wheel->Cursor->Flink
        : slot->ListHead.Flink;

      while (cur != &slot->ListHead) {
        if (cur == &wheel->EnumLink) {
          wheel->Cursor = cur;
          cur = cur->Flink;
          continue;
        }
        PRTL_TIMER_WHEEL_ENTRY entry =
          CONTAINING_RECORD(cur, RTL_TIMER_WHEEL_ENTRY, Link);
        if (tick_le(entry->EarliestTick, wheel->CurrentTick)) {
          ULONG old_tick = entry->EarliestTick;
          wheel->Cursor = cur->Blink;
          RemoveEntryList(&entry->Link);
          InitializeListHead(&entry->Link);
          entry->EarliestTick = 0;
          tw_remove_entry_min_update(wheel, slot, old_tick);
          return entry;
        }
        wheel->Cursor = cur;
        cur = cur->Flink;
      }
    }

    if (wheel->CurrentProcessedTick == wheel->CurrentTick) {
      break;
    }
    wheel->CurrentProcessedTick++;
    if (wheel->CurrentProcessedTick == 0) {
      wheel->CurrentProcessedTick = 1;
    }
    wheel->Cursor =
      &wheel->Slots[wheel->CurrentProcessedTick & wheel->SlotMask].ListHead;
    steps++;
  }

  return nullptr;
}

BOOLEAN NTAPI RtlUpdateCurrentTimerWheelTick(
  PRTL_TIMER_WHEEL wheel,
  ULONG new_tick
)
{
  if (!wheel) {
    return FALSE;
  }
  if ((LONG)(new_tick - wheel->CurrentTick) <= 0) {
    return FALSE;
  }
  wheel->CurrentTick = new_tick ? new_tick : 1;
  wheel->Flags &= ~1u;
  return TRUE;
}

ULONG NTAPI RtlGetNextExpirationTimerWheelTick(PRTL_TIMER_WHEEL wheel)
{
  if (!wheel || wheel->ActiveCount == 0) {
    if (wheel) {
      wheel->NextExpirationTick = 0;
      wheel->Flags |= 1u;
    }
    return 0;
  }
  if (wheel->Flags & 1u) {
    if (!wheel->NextExpirationTick ||
        (LONG)(wheel->NextExpirationTick - wheel->CurrentTick) > 0) {
      return wheel->NextExpirationTick;
    }
  }

  ULONG best = 0;
  ULONG count = (ULONG)wheel->SlotMask + 1;
  for (ULONG i = 0; i < count; i++) {
    ULONG m = wheel->Slots[i].MinTick;
    if (m && (!best || tick_before(m, best))) {
      best = m;
    }
  }
  wheel->NextExpirationTick = best;
  wheel->Flags |= 1u;
  return best;
}

BOOLEAN NTAPI RtlSuspendTimerWheel(PRTL_TIMER_WHEEL wheel)
{
  if (!wheel || wheel->ActiveCount != 0) {
    return FALSE;
  }
  wheel->CurrentTick = 0;
  return TRUE;
}

void NTAPI RtlResumeTimerWheel(PRTL_TIMER_WHEEL wheel, ULONG tick)
{
  if (!wheel || wheel->CurrentTick != 0) {
    return;
  }
  ULONG t = tick ? tick : 1;
  wheel->CurrentProcessedTick = t;
  wheel->CurrentTick = t;
  wheel->Cursor = &wheel->Slots[t & wheel->SlotMask].ListHead;
}

BOOLEAN NTAPI RtlIsTimerWheelSuspended(const RTL_TIMER_WHEEL *wheel)
{
  return wheel && wheel->CurrentTick == 0;
}

void NTAPI RtlInitializeTimerWheelEnumeration(PRTL_TIMER_WHEEL wheel)
{
  if (!wheel || wheel->EnumLink.Flink != &wheel->EnumLink) {
    return;
  }
  ULONG idx = wheel->CurrentTick & wheel->SlotMask;
  wheel->EnumSlotIndex = idx;
  InsertHeadList(&wheel->Slots[idx].ListHead, &wheel->EnumLink);
}

PRTL_TIMER_WHEEL_ENTRY NTAPI RtlEnumerateNextTimerWheelEntry(
  PRTL_TIMER_WHEEL wheel
)
{
  if (!wheel) {
    return nullptr;
  }

  ULONG start_idx = wheel->CurrentTick & wheel->SlotMask;
  for (;;) {
    RTL_TIMER_WHEEL_SLOT *slot = &wheel->Slots[wheel->EnumSlotIndex];
    PLIST_ENTRY next = wheel->EnumLink.Flink;
    if (next != &slot->ListHead) {
      RemoveEntryList(&wheel->EnumLink);
      InsertHeadList(next, &wheel->EnumLink);
      return CONTAINING_RECORD(next, RTL_TIMER_WHEEL_ENTRY, Link);
    }

    ULONG next_idx = (wheel->EnumSlotIndex + 1) & wheel->SlotMask;
    RemoveEntryList(&wheel->EnumLink);
    InitializeListHead(&wheel->EnumLink);
    if (next_idx == start_idx) {
      return nullptr;
    }
    wheel->EnumSlotIndex = next_idx;
    InsertHeadList(&wheel->Slots[next_idx].ListHead, &wheel->EnumLink);
  }
}

void NTAPI RtlEndTimerWheelEnumeration(PRTL_TIMER_WHEEL wheel)
{
  if (!wheel) {
    return;
  }
  if (wheel->EnumLink.Flink != &wheel->EnumLink) {
    RemoveEntryList(&wheel->EnumLink);
    InitializeListHead(&wheel->EnumLink);
  }
}

typedef struct _NETIO_BALANCED_LINKS {
  struct _NETIO_BALANCED_LINKS *Parent;
  struct _NETIO_BALANCED_LINKS *LeftChild;
  struct _NETIO_BALANCED_LINKS *RightChild;
  CHAR Balance;
  UCHAR Reserved[3];
} NETIO_BALANCED_LINKS, *PNETIO_BALANCED_LINKS;

typedef struct _NETIO_AVL_TABLE {
  NETIO_BALANCED_LINKS BalancedRoot;
  PVOID OrderedPointer;
  ULONG WhichOrderedElement;
  ULONG NumberGenericTableElements;
  ULONG DepthOfTree;
  PNETIO_BALANCED_LINKS RestartKey;
  ULONG DeleteCount;
} NETIO_AVL_TABLE, *PNETIO_AVL_TABLE;

void NTAPI RtlInsertElementGenericTableBasicAvl(
  PNETIO_AVL_TABLE table,
  PNETIO_BALANCED_LINKS node,
  PNETIO_BALANCED_LINKS parent,
  ULONG search_result
)
{
  if (!table || !node) {
    return;
  }
  memset(node, 0, sizeof(*node));
  table->NumberGenericTableElements++;
  if (search_result == 0) {
    table->BalancedRoot.RightChild = node;
    node->Parent = &table->BalancedRoot;
    table->DepthOfTree = 1;
    return;
  }
  if (search_result == 2) {
    parent->LeftChild = node;
    node->Parent = parent;
  }
  else {
    parent->RightChild = node;
    node->Parent = parent;
  }
}

void NTAPI RtlDeleteElementGenericTableBasicAvl(
  PNETIO_AVL_TABLE table,
  PNETIO_BALANCED_LINKS node
)
{
  if (!table || !node) {
    return;
  }
  if (table->RestartKey == node) {
    table->RestartKey = nullptr;
  }
  table->DeleteCount++;

  PNETIO_BALANCED_LINKS rep = nullptr;
  if (!node->LeftChild) {
    rep = node->RightChild;
  }
  else if (!node->RightChild) {
    rep = node->LeftChild;
  }
  else {
    PNETIO_BALANCED_LINKS succ = node->RightChild;
    while (succ->LeftChild) {
      succ = succ->LeftChild;
    }
    if (succ->Parent != node) {
      succ->Parent->LeftChild = succ->RightChild;
      if (succ->RightChild) {
        succ->RightChild->Parent = succ->Parent;
      }
      succ->RightChild = node->RightChild;
      succ->RightChild->Parent = succ;
    }
    succ->LeftChild = node->LeftChild;
    succ->LeftChild->Parent = succ;
    rep = succ;
  }

  PNETIO_BALANCED_LINKS p = node->Parent;
  if (p) {
    if (p->LeftChild == node) {
      p->LeftChild = rep;
    }
    else {
      p->RightChild = rep;
    }
  }
  if (rep) {
    rep->Parent = p;
  }

  if (table->NumberGenericTableElements > 0) {
    table->NumberGenericTableElements--;
  }
  table->OrderedPointer = nullptr;
  table->WhichOrderedElement = 0;
}

#define PT_HASH_BUCKETS 256u
#define PT_HASH_MASK (PT_HASH_BUCKETS - 1u)

typedef struct _PT_NODE {
  struct _PT_NODE *ParentMatch;
  LIST_ENTRY ListLink;
  PVOID Data;
  struct _PT_NODE *HashNext;
  USHORT ChildCount;
  USHORT KeyBitLen;
  UCHAR Key[1];
} PT_NODE;

MIME_FIELD_AT(PT_NODE, Data, 0x18);
MIME_FIELD_AT(PT_NODE, KeyBitLen, 0x2A);
MIME_FIELD_AT(PT_NODE, Key, 0x2C);

typedef struct _PT_TABLE {
  ULONG KeySizeBytes;
  ULONG Pad0;
  ULONG Pad1;
  ULONG NumNodes;
  LIST_ENTRY Nodes;
  PT_NODE **ExactBuckets;
  ULONG64 ActiveLenMask[2];
  USHORT LenCounts[129];
  USHORT MaxActiveBitLen;
} PT_TABLE;

MIME_FIELD_AT(PT_TABLE, NumNodes, 0x0C);

static BOOLEAN pt_bits_equal(
  const UCHAR *a,
  const UCHAR *b,
  USHORT bit_len
)
{
  USHORT full = bit_len >> 3;
  USHORT rem = bit_len & 7u;
  if (full && memcmp(a, b, full) != 0) {
    return FALSE;
  }
  if (rem) {
    UCHAR mask = (UCHAR)(0xFFu << (8u - rem));
    if ((a[full] & mask) != (b[full] & mask)) {
      return FALSE;
    }
  }
  return TRUE;
}

static ULONG pt_hash_prefix(const UCHAR *key, USHORT bit_len)
{
  ULONG h = 2166136261u ^ (ULONG)bit_len;
  USHORT full = bit_len >> 3;
  USHORT rem = bit_len & 7u;
  for (USHORT i = 0; i < full; i++) {
    h ^= (ULONG)key[i];
    h *= 16777619u;
  }
  if (rem) {
    UCHAR mask = (UCHAR)(0xFFu << (8u - rem));
    h ^= (ULONG)(key[full] & mask);
    h *= 16777619u;
  }
  return (h ^ (h >> 16)) & PT_HASH_MASK;
}

static PT_NODE *pt_find_exact_fast(
  const PT_TABLE *tbl,
  const UCHAR *key,
  USHORT bit_len
)
{
  if (!tbl->ExactBuckets) {
    return nullptr;
  }
  ULONG b = pt_hash_prefix(key, bit_len);
  for (PT_NODE *cur = tbl->ExactBuckets[b]; cur; cur = cur->HashNext) {
    if (cur->KeyBitLen == bit_len && pt_bits_equal(cur->Key, key, bit_len)) {
      return cur;
    }
  }
  return nullptr;
}

static PT_NODE *pt_find_longest_under(
  const PT_TABLE *tbl,
  const UCHAR *key,
  USHORT max_bit_len
)
{
  if (tbl->NumNodes == 0) {
    return nullptr;
  }

  USHORT cap = tbl->KeySizeBytes * 8u;
  if (max_bit_len < cap) {
    cap = max_bit_len;
  }

  if (cap <= 128 && tbl->ExactBuckets) {
    if (cap == 128 && tbl->LenCounts[128] > 0) {
      PT_NODE *hit = pt_find_exact_fast(tbl, key, 128);
      if (hit) {
        return hit;
      }
      cap = 127;
    }

    if (cap >= 64) {
      ULONG64 hi = tbl->ActiveLenMask[1];
      ULONG shift = 127u - (ULONG)cap;
      if (shift < 64) {
        hi &= (~0ull >> shift);
      }
      while (hi) {
        USHORT bit = (USHORT)(127 - __builtin_clzll(hi));
        PT_NODE *hit = pt_find_exact_fast(tbl, key, bit);
        if (hit) {
          return hit;
        }
        hi &= ~(1ull << (bit - 64));
      }
      cap = 63;
    }

    ULONG64 lo = tbl->ActiveLenMask[0];
    ULONG shift = 63u - (ULONG)cap;
    if (shift < 64) {
      lo &= (~0ull >> shift);
    }
    while (lo) {
      USHORT bit = (USHORT)(63 - __builtin_clzll(lo));
      PT_NODE *hit = pt_find_exact_fast(tbl, key, bit);
      if (hit) {
        return hit;
      }
      lo &= ~(1ull << bit);
    }
    return nullptr;
  }

  PT_NODE *best = nullptr;
  for (PLIST_ENTRY e = tbl->Nodes.Flink; e != &tbl->Nodes; e = e->Flink) {
    PT_NODE *cur = CONTAINING_RECORD(e, PT_NODE, ListLink);
    if (cur->KeyBitLen <= max_bit_len &&
        pt_bits_equal(cur->Key, key, cur->KeyBitLen)) {
      if (!best || cur->KeyBitLen > best->KeyBitLen) {
        best = cur;
      }
    }
  }
  return best;
}

static void pt_len_inc(PT_TABLE *tbl, USHORT bit_len)
{
  if (bit_len <= 128) {
    if (tbl->LenCounts[bit_len] == 0 && bit_len < 128) {
      tbl->ActiveLenMask[bit_len >> 6] |= (1ull << (bit_len & 63u));
    }
    tbl->LenCounts[bit_len]++;
  }
  if (bit_len > tbl->MaxActiveBitLen) {
    tbl->MaxActiveBitLen = bit_len;
  }
}

static void pt_len_dec(PT_TABLE *tbl, USHORT bit_len)
{
  if (bit_len <= 128 && tbl->LenCounts[bit_len] > 0) {
    tbl->LenCounts[bit_len]--;
    if (tbl->LenCounts[bit_len] == 0 && bit_len < 128) {
      tbl->ActiveLenMask[bit_len >> 6] &= ~(1ull << (bit_len & 63u));
    }
  }
}

NTSTATUS NTAPI PtCreateTable(ULONG key_size_bytes, PT_TABLE **table_out)
{
  if (!key_size_bytes || !table_out) {
    return STATUS_INVALID_PARAMETER;
  }
  PT_TABLE *tbl = netio_alloc_zero(sizeof(*tbl), NETIO_PT_TAG);
  if (!tbl) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  tbl->ExactBuckets = netio_alloc_zero(
    PT_HASH_BUCKETS * sizeof(PT_NODE *), NETIO_PT_TAG
  );
  if (!tbl->ExactBuckets) {
    ExFreePool(tbl);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  InitializeListHead(&tbl->Nodes);
  tbl->KeySizeBytes = key_size_bytes;
  tbl->NumNodes = 0;
  *table_out = tbl;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PtDestroyTable(PT_TABLE **table_ptr)
{
  if (!table_ptr || !*table_ptr) {
    return STATUS_INVALID_PARAMETER;
  }
  PT_TABLE *tbl = *table_ptr;
  if (tbl->NumNodes != 0) {
    return STATUS_INVALID_PARAMETER;
  }
  if (tbl->ExactBuckets) {
    ExFreePool(tbl->ExactBuckets);
  }
  ExFreePool(tbl);
  *table_ptr = nullptr;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PtInsertEntry(
  PT_TABLE *tbl,
  const UCHAR *key,
  USHORT key_bit_len,
  PVOID data,
  PT_NODE **handle_out
)
{
  if (!tbl || (!key && key_bit_len > 0)) {
    return STATUS_INVALID_PARAMETER;
  }
  if (key_bit_len > tbl->KeySizeBytes * 8u) {
    return STATUS_INVALID_PARAMETER;
  }

  if (pt_find_exact_fast(tbl, key, key_bit_len)) {
    return STATUS_OBJECT_NAME_COLLISION;
  }

  PT_NODE *node = netio_alloc_zero(
    offsetof(PT_NODE, Key) + tbl->KeySizeBytes, NETIO_PT_TAG
  );
  if (!node) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  node->Data = data;
  node->KeyBitLen = key_bit_len;
  if (key_bit_len > 0) {
    USHORT bytes = (USHORT)((key_bit_len + 7u) >> 3);
    memcpy(node->Key, key, bytes);
    USHORT rem = key_bit_len & 7u;
    if (rem) {
      node->Key[bytes - 1] &= (UCHAR)(0xFFu << (8u - rem));
    }
  }

  PT_NODE *parent = key_bit_len > 0
    ? pt_find_longest_under(tbl, node->Key, (USHORT)(key_bit_len - 1u))
    : nullptr;
  node->ParentMatch = parent;
  if (parent) {
    parent->ChildCount++;
  }

  if (key_bit_len < tbl->MaxActiveBitLen) {
    for (PLIST_ENTRY e = tbl->Nodes.Flink; e != &tbl->Nodes; e = e->Flink) {
      PT_NODE *cand = CONTAINING_RECORD(e, PT_NODE, ListLink);
      if (cand->KeyBitLen <= key_bit_len) {
        continue;
      }
      if (cand->ParentMatch && cand->ParentMatch->KeyBitLen >= key_bit_len) {
        continue;
      }
      if (pt_bits_equal(node->Key, cand->Key, key_bit_len)) {
        if (cand->ParentMatch && cand->ParentMatch->ChildCount > 0) {
          cand->ParentMatch->ChildCount--;
        }
        cand->ParentMatch = node;
        node->ChildCount++;
      }
    }
  }

  ULONG b = pt_hash_prefix(node->Key, key_bit_len);
  node->HashNext = tbl->ExactBuckets[b];
  tbl->ExactBuckets[b] = node;
  InsertTailList(&tbl->Nodes, &node->ListLink);
  tbl->NumNodes++;
  pt_len_inc(tbl, key_bit_len);
  if (handle_out) {
    *handle_out = node;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PtDeleteEntry(PT_TABLE *tbl, PT_NODE **handle_ptr)
{
  if (!tbl || !handle_ptr || !*handle_ptr) {
    return STATUS_INVALID_PARAMETER;
  }
  PT_NODE *node = *handle_ptr;
  PT_NODE *parent = node->ParentMatch;

  ULONG b = pt_hash_prefix(node->Key, node->KeyBitLen);
  PT_NODE **pp = &tbl->ExactBuckets[b];
  while (*pp) {
    if (*pp == node) {
      *pp = node->HashNext;
      break;
    }
    pp = &(*pp)->HashNext;
  }

  RemoveEntryList(&node->ListLink);
  if (parent && parent->ChildCount > 0) {
    parent->ChildCount--;
  }
  if (node->ChildCount > 0) {
    for (PLIST_ENTRY e = tbl->Nodes.Flink; e != &tbl->Nodes; e = e->Flink) {
      PT_NODE *cand = CONTAINING_RECORD(e, PT_NODE, ListLink);
      if (cand->ParentMatch == node) {
        cand->ParentMatch = parent;
        if (parent) {
          parent->ChildCount++;
        }
      }
    }
  }

  pt_len_dec(tbl, node->KeyBitLen);
  if (tbl->NumNodes > 0) {
    tbl->NumNodes--;
  }
  ExFreePool(node);
  *handle_ptr = nullptr;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PtGetExactMatch(
  PT_TABLE *tbl,
  const UCHAR *key,
  USHORT key_bit_len,
  PT_NODE **handle_out
)
{
  if (!tbl || !handle_out) {
    return STATUS_INVALID_PARAMETER;
  }
  PT_NODE *hit = pt_find_exact_fast(tbl, key, key_bit_len);
  *handle_out = hit;
  return hit ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

NTSTATUS NTAPI PtGetLongestMatch(
  PT_TABLE *tbl,
  const UCHAR *key,
  PT_NODE **handle_out
)
{
  if (!tbl || !key || !handle_out) {
    return STATUS_INVALID_PARAMETER;
  }
  PT_NODE *best = pt_find_longest_under(
    tbl, key, (USHORT)(tbl->KeySizeBytes * 8u)
  );
  *handle_out = best;
  return best ? STATUS_SUCCESS : STATUS_NOT_FOUND;
}

BOOLEAN NTAPI PtCheckTable(const PT_TABLE *tbl)
{
  if (!tbl || !tbl->KeySizeBytes || !tbl->ExactBuckets) {
    return FALSE;
  }
  ULONG count = 0;
  for (PLIST_ENTRY e = tbl->Nodes.Flink; e != &tbl->Nodes; e = e->Flink) {
    count++;
    if (count > tbl->NumNodes) {
      return FALSE;
    }
  }
  return (BOOLEAN)(count == tbl->NumNodes);
}

NTSTATUS NTAPI PtGetNextShorterMatch(
  PT_TABLE *tbl,
  PT_NODE **cur_handle,
  PT_NODE **next_handle
)
{
  (void)tbl;
  if (!cur_handle || !*cur_handle || !next_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  PT_NODE *p = (*cur_handle)->ParentMatch;
  *next_handle = p;
  return p ? STATUS_SUCCESS : NETIO_STATUS_NO_MORE_MATCHES;
}

NTSTATUS NTAPI PtEnumOverTable(
  PT_TABLE *tbl,
  const UCHAR *prefix,
  USHORT prefix_len,
  PT_NODE **cur_handle,
  PT_NODE **next_handle
)
{
  if (!tbl || !next_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  PLIST_ENTRY start = (cur_handle && *cur_handle)
    ? (*cur_handle)->ListLink.Flink
    : tbl->Nodes.Flink;

  for (PLIST_ENTRY e = start; e != &tbl->Nodes; e = e->Flink) {
    PT_NODE *cur = CONTAINING_RECORD(e, PT_NODE, ListLink);
    if (prefix && prefix_len > 0) {
      if (cur->KeyBitLen < prefix_len ||
          !pt_bits_equal(prefix, cur->Key, prefix_len)) {
        continue;
      }
    }
    *next_handle = cur;
    return STATUS_SUCCESS;
  }
  *next_handle = nullptr;
  return NETIO_STATUS_NO_MORE_MATCHES;
}

ULONG NTAPI PtGetNumNodes(const PT_TABLE *tbl)
{
  return tbl ? tbl->NumNodes : 0;
}

PVOID NTAPI PtGetData(PT_NODE **handle)
{
  return (handle && *handle) ? (*handle)->Data : nullptr;
}

void NTAPI PtSetData(PT_NODE **handle, PVOID data)
{
  if (handle && *handle) {
    (*handle)->Data = data;
  }
}

void NTAPI PtGetKey(PT_NODE **handle, UCHAR **key_out, USHORT *bit_len_out)
{
  if (!handle || !*handle) {
    return;
  }
  if (key_out) {
    *key_out = (*handle)->Key;
  }
  if (bit_len_out) {
    *bit_len_out = (*handle)->KeyBitLen;
  }
}

typedef struct _HF_SLOT {
  ULONG Handle;
  ULONG Flags;
  PVOID Pointer;
  ULONG64 Pad[2];
} HF_SLOT;

MIME_STATIC_ASSERT(sizeof(HF_SLOT) == 0x20, "HF_SLOT size");

typedef struct _HF_FACTORY {
  ULONG Capacity;
  ULONG Generation;
  ULONG FreeHead;
  ULONG NextBump;
  HF_SLOT *Slots;
  KSPIN_LOCK Lock;
} HF_FACTORY;

NTSTATUS NTAPI HfCreateFactory(ULONG initial_size, HF_FACTORY **factory_out)
{
  if (!factory_out) {
    return STATUS_INVALID_PARAMETER;
  }
  ULONG cap = 256;
  while (cap < initial_size && cap < 0x10000u) {
    cap <<= 1;
  }

  HF_FACTORY *f = netio_alloc_zero(sizeof(*f), NETIO_HF_TAG);
  if (!f) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  f->Slots = netio_alloc_zero((SIZE_T)cap * sizeof(HF_SLOT), NETIO_HF_TAG);
  if (!f->Slots) {
    ExFreePool(f);
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  f->Capacity = cap;
  f->Generation = 1;
  f->FreeHead = 0;
  f->NextBump = 1;
  KeInitializeSpinLock(&f->Lock);
  *factory_out = f;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HfDestroyFactory(HF_FACTORY **factory_ptr)
{
  if (!factory_ptr || !*factory_ptr) {
    return STATUS_INVALID_PARAMETER;
  }
  HF_FACTORY *f = *factory_ptr;
  if (f->Slots) {
    ExFreePool(f->Slots);
  }
  ExFreePool(f);
  *factory_ptr = nullptr;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HfAllocateHandle32(
  HF_FACTORY *factory,
  PVOID pointer,
  PULONG handle_out
)
{
  if (!factory || !handle_out) {
    return STATUS_INVALID_PARAMETER;
  }

  KIRQL irql;
  KeAcquireSpinLock(&factory->Lock, &irql);
  ULONG idx = 0;
  if (factory->FreeHead != 0) {
    idx = factory->FreeHead;
    factory->FreeHead = (ULONG)factory->Slots[idx].Pad[0];
  }
  else if (factory->NextBump < factory->Capacity) {
    idx = factory->NextBump++;
  }

  ULONG found = 0;
  if (idx != 0) {
    ULONG gen = factory->Generation++;
    if (!gen) {
      gen = factory->Generation++;
    }
    ULONG h = (gen << 16) | (idx & (factory->Capacity - 1));
    if (!h) {
      h = idx;
    }
    factory->Slots[idx].Handle = h;
    factory->Slots[idx].Pointer = pointer;
    factory->Slots[idx].Flags = 1;
    factory->Slots[idx].Pad[0] = 0;
    found = h;
  }
  KeReleaseSpinLock(&factory->Lock, irql);

  *handle_out = found;
  return found ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS NTAPI HfFreeHandle32(HF_FACTORY *factory, PULONG handle_ptr)
{
  if (!factory || !handle_ptr) {
    return STATUS_INVALID_PARAMETER;
  }
  ULONG h = *handle_ptr;
  if (h) {
    KIRQL irql;
    KeAcquireSpinLock(&factory->Lock, &irql);
    ULONG idx = h & (factory->Capacity - 1);
    if (factory->Slots[idx].Handle == h) {
      factory->Slots[idx].Handle = 0;
      factory->Slots[idx].Pointer = nullptr;
      factory->Slots[idx].Flags = 0;
      factory->Slots[idx].Pad[0] = factory->FreeHead;
      factory->FreeHead = idx;
    }
    KeReleaseSpinLock(&factory->Lock, irql);
  }
  *handle_ptr = 0;
  return STATUS_SUCCESS;
}

PVOID NTAPI HfGetPointerFromHandle32(HF_FACTORY *factory, ULONG handle)
{
  if (!factory || !handle) {
    return nullptr;
  }
  ULONG idx = handle & (factory->Capacity - 1);
  if (factory->Slots[idx].Handle == handle && factory->Slots[idx].Flags == 1) {
    return factory->Slots[idx].Pointer;
  }
  return nullptr;
}

NTSTATUS NTAPI HfSuspendHandle32(HF_FACTORY *factory, ULONG handle)
{
  if (!factory || !handle) {
    return STATUS_INVALID_PARAMETER;
  }
  KIRQL irql;
  KeAcquireSpinLock(&factory->Lock, &irql);
  ULONG idx = handle & (factory->Capacity - 1);
  if (factory->Slots[idx].Handle != handle) {
    KeReleaseSpinLock(&factory->Lock, irql);
    return STATUS_NOT_FOUND;
  }
  factory->Slots[idx].Flags = 2;
  KeReleaseSpinLock(&factory->Lock, irql);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI HfResumeHandle32(HF_FACTORY *factory, ULONG handle)
{
  if (!factory || !handle) {
    return STATUS_INVALID_PARAMETER;
  }
  KIRQL irql;
  KeAcquireSpinLock(&factory->Lock, &irql);
  ULONG idx = handle & (factory->Capacity - 1);
  if (factory->Slots[idx].Handle != handle) {
    KeReleaseSpinLock(&factory->Lock, irql);
    return STATUS_NOT_FOUND;
  }
  factory->Slots[idx].Flags = 1;
  KeReleaseSpinLock(&factory->Lock, irql);
  return STATUS_SUCCESS;
}

#define MDP_POOL_MAX_CACHED 64u

typedef struct _MDP_HEADER MDP_HEADER;

typedef struct _MDP_POOL {
  USHORT HeaderSize;
  USHORT Reserved;
  ULONG BufferSize;
  ULONG Tag;
  ULONG FreeCount;
  MDP_HEADER *FreeHead;
  KSPIN_LOCK Lock;
} MDP_POOL;

struct _MDP_HEADER {
  MDP_POOL *Pool;
  PMDL Mdl;
  MDP_HEADER *NextFree;
  UCHAR Data[1];
};

PVOID NTAPI MdpCreatePool(USHORT buffer_size, ULONG tag)
{
  MDP_POOL *pool = netio_alloc_zero(sizeof(*pool), tag ? tag : NETIO_MDP_TAG);
  if (!pool) {
    return nullptr;
  }
  pool->BufferSize = buffer_size ? buffer_size : 64;
  pool->Tag = tag ? tag : NETIO_MDP_TAG;
  KeInitializeSpinLock(&pool->Lock);
  return pool;
}

void NTAPI MdpDestroyPool(PVOID pool_handle)
{
  MDP_POOL *pool = (MDP_POOL *)pool_handle;
  if (!pool) {
    return;
  }
  MDP_HEADER *cur = pool->FreeHead;
  while (cur) {
    MDP_HEADER *next = cur->NextFree;
    if (cur->Mdl) {
      IoFreeMdl(cur->Mdl);
    }
    ExFreePool(cur);
    cur = next;
  }
  ExFreePool(pool);
}

PMDL NTAPI MdpAllocateAtDpcLevel(PVOID pool_handle, PVOID *buffer_out)
{
  MDP_POOL *pool = (MDP_POOL *)pool_handle;
  if (!pool) {
    return nullptr;
  }

  MDP_HEADER *hdr = nullptr;
  KIRQL irql;
  KeAcquireSpinLock(&pool->Lock, &irql);
  if (pool->FreeHead) {
    hdr = pool->FreeHead;
    pool->FreeHead = hdr->NextFree;
    hdr->NextFree = nullptr;
    if (pool->FreeCount > 0) {
      pool->FreeCount--;
    }
  }
  KeReleaseSpinLock(&pool->Lock, irql);

  if (hdr) {
    hdr->Mdl->Next = nullptr;
    if (buffer_out) {
      *buffer_out = hdr->Data;
    }
    return hdr->Mdl;
  }

  SIZE_T total = sizeof(MDP_HEADER) + pool->BufferSize;
  hdr = netio_alloc_zero(total, pool->Tag);
  if (!hdr) {
    return nullptr;
  }
  PMDL mdl = IoAllocateMdl(hdr->Data, pool->BufferSize, FALSE, FALSE, nullptr);
  if (!mdl) {
    ExFreePool(hdr);
    return nullptr;
  }
  MmBuildMdlForNonPagedPool(mdl);
  hdr->Pool = pool;
  hdr->Mdl = mdl;
  if (buffer_out) {
    *buffer_out = hdr->Data;
  }
  return mdl;
}

PMDL NTAPI MdpAllocate(PVOID pool_handle, PVOID *buffer_out)
{
  return MdpAllocateAtDpcLevel(pool_handle, buffer_out);
}

void NTAPI MdpFree(PMDL mdl)
{
  if (!mdl) {
    return;
  }
  UCHAR *va = netio_mdl_va(mdl);
  if (!va) {
    IoFreeMdl(mdl);
    return;
  }
  MDP_HEADER *hdr = CONTAINING_RECORD(va, MDP_HEADER, Data);
  MDP_POOL *pool = hdr->Pool;
  if (pool) {
    KIRQL irql;
    KeAcquireSpinLock(&pool->Lock, &irql);
    if (pool->FreeCount < MDP_POOL_MAX_CACHED) {
      mdl->Next = nullptr;
      hdr->NextFree = pool->FreeHead;
      pool->FreeHead = hdr;
      pool->FreeCount++;
      KeReleaseSpinLock(&pool->Lock, irql);
      return;
    }
    KeReleaseSpinLock(&pool->Lock, irql);
  }
  IoFreeMdl(mdl);
  ExFreePool(hdr);
}

typedef struct _NETIO_NET_BUFFER {
  struct _NETIO_NET_BUFFER *Next;
  PMDL CurrentMdl;
  ULONG CurrentMdlOffset;
  ULONG Pad0;
  ULONG DataLength;
  ULONG Pad1;
  PMDL MdlChain;
  ULONG DataOffset;
  ULONG Pad2;
} NETIO_NET_BUFFER, *PNETIO_NET_BUFFER;

typedef struct _NETIO_NET_BUFFER_LIST_CONTEXT {
  struct _NETIO_NET_BUFFER_LIST_CONTEXT *Next;
  USHORT Size;
  USHORT Offset;
  UCHAR ContextData[];
} NETIO_NET_BUFFER_LIST_CONTEXT;

typedef struct _NETIO_NET_BUFFER_LIST {
  struct _NETIO_NET_BUFFER_LIST *Next;
  PNETIO_NET_BUFFER FirstNetBuffer;
  NETIO_NET_BUFFER_LIST_CONTEXT *Context;
  struct _NETIO_NET_BUFFER_LIST *ParentNetBufferList;
  PVOID NdisPoolHandle;
  PVOID Reserved0;
  PVOID NdisReserved[2];
  PVOID ProtocolReserved[4];
  PVOID MiniportReserved[2];
  PVOID Scratch;
  PVOID SourceHandle;
  ULONG NblFlags;
  LONG ChildRefCount;
  ULONG Flags;
  NTSTATUS Status;
  PVOID NetBufferListInfo[32];
} NETIO_NET_BUFFER_LIST, *PNETIO_NET_BUFFER_LIST;

MIME_FIELD_AT(NETIO_NET_BUFFER, CurrentMdlOffset, 0x10);
MIME_FIELD_AT(NETIO_NET_BUFFER, DataLength, 0x18);
MIME_FIELD_AT(NETIO_NET_BUFFER, MdlChain, 0x20);
MIME_FIELD_AT(NETIO_NET_BUFFER, DataOffset, 0x28);
MIME_FIELD_AT(NETIO_NET_BUFFER_LIST, ProtocolReserved, 0x40);
MIME_FIELD_AT(NETIO_NET_BUFFER_LIST, Flags, 0x88);
MIME_FIELD_AT(NETIO_NET_BUFFER_LIST, Status, 0x8C);
MIME_FIELD_AT(NETIO_NET_BUFFER_LIST, NetBufferListInfo, 0x90);

PMDL NTAPI NetioAllocateMdl(PULONG byte_count)
{
  if (!byte_count || !*byte_count) {
    return nullptr;
  }
  ULONG len = *byte_count;
  UCHAR *buf = netio_alloc_zero(len, NETIO_MDL_TAG);
  if (!buf) {
    return nullptr;
  }
  PMDL mdl = IoAllocateMdl(buf, len, FALSE, FALSE, nullptr);
  if (!mdl) {
    ExFreePool(buf);
    return nullptr;
  }
  MmBuildMdlForNonPagedPool(mdl);
  return mdl;
}

void NTAPI NetioFreeMdl(PMDL mdl)
{
  if (!mdl) {
    return;
  }
  PVOID va = netio_mdl_va(mdl);
  IoFreeMdl(mdl);
  if (va) {
    ExFreePool(va);
  }
}

void NTAPI NetioInitializeMdl(
  PMDL mdl,
  PVOID virtual_address,
  ULONG length
)
{
  if (!mdl || !virtual_address) {
    return;
  }
  ULONG pages = (ULONG)(
    (((ULONG_PTR)virtual_address & 0xFFFull) + length + 0xFFFull) >> 12
  );
  mdl->Next = nullptr;
  mdl->Size = (SHORT)(sizeof(MDL) + (SIZE_T)pages * sizeof(ULONG_PTR));
  mdl->MdlFlags = 0;
  mdl->Process = nullptr;
  mdl->MappedSystemVa = virtual_address;
  mdl->StartVa = (PVOID)((ULONG_PTR)virtual_address & ~0xFFFull);
  mdl->ByteCount = length;
  mdl->ByteOffset = (ULONG)((ULONG_PTR)virtual_address & 0xFFFull);
  MmBuildMdlForNonPagedPool(mdl);
}

PMDL NTAPI RtlAllocateDummyMdlChain(ULONG length)
{
  ULONG sz = length ? length : 64;
  return NetioAllocateMdl(&sz);
}

void NTAPI RtlFreeDummyMdlChain(PMDL mdl_chain)
{
  while (mdl_chain) {
    PMDL next = mdl_chain->Next;
    NetioFreeMdl(mdl_chain);
    mdl_chain = next;
  }
}

void NTAPI NetioDereferenceNetBufferList(
  PNETIO_NET_BUFFER_LIST nbl,
  BOOLEAN dispatch_level
);

void NTAPI NetioFreeCopyNetBufferList(PNETIO_NET_BUFFER_LIST nbl)
{
  if (!nbl) {
    return;
  }
  NetioDereferenceNetBufferList(nbl, FALSE);
}

NTSTATUS NTAPI NetioRetreatNetBuffer(
  PNETIO_NET_BUFFER nb,
  ULONG data_offset_delta,
  BOOLEAN fill_zero
)
{
  if (!nb) {
    return STATUS_INVALID_PARAMETER;
  }
  if (data_offset_delta == 0) {
    return STATUS_SUCCESS;
  }
  if (data_offset_delta <= nb->DataOffset) {
    nb->DataOffset -= data_offset_delta;
    nb->DataLength += data_offset_delta;
    if (nb->CurrentMdlOffset >= data_offset_delta) {
      nb->CurrentMdlOffset -= data_offset_delta;
    }
    else {
      nb->CurrentMdl = nb->MdlChain;
      nb->CurrentMdlOffset = nb->DataOffset;
    }
    if (fill_zero && nb->CurrentMdl) {
      UCHAR *va = netio_mdl_va(nb->CurrentMdl);
      if (va && nb->CurrentMdlOffset + data_offset_delta <=
          nb->CurrentMdl->ByteCount) {
        memset(va + nb->CurrentMdlOffset, 0, data_offset_delta);
      }
    }
    return STATUS_SUCCESS;
  }

  ULONG alloc_len = data_offset_delta;
  PMDL fresh = NetioAllocateMdl(&alloc_len);
  if (!fresh) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  fresh->Next = nb->MdlChain;
  nb->MdlChain = fresh;
  nb->CurrentMdl = fresh;
  nb->CurrentMdlOffset = 0;
  nb->DataOffset = 0;
  nb->DataLength += data_offset_delta;
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI NetioValidateNetBuffer(const NETIO_NET_BUFFER *nb)
{
  if (!nb) {
    return FALSE;
  }
  if (nb->DataLength > 0 && !nb->MdlChain) {
    return FALSE;
  }
  return TRUE;
}

BOOLEAN NTAPI NetioValidateNetBufferList(const NETIO_NET_BUFFER_LIST *nbl)
{
  if (!nbl) {
    return FALSE;
  }
  for (PNETIO_NET_BUFFER nb = nbl->FirstNetBuffer; nb; nb = nb->Next) {
    if (!NetioValidateNetBuffer(nb)) {
      return FALSE;
    }
  }
  return TRUE;
}

PVOID NTAPI NetioGetSuperTriageBlock(ULONG index)
{
  if (index >= RTL_NUMBER_OF(g_triage_blocks)) {
    return nullptr;
  }
  return __atomic_load_n(&g_triage_blocks[index], __ATOMIC_ACQUIRE);
}

void NTAPI NetioReferenceNetBufferList(PNETIO_NET_BUFFER_LIST nbl)
{
  if (!nbl) {
    return;
  }
  volatile LONG64 *refs = (volatile LONG64 *)&nbl->ProtocolReserved[0];
  __atomic_add_fetch(refs, 1, __ATOMIC_ACQ_REL);
}

void NTAPI NetioDereferenceNetBufferList(
  PNETIO_NET_BUFFER_LIST nbl,
  BOOLEAN dispatch_level
)
{
  if (!nbl) {
    return;
  }
  volatile LONG64 *refs = (volatile LONG64 *)&nbl->ProtocolReserved[0];
  if (__atomic_sub_fetch(refs, 1, __ATOMIC_ACQ_REL) == 0) {
    typedef void(NTAPI *PFN_NBL_COMPLETE)(
      PNETIO_NET_BUFFER_LIST nbl,
      PVOID context,
      BOOLEAN dispatch_level
    );
    PFN_NBL_COMPLETE cb = (PFN_NBL_COMPLETE)nbl->ProtocolReserved[1];
    PVOID ctx = nbl->ProtocolReserved[2];
    if (cb) {
      cb(nbl, ctx, dispatch_level);
    }
  }
}

void NTAPI NetioDereferenceNetBufferListChain(
  PNETIO_NET_BUFFER_LIST nbl_chain,
  BOOLEAN dispatch_level
)
{
  PNETIO_NET_BUFFER_LIST cur = nbl_chain;
  while (cur) {
    PNETIO_NET_BUFFER_LIST next = cur->Next;
    cur->Next = nullptr;
    NetioDereferenceNetBufferList(cur, dispatch_level);
    cur = next;
  }
}

void NTAPI NetioAdvanceNetBufferList(
  PNETIO_NET_BUFFER_LIST nbl,
  ULONG delta
)
{
  if (!nbl || !delta) {
    return;
  }
  for (PNETIO_NET_BUFFER nb = nbl->FirstNetBuffer; nb; nb = nb->Next) {
    ULONG step = delta < nb->DataLength ? delta : nb->DataLength;
    nb->DataOffset += step;
    nb->DataLength -= step;
    ULONG rem = step;
    while (nb->CurrentMdl && rem > 0) {
      ULONG avail = nb->CurrentMdl->ByteCount - nb->CurrentMdlOffset;
      if (rem < avail) {
        nb->CurrentMdlOffset += rem;
        rem = 0;
      }
      else {
        rem -= avail;
        nb->CurrentMdl = nb->CurrentMdl->Next;
        nb->CurrentMdlOffset = 0;
      }
    }
  }
}

NTSTATUS NTAPI NetioRetreatNetBufferList(
  PNETIO_NET_BUFFER_LIST nbl,
  ULONG delta,
  ULONG data_backfill
)
{
  (void)data_backfill;
  if (!nbl) {
    return STATUS_INVALID_PARAMETER;
  }
  if (!delta) {
    return STATUS_SUCCESS;
  }
  PNETIO_NET_BUFFER nb = nbl->FirstNetBuffer;
  if (!nb) {
    return STATUS_INVALID_PARAMETER;
  }
  if (nb->CurrentMdlOffset >= delta) {
    nb->CurrentMdlOffset -= delta;
    nb->DataOffset -= delta;
    nb->DataLength += delta;
    return STATUS_SUCCESS;
  }
  ULONG extra = delta - nb->CurrentMdlOffset;
  PMDL new_mdl = NetioAllocateMdl(&extra);
  if (!new_mdl) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  new_mdl->Next = nb->MdlChain;
  nb->MdlChain = new_mdl;
  nb->CurrentMdl = new_mdl;
  nb->CurrentMdlOffset = 0;
  nb->DataOffset = 0;
  nb->DataLength += delta;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioInitializeNetBufferListLibrary(void)
{
  netio_ensure_init();
  __atomic_add_fetch(&g_nbl_lib_refs, 1, __ATOMIC_ACQ_REL);
  return STATUS_SUCCESS;
}

void NTAPI NetioUnInitializeNetBufferListLibrary(void)
{
  netio_ensure_init();
  if (__atomic_load_n(&g_nbl_lib_refs, __ATOMIC_ACQUIRE) > 0) {
    __atomic_sub_fetch(&g_nbl_lib_refs, 1, __ATOMIC_ACQ_REL);
  }
}

void NTAPI NetioInitializeNetBufferListContextPrimitive(
  PNETIO_NET_BUFFER_LIST nbl,
  PVOID completion_routine,
  PVOID completion_context,
  PVOID extra_context
)
{
  if (!nbl) {
    return;
  }
  nbl->ProtocolReserved[0] = (PVOID)(ULONG_PTR)1;
  nbl->ProtocolReserved[1] = completion_routine;
  nbl->ProtocolReserved[2] = completion_context;
  nbl->ProtocolReserved[3] = extra_context;
  nbl->Flags &= 0xFFFFCu;
  nbl->Scratch = nullptr;
}

void NTAPI NetioInitializeNetBufferListContext(
  PNETIO_NET_BUFFER_LIST nbl,
  PVOID completion_routine,
  PVOID completion_context,
  PVOID extra_context
)
{
  NetioInitializeNetBufferListContextPrimitive(
    nbl, completion_routine, completion_context, extra_context
  );
}

void NTAPI NetioUpdateNetBufferListContext(
  PNETIO_NET_BUFFER_LIST nbl,
  PVOID completion_routine,
  PVOID completion_context,
  PVOID extra_context
)
{
  if (!nbl) {
    return;
  }
  nbl->ProtocolReserved[1] = completion_routine;
  nbl->ProtocolReserved[2] = completion_context;
  nbl->ProtocolReserved[3] = extra_context;
}

void NTAPI NetioCopyNetBufferListInformation(
  PNETIO_NET_BUFFER_LIST dst,
  const NETIO_NET_BUFFER_LIST *src
)
{
  if (!dst || !src) {
    return;
  }
  memcpy(
    dst->NetBufferListInfo,
    src->NetBufferListInfo,
    sizeof(dst->NetBufferListInfo)
  );
  dst->NblFlags = src->NblFlags;
}

static void NTAPI netio_complete_clone_nbl(
  PNETIO_NET_BUFFER_LIST clone,
  PVOID context,
  BOOLEAN dispatch_level
)
{
  (void)context;
  PNETIO_NET_BUFFER_LIST parent = clone->ParentNetBufferList;
  PNETIO_NET_BUFFER nb = clone->FirstNetBuffer;
  while (nb) {
    PNETIO_NET_BUFFER next = nb->Next;
    ExFreePool(nb);
    nb = next;
  }
  ExFreePool(clone);
  if (parent) {
    NetioDereferenceNetBufferList(parent, dispatch_level);
  }
}

PNETIO_NET_BUFFER_LIST NTAPI NetioAllocateAndReferenceCloneNetBufferListEx(
  PNETIO_NET_BUFFER_LIST orig_nbl,
  PVOID completion_routine,
  PVOID completion_context,
  BOOLEAN dispatch_level
)
{
  (void)dispatch_level;
  if (!orig_nbl) {
    return nullptr;
  }
  PNETIO_NET_BUFFER_LIST clone = netio_alloc_zero(
    sizeof(*clone), NETIO_NBL_TAG
  );
  if (!clone) {
    return nullptr;
  }
  PNETIO_NET_BUFFER *tail = &clone->FirstNetBuffer;
  for (PNETIO_NET_BUFFER nb = orig_nbl->FirstNetBuffer; nb; nb = nb->Next) {
    PNETIO_NET_BUFFER cnb = netio_alloc_zero(sizeof(*cnb), NETIO_NBL_TAG);
    if (!cnb) {
      while (clone->FirstNetBuffer) {
        PNETIO_NET_BUFFER next = clone->FirstNetBuffer->Next;
        ExFreePool(clone->FirstNetBuffer);
        clone->FirstNetBuffer = next;
      }
      ExFreePool(clone);
      return nullptr;
    }
    *cnb = *nb;
    cnb->Next = nullptr;
    *tail = cnb;
    tail = &cnb->Next;
  }

  NetioCopyNetBufferListInformation(clone, orig_nbl);
  clone->ParentNetBufferList = orig_nbl;
  NetioReferenceNetBufferList(orig_nbl);
  NetioInitializeNetBufferListContextPrimitive(
    clone,
    completion_routine ? completion_routine : (PVOID)netio_complete_clone_nbl,
    completion_context,
    nullptr
  );
  return clone;
}

PNETIO_NET_BUFFER_LIST NTAPI NetioAllocateAndReferenceCloneNetBufferList(
  PNETIO_NET_BUFFER_LIST orig_nbl,
  BOOLEAN dispatch_level
)
{
  return NetioAllocateAndReferenceCloneNetBufferListEx(
    orig_nbl, (PVOID)netio_complete_clone_nbl, nullptr, dispatch_level
  );
}

void NTAPI NetioFreeCloneNetBufferList(
  PNETIO_NET_BUFFER_LIST clone_nbl,
  ULONG flags
)
{
  (void)flags;
  if (!clone_nbl) {
    return;
  }
  PNETIO_NET_BUFFER nb = clone_nbl->FirstNetBuffer;
  while (nb) {
    PNETIO_NET_BUFFER next = nb->Next;
    ExFreePool(nb);
    nb = next;
  }
  ExFreePool(clone_nbl);
}

void NTAPI NetioCompleteCopyNetBufferListChain(
  PNETIO_NET_BUFFER_LIST nbl_chain,
  BOOLEAN dispatch_level
)
{
  (void)dispatch_level;
  while (nbl_chain) {
    PNETIO_NET_BUFFER_LIST next = nbl_chain->Next;
    PNETIO_NET_BUFFER nb = nbl_chain->FirstNetBuffer;
    while (nb) {
      PNETIO_NET_BUFFER nb_next = nb->Next;
      PMDL mdl = nb->MdlChain;
      while (mdl) {
        PMDL m_next = mdl->Next;
        NetioFreeMdl(mdl);
        mdl = m_next;
      }
      ExFreePool(nb);
      nb = nb_next;
    }
    ExFreePool(nbl_chain);
    nbl_chain = next;
  }
}

PNETIO_NET_BUFFER_LIST NTAPI NetioAllocateAndReferenceCopyNetBufferListEx(
  PNETIO_NET_BUFFER_LIST orig_nbl,
  ULONG data_offset,
  ULONG data_length,
  PVOID completion_routine,
  PVOID completion_context,
  BOOLEAN dispatch_level
)
{
  (void)dispatch_level;
  if (!orig_nbl || !orig_nbl->FirstNetBuffer) {
    return nullptr;
  }
  PNETIO_NET_BUFFER orig_nb = orig_nbl->FirstNetBuffer;
  ULONG len = data_length ? data_length : orig_nb->DataLength;
  PNETIO_NET_BUFFER_LIST copy = netio_alloc_zero(sizeof(*copy), NETIO_NBL_TAG);
  PNETIO_NET_BUFFER cnb = netio_alloc_zero(sizeof(*cnb), NETIO_NBL_TAG);
  if (!copy || !cnb) {
    if (copy) {
      ExFreePool(copy);
    }
    if (cnb) {
      ExFreePool(cnb);
    }
    return nullptr;
  }

  ULONG alloc_len = len ? len : 1;
  PMDL mdl = NetioAllocateMdl(&alloc_len);
  if (!mdl) {
    ExFreePool(cnb);
    ExFreePool(copy);
    return nullptr;
  }

  if (len && orig_nb->MdlChain) {
    SIZE_T copied = 0;
    RtlCopyMdlToMdl(
      orig_nb->MdlChain,
      (SIZE_T)orig_nb->DataOffset + data_offset,
      mdl,
      0,
      len,
      &copied
    );
  }

  cnb->MdlChain = mdl;
  cnb->CurrentMdl = mdl;
  cnb->CurrentMdlOffset = 0;
  cnb->DataOffset = 0;
  cnb->DataLength = len;
  copy->FirstNetBuffer = cnb;
  NetioCopyNetBufferListInformation(copy, orig_nbl);
  NetioInitializeNetBufferListContextPrimitive(
    copy,
    completion_routine
      ? completion_routine
      : (PVOID)NetioCompleteCopyNetBufferListChain,
    completion_context,
    nullptr
  );
  return copy;
}

typedef struct _NETIO_WORK_QUEUE {
  KSPIN_LOCK Lock;
  void(NTAPI *Routine)(PVOID context, PLIST_ENTRY list);
  PVOID Context;
  LIST_ENTRY PendingList;
  BOOLEAN Running;
  BOOLEAN ShuttingDown;
  UCHAR Pad[6];
  KEVENT ShutdownEvent;
  NETIO_WORK_QUEUE_ITEM WorkItem;
} NETIO_WORK_QUEUE, *PNETIO_WORK_QUEUE;

static void NTAPI netio_wq_worker(PVOID param)
{
  PNETIO_WORK_QUEUE wq = (PNETIO_WORK_QUEUE)param;
  for (;;) {
    LIST_ENTRY batch;
    InitializeListHead(&batch);

    KIRQL irql;
    KeAcquireSpinLock(&wq->Lock, &irql);
    if (IsListEmpty(&wq->PendingList)) {
      wq->Running = FALSE;
      BOOLEAN signal = wq->ShuttingDown;
      KeReleaseSpinLock(&wq->Lock, irql);
      if (signal) {
        KeSetEvent(&wq->ShutdownEvent, IO_NO_INCREMENT, FALSE);
      }
      return;
    }
    batch.Flink = wq->PendingList.Flink;
    batch.Blink = wq->PendingList.Blink;
    batch.Flink->Blink = &batch;
    batch.Blink->Flink = &batch;
    InitializeListHead(&wq->PendingList);
    KeReleaseSpinLock(&wq->Lock, irql);

    if (wq->Routine) {
      wq->Routine(wq->Context, &batch);
    }
  }
}

NTSTATUS NTAPI NetioInitializeWorkQueue(
  PNETIO_WORK_QUEUE wq,
  void(NTAPI *routine)(PVOID context, PLIST_ENTRY list),
  PVOID context,
  PVOID reserved
)
{
  (void)reserved;
  if (!wq || !routine) {
    return STATUS_INVALID_PARAMETER;
  }
  memset(wq, 0, sizeof(*wq));
  KeInitializeSpinLock(&wq->Lock);
  wq->Routine = routine;
  wq->Context = context;
  InitializeListHead(&wq->PendingList);
  KeInitializeEvent(&wq->ShutdownEvent, NotificationEvent, FALSE);
  wq->WorkItem.WorkerRoutine = netio_wq_worker;
  wq->WorkItem.Parameter = wq;
  return STATUS_SUCCESS;
}

void NTAPI NetioInsertWorkQueue(PNETIO_WORK_QUEUE wq, PLIST_ENTRY entry)
{
  if (!wq || !entry) {
    return;
  }
  KIRQL irql;
  BOOLEAN schedule = FALSE;
  KeAcquireSpinLock(&wq->Lock, &irql);
  if (!wq->ShuttingDown) {
    InsertTailList(&wq->PendingList, entry);
    if (!wq->Running) {
      wq->Running = TRUE;
      schedule = TRUE;
    }
  }
  KeReleaseSpinLock(&wq->Lock, irql);

  if (schedule) {
    ExQueueWorkItem(&wq->WorkItem, 1);
  }
}

void NTAPI NetioShutdownWorkQueue(PNETIO_WORK_QUEUE wq)
{
  if (!wq) {
    return;
  }
  KIRQL irql;
  BOOLEAN wait = FALSE;
  KeAcquireSpinLock(&wq->Lock, &irql);
  wq->ShuttingDown = TRUE;
  wait = wq->Running;
  KeReleaseSpinLock(&wq->Lock, irql);

  if (wait) {
    KeWaitForSingleObject(
      &wq->ShutdownEvent, Executive, KernelMode, FALSE, nullptr
    );
  }
}

typedef struct _NETIO_STACK_BLOCK {
  ULONG MaxProcessors;
  ULONG Tag;
  BOOLEAN PerProcessor;
  UCHAR Pad[7];
  PVOID Slots[1];
} NETIO_STACK_BLOCK;

PVOID NTAPI NetioAllocateAndInitializeStackBlock(
  BOOLEAN per_processor,
  ULONG tag
)
{
  ULONG max_procs = KeQueryMaximumProcessorCountEx(0xFFFFu);
  if (!max_procs) {
    max_procs = 1;
  }
  SIZE_T sz =
    offsetof(NETIO_STACK_BLOCK, Slots) + (SIZE_T)max_procs * sizeof(PVOID);
  NETIO_STACK_BLOCK *sb = netio_alloc_zero(sz, tag ? tag : NETIO_SB_TAG);
  if (!sb) {
    return nullptr;
  }
  sb->MaxProcessors = max_procs;
  sb->Tag = tag ? tag : NETIO_SB_TAG;
  sb->PerProcessor = per_processor;
  return sb;
}

void NTAPI NetioFreeStackBlock(PVOID stack_block, ULONG tag)
{
  (void)tag;
  NETIO_STACK_BLOCK *sb = (NETIO_STACK_BLOCK *)stack_block;
  if (!sb) {
    return;
  }
  for (ULONG i = 0; i < sb->MaxProcessors; i++) {
    if (sb->Slots[i]) {
      ExFreePool(sb->Slots[i]);
    }
  }
  ExFreePool(sb);
}

NTSTATUS NTAPI NetioStackBlockProcessorAddHandler(
  PVOID stack_block,
  ULONG processor_index,
  ULONG state
)
{
  NETIO_STACK_BLOCK *sb = (NETIO_STACK_BLOCK *)stack_block;
  if (!sb || processor_index >= sb->MaxProcessors) {
    return STATUS_INVALID_PARAMETER;
  }

  switch (state) {
    case 0:
      if (!sb->Slots[processor_index]) {
        sb->Slots[processor_index] = netio_alloc_zero(64, sb->Tag);
        if (!sb->Slots[processor_index]) {
          return STATUS_INSUFFICIENT_RESOURCES;
        }
      }
      return STATUS_SUCCESS;
    case 1:
      return STATUS_SUCCESS;
    case 2:
      if (sb->Slots[processor_index]) {
        ExFreePool(sb->Slots[processor_index]);
        sb->Slots[processor_index] = nullptr;
      }
      return STATUS_SUCCESS;
    default:
      return STATUS_INVALID_PARAMETER;
  }
}

typedef struct _NETIO_PROC_ADD_CB {
  PVOID KeHandle;
  PVOID UserCallback;
  PVOID UserContext;
} NETIO_PROC_ADD_CB;

NTSTATUS NTAPI NetioRegisterProcessorAddCallback(
  PVOID callback,
  PVOID context,
  PVOID *handle_out
)
{
  if (!callback || !handle_out) {
    return STATUS_INVALID_PARAMETER;
  }
  NETIO_PROC_ADD_CB *reg = netio_alloc_zero(sizeof(*reg), NETIO_SB_TAG);
  if (!reg) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  reg->UserCallback = callback;
  reg->UserContext = context;
  reg->KeHandle = KeRegisterProcessorChangeCallback(callback, context, 0);
  *handle_out = reg;
  return STATUS_SUCCESS;
}

void NTAPI NetioUnRegisterProcessorAddCallback(PVOID handle)
{
  NETIO_PROC_ADD_CB *reg = (NETIO_PROC_ADD_CB *)handle;
  if (!reg) {
    return;
  }
  if (reg->KeHandle) {
    KeDeregisterProcessorChangeCallback(reg->KeHandle);
  }
  ExFreePool(reg);
}

void NTAPI NetioSetTriageBlock(ULONG index, PVOID block)
{
  if (index < RTL_NUMBER_OF(g_triage_blocks)) {
    g_triage_blocks[index] = block;
  }
}

typedef struct _NETIO_TIMER_WORK_ITEM {
  KTIMER Timer;
  KDPC Dpc;
  NETIO_WORK_QUEUE_ITEM WorkItem;
  void(NTAPI *Callback)(PVOID context);
  PVOID Context;
  ULONG IntervalMs;
  volatile LONG Active;
} NETIO_TIMER_WORK_ITEM, *PNETIO_TIMER_WORK_ITEM;

static void NTAPI netio_twi_worker(PVOID param)
{
  PNETIO_TIMER_WORK_ITEM item = (PNETIO_TIMER_WORK_ITEM)param;
  if (item->Callback) {
    item->Callback(item->Context);
  }
  __atomic_store_n(&item->Active, 0, __ATOMIC_RELEASE);
}

static void NTAPI netio_twi_dpc(
  PKDPC dpc,
  PVOID deferred_ctx,
  PVOID sys1,
  PVOID sys2
)
{
  (void)dpc;
  (void)sys1;
  (void)sys2;
  PNETIO_TIMER_WORK_ITEM item = (PNETIO_TIMER_WORK_ITEM)deferred_ctx;
  ExQueueWorkItem(&item->WorkItem, 1);
}

NTSTATUS NTAPI NetioTimerWorkItemInitialize(
  PNETIO_TIMER_WORK_ITEM item,
  void(NTAPI *callback)(PVOID context),
  PVOID context,
  ULONG interval_ms,
  PVOID reserved
)
{
  (void)reserved;
  if (!item || !callback) {
    return STATUS_INVALID_PARAMETER;
  }
  memset(item, 0, sizeof(*item));
  KeInitializeTimer(&item->Timer);
  KeInitializeDpc(&item->Dpc, netio_twi_dpc, item);
  item->WorkItem.WorkerRoutine = netio_twi_worker;
  item->WorkItem.Parameter = item;
  item->Callback = callback;
  item->Context = context;
  item->IntervalMs = interval_ms ? interval_ms : 1;
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI NetioTimerWorkItemStart(
  PNETIO_TIMER_WORK_ITEM item,
  ULONG delay_ms
)
{
  if (!item) {
    return FALSE;
  }
  LONG expected = 0;
  if (!__atomic_compare_exchange_n(
    &item->Active, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE
  )) {
    return FALSE;
  }
  ULONG ms = delay_ms ? delay_ms : item->IntervalMs;
  if (!ms) {
    ms = 1;
  }
  LARGE_INTEGER due;
  due.QuadPart = -(LONGLONG)ms * 10000ll;
  KeSetTimer(&item->Timer, due, &item->Dpc);
  return TRUE;
}

typedef struct _NETIO_QOS_FLOW {
  ULONG64 FlowId;
  ULONG InterfaceIndex;
  ULONG Priority;
} NETIO_QOS_FLOW;

static volatile LONG64 g_next_qos_flow_id = 1;

NTSTATUS NTAPI NetioCreateQoSFlow(
  PVOID flow_spec,
  ULONG interface_index,
  PVOID reserved1,
  PVOID reserved2,
  PHANDLE flow_handle_out
)
{
  (void)flow_spec;
  (void)reserved1;
  (void)reserved2;
  if (!flow_handle_out) {
    return STATUS_INVALID_PARAMETER;
  }
  NETIO_QOS_FLOW *flow = netio_alloc_zero(sizeof(*flow), NETIO_QOS_TAG);
  if (!flow) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  flow->FlowId = (ULONG64)__atomic_fetch_add(
    &g_next_qos_flow_id, 1, __ATOMIC_RELAXED
  );
  flow->InterfaceIndex = interface_index;
  *flow_handle_out = (HANDLE)flow;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioDeleteQoSFlow(HANDLE flow_handle)
{
  if (!flow_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  ExFreePool(flow_handle);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioIsCompartmentAccessibleByThread(
  ULONG compartment_id,
  PETHREAD thread,
  BOOLEAN *accessible_out
)
{
  (void)compartment_id;
  (void)thread;
  if (accessible_out) {
    *accessible_out = TRUE;
  }
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI NetioNrtIsTrackerDevice(PDEVICE_OBJECT device)
{
  return device != nullptr && device == g_nrt_tracker_device;
}

NTSTATUS NTAPI NetioPhClampMssOnIpPkt(
  USHORT max_mss,
  UCHAR *pkt,
  ULONG pkt_len,
  USHORT family
)
{
  if (!pkt || !max_mss || pkt_len < 40) {
    return STATUS_INVALID_PARAMETER;
  }

  ULONG ip_hdr_len = 0;
  UCHAR proto = 0;
  if (family == 2 || (pkt[0] >> 4) == 4) {
    ip_hdr_len = (ULONG)(pkt[0] & 0x0Fu) * 4u;
    proto = pkt[9];
  }
  else if (family == 23 || (pkt[0] >> 4) == 6) {
    ip_hdr_len = 40;
    proto = pkt[6];
  }
  else {
    return STATUS_INVALID_PARAMETER;
  }

  if (proto != 6 || ip_hdr_len + 20 > pkt_len) {
    return STATUS_SUCCESS;
  }

  UCHAR *tcp = pkt + ip_hdr_len;
  ULONG tcp_hdr_len = (ULONG)(tcp[12] >> 4) * 4u;
  if (tcp_hdr_len < 20 || ip_hdr_len + tcp_hdr_len > pkt_len) {
    return STATUS_SUCCESS;
  }

  ULONG pos = 20;
  while (pos < tcp_hdr_len) {
    UCHAR kind = tcp[pos];
    if (kind == 0) {
      break;
    }
    if (kind == 1) {
      pos++;
      continue;
    }
    if (pos + 1 >= tcp_hdr_len) {
      break;
    }
    UCHAR opt_len = tcp[pos + 1];
    if (opt_len < 2 || pos + opt_len > tcp_hdr_len) {
      break;
    }
    if (kind == 2 && opt_len == 4) {
      USHORT cur_mss = (USHORT)(((USHORT)tcp[pos + 2] << 8) | tcp[pos + 3]);
      if (cur_mss > max_mss) {
        USHORT old_ck = (USHORT)(((USHORT)tcp[16] << 8) | tcp[17]);
        ULONG sum = (~old_ck & 0xFFFFu) + (~cur_mss & 0xFFFFu) + max_mss;
        while (sum >> 16) {
          sum = (sum & 0xFFFFu) + (sum >> 16);
        }
        USHORT new_ck = (USHORT)(~sum & 0xFFFFu);
        tcp[pos + 2] = (UCHAR)(max_mss >> 8);
        tcp[pos + 3] = (UCHAR)(max_mss & 0xFFu);
        tcp[16] = (UCHAR)(new_ck >> 8);
        tcp[17] = (UCHAR)(new_ck & 0xFFu);
      }
      break;
    }
    pos += opt_len;
  }

  return STATUS_SUCCESS;
}

#define NETIO_FLOW_TAG 'lfNN'
#define NETIO_NRT_TAG 'trNN'
#define NETIO_NCM_TAG 'mcNN'
#define NETIO_REG_TAG 'grNN'

NTKERNELAPI NTSTATUS NTAPI ZwOpenKey(
  PHANDLE key_handle,
  ACCESS_MASK desired_access,
  POBJECT_ATTRIBUTES object_attributes
);
NTKERNELAPI NTSTATUS NTAPI ZwCreateKey(
  PHANDLE key_handle,
  ACCESS_MASK desired_access,
  POBJECT_ATTRIBUTES object_attributes,
  ULONG title_index,
  PUNICODE_STRING klass,
  ULONG create_options,
  PULONG disposition
);
NTKERNELAPI NTSTATUS NTAPI ZwDeleteKey(HANDLE key_handle);
NTKERNELAPI NTSTATUS NTAPI ZwQueryValueKey(
  HANDLE key_handle,
  PUNICODE_STRING value_name,
  ULONG key_value_info_class,
  PVOID key_value_info,
  ULONG length,
  PULONG result_length
);
NTKERNELAPI NTSTATUS NTAPI ZwSetValueKey(
  HANDLE key_handle,
  PUNICODE_STRING value_name,
  ULONG title_index,
  ULONG type,
  PVOID data,
  ULONG data_size
);

typedef struct _NETIO_NB_DATA_POOL {
  ULONG DataSize;
  ULONG Tag;
  BOOLEAN WithNbl;
} NETIO_NB_DATA_POOL;

PNETIO_NET_BUFFER NTAPI NetioAllocateNetBuffer(
  PMDL mdl,
  ULONG data_offset,
  ULONG data_length
)
{
  PNETIO_NET_BUFFER nb = netio_alloc_zero(sizeof(*nb), NETIO_NBL_TAG);
  if (!nb) {
    return nullptr;
  }
  nb->MdlChain = mdl;
  nb->CurrentMdl = mdl;
  nb->DataOffset = data_offset;
  nb->CurrentMdlOffset = data_offset;
  nb->DataLength = data_length;
  return nb;
}

void NTAPI NetioFreeNetBuffer(PNETIO_NET_BUFFER nb)
{
  if (nb) {
    ExFreePool(nb);
  }
}

void NTAPI NetioFreeNetBufferList(PNETIO_NET_BUFFER_LIST nbl)
{
  if (nbl) {
    ExFreePool(nbl);
  }
}

void NTAPI NetioFreeNetBufferAndNetBufferList(PNETIO_NET_BUFFER_LIST nbl)
{
  if (!nbl) {
    return;
  }
  PNETIO_NET_BUFFER nb = nbl->FirstNetBuffer;
  while (nb) {
    PNETIO_NET_BUFFER next = nb->Next;
    ExFreePool(nb);
    nb = next;
  }
  ExFreePool(nbl);
}

void NTAPI NetioCompleteNetBufferListChain(
  PNETIO_NET_BUFFER_LIST nbl_chain,
  BOOLEAN dispatch_level
)
{
  (void)dispatch_level;
  while (nbl_chain) {
    PNETIO_NET_BUFFER_LIST next = nbl_chain->Next;
    NetioFreeNetBufferList(nbl_chain);
    nbl_chain = next;
  }
}

void NTAPI NetioCompleteNetBufferAndNetBufferListChain(
  PNETIO_NET_BUFFER_LIST nbl_chain,
  BOOLEAN dispatch_level
)
{
  (void)dispatch_level;
  while (nbl_chain) {
    PNETIO_NET_BUFFER_LIST next = nbl_chain->Next;
    NetioFreeNetBufferAndNetBufferList(nbl_chain);
    nbl_chain = next;
  }
}

void NTAPI NetioCompleteCloneNetBufferListChain(
  PNETIO_NET_BUFFER_LIST nbl_chain,
  BOOLEAN dispatch_level
)
{
  while (nbl_chain) {
    PNETIO_NET_BUFFER_LIST next = nbl_chain->Next;
    netio_complete_clone_nbl(nbl_chain, nullptr, dispatch_level);
    nbl_chain = next;
  }
}

void NTAPI NetioReferenceNetBufferListChain(PNETIO_NET_BUFFER_LIST nbl_chain)
{
  for (PNETIO_NET_BUFFER_LIST cur = nbl_chain; cur; cur = cur->Next) {
    NetioReferenceNetBufferList(cur);
  }
}

void NTAPI NetioInitializeNetBufferListAndFirstNetBufferContext(
  PNETIO_NET_BUFFER_LIST nbl,
  PVOID completion_routine,
  PVOID completion_context,
  PVOID extra_context
)
{
  NetioInitializeNetBufferListContext(
    nbl, completion_routine, completion_context, extra_context
  );
}

PNETIO_NET_BUFFER_LIST NTAPI NetioAllocateAndReferenceNetBufferList(
  PVOID completion_routine,
  PVOID completion_context,
  BOOLEAN dispatch_level
)
{
  (void)dispatch_level;
  PNETIO_NET_BUFFER_LIST nbl = netio_alloc_zero(sizeof(*nbl), NETIO_NBL_TAG);
  if (!nbl) {
    return nullptr;
  }
  NetioInitializeNetBufferListContextPrimitive(
    nbl,
    completion_routine
      ? completion_routine
      : (PVOID)NetioCompleteNetBufferListChain,
    completion_context,
    nullptr
  );
  return nbl;
}

PNETIO_NET_BUFFER_LIST NTAPI
NetioAllocateAndReferenceNetBufferAndNetBufferList(
  PVOID completion_routine,
  PVOID completion_context,
  PMDL mdl,
  ULONG data_offset,
  ULONG data_length,
  BOOLEAN dispatch_level
)
{
  (void)dispatch_level;
  PNETIO_NET_BUFFER_LIST nbl = netio_alloc_zero(sizeof(*nbl), NETIO_NBL_TAG);
  PNETIO_NET_BUFFER nb = NetioAllocateNetBuffer(mdl, data_offset, data_length);
  if (!nbl || !nb) {
    if (nb) {
      ExFreePool(nb);
    }
    if (nbl) {
      ExFreePool(nbl);
    }
    return nullptr;
  }
  nbl->FirstNetBuffer = nb;
  NetioInitializeNetBufferListContextPrimitive(
    nbl,
    completion_routine
      ? completion_routine
      : (PVOID)NetioCompleteNetBufferAndNetBufferListChain,
    completion_context,
    nullptr
  );
  return nbl;
}

PNETIO_NET_BUFFER_LIST NTAPI NetioAllocateAndReferenceVacantNetBufferListEx(
  PVOID completion_routine,
  PVOID completion_context,
  ULONG flags,
  BOOLEAN dispatch_level
)
{
  (void)flags;
  return NetioAllocateAndReferenceNetBufferList(
    completion_routine, completion_context, dispatch_level
  );
}

PNETIO_NET_BUFFER_LIST NTAPI NetioAllocateAndReferenceVacantNetBufferList(
  PVOID completion_routine,
  PVOID completion_context,
  BOOLEAN dispatch_level
)
{
  return NetioAllocateAndReferenceVacantNetBufferListEx(
    completion_routine, completion_context, 0, dispatch_level
  );
}

PNETIO_NET_BUFFER_LIST NTAPI NetioAllocateAndReferenceFragmentNetBufferList(
  PNETIO_NET_BUFFER_LIST orig_nbl,
  ULONG data_offset,
  ULONG data_length,
  ULONG backfill,
  PVOID completion_routine,
  PVOID completion_context,
  BOOLEAN dispatch_level
)
{
  (void)backfill;
  return NetioAllocateAndReferenceCopyNetBufferListEx(
    orig_nbl,
    data_offset,
    data_length,
    completion_routine,
    completion_context,
    dispatch_level
  );
}

PVOID NTAPI NetioAllocateNetBufferMdlAndDataPool(ULONG data_size, ULONG tag)
{
  NETIO_NB_DATA_POOL *p = netio_alloc_zero(
    sizeof(*p), tag ? tag : NETIO_NBL_TAG
  );
  if (!p) {
    return nullptr;
  }
  p->DataSize = data_size ? data_size : 256;
  p->Tag = tag ? tag : NETIO_NBL_TAG;
  p->WithNbl = FALSE;
  return p;
}

void NTAPI NetioFreeNetBufferMdlAndDataPool(PVOID pool)
{
  if (pool) {
    ExFreePool(pool);
  }
}

PVOID NTAPI NetioAllocateNetBufferListNetBufferMdlAndDataPool(
  ULONG data_size,
  ULONG tag
)
{
  NETIO_NB_DATA_POOL *p = netio_alloc_zero(
    sizeof(*p), tag ? tag : NETIO_NBL_TAG
  );
  if (!p) {
    return nullptr;
  }
  p->DataSize = data_size ? data_size : 256;
  p->Tag = tag ? tag : NETIO_NBL_TAG;
  p->WithNbl = TRUE;
  return p;
}

void NTAPI NetioFreeNetBufferListNetBufferMdlAndDataPool(PVOID pool)
{
  if (pool) {
    ExFreePool(pool);
  }
}

PNETIO_NET_BUFFER NTAPI NetioAllocateNetBufferMdlAndData(
  PVOID pool_handle,
  ULONG data_size
)
{
  NETIO_NB_DATA_POOL *p = (NETIO_NB_DATA_POOL *)pool_handle;
  ULONG sz = data_size ? data_size : (p ? p->DataSize : 256);
  PMDL mdl = NetioAllocateMdl(&sz);
  if (!mdl) {
    return nullptr;
  }
  PNETIO_NET_BUFFER nb = NetioAllocateNetBuffer(mdl, 0, sz);
  if (!nb) {
    NetioFreeMdl(mdl);
    return nullptr;
  }
  return nb;
}

PNETIO_NET_BUFFER_LIST NTAPI
NetioAllocateAndReferenceNetBufferListNetBufferMdlAndData(
  PVOID pool_handle,
  ULONG data_size,
  PVOID completion_routine,
  PVOID completion_context,
  BOOLEAN dispatch_level
)
{
  (void)dispatch_level;
  PNETIO_NET_BUFFER nb = NetioAllocateNetBufferMdlAndData(
    pool_handle, data_size
  );
  if (!nb) {
    return nullptr;
  }
  PNETIO_NET_BUFFER_LIST nbl = netio_alloc_zero(sizeof(*nbl), NETIO_NBL_TAG);
  if (!nbl) {
    if (nb->MdlChain) {
      NetioFreeMdl(nb->MdlChain);
    }
    ExFreePool(nb);
    return nullptr;
  }
  nbl->FirstNetBuffer = nb;
  NetioInitializeNetBufferListContextPrimitive(
    nbl,
    completion_routine
      ? completion_routine
      : (PVOID)NetioCompleteCopyNetBufferListChain,
    completion_context,
    nullptr
  );
  return nbl;
}

void NTAPI NetioAdvanceToLocationInNetBuffer(
  PNETIO_NET_BUFFER nb,
  ULONG target_offset
)
{
  if (!nb || target_offset <= nb->DataOffset) {
    return;
  }
  ULONG delta = target_offset - nb->DataOffset;
  if (delta > nb->DataLength) {
    delta = nb->DataLength;
  }
  nb->DataOffset += delta;
  nb->DataLength -= delta;
  ULONG rem = delta;
  while (nb->CurrentMdl && rem > 0) {
    ULONG avail = nb->CurrentMdl->ByteCount - nb->CurrentMdlOffset;
    if (rem < avail) {
      nb->CurrentMdlOffset += rem;
      rem = 0;
    }
    else {
      rem -= avail;
      nb->CurrentMdl = nb->CurrentMdl->Next;
      nb->CurrentMdlOffset = 0;
    }
  }
}

NTSTATUS NTAPI NetioExpandNetBuffer(
  PNETIO_NET_BUFFER nb,
  ULONG add_length,
  ULONG flags
)
{
  (void)flags;
  if (!nb) {
    return STATUS_INVALID_PARAMETER;
  }
  if (!add_length) {
    return STATUS_SUCCESS;
  }
  ULONG sz = add_length;
  PMDL mdl = NetioAllocateMdl(&sz);
  if (!mdl) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  if (!nb->MdlChain) {
    nb->MdlChain = mdl;
    nb->CurrentMdl = mdl;
    nb->CurrentMdlOffset = 0;
  }
  else {
    PMDL tail = nb->MdlChain;
    while (tail->Next) {
      tail = tail->Next;
    }
    tail->Next = mdl;
  }
  nb->DataLength += add_length;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioExtendNetBuffer(
  PNETIO_NET_BUFFER nb,
  ULONG new_length
)
{
  if (!nb) {
    return STATUS_INVALID_PARAMETER;
  }
  if (new_length <= nb->DataLength) {
    return STATUS_SUCCESS;
  }
  return NetioExpandNetBuffer(nb, new_length - nb->DataLength, 0);
}

void NTAPI NetioCleanupNetBufferListInformation(PNETIO_NET_BUFFER_LIST nbl)
{
  if (!nbl) {
    return;
  }
  memset(nbl->NetBufferListInfo, 0, sizeof(nbl->NetBufferListInfo));
}

void NTAPI NetioCopyNetBufferListQoSInformation(
  PNETIO_NET_BUFFER_LIST dst,
  const NETIO_NET_BUFFER_LIST *src
)
{
  if (!dst || !src) {
    return;
  }
  dst->NetBufferListInfo[10] = src->NetBufferListInfo[10];
  dst->NetBufferListInfo[11] = src->NetBufferListInfo[11];
}

NTSTATUS NTAPI NetioAssociateQoSFlowWithNbl(
  HANDLE flow_handle,
  PNETIO_NET_BUFFER_LIST nbl
)
{
  if (!nbl) {
    return STATUS_INVALID_PARAMETER;
  }
  nbl->NetBufferListInfo[10] = flow_handle;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioGetStatsForQoSFlow(
  HANDLE flow_handle,
  PVOID stats_out,
  ULONG stats_size
)
{
  if (!flow_handle || !stats_out) {
    return STATUS_INVALID_PARAMETER;
  }
  if (stats_size) {
    memset(stats_out, 0, stats_size);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioQueryFlowTrafficClass(
  HANDLE flow_handle,
  PULONG dscp_out,
  PULONG priority_out
)
{
  NETIO_QOS_FLOW *flow = (NETIO_QOS_FLOW *)flow_handle;
  if (!flow) {
    return STATUS_INVALID_PARAMETER;
  }
  if (dscp_out) {
    *dscp_out = 0;
  }
  if (priority_out) {
    *priority_out = flow->Priority;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioQueryNetBufferListTrafficClass2(
  const NETIO_NET_BUFFER_LIST *nbl,
  PULONG dscp_out,
  PULONG priority_out
)
{
  if (!nbl) {
    return STATUS_INVALID_PARAMETER;
  }
  HANDLE flow = (HANDLE)nbl->NetBufferListInfo[10];
  if (flow) {
    return NetioQueryFlowTrafficClass(flow, dscp_out, priority_out);
  }
  if (dscp_out) {
    *dscp_out = 0;
  }
  if (priority_out) {
    *priority_out = 0;
  }
  return STATUS_SUCCESS;
}

typedef struct _NETIO_FLOW_ENTRY {
  LIST_ENTRY Link;
  ULONG64 KeyHash;
  ULONG KeyLen;
  UCHAR Key[64];
  PVOID Context;
  volatile LONG Refs;
  BOOLEAN IsVSwitch;
  ULONG64 LastTick;
} NETIO_FLOW_ENTRY;

static LIST_ENTRY g_flows_list;
static BOOLEAN g_flows_ready = FALSE;

NTSTATUS NTAPI NetioInitializeFlowsManager(void)
{
  netio_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_netio_misc_lock, &irql);
  if (!g_flows_ready) {
    InitializeListHead(&g_flows_list);
    g_flows_ready = TRUE;
  }
  KeReleaseSpinLock(&g_netio_misc_lock, irql);
  return STATUS_SUCCESS;
}

void NTAPI NetioUnInitializeFlowsManager(void)
{
  netio_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_netio_misc_lock, &irql);
  if (g_flows_ready) {
    while (!IsListEmpty(&g_flows_list)) {
      PLIST_ENTRY e = RemoveHeadList(&g_flows_list);
      NETIO_FLOW_ENTRY *f = CONTAINING_RECORD(e, NETIO_FLOW_ENTRY, Link);
      ExFreePool(f);
    }
    g_flows_ready = FALSE;
  }
  KeReleaseSpinLock(&g_netio_misc_lock, irql);
}

static NTSTATUS flow_create_common(
  const void *key,
  ULONG key_len,
  BOOLEAN is_vswitch,
  PVOID *flow_out
)
{
  NetioInitializeFlowsManager();
  if (!flow_out) {
    return STATUS_INVALID_PARAMETER;
  }
  NETIO_FLOW_ENTRY *f = netio_alloc_zero(sizeof(*f), NETIO_FLOW_TAG);
  if (!f) {
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  ULONG copy = key_len < sizeof(f->Key) ? key_len : (ULONG)sizeof(f->Key);
  if (key && copy) {
    memcpy(f->Key, key, copy);
    f->KeyHash = RtlCompute37Hash(0, f->Key, copy);
  }
  f->KeyLen = copy;
  f->Refs = 1;
  f->IsVSwitch = is_vswitch;

  KIRQL irql;
  KeAcquireSpinLock(&g_netio_misc_lock, &irql);
  InsertTailList(&g_flows_list, &f->Link);
  KeReleaseSpinLock(&g_netio_misc_lock, irql);
  *flow_out = f;
  return STATUS_SUCCESS;
}

static PVOID flow_lookup_common(
  const void *key,
  ULONG key_len,
  BOOLEAN is_vswitch
)
{
  NetioInitializeFlowsManager();
  if (!key || !key_len) {
    return nullptr;
  }
  ULONG copy = key_len < 64 ? key_len : 64;
  ULONG h = RtlCompute37Hash(0, (const UCHAR *)key, copy);

  KIRQL irql;
  KeAcquireSpinLock(&g_netio_misc_lock, &irql);
  for (
    PLIST_ENTRY e = g_flows_list.Flink;
    e != &g_flows_list;
    e = e->Flink
  ) {
    NETIO_FLOW_ENTRY *f = CONTAINING_RECORD(e, NETIO_FLOW_ENTRY, Link);
    if (
      f->IsVSwitch == is_vswitch &&
      f->KeyHash == h &&
      f->KeyLen == copy &&
      memcmp(f->Key, key, copy) == 0
    ) {
      __atomic_add_fetch(&f->Refs, 1, __ATOMIC_ACQ_REL);
      KeReleaseSpinLock(&g_netio_misc_lock, irql);
      return f;
    }
  }
  KeReleaseSpinLock(&g_netio_misc_lock, irql);
  return nullptr;
}

NTSTATUS NTAPI NetioCreateForwardFlow(
  const void *key,
  ULONG key_len,
  PVOID *flow_out
)
{
  return flow_create_common(key, key_len, FALSE, flow_out);
}

PVOID NTAPI NetioLookupForwardFlow(const void *key, ULONG key_len)
{
  return flow_lookup_common(key, key_len, FALSE);
}

NTSTATUS NTAPI NetioCreatevSwitchForwardFlow(
  const void *key,
  ULONG key_len,
  PVOID *flow_out
)
{
  return flow_create_common(key, key_len, TRUE, flow_out);
}

PVOID NTAPI NetioLookupvSwitchForwardFlow(const void *key, ULONG key_len)
{
  return flow_lookup_common(key, key_len, TRUE);
}

void NTAPI NetioRefreshFlow(PVOID flow_handle)
{
  NETIO_FLOW_ENTRY *f = (NETIO_FLOW_ENTRY *)flow_handle;
  if (f) {
    f->LastTick++;
  }
}

void NTAPI NetioReleaseFlow(PVOID flow_handle)
{
  NETIO_FLOW_ENTRY *f = (NETIO_FLOW_ENTRY *)flow_handle;
  if (!f) {
    return;
  }
  if (__atomic_sub_fetch(&f->Refs, 1, __ATOMIC_ACQ_REL) == 0) {
    KIRQL irql;
    KeAcquireSpinLock(&g_netio_misc_lock, &irql);
    RemoveEntryList(&f->Link);
    KeReleaseSpinLock(&g_netio_misc_lock, irql);
    ExFreePool(f);
  }
}

NTSTATUS NTAPI NetioFlowAssociateContext(PVOID flow_handle, PVOID context)
{
  NETIO_FLOW_ENTRY *f = (NETIO_FLOW_ENTRY *)flow_handle;
  if (!f) {
    return STATUS_INVALID_PARAMETER;
  }
  f->Context = context;
  return STATUS_SUCCESS;
}

PVOID NTAPI NetioFlowRetrieveContext(PVOID flow_handle)
{
  NETIO_FLOW_ENTRY *f = (NETIO_FLOW_ENTRY *)flow_handle;
  return f ? f->Context : nullptr;
}

NTSTATUS NTAPI NetioFlowRemoveContext(PVOID flow_handle)
{
  NETIO_FLOW_ENTRY *f = (NETIO_FLOW_ENTRY *)flow_handle;
  if (!f) {
    return STATUS_INVALID_PARAMETER;
  }
  f->Context = nullptr;
  return STATUS_SUCCESS;
}

#define NETIO_NCM_MAX_RTC_PIDS 32u

typedef struct _NETIO_NCM_STATE {
  BOOLEAN Initialized;
  BOOLEAN AoAcCapable;
  ULONG ActiveRefs;
  ULONG BaseSlots;
  USHORT RtcPortHint;
  USHORT RtcRangeStart;
  USHORT RtcRangeEnd;
  ULONG EvictionCount;
  ULONG LastEvictedIf;
  ULONG LastEvictedPattern;
  ULONG RedirectCount;
  ULONG64 LastRedirectIf;
  ULONG NcContextCount;
  ULONG NcSignalCount;
  ULONG TlObjectCount;
  ULONG RtcPidCount;
  HANDLE RtcPids[NETIO_NCM_MAX_RTC_PIDS];
} NETIO_NCM_STATE;

static NETIO_NCM_STATE g_ncm_state;

NTSTATUS NTAPI NetioNcmInitializeState(void)
{
  netio_ensure_init();
  g_ncm_state.Initialized = TRUE;
  g_ncm_state.AoAcCapable = FALSE;
  g_ncm_state.BaseSlots = 16;
  return STATUS_SUCCESS;
}

void NTAPI NetioNcmCleanupState(void)
{
  memset(&g_ncm_state, 0, sizeof(g_ncm_state));
}

BOOLEAN NTAPI NetioNcmFastCheckIsAoAcCapable(void)
{
  return g_ncm_state.AoAcCapable;
}

NTSTATUS NTAPI NetioNcmActiveReferenceRequest(BOOLEAN acquire, PVOID ctx)
{
  (void)ctx;
  if (acquire) {
    __atomic_add_fetch(&g_ncm_state.ActiveRefs, 1, __ATOMIC_ACQ_REL);
  }
  else if (g_ncm_state.ActiveRefs > 0) {
    __atomic_sub_fetch(&g_ncm_state.ActiveRefs, 1, __ATOMIC_ACQ_REL);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioNcmFastActiveReferenceRequest(BOOLEAN acquire, PVOID ctx)
{
  return NetioNcmActiveReferenceRequest(acquire, ctx);
}

NTSTATUS NTAPI NetioNcmStoreRtcPortHint(USHORT port)
{
  g_ncm_state.RtcPortHint = port;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioNcmQueryRtcPortHint(PUSHORT port_out)
{
  if (!port_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *port_out = g_ncm_state.RtcPortHint;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioNcmStoreRtcPortRange(USHORT start_port, USHORT end_port)
{
  g_ncm_state.RtcRangeStart = start_port;
  g_ncm_state.RtcRangeEnd = end_port;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioNcmQueryRtcPortRange(
  PUSHORT start_port_out,
  PUSHORT end_port_out
)
{
  if (start_port_out) {
    *start_port_out = g_ncm_state.RtcRangeStart;
  }
  if (end_port_out) {
    *end_port_out = g_ncm_state.RtcRangeEnd;
  }
  return STATUS_SUCCESS;
}

void NTAPI NetioNcmStoreBaseSupportedSlots(ULONG slots)
{
  __atomic_store_n(&g_ncm_state.BaseSlots, slots, __ATOMIC_RELEASE);
}

BOOLEAN NTAPI NetioNcmPatternCoalescingRequired(ULONG slot_count)
{
  if (!__atomic_load_n(&g_ncm_state.Initialized, __ATOMIC_ACQUIRE)) {
    return FALSE;
  }
  ULONG base = __atomic_load_n(&g_ncm_state.BaseSlots, __ATOMIC_RELAXED);
  return (BOOLEAN)(slot_count < base);
}

NTSTATUS NTAPI NetioNcmHandlePatternEviction(
  PVOID if_ctx,
  PVOID pattern_info,
  ULONG pattern_id
)
{
  netio_ensure_init();
  KIRQL irql;
  KeAcquireSpinLock(&g_netio_misc_lock, &irql);
  g_ncm_state.EvictionCount++;
  g_ncm_state.LastEvictedIf = (ULONG)(ULONG_PTR)if_ctx;
  g_ncm_state.LastEvictedPattern = pattern_id;
  (void)pattern_info;
  KeReleaseSpinLock(&g_netio_misc_lock, irql);
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI NetioNcmIsOwningProcessRtcApp(PEPROCESS process)
{
  if (!__atomic_load_n(&g_ncm_state.Initialized, __ATOMIC_ACQUIRE)) {
    return FALSE;
  }
  ULONG count = __atomic_load_n(&g_ncm_state.RtcPidCount, __ATOMIC_ACQUIRE);
  if (count == 0) {
    return FALSE;
  }
  HANDLE pid = process ? PsGetProcessId(process) : PsGetCurrentProcessId();
  BOOLEAN found = FALSE;
  KIRQL irql;
  KeAcquireSpinLock(&g_netio_misc_lock, &irql);
  ULONG n = g_ncm_state.RtcPidCount;
  if (n > NETIO_NCM_MAX_RTC_PIDS) {
    n = NETIO_NCM_MAX_RTC_PIDS;
  }
  for (ULONG i = 0; i < n; i++) {
    if (g_ncm_state.RtcPids[i] == pid) {
      found = TRUE;
      break;
    }
  }
  KeReleaseSpinLock(&g_netio_misc_lock, irql);
  return found;
}

BOOLEAN NTAPI NetioNcmTrackIsLegitimateWake(PVOID wake_info)
{
  (void)wake_info;
  return TRUE;
}

NTSTATUS NTAPI NetioNcmNotificationChannelContextRequest(
  PVOID context,
  PVOID params,
  ULONG op
)
{
  netio_ensure_init();
  (void)context;
  (void)params;
  if (op != 2 &&
      !__atomic_load_n(&g_ncm_state.Initialized, __ATOMIC_ACQUIRE)) {
    return STATUS_ACCESS_DENIED;
  }
  switch (op) {
    case 0:
      __atomic_add_fetch(&g_ncm_state.NcContextCount, 1, __ATOMIC_ACQ_REL);
      return STATUS_SUCCESS;
    case 1:
      return STATUS_SUCCESS;
    case 2:
    case 3:
      if (__atomic_load_n(&g_ncm_state.NcContextCount, __ATOMIC_ACQUIRE) > 0) {
        __atomic_sub_fetch(&g_ncm_state.NcContextCount, 1, __ATOMIC_ACQ_REL);
      }
      return STATUS_SUCCESS;
    default:
      return STATUS_INVALID_PARAMETER;
  }
}

NTSTATUS NTAPI NetioNcmGetAllNotificationChannelContextParameters(
  PVOID out_buf,
  PULONG out_len
)
{
  if (out_len) {
    *out_len = 0;
  }
  if (out_buf) {
    return STATUS_SUCCESS;
  }
  return STATUS_SUCCESS;
}

void NTAPI NetioNcmSignalNcContextWorkQueueRoutine(PVOID context)
{
  __atomic_add_fetch(&g_ncm_state.NcSignalCount, 1, __ATOMIC_RELAXED);
  if (context) {
    *(volatile ULONG *)context = 0;
  }
}

NTSTATUS NTAPI NetioNcmNotifyRedirectOnInterface(PVOID if_handle, PVOID info)
{
  (void)info;
  if (!if_handle) {
    return STATUS_SUCCESS;
  }
  __atomic_add_fetch(&g_ncm_state.RedirectCount, 1, __ATOMIC_RELAXED);
  __atomic_store_n(
    &g_ncm_state.LastRedirectIf, (ULONG64)(ULONG_PTR)if_handle, __ATOMIC_RELEASE
  );
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioNcmTlObjectRequest(
  PVOID request,
  ULONG op,
  PVOID params
)
{
  (void)params;
  switch (op) {
    case 0:
      __atomic_add_fetch(&g_ncm_state.TlObjectCount, 1, __ATOMIC_ACQ_REL);
      return STATUS_SUCCESS;
    case 1:
      return STATUS_SUCCESS;
    case 2:
      if (!request) {
        return STATUS_INVALID_PARAMETER;
      }
      return STATUS_SUCCESS;
    case 3:
    case 4:
      if (__atomic_load_n(&g_ncm_state.TlObjectCount, __ATOMIC_ACQUIRE) > 0) {
        __atomic_sub_fetch(&g_ncm_state.TlObjectCount, 1, __ATOMIC_ACQ_REL);
      }
      return STATUS_SUCCESS;
    default:
      return STATUS_INVALID_PARAMETER;
  }
}

typedef struct _NETIO_NRT_RECORD {
  volatile LONG Refs;
  ULONG IfIndex;
  PVOID Context;
  BOOLEAN PktTagging;
  UCHAR IpAddr[16];
  ULONG IpLen;
} NETIO_NRT_RECORD;

static BOOLEAN g_nrt_started = FALSE;

NTSTATUS NTAPI NetioNrtStart(PDEVICE_OBJECT tracker_device)
{
  g_nrt_tracker_device = tracker_device;
  g_nrt_started = TRUE;
  return STATUS_SUCCESS;
}

void NTAPI NetioNrtStop(void)
{
  g_nrt_started = FALSE;
  g_nrt_tracker_device = nullptr;
}

NTSTATUS NTAPI NetioNrtDispatch(PDEVICE_OBJECT device, PIRP irp)
{
  (void)device;
  if (!irp) {
    return STATUS_INVALID_PARAMETER;
  }
  NTSTATUS st = g_nrt_started ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
  irp->IoStatus.Status = st;
  irp->IoStatus.Information = 0;
  IofCompleteRequest(irp, IO_NO_INCREMENT);
  return st;
}

void NTAPI NetioNrtReferenceRecord(PVOID record)
{
  NETIO_NRT_RECORD *r = (NETIO_NRT_RECORD *)record;
  if (r) {
    __atomic_add_fetch(&r->Refs, 1, __ATOMIC_ACQ_REL);
  }
}

void NTAPI NetioNrtDereferenceRecord(PVOID record)
{
  NETIO_NRT_RECORD *r = (NETIO_NRT_RECORD *)record;
  if (r && __atomic_sub_fetch(&r->Refs, 1, __ATOMIC_ACQ_REL) == 0) {
    ExFreePool(r);
  }
}

NTSTATUS NTAPI NetioNrtAssociateContext(PVOID record, PVOID context)
{
  NETIO_NRT_RECORD *r = (NETIO_NRT_RECORD *)record;
  if (!r) {
    return STATUS_INVALID_PARAMETER;
  }
  r->Context = context;
  return STATUS_SUCCESS;
}

void NTAPI NetioNrtDisassociateContext(PVOID record)
{
  NETIO_NRT_RECORD *r = (NETIO_NRT_RECORD *)record;
  if (r) {
    r->Context = nullptr;
  }
}

ULONG NTAPI NetioNrtGetIfIndex(const void *record)
{
  const NETIO_NRT_RECORD *r = (const NETIO_NRT_RECORD *)record;
  return r ? r->IfIndex : 0;
}

BOOLEAN NTAPI NetioNrtIsIpInRecord(
  const void *record,
  const UCHAR *ip,
  ULONG ip_len
)
{
  const NETIO_NRT_RECORD *r = (const NETIO_NRT_RECORD *)record;
  if (!r || !ip || ip_len != r->IpLen || !ip_len) {
    return FALSE;
  }
  return memcmp(r->IpAddr, ip, ip_len) == 0;
}

static volatile ULONG g_nrt_log_count = 0;
static volatile ULONG g_nrt_last_if = 0;

static BOOLEAN nrt_wcs_eq_n(const WCHAR *a, const WCHAR *b, ULONG max_chars)
{
  if (!a || !b) {
    return FALSE;
  }
  for (ULONG i = 0; i < max_chars; i++) {
    if (a[i] != b[i]) {
      return FALSE;
    }
    if (a[i] == 0) {
      return TRUE;
    }
  }
  return TRUE;
}

typedef struct _NETIO_NRT_PROXY_LIST {
  ULONG64 Reserved;
  USHORT Count;
  USHORT Pad[3];
  PCWSTR Proxies[1];
} NETIO_NRT_PROXY_LIST;

BOOLEAN NTAPI NetioNrtIsProxyInRecord(const void *record, const WCHAR *proxy)
{
  if (!record || !proxy) {
    return FALSE;
  }
  const NETIO_NRT_PROXY_LIST *list =
    *(const NETIO_NRT_PROXY_LIST *const *)((const UCHAR *)record + 0x48);
  if (!list) {
    return FALSE;
  }
  for (USHORT i = 0; i < list->Count; i++) {
    if (list->Proxies[i] && nrt_wcs_eq_n(proxy, list->Proxies[i], 0xFFu)) {
      return TRUE;
    }
  }
  return FALSE;
}

BOOLEAN NTAPI NetioNrtIsPktTaggingEnabled(const void *record)
{
  const NETIO_NRT_RECORD *r = (const NETIO_NRT_RECORD *)record;
  return r ? r->PktTagging : FALSE;
}

void NTAPI NetioNrtWppLogRecord(const void *record)
{
  const NETIO_NRT_RECORD *r = (const NETIO_NRT_RECORD *)record;
  __atomic_add_fetch(&g_nrt_log_count, 1, __ATOMIC_RELAXED);
  if (r) {
    __atomic_store_n(&g_nrt_last_if, r->IfIndex, __ATOMIC_RELAXED);
  }
}

static ULONG ph_fold_checksum(ULONG sum)
{
  while (sum >> 16) {
    sum = (sum & 0xFFFFu) + (sum >> 16);
  }
  return sum;
}

static ULONG ph_sum_bytes(const UCHAR *data, ULONG len, ULONG init)
{
  ULONG64 acc = 0;
  while (len >= 8) {
    ULONG64 w;
    memcpy(&w, data, sizeof(w));
    acc += w;
    if (acc < w) {
      acc++;
    }
    data += 8;
    len -= 8;
  }
  while (len >= 2) {
    USHORT w;
    memcpy(&w, data, sizeof(w));
    acc += w;
    if (acc < w) {
      acc++;
    }
    data += 2;
    len -= 2;
  }
  if (len) {
    UCHAR b = *data;
    acc += b;
    if (acc < b) {
      acc++;
    }
  }
  acc = (acc & 0xFFFFFFFFull) + (acc >> 32);
  ULONG sum = (ULONG)((acc & 0xFFFFull) + (acc >> 16));
  sum = ph_fold_checksum(sum);
  USHORT be_sum = (USHORT)((sum >> 8) | ((sum & 0xFFu) << 8));
  return ph_fold_checksum(init + be_sum);
}

PNETIO_NET_BUFFER_LIST NTAPI NetioPhAllocatePacket(
  ULONG data_length,
  PVOID *data_out
)
{
  PNETIO_NET_BUFFER_LIST nbl =
    NetioAllocateAndReferenceNetBufferListNetBufferMdlAndData(
      nullptr, data_length ? data_length : 64, nullptr, nullptr, FALSE
    );
  if (nbl && data_out && nbl->FirstNetBuffer && nbl->FirstNetBuffer->MdlChain) {
    *data_out = netio_mdl_va(nbl->FirstNetBuffer->MdlChain);
  }
  return nbl;
}

USHORT NTAPI NetioPhComputePseudoHeaderChecksum(
  const UCHAR *src_addr,
  const UCHAR *dst_addr,
  USHORT family,
  ULONG payload_len,
  UCHAR protocol
)
{
  if (!src_addr || !dst_addr) {
    return 0;
  }
  ULONG sum = 0;
  if (family == 2) {
    sum = ph_sum_bytes(src_addr, 4, sum);
    sum = ph_sum_bytes(dst_addr, 4, sum);
    sum += protocol;
    sum += (payload_len & 0xFFFFu);
  }
  else if (family == 23) {
    sum = ph_sum_bytes(src_addr, 16, sum);
    sum = ph_sum_bytes(dst_addr, 16, sum);
    sum += (payload_len >> 16) & 0xFFFFu;
    sum += payload_len & 0xFFFFu;
    sum += protocol;
  }
  return (USHORT)ph_fold_checksum(sum);
}

USHORT NTAPI NetioPhChecksumIpDatagramWithInitialChecksum(
  PNETIO_NET_BUFFER nb,
  ULONG offset,
  ULONG length,
  USHORT initial_checksum
)
{
  if (!nb || !nb->MdlChain || !length) {
    return (USHORT)(~initial_checksum & 0xFFFFu);
  }
  ULONG sum = initial_checksum;
  ULONG skip = nb->DataOffset + offset;
  ULONG rem = length;
  BOOLEAN odd = FALSE;

  for (PMDL m = nb->MdlChain; m && rem > 0; m = m->Next) {
    if (skip >= m->ByteCount) {
      skip -= m->ByteCount;
      continue;
    }
    UCHAR *va = netio_mdl_va(m);
    ULONG avail = m->ByteCount - skip;
    ULONG take = rem < avail ? rem : avail;
    if (va && take > 0) {
      const UCHAR *p = va + skip;
      ULONG n = take;
      if (odd) {
        sum = ph_fold_checksum(sum + (ULONG)p[0]);
        p++;
        n--;
        odd = FALSE;
      }
      if (n > 0) {
        sum = ph_sum_bytes(p, n, sum);
        if (n & 1u) {
          odd = TRUE;
        }
      }
    }
    rem -= take;
    skip = 0;
  }
  return (USHORT)(~sum & 0xFFFFu);
}

USHORT NTAPI NetioPhChecksumIpDatagram(
  PNETIO_NET_BUFFER nb,
  ULONG offset,
  ULONG length
)
{
  return NetioPhChecksumIpDatagramWithInitialChecksum(nb, offset, length, 0);
}

USHORT NTAPI NetioPhGetAddressFamily(const UCHAR *ip_hdr)
{
  if (!ip_hdr) {
    return 0;
  }
  UCHAR ver = ip_hdr[0] & 0xF0u;
  if (ver == 0x40u) {
    return 2;
  }
  if (ver == 0x60u) {
    return 23;
  }
  return 0;
}

ULONG NTAPI NetioPhGetDefaultIpHeaderSize(USHORT family)
{
  if (family == 2) {
    return 20;
  }
  if (family == 23) {
    return 40;
  }
  return 0;
}

const UCHAR *NTAPI NetioPhGetIpHeader(
  PNETIO_NET_BUFFER nb,
  ULONG *hdr_len_out
)
{
  if (!nb || !nb->MdlChain) {
    return nullptr;
  }
  UCHAR *va = netio_mdl_va(nb->MdlChain);
  if (!va || nb->DataOffset >= nb->MdlChain->ByteCount) {
    return nullptr;
  }
  const UCHAR *hdr = va + nb->DataOffset;
  if (hdr_len_out) {
    UCHAR ver = hdr[0] & 0xF0u;
    if (ver == 0x40u) {
      *hdr_len_out = (ULONG)(hdr[0] & 0x0Fu) * 4u;
    }
    else if (ver == 0x60u) {
      *hdr_len_out = 40;
    }
    else {
      *hdr_len_out = 0;
    }
  }
  return hdr;
}

UCHAR NTAPI NetioPhGetIpUlProtocol(const UCHAR *ip_hdr, ULONG len)
{
  if (!ip_hdr || len < 10) {
    return 0;
  }
  UCHAR ver = ip_hdr[0] & 0xF0u;
  if (ver == 0x40u) {
    return ip_hdr[9];
  }
  if (ver == 0x60u && len >= 40) {
    return ip_hdr[6];
  }
  return 0;
}

ULONG NTAPI NetioPhGetTransportHeaderSize(
  UCHAR protocol,
  const UCHAR *hdr,
  ULONG avail_len
)
{
  if (protocol == 17) {
    return 8;
  }
  if (protocol == 6) {
    if (hdr && avail_len >= 13) {
      ULONG hlen = (ULONG)(hdr[12] >> 4) * 4u;
      return hlen >= 20 ? hlen : 20;
    }
    return 20;
  }
  if (protocol == 1 || protocol == 58) {
    return 8;
  }
  return 0;
}

const UCHAR *NTAPI NetioPhSkipAllIpv6OptionsContiguous(
  const UCHAR *buf,
  ULONG len,
  UCHAR *next_hdr_io,
  ULONG *offset_out
)
{
  if (!buf || len < 40 || !next_hdr_io) {
    return nullptr;
  }
  UCHAR nh = *next_hdr_io;
  ULONG off = 40;
  while (off + 2 <= len) {
    if (nh == 0 || nh == 43 || nh == 60) {
      UCHAR next = buf[off];
      ULONG ext_len = ((ULONG)buf[off + 1] + 1u) * 8u;
      if (off + ext_len > len) {
        return nullptr;
      }
      off += ext_len;
      nh = next;
    }
    else if (nh == 44) {
      if (off + 8 > len) {
        return nullptr;
      }
      nh = buf[off];
      off += 8;
    }
    else {
      break;
    }
  }
  *next_hdr_io = nh;
  if (offset_out) {
    *offset_out = off;
  }
  return buf + off;
}

const UCHAR *NTAPI NetioPhSkipToTransportHeaderContiguous(
  const UCHAR *ip_hdr,
  ULONG len,
  UCHAR *protocol_out,
  ULONG *offset_out
)
{
  if (!ip_hdr || len < 20) {
    return nullptr;
  }
  UCHAR ver = ip_hdr[0] & 0xF0u;
  if (ver == 0x40u) {
    ULONG hlen = (ULONG)(ip_hdr[0] & 0x0Fu) * 4u;
    if (hlen < 20 || hlen > len) {
      return nullptr;
    }
    if (protocol_out) {
      *protocol_out = ip_hdr[9];
    }
    if (offset_out) {
      *offset_out = hlen;
    }
    return ip_hdr + hlen;
  }
  if (ver == 0x60u && len >= 40) {
    UCHAR nh = ip_hdr[6];
    const UCHAR *res = NetioPhSkipAllIpv6OptionsContiguous(
      ip_hdr, len, &nh, offset_out
    );
    if (protocol_out) {
      *protocol_out = nh;
    }
    return res;
  }
  return nullptr;
}

const UCHAR *NTAPI NetioPhFindTcpOption(
  const UCHAR *tcp_hdr,
  ULONG tcp_hdr_len,
  UCHAR option_kind,
  UCHAR *option_len_out
)
{
  if (!tcp_hdr || tcp_hdr_len <= 20) {
    return nullptr;
  }
  ULONG off = 20;
  while (off < tcp_hdr_len) {
    UCHAR kind = tcp_hdr[off];
    if (kind == 0) {
      break;
    }
    if (kind == 1) {
      if (option_kind == 1) {
        if (option_len_out) {
          *option_len_out = 1;
        }
        return tcp_hdr + off;
      }
      off++;
      continue;
    }
    if (off + 1 >= tcp_hdr_len) {
      break;
    }
    UCHAR olen = tcp_hdr[off + 1];
    if (olen < 2 || off + olen > tcp_hdr_len) {
      break;
    }
    if (kind == option_kind) {
      if (option_len_out) {
        *option_len_out = olen;
      }
      return tcp_hdr + off;
    }
    off += olen;
  }
  return nullptr;
}

USHORT NTAPI NetioPhUpdateTcpChecksum(
  USHORT old_csum,
  USHORT old_val,
  USHORT new_val
)
{
  ULONG sum = (ULONG)(~old_csum & 0xFFFFu);
  sum += (ULONG)(~old_val & 0xFFFFu);
  sum += (ULONG)new_val;
  sum = ph_fold_checksum(sum);
  return (USHORT)(~sum & 0xFFFFu);
}

NTSTATUS NTAPI NetioPhFillUInt16AtOffset(
  USHORT value,
  USHORT offset,
  PNETIO_NET_BUFFER nb
)
{
  if (!nb || !nb->MdlChain) {
    return STATUS_INVALID_PARAMETER;
  }
  UCHAR bytes[2];
  bytes[0] = (UCHAR)(value >> 8);
  bytes[1] = (UCHAR)(value & 0xFFu);
  SIZE_T copied = 0;
  return RtlCopyBufferToMdl(
    bytes, nb->MdlChain, (SIZE_T)nb->DataOffset + offset, 2, &copied
  );
}

UCHAR NTAPI NetioPhGetHopLimit(const UCHAR *ip_hdr)
{
  if (!ip_hdr) {
    return 0;
  }
  UCHAR ver = ip_hdr[0] & 0xF0u;
  if (ver == 0x40u) {
    return ip_hdr[8];
  }
  if (ver == 0x60u) {
    return ip_hdr[7];
  }
  return 0;
}

NTSTATUS NTAPI NetioPhSkipAllIpv6Options(
  const UCHAR *pkt,
  ULONG pkt_len,
  PULONG offset_out,
  PUCHAR next_hdr_out
)
{
  if (!pkt || pkt_len < 40) {
    return STATUS_INVALID_PARAMETER;
  }
  UCHAR nh = pkt[6];
  ULONG off = 40;
  while (off + 2 <= pkt_len) {
    if (nh == 0 || nh == 43 || nh == 60) {
      if (off + 8 > pkt_len) {
        break;
      }
      UCHAR ext_next = pkt[off];
      ULONG ext_len = ((ULONG)pkt[off + 1] + 1u) * 8u;
      if (off + ext_len > pkt_len) {
        break;
      }
      nh = ext_next;
      off += ext_len;
    }
    else if (nh == 44) {
      if (off + 8 > pkt_len) {
        break;
      }
      nh = pkt[off];
      off += 8;
    }
    else {
      break;
    }
  }
  if (offset_out) {
    *offset_out = off;
  }
  if (next_hdr_out) {
    *next_hdr_out = nh;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioPhSkipToTransportHeader(
  const UCHAR *pkt,
  ULONG pkt_len,
  PULONG offset_out,
  PUCHAR protocol_out
)
{
  if (!pkt || pkt_len < 20) {
    return STATUS_INVALID_PARAMETER;
  }
  UCHAR ver = pkt[0] >> 4;
  if (ver == 4) {
    ULONG ihl = (ULONG)(pkt[0] & 0x0Fu) * 4u;
    if (ihl < 20 || ihl > pkt_len) {
      return STATUS_INVALID_PARAMETER;
    }
    if (offset_out) {
      *offset_out = ihl;
    }
    if (protocol_out) {
      *protocol_out = pkt[9];
    }
    return STATUS_SUCCESS;
  }
  if (ver == 6) {
    return NetioPhSkipAllIpv6Options(pkt, pkt_len, offset_out, protocol_out);
  }
  return STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI NetioPhCreateArpPacket(
  USHORT opcode,
  const UCHAR *src_mac,
  const UCHAR *src_ip,
  const UCHAR *dst_mac,
  const UCHAR *dst_ip,
  PNETIO_NET_BUFFER_LIST *nbl_out
)
{
  if (!src_mac || !src_ip || !dst_ip || !nbl_out) {
    return STATUS_INVALID_PARAMETER;
  }
  UCHAR *pkt = nullptr;
  PNETIO_NET_BUFFER_LIST nbl = NetioPhAllocatePacket(28, (PVOID *)&pkt);
  if (!nbl || !pkt) {
    if (nbl) {
      NetioCompleteCopyNetBufferListChain(nbl, FALSE);
    }
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  pkt[0] = 0x00;
  pkt[1] = 0x01;
  pkt[2] = 0x08;
  pkt[3] = 0x00;
  pkt[4] = 6;
  pkt[5] = 4;
  pkt[6] = (UCHAR)(opcode >> 8);
  pkt[7] = (UCHAR)(opcode & 0xFFu);
  memcpy(pkt + 8, src_mac, 6);
  memcpy(pkt + 14, src_ip, 4);
  if (dst_mac) {
    memcpy(pkt + 18, dst_mac, 6);
  }
  memcpy(pkt + 24, dst_ip, 4);
  *nbl_out = nbl;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioPhParseArpPacket(
  const UCHAR *pkt,
  ULONG pkt_len,
  PUSHORT opcode_out,
  UCHAR *src_mac_out,
  UCHAR *src_ip_out,
  UCHAR *dst_mac_out,
  UCHAR *dst_ip_out
)
{
  if (!pkt || pkt_len < 28) {
    return STATUS_INVALID_PARAMETER;
  }
  if (opcode_out) {
    *opcode_out = (USHORT)(((USHORT)pkt[6] << 8) | pkt[7]);
  }
  if (src_mac_out) {
    memcpy(src_mac_out, pkt + 8, 6);
  }
  if (src_ip_out) {
    memcpy(src_ip_out, pkt + 14, 4);
  }
  if (dst_mac_out) {
    memcpy(dst_mac_out, pkt + 18, 6);
  }
  if (dst_ip_out) {
    memcpy(dst_ip_out, pkt + 24, 4);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioPhCreateNaPacket(
  const UCHAR *src_ip6,
  const UCHAR *dst_ip6,
  const UCHAR *target_ip6,
  const UCHAR *target_mac,
  ULONG flags,
  PNETIO_NET_BUFFER_LIST *nbl_out
)
{
  if (!src_ip6 || !dst_ip6 || !target_ip6 || !nbl_out) {
    return STATUS_INVALID_PARAMETER;
  }
  ULONG icmp_len = target_mac ? 32 : 24;
  ULONG total = 40 + icmp_len;
  UCHAR *pkt = nullptr;
  PNETIO_NET_BUFFER_LIST nbl = NetioPhAllocatePacket(total, (PVOID *)&pkt);
  if (!nbl || !pkt) {
    if (nbl) {
      NetioCompleteCopyNetBufferListChain(nbl, FALSE);
    }
    return STATUS_INSUFFICIENT_RESOURCES;
  }
  pkt[0] = 0x60;
  pkt[4] = (UCHAR)(icmp_len >> 8);
  pkt[5] = (UCHAR)(icmp_len & 0xFFu);
  pkt[6] = 58;
  pkt[7] = 255;
  memcpy(pkt + 8, src_ip6, 16);
  memcpy(pkt + 24, dst_ip6, 16);
  UCHAR *na = pkt + 40;
  na[0] = 136;
  na[1] = 0;
  na[4] = (UCHAR)(flags >> 24);
  na[5] = (UCHAR)(flags >> 16);
  na[6] = (UCHAR)(flags >> 8);
  na[7] = (UCHAR)(flags & 0xFFu);
  memcpy(na + 8, target_ip6, 16);
  if (target_mac) {
    na[24] = 2;
    na[25] = 1;
    memcpy(na + 26, target_mac, 6);
  }
  USHORT psum = NetioPhComputePseudoHeaderChecksum(
    src_ip6, dst_ip6, 23, icmp_len, 58
  );
  ULONG sum = ph_sum_bytes(na, icmp_len, psum);
  USHORT ck = (USHORT)(~sum & 0xFFFFu);
  na[2] = (UCHAR)(ck >> 8);
  na[3] = (UCHAR)(ck & 0xFFu);
  *nbl_out = nbl;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioPhParseIpv6TlvNdOption(
  const UCHAR *opts,
  ULONG opts_len,
  UCHAR opt_type,
  const UCHAR **opt_data_out,
  PULONG opt_len_out
)
{
  if (!opts || !opts_len) {
    return STATUS_NOT_FOUND;
  }
  ULONG pos = 0;
  while (pos + 2 <= opts_len) {
    UCHAR type = opts[pos];
    ULONG len = (ULONG)opts[pos + 1] * 8u;
    if (!len || pos + len > opts_len) {
      return STATUS_INVALID_PARAMETER;
    }
    if (type == opt_type) {
      if (opt_data_out) {
        *opt_data_out = opts + pos + 2;
      }
      if (opt_len_out) {
        *opt_len_out = len - 2;
      }
      return STATUS_SUCCESS;
    }
    pos += len;
  }
  return STATUS_NOT_FOUND;
}

NTSTATUS NTAPI NetioPhGetNdLinkLayerOptionAddress(
  const UCHAR *opts,
  ULONG opts_len,
  UCHAR opt_type,
  UCHAR *addr_out,
  ULONG addr_len
)
{
  const UCHAR *data = nullptr;
  ULONG len = 0;
  NTSTATUS st = NetioPhParseIpv6TlvNdOption(
    opts, opts_len, opt_type, &data, &len
  );
  if (!NT_SUCCESS(st)) {
    return st;
  }
  if (!addr_out || len < addr_len) {
    return STATUS_BUFFER_TOO_SMALL;
  }
  memcpy(addr_out, data, addr_len);
  return STATUS_SUCCESS;
}

BOOLEAN NTAPI NetioPhIsIcmpErrorForIcmpMessage(
  USHORT family,
  UCHAR icmp_type
)
{
  if (family == 2) {
    return icmp_type == 3 || icmp_type == 4 || icmp_type == 5 ||
           icmp_type == 11 || icmp_type == 12;
  }
  if (family == 23) {
    return icmp_type < 128;
  }
  return FALSE;
}

NTSTATUS NTAPI NetioPhTranslateNblDirection(
  PNETIO_NET_BUFFER_LIST nbl,
  ULONG flags
)
{
  (void)flags;
  if (!nbl) {
    return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioParseIpFieldsFromNetBuffer(
  PNETIO_NET_BUFFER nb,
  PUSHORT family_out,
  PUCHAR protocol_out,
  PULONG header_len_out
)
{
  if (!nb || !nb->MdlChain || nb->DataLength < 20) {
    return STATUS_INVALID_PARAMETER;
  }
  UCHAR hdr[64];
  ULONG to_read = nb->DataLength < sizeof(hdr) ? nb->DataLength : sizeof(hdr);
  SIZE_T copied = 0;
  NTSTATUS st = RtlCopyMdlToBuffer(
    nb->MdlChain, nb->DataOffset, hdr, to_read, &copied
  );
  if (!NT_SUCCESS(st) || copied < 20) {
    return STATUS_INVALID_PARAMETER;
  }
  UCHAR ver = hdr[0] >> 4;
  if (ver == 4) {
    if (family_out) {
      *family_out = 2;
    }
    return NetioPhSkipToTransportHeader(
      hdr, (ULONG)copied, header_len_out, protocol_out
    );
  }
  if (ver == 6 && copied >= 40) {
    if (family_out) {
      *family_out = 23;
    }
    return NetioPhSkipToTransportHeader(
      hdr, (ULONG)copied, header_len_out, protocol_out
    );
  }
  return STATUS_INVALID_PARAMETER;
}

NTSTATUS NTAPI NetioOpenKey(
  PCWSTR key_path,
  ACCESS_MASK access,
  BOOLEAN create,
  PHANDLE key_out
)
{
  if (!key_path || !key_out) {
    return STATUS_INVALID_PARAMETER;
  }
  UNICODE_STRING name;
  RtlInitUnicodeString(&name, key_path);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(
    &oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr
  );
  if (create) {
    ULONG disp = 0;
    return ZwCreateKey(key_out, access, &oa, 0, nullptr, 0, &disp);
  }
  return ZwOpenKey(key_out, access, &oa);
}

void NTAPI NetioCloseKey(PHANDLE key_handle)
{
  if (key_handle && *key_handle) {
    ZwClose(*key_handle);
    *key_handle = nullptr;
  }
}

NTSTATUS NTAPI NetioDeleteKey(HANDLE key_handle)
{
  if (!key_handle) {
    return STATUS_INVALID_PARAMETER;
  }
  return ZwDeleteKey(key_handle);
}

NTSTATUS NTAPI NetioCreateKeyEx(
  PHANDLE key_out,
  ACCESS_MASK access,
  PCWSTR key_path,
  ULONG create_options
)
{
  if (!key_path || !key_out) {
    return STATUS_INVALID_PARAMETER;
  }
  UNICODE_STRING name;
  RtlInitUnicodeString(&name, key_path);
  OBJECT_ATTRIBUTES oa;
  InitializeObjectAttributes(
    &oa, &name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr
  );
  ULONG disp = 0;
  return ZwCreateKey(key_out, access, &oa, 0, nullptr, create_options, &disp);
}

NTSTATUS NTAPI NetioCreateKey(
  PHANDLE key_out,
  ACCESS_MASK access,
  PCWSTR key_path
)
{
  return NetioCreateKeyEx(key_out, access, key_path, 0);
}

NTSTATUS NTAPI NetioQueryValueKey(
  HANDLE key_handle,
  PCWSTR value_name,
  ULONG type,
  PVOID data_out,
  PULONG data_len_io
)
{
  if (!key_handle || !value_name || !data_len_io) {
    return STATUS_INVALID_PARAMETER;
  }
  UNICODE_STRING vname;
  RtlInitUnicodeString(&vname, value_name);
  ULONG buf_len = (ULONG)sizeof(KEY_VALUE_PARTIAL_INFORMATION) + *data_len_io;
  UCHAR stack_buf[256];
  PKEY_VALUE_PARTIAL_INFORMATION info = nullptr;
  BOOLEAN heap = FALSE;
  if (buf_len <= sizeof(stack_buf)) {
    memset(stack_buf, 0, buf_len);
    info = (PKEY_VALUE_PARTIAL_INFORMATION)stack_buf;
  }
  else {
    info = netio_alloc_zero(buf_len, NETIO_REG_TAG);
    if (!info) {
      return STATUS_INSUFFICIENT_RESOURCES;
    }
    heap = TRUE;
  }
  ULONG ret_len = 0;
  NTSTATUS st = ZwQueryValueKey(
    key_handle, &vname, KeyValuePartialInformation, info, buf_len, &ret_len
  );
  if (NT_SUCCESS(st)) {
    if (type && info->Type != type) {
      st = STATUS_OBJECT_TYPE_MISMATCH;
    }
    else if (data_out && *data_len_io >= info->DataLength) {
      memcpy(data_out, info->Data, info->DataLength);
      *data_len_io = info->DataLength;
    }
    else {
      *data_len_io = info->DataLength;
      st = STATUS_BUFFER_TOO_SMALL;
    }
  }
  if (heap) {
    ExFreePool(info);
  }
  return st;
}

NTSTATUS NTAPI NetioWriteKey(
  HANDLE key_handle,
  PCWSTR value_name,
  ULONG type,
  const void *data,
  ULONG data_len
)
{
  if (!key_handle || !value_name) {
    return STATUS_INVALID_PARAMETER;
  }
  UNICODE_STRING vname;
  RtlInitUnicodeString(&vname, value_name);
  return ZwSetValueKey(
    key_handle, &vname, 0, type, (PVOID)data, data_len
  );
}

typedef struct _NETIO_REGSYNC_DESC {
  ULONG Offset;
  ULONG Size;
} NETIO_REGSYNC_DESC;

NTSTATUS NTAPI NetioRegSyncDefaultChangeHandler(
  const NETIO_REGSYNC_DESC *desc,
  PVOID target_struct,
  const KEY_VALUE_PARTIAL_INFORMATION *kv_info
)
{
  if (!desc || !target_struct) {
    return STATUS_INVALID_PARAMETER;
  }
  UCHAR *dst = (UCHAR *)target_struct + desc->Offset;
  if (!kv_info) {
    memset(dst, 0xFF, desc->Size);
  }
  else {
    ULONG copy_len = desc->Size;
    if (kv_info->DataLength < copy_len) {
      copy_len = kv_info->DataLength;
    }
    memcpy(dst, kv_info->Data, copy_len);
  }
  return STATUS_SUCCESS;
}

typedef NTSTATUS(NTAPI *PFN_NETIO_REGSYNC_CB)(
  HANDLE key,
  PVOID context
);

NTSTATUS NTAPI NetioRegSyncInterface(
  PCWSTR reg_path,
  PVOID callback,
  PVOID context
)
{
  if (!reg_path) {
    return STATUS_INVALID_PARAMETER;
  }
  HANDLE key = nullptr;
  NTSTATUS st = NetioOpenKey(reg_path, 0x20019u, FALSE, &key);
  if (!NT_SUCCESS(st)) {
    return st;
  }
  if (callback) {
    PFN_NETIO_REGSYNC_CB fn = (PFN_NETIO_REGSYNC_CB)callback;
    st = fn(key, context);
  }
  NetioCloseKey(&key);
  return st;
}

typedef struct _NETIO_PER_PROC_CTX {
  ULONG Count;
  ULONG EntrySize;
  PVOID Slots[1];
} NETIO_PER_PROC_CTX;

PVOID NTAPI NetioAllocateOpaquePerProcessorContext(
  ULONG entry_size,
  ULONG tag
)
{
  ULONG n = KeQueryMaximumProcessorCountEx(0xFFFFu);
  if (!n) {
    n = 1;
  }
  SIZE_T sz = offsetof(NETIO_PER_PROC_CTX, Slots) + (SIZE_T)n * sizeof(PVOID);
  NETIO_PER_PROC_CTX *ctx = netio_alloc_zero(sz, tag ? tag : NETIO_SB_TAG);
  if (!ctx) {
    return nullptr;
  }
  ctx->Count = n;
  ctx->EntrySize = entry_size;
  for (ULONG i = 0; i < n; i++) {
    ctx->Slots[i] = netio_alloc_zero(
      entry_size ? entry_size : 64, tag ? tag : NETIO_SB_TAG
    );
    if (!ctx->Slots[i]) {
      for (ULONG j = 0; j < i; j++) {
        ExFreePool(ctx->Slots[j]);
      }
      ExFreePool(ctx);
      return nullptr;
    }
  }
  return ctx;
}

void NTAPI NetioFreeOpaquePerProcessorContext(PVOID opaque, PVOID reserved)
{
  (void)reserved;
  NETIO_PER_PROC_CTX *ctx = (NETIO_PER_PROC_CTX *)opaque;
  if (!ctx) {
    return;
  }
  for (ULONG i = 0; i < ctx->Count; i++) {
    if (ctx->Slots[i]) {
      ExFreePool(ctx->Slots[i]);
    }
  }
  ExFreePool(ctx);
}

NTSTATUS NTAPI NetioGetCompartmentNamespace(
  ULONG compartment_id,
  PULONG namespace_out
)
{
  (void)compartment_id;
  if (!namespace_out) {
    return STATUS_INVALID_PARAMETER;
  }
  *namespace_out = 0;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NetioGetThreadCompartmentInfo(
  PETHREAD thread,
  PULONG compartment_id_out,
  PULONG scope_out
)
{
  (void)thread;
  if (compartment_id_out) {
    *compartment_id_out = 1;
  }
  if (scope_out) {
    *scope_out = 0;
  }
  return STATUS_SUCCESS;
}

static volatile LONG g_pdc_active_refs = 0;
static volatile ULONG g_pdc_last_flags = 0;

NTSTATUS NTAPI NetioPdcActivateNetwork(ULONG flags, PVOID context)
{
  (void)context;
  __atomic_add_fetch(&g_pdc_active_refs, 1, __ATOMIC_ACQ_REL);
  __atomic_store_n(&g_pdc_last_flags, flags, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

void NTAPI NetioPdcDeactivateNetwork(PVOID context)
{
  (void)context;
  if (__atomic_load_n(&g_pdc_active_refs, __ATOMIC_ACQUIRE) > 0) {
    __atomic_sub_fetch(&g_pdc_active_refs, 1, __ATOMIC_ACQ_REL);
  }
}

BOOLEAN NTAPI NetioTimerWorkItemCancel(PNETIO_TIMER_WORK_ITEM item)
{
  if (!item) {
    return FALSE;
  }
  BOOLEAN cancelled = KeCancelTimer(&item->Timer);
  __atomic_store_n(&item->Active, 0, __ATOMIC_RELEASE);
  return cancelled;
}

void NTAPI NetioTimerWorkItemShutdown(PNETIO_TIMER_WORK_ITEM item)
{
  if (!item) {
    return;
  }
  KeCancelTimer(&item->Timer);
  __atomic_store_n(&item->Active, 0, __ATOMIC_RELEASE);
}

static PVOID g_agile_vpn_dispatch[2];
static PVOID g_ipsec_gw_dispatch[4];

void NTAPI AgileVPNDispatchTableInit(const PVOID *dispatch_table)
{
  if (!dispatch_table) {
    return;
  }
  g_agile_vpn_dispatch[0] = dispatch_table[0];
  g_agile_vpn_dispatch[1] = dispatch_table[1];
}

void NTAPI IPsecGwDispatchTableInit(const PVOID *dispatch_table)
{
  if (!dispatch_table) {
    return;
  }
  for (ULONG i = 0; i < 4; i++) {
    g_ipsec_gw_dispatch[i] = dispatch_table[i];
  }
}

NTSTATUS NTAPI TlDefaultRequestCancel(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI TlDefaultRequestConnect(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI TlDefaultRequestConnectAndSend(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI TlDefaultRequestEndpoint(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI TlDefaultRequestIoControl(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI TlDefaultRequestListen(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI TlDefaultRequestMessage(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI TlDefaultRequestQueryDispatch(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI TlDefaultRequestQueryDispatchEndpoint(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI TlDefaultRequestReleaseIndicationList(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI TlDefaultRequestResume(void)
{
  return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    KeInitializeSpinLock(&g_work_lock);
    InitializeListHead(&g_work_queue);
    KeInitializeSemaphore(&g_work_sem, 0, 0x7FFFFFFF);
    netio_ensure_init();
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
  NetioNcmCleanupState();
  NetioNrtStop();
  __atomic_store_n(&g_nbl_lib_refs, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&g_pdc_active_refs, 0, __ATOMIC_RELEASE);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    return DllInitialize(registry);
}
