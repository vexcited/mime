/*
 * advanced local procedure calls, the transport of ncalrpc: connection ports with a name, the pair of communication
 * ports a connection makes, and the messages between them with their attributes.
 *
 * a client sends on its communication port, and the message lands in the queue of the connection port, where the
 * server receives every client's messages with the context it gave the connection. what the server sends on its
 * communication port lands in the queue of the client's port. a message that is not a datagram waits for its reply
 * in a table of messages by id: a synchronous sender sleeps on it, another gets the reply in its port's queue.
 *
 * csr's port is an alpc port the kernel answers itself, see csr.c.
 */
#include "../ntos.h"
#include "../se/se.h"

#define TAG_ALPC KI_TAG('A', 'l', 'p', 'c')
#define PORT_CONNECT 0x0001
#define PORT_ALL_ACCESS 0x1F0001

#define STATUS_PORT_CONNECTION_REFUSED ((NTSTATUS)0xC0000041L)
#define STATUS_INVALID_PORT_HANDLE ((NTSTATUS)0xC0000042L)
#define STATUS_PORT_MESSAGE_TOO_LONG ((NTSTATUS)0xC000002FL)
#define STATUS_SERVER_SID_MISMATCH ((NTSTATUS)0xC00002A0L)
#define STATUS_MESSAGE_NOT_FOUND ((NTSTATUS)0xC0000109L)
#define STATUS_REPLY_MESSAGE_MISMATCH ((NTSTATUS)0xC000021FL)
#define STATUS_MESSAGE_LOST ((NTSTATUS)0xC0000701L)
#define STATUS_ALPC_REPLY_MISMATCH ((NTSTATUS)0xC0000702L)
#define STATUS_REQUEST_CANCELED ((NTSTATUS)0xC0000703L)
#define STATUS_MESSAGE_RETRIEVED ((NTSTATUS)0x4000002EL)

#define LPC_REQUEST 1
#define LPC_REPLY 2
#define LPC_DATAGRAM 3
#define LPC_PORT_CLOSED 5
#define LPC_KERNELMODE_MESSAGE 0x8000
#define LPC_CONNECTION_REQUEST 10
#define LPC_CONNECTION_REPLY 11
#define LPC_CANCELED 12
#define LPC_NO_IMPERSONATE 0x4000
#define LPC_CONTINUATION_REQUIRED 0x2000

#define ALPC_MSGFLG_RELEASE_MESSAGE 0x10000
#define ALPC_MSGFLG_SYNC_REQUEST 0x20000
#define ALPC_MSGFLG_WAIT_ALERTABLE 0x200000
#define ALPC_CANCELFLG_WOW64_CALL 4

/* a connection port tells this flag of its own besides those it was made with. */
#define ALPC_PORFLG_CONNECTION 0x20000
#define ALPC_PORFLG_WAITABLE_PORT 0x40000u

#define LPC_MAX_MESSAGE_LENGTH 0x200u
#define LPC_MAX_CONNECTION_INFO_LENGTH 0x148u

#define ATTR_SECURITY 0x80000000u
#define ATTR_VIEW 0x40000000u
#define ATTR_CONTEXT 0x20000000u
#define ATTR_HANDLE 0x10000000u
#define ATTR_TOKEN 0x08000000u
#define ATTR_DIRECT 0x04000000u
#define ATTR_WORK_ON_BEHALF 0x02000000u

#define ALPC_VIEWFLG_UNMAP_EXISTING 0x10000

POBJECT_TYPE ExAlpcPortType;

typedef struct ALPC_PORT_HEADER {
    USHORT DataLength, TotalLength;
    USHORT Type, DataInfoOffset;
    ULONG64 Process, Thread;
    ULONG MessageId, Pad;
    ULONG64 CallbackId;
} ALPC_PORT_HEADER;
MIME_STATIC_ASSERT(sizeof(ALPC_PORT_HEADER) == 0x28, "PORT_MESSAGE");

typedef struct ALPC_QOS {
    ULONG Length;
    ULONG ImpersonationLevel;
    UCHAR ContextTrackingMode, EffectiveOnly;
    USHORT Pad;
} ALPC_QOS;

typedef struct ALPC_PORT_ATTRIBUTES {
    ULONG Flags;
    ALPC_QOS SecurityQos;
    SIZE_T MaxMessageLength, MemoryBandwidth, MaxPoolUsage, MaxSectionSize, MaxViewSize, MaxTotalSectionSize;
    ULONG DupObjectTypes, Reserved;
} ALPC_PORT_ATTRIBUTES;
MIME_STATIC_ASSERT(sizeof(ALPC_PORT_ATTRIBUTES) == 0x48, "ALPC_PORT_ATTRIBUTES");

typedef struct ALPC_SECTION {
    LIST_ENTRY Links; /* on the port that made it. */
    ULONG Id;
    PSECTION Section;
    SIZE_T Size;
} ALPC_SECTION;

/* a view of a port section in one process, made there or given to it with a message. */
typedef struct ALPC_VIEW {
    LIST_ENTRY Links;
    PEPROCESS Process;
    PSECTION Section;
    PVOID Base;
    SIZE_T Size;
} ALPC_VIEW;

typedef struct ALPC_CONTEXT {
    LIST_ENTRY Links;
    ULONG Id;
    PTOKEN Token;
    ULONG Level;
    BOOLEAN EffectiveOnly, Revoked;
} ALPC_CONTEXT;

typedef struct ALPC_PORT {
    ULONG Kind;
    ULONG State;
    ALPC_PORT_ATTRIBUTES Attributes;
    PEPROCESS Owner;
    struct ALPC_PORT *Connection; /* the connection port of a communication port, referenced. */
    struct ALPC_PORT *Peer;       /* the other end while connected, referenced. */
    PVOID Context;                /* what the receiver of the peer's messages is told: a client is told its handle. */
    ULONG Sequence;               /* the messages the peer delivered so far. */
    ULONG CloseCallbackId;        /* taken when the connection is asked for, for the notice of its end. */
    ULONG64 TokenIds[3];          /* those last told with a message of the peer, which are told again on a change. */
    LIST_ENTRY Queue;
    KEVENT Arrived;
    PVOID CompletionPort, CompletionKey;
    LIST_ENTRY Sections;
    LIST_ENTRY Contexts;
    LIST_ENTRY Handles; /* those of received messages that wait for NtAlpcQueryInformationMessage, ALPC_PENDING. */
    struct ALPC_MESSAGE *PendingConnect;
    PVOID CallbackObject;
    ULONG CompletionListConcurrency;
} ALPC_PORT;

/* a handle a message carried to a port that takes them indirectly, until the receiver asks for it. */
typedef struct ALPC_PENDING {
    LIST_ENTRY Links;
    ULONG MessageId;
    PVOID Object;
    ULONG ObjectType;
    ACCESS_MASK Access;
} ALPC_PENDING;

/* ALPC_PORFLG_... of rpcrt4's ports: the handles of a message are told by count and taken one by one. */
#define ALPC_PORFLG_INDIRECT_HANDLES 0x2000000u
#define ALPC_HANDLEFLG_INDIRECT 0x40000u

enum { ALPC_KIND_CSR = 1, ALPC_KIND_CONNECTION, ALPC_KIND_SERVER, ALPC_KIND_CLIENT };
enum { PORT_OPEN, PORT_CONNECTING, PORT_CONNECTED, PORT_DISCONNECTED };
enum { MSG_QUEUED, MSG_RECEIVED, MSG_DONE };

typedef struct ALPC_MESSAGE {
    LIST_ENTRY Links;
    ULONG Id;
    ULONG CallbackId;
    ULONG State;
    USHORT Type;
    ULONG DataLength;
    PUCHAR Data;
    ULONG64 Process, Thread; /* who sent it. */
    ALPC_PORT *Queue;        /* the queue it sits in or came from. */
    ALPC_PORT *From;         /* the port it was sent on, referenced. */
    ALPC_PORT *To;           /* the communication port of the receiving side, referenced. */
    PVOID PortContext, MessageContext;
    ULONG Sequence;
    PEPROCESS Receiver;      /* the process that received it, for its reply. */
    /* threads that use it across a yield, and whether it was freed then. */
    ULONG Holds;
    BOOLEAN Abandoned;
    /* a sender that sleeps for the reply, and one that gave up on it. */
    BOOLEAN Waiting, Left;
    KEVENT Done;
    NTSTATUS Status;
    struct ALPC_MESSAGE *Reply;
    PVOID SenderMessageContext;
    /* what was attached. */
    PTOKEN Token;
    ULONG Level;
    BOOLEAN EffectiveOnly, HasSecurity, TellToken;
    ULONG64 TokenIds[3];
    PSECTION View;
    SIZE_T ViewSize;
    PVOID ReceiverView; /* where the receiver had the view, for a reply that lets it go. */
    PVOID Object;       /* a handle's object. */
    ULONG ObjectType;
    ACCESS_MASK ObjectAccess;
    /* a connection request: the two ends of the connection to be. */
    ALPC_PORT *Client, *Server;
    BOOLEAN Accepting;
    USHORT DataInfoOffset;
    PSECTION ClientViewSection;
    ULONG64 ClientViewOffset;
    SIZE_T ClientViewSize;
    PVOID ClientViewRemoteBase;
    PVOID ServerViewClientBase;
    SIZE_T ServerViewSize;
} ALPC_MESSAGE;

static ALPC_MESSAGE **g_messages;
static ULONG g_message_capacity;
static ULONG g_callback_id = 0x10000;
static ULONG g_next_id = 1;

/* ------------------------------------------------------------------ the caller's memory */

static NTSTATUS read_caller(void *dst, const void *src, SIZE_T length)
{
    if (!length)
        return STATUS_SUCCESS;
    if (!src)
        return STATUS_ACCESS_VIOLATION;
    if (KeGetPreviousMode() == UserMode)
        return KiCopyFromUser(dst, src, length);
    memcpy(dst, src, length);
    return STATUS_SUCCESS;
}

static NTSTATUS write_caller(void *dst, const void *src, SIZE_T length)
{
    if (!length)
        return STATUS_SUCCESS;
    if (!dst)
        return STATUS_ACCESS_VIOLATION;
    if (KeGetPreviousMode() == UserMode)
        return KiCopyToUser(dst, src, length);
    memcpy(dst, src, length);
    return STATUS_SUCCESS;
}

/*
 * wow64 hands the attributes of a 32-bit caller over as they are and marks the call with this flag. they keep the
 * layout of the 32-bit ntdll, with pointers and handles in four bytes.
 */
#define ALPC_MSGFLG_WOW64_CALL 0x80000000u

/*
 * AlpcpProbeAndCaptureMessageHeader of ntoskrnl: a wow64 call without 0x40000000 carries the PORT_MESSAGE of a
 * 32-bit program, 0x18 bytes with the data after it, as the 32-bit ntdll sends windows error reporting its reports.
 * rpcrt4 of SysWOW64 sets the bit and sends the 64-bit header.
 */
#define SHORT_HEADER(flags) (((flags) & 0xC0000000u) == ALPC_MSGFLG_WOW64_CALL)
#define SHORT_HEADER_SIZE 0x18

typedef struct ALPC_PORT_HEADER32 {
    USHORT DataLength, TotalLength;
    USHORT Type, DataInfoOffset;
    ULONG Process, Thread;
    ULONG MessageId, CallbackId;
} ALPC_PORT_HEADER32;

/* the size ntdll's AlpcGetHeaderSize gives the attributes before an attribute, from the bits above it. */
static ULONG attributes_size(ULONG bits, BOOLEAN wow)
{
    ULONG n = 8;
    if (bits & ATTR_SECURITY)
        n += wow ? 12 : 0x18;
    if (bits & ATTR_VIEW)
        n += wow ? 16 : 0x20;
    if (bits & ATTR_CONTEXT)
        n += wow ? 20 : 0x20;
    if (bits & ATTR_HANDLE)
        n += wow ? 16 : 0x18;
    if (bits & ATTR_TOKEN)
        n += 0x18;
    if (bits & ATTR_DIRECT)
        n += wow ? 4 : 8;
    if (bits & ATTR_WORK_ON_BEHALF)
        n += 8;
    return n;
}

static ULONG attribute_offset(ULONG allocated, ULONG bit, BOOLEAN wow)
{
    return attributes_size(allocated & ~(bit | (bit - 1)), wow);
}

/* the fields of an attribute: their size in 64 and in 32 bits, 0 for padding, and whether they widen with their sign. */
typedef struct ATTR_FIELD {
    UCHAR Size64, Size32;
    BOOLEAN Signed;
} ATTR_FIELD;

static const ATTR_FIELD g_security_fields[] = {{4, 4}, {4, 0}, {8, 4}, {8, 4, TRUE}, {0}};
static const ATTR_FIELD g_view_fields[] = {{4, 4}, {4, 0}, {8, 4, TRUE}, {8, 4}, {8, 4}, {0}};
static const ATTR_FIELD g_context_fields[] = {{8, 4}, {8, 4}, {4, 4}, {4, 4}, {4, 4}, {4, 0}, {0}};
static const ATTR_FIELD g_handle_fields[] = {{4, 4}, {4, 0}, {8, 4, TRUE}, {4, 4}, {4, 4}, {0}};

static NTSTATUS read_fields(void *out, SIZE_T size, PUCHAR at, BOOLEAN wow,
                            const ATTR_FIELD *fields)
{
    if (!wow)
        return read_caller(out, at, size);
    UCHAR narrow[0x20];
    ULONG n = 0;
    for (const ATTR_FIELD *f = fields; f->Size64; f++)
        n += f->Size32;
    NTSTATUS status = read_caller(narrow, at, n);
    if (!NT_SUCCESS(status))
        return status;
    PUCHAR wide = out;
    memset(wide, 0, size);
    n = 0;
    for (const ATTR_FIELD *f = fields; f->Size64; wide += f->Size64, f++) {
        if (!f->Size32)
            continue;
        ULONG v;
        memcpy(&v, narrow + n, 4);
        n += 4;
        ULONG64 w = f->Signed ? (ULONG64)(LONG64)(LONG)v : v;
        memcpy(wide, &w, f->Size64);
    }
    return STATUS_SUCCESS;
}

static NTSTATUS read_attribute(void *out, SIZE_T size, PVOID attributes,
                               ULONG allocated, ULONG bit, BOOLEAN wow,
                               const ATTR_FIELD *fields)
{
  PUCHAR at = (PUCHAR)attributes + attribute_offset(allocated, bit, wow);
  return read_fields(out, size, at, wow, fields);
}

static NTSTATUS write_attribute(PVOID attributes, ULONG allocated, ULONG bit, BOOLEAN wow, const void *in, SIZE_T size,
                                const ATTR_FIELD *fields)
{
    PUCHAR at = (PUCHAR)attributes + attribute_offset(allocated, bit, wow);
    if (!wow)
        return write_caller(at, in, size);
    UCHAR narrow[0x20];
    ULONG n = 0;
    const UCHAR *wide = in;
    for (const ATTR_FIELD *f = fields; f->Size64; wide += f->Size64, f++) {
        if (f->Size32) {
            memcpy(narrow + n, wide, 4);
            n += 4;
        }
    }
    return write_caller(at, narrow, n);
}

/* ------------------------------------------------------------------ messages */

static ULONG g_message_used;

static ALPC_MESSAGE *message_new(void)
{
  ALPC_MESSAGE *m = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*m), TAG_ALPC);
  if (!m)
    return nullptr;
  memset(m, 0, sizeof(*m));
  KeInitializeEvent(&m->Done, NotificationEvent, FALSE);
  m->CallbackId = g_callback_id++;

  if (g_message_capacity && g_message_used + 1 < g_message_capacity) {
    ULONG cap = g_message_capacity;
    ULONG slot = g_next_id % cap;
    for (ULONG i = 0; i < cap; i++) {
      if (slot && !g_messages[slot]) {
        g_messages[slot] = m;
        m->Id = slot * 4;
        g_next_id = slot + 1;
        g_message_used++;
        return m;
      }
      slot = (slot + 1u) % cap;
    }
  }

  ULONG capacity = g_message_capacity ? g_message_capacity * 2 : 256;
  ALPC_MESSAGE **table = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                         capacity * sizeof(*table), TAG_ALPC);
  if (!table) {
    ExFreePool(m);
    return nullptr;
  }
  memset(table, 0, capacity * sizeof(*table));
  if (g_messages) {
    memcpy(table, g_messages, g_message_capacity * sizeof(*table));
    ExFreePool(g_messages);
  }
  ULONG slot = g_message_capacity ? g_message_capacity : 1;
  g_messages = table;
  g_message_capacity = capacity;
  g_messages[slot] = m;
  m->Id = slot * 4;
  g_next_id = slot + 1;
  g_message_used++;
  return m;
}

static ALPC_MESSAGE *message_find(ULONG id)
{
    ULONG slot = id / 4;
    if ((id & 3) || !slot || slot >= g_message_capacity)
        return nullptr;
    return g_messages[slot];
}

static void message_free(ALPC_MESSAGE *m)
{
    if (!m)
        return;
    if (message_find(m->Id) == m) {
        ULONG slot = m->Id / 4;
        g_messages[slot] = nullptr;
        if (g_message_used)
            g_message_used--;
        if (slot < g_next_id)
            g_next_id = slot;
    }
    if (m->Holds) {
        m->Abandoned = TRUE;
        return;
    }
    if (m->Data)
        ExFreePool(m->Data);
    if (m->From)
        ObDereferenceObject(m->From);
    if (m->To)
        ObDereferenceObject(m->To);
    if (m->Token)
        ObDereferenceObject(m->Token);
    if (m->View)
        ObDereferenceObject(m->View);
    if (m->Object)
        ObDereferenceObject(m->Object);
    if (m->Client)
        ObDereferenceObject(m->Client);
    if (m->Server)
        ObDereferenceObject(m->Server);
    if (m->ClientViewSection)
        ObDereferenceObject(m->ClientViewSection);
    message_free(m->Reply);
    ExFreePool(m);
}

/* Drops a hold, and says whether the message is still there. */
static BOOLEAN message_release(ALPC_MESSAGE *m)
{
  BOOLEAN alive = !m->Abandoned;

  if (!--m->Holds && !alive)
    message_free(m);
  return alive;
}

/* An asynchronous reply inherits the request's slot when queued. */
static ALPC_MESSAGE *notice_new(USHORT type, ULONG data_length)
{
    ALPC_MESSAGE *m = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*m), TAG_ALPC);
    if (!m)
        return nullptr;
    memset(m, 0, sizeof(*m));
    KeInitializeEvent(&m->Done, NotificationEvent, FALSE);
    m->Type = type;
    m->DataLength = data_length;
    if (data_length) {
        m->Data = ExAllocatePool2(POOL_FLAG_NON_PAGED, data_length, TAG_ALPC);
        if (!m->Data) {
            ExFreePool(m);
            return nullptr;
        }
        memset(m->Data, 0, data_length);
    }
    return m;
}

