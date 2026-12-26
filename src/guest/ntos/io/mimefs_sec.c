/*
 * security descriptors of the files mimefs serves.
 *
 * a descriptor is stored with its file, in the host's extended attributes. a file without one shows what NTFS would
 * give it: what its nearest stored ancestor passes down, or the descriptor of a directory a fresh installation has,
 * the root, Windows, Program Files and the user's profile. such files store nothing, so user files cost no more than
 * on any other file system, and a change to a directory's list shows in the files below it that have none of their
 * own. as on windows, the system files the machine ships belong to TrustedInstaller.
 *
 * the defaults approximate a real installation.
 */
#include "../ntos.h"
#include <mime/ntrtlsec.h>

/* access masks for the default descriptors. */
#define FILE_ALL 0x1F01FF
#define FILE_MODIFY 0x1301BF
#define FILE_READ_EXECUTE 0x1200A9
#define GENERIC_ALL_ 0x10000000
#define GENERIC_RX 0xA0000000
#define ACE_OI_CI (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE)
#define ACE_INHERIT_ONLY (OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE)

static SD_MAPPING file_mapping(void)
{
    return IoFileObjectTypeObject->Init.GenericMapping;
}

static SD_BLOB *g_root, *g_system_directory, *g_installer_cache, *g_profile, *g_locallow, *g_rom_file;
/* \\Users, \\Users\\Public and \\ProgramData. */
static SD_BLOB *g_users, *g_public, *g_program_data;
/* what a profile is made with: its first directories, and the files of the hive of the user. */
static SD_BLOB *g_profile_directory, *g_profile_file;
/* the profiles of the system and of the two service accounts, which only the account and the administrators use. */
static SD_BLOB *g_system_profile, *g_local_service_profile, *g_network_service_profile, *g_machine_keys;

/* the user's sid, S-1-5-21-a-b-c-1001, and its primary group, None. */
static void user_sids(UCHAR user[28], UCHAR none[28])
{
    ULONG sub[5] = {21, HalBootInfo->user_sid[0], HalBootInfo->user_sid[1], HalBootInfo->user_sid[2], 1001};
    user[0] = 1;
    user[1] = 5;
    memset(user + 2, 0, 5);
    user[7] = 5;
    memcpy(user + 8, sub, sizeof(sub));
    memcpy(none, user, 28);
    *(ULONG *)(none + 24) = 513;
}

/* the machine user's sid, 28 bytes. */
void MimeUserSid(UCHAR sid[28])
{
    UCHAR none[28];
    user_sids(sid, none);
}

