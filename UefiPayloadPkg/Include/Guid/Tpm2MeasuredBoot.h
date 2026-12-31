/** @file
  NVRAM flag that enables firmware measured boot on TPM 2.0.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef TPM2_MEASURED_BOOT_H_
#define TPM2_MEASURED_BOOT_H_

#define TPM2_MEASURED_BOOT_GUID \
  { \
    0x394fc91a, 0x6f02, 0x43a1, { 0x93, 0x4b, 0xdf, 0xe5, 0x82, 0xbe, 0x15, 0x5c } \
  }

#define TPM2_MEASURED_BOOT_FORMSET_GUID \
  { \
    0x50a30aa4, 0x0589, 0x4e95, { 0x87, 0xae, 0x95, 0xe3, 0xe9, 0x1d, 0x51, 0x60 } \
  }

#define COREBOOT_MEASURED_BOOT_GUID \
  { \
    0x7e4c1a92, 0x3b58, 0x4d6f, { 0x9a, 0x21, 0x0c, 0x8e, 0x5b, 0x47, 0xd3, 0xf1 } \
  }

#define TPM2_MEASURED_BOOT_VARIABLE_NAME     L"MeasuredBootEnable"
#define TPM2_MEASURED_BOOT_UI_VARIABLE_NAME  L"MeasuredBootUi"
#define TPM2_MEASURED_BOOT_DEFAULT           0

#ifndef VFRCOMPILE
#define TPM2_MEASURED_BOOT_VARIABLE_ATTRIBUTES  \
  (EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS)
#endif

#pragma pack(1)

typedef struct {
  UINT8    Value;
} TPM2_MEASURED_BOOT_VAR;

typedef struct {
  UINT8    ShowCheckbox;
} TPM2_MEASURED_BOOT_UI_VAR;

#pragma pack()

#ifndef VFRCOMPILE
extern EFI_GUID  gUefiPayloadTpm2MeasuredBootGuid;
extern EFI_GUID  gUefiPayloadCorebootMeasuredBootGuid;

//
// HOB data is the TPM_ALG_* identifier coreboot used for this boot.
//
#endif

#endif