static void enqueue(ALPC_PORT *queue, ALPC_MESSAGE *m)
{
    m->Queue = queue;
    m->State = MSG_QUEUED;
    InsertTailList(&queue->Queue, &m->Links);
    KeSetEvent(&queue->Arrived, IO_NO_INCREMENT, FALSE);
    if (queue->CompletionPort)
        IopQueueCompletion(queue->CompletionPort, queue->CompletionKey, nullptr, STATUS_SUCCESS, 0);
}

/* wakes a sender sleeping on its message, or hands the reply to its port. */
static void complete(ALPC_MESSAGE *m, NTSTATUS status)
{
    m->Status = status;
    m->State = MSG_DONE;
    if (m->Waiting) {
        KeSetEvent(&m->Done, IO_NO_INCREMENT, FALSE);
        return;
    }
    ALPC_PORT *from = m->From;
    if (m->Reply && from && !m->Left && from->State == PORT_CONNECTED) {
        ALPC_MESSAGE *reply = m->Reply;
        m->Reply = nullptr;
        reply->Sequence = ++from->Sequence;
        reply->PortContext = from->Context;
        /* Cancellation can find the reply until its recipient takes it. */
        if ((reply->Type & 0xFF) == LPC_REPLY)
          g_messages[m->Id / 4] = reply;
        enqueue(from->Kind == ALPC_KIND_SERVER ? from->Connection : from, reply);
    }
    message_free(m);
}

/* A sender stops waiting, and takes back what was not received yet. */
static void leave(ALPC_MESSAGE *m)
{
  m->Waiting = FALSE;
  m->Left = TRUE;
  if (m->State == MSG_QUEUED) {
    RemoveEntryList(&m->Links);
    message_free(m);
  }
}

/*
 * AlpcpReceiveMessage cancels a message its receiver could not take. A
 * sleeping sender wakes, another is told in its queue.
 */
static void lose(ALPC_MESSAGE *m)
{
  if (!m->Waiting && !m->Left && m->From &&
      (m->Type & LPC_CONTINUATION_REQUIRED)) {
    ALPC_MESSAGE *notice = notice_new(LPC_CANCELED, 0);
    if (notice) {
      notice->Id = m->Id;
      notice->CallbackId = m->CallbackId;
      notice->MessageContext = m->SenderMessageContext;
      m->Reply = notice;
    }
  }
  complete(m, STATUS_MESSAGE_LOST);
}

/* ------------------------------------------------------------------ ports */

static void port_delete(PVOID object)
{
    ALPC_PORT *port = object;
    if (port->Kind == ALPC_KIND_CSR)
        return;
    while (!IsListEmpty(&port->Queue)) {
        ALPC_MESSAGE *m = CONTAINING_RECORD(RemoveHeadList(&port->Queue), ALPC_MESSAGE, Links);
        message_free(m);
    }
    while (!IsListEmpty(&port->Sections)) {
        ALPC_SECTION *s = CONTAINING_RECORD(RemoveHeadList(&port->Sections), ALPC_SECTION, Links);
        ObDereferenceObject(s->Section);
        ExFreePool(s);
    }
    while (!IsListEmpty(&port->Contexts)) {
        ALPC_CONTEXT *c = CONTAINING_RECORD(RemoveHeadList(&port->Contexts), ALPC_CONTEXT, Links);
        if (c->Token)
            ObDereferenceObject(c->Token);
        ExFreePool(c);
    }
    while (port->Handles.Flink && !IsListEmpty(&port->Handles)) {
        ALPC_PENDING *h = CONTAINING_RECORD(RemoveHeadList(&port->Handles), ALPC_PENDING, Links);
        ObDereferenceObject(h->Object);
        ExFreePool(h);
    }
    if (port->CompletionPort)
        ObDereferenceObject(port->CompletionPort);
    if (port->Connection)
        ObDereferenceObject(port->Connection);
    if (port->Owner)
        ObDereferenceObject(port->Owner);
}

static void refuse_connections(ALPC_PORT *port)
{
  for (ULONG i = 1; i < g_message_capacity; i++) {
    ALPC_MESSAGE *m = g_messages[i];
    if (!m || m->Queue != port || m->Accepting || m->State == MSG_DONE ||
        (m->Type & 0xFF) != LPC_CONNECTION_REQUEST)
      continue;

    if (m->State == MSG_QUEUED)
      RemoveEntryList(&m->Links);
    complete(m, STATUS_PORT_CONNECTION_REFUSED);
  }
}

/* Fails what was sent on either port and has no answer yet. */
static void fail_messages(ALPC_PORT *a, ALPC_PORT *b)
{
  for (ULONG i = 1; i < g_message_capacity; i++) {
    ALPC_MESSAGE *m = g_messages[i];
    if (!m || !m->From || (m->From != a && m->From != b) ||
        m->State == MSG_DONE)
      continue;

    if (m->State == MSG_QUEUED)
      RemoveEntryList(&m->Links);
    complete(m, STATUS_PORT_DISCONNECTED);
  }
}

/* The end that stays is told with the time the other one went. */
static void tell_closed(ALPC_PORT *port)
{
  ALPC_PORT *queue = port->Kind == ALPC_KIND_SERVER ? port->Connection : port;
  LARGE_INTEGER now;
  ALPC_MESSAGE *closed = queue ? message_new() : nullptr;
  if (!closed)
    return;

  closed->Data = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(now), TAG_ALPC);
  if (!closed->Data) {
    message_free(closed);
    return;
  }
  KeQuerySystemTime(&now);
  memcpy(closed->Data, &now, sizeof(now));
  closed->DataLength = sizeof(now);
  closed->Type = LPC_PORT_CLOSED;
  closed->CallbackId = port->CloseCallbackId;
  closed->PortContext = port->Context;
  closed->Sequence = ++port->Sequence;
  enqueue(queue, closed);
}

static void join_ports(ALPC_PORT *client, ALPC_PORT *server)
{
  client->Peer = server;
  ObReferenceObject(server);
  server->Peer = client;
  ObReferenceObject(client);
}

/* Takes both ends apart. The caller holds a reference of its own to port. */
static void disconnect(ALPC_PORT *port)
{
  ALPC_PORT *peer = port->Peer;
  if (!peer)
    return;

  BOOLEAN connected = peer->State == PORT_CONNECTED;
  port->State = peer->State = PORT_DISCONNECTED;
  port->Peer = peer->Peer = nullptr;

  fail_messages(port, peer);
  if (connected)
    tell_closed(peer);

  ObDereferenceObject(peer);
  ObDereferenceObject(port);
}

static void drop_server_view(ALPC_MESSAGE *request)
{
  PVOID base = request->ServerViewClientBase;

  request->ServerViewClientBase = nullptr;
  if (base)
    MiUnmapViewOfSection(request->Client->Owner, base);
}

static void refuse(ALPC_MESSAGE *request)
{
  drop_server_view(request);
  complete(request, STATUS_PORT_CONNECTION_REFUSED);
}

static void shut_down(ALPC_PORT *port)
{
  ALPC_MESSAGE *pending = port->PendingConnect;

  port->PendingConnect = nullptr;
  if (pending)
    refuse(pending);

  if (port->Kind == ALPC_KIND_CONNECTION) {
    port->State = PORT_DISCONNECTED;
    refuse_connections(port);
  }
  else {
    disconnect(port);
  }
}

static void port_close(PEPROCESS process, PVOID object, ULONG handle_count);
static void lpc_cleanup_terminate_ports(ALPC_PORT *port);

static PVOID port_wait_object(PVOID object)
{
  ALPC_PORT *port = object;
  if (port->Kind == ALPC_KIND_CSR)
    return nullptr;

  ALPC_PORT *queue = port->Kind == ALPC_KIND_SERVER ? port->Connection : port;
  if (!queue)
    return nullptr;

  if (!(port->Attributes.Flags & ALPC_PORFLG_WAITABLE_PORT) &&
      !(queue->Attributes.Flags & ALPC_PORFLG_WAITABLE_PORT))
    return nullptr;

  return &queue->Arrived.Header;
}

static void port_close(PEPROCESS process, PVOID object, ULONG handle_count)
{
  ALPC_PORT *port = object;
  if (port->Kind == ALPC_KIND_CSR || handle_count != 1)
    return;

  lpc_cleanup_terminate_ports(port);
  shut_down(port);

  /* What a connection port sent itself holds it. */
  if (port->Kind == ALPC_KIND_CONNECTION)
    fail_messages(port, port);
}

void ExInitializeAlpc(void)
{
    OBJECT_TYPE_INITIALIZER init = {};
    init.ValidAccessMask = PORT_ALL_ACCESS;
    init.CloseProcedure = port_close;
    init.DeleteProcedure = port_delete;
    init.WaitObject = port_wait_object;
    ObSetGenericMapping(&init, 0x20001, 0x10001, 0, PORT_ALL_ACCESS);
    ExAlpcPortType = ObCreateObjectType(L"ALPC Port", &init);
}

static NTSTATUS port_new(ULONG kind, const ALPC_PORT_ATTRIBUTES *attributes, POBJECT_ATTRIBUTES oa, ALPC_PORT **out)
{
    ALPC_PORT *port;
    NTSTATUS status = ObCreateObject(ExAlpcPortType, oa, KeGetPreviousMode(), sizeof(*port), (PVOID *)&port);
    if (!NT_SUCCESS(status))
        return status;
    memset(port, 0, sizeof(*port));
    port->Kind = kind;
    if (attributes)
        port->Attributes = *attributes;
    if (!port->Attributes.MaxMessageLength)
        port->Attributes.MaxMessageLength = 0x1000;
    port->Owner = PsCurrentProcess();
    ObReferenceObject(port->Owner);
    InitializeListHead(&port->Queue);
    InitializeListHead(&port->Sections);
    InitializeListHead(&port->Contexts);
    InitializeListHead(&port->Handles);
    KeInitializeEvent(&port->Arrived, NotificationEvent, FALSE);
    *out = port;
    return STATUS_SUCCESS;
}

static NTSTATUS reference_port(HANDLE handle, ALPC_PORT **out)
{
    NTSTATUS status = ObReferenceHandle(handle, ExAlpcPortType, KeGetPreviousMode(), (PVOID *)out, nullptr);
    if (NT_SUCCESS(status) && (*out)->Kind == ALPC_KIND_CSR) {
        ObDereferenceObject(*out);
        return STATUS_NOT_SUPPORTED;
    }
    return status;
}

