/** @file
  Shared TPM 2.0 measured-boot policy for GSC and discrete TPMs.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Guid/AcpiBoardInfoGuid.h>
#include <Guid/TcgPhysicalPresenceGuid.h>
#include <Guid/Tpm2MeasuredBoot.h>
#include <Guid/TpmFifoHob.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/Tpm2MeasuredBootLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

/**
  Return TRUE if this boot has a TPM 2.0 the payload can describe.
**/
BOOLEAN
EFIAPI
Tpm2FirmwarePresent (
  VOID
  )
{
  EFI_HOB_GUID_TYPE  *GuidHob;
  ACPI_BOARD_INFO    *AcpiBoardInfo;

  if (GetFirstGuidHob (&gUefiPayloadTpmFifoHobGuid) != NULL) {
    return TRUE;
  }

  GuidHob = GetFirstGuidHob (&gUefiAcpiBoardInfoGuid);
  if (GuidHob == NULL) {
    return FALSE;
  }

  AcpiBoardInfo = (ACPI_BOARD_INFO *)GET_GUID_HOB_DATA (GuidHob);
  return (BOOLEAN)((AcpiBoardInfo->TPM20Present != 0) &&
                   (AcpiBoardInfo->TPM12Present == 0));
}

/**
  Return TRUE if coreboot measured boot ran and this boot has a TPM 2.0.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootSupported (
  VOID
  )
{
  return (BOOLEAN)((GetFirstGuidHob (&gUefiPayloadCorebootMeasuredBootGuid) != NULL) &&
                   Tpm2FirmwarePresent ());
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
  EFI_STATUS  Status;
  UINTN       DataSize;
  UINT8       Value;

  Value    = TPM2_MEASURED_BOOT_DEFAULT;
  DataSize = sizeof (Value);
  Status   = gRT->GetVariable (
                    TPM2_MEASURED_BOOT_VARIABLE_NAME,
                    &gUefiPayloadTpm2MeasuredBootGuid,
                    NULL,
                    &DataSize,
                    &Value
                    );
  if (EFI_ERROR (Status) || (DataSize != sizeof (Value))) {
    return FALSE;
  }

  return (BOOLEAN)(Value != 0);
}

/**
  Return TRUE if firmware should measure this boot.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootActive (
  VOID
  )
{
  return (BOOLEAN)(Tpm2MeasuredBootSupported () && Tpm2MeasuredBootEnabled ());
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
  EFI_STATUS  Status;
  UINTN       DataSize;
  UINT32      Attributes;
  UINT8       Value;

  DataSize   = sizeof (Value);
  Attributes = 0;
  Value      = TPM2_MEASURED_BOOT_DEFAULT;
  Status     = gRT->GetVariable (
                      TPM2_MEASURED_BOOT_VARIABLE_NAME,
                      &gUefiPayloadTpm2MeasuredBootGuid,
                      &Attributes,
                      &DataSize,
                      &Value
                      );
  if (!EFI_ERROR (Status) && (DataSize == sizeof (Value)) &&
      (Attributes == TPM2_MEASURED_BOOT_VARIABLE_ATTRIBUTES))
  {
    return;
  }

  if (!EFI_ERROR (Status) || (Status == EFI_BUFFER_TOO_SMALL)) {
    //
    // Earlier firmware stored this variable with runtime access, and the OS
    // could replace it. Keep a valid value and drop the old copy so setup
    // can write it with the current attributes.
    //
    if (EFI_ERROR (Status) || (DataSize != sizeof (Value))) {
      Value = TPM2_MEASURED_BOOT_DEFAULT;
    }

    Status = gRT->SetVariable (
                    TPM2_MEASURED_BOOT_VARIABLE_NAME,
                    &gUefiPayloadTpm2MeasuredBootGuid,
                    0,
                    0,
                    NULL
                    );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_WARN, "%a: failed to remove old MeasuredBootEnable: %r\n", __func__, Status));
      return;
    }

    Status = EFI_NOT_FOUND;
  }

  if (Status == EFI_NOT_FOUND) {
    Status = gRT->SetVariable (
                    TPM2_MEASURED_BOOT_VARIABLE_NAME,
                    &gUefiPayloadTpm2MeasuredBootGuid,
                    TPM2_MEASURED_BOOT_VARIABLE_ATTRIBUTES,
                    sizeof (Value),
                    &Value
                    );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_WARN, "%a: failed to seed MeasuredBootEnable: %r\n", __func__, Status));
    }
  }
}

/**
  Return TRUE if coreboot measured boot ran, and store the TPM_ALG_* used.
**/
BOOLEAN
EFIAPI
Tpm2MeasuredBootGetCorebootAlg (
  OUT UINT16  *Alg
  )
{
  EFI_HOB_GUID_TYPE  *GuidHob;

  if (Alg == NULL) {
    return FALSE;
  }

  GuidHob = GetFirstGuidHob (&gUefiPayloadCorebootMeasuredBootGuid);
  if ((GuidHob == NULL) || (GET_GUID_HOB_DATA_SIZE (GuidHob) < sizeof (UINT16))) {
    return FALSE;
  }

  *Alg = *(UINT16 *)GET_GUID_HOB_DATA (GuidHob);
  return TRUE;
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
  return TRUE;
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
  EFI_HOB_GUID_TYPE           *GuidHob;
  TCG_PHYSICAL_PRESENCE_INFO  *Info;

  GuidHob = GetFirstGuidHob (&gEfiTcgPhysicalPresenceInfoHobGuid);
  if (GuidHob == NULL) {
    return FALSE;
  }

  Info = (TCG_PHYSICAL_PRESENCE_INFO *)GET_GUID_HOB_DATA (GuidHob);
  return (BOOLEAN)((Info->PpiAddress != 0) && (Info->PpiAddress != MAX_UINT32) &&
                   (Info->TpmVersion == UEFIPAYLOAD_TPM_VERSION_2) &&
                   ((Info->PpiVersion == UEFIPAYLOAD_TPM_PPI_VERSION_NONE) ||
                    (Info->PpiVersion == UEFIPAYLOAD_TPM_PPI_VERSION_1_30)));
}

//
// Built-in setup menus and UEFI Shell. coreboot measures the whole payload,
// so measuring these again would only make PCR 4 depend on menu use.
//
STATIC CONST EFI_GUID  mSkipFvImages[] = {
  { 0x462caa21, 0x7614, 0x4503, { 0x83, 0x6e, 0x8a, 0xb6, 0xf4, 0x66, 0x23, 0x31 }
  },                                                                            // UiApp
  { 0xeec25bdc, 0x67f2, 0x4d95, { 0xb1, 0xd5, 0xf8, 0x1b, 0x20, 0x39, 0xd1, 0x1d }
  },                                                                            // BootManagerMenuApp
  { 0x7c04a583, 0x9e3e, 0x4f1c, { 0xad, 0x65, 0xe0, 0x52, 0x68, 0xd0, 0xb4, 0xd1 }
  }                                                                             // Shell
};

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
  UINTN  Index;

  for (Index = 0; Index < ARRAY_SIZE (mSkipFvImages); Index++) {
    if (CompareGuid (FileGuid, &mSkipFvImages[Index])) {
      return TRUE;
    }
  }

  return FALSE;
}
