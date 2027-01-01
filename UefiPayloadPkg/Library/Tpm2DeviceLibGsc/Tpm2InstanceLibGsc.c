/** @file
  TPM 2.0 FIFO transport for a Google Security Chip (CR50 or Ti50).

  The chip is not the memory-mapped TIS device at 0xFED40000. Coreboot
  publishes the controller it probed (DesignWare I2C or Intel GSPI, plus the
  MMIO base and the I2C address or chip select). I2C register access is a
  write of the register address, a wait for the ready IRQ coreboot published,
  then a separate read or write. With no IRQ published the wait is 20 ms.
  SPI register access is the TCG TPM-over-SPI frame on the GSPI FIFO. Status
  is always four bytes, and a FIFO read consumes the whole burst count.
  CR50 needs a gap after each SPI transaction before the next one. The FIFO
  record does not publish the SPI ready IRQ, so that gap is a 2 ms wait.
  Locality 0 is released at ExitBootServices so the OS driver can claim the bus.
  The release runs at TPL_CALLBACK, after Tcg2Dxe has finished its
  TPL_NOTIFY ExitBootServices measurements.
  Firmware measured boot stays off unless coreboot already measured and
  the TPM 2.0 Configuration option is enabled, then the machine is reset.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Pi/PiBootMode.h>
#include <Pi/PiHob.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/Tpm2DeviceLib.h>
#include <Library/Tpm2MeasuredBootLib.h>
#include <Library/UefiBootServicesTableLib.h>

#include <Guid/EventGroup.h>
#include <Guid/TpmFifoHob.h>
#include <Guid/TpmInstance.h>

#define GSC_MAX_BURST        63
#define GSC_READY_WAIT_US    20000
#define GSC_IRQ_WAIT_US      100000
#define GSC_LOCALITY_WAIT_US 750000
#define GSC_I2C_ATTEMPTS     3
#define GSC_I2C_RETRY_US     60
#define GSC_LONG_WAIT_US     (2 * 1000 * 1000)
#define GSC_SHORT_WAIT_US    2000
#define GSC_SPI_ACCESS_US    2000
#define CR50_DID_VID          0x00281ae0
#define TI50_DT_DID_VID       0x504a6666
#define TI50_OT_DID_VID       0x50666666

#define TPM_REG_ACCESS        0x00
#define TPM_REG_STS           0x01
#define TPM_REG_DATA_FIFO     0x05
#define TPM_REG_DID_VID       0x06

#define TPM_ACCESS_VALID            0x80
#define TPM_ACCESS_ACTIVE_LOCALITY  0x20
#define TPM_ACCESS_REQUEST_USE      0x02
#define TPM_ACCESS_HELD             (TPM_ACCESS_VALID | TPM_ACCESS_ACTIVE_LOCALITY)

#define TPM_STS_VALID          0x80
#define TPM_STS_COMMAND_READY  0x40
#define TPM_STS_GO             0x20
#define TPM_STS_DATA_AVAIL     0x10
#define TPM_STS_DATA_EXPECT    0x08

#define IC_TAR             0x04
#define IC_DATA_CMD        0x10
#define IC_RAW_INTR_STAT   0x34
#define IC_CLR_INTR        0x40
#define IC_CLR_TX_ABRT     0x54
#define IC_CLR_STOP_DET    0x60
#define IC_ENABLE          0x6c
#define IC_STATUS          0x70
#define IC_TX_ABRT_SOURCE  0x80
#define IC_ENABLE_STATUS   0x9c
#define IC_COMP_TYPE       0xfc

#define IC_ENABLE_BIT      0x1
#define IC_STATUS_TFNF     0x2
#define IC_STATUS_TFE      0x4
#define IC_STATUS_RFNE     0x8
#define IC_STATUS_MAST_ACT 0x20
#define IC_INTR_TX_ABRT    0x40
#define IC_INTR_STOP       0x200
#define IC_CMD_READ        0x100
#define IC_CMD_STOP        0x200
#define IC_COMP_TYPE_DW    0x44570140
#define IC_ABRT_ADDR_NACK  0x1

#define IC_IO_WAIT_US      20000

#define GSPI_SSCR0         0x00
#define GSPI_SSSR          0x08
#define GSPI_SSDR          0x10
#define GSPI_CS_CONTROL    0x224
#define GSPI_SSCR0_SSE     (1u << 7)
#define GSPI_SSSR_ROR      (1u << 7)
#define GSPI_SSSR_BSY      (1u << 4)
#define GSPI_SSSR_RNE      (1u << 3)
#define GSPI_SSSR_TNF      (1u << 2)
#define GSPI_SSSR_CLEAR    ((1u << 21) | (1u << 19) | (1u << 18) | GSPI_SSSR_ROR)

#define SPI_TPM_ACCESS     0x00d40000
#define SPI_TPM_STS        0x00d40018
#define SPI_TPM_FIFO       0x00d40024
#define SPI_TPM_DID_VID    0x00d40f00

STATIC UINTN      mMmio;
STATIC UINT32     mLink;
STATIC UINT32     mCtrl;
STATIC UINT32     mDevice;
STATIC UINT32     mCsAssert;
STATIC UINT32     mCsDeassert;
STATIC UINT8      mReadyKind;
STATIC UINT32     mReadyAddr;
STATIC UINT32     mReadyMask;
STATIC BOOLEAN    mTpmReady;
STATIC BOOLEAN    mSpiSynced;
STATIC EFI_EVENT  mExitBootEvent;
STATIC BOOLEAN    mIrqTimeoutLogged;

typedef struct {
  UINT64    Last;
  UINT64    ElapsedUs;
  UINT32    LimitUs;
} GSC_TIMER;

STATIC
VOID
GscTimerStart (
  OUT GSC_TIMER  *Timer,
  IN UINT32      LimitUs
  )
{
  Timer->Last      = GetPerformanceCounter ();
  Timer->ElapsedUs = 0;
  Timer->LimitUs   = LimitUs;
}

/**
  Return TRUE once the timer has run out. Callers must check more often than
  the performance counter wraps (about 4.6 s for a 24-bit ACPI timer).
**/
STATIC
BOOLEAN
GscTimerExpired (
  IN OUT GSC_TIMER  *Timer
  )
{
  UINT64  Now;
  UINT64  Start;
  UINT64  End;
  UINT64  Ticks;

  Now = GetPerformanceCounter ();
  GetPerformanceCounterProperties (&Start, &End);
  if (End > Start) {
    Ticks = (Now >= Timer->Last) ? (Now - Timer->Last) : ((End - Timer->Last) + (Now - Start) + 1);
  } else {
    Ticks = (Now <= Timer->Last) ? (Timer->Last - Now) : ((Timer->Last - End) + (Start - Now) + 1);
  }

  if (Ticks >= DivU64x32 (GetPerformanceCounterProperties (NULL, NULL), 100000)) {
    Timer->ElapsedUs += DivU64x32 (GetTimeInNanoSecond (Ticks), 1000);
    Timer->Last       = Now;
  }

  return (BOOLEAN)(Timer->ElapsedUs >= Timer->LimitUs);
}

