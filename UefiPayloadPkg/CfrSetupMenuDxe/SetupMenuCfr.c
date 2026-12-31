/** @file
  A Setup Menu for configuring boot options defined by bootloader CFR.
  This file parses CFR to produce HII IFR.

  Copyright (c) 2023, 9elements GmbH.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include "SetupMenu.h"
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CfrHelpersLib.h>
#include <Library/DebugLib.h>
#include <Library/HiiLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/VariablePolicyHelperLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Guid/CfrSetupMenuGuid.h>
#include <Guid/VariableFormat.h>

typedef struct _CFR_LOCK_AT_BOOT_ENTRY {
  struct _CFR_LOCK_AT_BOOT_ENTRY  *Next;
  CHAR16                          *Name;
} CFR_LOCK_AT_BOOT_ENTRY;

STATIC CFR_LOCK_AT_BOOT_ENTRY  *mLockAtBootList  = NULL;
STATIC EFI_EVENT               mLockAtBootEvent = NULL;
STATIC BOOLEAN                 mLockAtBootApplied = FALSE;

/**
  Queue a CFR option variable to be write-locked at ReadyToBoot.

**/
STATIC
VOID
EFIAPI
CfrQueueLockAtBoot (
  IN CONST CHAR16  *VariableName
  )
{
  CFR_LOCK_AT_BOOT_ENTRY  *Entry;
  UINTN                   NameSize;

  if ((VariableName == NULL) || (VariableName[0] == L'\0')) {
    return;
  }

  Entry = AllocateZeroPool (sizeof (*Entry));
  if (Entry == NULL) {
    DEBUG ((DEBUG_WARN, "CFR: Failed to queue lock-at-boot for \"%s\"!\n", VariableName));
    return;
  }

  NameSize   = StrSize (VariableName);
  Entry->Name = AllocateCopyPool (NameSize, VariableName);
  if (Entry->Name == NULL) {
    FreePool (Entry);
    DEBUG ((DEBUG_WARN, "CFR: Failed to queue lock-at-boot for \"%s\"!\n", VariableName));
    return;
  }

  Entry->Next      = mLockAtBootList;
  mLockAtBootList  = Entry;
}

/**
  Apply deferred Variable Policy locks for CFR_OPTFLAG_LOCK_AT_BOOT options.

**/
STATIC
VOID
EFIAPI
CfrApplyLockAtBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  CFR_LOCK_AT_BOOT_ENTRY  *Entry;
  EFI_STATUS              Status;

  if (mLockAtBootApplied) {
    return;
  }

  mLockAtBootApplied = TRUE;

  if (mVariablePolicy == NULL) {
    DEBUG ((DEBUG_WARN, "CFR: No Variable Policy; skipping lock-at-boot!\n"));
    return;
  }

  for (Entry = mLockAtBootList; Entry != NULL; Entry = Entry->Next) {
    Status = RegisterBasicVariablePolicy (
               mVariablePolicy,
               &gEficorebootNvDataGuid,
               Entry->Name,
               VARIABLE_POLICY_NO_MIN_SIZE,
               VARIABLE_POLICY_NO_MAX_SIZE,
               VARIABLE_POLICY_NO_MUST_ATTR,
               VARIABLE_POLICY_NO_CANT_ATTR,
               VARIABLE_POLICY_TYPE_LOCK_NOW
               );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_WARN, "CFR: Failed to lock-at-boot variable \"%s\"!\n", Entry->Name));
    }
  }
}

/**
  Register a ReadyToBoot callback that write-locks CFR variables marked
  CFR_OPTFLAG_LOCK_AT_BOOT.

**/
EFI_STATUS
EFIAPI
CfrRegisterLockAtBootEvent (
  VOID
  )
{
  EFI_STATUS  Status;

  if ((mLockAtBootList == NULL) || (mLockAtBootEvent != NULL)) {
    return EFI_SUCCESS;
  }

  Status = EfiCreateEventReadyToBootEx (
             TPL_CALLBACK,
             CfrApplyLockAtBoot,
             NULL,
             &mLockAtBootEvent
             );
  if (EFI_ERROR (Status)) {
    mLockAtBootEvent = NULL;
  }

  return Status;
}

/**
  Free deferred lock state. Safe to call if nothing was registered.

**/
VOID
EFIAPI
CfrCleanupLockAtBoot (
  VOID
  )
{
  CFR_LOCK_AT_BOOT_ENTRY  *Entry;
  CFR_LOCK_AT_BOOT_ENTRY  *Next;

  if (mLockAtBootEvent != NULL) {
    gBS->CloseEvent (mLockAtBootEvent);
    mLockAtBootEvent = NULL;
  }

  for (Entry = mLockAtBootList; Entry != NULL; Entry = Next) {
    Next = Entry->Next;
    if (Entry->Name != NULL) {
      FreePool (Entry->Name);
    }

    FreePool (Entry);
  }

  mLockAtBootList    = NULL;
  mLockAtBootApplied = FALSE;
}

/**
  CFR_VARBINARY records are used as option name and UI name and help text.
  Convert one to formats used for EDK2 HII.

  Caller is responsible for freeing the UnicodeString pool.

**/
STATIC
VOID
EFIAPI
CfrConvertVarBinaryToStrings (
  IN     CFR_VARBINARY  *CfrString,
  IN OUT CHAR16         **UnicodeString,
  IN OUT EFI_STRING_ID  *HiiStringId      OPTIONAL
  )
{
  EFI_STATUS  Status;

  ASSERT ((CfrString != NULL) && (UnicodeString != NULL));

  *UnicodeString = AllocatePool (CfrString->data_length * sizeof (CHAR16));
  ASSERT (*UnicodeString != NULL);
  Status = AsciiStrToUnicodeStrS (
             (CHAR8 *)CfrString->data,
             *UnicodeString,
             CfrString->data_length
             );
  ASSERT_EFI_ERROR (Status);

  if (HiiStringId != NULL) {
    *HiiStringId = HiiSetString (
                     mSetupMenuPrivate.HiiHandle,
                     0,
                     *UnicodeString,
                     NULL
                     );
    ASSERT (*HiiStringId != 0);
  }
}

/**
  CFR_VARBINARY records are used to store a list of dependency values.
  Get a pointer to an array of enum values and its length.
**/
STATIC
VOID
EFIAPI
CfrConvertVarBinaryToUint32Array (
  IN     CFR_VARBINARY  *CfrList,
  IN OUT UINT32         **Array,
     OUT UINT32         *ArrayLength
  )
{
  ASSERT ((CfrList != NULL) && (Array != NULL) && (ArrayLength != NULL));

  *Array = (UINT32 *)CfrList->data;
  *ArrayLength = CfrList->data_length / sizeof (UINT32);
}

