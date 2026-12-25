/** @file
  Genesys Logic GL9750/GL9755/GL9763E vendor initialization.

  Copyright (c) 2025, Matt DeVillier. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include "SdMmcPciGliDxe.h"

/**
  Lock or unlock Genesys Logic vendor configuration registers.

  GL9750 uses BAR MMIO at 0x800, matching Linux gl9750_wt_on/off().
  GL9755 uses PCI config space at 0x800.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
  @param[in] Lock    TRUE to lock, FALSE to unlock.

  @retval EFI_SUCCESS  Operation successful
  @retval Others       PCI I/O error
**/
STATIC
EFI_STATUS
GliVendorConfigLockUnlock (
  IN SD_MMC_GLI_DEVICE  *Device,
  IN BOOLEAN           Lock
  )
{
  EFI_STATUS  Status;
  UINT32      Value;

  if (Device->IsGL9750) {
    Value = SdhciReadl (Device, GLI_CFG);
  } else {
    Status = Device->PciIo->Pci.Read (
                                  Device->PciIo,
                                  EfiPciIoWidthUint32,
                                  GLI_CFG,
                                  1,
                                  &Value
                                  );
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  if (Lock) {
    Value &= ~GLI_CFG_EN;  // Clear CFG_EN to lock
  } else {
    Value |= GLI_CFG_EN;   // Set CFG_EN to unlock
  }

  if (Device->IsGL9750) {
    SdhciWritel (Device, GLI_CFG, Value);
    return EFI_SUCCESS;
  }

  Status = Device->PciIo->Pci.Write (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GLI_CFG,
                                1,
                                &Value
                                );

  return Status;
}

/**
  Initialize Genesys Logic vendor-specific registers (GL9750/GL9755).
  Based on src/drivers/genesyslogic/ in coreboot.

  @param[in] Device  Device context

  @retval EFI_SUCCESS  Initialization successful
**/
EFI_STATUS
Gl975xInit (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  EFI_STATUS  Status;
  UINT32      Value;
  UINT32      Cfg2Reg;

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: Genesys Logic vendor init start\n"));

  //
  // Step 1: UNLOCK vendor config registers (GL9750/GL9755 only)
  //
  Status = GliVendorConfigLockUnlock (Device, FALSE);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to unlock vendor config: %r\n", Status));
    return Status;
  }
  DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: GL vendor config UNLOCKED\n"));

  //
  // Step 2: GL9755-specific LTR configuration (not needed for GL9750)
  //
  if (Device->IsGL9755) {
    Value = GL9755_LTR_SNOOP_VALUE | GL9755_LTR_SNOOP_SCALE |
            GL9755_LTR_NO_SNOOP_VALUE | GL9755_LTR_NO_SNOOP_SCALE;

    Status = Device->PciIo->Pci.Write (
                                  Device->PciIo,
                                  EfiPciIoWidthUint32,
                                  GL9755_LTR,
                                  1,
                                  &Value
                                  );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to write GL9755 LTR: %r\n", Status));
      goto Lock;
    }
    Device->PciIo->Flush (Device->PciIo);
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9755 LTR configured = 0x%08X\n", Value));

    //
    // GL9755: Configure PECONF - clear LFCLK and DMACLK for proper DMA operation
    //
    Status = Device->PciIo->Pci.Read (
                                  Device->PciIo,
                                  EfiPciIoWidthUint32,
                                  GL9755_PECONF,
                                  1,
                                  &Value
                                  );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to read GL9755 PECONF: %r\n", Status));
      goto Lock;
    }

    DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9755 PECONF before = 0x%08X\n", Value));

    Value &= ~GL9755_PECONF_LFCLK_MASK;  // Clear LFCLK [14:12]
    Value &= ~GL9755_PECONF_DMACLK;      // Clear DMACLK [29]

    Status = Device->PciIo->Pci.Write (
                                  Device->PciIo,
                                  EfiPciIoWidthUint32,
                                  GL9755_PECONF,
                                  1,
                                  &Value
                                  );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to write GL9755 PECONF: %r\n", Status));
      goto Lock;
    }
    Device->PciIo->Flush (Device->PciIo);
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9755 PECONF after = 0x%08X (LFCLK/DMACLK cleared)\n", Value));

    //
    // GL9755: Enable short circuit protection in SerDes register
    // Clear SCP_DIS (bit 19) to enable SCP/OCP
    //
    Status = Device->PciIo->Pci.Read (
                                  Device->PciIo,
                                  EfiPciIoWidthUint32,
                                  GL9755_SERDES,
                                  1,
                                  &Value
                                  );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to read GL9755 SerDes: %r\n", Status));
      goto Lock;
    }

    DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9755 SerDes before = 0x%08X\n", Value));

    Value &= ~GL9755_SERDES_SCP_DIS;  // Clear SCP_DIS (bit 19)

    Status = Device->PciIo->Pci.Write (
                                  Device->PciIo,
                                  EfiPciIoWidthUint32,
                                  GL9755_SERDES,
                                  1,
                                  &Value
                                  );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to write GL9755 SerDes: %r\n", Status));
      goto Lock;
    }
    Device->PciIo->Flush (Device->PciIo);
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9755 SerDes after = 0x%08X (SCP enabled)\n", Value));
  }

  //
  // Step 3: Configure CFG2 (ASPM L0s/L1 settings)
  // GL9750 CFG2 is BAR MMIO; GL9755 CFG2 is PCI config space.
  //
  if (Device->IsGL9750) {
    Value = SdhciReadl (Device, GL9750_CFG2);
    DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: GL9750 CFG2 before = 0x%08X\n", Value));

    Value &= ~GL9750_CFG2_L0S_SUPPORT;
    Value &= ~GL9750_CFG2_L1DLY_MASK;
    Value |= (GL9750_CFG2_L1DLY_VALUE << GL9750_CFG2_L1DLY_SHIFT);

    DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: GL9750 CFG2 target = 0x%08X\n", Value));
    SdhciWritel (Device, GL9750_CFG2, Value);
    Value = SdhciReadl (Device, GL9750_CFG2);
    DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: GL9750 CFG2 after  = 0x%08X\n", Value));
  } else if (Device->IsGL9755) {
    Cfg2Reg = GL9755_CFG2;
    Status  = Device->PciIo->Pci.Read (
                                   Device->PciIo,
                                   EfiPciIoWidthUint32,
                                   Cfg2Reg,
                                   1,
                                   &Value
                                   );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to read CFG2: %r\n", Status));
      goto Lock;
    }

    DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: GL CFG2 (0x%03X) before = 0x%08X\n", Cfg2Reg, Value));

    Value &= ~GL9755_CFG2_L0S_SUPPORT;
    Value &= ~GL9755_CFG2_L1DLY_MASK;
    Value |= (GL9755_CFG2_L1DLY_VALUE << GL9755_CFG2_L1DLY_SHIFT);

    DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: GL CFG2 target = 0x%08X\n", Value));

    Status = Device->PciIo->Pci.Write (
                                  Device->PciIo,
                                  EfiPciIoWidthUint32,
                                  Cfg2Reg,
                                  1,
                                  &Value
                                  );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to write CFG2: %r\n", Status));
      goto Lock;
    }

    Device->PciIo->Flush (Device->PciIo);

    Status = Device->PciIo->Pci.Read (
                                  Device->PciIo,
                                  EfiPciIoWidthUint32,
                                  Cfg2Reg,
                                  1,
                                  &Value
                                  );

    DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: GL CFG2 after  = 0x%08X\n", Value));
  }

  //
  // GL9750: clear R_OSRC_LMT to avoid DMA write corruption (Linux gli_set_9750).
  // Vendor config is still unlocked here.
  //
  if (Device->IsGL9750) {
    Value  = SdhciReadl (Device, GL9750_GM_BURST_SIZE);
    Value &= ~GL9750_GM_BURST_SIZE_R_OSRC_LMT;
    SdhciWritel (Device, GL9750_GM_BURST_SIZE, Value);
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9750 R_OSRC_LMT cleared\n"));
  }

  //
  // Step 4: LOCK vendor config registers
  //