STATIC
EFI_STATUS
EFIAPI
GscSubmitCommand (
  IN UINT32      InputParameterBlockSize,
  IN UINT8       *InputParameterBlock,
  IN OUT UINT32  *OutputParameterBlockSize,
  IN UINT8       *OutputParameterBlock
  );

STATIC
EFI_STATUS
EFIAPI
GscRequestUseTpm (
  VOID
  );

STATIC TPM2_DEVICE_INTERFACE  mGscDevice = {
  TPM_DEVICE_INTERFACE_TPM20_DTPM,
  GscSubmitCommand,
  GscRequestUseTpm
};

STATIC
BOOLEAN
DwWait32 (
  IN UINTN    Base,
  IN UINT32   Offset,
  IN UINT32   Mask,
  IN BOOLEAN  WantSet,
  IN UINT32   TimeoutUs
  )
{
  UINT32  Elapsed;

  for (Elapsed = 0; Elapsed < TimeoutUs; Elapsed++) {
    UINT32  Value;

    Value = MmioRead32 (Base + Offset);
    if (WantSet == ((Value & Mask) != 0)) {
      return TRUE;
    }

    MicroSecondDelay (1);
  }

  return FALSE;
}

STATIC
EFI_STATUS
DwDisable (
  IN UINTN  Base
  )
{
  MmioWrite32 (Base + IC_ENABLE, MmioRead32 (Base + IC_ENABLE) & ~IC_ENABLE_BIT);
  if (!DwWait32 (Base, IC_ENABLE_STATUS, IC_ENABLE_BIT, FALSE, 10000)) {
    return EFI_TIMEOUT;
  }

  return EFI_SUCCESS;
}

