/*
 * authz.dll: authorization checks against security descriptors. as windows' authz a client context is a copy of the
 * user, groups, restricted sids and privileges of a token, which needs only the right to query it, and an access check
 * is made here against them, not by the kernel. a context for another user than the one of this process cannot be made,
 * as the groups of other users are not known here.
 */
#include <mime/win32/winbase.h>
#include <rtl.h>

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, PVOID reserved)
{
    return TRUE;
}

__declspec(dllimport) BOOL WINAPI OpenProcessToken(HANDLE process, DWORD access, PHANDLE token);
__declspec(dllimport) BOOL WINAPI GetTokenInformation(HANDLE token, int information, PVOID buffer, DWORD length,
                                                      PDWORD needed);
__declspec(dllimport) BOOL WINAPI EqualSid(PVOID a, PVOID b);

#define TOKEN_QUERY_ 0x8
#define TOKEN_USER_ 1
#define TOKEN_GROUPS_ 2
#define TOKEN_PRIVILEGES_ 3
#define TOKEN_STATISTICS_ 10
#define MAXIMUM_ALLOWED_ 0x02000000

#define RM_MAGIC 0x4D52415A
#define CONTEXT_MAGIC 0x4358415A
#define ERROR_NO_SUCH_USER_ 1317

typedef struct {
    DWORD Magic, Flags;
} RESOURCE_MANAGER;

#define TOKEN_RESTRICTED_SIDS_ 11

typedef struct {
    DWORD Magic;
    LUID Identifier, AuthenticationId;
    LARGE_INTEGER Expiration;
    /* TOKEN_USER, TOKEN_GROUPS twice and TOKEN_PRIVILEGES as the token gives them, each in its own block. */
    BYTE *User, *Groups, *Restricted, *Privileges;
    DWORD UserSize, GroupsSize, RestrictedSize, PrivilegesSize;
} CLIENT_CONTEXT;

typedef struct {
    PVOID Sid;
    DWORD Attributes;
} SID_ATTRIBUTES_;

typedef struct {
    DWORD Count;
    SID_ATTRIBUTES_ Groups[1];
} TOKEN_GROUPS_DATA;

typedef struct {
    DWORD Count;
    struct {
        LUID Luid;
        DWORD Attributes;
    } Privileges[1];
} TOKEN_PRIVILEGES_DATA;

#define SE_GROUP_ENABLED_ 0x4
#define SE_GROUP_USE_FOR_DENY_ONLY_ 0x10
#define SE_PRIVILEGE_ENABLED_ 0x2
#define SE_SECURITY_PRIVILEGE_ 8
#define SE_TAKE_OWNERSHIP_PRIVILEGE_ 9
#define ACCESS_SYSTEM_SECURITY_ 0x01000000
#define READ_CONTROL_ 0x00020000
#define WRITE_DAC_ 0x00040000
#define WRITE_OWNER_ 0x00080000
#define ERROR_PRIVILEGE_NOT_HELD_ 1314

typedef struct {
    DWORD DesiredAccess;
    PVOID PrincipalSelfSid;
    PVOID ObjectTypeList;
    DWORD ObjectTypeListLength;
    PVOID OptionalArguments;
} ACCESS_REQUEST;

typedef struct {
    DWORD ResultListLength;
    DWORD *GrantedAccessMask;
    DWORD *SaclEvaluationResults;
    DWORD *Error;
} ACCESS_REPLY;

BOOL WINAPI AuthzInitializeResourceManager(DWORD flags, PVOID dynamic_check, PVOID compute_groups, PVOID free_groups,
                                           LPCWSTR name, HANDLE *manager)
{
    if (!manager || (flags & ~7u)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    RESOURCE_MANAGER *rm = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*rm));
    if (!rm) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    rm->Magic = RM_MAGIC;
    rm->Flags = flags;
    *manager = rm;
    return TRUE;
}

static RESOURCE_MANAGER *manager_of(HANDLE handle)
{
    RESOURCE_MANAGER *rm = handle;
    return rm && rm->Magic == RM_MAGIC ? rm : nullptr;
}

