/*
 * what \GLOBAL?? holds on windows besides the drive letters: the interfaces of the hardware, each a link named by the
 * instance of its device and the class of the interface, and the names drivers give their control devices. measured
 * on windows 11, where the directory lists 146 links and most are interfaces. the classes below are the ones
 * windows' own drivers register for each kind of device there.
 */
#define MIME_KERNEL_PNP
#include "../ntos.h"
#include "../processor.h"
#include <mime/pnp.h>

#define SYSTEM_CLASS L"{4d36e97d-e325-11ce-bfc1-08002be10318}"
#define DISPLAY_CLASS L"{4d36e968-e325-11ce-bfc1-08002be10318}"
#define DISK_CLASS L"{4d36e967-e325-11ce-bfc1-08002be10318}"
#define STORAGE_CLASS L"{4d36e97b-e325-11ce-bfc1-08002be10318}"
#define NET_CLASS L"{4d36e972-e325-11ce-bfc1-08002be10318}"
#define VOLUME_CLASS L"{71a27cdd-812a-11d0-bec7-08002be2092f}"
#define PROCESSOR_CLASS L"{50127dc3-0f36-415e-a6cc-4cb3be910b65}"
#define USB_CLASS L"{36fc9e60-c465-11cf-8056-444553540000}"

#define IF_PROCESSOR L"97fadb10-4e33-40ae-359c-8bef029dbdd0"
#define IF_COOLING L"dbe4373d-3c81-40cb-ace4-e0e5d05f0c9f"
#define IF_BATTERY L"72631e54-78a4-11d0-bcf7-00aa00b7b32a"
#define IF_THERMAL_ZONE L"4afa3d51-74a7-11d0-be5e-00a0c9062857"
#define IF_BUTTON L"4afa3d53-74a7-11d0-be5e-00a0c9062857"
#define IF_ACPI L"15c5e253-b8c4-452e-99df-461d0f5078c8"
#define IF_VOLMGR L"53f5630e-b6bf-11d0-94f2-00a0c91efb8b"
#define IF_SPACEPORT L"ef66a56f-88d1-4cd8-98c4-49faf57ad8af"
#define IF_SWENUM L"3c0d501a-140b-11d1-b40f-00a0c9223196"
#define IF_SWENUM_BUS L"4747b320-62ce-11cf-a5d6-28db04c10000"
#define IF_UMBUS L"65a9a6cf-64cd-480b-843e-32c86e1ba19f"
#define IF_VDRVROOT L"2e34d650-5819-42ca-84ae-d30803bae505"
#define IF_DISK L"53f56307-b6bf-11d0-94f2-00a0c91efb8b"
#define IF_VOLUME L"53f5630d-b6bf-11d0-94f2-00a0c91efb8b"
#define IF_STORAGE_PORT L"2accfe60-c130-11d2-b082-00a0c91efb8b"
#define IF_NET L"cac88484-7515-4c03-82e6-71a87abac361"
#define IF_NDIS_LAN L"ad498944-762f-11d0-8dcb-00c04fc3358c"
#define IF_DISPLAY_ADAPTER L"5b45201d-f2f2-4f3b-85bb-30ff1f953599"
#define IF_DISPLAY_ARRIVAL L"1ca05180-a699-450a-9a0c-de4fbe3ddd89"
#define IF_DISPLAY_INDIRECT L"1ca05181-a699-450a-9a0c-de4fbe3ddd89"
#define IF_DISPLAY_RENDER L"1024e4c9-47c9-48d3-b4a8-f9df78523b53"
#define IF_MONITOR L"e6f07b5f-ee97-4a90-b076-33f57bf4eaa7"
#define IF_MONITOR_BRIGHTNESS L"10910c20-0c64-4172-9409-add3064c0cad"
#define IF_MONITOR_VIDEO_OUTPUT L"866519b5-3f07-4c97-b7df-24c5d8a8ccb8"
#define IF_USB_HOST_CONTROLLER L"3abf6f2d-71c4-462a-8a92-1e6861e6af27"
#define IF_USB_HUB L"f18a0e88-c30c-11d0-8815-00a0c906bed8"
#define IF_USB_DEVICE L"a5dcbf10-6530-11d2-901f-00c04fb951ed"

