/** @file
  EFI PCI IO protocol for the handoff enumerator.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "PciHandoff.h"
#include <Library/DxeServicesTableLib.h>

STATIC
UINT64
BarAddress (
  IN PCI_HANDOFF_DEVICE  *Dev,
  IN UINT8               BarIndex
  )
{
  if (BarIndex >= CB_PCI_HANDOFF_MAX_BARS) {
    return 0;
  }

  return Dev->Bar[BarIndex].base;
}

STATIC
EFI_STATUS
CheckBarAccess (
  IN PCI_HANDOFF_DEVICE         *Dev,
  IN UINT8                      BarIndex,
  IN EFI_PCI_IO_PROTOCOL_WIDTH  Width,
  IN UINTN                      Count,
  IN UINT64                     Offset
  )
{
  UINT64  Length;
  UINTN   Size;

  if ((BarIndex >= CB_PCI_HANDOFF_MAX_BARS) ||
      ((Dev->Bar[BarIndex].flags & CB_PCI_BAR_IMPLEMENTED) == 0))
  {
    return EFI_UNSUPPORTED;
  }

  if ((Width < 0) || (Width >= EfiPciIoWidthMaximum)) {
    return EFI_INVALID_PARAMETER;
  }

  Size   = (UINTN)1 << (Width & 0x3);
  Length = Dev->Bar[BarIndex].size;
  if ((Offset >= Length) || ((Offset + (Count * Size)) > Length)) {
    return EFI_INVALID_PARAMETER;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PciIoPollMem (
  IN  EFI_PCI_IO_PROTOCOL        *This,
  IN  EFI_PCI_IO_PROTOCOL_WIDTH  Width,
  IN  UINT8                      BarIndex,
  IN  UINT64                     Offset,
  IN  UINT64                     Mask,
  IN  UINT64                     Value,
  IN  UINT64                     Delay,
  OUT UINT64                     *Result
  )
{
  PCI_HANDOFF_DEVICE  *Dev;
  EFI_STATUS          Status;

  Dev    = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  Status = CheckBarAccess (Dev, BarIndex, Width, 1, Offset);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return Dev->RootBridgeIo->PollMem (
                              Dev->RootBridgeIo,
                              (EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_WIDTH)Width,
                              BarAddress (Dev, BarIndex) + Offset,
                              Mask,
                              Value,
                              Delay,
                              Result
                              );
}

STATIC
EFI_STATUS
EFIAPI
PciIoPollIo (
  IN  EFI_PCI_IO_PROTOCOL        *This,
  IN  EFI_PCI_IO_PROTOCOL_WIDTH  Width,
  IN  UINT8                      BarIndex,
  IN  UINT64                     Offset,
  IN  UINT64                     Mask,
  IN  UINT64                     Value,
  IN  UINT64                     Delay,
  OUT UINT64                     *Result
  )
{
  PCI_HANDOFF_DEVICE  *Dev;
  EFI_STATUS          Status;

  Dev    = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  Status = CheckBarAccess (Dev, BarIndex, Width, 1, Offset);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return Dev->RootBridgeIo->PollIo (
                              Dev->RootBridgeIo,
                              (EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_WIDTH)Width,
                              BarAddress (Dev, BarIndex) + Offset,
                              Mask,
                              Value,
                              Delay,
                              Result
                              );
}

STATIC
EFI_STATUS
EFIAPI
PciIoMemRead (
  IN     EFI_PCI_IO_PROTOCOL        *This,
  IN     EFI_PCI_IO_PROTOCOL_WIDTH  Width,
  IN     UINT8                      BarIndex,
  IN     UINT64                     Offset,
  IN     UINTN                      Count,
  IN OUT VOID                       *Buffer
  )
{
  PCI_HANDOFF_DEVICE  *Dev;
  EFI_STATUS          Status;

  Dev    = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  Status = CheckBarAccess (Dev, BarIndex, Width, Count, Offset);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return Dev->RootBridgeIo->Mem.Read (
                                 Dev->RootBridgeIo,
                                 (EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_WIDTH)Width,
                                 BarAddress (Dev, BarIndex) + Offset,
                                 Count,
                                 Buffer
                                 );
}

STATIC
EFI_STATUS
EFIAPI
PciIoMemWrite (
  IN     EFI_PCI_IO_PROTOCOL        *This,
  IN     EFI_PCI_IO_PROTOCOL_WIDTH  Width,
  IN     UINT8                      BarIndex,
  IN     UINT64                     Offset,
  IN     UINTN                      Count,
  IN OUT VOID                       *Buffer
  )
{
  PCI_HANDOFF_DEVICE  *Dev;
  EFI_STATUS          Status;

  Dev    = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  Status = CheckBarAccess (Dev, BarIndex, Width, Count, Offset);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return Dev->RootBridgeIo->Mem.Write (
                                 Dev->RootBridgeIo,
                                 (EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_WIDTH)Width,
                                 BarAddress (Dev, BarIndex) + Offset,
                                 Count,
                                 Buffer
                                 );
}

STATIC
EFI_STATUS
EFIAPI
PciIoIoRead (
  IN     EFI_PCI_IO_PROTOCOL        *This,
  IN     EFI_PCI_IO_PROTOCOL_WIDTH  Width,
  IN     UINT8                      BarIndex,
  IN     UINT64                     Offset,
  IN     UINTN                      Count,
  IN OUT VOID                       *Buffer
  )
{
  PCI_HANDOFF_DEVICE  *Dev;
  EFI_STATUS          Status;

  Dev    = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  Status = CheckBarAccess (Dev, BarIndex, Width, Count, Offset);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return Dev->RootBridgeIo->Io.Read (
                                Dev->RootBridgeIo,
                                (EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_WIDTH)Width,
                                BarAddress (Dev, BarIndex) + Offset,
                                Count,
                                Buffer
                                );
}

STATIC
EFI_STATUS
EFIAPI
PciIoIoWrite (
  IN     EFI_PCI_IO_PROTOCOL        *This,
  IN     EFI_PCI_IO_PROTOCOL_WIDTH  Width,
  IN     UINT8                      BarIndex,
  IN     UINT64                     Offset,
  IN     UINTN                      Count,
  IN OUT VOID                       *Buffer
  )
{
  PCI_HANDOFF_DEVICE  *Dev;
  EFI_STATUS          Status;

  Dev    = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  Status = CheckBarAccess (Dev, BarIndex, Width, Count, Offset);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return Dev->RootBridgeIo->Io.Write (
                                Dev->RootBridgeIo,
                                (EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_WIDTH)Width,
                                BarAddress (Dev, BarIndex) + Offset,
                                Count,
                                Buffer
                                );
}

STATIC
EFI_STATUS
EFIAPI
PciIoConfigRead (
  IN     EFI_PCI_IO_PROTOCOL        *This,
  IN     EFI_PCI_IO_PROTOCOL_WIDTH  Width,
  IN     UINT32                     Offset,
  IN     UINTN                      Count,
  IN OUT VOID                       *Buffer
  )
{
  PCI_HANDOFF_DEVICE  *Dev;
  UINT64              Address;

  Dev     = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  Address = EFI_PCI_ADDRESS (Dev->Bus, Dev->Device, Dev->Function, Offset);
  return Dev->RootBridgeIo->Pci.Read (
                                 Dev->RootBridgeIo,
                                 (EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_WIDTH)Width,
                                 Address,
                                 Count,
                                 Buffer
                                 );
}

STATIC
EFI_STATUS
EFIAPI
PciIoConfigWrite (
  IN     EFI_PCI_IO_PROTOCOL        *This,
  IN     EFI_PCI_IO_PROTOCOL_WIDTH  Width,
  IN     UINT32                     Offset,
  IN     UINTN                      Count,
  IN OUT VOID                       *Buffer
  )
{
  PCI_HANDOFF_DEVICE  *Dev;
  UINT64              Address;

  Dev     = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  Address = EFI_PCI_ADDRESS (Dev->Bus, Dev->Device, Dev->Function, Offset);
  return Dev->RootBridgeIo->Pci.Write (
                                 Dev->RootBridgeIo,
                                 (EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_WIDTH)Width,
                                 Address,
                                 Count,
                                 Buffer
                                 );
}

STATIC
EFI_STATUS
EFIAPI
PciIoCopyMem (
  IN     EFI_PCI_IO_PROTOCOL        *This,
  IN     EFI_PCI_IO_PROTOCOL_WIDTH  Width,
  IN     UINT8                      DestBarIndex,
  IN     UINT64                     DestOffset,
  IN     UINT8                      SrcBarIndex,
  IN     UINT64                     SrcOffset,
  IN     UINTN                      Count
  )
{
  EFI_STATUS  Status;
  UINTN       Index;
  UINTN       Size;
  UINT64      Value;

  Size = (UINTN)1 << (Width & 0x3);
  for (Index = 0; Index < Count; Index++) {
    Status = PciIoMemRead (This, Width, SrcBarIndex, SrcOffset + (Index * Size), 1, &Value);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    Status = PciIoMemWrite (This, Width, DestBarIndex, DestOffset + (Index * Size), 1, &Value);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PciIoMap (
  IN     EFI_PCI_IO_PROTOCOL            *This,
  IN     EFI_PCI_IO_PROTOCOL_OPERATION  Operation,
  IN     VOID                           *HostAddress,
  IN OUT UINTN                          *NumberOfBytes,
  OUT    EFI_PHYSICAL_ADDRESS           *DeviceAddress,
  OUT    VOID                           **Mapping
  )
{
  PCI_HANDOFF_DEVICE                         *Dev;
  EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_OPERATION  RootBridgeIoOperation;

  if ((UINT32)Operation >= EfiPciIoOperationMaximum) {
    return EFI_INVALID_PARAMETER;
  }

  if ((HostAddress == NULL) || (NumberOfBytes == NULL) ||
      (DeviceAddress == NULL) || (Mapping == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  Dev                   = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  RootBridgeIoOperation = (EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_OPERATION)Operation;
  if ((Dev->Attributes & EFI_PCI_IO_ATTRIBUTE_DUAL_ADDRESS_CYCLE) != 0) {
    RootBridgeIoOperation = (EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_OPERATION)(Operation + EfiPciOperationBusMasterRead64);
  }

  return Dev->RootBridgeIo->Map (
                              Dev->RootBridgeIo,
                              RootBridgeIoOperation,
                              HostAddress,
                              NumberOfBytes,
                              DeviceAddress,
                              Mapping
                              );
}

STATIC
EFI_STATUS
EFIAPI
PciIoUnmap (
  IN EFI_PCI_IO_PROTOCOL  *This,
  IN VOID                 *Mapping
  )
{
  PCI_HANDOFF_DEVICE  *Dev;

  Dev = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  return Dev->RootBridgeIo->Unmap (Dev->RootBridgeIo, Mapping);
}

STATIC
EFI_STATUS
EFIAPI
PciIoAllocateBuffer (
  IN  EFI_PCI_IO_PROTOCOL  *This,
  IN  EFI_ALLOCATE_TYPE    Type,
  IN  EFI_MEMORY_TYPE      MemoryType,
  IN  UINTN                Pages,
  OUT VOID                 **HostAddress,
  IN  UINT64               Attributes
  )
{
  PCI_HANDOFF_DEVICE  *Dev;

  if (HostAddress == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if ((Attributes &
       (~(EFI_PCI_ATTRIBUTE_MEMORY_WRITE_COMBINE | EFI_PCI_ATTRIBUTE_MEMORY_CACHED))) != 0)
  {
    return EFI_UNSUPPORTED;
  }

  Dev = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  if ((Dev->Attributes & EFI_PCI_IO_ATTRIBUTE_DUAL_ADDRESS_CYCLE) != 0) {
    Attributes |= EFI_PCI_ATTRIBUTE_DUAL_ADDRESS_CYCLE;
  }

  return Dev->RootBridgeIo->AllocateBuffer (
                              Dev->RootBridgeIo,
                              Type,
                              MemoryType,
                              Pages,
                              HostAddress,
                              Attributes
                              );
}

STATIC
EFI_STATUS
EFIAPI
PciIoFreeBuffer (
  IN EFI_PCI_IO_PROTOCOL  *This,
  IN UINTN                Pages,
  IN VOID                 *HostAddress
  )
{
  PCI_HANDOFF_DEVICE  *Dev;

  Dev = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  return Dev->RootBridgeIo->FreeBuffer (Dev->RootBridgeIo, Pages, HostAddress);
}

STATIC
EFI_STATUS
EFIAPI
PciIoFlush (
  IN EFI_PCI_IO_PROTOCOL  *This
  )
{
  PCI_HANDOFF_DEVICE  *Dev;

  Dev = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  return Dev->RootBridgeIo->Flush (Dev->RootBridgeIo);
}

STATIC
EFI_STATUS
EFIAPI
PciIoGetLocation (
  IN  EFI_PCI_IO_PROTOCOL  *This,
  OUT UINTN                *SegmentNumber,
  OUT UINTN                *BusNumber,
  OUT UINTN                *DeviceNumber,
  OUT UINTN                *FunctionNumber
  )
{
  PCI_HANDOFF_DEVICE  *Dev;

  if ((SegmentNumber == NULL) || (BusNumber == NULL) ||
      (DeviceNumber == NULL) || (FunctionNumber == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  Dev             = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  *SegmentNumber  = Dev->Segment;
  *BusNumber      = Dev->Bus;
  *DeviceNumber   = Dev->Device;
  *FunctionNumber = Dev->Function;
  return EFI_SUCCESS;
}

/**
  Return TRUE if this function is the LPC/ISA bridge that owns motherboard IO.

  SioBusDxe starts only when PciIo reports exactly one of ISA_IO or ISA_IO_16.
  PciBusDxe uses ISA_IO_16 unless the platform reserves ISA aliases.

  @param[in] Dev  Handoff PCI device.

  @retval TRUE   The function is a PCI-to-ISA bridge.
  @retval FALSE  Any other function.
**/
STATIC
BOOLEAN
IsLpcBridge (
  IN PCI_HANDOFF_DEVICE  *Dev
  )
{
  UINT64  Address;
  UINT8   ClassCode[3];

  Address = PCI_SEGMENT_LIB_ADDRESS (Dev->Segment, Dev->Bus, Dev->Device, Dev->Function, 0);
  PciSegmentReadBuffer (Address + PCI_CLASSCODE_OFFSET, sizeof (ClassCode), ClassCode);

  return (ClassCode[2] == PCI_CLASS_BRIDGE) &&
         (ClassCode[1] == PCI_CLASS_BRIDGE_ISA);
}