Lock:
  if (EFI_ERROR (GliVendorConfigLockUnlock (Device, TRUE))) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to lock vendor config\n"));
    if (!EFI_ERROR (Status)) {
      Status = EFI_DEVICE_ERROR;
    }
  } else {
    Device->PciIo->Flush (Device->PciIo);
    DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: GL vendor config LOCKED\n"));
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: Genesys Logic vendor init complete\n"));

  return EFI_SUCCESS;
}

/**
  Set GL9763E vendor header space access mode.

  @param[in] Device  Device context
  @param[in] Mode    GL9763E_VHS_REV_W or GL9763E_VHS_REV_R

  @retval EFI_SUCCESS  Mode programmed
  @retval Others       PCI I/O error
**/
STATIC
EFI_STATUS
Gl9763eSetVhsMode (
  IN SD_MMC_GLI_DEVICE  *Device,
  IN UINT32            Mode
  )
{
  EFI_STATUS  Status;
  UINT32      Value;

  Status = Device->PciIo->Pci.Read (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9763E_VHS,
                                1,
                                &Value
                                );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Value &= ~GL9763E_VHS_REV;
  Value |= (Mode << GL9763E_VHS_REV_SHIFT);

  return Device->PciIo->Pci.Write (
                             Device->PciIo,
                             EfiPciIoWidthUint32,
                             GL9763E_VHS,
                             1,
                             &Value
                             );
}