static PDRIVER_OBJECT g_driver;
static ULONG g_gpus, g_monitors, g_usb_hubs, g_hcds;

static BOOLEAN exists(PCWSTR path)
{
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, path);
    PVOID object = nullptr;
    if (!NT_SUCCESS(ObReferenceObjectByName(&name, OBJ_CASE_INSENSITIVE, nullptr, 0, nullptr, KernelMode, nullptr, &object)))
        return FALSE;
    ObDereferenceObject(object);
    return TRUE;
}

/* the device object pnp gives a device node, named by a number as windows names them. made when no driver made it. */
static void pdo(ULONG number, PWCHAR out, ULONG chars)
{
    _snwprintf(out, chars, L"\\Device\\%08x", number);
    out[chars - 1] = 0;
    if (exists(out) || !g_driver)
        return;
    UNICODE_STRING name;
    RtlInitUnicodeString(&name, out);
    PDEVICE_OBJECT device;
    if (NT_SUCCESS(IoCreateDevice(g_driver, 0, &name, FILE_DEVICE_UNKNOWN, 0, FALSE, &device)))
        device->Flags &= ~(ULONG)DO_DEVICE_INITIALIZING;
}

static ULONG hex(PCWSTR text, ULONG digits)
{
    ULONG value = 0;
    for (ULONG i = 0; i < digits; i++) {
        WCHAR c = text[i];
        value = value << 4 | (c <= L'9' ? c - L'0' : (c | 0x20) - L'a' + 10);
    }
    return value;
}

/* "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx". */
static void interface(PCWSTR instance, PCWSTR klass, PCWSTR device)
{
    GUID guid = {hex(klass, 8), (USHORT)hex(klass + 9, 4), (USHORT)hex(klass + 14, 4), {}};
    for (ULONG i = 0; i < 8; i++)
        guid.Data4[i] = (UCHAR)hex(klass + (i < 2 ? 19 + i * 2 : 24 + (i - 2) * 2), 2);
    MimePnpAddInterface(instance, &guid, device);
}

static void interfaces(PCWSTR instance, PCWSTR device, PCWSTR a, PCWSTR b, PCWSTR c, PCWSTR d)
{
    PCWSTR classes[] = {a, b, c, d};
    for (ULONG i = 0; i < RTL_NUMBER_OF(classes); i++)
        if (classes[i])
            interface(instance, classes[i], device);
}

static void device(PCWSTR instance, PCWSTR parent, PCWSTR desc, PCWSTR hardware, PCWSTR compatible, PCWSTR klass,
                   PCWSTR guid, PCWSTR manufacturer, PCWSTR service, PCWSTR friendly)
{
    MIME_DEVICE_PROPERTIES p = {desc, hardware, compatible, klass, guid, manufacturer, service, nullptr,
                                L"{00000000-0000-0000-ffff-ffffffffffff}", friendly};
    MimePnpAddDevice(instance, parent, &p);
}

static void underscores(PWCHAR text)
{
    for (; *text; text++)
        if (*text == L' ')
            *text = L'_';
}

/*
 * a processor is a device of the acpi namespace: its id is the vendor, the identifier up to the model and the brand
 * string, spaces as underscores, and its instance is the number acpi has for it. the first four take the device
 * objects of the reference machine, the others ones past the last of them.
 */