/**
  Produce unconditional HII `*_IF` for CFR flags.

  Caller to close each `*_IF` with `HiiCreateEndOpCode()`.

**/
STATIC
VOID
EFIAPI
CfrProduceHiiForFlags (
  IN VOID   *StartOpCodeHandle,
  IN UINT8  OpCode
  )
{
  EFI_IFR_OP_HEADER  IfOpHeader;
  UINT8              *TempHiiBuffer;
  EFI_IFR_OP_HEADER  ConditionTrue;

  if ((OpCode != EFI_IFR_SUPPRESS_IF_OP) && (OpCode != EFI_IFR_GRAY_OUT_IF_OP)) {
    return;
  }

  IfOpHeader.OpCode = OpCode;
  IfOpHeader.Length = sizeof (EFI_IFR_OP_HEADER);
  // `if` statements are new scopes
  IfOpHeader.Scope = 1;

  TempHiiBuffer = HiiCreateRawOpCodes (
                    StartOpCodeHandle,
                    (UINT8 *)&IfOpHeader,
                    sizeof (EFI_IFR_OP_HEADER)
                    );
  ASSERT (TempHiiBuffer != NULL);

  ConditionTrue.OpCode = EFI_IFR_TRUE_OP;
  ConditionTrue.Length = sizeof (EFI_IFR_OP_HEADER);
  // Same scope as above statement
  ConditionTrue.Scope = 0;

  TempHiiBuffer = HiiCreateRawOpCodes (
                    StartOpCodeHandle,
                    (UINT8 *)&ConditionTrue,
                    sizeof (EFI_IFR_OP_HEADER)
                    );
  ASSERT (TempHiiBuffer != NULL);
}

/**
  Produce conditional HII `SUPPRESS_IF` based on a dependency:

  Caller to close each `SUPPRESS_IF` with `HiiCreateEndOpCode()`.

**/
STATIC
VOID
EFIAPI
CfrProduceHiiForDependency (
  IN VOID    *StartOpCodeHandle,
  IN UINTN   DependencyId,
  IN UINT32  *DepValues,
  IN UINT32  NumDepValues
  )
{
  EFI_IFR_OP_HEADER       OpHeader;
  UINT8                   *TempHiiBuffer;
  UINTN                   EqIdValListSize;
  EFI_IFR_EQ_ID_VAL_LIST  *EqIdValList;
  EFI_IFR_EQ_ID_VAL       EqIdVal;
  UINTN                   Index;

  OpHeader.OpCode = EFI_IFR_SUPPRESS_IF_OP;
  OpHeader.Length = sizeof (EFI_IFR_OP_HEADER);
  OpHeader.Scope = 1;

  TempHiiBuffer = HiiCreateRawOpCodes (
                    StartOpCodeHandle,
                    (UINT8 *)&OpHeader,
                    sizeof (EFI_IFR_OP_HEADER)
                    );
  ASSERT (TempHiiBuffer != NULL);

  if (NumDepValues != 0) {
    EqIdValListSize = sizeof (EFI_IFR_EQ_ID_VAL_LIST) + ((NumDepValues - 1) * sizeof (UINT16));
    EqIdValList = AllocatePool (EqIdValListSize);
    ASSERT (EqIdValList != NULL);

    EqIdValList->Header.OpCode = EFI_IFR_EQ_ID_VAL_LIST_OP;
    EqIdValList->Header.Length = EqIdValListSize;
    EqIdValList->Header.Scope = 1;

    EqIdValList->QuestionId = DependencyId;
    EqIdValList->ListLength = NumDepValues;
    for (Index = 0; Index < NumDepValues; Index++) {
      EqIdValList->ValueList[Index] = (UINT16)*DepValues++;
    }

    TempHiiBuffer = HiiCreateRawOpCodes (
                      StartOpCodeHandle,
                      (UINT8 *)EqIdValList,
                      EqIdValListSize
                      );
    ASSERT (TempHiiBuffer != NULL);

    FreePool (EqIdValList);

    OpHeader.OpCode = EFI_IFR_NOT_OP;
    OpHeader.Length = sizeof (EFI_IFR_OP_HEADER);
    OpHeader.Scope = 0;

    TempHiiBuffer = HiiCreateRawOpCodes (
                      StartOpCodeHandle,
                      (UINT8 *)&OpHeader,
                      sizeof (EFI_IFR_OP_HEADER)
                      );
    ASSERT (TempHiiBuffer != NULL);
  } else {
    EqIdVal.Header.OpCode = EFI_IFR_EQ_ID_VAL_OP;
    EqIdVal.Header.Length = sizeof (EFI_IFR_EQ_ID_VAL);
    EqIdVal.Header.Scope = 1;
    EqIdVal.QuestionId = DependencyId;
    EqIdVal.Value = 0;

    TempHiiBuffer = HiiCreateRawOpCodes (
                      StartOpCodeHandle,
                      (UINT8 *)&EqIdVal,
                      sizeof (EFI_IFR_EQ_ID_VAL)
                      );
    ASSERT (TempHiiBuffer != NULL);
  }

  OpHeader.OpCode = EFI_IFR_END_OP;
  OpHeader.Length = sizeof (EFI_IFR_OP_HEADER);
  OpHeader.Scope = 0;

  TempHiiBuffer = HiiCreateRawOpCodes (
                    StartOpCodeHandle,
                    (UINT8 *)&OpHeader,
                    sizeof (EFI_IFR_OP_HEADER)
                    );
  ASSERT (TempHiiBuffer != NULL);
}

#define CFR_MAX_DEP_NODES  256
#define CFR_MAX_DEP_VALS   8

typedef struct {
  UINT64  ObjectId;
  UINT64  ParentId;
  UINT32  NumValues;
  UINT32  Values[CFR_MAX_DEP_VALS];
} CFR_DEP_TRACK_NODE;

STATIC CFR_DEP_TRACK_NODE  mCfrDepNodes[CFR_MAX_DEP_NODES];
STATIC UINTN               mCfrDepNodeCount = 0;

STATIC
VOID
CfrRecordDepNode (
  IN UINT64  ObjectId,
  IN UINT64  ParentId,
  IN UINT32  *DepValues OPTIONAL,
  IN UINT32  NumDepValues
  )
{
  UINT32  Idx;
  UINT32  Count;

  if ((ObjectId == 0) || (mCfrDepNodeCount >= CFR_MAX_DEP_NODES)) {
    return;
  }

  Count = (NumDepValues > CFR_MAX_DEP_VALS) ? CFR_MAX_DEP_VALS : NumDepValues;
  mCfrDepNodes[mCfrDepNodeCount].ObjectId  = ObjectId;
  mCfrDepNodes[mCfrDepNodeCount].ParentId  = ParentId;
  mCfrDepNodes[mCfrDepNodeCount].NumValues = (DepValues != NULL) ? Count : 0;
  for (Idx = 0; Idx < mCfrDepNodes[mCfrDepNodeCount].NumValues; Idx++) {
    mCfrDepNodes[mCfrDepNodeCount].Values[Idx] = DepValues[Idx];
  }

  mCfrDepNodeCount++;
}

