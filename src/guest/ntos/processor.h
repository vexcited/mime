#pragma once

typedef struct {
  PCWSTR description;
  PCWSTR manufacturer;
  PCWSTR service;
} KI_PROCESSOR_DEVICE;

static inline KI_PROCESSOR_DEVICE KiProcessorDevice(void) {
  PCSTR vendor = KiProcessorVendor();

  if (!strcmp(vendor, "AuthenticAMD")) {
    return (KI_PROCESSOR_DEVICE){
      L"AMD Processor", L"Advanced Micro Devices", L"amdppm"
    };
  }
  if (!strcmp(vendor, "GenuineIntel")) {
    return (KI_PROCESSOR_DEVICE){
      L"Intel Processor", L"Intel", L"intelppm"
    };
  }
  return (KI_PROCESSOR_DEVICE){
    L"Processor", L"(Standard processor types)", L"Processor"
  };
}
