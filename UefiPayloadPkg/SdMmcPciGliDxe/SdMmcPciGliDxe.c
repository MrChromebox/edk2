/** @file
  Depthcharge-based SD/MMC PCI Host Controller Driver
  Main driver entry point and PCI binding logic

  Copyright (c) 2025, Matt DeVillier. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include "SdMmcPciGliDxe.h"

//
// PCI Class codes
//
#define PCI_CLASS_SYSTEM_PERIPHERAL  0x08
#define PCI_SUBCLASS_SD_HOST_CONTROLLER  0x05

EFI_DRIVER_BINDING_PROTOCOL gSdMmcPciGliDriverBinding = {
  SdMmcPciGliDriverBindingSupported,
  SdMmcPciGliDriverBindingStart,
  SdMmcPciGliDriverBindingStop,
  0x11,
  NULL,  // ImageHandle - will be set in entry point
  NULL   // DriverBindingHandle - will be set in entry point
};

/**
  Detect SD media changes and reinitialize a newly inserted card.

  Shared by the poll timer and BlockIo so either path can observe insert
  or removal without leaving stale RCA, capacity, or bus state.

  @param[in] Device  Device context

  @retval EFI_SUCCESS        Media is present and unchanged
  @retval EFI_NO_MEDIA       No media in the slot
  @retval EFI_MEDIA_CHANGED  Media was inserted or removed
**/
EFI_STATUS
SdMmcPciGliDetectMedia (
  IN SD_MMC_CB_DEVICE  *Device
  )
{
  EFI_STATUS  Status;
  UINT32      PresentState;
  BOOLEAN     CurrentPresent;
  BOOLEAN     PreviousPresent;

  if (Device->IsEMMC) {
    return EFI_SUCCESS;
  }

  PresentState    = SdhciReadl (Device, SDHCI_PRESENT_STATE);
  CurrentPresent  = (PresentState & SDHCI_CARD_PRESENT) != 0;
  PreviousPresent = Device->BlockIoMedia.MediaPresent;

  if (!CurrentPresent) {
    Device->MediaInitFailed = FALSE;
  }

  //
  // A failed init leaves MediaPresent FALSE while the card is still
  // seated. Treat that as no media until the card is removed, rather
  // than as a fresh insert on every 100ms poll.
  //
  if (CurrentPresent && Device->MediaInitFailed) {
    return EFI_NO_MEDIA;
  }

  if (CurrentPresent != PreviousPresent) {
    Device->BlockIoMedia.MediaPresent = CurrentPresent;
    Device->BlockIoMedia.MediaId++;

    if (CurrentPresent) {
      DEBUG ((DEBUG_INFO, "SdMmcPciGli: SD card inserted! MediaId=%d\n", Device->BlockIoMedia.MediaId));

      SdhciReset (Device, SDHCI_RESET_ALL);
      gBS->Stall (10000);

      Status = SdhciInit (Device);
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "SdMmcPciGli: SdhciInit failed during hot-plug: %r\n", Status));
        Device->BlockIoMedia.MediaPresent = FALSE;
        Device->MediaInitFailed           = TRUE;
        Device->TotalBlocks               = 0;
        Device->BlockIoMedia.LastBlock    = 0;
      } else {
        Status = SdStartup (Device);
        if (!EFI_ERROR (Status)) {
          Device->MediaInitFailed        = FALSE;
          Device->BlockIoMedia.BlockSize = Device->BlockSize;
          Device->BlockIoMedia.LastBlock = Device->TotalBlocks > 0 ? Device->TotalBlocks - 1 : 0;
          DEBUG ((DEBUG_INFO, "SdMmcPciGli: SD card initialized: %lld blocks\n", Device->TotalBlocks));
        } else {
          DEBUG ((DEBUG_ERROR, "SdMmcPciGli: SD card initialization failed: %r\n", Status));
          Device->BlockIoMedia.MediaPresent = FALSE;
          Device->MediaInitFailed           = TRUE;
          Device->TotalBlocks               = 0;
          Device->BlockIoMedia.LastBlock    = 0;
        }
      }
    } else {
      DEBUG ((DEBUG_INFO, "SdMmcPciGli: SD card removed! MediaId=%d\n", Device->BlockIoMedia.MediaId));
      Device->MediaInitFailed        = FALSE;
      Device->TotalBlocks            = 0;
      Device->BlockIoMedia.LastBlock = 0;
    }

    return EFI_MEDIA_CHANGED;
  }

  if (!CurrentPresent) {
    return EFI_NO_MEDIA;
  }

  return EFI_SUCCESS;
}