/**
  Return the ISA decode attributes advertised by an LPC bridge.

  @param[in] Dev  Handoff PCI device.

  @return ISA motherboard IO plus ISA_IO_16 for an LPC bridge, otherwise 0.
**/
STATIC
UINT64
LpcIsaAttributes (
  IN PCI_HANDOFF_DEVICE  *Dev
  )
{
  if (!IsLpcBridge (Dev)) {
    return 0;
  }

  return EFI_PCI_IO_ATTRIBUTE_ISA_MOTHERBOARD_IO |
         EFI_PCI_IO_ATTRIBUTE_ISA_IO_16;
}

/**
  Return the PciIo attributes this handoff device can support.

  @param[in] Dev  Handoff PCI device.

  @return Supported attribute mask.
**/
STATIC
UINT64
SupportedAttributes (
  IN PCI_HANDOFF_DEVICE  *Dev
  )
{
  return EFI_PCI_DEVICE_ENABLE |
         EFI_PCI_IO_ATTRIBUTE_BUS_MASTER |
         EFI_PCI_IO_ATTRIBUTE_MEMORY |
         EFI_PCI_IO_ATTRIBUTE_IO |
         EFI_PCI_IO_ATTRIBUTE_DUAL_ADDRESS_CYCLE |
         LpcIsaAttributes (Dev);
}

