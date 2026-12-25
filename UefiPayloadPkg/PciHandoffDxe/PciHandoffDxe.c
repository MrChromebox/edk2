/** @file
  PCI enumerator that adopts the coreboot 0x004d assignment table.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "PciHandoff.h"

#ifndef PCI_EXPANSION_ROM_BASE_ENABLE
#define PCI_EXPANSION_ROM_BASE_ENABLE         BIT0
#define PCI_EXPANSION_ROM_BASE_ADDRESS_MASK   0xFFFFF800
#endif

#define PCI_HANDOFF_MAX_PATH_DEPTH  16

STATIC EFI_DRIVER_BINDING_PROTOCOL  mPciHandoffDriverBinding = {
  PciHandoffSupported,
  PciHandoffStart,
  PciHandoffStop,
  0xa,
  NULL,
  NULL
};

STATIC BOOLEAN     mVerified = FALSE;
STATIC LIST_ENTRY  mPciHandoffDeviceList = INITIALIZE_LIST_HEAD_VARIABLE (mPciHandoffDeviceList);

STATIC
UINT64
PciAddr (
  IN UINT16  Segment,
  IN UINT8   Bus,
  IN UINT8   DevFn,
  IN UINTN   Register
  )
{
  return PCI_SEGMENT_LIB_ADDRESS (Segment, Bus, DevFn >> 3, DevFn & 7, Register);
}

STATIC
BOOLEAN
FunctionInTable (
  IN struct cb_pci_function  *Functions,
  IN UINT32                  Count,
  IN UINT16                  Segment,
  IN UINT8                   Bus,
  IN UINT8                   DevFn
  )
{
  UINT32  Index;

  for (Index = 0; Index < Count; Index++) {
    if ((Functions[Index].segment == Segment) &&
        (Functions[Index].bus == Bus) &&
        (Functions[Index].devfn == DevFn))
    {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
BOOLEAN
FunctionIsLive (
  IN struct cb_pci_function  *Func
  )
{
  return PciSegmentRead16 (PciAddr (Func->segment, Func->bus, Func->devfn, 0)) != 0xFFFF;
}

STATIC
EFI_STATUS
ReadBarBase (
  IN  UINT64              Address,
  IN  struct cb_pci_bar   *Bar,
  OUT UINT64              *Base
  )
{
  UINT32  Low;
  UINT32  High;

  Low = PciSegmentRead32 (Address);
  if ((Bar->flags & CB_PCI_BAR_IO) != 0) {
    *Base = Low & ~0x3u;
    return EFI_SUCCESS;
  }

  *Base = Low & ~0xFu;
  if ((Bar->flags & CB_PCI_BAR_MEM64) != 0) {
    High  = PciSegmentRead32 (Address + 4);
    *Base |= LShiftU64 (High, 32);
  }

  return EFI_SUCCESS;
}

/**
  Decode a PCI-to-PCI bridge I/O window from config space.

  @param[in]  Address  Config-space address of the bridge.
  @param[out] Base     Window base.
  @param[out] Limit    Window limit.
**/
STATIC
VOID
ReadBridgeIoWindow (
  IN  UINT64  Address,
  OUT UINT64  *Base,
  OUT UINT64  *Limit
  )
{
  UINT8   IoBase;
  UINT8   IoLimit;
  UINT16  IoBaseUpper;
  UINT16  IoLimitUpper;

  IoBase       = PciSegmentRead8 (Address + OFFSET_OF (PCI_TYPE01, Bridge.IoBase));
  IoLimit      = PciSegmentRead8 (Address + OFFSET_OF (PCI_TYPE01, Bridge.IoLimit));
  IoBaseUpper  = PciSegmentRead16 (Address + OFFSET_OF (PCI_TYPE01, Bridge.IoBaseUpper16));
  IoLimitUpper = PciSegmentRead16 (Address + OFFSET_OF (PCI_TYPE01, Bridge.IoLimitUpper16));

  *Base  = ((UINT64)(IoBase & 0xF0) << 8);
  *Limit = ((UINT64)(IoLimit & 0xF0) << 8) | 0xFFF;
  if ((IoBase & BIT0) != 0) {
    *Base  |= LShiftU64 (IoBaseUpper, 16);
    *Limit |= LShiftU64 (IoLimitUpper, 16);
  }
}

/**
  Decode a PCI-to-PCI bridge memory window from config space.

  @param[in]  Address     Config-space address of the bridge.
  @param[in]  Prefetch    TRUE for the prefetchable window.
  @param[out] Base        Window base.
  @param[out] Limit       Window limit.
**/
STATIC
VOID
ReadBridgeMemWindow (
  IN  UINT64   Address,
  IN  BOOLEAN  Prefetch,
  OUT UINT64   *Base,
  OUT UINT64   *Limit
  )
{
  UINT16  MemBase;
  UINT16  MemLimit;
  UINTN   BaseOffset;
  UINTN   LimitOffset;

  BaseOffset  = Prefetch ?
                OFFSET_OF (PCI_TYPE01, Bridge.PrefetchableMemoryBase) :
                OFFSET_OF (PCI_TYPE01, Bridge.MemoryBase);
  LimitOffset = Prefetch ?
                OFFSET_OF (PCI_TYPE01, Bridge.PrefetchableMemoryLimit) :
                OFFSET_OF (PCI_TYPE01, Bridge.MemoryLimit);
  MemBase     = PciSegmentRead16 (Address + BaseOffset);
  MemLimit    = PciSegmentRead16 (Address + LimitOffset);

  *Base  = ((UINT64)(MemBase & 0xFFF0) << 16);
  *Limit = ((UINT64)(MemLimit & 0xFFF0) << 16) | 0xFFFFF;
  if (Prefetch && ((MemBase & BIT0) != 0)) {
    *Base  |= LShiftU64 (
                PciSegmentRead32 (Address + OFFSET_OF (PCI_TYPE01, Bridge.PrefetchableBaseUpper32)),
                32
                );
    *Limit |= LShiftU64 (
                PciSegmentRead32 (Address + OFFSET_OF (PCI_TYPE01, Bridge.PrefetchableLimitUpper32)),
                32
                );
  }
}

/**
  Compare one live bridge window with the assignment table.

  An empty table window is base 0 and limit 0. A closed live window has
  base greater than limit. An unprogrammed window decodes with base 0.

  @param[in] Func        Table function.
  @param[in] Name        Window name for the mismatch log.
  @param[in] TableBase   Table window base.
  @param[in] TableLimit  Table window limit.
  @param[in] LiveBase    Live window base.
  @param[in] LiveLimit   Live window limit.

  @retval EFI_SUCCESS       The live window matches the table.
  @retval EFI_DEVICE_ERROR  The live window disagrees with the table.
**/
STATIC
EFI_STATUS
VerifyBridgeWindow (
  IN struct cb_pci_function  *Func,
  IN CONST CHAR8             *Name,
  IN UINT64                  TableBase,
  IN UINT64                  TableLimit,
  IN UINT64                  LiveBase,
  IN UINT64                  LiveLimit
  )
{
  BOOLEAN  TablePresent;
  BOOLEAN  LiveOpen;

  TablePresent = (TableBase != 0) || (TableLimit != 0);
  LiveOpen     = (LiveBase < LiveLimit) && (LiveBase != 0);

  if (TablePresent) {
    if ((LiveBase != TableBase) || (LiveLimit != TableLimit)) {
      DEBUG ((
        DEBUG_ERROR,
        "PCI handoff %a window mismatch at %02x:%02x.%x table 0x%lx-0x%lx live 0x%lx-0x%lx\n",
        Name,
        Func->bus,
        Func->devfn >> 3,
        Func->devfn & 7,
        TableBase,
        TableLimit,
        LiveBase,
        LiveLimit
        ));
      return EFI_DEVICE_ERROR;
    }

    return EFI_SUCCESS;
  }

  if (LiveOpen) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff %a window mismatch at %02x:%02x.%x table empty live 0x%lx-0x%lx\n",
      Name,
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7,
      LiveBase,
      LiveLimit
      ));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
