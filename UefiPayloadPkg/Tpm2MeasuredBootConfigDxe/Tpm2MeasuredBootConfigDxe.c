/** @file
  Show the TPM 2.0 Configuration page when firmware TCG2 is idle.

  Tcg2ConfigDxe starts only after Tcg2Dxe publishes EFI_TCG2_PROTOCOL.
  A discrete TPM always claims the device so Tcg2Dxe can publish TCG2.
  GSC claims Ti50 only when coreboot measured boot ran and the Measured
  Boot option is on. When TCG2 is not installed, this driver keeps a
  TPM 2.0 page available, with the checkbox shown only when coreboot
  measured boot ran. If Tcg2 appears later, this driver removes its page.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Guid/HiiPlatformSetupFormset.h>
#include <Guid/Tpm2MeasuredBoot.h>
#include <Library/DebugLib.h>
#include <Library/HiiLib.h>
#include <Library/Tpm2MeasuredBootLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/DevicePathLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/HiiConfigAccess.h>
#include <Protocol/Tcg2Protocol.h>

extern UINT8  Tpm2MeasuredBootConfigVfrBin[];
extern UINT8  Tpm2MeasuredBootConfigDxeStrings[];

typedef struct {
  VENDOR_DEVICE_PATH          VendorDevicePath;
  EFI_DEVICE_PATH_PROTOCOL    End;
} HII_VENDOR_DEVICE_PATH;

typedef struct {
  EFI_HII_CONFIG_ACCESS_PROTOCOL    ConfigAccess;
  EFI_HANDLE                        DriverHandle;
  EFI_HII_HANDLE                    HiiHandle;
} TPM2_MEASURED_BOOT_PRIVATE;

STATIC TPM2_MEASURED_BOOT_PRIVATE  mPrivate;

STATIC HII_VENDOR_DEVICE_PATH  mVendorDevicePath = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      {
        (UINT8)(sizeof (VENDOR_DEVICE_PATH)),
        (UINT8)((sizeof (VENDOR_DEVICE_PATH)) >> 8)
      }
    },
    TPM2_MEASURED_BOOT_FORMSET_GUID
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    {
      (UINT8)(END_DEVICE_PATH_LENGTH),
      (UINT8)((END_DEVICE_PATH_LENGTH) >> 8)
    }
  }
};

/**
  Publish whether the idle TPM 2.0 page should show the Measured Boot checkbox.
**/
STATIC
VOID
Tpm2MeasuredBootPublishUi (
  VOID
  )
{
  TPM2_MEASURED_BOOT_UI_VAR  Ui;

  Ui.ShowCheckbox = Tpm2MeasuredBootSupported () ? 1 : 0;
  gRT->SetVariable (
         TPM2_MEASURED_BOOT_UI_VARIABLE_NAME,
         &gUefiPayloadTpm2MeasuredBootGuid,
         EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
         sizeof (Ui),
         &Ui
         );
}