/**
  Initialize GL9763E vendor registers.
  Based on Linux gl9763e_hw_setting() and coreboot gl9763e_init().

  @param[in] Device  Device context

  @retval EFI_SUCCESS  Initialization successful
  @retval Others       PCI I/O error
**/
EFI_STATUS
Gl9763eInit (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  EFI_STATUS  Status;
  UINT32      Value;

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9763E vendor init start\n"));

  Status = Gl9763eSetVhsMode (Device, GL9763E_VHS_REV_W);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to unlock GL9763E VHS: %r\n", Status));
    return Status;
  }

  Status = Device->PciIo->Pci.Read (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9763E_SCR,
                                1,
                                &Value
                                );
  if (EFI_ERROR (Status)) {
    goto RestoreVhs;
  }

  Value |= GL9763E_SCR_AXI_REQ;
  Status = Device->PciIo->Pci.Write (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9763E_SCR,
                                1,
                                &Value
                                );
  if (EFI_ERROR (Status)) {
    goto RestoreVhs;
  }

  Status = Device->PciIo->Pci.Read (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9763E_MMC_CTRL,
                                1,
                                &Value
                                );
  if (EFI_ERROR (Status)) {
    goto RestoreVhs;
  }

  Value &= ~GL9763E_HS400_SLOW;
  Status = Device->PciIo->Pci.Write (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9763E_MMC_CTRL,
                                1,
                                &Value
                                );
  if (EFI_ERROR (Status)) {
    goto RestoreVhs;
  }

  Status = Device->PciIo->Pci.Read (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9763E_CFG2,
                                1,
                                &Value
                                );
  if (EFI_ERROR (Status)) {
    goto RestoreVhs;
  }

  Value &= ~GL9763E_CFG2_L1DLY_MASK;
  Value |= (GL9763E_CFG2_L1DLY_VALUE << GL9763E_CFG2_L1DLY_SHIFT);
  Status = Device->PciIo->Pci.Write (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9763E_CFG2,
                                1,
                                &Value
                                );
  if (EFI_ERROR (Status)) {
    goto RestoreVhs;
  }

  Status = Device->PciIo->Pci.Read (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9763E_CLKRXDLY,
                                1,
                                &Value
                                );
  if (EFI_ERROR (Status)) {
    goto RestoreVhs;
  }

  Value &= ~GL9763E_HS400_RXDLY_MASK;
  Value |= (GL9763E_HS400_RXDLY_VALUE << GL9763E_HS400_RXDLY_SHIFT);
  Status = Device->PciIo->Pci.Write (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9763E_CLKRXDLY,
                                1,
                                &Value
                                );
  if (EFI_ERROR (Status)) {
    goto RestoreVhs;
  }

  Device->PciIo->Flush (Device->PciIo);

RestoreVhs:
  if (EFI_ERROR (Gl9763eSetVhsMode (Device, GL9763E_VHS_REV_R)) && !EFI_ERROR (Status)) {
    Status = EFI_DEVICE_ERROR;
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: GL9763E vendor init failed: %r\n", Status));
    return Status;
  }

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9763E vendor init complete\n"));
  return EFI_SUCCESS;
}