VerifyFunction (
  IN struct cb_pci_function  *Func
  )
{
  UINT64      Address;
  UINT16      Vendor;
  UINT16      Device;
  UINT8       Header;
  UINTN       Index;
  UINT32      RomBar;
  UINT8       Primary;
  UINT8       Secondary;
  UINT8       Subordinate;
  UINT64      LiveBase;
  UINT64      LiveLimit;
  EFI_STATUS  Status;

  Address = PciAddr (Func->segment, Func->bus, Func->devfn, 0);
  Vendor  = PciSegmentRead16 (Address);
  Device  = PciSegmentRead16 (Address + 2);
  Header  = PciSegmentRead8 (Address + PCI_HEADER_TYPE_OFFSET) & 0x7F;
  if (Vendor == 0xFFFF) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff missing %02x:%02x.%x expected %04x:%04x\n",
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7,
      Func->vendor,
      Func->device
      ));
    return EFI_NOT_FOUND;
  }

  if ((Vendor != Func->vendor) || (Device != Func->device)) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff ID mismatch %02x:%02x.%x expected %04x:%04x got %04x:%04x\n",
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7,
      Func->vendor,
      Func->device,
      Vendor,
      Device
      ));
    return EFI_DEVICE_ERROR;
  }

  if (Header != Func->header_type) {
    DEBUG ((DEBUG_ERROR, "PCI handoff header mismatch at %02x:%02x.%x\n", Func->bus, Func->devfn >> 3, Func->devfn & 7));
    return EFI_DEVICE_ERROR;
  }

  for (Index = 0; Index < CB_PCI_HANDOFF_MAX_BARS; Index++) {
    if ((Func->bar[Index].flags & CB_PCI_BAR_IMPLEMENTED) == 0) {
      continue;
    }

    ReadBarBase (PciAddr (Func->segment, Func->bus, Func->devfn, PCI_BASE_ADDRESSREG_OFFSET + (Index * 4)), &Func->bar[Index], &LiveBase);
    if (LiveBase != Func->bar[Index].base) {
      DEBUG ((
        DEBUG_ERROR,
        "PCI handoff BAR%u mismatch at %02x:%02x.%x table 0x%lx live 0x%lx\n",
        Index,
        Func->bus,
        Func->devfn >> 3,
        Func->devfn & 7,
        Func->bar[Index].base,
        LiveBase
        ));
      return EFI_DEVICE_ERROR;
    }

    if ((Func->bar[Index].flags & CB_PCI_BAR_MEM64) != 0) {
      Index++;
    }
  }

  if ((Func->rom.flags & CB_PCI_BAR_IMPLEMENTED) != 0) {
    RomBar = PciSegmentRead32 (
               PciAddr (
                 Func->segment,
                 Func->bus,
                 Func->devfn,
                 (Header == HEADER_TYPE_PCI_TO_PCI_BRIDGE) ? PCI_BRIDGE_ROMBAR : PCI_EXPANSION_ROM_BASE
                 )
               );
    if ((RomBar & PCI_EXPANSION_ROM_BASE_ADDRESS_MASK) != (Func->rom.base & PCI_EXPANSION_ROM_BASE_ADDRESS_MASK)) {
      DEBUG ((DEBUG_ERROR, "PCI handoff ROM BAR mismatch at %02x:%02x.%x\n", Func->bus, Func->devfn >> 3, Func->devfn & 7));
      return EFI_DEVICE_ERROR;
    }
  }

  if (Func->sriov_cap != 0) {
    if ((PciSegmentRead32 (Address + Func->sriov_cap) & 0xFFFF) != EFI_PCIE_CAPABILITY_ID_SRIOV) {
      DEBUG ((
        DEBUG_ERROR,
        "PCI handoff SR-IOV capability mismatch at %02x:%02x.%x\n",
        Func->bus,
        Func->devfn >> 3,
        Func->devfn & 7
        ));
      return EFI_DEVICE_ERROR;
    }

    for (Index = 0; Index < CB_PCI_HANDOFF_MAX_BARS; Index++) {
      if ((Func->vf_bar[Index].flags & CB_PCI_BAR_IMPLEMENTED) == 0) {
        continue;
      }

      ReadBarBase (
        Address + Func->sriov_cap + EFI_PCIE_CAPABILITY_ID_SRIOV_BAR0 + (Index * 4),
        &Func->vf_bar[Index],
        &LiveBase
        );
      if (LiveBase != Func->vf_bar[Index].base) {
        DEBUG ((
          DEBUG_ERROR,
          "PCI handoff VF BAR%u mismatch at %02x:%02x.%x table 0x%lx live 0x%lx\n",
          Index,
          Func->bus,
          Func->devfn >> 3,
          Func->devfn & 7,
          Func->vf_bar[Index].base,
          LiveBase
          ));
        return EFI_DEVICE_ERROR;
      }

      if ((Func->vf_bar[Index].flags & CB_PCI_BAR_MEM64) != 0) {
        Index++;
      }
    }
  } else {
    for (Index = 0; Index < CB_PCI_HANDOFF_MAX_BARS; Index++) {
      if ((Func->vf_bar[Index].flags & CB_PCI_BAR_IMPLEMENTED) != 0) {
        DEBUG ((
          DEBUG_ERROR,
          "PCI handoff VF BAR%u recorded without an SR-IOV capability at %02x:%02x.%x\n",
          Index,
          Func->bus,
          Func->devfn >> 3,
          Func->devfn & 7
          ));
        return EFI_DEVICE_ERROR;
      }
    }
  }

  if (Header == HEADER_TYPE_PCI_TO_PCI_BRIDGE) {
    Primary     = PciSegmentRead8 (Address + PCI_BRIDGE_PRIMARY_BUS_REGISTER_OFFSET);
    Secondary   = PciSegmentRead8 (Address + PCI_BRIDGE_SECONDARY_BUS_REGISTER_OFFSET);
    Subordinate = PciSegmentRead8 (Address + PCI_BRIDGE_SUBORDINATE_BUS_REGISTER_OFFSET);
    if ((Primary != Func->primary) ||
        (Secondary != Func->secondary) ||
        (Subordinate != Func->subordinate) ||
        (Func->primary != Func->bus) ||
        (Func->secondary == 0) ||
        (Func->subordinate < Func->secondary))
    {
      DEBUG ((
        DEBUG_ERROR,
        "PCI handoff bridge bus mismatch at %02x:%02x.%x table %u/%u/%u live %u/%u/%u\n",
        Func->bus,
        Func->devfn >> 3,
        Func->devfn & 7,
        Func->primary,
        Func->secondary,
        Func->subordinate,
        Primary,
        Secondary,
        Subordinate
        ));
      return EFI_DEVICE_ERROR;
    }

    ReadBridgeIoWindow (Address, &LiveBase, &LiveLimit);
    Status = VerifyBridgeWindow (Func, "IO", Func->io_base, Func->io_limit, LiveBase, LiveLimit);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    ReadBridgeMemWindow (Address, FALSE, &LiveBase, &LiveLimit);
    Status = VerifyBridgeWindow (Func, "Mem", Func->mem_base, Func->mem_limit, LiveBase, LiveLimit);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    ReadBridgeMemWindow (Address, TRUE, &LiveBase, &LiveLimit);
    Status = VerifyBridgeWindow (Func, "PMem", Func->pmem_base, Func->pmem_limit, LiveBase, LiveLimit);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  } else if ((Func->primary != 0) || (Func->secondary != 0) || (Func->subordinate != 0)) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff recorded bridge bus numbers on a non-bridge at %02x:%02x.%x\n",
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7
      ));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