static void build_seeds(void)
{
    UCHAR user[28], none[28];
    user_sids(user, none);
    SD_ACE root[] = {{ACE_OI_CI, FILE_ALL, SeSidSystem},
                     {ACE_OI_CI, FILE_ALL, SeSidAdministrators},
                     {ACE_OI_CI, FILE_READ_EXECUTE, SeSidUsers},
                     {ACE_INHERIT_ONLY, FILE_MODIFY, SeSidAuthenticatedUsers},
                     {0, 4, SeSidAuthenticatedUsers}};
    SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, root, 5, &g_root);

    /*
     * the three below are the lists of windows 11, read with Get-Acl. the entry of \Users for the capability
     * sid of its app container is left out.
     */
    SD_ACE users[] = {{ACE_INHERIT_ONLY, GENERIC_RX, SeSidEveryone},
                      {0, FILE_READ_EXECUTE, SeSidEveryone},
                      {ACE_OI_CI, FILE_ALL, SeSidSystem},
                      {ACE_OI_CI, FILE_ALL, SeSidAdministrators},
                      {0, FILE_READ_EXECUTE, SeSidUsers},
                      {ACE_INHERIT_ONLY, GENERIC_RX, SeSidUsers}};
    SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, users, 6, &g_users);

    static const UCHAR batch[12] = {1, 1, 0, 0, 0, 0, 0, 5, 3, 0, 0, 0};
    static const UCHAR interactive[12] = {1, 1, 0, 0, 0, 0, 0, 5, 4, 0, 0, 0};
    static const UCHAR service[12] = {1, 1, 0, 0, 0, 0, 0, 5, 6, 0, 0, 0};
    SD_ACE public[] = {{ACE_INHERIT_ONLY, FILE_ALL, SeSidCreatorOwner},
                       {0, 0x1200AF, batch},
                       {ACE_INHERIT_ONLY, 0x1301FF, batch},
                       {ACE_INHERIT_ONLY, 0x1301FF, interactive},
                       {0, 0x1200AF, interactive},
                       {ACE_INHERIT_ONLY, 0x1301FF, service},
                       {0, 0x1200AF, service},
                       {ACE_OI_CI, FILE_ALL, SeSidSystem},
                       {ACE_OI_CI, FILE_ALL, SeSidAdministrators}};
    SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, public, 9, &g_public);

    /* users read, and add files and directories that their maker then owns. 0x116 is DCLCRPCR. */
    SD_ACE program_data[] = {{ACE_INHERIT_ONLY, GENERIC_ALL_, SeSidCreatorOwner},
                             {ACE_OI_CI, FILE_ALL, SeSidSystem},
                             {ACE_OI_CI, FILE_ALL, SeSidAdministrators},
                             {ACE_OI_CI, FILE_READ_EXECUTE, SeSidUsers},
                             {CONTAINER_INHERIT_ACE, 0x116, SeSidUsers}};
    SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, program_data, 5, &g_program_data);

    SD_ACE system[] = {{0, FILE_ALL, SeSidTrustedInstaller},
                       {CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE, GENERIC_ALL_, SeSidTrustedInstaller},
                       {0, FILE_MODIFY, SeSidSystem},
                       {ACE_INHERIT_ONLY, GENERIC_ALL_, SeSidSystem},
                       {0, FILE_MODIFY, SeSidAdministrators},
                       {ACE_INHERIT_ONLY, GENERIC_ALL_, SeSidAdministrators},
                       {0, FILE_READ_EXECUTE, SeSidUsers},
                       {ACE_INHERIT_ONLY, GENERIC_RX, SeSidUsers},
                       {0, FILE_READ_EXECUTE, SeSidAllAppPackages},
                       {ACE_INHERIT_ONLY, GENERIC_RX, SeSidAllAppPackages},
                       {0, FILE_READ_EXECUTE, SeSidRestrictedPackages},
                       {ACE_INHERIT_ONLY, GENERIC_RX, SeSidRestrictedPackages}};
    SeSdBuild(SeSidTrustedInstaller, SeSidTrustedInstaller, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, system, 12,
              &g_system_directory);

    /*
     * Mime's installer package cache, which windows has no equivalent of: anyone may add a package, as per-user
     * installs keep their own, and no one may change another's.
     */
    SD_ACE cache[] = {{0, FILE_ALL, SeSidTrustedInstaller},
                      {CONTAINER_INHERIT_ACE | INHERIT_ONLY_ACE, GENERIC_ALL_, SeSidTrustedInstaller},
                      {0, FILE_MODIFY, SeSidSystem},
                      {ACE_INHERIT_ONLY, GENERIC_ALL_, SeSidSystem},
                      {0, FILE_MODIFY, SeSidAdministrators},
                      {ACE_INHERIT_ONLY, GENERIC_ALL_, SeSidAdministrators},
                      {0, FILE_READ_EXECUTE | 0x2 /* add file */, SeSidAuthenticatedUsers},
                      {ACE_INHERIT_ONLY, GENERIC_RX, SeSidUsers},
                      {ACE_INHERIT_ONLY, GENERIC_ALL_, SeSidCreatorOwner}};
    SeSdBuild(SeSidTrustedInstaller, SeSidTrustedInstaller, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, cache, 9,
              &g_installer_cache);

    SD_ACE profile[] = {{ACE_OI_CI, FILE_ALL, SeSidSystem},
                        {ACE_OI_CI, FILE_ALL, SeSidAdministrators},
                        {ACE_OI_CI, FILE_ALL, user}};
    /*
     * the profile belongs to the system and its list is protected and not marked as
     * inherited automatically. what the profile was made with, the hive of the user and its logs, AppData, Local, Temp
     * and the desktop, belongs to the user and carries the same three entries as its own, not as inherited ones. the
     * entry of the profile for the capability sid of an app container is left out.
     */
    SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_PROTECTED, profile, 3, &g_profile);
    SeSdBuild(user, none, 0, profile, 3, &g_profile_directory);
    SD_ACE profile_file[] = {{0, FILE_ALL, SeSidSystem}, {0, FILE_ALL, SeSidAdministrators}, {0, FILE_ALL, user}};
    SeSdBuild(user, none, 0, profile_file, 3, &g_profile_file);
    /* the profile's folder for low integrity programs, labelled low for everything in it. */
    if (g_profile && !NT_SUCCESS(SeSdAddInheritedLabel(g_profile, 0x1000, &g_locallow)))
        g_locallow = nullptr;

    static const UCHAR local_service[12] = {1, 1, 0, 0, 0, 0, 0, 5, 19, 0, 0, 0};
    static const UCHAR network_service[12] = {1, 1, 0, 0, 0, 0, 0, 5, 20, 0, 0, 0};
    SD_ACE system_profile[] = {{ACE_OI_CI, FILE_ALL, SeSidSystem}, {ACE_OI_CI, FILE_ALL, SeSidAdministrators}};
    SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, system_profile, 2,
              &g_system_profile);
    /*
     * the machine scope of the data protection api runs in the process of the caller here, not in a service of the
     * system, so the keys it keeps are for any account to read and to make, as the scope itself is for any account.
     */
    SD_ACE machine_keys[] = {{ACE_OI_CI, FILE_ALL, SeSidSystem},
                             {ACE_OI_CI, FILE_ALL, SeSidAdministrators},
                             {ACE_OI_CI, FILE_MODIFY, SeSidAuthenticatedUsers}};
    SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, machine_keys, 3, &g_machine_keys);
    SD_ACE local_profile[] = {{ACE_OI_CI, FILE_ALL, SeSidSystem},
                              {ACE_OI_CI, FILE_ALL, SeSidAdministrators},
                              {ACE_OI_CI, FILE_ALL, local_service}};
    SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, local_profile, 3,
              &g_local_service_profile);
    SD_ACE network_profile[] = {{ACE_OI_CI, FILE_ALL, SeSidSystem},
                                {ACE_OI_CI, FILE_ALL, SeSidAdministrators},
                                {ACE_OI_CI, FILE_ALL, network_service}};
    SeSdBuild(SeSidSystem, SeSidSystem, SE_DACL_AUTO_INHERITED | SE_DACL_PROTECTED, network_profile, 3,
              &g_network_service_profile);

    /*
     * the list of nearly every file of System32, SysWOW64 and Boot on windows 11 and in its image: protected, its
     * own entries in this order.
     */
    SD_ACE rom[] = {{0, FILE_ALL, SeSidTrustedInstaller},
                    {0, FILE_READ_EXECUTE, SeSidAdministrators},
                    {0, FILE_READ_EXECUTE, SeSidSystem},
                    {0, FILE_READ_EXECUTE, SeSidUsers},
                    {0, FILE_READ_EXECUTE, SeSidAllAppPackages},
                    {0, FILE_READ_EXECUTE, SeSidRestrictedPackages}};
    SeSdBuild(SeSidTrustedInstaller, SeSidTrustedInstaller, SE_DACL_PROTECTED, rom, 6, &g_rom_file);
}

