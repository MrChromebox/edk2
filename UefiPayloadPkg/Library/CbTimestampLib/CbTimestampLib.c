/** @file
  Write UefiPayload events into the coreboot timestamp table.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <PiPei.h>
#include <Coreboot.h>
#include <Guid/CbCorebootTableHob.h>

#include <Library/BaseLib.h>
#include <Library/CbTimestampLib.h>
#include <Library/HobLib.h>
#include <Library/PcdLib.h>

#pragma pack(1)
typedef struct {
  UINT32    EntryId;
  INT64     EntryStamp;
} CB_TIMESTAMP_ENTRY;

typedef struct {
  UINT64    BaseTime;
  UINT16    MaxEntries;
  UINT16    TickFreqMhz;
  UINT32    NumEntries;
} CB_TIMESTAMP_TABLE;
#pragma pack()

#if defined (MDE_CPU_IA32) || defined (MDE_CPU_X64)

/**
  Return TRUE if Header looks like a coreboot table.

  @param  Header  Candidate coreboot table header.

  @retval TRUE   Signature and entry count are usable.
  @retval FALSE  Header is missing or not a coreboot table.
**/
STATIC
BOOLEAN
CbTimestampHeaderValid (
  IN struct cb_header  *Header
  )
{
  if ((Header == NULL) ||
      (Header->signature != CB_HEADER_SIGNATURE) ||
      (Header->table_entries == 0))
  {
    return FALSE;
  }

  return TRUE;
}

/**
  Follow CB_TAG_FORWARD when the low-memory table is only a stub.

  @param  Header  Coreboot table header.

  @return Forwarded table if present and valid, otherwise Header.
**/
STATIC
struct cb_header *
CbTimestampFollowForward (
  IN struct cb_header  *Header
  )
{
  struct cb_record  *Record;
  struct cb_header  *Forwarded;
  UINT8             *TmpPtr;
  UINTN             Idx;

  TmpPtr = (UINT8 *)Header + Header->header_bytes;
  for (Idx = 0; Idx < Header->table_entries; Idx++) {
    Record = (struct cb_record *)TmpPtr;
    if (Record->size < sizeof (*Record)) {
      break;
    }

    if (Record->tag == CB_TAG_FORWARD) {
      Forwarded = (struct cb_header *)(UINTN)((struct cb_forward *)Record)->forward;
      if (CbTimestampHeaderValid (Forwarded)) {
        return Forwarded;
      }

      break;
    }

    TmpPtr += Record->size;
  }

  return Header;
}

/**
  Locate the coreboot table from the handoff HOB.

  @return Pointer to the coreboot table, or NULL if the HOB is absent.
**/
STATIC
struct cb_header *
CbTimestampHeaderFromHob (
  VOID
  )
{
  CB_COREBOOT_TABLE_HOB  *TableHob;
  struct cb_header       *Header;
  VOID                   *GuidHob;
  VOID                   *HobList;

  HobList = GetHobList ();
  if (HobList == NULL) {
    return NULL;
  }

  GuidHob = GetFirstGuidHob (&gUefiPayloadCbTableHobGuid);
  if ((GuidHob == NULL) ||
      (GET_GUID_HOB_DATA_SIZE (GuidHob) < sizeof (*TableHob)))
  {
    return NULL;
  }

  TableHob = (CB_COREBOOT_TABLE_HOB *)GET_GUID_HOB_DATA (GuidHob);
  if ((TableHob->Address == 0) || (TableHob->Address > MAX_UINTN)) {
    return NULL;
  }

  Header = (struct cb_header *)(UINTN)TableHob->Address;
  if (!CbTimestampHeaderValid (Header)) {
    return NULL;
  }

  if ((TableHob->Size != 0) &&
      (TableHob->Size < (Header->header_bytes + Header->table_bytes)))
  {
    return NULL;
  }

  return CbTimestampFollowForward (Header);
}

/**
  Locate the coreboot table.

  Prefer the HOB published by PayloadEntry. PcdBootloaderParameter is
  PatchableInModule, so a DXE driver that never parsed the coreboot table
  still sees the default value 0. Fall back to the PCD, then the same
  low-memory scan and CB_TAG_FORWARD walk used by CbParseLib.

  @return Pointer to the coreboot table, or NULL if it is not present.
**/
STATIC
struct cb_header *
CbTimestampCorebootHeader (
  VOID
  )
{
  struct cb_header  *Header;
  UINTN             Idx;

  Header = CbTimestampHeaderFromHob ();
  if (Header != NULL) {
    return Header;
  }

  Header = (struct cb_header *)(UINTN)PcdGet64 (PcdBootloaderParameter);
  if (CbTimestampHeaderValid (Header)) {
    return CbTimestampFollowForward (Header);
  }

  //
  // Find the coreboot table in memory range 0 ~ 4KB. Start at 0x10 so a
  // NULL pointer is not dereferenced.
  //
  for (Idx = 16; Idx < 4096; Idx += 16) {
    Header = (struct cb_header *)Idx;
    if (Header->signature == CB_HEADER_SIGNATURE) {
      if (CbTimestampHeaderValid (Header)) {
        return CbTimestampFollowForward (Header);
      }

      break;
    }
  }

  return NULL;
}