static NTSTATUS capture_port_attributes(PVOID user, ALPC_PORT_ATTRIBUTES *attributes)
{
    memset(attributes, 0, sizeof(*attributes));
    return user ? read_caller(attributes, user, sizeof(*attributes)) : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtAlpcCreatePort(PHANDLE handle, POBJECT_ATTRIBUTES attributes, PVOID port_attributes)
{
    ALPC_PORT_ATTRIBUTES pa;
    NTSTATUS status = capture_port_attributes(port_attributes, &pa);
    if (!NT_SUCCESS(status))
        return status;
    OBJECT_ATTRIBUTES oa = {};
    UNICODE_STRING name = {};
    if (attributes) {
        status = ObCaptureObjectAttributes(attributes, &oa, &name);
        if (!NT_SUCCESS(status))
            return status;
    }
    ALPC_PORT *port;
    status = port_new(ALPC_KIND_CONNECTION, port_attributes ? &pa : nullptr, attributes ? &oa : nullptr, &port);
    if (NT_SUCCESS(status)) {
        port->State = PORT_OPEN;
        HANDLE h;
        status = attributes ? ObInsertObjectNamed(port, &oa, PORT_ALL_ACCESS, KeGetPreviousMode(), &h)
                            : ObInsertObject(port, PORT_ALL_ACCESS, 0, &h);
        if (NT_SUCCESS(status))
            status = ObStoreHandle(handle, h);
    }
    if (attributes)
        KiFreeCapturedString(&name);
    return status;
}

/* ------------------------------------------------------------------ tokens */

static PTOKEN sender_token(void)
{
    return SepReferenceEffectiveToken(PsCurrentThread());
}

static void token_ids(PTOKEN token, ULONG64 ids[3])
{
    ids[0] = token ? token->TokenId : 0;
    ids[1] = token ? token->AuthenticationId : 0;
    ids[2] = token ? token->ModifiedId : 0;
}

/* the sid of the user a process runs as. */
static ULONG process_sid(PEPROCESS process, UCHAR sid[SEP_SID_MAX])
{
    PTOKEN token = SepReferencePrimaryToken(process);
    if (!token)
        return 0;
    ULONG length = SepSidLength(token->Groups[0].Sid);
    memcpy(sid, token->Groups[0].Sid, length);
    ObDereferenceObject(token);
    return length;
}

static BOOLEAN is_service_account_sid(const UCHAR *sid)
{
  static const UCHAR local_service[12] = {
    1, 1, 0, 0, 0, 0, 0, 5, 19, 0, 0, 0,
  };
  static const UCHAR network_service[12] = {
    1, 1, 0, 0, 0, 0, 0, 5, 20, 0, 0, 0,
  };
  if (SepSidEqual(sid, local_service) || SepSidEqual(sid, network_service))
    return TRUE;
  if (sid[0] == 1 && sid[1] == 6 && sid[2] == 0 && sid[3] == 0 &&
      sid[4] == 0 && sid[5] == 0 && sid[6] == 0 && sid[7] == 5) {
    ULONG sub0 = 0;
    memcpy(&sub0, sid + 8, sizeof(sub0));
    if (sub0 == 80u)
      return TRUE;
  }
  return FALSE;
}

static BOOLEAN server_sid_matches(PEPROCESS process, const UCHAR *wanted_sid)
{
  PTOKEN token = SepReferencePrimaryToken(process);
  if (!token)
    return FALSE;
  BOOLEAN matched = FALSE;
  ExAcquireFastMutex(&SeLock);
  for (ULONG i = 0; i < token->GroupCount && !matched; i++) {
    const SEP_GROUP *g = &token->Groups[i];
    if (i && (!(g->Attributes & SE_GROUP_ENABLED) ||
              (g->Attributes & SE_GROUP_USE_FOR_DENY_ONLY))) {
      continue;
    }
    if (SepSidEqual(g->Sid, wanted_sid))
      matched = TRUE;
  }
  if (!matched && token->GroupCount &&
      SepSidEqual(token->Groups[0].Sid, SeSidSystem) &&
      is_service_account_sid(wanted_sid)) {
    matched = TRUE;
  }
  ExReleaseFastMutex(&SeLock);
  ObDereferenceObject(token);
  return matched;
}

/* ------------------------------------------------------------------ connecting */

/* The server's reply in the buffer of a synchronous request. */
static NTSTATUS answer_connect(const ALPC_MESSAGE *request, PVOID message,
                               PSIZE_T length, SIZE_T room)
{
  const ALPC_MESSAGE *reply = request->Reply;
  SIZE_T total = sizeof(ALPC_PORT_HEADER) + reply->DataLength;
  NTSTATUS status = length
    ? write_caller(length, &total, sizeof(total)) : STATUS_SUCCESS;
  if (!NT_SUCCESS(status))
    return status;
  if (room < total)
    return STATUS_BUFFER_TOO_SMALL;

  ALPC_PORT_HEADER out = {};
  out.DataLength = (USHORT)reply->DataLength;
  out.TotalLength = (USHORT)total;
  out.Type = LPC_CONNECTION_REPLY;
  out.Process = reply->Process;
  out.Thread = reply->Thread;
  out.MessageId = request->Id;
  out.CallbackId = request->CallbackId;
  status = write_caller(message, &out, sizeof(out));
  if (NT_SUCCESS(status))
    status = write_caller((PUCHAR)message + sizeof(out), reply->Data,
                          reply->DataLength);
  return status;
}

/*
 * Without ALPC_MSGFLG_SYNC_REQUEST the reply comes as a message on the port,
 * which rpcrt4 waits for with its completion port before an asynchronous call.
 */
static NTSTATUS post_connect_reply(ALPC_PORT *client,
                                   const ALPC_MESSAGE *request)
{
  const ALPC_MESSAGE *reply = request->Reply;
  ALPC_MESSAGE *note = notice_new(LPC_CONNECTION_REPLY, reply->DataLength);
  if (!note)
    return STATUS_INSUFFICIENT_RESOURCES;

  if (reply->DataLength)
    memcpy(note->Data, reply->Data, reply->DataLength);
  note->Id = request->Id;
  note->CallbackId = request->CallbackId;
  note->Process = reply->Process;
  note->Thread = reply->Thread;
  note->Sequence = ++client->Sequence;
  enqueue(client, note);
  return STATUS_SUCCESS;
}

/* Hands the client its end last, so that a failure closes the connection. */
static NTSTATUS open_client(PHANDLE handle, POBJECT_ATTRIBUTES attributes,
                            ALPC_MESSAGE *request, BOOLEAN sync,
                            PVOID message, PSIZE_T length, SIZE_T room)
{
  ALPC_PORT *client = request->Client;
  ULONG kernel = attributes && KeGetPreviousMode() == KernelMode
    ? attributes->Attributes & OBJ_KERNEL_HANDLE : 0;
  HANDLE h;
  ObReferenceObject(client);
  NTSTATUS status = attributes && attributes->ObjectName
    ? ObInsertObjectNamed(client, attributes, PORT_ALL_ACCESS, KernelMode, &h)
    : ObInsertObject(client, PORT_ALL_ACCESS, kernel, &h);
  if (!NT_SUCCESS(status)) {
    disconnect(client);
    return status;
  }

  client->Context = h;
  if (!sync)
    status = post_connect_reply(client, request);
  else if (message)
    status = answer_connect(request, message, length, room);
  if (!NT_SUCCESS(status)) {
    NtClose(h);
    return status;
  }
  return ObStoreHandle(handle, h);
}

static NTSTATUS connect(PHANDLE handle, PUNICODE_STRING name, POBJECT_ATTRIBUTES client_attributes, PVOID port_attributes,
                        ULONG flags, PVOID required_sid, PVOID message, PSIZE_T length, PLARGE_INTEGER timeout)
{
    ALPC_PORT_ATTRIBUTES pa;
    NTSTATUS status = capture_port_attributes(port_attributes, &pa);
    if (!NT_SUCCESS(status))
        return status;
    LARGE_INTEGER wait = {};
    if (timeout && !NT_SUCCESS(read_caller(&wait, timeout, sizeof(wait))))
        return STATUS_ACCESS_VIOLATION;
    BOOLEAN sync = (flags & ALPC_MSGFLG_SYNC_REQUEST) != 0;
    SIZE_T room = (SIZE_T)-1;
    if (sync && message && length &&
        !NT_SUCCESS(read_caller(&room, length, sizeof(room))))
        return STATUS_ACCESS_VIOLATION;
    ALPC_PORT_HEADER header = {};
    PUCHAR data = nullptr;
    if (message) {
        status = read_caller(&header, message, sizeof(header));
        if (!NT_SUCCESS(status))
            return status;
        if (header.TotalLength < sizeof(header) + header.DataLength || header.DataLength > 0x1000)
            return STATUS_INVALID_PARAMETER;
        if (header.DataLength) {
            data = ExAllocatePool2(POOL_FLAG_NON_PAGED, header.DataLength, TAG_ALPC);
            if (!data)
                return STATUS_INSUFFICIENT_RESOURCES;
            status = read_caller(data, (PUCHAR)message + sizeof(header), header.DataLength);
            if (!NT_SUCCESS(status)) {
                ExFreePool(data);
                return status;
            }
        }
    }
    UCHAR wanted_sid[SEP_SID_MAX];
    if (required_sid) {
        UCHAR head[2];
        status = read_caller(head, required_sid, 2);
        if (NT_SUCCESS(status) && head[1] > 15)
            status = STATUS_INVALID_SID;
        if (NT_SUCCESS(status))
            status = read_caller(wanted_sid, required_sid, 8 + 4 * (SIZE_T)head[1]);
        if (!NT_SUCCESS(status)) {
            if (data)
                ExFreePool(data);
            return status;
        }
    }
    ALPC_PORT *server_port;
    status = ObReferenceObjectByName(name, OBJ_CASE_INSENSITIVE, nullptr, 0, ExAlpcPortType, KernelMode, nullptr,
                                     (PVOID *)&server_port);
    if (NT_SUCCESS(status) && (server_port->Kind != ALPC_KIND_CONNECTION || server_port->State != PORT_OPEN)) {
        ObDereferenceObject(server_port);
        status = STATUS_OBJECT_NAME_NOT_FOUND;
    }
    if (!NT_SUCCESS(status)) {
        if (data)
            ExFreePool(data);
        return status;
    }
    ACCESS_MASK granted;
    status = ObCheckOpenAccess(server_port, PORT_CONNECT, KeGetPreviousMode(), &granted);
    if (NT_SUCCESS(status) && required_sid) {
      if (!server_sid_matches(server_port->Owner, wanted_sid))
        status = STATUS_SERVER_SID_MISMATCH;
    }
    ALPC_PORT *client = nullptr, *server = nullptr;
    if (NT_SUCCESS(status))
        status = port_new(ALPC_KIND_CLIENT, port_attributes ? &pa : nullptr, client_attributes, &client);
    if (NT_SUCCESS(status)) {
        status = port_new(ALPC_KIND_SERVER, nullptr, nullptr, &server);
        if (!NT_SUCCESS(status))
            ObDereferenceObject(client);
    }
    if (NT_SUCCESS(status))
        client->CloseCallbackId = server->CloseCallbackId = g_callback_id++;
    ALPC_MESSAGE *request = NT_SUCCESS(status) ? message_new() : nullptr;
    if (NT_SUCCESS(status) && !request) {
        ObDereferenceObject(client);
        ObDereferenceObject(server);
        status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!NT_SUCCESS(status)) {
        if (data)
            ExFreePool(data);
        ObDereferenceObject(server_port);
        return status;
    }
    client->State = server->State = PORT_CONNECTING;
    client->Connection = server_port;
    ObReferenceObject(server_port);
    server->Connection = server_port;
    ObReferenceObject(server_port);
    request->Type = LPC_CONNECTION_REQUEST | LPC_CONTINUATION_REQUIRED;
    request->DataLength = header.DataLength;
    request->Data = data;
    request->Process = (ULONG64)PsCurrentProcess()->UniqueProcessId;
    request->Thread = (ULONG64)PsCurrentThread()->Cid.UniqueThread;
    request->Client = client;
    request->Server = server;
    request->Waiting = TRUE;
    PTOKEN token = sender_token();
    token_ids(token, request->TokenIds);
    request->Token = token;
    request->Level = pa.SecurityQos.ImpersonationLevel;
    request->TellToken = TRUE;
    /* the listener may have closed while the request was made. */
    if (server_port->State != PORT_OPEN) {
        message_free(request);
        ObDereferenceObject(server_port);
        return STATUS_PORT_CONNECTION_REFUSED;
    }
    enqueue(server_port, request);
    ObDereferenceObject(server_port);

    status = KeWaitForSingleObject(&request->Done, UserRequest, UserMode, FALSE, timeout ? &wait : nullptr);
    if (status != STATUS_WAIT_0 && request->State != MSG_DONE) {
        /* a request the server has not seen goes, one it holds is refused when it answers. */
        leave(request);
        return status;
    }
    status = request->Status;
    if (NT_SUCCESS(status))
        status = open_client(handle, client_attributes, request, sync,
                             message, length, room);
    message_free(request);
    return status;
}

NTSTATUS NTAPI NtAlpcConnectPort(PHANDLE handle, PUNICODE_STRING port_name, POBJECT_ATTRIBUTES attributes,
                                 PVOID port_attributes, ULONG flags, PVOID required_sid, PVOID message,
                                 PSIZE_T length, PVOID out_attributes, PVOID in_attributes, PLARGE_INTEGER timeout)
{
    UNICODE_STRING name;
    NTSTATUS status = KiCaptureUnicodeString(&name, port_name);
    if (!NT_SUCCESS(status))
        return status;
    OBJECT_ATTRIBUTES oa = {};
    UNICODE_STRING client_name = {};
    if (attributes) {
        status = ObCaptureObjectAttributes(attributes, &oa, &client_name);
        if (!NT_SUCCESS(status)) {
            KiFreeCapturedString(&name);
            return status;
        }
    }
    status = connect(handle, &name, attributes ? &oa : nullptr, port_attributes, flags, required_sid, message, length,
                     timeout);
    if (attributes)
        KiFreeCapturedString(&client_name);
    KiFreeCapturedString(&name);
    return status;
}

/*
 * the server's security requirements are a descriptor the server process must pass. rpcrt4 gives one that lets every
 * server through, and mime keeps no other: the descriptor is read but not checked against the server.
 */
NTSTATUS NTAPI NtAlpcConnectPortEx(PHANDLE handle, POBJECT_ATTRIBUTES connection_attributes,
                                   POBJECT_ATTRIBUTES client_attributes, PVOID port_attributes, ULONG flags,
                                   PVOID server_requirements, PVOID message, PSIZE_T length, PVOID out_attributes,
                                   PVOID in_attributes, PLARGE_INTEGER timeout)
{
    OBJECT_ATTRIBUTES coa;
    UNICODE_STRING name;
    NTSTATUS status = ObCaptureObjectAttributes(connection_attributes, &coa, &name);
    if (!NT_SUCCESS(status))
        return status;
    if (!coa.ObjectName) {
        KiFreeCapturedString(&name);
        return STATUS_INVALID_PARAMETER;
    }
    OBJECT_ATTRIBUTES oa = {};
    UNICODE_STRING client_name = {};
    if (client_attributes) {
        status = ObCaptureObjectAttributes(client_attributes, &oa, &client_name);
        if (!NT_SUCCESS(status)) {
            KiFreeCapturedString(&name);
            return status;
        }
    }
    status = connect(handle, &name, client_attributes ? &oa : nullptr, port_attributes, flags, nullptr, message, length,
                     timeout);
    if (client_attributes)
        KiFreeCapturedString(&client_name);
    KiFreeCapturedString(&name);
    return status;
}

static BOOLEAN can_accept(const ALPC_MESSAGE *request)
{
  return request && !request->Accepting && request->State == MSG_RECEIVED &&
    (request->Type & 0xFF) == LPC_CONNECTION_REQUEST;
}

/* Hands the server its joined end. A failure takes the ports apart again. */
static NTSTATUS open_server(PHANDLE handle, ALPC_PORT *server, BOOLEAN wow)
{
  HANDLE h;
  ObReferenceObject(server);
  NTSTATUS status = ObInsertObject(server, PORT_ALL_ACCESS, 0, &h);
  if (!NT_SUCCESS(status)) {
    disconnect(server);
    return status;
  }
  if (!wow)
    return ObStoreHandle(handle, h);

  /* A 32-bit program keeps the handle in four bytes. */
  ULONG narrow = (ULONG)(ULONG_PTR)h;
  status = write_caller(handle, &narrow, sizeof(narrow));
  if (!NT_SUCCESS(status))
    NtClose(h);
  return status;
}

NTSTATUS NTAPI NtAlpcAcceptConnectPort(PHANDLE handle,
                                       HANDLE connection_handle, ULONG flags,
                                       POBJECT_ATTRIBUTES attributes,
                                       PVOID port_attributes, PVOID context,
                                       PVOID request_message,
                                       PVOID message_attributes,
                                       BOOLEAN accept)
{
  ALPC_PORT_ATTRIBUTES pa;
  NTSTATUS status = capture_port_attributes(port_attributes, &pa);
  if (!NT_SUCCESS(status))
    return status;

  ALPC_PORT_HEADER header;
  status = read_caller(&header, request_message, sizeof(header));
  if (!NT_SUCCESS(status))
    return status;
  if (header.TotalLength < sizeof(header) + header.DataLength)
    return STATUS_INVALID_PARAMETER;

  ALPC_MESSAGE *reply = notice_new(LPC_CONNECTION_REPLY, header.DataLength);
  if (!reply)
    return STATUS_INSUFFICIENT_RESOURCES;
  status = read_caller(reply->Data, (PUCHAR)request_message + sizeof(header),
                       header.DataLength);
  ALPC_PORT *port = nullptr;
  if (NT_SUCCESS(status))
    status = reference_port(connection_handle, &port);
  if (!NT_SUCCESS(status)) {
    message_free(reply);
    return status;
  }

  ALPC_MESSAGE *request = message_find(header.MessageId);
  if (port->Kind != ALPC_KIND_CONNECTION || !can_accept(request) ||
      request->Queue != port) {
    ObDereferenceObject(port);
    message_free(reply);
    return STATUS_ALPC_REPLY_MISMATCH;
  }

  reply->Process = (ULONG64)PsCurrentProcess()->UniqueProcessId;
  reply->Thread = (ULONG64)PsCurrentThread()->Cid.UniqueThread;
  request->Reply = reply;
  request->Accepting = TRUE;
  if (!accept || !request->Waiting) {
    complete(request, STATUS_PORT_CONNECTION_REFUSED);
    ObDereferenceObject(port);
    return accept ? STATUS_PORT_DISCONNECTED : STATUS_SUCCESS;
  }

  ALPC_PORT *client = request->Client;
  ALPC_PORT *server = request->Server;
  server->Attributes = port_attributes ? pa : port->Attributes;
  if (!server->Attributes.MaxMessageLength)
    server->Attributes.MaxMessageLength = 0x1000;
  server->Context = context;
  client->State = server->State = PORT_CONNECTED;
  join_ports(client, server);
  /* The connection reply is the first message the client gets. */
  client->Sequence = 1;

  if (handle)
    status = open_server(handle, server,
                         (flags & ALPC_MSGFLG_WOW64_CALL) != 0);
  if (NT_SUCCESS(status)) {
    /* A client that left meanwhile closes its end. */
    if (!request->Waiting)
      disconnect(client);
    complete(request, STATUS_SUCCESS);
  }
  else {
    complete(request, STATUS_PORT_CONNECTION_REFUSED);
  }
  ObDereferenceObject(port);
  return status;
}

/* ------------------------------------------------------------------ sections, views and security contexts */

static ULONG g_object_ids = 0x100;

static ALPC_SECTION *find_section(ALPC_PORT *port, ULONG id)
{
    for (LIST_ENTRY *e = port->Sections.Flink; e != &port->Sections; e = e->Flink) {
        ALPC_SECTION *s = CONTAINING_RECORD(e, ALPC_SECTION, Links);
        if (s->Id == id)
            return s;
    }
    if (port->Peer)
        for (LIST_ENTRY *e = port->Peer->Sections.Flink; e != &port->Peer->Sections; e = e->Flink) {
            ALPC_SECTION *s = CONTAINING_RECORD(e, ALPC_SECTION, Links);
            if (s->Id == id)
                return s;
        }
    return nullptr;
}

static LIST_ENTRY g_views = {&g_views, &g_views};

static ALPC_VIEW *find_view(PEPROCESS process, PVOID base)
{
    for (LIST_ENTRY *e = g_views.Flink; e != &g_views; e = e->Flink) {
        ALPC_VIEW *v = CONTAINING_RECORD(e, ALPC_VIEW, Links);
        if (v->Process == process && v->Base == base)
            return v;
    }
    return nullptr;
}

static NTSTATUS map_view(PSECTION section, SIZE_T size, PVOID *base)
{
    ALPC_VIEW *v = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*v), TAG_ALPC);
    if (!v)
        return STATUS_INSUFFICIENT_RESOURCES;
    PVOID at = nullptr;
    SIZE_T length = size;
    NTSTATUS status = MiMapViewOfSection(section, PsCurrentProcess(), &at, 0, &length, PAGE_READWRITE, 0);
    if (!NT_SUCCESS(status)) {
        ExFreePool(v);
        return status;
    }
    v->Process = PsCurrentProcess();
    v->Section = section;
    ObReferenceObject(section);
    v->Base = at;
    v->Size = size;
    InsertTailList(&g_views, &v->Links);
    *base = at;
    return STATUS_SUCCESS;
}

static NTSTATUS unmap_view(PVOID base)
{
    ALPC_VIEW *v = find_view(PsCurrentProcess(), base);
    if (!v)
        return STATUS_INVALID_PARAMETER;
    RemoveEntryList(&v->Links);
    MiUnmapViewOfSection(PsCurrentProcess(), v->Base);
    ObDereferenceObject(v->Section);
    ExFreePool(v);
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtAlpcCreatePortSection(HANDLE port_handle, ULONG flags, HANDLE section_handle, SIZE_T size,
                                       PHANDLE alpc_section, PSIZE_T actual_size)
{
    if (!size && !section_handle)
        return STATUS_INVALID_PARAMETER;
    ALPC_PORT *port;
    NTSTATUS status = reference_port(port_handle, &port);
    if (!NT_SUCCESS(status))
        return status;
    PSECTION section = nullptr;
    if (section_handle)
        status = ObReferenceHandleFor(section_handle, SECTION_MAP_READ | SECTION_MAP_WRITE, MmSectionType,
                                      KeGetPreviousMode(), &section);
    else
        status = MiCreateDataSection(nullptr, (size + PAGE_SIZE - 1) & ~(SIZE_T)(PAGE_SIZE - 1), PAGE_READWRITE,
                                     SEC_COMMIT, &section);
    ALPC_SECTION *s = NT_SUCCESS(status) ? ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*s), TAG_ALPC) : nullptr;
    if (NT_SUCCESS(status) && !s) {
        ObDereferenceObject(section);
        status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (NT_SUCCESS(status)) {
        s->Section = section;
        s->Size = (size + PAGE_SIZE - 1) & ~(SIZE_T)(PAGE_SIZE - 1);
        s->Id = g_object_ids++ * 4;
        InsertTailList(&port->Sections, &s->Links);
        HANDLE id = (HANDLE)(ULONG_PTR)s->Id;
        status = write_caller(alpc_section, &id, sizeof(id));
        if (NT_SUCCESS(status) && actual_size)
            status = write_caller(actual_size, &s->Size, sizeof(s->Size));
    }
    ObDereferenceObject(port);
    return status;
}

NTSTATUS NTAPI NtAlpcDeletePortSection(HANDLE port_handle, ULONG flags, HANDLE alpc_section)
{
    ALPC_PORT *port;
    NTSTATUS status = reference_port(port_handle, &port);
    if (!NT_SUCCESS(status))
        return status;
    ALPC_SECTION *s = find_section(port, (ULONG)(ULONG_PTR)alpc_section);
    if (s) {
        RemoveEntryList(&s->Links);
        ObDereferenceObject(s->Section);
        ExFreePool(s);
    }
    ObDereferenceObject(port);
    return s ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

typedef struct ALPC_VIEW_ATTRIBUTE {
    ULONG Flags, Pad;
    ULONG64 SectionHandle;
    PVOID ViewBase;
    SIZE_T ViewSize;
} ALPC_VIEW_ATTRIBUTE;

NTSTATUS NTAPI NtAlpcCreateSectionView(HANDLE port_handle, ULONG flags, PVOID view_attributes)
{
    ALPC_VIEW_ATTRIBUTE va;
    NTSTATUS status = read_caller(&va, view_attributes, sizeof(va));
    if (!NT_SUCCESS(status))
        return status;
    ALPC_PORT *port;
    status = reference_port(port_handle, &port);
    if (!NT_SUCCESS(status))
        return status;
    ALPC_SECTION *s = find_section(port, (ULONG)va.SectionHandle);
    if (!s)
        status = STATUS_INVALID_HANDLE;
    else if (va.ViewSize > s->Size)
        status = STATUS_INVALID_VIEW_SIZE;
    if (NT_SUCCESS(status)) {
        SIZE_T size = va.ViewSize ? va.ViewSize : s->Size;
        status = map_view(s->Section, size, &va.ViewBase);
        va.ViewSize = size;
    }
    if (NT_SUCCESS(status))
        status = write_caller(view_attributes, &va, sizeof(va));
    ObDereferenceObject(port);
    return status;
}

NTSTATUS NTAPI NtAlpcDeleteSectionView(HANDLE port_handle, ULONG flags, PVOID base)
{
    ALPC_PORT *port;
    NTSTATUS status = reference_port(port_handle, &port);
    if (!NT_SUCCESS(status))
        return status;
    status = unmap_view(base);
    ObDereferenceObject(port);
    return status;
}

typedef struct ALPC_SECURITY_ATTRIBUTE {
    ULONG Flags, Pad;
    ALPC_QOS *QoS;
    ULONG64 ContextHandle;
} ALPC_SECURITY_ATTRIBUTE;

static ALPC_CONTEXT *find_context(ALPC_PORT *port, ULONG id)
{
    for (LIST_ENTRY *e = port->Contexts.Flink; e != &port->Contexts; e = e->Flink) {
        ALPC_CONTEXT *c = CONTAINING_RECORD(e, ALPC_CONTEXT, Links);
        if (c->Id == id)
            return c;
    }
    return nullptr;
}

NTSTATUS NTAPI NtAlpcCreateSecurityContext(HANDLE port_handle, ULONG flags, PVOID security_attribute)
{
    ALPC_SECURITY_ATTRIBUTE sa;
    NTSTATUS status = read_caller(&sa, security_attribute, sizeof(sa));
    if (!NT_SUCCESS(status))
        return status;
    ALPC_QOS qos = {};
    if (!sa.QoS || !NT_SUCCESS(read_caller(&qos, sa.QoS, sizeof(qos))))
        return STATUS_INVALID_PARAMETER;
    ALPC_PORT *port;
    status = reference_port(port_handle, &port);
    if (!NT_SUCCESS(status))
        return status;
    ALPC_CONTEXT *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), TAG_ALPC);
    if (!c) {
        ObDereferenceObject(port);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    memset(c, 0, sizeof(*c));
    c->Token = sender_token();
    c->Level = qos.ImpersonationLevel;
    c->EffectiveOnly = qos.EffectiveOnly;
    c->Id = g_object_ids++ * 4;
    InsertTailList(&port->Contexts, &c->Links);
    sa.ContextHandle = c->Id;
    status = write_caller(security_attribute, &sa, sizeof(sa));
    ObDereferenceObject(port);
    return status;
}

/*
 * a driver's security context of a thread on a port, with the quality of service the attribute names or the
 * port's own; its handle goes back in the attribute.
 */