STATIC
CFR_DEP_TRACK_NODE *
CfrFindDepNode (
  IN UINT64  ObjectId
  )
{
  UINTN  Idx;

  for (Idx = 0; Idx < mCfrDepNodeCount; Idx++) {
    if (mCfrDepNodes[Idx].ObjectId == ObjectId) {
      return &mCfrDepNodes[Idx];
    }
  }

  return NULL;
}

/**
  Emit nested SUPPRESS_IF scopes walking ancestor CFR dependencies (up to 4 hops)
  and return the exact number of opened scopes to close with HiiCreateEndOpCode().
**/
STATIC
UINTN
CfrOpenDependencyChain (
  IN VOID    *StartOpCodeHandle,
  IN UINT64  DependencyId,
  IN UINT32  *DepValues,
  IN UINT32  NumDepValues
  )
{
  UINTN               Depth;
  UINT64              CurId;
  CFR_DEP_TRACK_NODE  *ParentNode;

  if (DependencyId == 0) {
    return 0;
  }

  CfrProduceHiiForDependency (
    StartOpCodeHandle,
    (UINTN)(CFR_COMPONENT_START + DependencyId),
    DepValues,
    NumDepValues
    );
  Depth = 1;
  CurId = DependencyId;

  while (Depth < 4) {
    ParentNode = CfrFindDepNode (CurId);
    if ((ParentNode == NULL) || (ParentNode->ParentId == 0)) {
      break;
    }

    CfrProduceHiiForDependency (
      StartOpCodeHandle,
      (UINTN)(CFR_COMPONENT_START + ParentNode->ParentId),
      ParentNode->Values,
      ParentNode->NumValues
      );
    Depth++;
    CurId = ParentNode->ParentId;
  }

  return Depth;
}

/**
  Produce variable and VARSTORE for CFR option name.

**/
STATIC
VOID
EFIAPI
CfrProduceStorageForOption (
  IN CFR_VARBINARY  *CfrOptionName,
  IN VOID           *CfrOptionDefaultValue,
  IN UINTN          CfrOptionLength,
  IN UINT32         OptionFlags,
  IN VOID           *StartOpCodeHandle,
  IN UINTN          QuestionIdVarStoreId
  )
{
  CHAR16            *VariableCfrName;
  UINT32            VariableAttributes;
  UINTN             DataSize;
  EFI_STATUS        Status;
  UINTN             OptionNameLength;
  UINTN             VarStoreStructSize;
  EFI_IFR_VARSTORE  *VarStore;
  UINT8             *TempHiiBuffer;

  //
  // Initialise defaults for VARSTORE variable
  //
  CfrConvertVarBinaryToStrings (CfrOptionName, &VariableCfrName, NULL);

  //
  // BS always; NV unless VOLATILE; RT only if CFR_OPTFLAG_RUNTIME (OS-visible).
  //
  VariableAttributes = EFI_VARIABLE_BOOTSERVICE_ACCESS;
  if (!(OptionFlags & CFR_OPTFLAG_VOLATILE)) {
    VariableAttributes |= EFI_VARIABLE_NON_VOLATILE;
  }
  if (OptionFlags & CFR_OPTFLAG_RUNTIME) {
    VariableAttributes |= EFI_VARIABLE_RUNTIME_ACCESS;
  }

  DataSize = 0;
  Status = gRT->GetVariable (
                  VariableCfrName,
                  &gEficorebootNvDataGuid,
                  NULL,
                  &DataSize,
                  NULL
                  );
  if (Status == EFI_NOT_FOUND) {
    DataSize = CfrOptionLength;
    Status = gRT->SetVariable (
                    VariableCfrName,
                    &gEficorebootNvDataGuid,
                    VariableAttributes,
                    DataSize,
                    CfrOptionDefaultValue
                    );
    ASSERT_EFI_ERROR (Status);
  }

  //
  // READONLY: lock immediately (setup UI and OS). Takes precedence over
  // LOCK_AT_BOOT.
  // LOCK_AT_BOOT alone: allow setup writes this boot, lock at ReadyToBoot.
  //
  if ((OptionFlags & CFR_OPTFLAG_READONLY) && (mVariablePolicy != NULL)) {
    Status = RegisterBasicVariablePolicy (
               mVariablePolicy,
               &gEficorebootNvDataGuid,
               VariableCfrName,
               VARIABLE_POLICY_NO_MIN_SIZE,
               VARIABLE_POLICY_NO_MAX_SIZE,
               VARIABLE_POLICY_NO_MUST_ATTR,
               VARIABLE_POLICY_NO_CANT_ATTR,
               VARIABLE_POLICY_TYPE_LOCK_NOW
               );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_WARN, "CFR: Failed to lock variable \"%s\"!\n", VariableCfrName));
    }
  } else if (OptionFlags & CFR_OPTFLAG_LOCK_AT_BOOT) {
    CfrQueueLockAtBoot (VariableCfrName);
  }

  FreePool (VariableCfrName);

  //
  // Build a `varstore` and copy it as raw HII opcodes. Then free this
  //
  /* Struct contains space for terminator only, allocate with name too */
  OptionNameLength = AsciiStrLen ((CHAR8 *)CfrOptionName->data);
  VarStoreStructSize = sizeof (EFI_IFR_VARSTORE) + OptionNameLength;
  ASSERT (VarStoreStructSize <= 0x7F);
  if (VarStoreStructSize > 0x7F) {
    DEBUG ((DEBUG_ERROR, "CFR: Option name length 0x%x is too long!\n", OptionNameLength));
    return;
  }

  VarStore = AllocateZeroPool (VarStoreStructSize);
  ASSERT (VarStore != NULL);
  if (VarStore == NULL) {
    DEBUG ((DEBUG_ERROR, "CFR: Failed to allocate memory for varstore!\n"));
    return;
  }

  VarStore->Header.OpCode = EFI_IFR_VARSTORE_OP;
  VarStore->Header.Length = VarStoreStructSize;

  /* Direct mapping */
  VarStore->VarStoreId = QuestionIdVarStoreId;
  VarStore->Size = CfrOptionLength;

  CopyMem (&VarStore->Guid, &gEficorebootNvDataGuid, sizeof (EFI_GUID));
  CopyMem (VarStore->Name, CfrOptionName->data, CfrOptionName->data_length);

  TempHiiBuffer = HiiCreateRawOpCodes (
                    StartOpCodeHandle,
                    (UINT8 *)VarStore,
                    VarStoreStructSize
                    );
  ASSERT (TempHiiBuffer != NULL);
  FreePool (VarStore);
}