/**
  Locate the coreboot timestamp table in CBMEM.

  @return Pointer to the table, or NULL if it is not present.
**/
STATIC
CB_TIMESTAMP_TABLE *
CbTimestampTable (
  VOID
  )
{
  struct cb_header     *Header;
  struct cb_record     *Record;
  struct cb_cbmem_ref  *CbMemRef;
  UINT8                *TmpPtr;
  UINTN                Idx;

  Header = CbTimestampCorebootHeader ();
  if (Header == NULL) {
    return NULL;
  }

  TmpPtr = (UINT8 *)Header + Header->header_bytes;
  for (Idx = 0; Idx < Header->table_entries; Idx++) {
    Record = (struct cb_record *)TmpPtr;
    if (Record->tag == CB_TAG_TIMESTAMPS) {
      CbMemRef = (struct cb_cbmem_ref *)TmpPtr;
      if ((CbMemRef->cbmem_addr == 0) || (CbMemRef->cbmem_addr > MAX_UINTN)) {
        return NULL;
      }

      return (CB_TIMESTAMP_TABLE *)(UINTN)CbMemRef->cbmem_addr;
    }

    if (Record->size < sizeof (*Record)) {
      return NULL;
    }

    TmpPtr += Record->size;
  }

  return NULL;
}

/**
  Return the current timestamp as ticks since the table base.

  @param  Table  Timestamp table.

  @return Tick delta from BaseTime, or 0 if the clock is behind the base.
**/
STATIC
INT64
CbTimestampNow (
  IN CB_TIMESTAMP_TABLE  *Table
  )
{
  UINT64  Now;

  Now = AsmReadTsc ();
  if (Now < Table->BaseTime) {
    return 0;
  }

  return (INT64)(Now - Table->BaseTime);
}

/**
  Find the first entry with the given ID.

  @param  Table  Timestamp table.
  @param  Id     Timestamp ID.

  @return Pointer to the entry, or NULL if it is not present.
**/
STATIC
CB_TIMESTAMP_ENTRY *
CbTimestampFind (
  IN CB_TIMESTAMP_TABLE  *Table,
  IN UINT32              Id
  )
{
  CB_TIMESTAMP_ENTRY  *Entries;
  UINT32              Index;

  Entries = (CB_TIMESTAMP_ENTRY *)(Table + 1);
  for (Index = 0; Index < Table->NumEntries; Index++) {
    if (Entries[Index].EntryId == Id) {
      return &Entries[Index];
    }
  }

  return NULL;
}

/**
  Append one entry if the table has room.

  @param  Table  Timestamp table.
  @param  Id     Timestamp ID.
  @param  Stamp  Tick delta from BaseTime.
**/
STATIC
VOID
CbTimestampAppend (
  IN CB_TIMESTAMP_TABLE  *Table,
  IN UINT32              Id,
  IN INT64               Stamp
  )
{
  CB_TIMESTAMP_ENTRY  *Entries;

  if (Table->NumEntries >= Table->MaxEntries) {
    return;
  }

  Entries = (CB_TIMESTAMP_ENTRY *)(Table + 1);
  Entries[Table->NumEntries].EntryId    = Id;
  Entries[Table->NumEntries].EntryStamp = Stamp;
  Table->NumEntries++;
}

#endif

/**
  Publish the coreboot table address in a HOB for later payload modules.

  PcdBootloaderParameter is patchable per module, so DXE drivers that never
  parse the table use this HOB to find the same coreboot table.
**/
VOID
EFIAPI
CbTimestampPublishTableHob (
  VOID
  )
{
 #if !defined (MDE_CPU_IA32) && !defined (MDE_CPU_X64)
  return;
 #else
  struct cb_header       *Header;
  CB_COREBOOT_TABLE_HOB  TableHob;

  if (GetHobList () == NULL) {
    return;
  }

  if (GetFirstGuidHob (&gUefiPayloadCbTableHobGuid) != NULL) {
    return;
  }

  Header = CbTimestampCorebootHeader ();
  if (Header == NULL) {
    return;
  }

  TableHob.Address  = (UINT64)(UINTN)Header;
  TableHob.Size     = Header->header_bytes + Header->table_bytes;
  TableHob.Reserved = 0;
  BuildGuidDataHob (
    &gUefiPayloadCbTableHobGuid,
    &TableHob,
    sizeof (TableHob)
    );
 #endif
}

/**
  Append a timestamp entry if this ID has not already been recorded.

  @param  Id  Coreboot timestamp ID in the UefiPayload range.
**/
VOID
EFIAPI
CbTimestampAdd (
  IN UINT32  Id
  )
{
 #if !defined (MDE_CPU_IA32) && !defined (MDE_CPU_X64)
  (VOID)Id;
 #else
  CB_TIMESTAMP_TABLE  *Table;

  Table = CbTimestampTable ();
  if (Table == NULL) {
    return;
  }

  if (CbTimestampFind (Table, Id) == NULL) {
    CbTimestampAppend (Table, Id, CbTimestampNow (Table));
  }

 #endif
}