UINT16
FindPcieCap (
  IN UINT64  Address,
  IN UINT8   CapId
  )
{
  UINT8  Ptr;
  UINT8  Id;
  UINTN  Guard;

  if ((PciSegmentRead16 (Address + PCI_PRIMARY_STATUS_OFFSET) & EFI_PCI_STATUS_CAPABILITY) == 0) {
    return 0;
  }

  Ptr = PciSegmentRead8 (Address + PCI_CAPBILITY_POINTER_OFFSET);
  for (Guard = 0; (Ptr >= 0x40) && (Guard < 48); Guard++) {
    Id = PciSegmentRead8 (Address + Ptr);
    if (Id == CapId) {
      return Ptr;
    }

    Ptr = PciSegmentRead8 (Address + Ptr + 1);
  }

  return 0;
}

STATIC
UINT16
FindExtendedCap (
  IN UINT64  Address,
  IN UINT16  CapId
  )
{
  UINT32  Header;
  UINT16  Offset;
  UINTN   Guard;

  Offset = 0x100;
  for (Guard = 0; (Offset >= 0x100) && (Guard < 64); Guard++) {
    Header = PciSegmentRead32 (Address + Offset);
    if ((Header == 0) || (Header == 0xFFFFFFFF)) {
      return 0;
    }

    if ((Header & 0xFFFF) == CapId) {
      return Offset;
    }

    Offset = (Header >> 20) & 0xFFC;
  }

  return 0;
}

STATIC
VOID
PrepareSriov (
  IN struct cb_pci_function  *Func
  )
{
  UINT64  Address;
  UINT64  AriAddress;
  UINT16  Sriov;
  UINT16  AriSriov;
  UINT16  Ari;
  UINT16  Pf0Ari;
  UINT16  Control;
  UINT32  Supported;
  UINT32  PageSize;
  UINT8   Pf0DevFn;

  if (!PcdGetBool (PcdSrIovSupport) || (Func->sriov_cap == 0)) {
    return;
  }

  Address = PciAddr (Func->segment, Func->bus, Func->devfn, 0);
  Sriov   = Func->sriov_cap;
  if (PcdGetBool (PcdAriSupport)) {
    Pf0DevFn   = Func->devfn & 0xF8;
    AriAddress = PciAddr (Func->segment, Func->bus, Pf0DevFn, 0);
    AriSriov   = FindExtendedCap (AriAddress, EFI_PCIE_CAPABILITY_ID_SRIOV);
    if (AriSriov == 0) {
      AriAddress = Address;
      AriSriov   = Sriov;
    }

    Ari    = FindExtendedCap (Address, EFI_PCIE_CAPABILITY_ID_ARI);
    Pf0Ari = FindExtendedCap (AriAddress, EFI_PCIE_CAPABILITY_ID_ARI);
    if ((Ari != 0) || (Pf0Ari != 0)) {
      Control  = PciSegmentRead16 (AriAddress + AriSriov + EFI_PCIE_CAPABILITY_ID_SRIOV_CONTROL);
      Control |= EFI_PCIE_CAPABILITY_ID_SRIOV_CONTROL_ARI_HIERARCHY;
      PciSegmentWrite16 (AriAddress + AriSriov + EFI_PCIE_CAPABILITY_ID_SRIOV_CONTROL, Control);
    }
  }

  Supported = PciSegmentRead32 (Address + Sriov + EFI_PCIE_CAPABILITY_ID_SRIOV_SUPPORTED_PAGE_SIZE);
  PageSize  = PcdGet32 (PcdSrIovSystemPageSize) & Supported;
  if (PageSize != 0) {
    PciSegmentWrite32 (Address + Sriov + EFI_PCIE_CAPABILITY_ID_SRIOV_SYSTEM_PAGE_SIZE, PageSize);
  }
}

STATIC
BOOLEAN
DownstreamDeviceHasAri (
  IN struct cb_pci_function  *Bridge
  )
{
  UINT8   Secondary;
  UINT64  Address;
  UINT16  Vendor;

  Secondary = Bridge->secondary;
  Address   = PciAddr (Bridge->segment, Secondary, 0, 0);
  Vendor    = PciSegmentRead16 (Address);
  if (Vendor == 0xFFFF) {
    return FALSE;
  }

  return FindExtendedCap (Address, EFI_PCIE_CAPABILITY_ID_ARI) != 0;
}

STATIC
VOID
PrepareBridgeAri (
  IN struct cb_pci_function  *Func
  )
{
  UINT64                   Address;
  UINT16                   Pcie;
  PCI_REG_PCIE_CAPABILITY  Capability;
  UINT32                   DevCap2;
  UINT16                   DevCtl2;

  if (!PcdGetBool (PcdAriSupport) || (Func->header_type != HEADER_TYPE_PCI_TO_PCI_BRIDGE)) {
    return;
  }

  Address = PciAddr (Func->segment, Func->bus, Func->devfn, 0);
  Pcie    = FindPcieCap (Address, EFI_PCI_CAPABILITY_ID_PCIEXP);
  if (Pcie == 0) {
    return;
  }

  Capability.Uint16 = PciSegmentRead16 (Address + Pcie + 2);
  if ((Capability.Bits.Version < PCI_EXPRESS_CAPABILITY_VER2) ||
      ((Capability.Bits.DevicePortType != PCIE_DEVICE_PORT_TYPE_ROOT_PORT) &&
       (Capability.Bits.DevicePortType != PCIE_DEVICE_PORT_TYPE_DOWNSTREAM_PORT)))
  {
    return;
  }

  DevCap2 = PciSegmentRead32 (Address + Pcie + EFI_PCIE_CAPABILITY_DEVICE_CAPABILITIES_2_OFFSET);
  if ((DevCap2 & EFI_PCIE_CAPABILITY_DEVICE_CAPABILITIES_2_ARI_FORWARDING) == 0) {
    return;
  }

  if (!DownstreamDeviceHasAri (Func)) {
    return;
  }

  DevCtl2  = PciSegmentRead16 (Address + Pcie + EFI_PCIE_CAPABILITY_DEVICE_CONTROL_2_OFFSET);
  DevCtl2 |= EFI_PCIE_CAPABILITY_DEVICE_CONTROL_2_ARI_FORWARDING;
  PciSegmentWrite16 (Address + Pcie + EFI_PCIE_CAPABILITY_DEVICE_CONTROL_2_OFFSET, DevCtl2);
}

