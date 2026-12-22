/** @file
  This file include all platform action which can be customized
  by IBV/OEM.

Copyright (c) 2015 - 2023, Intel Corporation. All rights reserved.<BR>
SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include "PlatformBootManager.h"
#include "PlatformConsole.h"
#include <Protocol/FirmwareVolume2.h>
#include <Library/CbTimestampLib.h>

STATIC BOOLEAN    mBootTimeoutStarted     = FALSE;
STATIC BOOLEAN    mBootTimeoutEnded       = FALSE;
STATIC EFI_EVENT  mReadyToBootEvent       = NULL;
STATIC EFI_EVENT  mExitBootServicesEvent  = NULL;

/**
  Stamp boot timeout end if the timeout started and has not already ended.
**/
STATIC
VOID
CbTimestampEndBootTimeout (
  VOID
  )
{
  if (mBootTimeoutStarted && !mBootTimeoutEnded) {
    CbTimestampAdd (CB_TIMESTAMP_EDK2_TIMEOUT_END);
    mBootTimeoutEnded = TRUE;
  }
}

/**
  ReadyToBoot callback: stamp ReadyToBoot and finish the timeout if needed.
**/
STATIC
VOID
EFIAPI
CbTimestampReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  CbTimestampAdd (CB_TIMESTAMP_EDK2_READY_TO_BOOT);
  CbTimestampEndBootTimeout ();
}

/**
  ExitBootServices callback: mark the end of firmware boot services.
**/
STATIC
VOID
EFIAPI
CbTimestampExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  CbTimestampAdd (CB_TIMESTAMP_EDK2_EXIT_BOOT);
}

/**
  Signal EndOfDxe event and install SMM Ready to lock protocol.

**/
VOID
InstallReadyToLock (
  VOID
  )
{
  EFI_STATUS                Status;
  EFI_HANDLE                Handle;
  EFI_SMM_ACCESS2_PROTOCOL  *SmmAccess;

  DEBUG ((DEBUG_INFO, "InstallReadyToLock  entering......\n"));
  //
  // Inform the SMM infrastructure that we're entering BDS and may run 3rd party code hereafter
  // Since PI1.2.1, we need signal EndOfDxe as ExitPmAuth
  //
  EfiEventGroupSignal (&gEfiEndOfDxeEventGroupGuid);
  DEBUG ((DEBUG_INFO, "All EndOfDxe callbacks have returned successfully\n"));

  //
  // Install DxeSmmReadyToLock protocol in order to lock SMM
  //
  Status = gBS->LocateProtocol (&gEfiSmmAccess2ProtocolGuid, NULL, (VOID **)&SmmAccess);
  if (!EFI_ERROR (Status)) {
    Handle = NULL;
    Status = gBS->InstallProtocolInterface (
                    &Handle,
                    &gEfiDxeSmmReadyToLockProtocolGuid,
                    EFI_NATIVE_INTERFACE,
                    NULL
                    );
    ASSERT_EFI_ERROR (Status);
  }

  DEBUG ((DEBUG_INFO, "InstallReadyToLock  end\n"));
  return;
}

/**
  Return the index of the load option in the load option array.

  The function consider two load options are equal when the
  OptionType, Attributes, Description, FilePath and OptionalData are equal.

  @param Key    Pointer to the load option to be found.
  @param Array  Pointer to the array of load options to be found.
  @param Count  Number of entries in the Array.

  @retval -1          Key wasn't found in the Array.
  @retval 0 ~ Count-1 The index of the Key in the Array.
**/
INTN
PlatformFindLoadOption (
  IN CONST EFI_BOOT_MANAGER_LOAD_OPTION  *Key,
  IN CONST EFI_BOOT_MANAGER_LOAD_OPTION  *Array,
  IN UINTN                               Count
  )
{
  UINTN  Index;

  for (Index = 0; Index < Count; Index++) {
    if ((Key->OptionType == Array[Index].OptionType) &&
        (Key->Attributes == Array[Index].Attributes) &&
        (StrCmp (Key->Description, Array[Index].Description) == 0) &&
        (CompareMem (Key->FilePath, Array[Index].FilePath, GetDevicePathSize (Key->FilePath)) == 0) &&
        (Key->OptionalDataSize == Array[Index].OptionalDataSize) &&
        (CompareMem (Key->OptionalData, Array[Index].OptionalData, Key->OptionalDataSize) == 0))
    {
      return (INTN)Index;
    }
  }

  return -1;
}

