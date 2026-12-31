/** @file
  Publish coreboot's TPM 2.0 measurements as TCG event HOBs.

  coreboot stores the log in CBMEM (id "TPM2") as a TCG Spec ID header plus
  fixed-size entries and a "CBT2" vendor trailer. Tcg2Dxe replays
  gTcgEvent2EntryHobGuid HOBs into the log it serves to the OS. Each entry's
  digest is copied unchanged, because that is the digest coreboot extended.

  Copyright (c) 2026, MrChromebox.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <IndustryStandard/Tpm20.h>
#include <IndustryStandard/UefiTcgPlatform.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/BlParseLib.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Guid/AcpiBoardInfoGuid.h>
#include <Guid/Tpm2MeasuredBoot.h>
#include <Guid/TpmFifoHob.h>
#include <Guid/TcgEventHob.h>

#define CBMEM_ID_TPM2_TCG_LOG          0x54504d32
#define COREBOOT_TPM2_LOG_MAGIC        0x32544243
#define COREBOOT_TPM2_LOG_DATA_MAX     50
#define COREBOOT_TPM2_LOG_DIGEST_OFF   14
//
// PCR, type, digest count, alg, data_length, and the 50-byte event field.
// The digest slot sits between the algorithm id and data_length. coreboot
// pads that slot to SHA-512 so one record layout covers every hash.
//
#define COREBOOT_TPM2_LOG_ENTRY_FIXED  (COREBOOT_TPM2_LOG_DIGEST_OFF + sizeof (UINT32) + COREBOOT_TPM2_LOG_DATA_MAX)

#pragma pack(1)
typedef struct {
  UINT8     Reserved;
  UINT8     VersionMajor;
  UINT8     VersionMinor;
  UINT32    Magic;
  UINT16    MaxEntries;
  UINT16    NumEntries;
  UINT32    EntrySize;
} COREBOOT_TPM2_LOG_VENDOR;
#pragma pack()

STATIC
UINT32
ReadU32 (
  IN CONST UINT8  *Ptr
  )
{
  UINT32  Value;

  CopyMem (&Value, Ptr, sizeof (Value));
  return Value;
}

STATIC
UINT16
ReadU16 (
  IN CONST UINT8  *Ptr
  )
{
  UINT16  Value;

  CopyMem (&Value, Ptr, sizeof (Value));
  return Value;
}

/**
  Return the digest size for a TPM hash algorithm, or 0 if unsupported.
**/
STATIC
UINT16
DigestSizeForAlg (
  IN UINT16  Alg
  )
{
  switch (Alg) {
    case TPM_ALG_SHA1:
      return SHA1_DIGEST_SIZE;
    case TPM_ALG_SHA256:
      return SHA256_DIGEST_SIZE;
    case TPM_ALG_SHA384:
      return SHA384_DIGEST_SIZE;
    case TPM_ALG_SHA512:
      return SHA512_DIGEST_SIZE;
    default:
      return 0;
  }
}

/**
  Parse one coreboot log entry and locate its digest and event data.

  @retval TRUE   The entry layout is usable.
  @retval FALSE  The entry cannot be replayed.
**/
STATIC
BOOLEAN
ParseTpm2LogEntry (
  IN  CONST UINT8  *Entry,
  IN  UINT32       EntrySize,
  IN  UINT16       DigestSize,
  OUT UINT16       *Alg,
  OUT UINT32       *EventSize,
  OUT UINT32       *DataOffset
  )
{
  UINT32  DigestCount;
  UINT16  AlgDigestSize;
  UINT32  DigestSlotWidth;

  DigestCount   = ReadU32 (Entry + 8);
  *Alg          = ReadU16 (Entry + 12);
  AlgDigestSize = DigestSizeForAlg (*Alg);
  if ((DigestCount != 1) || (AlgDigestSize == 0) || (DigestSize != AlgDigestSize)) {
    return FALSE;
  }

  if (EntrySize < (COREBOOT_TPM2_LOG_ENTRY_FIXED + DigestSize)) {
    return FALSE;
  }

  DigestSlotWidth = EntrySize - COREBOOT_TPM2_LOG_ENTRY_FIXED;
  if ((DigestSlotWidth < DigestSize) || (DigestSlotWidth > SHA512_DIGEST_SIZE)) {
    return FALSE;
  }

  *DataOffset = COREBOOT_TPM2_LOG_DIGEST_OFF + DigestSlotWidth;
  if ((*DataOffset + sizeof (UINT32)) > EntrySize) {
    return FALSE;
  }

  *EventSize = ReadU32 (Entry + *DataOffset);
  if ((*EventSize > COREBOOT_TPM2_LOG_DATA_MAX) ||
      ((*DataOffset + sizeof (UINT32) + *EventSize) > EntrySize))
  {
    return FALSE;
  }

  return TRUE;
}