static FAST_MUTEX g_lock, g_effective_lock;
static BOOLEAN g_ready;

static void ready(void)
{
    if (g_ready)
        return;
    ExInitializeFastMutex(&g_lock);
    ExInitializeFastMutex(&g_effective_lock);
    ExAcquireFastMutex(&g_lock);
    if (!g_ready) {
        build_seeds();
        g_ready = TRUE;
    }
    ExReleaseFastMutex(&g_lock);
}

/* ---------------------------------------------------------------- the path */

typedef struct {
    ULONG Count;
    const WCHAR *Start[40];
    ULONG Length[40];
} PATH;

static void split_path(PCUNICODE_STRING name, PATH *p)
{
    p->Count = 0;
    ULONG chars = name->Length / sizeof(WCHAR), i = 0;
    while (i < chars) {
        while (i < chars && name->Buffer[i] == '\\')
            i++;
        ULONG start = i;
        while (i < chars && name->Buffer[i] != '\\')
            i++;
        if (i > start && p->Count < RTL_NUMBER_OF(p->Start)) {
            p->Start[p->Count] = name->Buffer + start;
            p->Length[p->Count++] = i - start;
        }
    }
}

static BOOLEAN component_is(const PATH *p, ULONG index, PCWSTR text)
{
    ULONG length = (ULONG)wcslen(text);
    if (p->Length[index] != length)
        return FALSE;
    for (ULONG i = 0; i < length; i++)
        if (towupper(p->Start[index][i]) != towupper(text[i]))
            return FALSE;
    return TRUE;
}

static BOOLEAN in_user_profile(const PATH *p)
{
    WCHAR name[24];
    ULONG n = 0;
    for (; n < RTL_NUMBER_OF(name) - 1 && HalBootInfo->user_name[n]; n++)
        name[n] = (UCHAR)HalBootInfo->user_name[n];
    name[n] = 0;
    return p->Count >= 2 && component_is(p, 0, L"Users") && component_is(p, 1, name);
}

/* the files of the hive of the user, which the registry holds and whose descriptor is the one the profile was made with. */
static BOOLEAN is_user_hive_file(const PATH *p, ULONG depth)
{
    return depth == 3 && in_user_profile(p) &&
           (component_is(p, 2, L"NTUSER.DAT") || component_is(p, 2, L"ntuser.dat.LOG1") || component_is(p, 2, L"ntuser.dat.LOG2"));
}