/**
  Get the FV device path for a file identified by FileGuid.

  @param  FileGuid   The GUID of the file to locate.

  @return   A newly allocated FV device path, or NULL when not found.
            Caller is responsible for freeing the returned path.
**/
EFI_DEVICE_PATH_PROTOCOL *
BdsGetFvFileDevicePath (
  IN EFI_GUID  *FileGuid
  )
{
  UINTN                          FvHandleCount;
  EFI_HANDLE                     *FvHandleBuffer;
  UINTN                          Index;
  EFI_STATUS                     Status;
  EFI_FIRMWARE_VOLUME2_PROTOCOL  *Fv;
  UINTN                          Size;
  UINT32                         AuthenticationStatus;
  EFI_DEVICE_PATH_PROTOCOL       *DevicePath;
  EFI_FV_FILETYPE                FoundType;
  EFI_FV_FILE_ATTRIBUTES         FileAttributes;

  Status = EFI_SUCCESS;
  gBS->LocateHandleBuffer (
         ByProtocol,
         &gEfiFirmwareVolume2ProtocolGuid,
         NULL,
         &FvHandleCount,
         &FvHandleBuffer
         );

  for (Index = 0; Index < FvHandleCount; Index++) {
    Size = 0;
    gBS->HandleProtocol (
           FvHandleBuffer[Index],
           &gEfiFirmwareVolume2ProtocolGuid,
           (VOID **)&Fv
           );
    Status = Fv->ReadFile (
                   Fv,
                   FileGuid,
                   NULL,
                   &Size,
                   &FoundType,
                   &FileAttributes,
                   &AuthenticationStatus
                   );
    if (!EFI_ERROR (Status)) {
      //
      // Found the shell file
      //
      break;
    }
  }

  if (EFI_ERROR (Status)) {
    if (FvHandleCount) {
      FreePool (FvHandleBuffer);
    }

    return NULL;
  }

  //
  // DevicePathFromHandle returns the protocol path on the handle; duplicate
  // so the caller owns the buffer and may FreePool it (e.g. after Append).
  //
  DevicePath = DuplicateDevicePath (DevicePathFromHandle (FvHandleBuffer[Index]));

  if (FvHandleCount) {
    FreePool (FvHandleBuffer);
  }

  return DevicePath;
}

/**
  TRUE if Option's FilePath contains a FwVol file node for FileGuid.
**/
STATIC
BOOLEAN
BootOptionReferencesFvFileGuid (
  IN CONST EFI_BOOT_MANAGER_LOAD_OPTION  *Option,
  IN CONST EFI_GUID                      *FileGuid
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Node;
  EFI_GUID                  *NameGuid;

  if ((Option == NULL) || (Option->FilePath == NULL) || (FileGuid == NULL)) {
    return FALSE;
  }

  for (Node = Option->FilePath; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
    NameGuid = EfiGetNameGuidFromFwVolDevicePathNode ((MEDIA_FW_VOL_FILEPATH_DEVICE_PATH *)Node);
    if ((NameGuid != NULL) && CompareGuid (NameGuid, FileGuid)) {
      return TRUE;
    }
  }

  return FALSE;
}

