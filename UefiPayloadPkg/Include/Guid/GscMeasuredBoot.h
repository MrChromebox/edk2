/** @file
  NVRAM flag that enables firmware measured boot on a Google Security Chip.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef GSC_MEASURED_BOOT_H_
#define GSC_MEASURED_BOOT_H_

#define GSC_MEASURED_BOOT_GUID \
  { \
    0x394fc91a, 0x6f02, 0x43a1, { 0x93, 0x4b, 0xdf, 0xe5, 0x82, 0xbe, 0x15, 0x5c } \
  }

#define GSC_MEASURED_BOOT_FORMSET_GUID \
  { \
    0x50a30aa4, 0x0589, 0x4e95, { 0x87, 0xae, 0x95, 0xe3, 0xe9, 0x1d, 0x51, 0x60 } \
  }

#define GSC_MEASURED_BOOT_VARIABLE_NAME  L"MeasuredBootEnable"
#define GSC_MEASURED_BOOT_DEFAULT        0

#ifndef VFRCOMPILE
#define GSC_MEASURED_BOOT_VARIABLE_ATTRIBUTES  \
  (EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)
#endif

#pragma pack(1)

typedef struct {
  UINT8    Value;
} GSC_MEASURED_BOOT_VAR;

#pragma pack()

#ifndef VFRCOMPILE
extern EFI_GUID  gUefiPayloadGscMeasuredBootGuid;
#endif

#endif
