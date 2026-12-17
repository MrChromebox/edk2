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
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/BlParseLib.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Guid/TcgEventHob.h>

#define CBMEM_ID_TPM2_TCG_LOG     0x54504d32
#define COREBOOT_TPM2_LOG_MAGIC   0x32544243
#define COREBOOT_TPM2_LOG_DATA_MAX  50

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
  Turn one coreboot log entry into the TCG_PCR_EVENT2 layout Tcg2Dxe expects.
**/
STATIC
VOID
PublishTpm2LogEntry (
  IN CONST UINT8  *Entry,
  IN UINT32       EntrySize,
  IN UINT16       DigestSize
  )
{
  UINT32  DigestCount;
  UINT16  Alg;
  UINT32  EventSize;
  UINT32  HobSize;
  UINT32  DataOffset;
  UINT8   Hob[8 + 4 + 2 + SHA256_DIGEST_SIZE + 4 + COREBOOT_TPM2_LOG_DATA_MAX];
  UINT8   *Cursor;
  VOID    *HobData;

  DigestCount = ReadU32 (Entry + 8);
  Alg         = ReadU16 (Entry + 12);
  if ((DigestCount != 1) || (Alg != TPM_ALG_SHA256) || (DigestSize != SHA256_DIGEST_SIZE)) {
    return;
  }

  DataOffset = 14 + DigestSize;
  if ((DataOffset + sizeof (UINT32)) > EntrySize) {
    return;
  }

  EventSize = ReadU32 (Entry + DataOffset);
  if ((EventSize > COREBOOT_TPM2_LOG_DATA_MAX) ||
      ((DataOffset + sizeof (UINT32) + EventSize) > EntrySize))
  {
    return;
  }

  Cursor = Hob;
  CopyMem (Cursor, Entry, 8);
  Cursor += 8;
  WriteUnaligned32 ((UINT32 *)Cursor, 1);
  Cursor += sizeof (UINT32);
  WriteUnaligned16 ((UINT16 *)Cursor, TPM_ALG_SHA256);
  Cursor += sizeof (UINT16);
  CopyMem (Cursor, Entry + 14, DigestSize);
  Cursor += DigestSize;
  WriteUnaligned32 ((UINT32 *)Cursor, EventSize);
  Cursor += sizeof (UINT32);
  CopyMem (Cursor, Entry + DataOffset + sizeof (UINT32), EventSize);
  Cursor  += EventSize;

  HobSize = (UINT32)(Cursor - Hob);
  HobData = BuildGuidHob (&gTcgEvent2EntryHobGuid, HobSize);
  if (HobData == NULL) {
    return;
  }

  CopyMem (HobData, Hob, HobSize);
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
  UINT16                    DigestSize;
  UINT16                    Index;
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

  DigestSize     = ReadU16 (Base + 62);
  VendorInfoSize = Base[Offset];
  if ((VendorInfoSize < sizeof (Vendor)) || ((Offset + 1 + VendorInfoSize) > TableSize)) {
    return;
  }

  CopyMem (&Vendor, Base + Offset + 1, sizeof (Vendor));
  if (Vendor.Magic != COREBOOT_TPM2_LOG_MAGIC) {
    return;
  }

  if ((Vendor.EntrySize == 0) || (Vendor.NumEntries > 128)) {
    return;
  }

  Offset = Offset + 1 + VendorInfoSize;
  for (Index = 0; Index < Vendor.NumEntries; Index++) {
    if ((Offset + Vendor.EntrySize) > TableSize) {
      break;
    }

    if (Vendor.EntrySize < (UINT32)(14 + DigestSize + sizeof (UINT32))) {
      break;
    }

    PublishTpm2LogEntry (Base + Offset, Vendor.EntrySize, DigestSize);
    Offset += Vendor.EntrySize;
  }

  DEBUG ((DEBUG_INFO, "TPM: published coreboot log entries (%u)\n", Index));
}