STATIC
EFI_STATUS
LoadOptionRom (
  IN PCI_HANDOFF_DEVICE      *Dev,
  IN struct cb_pci_function  *Func
  )
{
  UINT64  Address;
  UINT32  RomBar;
  UINTN   RomOffset;
  UINT8   Indicator;
  UINT16  PcirOffset;
  UINT32  Pcir;
  UINT32  ImageLength;
  UINT8   *Buffer;
  UINTN   Total;
  UINTN   RomSize;

  if (!PcdGetBool (PcdPciHandoffLoadOptionRoms) ||
      ((Func->rom.flags & CB_PCI_BAR_IMPLEMENTED) == 0) ||
      (Func->rom.base == 0) ||
      (Func->rom.size == 0))
  {
    return EFI_SUCCESS;
  }

  RomSize   = (UINTN)Func->rom.size;
  RomOffset = (Func->header_type == HEADER_TYPE_PCI_TO_PCI_BRIDGE) ?
              PCI_BRIDGE_ROMBAR : PCI_EXPANSION_ROM_BASE;
  Address = PciAddr (Func->segment, Func->bus, Func->devfn, 0);
  RomBar  = PciSegmentRead32 (Address + RomOffset);
  PciSegmentWrite32 (Address + RomOffset, RomBar | PCI_EXPANSION_ROM_BASE_ENABLE);

  Buffer = AllocatePool (RomSize);
  if (Buffer == NULL) {
    PciSegmentWrite32 (Address + RomOffset, RomBar & ~PCI_EXPANSION_ROM_BASE_ENABLE);
    return EFI_OUT_OF_RESOURCES;
  }

  CopyMem (Buffer, (VOID *)(UINTN)Func->rom.base, RomSize);
  PciSegmentWrite32 (Address + RomOffset, RomBar & ~PCI_EXPANSION_ROM_BASE_ENABLE);

  Total = 0;
  while ((Total + 0x1A) <= RomSize) {
    if ((Buffer[Total] != 0x55) || (Buffer[Total + 1] != 0xAA)) {
      break;
    }

    PcirOffset = *(UINT16 *)(Buffer + Total + 0x18);
    if ((Total + PcirOffset + 0x16) > RomSize) {
      break;
    }

    Pcir = *(UINT32 *)(Buffer + Total + PcirOffset);
    if (Pcir != SIGNATURE_32 ('P', 'C', 'I', 'R')) {
      break;
    }

    ImageLength = *(UINT16 *)(Buffer + Total + PcirOffset + 0x10) * 512;
    if ((ImageLength == 0) || ((Total + ImageLength) > RomSize)) {
      break;
    }

    Indicator = Buffer[Total + PcirOffset + 0x15];
    Total    += ImageLength;
    if ((Indicator & 0x80) != 0) {
      break;
    }
  }

  if (Total == 0) {
    FreePool (Buffer);
    return EFI_SUCCESS;
  }

  Dev->RomImage = Buffer;
  Dev->RomSize  = Total;
  return EFI_SUCCESS;
}

STATIC
struct cb_pci_function *
FindBridgeForSecondary (
  IN struct cb_pci_function  *Functions,
  IN UINT32                  Count,
  IN UINT16                  Segment,
  IN UINT8                   Secondary
  )
{
  UINT32  Index;

  for (Index = 0; Index < Count; Index++) {
    if ((Functions[Index].segment != Segment) ||
        (Functions[Index].header_type != HEADER_TYPE_PCI_TO_PCI_BRIDGE))
    {
      continue;
    }

    if (Functions[Index].secondary == Secondary) {
      return &Functions[Index];
    }
  }

  return NULL;
}

/**
  Find the handoff root that owns a bus on a segment.

  Several roots can share a segment and split the bus range. Match both
  the segment and the function or controller bus.

  @param[in] Roots      Table root array.
  @param[in] RootCount  Number of table roots.
  @param[in] Segment    PCI segment number.
  @param[in] Bus        Bus number to locate.

  @return The matching root, or NULL if no root covers the bus.
**/
STATIC
struct cb_pci_root *
FindRootForBus (
  IN struct cb_pci_root  *Roots,
  IN UINT32              RootCount,
  IN UINT16              Segment,
  IN UINT8               Bus
  )
{
  UINT32  Index;

  for (Index = 0; Index < RootCount; Index++) {
    if ((Roots[Index].segment == Segment) &&
        (Bus >= Roots[Index].bus_start) &&
        (Bus <= Roots[Index].bus_end))
    {
      return &Roots[Index];
    }
  }

  return NULL;
}

