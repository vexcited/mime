#include <mime/ddk.h>
#include "rtl.h"

#define ATAPORT_TAG 'PAtA'

NTKERNELAPI void NTAPI KeStallExecutionProcessor(ULONG microseconds);
NTKERNELAPI void NTAPI KeQuerySystemTime(PLARGE_INTEGER current_time);
NTKERNELAPI PHYSICAL_ADDRESS NTAPI MmGetPhysicalAddress(PVOID base_address);

typedef struct _ATAPORT_IRB {
  USHORT Function;
  USHORT IrbStatus;
  UCHAR AtaStatus;
  UCHAR AtaError;
  UCHAR TargetId;
  UCHAR Lun;
  ULONG IrbFlags;
  ULONG TimeOutValue;
  ULONG DataTransferLength;
  PVOID DataBuffer;
  PVOID SenseInfoBuffer;
  UCHAR SenseInfoBufferLength;
  UCHAR Pad[7];
  PVOID IrbExtension;
} ATAPORT_IRB, *PATAPORT_IRB;

typedef struct _ATAPORT_SG_LIST {
  ULONG NumberOfElements;
  ULONG Pad;
  PHYSICAL_ADDRESS Address;
  ULONG Length;
  ULONG Pad2;
} ATAPORT_SG_LIST;

typedef struct _ATAPORT_TIMER_CB {
  KTIMER Timer;
  KDPC Dpc;
  void(NTAPI *Callback)(PVOID channel_ext);
  PVOID ChannelExt;
} ATAPORT_TIMER_CB;

static void NTAPI ataport_timer_dpc(
  PKDPC dpc,
  PVOID deferred_ctx,
  PVOID sys1,
  PVOID sys2
)
{
  (void)dpc;
  (void)sys1;
  (void)sys2;
  ATAPORT_TIMER_CB *cb = (ATAPORT_TIMER_CB *)deferred_ctx;
  if (cb && cb->Callback) {
    cb->Callback(cb->ChannelExt);
  }
  if (cb) {
    ExFreePoolWithTag(cb, ATAPORT_TAG);
  }
}

NTSTATUS NTAPI AtaPortInitialize(
  PDRIVER_OBJECT driver_object,
  PUNICODE_STRING registry_path,
  PVOID init_data,
  PVOID reserved
)
{
  (void)registry_path;
  (void)reserved;
  if (!driver_object || !init_data) {
    return STATUS_INVALID_PARAMETER;
  }
  return STATUS_SUCCESS;
}

void NTAPI AtaPortCompleteRequest(PVOID channel_ext, PATAPORT_IRB irb)
{
  (void)channel_ext;
  if (irb && irb->IrbStatus == 0) {
    irb->IrbStatus = 1;
  }
}

void NTAPI AtaPortCompleteAllActiveRequests(
  PVOID channel_ext,
  UCHAR target,
  UCHAR lun,
  UCHAR irb_status
)
{
  (void)channel_ext;
  (void)target;
  (void)lun;
  (void)irb_status;
}

PATAPORT_IRB NTAPI AtaPortBuildRequestSenseIrb(
  PVOID channel_ext,
  PATAPORT_IRB orig_irb
)
{
  (void)channel_ext;
  PATAPORT_IRB sense = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*sense), ATAPORT_TAG
  );
  if (!sense) {
    return nullptr;
  }
  memset(sense, 0, sizeof(*sense));
  sense->Function = 0x102;
  if (orig_irb) {
    sense->TargetId = orig_irb->TargetId;
    sense->Lun = orig_irb->Lun;
    sense->DataBuffer = orig_irb->SenseInfoBuffer;
    sense->DataTransferLength = orig_irb->SenseInfoBufferLength;
  }
  return sense;
}

void NTAPI AtaPortReleaseRequestSenseIrb(
  PVOID channel_ext,
  PATAPORT_IRB irb
)
{
  (void)channel_ext;
  if (irb) {
    ExFreePoolWithTag(irb, ATAPORT_TAG);
  }
}

ULONG NTAPI AtaPortConvertPhysicalAddressToUlong(PHYSICAL_ADDRESS addr)
{
  return (ULONG)addr.QuadPart;
}

void NTAPI AtaPortCopyMemory(PVOID write_buf, const void *read_buf, ULONG len)
{
  if (write_buf && read_buf && len) {
    memcpy(write_buf, read_buf, len);
  }
}

void NTAPI AtaPortDeviceStateChange(
  PVOID channel_ext,
  UCHAR target_id,
  UCHAR lun,
  ULONG busy_timeout
)
{
  (void)channel_ext;
  (void)target_id;
  (void)lun;
  (void)busy_timeout;
}

void NTAPI AtaPortEtwTraceLog(
  ULONG level,
  ULONG flags,
  PVOID event_data,
  ULONG event_size
)
{
  (void)level;
  (void)flags;
  (void)event_data;
  (void)event_size;
}

