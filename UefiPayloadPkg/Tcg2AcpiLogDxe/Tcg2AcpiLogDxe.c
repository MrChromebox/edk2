/** @file
  Point the coreboot TPM2 ACPI log at the Tcg2Dxe event log.

  coreboot publishes a TPM2 table whose LASA still names the CBMEM log.
  Tcg2Dxe allocates its own ACPI NVS log and records the address in
  PcdTpm2AcpiTableLasa. Linux prefers the ACPI log, so this driver
  rewrites LAML/LASA after Tcg2Dxe starts.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <IndustryStandard/Acpi.h>
#include <IndustryStandard/Tpm2Acpi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

/**
  Update LAML/LASA on one TPM2 ACPI table and refresh the checksum.
**/
STATIC
VOID
PatchTpm2AcpiLog (
  IN EFI_ACPI_DESCRIPTION_HEADER  *Header,
  IN UINT32                       Laml,
  IN UINT64                       Lasa
  )
{
  EFI_TPM2_ACPI_TABLE_V4  *Tpm2V4;
  EFI_TPM2_ACPI_TABLE_V5  *Tpm2V5;

  if (Header->Revision == EFI_TPM2_ACPI_TABLE_REVISION_4) {
    if (Header->Length < sizeof (EFI_TPM2_ACPI_TABLE_V4)) {
      DEBUG ((DEBUG_WARN, "TPM2: ACPI table too small for LAML/LASA\n"));
      return;
    }

    Tpm2V4       = (EFI_TPM2_ACPI_TABLE_V4 *)Header;
    Tpm2V4->Laml = Laml;
    Tpm2V4->Lasa = Lasa;
  } else if (Header->Revision >= EFI_TPM2_ACPI_TABLE_REVISION_5) {
    if (Header->Length < sizeof (EFI_TPM2_ACPI_TABLE_V5)) {
      DEBUG ((DEBUG_WARN, "TPM2: ACPI table too small for LAML/LASA\n"));
      return;
    }

    Tpm2V5       = (EFI_TPM2_ACPI_TABLE_V5 *)Header;
    Tpm2V5->Laml = Laml;
    Tpm2V5->Lasa = Lasa;
  } else {
    DEBUG ((DEBUG_WARN, "TPM2: ACPI revision %u has no LASA\n", Header->Revision));
    return;
  }

  Header->Checksum = 0;
  Header->Checksum = CalculateCheckSum8 ((UINT8 *)Header, Header->Length);
  DEBUG ((DEBUG_INFO, "TPM2: ACPI LASA 0x%lx LAML 0x%x\n", Lasa, Laml));
}

/**
  Patch every installed TPM2 table so the OS reads the Tcg2Dxe log.
**/
EFI_STATUS
EFIAPI
Tcg2AcpiLogDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_ACPI_COMMON_HEADER  *Table;
  UINT32                  Laml;
  UINT64                  Lasa;

  Laml = PcdGet32 (PcdTpm2AcpiTableLaml);
  Lasa = PcdGet64 (PcdTpm2AcpiTableLasa);
  if ((Laml == 0) || (Lasa == 0)) {
    DEBUG ((DEBUG_WARN, "TPM2: Tcg2Dxe did not publish an ACPI log area\n"));
    return EFI_NOT_FOUND;
  }

  Table = EfiLocateFirstAcpiTable (EFI_ACPI_5_0_TRUSTED_COMPUTING_PLATFORM_2_TABLE_SIGNATURE);
  if (Table == NULL) {
    return EFI_NOT_FOUND;
  }

  while (Table != NULL) {
    PatchTpm2AcpiLog ((EFI_ACPI_DESCRIPTION_HEADER *)Table, Laml, Lasa);
    Table = EfiLocateNextAcpiTable (
              EFI_ACPI_5_0_TRUSTED_COMPUTING_PLATFORM_2_TABLE_SIGNATURE,
              Table
              );
  }

  return EFI_SUCCESS;
}