/**
  Register a boot option using a file GUID in the FV.

  @param FileGuid     The file GUID name in FV.
  @param Description  The boot option description.
  @param Attributes   The attributes used for the boot option loading.
**/
VOID
PlatformRegisterFvBootOption (
  EFI_GUID  *FileGuid,
  CHAR16    *Description,
  UINT32    Attributes
  )
{
  EFI_STATUS                         Status;
  UINTN                              Index;
  BOOLEAN                            ExactMatch;
  EFI_BOOT_MANAGER_LOAD_OPTION       NewOption;
  EFI_BOOT_MANAGER_LOAD_OPTION       *BootOptions;
  UINTN                              BootOptionCount;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  FileNode;
  EFI_DEVICE_PATH_PROTOCOL           *DevicePath;
  EFI_DEVICE_PATH_PROTOCOL           *FvDevicePath;

  FvDevicePath = BdsGetFvFileDevicePath (FileGuid);
  if (FvDevicePath == NULL) {
    return;
  }

  EfiInitializeFwVolDevicepathNode (&FileNode, FileGuid);
  DevicePath = AppendDevicePathNode (
                 FvDevicePath,
                 (EFI_DEVICE_PATH_PROTOCOL *)&FileNode
                 );
  FreePool (FvDevicePath);
  if (DevicePath == NULL) {
    return;
  }

  Status = EfiBootManagerInitializeLoadOption (
             &NewOption,
             LoadOptionNumberUnassigned,
             LoadOptionTypeBoot,
             Attributes,
             Description,
             DevicePath,
             NULL,
             0
             );
  FreePool (DevicePath);
  if (EFI_ERROR (Status)) {
    return;
  }

  BootOptions = EfiBootManagerGetLoadOptions (&BootOptionCount, LoadOptionTypeBoot);
  ExactMatch  = FALSE;

  //
  // CBFS-installed FVs are re-allocated each boot, so the MemMap prefix of the
  // device path changes while the FwVol file GUID stays the same. Drop stale
  // Boot#### entries that still point at the old mapping before adding.
  //
  for (Index = 0; Index < BootOptionCount; Index++) {
    if (!BootOptionReferencesFvFileGuid (&BootOptions[Index], FileGuid)) {
      continue;
    }

    if ((PlatformFindLoadOption (&NewOption, &BootOptions[Index], 1) != -1)) {
      ExactMatch = TRUE;
      continue;
    }

    EfiBootManagerDeleteLoadOptionVariable (
      BootOptions[Index].OptionNumber,
      LoadOptionTypeBoot
      );
  }

  if (!ExactMatch) {
    Status = EfiBootManagerAddLoadOptionVariable (&NewOption, (UINTN)-1);
    ASSERT_EFI_ERROR (Status);
  }

  EfiBootManagerFreeLoadOption (&NewOption);
  EfiBootManagerFreeLoadOptions (BootOptions, BootOptionCount);
}

EFI_HANDLE BootManagerEntryNotifyHandle1;
EFI_HANDLE BootManagerEntryNotifyHandle2;
EFI_HANDLE BootManagerContinueNotifyHandle;

VOID
PlatformUnregisterBootManagerEntryNotifyCallback (
  VOID
  )
{
  EFI_STATUS                         Status;
  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *SimpleEx;

  Status = gBS->LocateProtocol (
                  &gEfiSimpleTextInputExProtocolGuid,
                  NULL,
                  (VOID **)&SimpleEx
                  );
  if (!EFI_ERROR (Status)) {
    Status = SimpleEx->UnregisterKeyNotify (SimpleEx, BootManagerEntryNotifyHandle1);
    Status = SimpleEx->UnregisterKeyNotify (SimpleEx, BootManagerEntryNotifyHandle2);
    Status = SimpleEx->UnregisterKeyNotify (SimpleEx, BootManagerContinueNotifyHandle);
  }
}

