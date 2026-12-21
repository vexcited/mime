#include "wts_private.h"
#include <mime/win32/rpc.h>
#include <mime/win32/rpcndr.h>
#include <mime/win32/winuser.h>

BOOL WINAPI WTSQuerySessionInformationW(
  HANDLE server,
  DWORD session,
  int klass,
  LPWSTR *buffer,
  DWORD *size
);
void WINAPI WTSFreeMemory(PVOID memory);
WINUSERAPI int WINAPI MessageBoxTimeoutW(
  HWND owner,
  LPCWSTR text,
  LPCWSTR caption,
  UINT style,
  WORD language,
  DWORD timeout
);

#define WTS_CURRENT_SESSION_ 0xFFFFFFFFu
#define WTS_IDASYNC 32001u
#define WTS_MSG_MAGIC 0x5754534Du
#define WTS_MSG_MAX_TEXT (64u * 1024u)

typedef struct WTS_MSG_REQ {
  DWORD Magic;
  DWORD Style;
  DWORD TimeoutMs;
  DWORD Wait;
  DWORD TitleBytes;
  DWORD TextBytes;
} WTS_MSG_REQ;

typedef struct WTS_MSG_RESP {
  DWORD Magic;
  DWORD Result;
  DWORD Error;
} WTS_MSG_RESP;

typedef struct {
  HMODULE Module;
  PWSTR Title;
  PWSTR Text;
  DWORD Style;
  DWORD Timeout;
} SESSION_MESSAGE;

typedef RPC_STATUS(RPC_ENTRY *RPC_COMPOSE_W)(
  RPC_WSTR obj,
  RPC_WSTR protseq,
  RPC_WSTR addr,
  RPC_WSTR ep,
  RPC_WSTR opts,
  RPC_WSTR *out
);
typedef RPC_STATUS(RPC_ENTRY *RPC_FROM_STR_W)(
  RPC_WSTR str,
  RPC_BINDING_HANDLE *binding
);
typedef RPC_STATUS(RPC_ENTRY *RPC_STR_FREE_W)(RPC_WSTR *str);
typedef RPC_STATUS(RPC_ENTRY *RPC_BIND_FREE)(RPC_BINDING_HANDLE *binding);
typedef RPC_STATUS(RPC_ENTRY *RPC_GET_BUF)(RPC_MESSAGE *msg);
typedef RPC_STATUS(RPC_ENTRY *RPC_SEND_RECV)(RPC_MESSAGE *msg);
typedef RPC_STATUS(RPC_ENTRY *RPC_FREE_BUF)(RPC_MESSAGE *msg);

static const RPC_CLIENT_INTERFACE g_wmsg_client_if = {
  sizeof(RPC_CLIENT_INTERFACE),
  {
    {0x29770a8f, 0x829b, 0x4158, {0x90, 0xa2, 0x78, 0xcd, 0x48, 0x85, 0x01, 0xf7}},
    {1, 0},
  },
  {
    {0x8A885D04, 0x1CEB, 0x11C9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}},
    {2, 0},
  },
  nullptr,
  0,
  0,
  0,
  nullptr,
  0,
};

static BOOL forward_to_session(
  DWORD target_session,
  LPCWSTR title,
  DWORD title_bytes,
  LPCWSTR text,
  DWORD text_bytes,
  DWORD style,
  DWORD timeout_ms,
  DWORD *response,
  BOOL wait
)
{
  if (title_bytes > WTS_MSG_MAX_TEXT || text_bytes > WTS_MSG_MAX_TEXT) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  HMODULE rpcrt4 = LoadLibraryW(L"rpcrt4.dll");
  RPC_COMPOSE_W compose = rpcrt4
    ? (RPC_COMPOSE_W)(void *)GetProcAddress(rpcrt4, "RpcStringBindingComposeW")
    : nullptr;
  RPC_FROM_STR_W from_str = rpcrt4
    ? (RPC_FROM_STR_W)(void *)GetProcAddress(
        rpcrt4, "RpcBindingFromStringBindingW"
      )
    : nullptr;
  RPC_STR_FREE_W str_free = rpcrt4
    ? (RPC_STR_FREE_W)(void *)GetProcAddress(rpcrt4, "RpcStringFreeW")
    : nullptr;
  RPC_BIND_FREE bind_free = rpcrt4
    ? (RPC_BIND_FREE)(void *)GetProcAddress(rpcrt4, "RpcBindingFree")
    : nullptr;
  RPC_GET_BUF get_buf = rpcrt4
    ? (RPC_GET_BUF)(void *)GetProcAddress(rpcrt4, "I_RpcGetBuffer")
    : nullptr;
  RPC_SEND_RECV send_recv = rpcrt4
    ? (RPC_SEND_RECV)(void *)GetProcAddress(rpcrt4, "I_RpcSendReceive")
    : nullptr;
  RPC_FREE_BUF free_buf = rpcrt4
    ? (RPC_FREE_BUF)(void *)GetProcAddress(rpcrt4, "I_RpcFreeBuffer")
    : nullptr;
  if (!compose || !from_str || !str_free || !bind_free || !get_buf ||
      !send_recv || !free_buf) {
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
  }

  WCHAR endpoint[32];
  _snwprintf(
    endpoint, RTL_NUMBER_OF(endpoint) - 1, L"WMsgKRpc%02lx",
    (unsigned long)target_session
  );
  endpoint[RTL_NUMBER_OF(endpoint) - 1] = 0;

  RPC_WSTR str = nullptr;
  RPC_STATUS st = compose(
    nullptr, (RPC_WSTR)L"ncalrpc", nullptr, (RPC_WSTR)endpoint, nullptr, &str
  );
  if (st != RPC_S_OK) {
    SetLastError((DWORD)st);
    return FALSE;
  }
  RPC_BINDING_HANDLE binding = nullptr;
  st = from_str(str, &binding);
  str_free(&str);
  if (st != RPC_S_OK || !binding) {
    SetLastError((DWORD)st);
    return FALSE;
  }

  WTS_MSG_REQ req = {
    WTS_MSG_MAGIC, style, timeout_ms, wait ? 1u : 0u, title_bytes, text_bytes,
  };
  DWORD total = (DWORD)(sizeof(req) + title_bytes + text_bytes);
  WTS_MSG_RESP resp = {};
  BOOL got_resp = FALSE;

  for (int attempt = 0; attempt < 20; attempt++) {
    RPC_MESSAGE msg = {};
    msg.Handle = binding;
    msg.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
    msg.ProcNum = 0;
    msg.RpcInterfaceInformation = (void *)&g_wmsg_client_if;
    msg.BufferLength = total;
    st = get_buf(&msg);
    if (st == RPC_S_SERVER_UNAVAILABLE || st == RPC_S_SERVER_TOO_BUSY) {
      if (attempt < 19) {
        Sleep(50);
        continue;
      }
      break;
    }
    if (st != RPC_S_OK) {
      break;
    }
    BYTE *p = (BYTE *)msg.Buffer;
    memcpy(p, &req, sizeof(req));
    if (title_bytes) {
      memcpy(p + sizeof(req), title, title_bytes);
    }
    if (text_bytes) {
      memcpy(p + sizeof(req) + title_bytes, text, text_bytes);
    }
    st = send_recv(&msg);
    if (st == RPC_S_OK && msg.Buffer && msg.BufferLength >= sizeof(resp)) {
      memcpy(&resp, msg.Buffer, sizeof(resp));
      got_resp = TRUE;
    }
    free_buf(&msg);
    break;
  }

  bind_free(&binding);
  if (st == RPC_S_ACCESS_DENIED) {
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
  }
  if (st == RPC_S_SERVER_UNAVAILABLE) {
    SetLastError(7022);
    return FALSE;
  }
  if (!got_resp || resp.Magic != WTS_MSG_MAGIC) {
    SetLastError(st ? (DWORD)st : ERROR_GEN_FAILURE);
    return FALSE;
  }
  if (!resp.Result) {
    SetLastError(resp.Error ? resp.Error : ERROR_GEN_FAILURE);
    return FALSE;
  }
  *response = resp.Result;
  return TRUE;
}