/**
  Enable or disable Enhanced Strobe for HS400-ES mode.
  Matches the GL9763E Enhanced Strobe control bit.

  @param[in] Device  Device context
  @param[in] Enable  TRUE to enable Enhanced Strobe, FALSE to disable
**/
VOID
Gl9763eSetEnhancedStrobe (
  IN SD_MMC_GLI_DEVICE  *Device,
  IN BOOLEAN           Enable
  )
{
  UINT32  Ctrl;

  //
  // Read current EMMC_CTRL register value
  //
  Ctrl = SdhciReadl (Device, GL9763E_SDHC_EMMC_CTRL);

  if (Enable) {
    Ctrl |= GL9763E_ENHANCED_STROBE;
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9763E Enhanced Strobe enabled\n"));
  } else {
    Ctrl &= ~GL9763E_ENHANCED_STROBE;
    DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: GL9763E Enhanced Strobe disabled\n"));
  }

  //
  // Write updated value back
  //
  SdhciWritel (Device, GL9763E_SDHC_EMMC_CTRL, Ctrl);
}

/**
  Check if GL9750 SSC (Spread Spectrum Clocking) is enabled.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.

  @retval TRUE   SSC is enabled.
  @retval FALSE  SSC is disabled.
**/
STATIC
BOOLEAN
Gl9750SscEnable (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  UINT32  Misc;

  GliVendorConfigLockUnlock (Device, FALSE);
  Misc = SdhciReadl (Device, GL9750_MISC);
  GliVendorConfigLockUnlock (Device, TRUE);
  return (Misc & GL9750_MISC_SSC_OFF) == 0;  // SSC enabled if bit is NOT set
}

/**
  Disable GL9750 SSC PLL before clock change.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
**/
VOID
Gl9750DisableSscPll (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  UINT32  Pll;

  GliVendorConfigLockUnlock (Device, FALSE);
  Pll = SdhciReadl (Device, GL9750_PLL);
  Pll &= ~(GL9750_PLL_DIR | GL9750_PLLSSC_EN);
  SdhciWritel (Device, GL9750_PLL, Pll);
  GliVendorConfigLockUnlock (Device, TRUE);
}

/**
  Set GL9750 SSC (Spread Spectrum Clocking) parameters.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
  @param[in] Enable  Enable or disable SSC.
  @param[in] Step    SSC step value.
  @param[in] Ppm     SSC PPM (parts per million) value.
**/
STATIC
VOID
Gl9750SetSsc (
  IN SD_MMC_GLI_DEVICE  *Device,
  IN BOOLEAN           Enable,
  IN UINT8             Step,
  IN UINT16            Ppm
  )
{
  UINT32  Pll;
  UINT32  Ssc;

  GliVendorConfigLockUnlock (Device, FALSE);
  Pll = SdhciReadl (Device, GL9750_PLL);
  Ssc = SdhciReadl (Device, GL9750_PLLSSC);

  Pll &= ~(GL9750_PLLSSC_STEP | GL9750_PLLSSC_EN);
  Pll |= ((UINT32)Step << 24) | (Enable ? GL9750_PLLSSC_EN : 0);

  Ssc &= ~GL9750_PLLSSC_PPM;
  Ssc |= ((UINT32)Ppm << 16);  // GL9750 PPM is in bits [31:16]

  SdhciWritel (Device, GL9750_PLLSSC, Ssc);
  SdhciWritel (Device, GL9750_PLL, Pll);
  GliVendorConfigLockUnlock (Device, TRUE);
}

/**
  Set GL9750 PLL divider parameters.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
  @param[in] Dir     PLL direction.
  @param[in] Ldiv    PLL loop divider.
  @param[in] Pdiv    PLL P divider.
**/
STATIC
VOID
Gl9750SetPll (
  IN SD_MMC_GLI_DEVICE  *Device,
  IN UINT8             Dir,
  IN UINT16            Ldiv,
  IN UINT8             Pdiv
  )
{
  UINT32  Pll;

  GliVendorConfigLockUnlock (Device, FALSE);
  Pll = SdhciReadl (Device, GL9750_PLL);

  Pll &= ~(GL9750_PLL_LDIV | GL9750_PLL_PDIV | GL9750_PLL_DIR);
  Pll |= ((UINT32)Ldiv & 0x3FF) | (((UINT32)Pdiv & 0x7) << 12) | (Dir ? GL9750_PLL_DIR : 0);

  SdhciWritel (Device, GL9750_PLL, Pll);
  GliVendorConfigLockUnlock (Device, TRUE);

  // Wait for PLL to stabilize
  gBS->Stall (1000);  // 1ms
}