/**
  Read the root-bridge bus start from the controller device path.

  PciHostBridgeLibHandoff sets the ACPI UID to that root's bus_start.

  @param[in]  Path      Root-bridge device path.
  @param[out] BusStart  Root bus start from the ACPI UID.

  @retval TRUE   The ACPI node was found.
  @retval FALSE  The device path has no ACPI node.
**/
STATIC
BOOLEAN
GetRootPathBusStart (
  IN  EFI_DEVICE_PATH_PROTOCOL  *Path,
  OUT UINT8                     *BusStart
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Node;

  for (Node = Path; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
    if ((DevicePathType (Node) == ACPI_DEVICE_PATH) &&
        (DevicePathSubType (Node) == ACPI_DP))
    {
      *BusStart = (UINT8)((ACPI_HID_DEVICE_PATH *)Node)->UID;
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
EFI_DEVICE_PATH_PROTOCOL *
CreateDevicePath (
  IN EFI_DEVICE_PATH_PROTOCOL  *RootPath,
  IN struct cb_pci_root        *Roots,
  IN UINT32                    RootCount,
  IN struct cb_pci_function    *Functions,
  IN UINT32                    FunctionCount,
  IN struct cb_pci_function    *Func
  )
{
  PCI_DEVICE_PATH           Node;
  EFI_DEVICE_PATH_PROTOCOL  *Path;
  EFI_DEVICE_PATH_PROTOCOL  *Next;
  struct cb_pci_function    *Stack[PCI_HANDOFF_MAX_PATH_DEPTH];
  struct cb_pci_function    *Parent;
  struct cb_pci_root        *Root;
  UINT8                     RootBus;
  UINT8                     Bus;
  UINTN                     Depth;
  UINTN                     Index;

  Root = FindRootForBus (Roots, RootCount, Func->segment, Func->bus);
  if (Root == NULL) {
    return NULL;
  }

  RootBus = Root->bus_start;

  Depth = 0;
  Bus   = Func->bus;
  while (Bus != RootBus) {
    if (Depth >= PCI_HANDOFF_MAX_PATH_DEPTH) {
      return NULL;
    }

    Parent = FindBridgeForSecondary (Functions, FunctionCount, Func->segment, Bus);
    if (Parent == NULL) {
      DEBUG ((
        DEBUG_ERROR,
        "PCI handoff has no parent bridge for %02x:%02x.%x\n",
        Func->bus,
        Func->devfn >> 3,
        Func->devfn & 7
        ));
      return NULL;
    }

    Stack[Depth++] = Parent;
    Bus            = Parent->bus;
  }

  Path = RootPath;
  Node.Header.Type    = HARDWARE_DEVICE_PATH;
  Node.Header.SubType = HW_PCI_DP;
  SetDevicePathNodeLength (&Node.Header, sizeof (Node));

  for (Index = Depth; Index > 0; Index--) {
    Node.Device   = Stack[Index - 1]->devfn >> 3;
    Node.Function = Stack[Index - 1]->devfn & 7;
    Next          = AppendDevicePathNode (Path, &Node.Header);
    if (Path != RootPath) {
      FreePool (Path);
    }

    if (Next == NULL) {
      return NULL;
    }

    Path = Next;
  }

  Node.Device   = Func->devfn >> 3;
  Node.Function = Func->devfn & 7;
  Next          = AppendDevicePathNode (Path, &Node.Header);
  if (Path != RootPath) {
    FreePool (Path);
  }

  return Next;
}

STATIC
EFI_STATUS
GetHandoffHob (
  OUT PCI_RESOURCE_HANDOFF_HOB  **Hob,
  OUT struct cb_pci_root        **Roots,
  OUT struct cb_pci_function    **Functions
  )
{
  EFI_HOB_GUID_TYPE         *GuidHob;
  PCI_RESOURCE_HANDOFF_HOB  *Data;
  UINTN                     HobSize;
  UINTN                     Need;

  GuidHob = GetFirstGuidHob (&gUefiPayloadPciResourceHandoffHobGuid);
  if (GuidHob == NULL) {
    DEBUG ((DEBUG_ERROR, "FATAL: PCI_RESOURCE_HANDOFF requires a 0x004d table\n"));
    ASSERT (FALSE);
    return EFI_DEVICE_ERROR;
  }

  Data    = (PCI_RESOURCE_HANDOFF_HOB *)GET_GUID_HOB_DATA (GuidHob);
  HobSize = GET_GUID_HOB_DATA_SIZE (GuidHob);
  Need    = sizeof (*Data) +
            (Data->RootCount * sizeof (struct cb_pci_root)) +
            (Data->FunctionCount * sizeof (struct cb_pci_function));
  if ((Data->RootCount == 0) || (HobSize < Need)) {
    DEBUG ((DEBUG_ERROR, "PCI resource handoff HOB is truncated\n"));
    return EFI_DEVICE_ERROR;
  }

  *Hob       = Data;
  *Roots     = (struct cb_pci_root *)(Data + 1);
  *Functions = (struct cb_pci_function *)(*Roots + Data->RootCount);
  return EFI_SUCCESS;
}

STATIC
struct cb_pci_function *
FindBridgeForBus (
  IN struct cb_pci_function  *Functions,
  IN UINT32                  Count,
  IN UINT16                  Segment,
  IN UINT8                   Bus
  )
{
  UINT32                  Index;
  struct cb_pci_function  *Best;
  UINT8                   BestSecondary;

  Best          = NULL;
  BestSecondary = 0;

  for (Index = 0; Index < Count; Index++) {
    if ((Functions[Index].segment != Segment) ||
        (Functions[Index].header_type != HEADER_TYPE_PCI_TO_PCI_BRIDGE))
    {
      continue;
    }

    if ((Bus < Functions[Index].secondary) || (Bus > Functions[Index].subordinate)) {
      continue;
    }

    if ((Best == NULL) || (Functions[Index].secondary >= BestSecondary)) {
      Best          = &Functions[Index];
      BestSecondary = Functions[Index].secondary;
    }
  }

  return Best;
}

STATIC
UINT16
MaxDevFnOnBus (
  IN struct cb_pci_function  *Functions,
  IN UINT32                  Count,
  IN UINT16                  Segment,
  IN UINT8                   Bus
  )
{
  struct cb_pci_function   *Bridge;
  UINT64                   Address;
  UINT16                   Pcie;
  PCI_REG_PCIE_CAPABILITY  Capability;

  Bridge = FindBridgeForBus (Functions, Count, Segment, Bus);
  if (Bridge == NULL) {
    return (UINT16)((PCI_MAX_DEVICE * 8) + PCI_MAX_FUNC);
  }

  Address = PciAddr (Segment, Bridge->bus, Bridge->devfn, 0);
  Pcie    = FindPcieCap (Address, EFI_PCI_CAPABILITY_ID_PCIEXP);
  if (Pcie == 0) {
    return (UINT16)((PCI_MAX_DEVICE * 8) + PCI_MAX_FUNC);
  }

  Capability.Uint16 = PciSegmentRead16 (Address + Pcie + 2);
  if ((Capability.Bits.DevicePortType != PCIE_DEVICE_PORT_TYPE_ROOT_PORT) &&
      (Capability.Bits.DevicePortType != PCIE_DEVICE_PORT_TYPE_DOWNSTREAM_PORT))
  {
    return (UINT16)((PCI_MAX_DEVICE * 8) + PCI_MAX_FUNC);
  }

  //
  // A PCIe link has one downstream device while ARI Forwarding is clear.
  // Scanning devices 1-31 aliases that endpoint on some root ports.
  //
  return PCI_MAX_FUNC;
}

/**
  Return the bus range that owns this function.

  A downstream function uses the table parent bridge secondary and
  subordinate numbers. A root-bus function uses the table root range.

  @param[in]  Roots          Table root array.
  @param[in]  RootCount      Number of table roots.
  @param[in]  Functions      Table function array.
  @param[in]  FunctionCount  Number of table functions.
  @param[in]  Func           Function whose owner range is requested.
  @param[out] BusStart       First bus in the owner range.
  @param[out] BusEnd         Last bus in the owner range.

  @retval EFI_SUCCESS    The owner range was found.
  @retval EFI_NOT_FOUND  No parent bridge or root covers the function.
**/
STATIC
EFI_STATUS
GetOwnerBusRange (
  IN  struct cb_pci_root      *Roots,
  IN  UINT32                  RootCount,
  IN  struct cb_pci_function  *Functions,
  IN  UINT32                  FunctionCount,
  IN  struct cb_pci_function  *Func,
  OUT UINT8                   *BusStart,
  OUT UINT8                   *BusEnd
  )
{
  struct cb_pci_function  *Bridge;
  struct cb_pci_root      *Root;

  Bridge = FindBridgeForBus (Functions, FunctionCount, Func->segment, Func->bus);
  if (Bridge != NULL) {
    *BusStart = Bridge->secondary;
    *BusEnd   = Bridge->subordinate;
    return EFI_SUCCESS;
  }

  Root = FindRootForBus (Roots, RootCount, Func->segment, Func->bus);
  if (Root == NULL) {
    return EFI_NOT_FOUND;
  }

  *BusStart = Root->bus_start;
  *BusEnd   = Root->bus_end;
  return EFI_SUCCESS;
}

/**
  Read First VF Offset and VF Stride after programming NumVFs.

  Those fields are unused while NumVFs is 0, and they may change with
  NumVFs or ARI Capable Hierarchy. Program ARI the same way PrepareSriov()
  will, write NumVFs = TotalVFs, read the routing, then restore NumVFs
  and the original ARI bit. VF Enable stays clear.

  @param[in]  Func     Table function whose SR-IOV capability is live.
  @param[out] FirstVf  First VF Offset for TotalVFs.
  @param[out] Stride   VF Stride for TotalVFs.

  @retval EFI_SUCCESS       Routing fields were read.
  @retval EFI_DEVICE_ERROR  VFs are enabled or the capability is missing.
**/
STATIC
EFI_STATUS
ReadProgrammedSriovRouting (
  IN  struct cb_pci_function  *Func,
  OUT UINT16                  *FirstVf,
  OUT UINT16                  *Stride
  )
{
  UINT64  Address;
  UINT64  AriAddress;
  UINT16  Sriov;
  UINT16  AriSriov;
  UINT16  Control;
  UINT16  AriControl;
  UINT16  OldNumVfs;
  UINT16  AriCap;
  UINT16  Pf0AriCap;
  UINT8   Pf0DevFn;

  Address = PciAddr (Func->segment, Func->bus, Func->devfn, 0);
  Sriov   = Func->sriov_cap;
  if (Sriov == 0) {
    return EFI_DEVICE_ERROR;
  }

  Control = PciSegmentRead16 (Address + Sriov + EFI_PCIE_CAPABILITY_ID_SRIOV_CONTROL);
  if ((Control & BIT0) != 0) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff SR-IOV VFs already enabled at %02x:%02x.%x\n",
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7
      ));
    return EFI_DEVICE_ERROR;
  }

  Pf0DevFn   = Func->devfn & 0xF8;
  AriAddress = PciAddr (Func->segment, Func->bus, Pf0DevFn, 0);
  AriSriov   = FindExtendedCap (AriAddress, EFI_PCIE_CAPABILITY_ID_SRIOV);
  if (AriSriov == 0) {
    AriAddress = Address;
    AriSriov   = Sriov;
  }

  AriControl = PciSegmentRead16 (AriAddress + AriSriov + EFI_PCIE_CAPABILITY_ID_SRIOV_CONTROL);
  if ((AriControl & BIT0) != 0) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff SR-IOV VFs already enabled at %02x:%02x.%x\n",
      Func->bus,
      Pf0DevFn >> 3,
      Pf0DevFn & 7
      ));
    return EFI_DEVICE_ERROR;
  }

  AriCap    = FindExtendedCap (Address, EFI_PCIE_CAPABILITY_ID_ARI);
  Pf0AriCap = FindExtendedCap (AriAddress, EFI_PCIE_CAPABILITY_ID_ARI);
  if (PcdGetBool (PcdAriSupport) && ((AriCap != 0) || (Pf0AriCap != 0)) &&
      ((AriControl & EFI_PCIE_CAPABILITY_ID_SRIOV_CONTROL_ARI_HIERARCHY) == 0))
  {
    PciSegmentWrite16 (
      AriAddress + AriSriov + EFI_PCIE_CAPABILITY_ID_SRIOV_CONTROL,
      AriControl | EFI_PCIE_CAPABILITY_ID_SRIOV_CONTROL_ARI_HIERARCHY
      );
  }

  OldNumVfs = PciSegmentRead16 (Address + Sriov + EFI_PCIE_CAPABILITY_ID_SRIOV_NUMVFS);
  PciSegmentWrite16 (
    Address + Sriov + EFI_PCIE_CAPABILITY_ID_SRIOV_NUMVFS,
    Func->total_vfs
    );
  *FirstVf = PciSegmentRead16 (Address + Sriov + EFI_PCIE_CAPABILITY_ID_SRIOV_FIRSTVF);
  *Stride  = PciSegmentRead16 (Address + Sriov + EFI_PCIE_CAPABILITY_ID_SRIOV_VFSTRIDE);
  PciSegmentWrite16 (Address + Sriov + EFI_PCIE_CAPABILITY_ID_SRIOV_NUMVFS, OldNumVfs);

  if (PcdGetBool (PcdAriSupport) && ((AriCap != 0) || (Pf0AriCap != 0)) &&
      ((AriControl & EFI_PCIE_CAPABILITY_ID_SRIOV_CONTROL_ARI_HIERARCHY) == 0))
  {
    PciSegmentWrite16 (
      AriAddress + AriSriov + EFI_PCIE_CAPABILITY_ID_SRIOV_CONTROL,
      AriControl
      );
  }

  if (*FirstVf == 0) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff SR-IOV First VF Offset is 0 at %02x:%02x.%x\n",
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7
      ));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