/* the fresh installation directory the path's first `depth` components name, or NULL. */
static SD_BLOB *seed_at(const PATH *p, ULONG depth)
{
    if (is_user_hive_file(p, depth))
        return g_profile_file;
    if (depth >= 3 && depth <= 5 && in_user_profile(p)) {
        if (depth == 3 && (component_is(p, 2, L"AppData") || component_is(p, 2, L"Desktop")))
            return g_profile_directory;
        if (depth == 4 && component_is(p, 2, L"AppData") && component_is(p, 3, L"Local"))
            return g_profile_directory;
        if (depth == 5 && component_is(p, 2, L"AppData") && component_is(p, 3, L"Local") && component_is(p, 4, L"Temp"))
            return g_profile_directory;
    }
    if (depth == 0)
        return g_root;
    if (depth == 1 && (component_is(p, 0, L"Windows") || component_is(p, 0, L"Program Files") ||
                       component_is(p, 0, L"Program Files (x86)")))
        return g_system_directory;
    if (depth == 2 && component_is(p, 0, L"Windows") && component_is(p, 1, L"Installer"))
        return g_installer_cache;
    if (depth == 3 && component_is(p, 0, L"Windows") && component_is(p, 1, L"ServiceProfiles")) {
        if (component_is(p, 2, L"LocalService"))
            return g_local_service_profile;
        if (component_is(p, 2, L"NetworkService"))
            return g_network_service_profile;
    }
    if (depth == 6 && component_is(p, 0, L"Windows") && component_is(p, 1, L"System32") && component_is(p, 2, L"Microsoft") &&
        component_is(p, 3, L"Protect") && component_is(p, 4, L"S-1-5-18") && component_is(p, 5, L"User"))
        return g_machine_keys;
    if (depth == 4 && component_is(p, 0, L"Windows") && component_is(p, 1, L"System32") && component_is(p, 2, L"config") &&
        component_is(p, 3, L"systemprofile"))
        return g_system_profile;
    if (depth == 1 && component_is(p, 0, L"Users"))
        return g_users;
    if (depth == 1 && component_is(p, 0, L"ProgramData"))
        return g_program_data;
    if (depth == 2 && component_is(p, 0, L"Users") && component_is(p, 1, L"Public"))
        return g_public;
    if (depth == 2 && component_is(p, 0, L"Users")) {
        WCHAR name[24];
        ULONG n = 0;
        for (; n < RTL_NUMBER_OF(name) - 1 && HalBootInfo->user_name[n]; n++)
            name[n] = (UCHAR)HalBootInfo->user_name[n];
        name[n] = 0;
        if (component_is(p, 1, name))
            return g_profile;
    }
    if (depth == 4 && component_is(p, 0, L"Users") && component_is(p, 2, L"AppData") && component_is(p, 3, L"LocalLow")) {
        WCHAR name[24];
        ULONG n = 0;
        for (; n < RTL_NUMBER_OF(name) - 1 && HalBootInfo->user_name[n]; n++)
            name[n] = (UCHAR)HalBootInfo->user_name[n];
        name[n] = 0;
        if (component_is(p, 1, name))
            return g_locallow;
    }
    return nullptr;
}

/* ---------------------------------------------------------------- reading and writing */

#define MIMEFS_SD_ROOM 1024

static NTSTATUS host_status(ULONG64 hs)
{
    switch (hs) {
    case MIME_HC_STATUS_OK: return STATUS_SUCCESS;
    case MIME_HC_STATUS_NOT_FOUND: return STATUS_OBJECT_NAME_NOT_FOUND;
    case MIME_HC_STATUS_ACCESS_DENIED: return STATUS_ACCESS_DENIED;
    case MIME_HC_STATUS_NO_MEMORY: return STATUS_INSUFFICIENT_RESOURCES;
    default: return STATUS_UNSUCCESSFUL;
    }
}