/**
  Timer callback to check for SD card insertion/removal.

  @param[in] Event    The timer event
  @param[in] Context  Pointer to SD_MMC_CB_DEVICE

**/
VOID
EFIAPI
MediaChangeTimerCallback (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  SD_MMC_CB_DEVICE  *Device;
  EFI_STATUS        Status;

  Device = (SD_MMC_CB_DEVICE *)Context;
  Status = SdMmcPciGliDetectMedia (Device);
  if (Status == EFI_MEDIA_CHANGED) {
    //
    // Reinstall BlockIo protocol to trigger BDS reconnection
    // This makes the boot menu refresh automatically
    //
    gBS->ReinstallProtocolInterface (
           Device->ChildHandle,
           &gEfiBlockIoProtocolGuid,
           &Device->BlockIo,
           &Device->BlockIo
           );
  }
}

/**
  Test to see if this driver supports ControllerHandle.

  @param  This                 Protocol instance pointer.
  @param  Controller           Handle of device to test.
  @param  RemainingDevicePath  Optional parameter use to pick a specific child
                               device to start.

  @retval EFI_SUCCESS          This driver supports this device.
  @retval EFI_ALREADY_STARTED  This driver is already running on this device.
  @retval other                This driver does not support this device.

**/
EFI_STATUS
EFIAPI
SdMmcPciGliDriverBindingSupported (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  )
{
  EFI_STATUS           Status;
  EFI_PCI_IO_PROTOCOL  *PciIo;
  PCI_TYPE00           PciData;

  PciIo            = NULL;

  //DEBUG ((DEBUG_INFO, "SdMmcPciGli: Supported() called\n"));

  //
  // Open PCI I/O Protocol
  //
  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiPciIoProtocolGuid,
                  (VOID **)&PciIo,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    //DEBUG ((DEBUG_WARN, "SdMmcPciGli: OpenProtocol failed: %r\n", Status));
    return Status;
  }

  //DEBUG ((DEBUG_INFO, "SdMmcPciGli: OpenProtocol succeeded, reading PCI config...\n"));

  //
  // Read PCI configuration space
  //
  Status = PciIo->Pci.Read (
                        PciIo,
                        EfiPciIoWidthUint32,
                        0,
                        sizeof (PciData) / sizeof (UINT32),
                        &PciData
                        );
  if (EFI_ERROR (Status)) {
    //DEBUG ((DEBUG_ERROR, "SdMmcPciGli: PCI read failed: %r\n", Status));
    goto Done;
  }

  //
  // Debug: Print every device we check
  //
  DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: Checking device %04x:%04x\n",
          PciData.Hdr.VendorId, PciData.Hdr.DeviceId));

  //
  // Check if this is an SD Host Controller (Class 08, SubClass 05)
  // This matches Depthcharge's approach: support ALL SDHCI controllers
  //
  if (PciData.Hdr.ClassCode[2] != PCI_CLASS_SYSTEM_PERIPHERAL ||
      PciData.Hdr.ClassCode[1] != PCI_SUBCLASS_SD_HOST_CONTROLLER) {
    Status = EFI_UNSUPPORTED;
    goto Done;
  }

  //
  // This is an SDHCI controller - we support it!
  // Same universal approach as Depthcharge's pci_sdhci.c
  //
  DEBUG ((DEBUG_INFO, "SdMmcPciGli: Found SDHCI controller %04x:%04x (Class=%02x SubClass=%02x)\n",
          PciData.Hdr.VendorId, PciData.Hdr.DeviceId,
          PciData.Hdr.ClassCode[2], PciData.Hdr.ClassCode[1]));

  //
  // This driver ONLY supports Genesys Logic controllers
  // Return EFI_UNSUPPORTED for all other vendors to allow other drivers to bind
  //
  if (PciData.Hdr.VendorId != 0x17a0) {
    Status = EFI_UNSUPPORTED;
    goto Done;
  }

  //
  // Check for supported Genesys Logic device IDs
  //
  if (PciData.Hdr.DeviceId == 0xe763) {
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: -> Genesys Logic GL9763E (eMMC)\n"));
    Status = EFI_SUCCESS;
  } else if (PciData.Hdr.DeviceId == 0x9750) {
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: -> Genesys Logic GL9750 (SD)\n"));
    Status = EFI_SUCCESS;
  } else if (PciData.Hdr.DeviceId == 0x9755) {
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: -> Genesys Logic GL9755 (SD)\n"));
    Status = EFI_SUCCESS;
  } else {
    DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: Unsupported Genesys Logic device 0x%04x\n", PciData.Hdr.DeviceId));
    Status = EFI_UNSUPPORTED;
  }

