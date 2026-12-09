#ifndef MIME_PO_H
#define MIME_PO_H

#include "../ntos.h"

#define PO_TAG KI_TAG('P', 'o', 'M', 'm')

PDEVICE_OBJECT NTAPI IoGetAttachedDeviceReference(PDEVICE_OBJECT device);

/*
 * po/worker.c: the thread of the power manager, started by the first registration that needs it. it scans the
 * devices of idle detection each second and runs the work the other parts queue.
 */
#define PO_WORK_IDLE_SCAN 0x1
NTSTATUS PopStartWorker(void);
void PopQueueWork(ULONG work);

/* po/irp.c */
void PopScanIdleDevices(void);
BOOLEAN PopIdleDevicesRegistered(void);

#endif
