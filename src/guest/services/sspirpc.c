/*
 * services.exe: the lsasspirpc interface over ncalrpc:[lsasspirpc] and the
 * \SECURITY\LSA_AUTHENTICATION_INITIALIZED event, which genuine Windows 11
 * sspicli.dll!GetUserNameExW (and therefore advapi32.dll!GetUserNameW) calls.
 */
#include "services.h"
#include "services/sspirpc.h"

#define STATUS_SUCCESS_ 0L
#define STATUS_NOT_IMPLEMENTED_ ((long)0xC0000002L)
#define STATUS_NO_MEMORY_ ((long)0xC0000017L)
#define OBJ_CASE_INSENSITIVE_ 0x40u
#define OBJ_OPENIF_ 0x80u
#define DIRECTORY_ALL_ACCESS_ 0x000F000Fu
#define EVENT_ALL_ACCESS_ 0x001F0003u

typedef struct SSPI_CTX {
    ULONG Flags;
} SSPI_CTX;

void WINAPI SSPI_HANDLE_rundown(void *ctx)
{
    SvcFree(ctx);
}

long WINAPI sspirpc_SspirConnectRpc_s(handle_t Binding, char *ClientName, unsigned long ClientFlags,
                                      unsigned long *ServerFlags, unsigned long *ClientCapabilities,
                                      SSPI_HANDLE *ContextHandle)
{
    (void)Binding;
    (void)ClientName;
    SSPI_CTX *ctx = SvcAllocZero(sizeof(*ctx));
    if (!ctx)
        return STATUS_NO_MEMORY_;
    ctx->Flags = ClientFlags;
    *ServerFlags = 0;
    *ClientCapabilities = 0;
    *ContextHandle = ctx;
    return STATUS_SUCCESS_;
}

long WINAPI sspirpc_SspirDisconnectRpc_s(SSPI_HANDLE *ContextHandle)
{
    if (ContextHandle && *ContextHandle) {
        SvcFree(*ContextHandle);
        *ContextHandle = nullptr;
    }
    return STATUS_SUCCESS_;
}

#define SSPI_PLACE(n) \
    long WINAPI sspirpc_Opnum##n##_s(SSPI_HANDLE h) { (void)h; return STATUS_NOT_IMPLEMENTED_; }

SSPI_PLACE(2)
SSPI_PLACE(3)
SSPI_PLACE(4)
SSPI_PLACE(5)
SSPI_PLACE(6)
SSPI_PLACE(7)
SSPI_PLACE(8)
SSPI_PLACE(9)
SSPI_PLACE(10)
SSPI_PLACE(11)
SSPI_PLACE(12)
SSPI_PLACE(13)
SSPI_PLACE(14)

static BOOL caller_is_system(void)
{
    if (RpcImpersonateClient(nullptr) != RPC_S_OK)
        return FALSE;
    HANDLE token = nullptr;
    BOOL is_sys = FALSE;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token)) {
        BYTE buf[128];
        DWORD got = 0;
        if (GetTokenInformation(token, TokenUser, buf, sizeof(buf), &got)) {
            const BYTE *sid = *(const BYTE *const *)buf;
            /* S-1-5-18 (LocalSystem): revision=1, subauth=1, authority[5]=5, rid=18. */
            if (sid && sid[0] == 1 && sid[1] == 1 && sid[7] == 5 && *(const DWORD *)(sid + 8) == 18)
                is_sys = TRUE;
        }
        CloseHandle(token);
    }
    RpcRevertToSelf();
    return is_sys;
}