BOOL WINAPI AuthzFreeResourceManager(HANDLE handle)
{
    RESOURCE_MANAGER *rm = manager_of(handle);
    if (!rm) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    rm->Magic = 0;
    HeapFree(GetProcessHeap(), 0, rm);
    return TRUE;
}

static BYTE *token_block(HANDLE token, int information, DWORD *size)
{
    DWORD needed = 0;
    GetTokenInformation(token, information, nullptr, 0, &needed);
    BYTE *block = needed ? HeapAlloc(GetProcessHeap(), 0, needed) : nullptr;
    if (block && !GetTokenInformation(token, information, block, needed, &needed)) {
        HeapFree(GetProcessHeap(), 0, block);
        block = nullptr;
    }
    *size = block ? needed : 0;
    return block;
}

static void free_context(CLIENT_CONTEXT *context)
{
    HeapFree(GetProcessHeap(), 0, context->User);
    HeapFree(GetProcessHeap(), 0, context->Groups);
    HeapFree(GetProcessHeap(), 0, context->Restricted);
    HeapFree(GetProcessHeap(), 0, context->Privileges);
    HeapFree(GetProcessHeap(), 0, context);
}

static BOOL make_context(HANDLE token, LUID identifier, PLARGE_INTEGER expiration, HANDLE *out)
{
    CLIENT_CONTEXT *context = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*context));
    if (!context) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    context->User = token_block(token, TOKEN_USER_, &context->UserSize);
    context->Groups = token_block(token, TOKEN_GROUPS_, &context->GroupsSize);
    context->Privileges = token_block(token, TOKEN_PRIVILEGES_, &context->PrivilegesSize);
    context->Restricted = token_block(token, TOKEN_RESTRICTED_SIDS_, &context->RestrictedSize);
    if (!context->User || !context->Groups || !context->Privileges) {
        DWORD error = GetLastError();
        free_context(context);
        SetLastError(error ? error : ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    /* the logon session is the first field after the token id of the statistics. */
    BYTE statistics[64];
    DWORD size = sizeof(statistics);
    if (GetTokenInformation(token, TOKEN_STATISTICS_, statistics, size, &size))
        memcpy(&context->AuthenticationId, statistics + sizeof(LUID), sizeof(LUID));
    context->Magic = CONTEXT_MAGIC;
    context->Identifier = identifier;
    context->Expiration.QuadPart = expiration ? expiration->QuadPart : 0x7FFFFFFFFFFFFFFFll;
    *out = context;
    return TRUE;
}

BOOL WINAPI AuthzInitializeContextFromToken(DWORD flags, HANDLE token, HANDLE manager, PLARGE_INTEGER expiration,
                                            LUID identifier, PVOID dynamic_args, HANDLE *context)
{
    if (!context || !token || !manager_of(manager) || flags) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return make_context(token, identifier, expiration, context);
}

static BYTE *clone_sid_block(const BYTE *src, DWORD size, BOOL is_groups)
{
  if (!src || !size) {
    return nullptr;
  }

  BYTE *dst = HeapAlloc(GetProcessHeap(), 0, size);

  if (!dst) {
    return nullptr;
  }

  memcpy(dst, src, size);
  INT_PTR delta = dst - src;

  if (!is_groups) {
    SID_ATTRIBUTES_ *u = (SID_ATTRIBUTES_ *)dst;

    if (u->Sid) {
      u->Sid = (BYTE *)u->Sid + delta;
    }
  }
  else {
    TOKEN_GROUPS_DATA *g = (TOKEN_GROUPS_DATA *)dst;

    for (DWORD i = 0; i < g->Count; i++) {
      if (g->Groups[i].Sid) {
        g->Groups[i].Sid = (BYTE *)g->Groups[i].Sid + delta;
      }
    }
  }

  return dst;
}

BOOL WINAPI AuthzInitializeContextFromAuthzContext(
  DWORD flags, HANDLE orig_handle, PLARGE_INTEGER expiration,
  LUID identifier, PVOID dynamic_args, HANDLE *out_handle)
{
  (void)dynamic_args;

  if (!out_handle || flags) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  *out_handle = nullptr;
  CLIENT_CONTEXT *orig = orig_handle;

  if (!orig || orig->Magic != CONTEXT_MAGIC) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  CLIENT_CONTEXT *copy = HeapAlloc(
    GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*copy));

  if (!copy) {
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return FALSE;
  }

  copy->Magic = CONTEXT_MAGIC;
  copy->Identifier = identifier;
  copy->AuthenticationId = orig->AuthenticationId;
  copy->Expiration.QuadPart =
    expiration ? expiration->QuadPart : orig->Expiration.QuadPart;

  if (orig->User && orig->UserSize) {
    copy->User = clone_sid_block(orig->User, orig->UserSize, FALSE);
    copy->UserSize = orig->UserSize;
  }

  if (orig->Groups && orig->GroupsSize) {
    copy->Groups = clone_sid_block(orig->Groups, orig->GroupsSize, TRUE);
    copy->GroupsSize = orig->GroupsSize;
  }

  if (orig->Restricted && orig->RestrictedSize) {
    copy->Restricted = clone_sid_block(
      orig->Restricted, orig->RestrictedSize, TRUE);
    copy->RestrictedSize = orig->RestrictedSize;
  }

  if (orig->Privileges && orig->PrivilegesSize) {
    copy->Privileges = HeapAlloc(GetProcessHeap(), 0, orig->PrivilegesSize);

    if (copy->Privileges) {
      memcpy(copy->Privileges, orig->Privileges, orig->PrivilegesSize);
      copy->PrivilegesSize = orig->PrivilegesSize;
    }
  }

  if ((orig->User && !copy->User) ||
      (orig->Groups && !copy->Groups) ||
      (orig->Restricted && !copy->Restricted) ||
      (orig->Privileges && !copy->Privileges)) {
    free_context(copy);
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return FALSE;
  }

  *out_handle = copy;
  return TRUE;
}