/**
  Process one CFR form - its UI name - and create HII component.
  Therefore, *do not* advanced index by the size field.

  It's currently too difficult to produce form HII IFR, because these
  seem unable to be nested, so generating the VfrBin at runtime would be required.
  However, maybe we'll look into that, or HII "scopes" later.

**/
STATIC
VOID
EFIAPI
CfrProcessFormOption (
  IN     CFR_OPTION_FORM  *Option,
  IN     VOID             *StartOpCodeHandle,
  IN OUT UINTN            *ProcessedLength
  )
{
  CFR_VARBINARY       *CfrFormName;
  UINT32              *DepValues;
  UINT32              NumDepValues;
  CFR_VARBINARY       *CfrDepValues;
  CHAR16              *HiiFormNameString;
  EFI_STRING_ID       HiiFormNameStringId;
  UINT8               *TempHiiBuffer;
  UINTN               FormProcessedLength;

  //
  // Extract variable-length fields that follow the header
  //
  FormProcessedLength = sizeof (CFR_OPTION_FORM);
  CfrFormName = CfrExtractVarBinary ((UINT8 *)Option, &FormProcessedLength, CB_TAG_CFR_VARCHAR_UI_NAME);
  ASSERT (CfrFormName != NULL);

  // Dependency values are optional
  DepValues = NULL;
  NumDepValues = 0;
  CfrDepValues = CfrExtractVarBinary ((UINT8 *)Option, &FormProcessedLength, CB_TAG_CFR_DEP_VALUES);
  if (CfrDepValues != NULL) {
    ASSERT (CfrDepValues->tag == CB_TAG_CFR_DEP_VALUES);
    CfrConvertVarBinaryToUint32Array (CfrDepValues, &DepValues, &NumDepValues);
  }

  DEBUG ((
    DEBUG_INFO,
    "CFR: Processing form \"%a\", size 0x%x\n",
    CfrFormName->data,
    Option->size
    ));

  CfrConvertVarBinaryToStrings (CfrFormName, &HiiFormNameString, &HiiFormNameStringId);
  FreePool (HiiFormNameString);

  CfrRecordDepNode (Option->object_id, Option->dependency_id, DepValues, NumDepValues);
  DepScopeCount = CfrOpenDependencyChain (
                    StartOpCodeHandle,
                    Option->dependency_id,
                    DepValues,
                    NumDepValues
                    );

  if (Option->flags & CFR_OPTFLAG_SUPPRESS) {
    CfrProduceHiiForFlags (StartOpCodeHandle, EFI_IFR_SUPPRESS_IF_OP);
  }
  if (Option->flags & CFR_OPTFLAG_INACTIVE) {
    CfrProduceHiiForFlags (StartOpCodeHandle, EFI_IFR_GRAY_OUT_IF_OP);
  }

  TempHiiBuffer = HiiCreateSubTitleOpCode (
                    StartOpCodeHandle,
                    HiiFormNameStringId,
                    STRING_TOKEN (STR_EMPTY_STRING),
                    0,
                    0
                    );
  ASSERT (TempHiiBuffer != NULL);

  if (Option->flags & CFR_OPTFLAG_INACTIVE) {
    TempHiiBuffer = HiiCreateEndOpCode (StartOpCodeHandle);
    ASSERT (TempHiiBuffer != NULL);
  }
  if (Option->flags & CFR_OPTFLAG_SUPPRESS) {
    TempHiiBuffer = HiiCreateEndOpCode (StartOpCodeHandle);
    ASSERT (TempHiiBuffer != NULL);
  }

  if (Option->dependency_id) {
    TempHiiBuffer = HiiCreateEndOpCode (StartOpCodeHandle);
    ASSERT (TempHiiBuffer != NULL);
  }

  *ProcessedLength += FormProcessedLength;
}