/**
  Configure GL9750 PLL for 205 MHz (SDR104).

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
**/
VOID
Gl9750SetSscPll205Mhz (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  BOOLEAN  Enable;

  Enable = Gl9750SscEnable (Device);

  // SSC: Step=0xF (15), PPM=0x5A1D (23069)
  Gl9750SetSsc (Device, Enable, 0xF, 0x5A1D);

  // PLL: Dir=1, Ldiv=0x246 (582), Pdiv=0
  Gl9750SetPll (Device, 0x1, 0x246, 0x0);

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9750 PLL set to 205 MHz (SDR104)\n"));
}

/**
  Configure GL9750 PLL for 100 MHz (SDR50).

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
**/
VOID
Gl9750SetSscPll100Mhz (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  BOOLEAN  Enable;

  Enable = Gl9750SscEnable (Device);

  // SSC: Step=0xE (14), PPM=0x51EC (20972)
  Gl9750SetSsc (Device, Enable, 0xE, 0x51EC);

  // PLL: Dir=1, Ldiv=0x244 (580), Pdiv=1
  Gl9750SetPll (Device, 0x1, 0x244, 0x1);

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9750 PLL set to 100 MHz (SDR50)\n"));
}

/**
  Configure GL9750 PLL for 50 MHz (High Speed).

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
**/
VOID
Gl9750SetSscPll50Mhz (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  BOOLEAN  Enable;

  Enable = Gl9750SscEnable (Device);

  // SSC: Step=0xE (14), PPM=0x51EC (20972)
  Gl9750SetSsc (Device, Enable, 0xE, 0x51EC);

  // PLL: Dir=1, Ldiv=0x244 (580), Pdiv=3
  Gl9750SetPll (Device, 0x1, 0x244, 0x3);

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9750 PLL set to 50 MHz (High Speed)\n"));
}