/**
  One I2C transaction with a STOP on the last byte. Read copies bytes out of
  the RX FIFO; write sends Buffer.
**/
STATIC
EFI_STATUS
DwTransfer (
  IN UINTN        Base,
  IN UINT8        Slave,
  IN OUT UINT8    *Buffer,
  IN UINTN        Length,
  IN BOOLEAN      Read
  )
{
  EFI_STATUS  Status;
  UINTN       Index;
  UINT32      Elapsed;
  UINT32      Abort;

  if (Length == 0) {
    return EFI_SUCCESS;
  }

  Status = DwDisable (Base);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  MmioRead32 (Base + IC_CLR_INTR);
  MmioWrite32 (Base + IC_TAR, Slave);
  MmioWrite32 (Base + IC_ENABLE, IC_ENABLE_BIT);

  for (Index = 0; Index < Length; Index++) {
    UINT32  Cmd;

    if (!DwWait32 (Base, IC_STATUS, IC_STATUS_TFNF, TRUE, IC_IO_WAIT_US)) {
      Status = EFI_TIMEOUT;
      goto Done;
    }

    if (Read) {
      Cmd = IC_CMD_READ;
    } else {
      Cmd = Buffer[Index];
    }

    if (Index == (Length - 1)) {
      Cmd |= IC_CMD_STOP;
    }

    MmioWrite32 (Base + IC_DATA_CMD, Cmd);

    if (Read) {
      for (Elapsed = 0; Elapsed < IC_IO_WAIT_US; Elapsed++) {
        if (((MmioRead32 (Base + IC_STATUS) & IC_STATUS_RFNE) != 0) ||
            ((MmioRead32 (Base + IC_RAW_INTR_STAT) & IC_INTR_TX_ABRT) != 0))
        {
          break;
        }

        MicroSecondDelay (1);
      }

      if ((MmioRead32 (Base + IC_RAW_INTR_STAT) & IC_INTR_TX_ABRT) != 0) {
        break;
      }

      if ((MmioRead32 (Base + IC_STATUS) & IC_STATUS_RFNE) == 0) {
        Status = EFI_TIMEOUT;
        goto Done;
      }

      Buffer[Index] = (UINT8)MmioRead32 (Base + IC_DATA_CMD);
    }
  }

  for (Elapsed = 0; Elapsed < IC_IO_WAIT_US; Elapsed++) {
    if ((MmioRead32 (Base + IC_RAW_INTR_STAT) & (IC_INTR_STOP | IC_INTR_TX_ABRT)) != 0) {
      break;
    }

    MicroSecondDelay (1);
  }

  if ((MmioRead32 (Base + IC_RAW_INTR_STAT) & IC_INTR_TX_ABRT) != 0) {
    Abort = MmioRead32 (Base + IC_TX_ABRT_SOURCE);
    MmioRead32 (Base + IC_CLR_TX_ABRT);
    if ((Abort & IC_ABRT_ADDR_NACK) != 0) {
      DEBUG ((DEBUG_VERBOSE, "GSC: I2C address NACK\n"));
      Status = EFI_NOT_READY;
    } else {
      DEBUG ((DEBUG_ERROR, "GSC: I2C abort %08x\n", Abort));
      Status = EFI_DEVICE_ERROR;
    }

    goto Done;
  }

  if (Elapsed == IC_IO_WAIT_US) {
    Status = EFI_TIMEOUT;
    goto Done;
  }

  MmioRead32 (Base + IC_CLR_STOP_DET);

  if (!DwWait32 (Base, IC_STATUS, IC_STATUS_MAST_ACT, FALSE, IC_IO_WAIT_US) ||
      !DwWait32 (Base, IC_STATUS, IC_STATUS_TFE, TRUE, IC_IO_WAIT_US))
  {
    Status = EFI_TIMEOUT;
    goto Done;
  }

  Status = EFI_SUCCESS;

Done:
  DwDisable (Base);
  return Status;
}

/**
  Retry a transfer the TPM did not acknowledge. Only an address NACK is
  retried, because no data moved and a FIFO access cannot be repeated.
**/
STATIC
EFI_STATUS
GscI2cTransfer (
  IN OUT UINT8  *Buffer,
  IN UINTN      Length,
  IN BOOLEAN    Read
  )
{
  EFI_STATUS  Status;
  UINTN       Try;

  Status = EFI_DEVICE_ERROR;
  for (Try = 0; Try < GSC_I2C_ATTEMPTS; Try++) {
    Status = DwTransfer (mMmio, (UINT8)mDevice, Buffer, Length, Read);
    if (Status != EFI_NOT_READY) {
      return Status;
    }

    MicroSecondDelay (GSC_I2C_RETRY_US);
  }

  DEBUG ((DEBUG_WARN, "GSC: I2C address NACK after %u attempts\n", (UINT32)GSC_I2C_ATTEMPTS));
  return EFI_DEVICE_ERROR;
}

STATIC
BOOLEAN
GscI2cAckReady (
  VOID
  )
{
  UINT32  Value;

  if (mReadyKind == TPM_FIFO_READY_IO) {
    Value = IoRead32 (mReadyAddr);
    if ((Value & mReadyMask) == 0) {
      return FALSE;
    }

    IoWrite32 (mReadyAddr, mReadyMask);
    return TRUE;
  }

  if (mReadyKind != TPM_FIFO_READY_MMIO) {
    return FALSE;
  }

  Value = MmioRead32 (mReadyAddr);
  if ((Value & mReadyMask) == 0) {
    return FALSE;
  }

  MmioWrite32 (mReadyAddr, Value & ~TPM_FIFO_READY_MMIO_WAKE);
  return TRUE;
}

STATIC
VOID
GscI2cDrainReady (
  VOID
  )
{
  UINT32  Elapsed;

  if (mReadyKind == TPM_FIFO_READY_NONE) {
    return;
  }

  for (Elapsed = 0; Elapsed < 1000; Elapsed += 10) {
    if (!GscI2cAckReady ()) {
      return;
    }

    MicroSecondDelay (10);
  }
}

STATIC
VOID
GscI2cWaitReady (
  VOID
  )
{
  GSC_TIMER  Timer;

  if (mReadyKind == TPM_FIFO_READY_NONE) {
    MicroSecondDelay (GSC_READY_WAIT_US);
    return;
  }

  GscTimerStart (&Timer, GSC_IRQ_WAIT_US);
  while (!GscI2cAckReady ()) {
    if (GscTimerExpired (&Timer)) {
      //
      // Carry on, so a board whose ready IRQ never arrives still works.
      //
      if (!mIrqTimeoutLogged) {
        DEBUG ((DEBUG_WARN, "GSC: ready IRQ timeout\n"));
        mIrqTimeoutLogged = TRUE;
      }

      return;
    }

    MicroSecondDelay (10);
  }
}