typedef LONG(WINAPI *SAM_CONNECT)(PVOID, PVOID *, DWORD, PVOID);
typedef LONG(WINAPI *SAM_OPEN_DOMAIN)(PVOID, DWORD, PVOID, PVOID *);
typedef LONG(WINAPI *SAM_OPEN_USER)(PVOID, DWORD, DWORD, PVOID *);
typedef LONG(WINAPI *SAM_GROUPS_FOR_USER)(PVOID, PVOID *, PDWORD);
typedef LONG(WINAPI *SAM_ALIAS_MEMBERSHIP)(PVOID, DWORD, PVOID *, PDWORD, PDWORD *);
typedef LONG(WINAPI *SAM_HANDLE_CALL)(PVOID);

static const BYTE g_everyone[] = {1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0};
static const BYTE g_authenticated[] = {1, 1, 0, 0, 0, 0, 0, 5, 11, 0, 0, 0};
static const BYTE g_builtin[] = {1, 1, 0, 0, 0, 0, 0, 5, 32, 0, 0, 0};

#define SE_GROUP_ALL_ 7
#define DOMAIN_LOOKUP_ 0x200
#define DOMAIN_GET_ALIAS_MEMBERSHIP_ 0x80
#define USER_LIST_GROUPS_ 0x100

typedef struct {
    BYTE Sids[64][68];
    DWORD Attributes[64];
    DWORD Count;
} GROUP_SET;

static DWORD sid_bytes(const BYTE *sid)
{
    return 8 + sid[1] * sizeof(DWORD);
}

static void set_add(GROUP_SET *set, const BYTE *sid, DWORD attributes)
{
    for (DWORD i = 0; i < set->Count; i++)
        if (EqualSid(set->Sids[i], (PVOID)sid))
            return;
    if (set->Count < RTL_NUMBER_OF(set->Sids) && sid[1] <= 15) {
        memcpy(set->Sids[set->Count], sid, sid_bytes(sid));
        set->Attributes[set->Count++] = attributes;
    }
}

static void set_add_rid(GROUP_SET *set, const BYTE *domain, DWORD rid, DWORD attributes)
{
    BYTE sid[68];
    memcpy(sid, domain, sid_bytes(domain));
    memcpy(sid + sid_bytes(domain), &rid, sizeof(rid));
    sid[1]++;
    set_add(set, sid, attributes);
}

