/** @file
  This library will parse the coreboot table in memory and extract those required
  information.

  Copyright (c) 2014 - 2021, Intel Corporation. All rights reserved.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#pragma once

#include <PiPei.h>
#include <Guid/GraphicsInfoHob.h>
#include <Guid/MemoryMapInfoGuid.h>
#include <Guid/SerialPortInfoGuid.h>
#include <Guid/AcpiBoardInfoGuid.h>
#include <Guid/FirmwareInfoGuid.h>
#include <UniversalPayload/AcpiTable.h>
#include <UniversalPayload/SmbiosTable.h>
#include <Guid/TcgPhysicalPresenceGuid.h>
#include <Guid/BootMediaInfoGuid.h>
#include <Guid/TpmFifoHob.h>
#include <Guid/PciResourceHandoffHob.h>

#define GET_BOOTLOADER_PARAMETER()  PcdGet64 (PcdBootloaderParameter)

typedef RETURN_STATUS \
(*BL_MEM_INFO_CALLBACK) (
  MEMORY_MAP_ENTRY  *MemoryMapEntry,
  VOID              *Param
  );

typedef VOID \
(EFIAPI *BL_CAPSULE_CALLBACK)(
  EFI_PHYSICAL_ADDRESS  BaseAddress,
  UINT64                Length
  );

/**
  This function retrieves the parameter base address from boot loader.

  This function will get bootloader specific parameter address for UEFI payload.
  e.g. HobList pointer for Slim Bootloader, and coreboot table header for Coreboot.

  @retval NULL            Failed to find the GUID HOB.
  @retval others          GUIDed HOB data pointer.

**/
VOID *
EFIAPI
GetParameterBase (
  VOID
  );

/**
  Acquire the memory map information.

  @param  MemInfoCallback     The callback routine
  @param  Params              Pointer to the callback routine parameter

  @retval RETURN_SUCCESS     Successfully find out the memory information.
  @retval RETURN_NOT_FOUND   Failed to find the memory information.

**/
RETURN_STATUS
EFIAPI
ParseMemoryInfo (
  IN  BL_MEM_INFO_CALLBACK  MemInfoCallback,
  IN  VOID                  *Params
  );

/**
  Acquire SMBIOS table from bootloader.

  @param  SmBiosEntryPoint          Pointer to the SMBIOS structure.

  @retval RETURN_SUCCESS            Successfully find out the tables.
  @retval RETURN_NOT_FOUND          Failed to find the tables.

**/
RETURN_STATUS
EFIAPI
ParseSmbiosTable (
  OUT UINT64  *SmBiosEntryPoint
  );

/**
  Parse the boot mode from the coreboot table in memory.

  @param  Mode              Pointer to the boot mode variable

  @retval RETURN_SUCCESS     Successfully find out the memory information.
  @retval RETURN_NOT_FOUND   Failed to find the memory information.

**/
RETURN_STATUS
EFIAPI
ParseBootMode (
  OUT EFI_BOOT_MODE  *Mode
  );

/**
  Acquire ACPI table from bootloader.

  @param  AcpiTableHob              Pointer to the ACPI table info.

  @retval RETURN_SUCCESS            Successfully find out the tables.
  @retval RETURN_NOT_FOUND          Failed to find the tables.

**/
RETURN_STATUS
EFIAPI
ParseAcpiTableInfo (
  OUT UNIVERSAL_PAYLOAD_ACPI_TABLE  *AcpiTableHob
  );

/**
  Find the serial port information

  @param  SerialPortInfo     Pointer to serial port info structure

  @retval RETURN_SUCCESS     Successfully find the serial port information.
  @retval RETURN_NOT_FOUND   Failed to find the serial port information .

**/
RETURN_STATUS
EFIAPI
ParseSerialInfo (
  OUT SERIAL_PORT_INFO  *SerialPortInfo
  );

/**
  Find the video frame buffer information

  @param  GfxInfo             Pointer to the EFI_PEI_GRAPHICS_INFO_HOB structure

  @retval RETURN_SUCCESS     Successfully find the video frame buffer information.
  @retval RETURN_NOT_FOUND   Failed to find the video frame buffer information .

**/
RETURN_STATUS
EFIAPI
ParseGfxInfo (
  OUT EFI_PEI_GRAPHICS_INFO_HOB  *GfxInfo
  );

