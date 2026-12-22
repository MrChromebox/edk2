/** @file
  Write UefiPayload events into the coreboot timestamp table.

  The table lives in CBMEM and is independent of CBMEM console logging.
  Calls are no-ops when the coreboot timestamp table is absent.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#pragma once

#define CB_TIMESTAMP_EDK2_START          1300
#define CB_TIMESTAMP_EDK2_HOB_READY      1301
#define CB_TIMESTAMP_EDK2_DXE_HANDOFF    1302
#define CB_TIMESTAMP_EDK2_BDS_START      1303
#define CB_TIMESTAMP_EDK2_TIMEOUT_START  1304
#define CB_TIMESTAMP_EDK2_TIMEOUT_END    1305
#define CB_TIMESTAMP_EDK2_READY_TO_BOOT  1306
#define CB_TIMESTAMP_EDK2_EXIT_BOOT      1307

/**
  Publish the coreboot table address in a HOB for later payload modules.

  PcdBootloaderParameter is patchable per module, so DXE drivers that never
  parse the table use this HOB to find the same coreboot table.
**/
VOID
EFIAPI
CbTimestampPublishTableHob (
  VOID
  );

/**
  Append a timestamp entry if this ID has not already been recorded.

  @param  Id  Coreboot timestamp ID in the UefiPayload range.
**/
VOID
EFIAPI
CbTimestampAdd (
  IN UINT32  Id
  );