/*
 * the groups of a local account as windows' authz computes them through the account manager: Everyone and
 * Authenticated Users, the account's groups, enabled only, then the aliases of its domain and of BUILTIN the user or
 * any of those is a member of.
 */
static BOOL sam_groups(const BYTE *user, GROUP_SET *set)
{
    HMODULE sam = LoadLibraryW(L"samlib.dll");
    if (!sam)
        return FALSE;
    SAM_CONNECT connect = (SAM_CONNECT)GetProcAddress(sam, "SamConnect");
    SAM_OPEN_DOMAIN open_domain = (SAM_OPEN_DOMAIN)GetProcAddress(sam, "SamOpenDomain");
    SAM_OPEN_USER open_user = (SAM_OPEN_USER)GetProcAddress(sam, "SamOpenUser");
    SAM_GROUPS_FOR_USER groups_for_user = (SAM_GROUPS_FOR_USER)GetProcAddress(sam, "SamGetGroupsForUser");
    SAM_ALIAS_MEMBERSHIP alias_membership = (SAM_ALIAS_MEMBERSHIP)GetProcAddress(sam, "SamGetAliasMembership");
    SAM_HANDLE_CALL close = (SAM_HANDLE_CALL)GetProcAddress(sam, "SamCloseHandle");
    SAM_HANDLE_CALL free_memory = (SAM_HANDLE_CALL)GetProcAddress(sam, "SamFreeMemory");
    BOOL ok = FALSE;
    PVOID server = nullptr, domain = nullptr, builtin = nullptr, account = nullptr;
    BYTE domain_sid[68];
    DWORD rid;
    BYTE attributes[48] = {48};
    if (!connect || !open_domain || !open_user || !groups_for_user || !alias_membership || !close || !free_memory ||
        user[1] < 2)
        goto done;
    memcpy(domain_sid, user, sid_bytes(user));
    domain_sid[1]--;
    memcpy(&rid, user + sid_bytes(domain_sid), sizeof(rid));
    if (connect(nullptr, &server, 0x20, attributes) < 0 || open_domain(server, DOMAIN_LOOKUP_ | DOMAIN_GET_ALIAS_MEMBERSHIP_,
                                                                       domain_sid, &domain) < 0 ||
        open_user(domain, USER_LIST_GROUPS_, rid, &account) < 0)
        goto done;
    set_add(set, g_everyone, SE_GROUP_ALL_);
    set_add(set, g_authenticated, SE_GROUP_ALL_);
    DWORD *memberships = nullptr, count = 0;
    if (groups_for_user(account, (PVOID *)&memberships, &count) >= 0) {
        for (DWORD i = 0; i < count; i++)
            set_add_rid(set, domain_sid, memberships[2 * i], SE_GROUP_ENABLED_);
        free_memory(memberships);
    }
    PVOID sids[66];
    DWORD n = 0;
    sids[n++] = (PVOID)user;
    for (DWORD i = 0; i < set->Count && n < RTL_NUMBER_OF(sids); i++)
        sids[n++] = set->Sids[i];
    if (open_domain(server, DOMAIN_LOOKUP_ | DOMAIN_GET_ALIAS_MEMBERSHIP_, (PVOID)g_builtin, &builtin) < 0)
        goto done;
    PVOID domains[2] = {domain, builtin};
    const BYTE *bases[2] = {domain_sid, g_builtin};
    for (int d = 0; d < 2; d++) {
        DWORD found = 0, *rids = nullptr;
        if (alias_membership(domains[d], n, sids, &found, &rids) >= 0) {
            for (DWORD i = 0; i < found; i++)
                set_add_rid(set, bases[d], rids[i], SE_GROUP_ALL_);
            if (rids)
                free_memory(rids);
        }
    }
    ok = TRUE;
done:
    if (account)
        close(account);
    if (builtin)
        close(builtin);
    if (domain)
        close(domain);
    if (server)
        close(server);
    FreeLibrary(sam);
    return ok;
}

