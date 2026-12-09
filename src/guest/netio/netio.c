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

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    KeInitializeSpinLock(&g_work_lock);
    InitializeListHead(&g_work_queue);
    KeInitializeSemaphore(&g_work_sem, 0, 0x7FFFFFFF);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    return DllInitialize(registry);
}
