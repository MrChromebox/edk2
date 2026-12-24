/** @file
  HOB carrying the coreboot PCI resource assignment table.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#pragma once

#include <Coreboot.h>

#define PCI_RESOURCE_HANDOFF_HOB_REVISION  1

typedef struct {
  UINT32    Revision;
  UINT32    RootCount;
  UINT32    FunctionCount;
  UINT32    Reserved;
} PCI_RESOURCE_HANDOFF_HOB;

extern EFI_GUID  gUefiPayloadPciResourceHandoffHobGuid;
