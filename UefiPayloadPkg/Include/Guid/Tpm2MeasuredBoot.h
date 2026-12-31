/** @file
  HOB that records the hash algorithm coreboot used for measured boot.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef TPM2_MEASURED_BOOT_H_
#define TPM2_MEASURED_BOOT_H_

#define COREBOOT_MEASURED_BOOT_GUID \
  { \
    0x7e4c1a92, 0x3b58, 0x4d6f, { 0x9a, 0x21, 0x0c, 0x8e, 0x5b, 0x47, 0xd3, 0xf1 } \
  }

#ifndef VFRCOMPILE
extern EFI_GUID  gUefiPayloadCorebootMeasuredBootGuid;

//
// HOB data is the TPM_ALG_* identifier coreboot used for this boot.
//
#endif

#endif
