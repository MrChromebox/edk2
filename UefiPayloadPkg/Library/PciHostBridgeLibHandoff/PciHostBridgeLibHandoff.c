/** @file
  PciHostBridgeLib instance that adopts coreboot 0x004d root apertures.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>
#include <IndustryStandard/Acpi.h>
#include <IndustryStandard/Pci.h>
#include <Protocol/PciHostBridgeResourceAllocation.h>
#include <Protocol/PciRootBridgeIo.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PciHostBridgeLib.h>
#include <Guid/PciResourceHandoffHob.h>
#include <Coreboot.h>

typedef struct {
  ACPI_HID_DEVICE_PATH        AcpiDevicePath;
  EFI_DEVICE_PATH_PROTOCOL    EndDevicePath;
} CB_PCI_ROOT_BRIDGE_DEVICE_PATH;

STATIC
CONST
CB_PCI_ROOT_BRIDGE_DEVICE_PATH  mRootBridgeDevicePathTemplate = {
  {
    {
      ACPI_DEVICE_PATH,
      ACPI_DP,
      {
        (UINT8)(sizeof (ACPI_HID_DEVICE_PATH)),
        (UINT8)((sizeof (ACPI_HID_DEVICE_PATH)) >> 8)
      }
    },
    EISA_PNP_ID (0x0A03),
    0
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    {
      END_DEVICE_PATH_LENGTH,
      0
    }
  }
};

STATIC
VOID
InitAperture (
  OUT PCI_ROOT_BRIDGE_APERTURE  *Aperture,
  IN  UINT64                    Base,
  IN  UINT64                    Size
  )
{
  Aperture->Translation = 0;

  if (Size == 0) {
    Aperture->Base  = MAX_UINT64;
    Aperture->Limit = 0;
    return;
  }

  Aperture->Base  = Base;
  Aperture->Limit = Base + Size - 1;
}

/**
  Return all the root bridge instances from the PCI resource handoff HOB.

  @param Count  Return the count of root bridge instances.

  @return All the root bridge instances in an array.
**/
PCI_ROOT_BRIDGE *
EFIAPI
PciHostBridgeGetRootBridges (
  UINTN  *Count
  )
{
  EFI_HOB_GUID_TYPE          *GuidHob;
  PCI_RESOURCE_HANDOFF_HOB   *Hob;
  struct cb_pci_root         *Roots;
  PCI_ROOT_BRIDGE            *Bridges;
  PCI_ROOT_BRIDGE_APERTURE   Io;
  PCI_ROOT_BRIDGE_APERTURE   Mem;
  PCI_ROOT_BRIDGE_APERTURE   MemAbove4G;
  PCI_ROOT_BRIDGE_APERTURE   PMem;
  PCI_ROOT_BRIDGE_APERTURE   PMemAbove4G;
  UINTN                      Index;
  UINT64                     Attributes;
  CB_PCI_ROOT_BRIDGE_DEVICE_PATH  *DevicePath;

  *Count = 0;

  GuidHob = GetFirstGuidHob (&gUefiPayloadPciResourceHandoffHobGuid);
  if (GuidHob == NULL) {
    DEBUG ((DEBUG_ERROR, "PCI resource handoff HOB is missing\n"));
    return NULL;
  }

  Hob   = (PCI_RESOURCE_HANDOFF_HOB *)GET_GUID_HOB_DATA (GuidHob);
  Roots = (struct cb_pci_root *)(Hob + 1);
  if ((Hob->RootCount == 0) ||
      (GET_GUID_HOB_DATA_SIZE (GuidHob) <
       (sizeof (*Hob) + (Hob->RootCount * sizeof (*Roots)))))
  {
    DEBUG ((DEBUG_ERROR, "PCI resource handoff HOB has no usable roots\n"));
    return NULL;
  }

  Bridges = AllocateZeroPool (Hob->RootCount * sizeof (*Bridges));
  if (Bridges == NULL) {
    return NULL;
  }

  Attributes = EFI_PCI_ATTRIBUTE_IDE_PRIMARY_IO |
               EFI_PCI_ATTRIBUTE_IDE_SECONDARY_IO |
               EFI_PCI_ATTRIBUTE_ISA_IO_16 |
               EFI_PCI_ATTRIBUTE_ISA_MOTHERBOARD_IO |
               EFI_PCI_ATTRIBUTE_VGA_MEMORY |
               EFI_PCI_ATTRIBUTE_VGA_IO_16 |
               EFI_PCI_ATTRIBUTE_VGA_PALETTE_IO_16;

  for (Index = 0; Index < Hob->RootCount; Index++) {
    InitAperture (&Io, Roots[Index].io_base, Roots[Index].io_size);
    InitAperture (&Mem, Roots[Index].mem_base, Roots[Index].mem_size);
    InitAperture (&MemAbove4G, Roots[Index].mem64_base, Roots[Index].mem64_size);
    InitAperture (&PMem, Roots[Index].pmem_base, Roots[Index].pmem_size);
    InitAperture (&PMemAbove4G, Roots[Index].pmem64_base, Roots[Index].pmem64_size);

    Bridges[Index].Segment               = Roots[Index].segment;
    Bridges[Index].Supports              = Attributes;
    Bridges[Index].Attributes            = Attributes;
    Bridges[Index].DmaAbove4G            = FALSE;
    Bridges[Index].AllocationAttributes  = EFI_PCI_HOST_BRIDGE_MEM64_DECODE;
    Bridges[Index].Bus.Base              = Roots[Index].bus_start;
    Bridges[Index].Bus.Limit             = Roots[Index].bus_end;
    CopyMem (&Bridges[Index].Io, &Io, sizeof (Io));
    CopyMem (&Bridges[Index].Mem, &Mem, sizeof (Mem));
    CopyMem (&Bridges[Index].MemAbove4G, &MemAbove4G, sizeof (MemAbove4G));
    CopyMem (&Bridges[Index].PMem, &PMem, sizeof (PMem));
    CopyMem (&Bridges[Index].PMemAbove4G, &PMemAbove4G, sizeof (PMemAbove4G));
    Bridges[Index].NoExtendedConfigSpace = FALSE;
    Bridges[Index].ResourceAssigned      = TRUE;

    DevicePath = AllocateCopyPool (
                   sizeof (mRootBridgeDevicePathTemplate),
                   &mRootBridgeDevicePathTemplate
                   );
    if (DevicePath == NULL) {
      PciHostBridgeFreeRootBridges (Bridges, Index);
      return NULL;
    }

    DevicePath->AcpiDevicePath.UID = Roots[Index].bus_start;
    Bridges[Index].DevicePath      = (EFI_DEVICE_PATH_PROTOCOL *)DevicePath;
  }

  *Count = Hob->RootCount;
  return Bridges;
}

VOID
EFIAPI
PciHostBridgeFreeRootBridges (
  PCI_ROOT_BRIDGE  *Bridges,
  UINTN            Count
  )
{
  if ((Bridges == NULL) || (Count == 0)) {
    return;
  }

  do {
    --Count;
    FreePool (Bridges[Count].DevicePath);
  } while (Count > 0);

  FreePool (Bridges);
}

VOID
EFIAPI
PciHostBridgeResourceConflict (
  EFI_HANDLE  HostBridgeHandle,
  VOID        *Configuration
  )
{
  ASSERT (FALSE);
}