/* the descriptor stored for the file or its nearest ancestor; *distance is how far up, NULL when none. */
static NTSTATUS read_stored(ULONG64 host, ULONG up, SD_BLOB **stored, ULONG *distance)
{
    ULONG room = MIMEFS_SD_ROOM;
    *stored = nullptr;
    for (int attempt = 0; attempt < 2; attempt++) {
        BOOLEAN contig = room > PAGE_SIZE;
        PUCHAR buffer = contig
          ? MmAllocateContiguousPages(room)
          : ExAllocatePool2(POOL_FLAG_NON_PAGED, room, KI_TAG('M', 'f', 'S', 'd'));
        if (!buffer)
            return STATUS_INSUFFICIENT_RESOURCES;
        ULONG64 result = 0;
        ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_GET_SD, host, HalPhysicalOf(buffer), room, up, 0, 0, &result);
        ULONG length = (ULONG)result;
        if (hs == MIME_HC_STATUS_NO_MEMORY && length > room && length <= SD_MAX_LENGTH) {
            if (contig)
                MmFreeContiguousPages(buffer, room);
            else
                ExFreePool(buffer);
            room = length;
            continue;
        }
        /* a volume that stores descriptors only on the files themselves has none above one. */
        NTSTATUS status = hs == MIME_HC_STATUS_OK || hs == MIME_HC_STATUS_NOT_FOUND ? STATUS_SUCCESS : host_status(hs);
        if (hs == MIME_HC_STATUS_NOT_FOUND)
            length = 0;
        if (NT_SUCCESS(status) && length) {
            /* stored bytes that are not a descriptor count as none. */
            if (!NT_SUCCESS(SeSdFromBytes(buffer, length, stored)))
                *stored = nullptr;
            else
                *distance = (ULONG)(result >> 32);
        }
        if (contig)
            MmFreeContiguousPages(buffer, room);
        else
            ExFreePool(buffer);
        return status;
    }
    return STATUS_UNSUCCESSFUL;
}

NTSTATUS MimeFsRomSecurity(SD_BLOB **out)
{
    ready();
    *out = SeSdReference(g_rom_file);
    return STATUS_SUCCESS;
}

/* what the host reported about stored descriptors when it opened the file, if anything. */
static NTSTATUS stored_for(const MIMEFS_STORED *known, ULONG64 host, ULONG up, SD_BLOB **stored, ULONG *distance)
{
    *stored = nullptr;
    if (known && known->Status == MIME_HC_STATUS_OK && (!known->Length || known->Distance >= up)) {
        if (known->Length) {
            if (!NT_SUCCESS(SeSdFromBytes(known->Data, known->Length, stored)))
                *stored = nullptr;
            else
                *distance = known->Distance - up;
        }
        return STATUS_SUCCESS;
    }
    if (!host)
        return STATUS_MORE_PROCESSING_REQUIRED;
    return read_stored(host, up, stored, distance);
}

/*
 * what files without a descriptor of their own show only changes when a descriptor is stored or a name moves, so the
 * answers are cached by name and kind, with that change count and the stamp of the session token they were made with.
 */
#define EFFECTIVE_CACHE 512

typedef struct {
    ULONG64 Hash, Epoch, Stamp;
    SD_BLOB *Sd;
} EFFECTIVE_ENTRY;

static EFFECTIVE_ENTRY g_effective[EFFECTIVE_CACHE];
static volatile ULONG64 g_epoch = 1;

void MimeFsSecurityChanged(void)
{
    __atomic_fetch_add(&g_epoch, 1, __ATOMIC_SEQ_CST);
}

ULONG64 MimeFsSecurityEpoch(void)
{
    return __atomic_load_n(&g_epoch, __ATOMIC_SEQ_CST);
}

static ULONG64 name_hash(ULONG volume, const PATH *p, ULONG count, BOOLEAN directory)
{
    ULONG64 h = 1469598103934665603ull ^ volume ^ ((ULONG64)directory << 40) ^ ((ULONG64)count << 48);
    for (ULONG i = 0; i < count; i++) {
        for (ULONG c = 0; c < p->Length[i]; c++)
            h = (h ^ (ULONG64)towupper(p->Start[i][c])) * 1099511628211ull;
        h = (h ^ '\\') * 1099511628211ull;
    }
    return h | 1;
}

/*
 * the whole descriptor of the file `up` levels above the open one. volume is the host volume, path the open file's
 * name in it, known what the open reported about stored descriptors, if it was asked.
 */