/**
  Find the video frame buffer device information

  @param  GfxDeviceInfo      Pointer to the EFI_PEI_GRAPHICS_DEVICE_INFO_HOB structure

  @retval RETURN_SUCCESS     Successfully find the video frame buffer information.
  @retval RETURN_NOT_FOUND   Failed to find the video frame buffer information .

**/
RETURN_STATUS
EFIAPI
ParseGfxDeviceInfo (
  OUT EFI_PEI_GRAPHICS_DEVICE_INFO_HOB  *GfxDeviceInfo
  );

/**
  Parse and handle the misc info provided by bootloader

  @retval RETURN_SUCCESS           The misc information was parsed successfully.
  @retval RETURN_NOT_FOUND         Could not find required misc info.
  @retval RETURN_OUT_OF_RESOURCES  Insufficant memory space.

**/
RETURN_STATUS
EFIAPI
ParseMiscInfo (
  VOID
  );

/**
  Parse firmware information passed in by bootloader

  @param  FwInfo   Information about current firmware.

  @retval RETURN_INVALID_PARAMETER  The parameter is NULL.
  @retval RETURN_SUCCESS            Successfully parsed information.
  @retval RETURN_NOT_FOUND          The information is missing.
**/
RETURN_STATUS
EFIAPI
ParseFirmwareInfo (
  OUT FIRMWARE_INFO  *FwInfo
  );

/**
  Parse update capsules passed in by bootloader

  @param  CapsuleCallback   The callback routine invoked for each capsule.

  @retval RETURN_SUCCESS    Successfully parsed capsules.
  @retval RETURN_NOT_FOUND  Failed to look up the information.
**/
RETURN_STATUS
EFIAPI
ParseCapsules (
  IN BL_CAPSULE_CALLBACK  CapsuleCallback
  );

/**
  Find the Tcg Physical Presence store information

  @param  PPIInfo       Pointer to the TCG_PHYSICAL_PRESENCE_INFO structure

  @retval RETURN_SUCCESS     Successfully find the SMM store buffer information.
  @retval RETURN_NOT_FOUND   Failed to find the SMM store buffer information .

**/
RETURN_STATUS
EFIAPI
ParseTPMPPIInfo (
  OUT TCG_PHYSICAL_PRESENCE_INFO       *PPIInfo
  );

/**
  Find the boot media (flash) layout passed in by bootloader

  @param  BootMediaInfo      Pointer to the BOOT_MEDIA_INFO structure

  @retval RETURN_SUCCESS            Successfully found the boot media information.
  @retval RETURN_INVALID_PARAMETER  The parameter is NULL.
  @retval RETURN_NOT_FOUND          Failed to find the boot media information.

**/
RETURN_STATUS
EFIAPI
ParseBootMediaInfo (
  OUT BOOT_MEDIA_INFO  *BootMediaInfo
  );

/**
  Find a CBMEM entry by id.

  @param  TableId            CBMEM id to search for.
  @param  MemTable           Base of the entry, if found.
  @param  MemTableSize       Size of the entry, if found.

  @retval RETURN_SUCCESS     The entry was found.
  @retval RETURN_INVALID_PARAMETER  MemTable is NULL.
  @retval RETURN_NOT_FOUND   No entry with this id.
**/
RETURN_STATUS
EFIAPI
ParseCbMemTable (
  IN  UINT32  TableId,
  OUT VOID    **MemTable,
  OUT UINT32  *MemTableSize
  );

/**
  Find the FIFO TPM controller coreboot probed.

  @param  Info                   Controller description, if found.

  @retval RETURN_SUCCESS            The record was found.
  @retval RETURN_INVALID_PARAMETER  Info is NULL.
  @retval RETURN_NOT_FOUND          The record is absent.

**/
RETURN_STATUS
EFIAPI
ParseTpmFifoInfo (
  OUT TPM_FIFO_INFO  *Info
  );

/**
  Find the optional PCI resource assignment table.

  @param  Hob                    Parsed table header, if found.
  @param  Roots                  Pointer to the root array inside the table.
  @param  Functions              Pointer to the function array inside the table.

  @retval RETURN_SUCCESS            The record was found and is well formed.
  @retval RETURN_INVALID_PARAMETER  An output pointer is NULL.
  @retval RETURN_NOT_FOUND          The record is absent.
  @retval RETURN_UNSUPPORTED        The record is malformed, duplicated, has no
                                    roots, has a duplicate function BDF, or has a
                                    function whose segment is absent from the
                                    root list.
**/
RETURN_STATUS
EFIAPI
ParsePciResourceHandoff (
  OUT PCI_RESOURCE_HANDOFF_HOB  *Hob,
  OUT struct cb_pci_root        **Roots,
  OUT struct cb_pci_function    **Functions
  );
