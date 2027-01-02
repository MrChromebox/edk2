/** @file
  Platform policy for optional TPM 2.0 firmware measured boot.

  The Null instance keeps default Tcg2 measurement. A platform instance may
  gate measurement on a firmware setup option.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef TPM2_MEASURED_BOOT_LIB_H_
#define TPM2_MEASURED_BOOT_LIB_H_

/**
  Return TRUE if this boot has a TPM 2.0 the firmware can describe.
**/
BOOLEAN
EFIAPI
Tpm2FirmwarePresent (
  VOID
  );

/**
  Return TRUE if a measured-boot setup option applies to this boot.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootSupported (
  VOID
  );

/**
  Return TRUE if Measured Boot is enabled in NVRAM.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootEnabled (
  VOID
  );

/**
  Return TRUE if firmware should measure this boot.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootActive (
  VOID
  );

/**
  Seed MeasuredBootEnable with the default if NVRAM has no value yet.
  An existing value stored with other attributes is recreated with the
  current ones, because UEFI rejects writes that change attributes.
**/
VOID
EFIAPI
Tpm2MeasuredBootSeedDefault (
  VOID
  );

/**
  Return TRUE if a previous firmware stage recorded a measured-boot hash alg.

  @param[out] Alg  TPM_ALG_* identifier used for that log.

  @retval TRUE   Alg was written.
  @retval FALSE  No recorded algorithm is available.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootGetCorebootAlg (
  OUT UINT16  *Alg
  );

/**
  Return TRUE if the platform fixes the TPM device, its interface, and the
  ACPI and physical presence versions, so setup should not offer them.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootFixedPlatform (
  VOID
  );

/**
  Return TRUE if the platform provides a TPM 2.0 physical presence interface.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootPpAvailable (
  VOID
  );

/**
  Return TRUE if an application in a firmware volume is already covered by
  an earlier measurement, so it needs no measurement of its own.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootSkipFvImage (
  IN CONST EFI_GUID  *FileGuid
  );

#endif