STATIC
EFI_STATUS
EFIAPI
Tpm2MeasuredBootExtractConfig (
  IN  CONST EFI_HII_CONFIG_ACCESS_PROTOCOL  *This,
  IN  CONST EFI_STRING                      Request,
  OUT EFI_STRING                            *Progress,
  OUT EFI_STRING                            *Results
  )
{
  if ((Progress == NULL) || (Results == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  *Progress = Request;
  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
EFIAPI
Tpm2MeasuredBootRouteConfig (
  IN  CONST EFI_HII_CONFIG_ACCESS_PROTOCOL  *This,
  IN  CONST EFI_STRING                      Configuration,
  OUT EFI_STRING                            *Progress
  )
{
  if ((Configuration == NULL) || (Progress == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  *Progress = Configuration;
  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
EFIAPI
Tpm2MeasuredBootCallback (
  IN  CONST EFI_HII_CONFIG_ACCESS_PROTOCOL  *This,
  IN  EFI_BROWSER_ACTION                    Action,
  IN  EFI_QUESTION_ID                       QuestionId,
  IN  UINT8                                 Type,
  IN  EFI_IFR_TYPE_VALUE                    *Value,
  OUT EFI_BROWSER_ACTION_REQUEST            *ActionRequest
  )
{
  if (ActionRequest == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  *ActionRequest = EFI_BROWSER_ACTION_REQUEST_NONE;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
InstallHiiPages (
  VOID
  )
{
  EFI_STATUS  Status;

  mPrivate.ConfigAccess.ExtractConfig = Tpm2MeasuredBootExtractConfig;
  mPrivate.ConfigAccess.RouteConfig   = Tpm2MeasuredBootRouteConfig;
  mPrivate.ConfigAccess.Callback      = Tpm2MeasuredBootCallback;
  mPrivate.DriverHandle               = NULL;

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &mPrivate.DriverHandle,
                  &gEfiDevicePathProtocolGuid,
                  &mVendorDevicePath,
                  &gEfiHiiConfigAccessProtocolGuid,
                  &mPrivate.ConfigAccess,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mPrivate.HiiHandle = HiiAddPackages (
                         &mVendorDevicePath.VendorDevicePath.Guid,
                         mPrivate.DriverHandle,
                         Tpm2MeasuredBootConfigDxeStrings,
                         Tpm2MeasuredBootConfigVfrBin,
                         NULL
                         );
  if (mPrivate.HiiHandle == NULL) {
    gBS->UninstallMultipleProtocolInterfaces (
           mPrivate.DriverHandle,
           &gEfiDevicePathProtocolGuid,
           &mVendorDevicePath,
           &gEfiHiiConfigAccessProtocolGuid,
           &mPrivate.ConfigAccess,
           NULL
           );
    return EFI_OUT_OF_RESOURCES;
  }

  return EFI_SUCCESS;
}

/**
  Remove the idle TPM 2.0 HII page and its driver handle.
**/
STATIC
VOID
UninstallHiiPages (
  VOID
  )
{
  if (mPrivate.HiiHandle != NULL) {
    HiiRemovePackages (mPrivate.HiiHandle);
    mPrivate.HiiHandle = NULL;
  }

  if (mPrivate.DriverHandle != NULL) {
    gBS->UninstallMultipleProtocolInterfaces (
           mPrivate.DriverHandle,
           &gEfiDevicePathProtocolGuid,
           &mVendorDevicePath,
           &gEfiHiiConfigAccessProtocolGuid,
           &mPrivate.ConfigAccess,
           NULL
           );
    mPrivate.DriverHandle = NULL;
  }
}

/**
  Drop the idle page once Tcg2Dxe publishes EFI_TCG2_PROTOCOL.
**/
STATIC
VOID
EFIAPI
Tpm2MeasuredBootOnTcg2 (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS         Status;
  EFI_TCG2_PROTOCOL  *Tcg2Protocol;

  Status = gBS->LocateProtocol (&gEfiTcg2ProtocolGuid, NULL, (VOID **)&Tcg2Protocol);
  if (EFI_ERROR (Status)) {
    return;
  }

  DEBUG ((DEBUG_INFO, "Tpm2MeasuredBootConfigDxe: Tcg2 installed, removing idle TPM 2.0 page\n"));
  UninstallHiiPages ();
  gBS->CloseEvent (Event);
}

/**
  Driver entry point.
**/
EFI_STATUS
EFIAPI
Tpm2MeasuredBootConfigDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS         Status;
  EFI_TCG2_PROTOCOL  *Tcg2Protocol;
  VOID               *Registration;

  if (!Tpm2FirmwarePresent ()) {
    return EFI_UNSUPPORTED;
  }

  Status = gBS->LocateProtocol (&gEfiTcg2ProtocolGuid, NULL, (VOID **)&Tcg2Protocol);
  if (!EFI_ERROR (Status)) {
    return EFI_SUCCESS;
  }

  if (Tpm2MeasuredBootSupported ()) {
    Tpm2MeasuredBootSeedDefault ();
  }

  Tpm2MeasuredBootPublishUi ();
  Status = InstallHiiPages ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  EfiCreateProtocolNotifyEvent (
    &gEfiTcg2ProtocolGuid,
    TPL_CALLBACK,
    Tpm2MeasuredBootOnTcg2,
    NULL,
    &Registration
    );

  return EFI_SUCCESS;
}