/* a context made of the account's sid and groups, without privileges. */
static BOOL sid_context(const BYTE *user, const GROUP_SET *set, LUID identifier, PLARGE_INTEGER expiration,
                        HANDLE *out)
{
    CLIENT_CONTEXT *context = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*context));
    if (!context) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    DWORD user_size = sizeof(SID_ATTRIBUTES_) + sid_bytes(user);
    DWORD groups_size = sizeof(DWORD) * 2 + set->Count * sizeof(SID_ATTRIBUTES_);
    for (DWORD i = 0; i < set->Count; i++)
        groups_size += sid_bytes(set->Sids[i]);
    context->User = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, user_size);
    context->Groups = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, groups_size);
    context->Privileges = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DWORD));
    if (!context->User || !context->Groups || !context->Privileges) {
        free_context(context);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    SID_ATTRIBUTES_ *u = (SID_ATTRIBUTES_ *)context->User;
    u->Sid = context->User + sizeof(*u);
    memcpy(u->Sid, user, sid_bytes(user));
    context->UserSize = user_size;
    TOKEN_GROUPS_DATA *g = (TOKEN_GROUPS_DATA *)context->Groups;
    g->Count = set->Count;
    BYTE *at = (BYTE *)&g->Groups[set->Count];
    for (DWORD i = 0; i < set->Count; i++) {
        g->Groups[i].Sid = at;
        g->Groups[i].Attributes = set->Attributes[i];
        memcpy(at, set->Sids[i], sid_bytes(set->Sids[i]));
        at += sid_bytes(set->Sids[i]);
    }
    context->GroupsSize = groups_size;
    context->PrivilegesSize = sizeof(DWORD);
    context->Magic = CONTEXT_MAGIC;
    context->Identifier = identifier;
    context->Expiration.QuadPart = expiration ? expiration->QuadPart : 0x7FFFFFFFFFFFFFFFll;
    *out = context;
    return TRUE;
}

BOOL WINAPI AuthzInitializeContextFromSid(DWORD flags, PVOID sid, HANDLE manager, PLARGE_INTEGER expiration, LUID identifier,
                                          PVOID dynamic_args, HANDLE *context)
{
    if (!context || !sid || !manager_of(manager)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    GROUP_SET *set = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*set));
    if (!set) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    BOOL ok = sam_groups(sid, set) ? sid_context(sid, set, identifier, expiration, context) : FALSE;
    HeapFree(GetProcessHeap(), 0, set);
    if (ok)
        return TRUE;
    /* an account the manager does not know, such as the system's, is answered for when it is the one of this process. */
    HANDLE process;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY_, &process))
        return FALSE;
    BYTE buffer[512];
    DWORD size = sizeof(buffer);
    if (GetTokenInformation(process, TOKEN_USER_, buffer, size, &size)) {
        if (EqualSid(*(PVOID *)buffer, sid))
            ok = make_context(process, identifier, expiration, context);
        else
            SetLastError(ERROR_NO_SUCH_USER_);
    }
    CloseHandle(process);
    return ok;
}

static CLIENT_CONTEXT *context_of(HANDLE handle)
{
    CLIENT_CONTEXT *context = handle;
    return context && context->Magic == CONTEXT_MAGIC ? context : nullptr;
}

BOOL WINAPI AuthzFreeContext(HANDLE handle)
{
    CLIENT_CONTEXT *context = context_of(handle);
    if (!context) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    context->Magic = 0;
    free_context(context);
    return TRUE;
}

BOOL WINAPI AuthzFreeHandle(HANDLE handle)
{
  if (!handle) {
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
  }

  CLIENT_CONTEXT *ctx = context_of(handle);

  if (ctx) {
    ctx->Magic = 0;
    free_context(ctx);
    return TRUE;
  }

  return TRUE;
}

static BOOL has_privilege(const CLIENT_CONTEXT *context, DWORD value)
{
    const TOKEN_PRIVILEGES_DATA *p = (const TOKEN_PRIVILEGES_DATA *)context->Privileges;
    for (DWORD i = 0; i < p->Count; i++)
        if (p->Privileges[i].Luid.LowPart == value && !p->Privileges[i].Luid.HighPart &&
            (p->Privileges[i].Attributes & SE_PRIVILEGE_ENABLED_))
            return TRUE;
    return FALSE;
}