static void processors(void)
{
    WCHAR vendor[48] = {}, brand[64] = {}, model[96] = {}, friendly[64] = {}, hardware[320] = {};
    PCSTR v = KiProcessorVendor(), b = KiProcessorBrand();
    for (ULONG i = 0; v[i] && i < RTL_NUMBER_OF(vendor) - 1; i++)
        vendor[i] = (WCHAR)(UCHAR)v[i];
    for (ULONG i = 0; b[i] && i < RTL_NUMBER_OF(brand) - 1; i++)
        friendly[i] = brand[i] = (WCHAR)(UCHAR)b[i];
    KiFormatProcessorIdentifier(model, RTL_NUMBER_OF(model) - 1);
    PWCHAR stepping = wcsstr(model, L" Stepping");
    if (stepping)
        *stepping = 0;
    underscores(model);
    underscores(brand);
    KI_PROCESSOR_DEVICE processor = KiProcessorDevice();
    /* the ids go from the model to the architecture, each with the bus and as a bare one. */
    ULONG at = 0;
    WCHAR id[128] = {};
    _snwprintf(id, RTL_NUMBER_OF(id) - 1, L"%ls_-_%ls", vendor, model);
    static const PCWSTR cuts[] = {nullptr, L"_Model", L"_Family"};
    for (ULONG cut = 0; cut < RTL_NUMBER_OF(cuts); cut++) {
        PWCHAR end = cuts[cut] ? wcsstr(id, cuts[cut]) : nullptr;
        if (cuts[cut] && !end)
            continue;
        if (end)
            *end = 0;
        at += (ULONG)_snwprintf(hardware + at, RTL_NUMBER_OF(hardware) - at - 2, L"ACPI\\%ls", id) + 1;
        at += (ULONG)_snwprintf(hardware + at, RTL_NUMBER_OF(hardware) - at - 2, L"*%ls", id) + 1;
    }
    for (ULONG cpu = 0; cpu < HalBootInfo->cpu_count; cpu++) {
        WCHAR instance[200] = {}, target[32];
        _snwprintf(instance, RTL_NUMBER_OF(instance) - 1, L"ACPI\\%ls_-_%ls_-_%ls\\_%u", vendor, model, brand, cpu);
        device(instance, L"ACPI_HAL\\PNP0C08\\0", processor.description,
               hardware, L"ACPI\\Processor\0", L"Processor", PROCESSOR_CLASS,
               processor.manufacturer, processor.service, friendly);
        pdo(cpu < 4 ? 0x1b + cpu : 0x40 + cpu, target, RTL_NUMBER_OF(target));
        interfaces(instance, target, IF_PROCESSOR, IF_COOLING, nullptr, nullptr);
    }
}

/* the devices windows' drivers report on every machine, which the tree did not hold: each with its service. */
static void software(void)
{
    static const struct {
        PCWSTR Instance, Desc, Hardware, Guid, Manufacturer, Service;
        ULONG Pdo;
        PCWSTR Classes[2];
    } table[] = {
        {L"ACPI_HAL\\PNP0C08\\0", L"Microsoft ACPI-Compliant System", L"ACPI_HAL\\PNP0C08\0*PNP0C08\0", SYSTEM_CLASS,
         L"Microsoft", L"ACPI", 0x12, {IF_ACPI}},
        {L"ACPI\\FixedButton\\2&daba3ff&0", L"ACPI Fixed Feature Button", L"ACPI\\FixedButton\0*FixedButton\0",
         SYSTEM_CLASS, L"(Standard system devices)", nullptr, 0x1a, {IF_BUTTON}},
        {L"ROOT\\volmgr\\0000", L"Volume Manager", L"ROOT\\VOLMGR\0", SYSTEM_CLASS, L"Microsoft", L"volmgr", 0x1,
         {IF_VOLMGR}},
        {L"ROOT\\spaceport\\0000", L"Microsoft Storage Spaces Controller", L"Root\\Spaceport\0", STORAGE_CLASS,
         L"Microsoft", L"spaceport", 0x6, {IF_VOLMGR, IF_SPACEPORT}},
        {L"ROOT\\SYSTEM\\0000", L"Plug and Play Software Device Enumerator", L"ROOT\\SWENUM\0", SYSTEM_CLASS,
         L"(Standard system devices)", L"swenum", 0x10, {IF_SWENUM, IF_SWENUM_BUS}},
        {L"ROOT\\UMBUS\\0000", L"UMBus Root Bus Enumerator", L"root\\umbus\0", SYSTEM_CLASS, L"Microsoft", L"umbus", 0x8,
         {IF_UMBUS}},
        {L"ROOT\\vdrvroot\\0000", L"Microsoft Virtual Drive Enumerator", L"ROOT\\vdrvroot\0", SYSTEM_CLASS,
         L"Microsoft", L"vdrvroot", 0x5, {IF_VDRVROOT}},
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(table); i++) {
        WCHAR target[32];
        device(table[i].Instance, nullptr, table[i].Desc, table[i].Hardware, nullptr,
               wcscmp(table[i].Guid, STORAGE_CLASS) ? L"System" : L"SCSIAdapter", table[i].Guid, table[i].Manufacturer,
               table[i].Service, nullptr);
        pdo(table[i].Pdo, target, RTL_NUMBER_OF(target));
        interfaces(table[i].Instance, target, table[i].Classes[0], table[i].Classes[1], nullptr, nullptr);
    }
}