long WINAPI sspirpc_SspirGetUserName_s(SSPI_HANDLE ContextHandle, SSPI_CLIENT_ID *ClientId, unsigned long NameFormat,
                                       SSPI_UNICODE_STRING *UserName, unsigned long *ExtendedError)
{
    (void)ContextHandle;
    (void)ClientId;
    *ExtendedError = 0;
    UserName->Length = 0;
    UserName->MaximumLength = 0;
    UserName->Buffer = nullptr;

    WCHAR account[64] = L"User";
    BYTE sid[68];
    if (caller_is_system())
        wcscpy(account, L"SYSTEM");
    else if (!LsaMachineUser(sid, account) || !account[0])
        wcscpy(account, L"User");

  WCHAR computer[64] = L"WORKSTATION";
  DWORD csz = RTL_NUMBER_OF(computer);
  if (!GetComputerNameW(computer, &csz) || !computer[0]) {
    wcscpy(computer, L"WORKSTATION");
  }

    WCHAR out[160];
    BOOL bare = (NameFormat & 0x10000u) != 0;
    ULONG fmt = NameFormat & 0xFFFFu;
    if (bare || fmt == 3 /* NameDisplay */ || fmt == 8 /* NameUserPrincipal */) {
        wcscpy(out, account);
    } else {
        /* NameSamCompatible (2) and default: DOMAIN\Account */
        const WCHAR *dom = caller_is_system() ? L"NT AUTHORITY" : computer;
        size_t dl = wcslen(dom);
        size_t al = wcslen(account);
        if (dl + 1 + al >= RTL_NUMBER_OF(out))
            return STATUS_NO_MEMORY_;
        memcpy(out, dom, dl * sizeof(WCHAR));
        out[dl] = L'\\';
        memcpy(out + dl + 1, account, (al + 1) * sizeof(WCHAR));
    }

    size_t chars = wcslen(out);
    size_t bytes = (chars + 1) * sizeof(WCHAR);
    unsigned short *buf = MIDL_user_allocate(bytes);
    if (!buf)
        return STATUS_NO_MEMORY_;
    memcpy(buf, out, bytes);
    UserName->Length = (unsigned short)(chars * sizeof(WCHAR));
    UserName->MaximumLength = (unsigned short)bytes;
    UserName->Buffer = buf;
    return STATUS_SUCCESS_;
}

static RPC_STATUS RPC_ENTRY sspi_allow_local(RPC_IF_HANDLE iface, void *context)
{
    (void)iface;
    (void)context;
    return RPC_S_OK;
}

/* D:(A;;0x1;;;WD)(A;;0x1;;;AC): every local caller connects and calls, app containers included. */
static const BYTE g_sspi_endpoint_sd[] = {
    0x01, 0x00, 0x04, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x14, 0x00,
    0x00, 0x00, 0x02, 0x00, 0x34, 0x00, 0x02, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
    0x00, 0x00,
    0x00, 0x00, 0x18, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0f, 0x02, 0x00,
    0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
};

static HANDLE g_sec_dir;
static HANDLE g_lsa_init_event;

static void create_lsa_init_event(void)
{
    PSECURITY_DESCRIPTOR sd = nullptr;
    /* Everyone + AppContainers can traverse \SECURITY and query/wait on LSA_AUTHENTICATION_INITIALIZED. */
    ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x00120003;;;WD)(A;;0x00120003;;;AC)", SDDL_REVISION_1, &sd, nullptr);

    static WCHAR dir_buf[] = L"\\SECURITY";
    UNICODE_STRING dir_name = {(USHORT)(sizeof(dir_buf) - 2), (USHORT)sizeof(dir_buf), dir_buf};
    OBJECT_ATTRIBUTES dir_oa = {sizeof(dir_oa), nullptr, &dir_name, OBJ_CASE_INSENSITIVE_ | OBJ_OPENIF_, sd, nullptr};
    NtCreateDirectoryObject(&g_sec_dir, DIRECTORY_ALL_ACCESS_, &dir_oa);

    static WCHAR ev_buf[] = L"\\SECURITY\\LSA_AUTHENTICATION_INITIALIZED";
    UNICODE_STRING ev_name = {(USHORT)(sizeof(ev_buf) - 2), (USHORT)sizeof(ev_buf), ev_buf};
    OBJECT_ATTRIBUTES ev_oa = {sizeof(ev_oa), nullptr, &ev_name, OBJ_CASE_INSENSITIVE_ | OBJ_OPENIF_, sd, nullptr};
    NtCreateEvent(&g_lsa_init_event, EVENT_ALL_ACCESS_, &ev_oa, 0 /* NotificationEvent */, TRUE);

    if (sd)
        LocalFree(sd);
}

void SspiRpcStart(void)
{
    RPC_STATUS status = RpcServerUseProtseqEpW((RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                                               (RPC_WSTR)L"lsasspirpc", (void *)g_sspi_endpoint_sd);
    if (!status)
        status = RpcServerRegisterIf3(sspirpc_s_ifspec, nullptr, nullptr,
                                      RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_LOCAL_ONLY, RPC_C_LISTEN_MAX_CALLS_DEFAULT,
                                      (unsigned int)-1, sspi_allow_local, (void *)g_sspi_endpoint_sd);
    if (status)
        SvcLog("sspirpc: the rpc server did not start: %u", status);
    create_lsa_init_event();
}
