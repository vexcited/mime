#pragma once

#include <mime/dxgi_mime.h>
#include <rtl.h>

typedef struct {
  DXGI_ADAPTER_DESC1 desc;
  LARGE_INTEGER version;
  UINT bus, device, function;
  UINT64 memory;
  BOOL integrated;
  char display[32];
} GpuAdapter;

extern GpuAdapter adapters[MIME_DXGI_MAX_GPUS];
extern UINT adapter_count;

BOOL gpu_init(UINT vendor);
void gpu_name(char *out, UINT size, const WCHAR *name);