static NTSTATUS effective(ULONG volume, ULONG64 host, PCUNICODE_STRING path, ULONG up, BOOLEAN directory,
                          const MIMEFS_STORED *known, SD_BLOB **out)
{
    ready();
    PATH p;
    split_path(path, &p);
    if (up > p.Count)
        return STATUS_OBJECT_PATH_NOT_FOUND;
    ULONG count = p.Count - up;
    SD_BLOB *stored;
    ULONG distance = 0;
    NTSTATUS status = stored_for(known, host, up, &stored, &distance);
    if (!NT_SUCCESS(status))
        return status;
    /* the registry made the files of the hive as the system: what that stored is not what the profile shows. */
    if (stored && !distance && !directory && is_user_hive_file(&p, count)) {
        SeSdDereference(stored);
        stored = nullptr;
    }
    ULONG64 key = 0, stamp = 0, epoch = 0;
    if (!stored) {
        /* nothing stored above: the answer depends on the name alone and is cached. */
        key = name_hash(volume, &p, count, directory);
        epoch = g_epoch;
        stamp = SeSessionTokenStamp();
        EFFECTIVE_ENTRY *e = &g_effective[key % EFFECTIVE_CACHE];
        ExAcquireFastMutex(&g_effective_lock);
        if (e->Sd && e->Hash == key && e->Epoch == epoch && e->Stamp == stamp) {
            *out = SeSdReference(e->Sd);
            ExReleaseFastMutex(&g_effective_lock);
            return STATUS_SUCCESS;
        }
        ExReleaseFastMutex(&g_effective_lock);
    }
    LONG stored_depth = stored && distance <= count ? (LONG)(count - distance) : -1;
    LONG seed_depth = 0;
    SD_BLOB *seed = g_root;
    for (LONG d = (LONG)count; d >= 0; d--) {
        SD_BLOB *s = seed_at(&p, (ULONG)d);
        if (s) {
            seed_depth = d;
            seed = s;
            break;
        }
    }
    SD_BLOB *base;
    LONG depth;
    if (stored && stored_depth >= seed_depth) {
        base = stored;
        depth = stored_depth;
    } else {
        base = SeSdReference(seed);
        depth = seed_depth;
        if (stored)
            SeSdDereference(stored);
    }
    /* each level passes down to the next, a directory until the last. */
    for (LONG d = depth; d < (LONG)count && NT_SUCCESS(status); d++) {
        SD_BLOB *child = nullptr;
        status = SeSdDerive(base, file_mapping(), (d + 1 < (LONG)count) || directory, &child);
        SeSdDereference(base);
        base = NT_SUCCESS(status) ? child : nullptr;
    }
    if (!NT_SUCCESS(status))
        return status;
    if (key) {
        EFFECTIVE_ENTRY *e = &g_effective[key % EFFECTIVE_CACHE];
        ExAcquireFastMutex(&g_effective_lock);
        SD_BLOB *old = e->Sd;
        e->Hash = key;
        e->Epoch = epoch;
        e->Stamp = stamp;
        e->Sd = SeSdReference(base);
        ExReleaseFastMutex(&g_effective_lock);
        if (old)
            SeSdDereference(old);
    }
    *out = base;
    return STATUS_SUCCESS;
}

NTSTATUS MimeFsEffectiveSecurity(ULONG volume, ULONG64 host, PCUNICODE_STRING path, ULONG up, BOOLEAN directory,
                                 SD_BLOB **out)
{
    return effective(volume, host, path, up, directory, nullptr, out);
}

NTSTATUS MimeFsStoreSecurity(ULONG64 host, SD_BLOB *sd)
{
    MimeFsSecurityChanged();
    /* a pool block that crosses a page may not be contiguous. */
    if (((ULONG_PTR)sd->Data & (PAGE_SIZE - 1)) + sd->Length > PAGE_SIZE) {
        PUCHAR tmp = MmAllocateContiguousPages(sd->Length);
        if (!tmp)
            return STATUS_INSUFFICIENT_RESOURCES;
        memcpy(tmp, sd->Data, sd->Length);
        ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_SET_SD, host, HalPhysicalOf(tmp), sd->Length, 0, 0, 0, nullptr);
        MmFreeContiguousPages(tmp, sd->Length);
        return host_status(hs);
    }
    ULONG64 hs = HalHypercallUnlocked(MIME_HC_FS_SET_SD, host, HalPhysicalOf(sd->Data), sd->Length, 0, 0, 0, nullptr);
    return host_status(hs);
}

/* ---------------------------------------------------------------- open checks */

#define FILE_LIST_DIRECTORY_ 0x0001
#define FILE_WRITE_DATA_ 0x0002
#define FILE_ADD_SUBDIRECTORY_ 0x0004
#define FILE_DELETE_CHILD_ 0x0040
#define FILE_READ_ATTRIBUTES_ 0x0080
#define DELETE_ 0x00010000
#define MAXIMUM_ALLOWED_ 0x02000000

#define FILE_TRAVERSE_ 0x0020

/* every directory on the way, the volume root included, must allow traversal, unless the bypass privilege is held. */
static NTSTATUS check_traverse(ULONG volume, ULONG64 host, PCUNICODE_STRING path, const MIMEFS_STORED *known, ULONG flags)
{
    PATH p;
    split_path(path, &p);
    for (ULONG up = 1; up <= p.Count; up++) {
        SD_BLOB *dir;
        NTSTATUS status = effective(volume, host, path, up, TRUE, known, &dir);
        if (!NT_SUCCESS(status))
            return status == STATUS_OBJECT_PATH_NOT_FOUND ? STATUS_SUCCESS : status;
        ACCESS_MASK unused;
        status = SeCheckAccess(dir, file_mapping(), FILE_TRAVERSE_, 0, flags, &unused);
        SeSdDereference(dir);
        if (!NT_SUCCESS(status))
            return status;
    }
    return STATUS_SUCCESS;
}