/* the storage controller the disk is behind on the bus, an nvme one before any other. */
static const IOP_PCI_DEVICE *disk_controller(void)
{
    const IOP_PCI_DEVICE *list;
    ULONG count = IopPciDevices(&list);
    const IOP_PCI_DEVICE *found = nullptr;
    for (ULONG i = 0; i < count && (!found || found->Subclass != 0x08); i++)
        if (list[i].Class == 0x01 && (!found || list[i].Subclass == 0x08))
            found = &list[i];
    return found;
}

static void widen_ascii(WCHAR *dst, ULONG cap, const char *src)
{
    ULONG n = 0;
    for (; src && src[n] && n + 1 < cap; n++)
        dst[n] = (UCHAR)src[n];
    dst[n] = 0;
}

static void pnp_sanitize(WCHAR *dst, ULONG cap, const char *src, ULONG max_chars)
{
    ULONG n = 0;
    for (ULONG i = 0; src && src[i] && n < max_chars && n + 1 < cap; i++) {
        UCHAR c = (UCHAR)src[i];
        if (c <= ' ' || c == '\\' || c == '/')
            dst[n++] = L'_';
        else
            dst[n++] = c;
    }
    while (n && dst[n - 1] == L'_')
        n--;
    dst[n] = 0;
}

/* recursively removes stale persisted Enum subkeys before repopulating current host hardware. */
static void delete_key_tree(PCWSTR path)
{
    UNICODE_STRING u;
    RtlInitUnicodeString(&u, path);
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);
    HANDLE h = nullptr;
    if (!NT_SUCCESS(ZwOpenKey(&h, 0x00020019u | DELETE, &oa)))
        return;
    UCHAR buf[512];
    ULONG len = 0;
    while (NT_SUCCESS(ZwEnumerateKey(h, 0, 0 /* KeyBasicInformation */, buf, sizeof(buf), &len))) {
        ULONG name_bytes = *(ULONG *)(buf + 12);
        ULONG chars = name_bytes / sizeof(WCHAR);
        if (chars > 180)
            chars = 180;
        WCHAR child[256] = {};
        ULONG plen = (ULONG)wcslen(path);
        if (plen + 1 + chars < RTL_NUMBER_OF(child)) {
            memcpy(child, path, plen * sizeof(WCHAR));
            child[plen] = L'\\';
            memcpy(child + plen + 1, buf + 16, chars * sizeof(WCHAR));
            child[plen + 1 + chars] = 0;
            delete_key_tree(child);
        } else {
            break;
        }
    }
    ZwDeleteKey(h);
    ZwClose(h);
}

/*
 * the disk behind the storage controller, named from HalBootInfo->drive to match mimefs.c inquiry,
 * and the two volumes the machine boots with. their interfaces open the devices the drive names open.
 */