/**
  Configure GL9750 tuning parameters for SDR104 mode.
  Based on Linux driver's gli_set_9750() function.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
**/
VOID
Gl9750SetupTuning (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  UINT32  DrivingValue;
  UINT32  SwCtrlValue;
  UINT32  MiscValue;
  UINT32  ParameterValue;
  UINT32  ControlValue;
  UINT16  Ctrl2;
  UINT32  PllValue;

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: Setting up GL9750 tuning parameters\n"));

  // Unlock vendor registers (gl9750_wt_on equivalent)
  GliVendorConfigLockUnlock (Device, FALSE);

  // Read current values
  DrivingValue   = SdhciReadl (Device, GL9750_DRIVING);
  SwCtrlValue    = SdhciReadl (Device, GL9750_SW_CTRL);
  MiscValue      = SdhciReadl (Device, GL9750_MISC);
  ParameterValue = SdhciReadl (Device, GL9750_TUNING_PARAMETERS);
  ControlValue   = SdhciReadl (Device, GL9750_TUNING_CONTROL);

  // Configure driving values
  DrivingValue &= ~GL9750_DRIVING_1;
  DrivingValue &= ~GL9750_DRIVING_2;
  DrivingValue |= GL9750_DRIVING_1_VALUE;
  DrivingValue |= (GL9750_DRIVING_2_VALUE << GL9750_DRIVING_2_SHIFT);
  DrivingValue &= ~(GL9750_SEL_1 | GL9750_SEL_2 | GL9750_ALL_RST);
  DrivingValue |= GL9750_SEL_2;
  SdhciWritel (Device, GL9750_DRIVING, DrivingValue);

  // Configure switch control
  SwCtrlValue &= ~GL9750_SW_CTRL_4;
  SwCtrlValue |= (GL9750_SW_CTRL_4_VALUE << GL9750_SW_CTRL_4_SHIFT);
  SdhciWritel (Device, GL9750_SW_CTRL, SwCtrlValue);

  // Configure PLL tuning parameters
  PllValue = SdhciReadl (Device, GL9750_PLL);
  PllValue &= ~GL9750_PLL_TX2_INV;
  PllValue &= ~GL9750_PLL_TX2_DLY;
  PllValue |= GL9750_PLL_TX2_INV;
  // TX2_DLY = 0 (already cleared)
  SdhciWritel (Device, GL9750_PLL, PllValue);

  // Configure MISC tuning parameters
  MiscValue &= ~GL9750_MISC_TX1_INV;
  MiscValue &= ~GL9750_MISC_RX_INV;
  MiscValue &= ~GL9750_MISC_TX1_DLY;
  // TX1_INV = 0 (already cleared)
  // RX_INV = 0 (already cleared)
  MiscValue |= (GL9750_MISC_TX1_DLY_VALUE << GL9750_MISC_TX1_DLY_SHIFT);
  SdhciWritel (Device, GL9750_MISC, MiscValue);

  // Configure tuning parameters
  ParameterValue &= ~GL9750_TUNING_PARAMETERS_RX_DLY;
  ParameterValue |= GL9750_TUNING_PARAMETERS_RX_DLY_VALUE;
  SdhciWritel (Device, GL9750_TUNING_PARAMETERS, ParameterValue);

  // Configure tuning control. GLITCH_1 is BIT16; BIT4 is TUNING_CONTROL_EN.
  ControlValue &= ~GL9750_TUNING_CONTROL_GLITCH_1;
  ControlValue &= ~GL9750_TUNING_CONTROL_GLITCH_2;
  ControlValue |= GL9750_TUNING_CONTROL_GLITCH_1;
  ControlValue |= (GL9750_TUNING_CONTROL_GLITCH_2_VALUE << GL9750_TUNING_CONTROL_GLITCH_2_SHIFT);

  // Disable tuned clk
  Ctrl2 = SdhciReadw (Device, SDHCI_HOST_CONTROL2);
  Ctrl2 &= ~SDHCI_CTRL_TUNED_CLK;
  SdhciWritew (Device, SDHCI_HOST_CONTROL2, Ctrl2);

  // Enable tuning parameters control
  ControlValue &= ~GL9750_TUNING_CONTROL_EN;
  ControlValue |= GL9750_TUNING_CONTROL_EN;
  SdhciWritel (Device, GL9750_TUNING_CONTROL, ControlValue);

  // Write tuning parameters
  SdhciWritel (Device, GL9750_TUNING_PARAMETERS, ParameterValue);

  // Disable tuning parameters control
  ControlValue &= ~GL9750_TUNING_CONTROL_EN;
  SdhciWritel (Device, GL9750_TUNING_CONTROL, ControlValue);

  // Clear tuned clk
  Ctrl2 = SdhciReadw (Device, SDHCI_HOST_CONTROL2);
  Ctrl2 &= ~SDHCI_CTRL_TUNED_CLK;
  SdhciWritew (Device, SDHCI_HOST_CONTROL2, Ctrl2);

  // Lock vendor registers (gl9750_wt_off equivalent)
  GliVendorConfigLockUnlock (Device, TRUE);

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9750 tuning parameters configured\n"));
}

/**
  Set GL9750 RX clock inversion for SDR104 tuning.

  Linux gli_set_9750_rx_inv() tries RX_INV off, then on, and keeps the
  first pass that produces a tuned sampling clock.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
  @param[in] Enable  TRUE to invert the RX clock.
**/
VOID
Gl9750SetRxInv (
  IN SD_MMC_GLI_DEVICE  *Device,
  IN BOOLEAN           Enable
  )
{
  UINT32  MiscValue;

  GliVendorConfigLockUnlock (Device, FALSE);
  MiscValue  = SdhciReadl (Device, GL9750_MISC);
  MiscValue &= ~GL9750_MISC_RX_INV;
  if (Enable) {
    MiscValue |= GL9750_MISC_RX_INV;
  }

  SdhciWritel (Device, GL9750_MISC, MiscValue);
  GliVendorConfigLockUnlock (Device, TRUE);
}

