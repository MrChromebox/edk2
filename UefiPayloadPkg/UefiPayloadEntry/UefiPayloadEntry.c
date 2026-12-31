/** @file

  Copyright (c) 2014 - 2021, Intel Corporation. All rights reserved.<BR>
  Copyright (C) 2025 Advanced Micro Devices, Inc. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Guid/MemoryTypeInformation.h>
#include <Library/BaseArchLibSupport.h>
#include "UefiPayloadEntry.h"

#define MAX_MEMORY_MAP_ENTRIES  256

typedef struct {
  UINT64     Base;
  UINT64     Size;
  UINT8      Type;
  BOOLEAN    IsDram;
} PAYLOAD_MEMORY_RANGE;

STATIC PAYLOAD_MEMORY_RANGE  mMemoryRanges[MAX_MEMORY_MAP_ENTRIES];
STATIC UINTN                 mMemoryRangeCount   = 0;
STATIC BOOLEAN               mPayloadSerialReady = FALSE;

STATIC
BOOLEAN
MemoryRangeIsDram (
  IN UINT64  Base,
  IN UINT64  Size
  );

STATIC
EFI_STATUS
VerifyPciHandoffEcam (
  IN ACPI_BOARD_INFO  *AcpiBoardInfo
  );

EFI_MEMORY_TYPE_INFORMATION  mDefaultMemoryTypeInformation[] = {
  { EfiACPIReclaimMemory,   FixedPcdGet32 (PcdMemoryTypeEfiACPIReclaimMemory)   },
  { EfiACPIMemoryNVS,       FixedPcdGet32 (PcdMemoryTypeEfiACPIMemoryNVS)       },
  { EfiReservedMemoryType,  FixedPcdGet32 (PcdMemoryTypeEfiReservedMemoryType)  },
  { EfiRuntimeServicesData, FixedPcdGet32 (PcdMemoryTypeEfiRuntimeServicesData) },
  { EfiRuntimeServicesCode, FixedPcdGet32 (PcdMemoryTypeEfiRuntimeServicesCode) },
  { EfiMaxMemoryType,       0                                                   }
};

/**
   Callback function to build resource descriptor HOB

   This function build a HOB based on the memory map entry info.
   It creates only EFI_RESOURCE_MEMORY_MAPPED_IO and EFI_RESOURCE_MEMORY_RESERVED
   resources.

   @param MemoryMapEntry         Memory map entry info got from bootloader.
   @param Params                 A pointer to ACPI_BOARD_INFO.

  @retval EFI_SUCCESS            Successfully build a HOB.
  @retval EFI_INVALID_PARAMETER  Invalid parameter provided.
**/
EFI_STATUS
MemInfoCallbackMmio (
  IN MEMORY_MAP_ENTRY  *MemoryMapEntry,
  IN VOID              *Params
  )
{
  EFI_PHYSICAL_ADDRESS         Base;
  EFI_RESOURCE_TYPE            Type;
  UINT64                       Size;
  EFI_RESOURCE_ATTRIBUTE_TYPE  Attribute;
  ACPI_BOARD_INFO              *AcpiBoardInfo;

  AcpiBoardInfo = (ACPI_BOARD_INFO *)Params;
  if (AcpiBoardInfo == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  //
  // Skip types already handled in MemInfoCallback
  //
  if ((MemoryMapEntry->Type == E820_RAM) || (MemoryMapEntry->Type == E820_ACPI) ||
      (MemoryMapEntry->Type == E820_NVS))
  {
    return EFI_SUCCESS;
  }

  if ((AcpiBoardInfo->PcieBaseSize != 0) &&
      (MemoryMapEntry->Base == AcpiBoardInfo->PcieBaseAddress))
  {
    //
    // ECAM must remain MMIO in the GCD map so DXE PCI config access works.
    // DxeCore reports this range as reserved in the final UEFI memory map.
    //
    Type = EFI_RESOURCE_MEMORY_MAPPED_IO;
  } else if (MemoryRangeIsDram (MemoryMapEntry->Base, MemoryMapEntry->Size)) {
    //
    // Reserved ranges inside or beside RAM stay reserved DRAM.
    //
    Type = EFI_RESOURCE_MEMORY_RESERVED;
  } else {
    //
    // Reserved ranges in a hole or in the PCI/MMIO window stay MMIO.
    //
    Type = EFI_RESOURCE_MEMORY_MAPPED_IO;
  }

  Base = MemoryMapEntry->Base;
  Size = MemoryMapEntry->Size;

  Attribute = EFI_RESOURCE_ATTRIBUTE_PRESENT |
              EFI_RESOURCE_ATTRIBUTE_INITIALIZED |
              EFI_RESOURCE_ATTRIBUTE_TESTED |
              EFI_RESOURCE_ATTRIBUTE_UNCACHEABLE |
              EFI_RESOURCE_ATTRIBUTE_WRITE_COMBINEABLE |
              EFI_RESOURCE_ATTRIBUTE_WRITE_THROUGH_CACHEABLE |
              EFI_RESOURCE_ATTRIBUTE_WRITE_BACK_CACHEABLE;

  BuildResourceDescriptorHob (Type, Attribute, (EFI_PHYSICAL_ADDRESS)Base, Size);
  DEBUG ((DEBUG_INFO, "buildhob: base = 0x%lx, size = 0x%lx, type = 0x%x\n", Base, Size, Type));

  if ((AcpiBoardInfo->PcieBaseSize != 0) &&
      (MemoryMapEntry->Base == AcpiBoardInfo->PcieBaseAddress))
  {
    BuildMemoryAllocationHob (Base, Size, EfiReservedMemoryType);
  } else if ((MemoryMapEntry->Type == E820_UNUSABLE) ||
      (MemoryMapEntry->Type == E820_DISABLED))
  {
    BuildMemoryAllocationHob (Base, Size, EfiUnusableMemory);
  } else if (MemoryMapEntry->Type == E820_PMEM) {
    BuildMemoryAllocationHob (Base, Size, EfiPersistentMemory);
  }

  return EFI_SUCCESS;
}

/**
  Return TRUE if Type is usable DRAM, ACPI reclaim, or ACPI NVS.

  @param Type  E820-style memory type from the bootloader map.
**/
STATIC
BOOLEAN
MemoryTypeIsDramSeed (
  IN UINT8  Type
  )
{
  return (BOOLEAN)((Type == E820_RAM) || (Type == E820_ACPI) || (Type == E820_NVS));
}

/**
  Return TRUE if two ranges overlap or sit immediately beside each other.

  @param Base1  Start of the first range.
  @param Size1  Size of the first range.
  @param Base2  Start of the second range.
  @param Size2  Size of the second range.
**/
STATIC
BOOLEAN
MemoryRangesTouch (
  IN UINT64  Base1,
  IN UINT64  Size1,
  IN UINT64  Base2,
  IN UINT64  Size2
  )
{
  UINT64  End1;
  UINT64  End2;

  if ((Size1 == 0) || (Size2 == 0)) {
    return FALSE;
  }

  if ((Base1 > (MAX_UINT64 - Size1)) || (Base2 > (MAX_UINT64 - Size2))) {
    return FALSE;
  }

  End1 = Base1 + Size1;
  End2 = Base2 + Size2;
  return (BOOLEAN)((Base1 <= End2) && (Base2 <= End1));
}

/**
  Return TRUE if a reserved range touches DRAM for classification.

  Adjacency across the 4 GiB boundary is ignored. Systems with more than
  4 GiB of RAM start high DRAM at 4 GiB, and the SPI flash window sits
  immediately below that address. Treating that adjacency as DRAM would
  publish the flash window as reserved memory, and SMMSTORE would then
  fail to map it as MMIO.

  @param Base      Start of the reserved range.
  @param Size      Size of the reserved range.
  @param DramBase  Start of a DRAM range.
  @param DramSize  Size of a DRAM range.
**/
STATIC
BOOLEAN
MemoryRangeTouchesDram (
  IN UINT64  Base,
  IN UINT64  Size,
  IN UINT64  DramBase,
  IN UINT64  DramSize
  )
{
  UINT64  End;
  UINT64  DramEnd;

  if (!MemoryRangesTouch (Base, Size, DramBase, DramSize)) {
    return FALSE;
  }

  End     = Base + Size;
  DramEnd = DramBase + DramSize;

  if (((End <= BASE_4GB) && (DramBase >= BASE_4GB)) ||
      ((Base >= BASE_4GB) && (DramEnd <= BASE_4GB)))
  {
    return FALSE;
  }

  return TRUE;
}

/**
  Collect one bootloader memory-map entry for later DRAM/MMIO classification.

  @param MemoryMapEntry  Memory map entry info from the bootloader.
  @param Params          Unused.

  @retval EFI_SUCCESS            Entry stored.
  @retval EFI_OUT_OF_RESOURCES   Map exceeds the local range table.
**/
STATIC
EFI_STATUS
CollectMemoryMapCallback (
  IN MEMORY_MAP_ENTRY  *MemoryMapEntry,
  IN VOID              *Params
  )
{
  if (mMemoryRangeCount >= MAX_MEMORY_MAP_ENTRIES) {
    return EFI_OUT_OF_RESOURCES;
  }

  mMemoryRanges[mMemoryRangeCount].Base   = MemoryMapEntry->Base;
  mMemoryRanges[mMemoryRangeCount].Size   = MemoryMapEntry->Size;
  mMemoryRanges[mMemoryRangeCount].Type   = (UINT8)MemoryMapEntry->Type;
  mMemoryRanges[mMemoryRangeCount].IsDram = MemoryTypeIsDramSeed ((UINT8)MemoryMapEntry->Type);
  mMemoryRangeCount++;
  return EFI_SUCCESS;
}

/**
  Mark reserved ranges that touch DRAM, including stacked reserved ranges.
**/
STATIC
VOID
ClassifyMemoryMapDram (
  VOID
  )
{
  BOOLEAN  Changed;
  UINTN    Index;
  UINTN    Other;

  Changed = TRUE;
  while (Changed) {
    Changed = FALSE;
    for (Index = 0; Index < mMemoryRangeCount; Index++) {
      if (mMemoryRanges[Index].IsDram) {
        continue;
      }

      for (Other = 0; Other < mMemoryRangeCount; Other++) {
        if (!mMemoryRanges[Other].IsDram) {
          continue;
        }

        if (MemoryRangeTouchesDram (
              mMemoryRanges[Index].Base,
              mMemoryRanges[Index].Size,
              mMemoryRanges[Other].Base,
              mMemoryRanges[Other].Size
              ))
        {
          mMemoryRanges[Index].IsDram = TRUE;
          Changed                     = TRUE;
          break;
        }
      }
    }
  }
}

/**
  Return TRUE if the given range was classified as DRAM.

  @param Base  Start of the range.
  @param Size  Size of the range.
**/
STATIC
BOOLEAN
MemoryRangeIsDram (
  IN UINT64  Base,
  IN UINT64  Size
  )
{
  UINTN  Index;

  for (Index = 0; Index < mMemoryRangeCount; Index++) {
    if ((mMemoryRanges[Index].Base == Base) && (mMemoryRanges[Index].Size == Size)) {
      return mMemoryRanges[Index].IsDram;
    }
  }

  return FALSE;
}

/**
  Collect the bootloader memory map and classify reserved DRAM versus MMIO.

  @retval EFI_SUCCESS  Map collected and classified.
  @retval Others       ParseMemoryInfo failed.
**/
STATIC
EFI_STATUS
CollectAndClassifyMemoryMap (
  VOID
  )
{
  EFI_STATUS  Status;

  mMemoryRangeCount = 0;
  Status            = ParseMemoryInfo (CollectMemoryMapCallback, NULL);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  ClassifyMemoryMapDram ();
  return EFI_SUCCESS;
}

/**
  Return TRUE if [Base, Base + Size) is covered entirely by usable RAM.

  @param Base  Start of the firmware workspace.
  @param Size  Size of the firmware workspace.
**/
STATIC
BOOLEAN
FirmwareWorkspaceIsUsableRam (
  IN UINT64  Base,
  IN UINT64  Size
  )
{
  UINT64  Cursor;
  UINT64  End;
  UINTN    Index;
  BOOLEAN  Progress;

  if ((Size == 0) || (Base > (MAX_UINT64 - Size))) {
    return FALSE;
  }

  if ((sizeof (UINTN) == 4) && ((Base + Size) > 0x100000000ULL)) {
    return FALSE;
  }

  Cursor = Base;
  End    = Base + Size;
  while (Cursor < End) {
    Progress = FALSE;
    for (Index = 0; Index < mMemoryRangeCount; Index++) {
      if (mMemoryRanges[Index].Type != E820_RAM) {
        continue;
      }

      if ((mMemoryRanges[Index].Size == 0) ||
          (mMemoryRanges[Index].Base > (MAX_UINT64 - mMemoryRanges[Index].Size)))
      {
        continue;
      }

      if ((Cursor >= mMemoryRanges[Index].Base) &&
          (Cursor < (mMemoryRanges[Index].Base + mMemoryRanges[Index].Size)))
      {
        Cursor   = mMemoryRanges[Index].Base + mMemoryRanges[Index].Size;
        Progress = TRUE;
        break;
      }
    }

    if (!Progress) {
      return FALSE;
    }
  }

  return TRUE;
}

/**
  Choose a 64 MiB firmware workspace in usable RAM.

  Prefer the 1 MiB-aligned address immediately after the payload FV so
  maps with contiguous RAM keep the same S4 footprint. If that range is
  split by reserved DRAM, use the lowest later 1 MiB-aligned usable RAM
  window of the same size.

  @param HobMemBase  On success, start of the firmware workspace.
  @param HobMemTop   On success, end of the firmware workspace.

  @retval TRUE   A usable workspace was found.
  @retval FALSE  No usable RAM window is large enough.
**/
STATIC
BOOLEAN
FindFirmwareWorkspace (
  OUT UINTN  *HobMemBase,
  OUT UINTN  *HobMemTop
  )
{
  UINT64   Preferred;
  UINT64   Size;
  UINT64   Candidate;
  UINT64   Best;
  UINT64   RangeBase;
  UINT64   RangeEnd;
  UINTN    Index;
  BOOLEAN  Found;

  Size      = FixedPcdGet32 (PcdSystemMemoryUefiRegionSize);
  Preferred = ALIGN_VALUE (
                (UINT64)PcdGet32 (PcdPayloadFdMemBase) + PcdGet32 (PcdPayloadFdMemSize),
                SIZE_1MB
                );

  if (FirmwareWorkspaceIsUsableRam (Preferred, Size)) {
    *HobMemBase = (UINTN)Preferred;
    *HobMemTop  = (UINTN)(Preferred + Size);
    return TRUE;
  }

  Found = FALSE;
  Best  = 0;
  for (Index = 0; Index < mMemoryRangeCount; Index++) {
    if (mMemoryRanges[Index].Type != E820_RAM) {
      continue;
    }

    if ((mMemoryRanges[Index].Size == 0) ||
        (mMemoryRanges[Index].Base > (MAX_UINT64 - mMemoryRanges[Index].Size)))
    {
      continue;
    }

    RangeBase = mMemoryRanges[Index].Base;
    RangeEnd  = RangeBase + mMemoryRanges[Index].Size;
    Candidate = RangeBase;
    if (Candidate < Preferred) {
      Candidate = Preferred;
    }

    Candidate = ALIGN_VALUE (Candidate, SIZE_1MB);
    if ((Candidate < RangeBase) || (Candidate > (MAX_UINT64 - Size))) {
      continue;
    }

    if ((Candidate + Size) > RangeEnd) {
      continue;
    }

    if (!FirmwareWorkspaceIsUsableRam (Candidate, Size)) {
      continue;
    }

    if (!Found || (Candidate < Best)) {
      Best  = Candidate;
      Found = TRUE;
    }
  }

  if (!Found) {
    return FALSE;
  }

  *HobMemBase = (UINTN)Best;
  *HobMemTop  = (UINTN)(Best + Size);
  return TRUE;
}

/**
  Bring up payload serial output from the coreboot UART record.

  Serial PCDs are programmed before library constructors so DEBUG works
  even when the HOB list does not exist yet. After HOBs are available the
  serial GUID HOB is published for DXE.
**/
STATIC
VOID
InitPayloadSerial (
  VOID
  )
{
  EFI_STATUS                          Status;
  SERIAL_PORT_INFO                    SerialPortInfo;
  UNIVERSAL_PAYLOAD_SERIAL_PORT_INFO  *UniversalSerialPort;

  Status = ParseSerialInfo (&SerialPortInfo);
  if (!EFI_ERROR (Status)) {
    if (GetHobList () != NULL) {
      if (GetFirstGuidHob (&gUniversalPayloadSerialPortInfoGuid) == NULL) {
        UniversalSerialPort = BuildGuidHob (&gUniversalPayloadSerialPortInfoGuid, sizeof (UNIVERSAL_PAYLOAD_SERIAL_PORT_INFO));
        ASSERT (UniversalSerialPort != NULL);
        UniversalSerialPort->Header.Revision = UNIVERSAL_PAYLOAD_SERIAL_PORT_INFO_REVISION;
        UniversalSerialPort->Header.Length   = sizeof (UNIVERSAL_PAYLOAD_SERIAL_PORT_INFO);
        UniversalSerialPort->UseMmio         = (SerialPortInfo.Type == 1) ? FALSE : TRUE;
        UniversalSerialPort->RegisterBase    = SerialPortInfo.BaseAddr;
        UniversalSerialPort->BaudRate        = SerialPortInfo.Baud;
        UniversalSerialPort->RegisterStride  = (UINT8)SerialPortInfo.RegWidth;
      }
    }

    Status = PcdSetBoolS (PcdSerialUseMmio, (BOOLEAN)(SerialPortInfo.Type != 1));
    ASSERT_EFI_ERROR (Status);
    Status = PcdSet64S (PcdSerialRegisterBase, SerialPortInfo.BaseAddr);
    ASSERT_EFI_ERROR (Status);
    Status = PcdSet32S (PcdSerialBaudRate, SerialPortInfo.Baud);
    ASSERT_EFI_ERROR (Status);
    Status = PcdSet32S (PcdSerialRegisterStride, SerialPortInfo.RegWidth);
    ASSERT_EFI_ERROR (Status);
    if (SerialPortInfo.InputHertz > 0) {
      Status = PcdSet32S (PcdSerialClockRate, SerialPortInfo.InputHertz);
      ASSERT_EFI_ERROR (Status);
    }
  }

  if (!mPayloadSerialReady) {
    ProcessLibraryConstructorList ();
    mPayloadSerialReady = TRUE;
  }
}

/**
  Return the aligned Memory Type Information bin size for the PCD quotas.

  @return  Bin size in bytes, including runtime allocation padding.
**/
STATIC
UINT64
CalculateMemoryTypeInformationBinSize (
  VOID
  )
{
  UINTN            Index;
  UINT64           TotalSize;
  UINT64           Granularity;
  UINT32           Pages;
  EFI_MEMORY_TYPE  Type;

  TotalSize = 0;
  for (Index = 0; mDefaultMemoryTypeInformation[Index].Type != EfiMaxMemoryType; Index++) {
    Pages = mDefaultMemoryTypeInformation[Index].NumberOfPages;
    if (Pages == 0) {
      continue;
    }

    Type        = (EFI_MEMORY_TYPE)mDefaultMemoryTypeInformation[Index].Type;
    Granularity = DEFAULT_PAGE_ALLOCATION_GRANULARITY;
    if ((Type == EfiReservedMemoryType) ||
        (Type == EfiACPIMemoryNVS) ||
        (Type == EfiRuntimeServicesCode) ||
        (Type == EfiRuntimeServicesData))
    {
      Granularity = RUNTIME_PAGE_ALLOCATION_GRANULARITY;
    }

    Pages      = (UINT32)EFI_SIZE_TO_PAGES (ALIGN_VALUE (EFI_PAGES_TO_SIZE ((UINTN)Pages), Granularity));
    TotalSize += EFI_PAGES_TO_SIZE ((UINTN)Pages);
    TotalSize  = ALIGN_VALUE (TotalSize, Granularity);
  }

  return TotalSize;
}

/**
   Callback function to build resource descriptor HOB

   This function build a HOB based on the memory map entry info.
   Only add EFI_RESOURCE_SYSTEM_MEMORY.

   @param MemoryMapEntry         Memory map entry info got from bootloader.
   @param Params                 Not used for now.

  @retval RETURN_SUCCESS        Successfully build a HOB.
**/
EFI_STATUS
MemInfoCallback (
  IN MEMORY_MAP_ENTRY  *MemoryMapEntry,
  IN VOID              *Params
  )
{
  EFI_PHYSICAL_ADDRESS         Base;
  EFI_RESOURCE_TYPE            Type;
  UINT64                       Size;
  EFI_RESOURCE_ATTRIBUTE_TYPE  Attribute;

  //
  // Skip everything not known to be usable DRAM.
  // It will be added later.
  //
  if ((MemoryMapEntry->Type != E820_RAM) && (MemoryMapEntry->Type != E820_ACPI) &&
      (MemoryMapEntry->Type != E820_NVS))
  {
    return RETURN_SUCCESS;
  }

  Type = EFI_RESOURCE_SYSTEM_MEMORY;
  Base = MemoryMapEntry->Base;
  Size = MemoryMapEntry->Size;

  Attribute = EFI_RESOURCE_ATTRIBUTE_PRESENT |
              EFI_RESOURCE_ATTRIBUTE_INITIALIZED |
              EFI_RESOURCE_ATTRIBUTE_TESTED |
              EFI_RESOURCE_ATTRIBUTE_UNCACHEABLE |
              EFI_RESOURCE_ATTRIBUTE_WRITE_COMBINEABLE |
              EFI_RESOURCE_ATTRIBUTE_WRITE_THROUGH_CACHEABLE |
              EFI_RESOURCE_ATTRIBUTE_WRITE_BACK_CACHEABLE;

  BuildResourceDescriptorHob (Type, Attribute, (EFI_PHYSICAL_ADDRESS)Base, Size);
  DEBUG ((DEBUG_INFO, "buildhob: base = 0x%lx, size = 0x%lx, type = 0x%x\n", Base, Size, Type));

  if (MemoryMapEntry->Type == E820_ACPI) {
    BuildMemoryAllocationHob (Base, Size, EfiACPIReclaimMemory);
  } else if (MemoryMapEntry->Type == E820_NVS) {
    BuildMemoryAllocationHob (Base, Size, EfiACPIMemoryNVS);
  }

  return RETURN_SUCCESS;
}

/**
  It will build HOBs based on information from bootloaders.

  @retval EFI_SUCCESS        If it completed successfully.
  @retval Others             If it failed to build required HOBs.
**/
EFI_STATUS
BuildHobFromBl (
  IN OUT EFI_HOB_HANDOFF_INFO_TABLE  *HobInfo
  )
{
  EFI_STATUS                        Status;
  ACPI_BOARD_INFO                   *AcpiBoardInfo;
  SMMSTORE_INFO                     SmmStoreInfo;
  SMMSTORE_INFO                     *NewSmmStoreInfo;
  FIRMWARE_INFO                     FirmwareInfo;
  FIRMWARE_INFO                     *NewFirmwareInfo;
  TCG_PHYSICAL_PRESENCE_INFO        PhysicalPresenceInfo;
  TCG_PHYSICAL_PRESENCE_INFO        *NewPhysicalPresenceInfo;
  TPM_FIFO_INFO                     TpmFifo;
  TPM_FIFO_INFO                     *NewTpmFifo;
  PCI_RESOURCE_HANDOFF_HOB          PciHandoff;
  PCI_RESOURCE_HANDOFF_HOB          *NewPciHandoff;
  struct cb_pci_root                *PciRoots;
  struct cb_pci_function            *PciFunctions;
  UINTN                             PciHobSize;
  BOOT_MEDIA_INFO                   BootMediaInfo;
  BOOT_MEDIA_INFO                   *NewBootMediaInfo;
  EFI_PEI_GRAPHICS_INFO_HOB         GfxInfo;
  EFI_PEI_GRAPHICS_INFO_HOB         *NewGfxInfo;
  EFI_PEI_GRAPHICS_DEVICE_INFO_HOB  GfxDeviceInfo;
  EFI_PEI_GRAPHICS_DEVICE_INFO_HOB  *NewGfxDeviceInfo;
  UNIVERSAL_PAYLOAD_SMBIOS_TABLE    *SmBiosTableHob;
  UNIVERSAL_PAYLOAD_ACPI_TABLE      *AcpiTableHob;
  UINT64                            SmBiosEntryPoint;
  EFI_BOOT_MODE                     BootMode;

  //
  // Classify reserved DRAM versus MMIO from the bootloader map.
  //
  Status = CollectAndClassifyMemoryMap ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Parse memory info and build memory HOBs for Usable RAM
  //
  DEBUG ((DEBUG_INFO, "Building ResourceDescriptorHobs for usable memory:\n"));
  Status = ParseMemoryInfo (MemInfoCallback, NULL);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Create guid hob for frame buffer information
  //
  Status = ParseGfxInfo (&GfxInfo);
  if (!EFI_ERROR (Status)) {
    NewGfxInfo = BuildGuidHob (&gEfiGraphicsInfoHobGuid, sizeof (GfxInfo));
    ASSERT (NewGfxInfo != NULL);
    CopyMem (NewGfxInfo, &GfxInfo, sizeof (GfxInfo));
    DEBUG ((DEBUG_INFO, "Created graphics info hob\n"));
  }

  Status = ParseGfxDeviceInfo (&GfxDeviceInfo);
  if (!EFI_ERROR (Status)) {
    NewGfxDeviceInfo = BuildGuidHob (&gEfiGraphicsDeviceInfoHobGuid, sizeof (GfxDeviceInfo));
    ASSERT (NewGfxDeviceInfo != NULL);
    CopyMem (NewGfxDeviceInfo, &GfxDeviceInfo, sizeof (GfxDeviceInfo));
    DEBUG ((DEBUG_INFO, "Created graphics device info hob\n"));
  }

  //
  // Create guid hob for SmmStore
  //
  Status = ParseSmmStoreInfo (&SmmStoreInfo);
  if (!EFI_ERROR (Status)) {
    NewSmmStoreInfo = BuildGuidHob (&gEfiSmmStoreInfoHobGuid, sizeof (SmmStoreInfo));
    ASSERT (NewSmmStoreInfo != NULL);
    CopyMem (NewSmmStoreInfo, &SmmStoreInfo, sizeof (SmmStoreInfo));
    DEBUG ((DEBUG_INFO, "Created SmmStore info hob\n"));
  }

  //
  // Create guid hob for firmware information
  //
  Status = ParseFirmwareInfo (&FirmwareInfo);
  if (!EFI_ERROR (Status)) {
    NewFirmwareInfo = BuildGuidHob (&gEfiFirmwareInfoHobGuid, sizeof (FirmwareInfo));
    ASSERT (NewFirmwareInfo != NULL);
    CopyMem (NewFirmwareInfo, &FirmwareInfo, sizeof (FirmwareInfo));
    DEBUG ((DEBUG_INFO, "Created firmware info hob\n"));
  }

  //
  // Get boot mode from bootloader and set it in HOB
  //
  Status = ParseBootMode (&BootMode);
  if (!EFI_ERROR (Status)) {
    HobInfo->BootMode = BootMode;
    DEBUG ((DEBUG_INFO, "BootMode from bootloader: %x\n", BootMode));
  }

  //
  // Create guid hob for Tcg Physical Presence Interface
  //
  Status = ParseTPMPPIInfo (&PhysicalPresenceInfo);
  if (!EFI_ERROR (Status)) {
    NewPhysicalPresenceInfo = BuildGuidHob (&gEfiTcgPhysicalPresenceInfoHobGuid, sizeof (TCG_PHYSICAL_PRESENCE_INFO));
    ASSERT (NewPhysicalPresenceInfo != NULL);
    CopyMem (NewPhysicalPresenceInfo, &PhysicalPresenceInfo, sizeof (TCG_PHYSICAL_PRESENCE_INFO));
    DEBUG ((DEBUG_INFO, "Created Tcg Physical Presence info hob\n"));
  }

  //
  // Continue coreboot's TPM 2.0 event log into the HOBs Tcg2Dxe replays.
  //
  BuildCorebootTpm2EventHobs ();

  //
  // Hand the probed FIFO TPM controller to the GSC device library.
  //
  Status = ParseTpmFifoInfo (&TpmFifo);
  if (!EFI_ERROR (Status)) {
    NewTpmFifo = BuildGuidHob (&gUefiPayloadTpmFifoHobGuid, sizeof (TpmFifo));
    ASSERT (NewTpmFifo != NULL);
    CopyMem (NewTpmFifo, &TpmFifo, sizeof (TpmFifo));
  }

  //
  // Optional PCI resource record. A missing record keeps the legacy path.
  //
  Status = ParsePciResourceHandoff (&PciHandoff, &PciRoots, &PciFunctions);
  if (!EFI_ERROR (Status)) {
    PciHobSize = sizeof (PciHandoff) +
                 (PciHandoff.RootCount * sizeof (*PciRoots)) +
                 (PciHandoff.FunctionCount * sizeof (*PciFunctions));
    NewPciHandoff = BuildGuidHob (&gUefiPayloadPciResourceHandoffHobGuid, PciHobSize);
    ASSERT (NewPciHandoff != NULL);
    CopyMem (NewPciHandoff, &PciHandoff, sizeof (PciHandoff));
    CopyMem (
      (UINT8 *)NewPciHandoff + sizeof (PciHandoff),
      PciRoots,
      PciHandoff.RootCount * sizeof (*PciRoots)
      );
    CopyMem (
      (UINT8 *)NewPciHandoff + sizeof (PciHandoff) + (PciHandoff.RootCount * sizeof (*PciRoots)),
      PciFunctions,
      PciHandoff.FunctionCount * sizeof (*PciFunctions)
      );
  } else if (Status != RETURN_NOT_FOUND) {
    if (PcdGetBool (PcdPciResourceHandoff)) {
      DEBUG ((DEBUG_ERROR, "FATAL: malformed PCI resource handoff, Status = %r\n", Status));
      ASSERT (FALSE);
      CpuDeadLoop ();
    }

    DEBUG ((DEBUG_ERROR, "Ignoring malformed PCI resource handoff, Status = %r\n", Status));
  } else if (PcdGetBool (PcdPciResourceHandoff)) {
    DEBUG ((DEBUG_ERROR, "FATAL: PCI_RESOURCE_HANDOFF requires a 0x004d table\n"));
    ASSERT (FALSE);
    CpuDeadLoop ();
  }

  //
  // Create guid hob for boot media (CBFS) information
  //
  Status = ParseBootMediaInfo (&BootMediaInfo);
  if (!EFI_ERROR (Status)) {
    NewBootMediaInfo = BuildGuidHob (&gEfiBootMediaInfoHobGuid, sizeof (BootMediaInfo));
    ASSERT (NewBootMediaInfo != NULL);
    CopyMem (NewBootMediaInfo, &BootMediaInfo, sizeof (BootMediaInfo));
    DEBUG ((DEBUG_INFO, "Created boot media info hob\n"));
  }

  //
  // Create SmBios table Hob
  //
  Status = ParseSmbiosTable (&SmBiosEntryPoint);
  if (!EFI_ERROR (Status)) {
    DEBUG ((DEBUG_INFO, "Detected Smbios Table at 0x%lx\n", SmBiosEntryPoint));
    SmBiosTableHob = BuildGuidHob (&gUniversalPayloadSmbiosTableGuid, sizeof (UNIVERSAL_PAYLOAD_SMBIOS_TABLE));
    ASSERT (SmBiosTableHob != NULL);
    SmBiosTableHob->Header.Revision  = UNIVERSAL_PAYLOAD_SMBIOS_TABLE_REVISION;
    SmBiosTableHob->Header.Length    = sizeof (UNIVERSAL_PAYLOAD_SMBIOS_TABLE);
    SmBiosTableHob->SmBiosEntryPoint = SmBiosEntryPoint;
    DEBUG ((DEBUG_INFO, "Create smbios table gUniversalPayloadSmbiosTableGuid guid hob\n"));
  }

  //
  // Create ACPI table Hob
  //
  AcpiTableHob = BuildGuidHob (&gUniversalPayloadAcpiTableGuid, sizeof (UNIVERSAL_PAYLOAD_ACPI_TABLE));
  ASSERT (AcpiTableHob != NULL);
  AcpiTableHob->Header.Revision = UNIVERSAL_PAYLOAD_ACPI_TABLE_REVISION;
  AcpiTableHob->Header.Length   = sizeof (UNIVERSAL_PAYLOAD_ACPI_TABLE);
  DEBUG ((DEBUG_INFO, "Create ACPI table gUniversalPayloadAcpiTableGuid guid hob\n"));
  Status = ParseAcpiTableInfo (AcpiTableHob);
  if (!EFI_ERROR (Status)) {
    DEBUG ((DEBUG_INFO, "Detected ACPI Table at 0x%lx\n", AcpiTableHob->Rsdp));
  }

  //
  // Create guid hob for acpi board information
  //
  AcpiBoardInfo = BuildHobFromAcpi (AcpiTableHob->Rsdp);
  ASSERT (AcpiBoardInfo != NULL);

  //
  // Tcg2Dxe records StartupLocality from this HOB. Publish it after ACPI
  // board info so a discrete TPM 2.0 is visible even without a FIFO HOB.
  //
  BuildTpm2StartupLocalityHob ();

  Status = VerifyPciHandoffEcam (AcpiBoardInfo);
  if (EFI_ERROR (Status)) {
    ASSERT (FALSE);
    CpuDeadLoop ();
  }

  //
  // Parse memory info and build memory HOBs for reserved DRAM and MMIO
  //
  DEBUG ((DEBUG_INFO, "Building ResourceDescriptorHobs for reserved memory:\n"));
  Status = ParseMemoryInfo (MemInfoCallbackMmio, AcpiBoardInfo);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Parse the misc info provided by bootloader
  //
  Status = ParseMiscInfo ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "Error when parsing misc info, Status = %r\n", Status));
  }

  //
  // Parse platform specific information.
  //
  Status = ParsePlatformInfo ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Error when parsing platform info, Status = %r\n", Status));
    return Status;
  }

  //
  // Import update capsules, if there are any.
  //
  Status = ParseCapsules (BuildCvHob);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Error when importing update capsules, Status = %r\n", Status));
    return Status;
  }

  return EFI_SUCCESS;
}