static void storage(void)
{
    delete_key_tree(L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\SCSI");
    delete_key_tree(L"\\REGISTRY\\MACHINE\\SYSTEM\\CurrentControlSet\\Enum\\STORAGE\\Volume");
    const MimeBootDrive *d = &HalBootInfo->drive;
    WCHAR friendly[64] = {}, prod[24] = {}, rev4[8] = {}, ven[16] = {}, ven8[12] = {};
    widen_ascii(friendly, RTL_NUMBER_OF(friendly), d->model);
    pnp_sanitize(prod, RTL_NUMBER_OF(prod), d->model, 16);
    pnp_sanitize(rev4, RTL_NUMBER_OF(rev4), d->firmware, 4);
    if (d->is_nvme) {
        wcscpy(ven, L"NVMe");
        wcscpy(ven8, L"NVMe____");
    } else {
        wcscpy(ven, L"ATA");
        wcscpy(ven8, L"ATA_____");
    }
    if (!friendly[0])
        wcscpy(friendly, L"Disk Drive");
    if (!prod[0])
        wcscpy(prod, L"Disk");
    WCHAR prod16[20] = {};
    ULONG pn = (ULONG)wcslen(prod);
    for (ULONG i = 0; i < 16; i++)
        prod16[i] = i < pn ? prod[i] : L'_';
    prod16[16] = 0;
    WCHAR rev1[2] = {rev4[0], 0};

    const IOP_PCI_DEVICE *controller = disk_controller();
    PCWSTR parent = L"ACPI\\PNP0A08\\0";
    WCHAR prefix[32] = {};
    if (controller) {
      parent = controller->Instance;
      IopParentIdPrefix(parent, controller->Level, prefix,
                        RTL_NUMBER_OF(prefix));
    }
    else {
      ULONG64 h = 0xCBF29CE484222325ull ^ HalBootInfo->install_filetime;
      for (ULONG i = 0; i < sizeof(d->serial) && d->serial[i]; i++)
        h = (h ^ (UCHAR)d->serial[i]) * 0x100000001B3ull;
      for (ULONG i = 0; i < sizeof(d->model) && d->model[i]; i++)
        h = (h ^ (UCHAR)d->model[i]) * 0x100000001B3ull;
      ULONG pid = (ULONG)(h ^ (h >> 32));
      _snwprintf(prefix, RTL_NUMBER_OF(prefix) - 1, L"5&%08x&0",
                 pid ? pid : 0x10000001u);
    }
    WCHAR disk[160] = {};
    _snwprintf(disk, RTL_NUMBER_OF(disk) - 1, L"SCSI\\Disk&Ven_%ls&Prod_%ls\\%ls&000000", ven, prod, prefix);

    WCHAR hwids[512] = {};
    ULONG at = 0;
    if (rev4[0]) {
        at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2, L"SCSI\\Disk%ls%ls%ls", ven8, prod16, rev4) + 1;
    }
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2, L"SCSI\\Disk%ls%ls", ven8, prod16) + 1;
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2, L"SCSI\\Disk%ls", ven8) + 1;
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2, L"SCSI\\%ls%ls%ls", ven8, prod16, rev1) + 1;
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2, L"%ls%ls%ls", ven8, prod16, rev1) + 1;
    at += (ULONG)_snwprintf(hwids + at, RTL_NUMBER_OF(hwids) - at - 2, L"GenDisk") + 1;
    hwids[at] = 0;

    device(disk, parent, L"Disk drive", hwids, L"SCSI\\Disk\0SCSI\\RAW\0", L"DiskDrive", DISK_CLASS,
           L"(Standard disk drives)", L"disk", friendly);
    interfaces(disk, L"\\Device\\Harddisk0\\DR0", IF_DISK, nullptr, nullptr,
               nullptr);
    GUID disk_guid;
    MimeGptDiskGuid(d, (uint8_t *)&disk_guid);
    for (ULONG n = 1; n <= 2; n++) {
      WCHAR instance[96] = {}, target[40] = {}, name[80] = {};
      _snwprintf(target, RTL_NUMBER_OF(target) - 1,
                 L"\\Device\\HarddiskVolume%u", n);
      if (!exists(target))
        continue;
      ULONG64 part_off = n == 1 ? 411648ull * 512ull : 208896ull * 512ull;
      ULONG part_num = n == 1 ? 4u : 2u;
      _snwprintf(
        instance, RTL_NUMBER_OF(instance) - 1,
        L"STORAGE\\Volume\\"
        L"{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}#%016llX",
        disk_guid.Data1, disk_guid.Data2, disk_guid.Data3, disk_guid.Data4[0],
        disk_guid.Data4[1], disk_guid.Data4[2], disk_guid.Data4[3],
        disk_guid.Data4[4], disk_guid.Data4[5], disk_guid.Data4[6],
        disk_guid.Data4[7], part_off);
      device(instance, disk, L"Volume", L"STORAGE\\Volume\0", nullptr,
             L"Volume", VOLUME_CLASS, L"Microsoft", L"volume", nullptr);
      interfaces(instance, target, IF_VOLUME, nullptr, nullptr, nullptr);
      _snwprintf(name, RTL_NUMBER_OF(name) - 1,
                 L"\\GLOBAL??\\HarddiskVolume%u", n);
      ObCreateSymbolicLink(name, target);
      _snwprintf(name, RTL_NUMBER_OF(name) - 1,
                 L"\\GLOBAL??\\Harddisk0Partition%u", part_num);
      ObCreateSymbolicLink(name, target);
      GUID vg;
      if (n == 1)
        MountVolumeGuid(L'C', &vg);
      else
        MimeGptPartGuid(d, 2, (uint8_t *)&vg);
      _snwprintf(
        name, RTL_NUMBER_OF(name) - 1,
        L"\\GLOBAL??\\Volume"
        L"{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
        vg.Data1, vg.Data2, vg.Data3, vg.Data4[0], vg.Data4[1], vg.Data4[2],
        vg.Data4[3], vg.Data4[4], vg.Data4[5], vg.Data4[6], vg.Data4[7]);
      ObCreateSymbolicLink(name, target);
    }
    ObCreateSymbolicLink(L"\\Device\\Harddisk0\\Partition2",
                         L"\\Device\\HarddiskVolume2");
    ObCreateSymbolicLink(L"\\Device\\Harddisk0\\Partition4",
                         L"\\Device\\HarddiskVolume1");
    ObCreateSymbolicLink(L"\\ArcName\\multi(0)disk(0)rdisk(0)",
                         L"\\Device\\Harddisk0\\DR0");
    ObCreateSymbolicLink(L"\\ArcName\\multi(0)disk(0)rdisk(0)partition(1)",
                         L"\\Device\\Harddisk0\\Partition1");
    ObCreateSymbolicLink(L"\\ArcName\\multi(0)disk(0)rdisk(0)partition(2)",
                         L"\\Device\\HarddiskVolume2");
    ObCreateSymbolicLink(L"\\ArcName\\multi(0)disk(0)rdisk(0)partition(4)",
                         L"\\Device\\HarddiskVolume1");
}