Done:
  gBS->CloseProtocol (
         Controller,
         &gEfiPciIoProtocolGuid,
         This->DriverBindingHandle,
         Controller
         );

  return Status;
}

/**
  Start this driver on ControllerHandle.

  @param  This                 Protocol instance pointer.
  @param  Controller           Handle of device to bind driver to.
  @param  RemainingDevicePath  Optional parameter use to pick a specific child
                               device to start.

  @retval EFI_SUCCESS          This driver is added to ControllerHandle.
  @retval EFI_ALREADY_STARTED  This driver is already running on ControllerHandle.
  @retval other                This driver does not support this device.

**/
EFI_STATUS
EFIAPI
SdMmcPciGliDriverBindingStart (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  )
{
  EFI_STATUS                         Status;
  SD_MMC_CB_DEVICE                   *Device;
  EFI_PCI_IO_PROTOCOL                *PciIo;
  UINT64                             Supports;
  EFI_ACPI_ADDRESS_SPACE_DESCRIPTOR  *BarDesc;
  PCI_TYPE00                         PciData;
  UINT32                             SlotType;
  EFI_DEVICE_PATH_PROTOCOL           *NewDevicePath;
  EMMC_DEVICE_PATH                   EmmcNode;
  SD_DEVICE_PATH                     SdNode;

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: DriverBindingStart called\n"));

  Device = NULL;

  //
  // Open PCI I/O Protocol
  //
  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiPciIoProtocolGuid,
                  (VOID **)&PciIo,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Allocate device context
  //
  Device = AllocateZeroPool (sizeof (SD_MMC_CB_DEVICE));
  if (Device == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Error;
  }

  Device->Signature = SD_MMC_CB_SIGNATURE;
  Device->ControllerHandle = Controller;
  Device->PciIo = PciIo;

  //
  // Detect controller type
  //
  Status = PciIo->Pci.Read (
                        PciIo,
                        EfiPciIoWidthUint32,
                        0,
                        sizeof (PciData) / sizeof (UINT32),
                        &PciData
                        );
  if (EFI_ERROR (Status)) {
    goto Error;
  }

  //
  // Detect controller type and set quirk flags
  //
  Device->IsGL9763E = FALSE;
  Device->IsGL9750 = FALSE;
  Device->IsGL9755 = FALSE;

  if (PciData.Hdr.VendorId == 0x17a0) {
    // Genesys Logic controllers
    if (PciData.Hdr.DeviceId == 0xe763) {
      Device->IsGL9763E = TRUE;
      DEBUG ((DEBUG_INFO, "SdMmcPciGli: Genesys Logic GL9763E detected (will apply vendor init)\n"));
    } else if (PciData.Hdr.DeviceId == 0x9750) {
      Device->IsGL9750 = TRUE;
      DEBUG ((DEBUG_INFO, "SdMmcPciGli: Genesys Logic GL9750 detected (will apply vendor init)\n"));
    } else if (PciData.Hdr.DeviceId == 0x9755) {
      Device->IsGL9755 = TRUE;
      DEBUG ((DEBUG_INFO, "SdMmcPciGli: Genesys Logic GL9755 detected (will apply vendor init)\n"));
    }
  }

  //
  // Get device path from controller
  //
  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiDevicePathProtocolGuid,
                  (VOID **)&Device->DevicePath,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_GET_PROTOCOL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "SdMmcPciGli: Failed to get DevicePath: %r\n", Status));
    Device->DevicePath = NULL;
  }

  //
  // Enable PCI attributes
  //
  Status = PciIo->Attributes (
                    PciIo,
                    EfiPciIoAttributeOperationGet,
                    0,
                    &Device->OriginalPciAttributes
                    );
  if (EFI_ERROR (Status)) {
    goto Error;
  }

  Device->PciAttributesSaved = TRUE;
  Supports                   = Device->OriginalPciAttributes & (UINT64)EFI_PCI_DEVICE_ENABLE;
  Status = PciIo->Attributes (
                    PciIo,
                    EfiPciIoAttributeOperationEnable,
                    Supports,
                    NULL
                    );
  if (EFI_ERROR (Status)) {
    goto Error;
  }

  //
  // Get the BAR0 host address from PciIo. This returns the full
  // mapped address for both 32-bit and 64-bit memory BARs.
  //
  BarDesc = NULL;
  Status  = PciIo->GetBarAttributes (
                     PciIo,
                     0,
                     NULL,
                     (VOID **)&BarDesc
                     );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to get BAR0 attributes: %r\n", Status));
    goto Error;
  }

  if ((BarDesc->Desc != ACPI_ADDRESS_SPACE_DESCRIPTOR) ||
      (BarDesc->ResType != ACPI_ADDRESS_SPACE_TYPE_MEM) ||
      (BarDesc->AddrRangeMin == 0))
  {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: BAR0 is not a usable memory BAR\n"));
    FreePool (BarDesc);
    Status = EFI_DEVICE_ERROR;
    goto Error;
  }

  Device->MmioBase = (VOID *)(UINTN)BarDesc->AddrRangeMin;
  DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: MMIO Base = 0x%016lx\n", BarDesc->AddrRangeMin));
  FreePool (BarDesc);

  //
  // Read controller version and capabilities
  //
  Device->Version = SdhciReadw (Device, SDHCI_HOST_VERSION);
  Device->Capabilities = SdhciReadl (Device, SDHCI_CAPABILITIES);

  DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: Version = 0x%04x\n", Device->Version));
  DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: Capabilities = 0x%08x\n", Device->Capabilities));

  //
  // Auto-detect eMMC vs SD card
  // Priority: 1) Vendor-specific knowledge, 2) SDHCI capabilities register
  //
  SlotType = (Device->Capabilities & SDHCI_SLOT_TYPE_MASK) >> SDHCI_SLOT_TYPE_SHIFT;

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: Slot Type (from caps) = %d\n", SlotType));
  DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: Device flags: IsGL9763E=%d, IsGL9750=%d, IsGL9755=%d\n",
          Device->IsGL9763E, Device->IsGL9750, Device->IsGL9755));

  // Use vendor-specific knowledge to set the slot type
  if (Device->IsGL9763E) {
    Device->IsEMMC = TRUE;  // GL9763E is always eMMC controller
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: Vendor-specific: eMMC controller\n"));
  } else if (Device->IsGL9750 || Device->IsGL9755) {
    Device->IsEMMC = FALSE;  // GL9750/GL9755 are always SD controllers
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: Vendor-specific: SD controller\n"));
  }

  //
  // Phase 2: Initialize SDHCI controller
  //
  DEBUG ((DEBUG_INFO, "SdMmcPciGli: Initializing SDHCI controller...\n"));
  Status = SdhciInit (Device);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: SdhciInit failed: %r\n", Status));
    goto Error;
  }

  //
  // Phase 3: Initialize card (eMMC or SD)
  //
  if (Device->IsEMMC) {
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: Initializing eMMC device...\n"));
    Status = MmcStartup (Device);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SdMmcPciGli: MmcStartup failed: %r\n", Status));
      goto Error;
    }
  } else {
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: Initializing SD card...\n"));
    Status = SdStartup (Device);
    if (EFI_ERROR (Status)) {
      // Empty slot or unusable card: keep BlockIo and hot-plug alive so a
      // later insert can initialize the slot without a reboot.
      Device->BlockSize = 512;
      Device->TotalBlocks = 0;
      Device->HighCapacity = TRUE;
      Device->BlockIoMedia.MediaPresent = FALSE;
      if (Status == EFI_NOT_FOUND) {
        DEBUG ((DEBUG_INFO, "SdMmcPciGli: No SD card present, installing driver for hot-plug support\n"));
      } else {
        Device->MediaInitFailed = TRUE;
        DEBUG ((DEBUG_WARN, "SdMmcPciGli: SD card initialization failed: %r, waiting for hot-plug\n", Status));
      }
    }
  }

  //
  // Phase 4: Install BlockIo Protocol
  //
  DEBUG ((DEBUG_INFO, "SdMmcPciGli: Installing BlockIo protocol...\n"));

  //
  // Initialize BlockIo Media
  //
  Device->BlockIoMedia.MediaId = 0;
  Device->BlockIoMedia.RemovableMedia = !Device->IsEMMC;  // SD cards are removable
  // Successful eMMC/SD init leaves Status as EFI_SUCCESS. Empty or failed SD stays absent.
  Device->BlockIoMedia.MediaPresent = !EFI_ERROR (Status);
  Device->BlockIoMedia.LogicalPartition = FALSE;
  Device->BlockIoMedia.ReadOnly = FALSE;
  Device->BlockIoMedia.WriteCaching = FALSE;
  Device->BlockIoMedia.BlockSize = Device->BlockSize;
  Device->BlockIoMedia.IoAlign = 4; // 32-bit aligned
  Device->BlockIoMedia.LastBlock = Device->TotalBlocks > 0 ? Device->TotalBlocks - 1 : 0;

  //
  // Initialize BlockIo Protocol
  //
  Device->BlockIo.Revision = EFI_BLOCK_IO_PROTOCOL_REVISION3;
  Device->BlockIo.Media = &Device->BlockIoMedia;
  Device->BlockIo.Reset = SdMmcDcBlockIoReset;
  Device->BlockIo.ReadBlocks = SdMmcDcBlockIoReadBlocks;
  Device->BlockIo.WriteBlocks = SdMmcDcBlockIoWriteBlocks;
  Device->BlockIo.FlushBlocks = SdMmcDcBlockIoFlushBlocks;

  //
  // Initialize DiskInfo Protocol
  //
  if (Device->IsEMMC) {
    CopyGuid (&Device->DiskInfo.Interface, &gEfiDiskInfoSdMmcInterfaceGuid);
  } else {
    CopyGuid (&Device->DiskInfo.Interface, &gEfiDiskInfoSdMmcInterfaceGuid);
  }
  Device->DiskInfo.Inquiry = SdMmcDcDiskInfoInquiry;
  Device->DiskInfo.Identify = SdMmcDcDiskInfoIdentify;
  Device->DiskInfo.SenseData = SdMmcDcDiskInfoSenseData;
  Device->DiskInfo.WhichIde = SdMmcDcDiskInfoWhichIde;

  //
  // Create device path for the card device
  // The parent controller should have a device path; we append an SD/eMMC node to it
  //
  NewDevicePath = NULL;
  if (Device->DevicePath != NULL) {
    if (Device->IsEMMC) {
      // Use MSG_EMMC_DP for eMMC to get "Internal eMMC" naming in BDS
      EmmcNode.Header.Type = MESSAGING_DEVICE_PATH;
      EmmcNode.Header.SubType = MSG_EMMC_DP;
      SetDevicePathNodeLength (&EmmcNode.Header, sizeof (EMMC_DEVICE_PATH));
      EmmcNode.SlotNumber = 0;  // Single eMMC device on this controller

      NewDevicePath = AppendDevicePathNode (Device->DevicePath, (EFI_DEVICE_PATH_PROTOCOL *)&EmmcNode);
    } else {
      // Use MSG_SD_DP for SD card
      SdNode.Header.Type = MESSAGING_DEVICE_PATH;
      SdNode.Header.SubType = MSG_SD_DP;
      SetDevicePathNodeLength (&SdNode.Header, sizeof (SD_DEVICE_PATH));
      SdNode.SlotNumber = 0;

      NewDevicePath = AppendDevicePathNode (Device->DevicePath, (EFI_DEVICE_PATH_PROTOCOL *)&SdNode);
    }

    if (NewDevicePath == NULL) {
      DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to create device path\n"));
      Status = EFI_OUT_OF_RESOURCES;
      goto Error;
    }
  }

  //
  // Install BlockIo, DiskInfo, and DevicePath Protocols on child handle
  //
  Device->ChildHandle = NULL;
  if (NewDevicePath != NULL) {
    Status = gBS->InstallMultipleProtocolInterfaces (
                    &Device->ChildHandle,
                    &gEfiDevicePathProtocolGuid,
                    NewDevicePath,
                    &gEfiBlockIoProtocolGuid,
                    &Device->BlockIo,
                    &gEfiDiskInfoProtocolGuid,
                    &Device->DiskInfo,
                    NULL
                    );
  } else {
    Status = gBS->InstallMultipleProtocolInterfaces (
                    &Device->ChildHandle,
                    &gEfiBlockIoProtocolGuid,
                    &Device->BlockIo,
                    &gEfiDiskInfoProtocolGuid,
                    &Device->DiskInfo,
                    NULL
                    );
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to install BlockIo: %r\n", Status));
    if (NewDevicePath != NULL) {
      FreePool (NewDevicePath);
    }
    goto Error;
  }

  //
  // Open PciIo protocol BY_CHILD_CONTROLLER
  //
  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiPciIoProtocolGuid,
                  (VOID **)&PciIo,
                  This->DriverBindingHandle,
                  Device->ChildHandle,
                  EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to open PciIo BY_CHILD: %r\n", Status));
    if (NewDevicePath != NULL) {
      gBS->UninstallMultipleProtocolInterfaces (
             Device->ChildHandle,
             &gEfiDevicePathProtocolGuid,
             NewDevicePath,
             &gEfiBlockIoProtocolGuid,
             &Device->BlockIo,
             &gEfiDiskInfoProtocolGuid,
             &Device->DiskInfo,
             NULL
             );
      FreePool (NewDevicePath);
    } else {
      gBS->UninstallMultipleProtocolInterfaces (
             Device->ChildHandle,
             &gEfiBlockIoProtocolGuid,
             &Device->BlockIo,
             &gEfiDiskInfoProtocolGuid,
             &Device->DiskInfo,
             NULL
             );
    }

    goto Error;
  }

  if (Device->IsEMMC) {
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: Driver start complete! eMMC initialized successfully!\n"));
  } else {
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: Driver start complete! SD card reader ready!\n"));

    //
    // For removable media (SD cards), create a timer to poll for media changes
    // This allows automatic boot menu refresh when cards are inserted/removed
    //
    Status = gBS->CreateEvent (
                    EVT_TIMER | EVT_NOTIFY_SIGNAL,
                    TPL_CALLBACK,
                    MediaChangeTimerCallback,
                    Device,  // Pass device context to callback
                    &Device->MediaChangeEvent
                    );
    if (!EFI_ERROR (Status)) {
      // Poll every 100ms (same as standard driver)
      Status = gBS->SetTimer (
                      Device->MediaChangeEvent,
                      TimerPeriodic,
                      1000000  // 100ms in 100ns units
                      );
      if (EFI_ERROR (Status)) {
        gBS->CloseEvent (Device->MediaChangeEvent);
        Device->MediaChangeEvent = NULL;
      } else {
        DEBUG ((DEBUG_INFO, "SdMmcPciGli: Media change polling enabled (100ms)\n"));
      }
    }
  }
  DEBUG ((DEBUG_INFO, "SdMmcPciGli: BlockIo installed on handle %p\n", Device->ChildHandle));

  return EFI_SUCCESS;