/**
  Require the PCI handoff ECAM window to match ACPI MCFG.

  Coreboot packs root apertures around the ECAM range published in 0x004d.
  DXE config access and the GCD reservation use the MCFG base and size.
  A mismatch can claim an aperture that covers ECAM.

  @param[in] AcpiBoardInfo  ACPI board info that holds the MCFG window.

  @retval EFI_SUCCESS            The table ECAM matches MCFG, or handoff is off.
  @retval EFI_DEVICE_ERROR       The table ECAM disagrees with MCFG.
**/
STATIC
EFI_STATUS
VerifyPciHandoffEcam (
  IN ACPI_BOARD_INFO  *AcpiBoardInfo
  )
{
  EFI_HOB_GUID_TYPE         *GuidHob;
  PCI_RESOURCE_HANDOFF_HOB  *Hob;
  struct cb_pci_root        *Roots;
  UINT32                    Index;

  if (!PcdGetBool (PcdPciResourceHandoff)) {
    return EFI_SUCCESS;
  }

  GuidHob = GetFirstGuidHob (&gUefiPayloadPciResourceHandoffHobGuid);
  if (GuidHob == NULL) {
    DEBUG ((DEBUG_ERROR, "FATAL: PCI_RESOURCE_HANDOFF requires a 0x004d table\n"));
    return EFI_DEVICE_ERROR;
  }

  Hob   = (PCI_RESOURCE_HANDOFF_HOB *)GET_GUID_HOB_DATA (GuidHob);
  Roots = (struct cb_pci_root *)(Hob + 1);
  if (GET_GUID_HOB_DATA_SIZE (GuidHob) <
      (sizeof (*Hob) + (Hob->RootCount * sizeof (*Roots))))
  {
    DEBUG ((DEBUG_ERROR, "FATAL: PCI resource handoff HOB is truncated\n"));
    return EFI_DEVICE_ERROR;
  }

  if ((AcpiBoardInfo == NULL) ||
      (AcpiBoardInfo->PcieBaseAddress == 0) ||
      (AcpiBoardInfo->PcieBaseSize == 0))
  {
    DEBUG ((DEBUG_ERROR, "FATAL: PCI resource handoff requires an MCFG window\n"));
    return EFI_DEVICE_ERROR;
  }

  for (Index = 0; Index < Hob->RootCount; Index++) {
    if ((Roots[Index].ecam_base != AcpiBoardInfo->PcieBaseAddress) ||
        (Roots[Index].ecam_size != AcpiBoardInfo->PcieBaseSize))
    {
      DEBUG ((
        DEBUG_ERROR,
        "FATAL: PCI handoff ECAM 0x%lx+0x%lx does not match MCFG 0x%lx+0x%lx\n",
        Roots[Index].ecam_base,
        Roots[Index].ecam_size,
        AcpiBoardInfo->PcieBaseAddress,
        AcpiBoardInfo->PcieBaseSize
        ));
      return EFI_DEVICE_ERROR;
    }
  }

  return EFI_SUCCESS;
}