NTSTATUS NTAPI AlpcCreateSecurityContext(HANDLE port_handle, PETHREAD thread, ULONG flags,
                                         ALPC_SECURITY_ATTRIBUTE *attribute)
{
    if (flags)
        return STATUS_INVALID_PARAMETER;
    ALPC_PORT *port;
    NTSTATUS status = ObReferenceHandle(port_handle, ExAlpcPortType, KernelMode, (PVOID *)&port, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    const ALPC_QOS *qos = attribute && attribute->QoS ? attribute->QoS : &port->Attributes.SecurityQos;
    ALPC_CONTEXT *c = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*c), TAG_ALPC);
    if (!c) {
        ObDereferenceObject(port);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    memset(c, 0, sizeof(*c));
    c->Token = SepReferenceEffectiveToken(thread ? thread : PsCurrentThread());
    c->Level = qos->ImpersonationLevel;
    c->EffectiveOnly = qos->EffectiveOnly;
    c->Id = g_object_ids++ * 4;
    InsertTailList(&port->Contexts, &c->Links);
    attribute->ContextHandle = c->Id;
    ObDereferenceObject(port);
    return STATUS_SUCCESS;
}

/* the size of the attributes before the ones asked for; too small a buffer is told the size. */
NTSTATUS NTAPI AlpcInitializeMessageAttribute(ULONG attributes, PULONG buffer, SIZE_T size, PSIZE_T required)
{
    *required = attributes_size(attributes, FALSE);
    if (*required > size)
        return STATUS_BUFFER_TOO_SMALL;
    if (buffer) {
        buffer[1] = 0;
        buffer[0] = attributes;
    }
    return STATUS_SUCCESS;
}

/* the one attribute asked for in a buffer that has it, after the attributes above it. */
PVOID NTAPI AlpcGetMessageAttribute(PULONG buffer, ULONG attribute)
{
    if (!(buffer[0] & attribute) || (attribute & (attribute - 1)))
        return nullptr;
    return (PUCHAR)buffer + attributes_size(buffer[0] & (0u - 2 * attribute), FALSE);
}

static NTSTATUS drop_context(HANDLE port_handle, HANDLE context, BOOLEAN revoke)
{
    ALPC_PORT *port;
    NTSTATUS status = reference_port(port_handle, &port);
    if (!NT_SUCCESS(status))
        return status;
    ALPC_CONTEXT *c = find_context(port, (ULONG)(ULONG_PTR)context);
    if (c && revoke) {
        c->Revoked = TRUE;
    } else if (c) {
        RemoveEntryList(&c->Links);
        if (c->Token)
            ObDereferenceObject(c->Token);
        ExFreePool(c);
    }
    ObDereferenceObject(port);
    return c ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

NTSTATUS NTAPI NtAlpcDeleteSecurityContext(HANDLE port_handle, ULONG flags, HANDLE context)
{
    return drop_context(port_handle, context, FALSE);
}

NTSTATUS NTAPI NtAlpcRevokeSecurityContext(HANDLE port_handle, ULONG flags, HANDLE context)
{
    return drop_context(port_handle, context, TRUE);
}

NTSTATUS NTAPI NtAlpcCreateResourceReserve(HANDLE port_handle, ULONG flags, SIZE_T size, PHANDLE reserve)
{
    ALPC_PORT *port;
    NTSTATUS status = reference_port(port_handle, &port);
    if (!NT_SUCCESS(status))
        return status;
    HANDLE id = (HANDLE)(ULONG_PTR)(g_object_ids++ * 4);
    /* wow64 passes the place of the reserve on: a 32-bit program keeps it in four bytes. */
    status = write_caller(reserve, &id, PspIsWow64Process(PsCurrentProcess()) ? sizeof(ULONG) : sizeof(id));
    ObDereferenceObject(port);
    return status;
}

NTSTATUS NTAPI NtAlpcDeleteResourceReserve(HANDLE port_handle, ULONG flags, HANDLE reserve)
{
    ALPC_PORT *port;
    NTSTATUS status = reference_port(port_handle, &port);
    if (NT_SUCCESS(status))
        ObDereferenceObject(port);
    return status;
}

/* ------------------------------------------------------------------ sending and receiving */

typedef struct ALPC_CONTEXT_ATTRIBUTE {
    PVOID PortContext, MessageContext;
    ULONG Sequence, MessageId, CallbackId, Pad;
} ALPC_CONTEXT_ATTRIBUTE;

typedef struct ALPC_HANDLE_ATTRIBUTE {
    ULONG Flags, Pad;
    ULONG64 Handle;
    ULONG ObjectType;
    ACCESS_MASK DesiredAccess;
} ALPC_HANDLE_ATTRIBUTE;

#define ALPC_HANDLEFLG_DUPLICATE_SAME_ACCESS 0x10000

/*
 * the ObjectTypeCode of the type of an object passed in a message, which AlpcpExposeHandleAttribute gives the receiver
 * in place of what the sender said: rpcrt4 checks it against the kind of system handle the interface takes.
 */
static ULONG handle_type_code(PVOID object)
{
    extern POBJECT_TYPE SeTokenObjectType, PsJobType;
    POBJECT_TYPE t = ObGetObjectType(object);
    if (t == IoFileObjectTypeObject)
        return 0x1;
    if (t == PsThreadTypeObject)
        return 0x4;
    if (t == ExSemaphoreType)
        return 0x8;
    if (t == ExEventType)
        return 0x10;
    if (t == PsProcessTypeObject)
        return 0x20;
    if (t == ExMutantType)
        return 0x40;
    if (t == MmSectionType)
        return 0x80;
    if (t == CmKeyType)
        return 0x100;
    if (t == SeTokenObjectType)
        return 0x200;
    if (t == PsJobType)
        return 0x800;
    return 0;
}

/* the handle a sender gives with a message or a reply, which the receiver gets a handle of its own to. */
static NTSTATUS capture_handle(ALPC_MESSAGE *m, PVOID user, ULONG allocated, BOOLEAN wow)
{
    ALPC_HANDLE_ATTRIBUTE ha;
    NTSTATUS status = read_attribute(&ha, sizeof(ha), user, allocated, ATTR_HANDLE, wow, g_handle_fields);
    if (!NT_SUCCESS(status) || !ha.Handle)
        return status;
    ACCESS_MASK granted = 0;
    status = ObReferenceHandle((HANDLE)ha.Handle, nullptr, KeGetPreviousMode(), &m->Object, &granted);
    if (!NT_SUCCESS(status))
        return status;
    m->ObjectAccess = (ha.Flags & ALPC_HANDLEFLG_DUPLICATE_SAME_ACCESS) ? granted : ha.DesiredAccess;
    ULONG code = handle_type_code(m->Object);
    m->ObjectType = code ? code : ha.ObjectType;
    return STATUS_SUCCESS;
}

/* what a sender attaches to a message, from the attributes it says are valid. */
static NTSTATUS attach(ALPC_MESSAGE *m, ALPC_PORT *port, PVOID user, BOOLEAN wow)
{
    PTOKEN token = sender_token();
    token_ids(token, m->TokenIds);
    m->Token = token;
    m->Level = port->Attributes.SecurityQos.ImpersonationLevel;
    m->EffectiveOnly = port->Attributes.SecurityQos.EffectiveOnly;
    if (!user)
        return STATUS_SUCCESS;
    ULONG head[2];
    NTSTATUS status = read_caller(head, user, sizeof(head));
    if (!NT_SUCCESS(status))
        return status;
    ULONG allocated = head[0], valid = head[1] & head[0];
    if (valid & ATTR_SECURITY) {
        ALPC_SECURITY_ATTRIBUTE sa;
        status = read_attribute(&sa, sizeof(sa), user, allocated, ATTR_SECURITY, wow, g_security_fields);
        if (!NT_SUCCESS(status))
            return status;
        /* rpcrt4 gives -2 for the identity the port was connected with, which is taken as the message goes. */
        BOOLEAN own = sa.ContextHandle == (ULONG64)-2;
        ALPC_CONTEXT *c = sa.ContextHandle && !own ? find_context(port, (ULONG)sa.ContextHandle) : nullptr;
        if (sa.ContextHandle && !own && (!c || c->Revoked))
            return STATUS_INVALID_HANDLE;
        if (c) {
            if (m->Token)
                ObDereferenceObject(m->Token);
            m->Token = c->Token;
            if (m->Token)
                ObReferenceObject(m->Token);
            token_ids(m->Token, m->TokenIds);
            m->Level = c->Level;
            m->EffectiveOnly = c->EffectiveOnly;
        } else if (sa.QoS) {
            ALPC_QOS qos;
            status = read_caller(&qos, sa.QoS, sizeof(qos));
            if (!NT_SUCCESS(status))
                return status;
            m->Level = qos.ImpersonationLevel;
            m->EffectiveOnly = qos.EffectiveOnly;
        }
        m->HasSecurity = TRUE;
    }
    if (valid & ATTR_VIEW) {
        ALPC_VIEW_ATTRIBUTE va;
        status = read_attribute(&va, sizeof(va), user, allocated, ATTR_VIEW, wow, g_view_fields);
        if (!NT_SUCCESS(status))
            return status;
        if (va.ViewBase) {
            ALPC_VIEW *v = find_view(PsCurrentProcess(), va.ViewBase);
            if (!v)
                return STATUS_INVALID_VIEW_SIZE;
            m->View = v->Section;
            ObReferenceObject(m->View);
            m->ViewSize = va.ViewSize && va.ViewSize <= v->Size ? va.ViewSize : v->Size;
        }
    }
    if (valid & ATTR_CONTEXT) {
        ALPC_CONTEXT_ATTRIBUTE ca;
        status = read_attribute(&ca, sizeof(ca), user, allocated, ATTR_CONTEXT, wow, g_context_fields);
        if (!NT_SUCCESS(status))
            return status;
        m->SenderMessageContext = ca.MessageContext;
        ca.MessageId = m->Id;
        ca.CallbackId = m->CallbackId;
        status = write_attribute(user, allocated, ATTR_CONTEXT, wow, &ca,
                                 sizeof(ca), g_context_fields);
        if (!NT_SUCCESS(status))
          return status;
    }
    if (valid & ATTR_HANDLE)
        return capture_handle(m, user, allocated, wow);
    return STATUS_SUCCESS;
}

static ALPC_PENDING *unlink_pending(ALPC_PORT *port, ULONG id)
{
  for (LIST_ENTRY *e = port->Handles.Flink;
       e != &port->Handles;
       e = e->Flink) {
    ALPC_PENDING *p = CONTAINING_RECORD(e, ALPC_PENDING, Links);
    if (p->MessageId == id) {
      RemoveEntryList(&p->Links);
      return p;
    }
  }
  return nullptr;
}

static void free_pending(ALPC_PENDING *p)
{
  if (!p)
    return;

  ObDereferenceObject(p->Object);
  ExFreePool(p);
}

static NTSTATUS write_message(PVOID buffer, const ALPC_MESSAGE *m, ULONG id,
                              ULONG callback, BOOLEAN short_header)
{
  ALPC_PORT_HEADER out = {};
  out.DataLength = (USHORT)m->DataLength;
  out.TotalLength = (USHORT)(sizeof(out) + m->DataLength);
  out.Type = m->Type;
  out.DataInfoOffset = m->DataInfoOffset;
  out.Process = m->Process;
  out.Thread = m->Thread;
  out.MessageId = id;
  out.CallbackId = callback;

  SIZE_T header = sizeof(out);
  NTSTATUS status;
  if (short_header) {
    header = SHORT_HEADER_SIZE;
    ALPC_PORT_HEADER32 small = {
      out.DataLength, (USHORT)(header + m->DataLength), out.Type,
      out.DataInfoOffset, (ULONG)out.Process, (ULONG)out.Thread, id, callback,
    };
    status = write_caller(buffer, &small, sizeof(small));
  }
  else {
    status = write_caller(buffer, &out, sizeof(out));
  }
  if (NT_SUCCESS(status))
    status = write_caller((PUCHAR)buffer + header, m->Data, m->DataLength);
  return status;
}

/*
 * Writes a message and the attributes the receiver allocated for it. Like
 * AlpcpExposeAttributes, a view or a handle that cannot be made is left out of
 * the valid attributes. When the receiver's memory fails, what was made for it
 * goes again.
 */
static NTSTATUS deliver(ALPC_PORT *port, ALPC_MESSAGE *m, ULONG id,
                        ULONG callback, PVOID buffer, PVOID attributes,
                        BOOLEAN wow, BOOLEAN short_header)
{
  NTSTATUS status = write_message(buffer, m, id, callback, short_header);
  if (!NT_SUCCESS(status) || !attributes)
    return status;

  ULONG allocated;
  status = read_caller(&allocated, attributes, sizeof(allocated));
  if (!NT_SUCCESS(status))
    return status;

  ULONG enabled = (m->Type & 0xFF) == LPC_CANCELED
    ? allocated & ATTR_CONTEXT : allocated;
  ULONG valid = 0;
  PVOID view = nullptr;
  HANDLE h = nullptr;
  ALPC_PENDING *pending = nullptr;

  if ((enabled & ATTR_SECURITY) && m->HasSecurity) {
    ALPC_SECURITY_ATTRIBUTE sa = {};
    status = write_attribute(attributes, allocated, ATTR_SECURITY, wow, &sa,
                             sizeof(sa), g_security_fields);
    valid |= ATTR_SECURITY;
  }

  if (NT_SUCCESS(status) && (enabled & ATTR_VIEW) && m->View &&
      NT_SUCCESS(map_view(m->View, m->ViewSize, &view))) {
    ALPC_VIEW_ATTRIBUTE va = {};
    va.ViewBase = view;
    va.ViewSize = m->ViewSize;
    status = write_attribute(attributes, allocated, ATTR_VIEW, wow, &va,
                             sizeof(va), g_view_fields);
    valid |= ATTR_VIEW;
  }

  if (NT_SUCCESS(status) && (enabled & ATTR_CONTEXT)) {
    ALPC_CONTEXT_ATTRIBUTE ca = {
      m->PortContext, m->MessageContext, m->Sequence, id, callback, 0,
    };
    status = write_attribute(attributes, allocated, ATTR_CONTEXT, wow, &ca,
                             sizeof(ca), g_context_fields);
    if ((m->Type & 0xFF) != LPC_CONNECTION_REQUEST)
      valid |= ATTR_CONTEXT;
  }

  if (NT_SUCCESS(status) && (enabled & ATTR_HANDLE) && m->Object) {
    ALPC_HANDLE_ATTRIBUTE ha = {};
    if (port->Attributes.Flags & ALPC_PORFLG_INDIRECT_HANDLES) {
      /* The receiver is told the count, and takes them with the id. */
      pending = ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*pending),
                                TAG_ALPC);
      if (pending) {
        pending->MessageId = id;
        pending->Object = m->Object;
        ObReferenceObject(pending->Object);
        pending->ObjectType = m->ObjectType;
        pending->Access = m->ObjectAccess;
        ha.Flags = ALPC_HANDLEFLG_INDIRECT;
        ha.ObjectType = 1;
      }
    }
    else {
      /* The handle takes a reference of its own. */
      ObReferenceObject(m->Object);
      if (NT_SUCCESS(ObCreateHandle(PsCurrentProcess(), m->Object,
                                    m->ObjectAccess, 0, &h))) {
        ha.Handle = (ULONG64)h;
        ha.ObjectType = m->ObjectType;
        ha.DesiredAccess = m->ObjectAccess;
      }
      else {
        h = nullptr;
        ObDereferenceObject(m->Object);
      }
    }
    if (pending || h) {
      status = write_attribute(attributes, allocated, ATTR_HANDLE, wow, &ha,
                               sizeof(ha), g_handle_fields);
      valid |= ATTR_HANDLE;
    }
  }

  if (NT_SUCCESS(status) && (enabled & ATTR_TOKEN) && m->Token &&
      m->TellToken) {
    PUCHAR at = (PUCHAR)attributes +
      attribute_offset(allocated, ATTR_TOKEN, wow);
    status = write_caller(at, m->TokenIds, sizeof(m->TokenIds));
    valid |= ATTR_TOKEN;
  }

  if (NT_SUCCESS(status))
    status = write_caller((PULONG)attributes + 1, &valid, sizeof(valid));
  if (!NT_SUCCESS(status)) {
    free_pending(pending);
    if (h)
      NtClose(h);
    if (view)
      unmap_view(view);
    return status;
  }

  if (view)
    m->ReceiverView = view;
  if (pending) {
    /* An id comes again, so a handle never taken for it goes. */
    free_pending(unlink_pending(port, id));
    InsertTailList(&port->Handles, &pending->Links);
  }
  return STATUS_SUCCESS;
}

/* a thread that ends must not stay in a wait for a server, so the wait is a user mode one whatever the flags say. */
static NTSTATUS wait_flags(ULONG flags, PLARGE_INTEGER timeout, PKEVENT event)
{
    return KeWaitForSingleObject(event, UserRequest, UserMode, (flags & ALPC_MSGFLG_WAIT_ALERTABLE) != 0, timeout);
}

static NTSTATUS probe_write(PVOID buffer, SIZE_T length)
{
  if (KeGetPreviousMode() == KernelMode)
    return STATUS_SUCCESS;

  PUCHAR ends[] = {buffer, (PUCHAR)buffer + length - 1};
  NTSTATUS status = STATUS_SUCCESS;
  for (ULONG i = 0; i < RTL_NUMBER_OF(ends) && NT_SUCCESS(status); i++) {
    UCHAR byte;
    status = read_caller(&byte, ends[i], sizeof(byte));
    if (NT_SUCCESS(status))
      status = write_caller(ends[i], &byte, sizeof(byte));
  }
  return status;
}

/*
 * As AlpcpReceiveMessage does before it takes a message: the header, the
 * attributes and the length of the receiver must be writable.
 */
static NTSTATUS probe_receive(ULONG flags, PVOID buffer, PSIZE_T length,
                              PVOID attributes, SIZE_T *room)
{
  NTSTATUS status = probe_write(buffer, SHORT_HEADER(flags)
    ? SHORT_HEADER_SIZE : sizeof(ALPC_PORT_HEADER));

  if (NT_SUCCESS(status) && attributes) {
    ULONG allocated;
    status = read_caller(&allocated, attributes, sizeof(allocated));
    if (NT_SUCCESS(status))
      status = probe_write(attributes, attributes_size(
        allocated, (flags & ALPC_MSGFLG_WOW64_CALL) != 0));
  }

  if (NT_SUCCESS(status) && length) {
    status = read_caller(room, length, sizeof(*room));
    if (NT_SUCCESS(status))
      status = write_caller(length, room, sizeof(*room));
  }
  return status;
}

static LONGLONG time_left(LONGLONG timeout, ULONG64 start)
{
  if (timeout >= 0)
    return timeout;

  ULONG64 whole = 0 - (ULONG64)timeout;
  ULONG64 spent = KiQueryInterruptTime() - start;
  return spent < whole ? (LONGLONG)(spent - whole) : 0;
}

