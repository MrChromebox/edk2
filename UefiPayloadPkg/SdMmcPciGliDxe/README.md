# SdMmcPciGliDxe - Genesys Logic SDHCI Driver for EDK2

Specialized SDHCI driver for Genesys Logic GL9750, GL9755, and GL9763E controllers.

## Supported Controllers
- **GL9763E** (`17a0:e763`) - eMMC controller with HS400-ES support
- **GL9750** (`17a0:9750`) - SD card controller with UHS-I support
- **GL9755** (`17a0:9755`) - SD card controller with UHS-I and LTR support

The driver returns `EFI_UNSUPPORTED` for every other PCI device so `SdMmcPciHcDxe` can bind those controllers.

## Features
- Vendor register programming for ASPM, LTR, PLL, and GLI quirks
- UHS-I SDR50/SDR104 for SD cards
- HS200, HS400, and HS400-ES for eMMC
- SD hot-plug detection
- ADMA32 transfers mapped through PciIo

## Architecture
This driver implements BlockIo directly:
- Polled SDHCI command execution
- No PassThru protocol layer
- Binding version `0x11`, ahead of the generic SDHCI driver

## Files
- `SdMmcPciGliDxe.inf` - Build configuration
- `SdMmcPciGliDxe.h` - Register definitions and structures
- `SdMmcPciGliDxe.c` - Driver entry point and PCI binding
- `SdMmcPciGliSdhci.c` - SDHCI core functions
- `SdMmcPciGliMmc.c` - eMMC initialization
- `SdMmcPciGliSd.c` - SD card initialization and UHS-I
- `SdMmcPciGli.c` - Genesys Logic vendor initialization
- `SdMmcPciGliBlockIo.c` - BlockIo protocol
- `SdMmcPciGliDiskInfo.c` - DiskInfo protocol