/**
  This function will build some generic HOBs that doesn't depend on information from bootloaders.

**/
VOID
BuildGenericHob (
  VOID
  )
{
  UINT8                        PhysicalAddressBits;
  EFI_RESOURCE_ATTRIBUTE_TYPE  ResourceAttribute;

  // The UEFI payload FV
  BuildMemoryAllocationHob (PcdGet32 (PcdPayloadFdMemBase), PcdGet32 (PcdPayloadFdMemSize), EfiBootServicesData);

  PhysicalAddressBits = ArchGetPhysicalAddressBits ();
  BuildCpuHob (PhysicalAddressBits, 16);

  //
  // Report Local APIC range, cause sbl HOB to be NULL, comment now
  //
  ResourceAttribute = (
                       EFI_RESOURCE_ATTRIBUTE_PRESENT |
                       EFI_RESOURCE_ATTRIBUTE_INITIALIZED |
                       EFI_RESOURCE_ATTRIBUTE_UNCACHEABLE |
                       EFI_RESOURCE_ATTRIBUTE_TESTED
                       );
  BuildResourceDescriptorHob (EFI_RESOURCE_MEMORY_MAPPED_IO, ResourceAttribute, 0xFEC80000, SIZE_512KB);
  BuildMemoryAllocationHob (0xFEC80000, SIZE_512KB, EfiMemoryMappedIO);
}