static DWORD WINAPI send_message(PVOID parameter)
{
  SESSION_MESSAGE *message = parameter;
  HMODULE module = message->Module;
  MessageBoxTimeoutW(
    nullptr, message->Text, message->Title, message->Style, 0, message->Timeout
  );
  LocalFree(message);
  FreeLibraryAndExitThread(module, 0);
}

DECLSPEC_EXPORT BOOL WINAPI WTSSendMessageW(
  HANDLE server,
  DWORD session,
  LPWSTR title,
  DWORD title_bytes,
  LPWSTR text,
  DWORD text_bytes,
  DWORD style,
  DWORD timeout,
  DWORD *response,
  BOOL wait
)
{
  if (!response || (title_bytes && !title) || (text_bytes && !text) ||
      (title_bytes & 1) || (text_bytes & 1) ||
      (ULONGLONG)title_bytes + text_bytes + sizeof(SESSION_MESSAGE) + 4 >
        INT32_MAX) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }
  if (timeout > (UINT32_MAX - 1) / 1000) {
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
  }
  LPWSTR state;
  DWORD size;
  if (!WTSQuerySessionInformationW(server, session, 8, &state, &size)) {
    return FALSE;
  }
  DWORD connection = size == sizeof(DWORD) ? *(DWORD *)state : UINT32_MAX;
  WTSFreeMemory(state);
  if (connection != 0) {
    SetLastError(7022);
    return FALSE;
  }

  DWORD caller_session = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &caller_session);
  DWORD target_session =
    session == WTS_CURRENT_SESSION_ ? caller_session : session;
  DWORD timeout_ms = timeout ? timeout * 1000u : UINT32_MAX;

  if (target_session != caller_session) {
    return forward_to_session(
      target_session, title, title_bytes, text, text_bytes, style, timeout_ms,
      response, wait
    );
  }

  SIZE_T bytes = sizeof(SESSION_MESSAGE) + (SIZE_T)title_bytes + text_bytes + 4;
  SESSION_MESSAGE *message = LocalAlloc(LPTR, bytes);
  if (!message) {
    return FALSE;
  }
  message->Title = (PWSTR)(message + 1);
  message->Text = message->Title + title_bytes / sizeof(WCHAR) + 1;
  if (title_bytes) {
    memcpy(message->Title, title, title_bytes);
  }
  if (text_bytes) {
    memcpy(message->Text, text, text_bytes);
  }
  message->Style = style;
  message->Timeout = timeout_ms;
  if (wait) {
    int result = MessageBoxTimeoutW(
      nullptr, message->Text, message->Title, style, 0, message->Timeout
    );
    DWORD error = result ? ERROR_SUCCESS : GetLastError();
    LocalFree(message);
    if (!result) {
      SetLastError(error);
      return FALSE;
    }
    *response = (DWORD)result;
    return TRUE;
  }
  if (!GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)send_message,
        &message->Module
      )) {
    LocalFree(message);
    return FALSE;
  }
  HANDLE thread = CreateThread(nullptr, 0, send_message, message, 0, nullptr);
  if (!thread) {
    DWORD error = GetLastError();
    FreeLibrary(message->Module);
    LocalFree(message);
    SetLastError(error);
    return FALSE;
  }
  CloseHandle(thread);
  *response = WTS_IDASYNC;
  return TRUE;
}
