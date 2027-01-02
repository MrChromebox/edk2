/** @file
  NULL TPM 2.0 measured-boot policy. Firmware measurement stays enabled.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/Tpm2MeasuredBootLib.h>

/**
  Return TRUE if this boot has a TPM 2.0 the firmware can describe.
**/
BOOLEAN
EFIAPI
Tpm2FirmwarePresent (
  VOID
  )
{
  return FALSE;
}

/**
  Return TRUE if a measured-boot setup option applies to this boot.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootSupported (
  VOID
  )
{
  return FALSE;
}

/**
  Return TRUE if Measured Boot is enabled in NVRAM.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootEnabled (
  VOID
  )
{
  return TRUE;
}

/**
  Return TRUE if firmware should measure this boot.

  Other platforms keep the historical Tcg2 measurement path.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootActive (
  VOID
  )
{
  return TRUE;
}

/**
  Seed MeasuredBootEnable with the default if NVRAM has no value yet.
  An existing value stored with other attributes is recreated with the
  current ones, because UEFI rejects writes that change attributes.
**/
VOID
EFIAPI
Tpm2MeasuredBootSeedDefault (
  VOID
  )
{
}

/**
  Return TRUE if a previous firmware stage recorded a measured-boot hash alg.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootGetCorebootAlg (
  OUT UINT16  *Alg
  )
{
  return FALSE;
}

/**
  Return TRUE if the platform fixes the TPM device, its interface, and the
  ACPI and physical presence versions, so setup should not offer them.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootFixedPlatform (
  VOID
  )
{
  return FALSE;
}

/**
  Return TRUE if the platform provides a TPM 2.0 physical presence interface.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootPpAvailable (
  VOID
  )
{
  return TRUE;
}

/**
  Return TRUE if an application in a firmware volume is already covered by
  an earlier measurement, so it needs no measurement of its own.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootSkipFvImage (
  IN CONST EFI_GUID  *FileGuid
  )
{
  return FALSE;
}