/**
  Turn one coreboot log entry into the TCG_PCR_EVENT2 layout Tcg2Dxe expects.

  @retval TRUE   The entry was published.
  @retval FALSE  The entry was skipped.
**/
STATIC
BOOLEAN
PublishTpm2LogEntry (
  IN CONST UINT8  *Entry,
  IN UINT32       EntrySize,
  IN UINT16       DigestSize
  )
{
  UINT16  Alg;
  UINT32  EventSize;
  UINT32  HobSize;
  UINT32  DataOffset;
  UINT8   Hob[8 + 4 + 2 + SHA512_DIGEST_SIZE + 4 + COREBOOT_TPM2_LOG_DATA_MAX];
  UINT8   *Cursor;
  VOID    *HobData;

  if (!ParseTpm2LogEntry (Entry, EntrySize, DigestSize, &Alg, &EventSize, &DataOffset)) {
    return FALSE;
  }

  Cursor = Hob;
  CopyMem (Cursor, Entry, 8);
  Cursor += 8;
  WriteUnaligned32 ((UINT32 *)Cursor, 1);
  Cursor += sizeof (UINT32);
  WriteUnaligned16 ((UINT16 *)Cursor, Alg);
  Cursor += sizeof (UINT16);
  CopyMem (Cursor, Entry + COREBOOT_TPM2_LOG_DIGEST_OFF, DigestSize);
  Cursor += DigestSize;
  WriteUnaligned32 ((UINT32 *)Cursor, EventSize);
  Cursor += sizeof (UINT32);
  CopyMem (Cursor, Entry + DataOffset + sizeof (UINT32), EventSize);
  Cursor  += EventSize;

  HobSize = (UINT32)(Cursor - Hob);
  HobData = BuildGuidHob (&gTcgEvent2EntryHobGuid, HobSize);
  if (HobData == NULL) {
    return FALSE;
  }

  CopyMem (HobData, Hob, HobSize);
  return TRUE;
}