Error:
  if (Device != NULL) {
    SdhciFreeDmaResources (Device);
    if (Device->PciAttributesSaved && (Device->PciIo != NULL)) {
      Device->PciIo->Attributes (
                       Device->PciIo,
                       EfiPciIoAttributeOperationSet,
                       Device->OriginalPciAttributes,
                       NULL
                       );
    }

    FreePool (Device);
  }

  gBS->CloseProtocol (
         Controller,
         &gEfiPciIoProtocolGuid,
         This->DriverBindingHandle,
         Controller
         );

  return Status;
}

/**
  Stop this driver on ControllerHandle.

  @param  This              Protocol instance pointer.
  @param  Controller        Handle of device to stop driver on.
  @param  NumberOfChildren  Number of Handles in ChildHandleBuffer. If number of
                            children is zero stop the entire bus driver.
  @param  ChildHandleBuffer List of Child Handles to Stop.

  @retval EFI_SUCCESS       This driver is removed ControllerHandle.
  @retval other             This driver was not removed from this device.

**/
EFI_STATUS
EFIAPI
SdMmcPciGliDriverBindingStop (
  IN  EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN  EFI_HANDLE                   Controller,
  IN  UINTN                        NumberOfChildren,
  IN  EFI_HANDLE                   *ChildHandleBuffer
  )
{
  EFI_STATUS                Status;
  EFI_BLOCK_IO_PROTOCOL     *BlockIo;
  SD_MMC_CB_DEVICE          *Device;
  EFI_DEVICE_PATH_PROTOCOL  *DevicePath;

  DevicePath = NULL;

  if (NumberOfChildren == 0) {
    //
    // Close PciIo protocol
    //
    gBS->CloseProtocol (
           Controller,
           &gEfiPciIoProtocolGuid,
           This->DriverBindingHandle,
           Controller
           );
    return EFI_SUCCESS;
  }

  //
  // Get BlockIo protocol from child handle
  //
  Status = gBS->OpenProtocol (
                  ChildHandleBuffer[0],
                  &gEfiBlockIoProtocolGuid,
                  (VOID **)&BlockIo,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_GET_PROTOCOL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Device = SD_MMC_CB_DEVICE_FROM_BLOCK_IO (BlockIo);

  //
  // Get device path to free it later
  //
  Status = gBS->OpenProtocol (
                  ChildHandleBuffer[0],
                  &gEfiDevicePathProtocolGuid,
                  (VOID **)&DevicePath,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_GET_PROTOCOL
                  );

  //
  // Close PciIo protocol opened BY_CHILD_CONTROLLER
  //
  gBS->CloseProtocol (
         Controller,
         &gEfiPciIoProtocolGuid,
         This->DriverBindingHandle,
         ChildHandleBuffer[0]
         );

  //
  // Uninstall protocols from child handle
  //
  Status = gBS->UninstallMultipleProtocolInterfaces (
                  ChildHandleBuffer[0],
                  &gEfiBlockIoProtocolGuid,
                  &Device->BlockIo,
                  &gEfiDiskInfoProtocolGuid,
                  &Device->DiskInfo,
                  &gEfiDevicePathProtocolGuid,
                  DevicePath,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Free device path
  //
  if (DevicePath != NULL) {
    FreePool (DevicePath);
  }

  //
  // Stop and close media change timer if it exists (for SD cards)
  //
  if (Device->MediaChangeEvent != NULL) {
    gBS->SetTimer (Device->MediaChangeEvent, TimerCancel, 0);
    gBS->CloseEvent (Device->MediaChangeEvent);
    Device->MediaChangeEvent = NULL;
  }

  //
  // Free ADMA descriptors if allocated
  //
  SdhciFreeDmaResources (Device);
  if (Device->Adma64Descs != NULL) {
    FreePool (Device->Adma64Descs);
  }

  if (Device->PciAttributesSaved && (Device->PciIo != NULL)) {
    Device->PciIo->Attributes (
                     Device->PciIo,
                     EfiPciIoAttributeOperationSet,
                     Device->OriginalPciAttributes,
                     NULL
                     );
  }

  //
  // Free device structure
  //
  FreePool (Device);

  return EFI_SUCCESS;
}

/**
  Driver entry point.

  @param  ImageHandle  The firmware allocated handle for the EFI image.
  @param  SystemTable  A pointer to the EFI System Table.

  @retval EFI_SUCCESS  The driver was initialized successfully.

**/
EFI_STATUS
EFIAPI
InitializeSdMmcPciGliDxe (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: Depthcharge-based SDHCI Driver Loading...\n"));

  Status = EfiLibInstallDriverBindingComponentName2 (
             ImageHandle,
             SystemTable,
             &gSdMmcPciGliDriverBinding,
             ImageHandle,
             NULL,  // ComponentName protocol not needed
             NULL   // ComponentName2 protocol not needed
             );
  ASSERT_EFI_ERROR (Status);

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: Driver installed, Status = %r\n", Status));

  return Status;
}