EFI_STATUS
EFIAPI
BootManagerContinueNotifyCallback (
  EFI_KEY_DATA *KeyData
  )
{
  //
  // The user chose to boot directly, so clear the boot prompt text just like
  // when entering the Boot Manager Menu.
  //
  BootLogoClearProgress ();

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
BootManagerEntryNotifyCallback (
  EFI_KEY_DATA *KeyData
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Black;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  White;

  //
  // We can't call UnregisterKeyNotify () from this handler,
  // so work around it by only updating the progress message once
  //
  static UINTN UpdateProgressMessage = 1;

  Black.Blue = Black.Green = Black.Red = Black.Reserved = 0;
  White.Blue = White.Green = White.Red = White.Reserved = 0xFF;

  if (UpdateProgressMessage) {
    BootLogoUpdateProgress (
      White,
      Black,
      L"Entering Setup, Please Wait...",
      White,
      0,
      0
      );
    UpdateProgressMessage = 0;
  }

  return EFI_SUCCESS;
}

VOID
PlatformRegisterBootManagerEntryNotifyCallback (
  VOID
  )
{
  EFI_STATUS                         Status;
  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *SimpleEx;
  EFI_KEY_DATA                       KeyData;

  Status = gBS->LocateProtocol (
                  &gEfiSimpleTextInputExProtocolGuid,
                  NULL,
                  (VOID **)&SimpleEx
                  );
  if (EFI_ERROR (Status)) {
    return;
  }

  KeyData.Key.UnicodeChar         = CHAR_NULL;
  KeyData.KeyState.KeyShiftState  = 0;
  KeyData.KeyState.KeyToggleState = 0;

  if (FixedPcdGetBool (PcdBootManagerEscape)) {
    KeyData.Key.ScanCode = SCAN_ESC;
  } else {
    KeyData.Key.ScanCode = SCAN_F2;
  }

  Status = SimpleEx->RegisterKeyNotify (
                       SimpleEx,
                       &KeyData,
                       BootManagerEntryNotifyCallback,
                       &BootManagerEntryNotifyHandle1
                       );

  KeyData.Key.ScanCode = SCAN_DOWN;

  if (!EFI_ERROR (Status)) {
    Status = SimpleEx->RegisterKeyNotify (
                         SimpleEx,
                         &KeyData,
                         BootManagerEntryNotifyCallback,
                         &BootManagerEntryNotifyHandle2
                         );
  }

  //
  // Clear the boot prompt text when the user presses ENTER to boot directly.
  //
  KeyData.Key.ScanCode    = SCAN_NULL;
  KeyData.Key.UnicodeChar = CHAR_CARRIAGE_RETURN;

  if (!EFI_ERROR (Status)) {
    Status = SimpleEx->RegisterKeyNotify (
                         SimpleEx,
                         &KeyData,
                         BootManagerContinueNotifyCallback,
                         &BootManagerContinueNotifyHandle
                         );
  }
}

/**
  Do the platform specific action before the console is connected.

  Such as:
    Update console variable;
    Register new Driver#### or Boot####;
    Signal ReadyToLock event.
**/
VOID
EFIAPI
PlatformBootManagerBeforeConsole (
  VOID
  )
{
  EFI_STATUS                    Status;
  EFI_INPUT_KEY                 Enter;
  EFI_INPUT_KEY                 CustomKey;
  EFI_INPUT_KEY                 Down;
  EFI_BOOT_MANAGER_LOAD_OPTION  BootOption;
  BOOLEAN                       ConsoleInitialized;

  CbTimestampAdd (CB_TIMESTAMP_EDK2_BDS_START);
  if (mReadyToBootEvent == NULL) {
    EfiCreateEventReadyToBootEx (
      TPL_CALLBACK,
      CbTimestampReadyToBoot,
      NULL,
      &mReadyToBootEvent
      );
  }

  if (mExitBootServicesEvent == NULL) {
    gBS->CreateEventEx (
           EVT_NOTIFY_SIGNAL,
           TPL_CALLBACK,
           CbTimestampExitBootServices,
           NULL,
           &gEfiEventExitBootServicesGuid,
           &mExitBootServicesEvent
           );
  }

  //
  // Register ENTER as CONTINUE key
  //
  Enter.ScanCode    = SCAN_NULL;
  Enter.UnicodeChar = CHAR_CARRIAGE_RETURN;
  EfiBootManagerRegisterContinueKeyOption (0, &Enter, NULL);

  if (FixedPcdGetBool (PcdBootManagerEscape)) {
    //
    // Map Esc to Boot Manager Menu
    //
    CustomKey.ScanCode    = SCAN_ESC;
    CustomKey.UnicodeChar = CHAR_NULL;
  } else {
    //
    // Map Esc to Boot Manager Menu
    //
    CustomKey.ScanCode    = SCAN_F2;
    CustomKey.UnicodeChar = CHAR_NULL;
  }

  EfiBootManagerGetBootManagerMenu (&BootOption);
  EfiBootManagerAddKeyOptionVariable (NULL, (UINT16)BootOption.OptionNumber, 0, &CustomKey, NULL);

  //
  // Also add Down key to Boot Manager Menu since some serial terminals don't support F2 key.
  //
  Down.ScanCode    = SCAN_DOWN;
  Down.UnicodeChar = CHAR_NULL;
  EfiBootManagerGetBootManagerMenu (&BootOption);
  EfiBootManagerAddKeyOptionVariable (NULL, (UINT16)BootOption.OptionNumber, 0, &Down, NULL);

  //
  // Process update capsules that don't contain embedded drivers.
  //
  ConsoleInitialized = FALSE;
  if (GetBootModeHob () == BOOT_ON_FLASH_UPDATE) {
    // TODO: when enabling capsule support for laptops, add a battery check here
    PlatformConsoleInit ();
    ConsoleInitialized = TRUE;

    BootSplashApply ();

    Status = ProcessCapsules ();
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a(): ProcessCapsule() failed with: %r\n", __func__, Status));
    }
  }

  //
  // Register a callback to show a message when the Boot Manager Menu hotkey is pressed.
  //
  PlatformRegisterBootManagerEntryNotifyCallback ();

  //
  // Install ready to lock.
  // This needs to be done before option rom dispatched.
  //
  InstallReadyToLock ();

  //
  // Dispatch deferred images after EndOfDxe event and ReadyToLock installation.
  //
  EfiBootManagerDispatchDeferredImages ();

  if (!ConsoleInitialized) {
    PlatformConsoleInit ();
  }
}