/* the user is always there; a group counts for allow when enabled, for deny also when kept for deny only. */
static BOOL sid_in(const BYTE *user, const BYTE *groups, PVOID sid, BOOL deny)
{
    if (user && EqualSid(*(PVOID *)user, sid))
        return TRUE;
    const TOKEN_GROUPS_DATA *g = (const TOKEN_GROUPS_DATA *)groups;
    for (DWORD i = 0; g && i < g->Count; i++) {
        DWORD a = g->Groups[i].Attributes;
        if ((a & SE_GROUP_ENABLED_ || (deny && (a & SE_GROUP_USE_FOR_DENY_ONLY_))) && EqualSid(g->Groups[i].Sid, sid))
            return TRUE;
    }
    return FALSE;
}

/* self relative or absolute, the parts of a descriptor. */
static void descriptor_parts(const BYTE *sd, PVOID *owner, const BYTE **dacl, BOOL *dacl_present)
{
    WORD control = *(const WORD *)(sd + 2);
    *dacl_present = (control & 0x4) != 0;
    if (control & 0x8000) {
        DWORD o = *(const DWORD *)(sd + 4), d = *(const DWORD *)(sd + 16);
        *owner = o ? (PVOID)(sd + o) : nullptr;
        *dacl = d ? sd + d : nullptr;
    } else {
        *owner = *(PVOID const *)(sd + 8);
        *dacl = *(const BYTE *const *)(sd + 32);
    }
}

static PVOID descriptor_group(const BYTE *sd)
{
    if (*(const WORD *)(sd + 2) & 0x8000) {
        DWORD g = *(const DWORD *)(sd + 8);
        return g ? (PVOID)(sd + g) : nullptr;
    }
    return *(PVOID const *)(sd + 16);
}

static const BYTE g_owner_rights[] = {1, 1, 0, 0, 0, 0, 0, 3, 4, 0, 0, 0};

/*
 * the rights one set of sids is given by a dacl: the aces in order, an allow granting what was not denied before it
 * and a deny taking what was not granted before it. the owner gets READ_CONTROL and WRITE_DAC unless an OWNER RIGHTS
 * ace says what it gets. object and callback aces are left out, there is no object type list nor callback here.
 */
static DWORD dacl_rights(const BYTE *dacl, BOOL present, PVOID owner, const BYTE *user, const BYTE *groups,
                         DWORD *denied_out)
{
    if (!present || !dacl) {
        *denied_out = 0;
        return 0x1FFFFF;
    }
    DWORD granted = 0, denied = 0;
    BOOL owner_ace = FALSE, is_owner = owner && sid_in(user, groups, owner, FALSE);
    WORD count = *(const WORD *)(dacl + 4);
    const BYTE *ace = dacl + 8;
    for (WORD i = 0; i < count; i++) {
        BYTE type = ace[0], flags = ace[1];
        WORD size = *(const WORD *)(ace + 2);
        if (size < 8)
            break;
        if (!(flags & 0x08) && (type == 0 || type == 1)) {
            DWORD mask = *(const DWORD *)(ace + 4);
            PVOID sid = (PVOID)(ace + 8);
            BOOL owner_rights = EqualSid(sid, (PVOID)g_owner_rights);
            if (owner_rights)
                owner_ace = TRUE;
            BOOL match = owner_rights ? is_owner : sid_in(user, groups, sid, type == 1);
            if (match) {
                if (type == 0)
                    granted |= mask & ~denied;
                else
                    denied |= mask & ~granted;
            }
        }
        ace += size;
    }
    if (is_owner && !owner_ace)
        granted |= (READ_CONTROL_ | WRITE_DAC_) & ~denied;
    *denied_out = denied;
    return granted;
}