PVOID NTAPI AtaPortGetDeviceBase(
  PVOID channel_ext,
  PHYSICAL_ADDRESS io_address,
  ULONG number_of_bytes
)
{
  (void)channel_ext;
  (void)number_of_bytes;
  return (PVOID)(ULONG_PTR)io_address.QuadPart;
}

ULONG NTAPI AtaPortGetParentBusType(PVOID channel_ext)
{
  (void)channel_ext;
  return 5;
}

PHYSICAL_ADDRESS NTAPI AtaPortGetPhysicalAddress(
  PVOID channel_ext,
  PATAPORT_IRB irb,
  PVOID virtual_address,
  PULONG length
)
{
  (void)channel_ext;
  (void)irb;
  if (length) {
    *length = virtual_address ? 4096 : 0;
  }
  if (!virtual_address) {
    PHYSICAL_ADDRESS zero = {0};
    return zero;
  }
  return MmGetPhysicalAddress(virtual_address);
}

PVOID NTAPI AtaPortGetScatterGatherList(PVOID channel_ext, PATAPORT_IRB irb)
{
  (void)channel_ext;
  if (!irb) {
    return nullptr;
  }
  static ATAPORT_SG_LIST s_sg;
  s_sg.NumberOfElements = irb->DataBuffer ? 1 : 0;
  s_sg.Address = irb->DataBuffer
    ? MmGetPhysicalAddress(irb->DataBuffer)
    : (PHYSICAL_ADDRESS){0};
  s_sg.Length = irb->DataTransferLength;
  return &s_sg;
}

PVOID NTAPI AtaPortGetUnCachedExtension(
  PVOID channel_ext,
  ULONG uncached_size,
  ULONG io_extension_size
)
{
  (void)channel_ext;
  ULONG total = uncached_size + io_extension_size;
  if (!total) {
    return nullptr;
  }
  PVOID mem = ExAllocatePool2(POOL_FLAG_NON_PAGED, total, ATAPORT_TAG);
  if (mem) {
    memset(mem, 0, total);
  }
  return mem;
}

void NTAPI AtaPortNotification(ULONG notify_type, PVOID channel_ext, ...)
{
  (void)notify_type;
  (void)channel_ext;
}

void NTAPI AtaPortQuerySystemTime(PLARGE_INTEGER current_time)
{
  if (current_time) {
    KeQuerySystemTime(current_time);
  }
}

BOOLEAN NTAPI AtaPortRequestCallback(
  ULONG callback_type,
  PVOID channel_ext,
  void(NTAPI *callback)(PVOID channel_ext),
  ULONG timeout_us
)
{
  (void)callback_type;
  if (!callback) {
    return FALSE;
  }
  ATAPORT_TIMER_CB *cb = ExAllocatePool2(
    POOL_FLAG_NON_PAGED, sizeof(*cb), ATAPORT_TAG
  );
  if (!cb) {
    return FALSE;
  }
  KeInitializeTimer(&cb->Timer);
  KeInitializeDpc(&cb->Dpc, ataport_timer_dpc, cb);
  cb->Callback = callback;
  cb->ChannelExt = channel_ext;
  LARGE_INTEGER due;
  due.QuadPart = -(LONGLONG)(timeout_us ? timeout_us : 1) * 10ll;
  KeSetTimer(&cb->Timer, due, &cb->Dpc);
  return TRUE;
}

void NTAPI AtaPortStallExecution(ULONG delay_us)
{
  KeStallExecutionProcessor(delay_us);
}

UCHAR NTAPI AtaPortReadPortUchar(PUCHAR port)
{
  USHORT p = (USHORT)(ULONG_PTR)port;
  UCHAR val = 0;
  __asm__ __volatile__("inb %1, %0" : "=a"(val) : "Nd"(p));
  return val;
}

void NTAPI AtaPortWritePortUchar(PUCHAR port, UCHAR value)
{
  USHORT p = (USHORT)(ULONG_PTR)port;
  __asm__ __volatile__("outb %0, %1" : : "a"(value), "Nd"(p));
}

void NTAPI AtaPortWritePortUlong(PULONG port, ULONG value)
{
  USHORT p = (USHORT)(ULONG_PTR)port;
  __asm__ __volatile__("outl %0, %1" : : "a"(value), "Nd"(p));
}

void NTAPI AtaPortReadPortBufferUshort(
  PUSHORT port,
  PUSHORT buffer,
  ULONG count
)
{
  USHORT p = (USHORT)(ULONG_PTR)port;
  for (ULONG i = 0; i < count; i++) {
    USHORT v = 0;
    __asm__ __volatile__("inw %1, %0" : "=a"(v) : "Nd"(p));
    buffer[i] = v;
  }
}

void NTAPI AtaPortWritePortBufferUshort(
  PUSHORT port,
  PUSHORT buffer,
  ULONG count
)
{
  USHORT p = (USHORT)(ULONG_PTR)port;
  for (ULONG i = 0; i < count; i++) {
    USHORT v = buffer[i];
    __asm__ __volatile__("outw %0, %1" : : "a"(v), "Nd"(p));
  }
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