/**
  Do the platform specific action after the console is connected.

  Such as:
    Dynamically switch output mode;
    Signal console ready platform customized event;
    Run diagnostics like memory testing;
    Connect certain devices;
    Dispatch additional option roms.
**/
VOID
EFIAPI
PlatformBootManagerAfterConsole (
  VOID
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Black;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  White;
  EFI_STATUS                     Status;

  Black.Blue = Black.Green = Black.Red = Black.Reserved = 0;
  White.Blue = White.Green = White.Red = White.Reserved = 0xFF;

  //
  // Custom splash needs filesystems connected first. Default (or disabled)
  // can draw immediately so ConnectAll console churn does not precede the logo.
  //
  if (BootSplashRequiresConnect ()) {
    EfiBootManagerConnectAll ();
    EfiBootManagerRefreshAllBootOption ();
    BootSplashApply ();
  } else {
    BootSplashApply ();
    EfiBootManagerConnectAll ();
    EfiBootManagerRefreshAllBootOption ();
  }

  //
  // Active BOOT_ON_FLASH_UPDATE mode means that at least one capsule has been
  // discovered by a bootloader and passed for further processing into EDK which
  // created EFI_HOB_TYPE_UEFI_CAPSULE HOB(s).
  //
  // Process update capsules that weren't processed on the first call to
  // ProcessCapsules() in PlatformBootManagerBeforeConsole().
  //
  if (GetBootModeHob () == BOOT_ON_FLASH_UPDATE) {
    // TODO: when enabling capsule support for laptops, add a battery check here
    Status = ProcessCapsules ();
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a(): ProcessCapsule() failed with: %r\n", __func__, Status));
    }

    //
    // Reset the system to disable SMI handler in order to exclude the
    // possibility of it being used outside of the firmware.
    //
    // In practice, this will rarely execute because even the first
    // ProcessCapsules() invocation might do a reset if all capsules were
    // processed and at least one of them needed a reset.  This is just to catch
    // a case when this doesn't happen which is possible on error.
    //
    gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  }

  //
  // Process TPM PPI request
  //
  //
  // Process TPM PPI requests. Each lib no-ops when its TPM protocol is absent.
  //
  TcgPhysicalPresenceLibProcessRequest ();
  Tcg2PhysicalPresenceLibProcessRequest (NULL);

  //
  // Register UEFI Shell
  //
  PlatformRegisterFvBootOption (&gUefiShellFileGuid, L"UEFI Shell", LOAD_OPTION_ACTIVE);

  //
  // Register iPXE if the binary is present in the firmware volume.
  //
  if ((PcdGetPtr (PcdiPXEFile) != NULL) && (PcdGetPtr (PcdiPXEOptionName) != NULL)) {
    PlatformRegisterFvBootOption (
      (EFI_GUID *)PcdGetPtr (PcdiPXEFile),
      (CHAR16 *)PcdGetPtr (PcdiPXEOptionName),
      LOAD_OPTION_ACTIVE
      );
  }

  //
  // No boot wait when timeout is zero, so skip setup/boot-menu hints.
  //
  if (PcdGet16 (PcdPlatformBootTimeOut) == 0) {
    CbTimestampAdd (CB_TIMESTAMP_EDK2_TIMEOUT_START);
    CbTimestampAdd (CB_TIMESTAMP_EDK2_TIMEOUT_END);
    mBootTimeoutStarted = TRUE;
    mBootTimeoutEnded   = TRUE;
    return;
  }

  if (FixedPcdGetBool (PcdBootManagerEscape)) {
    if (FixedPcdGetBool (PcdSerialTerminalPrintEnabled)) {
      Print (
        L"\n"
        L"    Esc              to enter Setup Option Menu.\n"
        L"    ENTER            to boot directly.\n"
        L"\n"
        );
    } else {
      BootLogoUpdateProgress (
        White,
        Black,
        L"Press ESC for Boot Options/Settings",
        White,
        0,
        0
        );
    }
  } else {
    if (FixedPcdGetBool (PcdSerialTerminalPrintEnabled)) {
      Print (
        L"\n"
        L"    F2 or Down      to enter Setup Option Menu.\n"
        L"    ENTER           to boot directly.\n"
        L"\n"
        );
    } else {
      BootLogoUpdateProgress (
        White,
        Black,
        L"Press F2 or Down for Boot Options/Settings",
        White,
        0,
        0
        );
    }
  }
}

/**
  This function is called each second during the boot manager waits the timeout.

  @param TimeoutRemain  The remaining timeout.
**/
VOID
EFIAPI
PlatformBootManagerWaitCallback (
  UINT16  TimeoutRemain
  )
{
  if (!mBootTimeoutStarted) {
    CbTimestampAdd (CB_TIMESTAMP_EDK2_TIMEOUT_START);
    mBootTimeoutStarted = TRUE;
  }

  if (TimeoutRemain == 0) {
    CbTimestampEndBootTimeout ();
    PlatformUnregisterBootManagerEntryNotifyCallback ();
    BootLogoClearProgress ();
  }

  return;
}

/**
  The function is called when no boot option could be launched,
  including platform recovery options and options pointing to applications
  built into firmware volumes.

  If this function returns, BDS attempts to enter an infinite loop.
**/
VOID
EFIAPI
PlatformBootManagerUnableToBoot (
  VOID
  )
{
  return;
}
