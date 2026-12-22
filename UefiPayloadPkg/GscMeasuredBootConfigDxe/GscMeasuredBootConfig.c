/** @file
  Show the Measured Boot checkbox when firmware TCG2 is idle.

  Tcg2ConfigDxe starts only after Tcg2Dxe publishes EFI_TCG2_PROTOCOL.
  When Measured Boot is off, Tcg2Dxe never claims the GSC, so this driver
  keeps a TPM 2.0 Configuration page available to turn the option back on.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Guid/GscMeasuredBoot.h>
#include <Guid/HiiPlatformSetupFormset.h>
#include <Guid/TpmFifoHob.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/HiiLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/DevicePathLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/HiiConfigAccess.h>
#include <Protocol/Tcg2Protocol.h>

extern UINT8  GscMeasuredBootConfigVfrBin[];
extern UINT8  GscMeasuredBootConfigDxeStrings[];

typedef struct {
  VENDOR_DEVICE_PATH          VendorDevicePath;
  EFI_DEVICE_PATH_PROTOCOL    End;
} HII_VENDOR_DEVICE_PATH;

typedef struct {
  EFI_HII_CONFIG_ACCESS_PROTOCOL    ConfigAccess;
  EFI_HANDLE                        DriverHandle;
  EFI_HII_HANDLE                    HiiHandle;
} GSC_MEASURED_BOOT_PRIVATE;

STATIC GSC_MEASURED_BOOT_PRIVATE  mPrivate;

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
    GSC_MEASURED_BOOT_FORMSET_GUID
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
  Seed MeasuredBootEnable with the default if NVRAM has no value yet.
**/
STATIC
VOID
GscMeasuredBootSeedDefault (
  VOID
  )
{
  EFI_STATUS  Status;
  UINTN       DataSize;
  UINT8       Value;

  DataSize = sizeof (Value);
  Status   = gRT->GetVariable (
                    GSC_MEASURED_BOOT_VARIABLE_NAME,
                    &gUefiPayloadGscMeasuredBootGuid,
                    NULL,
                    &DataSize,
                    &Value
                    );
  if (Status == EFI_NOT_FOUND) {
    Value  = GSC_MEASURED_BOOT_DEFAULT;
    Status = gRT->SetVariable (
                    GSC_MEASURED_BOOT_VARIABLE_NAME,
                    &gUefiPayloadGscMeasuredBootGuid,
                    GSC_MEASURED_BOOT_VARIABLE_ATTRIBUTES,
                    sizeof (Value),
                    &Value
                    );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_WARN, "%a: failed to seed MeasuredBootEnable: %r\n", __func__, Status));
    }
  }
}

/**
  Return TRUE if Measured Boot is enabled in NVRAM.
**/
STATIC
BOOLEAN
GscMeasuredBootEnabled (
  VOID
  )
{
  EFI_STATUS  Status;
  UINTN       DataSize;
  UINT8       Value;

  Value    = GSC_MEASURED_BOOT_DEFAULT;
  DataSize = sizeof (Value);
  Status   = gRT->GetVariable (
                    GSC_MEASURED_BOOT_VARIABLE_NAME,
                    &gUefiPayloadGscMeasuredBootGuid,
                    NULL,
                    &DataSize,
                    &Value
                    );
  if (EFI_ERROR (Status) || (DataSize != sizeof (Value))) {
    return FALSE;
  }

  return (BOOLEAN)(Value != 0);
}

STATIC
EFI_STATUS
EFIAPI
GscMeasuredBootExtractConfig (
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
GscMeasuredBootRouteConfig (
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
GscMeasuredBootCallback (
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

  mPrivate.ConfigAccess.ExtractConfig = GscMeasuredBootExtractConfig;
  mPrivate.ConfigAccess.RouteConfig   = GscMeasuredBootRouteConfig;
  mPrivate.ConfigAccess.Callback      = GscMeasuredBootCallback;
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
                         GscMeasuredBootConfigDxeStrings,
                         GscMeasuredBootConfigVfrBin,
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
  Driver entry point.
**/
EFI_STATUS
EFIAPI
GscMeasuredBootConfigDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS         Status;
  EFI_TCG2_PROTOCOL  *Tcg2Protocol;

  if (GetFirstGuidHob (&gUefiPayloadTpmFifoHobGuid) == NULL) {
    return EFI_UNSUPPORTED;
  }

  GscMeasuredBootSeedDefault ();

  //
  // When Measured Boot is on, Tcg2ConfigDxe owns the TPM 2.0 page.
  //
  if (GscMeasuredBootEnabled ()) {
    return EFI_SUCCESS;
  }

  Status = gBS->LocateProtocol (&gEfiTcg2ProtocolGuid, NULL, (VOID **)&Tcg2Protocol);
  if (!EFI_ERROR (Status)) {
    return EFI_SUCCESS;
  }

  return InstallHiiPages ();
}