/**
  Entry point to the C language phase of UEFI payload.

  @param[in]   BootloaderParameter    The starting address of bootloader parameter block.

  @retval      It will not return if SUCCESS, and return error when passing bootloader parameter.
**/
EFI_STATUS
EFIAPI
_ModuleEntryPoint (
  IN UINTN  BootloaderParameter
  )
{
  EFI_STATUS                          Status;
  PHYSICAL_ADDRESS                    DxeCoreEntryPoint;
  UINTN                               MemBase;
  UINTN                               HobMemBase;
  UINTN                               HobMemTop;
  EFI_PEI_HOB_POINTERS                Hob;
  EFI_HOB_HANDOFF_INFO_TABLE          *HobInfo;
  UINT64                              BinSize;
  UINTN                               BinBase;
  UINTN                               PreferredHobMemBase;
  EFI_RESOURCE_ATTRIBUTE_TYPE         BinAttribute;

  Status = PcdSet64S (PcdBootloaderParameter, BootloaderParameter);
  ASSERT_EFI_ERROR (Status);

  CbTimestampAdd (CB_TIMESTAMP_EDK2_START);

  // Initialize floating point operating environment to be compliant with UEFI spec.
  InitializeFloatingPointUnits ();

  //
  // Bring UART up before the workspace check so a failed placement is visible.
  //
  InitPayloadSerial ();

  // HOB region is used for HOB and memory allocation for this module
  MemBase             = PcdGet32 (PcdPayloadFdMemBase);
  PreferredHobMemBase = (UINTN)ALIGN_VALUE ((UINT64)MemBase + PcdGet32 (PcdPayloadFdMemSize), SIZE_1MB);

  Status = CollectAndClassifyMemoryMap ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Failed to parse the bootloader memory map, Status = %r\n", Status));
    CpuDeadLoop ();
    return Status;
  }

  if (!FindFirmwareWorkspace (&HobMemBase, &HobMemTop)) {
    DEBUG ((
      DEBUG_ERROR,
      "Firmware workspace of 0x%x bytes was not found in usable RAM\n",
      FixedPcdGet32 (PcdSystemMemoryUefiRegionSize)
      ));
    CpuDeadLoop ();
    return EFI_NOT_FOUND;
  }

  if (HobMemBase != PreferredHobMemBase) {
    DEBUG ((
      DEBUG_INFO,
      "Firmware workspace moved from 0x%llx to 0x%llx-0x%llx\n",
      (UINT64)PreferredHobMemBase,
      (UINT64)HobMemBase,
      (UINT64)HobMemTop
      ));
  }

  BinSize = CalculateMemoryTypeInformationBinSize ();
  if ((BinSize == 0) || (BinSize >= (HobMemTop - HobMemBase)) ||
      ((HobMemTop - HobMemBase - BinSize) < SIZE_1MB))
  {
    DEBUG ((
      DEBUG_ERROR,
      "Firmware workspace is too small for Memory Type Information bins, BinSize = 0x%llx\n",
      BinSize
      ));
    CpuDeadLoop ();
    return EFI_BAD_BUFFER_SIZE;
  }

  BinBase = HobMemTop - (UINTN)BinSize;
  DEBUG ((
    DEBUG_INFO,
    "Firmware workspace 0x%llx-0x%llx, HOB heap ends at 0x%llx, bins 0x%llx-0x%llx\n",
    (UINT64)HobMemBase,
    (UINT64)HobMemTop,
    (UINT64)BinBase,
    (UINT64)BinBase,
    (UINT64)HobMemTop
    ));

  HobInfo = HobConstructor ((VOID *)MemBase, (VOID *)HobMemTop, (VOID *)HobMemBase, (VOID *)BinBase);

  //
  // Publish the serial GUID HOB now that the HOB list exists.
  //
  InitPayloadSerial ();
  DEBUG ((DEBUG_INFO, "sizeof(UINTN) = 0x%x\n", sizeof (UINTN)));
  DEBUG ((DEBUG_INFO, "MemBase       = 0x%llx\n", (UINT64)MemBase));
  DEBUG ((DEBUG_INFO, "HobMemBase    = 0x%llx\n", (UINT64)HobMemBase));

  // Build HOB based on information from Bootloader
  Status = BuildHobFromBl (HobInfo);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "BuildHobFromBl Status = %r\n", Status));
    return Status;
  }

  CbTimestampPublishTableHob ();
  CbTimestampAdd (CB_TIMESTAMP_EDK2_HOB_READY);

  // Build other HOBs required by DXE
  BuildGenericHob ();

  //
  // Create Memory Type Information HOB
  //
  BuildGuidDataHob (
    &gEfiMemoryTypeInformationGuid,
    mDefaultMemoryTypeInformation,
    sizeof (mDefaultMemoryTypeInformation)
    );

  BinAttribute = EFI_RESOURCE_ATTRIBUTE_PRESENT |
                 EFI_RESOURCE_ATTRIBUTE_INITIALIZED |
                 EFI_RESOURCE_ATTRIBUTE_TESTED |
                 EFI_RESOURCE_ATTRIBUTE_UNCACHEABLE |
                 EFI_RESOURCE_ATTRIBUTE_WRITE_COMBINEABLE |
                 EFI_RESOURCE_ATTRIBUTE_WRITE_THROUGH_CACHEABLE |
                 EFI_RESOURCE_ATTRIBUTE_WRITE_BACK_CACHEABLE;
  BuildResourceDescriptorWithOwnerHob (
    EFI_RESOURCE_SYSTEM_MEMORY,
    BinAttribute,
    BinBase,
    BinSize,
    &gEfiMemoryTypeInformationGuid
    );
  DEBUG ((
    DEBUG_INFO,
    "Memory Type Information bins at 0x%llx size 0x%llx\n",
    (UINT64)BinBase,
    BinSize
    ));

  // Load the DXE Core
  Status = LoadDxeCore (&DxeCoreEntryPoint);
  ASSERT_EFI_ERROR (Status);

  DEBUG ((DEBUG_INFO, "DxeCoreEntryPoint = 0x%lx\n", DxeCoreEntryPoint));

  //
  // Switch to update mode if there is at least one capsule.
  //
  if (GetFirstHob (EFI_HOB_TYPE_UEFI_CAPSULE) != NULL) {
    HobInfo->BootMode = BOOT_ON_FLASH_UPDATE;
  }

  //
  // Mask off all legacy 8259 interrupt sources
  //
  IoWrite8 (LEGACY_8259_MASK_REGISTER_MASTER, 0xFF);
  IoWrite8 (LEGACY_8259_MASK_REGISTER_SLAVE, 0xFF);

  Hob.HandoffInformationTable = (EFI_HOB_HANDOFF_INFO_TABLE *)GetFirstHob (EFI_HOB_TYPE_HANDOFF);
  CbTimestampAdd (CB_TIMESTAMP_EDK2_DXE_HANDOFF);
  HandOffToDxeCore (DxeCoreEntryPoint, Hob);

  // Should not get here
  CpuDeadLoop ();
  return EFI_SUCCESS;
}