/* Another receiver may take the message that woke this one. */
static NTSTATUS await_message(ALPC_PORT *port, ALPC_PORT *queue, ULONG flags,
                              PLARGE_INTEGER timeout)
{
  ULONG64 start = KiQueryInterruptTime();

  while (IsListEmpty(&queue->Queue)) {
    if (port->Kind == ALPC_KIND_CLIENT && port->State == PORT_DISCONNECTED)
      return STATUS_PORT_DISCONNECTED;

    LARGE_INTEGER left = {};
    if (timeout)
      left.QuadPart = time_left(timeout->QuadPart, start);
    KeResetEvent(&queue->Arrived);
    NTSTATUS status = wait_flags(flags, timeout ? &left : nullptr,
                                 &queue->Arrived);
    if (status != STATUS_WAIT_0)
      return status;
  }
  return STATUS_SUCCESS;
}

/* Hands the first message of the queue to the caller. */
static NTSTATUS take_message(ALPC_PORT *port, ALPC_PORT *queue, ULONG flags,
                             PVOID buffer, PVOID attributes,
                             PVOID *port_context)
{
  ALPC_MESSAGE *m = CONTAINING_RECORD(queue->Queue.Flink, ALPC_MESSAGE, Links);
  RemoveEntryList(&m->Links);
  if (IsListEmpty(&queue->Queue))
    KeResetEvent(&queue->Arrived);
  m->State = MSG_RECEIVED;
  m->Receiver = PsCurrentProcess();

  PVOID context = m->PortContext;
  BOOLEAN tracked = message_find(m->Id) == m;
  m->Holds++;
  NTSTATUS status = deliver(port, m, m->Id, m->CallbackId, buffer, attributes,
                            (flags & ALPC_MSGFLG_WOW64_CALL) != 0,
                            SHORT_HEADER(flags));
  if (NT_SUCCESS(status) && port_context)
    status = write_caller(port_context, &context, sizeof(context));
  if (!message_release(m))
    return status;

  if (!NT_SUCCESS(status) && m->State == MSG_RECEIVED)
    lose(m);
  /* A datagram, a reply or a notice is done once received. */
  else if (!tracked || !(m->Type & LPC_CONTINUATION_REQUIRED))
    message_free(m);
  return status;
}

static NTSTATUS receive(ALPC_PORT *port, ULONG flags, PVOID buffer,
                        PSIZE_T length, PVOID attributes,
                        PLARGE_INTEGER timeout)
{
  ALPC_PORT *queue = port->Kind == ALPC_KIND_SERVER ? port->Connection : port;
  if (!queue)
    return STATUS_INVALID_PARAMETER;

  SIZE_T room = port->Attributes.MaxMessageLength + sizeof(ALPC_PORT_HEADER);
  NTSTATUS status = probe_receive(flags, buffer, length, attributes, &room);
  if (NT_SUCCESS(status))
    status = await_message(port, queue, flags, timeout);
  if (status != STATUS_SUCCESS)
    return status;

  ALPC_MESSAGE *m = CONTAINING_RECORD(queue->Queue.Flink, ALPC_MESSAGE, Links);
  SIZE_T need = m->DataLength + (SHORT_HEADER(flags)
    ? SHORT_HEADER_SIZE : sizeof(ALPC_PORT_HEADER));
  if (room >= need)
    return take_message(port, queue, flags, buffer, attributes, nullptr);

  if (length)
    status = write_caller(length, &need, sizeof(need));
  return NT_SUCCESS(status) ? STATUS_BUFFER_TOO_SMALL : status;
}

/* The reply a sender slept for, in the room it gave before it sent. */
static NTSTATUS receive_reply(ALPC_PORT *port, ALPC_MESSAGE *m, ULONG flags,
                              PVOID buffer, PSIZE_T length, SIZE_T room,
                              PVOID attributes)
{
  ALPC_MESSAGE *reply = m->Reply;
  reply->PortContext = port->Context;
  reply->Sequence = ++port->Sequence;
  if (!buffer)
    return STATUS_SUCCESS;

  SIZE_T total = reply->DataLength + (SHORT_HEADER(flags)
    ? SHORT_HEADER_SIZE : sizeof(ALPC_PORT_HEADER));
  NTSTATUS status = length
    ? write_caller(length, &total, sizeof(total)) : STATUS_SUCCESS;
  if (!NT_SUCCESS(status))
    return status;
  if (room < total)
    return STATUS_BUFFER_TOO_SMALL;

  return deliver(port, reply, m->Id, m->CallbackId, buffer, attributes,
                 (flags & ALPC_MSGFLG_WOW64_CALL) != 0, SHORT_HEADER(flags));
}

/* The view a reply sends or lets go of, and the handle it carries. */
static NTSTATUS attach_reply(ALPC_MESSAGE *m, ALPC_MESSAGE *reply,
                             PVOID attributes, BOOLEAN wow)
{
  if (!attributes)
    return STATUS_SUCCESS;

  ULONG head[2];
  NTSTATUS status = read_caller(head, attributes, sizeof(head));
  if (!NT_SUCCESS(status))
    return status;

  ULONG allocated = head[0];
  ULONG valid = head[0] & head[1];
  if (valid & ATTR_VIEW) {
    ALPC_VIEW_ATTRIBUTE va;
    status = read_attribute(&va, sizeof(va), attributes, allocated, ATTR_VIEW,
                            wow, g_view_fields);
    if (!NT_SUCCESS(status))
      return status;

    /* The view the request brought goes before one of this side is sent. */
    PVOID received = m->ReceiverView;
    if ((va.Flags & ALPC_VIEWFLG_UNMAP_EXISTING) && received) {
      m->ReceiverView = nullptr;
      unmap_view(received);
    }

    ALPC_VIEW *v = va.ViewBase
      ? find_view(PsCurrentProcess(), va.ViewBase) : nullptr;
    if (v) {
      reply->View = v->Section;
      ObReferenceObject(reply->View);
      reply->ViewSize = va.ViewSize && va.ViewSize <= v->Size
        ? va.ViewSize : v->Size;
    }
  }

  return valid & ATTR_HANDLE
    ? capture_handle(reply, attributes, allocated, wow) : STATUS_SUCCESS;
}

/*
 * A reply to a message this process received: the sender wakes, or gets it in
 * its queue. The data is the caller's to free when this fails.
 */
static NTSTATUS reply_to(ALPC_PORT *port, const ALPC_PORT_HEADER *header,
                         PUCHAR data, PVOID attributes, BOOLEAN wow)
{
  ALPC_MESSAGE *m = message_find(header->MessageId);
  if (!m || m->State != MSG_RECEIVED || m->Receiver != PsCurrentProcess() ||
      (m->Type & 0xFF) == LPC_CONNECTION_REQUEST)
    return STATUS_ALPC_REPLY_MISMATCH;

  if (m->Status == STATUS_REQUEST_CANCELED) {
    complete(m, STATUS_CANCELLED);
    return STATUS_REQUEST_CANCELED;
  }
  if (!(m->Type & LPC_CONTINUATION_REQUIRED)) {
    message_free(m);
    if (data)
      ExFreePool(data);
    return STATUS_SUCCESS;
  }

  m->Holds++;
  ALPC_MESSAGE *reply = notice_new(
    LPC_REPLY | (header->Type & LPC_NO_IMPERSONATE), 0);
  NTSTATUS status = reply
    ? attach_reply(m, reply, attributes, wow) : STATUS_INSUFFICIENT_RESOURCES;
  BOOLEAN alive = message_release(m);
  /* The sender may have gone or cancelled while the attributes were read. */
  if (NT_SUCCESS(status) && (!alive || m->State != MSG_RECEIVED)) {
    status = STATUS_ALPC_REPLY_MISMATCH;
  }
  else if (NT_SUCCESS(status) && m->Status == STATUS_REQUEST_CANCELED) {
    complete(m, STATUS_CANCELLED);
    status = STATUS_REQUEST_CANCELED;
  }
  if (!NT_SUCCESS(status)) {
    message_free(reply);
    return status;
  }

  reply->Id = m->Id;
  reply->CallbackId = m->CallbackId;
  reply->DataLength = header->DataLength;
  reply->Data = data;
  reply->Process = (ULONG64)PsCurrentProcess()->UniqueProcessId;
  reply->Thread = (ULONG64)PsCurrentThread()->Cid.UniqueThread;
  reply->MessageContext = m->SenderMessageContext;
  m->Reply = reply;
  complete(m, STATUS_SUCCESS);
  return STATUS_SUCCESS;
}

/* Queues a message at the peer, unless the connection ended meanwhile. */
static BOOLEAN send_message(ALPC_PORT *port, ALPC_PORT *peer, ALPC_MESSAGE *m)
{
  if (port->Kind != ALPC_KIND_CONNECTION && port->State != PORT_CONNECTED)
    return FALSE;

  m->From = port;
  ObReferenceObject(port);
  m->To = peer;
  ObReferenceObject(peer);
  m->PortContext = peer->Context;
  m->Sequence = ++peer->Sequence;
  /*
   * Measured: the token is told with the first message of a connection and
   * after it changes.
   */
  m->TellToken = memcmp(peer->TokenIds, m->TokenIds, sizeof(m->TokenIds)) != 0;
  memcpy(peer->TokenIds, m->TokenIds, sizeof(m->TokenIds));

  enqueue(peer->Kind == ALPC_KIND_SERVER ? peer->Connection : peer, m);
  return TRUE;
}

NTSTATUS NTAPI ExCsrSendWaitReceivePort(PVOID object, ULONG flags, PVOID send, PVOID send_attributes, PVOID receive,
                                        PSIZE_T length, PVOID receive_attributes, PLARGE_INTEGER timeout);

NTSTATUS NTAPI NtAlpcSendWaitReceivePort(HANDLE handle, ULONG flags, PVOID send, PVOID send_attributes,
                                         PVOID receive_buffer, PSIZE_T length, PVOID receive_attributes,
                                         PLARGE_INTEGER timeout)
{
    ALPC_PORT *port;
    NTSTATUS status = ObReferenceHandle(handle, ExAlpcPortType, KeGetPreviousMode(), (PVOID *)&port, nullptr);
    if (!NT_SUCCESS(status))
        return status;
    if (port->Kind == ALPC_KIND_CSR)
        return ExCsrSendWaitReceivePort(port, flags, send, send_attributes, receive_buffer, length,
                                        receive_attributes, timeout);
    LARGE_INTEGER wait = {};
    if (timeout && !NT_SUCCESS(read_caller(&wait, timeout, sizeof(wait)))) {
        ObDereferenceObject(port);
        return STATUS_ACCESS_VIOLATION;
    }
    PLARGE_INTEGER until = timeout ? &wait : nullptr;
    if (!send) {
        status = receive_buffer ? receive(port, flags, receive_buffer, length, receive_attributes, until)
                                : STATUS_INVALID_PARAMETER;
        ObDereferenceObject(port);
        return status;
    }
    /* the room for a reply is known before anything is sent. */
    SIZE_T room = (SIZE_T)-1;
    if (receive_buffer && (flags & ALPC_MSGFLG_SYNC_REQUEST)) {
        status = probe_receive(flags, receive_buffer, length,
                               receive_attributes, &room);
        if (!NT_SUCCESS(status)) {
            ObDereferenceObject(port);
            return status;
        }
    }
    ALPC_PORT_HEADER header;
    ULONG header_size = SHORT_HEADER(flags) ? SHORT_HEADER_SIZE : sizeof(header);
    if (SHORT_HEADER(flags)) {
        ALPC_PORT_HEADER32 small;
        status = read_caller(&small, send, sizeof(small));
        header = (ALPC_PORT_HEADER){small.DataLength, (USHORT)(small.DataLength + sizeof(header)), small.Type,
                                    small.DataInfoOffset, small.Process, small.Thread, small.MessageId, 0,
                                    small.CallbackId};
    } else {
        status = read_caller(&header, send, sizeof(header));
    }
    if (NT_SUCCESS(status) && header.TotalLength < sizeof(header) + header.DataLength)
        status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status) && header.DataLength > port->Attributes.MaxMessageLength)
        status = STATUS_PORT_MESSAGE_TOO_LONG;
    PUCHAR data = nullptr;
    if (NT_SUCCESS(status) && header.DataLength) {
        data = ExAllocatePool2(POOL_FLAG_NON_PAGED, header.DataLength, TAG_ALPC);
        status = data ? read_caller(data, (PUCHAR)send + header_size, header.DataLength)
                      : STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!NT_SUCCESS(status)) {
        if (data)
            ExFreePool(data);
        ObDereferenceObject(port);
        return status;
    }
    if (header.MessageId) {
        status = reply_to(port, &header, data, send_attributes, (flags & ALPC_MSGFLG_WOW64_CALL) != 0);
        if (!NT_SUCCESS(status) && data)
            ExFreePool(data);
        if (NT_SUCCESS(status) && receive_buffer)
            status = receive(port, flags, receive_buffer, length, receive_attributes, until);
        ObDereferenceObject(port);
        return status;
    }
    BOOLEAN self_send = port->Kind == ALPC_KIND_CONNECTION;
    ALPC_PORT *peer = self_send ? port : port->Peer;
    if (!self_send &&
        ((port->Kind != ALPC_KIND_CLIENT && port->Kind != ALPC_KIND_SERVER) ||
         port->State != PORT_CONNECTED || !peer)) {
        if (data)
            ExFreePool(data);
        ObDereferenceObject(port);
        return STATUS_PORT_DISCONNECTED;
    }
    ObReferenceObject(peer);
    ALPC_MESSAGE *m = message_new();
    if (!m) {
        if (data)
            ExFreePool(data);
        ObDereferenceObject(peer);
        ObDereferenceObject(port);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    m->Data = data;
    m->DataLength = header.DataLength;
    m->DataInfoOffset = header.DataInfoOffset;
    /* A new send with RELEASE_MESSAGE is a one-way datagram. */
    BOOLEAN datagram = (flags & ALPC_MSGFLG_RELEASE_MESSAGE) ||
      (self_send && !(flags & ALPC_MSGFLG_SYNC_REQUEST));
    m->Type = datagram ? LPC_DATAGRAM : LPC_REQUEST | LPC_CONTINUATION_REQUIRED;
    m->Type |= header.Type & LPC_NO_IMPERSONATE;
    /* the kernel tells its own kind, as DbgkpSendErrorMessage sends LPC_EXCEPTION with LPC_KERNELMODE_MESSAGE. */
    if (KeGetPreviousMode() == KernelMode && (header.Type & LPC_KERNELMODE_MESSAGE))
        m->Type = (header.Type & (LPC_KERNELMODE_MESSAGE | 0xFF)) | LPC_CONTINUATION_REQUIRED;
    m->Process = (ULONG64)PsCurrentProcess()->UniqueProcessId;
    m->Thread = (ULONG64)PsCurrentThread()->Cid.UniqueThread;
    BOOLEAN sync = (flags & ALPC_MSGFLG_SYNC_REQUEST) &&
      (m->Type & LPC_CONTINUATION_REQUIRED);
    m->Waiting = sync;
    status = attach(m, port, send_attributes, (flags & ALPC_MSGFLG_WOW64_CALL) != 0);
    if (NT_SUCCESS(status) && !send_message(port, peer, m))
        status = STATUS_PORT_DISCONNECTED;
    ObDereferenceObject(peer);
    if (!NT_SUCCESS(status)) {
        message_free(m);
        ObDereferenceObject(port);
        return status;
    }
    if (!sync) {
        status = receive_buffer ? receive(port, flags, receive_buffer, length, receive_attributes, until)
                                : STATUS_SUCCESS;
        ObDereferenceObject(port);
        return status;
    }
    status = wait_flags(flags, until, &m->Done);
    if (status != STATUS_WAIT_0 && m->State != MSG_DONE) {
        /* a reply that comes later finds no one. */
        leave(m);
        ObDereferenceObject(port);
        return status;
    }
    status = m->Status;
    if (NT_SUCCESS(status) && m->Reply)
        status = receive_reply(port, m, flags, receive_buffer, length, room,
                               receive_attributes);
    message_free(m);
    ObDereferenceObject(port);
    return status;
}

static NTSTATUS cancel_message(ALPC_PORT *port, ALPC_CONTEXT_ATTRIBUTE *ca)
{
  if (!ca->MessageId)
    return STATUS_MESSAGE_NOT_FOUND;

  ALPC_MESSAGE *m = message_find(ca->MessageId);
  if (!m || m->CallbackId != ca->CallbackId || m->State == MSG_DONE)
    return STATUS_ALPC_REPLY_MISMATCH;

  USHORT type = m->Type & 0xFF;
  BOOLEAN reply = !m->From && m->Queue == port &&
    (type == LPC_REPLY || type == LPC_CANCELED);
  if (!reply && m->From != port)
    return STATUS_ALPC_REPLY_MISMATCH;
  if (m->Status == STATUS_REQUEST_CANCELED)
    return STATUS_REQUEST_CANCELED;

  if (m->State == MSG_RECEIVED) {
    m->Status = STATUS_REQUEST_CANCELED;
    return STATUS_MESSAGE_RETRIEVED;
  }
  if (m->Waiting) {
    RemoveEntryList(&m->Links);
    complete(m, STATUS_CANCELLED);
    return STATUS_SUCCESS;
  }

  /* Keep the queue entry paired with its existing completion notification. */
  m->Type = (m->Type & LPC_NO_IMPERSONATE) | LPC_CANCELED;
  m->DataLength = 0;
  m->Status = STATUS_REQUEST_CANCELED;
  return reply ? STATUS_PENDING : STATUS_SUCCESS;
}

NTSTATUS NTAPI NtAlpcCancelMessage(HANDLE port_handle, ULONG flags,
                                   PVOID context_attribute)
{
  ALPC_CONTEXT_ATTRIBUTE ca;
  BOOLEAN wow = (flags & ALPC_CANCELFLG_WOW64_CALL) != 0;
  NTSTATUS status = read_fields(&ca, sizeof(ca), context_attribute, wow,
                                g_context_fields);
  if (!NT_SUCCESS(status))
    return status;
  ALPC_PORT *port;
  status = reference_port(port_handle, &port);
  if (!NT_SUCCESS(status))
    return status;
  status = cancel_message(port, &ca);
  ObDereferenceObject(port);
  return status;
}

NTSTATUS NTAPI NtAlpcDisconnectPort(HANDLE port_handle, ULONG flags)
{
    ALPC_PORT *port;
    NTSTATUS status = reference_port(port_handle, &port);
    if (!NT_SUCCESS(status))
        return status;
    shut_down(port);
    ObDereferenceObject(port);
    return STATUS_SUCCESS;
}

/* ------------------------------------------------------------------ information */

static NTSTATUS find_received(HANDLE port_handle, PVOID message, ALPC_PORT **port, ALPC_MESSAGE **out)
{
    ALPC_PORT_HEADER header;
    NTSTATUS status = read_caller(&header, message, sizeof(header));
    if (!NT_SUCCESS(status))
        return status;
    status = reference_port(port_handle, port);
    if (!NT_SUCCESS(status))
        return status;
    ALPC_MESSAGE *m = message_find(header.MessageId);
    if (!m || m->Receiver != PsCurrentProcess() || m->State != MSG_RECEIVED) {
        ObDereferenceObject(*port);
        return STATUS_ALPC_REPLY_MISMATCH;
    }
    *out = m;
    return STATUS_SUCCESS;
}