/**
  Process one CFR numeric option and create HII component.

**/
STATIC
VOID
EFIAPI
CfrProcessNumericOption (
  IN     CFR_OPTION_NUMERIC  *Option,
  IN     VOID                *StartOpCodeHandle,
  IN OUT UINTN               *ProcessedLength
  )
{
  UINTN           OptionProcessedLength;
  CFR_VARBINARY   *CfrOptionName;
  CFR_VARBINARY   *CfrDisplayName;
  CFR_VARBINARY   *CfrHelpText;
  UINT32          *DepValues;
  UINT32          NumDepValues;
  CFR_VARBINARY   *CfrDepValues;
  UINTN           QuestionIdVarStoreId;
  UINT8           QuestionFlags;
  VOID            *DefaultOpCodeHandle;
  UINT8           *TempHiiBuffer;
  CHAR16          *HiiDisplayString;
  EFI_STRING_ID   HiiDisplayStringId;
  CHAR16          *HiiHelpText;
  EFI_STRING_ID   HiiHelpTextId;
  VOID            *OptionOpCodeHandle;
  CFR_ENUM_VALUE  *CfrEnumValues;
  CFR_VARBINARY   *CfrEnumUiString;
  CHAR16          *HiiEnumStrings;
  EFI_STRING_ID   HiiEnumStringsId;
  UINTN           DepScopeCount;

  //
  // Extract variable-length fields that follow the header
  //
  OptionProcessedLength = sizeof (CFR_OPTION_NUMERIC);

  CfrOptionName = CfrExtractVarBinary ((UINT8 *)Option, &OptionProcessedLength, CB_TAG_CFR_VARCHAR_OPT_NAME);
  ASSERT (CfrOptionName != NULL);
  CfrDisplayName = CfrExtractVarBinary ((UINT8 *)Option, &OptionProcessedLength, CB_TAG_CFR_VARCHAR_UI_NAME);
  ASSERT (CfrDisplayName != NULL);

  // Help text is optional
  CfrHelpText = CfrExtractVarBinary ((UINT8 *)Option, &OptionProcessedLength, CB_TAG_CFR_VARCHAR_UI_HELPTEXT);
  if (CfrHelpText != NULL) {
    ASSERT (CfrHelpText->tag == CB_TAG_CFR_VARCHAR_UI_HELPTEXT);
  }

  // Dependency values are optional
  DepValues = NULL;
  NumDepValues = 0;
  CfrDepValues = CfrExtractVarBinary ((UINT8 *)Option, &OptionProcessedLength, CB_TAG_CFR_DEP_VALUES);
  if (CfrDepValues != NULL) {
    ASSERT (CfrDepValues->tag == CB_TAG_CFR_DEP_VALUES);
    CfrConvertVarBinaryToUint32Array (CfrDepValues, &DepValues, &NumDepValues);
  }

  DEBUG ((
    DEBUG_INFO,
    "CFR: Processing option \"%a\", size 0x%x\n",
    CfrOptionName->data,
    Option->size
    ));

  //
  // Processing start
  //
  QuestionIdVarStoreId = CFR_COMPONENT_START + Option->object_id;
  CfrProduceStorageForOption (
    CfrOptionName,
    &Option->default_value,
    sizeof (Option->default_value),
    Option->flags,
    StartOpCodeHandle,
    QuestionIdVarStoreId
    );

  QuestionFlags = EFI_IFR_FLAG_RESET_REQUIRED;
  if (Option->flags & CFR_OPTFLAG_READONLY) {
    QuestionFlags |= EFI_IFR_FLAG_READ_ONLY;
  }

  if (Option->dependency_id) {
    CfrProduceHiiForDependency (
      StartOpCodeHandle,
      CFR_COMPONENT_START + Option->dependency_id,
      DepValues,
      NumDepValues
      );
  }

  if (Option->flags & CFR_OPTFLAG_SUPPRESS) {
    CfrProduceHiiForFlags (StartOpCodeHandle, EFI_IFR_SUPPRESS_IF_OP);
  }
  if (Option->flags & (CFR_OPTFLAG_INACTIVE | CFR_OPTFLAG_READONLY)) {
    CfrProduceHiiForFlags (StartOpCodeHandle, EFI_IFR_GRAY_OUT_IF_OP);
  }

  DefaultOpCodeHandle = HiiAllocateOpCodeHandle ();
  ASSERT (DefaultOpCodeHandle != NULL);

  TempHiiBuffer = HiiCreateDefaultOpCode (
                    DefaultOpCodeHandle,
                    EFI_HII_DEFAULT_CLASS_STANDARD,
                    EFI_IFR_TYPE_NUM_SIZE_32,
                    Option->default_value
                    );
  ASSERT (TempHiiBuffer != NULL);

  CfrConvertVarBinaryToStrings (CfrDisplayName, &HiiDisplayString, &HiiDisplayStringId);
  FreePool (HiiDisplayString);

  if (CfrHelpText != NULL) {
    CfrConvertVarBinaryToStrings (CfrHelpText, &HiiHelpText, &HiiHelpTextId);
    FreePool (HiiHelpText);
  } else {
    HiiHelpTextId = STRING_TOKEN (STR_EMPTY_STRING);
  }

  //
  // Create HII opcodes, processing complete.
  //
  OptionOpCodeHandle = NULL;
  if (Option->tag == CB_TAG_CFR_OPTION_ENUM) {
    OptionOpCodeHandle = HiiAllocateOpCodeHandle ();
    ASSERT (OptionOpCodeHandle != NULL);


    while (OptionProcessedLength < Option->size) {
      CfrEnumValues = (CFR_ENUM_VALUE *)((UINT8 *)Option + OptionProcessedLength);
      ASSERT (CfrEnumValues->tag == CB_TAG_CFR_ENUM_VALUE);

      CfrEnumUiString = (CFR_VARBINARY *)((UINT8 *)CfrEnumValues + sizeof (CFR_ENUM_VALUE));
      ASSERT (CfrEnumUiString->tag == CB_TAG_CFR_VARCHAR_UI_NAME);
      CfrConvertVarBinaryToStrings (CfrEnumUiString, &HiiEnumStrings, &HiiEnumStringsId);
      FreePool (HiiEnumStrings);

      TempHiiBuffer = HiiCreateOneOfOptionOpCode (
                        OptionOpCodeHandle,
                        HiiEnumStringsId,
                        0,
                        EFI_IFR_TYPE_NUM_SIZE_32,
                        CfrEnumValues->value
                        );
      ASSERT (TempHiiBuffer != NULL);

      OptionProcessedLength += CfrEnumValues->size;
    }

    TempHiiBuffer = HiiCreateOneOfOpCode (
                      StartOpCodeHandle,
                      QuestionIdVarStoreId,
                      QuestionIdVarStoreId,
                      0x0,
                      HiiDisplayStringId,
                      HiiHelpTextId,
                      QuestionFlags,
                      EFI_IFR_NUMERIC_SIZE_4,
                      OptionOpCodeHandle,
                      DefaultOpCodeHandle
                      );
    ASSERT (TempHiiBuffer != NULL);
  } else if (Option->tag == CB_TAG_CFR_OPTION_NUMBER) {
    TempHiiBuffer = HiiCreateNumericOpCode (
                      StartOpCodeHandle,
                      QuestionIdVarStoreId,
                      QuestionIdVarStoreId,
                      0x0,
                      HiiDisplayStringId,
                      HiiHelpTextId,
                      QuestionFlags,
                      EFI_IFR_NUMERIC_SIZE_4 |
                        ((Option->display_flags & CFR_NUM_OPT_DISPFLAG_HEX) ?
                        EFI_IFR_DISPLAY_UINT_HEX : EFI_IFR_DISPLAY_UINT_DEC),
                      Option->min,
                      Option->max,
                      Option->step,
                      DefaultOpCodeHandle
                      );
    ASSERT (TempHiiBuffer != NULL);
  } else if (Option->tag == CB_TAG_CFR_OPTION_BOOL) {
    OptionOpCodeHandle = HiiAllocateOpCodeHandle ();
    ASSERT (OptionOpCodeHandle != NULL);

    TempHiiBuffer = HiiCreateOneOfOptionOpCode (
                      OptionOpCodeHandle,
                      STRING_TOKEN (STR_BOOL_ENABLED),
                      0,
                      EFI_IFR_TYPE_NUM_SIZE_32,
                      1
                      );
    ASSERT (TempHiiBuffer != NULL);

    TempHiiBuffer = HiiCreateOneOfOptionOpCode (
                      OptionOpCodeHandle,
                      STRING_TOKEN (STR_BOOL_DISABLED),
                      0,
                      EFI_IFR_TYPE_NUM_SIZE_32,
                      0
                      );
    ASSERT (TempHiiBuffer != NULL);

    TempHiiBuffer = HiiCreateOneOfOpCode (
                      StartOpCodeHandle,
                      QuestionIdVarStoreId,
                      QuestionIdVarStoreId,
                      0x0,
                      HiiDisplayStringId,
                      HiiHelpTextId,
                      QuestionFlags,
                      EFI_IFR_NUMERIC_SIZE_4,
                      OptionOpCodeHandle,
                      DefaultOpCodeHandle
                      );
    ASSERT (TempHiiBuffer != NULL);
  }

  if (Option->flags & (CFR_OPTFLAG_INACTIVE | CFR_OPTFLAG_READONLY)) {
    TempHiiBuffer = HiiCreateEndOpCode (StartOpCodeHandle);
    ASSERT (TempHiiBuffer != NULL);
  }
  if (Option->flags & CFR_OPTFLAG_SUPPRESS) {
    TempHiiBuffer = HiiCreateEndOpCode (StartOpCodeHandle);
    ASSERT (TempHiiBuffer != NULL);
  }

  while (DepScopeCount > 0) {
    TempHiiBuffer = HiiCreateEndOpCode (StartOpCodeHandle);
    ASSERT (TempHiiBuffer != NULL);
    DepScopeCount--;
  }

  if (OptionOpCodeHandle != NULL) {
    HiiFreeOpCodeHandle (OptionOpCodeHandle);
  }
  HiiFreeOpCodeHandle (DefaultOpCodeHandle);

  ASSERT (OptionProcessedLength == Option->size);
  *ProcessedLength += Option->size;
}

