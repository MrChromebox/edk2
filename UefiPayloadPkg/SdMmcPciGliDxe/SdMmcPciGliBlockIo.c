/** @file
  BlockIo Protocol Implementation

  Copyright (c) 2025, Matt DeVillier. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include "SdMmcPciGliDxe.h"

//
// SDHCI BLOCK_COUNT is 16 bits. 65536 wraps to 0.
//
#define SDHCI_MAX_BLOCK_COUNT  65535

/**
  Transfer one or more blocks, splitting at the SDHCI block-count limit.

  @param[in]     Device      Device context
  @param[in]     Lba         Starting logical block address
  @param[in]     BlockCount  Number of blocks to transfer
  @param[in,out] Buffer      Data buffer
  @param[in]     IsRead      TRUE to read, FALSE to write

  @retval EFI_SUCCESS       Transfer completed
  @retval other             Transfer failed
**/
STATIC
EFI_STATUS
TransferBlocks (
  IN     SD_MMC_GLI_DEVICE  *Device,
  IN     EFI_LBA           Lba,
  IN     UINT32            BlockCount,
  IN OUT VOID              *Buffer,
  IN     BOOLEAN           IsRead
  )
{
  EFI_STATUS  Status;
  UINT32      Response[4];
  UINT32      ChunkCount;
  UINT32      CmdArg;
  UINT32      Cmd;
  UINT8       *BufferPtr;

  BufferPtr = (UINT8 *)Buffer;

  while (BlockCount > 0) {
    ChunkCount = (BlockCount > SDHCI_MAX_BLOCK_COUNT) ? SDHCI_MAX_BLOCK_COUNT : BlockCount;

    if (Device->HighCapacity) {
      CmdArg = (UINT32)Lba;
    } else {
      CmdArg = (UINT32)(Lba * Device->BlockSize);
    }

    if (ChunkCount == 1) {
      Cmd = IsRead ? MMC_CMD_READ_SINGLE_BLOCK : MMC_CMD_WRITE_SINGLE_BLOCK;
    } else {
      Cmd = IsRead ? MMC_CMD_READ_MULTIPLE_BLOCK : MMC_CMD_WRITE_MULTIPLE_BLOCK;
    }

    Status = SdhciSendCommand (
               Device,
               Cmd,
               CmdArg,
               MMC_RSP_R1,
               Response,
               BufferPtr,
               Device->BlockSize,
               ChunkCount,
               IsRead
               );
    if (EFI_ERROR (Status)) {
      return Status;
    }

    Lba        += ChunkCount;
    BufferPtr  += (UINTN)ChunkCount * Device->BlockSize;
    BlockCount -= ChunkCount;
  }

  return EFI_SUCCESS;
}

/**
  Reset the block device.

  @param[in] This                 Pointer to the BLOCK_IO_PROTOCOL instance.
  @param[in] ExtendedVerification Indicates extended verification is requested.

  @retval EFI_SUCCESS             The device was reset.
  @retval EFI_DEVICE_ERROR        The device is not functioning correctly.

**/
EFI_STATUS
EFIAPI
SdMmcGliBlockIoReset (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  SD_MMC_GLI_DEVICE  *Device;
  EFI_STATUS         Status;

  Device = SD_MMC_GLI_DEVICE_FROM_BLOCK_IO (This);

  DEBUG ((DEBUG_INFO, "SdMmcPciGli: BlockIoReset\n"));

  //
  // Check media presence for removable media
  //
  Status = SdMmcPciGliDetectMedia (Device);
  if ((Status == EFI_NO_MEDIA) || (Status == EFI_MEDIA_CHANGED)) {
    DEBUG ((DEBUG_INFO, "SdMmcPciGli: Reset: media not ready (%r)\n", Status));
    return EFI_SUCCESS;  // Reset succeeded, but no media or media just changed
  }

  //
  // RESET_ALL clears clock, DMA mode, timeout, and vendor state. Re-init
  // the host and card so later transfers still work.
  //
  Status = SdhciInit (Device);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Reset: SdhciInit failed: %r\n", Status));
    return EFI_DEVICE_ERROR;
  }

  if (Device->IsEMMC) {
    Status = MmcStartup (Device);
  } else {
    Status = SdStartup (Device);
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Reset: card init failed: %r\n", Status));
    Device->BlockIoMedia.MediaPresent = FALSE;
    Device->TotalBlocks               = 0;
    Device->BlockIoMedia.LastBlock    = 0;
    if (!Device->IsEMMC) {
      Device->MediaInitFailed = TRUE;
    }

    return EFI_DEVICE_ERROR;
  }

  Device->MediaInitFailed           = FALSE;
  Device->BlockIoMedia.MediaPresent = TRUE;
  Device->BlockIoMedia.BlockSize    = Device->BlockSize;
  Device->BlockIoMedia.LastBlock    = (Device->TotalBlocks > 0) ? (Device->TotalBlocks - 1) : 0;
  return EFI_SUCCESS;
}