static NTSTATUS impersonate(HANDLE port_handle, PVOID message, BOOLEAN container)
{
    ALPC_PORT *port;
    ALPC_MESSAGE *m;
    NTSTATUS status = find_received(port_handle, message, &port, &m);
    if (!NT_SUCCESS(status))
        return status;
    PTOKEN token = m->Token;
    if (container && m->Process) {
        PEPROCESS sender;
        token = nullptr;
        if (NT_SUCCESS(PsLookupProcessByProcessId((HANDLE)m->Process, &sender))) {
            token = SepReferencePrimaryToken(sender);
            ObDereferenceObject(sender);
        }
    } else if (token) {
        ObReferenceObject(token);
    }
    /* measured: a client that allows anonymous impersonation only is refused outright. */
    if (!token)
        status = STATUS_CANNOT_IMPERSONATE;
    else if (!container && m->Level == SecurityAnonymous)
        status = STATUS_ACCESS_DENIED;
    if (NT_SUCCESS(status)) {
        ULONG level = container ? SecurityImpersonation : m->Level;
        PTOKEN copy = SepDuplicateForPipe(token, level, m->EffectiveOnly);
        status = copy ? SepImpersonateClient(PsCurrentThread(), copy, TRUE, m->EffectiveOnly, level)
                      : STATUS_INSUFFICIENT_RESOURCES;
        if (copy)
            ObDereferenceObject(copy);
    }
    if (token)
        ObDereferenceObject(token);
    ObDereferenceObject(port);
    return status;
}

NTSTATUS NTAPI NtAlpcImpersonateClientOfPort(HANDLE port_handle, PVOID message, PVOID flags)
{
    return impersonate(port_handle, message, FALSE);
}

NTSTATUS NTAPI NtAlpcImpersonateClientContainerOfPort(HANDLE port_handle, PVOID message, ULONG flags)
{
    return impersonate(port_handle, message, TRUE);
}

static NTSTATUS open_sender(PHANDLE handle, HANDLE port_handle, PVOID message, ACCESS_MASK access, BOOLEAN thread)
{
    ALPC_PORT *port;
    ALPC_MESSAGE *m;
    NTSTATUS status = find_received(port_handle, message, &port, &m);
    if (!NT_SUCCESS(status))
        return status;
    PVOID object = nullptr;
    status = thread ? PsLookupThreadByThreadId((HANDLE)m->Thread, (PETHREAD *)&object)
                    : PsLookupProcessByProcessId((HANDLE)m->Process, (PEPROCESS *)&object);
    ObDereferenceObject(port);
    if (!NT_SUCCESS(status))
        return STATUS_INVALID_CID;
    HANDLE h;
    status = ObOpenObjectByPointer(object, 0, nullptr, access, thread ? PsThreadTypeObject : PsProcessTypeObject, KernelMode, &h);
    ObDereferenceObject(object);
    if (NT_SUCCESS(status))
        status = ObStoreHandle(handle, h);
    return status;
}

NTSTATUS NTAPI NtAlpcOpenSenderProcess(PHANDLE handle, HANDLE port_handle, PVOID message, ULONG flags,
                                       ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    return open_sender(handle, port_handle, message, access, FALSE);
}

NTSTATUS NTAPI NtAlpcOpenSenderThread(PHANDLE handle, HANDLE port_handle, PVOID message, ULONG flags,
                                      ACCESS_MASK access, POBJECT_ATTRIBUTES attributes)
{
    return open_sender(handle, port_handle, message, access, TRUE);
}

/* AlpcMessageHandleInformation: a handle a message carried. */
static NTSTATUS take_handle(HANDLE port_handle, PVOID message, PVOID info,
                            ULONG length)
{
  struct {
    ULONG Index, Flags, Handle, ObjectType;
    ACCESS_MASK GrantedAccess;
  } hi;
  if (length < sizeof(hi))
    return STATUS_INFO_LENGTH_MISMATCH;

  ALPC_PORT_HEADER header;
  NTSTATUS status = read_caller(&header, message, sizeof(header));
  if (NT_SUCCESS(status))
    status = read_caller(&hi, info, sizeof(hi));
  if (!NT_SUCCESS(status))
    return status;

  ALPC_PORT *port;
  status = reference_port(port_handle, &port);
  if (!NT_SUCCESS(status))
    return status;

  ALPC_PENDING *p = hi.Index
    ? nullptr : unlink_pending(port, header.MessageId);
  if (!p) {
    ObDereferenceObject(port);
    return STATUS_NOT_FOUND;
  }

  HANDLE h;
  ObReferenceObject(p->Object);
  status = ObCreateHandle(PsCurrentProcess(), p->Object, p->Access, 0, &h);
  if (NT_SUCCESS(status)) {
    hi.Flags = 0;
    hi.Handle = (ULONG)(ULONG_PTR)h;
    hi.ObjectType = p->ObjectType;
    hi.GrantedAccess = p->Access;
    status = write_caller(info, &hi, sizeof(hi));
    if (!NT_SUCCESS(status))
      NtClose(h);
  }
  else {
    ObDereferenceObject(p->Object);
  }

  /* The receiver may ask again for one it did not get. */
  if (NT_SUCCESS(status))
    free_pending(p);
  else
    InsertHeadList(&port->Handles, &p->Links);
  ObDereferenceObject(port);
  return status;
}

NTSTATUS NTAPI NtAlpcQueryInformationMessage(HANDLE port_handle, PVOID message, ULONG klass, PVOID info, ULONG length,
                                             PULONG returned)
{
    if (klass == 3)
        return take_handle(port_handle, message, info, length);
    ALPC_PORT *port;
    ALPC_MESSAGE *m;
    NTSTATUS status = find_received(port_handle, message, &port, &m);
    if (!NT_SUCCESS(status))
        return status;
    switch (klass) {
    case 0: { /* the sid of the sender. */
        ULONG need = m->Token ? SepSidLength(m->Token->Groups[0].Sid) : 0;
        if (!need)
            status = STATUS_NOT_FOUND;
        else if (length < need)
            status = STATUS_BUFFER_TOO_SMALL;
        else
            status = write_caller(info, m->Token->Groups[0].Sid, need);
        if (returned && need)
            write_caller(returned, &need, sizeof(need));
        break;
    }
    case 1: { /* the modified id of the sender's token. */
        ULONG need = 8;
        status = length < need ? STATUS_BUFFER_TOO_SMALL : write_caller(info, &m->TokenIds[2], need);
        if (returned)
            write_caller(returned, &need, sizeof(need));
        break;
    }
    default:
        status = STATUS_INVALID_INFO_CLASS;
        break;
    }
    ObDereferenceObject(port);
    return status;
}

NTSTATUS NTAPI NtAlpcQueryInformation(HANDLE port_handle, ULONG klass, PVOID info, ULONG length, PULONG returned)
{
    ALPC_PORT *port;
    NTSTATUS status = reference_port(port_handle, &port);
    if (!NT_SUCCESS(status))
        return status;
    ULONG need = 0;
    switch (klass) {
    case 0: { /* AlpcBasicInformation. */
        struct {
            ULONG Flags, SequenceNo;
            PVOID PortContext;
        } basic = {(ULONG)port->Attributes.Flags | (port->Kind == ALPC_KIND_CONNECTION ? ALPC_PORFLG_CONNECTION : 0),
                   port->Sequence, port->Context};
        need = sizeof(basic);
        status = length < need ? STATUS_INFO_LENGTH_MISMATCH : write_caller(info, &basic, need);
        break;
    }
    case 3: { /* AlpcConnectedSIDInformation: who serves a client's port. */
        UCHAR sid[SEP_SID_MAX];
        ALPC_PORT *peer = port->Kind == ALPC_KIND_CLIENT ? port->Peer : nullptr;
        need = peer ? process_sid(peer->Owner, sid) : 0;
        if (!need)
            status = STATUS_INVALID_PARAMETER;
        else
            status = length < need ? STATUS_BUFFER_TOO_SMALL : write_caller(info, sid, need);
        break;
    }
    case 12: { /* AlpcServerSessionInformation. */
        ALPC_PORT *peer = port->Peer;
        PEPROCESS owner = peer ? peer->Owner : port->Owner;
        struct {
            ULONG SessionId, ProcessId;
        } session = {SepTokenSessionId(owner), (ULONG)(ULONG_PTR)owner->UniqueProcessId};
        need = sizeof(session);
        status = length < need ? STATUS_INFO_LENGTH_MISMATCH : write_caller(info, &session, need);
        break;
    }
    default:
        status = STATUS_INVALID_INFO_CLASS;
        break;
    }
    if (returned && need && NT_SUCCESS(status))
        write_caller(returned, &need, sizeof(need));
    ObDereferenceObject(port);
    return status;
}

enum {
  AlpcBasicInformation = 0,
  AlpcPortInformation = 1,
  AlpcAssociateCompletionPortInformation = 2,
  AlpcConnectedSIDInformation = 3,
  AlpcServerInformation = 4,
  AlpcMessageZoneInformation = 5,
  AlpcRegisterCompletionListInformation = 6,
  AlpcUnregisterCompletionListInformation = 7,
  AlpcAdjustCompletionListConcurrencyCountInformation = 8,
  AlpcRegisterCallbackInformation = 9,
  AlpcCompletionListRundownInformation = 10,
  AlpcWaitForPortReferences = 11,
  AlpcServerSessionInformation = 12,
};

typedef struct ALPC_COMPLETION_LIST_INFO {
  PVOID Buffer;
  ULONG Size;
  ULONG ConcurrencyCount;
  ULONG AttributeFlags;
} ALPC_COMPLETION_LIST_INFO;

typedef struct ALPC_COMPLETION_LIST_INFO32 {
  ULONG Buffer;
  ULONG Size;
  ULONG ConcurrencyCount;
  ULONG AttributeFlags;
} ALPC_COMPLETION_LIST_INFO32;

