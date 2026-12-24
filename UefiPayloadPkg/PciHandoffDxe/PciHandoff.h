/** @file
  PCI handoff enumerator private definitions.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#pragma once

#include <PiDxe.h>
#include <IndustryStandard/Pci.h>
#include <IndustryStandard/PciExpress21.h>
#include <IndustryStandard/Acpi.h>
#include <Protocol/PciIo.h>
#include <Protocol/PciRootBridgeIo.h>
#include <Protocol/PciHostBridgeResourceAllocation.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PciEnumerationComplete.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PciSegmentLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Guid/PciResourceHandoffHob.h>
#include <Coreboot.h>

#define PCI_HANDOFF_SIGNATURE  SIGNATURE_32 ('p', 'c', 'h', 'o')

typedef struct {
  UINT32                            Signature;
  LIST_ENTRY                        Link;
  EFI_HANDLE                        Handle;
  EFI_HANDLE                        Controller;
  EFI_PCI_IO_PROTOCOL               PciIo;
  EFI_DEVICE_PATH_PROTOCOL          *DevicePath;
  EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL   *RootBridgeIo;
  UINT16                            Segment;
  UINT8                             Bus;
  UINT8                             Device;
  UINT8                             Function;
  UINT8                             HeaderType;
  UINT64                            Attributes;
  struct cb_pci_bar                 Bar[CB_PCI_HANDOFF_MAX_BARS];
  struct cb_pci_bar                 Rom;
  UINT64                            RomSize;
  VOID                              *RomImage;
} PCI_HANDOFF_DEVICE;

#define PCI_HANDOFF_DEVICE_FROM_PCI_IO(a) \
  CR (a, PCI_HANDOFF_DEVICE, PciIo, PCI_HANDOFF_SIGNATURE)

#define PCI_HANDOFF_DEVICE_FROM_LINK(a) \
  CR (a, PCI_HANDOFF_DEVICE, Link, PCI_HANDOFF_SIGNATURE)

VOID
InitializePciIoInstance (
  IN PCI_HANDOFF_DEVICE  *Device
  );

EFI_STATUS
EFIAPI
PciHandoffSupported (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  );

EFI_STATUS
EFIAPI
PciHandoffStart (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  );

EFI_STATUS
EFIAPI
PciHandoffStop (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN UINTN                        NumberOfChildren,
  IN EFI_HANDLE                   *ChildHandleBuffer
  );