STATIC
EFI_STATUS
GscI2cRegRead (
  IN UINT32  Reg,
  OUT UINT8  *Buffer,
  IN UINTN   Length
  )
{
  UINT8       Addr;
  EFI_STATUS  Status;

  GscI2cDrainReady ();
  Addr   = (UINT8)Reg;
  Status = GscI2cTransfer (&Addr, 1, FALSE);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  GscI2cWaitReady ();
  return GscI2cTransfer (Buffer, Length, TRUE);
}

STATIC
EFI_STATUS
GscI2cRegWrite (
  IN UINT32       Reg,
  IN CONST UINT8  *Buffer,
  IN UINTN        Length
  )
{
  UINT8       Frame[1 + GSC_MAX_BURST];
  EFI_STATUS  Status;

  if (Length > GSC_MAX_BURST) {
    return EFI_BAD_BUFFER_SIZE;
  }

  GscI2cDrainReady ();
  Frame[0] = (UINT8)Reg;
  CopyMem (Frame + 1, Buffer, Length);
  Status = GscI2cTransfer (Frame, Length + 1, FALSE);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  GscI2cWaitReady ();
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
GspiXfer (
  IN CONST UINT8  *Out,
  IN UINTN        OutLen,
  OUT UINT8       *In,
  IN UINTN        InLen
  )
{
  UINTN   Tx;
  UINTN   Rx;
  UINTN   TxTotal;
  UINTN   RxTotal;
  UINT32  Spins;
  UINT32  Sscr0;

  if ((OutLen == 0) && (InLen == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  Spins = 0;
  while ((MmioRead32 (mMmio + GSPI_SSSR) & GSPI_SSSR_RNE) != 0) {
    MmioRead32 (mMmio + GSPI_SSDR);
    if (++Spins > 100000) {
      return EFI_TIMEOUT;
    }
  }

  MmioWrite32 (mMmio + GSPI_SSSR, GSPI_SSSR_CLEAR);
  Sscr0 = MmioRead32 (mMmio + GSPI_SSCR0);
  if ((Sscr0 & GSPI_SSCR0_SSE) == 0) {
    //
    // Coreboot leaves the controller programmed. Set the enable bit only
    // when it is clear, so a running transfer is not restarted.
    //
    MmioWrite32 (mMmio + GSPI_SSCR0, Sscr0 | GSPI_SSCR0_SSE);
  }

  TxTotal = OutLen;
  RxTotal = InLen;
  if (TxTotal == 0) {
    TxTotal = RxTotal;
  }

  if (RxTotal == 0) {
    RxTotal = TxTotal;
  }

  Tx    = 0;
  Rx    = 0;
  Spins = 0;
  while ((Tx < TxTotal) || (Rx < RxTotal)) {
    UINT32   Status;
    BOOLEAN  Moved;

    Status = MmioRead32 (mMmio + GSPI_SSSR);
    if ((Status & GSPI_SSSR_ROR) != 0) {
      return EFI_DEVICE_ERROR;
    }

    Moved = FALSE;
    if ((Tx < TxTotal) && ((Status & GSPI_SSSR_TNF) != 0)) {
      UINT8  Byte;

      Byte = ((Out != NULL) && (Tx < OutLen)) ? Out[Tx] : 0;
      MmioWrite32 (mMmio + GSPI_SSDR, Byte);
      Tx++;
      Moved = TRUE;
    }

    if ((Rx < RxTotal) && ((Status & GSPI_SSSR_RNE) != 0)) {
      UINT8  Byte;

      Byte = (UINT8)MmioRead32 (mMmio + GSPI_SSDR);
      if ((In != NULL) && (Rx < InLen)) {
        In[Rx] = Byte;
      }

      Rx++;
      Moved = TRUE;
    }

    if (!Moved) {
      if (++Spins > 100000) {
        return EFI_TIMEOUT;
      }

      MicroSecondDelay (1);
    } else {
      Spins = 0;
    }
  }

  if (!DwWait32 (mMmio, GSPI_SSSR, GSPI_SSSR_BSY, FALSE, 1000)) {
    return EFI_TIMEOUT;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
SpiTransfer (
  IN CONST UINT8  *Out,
  IN UINTN        OutLen,
  OUT UINT8       *In,
  IN UINTN        InLen
  )
{
  if (mCtrl == TPM_FIFO_CTRL_INTEL_GSPI) {
    return GspiXfer (Out, OutLen, In, InLen);
  }

  DEBUG ((DEBUG_ERROR, "GSC: no SPI transfer for controller %u\n", mCtrl));
  return EFI_UNSUPPORTED;
}

STATIC
EFI_STATUS
SpiChipSelect (
  IN BOOLEAN  Assert
  )
{
  if (mCtrl == TPM_FIFO_CTRL_INTEL_GSPI) {
    MmioWrite32 (mMmio + GSPI_CS_CONTROL, Assert ? mCsAssert : mCsDeassert);
    return EFI_SUCCESS;
  }

  return EFI_UNSUPPORTED;
}

STATIC
UINT32
SpiRegister (
  IN UINT32  Reg
  )
{
  switch (Reg) {
    case TPM_REG_ACCESS:
      return SPI_TPM_ACCESS;
    case TPM_REG_STS:
      return SPI_TPM_STS;
    case TPM_REG_DATA_FIFO:
      return SPI_TPM_FIFO;
    case TPM_REG_DID_VID:
      return SPI_TPM_DID_VID;
    default:
      return Reg;
  }
}

/**
  A chip-select pulse wakes a Google TPM that has gone to sleep.
**/
STATIC
VOID
GscSpiWake (
  VOID
  )
{
  mSpiSynced = FALSE;
  SpiChipSelect (TRUE);
  MicroSecondDelay (1);
  SpiChipSelect (FALSE);
  MicroSecondDelay (100);
}

STATIC
VOID
GscSpiWaitReady (
  VOID
  )
{
  //
  // CR50 ignores a new SPI transaction until it has finished the last one.
  // Linux waits 2 ms when the ready IRQ is not wired. The first transaction
  // after the wake pulse does not need this wait.
  //
  if (mSpiSynced) {
    MicroSecondDelay (GSC_SPI_ACCESS_US);
  }
}

STATIC
EFI_STATUS
GscSpiRegIo (
  IN BOOLEAN    Read,
  IN UINT32     Reg,
  IN OUT UINT8  *Buffer,
  IN UINTN      Length
  )
{
  UINT8       Header[4];
  UINT8       Ready;
  UINT32      Addr;
  UINTN       Wait;
  EFI_STATUS  Status;

  if ((Length == 0) || (Length > 64) || (Buffer == NULL)) {
    return EFI_BAD_BUFFER_SIZE;
  }

  Addr       = SpiRegister (Reg);
  Header[0]  = (Read ? 0x80 : 0) | 0x40 | (UINT8)(Length - 1);
  Header[1]  = (UINT8)(Addr >> 16);
  Header[2]  = (UINT8)(Addr >> 8);
  Header[3]  = (UINT8)Addr;

  GscSpiWaitReady ();

  Status = SpiChipSelect (TRUE);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Google TPMs stall the header. Clock it out, then poll until the
  // flow-control bit is set, and only then move the register bytes.
  //
  Status = SpiTransfer (Header, sizeof (Header), NULL, 0);
  if (EFI_ERROR (Status)) {
    SpiChipSelect (FALSE);
    mSpiSynced = TRUE;
    return Status;
  }

  Ready = 0;
  for (Wait = 0; Wait < 1000; Wait++) {
    Status = SpiTransfer (NULL, 0, &Ready, 1);
    if (EFI_ERROR (Status)) {
      SpiChipSelect (FALSE);
      mSpiSynced = TRUE;
      return Status;
    }

    if ((Ready & 1) != 0) {
      break;
    }

    MicroSecondDelay (100);
  }

  if ((Ready & 1) == 0) {
    SpiChipSelect (FALSE);
    mSpiSynced = TRUE;
    return EFI_TIMEOUT;
  }

  if (Read) {
    Status = SpiTransfer (NULL, 0, Buffer, Length);
  } else {
    Status = SpiTransfer (Buffer, Length, NULL, 0);
  }

  SpiChipSelect (FALSE);
  mSpiSynced = TRUE;
  return Status;
}

STATIC
EFI_STATUS
GscRegRead (
  IN UINT32  Reg,
  OUT UINT8  *Buffer,
  IN UINTN   Length
  )
{
  if (mLink == TPM_FIFO_LINK_SPI) {
    return GscSpiRegIo (TRUE, Reg, Buffer, Length);
  }

  return GscI2cRegRead (Reg, Buffer, Length);
}

STATIC
EFI_STATUS
GscRegWrite (
  IN UINT32       Reg,
  IN CONST UINT8  *Buffer,
  IN UINTN        Length
  )
{
  if (mLink == TPM_FIFO_LINK_SPI) {
    return GscSpiRegIo (FALSE, Reg, (UINT8 *)Buffer, Length);
  }

  return GscI2cRegWrite (Reg, Buffer, Length);
}

STATIC
EFI_STATUS
GscReadStatus (
  OUT UINT8   *StatusByte,
  OUT UINT16  *Burst
  )
{
  EFI_STATUS  Status;
  UINT8       Buf[4];

  Status = GscRegRead (TPM_REG_STS, Buf, sizeof (Buf));
  if (EFI_ERROR (Status)) {
    return Status;
  }

  *StatusByte = Buf[0];
  *Burst      = (UINT16)Buf[1] | ((UINT16)Buf[2] << 8);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
GscWaitBurst (
  IN UINT8    Mask,
  IN UINT16   MinBurst,
  OUT UINT16  *Burst,
  OUT UINT8   *StatusByte
  )
{
  GSC_TIMER  Timer;

  GscTimerStart (&Timer, GSC_LONG_WAIT_US);
  do {
    if (!EFI_ERROR (GscReadStatus (StatusByte, Burst)) &&
        ((*StatusByte & Mask) == Mask) &&
        (*Burst >= MinBurst) &&
        (*Burst <= GSC_MAX_BURST))
    {
      return EFI_SUCCESS;
    }

    MicroSecondDelay (GSC_SHORT_WAIT_US);
  } while (!GscTimerExpired (&Timer));

  DEBUG ((DEBUG_ERROR, "GSC: timeout waiting for burst, status mask %02x\n", Mask));
  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
GscWaitStatus (
  IN UINT8   Mask,
  IN UINT8   Avoid,
  OUT UINT8  *StatusByte
  )
{
  GSC_TIMER  Timer;
  UINT16     Burst;

  GscTimerStart (&Timer, GSC_LONG_WAIT_US);
  do {
    if (!EFI_ERROR (GscReadStatus (StatusByte, &Burst)) &&
        ((*StatusByte & Mask) == Mask) &&
        ((*StatusByte & Avoid) == 0))
    {
      return EFI_SUCCESS;
    }

    MicroSecondDelay (GSC_SHORT_WAIT_US);
  } while (!GscTimerExpired (&Timer));

  DEBUG ((DEBUG_ERROR, "GSC: timeout waiting for status %02x without %02x\n", Mask, Avoid));
  return EFI_TIMEOUT;
}

STATIC
VOID
GscAbort (
  VOID
  )
{
  UINT8  Ready[4];

  ZeroMem (Ready, sizeof (Ready));
  Ready[0] = TPM_STS_COMMAND_READY;
  GscRegWrite (TPM_REG_STS, Ready, sizeof (Ready));
}

STATIC
EFI_STATUS
GscSend (
  IN UINT8   *Buffer,
  IN UINT32  Length
  )
{
  UINT32     Sent;
  GSC_TIMER  Timer;
  UINT8      StatusByte;
  UINT16     Burst;

  StatusByte = 0;
  GscTimerStart (&Timer, GSC_LONG_WAIT_US);
  do {
    if (EFI_ERROR (GscReadStatus (&StatusByte, &Burst))) {
      StatusByte = 0;
    } else if ((StatusByte & TPM_STS_COMMAND_READY) != 0) {
      break;
    }

    GscAbort ();
    MicroSecondDelay (GSC_SHORT_WAIT_US);
  } while (!GscTimerExpired (&Timer));

  if ((StatusByte & TPM_STS_COMMAND_READY) == 0) {
    DEBUG ((DEBUG_ERROR, "GSC: timeout waiting for command ready\n"));
    return EFI_TIMEOUT;
  }

  Sent = 0;
  while (Sent < Length) {
    UINT32  Limit;
    UINT8   Mask;

    Mask = TPM_STS_VALID;
    if (Sent > 0) {
      Mask |= TPM_STS_DATA_EXPECT;
    }

    if (EFI_ERROR (GscWaitBurst (Mask, 2, &Burst, &StatusByte))) {
      GscAbort ();
      return EFI_TIMEOUT;
    }

    Limit = Burst - 1;
    if (Limit > (Length - Sent)) {
      Limit = Length - Sent;
    }

    if (Limit > GSC_MAX_BURST) {
      Limit = GSC_MAX_BURST;
    }

    if (EFI_ERROR (GscRegWrite (TPM_REG_DATA_FIFO, Buffer + Sent, Limit))) {
      GscAbort ();
      return EFI_DEVICE_ERROR;
    }

    Sent += Limit;
  }

  if (EFI_ERROR (GscWaitStatus (TPM_STS_VALID, TPM_STS_DATA_EXPECT, &StatusByte))) {
    GscAbort ();
    return EFI_TIMEOUT;
  }

  {
    UINT8  Go[4];

    ZeroMem (Go, sizeof (Go));
    Go[0] = TPM_STS_GO;
    if (EFI_ERROR (GscRegWrite (TPM_REG_STS, Go, sizeof (Go)))) {
      return EFI_DEVICE_ERROR;
    }
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
GscReceive (
  OUT UINT8   *Buffer,
  IN OUT UINT32  *Length
  )
{
  UINT32  Filled;
  UINT32  Expected;
  UINT8   StatusByte;
  UINT16  Burst;

  Filled   = 0;
  Expected = 0;

  while (Filled < *Length) {
    UINT8   Chunk[GSC_MAX_BURST];
    UINT16  Take;
    UINT32  Copy;

    if (EFI_ERROR (GscWaitBurst (TPM_STS_VALID | TPM_STS_DATA_AVAIL, 1, &Burst, &StatusByte))) {
      GscAbort ();
      return EFI_TIMEOUT;
    }

    Take = Burst;
    if (Take > GSC_MAX_BURST) {
      Take = GSC_MAX_BURST;
    }

    if (EFI_ERROR (GscRegRead (TPM_REG_DATA_FIFO, Chunk, Take))) {
      GscAbort ();
      return EFI_DEVICE_ERROR;
    }

    Copy = Take;
    if (Copy > (*Length - Filled)) {
      Copy = *Length - Filled;
    }

    CopyMem (Buffer + Filled, Chunk, Copy);
    Filled += Copy;

    if ((Expected == 0) && (Filled >= 6)) {
      Expected = ((UINT32)Buffer[2] << 24) | ((UINT32)Buffer[3] << 16) |
                 ((UINT32)Buffer[4] << 8) | Buffer[5];
      if (Expected < 10) {
        GscAbort ();
        return EFI_DEVICE_ERROR;
      }

      if (Expected > *Length) {
        *Length = Expected;
        GscAbort ();
        return EFI_BUFFER_TOO_SMALL;
      }
    }

    if ((Expected != 0) && (Filled >= Expected)) {
      break;
    }

    if (Copy < Take) {
      *Length = Expected;
      GscAbort ();
      return EFI_BUFFER_TOO_SMALL;
    }
  }

  if (EFI_ERROR (GscWaitStatus (TPM_STS_VALID, TPM_STS_DATA_AVAIL, &StatusByte))) {
    GscAbort ();
    return EFI_TIMEOUT;
  }

  *Length = (Expected != 0) ? Expected : Filled;
  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
GscOnExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT8  Relinquish;

  if (!mTpmReady) {
    return;
  }

  //
  // Leave the TPM idle, then release locality 0. Tcg2Dxe measures
  // ExitBootServices at TPL_NOTIFY and will reclaim the TPM if this
  // callback has already run.
  //
  GscAbort ();
  Relinquish = TPM_ACCESS_ACTIVE_LOCALITY;
  GscRegWrite (TPM_REG_ACCESS, &Relinquish, 1);
  mTpmReady = FALSE;
}

STATIC
EFI_STATUS
GscFindController (
  VOID
  )
{
  EFI_HOB_GUID_TYPE  *Hob;
  TPM_FIFO_INFO      *Info;

  Hob = GetFirstGuidHob (&gUefiPayloadTpmFifoHobGuid);
  if (Hob == NULL) {
    DEBUG ((DEBUG_ERROR, "GSC: coreboot did not describe the TPM FIFO\n"));
    return EFI_NOT_FOUND;
  }

  Info = GET_GUID_HOB_DATA (Hob);
  if ((Info->Mmio == 0) || (Info->Link == 0) || (Info->Ctrl == 0)) {
    return EFI_NOT_FOUND;
  }

  if (Info->Link == TPM_FIFO_LINK_I2C) {
    if (Info->Ctrl != TPM_FIFO_CTRL_DW_I2C) {
      DEBUG ((DEBUG_ERROR, "GSC: I2C controller %u is not implemented\n", Info->Ctrl));
      return EFI_UNSUPPORTED;
    }

    if ((Info->Device == 0) || (Info->Device > 0x7f)) {
      return EFI_INVALID_PARAMETER;
    }

    if (MmioRead32 ((UINTN)Info->Mmio + IC_COMP_TYPE) != IC_COMP_TYPE_DW) {
      DEBUG ((DEBUG_ERROR, "GSC: MMIO 0x%lx is not a DesignWare I2C controller\n", Info->Mmio));
      return EFI_NOT_FOUND;
    }
  } else if (Info->Link == TPM_FIFO_LINK_SPI) {
    if (Info->Ctrl != TPM_FIFO_CTRL_INTEL_GSPI) {
      DEBUG ((DEBUG_ERROR, "GSC: SPI controller %u is not implemented\n", Info->Ctrl));
      return EFI_UNSUPPORTED;
    }

    if (MmioRead32 ((UINTN)Info->Mmio + GSPI_SSSR) == 0xffffffff) {
      DEBUG ((DEBUG_ERROR, "GSC: MMIO 0x%lx is not an Intel GSPI controller\n", Info->Mmio));
      return EFI_NOT_FOUND;
    }
  } else {
    DEBUG ((DEBUG_ERROR, "GSC: TPM link %u is not implemented\n", Info->Link));
    return EFI_UNSUPPORTED;
  }

  mMmio     = (UINTN)Info->Mmio;
  mLink     = Info->Link;
  mCtrl     = Info->Ctrl;
  mDevice   = Info->Device;
  mReadyKind = TPM_FIFO_READY_NONE;
  mReadyAddr = 0;
  mReadyMask = 0;
  if (Info->Link == TPM_FIFO_LINK_SPI) {
    mCsAssert   = Info->Spi.CsAssert;
    mCsDeassert = Info->Spi.CsDeassert;
  } else if ((Info->Ready != TPM_FIFO_READY_NONE) && (Info->I2c.Addr != 0)) {
    mReadyKind = Info->Ready;
    mReadyAddr = Info->I2c.Addr;
    mReadyMask = Info->I2c.Mask;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
GscClaimLocality (
  VOID
  )
{
  EFI_STATUS  Status;
  GSC_TIMER   Timer;
  UINT8       Access;
  BOOLEAN     Requested;

  Requested = FALSE;
  GscTimerStart (&Timer, GSC_LOCALITY_WAIT_US);
  do {
    Status = GscRegRead (TPM_REG_ACCESS, &Access, 1);
    if (!EFI_ERROR (Status)) {
      if ((Access & TPM_ACCESS_HELD) == TPM_ACCESS_HELD) {
        return EFI_SUCCESS;
      }

      if (!Requested) {
        if (mTpmReady) {
          DEBUG ((DEBUG_WARN, "GSC: locality lost (access %02x), reclaiming\n", Access));
        }

        Access    = TPM_ACCESS_REQUEST_USE;
        Status    = GscRegWrite (TPM_REG_ACCESS, &Access, 1);
        Requested = (BOOLEAN)!EFI_ERROR (Status);
        if (Requested) {
          continue;
        }
      }
    }

    MicroSecondDelay (GSC_SHORT_WAIT_US);
  } while (!GscTimerExpired (&Timer));

  return EFI_ERROR (Status) ? Status : EFI_NOT_READY;
}

STATIC
EFI_STATUS
EFIAPI
GscSubmitCommand (
  IN UINT32      InputParameterBlockSize,
  IN UINT8       *InputParameterBlock,
  IN OUT UINT32  *OutputParameterBlockSize,
  IN UINT8       *OutputParameterBlock
  )
{
  EFI_STATUS  Status;

  if ((InputParameterBlock == NULL) || (OutputParameterBlock == NULL) ||
      (OutputParameterBlockSize == NULL) || (InputParameterBlockSize == 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (!mTpmReady) {
    Status = GscRequestUseTpm ();
  } else {
    if (mLink == TPM_FIFO_LINK_SPI) {
      //
      // CR50 may sleep after about a second idle. The performance counter
      // can wrap during a long idle, so wake the chip for every command.
      //
      GscSpiWaitReady ();
      GscSpiWake ();
    }

    Status = GscClaimLocality ();
  }

  if (!EFI_ERROR (Status)) {
    Status = GscSend (InputParameterBlock, InputParameterBlockSize);
  }

  if (!EFI_ERROR (Status)) {
    Status = GscReceive (OutputParameterBlock, OutputParameterBlockSize);
  }

  if (EFI_ERROR (Status) && (Status != EFI_UNSUPPORTED)) {
    DEBUG ((
      DEBUG_ERROR,
      "GSC: command 0x%x failed: %r\n",
      (InputParameterBlockSize >= 10) ? (UINT32)((InputParameterBlock[8] << 8) | InputParameterBlock[9]) : 0,
      Status
      ));
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
GscRequestUseTpm (
  VOID
  )
{
  EFI_STATUS  Status;
  UINT32      DidVid;
  UINTN       Try;

  if (mTpmReady) {
    return EFI_SUCCESS;
  }

  //
  // Firmware measurement runs only when coreboot already measured and the
  // setup option is on. Claiming the TPM otherwise adds boot time and can
  // stall on a TPM the OS has not configured.
  //
  if (!Tpm2MeasuredBootSupported ()) {
    DEBUG ((DEBUG_INFO, "GSC: coreboot measured boot inactive\n"));
    return EFI_UNSUPPORTED;
  }

  if (!Tpm2MeasuredBootEnabled ()) {
    DEBUG ((DEBUG_INFO, "GSC: measured boot disabled\n"));
    return EFI_UNSUPPORTED;
  }

  Status = GscFindController ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (mLink == TPM_FIFO_LINK_SPI) {
    GscSpiWake ();
  }

  DidVid = 0;
  Status = EFI_NOT_FOUND;
  for (Try = 0; Try < 20; Try++) {
    UINT8  Raw[4];

    if (!EFI_ERROR (GscRegRead (TPM_REG_DID_VID, Raw, sizeof (Raw)))) {
      DidVid = (UINT32)Raw[0] | ((UINT32)Raw[1] << 8) |
               ((UINT32)Raw[2] << 16) | ((UINT32)Raw[3] << 24);
      if ((DidVid == CR50_DID_VID) || (DidVid == TI50_DT_DID_VID) || (DidVid == TI50_OT_DID_VID)) {
        Status = EFI_SUCCESS;
        break;
      }
    }

    MicroSecondDelay (10 * 1000);
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "GSC: DID:VID %08x not a Google TPM\n", DidVid));
    return Status;
  }

  Status = GscClaimLocality ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "GSC: locality claim failed %r\n", Status));
    return Status;
  }

  if ((mExitBootEvent == NULL) && (gBS != NULL)) {
    //
    // Tcg2Dxe calls Tpm2RequestUseTpm() before it registers
    // OnExitBootServices, and both used TPL_NOTIFY. Same-TPL callbacks
    // run in registration order, so a TPL_NOTIFY release ran first and
    // Tcg2Dxe then claimed locality 0 again. TPL_CALLBACK runs after
    // every TPL_NOTIFY callback, which leaves the release last.
    //
    gBS->CreateEventEx (
           EVT_NOTIFY_SIGNAL,
           TPL_CALLBACK,
           GscOnExitBootServices,
           NULL,
           &gEfiEventExitBootServicesGuid,
           &mExitBootEvent
           );
  }

  mTpmReady = TRUE;
  DEBUG ((
    DEBUG_INFO,
    "GSC: TPM %08x %a ctrl %u mmio 0x%lx device 0x%x ready %u 0x%x/0x%x\n",
    DidVid,
    (mLink == TPM_FIFO_LINK_SPI) ? "SPI" : "I2C",
    mCtrl,
    (UINT64)mMmio,
    mDevice,
    mReadyKind,
    (mLink == TPM_FIFO_LINK_SPI) ? mCsAssert : mReadyAddr,
    (mLink == TPM_FIFO_LINK_SPI) ? mCsDeassert : mReadyMask
    ));
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
Tpm2InstanceLibGscConstructor (
  VOID
  )
{
  EFI_STATUS  Status;

  Status = Tpm2RegisterTpm2DeviceLib (&mGscDevice);
  if ((Status == EFI_SUCCESS) || (Status == EFI_UNSUPPORTED)) {
    //
    // Unsupported means the platform GUID is not the dTPM instance yet.
    //
    return EFI_SUCCESS;
  }

  return Status;
}