/**
  Read blocks from the block device.

  @param[in]  This       Pointer to the BLOCK_IO_PROTOCOL instance.
  @param[in]  MediaId    Media ID that the read request is for.
  @param[in]  Lba        The starting logical block address to read from.
  @param[in]  BufferSize The size of the buffer in bytes.
  @param[out] Buffer     Pointer to the destination buffer.

  @retval EFI_SUCCESS           The data was read correctly.
  @retval EFI_DEVICE_ERROR      The device reported an error.
  @retval EFI_NO_MEDIA          There is no media in the device.
  @retval EFI_MEDIA_CHANGED     The MediaId is not for the current media.
  @retval EFI_BAD_BUFFER_SIZE   The buffer size is not a multiple of the block size.
  @retval EFI_INVALID_PARAMETER The read request contains LBAs that are not valid.

**/
EFI_STATUS
EFIAPI
SdMmcGliBlockIoReadBlocks (
  IN  EFI_BLOCK_IO_PROTOCOL  *This,
  IN  UINT32                 MediaId,
  IN  EFI_LBA                Lba,
  IN  UINTN                  BufferSize,
  OUT VOID                   *Buffer
  )
{
  SD_MMC_GLI_DEVICE  *Device;
  EFI_STATUS        Status;
  UINT32            BlockCount;

  Device = SD_MMC_GLI_DEVICE_FROM_BLOCK_IO (This);

  DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: ReadBlocks LBA=%ld, BufferSize=%d\n", Lba, BufferSize));

  //
  // Check media presence (for removable media like SD cards)
  //
  Status = SdMmcPciGliDetectMedia (Device);
  if (Status == EFI_MEDIA_CHANGED) {
    return EFI_MEDIA_CHANGED;
  }
  if (Status == EFI_NO_MEDIA) {
    return EFI_NO_MEDIA;
  }

  //
  // Validate MediaId
  //
  if (MediaId != Device->BlockIoMedia.MediaId) {
    return EFI_MEDIA_CHANGED;
  }

  //
  // Validate parameters
  //
  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (BufferSize == 0) {
    return EFI_SUCCESS;
  }

  if ((Device->BlockIoMedia.IoAlign > 0) &&
      (((UINTN)Buffer & (Device->BlockIoMedia.IoAlign - 1)) != 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (BufferSize % Device->BlockSize != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }

  if (Lba + (BufferSize / Device->BlockSize) > Device->TotalBlocks) {
    return EFI_INVALID_PARAMETER;
  }

  BlockCount = BufferSize / Device->BlockSize;

  // Only log large transfers to reduce serial output overhead
  if (BlockCount > 8) {
    DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: ReadBlocks LBA=%ld Count=%d Size=%d\n",
            Lba, BlockCount, BufferSize));
  }

  Status = TransferBlocks (Device, Lba, BlockCount, Buffer, TRUE);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Read failed: %r\n", Status));
    return EFI_DEVICE_ERROR;
  }

  DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: Read successful, returning to caller\n"));
  return EFI_SUCCESS;
}

/**
  Write blocks to the block device.

  @param[in] This       Pointer to the BLOCK_IO_PROTOCOL instance.
  @param[in] MediaId    Media ID that the write request is for.
  @param[in] Lba        The starting logical block address to write to.
  @param[in] BufferSize The size of the buffer in bytes.
  @param[in] Buffer     Pointer to the source buffer.

  @retval EFI_SUCCESS           The data was written correctly.
  @retval EFI_DEVICE_ERROR      The device reported an error.
  @retval EFI_NO_MEDIA          There is no media in the device.
  @retval EFI_MEDIA_CHANGED     The MediaId is not for the current media.
  @retval EFI_BAD_BUFFER_SIZE   The buffer size is not a multiple of the block size.
  @retval EFI_INVALID_PARAMETER The write request contains LBAs that are not valid.
  @retval EFI_WRITE_PROTECTED   The device cannot be written to.

**/
EFI_STATUS
EFIAPI
SdMmcGliBlockIoWriteBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  SD_MMC_GLI_DEVICE  *Device;
  EFI_STATUS        Status;
  UINT32            BlockCount;

  Device = SD_MMC_GLI_DEVICE_FROM_BLOCK_IO (This);

  //
  // Check media presence (for removable media like SD cards)
  //
  Status = SdMmcPciGliDetectMedia (Device);
  if (Status == EFI_MEDIA_CHANGED) {
    return EFI_MEDIA_CHANGED;
  }
  if (Status == EFI_NO_MEDIA) {
    return EFI_NO_MEDIA;
  }

  //
  // Validate MediaId
  //
  if (MediaId != Device->BlockIoMedia.MediaId) {
    return EFI_MEDIA_CHANGED;
  }

  //
  // Validate parameters
  //
  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (BufferSize == 0) {
    return EFI_SUCCESS;
  }

  if ((Device->BlockIoMedia.IoAlign > 0) &&
      (((UINTN)Buffer & (Device->BlockIoMedia.IoAlign - 1)) != 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (BufferSize % Device->BlockSize != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }

  if (Lba + (BufferSize / Device->BlockSize) > Device->TotalBlocks) {
    return EFI_INVALID_PARAMETER;
  }

  BlockCount = BufferSize / Device->BlockSize;

  // Only log large transfers to reduce serial output overhead
  if (BlockCount > 8) {
    DEBUG ((DEBUG_VERBOSE, "SdMmcPciGli: WriteBlocks LBA=%ld Count=%d Size=%d\n",
            Lba, BlockCount, BufferSize));
  }

  Status = TransferBlocks (Device, Lba, BlockCount, Buffer, FALSE);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SdMmcPciGli: Write failed: %r\n", Status));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

/**
  Flush the block device.

  @param[in] This Pointer to the BLOCK_IO_PROTOCOL instance.

  @retval EFI_SUCCESS      All outstanding data was written to the device.
  @retval EFI_DEVICE_ERROR The device reported an error.
  @retval EFI_NO_MEDIA     There is no media in the device.

**/
EFI_STATUS
EFIAPI
SdMmcGliBlockIoFlushBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This
  )
{
  //
  // eMMC doesn't have a flush command, data is written immediately
  //
  return EFI_SUCCESS;
}