/*
 * whether a user mode program may open a file as asked, and the rights its handle gets.
 *
 * creating a file needs the right to add a file or subdirectory to its parent, and the creator gets what it asked
 * for. an existing file is checked against its own descriptor plus what the disposition adds: overwrite writes data,
 * supersede and delete on close delete. as on ntfs, two rights also come from the parent: delete child there grants
 * delete here, and list directory there grants read attributes here. backup intent grants up to the backup and
 * restore privileges; the exact set they grant is a guess.
 *
 * STATUS_MORE_PROCESSING_REQUIRED means the parent's descriptor is needed and the open has no handle to ask the host
 * with; the caller opens again with one.
 */
NTSTATUS MimeFsCheckOpen(ULONG volume, ULONG64 host, PCUNICODE_STRING path, BOOLEAN directory, ACCESS_MASK desired,
                         ULONG options, ULONG disposition, BOOLEAN created, const MIMEFS_STORED *known, ACCESS_MASK *granted)
{
    SD_MAPPING mapping = file_mapping();
    ULONG flags = (options & FILE_OPEN_FOR_BACKUP_INTENT) ? SE_ACCESS_BACKUP_INTENT : 0;
    SD_BLOB *sd = nullptr, *parent = nullptr;
    ACCESS_MASK result;
    NTSTATUS status;
    ready();
    if (!SeThreadBypassesTraverse()) {
        status = check_traverse(volume, host, path, known, flags);
        if (!NT_SUCCESS(status))
            return status;
    }
    if (created) {
        ACCESS_MASK right = directory ? FILE_ADD_SUBDIRECTORY_ : FILE_WRITE_DATA_;
        status = effective(volume, host, path, 1, TRUE, known, &parent);
        if (status == STATUS_OBJECT_PATH_NOT_FOUND)
            status = STATUS_SUCCESS;
        else if (NT_SUCCESS(status))
            status = SeCheckAccess(parent, mapping, right, 0, flags, &result);
        if (parent)
            SeSdDereference(parent);
        if (NT_SUCCESS(status)) {
            /* the creator gets what it asked for, whatever its new descriptor says. */
            ACCESS_MASK mapped = desired & ~(ACCESS_MASK)MAXIMUM_ALLOWED_;
            RtlMapGenericMask(&mapped, (const GENERIC_MAPPING *)mapping);
            *granted = (desired & MAXIMUM_ALLOWED_) ? mapped | mapping[3] : mapped;
        }
        return status;
    }
    ACCESS_MASK want = desired;
    if (disposition == FILE_OVERWRITE || disposition == FILE_OVERWRITE_IF)
        want |= FILE_WRITE_DATA_;
    if (disposition == FILE_SUPERSEDE || (options & FILE_DELETE_ON_CLOSE))
        want |= DELETE_;
    status = effective(volume, host, path, 0, directory, known, &sd);
    if (!NT_SUCCESS(status))
        return status;
    status = SeCheckAccess(sd, mapping, want, 0, flags, granted);
    if (NT_SUCCESS(status) && !(desired & MAXIMUM_ALLOWED_)) {
        SeSdDereference(sd);
        return status;
    }
    /* the rights the parent lends: what is left to ask for, or with MAXIMUM_ALLOWED what is added. */
    ACCESS_MASK mapped = want & ~(ACCESS_MASK)MAXIMUM_ALLOWED_;
    RtlMapGenericMask(&mapped, (const GENERIC_MAPPING *)mapping);
    BOOLEAN wants_loan = (mapped & (DELETE_ | FILE_READ_ATTRIBUTES_)) != 0 || (desired & MAXIMUM_ALLOWED_);
    if (status != STATUS_ACCESS_DENIED && !NT_SUCCESS(status)) {
        SeSdDereference(sd);
        return status;
    }
    if (!wants_loan) {
        SeSdDereference(sd);
        return status;
    }
    NTSTATUS up = effective(volume, host, path, 1, TRUE, known, &parent);
    if (!NT_SUCCESS(up)) {
        SeSdDereference(sd);
        return up == STATUS_MORE_PROCESSING_REQUIRED ? up : status;
    }
    ACCESS_MASK lent = 0, unused;
    if (SeCheckAccess(parent, mapping, FILE_DELETE_CHILD_, 0, flags, &unused) == STATUS_SUCCESS)
        lent |= DELETE_;
    if (SeCheckAccess(parent, mapping, FILE_LIST_DIRECTORY_, 0, flags, &unused) == STATUS_SUCCESS)
        lent |= FILE_READ_ATTRIBUTES_;
    SeSdDereference(parent);
    if (desired & MAXIMUM_ALLOWED_) {
        /* the file's maximum, plus the two rights if the parent lends them. */
        ACCESS_MASK own = 0;
        if (SeCheckAccess(sd, mapping, MAXIMUM_ALLOWED_, 0, flags, &own) != STATUS_SUCCESS)
            own = 0;
        ACCESS_MASK have = own | lent;
        *granted = have;
        status = have && !(mapped & ~have) ? STATUS_SUCCESS : STATUS_ACCESS_DENIED;
    } else {
        ACCESS_MASK rest = mapped & ~lent;
        if (rest != mapped)
            status = rest ? SeCheckAccess(sd, mapping, rest, 0, flags, granted) : STATUS_SUCCESS;
        if (NT_SUCCESS(status))
            *granted = mapped;
    }
    SeSdDereference(sd);
    return status;
}