BOOL WINAPI AuthzAccessCheck(DWORD flags, HANDLE handle, ACCESS_REQUEST *request, HANDLE audit, PVOID descriptor,
                             PVOID *optional_descriptors, DWORD optional_count, ACCESS_REPLY *reply, HANDLE *results)
{
    CLIENT_CONTEXT *context = context_of(handle);
    if (!context || !request || !descriptor || !reply || !reply->GrantedAccessMask || !reply->Error ||
        reply->ResultListLength != 1 || (optional_count && !optional_descriptors)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (results)
        *results = nullptr;
    PVOID owner;
    const BYTE *dacl;
    BOOL present;
    descriptor_parts(descriptor, &owner, &dacl, &present);
    /* windows refuses a descriptor without an owner or a group. */
    if (!owner || !descriptor_group(descriptor)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    DWORD denied, granted = dacl_rights(dacl, present, owner, context->User, context->Groups, &denied);
    /* a restricted context gets only what both its sids and its restricted sids are given. */
    if (context->Restricted && ((const TOKEN_GROUPS_DATA *)context->Restricted)->Count) {
        DWORD restricted_denied;
        granted &= dacl_rights(dacl, present, owner, nullptr, context->Restricted, &restricted_denied);
    }
    DWORD wanted = request->DesiredAccess & ~MAXIMUM_ALLOWED_;
    DWORD error = request->DesiredAccess ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
    /* the privileges give their rights only to who asks for them by name, never in the maximum. */
    DWORD maximum = granted;
    if ((wanted & WRITE_OWNER_) && has_privilege(context, SE_TAKE_OWNERSHIP_PRIVILEGE_))
        granted |= WRITE_OWNER_;
    if (!error && (wanted & ACCESS_SYSTEM_SECURITY_)) {
        if (has_privilege(context, SE_SECURITY_PRIVILEGE_))
            granted |= ACCESS_SYSTEM_SECURITY_;
        else
            error = ERROR_PRIVILEGE_NOT_HELD_;
    }
    DWORD answer = 0;
    if (!error && (request->DesiredAccess & MAXIMUM_ALLOWED_)) {
        answer = maximum | (wanted & granted);
        if ((wanted & granted) != wanted || !answer)
            error = ERROR_ACCESS_DENIED;
    } else if (!error) {
        answer = wanted;
        if ((wanted & granted) != wanted)
            error = ERROR_ACCESS_DENIED;
    }
    reply->GrantedAccessMask[0] = error ? 0 : answer;
    reply->Error[0] = error;
    if (reply->SaclEvaluationResults)
        reply->SaclEvaluationResults[0] = 0;
    return TRUE;
}

/* a block of the context, copied out whole as the token would give it, its sid pointers moved with it. */
static BOOL copy_block(const BYTE *block, DWORD size, int kind, DWORD length, PDWORD needed, PVOID buffer)
{
    *needed = size;
    if (!block || length < size) {
        SetLastError(block ? ERROR_INSUFFICIENT_BUFFER : ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    memcpy(buffer, block, size);
    BYTE *out = buffer;
    if (kind == TOKEN_USER_) {
        *(BYTE **)out = out + (*(BYTE *const *)block - block);
    } else if (kind == TOKEN_GROUPS_) {
        TOKEN_GROUPS_DATA *g = buffer;
        for (DWORD i = 0; i < g->Count; i++)
            g->Groups[i].Sid = out + ((BYTE *)g->Groups[i].Sid - block);
    }
    return TRUE;
}

BOOL WINAPI AuthzGetInformationFromContext(HANDLE handle, int information, DWORD length, PDWORD needed, PVOID buffer)
{
    CLIENT_CONTEXT *context = context_of(handle);
    if (!context || !needed) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    switch (information) {
    case 1:
        return copy_block(context->User, context->UserSize, TOKEN_USER_, length, needed, buffer);
    case 2:
        return copy_block(context->Groups, context->GroupsSize, TOKEN_GROUPS_, length, needed, buffer);
    case 3:
        return copy_block(context->Restricted, context->RestrictedSize, TOKEN_GROUPS_, length, needed, buffer);
    case 4:
        return copy_block(context->Privileges, context->PrivilegesSize, TOKEN_PRIVILEGES_, length, needed, buffer);
    case 5:
        *needed = sizeof(LARGE_INTEGER);
        if (length < *needed) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        *(LARGE_INTEGER *)buffer = context->Expiration;
        return TRUE;
    case 7:
        *needed = sizeof(LUID);
        if (length < *needed) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        *(LUID *)buffer = context->Identifier;
        return TRUE;
    case 10:
        *needed = sizeof(LUID);
        if (length < *needed) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        *(LUID *)buffer = context->AuthenticationId;
        return TRUE;
    }
    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}