NTSTATUS NTAPI NtAlpcSetInformation(HANDLE port_handle, ULONG klass,
                                    PVOID info, ULONG length)
{
  if (!port_handle)
    return STATUS_INVALID_PARAMETER;

  if (!info &&
      klass != AlpcUnregisterCompletionListInformation &&
      klass != AlpcCompletionListRundownInformation &&
      klass != AlpcWaitForPortReferences)
    return STATUS_INVALID_PARAMETER;

  ALPC_PORT *port;
  NTSTATUS status = reference_port(port_handle, &port);
  if (!NT_SUCCESS(status))
    return status;

  switch (klass) {
    case AlpcBasicInformation:
    case AlpcConnectedSIDInformation:
    case AlpcServerInformation:
    case AlpcServerSessionInformation:
      status = STATUS_INVALID_PARAMETER;
      break;

    case AlpcPortInformation: {
      ALPC_PORT_ATTRIBUTES pa;
      if (length != sizeof(pa)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      status = read_caller(&pa, info, sizeof(pa));
      if (NT_SUCCESS(status))
        port->Attributes.Flags = pa.Flags;
      break;
    }

    case AlpcAssociateCompletionPortInformation: {
      struct {
        PVOID Key;
        HANDLE Port;
      } completion;

      if (length != sizeof(completion)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      status = read_caller(&completion, info, sizeof(completion));
      if (!NT_SUCCESS(status))
        break;

      if (!completion.Port) {
        if (!port->CompletionPort) {
          status = STATUS_INVALID_PARAMETER;
          break;
        }
        ObDereferenceObject(port->CompletionPort);
        port->CompletionPort = nullptr;
        port->CompletionKey = nullptr;
        status = STATUS_SUCCESS;
        break;
      }

      PVOID object = nullptr;
      status = ObReferenceHandle(completion.Port, IoCompletionObjectType,
                                 KeGetPreviousMode(), &object, nullptr);
      if (NT_SUCCESS(status) && port->CompletionPort) {
        ObDereferenceObject(object);
        status = STATUS_INVALID_PARAMETER;
      }
      else if (NT_SUCCESS(status)) {
        port->CompletionPort = object;
        port->CompletionKey = completion.Key;

        /* A post can yield, and what arrives from now on posts its own. */
        ULONG queued = 0;
        for (LIST_ENTRY *e = port->Queue.Flink;
             e != &port->Queue;
             e = e->Flink)
          queued++;

        ObReferenceObject(object);
        while (queued--)
          IopQueueCompletion(object, completion.Key, nullptr,
                             STATUS_SUCCESS, 0);
        ObDereferenceObject(object);
      }
      break;
    }

    case AlpcMessageZoneInformation:
      status = length == 0x10 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
      break;

    case AlpcRegisterCompletionListInformation: {
      if (port->Kind != ALPC_KIND_CONNECTION) {
        status = STATUS_INVALID_PARAMETER;
        break;
      }

      ULONG64 buffer = 0;
      ULONG size = 0;
      ULONG concurrency = 0;
      ULONG attr_flags = 0;

      if (length == sizeof(ALPC_COMPLETION_LIST_INFO)) {
        ALPC_COMPLETION_LIST_INFO cl;
        status = read_caller(&cl, info, sizeof(cl));
        if (!NT_SUCCESS(status))
          break;
        buffer = (ULONG64)(ULONG_PTR)cl.Buffer;
        size = cl.Size;
        concurrency = cl.ConcurrencyCount;
        attr_flags = cl.AttributeFlags;
      }
      else if (length == sizeof(ALPC_COMPLETION_LIST_INFO32)) {
        ALPC_COMPLETION_LIST_INFO32 cl32;
        status = read_caller(&cl32, info, sizeof(cl32));
        if (!NT_SUCCESS(status))
          break;
        buffer = cl32.Buffer;
        size = cl32.Size;
        concurrency = cl32.ConcurrencyCount;
        attr_flags = cl32.AttributeFlags;
      }
      else {
        status = STATUS_INVALID_PARAMETER;
        break;
      }

      if (!buffer || (buffer & (PAGE_SIZE - 1)) || (size & (PAGE_SIZE - 1)) ||
          size < 0x4000 || size > 0x40000000 || !concurrency ||
          (attr_flags & 0x55FFFFFFu)) {
        status = STATUS_INVALID_PARAMETER;
        break;
      }

      if (!port->CompletionPort) {
        status = STATUS_INVALID_PARAMETER;
        break;
      }

      /* rpcrt4 falls back to single-message receives when completion list
         registration is declined on a port. */
      status = STATUS_INVALID_PARAMETER;
      break;
    }

    case AlpcUnregisterCompletionListInformation:
      status = length == 0 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
      break;

    case AlpcAdjustCompletionListConcurrencyCountInformation: {
      ULONG count = 0;
      if (length != sizeof(count)) {
        status = STATUS_INVALID_PARAMETER;
        break;
      }
      status = read_caller(&count, info, sizeof(count));
      if (NT_SUCCESS(status)) {
        if (!count)
          status = STATUS_INVALID_PARAMETER;
        else
          port->CompletionListConcurrency = count;
      }
      break;
    }

    case AlpcRegisterCallbackInformation: {
      if (KeGetPreviousMode() != KernelMode) {
        status = STATUS_INVALID_PARAMETER;
        break;
      }
      PVOID callback = nullptr;
      if (length != sizeof(callback)) {
        status = STATUS_INFO_LENGTH_MISMATCH;
        break;
      }
      status = read_caller(&callback, info, sizeof(callback));
      if (NT_SUCCESS(status))
        port->CallbackObject = callback;
      break;
    }

    case AlpcCompletionListRundownInformation:
      status = STATUS_INVALID_PARAMETER;
      break;

    case AlpcWaitForPortReferences:
      status = length == 0 ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
      break;

    default:
      status = STATUS_INVALID_INFO_CLASS;
      break;
  }

  ObDereferenceObject(port);
  return status;
}

/* ------------------------------------------------------------- legacy lpc */

typedef struct LPC_PORT_VIEW {
  ULONG Length;
  ULONG Pad0;
  HANDLE SectionHandle;
  ULONG SectionOffset;
  ULONG Pad1;
  SIZE_T ViewSize;
  PVOID ViewBase;
  PVOID ViewRemoteBase;
} LPC_PORT_VIEW;
MIME_STATIC_ASSERT(sizeof(LPC_PORT_VIEW) == 0x30, "LPC_PORT_VIEW");

typedef struct LPC_REMOTE_PORT_VIEW {
  ULONG Length;
  ULONG Pad0;
  SIZE_T ViewSize;
  PVOID ViewBase;
} LPC_REMOTE_PORT_VIEW;
MIME_STATIC_ASSERT(sizeof(LPC_REMOTE_PORT_VIEW) == 0x18,
                   "LPC_REMOTE_PORT_VIEW");

typedef struct LPC_PORT_DATA_ENTRY {
  PVOID Base;
  ULONG Size;
  ULONG Pad;
} LPC_PORT_DATA_ENTRY;
MIME_STATIC_ASSERT(sizeof(LPC_PORT_DATA_ENTRY) == 0x10, "LPC_PORT_DATA_ENTRY");

typedef struct LPC_TERMINATE_PORT {
  LIST_ENTRY Links;
  HANDLE ThreadId;
  ALPC_PORT *Port;
} LPC_TERMINATE_PORT;

typedef struct LPC_PROCESS_PORT {
  LIST_ENTRY Links;
  HANDLE ProcessId;
  ALPC_PORT *ExceptionPort;
} LPC_PROCESS_PORT;

static LIST_ENTRY g_terminate_ports = {&g_terminate_ports, &g_terminate_ports};
static LIST_ENTRY g_process_ports = {&g_process_ports, &g_process_ports};

NTSTATUS NTAPI NtConnectPort(PHANDLE handle, PUNICODE_STRING name, PVOID qos,
                             PVOID client_view, PVOID server_view,
                             PULONG maximum, PVOID information,
                             PULONG information_length);

NTSTATUS NTAPI MmCopyVirtualMemory(PEPROCESS from_process, PVOID from,
                                   PEPROCESS to_process, PVOID to, SIZE_T size,
                                   KPROCESSOR_MODE mode, PSIZE_T copied);

static void lpc_cleanup_terminate_ports(ALPC_PORT *port)
{
  LIST_ENTRY *e = g_terminate_ports.Flink;
  while (e != &g_terminate_ports) {
    LPC_TERMINATE_PORT *entry = CONTAINING_RECORD(e, LPC_TERMINATE_PORT, Links);
    e = e->Flink;
    if (entry->Port == port) {
      RemoveEntryList(&entry->Links);
      ObDereferenceObject(entry->Port);
      ExFreePool(entry);
    }
  }
}

static NTSTATUS lpc_create_port(PHANDLE port_handle,
                                POBJECT_ATTRIBUTES object_attributes,
                                ULONG max_connection_info_length,
                                ULONG max_message_length,
                                ULONG max_pool_usage,
                                BOOLEAN waitable)
{
  if (!port_handle)
    return STATUS_INVALID_PARAMETER;
  if (max_connection_info_length > LPC_MAX_CONNECTION_INFO_LENGTH)
    return STATUS_INVALID_PARAMETER_3;
  if (max_message_length > LPC_MAX_MESSAGE_LENGTH)
    return STATUS_INVALID_PARAMETER_4;

  ALPC_PORT_ATTRIBUTES pa = {};
  pa.Flags = waitable ? ALPC_PORFLG_WAITABLE_PORT : 0;
  pa.MaxMessageLength = max_message_length
    ? max_message_length : LPC_MAX_MESSAGE_LENGTH;
  pa.MaxPoolUsage = max_pool_usage;

  OBJECT_ATTRIBUTES oa = {};
  UNICODE_STRING name = {};
  NTSTATUS status = STATUS_SUCCESS;
  if (object_attributes) {
    status = ObCaptureObjectAttributes(object_attributes, &oa, &name);
    if (!NT_SUCCESS(status))
      return status;
  }

  ALPC_PORT *port = nullptr;
  status = port_new(ALPC_KIND_CONNECTION, &pa,
                    object_attributes ? &oa : nullptr, &port);
  if (NT_SUCCESS(status)) {
    port->State = PORT_OPEN;
    HANDLE h = nullptr;
    status = object_attributes
      ? ObInsertObjectNamed(port, &oa, PORT_ALL_ACCESS,
                            KeGetPreviousMode(), &h)
      : ObInsertObject(port, PORT_ALL_ACCESS, 0, &h);
    if (NT_SUCCESS(status))
      status = ObStoreHandle(port_handle, h);
  }

  if (object_attributes)
    KiFreeCapturedString(&name);
  return status;
}

NTSTATUS NTAPI NtCreatePort(PHANDLE port_handle,
                            POBJECT_ATTRIBUTES object_attributes,
                            ULONG max_connection_info_length,
                            ULONG max_message_length,
                            ULONG max_pool_usage)
{
  return lpc_create_port(port_handle, object_attributes,
                         max_connection_info_length, max_message_length,
                         max_pool_usage, FALSE);
}

NTSTATUS NTAPI NtCreateWaitablePort(PHANDLE port_handle,
                                    POBJECT_ATTRIBUTES object_attributes,
                                    ULONG max_connection_info_length,
                                    ULONG max_message_length,
                                    ULONG max_pool_usage)
{
  return lpc_create_port(port_handle, object_attributes,
                         max_connection_info_length, max_message_length,
                         max_pool_usage, TRUE);
}

NTSTATUS NTAPI NtSecureConnectPort(PHANDLE port_handle,
                                   PUNICODE_STRING port_name,
                                   PVOID security_qos,
                                   PVOID client_view,
                                   PVOID required_server_sid,
                                   PVOID server_view,
                                   PULONG max_message_length,
                                   PVOID connection_information,
                                   PULONG connection_information_length)
{
  if (!port_handle || !port_name)
    return STATUS_INVALID_PARAMETER;

  ALPC_QOS qos = {};
  NTSTATUS status = STATUS_SUCCESS;
  if (security_qos) {
    status = read_caller(&qos, security_qos, sizeof(qos));
    if (!NT_SUCCESS(status))
      return status;
  }

  LPC_PORT_VIEW cv = {};
  if (client_view) {
    status = read_caller(&cv, client_view, sizeof(cv));
    if (!NT_SUCCESS(status))
      return status;
    if (cv.Length != sizeof(cv))
      return STATUS_INVALID_PARAMETER;
  }

  LPC_REMOTE_PORT_VIEW sv = {};
  if (server_view) {
    status = read_caller(&sv, server_view, sizeof(sv));
    if (!NT_SUCCESS(status))
      return status;
    if (sv.Length != sizeof(sv))
      return STATUS_INVALID_PARAMETER;
  }

  ULONG info_len = 0;
  PUCHAR data = nullptr;
  if (connection_information_length) {
    status = read_caller(&info_len, connection_information_length,
                         sizeof(info_len));
    if (!NT_SUCCESS(status))
      return status;
    if (info_len > 0x1000)
      return STATUS_INVALID_PARAMETER;
    if (info_len) {
      if (!connection_information)
        return STATUS_INVALID_PARAMETER;
      data = ExAllocatePool2(POOL_FLAG_NON_PAGED, info_len, TAG_ALPC);
      if (!data)
        return STATUS_INSUFFICIENT_RESOURCES;
      status = read_caller(data, connection_information, info_len);
      if (!NT_SUCCESS(status)) {
        ExFreePool(data);
        return status;
      }
    }
  }

  UCHAR wanted_sid[SEP_SID_MAX];
  if (required_server_sid) {
    UCHAR head[2];
    status = read_caller(head, required_server_sid, 2);
    if (NT_SUCCESS(status) && head[1] > 15)
      status = STATUS_INVALID_SID;
    if (NT_SUCCESS(status))
      status = read_caller(wanted_sid, required_server_sid,
                           8 + 4 * (SIZE_T)head[1]);
    if (!NT_SUCCESS(status)) {
      if (data)
        ExFreePool(data);
      return status;
    }
  }

  UNICODE_STRING name = {};
  status = KiCaptureUnicodeString(&name, port_name);
  if (!NT_SUCCESS(status)) {
    if (data)
      ExFreePool(data);
    return status;
  }

  ALPC_PORT *server_port = nullptr;
  status = ObReferenceObjectByName(&name, OBJ_CASE_INSENSITIVE, nullptr, 0,
                                   ExAlpcPortType, KernelMode, nullptr,
                                   (PVOID *)&server_port);
  KiFreeCapturedString(&name);
  if (!NT_SUCCESS(status)) {
    if (data)
      ExFreePool(data);
    return status;
  }

  if (server_port->Kind == ALPC_KIND_CSR) {
    if (data)
      ExFreePool(data);
    if (required_server_sid) {
      if (!server_sid_matches(PsInitialSystemProcess, wanted_sid)) {
        ObDereferenceObject(server_port);
        return STATUS_SERVER_SID_MISMATCH;
      }
    }
    ObDereferenceObject(server_port);
    return NtConnectPort(port_handle, port_name, security_qos, client_view,
                         server_view, max_message_length,
                         connection_information, connection_information_length);
  }

  if (server_port->Kind != ALPC_KIND_CONNECTION ||
      server_port->State != PORT_OPEN) {
    if (data)
      ExFreePool(data);
    ObDereferenceObject(server_port);
    return STATUS_OBJECT_NAME_NOT_FOUND;
  }

  ACCESS_MASK granted = 0;
  status = ObCheckOpenAccess(server_port, PORT_CONNECT, KeGetPreviousMode(),
                             &granted);
  if (NT_SUCCESS(status) && required_server_sid) {
    if (!server_sid_matches(server_port->Owner, wanted_sid))
      status = STATUS_SERVER_SID_MISMATCH;
  }

  PSECTION client_section = nullptr;
  PVOID client_base = nullptr;
  SIZE_T client_view_size = 0;
  if (NT_SUCCESS(status) && client_view) {
    status = ObReferenceHandleFor(cv.SectionHandle,
                                  SECTION_MAP_READ | SECTION_MAP_WRITE,
                                  MmSectionType, KeGetPreviousMode(),
                                  &client_section);
    if (NT_SUCCESS(status)) {
      client_view_size = cv.ViewSize;
      status = MiMapViewOfSection(client_section, PsCurrentProcess(),
                                  &client_base, cv.SectionOffset,
                                  &client_view_size, PAGE_READWRITE, 0);
      if (!NT_SUCCESS(status)) {
        ObDereferenceObject(client_section);
        client_section = nullptr;
      }
    }
  }

  ALPC_PORT_ATTRIBUTES pa = {};
  pa.SecurityQos = qos;
  pa.MaxMessageLength = server_port->Attributes.MaxMessageLength;
  if (server_port->Attributes.Flags & ALPC_PORFLG_WAITABLE_PORT)
    pa.Flags |= ALPC_PORFLG_WAITABLE_PORT;

  ALPC_PORT *client = nullptr;
  ALPC_PORT *server = nullptr;
  if (NT_SUCCESS(status))
    status = port_new(ALPC_KIND_CLIENT, &pa, nullptr, &client);
  if (NT_SUCCESS(status)) {
    status = port_new(ALPC_KIND_SERVER, &pa, nullptr, &server);
    if (!NT_SUCCESS(status))
      ObDereferenceObject(client);
  }

  ALPC_MESSAGE *request = NT_SUCCESS(status) ? message_new() : nullptr;
  if (NT_SUCCESS(status) && !request) {
    ObDereferenceObject(client);
    ObDereferenceObject(server);
    status = STATUS_INSUFFICIENT_RESOURCES;
  }

  if (!NT_SUCCESS(status)) {
    if (client_base)
      MiUnmapViewOfSection(PsCurrentProcess(), client_base);
    if (client_section)
      ObDereferenceObject(client_section);
    if (data)
      ExFreePool(data);
    ObDereferenceObject(server_port);
    return status;
  }

  client->CloseCallbackId = server->CloseCallbackId = g_callback_id++;
  client->State = server->State = PORT_CONNECTING;
  client->Connection = server_port;
  ObReferenceObject(server_port);
  server->Connection = server_port;
  ObReferenceObject(server_port);

  request->Type = LPC_CONNECTION_REQUEST | LPC_CONTINUATION_REQUIRED;
  request->DataLength = info_len;
  request->Data = data;
  request->Process = (ULONG64)PsCurrentProcess()->UniqueProcessId;
  request->Thread = (ULONG64)PsCurrentThread()->Cid.UniqueThread;
  request->Client = client;
  request->Server = server;
  request->Waiting = TRUE;
  request->ClientViewSection = client_section;
  request->ClientViewOffset = cv.SectionOffset;
  request->ClientViewSize = client_view_size;

  PTOKEN token = sender_token();
  token_ids(token, request->TokenIds);
  request->Token = token;
  request->Level = qos.ImpersonationLevel;
  request->EffectiveOnly = qos.EffectiveOnly;
  request->TellToken = TRUE;

  /* The listener may have closed while the request was made. */
  if (server_port->State != PORT_OPEN) {
    message_free(request);
    if (client_base)
      MiUnmapViewOfSection(PsCurrentProcess(), client_base);
    ObDereferenceObject(server_port);
    return STATUS_PORT_CONNECTION_REFUSED;
  }

  ULONG max_msg = (ULONG)server_port->Attributes.MaxMessageLength;
  enqueue(server_port, request);
  ObDereferenceObject(server_port);

  status = KeWaitForSingleObject(&request->Done, UserRequest, UserMode,
                                 FALSE, nullptr);
  if (status != STATUS_WAIT_0 && request->State != MSG_DONE) {
    PVOID server_base = request->ServerViewClientBase;
    request->ServerViewClientBase = nullptr;
    leave(request);
    if (client_base)
      MiUnmapViewOfSection(PsCurrentProcess(), client_base);
    if (server_base)
      MiUnmapViewOfSection(PsCurrentProcess(), server_base);
    return status;
  }

  status = request->Status;
  HANDLE h = nullptr;
  if (NT_SUCCESS(status)) {
    ObReferenceObject(client);
    status = ObInsertObject(client, PORT_ALL_ACCESS, 0, &h);
    if (!NT_SUCCESS(status)) {
      h = nullptr;
      disconnect(client);
    }
  }

  if (NT_SUCCESS(status)) {
    client->Context = h;
    if (client_view) {
      cv.ViewBase = client_base;
      cv.ViewSize = client_view_size;
      cv.ViewRemoteBase = request->ClientViewRemoteBase;
      status = write_caller(client_view, &cv, sizeof(cv));
    }
    if (NT_SUCCESS(status) && server_view && request->ServerViewClientBase) {
      sv.ViewBase = request->ServerViewClientBase;
      sv.ViewSize = request->ServerViewSize;
      status = write_caller(server_view, &sv, sizeof(sv));
    }
    if (NT_SUCCESS(status) && max_message_length)
      status = write_caller(max_message_length, &max_msg, sizeof(max_msg));
    if (NT_SUCCESS(status) && connection_information_length) {
      /* AlpcpReceiveLegacyConnectionReply cuts the reply to the room. */
      const ALPC_MESSAGE *reply = request->Reply;
      ULONG copied = reply->DataLength < info_len
        ? reply->DataLength : info_len;
      status = write_caller(connection_information, reply->Data, copied);
      if (NT_SUCCESS(status))
        status = write_caller(connection_information_length, &copied,
                              sizeof(copied));
    }

    /* The handle is told last, so that a failure closes the connection. */
    if (NT_SUCCESS(status))
      status = ObStoreHandle(port_handle, h);
    else
      NtClose(h);
  }

  if (!NT_SUCCESS(status)) {
    if (client_base)
      MiUnmapViewOfSection(PsCurrentProcess(), client_base);
    drop_server_view(request);
  }
  message_free(request);
  return status;
}

static NTSTATUS receive_lpc(ALPC_PORT *port, PVOID *port_context,
                            PVOID receive_message, PLARGE_INTEGER timeout)
{
  ALPC_PORT *queue = port->Kind == ALPC_KIND_SERVER ? port->Connection : port;
  if (!queue)
    return STATUS_INVALID_PARAMETER;

  NTSTATUS status = probe_write(receive_message, sizeof(ALPC_PORT_HEADER));
  if (NT_SUCCESS(status))
    status = await_message(port, queue, 0, timeout);
  if (status != STATUS_SUCCESS)
    return status;

  return take_message(port, queue, 0, receive_message, nullptr, port_context);
}

static NTSTATUS lpc_reply_message(ALPC_PORT *port, PVOID reply_message)
{
  ALPC_PORT_HEADER header = {};
  NTSTATUS status = read_caller(&header, reply_message, sizeof(header));
  if (!NT_SUCCESS(status))
    return status;
  if (header.TotalLength < sizeof(header) + header.DataLength)
    return STATUS_INVALID_PARAMETER;
  if (header.DataLength > port->Attributes.MaxMessageLength)
    return STATUS_PORT_MESSAGE_TOO_LONG;

  PUCHAR data = nullptr;
  if (header.DataLength) {
    data = ExAllocatePool2(POOL_FLAG_NON_PAGED, header.DataLength, TAG_ALPC);
    if (!data)
      return STATUS_INSUFFICIENT_RESOURCES;
    status = read_caller(data, (PUCHAR)reply_message + sizeof(header),
                         header.DataLength);
    if (!NT_SUCCESS(status)) {
      ExFreePool(data);
      return status;
    }
  }

  status = reply_to(port, &header, data, nullptr, FALSE);
  if (!NT_SUCCESS(status) && data)
    ExFreePool(data);
  if (status == STATUS_ALPC_REPLY_MISMATCH)
    status = STATUS_REPLY_MESSAGE_MISMATCH;
  return status;
}

static NTSTATUS lpc_send_message(ALPC_PORT *port, PVOID request_message,
                                 PVOID reply_message, BOOLEAN wait_reply)
{
  ALPC_PORT_HEADER header = {};
  NTSTATUS status = read_caller(&header, request_message, sizeof(header));
  if (NT_SUCCESS(status) && wait_reply)
    status = probe_write(reply_message, sizeof(header));
  if (!NT_SUCCESS(status))
    return status;
  if (header.TotalLength < sizeof(header) + header.DataLength)
    return STATUS_INVALID_PARAMETER;
  if (header.DataLength > port->Attributes.MaxMessageLength)
    return STATUS_PORT_MESSAGE_TOO_LONG;

  PUCHAR data = nullptr;
  if (header.DataLength) {
    data = ExAllocatePool2(POOL_FLAG_NON_PAGED, header.DataLength, TAG_ALPC);
    if (!data)
      return STATUS_INSUFFICIENT_RESOURCES;
    status = read_caller(data, (PUCHAR)request_message + sizeof(header),
                         header.DataLength);
    if (!NT_SUCCESS(status)) {
      ExFreePool(data);
      return status;
    }
  }

  BOOLEAN self_send = port->Kind == ALPC_KIND_CONNECTION;
  ALPC_PORT *peer = self_send ? port : port->Peer;
  if (!self_send &&
      ((port->Kind != ALPC_KIND_CLIENT && port->Kind != ALPC_KIND_SERVER) ||
       port->State != PORT_CONNECTED || !peer)) {
    if (data)
      ExFreePool(data);
    return STATUS_PORT_DISCONNECTED;
  }

  ObReferenceObject(peer);
  ALPC_MESSAGE *m = message_new();
  if (!m) {
    if (data)
      ExFreePool(data);
    ObDereferenceObject(peer);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  m->Data = data;
  m->DataLength = header.DataLength;
  m->DataInfoOffset = header.DataInfoOffset;
  m->Type = wait_reply ? (LPC_REQUEST | LPC_CONTINUATION_REQUIRED)
                       : LPC_DATAGRAM;
  m->Type |= header.Type & LPC_NO_IMPERSONATE;
  m->Process = (ULONG64)PsCurrentProcess()->UniqueProcessId;
  m->Thread = (ULONG64)PsCurrentThread()->Cid.UniqueThread;

  PTOKEN token = sender_token();
  token_ids(token, m->TokenIds);
  m->Token = token;
  m->Level = port->Attributes.SecurityQos.ImpersonationLevel;
  m->EffectiveOnly = port->Attributes.SecurityQos.EffectiveOnly;
  m->Waiting = wait_reply;

  BOOLEAN sent = send_message(port, peer, m);
  ObDereferenceObject(peer);
  if (!sent) {
    message_free(m);
    return STATUS_PORT_DISCONNECTED;
  }
  if (!wait_reply)
    return STATUS_SUCCESS;

  status = KeWaitForSingleObject(&m->Done, UserRequest, UserMode,
                                 FALSE, nullptr);
  if (status != STATUS_WAIT_0 && m->State != MSG_DONE) {
    leave(m);
    return status;
  }

  status = m->Status;
  if (NT_SUCCESS(status) && m->Reply)
    status = receive_reply(port, m, 0, reply_message, nullptr, (SIZE_T)-1,
                           nullptr);
  message_free(m);
  return status;
}

NTSTATUS NTAPI NtReplyWaitReceivePortEx(HANDLE port_handle,
                                        PVOID *port_context,
                                        PVOID reply_message,
                                        PVOID receive_message,
                                        PLARGE_INTEGER timeout)
{
  if (!receive_message)
    return STATUS_INVALID_PARAMETER;

  LARGE_INTEGER wait = {};
  if (timeout && !NT_SUCCESS(read_caller(&wait, timeout, sizeof(wait))))
    return STATUS_ACCESS_VIOLATION;

  ALPC_PORT *port;
  NTSTATUS status = reference_port(port_handle, &port);
  if (!NT_SUCCESS(status))
    return status;

  if (reply_message) {
    status = lpc_reply_message(port, reply_message);
    if (!NT_SUCCESS(status)) {
      ObDereferenceObject(port);
      return status;
    }
  }

  status = receive_lpc(port, port_context, receive_message,
                       timeout ? &wait : nullptr);
  ObDereferenceObject(port);
  return status;
}

NTSTATUS NTAPI NtReplyWaitReceivePort(HANDLE port_handle,
                                      PVOID *port_context,
                                      PVOID reply_message,
                                      PVOID receive_message)
{
  return NtReplyWaitReceivePortEx(port_handle, port_context, reply_message,
                                  receive_message, nullptr);
}

NTSTATUS NTAPI NtListenPort(HANDLE port_handle, PVOID connection_request)
{
  if (!connection_request)
    return STATUS_INVALID_PARAMETER;

  for (;;) {
    NTSTATUS status = NtReplyWaitReceivePort(port_handle, nullptr, nullptr,
                                             connection_request);
    if (!NT_SUCCESS(status))
      return status;

    ALPC_PORT_HEADER header = {};
    status = read_caller(&header, connection_request, sizeof(header));
    if (!NT_SUCCESS(status))
      return status;

    if ((header.Type & 0xFF) == LPC_CONNECTION_REQUEST)
      return STATUS_SUCCESS;
  }
}

/* The server's section in both processes. What is mapped here is told. */
static NTSTATUS map_server_view(ALPC_MESSAGE *request, PVOID server_view,
                                PVOID *base)
{
  LPC_PORT_VIEW sv = {};
  NTSTATUS status = read_caller(&sv, server_view, sizeof(sv));
  if (NT_SUCCESS(status) && sv.Length != sizeof(sv))
    status = STATUS_INVALID_PARAMETER;
  PSECTION section = nullptr;
  if (NT_SUCCESS(status))
    status = ObReferenceHandleFor(sv.SectionHandle,
                                  SECTION_MAP_READ | SECTION_MAP_WRITE,
                                  MmSectionType, KeGetPreviousMode(),
                                  &section);
  if (!NT_SUCCESS(status))
    return status;

  PVOID local = nullptr;
  PVOID remote = nullptr;
  SIZE_T local_size = sv.ViewSize;
  SIZE_T remote_size = sv.ViewSize;
  status = MiMapViewOfSection(section, PsCurrentProcess(), &local,
                              sv.SectionOffset, &local_size,
                              PAGE_READWRITE, 0);
  if (NT_SUCCESS(status)) {
    *base = local;
    status = MiMapViewOfSection(section, request->Client->Owner, &remote,
                                sv.SectionOffset, &remote_size,
                                PAGE_READWRITE, 0);
  }
  ObDereferenceObject(section);
  if (!NT_SUCCESS(status))
    return status;

  request->ServerViewClientBase = remote;
  request->ServerViewSize = remote_size;
  sv.ViewBase = local;
  sv.ViewSize = local_size;
  sv.ViewRemoteBase = remote;
  return write_caller(server_view, &sv, sizeof(sv));
}

/* The client's section in the server. */
static NTSTATUS map_client_view(ALPC_MESSAGE *request, PVOID client_view,
                                PVOID *base)
{
  LPC_REMOTE_PORT_VIEW cv = {};
  NTSTATUS status = read_caller(&cv, client_view, sizeof(cv));
  if (NT_SUCCESS(status) && cv.Length != sizeof(cv))
    status = STATUS_INVALID_PARAMETER;
  if (!NT_SUCCESS(status) || !request->ClientViewSection)
    return status;

  PVOID mapped = nullptr;
  SIZE_T size = request->ClientViewSize;
  status = MiMapViewOfSection(request->ClientViewSection, PsCurrentProcess(),
                              &mapped, request->ClientViewOffset, &size,
                              PAGE_READWRITE, 0);
  if (!NT_SUCCESS(status))
    return status;

  *base = mapped;
  request->ClientViewRemoteBase = mapped;
  cv.ViewBase = mapped;
  cv.ViewSize = size;
  return write_caller(client_view, &cv, sizeof(cv));
}

NTSTATUS NTAPI NtAcceptConnectPort(PHANDLE port_handle,
                                   PVOID port_context,
                                   PVOID connection_request,
                                   BOOLEAN accept_connection,
                                   PVOID server_view,
                                   PVOID client_view)
{
  if (!connection_request || (accept_connection && !port_handle))
    return STATUS_INVALID_PARAMETER;

  ALPC_PORT_HEADER header = {};
  NTSTATUS status = read_caller(&header, connection_request, sizeof(header));
  if (!NT_SUCCESS(status))
    return status;
  if (header.TotalLength < sizeof(header) + header.DataLength)
    return STATUS_INVALID_PARAMETER;

  ALPC_MESSAGE *reply = notice_new(LPC_CONNECTION_REPLY, header.DataLength);
  if (!reply)
    return STATUS_INSUFFICIENT_RESOURCES;
  status = read_caller(reply->Data,
                       (PUCHAR)connection_request + sizeof(header),
                       header.DataLength);
  if (!NT_SUCCESS(status)) {
    message_free(reply);
    return status;
  }

  ALPC_MESSAGE *request = message_find(header.MessageId);
  if (!can_accept(request) || request->Receiver != PsCurrentProcess()) {
    message_free(reply);
    return STATUS_REPLY_MESSAGE_MISMATCH;
  }

  reply->Process = (ULONG64)PsCurrentProcess()->UniqueProcessId;
  reply->Thread = (ULONG64)PsCurrentThread()->Cid.UniqueThread;
  request->Reply = reply;
  request->Accepting = TRUE;
  if (!accept_connection || !request->Waiting) {
    complete(request, STATUS_PORT_CONNECTION_REFUSED);
    return accept_connection ? STATUS_PORT_DISCONNECTED : STATUS_SUCCESS;
  }

  ALPC_PORT *server = request->Server;
  ObReferenceObject(server);
  server->PendingConnect = request;
  server->Context = port_context;
  server->Attributes = request->Queue->Attributes;
  if (!server->Attributes.MaxMessageLength)
    server->Attributes.MaxMessageLength = LPC_MAX_MESSAGE_LENGTH;

  PVOID server_base = nullptr;
  PVOID client_base = nullptr;
  if (server_view)
    status = map_server_view(request, server_view, &server_base);
  if (NT_SUCCESS(status) && client_view)
    status = map_client_view(request, client_view, &client_base);
  if (NT_SUCCESS(status)) {
    join_ports(request->Client, server);
    status = open_server(port_handle, server, FALSE);
  }

  if (!NT_SUCCESS(status)) {
    /* The close of a handle that was not told refused the client already. */
    if (server->PendingConnect) {
      server->PendingConnect = nullptr;
      refuse(request);
    }
    if (server_base)
      MiUnmapViewOfSection(PsCurrentProcess(), server_base);
    if (client_base)
      MiUnmapViewOfSection(PsCurrentProcess(), client_base);
  }
  ObDereferenceObject(server);
  return status;
}

NTSTATUS NTAPI NtCompleteConnectPort(HANDLE port_handle)
{
  ALPC_PORT *port;
  NTSTATUS status = reference_port(port_handle, &port);
  if (!NT_SUCCESS(status))
    return status;

  if (port->Kind != ALPC_KIND_SERVER || !port->PendingConnect) {
    ObDereferenceObject(port);
    return STATUS_INVALID_PORT_HANDLE;
  }

  ALPC_MESSAGE *request = port->PendingConnect;
  port->PendingConnect = nullptr;

  port->State = PORT_CONNECTED;
  if (port->Peer) {
    port->Peer->State = PORT_CONNECTED;
    port->Peer->Sequence = 1;
  }

  /* A client that left meanwhile closes its end. */
  if (!request->Waiting) {
    drop_server_view(request);
    disconnect(request->Client);
  }
  complete(request, STATUS_SUCCESS);
  ObDereferenceObject(port);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtRequestPort(HANDLE port_handle, PVOID request_message)
{
  if (!request_message)
    return STATUS_INVALID_PARAMETER;

  ALPC_PORT *port;
  NTSTATUS status = reference_port(port_handle, &port);
  if (!NT_SUCCESS(status))
    return status;

  status = lpc_send_message(port, request_message, nullptr, FALSE);
  ObDereferenceObject(port);
  return status;
}

NTSTATUS NTAPI NtRequestWaitReplyPort(HANDLE port_handle,
                                      PVOID request_message,
                                      PVOID reply_message)
{
  if (!request_message || !reply_message)
    return STATUS_INVALID_PARAMETER;

  ALPC_PORT *port;
  NTSTATUS status = reference_port(port_handle, &port);
  if (!NT_SUCCESS(status))
    return status;

  status = lpc_send_message(port, request_message, reply_message, TRUE);
  ObDereferenceObject(port);
  return status;
}

NTSTATUS NTAPI NtReplyPort(HANDLE port_handle, PVOID reply_message)
{
  if (!reply_message)
    return STATUS_INVALID_PARAMETER;

  ALPC_PORT *port;
  NTSTATUS status = reference_port(port_handle, &port);
  if (!NT_SUCCESS(status))
    return status;

  status = lpc_reply_message(port, reply_message);
  ObDereferenceObject(port);
  return status;
}

NTSTATUS NTAPI NtReplyWaitReplyPort(HANDLE port_handle, PVOID reply_message)
{
  if (!reply_message)
    return STATUS_INVALID_PARAMETER;

  ALPC_PORT *port;
  NTSTATUS status = reference_port(port_handle, &port);
  if (!NT_SUCCESS(status))
    return status;

  status = lpc_reply_message(port, reply_message);
  if (NT_SUCCESS(status))
    status = receive_lpc(port, nullptr, reply_message, nullptr);

  ObDereferenceObject(port);
  return status;
}

static NTSTATUS lpc_transfer_request_data(HANDLE port_handle, PVOID message,
                                          ULONG data_entry_index, PVOID buffer,
                                          SIZE_T buffer_size,
                                          PSIZE_T bytes_transferred,
                                          BOOLEAN write)
{
  if (!message || (!buffer && buffer_size))
    return STATUS_INVALID_PARAMETER;

  ALPC_PORT_HEADER header = {};
  NTSTATUS status = read_caller(&header, message, sizeof(header));
  if (!NT_SUCCESS(status))
    return status;

  ALPC_PORT *port = nullptr;
  ALPC_MESSAGE *m = nullptr;
  status = find_received(port_handle, message, &port, &m);
  if (!NT_SUCCESS(status))
    return status;

  USHORT info_offset = m->DataInfoOffset
    ? m->DataInfoOffset : header.DataInfoOffset;
  if (info_offset < sizeof(ALPC_PORT_HEADER) ||
      (ULONG)info_offset + 8 > sizeof(ALPC_PORT_HEADER) + m->DataLength) {
    ObDereferenceObject(port);
    return STATUS_INVALID_PARAMETER;
  }

  ULONG off = info_offset - (ULONG)sizeof(ALPC_PORT_HEADER);
  ULONG count = 0;
  memcpy(&count, m->Data + off, sizeof(count));

  SIZE_T entry_off = (SIZE_T)off + 8 +
    (SIZE_T)data_entry_index * sizeof(LPC_PORT_DATA_ENTRY);
  if (data_entry_index >= count ||
      entry_off > m->DataLength ||
      m->DataLength - entry_off < sizeof(LPC_PORT_DATA_ENTRY)) {
    ObDereferenceObject(port);
    return STATUS_INVALID_PARAMETER;
  }

  LPC_PORT_DATA_ENTRY entry = {};
  memcpy(&entry, m->Data + entry_off, sizeof(entry));

  PEPROCESS sender = nullptr;
  status = PsLookupProcessByProcessId((HANDLE)m->Process, &sender);
  ObDereferenceObject(port);
  if (!NT_SUCCESS(status))
    return STATUS_INVALID_CID;

  SIZE_T to_copy = buffer_size < entry.Size ? buffer_size : entry.Size;
  SIZE_T copied = 0;
  if (to_copy) {
    status = write
      ? MmCopyVirtualMemory(PsCurrentProcess(), buffer, sender, entry.Base,
                            to_copy, KeGetPreviousMode(), &copied)
      : MmCopyVirtualMemory(sender, entry.Base, PsCurrentProcess(), buffer,
                            to_copy, KeGetPreviousMode(), &copied);
  }
  ObDereferenceObject(sender);

  if (NT_SUCCESS(status) && bytes_transferred)
    status = write_caller(bytes_transferred, &copied, sizeof(copied));

  return status;
}

NTSTATUS NTAPI NtReadRequestData(HANDLE port_handle, PVOID message,
                                 ULONG data_entry_index, PVOID buffer,
                                 SIZE_T buffer_size,
                                 PSIZE_T number_of_bytes_read)
{
  return lpc_transfer_request_data(port_handle, message, data_entry_index,
                                   buffer, buffer_size, number_of_bytes_read,
                                   FALSE);
}

NTSTATUS NTAPI NtWriteRequestData(HANDLE port_handle, PVOID message,
                                  ULONG data_entry_index, PVOID buffer,
                                  SIZE_T buffer_size,
                                  PSIZE_T number_of_bytes_written)
{
  return lpc_transfer_request_data(port_handle, message, data_entry_index,
                                   buffer, buffer_size,
                                   number_of_bytes_written, TRUE);
}

NTSTATUS NTAPI NtImpersonateClientOfPort(HANDLE port_handle, PVOID message)
{
  return impersonate(port_handle, message, FALSE);
}

NTSTATUS NTAPI NtQueryInformationPort(HANDLE port_handle,
                                      ULONG port_information_class,
                                      PVOID port_information,
                                      ULONG length,
                                      PULONG return_length)
{
  if (!port_handle)
    return STATUS_INVALID_INFO_CLASS;

  PVOID port = nullptr;
  NTSTATUS status = ObReferenceHandle(port_handle, ExAlpcPortType,
                                      KeGetPreviousMode(), &port, nullptr);
  if (!NT_SUCCESS(status))
    return status;

  if (return_length) {
    ULONG zero = 0;
    status = write_caller(return_length, &zero, sizeof(zero));
  }

  ObDereferenceObject(port);
  return status;
}

NTSTATUS NTAPI NtQueryPortInformationProcess(void)
{
  HANDLE pid = PsCurrentProcess()->UniqueProcessId;
  for (LIST_ENTRY *e = g_process_ports.Flink;
       e != &g_process_ports;
       e = e->Flink) {
    LPC_PROCESS_PORT *p = CONTAINING_RECORD(e, LPC_PROCESS_PORT, Links);
    if (p->ProcessId == pid && p->ExceptionPort)
      return (NTSTATUS)TRUE;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI NtRegisterThreadTerminatePort(HANDLE port_handle)
{
  ALPC_PORT *port;
  NTSTATUS status = reference_port(port_handle, &port);
  if (!NT_SUCCESS(status))
    return status;

  LPC_TERMINATE_PORT *entry = ExAllocatePool2(POOL_FLAG_NON_PAGED,
                                              sizeof(*entry), TAG_ALPC);
  if (!entry) {
    ObDereferenceObject(port);
    return STATUS_INSUFFICIENT_RESOURCES;
  }

  entry->ThreadId = PsCurrentThread()->Cid.UniqueThread;
  entry->Port = port;
  InsertTailList(&g_terminate_ports, &entry->Links);
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI ZwSecureConnectPort(
    PHANDLE port_handle, PUNICODE_STRING port_name, PVOID security_qos,
    PVOID client_view, PVOID required_server_sid, PVOID server_view,
    PULONG max_message_length, PVOID connection_information,
    PULONG connection_information_length)
{
  PKTHREAD t = KiCurrentThread();
  KPROCESSOR_MODE saved = t->PreviousMode;
  t->PreviousMode = KernelMode;
  NTSTATUS status = NtSecureConnectPort(
      port_handle, port_name, security_qos, client_view, required_server_sid,
      server_view, max_message_length, connection_information,
      connection_information_length);
  t->PreviousMode = saved;
  return status;
}

NTSTATUS NTAPI LpcRequestPort(PVOID port_object, PVOID request_message)
{
  if (!port_object || !request_message)
    return STATUS_INVALID_PARAMETER;
  HANDLE h = nullptr;
  NTSTATUS status = ObOpenObjectByPointer(port_object, OBJ_KERNEL_HANDLE,
                                          nullptr, PORT_ALL_ACCESS,
                                          ExAlpcPortType, KernelMode, &h);
  if (!NT_SUCCESS(status))
    return status;
  PKTHREAD t = KiCurrentThread();
  KPROCESSOR_MODE saved = t->PreviousMode;
  t->PreviousMode = KernelMode;
  status = NtRequestPort(h, request_message);
  t->PreviousMode = saved;
  ZwClose(h);
  return status;
}

ULONG NTAPI AlpcGetHeaderSize(ULONG flags)
{
  return attributes_size(flags, FALSE);
}

NTSTATUS NTAPI LpcRequestWaitReplyPort(PVOID port_object, PVOID request_message,
                                       PVOID reply_message)
{
  if (!port_object || !request_message || !reply_message)
    return STATUS_INVALID_PARAMETER;
  HANDLE h = nullptr;
  NTSTATUS status = ObOpenObjectByPointer(port_object, OBJ_KERNEL_HANDLE,
                                          nullptr, PORT_ALL_ACCESS,
                                          ExAlpcPortType, KernelMode, &h);
  if (!NT_SUCCESS(status))
    return status;
  PKTHREAD t = KiCurrentThread();
  KPROCESSOR_MODE saved = t->PreviousMode;
  t->PreviousMode = KernelMode;
  status = NtRequestWaitReplyPort(h, request_message, reply_message);
  t->PreviousMode = saved;
  ZwClose(h);
  return status;
}

NTSTATUS NTAPI LpcRequestWaitReplyPortEx(PVOID port_object,
                                         PVOID request_message,
                                         PVOID reply_message)
{
  return LpcRequestWaitReplyPort(port_object, request_message, reply_message);
}

NTSTATUS NTAPI LpcReplyWaitReplyPort(PVOID port_object, PVOID reply_message)
{
  if (!port_object || !reply_message)
    return STATUS_INVALID_PARAMETER;
  HANDLE h = nullptr;
  NTSTATUS status = ObOpenObjectByPointer(port_object, OBJ_KERNEL_HANDLE,
                                          nullptr, PORT_ALL_ACCESS,
                                          ExAlpcPortType, KernelMode, &h);
  if (!NT_SUCCESS(status))
    return status;
  PKTHREAD t = KiCurrentThread();
  KPROCESSOR_MODE saved = t->PreviousMode;
  t->PreviousMode = KernelMode;
  status = NtReplyWaitReplyPort(h, reply_message);
  t->PreviousMode = saved;
  ZwClose(h);
  return status;
}

NTSTATUS NTAPI LpcSendWaitReceivePort(PVOID port_object, PVOID send_message,
                                      PVOID receive_message, PVOID reserved)
{
  (void)reserved;
  if (!port_object)
    return STATUS_INVALID_PARAMETER;
  HANDLE h = nullptr;
  NTSTATUS status = ObOpenObjectByPointer(port_object, OBJ_KERNEL_HANDLE,
                                          nullptr, PORT_ALL_ACCESS,
                                          ExAlpcPortType, KernelMode, &h);
  if (!NT_SUCCESS(status))
    return status;
  PKTHREAD t = KiCurrentThread();
  KPROCESSOR_MODE saved = t->PreviousMode;
  t->PreviousMode = KernelMode;
  if (send_message && receive_message)
    status = NtRequestWaitReplyPort(h, send_message, receive_message);
  else if (send_message)
    status = NtRequestPort(h, send_message);
  else if (receive_message)
    status = NtReplyWaitReceivePort(h, nullptr, nullptr, receive_message);
  else
    status = STATUS_INVALID_PARAMETER;
  t->PreviousMode = saved;
  ZwClose(h);
  return status;
}