/**
  Verify SR-IOV routing fields and VF bus range against live config.

  The table records TotalVFs, First VF Offset, VF Stride, and the
  resulting VF bus start and end. Offset and stride are read after
  programming NumVFs and ARI Capable Hierarchy. The VF buses must lie
  inside the parent bridge or root bus range.

  @param[in] Roots          Table root array.
  @param[in] RootCount      Number of table roots.
  @param[in] Functions      Table function array.
  @param[in] FunctionCount  Number of table functions.
  @param[in] Func           Table function to verify.

  @retval EFI_SUCCESS       The SR-IOV bus fields match.
  @retval EFI_DEVICE_ERROR  A live field or VF bus range disagrees.
**/
STATIC
EFI_STATUS
VerifySriovBuses (
  IN struct cb_pci_root      *Roots,
  IN UINT32                  RootCount,
  IN struct cb_pci_function  *Functions,
  IN UINT32                  FunctionCount,
  IN struct cb_pci_function  *Func
  )
{
  EFI_STATUS  Status;
  UINT64      Address;
  UINT16      TotalVfs;
  UINT16      FirstVf;
  UINT16      Stride;
  UINT32      FirstRid;
  UINT32      LastRid;
  UINT8       BusStart;
  UINT8       BusEnd;
  UINT8       VfBusStart;
  UINT8       VfBusEnd;

  if (Func->sriov_cap == 0) {
    if ((Func->total_vfs != 0) ||
        (Func->first_vf_offset != 0) ||
        (Func->vf_stride != 0) ||
        (Func->vf_bus_start != 0) ||
        (Func->vf_bus_end != 0))
    {
      DEBUG ((
        DEBUG_ERROR,
        "PCI handoff VF bus range recorded without an SR-IOV capability at %02x:%02x.%x\n",
        Func->bus,
        Func->devfn >> 3,
        Func->devfn & 7
        ));
      return EFI_DEVICE_ERROR;
    }

    return EFI_SUCCESS;
  }

  Address  = PciAddr (Func->segment, Func->bus, Func->devfn, 0);
  TotalVfs = PciSegmentRead16 (Address + Func->sriov_cap + EFI_PCIE_CAPABILITY_ID_SRIOV_TOTALVFS);
  if (TotalVfs != Func->total_vfs) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff SR-IOV TotalVFs mismatch at %02x:%02x.%x\n",
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7
      ));
    return EFI_DEVICE_ERROR;
  }

  if (Func->total_vfs == 0) {
    if ((Func->first_vf_offset != 0) ||
        (Func->vf_stride != 0) ||
        (Func->vf_bus_start != 0) ||
        (Func->vf_bus_end != 0))
    {
      DEBUG ((
        DEBUG_ERROR,
        "PCI handoff VF bus range recorded without VFs at %02x:%02x.%x\n",
        Func->bus,
        Func->devfn >> 3,
        Func->devfn & 7
        ));
      return EFI_DEVICE_ERROR;
    }

    return EFI_SUCCESS;
  }

  Status = ReadProgrammedSriovRouting (Func, &FirstVf, &Stride);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((FirstVf != Func->first_vf_offset) ||
      (Stride != Func->vf_stride))
  {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff SR-IOV routing mismatch at %02x:%02x.%x\n",
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7
      ));
    return EFI_DEVICE_ERROR;
  }

  if ((Func->total_vfs > 1) && (Func->vf_stride == 0)) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff VF stride is 0 with TotalVFs %u at %02x:%02x.%x\n",
      Func->total_vfs,
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7
      ));
    return EFI_DEVICE_ERROR;
  }

  FirstRid = ((UINT32)Func->bus << 8) + Func->devfn + Func->first_vf_offset;
  LastRid  = FirstRid + ((UINT32)(Func->total_vfs - 1) * Func->vf_stride);
  if ((FirstRid > MAX_UINT16) || (LastRid > MAX_UINT16)) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff VF RID overflows at %02x:%02x.%x\n",
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7
      ));
    return EFI_DEVICE_ERROR;
  }

  VfBusStart = (UINT8)(FirstRid >> 8);
  VfBusEnd   = (UINT8)(LastRid >> 8);
  if ((Func->vf_bus_start != VfBusStart) || (Func->vf_bus_end != VfBusEnd)) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff VF bus range mismatch at %02x:%02x.%x table %u-%u live %u-%u\n",
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7,
      Func->vf_bus_start,
      Func->vf_bus_end,
      VfBusStart,
      VfBusEnd
      ));
    return EFI_DEVICE_ERROR;
  }

  if (EFI_ERROR (GetOwnerBusRange (Roots, RootCount, Functions, FunctionCount, Func, &BusStart, &BusEnd)) ||
      (VfBusStart < BusStart) ||
      (VfBusEnd > BusEnd) ||
      (VfBusStart > VfBusEnd))
  {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff VF buses %u-%u are outside the parent range at %02x:%02x.%x\n",
      VfBusStart,
      VfBusEnd,
      Func->bus,
      Func->devfn >> 3,
      Func->devfn & 7
      ));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
VerifyBridgeTopology (
  IN struct cb_pci_root      *Roots,
  IN UINT32                  RootCount,
  IN struct cb_pci_function  *Functions,
  IN UINT32                  FunctionCount
  );