/**
  Process one CFR character option and create HII component.

**/
STATIC
VOID
EFIAPI
CfrProcessCharacterOption (
  IN     CFR_OPTION_VARCHAR  *Option,
  IN     VOID                *StartOpCodeHandle,
  IN OUT UINTN               *ProcessedLength
  )
{
  UINTN           OptionProcessedLength;
  CFR_VARBINARY   *CfrOptionName;
  CFR_VARBINARY   *CfrDisplayName;
  CFR_VARBINARY   *CfrHelpText;
  CFR_VARBINARY   *CfrDefaultValue;
  UINT32          *DepValues;
  UINT32          NumDepValues;
  CFR_VARBINARY   *CfrDepValues;
  UINTN           QuestionIdVarStoreId;
  CHAR16          *HiiDefaultValue;
  EFI_STRING_ID   HiiDefaultValueId;
  UINTN           HiiDefaultValueLengthChars;
  CHAR16          *HiiDisplayString;
  EFI_STRING_ID   HiiDisplayStringId;
  CHAR16          *HiiHelpText;
  EFI_STRING_ID   HiiHelpTextId;
  UINT8           QuestionFlags;
  VOID            *DefaultOpCodeHandle;
  UINT8           *TempHiiBuffer;

  //
  // Extract variable-length fields that follow the header
  //
  ASSERT (sizeof (CFR_OPTION_VARCHAR) == sizeof (CFR_OPTION_COMMENT));
  OptionProcessedLength = sizeof (CFR_OPTION_VARCHAR);

  // Only true string options have variables
  CfrOptionName = NULL;
  if (Option->tag == CB_TAG_CFR_OPTION_VARCHAR) {
    CfrDefaultValue = CfrExtractVarBinary ((UINT8 *)Option, &OptionProcessedLength, CB_TAG_CFR_VARCHAR_DEF_VALUE);
    ASSERT (CfrDefaultValue != NULL);

    if (CfrDefaultValue->data_length > 0xFF) {
      DEBUG ((DEBUG_ERROR, "CFR: Default value length 0x%x is too long!\n", CfrDefaultValue->data_length));
      *ProcessedLength += Option->size;
      return;
    }

    CfrOptionName = CfrExtractVarBinary ((UINT8 *)Option, &OptionProcessedLength, CB_TAG_CFR_VARCHAR_OPT_NAME);
    ASSERT (CfrOptionName != NULL);
  }

  CfrDisplayName = CfrExtractVarBinary ((UINT8 *)Option, &OptionProcessedLength, CB_TAG_CFR_VARCHAR_UI_NAME);
  ASSERT (CfrDisplayName != NULL);

  // Help text is optional
  CfrHelpText = CfrExtractVarBinary ((UINT8 *)Option, &OptionProcessedLength, CB_TAG_CFR_VARCHAR_UI_HELPTEXT);
  if (CfrHelpText != NULL) {
    ASSERT (CfrHelpText->tag == CB_TAG_CFR_VARCHAR_UI_HELPTEXT);
  }

  // Dependency values are optional
  DepValues = NULL;
  NumDepValues = 0;
  CfrDepValues = CfrExtractVarBinary ((UINT8 *)Option, &OptionProcessedLength, CB_TAG_CFR_DEP_VALUES);
  if (CfrDepValues != NULL) {
    ASSERT (CfrDepValues->tag == CB_TAG_CFR_DEP_VALUES);
    CfrConvertVarBinaryToUint32Array (CfrDepValues, &DepValues, &NumDepValues);
  }

  DEBUG ((
    DEBUG_INFO,
    "CFR: Processing option \"%a\", size 0x%x\n",
    (CfrOptionName != NULL) ? CfrOptionName->data : CfrDisplayName->data,
    Option->size
    ));

  //
  // Processing start
  //
  if (Option->tag == CB_TAG_CFR_OPTION_VARCHAR) {
    QuestionIdVarStoreId = CFR_COMPONENT_START + Option->object_id;

    if (CfrDefaultValue->data_length > 1) {
      CfrConvertVarBinaryToStrings (CfrDefaultValue, &HiiDefaultValue, &HiiDefaultValueId);
      HiiDefaultValueLengthChars = CfrDefaultValue->data_length;
    } else {
      HiiDefaultValue = HiiGetString (mSetupMenuPrivate.HiiHandle, STRING_TOKEN (STR_INVALID_STRING), NULL);
      HiiDefaultValueId = STRING_TOKEN (STR_INVALID_STRING);
      HiiDefaultValueLengthChars = StrLen (HiiDefaultValue) + 1;
    }

    CfrProduceStorageForOption (
      CfrOptionName,
      HiiDefaultValue,
      HiiDefaultValueLengthChars * sizeof (CHAR16),
      Option->flags,
      StartOpCodeHandle,
      QuestionIdVarStoreId
      );

    if (HiiDefaultValue != NULL) {
      FreePool (HiiDefaultValue);
    }
  }

  if (Option->dependency_id) {
    CfrProduceHiiForDependency (
      StartOpCodeHandle,
      CFR_COMPONENT_START + Option->dependency_id,
      DepValues,
      NumDepValues
      );
  }

  if (Option->flags & CFR_OPTFLAG_SUPPRESS) {
    CfrProduceHiiForFlags (StartOpCodeHandle, EFI_IFR_SUPPRESS_IF_OP);
  }
  if (Option->flags & (CFR_OPTFLAG_INACTIVE | CFR_OPTFLAG_READONLY)) {
    CfrProduceHiiForFlags (StartOpCodeHandle, EFI_IFR_GRAY_OUT_IF_OP);
  }

  CfrConvertVarBinaryToStrings (CfrDisplayName, &HiiDisplayString, &HiiDisplayStringId);
  FreePool (HiiDisplayString);

  if (CfrHelpText != NULL) {
    CfrConvertVarBinaryToStrings (CfrHelpText, &HiiHelpText, &HiiHelpTextId);
    FreePool (HiiHelpText);
  } else {
    HiiHelpTextId = STRING_TOKEN (STR_EMPTY_STRING);
  }

  //
  // Create HII opcodes, processing complete.
  //
  if (Option->tag == CB_TAG_CFR_OPTION_VARCHAR) {
    QuestionFlags = EFI_IFR_FLAG_RESET_REQUIRED;
    if (Option->flags & CFR_OPTFLAG_READONLY) {
      QuestionFlags |= EFI_IFR_FLAG_READ_ONLY;
    }

    DefaultOpCodeHandle = HiiAllocateOpCodeHandle ();
    ASSERT (DefaultOpCodeHandle != NULL);

    TempHiiBuffer = HiiCreateDefaultOpCode (
                      DefaultOpCodeHandle,
                      EFI_HII_DEFAULT_CLASS_STANDARD,
                      EFI_IFR_TYPE_NUM_SIZE_16,
                      HiiDefaultValueId
                      );
    ASSERT (TempHiiBuffer != NULL);

    // TODO: User can adjust length of string?
    TempHiiBuffer = HiiCreateStringOpCode (
                      StartOpCodeHandle,
                      QuestionIdVarStoreId,
                      QuestionIdVarStoreId,
                      0x0,
                      HiiDisplayStringId,
                      HiiHelpTextId,
                      QuestionFlags,
                      0,
                      HiiDefaultValueLengthChars - 1,
                      HiiDefaultValueLengthChars - 1,
                      DefaultOpCodeHandle
                      );
    ASSERT (TempHiiBuffer != NULL);

    HiiFreeOpCodeHandle (DefaultOpCodeHandle);
  } else if (Option->tag == CB_TAG_CFR_OPTION_COMMENT) {
    TempHiiBuffer = HiiCreateTextOpCode (
                      StartOpCodeHandle,
                      HiiDisplayStringId,
                      HiiHelpTextId,
                      STRING_TOKEN (STR_EMPTY_STRING)
                      );
    ASSERT (TempHiiBuffer != NULL);
  }

  if (Option->flags & (CFR_OPTFLAG_INACTIVE | CFR_OPTFLAG_READONLY)) {
    TempHiiBuffer = HiiCreateEndOpCode (StartOpCodeHandle);
    ASSERT (TempHiiBuffer != NULL);
  }
  if (Option->flags & CFR_OPTFLAG_SUPPRESS) {
    TempHiiBuffer = HiiCreateEndOpCode (StartOpCodeHandle);
    ASSERT (TempHiiBuffer != NULL);
  }

  if (Option->dependency_id) {
    TempHiiBuffer = HiiCreateEndOpCode (StartOpCodeHandle);
    ASSERT (TempHiiBuffer != NULL);
  }

  ASSERT (OptionProcessedLength == Option->size);
  *ProcessedLength += Option->size;
}

