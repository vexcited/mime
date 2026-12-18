#include <mime/ddk.h>
#include "rtl.h"

#define PCIIDEX_TAG 'xIdP'

typedef struct _PCIIDEX_EXT {
  ULONG Magic;
  UCHAR ConfigSpace[256];
  ULONG BusNumber;
  ULONG DeviceNumber;
  ULONG FunctionNumber;
} PCIIDEX_EXT;

#define PCIIDEX_MAGIC 0x58444950u

NTSTATUS NTAPI PciIdeXInitialize(
  PDRIVER_OBJECT driver_object,
  PUNICODE_STRING registry_path,
  PVOID get_controller_properties,
  ULONG extension_size
)
{
  (void)registry_path;
  (void)get_controller_properties;
  (void)extension_size;
  if (!driver_object) {
    return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PciIdeXGetBusData(
  PVOID device_extension,
  PVOID buffer,
  ULONG config_data_offset,
  ULONG buffer_length
)
{
  if (!buffer || config_data_offset + buffer_length > 256) {
    return STATUS_INVALID_PARAMETER;
  }
  PCIIDEX_EXT *ext = (PCIIDEX_EXT *)device_extension;
  if (ext && ext->Magic == PCIIDEX_MAGIC) {
    memcpy(buffer, ext->ConfigSpace + config_data_offset, buffer_length);
  }
  else {
    memset(buffer, 0xFF, buffer_length);
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PciIdeXSetBusData(
  PVOID device_extension,
  PVOID buffer,
  PVOID data_mask,
  ULONG config_data_offset,
  ULONG buffer_length
)
{
  if (!buffer || config_data_offset + buffer_length > 256) {
    return STATUS_INVALID_PARAMETER;
  }
  PCIIDEX_EXT *ext = (PCIIDEX_EXT *)device_extension;
  if (ext && ext->Magic == PCIIDEX_MAGIC) {
    const UCHAR *src = (const UCHAR *)buffer;
    const UCHAR *msk = (const UCHAR *)data_mask;
    for (ULONG i = 0; i < buffer_length; i++) {
      UCHAR m = msk ? msk[i] : 0xFF;
      UCHAR cur = ext->ConfigSpace[config_data_offset + i];
      ext->ConfigSpace[config_data_offset + i] =
        (UCHAR)((cur & ~m) | (src[i] & m));
    }
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI PciIdexGetBusLocation(
  PVOID device_extension,
  PULONG bus_number,
  PULONG device_number,
  PULONG function_number
)
{
  PCIIDEX_EXT *ext = (PCIIDEX_EXT *)device_extension;
  if (bus_number) {
    *bus_number = (ext && ext->Magic == PCIIDEX_MAGIC) ? ext->BusNumber : 0;
  }
  if (device_number) {
    *device_number =
      (ext && ext->Magic == PCIIDEX_MAGIC) ? ext->DeviceNumber : 0;
  }
  if (function_number) {
    *function_number =
      (ext && ext->Magic == PCIIDEX_MAGIC) ? ext->FunctionNumber : 0;
  }
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
  (void)registry;
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
  return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
  (void)driver;
  (void)registry;
  return STATUS_SUCCESS;
}
