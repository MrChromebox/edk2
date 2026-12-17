/** @file
  Handoff of the FIFO TPM controller coreboot probed.

  Link selects the register protocol and Ctrl the transfer routine.
  Ready is the I2C IRQ kind: 0 none, 1 I/O port (write Mask to Addr to
  clear), 2 MMIO (write the register back with bit 29 clear). Addr 0
  means there is no IRQ and the driver waits 20 ms. Spi and I2c occupy
  the same bytes; Spi holds the Intel GSPI chip-select register images.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef TPM_FIFO_HOB_H_
#define TPM_FIFO_HOB_H_

#define TPM_FIFO_LINK_I2C         1
#define TPM_FIFO_LINK_SPI         2
#define TPM_FIFO_CTRL_DW_I2C      1
#define TPM_FIFO_CTRL_INTEL_GSPI  2
#define TPM_FIFO_READY_NONE       0
#define TPM_FIFO_READY_IO         1
#define TPM_FIFO_READY_MMIO       2
#define TPM_FIFO_READY_MMIO_WAKE  (1u << 29)

typedef struct {
  UINT8     Link;
  UINT8     Ctrl;
  UINT8     Ready;
  UINT8     Reserved;
  UINT64    Mmio;
  UINT32    Device;
  union {
    struct {
      UINT32    CsAssert;
      UINT32    CsDeassert;
    } Spi;
    struct {
      UINT32    Addr;
      UINT32    Mask;
    } I2c;
  };
} TPM_FIFO_INFO;

extern EFI_GUID  gUefiPayloadTpmFifoHobGuid;

#endif