STATIC
EFI_STATUS
VerifyHandoffTable (
  VOID
  )
{
  EFI_STATUS                Status;
  PCI_RESOURCE_HANDOFF_HOB  *Hob;
  struct cb_pci_root        *Roots;
  struct cb_pci_function    *Functions;
  UINT32                    Index;

  Status = GetHandoffHob (&Hob, &Roots, &Functions);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (Index = 0; Index < Hob->FunctionCount; Index++) {
    Status = VerifyFunction (&Functions[Index]);
    if (Status == EFI_NOT_FOUND) {
      continue;
    }

    if (EFI_ERROR (Status)) {
      return Status;
    }

    Status = VerifySriovBuses (
               Roots,
               Hob->RootCount,
               Functions,
               Hob->FunctionCount,
               &Functions[Index]
               );
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  return VerifyBridgeTopology (Roots, Hob->RootCount, Functions, Hob->FunctionCount);
}

/**
  Verify that table bus numbers form a single parent hierarchy.

  Every function that is not on the root bus must sit on a bridge
  secondary bus. Nested bridge ranges must lie inside the parent
  subordinate bus. Two bridges on one segment must not share a
  secondary bus.

  @param[in] Roots          Table root array.
  @param[in] RootCount      Number of table roots.
  @param[in] Functions      Table function array.
  @param[in] FunctionCount  Number of table functions.

  @retval EFI_SUCCESS       The table bus hierarchy is consistent.
  @retval EFI_DEVICE_ERROR  A bus number or parent range is invalid.
**/
STATIC
EFI_STATUS
VerifyBridgeTopology (
  IN struct cb_pci_root      *Roots,
  IN UINT32                  RootCount,
  IN struct cb_pci_function  *Functions,
  IN UINT32                  FunctionCount
  )
{
  UINT32                  Index;
  UINT32                  Other;
  struct cb_pci_root      *Root;
  struct cb_pci_function  *Parent;

  for (Index = 0; Index < FunctionCount; Index++) {
    if (Functions[Index].header_type == HEADER_TYPE_PCI_TO_PCI_BRIDGE) {
      for (Other = Index + 1; Other < FunctionCount; Other++) {
        if ((Functions[Other].segment == Functions[Index].segment) &&
            (Functions[Other].header_type == HEADER_TYPE_PCI_TO_PCI_BRIDGE) &&
            (Functions[Other].secondary == Functions[Index].secondary))
        {
          DEBUG ((
            DEBUG_ERROR,
            "PCI handoff duplicate secondary bus %u at %02x:%02x.%x\n",
            Functions[Index].secondary,
            Functions[Index].bus,
            Functions[Index].devfn >> 3,
            Functions[Index].devfn & 7
            ));
          return EFI_DEVICE_ERROR;
        }
      }
    }

    Root = FindRootForBus (
             Roots,
             RootCount,
             Functions[Index].segment,
             Functions[Index].bus
             );
    if (Root == NULL) {
      DEBUG ((
        DEBUG_ERROR,
        "PCI handoff has no root for %02x:%02x.%x\n",
        Functions[Index].bus,
        Functions[Index].devfn >> 3,
        Functions[Index].devfn & 7
        ));
      return EFI_DEVICE_ERROR;
    }

    if (Functions[Index].bus == Root->bus_start) {
      continue;
    }

    Parent = FindBridgeForSecondary (
               Functions,
               FunctionCount,
               Functions[Index].segment,
               Functions[Index].bus
               );
    if (Parent == NULL) {
      DEBUG ((
        DEBUG_ERROR,
        "PCI handoff has no parent bridge for %02x:%02x.%x\n",
        Functions[Index].bus,
        Functions[Index].devfn >> 3,
        Functions[Index].devfn & 7
        ));
      return EFI_DEVICE_ERROR;
    }

    if ((Functions[Index].header_type == HEADER_TYPE_PCI_TO_PCI_BRIDGE) &&
        ((Functions[Index].secondary <= Functions[Index].bus) ||
         (Functions[Index].subordinate > Parent->subordinate)))
    {
      DEBUG ((
        DEBUG_ERROR,
        "PCI handoff nested bridge buses %u-%u exceed parent subordinate %u at %02x:%02x.%x\n",
        Functions[Index].secondary,
        Functions[Index].subordinate,
        Parent->subordinate,
        Functions[Index].bus,
        Functions[Index].devfn >> 3,
        Functions[Index].devfn & 7
        ));
      return EFI_DEVICE_ERROR;
    }
  }

  return EFI_SUCCESS;
}

STATIC
VOID
FreePciHandoffDevice (
  IN PCI_HANDOFF_DEVICE  *PciDev
  )
{
  if (PciDev->DevicePath != NULL) {
    FreePool (PciDev->DevicePath);
  }

  if (PciDev->RomImage != NULL) {
    FreePool (PciDev->RomImage);
  }

  FreePool (PciDev);
}

/**
  Uninstall one adopted PCI device and free its enumerator state.

  @param[in] This        Driver binding instance.
  @param[in] Controller  Root-bridge controller handle.
  @param[in] Handle      Child PCI handle.

  @retval EFI_SUCCESS       The child was removed.
  @retval other             The child is still in use or is not ours.
**/
STATIC
EFI_STATUS
DeregisterPciHandoffDevice (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_HANDLE                   Handle
  )
{
  EFI_STATUS           Status;
  EFI_PCI_IO_PROTOCOL  *PciIo;
  PCI_HANDOFF_DEVICE   *PciDev;

  Status = gBS->OpenProtocol (
                  Handle,
                  &gEfiPciIoProtocolGuid,
                  (VOID **)&PciIo,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_GET_PROTOCOL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  PciDev = PCI_HANDOFF_DEVICE_FROM_PCI_IO (PciIo);
  if (PciDev->Controller != Controller) {
    return EFI_DEVICE_ERROR;
  }

  gBS->CloseProtocol (
         Controller,
         &gEfiPciRootBridgeIoProtocolGuid,
         This->DriverBindingHandle,
         Handle
         );

  Status = gBS->UninstallMultipleProtocolInterfaces (
                  Handle,
                  &gEfiPciIoProtocolGuid,
                  &PciDev->PciIo,
                  &gEfiDevicePathProtocolGuid,
                  PciDev->DevicePath,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    gBS->OpenProtocol (
           Controller,
           &gEfiPciRootBridgeIoProtocolGuid,
           (VOID **)&PciDev->RootBridgeIo,
           This->DriverBindingHandle,
           Handle,
           EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER
           );
    return Status;
  }

  RemoveEntryList (&PciDev->Link);
  FreePciHandoffDevice (PciDev);
  return EFI_SUCCESS;
}

/**
  Remove every adopted PCI device that belongs to this root bridge.

  @param[in] This        Driver binding instance.
  @param[in] Controller  Root-bridge controller handle.

  @retval EFI_SUCCESS       Every child on this controller was removed.
  @retval EFI_DEVICE_ERROR  At least one child is still in use.
**/
STATIC
EFI_STATUS
DeregisterPciHandoffChildren (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller
  )
{
  LIST_ENTRY          *Link;
  LIST_ENTRY          *Next;
  PCI_HANDOFF_DEVICE  *PciDev;
  EFI_STATUS          Status;
  BOOLEAN             AllStopped;

  AllStopped = TRUE;
  Link       = GetFirstNode (&mPciHandoffDeviceList);
  while (!IsNull (&mPciHandoffDeviceList, Link)) {
    Next   = GetNextNode (&mPciHandoffDeviceList, Link);
    PciDev = PCI_HANDOFF_DEVICE_FROM_LINK (Link);
    if (PciDev->Controller == Controller) {
      Status = DeregisterPciHandoffDevice (This, Controller, PciDev->Handle);
      if (EFI_ERROR (Status)) {
        AllStopped = FALSE;
      }
    }

    Link = Next;
  }

  return AllStopped ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

STATIC
EFI_STATUS
EnumerateRoot (
  IN EFI_HANDLE  Controller,
  IN EFI_HANDLE  DriverBindingHandle
  )
{
  EFI_STATUS                       Status;
  PCI_RESOURCE_HANDOFF_HOB         *Hob;
  struct cb_pci_root               *Roots;
  struct cb_pci_function           *Functions;
  struct cb_pci_root               *Root;
  EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL  *RootIo;
  EFI_DEVICE_PATH_PROTOCOL         *RootPath;
  UINT32                           Index;
  UINT8                            Bus;
  UINT16                           DevFn;
  UINT16                           MaxDevFn;
  UINT16                           Vendor;
  UINT16                           DeviceId;
  PCI_HANDOFF_DEVICE               *PciDev;
  EFI_HANDLE                       Handle;
  UINTN                            BarIndex;

  Status = GetHandoffHob (&Hob, &Roots, &Functions);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->HandleProtocol (Controller, &gEfiPciRootBridgeIoProtocolGuid, (VOID **)&RootIo);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->HandleProtocol (Controller, &gEfiDevicePathProtocolGuid, (VOID **)&RootPath);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Root = NULL;
  if (GetRootPathBusStart (RootPath, &Bus)) {
    Root = FindRootForBus (Roots, Hob->RootCount, (UINT16)RootIo->SegmentNumber, Bus);
  }

  if (Root == NULL) {
    DEBUG ((
      DEBUG_ERROR,
      "PCI handoff has no root for segment %u\n",
      RootIo->SegmentNumber
      ));
    return EFI_DEVICE_ERROR;
  }

  for (Bus = Root->bus_start; Bus <= Root->bus_end; Bus++) {
    MaxDevFn = MaxDevFnOnBus (Functions, Hob->FunctionCount, Root->segment, Bus);
    for (DevFn = 0; DevFn <= MaxDevFn; DevFn++) {
      Vendor = PciSegmentRead16 (PciAddr (Root->segment, Bus, DevFn, 0));
      if (Vendor == 0xFFFF) {
        if ((DevFn & 7) == 0) {
          DevFn = (UINT16)(DevFn + 7);
        }

        continue;
      }

      if (!FunctionInTable (Functions, Hob->FunctionCount, Root->segment, Bus, DevFn)) {
        DeviceId = PciSegmentRead16 (PciAddr (Root->segment, Bus, DevFn, 2));
        DEBUG ((
          DEBUG_ERROR,
          "Ignoring extra PCI function %02x:%02x.%x %04x:%04x\n",
          Bus,
          DevFn >> 3,
          DevFn & 7,
          Vendor,
          DeviceId
          ));
      }
    }
  }

  for (Index = 0; Index < Hob->FunctionCount; Index++) {
    if ((Functions[Index].segment != Root->segment) ||
        (Functions[Index].bus < Root->bus_start) ||
        (Functions[Index].bus > Root->bus_end) ||
        !FunctionIsLive (&Functions[Index]))
    {
      continue;
    }

    PrepareBridgeAri (&Functions[Index]);
    PrepareSriov (&Functions[Index]);
  }

  for (Index = 0; Index < Hob->FunctionCount; Index++) {
    if ((Functions[Index].segment != Root->segment) ||
        (Functions[Index].bus < Root->bus_start) ||
        (Functions[Index].bus > Root->bus_end) ||
        !FunctionIsLive (&Functions[Index]))
    {
      continue;
    }

    PciDev = AllocateZeroPool (sizeof (*PciDev));
    if (PciDev == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }

    PciDev->Signature    = PCI_HANDOFF_SIGNATURE;
    PciDev->Controller   = Controller;
    PciDev->RootBridgeIo = RootIo;
    PciDev->Segment      = Functions[Index].segment;
    PciDev->Bus          = Functions[Index].bus;
    PciDev->Device       = Functions[Index].devfn >> 3;
    PciDev->Function     = Functions[Index].devfn & 7;
    PciDev->HeaderType   = Functions[Index].header_type;
    for (BarIndex = 0; BarIndex < CB_PCI_HANDOFF_MAX_BARS; BarIndex++) {
      PciDev->Bar[BarIndex] = Functions[Index].bar[BarIndex];
    }

    PciDev->Rom        = Functions[Index].rom;
    PciDev->DevicePath = CreateDevicePath (
                           RootPath,
                           Roots,
                           Hob->RootCount,
                           Functions,
                           Hob->FunctionCount,
                           &Functions[Index]
                           );
    if (PciDev->DevicePath == NULL) {
      FreePool (PciDev);
      return EFI_DEVICE_ERROR;
    }

    LoadOptionRom (PciDev, &Functions[Index]);
    InitializePciIoInstance (PciDev);

    Handle = NULL;
    Status = gBS->InstallMultipleProtocolInterfaces (
                    &Handle,
                    &gEfiPciIoProtocolGuid,
                    &PciDev->PciIo,
                    &gEfiDevicePathProtocolGuid,
                    PciDev->DevicePath,
                    NULL
                    );
    if (EFI_ERROR (Status)) {
      FreePciHandoffDevice (PciDev);
      return Status;
    }

    PciDev->Handle = Handle;
    InsertTailList (&mPciHandoffDeviceList, &PciDev->Link);

    Status = gBS->OpenProtocol (
                    Controller,
                    &gEfiPciRootBridgeIoProtocolGuid,
                    (VOID **)&RootIo,
                    DriverBindingHandle,
                    Handle,
                    EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER
                    );
    if (EFI_ERROR (Status)) {
      gBS->UninstallMultipleProtocolInterfaces (
             Handle,
             &gEfiPciIoProtocolGuid,
             &PciDev->PciIo,
             &gEfiDevicePathProtocolGuid,
             PciDev->DevicePath,
             NULL
             );
      RemoveEntryList (&PciDev->Link);
      FreePciHandoffDevice (PciDev);
      return Status;
    }
  }

  return gBS->InstallProtocolInterface (
                &RootIo->ParentHandle,
                &gEfiPciEnumerationCompleteProtocolGuid,
                EFI_NATIVE_INTERFACE,
                NULL
                );
}

EFI_STATUS
EFIAPI
PciHandoffSupported (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  )
{
  EFI_STATUS                       Status;
  EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL  *RootIo;

  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiPciRootBridgeIoProtocolGuid,
                  (VOID **)&RootIo,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  gBS->CloseProtocol (
         Controller,
         &gEfiPciRootBridgeIoProtocolGuid,
         This->DriverBindingHandle,
         Controller
         );
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
PciHandoffStart (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  )
{
  EFI_STATUS                       Status;
  EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL  *RootIo;

  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiPciRootBridgeIoProtocolGuid,
                  (VOID **)&RootIo,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (!mVerified) {
    Status = VerifyHandoffTable ();
    if (EFI_ERROR (Status)) {
      gBS->CloseProtocol (
             Controller,
             &gEfiPciRootBridgeIoProtocolGuid,
             This->DriverBindingHandle,
             Controller
             );
      return Status;
    }

    mVerified = TRUE;
  }

  Status = EnumerateRoot (Controller, This->DriverBindingHandle);
  if (EFI_ERROR (Status)) {
    DeregisterPciHandoffChildren (This, Controller);
    gBS->CloseProtocol (
           Controller,
           &gEfiPciRootBridgeIoProtocolGuid,
           This->DriverBindingHandle,
           Controller
           );
    return Status;
  }

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
PciHandoffStop (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN UINTN                        NumberOfChildren,
  IN EFI_HANDLE                   *ChildHandleBuffer
  )
{
  EFI_STATUS                       Status;
  EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL  *RootIo;
  UINTN                            Index;
  BOOLEAN                          AllChildrenStopped;

  if (NumberOfChildren == 0) {
    Status = DeregisterPciHandoffChildren (This, Controller);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    Status = gBS->HandleProtocol (
                    Controller,
                    &gEfiPciRootBridgeIoProtocolGuid,
                    (VOID **)&RootIo
                    );
    if (!EFI_ERROR (Status)) {
      gBS->UninstallProtocolInterface (
             RootIo->ParentHandle,
             &gEfiPciEnumerationCompleteProtocolGuid,
             NULL
             );
    }

    gBS->CloseProtocol (
           Controller,
           &gEfiPciRootBridgeIoProtocolGuid,
           This->DriverBindingHandle,
           Controller
           );
    return EFI_SUCCESS;
  }

  AllChildrenStopped = TRUE;
  for (Index = 0; Index < NumberOfChildren; Index++) {
    Status = DeregisterPciHandoffDevice (This, Controller, ChildHandleBuffer[Index]);
    if (EFI_ERROR (Status)) {
      AllChildrenStopped = FALSE;
    }
  }

  if (!AllChildrenStopped) {
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
PciHandoffEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  return EfiLibInstallDriverBinding (ImageHandle, SystemTable, &mPciHandoffDriverBinding, ImageHandle);
}