/* the same for a rom file, which is read only and shares one descriptor with the other rom files. */
NTSTATUS MimeFsCheckRomOpen(ACCESS_MASK desired, ULONG options, ACCESS_MASK *granted)
{
    ready();
    ULONG flags = (options & FILE_OPEN_FOR_BACKUP_INTENT) ? SE_ACCESS_BACKUP_INTENT : 0;
    return SeCheckAccess(g_rom_file, file_mapping(), desired, 0, flags, granted);
}

/*
 * builds a new file's descriptor from its creator and parent, and stores it when the creator asked for one or does not
 * create things the way the machine's user does.
 */
NTSTATUS MimeFsAssignNewFile(ULONG volume, ULONG64 host, PCUNICODE_STRING path, BOOLEAN directory, SD_BLOB *creator,
                             KPROCESSOR_MODE mode)
{
    if (!creator && SeSdSubjectIsDefault())
        return STATUS_SUCCESS;
    SD_BLOB *parent = nullptr;
    PATH p;
    split_path(path, &p);
    NTSTATUS status = STATUS_SUCCESS;
    if (p.Count)
        status = MimeFsEffectiveSecurity(volume, host, path, 1, TRUE, &parent);
    if (!NT_SUCCESS(status))
        return status;
    SD_BLOB *sd;
    status = SeSdAssign(parent, creator, file_mapping(), directory, mode, &sd);
    if (parent)
        SeSdDereference(parent);
    if (!NT_SUCCESS(status))
        return status;
    status = MimeFsStoreSecurity(host, sd);
    SeSdDereference(sd);
    return status;
}

/* whether the program has the right to the file the name opens, whatever its handle was opened for. */
NTSTATUS MimeFsCheckRight(ULONG volume, ULONG64 host, PCUNICODE_STRING path, BOOLEAN directory, ACCESS_MASK want)
{
    if (!SeAccessCheckRequired())
        return STATUS_SUCCESS;
    SD_BLOB *sd;
    NTSTATUS status = effective(volume, host, path, 0, directory, nullptr, &sd);
    if (!NT_SUCCESS(status))
        return status;
    ACCESS_MASK granted;
    status = SeCheckAccess(sd, file_mapping(), want, 0, 0, &granted);
    SeSdDereference(sd);
    return status;
}

/* everything the program may do to the file the name opens. */
ACCESS_MASK MimeFsMaximumAccess(ULONG volume, ULONG64 host, PCUNICODE_STRING path, BOOLEAN directory)
{
    SD_BLOB *sd;
    ACCESS_MASK granted = 0;
    if (!SeAccessCheckRequired())
        return FILE_ALL_ACCESS;
    if (!NT_SUCCESS(effective(volume, host, path, 0, directory, nullptr, &sd)))
        return 0;
    if (SeCheckAccess(sd, file_mapping(), MAXIMUM_ALLOWED_, 0, 0, &granted) != STATUS_SUCCESS)
        granted = 0;
    SeSdDereference(sd);
    return granted;
}

/*
 * a descriptor belongs to the file, not to a name: a file that shows what its directory passes down gets that written
 * to it before a second name is made in another directory, so both names show the same.
 */
NTSTATUS MimeFsPinSecurity(ULONG volume, ULONG64 host, PCUNICODE_STRING path)
{
    SD_BLOB *stored;
    ULONG distance = 0;
    NTSTATUS status = read_stored(host, 0, &stored, &distance);
    if (!NT_SUCCESS(status))
        return status;
    if (stored) {
        SeSdDereference(stored);
        if (!distance)
            return STATUS_SUCCESS;
    }
    SD_BLOB *sd;
    status = effective(volume, host, path, 0, FALSE, nullptr, &sd);
    if (!NT_SUCCESS(status))
        return status;
    status = MimeFsStoreSecurity(host, sd);
    SeSdDereference(sd);
    return status;
}