/* the number pci.sys gave the device object of a function, in the order it found them; -1 without a bus. */
static LONG pci_number(PCWSTR instance)
{
    const IOP_PCI_DEVICE *list;
    ULONG count = IopPciDevices(&list);
    for (ULONG i = 0; i < count; i++)
        if (!_wcsicmp(list[i].Instance, instance))
            return (LONG)i;
    return -1;
}

/* the interfaces of a device the tree already had, by what it is. */
static void present(PCWSTR instance, PCWSTR klass)
{
    static const UCHAR gpu_pdo[] = {3, 6, 8};
    WCHAR target[32];
    if (!_wcsnicmp(instance, L"DISPLAY\\", 8)) {
        ULONG n = g_monitors++;
        pdo(n < 2 ? 0x2e + n : 0x80 + n, target, RTL_NUMBER_OF(target));
        interfaces(instance, target, IF_MONITOR, IF_MONITOR_BRIGHTNESS, IF_MONITOR_VIDEO_OUTPUT, nullptr);
    } else if (!_wcsnicmp(instance, L"ROOT\\BasicDisplay\\", 18)) {
        pdo(0x2, target, RTL_NUMBER_OF(target));
        interfaces(instance, target, IF_DISPLAY_ADAPTER, nullptr, nullptr, nullptr);
    } else if (!_wcsnicmp(instance, L"ROOT\\BasicRender\\", 17)) {
        pdo(0xd, target, RTL_NUMBER_OF(target));
        interfaces(instance, target, IF_DISPLAY_RENDER, IF_DISPLAY_ARRIVAL, nullptr, nullptr);
    } else if (!_wcsnicmp(instance, L"ROOT\\MTTVDD\\", 12)) {
        pdo(0xc, target, RTL_NUMBER_OF(target));
        interfaces(instance, target, IF_DISPLAY_RENDER, IF_DISPLAY_ARRIVAL, IF_DISPLAY_INDIRECT, IF_DISPLAY_ADAPTER);
    } else if (!_wcsnicmp(instance, L"ACPI\\PNP0C0A\\", 13)) {
        pdo(0x21, target, RTL_NUMBER_OF(target));
        interfaces(instance, target, IF_BATTERY, nullptr, nullptr, nullptr);
    } else if (!_wcsnicmp(instance, L"ACPI\\PNP0C0B\\", 13)) {
        pdo(0x20, target, RTL_NUMBER_OF(target));
        interfaces(instance, target, IF_THERMAL_ZONE, nullptr, nullptr, nullptr);
    } else if (!_wcsnicmp(instance, L"USB\\ROOT_HUB", 12)) {
        ULONG h = g_usb_hubs++;
        pdo(0x90 + h, target, RTL_NUMBER_OF(target));
        interfaces(instance, target, IF_USB_HUB, nullptr, nullptr, nullptr);
    } else if (!_wcsnicmp(instance, L"USB\\VID_", 8)) {
        ULONG h = g_usb_hubs++;
        pdo(0xA0 + h, target, RTL_NUMBER_OF(target));
        interfaces(instance, target, IF_USB_DEVICE, nullptr, nullptr, nullptr);
    } else if (!_wcsnicmp(instance, L"PCI\\", 4)) {
        ULONG number;
        PCWSTR a, b, c = nullptr;
        LONG bus = pci_number(instance);
        BOOLEAN is_usb = FALSE;
        if (!_wcsicmp(klass, DISPLAY_CLASS)) {
            number = gpu_pdo[g_gpus < RTL_NUMBER_OF(gpu_pdo) ? g_gpus : RTL_NUMBER_OF(gpu_pdo) - 1];
            g_gpus++;
            a = IF_DISPLAY_RENDER, b = IF_DISPLAY_ARRIVAL, c = IF_DISPLAY_ADAPTER;
        } else if (!_wcsicmp(klass, NET_CLASS)) {
            number = 4;
            a = IF_NET, b = IF_NDIS_LAN;
        } else if (!_wcsicmp(klass, DISK_CLASS) || !_wcsicmp(klass, STORAGE_CLASS)) {
            /* the storage controller, which is also what cools itself. */
            number = 1;
            a = IF_STORAGE_PORT, b = IF_COOLING;
        } else if (!_wcsicmp(klass, USB_CLASS)) {
            number = 7;
            a = IF_USB_HOST_CONTROLLER, b = nullptr;
            is_usb = TRUE;
        } else {
            return;
        }
        if (bus >= 0)
            number = (ULONG)bus;
        _snwprintf(target, RTL_NUMBER_OF(target), L"\\Device\\NTPNP_PCI%04u", number);
        interfaces(instance, target, a, b, c, nullptr);
        if (is_usb) {
          WCHAR hcd[32] = {};
          _snwprintf(hcd, RTL_NUMBER_OF(hcd) - 1, L"\\GLOBAL??\\HCD%u",
                     g_hcds++);
          ObCreateSymbolicLink(hcd, target);
        }
    }
}