STATIC CONST EFI_STRING_ID  mSubFormTitleTokens[CFR_MAX_SUBFORMS] = {
  STRING_TOKEN (STR_CFR_SUBFORM_0_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_1_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_2_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_3_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_4_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_5_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_6_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_7_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_8_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_9_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_10_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_11_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_12_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_13_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_14_TITLE),
  STRING_TOKEN (STR_CFR_SUBFORM_15_TITLE),
};

/**
  Populate the body of a CFR form tree into TargetOpCodeHandle.
**/
STATIC
VOID
CfrPopulateFormBody (
  IN CFR_OPTION_FORM  *CfrFormHob,
  IN UINTN            InitialProcessedLength,
  IN VOID             *TargetOpCodeHandle
  )
{
  UINTN            ProcessedLength;
  CFR_OPTION_FORM  *CfrFormData;

  ProcessedLength = InitialProcessedLength;
  while (ProcessedLength < CfrFormHob->size) {
    CfrFormData = (CFR_OPTION_FORM *)((UINT8 *)CfrFormHob + ProcessedLength);

    switch (CfrFormData->tag) {
      case CB_TAG_CFR_OPTION_FORM:
        DEBUG ((DEBUG_INFO, "CFR: Nested form, will produce subtitle\n"));
        CfrProcessFormOption (
          (CFR_OPTION_FORM *)CfrFormData,
          TargetOpCodeHandle,
          &ProcessedLength
          );
        break;
      case CB_TAG_CFR_OPTION_ENUM:
      case CB_TAG_CFR_OPTION_NUMBER:
      case CB_TAG_CFR_OPTION_BOOL:
        CfrProcessNumericOption (
          (CFR_OPTION_NUMERIC *)CfrFormData,
          TargetOpCodeHandle,
          &ProcessedLength
          );
        break;
      case CB_TAG_CFR_OPTION_VARCHAR:
      case CB_TAG_CFR_OPTION_COMMENT:
        CfrProcessCharacterOption (
          (CFR_OPTION_VARCHAR *)CfrFormData,
          TargetOpCodeHandle,
          &ProcessedLength
          );
        break;
      default:
        DEBUG ((
          DEBUG_ERROR,
          "CFR: Offset 0x%x - Unexpected entry 0x%x (size 0x%x)!\n",
          ProcessedLength,
          CfrFormData->tag,
          CfrFormData->size
          ));
        ProcessedLength += CfrFormData->size;
        break;
    }
  }
}