/**
  Clear GL9750 R_OSRC_LMT after a controller reset.

  Linux re-applies this on every GL9750 SDHCI reset because the default
  burst limit can return and corrupt DMA writes.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
**/
VOID
Gl9750ClearReadBurstLimit (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  UINT32  Burst;

  if (!Device->IsGL9750) {
    return;
  }

  GliVendorConfigLockUnlock (Device, FALSE);
  Burst  = SdhciReadl (Device, GL9750_GM_BURST_SIZE);
  Burst &= ~GL9750_GM_BURST_SIZE_R_OSRC_LMT;
  SdhciWritel (Device, GL9750_GM_BURST_SIZE, Burst);
  GliVendorConfigLockUnlock (Device, TRUE);
}

/**
  Check if GL9755 SSC (Spread Spectrum Clocking) is enabled.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.

  @retval TRUE   SSC is enabled.
  @retval FALSE  SSC is disabled.
**/
STATIC
BOOLEAN
Gl9755SscEnable (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  EFI_STATUS  Status;
  UINT32      Pll;

  GliVendorConfigLockUnlock (Device, FALSE);
  Status = Device->PciIo->Pci.Read (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9755_PLL,
                                1,
                                &Pll
                                );
  GliVendorConfigLockUnlock (Device, TRUE);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "SdMmcPciGli: Failed to read GL9755 PLL register: %r\n", Status));
    return FALSE;
  }

  return (Pll & GL9755_PLLSSC_EN) != 0;
}

/**
  Disable GL9755 SSC PLL before clock change.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
**/
VOID
Gl9755DisableSscPll (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  EFI_STATUS  Status;
  UINT32      Pll;

  GliVendorConfigLockUnlock (Device, FALSE);
  Status = Device->PciIo->Pci.Read (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9755_PLL,
                                1,
                                &Pll
                                );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to read GL9755 PLL: %r\n", Status));
    GliVendorConfigLockUnlock (Device, TRUE);
    return;
  }

  // Clear both DIR and SSC_EN to fully disable PLL
  // Linux does NOT modify MISC register, only PLL
  Pll &= ~(GL9755_PLL_DIR | GL9755_PLLSSC_EN);
  Status = Device->PciIo->Pci.Write (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9755_PLL,
                                1,
                                &Pll
                                );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to disable GL9755 PLL SSC: %r\n", Status));
    GliVendorConfigLockUnlock (Device, TRUE);
    return;
  }

  Device->PciIo->Flush (Device->PciIo);
  GliVendorConfigLockUnlock (Device, TRUE);
}

/**
  Set GL9755 SSC (Spread Spectrum Clocking) parameters.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
  @param[in] Enable  Enable or disable SSC.
  @param[in] Step    SSC step value.
  @param[in] Ppm     SSC PPM (parts per million) value.
**/
STATIC
VOID
Gl9755SetSsc (
  IN SD_MMC_GLI_DEVICE  *Device,
  IN BOOLEAN           Enable,
  IN UINT8             Step,
  IN UINT16            Ppm
  )
{
  EFI_STATUS  Status;
  UINT32      Pll;
  UINT32      Ssc;

  GliVendorConfigLockUnlock (Device, FALSE);
  Status = Device->PciIo->Pci.Read (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9755_PLL,
                                1,
                                &Pll
                                );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to read GL9755 PLL: %r\n", Status));
    GliVendorConfigLockUnlock (Device, TRUE);
    return;
  }

  Pll &= ~(GL9755_PLLSSC_STEP | GL9755_PLLSSC_EN);
  Pll |= ((UINT32)Step << 24) | (Enable ? GL9755_PLLSSC_EN : 0);

  Status = Device->PciIo->Pci.Write (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9755_PLL,
                                1,
                                &Pll
                                );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to write GL9755 PLL: %r\n", Status));
    GliVendorConfigLockUnlock (Device, TRUE);
    return;
  }

  Status = Device->PciIo->Pci.Read (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9755_PLLSSC,
                                1,
                                &Ssc
                                );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to read GL9755 PLLSSC: %r\n", Status));
    GliVendorConfigLockUnlock (Device, TRUE);
    return;
  }

  Ssc &= ~GL9755_PLLSSC_PPM;
  Ssc |= Ppm;

  // Set signal integrity bits (per Linux gl9755_vendor_init)
  Ssc &= ~GL9755_PLLSSC_RTL;
  Ssc |= GL9755_PLLSSC_RTL;  // RTL = 1

  Ssc &= ~GL9755_PLLSSC_TRANS_PASS;
  Ssc |= GL9755_PLLSSC_TRANS_PASS;  // TRANS_PASS = 1

  Ssc &= ~GL9755_PLLSSC_RECV;
  // RECV = 0 (already cleared)

  Ssc &= ~GL9755_PLLSSC_TRAN;
  Ssc |= GL9755_PLLSSC_TRAN;  // TRAN = 3 (both bits set)

  Status = Device->PciIo->Pci.Write (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9755_PLLSSC,
                                1,
                                &Ssc
                                );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to write GL9755 PLLSSC: %r\n", Status));
  }

  Device->PciIo->Flush (Device->PciIo);
  GliVendorConfigLockUnlock (Device, TRUE);
}