/* the names drivers give their devices for programs to open, each made when mime has the device it names. */
static void names(void)
{
    static const struct {
        PCWSTR Name, Target;
    } table[] = {
        {L"ACPI_ROOT_OBJECT", L"\\Device\\00000012"},
        {L"ahcache", L"\\Device\\ahcache"},
        {L"AppID", L"\\Device\\AppID"},
        {L"AppidEDPPlugin", L"\\Device\\AppidEDPPlugin"},
        {L"BitLocker", L"\\Device\\BitLocker"},
        {L"BootPartition", L"\\Device\\HarddiskVolume1"},
        {L"clfscntrl", L"\\Device\\clfscntrl"},
        {L"CON", L"\\Device\\ConDrv\\Console"},
        {L"CONIN$", L"\\Device\\ConDrv\\CurrentIn"},
        {L"CONOUT$", L"\\Device\\ConDrv\\CurrentOut"},
        {L"DD9ADAAA-2585-41C5-9847-28A19BA9F344", L"\\Device\\DD9ADAAA-2585-41C5-9847-28A19BA9F344"},
        {L"F70CD4CC-76B0-48DE-817F-4E22CCABCC17", L"\\Device\\F70CD4CC-76B0-48DE-817F-4E22CCABCC17"},
        {L"fsWrap", L"\\Device\\FsWrap"},
        {L"IPSECDOSPDevice", L"\\Device\\IPSECDOSP"},
        {L"kloader", L"\\Device\\kloader"},
        {L"KslD", L"\\Device\\KslD"},
        {L"LLDPCTRL", L"\\Device\\LLDPCTRL"},
        {L"MountPointManager", L"\\Device\\MountPointManager"},
        {L"MpsDevice", L"\\Device\\MPS"},
        {L"NDIS", L"\\Device\\Ndis"},
        {L"NduIoDevice", L"\\Device\\NduIoDevice"},
        {L"Nsi", L"\\Device\\Nsi"},
        {L"NXTIPSECDevice", L"\\Device\\NXTIPSEC"},
        {L"PartmgrControl", L"\\Device\\PartmgrControl"},
        {L"PciControl", L"\\Device\\PciControl"},
        {L"PEAuth", L"\\Device\\PEAuth"},
        {L"Psched", L"\\Device\\Psched"},
        {L"RESOURCE_HUB", L"\\Device\\RESOURCE_HUB"},
        {L"Scsi0:", L"\\Device\\RaidPort0"},
        {L"Spaceport", L"\\Device\\Spaceport"},
        {L"SrpDevice", L"\\Device\\SrpDevice"},
        {L"SystemPartition", L"\\Device\\HarddiskVolume2"},
        {L"Tcp", L"\\Device\\Tcp"},
        {L"UNC", L"\\Device\\Mup"},
        {L"VDRVROOT", L"\\Device\\00000005"},
        {L"VolMgrControl", L"\\Device\\VolMgrControl"},
        {L"vwififlt", L"\\Device\\vwififlt"},
        {L"wdnisdrv", L"\\Device\\wdnisdrv"},
        {L"WfpAle", L"\\Device\\WfpAle"},
        {L"WFPDev", L"\\Device\\WFP"},
        {L"WindowsTrustedRT", L"\\Device\\WindowsTrustedRT"},
        {L"WMIDataDevice", L"\\Device\\WMIDataDevice"},
    };
    for (ULONG i = 0; i < RTL_NUMBER_OF(table); i++) {
        /* the device is the name after \Device, whatever path follows it. */
        WCHAR device_name[96] = {}, link[96] = L"\\GLOBAL??\\";
        wcscpy(device_name, table[i].Target);
        PWCHAR rest = wcschr(device_name + 8, L'\\');
        if (rest)
            *rest = 0;
        if (!exists(device_name))
            continue;
        wcscat(link, table[i].Name);
        ObCreateSymbolicLink(link, table[i].Target);
    }
    ULONG displays = HalBootInfo ? HalBootInfo->gpu_count + 1u : 2u;
    if (HalBootInfo && HalBootInfo->monitor_edid_count > displays)
      displays = HalBootInfo->monitor_edid_count;
    if (displays < 2u)
      displays = 2u;
    if (displays > 16u)
      displays = 16u;
    for (ULONG d = 0; d < displays; d++) {
      WCHAR vdev[32] = {}, dlink[32] = {};
      _snwprintf(vdev, RTL_NUMBER_OF(vdev) - 1, L"\\Device\\Video%u", d);
      if (!exists(vdev) && g_driver) {
        UNICODE_STRING vn;
        RtlInitUnicodeString(&vn, vdev);
        PDEVICE_OBJECT dev = nullptr;
        if (NT_SUCCESS(IoCreateDevice(g_driver, 0, &vn, 0x00000023u, 0, FALSE,
                                      &dev)))
          dev->Flags &= ~(ULONG)DO_DEVICE_INITIALIZING;
      }
      if (exists(vdev)) {
        _snwprintf(dlink, RTL_NUMBER_OF(dlink) - 1, L"\\GLOBAL??\\DISPLAY%u",
                   d + 1u);
        ObCreateSymbolicLink(dlink, vdev);
      }
    }
    /* the way from a dos path back to the whole namespace: a link to nothing, so what follows starts at the root. */
    ObCreateSymbolicLink(L"\\GLOBAL??\\GLOBALROOT", L"");
}

void IopPublishDeviceLinks(void)
{
    /* acpi owns the numbered devices windows has, and takes the ones made here. */
    UNICODE_STRING acpi = RTL_CONSTANT_STRING(L"\\Driver\\ACPI");
    if (NT_SUCCESS(ObReferenceObjectByName(&acpi, OBJ_CASE_INSENSITIVE, nullptr, 0, IoDriverObjectType, KernelMode, nullptr,
                                           (PVOID *)&g_driver)))
        ObDereferenceObject(g_driver);
    software();
    IopPnpEachDevice(present);
    processors();
    storage();
    names();
}