/**
  Create runtime components by splitting each top-level CFR form into its own
  dedicated sub-form page.

**/
VOID
EFIAPI
CfrCreateRuntimeComponents (
  VOID
  )
{
  VOID                *RootStartHandle;
  VOID                *RootEndHandle;
  EFI_IFR_GUID_LABEL  *RootStartLabel;
  EFI_IFR_GUID_LABEL  *RootEndLabel;
  EFI_HOB_GUID_TYPE   *GuidHob;
  CFR_OPTION_FORM     *CfrFormHob;
  UINTN               SubFormIndex;
  EFI_STATUS          Status;
  UINT8               *TempHiiBuffer;

  mCfrDepNodeCount = 0;

  RootStartHandle = HiiAllocateOpCodeHandle ();
  ASSERT (RootStartHandle != NULL);

  RootEndHandle = HiiAllocateOpCodeHandle ();
  ASSERT (RootEndHandle != NULL);

  RootStartLabel = (EFI_IFR_GUID_LABEL *)HiiCreateGuidOpCode (
                                           RootStartHandle,
                                           &gEfiIfrTianoGuid,
                                           NULL,
                                           sizeof (EFI_IFR_GUID_LABEL)
                                           );
  ASSERT (RootStartLabel != NULL);
  RootStartLabel->ExtendOpCode = EFI_IFR_EXTEND_OP_LABEL;
  RootStartLabel->Number       = LABEL_RT_COMP_START;

  RootEndLabel = (EFI_IFR_GUID_LABEL *)HiiCreateGuidOpCode (
                                         RootEndHandle,
                                         &gEfiIfrTianoGuid,
                                         NULL,
                                         sizeof (EFI_IFR_GUID_LABEL)
                                         );
  ASSERT (RootEndLabel != NULL);
  RootEndLabel->ExtendOpCode = EFI_IFR_EXTEND_OP_LABEL;
  RootEndLabel->Number       = LABEL_RT_COMP_END;

  SubFormIndex = 0;
  GuidHob      = GetFirstGuidHob (&gEfiCfrSetupMenuFormGuid);
  while (GuidHob != NULL) {
    CfrFormHob = GET_GUID_HOB_DATA (GuidHob);

    if (SubFormIndex < CFR_MAX_SUBFORMS) {
      UINTN               FormHeaderLength;
      CFR_VARBINARY       *CfrFormName;
      CFR_VARBINARY       *CfrDepValues;
      UINT32              *DepValues;
      UINT32              NumDepValues;
      CHAR16              *HiiFormNameString;
      EFI_STRING_ID       TitleToken;
      EFI_FORM_ID         SubFormId;
      VOID                *SubStartHandle;
      VOID                *SubEndHandle;
      EFI_IFR_GUID_LABEL  *SubStartLabel;
      EFI_IFR_GUID_LABEL  *SubEndLabel;

      FormHeaderLength = sizeof (CFR_OPTION_FORM);
      CfrFormName      = CfrExtractVarBinary ((UINT8 *)CfrFormHob, &FormHeaderLength, CB_TAG_CFR_VARCHAR_UI_NAME);
      ASSERT (CfrFormName != NULL);

      DepValues    = NULL;
      NumDepValues = 0;
      CfrDepValues = CfrExtractVarBinary ((UINT8 *)CfrFormHob, &FormHeaderLength, CB_TAG_CFR_DEP_VALUES);
      if (CfrDepValues != NULL) {
        CfrConvertVarBinaryToUint32Array (CfrDepValues, &DepValues, &NumDepValues);
      }

      HiiFormNameString = NULL;
      CfrConvertVarBinaryToStrings (CfrFormName, &HiiFormNameString, NULL);
      TitleToken = mSubFormTitleTokens[SubFormIndex];
      HiiSetString (mSetupMenuPrivate.HiiHandle, TitleToken, HiiFormNameString, NULL);
      FreePool (HiiFormNameString);

      SubFormId = (EFI_FORM_ID)(CFR_SUBFORM_ID_BASE + SubFormIndex);

      if (CfrFormHob->dependency_id) {
        CfrProduceHiiForDependency (
          RootStartHandle,
          CFR_COMPONENT_START + CfrFormHob->dependency_id,
          DepValues,
          NumDepValues
          );
      }

      if (CfrFormHob->flags & CFR_OPTFLAG_SUPPRESS) {
        CfrProduceHiiForFlags (RootStartHandle, EFI_IFR_SUPPRESS_IF_OP);
      }

      if (CfrFormHob->flags & CFR_OPTFLAG_INACTIVE) {
        CfrProduceHiiForFlags (RootStartHandle, EFI_IFR_GRAY_OUT_IF_OP);
      }

      TempHiiBuffer = HiiCreateGotoOpCode (
                        RootStartHandle,
                        SubFormId,
                        TitleToken,
                        STRING_TOKEN (STR_CFR_SUBFORM_HELP),
                        0,
                        (EFI_QUESTION_ID)(CFR_GOTO_QUESTION_BASE + SubFormIndex)
                        );
      ASSERT (TempHiiBuffer != NULL);

      if (CfrFormHob->flags & CFR_OPTFLAG_INACTIVE) {
        HiiCreateEndOpCode (RootStartHandle);
      }

      if (CfrFormHob->flags & CFR_OPTFLAG_SUPPRESS) {
        HiiCreateEndOpCode (RootStartHandle);
      }

      if (CfrFormHob->dependency_id) {
        HiiCreateEndOpCode (RootStartHandle);
      }

      SubStartHandle = HiiAllocateOpCodeHandle ();
      SubEndHandle   = HiiAllocateOpCodeHandle ();
      ASSERT ((SubStartHandle != NULL) && (SubEndHandle != NULL));

      SubStartLabel = (EFI_IFR_GUID_LABEL *)HiiCreateGuidOpCode (
                                              SubStartHandle,
                                              &gEfiIfrTianoGuid,
                                              NULL,
                                              sizeof (EFI_IFR_GUID_LABEL)
                                              );
      SubEndLabel = (EFI_IFR_GUID_LABEL *)HiiCreateGuidOpCode (
                                            SubEndHandle,
                                            &gEfiIfrTianoGuid,
                                            NULL,
                                            sizeof (EFI_IFR_GUID_LABEL)
                                            );
      ASSERT ((SubStartLabel != NULL) && (SubEndLabel != NULL));
      SubStartLabel->ExtendOpCode = EFI_IFR_EXTEND_OP_LABEL;
      SubStartLabel->Number       = (UINT16)(LABEL_SUBFORM_START_BASE + SubFormIndex);
      SubEndLabel->ExtendOpCode   = EFI_IFR_EXTEND_OP_LABEL;
      SubEndLabel->Number         = (UINT16)(LABEL_SUBFORM_END_BASE + SubFormIndex);

      CfrPopulateFormBody (CfrFormHob, FormHeaderLength, SubStartHandle);

      Status = HiiUpdateForm (
                 mSetupMenuPrivate.HiiHandle,
                 &mSetupMenuFormsetGuid,
                 SubFormId,
                 SubStartHandle,
                 SubEndHandle
                 );
      ASSERT_EFI_ERROR (Status);

      HiiFreeOpCodeHandle (SubStartHandle);
      HiiFreeOpCodeHandle (SubEndHandle);
      SubFormIndex++;
    } else {
      UINTN  ProcessedLength = 0;

      CfrProcessFormOption (CfrFormHob, RootStartHandle, &ProcessedLength);
      CfrPopulateFormBody (CfrFormHob, ProcessedLength, RootStartHandle);
    }

    GuidHob = GetNextGuidHob (&gEfiCfrSetupMenuFormGuid, GET_NEXT_HOB (GuidHob));
  }

  Status = HiiUpdateForm (
             mSetupMenuPrivate.HiiHandle,
             &mSetupMenuFormsetGuid,
             SETUP_MENU_FORM_ID,
             RootStartHandle,
             RootEndHandle
             );
  ASSERT_EFI_ERROR (Status);

  HiiFreeOpCodeHandle (RootStartHandle);
  HiiFreeOpCodeHandle (RootEndHandle);
}