/**
  Set GL9755 PLL divider parameters.

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
  @param[in] Dir     PLL direction.
  @param[in] Ldiv    PLL loop divider.
  @param[in] Pdiv    PLL P divider.
**/
STATIC
VOID
Gl9755SetPll (
  IN SD_MMC_GLI_DEVICE  *Device,
  IN UINT8             Dir,
  IN UINT16            Ldiv,
  IN UINT8             Pdiv
  )
{
  EFI_STATUS  Status;
  UINT32      Pll;

  GliVendorConfigLockUnlock (Device, FALSE);
  Status = Device->PciIo->Pci.Read (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9755_PLL,
                                1,
                                &Pll
                                );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to read GL9755 PLL: %r\n", Status));
    GliVendorConfigLockUnlock (Device, TRUE);
    return;
  }

  Pll &= ~(GL9755_PLL_LDIV | GL9755_PLL_PDIV | GL9755_PLL_DIR);
  Pll |= ((UINT32)Ldiv & 0x3FF) | (((UINT32)Pdiv & 0x7) << 12) | (Dir ? GL9755_PLL_DIR : 0);

  Status = Device->PciIo->Pci.Write (
                                Device->PciIo,
                                EfiPciIoWidthUint32,
                                GL9755_PLL,
                                1,
                                &Pll
                                );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Failed to write GL9755 PLL: %r\n", Status));
  }

  Device->PciIo->Flush (Device->PciIo);
  GliVendorConfigLockUnlock (Device, TRUE);

  // Wait for PLL to stabilize (per Linux kernel)
  gBS->Stall (1000);  // 1ms
}

/**
  Configure GL9755 PLL for 205 MHz (SDR104).

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
**/
VOID
Gl9755SetSscPll205Mhz (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  BOOLEAN  Enable;

  Enable = Gl9755SscEnable (Device);

  // SSC: Step=0xF (15), PPM=0x5A1D (23069)
  Gl9755SetSsc (Device, Enable, 0xF, 0x5A1D);

  // PLL: Dir=1, Ldiv=0x246 (582), Pdiv=0
  Gl9755SetPll (Device, 0x1, 0x246, 0x0);

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9755 PLL set to 205 MHz (SDR104)\n"));
}

/**
  Configure GL9755 PLL for 100 MHz (SDR50).

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
**/
VOID
Gl9755SetSscPll100Mhz (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  BOOLEAN  Enable;

  Enable = Gl9755SscEnable (Device);

  // SSC: Step=0xE (14), PPM=0x51EC (20972)
  Gl9755SetSsc (Device, Enable, 0xE, 0x51EC);

  // PLL: Dir=1, Ldiv=0x244 (580), Pdiv=1
  Gl9755SetPll (Device, 0x1, 0x244, 0x1);

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9755 PLL set to 100 MHz (SDR50)\n"));
}

/**
  Configure GL9755 PLL for 50 MHz (High Speed).

  @param[in] Device  Pointer to SD_MMC_GLI_DEVICE structure.
**/
VOID
Gl9755SetSscPll50Mhz (
  IN SD_MMC_GLI_DEVICE  *Device
  )
{
  BOOLEAN  Enable;

  Enable = Gl9755SscEnable (Device);

  // SSC: Step=0xE (14), PPM=0x51EC (20972)
  Gl9755SetSsc (Device, Enable, 0xE, 0x51EC);

  // PLL: Dir=1, Ldiv=0x244 (580), Pdiv=3
  Gl9755SetPll (Device, 0x1, 0x244, 0x3);

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: GL9755 PLL set to 50 MHz (High Speed)\n"));
}

