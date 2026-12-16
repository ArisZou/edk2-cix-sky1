/** @file
  Open-source CIX Sky1 OPN (Ordering Part Number) library.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/OpnLib.h>

#define CIX_SIP_SVC_EFUSE_READ  0xBE000009
#define OPN_EFUSE_BYTE_OFFSET   0x4DC
#define OPN_EFUSE_BYTE_LEN      8
#define PROCESS_VER_STR_BYTES   64

STATIC CONST CHAR8  *CONST  mSegmentCodeTypes[] = {
  "A", "P", "E", "F", "H", "G", "D", "S", "X", "W", "C"
};

typedef struct {
  UINT16         Code;
  CONST CHAR8    *Name;
} MODEL_CODE_ENTRY;

STATIC CONST MODEL_CODE_ENTRY  mModelCodeTypes[] = {
  { 0x8180, "8180" },
  { 0x8160, "8160" },
  { 0x6180, "6180" },
  { 0x6188, "6188" },
  { 0x6187, "6187" },
};

/**
  Read 8-byte OPN information from eFuse via TF-A SMC.

  @param[out] OpnInfo  Pointer to receive the 64-bit OPN value.

  @retval EFI_SUCCESS      OPN read successfully.
  @retval EFI_UNSUPPORTED  SMC call returned failure.
**/
EFI_STATUS
GetOpnInfo (
  OUT UINTN  *OpnInfo
  )
{
  ARM_SMC_ARGS  SmcArgs;
  UINTN         Index;
  UINT8         *OpnBytes;

  OpnBytes = (UINT8 *)OpnInfo;
  for (Index = 0; Index < OPN_EFUSE_BYTE_LEN; Index++) {
    SmcArgs.Arg0 = CIX_SIP_SVC_EFUSE_READ;
    SmcArgs.Arg1 = OPN_EFUSE_BYTE_OFFSET + Index;
    SmcArgs.Arg2 = 1;
    ArmCallSmc (&SmcArgs);
    if (SmcArgs.Arg0 == 0) {
      return EFI_UNSUPPORTED;
    }

    OpnBytes[Index] = (UINT8)SmcArgs.Arg1;
  }

  return EFI_SUCCESS;
}

/**
  Map OPN segment code (bits [56:52]) to its ASCII character string.

  @param[in] SegmentCode  5-bit segment code from OPN.

  @return Pointer to segment code string, or NULL if invalid.
**/
STATIC
CONST CHAR8 *
LookupSegmentCode (
  IN UINTN  SegmentCode
  )
{
  if ((SegmentCode >= 1) && (SegmentCode <= 9)) {
    return mSegmentCodeTypes[SegmentCode - 1];
  }

  if (SegmentCode == 16) {
    return mSegmentCodeTypes[9];
  }

  if (SegmentCode == 17) {
    return mSegmentCodeTypes[10];
  }

  return NULL;
}

/**
  Map OPN model code (bits [51:36]) to its ASCII string.

  @param[in] ModelCode  16-bit model code from OPN.

  @return Pointer to model code string, or NULL if unknown.
**/
STATIC
CONST CHAR8 *
LookupModelCode (
  IN UINT16  ModelCode
  )
{
  UINTN  Index;

  for (Index = 0; Index < ARRAY_SIZE (mModelCodeTypes); Index++) {
    if (mModelCodeTypes[Index].Code == ModelCode) {
      return mModelCodeTypes[Index].Name;
    }
  }

  return NULL;
}

/**
  Allocate and format the processor version Unicode string from OPN eFuse data.

  @param[in,out] ProcessVersion  On return, points to an allocated Unicode string.

  @retval EFI_SUCCESS           Version string formatted successfully.
  @retval EFI_OUT_OF_RESOURCES  Failed to allocate output buffer.
  @retval EFI_NOT_FOUND         Unrecognized segment or model code in OPN.
  @retval EFI_UNSUPPORTED       Failed to read OPN from eFuse.
**/
EFI_STATUS
EFIAPI
GetProcessVersion (
  IN OUT CHAR16  **ProcessVersion
  )
{
  EFI_STATUS   Status;
  UINTN        OpnInfo;
  CHAR8        AsciiStr[32];
  CONST CHAR8  *SegmentStr;
  CONST CHAR8  *ModelStr;
  UINTN        SegmentCode;
  UINT16       ModelCode;

  ZeroMem (AsciiStr, sizeof (AsciiStr));
  *ProcessVersion = AllocateZeroPool (PROCESS_VER_STR_BYTES);
  if (*ProcessVersion == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  AsciiStrCatS (AsciiStr, sizeof (AsciiStr), "CIX P1 C");

  Status = GetOpnInfo (&OpnInfo);
  if (EFI_ERROR (Status)) {
    FreePool (*ProcessVersion);
    return Status;
  }

  SegmentCode = (OpnInfo >> 52) & 0x1F;
  SegmentStr  = LookupSegmentCode (SegmentCode);
  if (SegmentStr == NULL) {
    FreePool (*ProcessVersion);
    return EFI_NOT_FOUND;
  }

  AsciiStrCatS (AsciiStr, sizeof (AsciiStr), SegmentStr);

  ModelCode = (UINT16)((OpnInfo >> 36) & 0xFFFF);
  ModelStr  = LookupModelCode (ModelCode);
  if (ModelStr == NULL) {
    FreePool (*ProcessVersion);
    return EFI_NOT_FOUND;
  }

  AsciiStrCatS (AsciiStr, sizeof (AsciiStr), ModelStr);
  AsciiStrToUnicodeStrS (
    AsciiStr,
    *ProcessVersion,
    PROCESS_VER_STR_BYTES / sizeof (CHAR16)
    );

  return EFI_SUCCESS;
}