/**
  Find the coreboot TPM 2.0 log and publish one HOB per measurement.

  Tcg2Dxe writes its own Spec ID event, so the header is not republished.
**/
VOID
EFIAPI
BuildCorebootTpm2EventHobs (
  VOID
  )
{
  VOID                      *Table;
  UINT32                    TableSize;
  CONST UINT8               *Base;
  UINT32                    NumAlg;
  UINT32                    Offset;
  UINT8                     VendorInfoSize;
  UINT16                    Alg;
  UINT16                    DigestSize;
  UINT16                    Index;
  UINT16                    Published;
  UINT16                    EntryAlg;
  UINT16                    *CorebootAlg;
  UINT32                    EventSize;
  UINT32                    DataOffset;
  UINT32                    EntryOffset;
  COREBOOT_TPM2_LOG_VENDOR  Vendor;

  if (EFI_ERROR (ParseCbMemTable (CBMEM_ID_TPM2_TCG_LOG, &Table, &TableSize))) {
    return;
  }

  Base = (CONST UINT8 *)Table;
  if ((TableSize < 80) || (CompareMem (Base + 32, "Spec ID Event03", 16) != 0)) {
    return;
  }

  NumAlg = ReadU32 (Base + 56);
  if ((NumAlg == 0) || (NumAlg > 4)) {
    return;
  }

  Offset = 60 + (NumAlg * 4);
  if (Offset >= TableSize) {
    return;
  }

  Alg            = ReadU16 (Base + 60);
  DigestSize     = ReadU16 (Base + 62);
  VendorInfoSize = Base[Offset];
  if ((VendorInfoSize < sizeof (Vendor)) || ((Offset + 1 + VendorInfoSize) > TableSize)) {
    return;
  }

  CopyMem (&Vendor, Base + Offset + 1, sizeof (Vendor));
  if (Vendor.Magic != COREBOOT_TPM2_LOG_MAGIC) {
    return;
  }

  if ((DigestSizeForAlg (Alg) == 0) || (DigestSize != DigestSizeForAlg (Alg))) {
    DEBUG ((DEBUG_WARN, "TPM: coreboot log digest size %u does not match alg 0x%x\n", DigestSize, Alg));
    return;
  }

  if ((Vendor.EntrySize == 0) || (Vendor.NumEntries > 128)) {
    return;
  }

  if ((Vendor.EntrySize < (COREBOOT_TPM2_LOG_ENTRY_FIXED + DigestSize)) ||
      ((Vendor.EntrySize - COREBOOT_TPM2_LOG_ENTRY_FIXED) > SHA512_DIGEST_SIZE))
  {
    return;
  }

  EntryOffset = Offset + 1 + VendorInfoSize;
  Offset      = EntryOffset;

  //
  // Replay is all-or-nothing. A skipped entry would leave the EFI log short
  // of the PCRs coreboot already extended, while the algorithm HOB would
  // still enable the Measured Boot checkbox and firmware measurement.
  //
  for (Index = 0; Index < Vendor.NumEntries; Index++) {
    if ((Offset + Vendor.EntrySize) > TableSize) {
      break;
    }

    if (!ParseTpm2LogEntry (Base + Offset, Vendor.EntrySize, DigestSize, &EntryAlg, &EventSize, &DataOffset)) {
      break;
    }

    Offset += Vendor.EntrySize;
  }

  if (Index != Vendor.NumEntries) {
    DEBUG ((
      DEBUG_WARN,
      "TPM: coreboot log entry %u of %u is unusable; measured boot disabled\n",
      Index,
      Vendor.NumEntries
      ));
    return;
  }

  Offset    = EntryOffset;
  Published = 0;
  for (Index = 0; Index < Vendor.NumEntries; Index++) {
    if (!PublishTpm2LogEntry (Base + Offset, Vendor.EntrySize, DigestSize)) {
      DEBUG ((
        DEBUG_WARN,
        "TPM: failed to publish coreboot log entry %u of %u; measured boot disabled\n",
        Index,
        Vendor.NumEntries
        ));
      return;
    }

    Published++;
    Offset += Vendor.EntrySize;
  }

  //
  // A complete Spec ID + CBT2 replay means coreboot measured boot ran this
  // boot. DXE uses this HOB to decide whether the Measured Boot checkbox
  // applies, and Tcg2Dxe uses the stored algorithm so the EFI log stays
  // agile-consistent.
  //
  CorebootAlg = BuildGuidHob (&gUefiPayloadCorebootMeasuredBootGuid, sizeof (UINT16));
  if (CorebootAlg == NULL) {
    DEBUG ((DEBUG_WARN, "TPM: failed to publish coreboot measured boot HOB\n"));
    return;
  }

  *CorebootAlg = Alg;
  DEBUG ((DEBUG_INFO, "TPM: coreboot measured boot log present (alg 0x%x)\n", Alg));
  DEBUG ((DEBUG_INFO, "TPM: published coreboot log entries (%u of %u)\n", Published, Vendor.NumEntries));
}

/**
  Return TRUE if this boot has a TPM 2.0 that coreboot already started.
**/
STATIC
BOOLEAN
Tpm2StartedByCoreboot (
  VOID
  )
{
  EFI_HOB_GUID_TYPE  *GuidHob;
  ACPI_BOARD_INFO    *AcpiBoardInfo;

  if ((GetFirstGuidHob (&gUefiPayloadTpmFifoHobGuid) != NULL) ||
      (GetFirstGuidHob (&gUefiPayloadCorebootMeasuredBootGuid) != NULL))
  {
    return TRUE;
  }

  GuidHob = GetFirstGuidHob (&gUefiAcpiBoardInfoGuid);
  if (GuidHob == NULL) {
    return FALSE;
  }

  AcpiBoardInfo = (ACPI_BOARD_INFO *)GET_GUID_HOB_DATA (GuidHob);
  return (BOOLEAN)((AcpiBoardInfo->TPM20Present != 0) &&
                   (AcpiBoardInfo->TPM12Present == 0));
}

/**
  Publish the locality coreboot used for TPM2_Startup.

  Tcg2Dxe logs the TCG StartupLocality event only when this HOB exists.
  coreboot starts and uses the TPM at locality 0.
**/
VOID
EFIAPI
BuildTpm2StartupLocalityHob (
  VOID
  )
{
  UINT8  *Locality;

  if (!Tpm2StartedByCoreboot ()) {
    return;
  }

  if (GetFirstGuidHob (&gTpm2StartupLocalityHobGuid) != NULL) {
    return;
  }

  Locality = BuildGuidHob (&gTpm2StartupLocalityHobGuid, sizeof (UINT8));
  if (Locality == NULL) {
    DEBUG ((DEBUG_WARN, "TPM: failed to publish startup locality HOB\n"));
    return;
  }

  *Locality = LOCALITY_0_INDICATOR;
  DEBUG ((DEBUG_INFO, "TPM: startup locality %u\n", *Locality));
}