STATIC
EFI_STATUS
EFIAPI
PciIoAttributes (
  IN  EFI_PCI_IO_PROTOCOL                       *This,
  IN  EFI_PCI_IO_PROTOCOL_ATTRIBUTE_OPERATION   Operation,
  IN  UINT64                                    Attributes,
  OUT UINT64                                    *Result OPTIONAL
  )
{
  PCI_HANDOFF_DEVICE  *Dev;
  UINT16              Command;
  UINT64              Address;
  UINT64              Supports;
  EFI_STATUS          Status;

  Dev     = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  Address = PCI_SEGMENT_LIB_ADDRESS (Dev->Segment, Dev->Bus, Dev->Device, Dev->Function, PCI_COMMAND_OFFSET);
  Command = PciSegmentRead16 (Address);

  switch (Operation) {
    case EfiPciIoAttributeOperationSupported:
      if (Result == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      *Result = SupportedAttributes (Dev);
      return EFI_SUCCESS;

    case EfiPciIoAttributeOperationGet:
      if (Result == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      *Result = 0;
      if ((Command & EFI_PCI_COMMAND_IO_SPACE) != 0) {
        *Result |= EFI_PCI_IO_ATTRIBUTE_IO;
      }

      if ((Command & EFI_PCI_COMMAND_MEMORY_SPACE) != 0) {
        *Result |= EFI_PCI_IO_ATTRIBUTE_MEMORY;
      }

      if ((Command & EFI_PCI_COMMAND_BUS_MASTER) != 0) {
        *Result |= EFI_PCI_IO_ATTRIBUTE_BUS_MASTER;
      }

      if (*Result != 0) {
        *Result |= EFI_PCI_DEVICE_ENABLE;
      }

      *Result |= Dev->Attributes &
                 (LpcIsaAttributes (Dev) | EFI_PCI_IO_ATTRIBUTE_DUAL_ADDRESS_CYCLE);
      return EFI_SUCCESS;

    case EfiPciIoAttributeOperationSet:
      Status = PciIoAttributes (
                 This,
                 EfiPciIoAttributeOperationEnable,
                 Attributes,
                 NULL
                 );
      if (EFI_ERROR (Status)) {
        return Status;
      }

      Supports = SupportedAttributes (Dev);
      return PciIoAttributes (
               This,
               EfiPciIoAttributeOperationDisable,
               (~Attributes) & Supports,
               NULL
               );

    case EfiPciIoAttributeOperationEnable:
      if ((Attributes & EFI_PCI_IO_ATTRIBUTE_BUS_MASTER) != 0) {
        Command |= EFI_PCI_COMMAND_BUS_MASTER;
      }

      if ((Attributes & EFI_PCI_IO_ATTRIBUTE_MEMORY) != 0) {
        Command |= EFI_PCI_COMMAND_MEMORY_SPACE;
      }

      if ((Attributes & EFI_PCI_IO_ATTRIBUTE_IO) != 0) {
        Command |= EFI_PCI_COMMAND_IO_SPACE;
      }

      PciSegmentWrite16 (Address, Command);
      Dev->Attributes |= Attributes;
      return EFI_SUCCESS;

    case EfiPciIoAttributeOperationDisable:
      if ((Attributes & EFI_PCI_IO_ATTRIBUTE_BUS_MASTER) != 0) {
        Command &= (UINT16)~EFI_PCI_COMMAND_BUS_MASTER;
      }

      if ((Attributes & EFI_PCI_IO_ATTRIBUTE_MEMORY) != 0) {
        Command &= (UINT16)~EFI_PCI_COMMAND_MEMORY_SPACE;
      }

      if ((Attributes & EFI_PCI_IO_ATTRIBUTE_IO) != 0) {
        Command &= (UINT16)~EFI_PCI_COMMAND_IO_SPACE;
      }

      PciSegmentWrite16 (Address, Command);
      Dev->Attributes &= ~Attributes;
      return EFI_SUCCESS;

    default:
      return EFI_INVALID_PARAMETER;
  }
}

STATIC
EFI_STATUS
EFIAPI
PciIoGetBarAttributes (
  IN  EFI_PCI_IO_PROTOCOL  *This,
  IN  UINT8                BarIndex,
  OUT UINT64               *Supports OPTIONAL,
  OUT VOID                 **Resources OPTIONAL
  )
{
  PCI_HANDOFF_DEVICE            *Dev;
  EFI_ACPI_ADDRESS_SPACE_DESCRIPTOR  *Desc;
  EFI_ACPI_END_TAG_DESCRIPTOR        *End;

  if ((Supports == NULL) && (Resources == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Dev = PCI_HANDOFF_DEVICE_FROM_PCI_IO (This);
  if ((BarIndex >= CB_PCI_HANDOFF_MAX_BARS) ||
      ((Dev->Bar[BarIndex].flags & CB_PCI_BAR_IMPLEMENTED) == 0))
  {
    return EFI_UNSUPPORTED;
  }

  if (Supports != NULL) {
    *Supports = 0;
  }

  if (Resources == NULL) {
    return EFI_SUCCESS;
  }

  Desc = AllocateZeroPool (sizeof (*Desc) + sizeof (*End));
  if (Desc == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Desc->Desc         = ACPI_ADDRESS_SPACE_DESCRIPTOR;
  Desc->Len          = (UINT16)(sizeof (*Desc) - 3);
  Desc->AddrRangeMin = Dev->Bar[BarIndex].base;
  Desc->AddrLen      = Dev->Bar[BarIndex].size;
  if ((Dev->Bar[BarIndex].flags & CB_PCI_BAR_IO) != 0) {
    Desc->ResType = ACPI_ADDRESS_SPACE_TYPE_IO;
  } else {
    Desc->ResType              = ACPI_ADDRESS_SPACE_TYPE_MEM;
    Desc->AddrSpaceGranularity =
      ((Dev->Bar[BarIndex].flags & CB_PCI_BAR_MEM64) != 0) ? 64 : 32;
    if ((Dev->Bar[BarIndex].flags & CB_PCI_BAR_PREFETCH) != 0) {
      Desc->SpecificFlag = EFI_ACPI_MEMORY_RESOURCE_SPECIFIC_FLAG_CACHEABLE_PREFETCHABLE;
    }
  }

  End           = (EFI_ACPI_END_TAG_DESCRIPTOR *)(Desc + 1);
  End->Desc     = ACPI_END_TAG_DESCRIPTOR;
  End->Checksum = 0;
  *Resources    = Desc;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
PciIoSetBarAttributes (
  IN     EFI_PCI_IO_PROTOCOL  *This,
  IN     UINT64               Attributes,
  IN     UINT8                BarIndex,
  IN OUT UINT64               *Offset,
  IN OUT UINT64               *Length
  )
{
  return EFI_UNSUPPORTED;
}

STATIC EFI_PCI_IO_PROTOCOL  mPciIoInterface = {
  PciIoPollMem,
  PciIoPollIo,
  { PciIoMemRead, PciIoMemWrite },
  { PciIoIoRead,  PciIoIoWrite },
  { PciIoConfigRead, PciIoConfigWrite },
  PciIoCopyMem,
  PciIoMap,
  PciIoUnmap,
  PciIoAllocateBuffer,
  PciIoFreeBuffer,
  PciIoFlush,
  PciIoGetLocation,
  PciIoAttributes,
  PciIoGetBarAttributes,
  PciIoSetBarAttributes,
  0,
  NULL
};

VOID
InitializePciIoInstance (
  IN PCI_HANDOFF_DEVICE  *Device
  )
{
  CopyMem (&Device->PciIo, &mPciIoInterface, sizeof (Device->PciIo));
  Device->PciIo.RomSize  = Device->RomSize;
  Device->PciIo.RomImage = Device->RomImage;
}
