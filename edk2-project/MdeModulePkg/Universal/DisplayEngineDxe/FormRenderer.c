/** @file
  Modular graphical HII Form Renderer implementation.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Base.h>
#include <Uefi/UefiInternalFormRepresentation.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/HiiLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Protocol/DisplayProtocol.h>
#include <Protocol/FormBrowserEx.h>
#include <Protocol/HiiDatabase.h>
#include <Protocol/HiiPopup.h>
#include <Protocol/Smbios.h>
#include <Protocol/BlockIo.h>
#include <Protocol/NvmExpressPassthru.h>
#include <Protocol/SimpleNetwork.h>
#include <Guid/GlobalVariable.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

#include "FormRenderer.h"
#include "Canvas.h"
#include "Font.h"
#include "Input.h"
#include "Localization.h"
#include "Telemetry.h"
#include "Theme.h"

#define MAX_VISIBLE_STATEMENTS  256
#define MAX_ONE_OF_OPTIONS      128

STATIC GUI_CANVAS  mCanvas;
STATIC BOOLEAN     mCanvasReady = FALSE;
STATIC CONST GUI_CHROME_STRINGS  *mChrome = NULL;
STATIC BOOLEAN     mFormModified = FALSE;

#define MAX_BREADCRUMBS  12

typedef struct {
  EFI_GUID        FormSetGuid;
  EFI_HII_HANDLE  HiiHandle;
  UINT16          FormId;
  CHAR16          Title[128];
} GUI_BREADCRUMB;

STATIC GUI_BREADCRUMB  mBreadcrumbs[MAX_BREADCRUMBS];
STATIC UINTN           mBreadcrumbCount = 0;

#define SEARCH_MAX_HOPS          8
#define SEARCH_MAX_DEPTH         6
#define SEARCH_MAX_ENTRIES       1024
#define SEARCH_MAX_FORMS         256
#define SEARCH_MAX_BFS_QUEUE     256
#define SEARCH_NAV_STEP_BUDGET   12
#define SEARCH_PATH_CHARS        160

typedef struct {
  EFI_GUID         TargetFormSetGuid;
  UINT16           TargetFormId;
  EFI_QUESTION_ID  QuestionId;
} GUI_SEARCH_HOP;

typedef struct {
  BOOLEAN          IsCurrentForm;
  UINTN            LocalItemIndex;
  UINTN            ExitCount;
  UINTN            HopCount;
  GUI_SEARCH_HOP   Hops[SEARCH_MAX_HOPS];
  EFI_GUID         DestFormSetGuid;
  UINT16           DestFormId;
  EFI_QUESTION_ID  DestQuestionId;
} GUI_SEARCH_TARGET;

typedef struct {
  GUI_SEARCH_TARGET  Target;
  CHAR16             *Prompt;
  CHAR16             *Help;
  CHAR16             *Path;
} GUI_SEARCH_ENTRY;

typedef struct {
  BOOLEAN          Active;
  UINTN            ExitCount;
  UINTN            HopCount;
  UINTN            NextHop;
  GUI_SEARCH_HOP   Hops[SEARCH_MAX_HOPS];
  EFI_GUID         DestFormSetGuid;
  UINT16           DestFormId;
  EFI_QUESTION_ID  DestQuestionId;
  UINTN            StepBudget;
  BOOLEAN          HasLastForm;
  EFI_GUID         LastFormSetGuid;
  EFI_HII_HANDLE   LastHiiHandle;
  UINT16           LastFormId;
} GUI_PENDING_NAV;

STATIC GUI_PENDING_NAV  mPendingNav;

STATIC CONST EFI_GUID  mFrontPageFormSetGuid = {
  0x9e0c30bc, 0x3f06, 0x4ba6, { 0x82, 0x88, 0x09, 0x17, 0x9b, 0x85, 0x5d, 0xbe }
};

typedef struct {
  CHAR16   Cpu[160];
  CHAR16   Board[160];
  CHAR16   Ram[64];
  CHAR16   Bios[128];
  CHAR16   Network[128];
  CHAR16   Language[32];
  UINTN    StorageCount;
  BOOLEAN  HasNvme;
  INTN     SecureBootState;
} GUI_SYSTEM_SUMMARY;

STATIC GUI_SYSTEM_SUMMARY  mSystemSummary;
STATIC BOOLEAN             mShowSystemSummary = FALSE;

STATIC
VOID
DrawStringEllipsis (
  IN OUT GUI_CANVAS                     *Canvas,
  IN     INTN                           X,
  IN     INTN                           Y,
  IN     CONST CHAR16                   *Str,
  IN     INTN                           MaxWidth,
  IN     INTN                           Scale,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  );

STATIC
BOOLEAN
BreadcrumbMatchesForm (
  IN CONST GUI_BREADCRUMB           *Entry,
  IN CONST FORM_DISPLAY_ENGINE_FORM *FormData
  )
{
  if (Entry->FormId != FormData->FormId) {
    return FALSE;
  }

  if (CompareGuid (&Entry->FormSetGuid, &FormData->FormSetGuid)) {
    return TRUE;
  }

  //
  // Fall back to the HII handle when a FormSet did not provide a GUID.
  // This also keeps refreshes from duplicating an entry if the FormSet GUID
  // is regenerated while the HII handle stays the same.
  //
  if (IsZeroGuid (&Entry->FormSetGuid) || IsZeroGuid (&FormData->FormSetGuid)) {
    return (Entry->HiiHandle == FormData->HiiHandle);
  }

  return FALSE;
}

STATIC
VOID
UpdateBreadcrumbTrail (
  IN FORM_DISPLAY_ENGINE_FORM  *FormData,
  IN CONST CHAR16              *Title
  )
{
  UINTN           Idx;
  UINTN           Match;
  GUI_BREADCRUMB  *Entry;

  Match = MAX_UINTN;
  for (Idx = 0; Idx < mBreadcrumbCount; Idx++) {
    if (BreadcrumbMatchesForm (&mBreadcrumbs[Idx], FormData)) {
      Match = Idx;
      break;
    }
  }

  if (Match != MAX_UINTN) {
    //
    // The form is already on the trail (a refresh, language switch, or
    // navigation back to an ancestor). Unwind to it and refresh its title
    // instead of pushing a duplicate entry.
    //
    mBreadcrumbCount = Match + 1;
  } else {
    if (mBreadcrumbCount >= MAX_BREADCRUMBS) {
      for (Idx = 1; Idx < mBreadcrumbCount; Idx++) {
        CopyMem (&mBreadcrumbs[Idx - 1], &mBreadcrumbs[Idx], sizeof (GUI_BREADCRUMB));
      }
      mBreadcrumbCount--;
    }
    mBreadcrumbCount++;
  }

  Entry = &mBreadcrumbs[mBreadcrumbCount - 1];
  CopyGuid (&Entry->FormSetGuid, &FormData->FormSetGuid);
  Entry->HiiHandle = FormData->HiiHandle;
  Entry->FormId    = FormData->FormId;
  UnicodeSPrint (Entry->Title, sizeof (Entry->Title), L"%s", (Title != NULL) ? Title : L"UEFI Setup");
}

STATIC
VOID
PopBreadcrumb (
  IN FORM_DISPLAY_ENGINE_FORM  *FormData
  )
{
  if ((mBreadcrumbCount == 0) ||
      !BreadcrumbMatchesForm (&mBreadcrumbs[mBreadcrumbCount - 1], FormData))
  {
    return;
  }

  mBreadcrumbCount--;
}

STATIC
VOID
DrawBreadcrumbTrail (
  IN INTN                           X,
  IN INTN                           Y,
  IN INTN                           MaxWidth,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  LastColor
  )
{
  CONST CHAR16  *Sep = L" > ";
  CONST CHAR16  *Ellipsis = L"...";
  INTN          SepW;
  INTN          EllipsisW;
  INTN          TotalW;
  UINTN         Start;
  UINTN         Idx;
  INTN          CurX;
  BOOLEAN       ShowPrefix;

  if ((mBreadcrumbCount == 0) || (MaxWidth <= 0)) {
    return;
  }

  SepW      = FontMeasureString (Sep, LAYOUT_FONT_SCALE);
  EllipsisW = FontMeasureString (Ellipsis, LAYOUT_FONT_SCALE);
  Start     = 0;

  for (;;) {
    TotalW = (Start > 0) ? (EllipsisW + SepW) : 0;
    for (Idx = Start; Idx < mBreadcrumbCount; Idx++) {
      if (Idx > Start) {
        TotalW += SepW;
      }
      TotalW += FontMeasureString (mBreadcrumbs[Idx].Title, LAYOUT_FONT_SCALE);
    }
    if ((TotalW <= MaxWidth) || ((Start + 1) >= mBreadcrumbCount)) {
      break;
    }
    Start++;
  }

  ShowPrefix = (Start > 0);
  if (ShowPrefix) {
    INTN  LastW = FontMeasureString (mBreadcrumbs[mBreadcrumbCount - 1].Title, LAYOUT_FONT_SCALE);
    if ((EllipsisW + SepW + LastW) > MaxWidth) {
      ShowPrefix = FALSE;
    }
  }

  CurX = X;
  if (ShowPrefix) {
    FontDrawString (&mCanvas, CurX, Y, Ellipsis, LAYOUT_FONT_SCALE, COLOR_TEXT_DIM);
    CurX += EllipsisW;
    FontDrawString (&mCanvas, CurX, Y, Sep, LAYOUT_FONT_SCALE, COLOR_TEXT_DIM);
    CurX += SepW;
  }

  for (Idx = Start; Idx < mBreadcrumbCount; Idx++) {
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color;
    INTN                           SegMaxW;
    INTN                           SegW;

    if (Idx > Start) {
      if ((CurX + SepW) > (X + MaxWidth)) {
        break;
      }
      FontDrawString (&mCanvas, CurX, Y, Sep, LAYOUT_FONT_SCALE, COLOR_TEXT_DIM);
      CurX += SepW;
    }

    SegMaxW = (X + MaxWidth) - CurX;
    if (SegMaxW <= 0) {
      break;
    }
    Color = (Idx + 1 == mBreadcrumbCount) ? LastColor : COLOR_TEXT_SECONDARY;
    SegW  = FontMeasureString (mBreadcrumbs[Idx].Title, LAYOUT_FONT_SCALE);
    DrawStringEllipsis (&mCanvas, CurX, Y, mBreadcrumbs[Idx].Title, SegMaxW, LAYOUT_FONT_SCALE, Color);
    CurX += (SegW < SegMaxW) ? SegW : SegMaxW;
  }
}

STATIC
EFI_STATUS
EnsureGuiReady (
  VOID
  )
{
  EFI_STATUS  Status;

  if (mCanvasReady) {
    return EFI_SUCCESS;
  }

  Status = CanvasInit (&mCanvas);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  FontInit ();
  InputInit (mCanvas.Width, mCanvas.Height);
  mCanvasReady = TRUE;
  return EFI_SUCCESS;
}

STATIC
CHAR16
LowerChar16 (
  IN CHAR16  Ch
  )
{
  if ((Ch >= L'A') && (Ch <= L'Z')) {
    return (CHAR16)(Ch - L'A' + L'a');
  }
  return Ch;
}

STATIC
BOOLEAN
WideContainsNoCase (
  IN CONST CHAR16  *Haystack,
  IN CONST CHAR16  *Needle
  )
{
  UINTN  I;
  UINTN  J;

  if ((Haystack == NULL) || (Needle == NULL) || (*Needle == L'\0')) {
    return FALSE;
  }

  for (I = 0; Haystack[I] != L'\0'; I++) {
    for (J = 0; Needle[J] != L'\0'; J++) {
      if (Haystack[I + J] == L'\0') {
        return FALSE;
      }
      if (LowerChar16 (Haystack[I + J]) != LowerChar16 (Needle[J])) {
        break;
      }
    }
    if (Needle[J] == L'\0') {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
BOOLEAN
WideEqualsTrimmedNoCase (
  IN CONST CHAR16  *Str,
  IN CONST CHAR16  *Target
  )
{
  UINTN  Start;
  UINTN  End;
  UINTN  Idx;

  if ((Str == NULL) || (Target == NULL)) {
    return FALSE;
  }

  Start = 0;
  while ((Str[Start] == L' ') || (Str[Start] == L'\t')) {
    Start++;
  }

  End = StrLen (Str);
  while ((End > Start) && ((Str[End - 1] == L' ') || (Str[End - 1] == L'\t') || (Str[End - 1] == L'.'))) {
    End--;
  }

  for (Idx = 0; Target[Idx] != L'\0'; Idx++) {
    if ((Start + Idx) >= End) {
      return FALSE;
    }
    if (LowerChar16 (Str[Start + Idx]) != LowerChar16 (Target[Idx])) {
      return FALSE;
    }
  }

  return (Start + Idx) == End;
}

STATIC
BOOLEAN
IsBlankString (
  IN CONST CHAR16  *Str
  )
{
  if (Str == NULL) {
    return TRUE;
  }

  while (*Str != L'\0') {
    if ((*Str != L' ') && (*Str != L'\t') && (*Str != L'\r') && (*Str != L'\n')) {
      return FALSE;
    }
    Str++;
  }

  return TRUE;
}

STATIC
BOOLEAN
IsLegacyBackEntry (
  IN CONST CHAR16  *Prompt
  )
{
  if (Prompt == NULL) {
    return FALSE;
  }

  if (WideContainsNoCase (Prompt, L"press esc to exit") ||
      WideContainsNoCase (Prompt, L"press <esc>") ||
      WideContainsNoCase (Prompt, L"return to main menu") ||
      WideContainsNoCase (Prompt, L"return to previous") ||
      WideContainsNoCase (Prompt, L"back to main menu") ||
      WideContainsNoCase (Prompt, L"commit changes and exit") ||
      WideContainsNoCase (Prompt, L"discard changes and exit") ||
      WideContainsNoCase (Prompt, L"go back to main page") ||
      WideContainsNoCase (Prompt, L"go back to previous") ||
      WideContainsNoCase (Prompt, L"to choose a boot option") ||
      WideEqualsTrimmedNoCase (Prompt, L"discard & exit"))
  {
    return TRUE;
  }

  if (WideEqualsTrimmedNoCase (Prompt, L"exit") ||
      WideEqualsTrimmedNoCase (Prompt, L"exit form") ||
      WideEqualsTrimmedNoCase (Prompt, L"back"))
  {
    return TRUE;
  }

  return FALSE;
}

STATIC
VOID
GetStatementHeader (
  IN  FORM_DISPLAY_ENGINE_STATEMENT  *Stmt,
  OUT EFI_STRING_ID                  *Prompt,
  OUT EFI_STRING_ID                  *Help,
  OUT EFI_STRING_ID                  *TextTwo
  )
{
  EFI_IFR_STATEMENT_HEADER  *Hdr;

  *Prompt  = 0;
  *Help    = 0;
  *TextTwo = 0;
  if ((Stmt == NULL) || (Stmt->OpCode == NULL)) {
    return;
  }

  Hdr     = (EFI_IFR_STATEMENT_HEADER *)((UINT8 *)Stmt->OpCode + sizeof (EFI_IFR_OP_HEADER));
  *Prompt = Hdr->Prompt;
  *Help   = Hdr->Help;

  if (Stmt->OpCode->OpCode == EFI_IFR_TEXT_OP) {
    EFI_IFR_TEXT  *TextOp = (EFI_IFR_TEXT *)Stmt->OpCode;
    *TextTwo = TextOp->TextTwo;
  }
}

STATIC
BOOLEAN
IsStatementSelectable (
  IN FORM_DISPLAY_ENGINE_STATEMENT  *Stmt
  )
{
  UINT8  Op;

  if ((Stmt == NULL) || (Stmt->OpCode == NULL)) {
    return FALSE;
  }

  Op = Stmt->OpCode->OpCode;
  if (Op == EFI_IFR_SUBTITLE_OP) {
    return FALSE;
  }

  if (Op == EFI_IFR_TEXT_OP) {
    EFI_IFR_QUESTION_HEADER  *QHdr = (EFI_IFR_QUESTION_HEADER *)((UINT8 *)Stmt->OpCode + sizeof (EFI_IFR_OP_HEADER));
    return ((QHdr->Flags & EFI_IFR_FLAG_CALLBACK) != 0);
  }

  return TRUE;
}

#define MODAL_MARGIN  16

STATIC
VOID
DrawStringEllipsis (
  IN OUT GUI_CANVAS                     *Canvas,
  IN     INTN                           X,
  IN     INTN                           Y,
  IN     CONST CHAR16                   *Str,
  IN     INTN                           MaxWidth,
  IN     INTN                           Scale,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  CHAR16  Buf[256];
  UINTN   Len;

  if ((Canvas == NULL) || (Str == NULL) || (MaxWidth <= 0)) {
    return;
  }

  if (FontMeasureString (Str, Scale) <= MaxWidth) {
    FontDrawString (Canvas, X, Y, Str, Scale, Color);
    return;
  }

  UnicodeSPrint (Buf, sizeof (Buf), L"%s", Str);
  Len = StrLen (Buf);
  while (Len > 0) {
    Len--;
    if ((Len + 3) < ARRAY_SIZE (Buf)) {
      Buf[Len]     = L'.';
      Buf[Len + 1] = L'.';
      Buf[Len + 2] = L'.';
      Buf[Len + 3] = L'\0';
      if (FontMeasureString (Buf, Scale) <= MaxWidth) {
        FontDrawString (Canvas, X, Y, Buf, Scale, Color);
        return;
      }
    }
    Buf[Len] = L'\0';
  }
}

STATIC
VOID
DrawCenteredClipped (
  IN INTN                           X,
  IN INTN                           Y,
  IN INTN                           W,
  IN INTN                           H,
  IN CONST CHAR16                   *Str,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN  TextW;

  if ((Str == NULL) || (W <= 0) || (H <= 0)) {
    return;
  }

  TextW = FontMeasureString (Str, 1);
  if (TextW <= (W - 12)) {
    FontDrawString (&mCanvas, X + (W - TextW) / 2, Y + (H - FontLineHeight ()) / 2, Str, 1, Color);
  } else {
    DrawStringEllipsis (&mCanvas, X + 6, Y + (H - FontLineHeight ()) / 2, Str, W - 12, 1, Color);
  }
}

STATIC
CONST CHAR8 *
SmbiosGetString (
  IN CONST EFI_SMBIOS_TABLE_HEADER  *Record,
  IN UINTN                          StringNumber
  )
{
  CONST CHAR8  *Ptr;
  UINTN        Current;
  UINTN        Guard;

  if ((Record == NULL) || (StringNumber == 0) || (Record->Length < sizeof (SMBIOS_STRUCTURE))) {
    return NULL;
  }

  Ptr = (CONST CHAR8 *)Record + Record->Length;
  for (Current = 1; Current <= StringNumber; Current++) {
    if (*Ptr == '\0') {
      return NULL;
    }
    if (Current == StringNumber) {
      return Ptr;
    }

    Guard = 0;
    while ((*Ptr != '\0') && (Guard < 512)) {
      Ptr++;
      Guard++;
    }
    if (*Ptr == '\0') {
      Ptr++;
    } else {
      return NULL;
    }
  }

  return NULL;
}

STATIC
BOOLEAN
SmbiosCopyString (
  IN  CONST EFI_SMBIOS_TABLE_HEADER  *Record,
  IN  UINTN                          StringNumber,
  OUT CHAR16                         *Dest,
  IN  UINTN                          DestChars
  )
{
  CONST CHAR8  *Src;
  UINTN        Len;

  if ((Dest == NULL) || (DestChars == 0)) {
    return FALSE;
  }
  Dest[0] = L'\0';
  Src = SmbiosGetString (Record, StringNumber);
  if (Src == NULL) {
    return FALSE;
  }

  Len = 0;
  while ((Len + 1 < DestChars) && (Src[Len] != '\0') && (Len < 255)) {
    UINT8  Ch = (UINT8)Src[Len];
    Dest[Len] = ((Ch >= 0x20) && (Ch != 0x7F)) ? (CHAR16)Ch : L' ';
    Len++;
  }
  Dest[Len] = L'\0';
  while ((Len > 0) && (Dest[Len - 1] == L' ')) {
    Len--;
    Dest[Len] = L'\0';
  }

  return (Len > 0);
}

STATIC
VOID
FormatMemorySummary (
  IN  UINT64  TotalMb,
  OUT CHAR16  *Buf,
  IN  UINTN   BufChars
  )
{
  UINT64  Gb;
  UINT64  Rem;
  UINT64  Tenths;

  if ((Buf == NULL) || (BufChars == 0)) {
    return;
  }
  Buf[0] = L'\0';
  if (TotalMb == 0) {
    return;
  }

  if (TotalMb >= 1024) {
    Gb     = TotalMb / 1024;
    Rem    = TotalMb % 1024;
    Tenths = ((Rem * 10) + 512) / 1024;
    if (Tenths >= 10) {
      Gb++;
      Tenths = 0;
    }
    if (Tenths == 0) {
      UnicodeSPrint (Buf, BufChars * sizeof (CHAR16), L"%lu GB", (UINTN)Gb);
    } else {
      UnicodeSPrint (Buf, BufChars * sizeof (CHAR16), L"%lu.%lu GB", (UINTN)Gb, (UINTN)Tenths);
    }
  } else {
    UnicodeSPrint (Buf, BufChars * sizeof (CHAR16), L"%lu MB", (UINTN)TotalMb);
  }
}

STATIC
BOOLEAN
MacAddressIsUsable (
  IN CONST UINT8  *Mac,
  IN UINTN        Size
  )
{
  BOOLEAN  AnyNonZero = FALSE;
  BOOLEAN  AnyNotBroadcast = FALSE;
  UINTN    Idx;

  if ((Mac == NULL) || (Size == 0)) {
    return FALSE;
  }
  for (Idx = 0; Idx < Size; Idx++) {
    if (Mac[Idx] != 0) {
      AnyNonZero = TRUE;
    }
    if (Mac[Idx] != 0xFF) {
      AnyNotBroadcast = TRUE;
    }
  }
  return AnyNonZero && AnyNotBroadcast;
}

STATIC
VOID
FormatMacAddress (
  IN  CONST UINT8  *Mac,
  IN  UINTN        Size,
  OUT CHAR16       *Buf,
  IN  UINTN        BufChars
  )
{
  CONST CHAR16  Hex[] = L"0123456789abcdef";
  UINTN         Idx;
  UINTN         Pos;
  UINTN         Bytes;

  if ((Mac == NULL) || (Buf == NULL) || (BufChars == 0)) {
    return;
  }
  Buf[0] = L'\0';
  Bytes  = (Size > 6) ? 6 : Size;
  Pos    = 0;
  for (Idx = 0; (Idx < Bytes) && ((Pos + 3) < BufChars); Idx++) {
    if (Idx > 0) {
      Buf[Pos++] = L':';
    }
    Buf[Pos++] = Hex[(Mac[Idx] >> 4) & 0x0F];
    Buf[Pos++] = Hex[Mac[Idx] & 0x0F];
  }
  if (Pos < BufChars) {
    Buf[Pos] = L'\0';
  } else {
    Buf[BufChars - 1] = L'\0';
  }
}

STATIC
VOID
CollectSystemSummary (
  VOID
  )
{
  EFI_SMBIOS_PROTOCOL      *Smbios;
  EFI_SMBIOS_TABLE_HEADER  *Record;
  EFI_SMBIOS_HANDLE        Handle;
  EFI_SMBIOS_TYPE          Type;
  EFI_STATUS               Status;
  EFI_HANDLE               *Handles;
  UINTN                    HandleCount;
  UINTN                    Idx;
  UINTN                    Iter;
  UINT64                   TotalMb;
  EFI_BLOCK_IO_PROTOCOL    *BlockIo;
  EFI_SIMPLE_NETWORK_PROTOCOL  *Snp;
  UINT8                    FallbackMac[32];
  UINTN                    FallbackMacSize;
  BOOLEAN                  HaveFallbackMac;
  UINT8                    ChosenMac[32];
  UINTN                    ChosenMacSize;
  BOOLEAN                  HaveMac;
  CHAR8                    LangBuf[32];
  UINTN                    LangSize;
  UINT8                    SecureBootValue;

  ZeroMem (&mSystemSummary, sizeof (mSystemSummary));
  mSystemSummary.SecureBootState = -1;

  //
  // CPU, board, BIOS and RAM come from SMBIOS.
  //
  Smbios = NULL;
  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiSmbiosProtocolGuid, NULL, (VOID **)&Smbios)) && (Smbios != NULL)) {
    Handle = SMBIOS_HANDLE_PI_RESERVED;
    Type   = SMBIOS_TYPE_PROCESSOR_INFORMATION;
    Record = NULL;
    if (!EFI_ERROR (Smbios->GetNext (Smbios, &Handle, &Type, &Record, NULL)) && (Record != NULL) &&
        (Record->Length >= OFFSET_OF (SMBIOS_TABLE_TYPE4, ProcessorVersion) + sizeof (UINT8)))
    {
      SMBIOS_TABLE_TYPE4  *CpuRecord = (SMBIOS_TABLE_TYPE4 *)Record;
      if (!SmbiosCopyString (Record, CpuRecord->ProcessorVersion, mSystemSummary.Cpu, ARRAY_SIZE (mSystemSummary.Cpu))) {
        SmbiosCopyString (Record, CpuRecord->ProcessorManufacturer, mSystemSummary.Cpu, ARRAY_SIZE (mSystemSummary.Cpu));
      }
    }

    Handle = SMBIOS_HANDLE_PI_RESERVED;
    Type   = SMBIOS_TYPE_BASEBOARD_INFORMATION;
    Record = NULL;
    if (!EFI_ERROR (Smbios->GetNext (Smbios, &Handle, &Type, &Record, NULL)) && (Record != NULL) &&
        (Record->Length >= OFFSET_OF (SMBIOS_TABLE_TYPE2, ProductName) + sizeof (UINT8)))
    {
      SMBIOS_TABLE_TYPE2  *BoardRecord = (SMBIOS_TABLE_TYPE2 *)Record;
      if (!SmbiosCopyString (Record, BoardRecord->ProductName, mSystemSummary.Board, ARRAY_SIZE (mSystemSummary.Board))) {
        SmbiosCopyString (Record, BoardRecord->Manufacturer, mSystemSummary.Board, ARRAY_SIZE (mSystemSummary.Board));
      }
    }
    if (mSystemSummary.Board[0] == L'\0') {
      Handle = SMBIOS_HANDLE_PI_RESERVED;
      Type   = SMBIOS_TYPE_SYSTEM_INFORMATION;
      Record = NULL;
      if (!EFI_ERROR (Smbios->GetNext (Smbios, &Handle, &Type, &Record, NULL)) && (Record != NULL) &&
          (Record->Length >= OFFSET_OF (SMBIOS_TABLE_TYPE1, ProductName) + sizeof (UINT8)))
      {
        SMBIOS_TABLE_TYPE1  *SystemRecord = (SMBIOS_TABLE_TYPE1 *)Record;
        SmbiosCopyString (Record, SystemRecord->ProductName, mSystemSummary.Board, ARRAY_SIZE (mSystemSummary.Board));
      }
    }

    Handle = SMBIOS_HANDLE_PI_RESERVED;
    Type   = SMBIOS_TYPE_BIOS_INFORMATION;
    Record = NULL;
    if (!EFI_ERROR (Smbios->GetNext (Smbios, &Handle, &Type, &Record, NULL)) && (Record != NULL) &&
        (Record->Length >= OFFSET_OF (SMBIOS_TABLE_TYPE0, BiosVersion) + sizeof (UINT8)))
    {
      SMBIOS_TABLE_TYPE0  *BiosRecord = (SMBIOS_TABLE_TYPE0 *)Record;
      if (!SmbiosCopyString (Record, BiosRecord->BiosVersion, mSystemSummary.Bios, ARRAY_SIZE (mSystemSummary.Bios))) {
        if (Record->Length >= OFFSET_OF (SMBIOS_TABLE_TYPE0, SystemBiosMinorRelease) + sizeof (UINT8)) {
          UnicodeSPrint (
            mSystemSummary.Bios,
            sizeof (mSystemSummary.Bios),
            L"%u.%u",
            (UINT32)BiosRecord->SystemBiosMajorRelease,
            (UINT32)BiosRecord->SystemBiosMinorRelease
            );
        }
      }
    }

    TotalMb = 0;
    Handle  = SMBIOS_HANDLE_PI_RESERVED;
    Type    = SMBIOS_TYPE_MEMORY_DEVICE;
    for (Iter = 0; Iter < 1024; Iter++) {
      Record = NULL;
      if (EFI_ERROR (Smbios->GetNext (Smbios, &Handle, &Type, &Record, NULL)) || (Record == NULL)) {
        break;
      }
      if (Record->Length >= OFFSET_OF (SMBIOS_TABLE_TYPE17, Size) + sizeof (UINT16)) {
        SMBIOS_TABLE_TYPE17  *MemRecord = (SMBIOS_TABLE_TYPE17 *)Record;
        UINT64               DeviceMb = 0;

        if (MemRecord->Size == 0x7FFF) {
          if (Record->Length >= OFFSET_OF (SMBIOS_TABLE_TYPE17, ExtendedSize) + sizeof (UINT32)) {
            UINT32  ExtSize = MemRecord->ExtendedSize & 0x7FFFFFFF;
            if (ExtSize != 0) {
              DeviceMb = ExtSize;
            }
          }
        } else if ((MemRecord->Size != 0) && (MemRecord->Size != 0xFFFF)) {
          DeviceMb = MemRecord->Size;
        }
        if ((DeviceMb > 0) && (TotalMb <= (MAX_UINT64 - DeviceMb))) {
          TotalMb += DeviceMb;
        }
      }
    }

    if (TotalMb == 0) {
      Handle = SMBIOS_HANDLE_PI_RESERVED;
      Type   = SMBIOS_TYPE_PHYSICAL_MEMORY_ARRAY;
      Record = NULL;
      if (!EFI_ERROR (Smbios->GetNext (Smbios, &Handle, &Type, &Record, NULL)) && (Record != NULL) &&
          (Record->Length >= OFFSET_OF (SMBIOS_TABLE_TYPE16, MaximumCapacity) + sizeof (UINT32)))
      {
        SMBIOS_TABLE_TYPE16  *ArrayRecord = (SMBIOS_TABLE_TYPE16 *)Record;
        if (ArrayRecord->MaximumCapacity == 0x80000000) {
          if (Record->Length >= OFFSET_OF (SMBIOS_TABLE_TYPE16, ExtendedMaximumCapacity) + sizeof (UINT64)) {
            TotalMb = ArrayRecord->ExtendedMaximumCapacity / (1024 * 1024);
          }
        } else if (ArrayRecord->MaximumCapacity != 0) {
          TotalMb = ArrayRecord->MaximumCapacity / 1024;
        }
      }
    }

    FormatMemorySummary (TotalMb, mSystemSummary.Ram, ARRAY_SIZE (mSystemSummary.Ram));
  }

  //
  // Storage count and NVMe presence from BlockIo / NVM Express Pass Thru.
  //
  Handles     = NULL;
  HandleCount = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &HandleCount, &Handles)) &&
      (Handles != NULL))
  {
    for (Idx = 0; Idx < HandleCount; Idx++) {
      BlockIo = NULL;
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[Idx], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo)) &&
          (BlockIo != NULL) && (BlockIo->Media != NULL) &&
          BlockIo->Media->MediaPresent && !BlockIo->Media->LogicalPartition &&
          (BlockIo->Media->LastBlock > 0))
      {
        mSystemSummary.StorageCount++;
      }
    }
    FreePool (Handles);
  }

  Handles     = NULL;
  HandleCount = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiNvmExpressPassThruProtocolGuid, NULL, &HandleCount, &Handles)) &&
      (Handles != NULL))
  {
    mSystemSummary.HasNvme = (HandleCount > 0);
    FreePool (Handles);
  }

  //
  // Active NIC and MAC address from Simple Network Protocol.
  //
  HaveMac         = FALSE;
  ChosenMacSize   = 0;
  HaveFallbackMac = FALSE;
  FallbackMacSize = 0;
  Handles         = NULL;
  HandleCount     = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleNetworkProtocolGuid, NULL, &HandleCount, &Handles)) &&
      (Handles != NULL))
  {
    for (Idx = 0; (Idx < HandleCount) && !HaveMac; Idx++) {
      Snp = NULL;
      if (EFI_ERROR (gBS->HandleProtocol (Handles[Idx], &gEfiSimpleNetworkProtocolGuid, (VOID **)&Snp)) ||
          (Snp == NULL) || (Snp->Mode == NULL))
      {
        continue;
      }

      {
        UINTN  MacSize = Snp->Mode->HwAddressSize;
        UINT8  *MacPtr = NULL;

        if (MacSize > sizeof (EFI_MAC_ADDRESS)) {
          MacSize = sizeof (EFI_MAC_ADDRESS);
        }
        if (MacSize == 0) {
          MacSize = 6;
        }
        if (MacAddressIsUsable (Snp->Mode->CurrentAddress.Addr, MacSize)) {
          MacPtr = Snp->Mode->CurrentAddress.Addr;
        } else if (MacAddressIsUsable (Snp->Mode->PermanentAddress.Addr, MacSize)) {
          MacPtr = Snp->Mode->PermanentAddress.Addr;
        }

        if (MacPtr != NULL) {
          BOOLEAN  Active = (Snp->Mode->State == EfiSimpleNetworkInitialized) &&
                            (!Snp->Mode->MediaPresentSupported || Snp->Mode->MediaPresent);
          if (Active) {
            CopyMem (ChosenMac, MacPtr, MacSize);
            ChosenMacSize = MacSize;
            HaveMac       = TRUE;
          } else if (!HaveFallbackMac) {
            CopyMem (FallbackMac, MacPtr, MacSize);
            FallbackMacSize = MacSize;
            HaveFallbackMac = TRUE;
          }
        }
      }
    }
    FreePool (Handles);
  }
  if (!HaveMac && HaveFallbackMac) {
    CopyMem (ChosenMac, FallbackMac, FallbackMacSize);
    ChosenMacSize = FallbackMacSize;
    HaveMac       = TRUE;
  }
  if (HaveMac) {
    FormatMacAddress (ChosenMac, ChosenMacSize, mSystemSummary.Network, ARRAY_SIZE (mSystemSummary.Network));
  }

  //
  // Platform language and Secure Boot state.
  //
  ZeroMem (LangBuf, sizeof (LangBuf));
  LangSize = sizeof (LangBuf) - 1;
  Status   = gRT->GetVariable (
                    EFI_PLATFORM_LANG_VARIABLE_NAME,
                    &gEfiGlobalVariableGuid,
                    NULL,
                    &LangSize,
                    LangBuf
                    );
  if (!EFI_ERROR (Status)) {
    LangBuf[(LangSize < sizeof (LangBuf)) ? LangSize : (sizeof (LangBuf) - 1)] = '\0';
    for (Idx = 0; (Idx + 1 < ARRAY_SIZE (mSystemSummary.Language)) && (LangBuf[Idx] != '\0'); Idx++) {
      UINT8  Ch = (UINT8)LangBuf[Idx];
      mSystemSummary.Language[Idx] = ((Ch >= 0x20) && (Ch != 0x7F)) ? (CHAR16)Ch : L' ';
    }
    mSystemSummary.Language[Idx] = L'\0';
  } else {
    UnicodeSPrint (mSystemSummary.Language, sizeof (mSystemSummary.Language), L"en-US");
  }

  SecureBootValue = 0;
  LangSize        = sizeof (SecureBootValue);
  Status          = gRT->GetVariable (
                          EFI_SECURE_BOOT_MODE_NAME,
                          &gEfiGlobalVariableGuid,
                          NULL,
                          &LangSize,
                          &SecureBootValue
                          );
  if (!EFI_ERROR (Status) && (LangSize >= sizeof (UINT8))) {
    mSystemSummary.SecureBootState = (SecureBootValue != 0) ? 1 : 0;
  }
}

STATIC
VOID
DrawSummaryRow (
  IN INTN         X,
  IN INTN         Y,
  IN INTN         LabelWidth,
  IN INTN         ValueWidth,
  IN CONST CHAR16 *Label,
  IN CONST CHAR16 *Value
  )
{
  if ((Label == NULL) || (Value == NULL) || (LabelWidth <= 0) || (ValueWidth <= 0)) {
    return;
  }
  DrawStringEllipsis (&mCanvas, X, Y, Label, LabelWidth - 8, 1, COLOR_TEXT_SECONDARY);
  DrawStringEllipsis (&mCanvas, X + LabelWidth, Y, Value, ValueWidth, 1, COLOR_TEXT_PRIMARY);
}

STATIC
VOID
DrawSystemSummaryCard (
  IN INTN  X,
  IN INTN  Y,
  IN INTN  W,
  IN INTN  H
  )
{
  CONST CHAR16  *Labels[8];
  CONST CHAR16  *Values[8];
  CHAR16        StorageBuf[64];
  INTN          LabelColWidth;
  INTN          ValueWidth;
  INTN          RowStep;
  INTN          MaxRows;
  INTN          Row;
  UINTN         Idx;

  if ((W <= 24) || (H <= 24)) {
    return;
  }

  Labels[0] = mChrome->SummaryCpu;
  Labels[1] = mChrome->SummaryBoard;
  Labels[2] = mChrome->SummaryRam;
  Labels[3] = mChrome->SummaryBios;
  Labels[4] = mChrome->SummaryStorage;
  Labels[5] = mChrome->SummaryNetwork;
  Labels[6] = mChrome->SummaryLanguage;
  Labels[7] = mChrome->SummarySecureBoot;

  Values[0] = (mSystemSummary.Cpu[0] != L'\0') ? mSystemSummary.Cpu : mChrome->ValueUnknown;
  Values[1] = (mSystemSummary.Board[0] != L'\0') ? mSystemSummary.Board : mChrome->ValueUnknown;
  Values[2] = (mSystemSummary.Ram[0] != L'\0') ? mSystemSummary.Ram : mChrome->ValueUnknown;
  Values[3] = (mSystemSummary.Bios[0] != L'\0') ? mSystemSummary.Bios : mChrome->ValueUnknown;

  StorageBuf[0] = L'\0';
  if (mSystemSummary.StorageCount == 0) {
    Values[4] = mChrome->ValueNone;
  } else {
    if (mSystemSummary.HasNvme) {
      UnicodeSPrint (StorageBuf, sizeof (StorageBuf), L"%u (NVMe)", (UINT32)mSystemSummary.StorageCount);
    } else {
      UnicodeSPrint (StorageBuf, sizeof (StorageBuf), L"%u", (UINT32)mSystemSummary.StorageCount);
    }
    Values[4] = StorageBuf;
  }

  Values[5] = (mSystemSummary.Network[0] != L'\0') ? mSystemSummary.Network : mChrome->ValueNone;
  Values[6] = (mSystemSummary.Language[0] != L'\0') ? mSystemSummary.Language : mChrome->ValueUnknown;
  if (mSystemSummary.SecureBootState > 0) {
    Values[7] = mChrome->ValueEnabled;
  } else if (mSystemSummary.SecureBootState == 0) {
    Values[7] = mChrome->ValueDisabled;
  } else {
    Values[7] = mChrome->ValueUnknown;
  }

  CanvasFillRect (&mCanvas, X, Y, W, H, COLOR_BG_HEADER);
  CanvasDrawBorder (&mCanvas, X, Y, W, H, 1, COLOR_BORDER);
  DrawStringEllipsis (
    &mCanvas,
    X + 12,
    Y + 6,
    mChrome->SummaryTitle,
    W - 24,
    1,
    COLOR_ACCENT
    );
  CanvasFillRect (&mCanvas, X + 12, Y + 36, W - 24, 1, COLOR_BORDER);

  LabelColWidth = 0;
  for (Idx = 0; Idx < ARRAY_SIZE (Labels); Idx++) {
    INTN  CurW = FontMeasureString (Labels[Idx], 1) + 12;
    if (CurW > LabelColWidth) {
      LabelColWidth = CurW;
    }
  }
  if (LabelColWidth > (((W - 24) * 52) / 100)) {
    LabelColWidth = ((W - 24) * 52) / 100;
  }
  if (LabelColWidth < 56) {
    LabelColWidth = 56;
  }
  ValueWidth = W - 24 - LabelColWidth;
  if (ValueWidth < 20) {
    return;
  }

  RowStep = 24;
  if ((H - 42 - 4) >= (8 * 22) && (H - 42 - 4) < (8 * 24)) {
    RowStep = 22;
  }
  MaxRows = (H - 42 - 4) / RowStep;
  if (MaxRows > 8) {
    MaxRows = 8;
  }
  if (MaxRows < 0) {
    MaxRows = 0;
  }

  for (Row = 0; Row < MaxRows; Row++) {
    DrawSummaryRow (
      X + 12,
      Y + 42 + (Row * RowStep),
      LabelColWidth,
      ValueWidth,
      Labels[Row],
      Values[Row]
      );
  }
}

STATIC
VOID
ShowToast (
  IN CONST CHAR16  *Message,
  IN BOOLEAN       Success
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Saved;
  INTN                           ScreenW;
  INTN                           ScreenH;
  INTN                           ToastW;
  INTN                           ToastH;
  INTN                           ToastX;
  INTN                           ToastY;
  INTN                           MaxToastW;
  UINTN                          PixelCount;
  INTN                           Row;
  INTN                           Col;

  if ((Message == NULL) || (mCanvas.BackBuffer == NULL) ||
      (mCanvas.Width == 0) || (mCanvas.Height == 0))
  {
    return;
  }

  ScreenW   = (INTN)mCanvas.Width;
  ScreenH   = (INTN)mCanvas.Height;
  MaxToastW = ScreenW - 32;
  if (MaxToastW < 80) {
    MaxToastW = ScreenW;
  }
  ToastW = FontMeasureString (Message, 1) + 40;
  if (ToastW < 120) {
    ToastW = 120;
  }
  if (ToastW > MaxToastW) {
    ToastW = MaxToastW;
  }
  if (ToastW < 1) {
    ToastW = 1;
  }
  ToastH = FontLineHeight () + 24;
  if (ToastH > (ScreenH - 16)) {
    ToastH = ScreenH - 16;
  }
  if (ToastH < 1) {
    ToastH = 1;
  }

  ToastX = (ScreenW - ToastW) / 2;
  if (ToastX < 0) {
    ToastX = 0;
  }
  ToastY = ScreenH - LAYOUT_FOOTER_H - ToastH - 16;
  if (ToastY < 8) {
    ToastY = 8;
  }
  if ((ToastY + ToastH) > ScreenH) {
    ToastY = ScreenH - ToastH;
    if (ToastY < 0) {
      ToastY = 0;
    }
  }

  PixelCount = (UINTN)ToastW * (UINTN)ToastH;
  Saved      = NULL;
  if (PixelCount <= MAX_UINTN / sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)) {
    Saved = AllocatePool (PixelCount * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  }

  CanvasRestoreCursor (&mCanvas);
  if (Saved != NULL) {
    for (Row = 0; Row < ToastH; Row++) {
      for (Col = 0; Col < ToastW; Col++) {
        INTN  Px = ToastX + Col;
        INTN  Py = ToastY + Row;
        if ((Px >= 0) && (Px < ScreenW) && (Py >= 0) && (Py < ScreenH)) {
          Saved[(UINTN)Row * (UINTN)ToastW + (UINTN)Col] =
            mCanvas.BackBuffer[(UINTN)Py * mCanvas.Width + (UINTN)Px];
        }
      }
    }
  }

  CanvasFillRect (&mCanvas, ToastX, ToastY, ToastW, ToastH, COLOR_BG_MODAL);
  CanvasDrawBorder (
    &mCanvas,
    ToastX,
    ToastY,
    ToastW,
    ToastH,
    2,
    Success ? COLOR_ACCENT : COLOR_BORDER
    );
  DrawCenteredClipped (ToastX, ToastY, ToastW, ToastH, Message, COLOR_TEXT_PRIMARY);
  CanvasPresentRect (&mCanvas, ToastX, ToastY, ToastW, ToastH);

  gBS->Stall (1500000);

  if (Saved != NULL) {
    for (Row = 0; Row < ToastH; Row++) {
      for (Col = 0; Col < ToastW; Col++) {
        INTN  Px = ToastX + Col;
        INTN  Py = ToastY + Row;
        if ((Px >= 0) && (Px < ScreenW) && (Py >= 0) && (Py < ScreenH)) {
          mCanvas.BackBuffer[(UINTN)Py * mCanvas.Width + (UINTN)Px] =
            Saved[(UINTN)Row * (UINTN)ToastW + (UINTN)Col];
        }
      }
    }
    FreePool (Saved);
    CanvasPresentRect (&mCanvas, ToastX, ToastY, ToastW, ToastH);
  } else {
    CanvasPresent (&mCanvas);
  }
}

STATIC
VOID
HandleScreenshotEvent (
  VOID
  )
{
  EFI_STATUS  Status;
  CHAR16      FileName[32];
  CHAR16      Message[256];

  mChrome = GuiChromeRefresh ();
  ZeroMem (FileName, sizeof (FileName));
  Status = CanvasSaveScreenshot (&mCanvas, FileName, ARRAY_SIZE (FileName));
  if (!EFI_ERROR (Status) && (FileName[0] != L'\0')) {
    UnicodeSPrint (Message, sizeof (Message), L"%s: %s", mChrome->ScreenshotSavedPrefix, FileName);
    ShowToast (Message, TRUE);
  } else {
    UnicodeSPrint (Message, sizeof (Message), L"%s", mChrome->ScreenshotError);
    ShowToast (Message, FALSE);
  }
}

STATIC
VOID
FitModalToCanvas (
  IN OUT INTN  *Width,
  IN OUT INTN  *Height,
  OUT INTN     *X,
  OUT INTN     *Y
  )
{
  INTN  ScreenW = (INTN)mCanvas.Width;
  INTN  ScreenH = (INTN)mCanvas.Height;
  INTN  MaxW    = ScreenW - (MODAL_MARGIN * 2);
  INTN  MaxH    = ScreenH - (MODAL_MARGIN * 2);

  if (MaxW < 1) {
    MaxW = ScreenW;
  }
  if (MaxH < 1) {
    MaxH = ScreenH;
  }
  if (*Width > MaxW) {
    *Width = MaxW;
  }
  if (*Height > MaxH) {
    *Height = MaxH;
  }
  if (*Width < 1) {
    *Width = 1;
  }
  if (*Height < 1) {
    *Height = 1;
  }

  *X = (ScreenW - *Width) / 2;
  *Y = (ScreenH - *Height) / 2;
  if (*X < 0) {
    *X = 0;
  }
  if (*Y < 0) {
    *Y = 0;
  }
}

STATIC
VOID
DrawScrollbar (
  IN INTN   X,
  IN INTN   Y,
  IN INTN   H,
  IN INTN   Width,
  IN UINTN  VisibleRows,
  IN UINTN  TotalRows,
  IN UINTN  ScrollOffset
  )
{
  INTN   ThumbH;
  INTN   ThumbY;
  UINTN  MaxScroll;
  UINTN  Offset;

  if ((TotalRows <= VisibleRows) || (VisibleRows == 0) || (H <= 0) || (Width <= 0)) {
    return;
  }

  ThumbH = (INTN)(((UINT64)H * VisibleRows) / TotalRows);
  if (ThumbH < 28) {
    ThumbH = 28;
  }
  if (ThumbH > H) {
    ThumbH = H;
  }

  MaxScroll = TotalRows - VisibleRows;
  Offset    = (ScrollOffset > MaxScroll) ? MaxScroll : ScrollOffset;
  ThumbY    = Y;
  if ((MaxScroll > 0) && (H > ThumbH)) {
    ThumbY = Y + (INTN)(((UINT64)(H - ThumbH) * Offset) / MaxScroll);
  }

  CanvasFillRect (&mCanvas, X, Y, Width, H, COLOR_SCROLLBAR_TRACK);
  CanvasFillRect (&mCanvas, X, ThumbY, Width, ThumbH, COLOR_SCROLLBAR_THUMB);
}

STATIC
UINT64
HiiValueToUint64 (
  IN UINT8                     Type,
  IN CONST EFI_IFR_TYPE_VALUE  *Val
  )
{
  switch (Type) {
    case EFI_IFR_TYPE_BOOLEAN:
      return Val->b ? 1 : 0;
    case EFI_IFR_TYPE_NUM_SIZE_8:
      return Val->u8;
    case EFI_IFR_TYPE_NUM_SIZE_16:
      return Val->u16;
    case EFI_IFR_TYPE_NUM_SIZE_32:
      return Val->u32;
    case EFI_IFR_TYPE_NUM_SIZE_64:
      return Val->u64;
    default:
      return 0;
  }
}

STATIC
VOID
Uint64ToHiiValue (
  IN  UINT8               Type,
  IN  UINT64              Num,
  OUT EFI_IFR_TYPE_VALUE  *Val
  )
{
  switch (Type) {
    case EFI_IFR_TYPE_BOOLEAN:
      Val->b = (Num != 0);
      break;
    case EFI_IFR_TYPE_NUM_SIZE_8:
      Val->u8 = (UINT8)Num;
      break;
    case EFI_IFR_TYPE_NUM_SIZE_16:
      Val->u16 = (UINT16)Num;
      break;
    case EFI_IFR_TYPE_NUM_SIZE_32:
      Val->u32 = (UINT32)Num;
      break;
    case EFI_IFR_TYPE_NUM_SIZE_64:
      Val->u64 = Num;
      break;
    default:
      break;
  }
}


STATIC
UINT64
GetArrayData (
  IN CONST UINT8  *Array,
  IN UINT8        Type,
  IN UINTN        Index
  )
{
  switch (Type) {
    case EFI_IFR_TYPE_NUM_SIZE_8:
      return Array[Index];
    case EFI_IFR_TYPE_NUM_SIZE_16:
      return ((CONST UINT16 *)Array)[Index];
    case EFI_IFR_TYPE_NUM_SIZE_32:
      return ((CONST UINT32 *)Array)[Index];
    case EFI_IFR_TYPE_NUM_SIZE_64:
      return ((CONST UINT64 *)Array)[Index];
    default:
      return 0;
  }
}

STATIC
VOID
SetArrayData (
  IN OUT UINT8   *Array,
  IN     UINT8   Type,
  IN     UINTN   Index,
  IN     UINT64  Value
  )
{
  switch (Type) {
    case EFI_IFR_TYPE_NUM_SIZE_8:
      Array[Index] = (UINT8)Value;
      break;
    case EFI_IFR_TYPE_NUM_SIZE_16:
      ((UINT16 *)Array)[Index] = (UINT16)Value;
      break;
    case EFI_IFR_TYPE_NUM_SIZE_32:
      ((UINT32 *)Array)[Index] = (UINT32)Value;
      break;
    case EFI_IFR_TYPE_NUM_SIZE_64:
      ((UINT64 *)Array)[Index] = Value;
      break;
    default:
      break;
  }
}

STATIC
VOID
FormatStatementValue (
  IN  FORM_DISPLAY_ENGINE_FORM       *FormData,
  IN  FORM_DISPLAY_ENGINE_STATEMENT  *Stmt,
  OUT CHAR16                         *OutBuf,
  IN  UINTN                          OutBufBytes,
  OUT BOOLEAN                        *IsActiveAccent
  )
{
  UINT8          Op;
  EFI_STRING_ID  PromptId;
  EFI_STRING_ID  HelpId;
  EFI_STRING_ID  TextTwoId;

  OutBuf[0]       = L'\0';
  *IsActiveAccent = FALSE;
  if ((Stmt == NULL) || (Stmt->OpCode == NULL)) {
    return;
  }

  Op = Stmt->OpCode->OpCode;
  if (Op == EFI_IFR_TEXT_OP) {
    GetStatementHeader (Stmt, &PromptId, &HelpId, &TextTwoId);
    if (TextTwoId != 0) {
      EFI_STRING  Txt = HiiGetString (FormData->HiiHandle, TextTwoId, NULL);
      if (Txt != NULL) {
        UnicodeSPrint (OutBuf, OutBufBytes, L"%s", Txt);
        FreePool (Txt);
      }
    }
    return;
  }

  if (Op == EFI_IFR_REF_OP) {
    UnicodeSPrint (OutBuf, OutBufBytes, L">");
    return;
  }

  if (Op == EFI_IFR_CHECKBOX_OP) {
    BOOLEAN  Checked = (Stmt->CurrentValue.Value.b != FALSE);
    UnicodeSPrint (OutBuf, OutBufBytes, Checked ? L"[ON]" : L"[OFF]");
    *IsActiveAccent = Checked;
    return;
  }

  if (Op == EFI_IFR_ONE_OF_OP) {
    LIST_ENTRY  *Link;
    UINT64      CurVal = HiiValueToUint64 (Stmt->CurrentValue.Type, &Stmt->CurrentValue.Value);

    for (Link = GetFirstNode (&Stmt->OptionListHead);
         !IsNull (&Stmt->OptionListHead, Link);
         Link = GetNextNode (&Stmt->OptionListHead, Link))
    {
      DISPLAY_QUESTION_OPTION  *Opt = DISPLAY_QUESTION_OPTION_FROM_LINK (Link);
      if ((Opt->OptionOpCode != NULL) &&
          (HiiValueToUint64 (Opt->OptionOpCode->Type, &Opt->OptionOpCode->Value) == CurVal))
      {
        EFI_STRING  OptStr = HiiGetString (FormData->HiiHandle, Opt->OptionOpCode->Option, NULL);
        if (OptStr != NULL) {
          UnicodeSPrint (OutBuf, OutBufBytes, L"[%s]", OptStr);
          FreePool (OptStr);
          return;
        }
      }
    }

    UnicodeSPrint (OutBuf, OutBufBytes, L"[...]");
    return;
  }

  if (Op == EFI_IFR_NUMERIC_OP) {
    EFI_IFR_NUMERIC  *NumOp = (EFI_IFR_NUMERIC *)Stmt->OpCode;
    UINT64           CurVal = HiiValueToUint64 (Stmt->CurrentValue.Type, &Stmt->CurrentValue.Value);
    if ((NumOp->Flags & EFI_IFR_DISPLAY) == EFI_IFR_DISPLAY_UINT_HEX) {
      UnicodeSPrint (OutBuf, OutBufBytes, L"[0x%lx]", CurVal);
    } else {
      UnicodeSPrint (OutBuf, OutBufBytes, L"[%lu]", CurVal);
    }
    return;
  }

  if (Op == EFI_IFR_DATE_OP) {
    UnicodeSPrint (
      OutBuf,
      OutBufBytes,
      L"[%04u-%02u-%02u]",
      Stmt->CurrentValue.Value.date.Year,
      Stmt->CurrentValue.Value.date.Month,
      Stmt->CurrentValue.Value.date.Day
      );
    return;
  }

  if (Op == EFI_IFR_ORDERED_LIST_OP) {
    LIST_ENTRY               *Link = GetFirstNode (&Stmt->OptionListHead);
    UINTN                    Count = 0;
    EFI_IFR_ORDERED_LIST     *Ord  = (EFI_IFR_ORDERED_LIST *)Stmt->OpCode;
    if (!IsNull (&Stmt->OptionListHead, Link) && (Stmt->CurrentValue.Buffer != NULL)) {
      DISPLAY_QUESTION_OPTION  *FirstOpt = DISPLAY_QUESTION_OPTION_FROM_LINK (Link);
      UINT8                    ValType   = FirstOpt->OptionOpCode->Type;
      while (Count < Ord->MaxContainers) {
        if (GetArrayData (Stmt->CurrentValue.Buffer, ValType, Count) == 0) {
          break;
        }
        Count++;
      }
    }
    UnicodeSPrint (OutBuf, OutBufBytes, L"[%u items]", Count);
    return;
  }

  if (Op == EFI_IFR_TIME_OP) {
    UnicodeSPrint (
      OutBuf,
      OutBufBytes,
      L"[%02u:%02u:%02u]",
      Stmt->CurrentValue.Value.time.Hour,
      Stmt->CurrentValue.Value.time.Minute,
      Stmt->CurrentValue.Value.time.Second
      );
    return;
  }
}

STATIC
UINTN
RunChoiceModalInternal (
  IN CONST CHAR16  *Title,
  IN CONST CHAR16  *Message,
  IN CONST CHAR16  **Buttons,
  IN UINTN         ButtonCount,
  IN UINTN         DefaultBtn,
  IN UINTN         CancelBtn,
  IN BOOLEAN       IgnoreInitialEsc
  )
{
  INTN             ModalW;
  INTN             ModalH;
  INTN             ModalX;
  INTN             ModalY;
  INTN             BtnW;
  INTN             BtnH;
  INTN             BtnGap;
  INTN             TotalBtnW;
  INTN             StartBtnX;
  INTN             BtnY;
  UINTN            Sel;
  GUI_INPUT_EVENT  Event;
  INTN             MouseX;
  INTN             MouseY;
  UINTN            Idx;
  UINTN            Result;
  EFI_EVENT        EscGuardTimer;

  if ((ButtonCount == 0) || (ButtonCount > 3)) {
    return CancelBtn;
  }

  if (Buttons == NULL) {
    return CancelBtn;
  }

  Result        = CancelBtn;
  EscGuardTimer = NULL;
  mChrome       = GuiChromeRefresh ();
  Sel           = (DefaultBtn < ButtonCount) ? DefaultBtn : 0;
  ModalW        = (ButtonCount == 3) ? 720 : 620;
  ModalH        = 248;
  FitModalToCanvas (&ModalW, &ModalH, &ModalX, &ModalY);
  BtnW      = (ButtonCount == 3) ? 180 : 240;
  BtnH      = 44;
  BtnGap    = 20;
  TotalBtnW = (INTN)(ButtonCount * (UINTN)BtnW) + (INTN)((ButtonCount - 1) * (UINTN)BtnGap);
  if (TotalBtnW > (ModalW - 48)) {
    BtnGap = (ButtonCount > 1) ? 10 : 0;
    BtnW   = (ModalW - 48 - (INTN)((ButtonCount - 1) * (UINTN)BtnGap)) / (INTN)ButtonCount;
    if (BtnW < 32) {
      BtnW = 32;
    }
    TotalBtnW = (INTN)(ButtonCount * (UINTN)BtnW) + (INTN)((ButtonCount - 1) * (UINTN)BtnGap);
  }
  StartBtnX = ModalX + (ModalW - TotalBtnW) / 2;
  BtnY      = ModalY + ModalH - 68;

  InputGetCursor (&MouseX, &MouseY);
  for (Idx = 0; Idx < ButtonCount; Idx++) {
    INTN  BX = StartBtnX + (INTN)Idx * (BtnW + BtnGap);
    if ((MouseX >= BX) && (MouseX < (BX + BtnW)) &&
        (MouseY >= BtnY) && (MouseY < (BtnY + BtnH)))
    {
      Sel = Idx;
      break;
    }
  }

  CanvasRestoreCursor (&mCanvas);
  CanvasFillRectAlpha (&mCanvas, 0, 0, (INTN)mCanvas.Width, (INTN)mCanvas.Height, GUI_RGB (0, 0, 0), 160);
  CanvasPresent (&mCanvas);

  InputFlush ();
  if (IgnoreInitialEsc) {
    if (!EFI_ERROR (gBS->CreateEvent (EVT_TIMER, 0, NULL, NULL, &EscGuardTimer))) {
      if (EFI_ERROR (gBS->SetTimer (EscGuardTimer, TimerRelative, 3000000))) {
        gBS->CloseEvent (EscGuardTimer);
        EscGuardTimer = NULL;
      }
    }
  }

  {
    BOOLEAN  Redraw = TRUE;
    BOOLEAN  Done   = FALSE;

    while (!Done) {
      if (Redraw) {
        INTN  MsgMaxH;

        CanvasClearCursor (&mCanvas);
        CanvasFillRect (&mCanvas, ModalX, ModalY, ModalW, ModalH, COLOR_BG_MODAL);
        CanvasDrawBorder (&mCanvas, ModalX, ModalY, ModalW, ModalH, LAYOUT_BORDER_W, COLOR_ACCENT);

        DrawStringEllipsis (
          &mCanvas,
          ModalX + 24,
          ModalY + 20,
          (Title != NULL) ? Title : mChrome->ConfirmTitle,
          ModalW - 48,
          1,
          COLOR_ACCENT
          );
        CanvasFillRect (&mCanvas, ModalX + 20, ModalY + 60, ModalW - 40, 2, COLOR_BORDER);

        if (Message != NULL) {
          MsgMaxH = (BtnY - 12) - (ModalY + 78);
          if (MsgMaxH > 0) {
            FontDrawStringWrappedClipped (&mCanvas, ModalX + 24, ModalY + 78, ModalW - 48, MsgMaxH, Message, 1, COLOR_TEXT_PRIMARY);
          }
        }

        for (Idx = 0; Idx < ButtonCount; Idx++) {
          INTN                           BX  = StartBtnX + (INTN)Idx * (BtnW + BtnGap);
          EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Bg  = (Idx == Sel) ? COLOR_ACCENT : COLOR_BG_ROW_HOVER;
          EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Brd = (Idx == Sel) ? COLOR_ACCENT : COLOR_BORDER;

          CanvasFillRect (&mCanvas, BX, BtnY, BtnW, BtnH, Bg);
          CanvasDrawBorder (&mCanvas, BX, BtnY, BtnW, BtnH, 1, Brd);
          DrawCenteredClipped (BX, BtnY, BtnW, BtnH, Buttons[Idx], COLOR_TEXT_PRIMARY);
        }

        InputGetCursor (&MouseX, &MouseY);
        CanvasDrawCursor (&mCanvas, MouseX, MouseY);
        CanvasPresentRect (&mCanvas, ModalX, ModalY, ModalW, ModalH);
        CanvasPresentCursor (&mCanvas);
        Redraw = FALSE;
      }

      InputWaitEvent (&Event);
      if (Event.Type == GuiInputF12) {
        HandleScreenshotEvent ();
        Redraw = TRUE;
      } else if ((Event.Type == GuiInputLeft) && (Sel > 0)) {
        Sel--;
        Redraw = TRUE;
      } else if ((Event.Type == GuiInputRight) && ((Sel + 1) < ButtonCount)) {
        Sel++;
        Redraw = TRUE;
      } else if (Event.Type == GuiInputMouseMove) {
        UINTN  NewSel = Sel;
        for (Idx = 0; Idx < ButtonCount; Idx++) {
          INTN  BX = StartBtnX + (INTN)Idx * (BtnW + BtnGap);
          if ((Event.MouseX >= BX) && (Event.MouseX < (BX + BtnW)) &&
              (Event.MouseY >= BtnY) && (Event.MouseY < (BtnY + BtnH)))
          {
            NewSel = Idx;
            break;
          }
        }
        if (NewSel != Sel) {
          Sel    = NewSel;
          Redraw = TRUE;
        } else {
          CanvasDrawCursorFast (&mCanvas, Event.MouseX, Event.MouseY);
        }
      } else if (Event.Type == GuiInputMouseClick) {
        if ((Event.MouseX < ModalX) || (Event.MouseX >= (ModalX + ModalW)) ||
            (Event.MouseY < ModalY) || (Event.MouseY >= (ModalY + ModalH)))
        {
          Result = CancelBtn;
          Done   = TRUE;
        } else {
          for (Idx = 0; Idx < ButtonCount; Idx++) {
            INTN  BX = StartBtnX + (INTN)Idx * (BtnW + BtnGap);
            if ((Event.MouseX >= BX) && (Event.MouseX < (BX + BtnW)) &&
                (Event.MouseY >= BtnY) && (Event.MouseY < (BtnY + BtnH)))
            {
              Result = Idx;
              Done   = TRUE;
              break;
            }
          }
        }
      } else if (Event.Type == GuiInputEnter) {
        Result = Sel;
        Done   = TRUE;
      } else if (Event.Type == GuiInputEsc) {
        if (EscGuardTimer != NULL) {
          if (gBS->CheckEvent (EscGuardTimer) == EFI_NOT_READY) {
            continue;
          }
          gBS->CloseEvent (EscGuardTimer);
          EscGuardTimer = NULL;
        }
        Result = CancelBtn;
        Done   = TRUE;
      } else if ((Event.Type == GuiInputBack) || (Event.Type == GuiInputMouseRightClick)) {
        Result = CancelBtn;
        Done   = TRUE;
      }
    }
  }

  if (EscGuardTimer != NULL) {
    gBS->CloseEvent (EscGuardTimer);
  }

  return Result;
}

STATIC
UINTN
RunChoiceModal (
  IN CONST CHAR16  *Title,
  IN CONST CHAR16  *Message,
  IN CONST CHAR16  **Buttons,
  IN UINTN         ButtonCount,
  IN UINTN         DefaultBtn,
  IN UINTN         CancelBtn
  )
{
  return RunChoiceModalInternal (
           Title,
           Message,
           Buttons,
           ButtonCount,
           DefaultBtn,
           CancelBtn,
           FALSE
           );
}

STATIC
BOOLEAN
RunOneOfModal (
  IN  FORM_DISPLAY_ENGINE_FORM       *FormData,
  IN  FORM_DISPLAY_ENGINE_STATEMENT  *Stmt,
  OUT EFI_HII_VALUE                  *NewValue
  )
{
  LIST_ENTRY               *Link;
  DISPLAY_QUESTION_OPTION  *Options[MAX_ONE_OF_OPTIONS];
  UINTN                    OptCount;
  UINTN                    SelOpt;
  UINTN                    Scroll;
  UINT64                   CurVal;
  EFI_STRING_ID            PromptId;
  EFI_STRING_ID            HelpId;
  EFI_STRING_ID            TextTwoId;
  EFI_STRING               Title;
  INTN                     ModalW;
  INTN                     ModalH;
  INTN                     ModalX;
  INTN                     ModalY;
  INTN                     ListY;
  INTN                     CancelX;
  INTN                     CancelY;
  UINTN                    MaxRows;
  GUI_INPUT_EVENT          Event;
  INTN                     MouseX;
  INTN                     MouseY;

  if ((Stmt == NULL) || (Stmt->OpCode == NULL)) {
    return FALSE;
  }

  mChrome = GuiChromeRefresh ();
  OptCount = 0;
  SelOpt   = 0;
  CurVal   = HiiValueToUint64 (Stmt->CurrentValue.Type, &Stmt->CurrentValue.Value);

  for (Link = GetFirstNode (&Stmt->OptionListHead);
       !IsNull (&Stmt->OptionListHead, Link) && (OptCount < MAX_ONE_OF_OPTIONS);
       Link = GetNextNode (&Stmt->OptionListHead, Link))
  {
    DISPLAY_QUESTION_OPTION  *Opt = DISPLAY_QUESTION_OPTION_FROM_LINK (Link);
    if (Opt->OptionOpCode != NULL) {
      if (HiiValueToUint64 (Opt->OptionOpCode->Type, &Opt->OptionOpCode->Value) == CurVal) {
        SelOpt = OptCount;
      }
      Options[OptCount++] = Opt;
    }
  }

  if (OptCount == 0) {
    return FALSE;
  }

  MaxRows = (OptCount > 10) ? 10 : OptCount;
  ModalW  = LAYOUT_MODAL_W;
  {
    INTN  FixedH    = 86 + 72;
    INTN  AvailRows = ((INTN)mCanvas.Height - (MODAL_MARGIN * 2) - FixedH) / LAYOUT_ROW_H;
    if (AvailRows < 1) {
      AvailRows = 1;
    }
    if (MaxRows > (UINTN)AvailRows) {
      MaxRows = (UINTN)AvailRows;
    }
    ModalH = FixedH + (INTN)(MaxRows * (UINTN)LAYOUT_ROW_H);
  }
  FitModalToCanvas (&ModalW, &ModalH, &ModalX, &ModalY);
  ListY   = ModalY + 78;
  CancelX = ModalX + ModalW - 140;
  CancelY = ModalY + ModalH - 56;
  Scroll  = (SelOpt >= MaxRows) ? (SelOpt - MaxRows + 1) : 0;

  GetStatementHeader (Stmt, &PromptId, &HelpId, &TextTwoId);
  Title = HiiGetString (FormData->HiiHandle, PromptId, NULL);

  CanvasRestoreCursor (&mCanvas);
  CanvasFillRectAlpha (&mCanvas, 0, 0, (INTN)mCanvas.Width, (INTN)mCanvas.Height, GUI_RGB (0, 0, 0), 160);
  CanvasPresent (&mCanvas);

  {
    BOOLEAN  Redraw = TRUE;

    while (TRUE) {
      if (Redraw) {
        UINTN  Idx;
        INTN   HintW;

        CanvasClearCursor (&mCanvas);
        CanvasFillRect (&mCanvas, ModalX, ModalY, ModalW, ModalH, COLOR_BG_MODAL);
        CanvasDrawBorder (&mCanvas, ModalX, ModalY, ModalW, ModalH, LAYOUT_BORDER_W, COLOR_ACCENT);

        DrawStringEllipsis (
          &mCanvas,
          ModalX + 24,
          ModalY + 20,
          (Title != NULL) ? Title : mChrome->SelectOptionTitle,
          ModalW - 48,
          1,
          COLOR_ACCENT
          );
        CanvasFillRect (&mCanvas, ModalX + 20, ModalY + 64, ModalW - 40, 2, COLOR_BORDER);

        for (Idx = 0; (Idx < MaxRows) && ((Scroll + Idx) < OptCount); Idx++) {
          UINTN       CurIdx = Scroll + Idx;
          INTN        RowY   = ListY + (INTN)Idx * LAYOUT_ROW_H;
          EFI_STRING  OptStr = HiiGetString (FormData->HiiHandle, Options[CurIdx]->OptionOpCode->Option, NULL);

          if (CurIdx == SelOpt) {
            CanvasFillRect (&mCanvas, ModalX + 12, RowY, ModalW - 24, LAYOUT_ROW_H - 4, COLOR_BG_ROW_HOVER);
            CanvasFillRect (&mCanvas, ModalX + 12, RowY, LAYOUT_ACCENT_BAR_W, LAYOUT_ROW_H - 4, COLOR_ACCENT);
          }

          if (OptStr != NULL) {
            DrawStringEllipsis (
              &mCanvas,
              ModalX + 32,
              RowY + (LAYOUT_ROW_H - 4 - FontLineHeight ()) / 2,
              OptStr,
              ModalW - 56,
              1,
              (CurIdx == SelOpt) ? COLOR_TEXT_PRIMARY : COLOR_TEXT_SECONDARY
              );
            FreePool (OptStr);
          }
        }

        DrawScrollbar (
          ModalX + ModalW - 12,
          ListY,
          (INTN)(MaxRows * (UINTN)LAYOUT_ROW_H),
          6,
          MaxRows,
          OptCount,
          Scroll
          );

        CanvasFillRect (&mCanvas, CancelX, CancelY, 116, 40, COLOR_BG_ROW_HOVER);
        CanvasDrawBorder (&mCanvas, CancelX, CancelY, 116, 40, 1, COLOR_BORDER);
        DrawCenteredClipped (CancelX, CancelY, 116, 40, mChrome->CancelLabel, COLOR_TEXT_SECONDARY);

        HintW = CancelX - 12 - (ModalX + 24);
        if (HintW > 40) {
          DrawStringEllipsis (
            &mCanvas,
            ModalX + 24,
            CancelY + (40 - FontLineHeight ()) / 2,
            mChrome->OneOfHint,
            HintW,
            1,
            COLOR_TEXT_DIM
            );
        }

        InputGetCursor (&MouseX, &MouseY);
        CanvasDrawCursor (&mCanvas, MouseX, MouseY);
        CanvasPresentRect (&mCanvas, ModalX, ModalY, ModalW, ModalH);
        CanvasPresentCursor (&mCanvas);
        Redraw = FALSE;
      }

      InputWaitEvent (&Event);
      if (Event.Type == GuiInputF12) {
        HandleScreenshotEvent ();
        Redraw = TRUE;
      } else if (((Event.Type == GuiInputUp) || (Event.Type == GuiInputWheelUp)) && (SelOpt > 0)) {
        SelOpt--;
        if (SelOpt < Scroll) {
          Scroll = SelOpt;
        }
        Redraw = TRUE;
      } else if (((Event.Type == GuiInputDown) || (Event.Type == GuiInputWheelDown)) && ((SelOpt + 1) < OptCount)) {
        SelOpt++;
        if (SelOpt >= (Scroll + MaxRows)) {
          Scroll = SelOpt - MaxRows + 1;
        }
        Redraw = TRUE;
      } else if (Event.Type == GuiInputPageUp) {
        UINTN  NewSel = (SelOpt >= MaxRows) ? (SelOpt - MaxRows) : 0;
        if (NewSel != SelOpt) {
          SelOpt = NewSel;
          if (SelOpt < Scroll) {
            Scroll = SelOpt;
          }
          Redraw = TRUE;
        }
      } else if (Event.Type == GuiInputPageDown) {
        UINTN  NewSel = ((SelOpt + MaxRows) < OptCount) ? (SelOpt + MaxRows) : (OptCount - 1);
        if (NewSel != SelOpt) {
          SelOpt = NewSel;
          if (SelOpt >= (Scroll + MaxRows)) {
            Scroll = SelOpt - MaxRows + 1;
          }
          Redraw = TRUE;
        }
      } else if (Event.Type == GuiInputMouseMove) {
        UINTN  NewSel = SelOpt;
        if ((Event.MouseX >= ModalX) && (Event.MouseX < (ModalX + ModalW)) &&
            (Event.MouseY >= ListY) && (Event.MouseY < (ListY + (INTN)(MaxRows * (UINTN)LAYOUT_ROW_H))))
        {
          UINTN  Hover = (UINTN)((Event.MouseY - ListY) / LAYOUT_ROW_H);
          if ((Scroll + Hover) < OptCount) {
            NewSel = Scroll + Hover;
          }
        }
        if (NewSel != SelOpt) {
          SelOpt = NewSel;
          Redraw = TRUE;
        } else {
          CanvasDrawCursorFast (&mCanvas, Event.MouseX, Event.MouseY);
        }
      } else if (Event.Type == GuiInputMouseClick) {
        if ((Event.MouseX < ModalX) || (Event.MouseX >= (ModalX + ModalW)) ||
            (Event.MouseY < ModalY) || (Event.MouseY >= (ModalY + ModalH)) ||
            ((Event.MouseX >= CancelX) && (Event.MouseX < (CancelX + 116)) &&
             (Event.MouseY >= CancelY) && (Event.MouseY < (CancelY + 40))))
        {
          if (Title != NULL) {
            FreePool (Title);
          }
          return FALSE;
        }

        if ((Event.MouseY >= ListY) && (Event.MouseY < (ListY + (INTN)(MaxRows * (UINTN)LAYOUT_ROW_H)))) {
          UINTN  Clicked = (UINTN)((Event.MouseY - ListY) / LAYOUT_ROW_H);
          if ((Scroll + Clicked) < OptCount) {
            SelOpt = Scroll + Clicked;
            CopyMem (NewValue, &Stmt->CurrentValue, sizeof (EFI_HII_VALUE));
            NewValue->Type = Options[SelOpt]->OptionOpCode->Type;
            CopyMem (&NewValue->Value, &Options[SelOpt]->OptionOpCode->Value, sizeof (EFI_IFR_TYPE_VALUE));
            if (Title != NULL) {
              FreePool (Title);
            }
            return TRUE;
          }
        }
      } else if (Event.Type == GuiInputEnter) {
        CopyMem (NewValue, &Stmt->CurrentValue, sizeof (EFI_HII_VALUE));
        NewValue->Type = Options[SelOpt]->OptionOpCode->Type;
        CopyMem (&NewValue->Value, &Options[SelOpt]->OptionOpCode->Value, sizeof (EFI_IFR_TYPE_VALUE));
        if (Title != NULL) {
          FreePool (Title);
        }
        return TRUE;
      } else if ((Event.Type == GuiInputEsc) || (Event.Type == GuiInputBack) || (Event.Type == GuiInputMouseRightClick)) {
        if (Title != NULL) {
          FreePool (Title);
        }
        return FALSE;
      }
    }
  }
}

STATIC
VOID
ClearPendingNav (
  VOID
  )
{
  ZeroMem (&mPendingNav, sizeof (mPendingNav));
}

STATIC
BOOLEAN
IsIfrQuestionSelectable (
  IN UINT8  OpCode
  )
{
  switch (OpCode) {
    case EFI_IFR_REF_OP:
    case EFI_IFR_ONE_OF_OP:
    case EFI_IFR_CHECKBOX_OP:
    case EFI_IFR_NUMERIC_OP:
    case EFI_IFR_ORDERED_LIST_OP:
    case EFI_IFR_STRING_OP:
    case EFI_IFR_PASSWORD_OP:
    case EFI_IFR_DATE_OP:
    case EFI_IFR_TIME_OP:
    case EFI_IFR_ACTION_OP:
      return TRUE;
    default:
      return FALSE;
  }
}

STATIC
EFI_QUESTION_ID
GetStatementQuestionId (
  IN CONST FORM_DISPLAY_ENGINE_STATEMENT  *Stmt
  )
{
  CONST EFI_IFR_OP_HEADER        *OpHdr;
  CONST EFI_IFR_QUESTION_HEADER  *QHdr;

  if ((Stmt == NULL) || (Stmt->OpCode == NULL)) {
    return 0;
  }

  OpHdr = Stmt->OpCode;
  if (!IsIfrQuestionSelectable (OpHdr->OpCode) ||
      (OpHdr->Length < (sizeof (EFI_IFR_OP_HEADER) + sizeof (EFI_IFR_QUESTION_HEADER))))
  {
    return 0;
  }

  QHdr = (CONST EFI_IFR_QUESTION_HEADER *)((CONST UINT8 *)OpHdr + sizeof (EFI_IFR_OP_HEADER));
  return QHdr->QuestionId;
}

STATIC
BOOLEAN
ParseRefOpCode (
  IN  CONST EFI_IFR_OP_HEADER  *OpHdr,
  IN  CONST EFI_GUID           *SrcFormSetGuid,
  OUT EFI_GUID                 *TargetFormSetGuid,
  OUT UINT16                   *TargetFormId,
  OUT EFI_QUESTION_ID          *RefQuestionId
  )
{
  EFI_GUID  ParsedGuid;

  if ((OpHdr == NULL) || (OpHdr->OpCode != EFI_IFR_REF_OP) ||
      (TargetFormSetGuid == NULL) || (TargetFormId == NULL) || (RefQuestionId == NULL))
  {
    return FALSE;
  }

  ZeroMem (&ParsedGuid, sizeof (ParsedGuid));
  if (OpHdr->Length >= sizeof (EFI_IFR_REF4)) {
    CONST EFI_IFR_REF4  *Ref4 = (CONST EFI_IFR_REF4 *)OpHdr;
    *RefQuestionId = Ref4->Question.QuestionId;
    *TargetFormId  = Ref4->FormId;
    CopyMem (&ParsedGuid, &Ref4->FormSetId, sizeof (EFI_GUID));
    if (IsZeroGuid (&ParsedGuid) && (SrcFormSetGuid != NULL)) {
      CopyGuid (TargetFormSetGuid, SrcFormSetGuid);
    } else {
      CopyGuid (TargetFormSetGuid, &ParsedGuid);
    }
    return TRUE;
  }

  if (OpHdr->Length >= sizeof (EFI_IFR_REF3)) {
    CONST EFI_IFR_REF3  *Ref3 = (CONST EFI_IFR_REF3 *)OpHdr;
    *RefQuestionId = Ref3->Question.QuestionId;
    *TargetFormId  = Ref3->FormId;
    CopyMem (&ParsedGuid, &Ref3->FormSetId, sizeof (EFI_GUID));
    if (IsZeroGuid (&ParsedGuid) && (SrcFormSetGuid != NULL)) {
      CopyGuid (TargetFormSetGuid, SrcFormSetGuid);
    } else {
      CopyGuid (TargetFormSetGuid, &ParsedGuid);
    }
    return TRUE;
  }

  if (OpHdr->Length >= sizeof (EFI_IFR_REF2)) {
    CONST EFI_IFR_REF2  *Ref2 = (CONST EFI_IFR_REF2 *)OpHdr;
    *RefQuestionId = Ref2->Question.QuestionId;
    *TargetFormId  = Ref2->FormId;
    if (SrcFormSetGuid != NULL) {
      CopyGuid (TargetFormSetGuid, SrcFormSetGuid);
    } else {
      ZeroMem (TargetFormSetGuid, sizeof (EFI_GUID));
    }
    return TRUE;
  }

  if (OpHdr->Length >= sizeof (EFI_IFR_REF)) {
    CONST EFI_IFR_REF  *Ref = (CONST EFI_IFR_REF *)OpHdr;
    *RefQuestionId = Ref->Question.QuestionId;
    *TargetFormId  = Ref->FormId;
    if (SrcFormSetGuid != NULL) {
      CopyGuid (TargetFormSetGuid, SrcFormSetGuid);
    } else {
      ZeroMem (TargetFormSetGuid, sizeof (EFI_GUID));
    }
    return TRUE;
  }

  return FALSE;
}

STATIC
FORM_DISPLAY_ENGINE_STATEMENT *
FindHopStatement (
  IN FORM_DISPLAY_ENGINE_FORM       *FormData,
  IN FORM_DISPLAY_ENGINE_STATEMENT  **Items,
  IN UINTN                          ItemCount,
  IN CONST GUI_SEARCH_HOP           *Hop
  )
{
  UINTN  Idx;

  if ((FormData == NULL) || (Items == NULL) || (Hop == NULL)) {
    return NULL;
  }

  //
  // First pass: exact QuestionId match on a REF statement.
  //
  if (Hop->QuestionId != 0) {
    for (Idx = 0; Idx < ItemCount; Idx++) {
      FORM_DISPLAY_ENGINE_STATEMENT  *Stmt = Items[Idx];
      if (!IsStatementSelectable (Stmt) ||
          ((Stmt->Attribute & (HII_DISPLAY_GRAYOUT | HII_DISPLAY_READONLY | HII_DISPLAY_LOCK)) != 0))
      {
        continue;
      }
      if ((Stmt->OpCode != NULL) &&
          (Stmt->OpCode->OpCode == EFI_IFR_REF_OP) &&
          (GetStatementQuestionId (Stmt) == Hop->QuestionId))
      {
        return Stmt;
      }
    }
  }

  //
  // Second pass: fallback match by REF target (FormSetGuid + FormId).
  //
  for (Idx = 0; Idx < ItemCount; Idx++) {
    FORM_DISPLAY_ENGINE_STATEMENT  *Stmt = Items[Idx];
    EFI_GUID                       StmtGuid;
    UINT16                         StmtFormId;
    EFI_QUESTION_ID                StmtQId;

    if (!IsStatementSelectable (Stmt) ||
        ((Stmt->Attribute & (HII_DISPLAY_GRAYOUT | HII_DISPLAY_READONLY | HII_DISPLAY_LOCK)) != 0))
    {
      continue;
    }
    if (ParseRefOpCode (Stmt->OpCode, &FormData->FormSetGuid, &StmtGuid, &StmtFormId, &StmtQId)) {
      if (CompareGuid (&StmtGuid, &Hop->TargetFormSetGuid) && (StmtFormId == Hop->TargetFormId)) {
        return Stmt;
      }
    }
  }

  return NULL;
}

typedef struct {
  EFI_HII_HANDLE  HiiHandle;
  EFI_GUID        FormSetGuid;
  EFI_STRING_ID   FormSetTitleId;
  UINT16          FormId;
  EFI_STRING_ID   FormTitleId;
  BOOLEAN         IsDefaultForm;
  CONST UINT8     *FormBody;
  UINTN           FormBodyLen;
} GUI_HII_FORM_RECORD;

typedef struct {
  GUI_HII_FORM_RECORD  *Forms;
  UINTN                FormCount;
  VOID                 **ExportedBuffers;
  UINTN                ExportedCount;
  UINTN                ExportedCapacity;
} GUI_HII_CATALOG;

typedef struct {
  EFI_HII_HANDLE  HiiHandle;
  UINT16          FormId;
} GUI_VISITED_FORM;

typedef struct {
  CONST GUI_HII_FORM_RECORD  *Form;
  UINTN                      Depth;
  UINTN                      ExitCount;
  UINTN                      HopCount;
  GUI_SEARCH_HOP             Hops[SEARCH_MAX_HOPS];
  CHAR16                     Path[SEARCH_PATH_CHARS];
} GUI_BFS_NODE;

typedef struct {
  GUI_SEARCH_ENTRY  *Entries;
  UINTN             EntryCount;
} GUI_SEARCH_INDEX;

STATIC
VOID
IndexFormsPackage (
  IN OUT GUI_HII_CATALOG  *Catalog,
  IN     EFI_HII_HANDLE   HiiHandle,
  IN     CONST UINT8      *Data,
  IN     UINTN            Len
  )
{
  UINTN                Off;
  UINTN                ScopeDepth;
  BOOLEAN              InFormSet;
  UINTN                FormSetScope;
  BOOLEAN              SeenFormInSet;
  BOOLEAN              InForm;
  UINTN                FormScope;
  EFI_GUID             CurFormSetGuid;
  EFI_STRING_ID        CurFormSetTitleId;
  GUI_HII_FORM_RECORD  *CurFormRec;

  if ((Catalog == NULL) || (Catalog->Forms == NULL) || (Data == NULL) || (Len == 0)) {
    return;
  }

  Off               = 0;
  ScopeDepth        = 0;
  InFormSet         = FALSE;
  FormSetScope      = 0;
  SeenFormInSet     = FALSE;
  InForm            = FALSE;
  FormScope         = 0;
  CurFormSetTitleId = 0;
  CurFormRec        = NULL;
  ZeroMem (&CurFormSetGuid, sizeof (CurFormSetGuid));

  while ((Off + sizeof (EFI_IFR_OP_HEADER)) <= Len) {
    CONST EFI_IFR_OP_HEADER  *OpHdr = (CONST EFI_IFR_OP_HEADER *)(Data + Off);

    if ((OpHdr->Length < sizeof (EFI_IFR_OP_HEADER)) || ((Off + OpHdr->Length) > Len)) {
      break;
    }

    if (OpHdr->OpCode == EFI_IFR_FORM_SET_OP) {
      if (OpHdr->Length >= sizeof (EFI_IFR_FORM_SET)) {
        CONST EFI_IFR_FORM_SET  *Fs = (CONST EFI_IFR_FORM_SET *)OpHdr;
        CopyMem (&CurFormSetGuid, &Fs->Guid, sizeof (EFI_GUID));
        CurFormSetTitleId = Fs->FormSetTitle;
        InFormSet         = (OpHdr->Scope != 0);
        FormSetScope      = ScopeDepth;
        SeenFormInSet     = FALSE;
        InForm            = FALSE;
        CurFormRec        = NULL;
      }
    } else if (OpHdr->OpCode == EFI_IFR_FORM_OP) {
      if (InFormSet && !InForm &&
          (OpHdr->Length >= sizeof (EFI_IFR_FORM)) &&
          (Catalog->FormCount < SEARCH_MAX_FORMS))
      {
        CONST EFI_IFR_FORM  *FormOp = (CONST EFI_IFR_FORM *)OpHdr;
        CurFormRec = &Catalog->Forms[Catalog->FormCount++];
        ZeroMem (CurFormRec, sizeof (*CurFormRec));
        CurFormRec->HiiHandle      = HiiHandle;
        CopyGuid (&CurFormRec->FormSetGuid, &CurFormSetGuid);
        CurFormRec->FormSetTitleId = CurFormSetTitleId;
        CurFormRec->FormId         = FormOp->FormId;
        CurFormRec->FormTitleId    = FormOp->FormTitle;
        CurFormRec->IsDefaultForm  = !SeenFormInSet;
        CurFormRec->FormBody       = Data + Off + OpHdr->Length;
        CurFormRec->FormBodyLen    = 0;
        SeenFormInSet              = TRUE;
        if (OpHdr->Scope != 0) {
          InForm    = TRUE;
          FormScope = ScopeDepth;
        } else {
          CurFormRec = NULL;
        }
      }
    } else if (OpHdr->OpCode == EFI_IFR_FORM_MAP_OP) {
      if (InFormSet && !InForm &&
          (OpHdr->Length >= sizeof (EFI_IFR_FORM_MAP)) &&
          (Catalog->FormCount < SEARCH_MAX_FORMS))
      {
        CONST EFI_IFR_FORM_MAP  *MapOp = (CONST EFI_IFR_FORM_MAP *)OpHdr;
        CurFormRec = &Catalog->Forms[Catalog->FormCount++];
        ZeroMem (CurFormRec, sizeof (*CurFormRec));
        CurFormRec->HiiHandle      = HiiHandle;
        CopyGuid (&CurFormRec->FormSetGuid, &CurFormSetGuid);
        CurFormRec->FormSetTitleId = CurFormSetTitleId;
        CurFormRec->FormId         = MapOp->FormId;
        CurFormRec->FormTitleId    = 0;
        CurFormRec->IsDefaultForm  = !SeenFormInSet;
        CurFormRec->FormBody       = Data + Off + OpHdr->Length;
        CurFormRec->FormBodyLen    = 0;
        SeenFormInSet              = TRUE;
        if (OpHdr->Scope != 0) {
          InForm    = TRUE;
          FormScope = ScopeDepth;
        } else {
          CurFormRec = NULL;
        }
      }
    } else if (OpHdr->OpCode == EFI_IFR_END_OP) {
      if (ScopeDepth > 0) {
        ScopeDepth--;
      }
      if (InForm && (ScopeDepth == FormScope)) {
        if (CurFormRec != NULL) {
          CurFormRec->FormBodyLen = (UINTN)((Data + Off) - CurFormRec->FormBody);
        }
        InForm     = FALSE;
        CurFormRec = NULL;
      }
      if (InFormSet && (ScopeDepth == FormSetScope)) {
        InFormSet = FALSE;
      }
    }

    if (OpHdr->Scope != 0) {
      ScopeDepth++;
    }

    Off += OpHdr->Length;
  }

  if (InForm && (CurFormRec != NULL) && ((Data + Off) >= CurFormRec->FormBody)) {
    CurFormRec->FormBodyLen = (UINTN)((Data + Off) - CurFormRec->FormBody);
  }
}

STATIC
VOID
FreeHiiCatalog (
  IN OUT GUI_HII_CATALOG  *Catalog
  )
{
  UINTN  Idx;

  if (Catalog == NULL) {
    return;
  }

  if (Catalog->ExportedBuffers != NULL) {
    for (Idx = 0; Idx < Catalog->ExportedCount; Idx++) {
      if (Catalog->ExportedBuffers[Idx] != NULL) {
        FreePool (Catalog->ExportedBuffers[Idx]);
      }
    }
    FreePool (Catalog->ExportedBuffers);
  }

  if (Catalog->Forms != NULL) {
    FreePool (Catalog->Forms);
  }

  ZeroMem (Catalog, sizeof (*Catalog));
}

STATIC
VOID
BuildHiiCatalog (
  OUT GUI_HII_CATALOG  *Catalog
  )
{
  EFI_HII_DATABASE_PROTOCOL  *HiiDb;
  EFI_HII_HANDLE             *Handles;
  UINTN                      HandleCount;
  UINTN                      Idx;
  EFI_STATUS                 Status;

  if (Catalog == NULL) {
    return;
  }

  ZeroMem (Catalog, sizeof (*Catalog));
  HiiDb = NULL;
  Status = gBS->LocateProtocol (&gEfiHiiDatabaseProtocolGuid, NULL, (VOID **)&HiiDb);
  if (EFI_ERROR (Status) || (HiiDb == NULL)) {
    return;
  }

  Handles = HiiGetHiiHandles (NULL);
  if (Handles == NULL) {
    return;
  }

  HandleCount = 0;
  while (Handles[HandleCount] != NULL) {
    HandleCount++;
  }
  if (HandleCount == 0) {
    FreePool (Handles);
    return;
  }

  Catalog->Forms           = AllocateZeroPool (SEARCH_MAX_FORMS * sizeof (GUI_HII_FORM_RECORD));
  Catalog->ExportedBuffers = AllocateZeroPool (HandleCount * sizeof (VOID *));
  if ((Catalog->Forms == NULL) || (Catalog->ExportedBuffers == NULL)) {
    FreePool (Handles);
    FreeHiiCatalog (Catalog);
    return;
  }
  Catalog->ExportedCapacity = HandleCount;

  for (Idx = 0; (Idx < HandleCount) && (Catalog->FormCount < SEARCH_MAX_FORMS); Idx++) {
    UINTN                        BufSize;
    EFI_HII_PACKAGE_LIST_HEADER  *PkgList;
    UINT8                        *Base;
    UINTN                        TotalLen;
    UINTN                        Offset;
    BOOLEAN                      HasForms;

    BufSize = 0;
    Status  = HiiDb->ExportPackageLists (HiiDb, Handles[Idx], &BufSize, NULL);
    if ((Status != EFI_BUFFER_TOO_SMALL) || (BufSize < sizeof (EFI_HII_PACKAGE_LIST_HEADER))) {
      continue;
    }

    PkgList = AllocatePool (BufSize);
    if (PkgList == NULL) {
      continue;
    }

    Status = HiiDb->ExportPackageLists (HiiDb, Handles[Idx], &BufSize, PkgList);
    if (EFI_ERROR (Status)) {
      FreePool (PkgList);
      continue;
    }

    Base     = (UINT8 *)PkgList;
    TotalLen = PkgList->PackageLength;
    if (TotalLen > BufSize) {
      TotalLen = BufSize;
    }

    HasForms = FALSE;
    Offset   = sizeof (EFI_HII_PACKAGE_LIST_HEADER);
    while ((Offset + sizeof (EFI_HII_PACKAGE_HEADER)) <= TotalLen) {
      EFI_HII_PACKAGE_HEADER  *PkgHdr = (EFI_HII_PACKAGE_HEADER *)(Base + Offset);
      UINT32                  PkgLen  = PkgHdr->Length;

      if (PkgHdr->Type == EFI_HII_PACKAGE_END) {
        break;
      }
      if ((PkgLen < sizeof (EFI_HII_PACKAGE_HEADER)) || ((Offset + PkgLen) > TotalLen)) {
        break;
      }
      if (PkgHdr->Type == EFI_HII_PACKAGE_FORMS) {
        HasForms = TRUE;
        IndexFormsPackage (
          Catalog,
          Handles[Idx],
          Base + Offset + sizeof (EFI_HII_PACKAGE_HEADER),
          PkgLen - sizeof (EFI_HII_PACKAGE_HEADER)
          );
      }
      Offset += PkgLen;
    }

    if (HasForms && (Catalog->ExportedCount < Catalog->ExportedCapacity)) {
      Catalog->ExportedBuffers[Catalog->ExportedCount++] = PkgList;
    } else {
      FreePool (PkgList);
    }
  }

  FreePool (Handles);
}

STATIC
CONST GUI_HII_FORM_RECORD *
FindCatalogForm (
  IN CONST GUI_HII_CATALOG  *Catalog,
  IN EFI_HII_HANDLE         HiiHandleHint,
  IN CONST EFI_GUID         *FormSetGuid,
  IN UINT16                 FormId
  )
{
  UINTN                      Idx;
  CONST GUI_HII_FORM_RECORD  *Fallback;
  BOOLEAN                    HaveGuid;

  if ((Catalog == NULL) || (Catalog->Forms == NULL)) {
    return NULL;
  }

  Fallback = NULL;
  HaveGuid = (FormSetGuid != NULL) && !IsZeroGuid (FormSetGuid);

  for (Idx = 0; Idx < Catalog->FormCount; Idx++) {
    CONST GUI_HII_FORM_RECORD  *Rec = &Catalog->Forms[Idx];

    if (HaveGuid) {
      if (!CompareGuid (&Rec->FormSetGuid, FormSetGuid)) {
        continue;
      }
    } else if (HiiHandleHint != NULL) {
      if (Rec->HiiHandle != HiiHandleHint) {
        continue;
      }
    } else {
      continue;
    }

    if (FormId != 0) {
      if (Rec->FormId == FormId) {
        return Rec;
      }
    } else {
      if (Rec->IsDefaultForm) {
        return Rec;
      }
      if (Fallback == NULL) {
        Fallback = Rec;
      }
    }
  }

  return Fallback;
}

STATIC
BOOLEAN
IsFormVisited (
  IN CONST GUI_VISITED_FORM  *Visited,
  IN UINTN                   VisitedCount,
  IN EFI_HII_HANDLE          HiiHandle,
  IN UINT16                  FormId
  )
{
  UINTN  Idx;

  for (Idx = 0; Idx < VisitedCount; Idx++) {
    if ((Visited[Idx].HiiHandle == HiiHandle) && (Visited[Idx].FormId == FormId)) {
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
VOID
MarkFormVisited (
  IN OUT GUI_VISITED_FORM  *Visited,
  IN OUT UINTN             *VisitedCount,
  IN     UINTN             MaxVisited,
  IN     EFI_HII_HANDLE    HiiHandle,
  IN     UINT16            FormId
  )
{
  if ((*VisitedCount >= MaxVisited) || IsFormVisited (Visited, *VisitedCount, HiiHandle, FormId)) {
    return;
  }

  Visited[*VisitedCount].HiiHandle = HiiHandle;
  Visited[*VisitedCount].FormId    = FormId;
  (*VisitedCount)++;
}

STATIC
CHAR16 *
DupWideString (
  IN CONST CHAR16  *Src
  )
{
  if (Src == NULL) {
    return NULL;
  }
  return AllocateCopyPool (StrSize (Src), Src);
}

STATIC
VOID
FreeSearchIndex (
  IN OUT GUI_SEARCH_INDEX  *Index
  )
{
  UINTN  Idx;

  if (Index == NULL) {
    return;
  }

  if (Index->Entries != NULL) {
    for (Idx = 0; Idx < Index->EntryCount; Idx++) {
      if (Index->Entries[Idx].Prompt != NULL) {
        FreePool (Index->Entries[Idx].Prompt);
      }
      if (Index->Entries[Idx].Help != NULL) {
        FreePool (Index->Entries[Idx].Help);
      }
      if (Index->Entries[Idx].Path != NULL) {
        FreePool (Index->Entries[Idx].Path);
      }
    }
    FreePool (Index->Entries);
  }

  ZeroMem (Index, sizeof (*Index));
}

STATIC
VOID
BuildSearchIndex (
  IN  FORM_DISPLAY_ENGINE_FORM       *FormData,
  IN  FORM_DISPLAY_ENGINE_STATEMENT  **Items,
  IN  UINTN                          ItemCount,
  OUT GUI_SEARCH_INDEX               *Index
  )
{
  GUI_HII_CATALOG   Catalog;
  GUI_BFS_NODE      *Queue;
  GUI_VISITED_FORM  *Visited;
  UINTN             QueueHead;
  UINTN             QueueTail;
  UINTN             VisitedCount;
  UINTN             Idx;

  if (Index == NULL) {
    return;
  }

  ZeroMem (Index, sizeof (*Index));
  if ((FormData == NULL) || (Items == NULL)) {
    return;
  }

  Index->Entries = AllocateZeroPool (SEARCH_MAX_ENTRIES * sizeof (GUI_SEARCH_ENTRY));
  if (Index->Entries == NULL) {
    return;
  }

  ZeroMem (&Catalog, sizeof (Catalog));
  BuildHiiCatalog (&Catalog);

  Queue   = AllocateZeroPool (SEARCH_MAX_BFS_QUEUE * sizeof (GUI_BFS_NODE));
  Visited = AllocateZeroPool (SEARCH_MAX_FORMS * sizeof (GUI_VISITED_FORM));
  QueueHead    = 0;
  QueueTail    = 0;
  VisitedCount = 0;

  if (Visited != NULL) {
    MarkFormVisited (Visited, &VisitedCount, SEARCH_MAX_FORMS, FormData->HiiHandle, FormData->FormId);
  }

  //
  // 1. Index selectable statements on the current form first (ranked first)
  //    and seed BFS from live REF statements on the current form.
  //
  for (Idx = 0; (Idx < ItemCount) && (Index->EntryCount < SEARCH_MAX_ENTRIES); Idx++) {
    FORM_DISPLAY_ENGINE_STATEMENT  *Stmt = Items[Idx];
    EFI_STRING_ID                  PromptId;
    EFI_STRING_ID                  HelpId;
    EFI_STRING_ID                  TextTwoId;
    EFI_STRING                     PromptStr;
    EFI_STRING                     HelpStr;
    GUI_SEARCH_ENTRY               *Entry;

    if (!IsStatementSelectable (Stmt)) {
      continue;
    }

    GetStatementHeader (Stmt, &PromptId, &HelpId, &TextTwoId);
    PromptStr = (PromptId != 0) ? HiiGetString (FormData->HiiHandle, PromptId, NULL) : NULL;
    if (IsBlankString (PromptStr) || IsLegacyBackEntry (PromptStr)) {
      if (PromptStr != NULL) {
        FreePool (PromptStr);
      }
      continue;
    }

    HelpStr = (HelpId != 0) ? HiiGetString (FormData->HiiHandle, HelpId, NULL) : NULL;
    if ((HelpStr != NULL) && IsBlankString (HelpStr)) {
      FreePool (HelpStr);
      HelpStr = NULL;
    }

    Entry                        = &Index->Entries[Index->EntryCount++];
    Entry->Target.IsCurrentForm  = TRUE;
    Entry->Target.LocalItemIndex = Idx;
    Entry->Prompt                = PromptStr;
    Entry->Help                  = HelpStr;
    Entry->Path                  = NULL;

    //
    // Seed BFS from live enabled REF links on the current form.
    //
    if ((Catalog.FormCount > 0) && (Queue != NULL) && (Visited != NULL) &&
        (QueueTail < SEARCH_MAX_BFS_QUEUE) &&
        (Stmt->OpCode != NULL) && (Stmt->OpCode->OpCode == EFI_IFR_REF_OP) &&
        ((Stmt->Attribute & (HII_DISPLAY_GRAYOUT | HII_DISPLAY_READONLY | HII_DISPLAY_LOCK)) == 0))
    {
      EFI_GUID                   TargetGuid;
      UINT16                     TargetFormId;
      EFI_QUESTION_ID            RefQId;
      CONST GUI_HII_FORM_RECORD  *TargetForm;

      if (ParseRefOpCode (Stmt->OpCode, &FormData->FormSetGuid, &TargetGuid, &TargetFormId, &RefQId)) {
        TargetForm = FindCatalogForm (&Catalog, FormData->HiiHandle, &TargetGuid, TargetFormId);
        if ((TargetForm != NULL) && !IsFormVisited (Visited, VisitedCount, TargetForm->HiiHandle, TargetForm->FormId)) {
          GUI_BFS_NODE  *Node = &Queue[QueueTail++];
          MarkFormVisited (Visited, &VisitedCount, SEARCH_MAX_FORMS, TargetForm->HiiHandle, TargetForm->FormId);
          ZeroMem (Node, sizeof (*Node));
          Node->Form                  = TargetForm;
          Node->Depth                 = 1;
          Node->ExitCount             = 0;
          Node->HopCount              = 1;
          CopyGuid (&Node->Hops[0].TargetFormSetGuid, &TargetGuid);
          Node->Hops[0].TargetFormId  = TargetFormId;
          Node->Hops[0].QuestionId    = RefQId;
          UnicodeSPrint (Node->Path, sizeof (Node->Path), L"%s", Entry->Prompt);
        }
      }
    }
  }

  //
  // 2. When inside a sub-menu, also seed BFS from the Front Page root
  //    (unwinding via ExitCount = mBreadcrumbCount - 1 first).
  //
  if ((Catalog.FormCount > 0) && (Queue != NULL) && (Visited != NULL) &&
      (mBreadcrumbCount > 1) && (QueueTail < SEARCH_MAX_BFS_QUEUE))
  {
    CONST GUI_HII_FORM_RECORD  *RootForm = FindCatalogForm (
                                             &Catalog,
                                             mBreadcrumbs[0].HiiHandle,
                                             &mBreadcrumbs[0].FormSetGuid,
                                             mBreadcrumbs[0].FormId
                                             );
    if ((RootForm != NULL) && !IsFormVisited (Visited, VisitedCount, RootForm->HiiHandle, RootForm->FormId)) {
      GUI_BFS_NODE  *Node = &Queue[QueueTail++];
      MarkFormVisited (Visited, &VisitedCount, SEARCH_MAX_FORMS, RootForm->HiiHandle, RootForm->FormId);
      ZeroMem (Node, sizeof (*Node));
      Node->Form      = RootForm;
      Node->Depth     = 0;
      Node->ExitCount = mBreadcrumbCount - 1;
      Node->HopCount  = 0;
      Node->Path[0]   = L'\0';
    }
  }

  //
  // 3. Bounded BFS across reachable HII forms.
  //
  if ((Catalog.FormCount > 0) && (Queue != NULL) && (Visited != NULL)) {
    while ((QueueHead < QueueTail) && (Index->EntryCount < SEARCH_MAX_ENTRIES)) {
      GUI_BFS_NODE               *Node = &Queue[QueueHead++];
      CONST GUI_HII_FORM_RECORD  *Form = Node->Form;
      CONST UINT8                *Body;
      UINTN                      BodyLen;
      UINTN                      Off;
      CHAR16                     DefaultPath[128];

      if ((Form == NULL) || (Form->FormBody == NULL) || (Form->FormBodyLen == 0)) {
        continue;
      }

      DefaultPath[0] = L'\0';
      if (Node->Path[0] == L'\0') {
        EFI_STRING  TitleStr = NULL;
        if (Form->FormTitleId != 0) {
          TitleStr = HiiGetString (Form->HiiHandle, Form->FormTitleId, NULL);
        }
        if (IsBlankString (TitleStr) && (Form->FormSetTitleId != 0)) {
          if (TitleStr != NULL) {
            FreePool (TitleStr);
          }
          TitleStr = HiiGetString (Form->HiiHandle, Form->FormSetTitleId, NULL);
        }
        if (!IsBlankString (TitleStr)) {
          UnicodeSPrint (DefaultPath, sizeof (DefaultPath), L"%s", TitleStr);
        } else if (mBreadcrumbCount > 0) {
          UnicodeSPrint (DefaultPath, sizeof (DefaultPath), L"%s", mBreadcrumbs[0].Title);
        }
        if (TitleStr != NULL) {
          FreePool (TitleStr);
        }
      }

      Body    = Form->FormBody;
      BodyLen = Form->FormBodyLen;
      Off     = 0;

      while (((Off + sizeof (EFI_IFR_OP_HEADER)) <= BodyLen) && (Index->EntryCount < SEARCH_MAX_ENTRIES)) {
        CONST EFI_IFR_OP_HEADER        *OpHdr = (CONST EFI_IFR_OP_HEADER *)(Body + Off);
        CONST EFI_IFR_QUESTION_HEADER  *QHdr;
        EFI_STRING                     PromptStr;
        EFI_STRING                     HelpStr;
        GUI_SEARCH_ENTRY               *Entry;

        if ((OpHdr->Length < sizeof (EFI_IFR_OP_HEADER)) || ((Off + OpHdr->Length) > BodyLen)) {
          break;
        }

        if (!IsIfrQuestionSelectable (OpHdr->OpCode) ||
            (OpHdr->Length < (sizeof (EFI_IFR_OP_HEADER) + sizeof (EFI_IFR_QUESTION_HEADER))))
        {
          Off += OpHdr->Length;
          continue;
        }

        QHdr      = (CONST EFI_IFR_QUESTION_HEADER *)((CONST UINT8 *)OpHdr + sizeof (EFI_IFR_OP_HEADER));
        PromptStr = (QHdr->Header.Prompt != 0) ? HiiGetString (Form->HiiHandle, QHdr->Header.Prompt, NULL) : NULL;
        if (IsBlankString (PromptStr) || IsLegacyBackEntry (PromptStr)) {
          if (PromptStr != NULL) {
            FreePool (PromptStr);
          }
          Off += OpHdr->Length;
          continue;
        }

        HelpStr = (QHdr->Header.Help != 0) ? HiiGetString (Form->HiiHandle, QHdr->Header.Help, NULL) : NULL;
        if ((HelpStr != NULL) && IsBlankString (HelpStr)) {
          FreePool (HelpStr);
          HelpStr = NULL;
        }

        Entry                       = &Index->Entries[Index->EntryCount++];
        Entry->Target.IsCurrentForm = FALSE;
        Entry->Target.ExitCount     = Node->ExitCount;
        Entry->Target.HopCount      = Node->HopCount;
        if (Node->HopCount > 0) {
          CopyMem (Entry->Target.Hops, Node->Hops, Node->HopCount * sizeof (GUI_SEARCH_HOP));
        }
        CopyGuid (&Entry->Target.DestFormSetGuid, &Form->FormSetGuid);
        Entry->Target.DestFormId     = Form->FormId;
        Entry->Target.DestQuestionId = QHdr->QuestionId;
        Entry->Prompt                = PromptStr;
        Entry->Help                  = HelpStr;
        Entry->Path                  = DupWideString ((Node->Path[0] != L'\0') ? Node->Path : DefaultPath);

        if ((OpHdr->OpCode == EFI_IFR_REF_OP) &&
            (Node->Depth < SEARCH_MAX_DEPTH) &&
            (Node->HopCount < SEARCH_MAX_HOPS) &&
            (QueueTail < SEARCH_MAX_BFS_QUEUE))
        {
          EFI_GUID                   TargetGuid;
          UINT16                     TargetFormId;
          EFI_QUESTION_ID            RefQId;
          CONST GUI_HII_FORM_RECORD  *ChildForm;

          if (ParseRefOpCode (OpHdr, &Form->FormSetGuid, &TargetGuid, &TargetFormId, &RefQId)) {
            ChildForm = FindCatalogForm (&Catalog, Form->HiiHandle, &TargetGuid, TargetFormId);
            if ((ChildForm != NULL) && !IsFormVisited (Visited, VisitedCount, ChildForm->HiiHandle, ChildForm->FormId)) {
              GUI_BFS_NODE  *Child = &Queue[QueueTail++];
              MarkFormVisited (Visited, &VisitedCount, SEARCH_MAX_FORMS, ChildForm->HiiHandle, ChildForm->FormId);
              ZeroMem (Child, sizeof (*Child));
              Child->Form      = ChildForm;
              Child->Depth     = Node->Depth + 1;
              Child->ExitCount = Node->ExitCount;
              Child->HopCount  = Node->HopCount + 1;
              if (Node->HopCount > 0) {
                CopyMem (Child->Hops, Node->Hops, Node->HopCount * sizeof (GUI_SEARCH_HOP));
              }
              CopyGuid (&Child->Hops[Node->HopCount].TargetFormSetGuid, &TargetGuid);
              Child->Hops[Node->HopCount].TargetFormId = TargetFormId;
              Child->Hops[Node->HopCount].QuestionId   = RefQId;
              if (Node->Path[0] != L'\0') {
                UnicodeSPrint (Child->Path, sizeof (Child->Path), L"%s > %s", Node->Path, Entry->Prompt);
              } else {
                UnicodeSPrint (Child->Path, sizeof (Child->Path), L"%s", Entry->Prompt);
              }
            }
          }
        }

        Off += OpHdr->Length;
      }
    }
  }

  if (Visited != NULL) {
    FreePool (Visited);
  }
  if (Queue != NULL) {
    FreePool (Queue);
  }
  FreeHiiCatalog (&Catalog);
}

STATIC
BOOLEAN
RunSearchModal (
  IN  FORM_DISPLAY_ENGINE_FORM       *FormData,
  IN  FORM_DISPLAY_ENGINE_STATEMENT  **Items,
  IN  UINTN                          ItemCount,
  OUT GUI_SEARCH_TARGET              *ChosenTarget
  )
{
  GUI_SEARCH_INDEX  Index;
  UINTN             *Matches;
  UINTN             MatchCount;
  UINTN             Sel;
  UINTN             Scroll;
  UINTN             MaxRows;
  CHAR16            Query[64];
  UINTN             QueryLen;
  BOOLEAN           MatchesDirty;
  BOOLEAN           Result;
  INTN              ModalW;
  INTN              ModalH;
  INTN              ModalX;
  INTN              ModalY;
  INTN              InputX;
  INTN              InputY;
  INTN              InputW;
  INTN              InputH;
  INTN              ListY;
  INTN              ListH;
  INTN              FooterY;
  INTN              RowH;
  GUI_INPUT_EVENT   Event;
  INTN              MouseX;
  INTN              MouseY;

  if ((FormData == NULL) || (Items == NULL) || (ChosenTarget == NULL)) {
    return FALSE;
  }

  ZeroMem (ChosenTarget, sizeof (*ChosenTarget));
  ZeroMem (&Index, sizeof (Index));
  BuildSearchIndex (FormData, Items, ItemCount, &Index);

  Matches = AllocateZeroPool (SEARCH_MAX_ENTRIES * sizeof (UINTN));
  if (Matches == NULL) {
    FreeSearchIndex (&Index);
    return FALSE;
  }

  mChrome      = GuiChromeRefresh ();
  Query[0]     = L'\0';
  QueryLen     = 0;
  MatchCount   = 0;
  Sel          = 0;
  Scroll       = 0;
  MatchesDirty = TRUE;
  Result       = FALSE;

  RowH   = 46;
  ModalW = 920;
  {
    INTN  FixedH     = 132 + 62;
    INTN  TargetRows = 9;
    INTN  AvailRows  = ((INTN)mCanvas.Height - (MODAL_MARGIN * 2) - FixedH) / RowH;
    if (AvailRows < 1) {
      AvailRows = 1;
    }
    if (TargetRows > AvailRows) {
      TargetRows = AvailRows;
    }
    ModalH = FixedH + (TargetRows * RowH);
  }
  FitModalToCanvas (&ModalW, &ModalH, &ModalX, &ModalY);
  InputX  = ModalX + 24;
  InputY  = ModalY + 72;
  InputW  = ModalW - 48;
  InputH  = 44;
  ListY   = ModalY + 132;
  FooterY = ModalY + ModalH - 50;
  ListH   = FooterY - 10 - ListY;
  if (ListH < RowH) {
    ListH = RowH;
  }
  MaxRows = (UINTN)(ListH / RowH);
  if (MaxRows < 1) {
    MaxRows = 1;
  }

  CanvasRestoreCursor (&mCanvas);
  CanvasFillRectAlpha (&mCanvas, 0, 0, (INTN)mCanvas.Width, (INTN)mCanvas.Height, GUI_RGB (0, 0, 0), 160);
  CanvasPresent (&mCanvas);

  {
    BOOLEAN  Redraw = TRUE;

    while (TRUE) {
      if (Redraw) {
        UINTN  Idx;

        CanvasClearCursor (&mCanvas);

        if (MatchesDirty) {
          UINTN  Tier;

          MatchCount = 0;
          if (QueryLen == 0) {
            for (Idx = 0; (Idx < Index.EntryCount) && (MatchCount < SEARCH_MAX_ENTRIES); Idx++) {
              Matches[MatchCount++] = Idx;
            }
          } else {
            //
            // Rank matches in 3 tiers:
            //   Tier 0: current-form entries (prompt or help match)
            //   Tier 1: global entries with prompt match
            //   Tier 2: global entries with breadcrumb path or help match
            //
            for (Tier = 0; (Tier < 3) && (MatchCount < SEARCH_MAX_ENTRIES); Tier++) {
              for (Idx = 0; (Idx < Index.EntryCount) && (MatchCount < SEARCH_MAX_ENTRIES); Idx++) {
                CONST GUI_SEARCH_ENTRY  *Entry = &Index.Entries[Idx];
                BOOLEAN                 PromptHit = (Entry->Prompt != NULL) && WideContainsNoCase (Entry->Prompt, Query);
                BOOLEAN                 PathHit   = (Entry->Path != NULL) && WideContainsNoCase (Entry->Path, Query);
                BOOLEAN                 HelpHit   = (Entry->Help != NULL) && WideContainsNoCase (Entry->Help, Query);

                if (Tier == 0) {
                  if (Entry->Target.IsCurrentForm && (PromptHit || HelpHit)) {
                    Matches[MatchCount++] = Idx;
                  }
                } else if (Tier == 1) {
                  if (!Entry->Target.IsCurrentForm && PromptHit) {
                    Matches[MatchCount++] = Idx;
                  }
                } else {
                  if (!Entry->Target.IsCurrentForm && !PromptHit && (PathHit || HelpHit)) {
                    Matches[MatchCount++] = Idx;
                  }
                }
              }
            }
          }
          Sel          = 0;
          Scroll       = 0;
          MatchesDirty = FALSE;
        }

        if (MatchCount == 0) {
          Sel    = 0;
          Scroll = 0;
        } else {
          if (Sel >= MatchCount) {
            Sel = MatchCount - 1;
          }
          if (Sel < Scroll) {
            Scroll = Sel;
          }
          if (Sel >= (Scroll + MaxRows)) {
            Scroll = Sel - MaxRows + 1;
          }
        }

        CanvasFillRect (&mCanvas, ModalX, ModalY, ModalW, ModalH, COLOR_BG_MODAL);
        CanvasDrawBorder (&mCanvas, ModalX, ModalY, ModalW, ModalH, LAYOUT_BORDER_W, COLOR_ACCENT);

        DrawStringEllipsis (
          &mCanvas,
          ModalX + 24,
          ModalY + 18,
          mChrome->SearchTitle,
          ModalW - 48,
          1,
          COLOR_ACCENT
          );
        CanvasFillRect (&mCanvas, ModalX + 20, ModalY + 58, ModalW - 40, 2, COLOR_BORDER);

        CanvasFillRect (&mCanvas, InputX, InputY, InputW, InputH, COLOR_BG_MAIN);
        CanvasDrawBorder (&mCanvas, InputX, InputY, InputW, InputH, 2, (QueryLen > 0) ? COLOR_ACCENT : COLOR_BORDER);
        if (QueryLen == 0) {
          DrawStringEllipsis (
            &mCanvas,
            InputX + 12,
            InputY + (InputH - FontLineHeight ()) / 2,
            mChrome->SearchPlaceholder,
            InputW - 24,
            1,
            COLOR_TEXT_DIM
            );
        } else {
          INTN  QueryW = FontMeasureString (Query, 1);
          INTN  DrawW  = InputW - 24;
          INTN  CaretX;

          DrawStringEllipsis (
            &mCanvas,
            InputX + 12,
            InputY + (InputH - FontLineHeight ()) / 2,
            Query,
            DrawW,
            1,
            COLOR_TEXT_PRIMARY
            );
          CaretX = InputX + 12 + QueryW + 2;
          if ((CaretX < (InputX + InputW - 8)) && (QueryW < DrawW)) {
            CanvasFillRect (
              &mCanvas,
              CaretX,
              InputY + 6,
              2,
              InputH - 12,
              COLOR_ACCENT
              );
          }
        }

        if (MatchCount == 0) {
          DrawCenteredClipped (
            ModalX + 24,
            ListY,
            ModalW - 48,
            (INTN)(MaxRows * (UINTN)RowH),
            mChrome->SearchNoResults,
            COLOR_TEXT_DIM
            );
        } else {
          CONST CHAR16  *PathSep = L" \x00B7 ";
          INTN          SepW     = FontMeasureString (PathSep, 1);
          INTN          RowTextX = ModalX + 30;
          INTN          AvailW   = ModalW - 60;

          for (Idx = 0; (Idx < MaxRows) && ((Scroll + Idx) < MatchCount); Idx++) {
            CONST GUI_SEARCH_ENTRY         *Entry = &Index.Entries[Matches[Scroll + Idx]];
            INTN                           RowY   = ListY + (INTN)Idx * RowH;
            INTN                           TextY  = RowY + ((RowH - 4 - FontLineHeight ()) / 2);
            EFI_GRAPHICS_OUTPUT_BLT_PIXEL  PromptCol;
            CONST CHAR16                   *PromptTxt;

            if ((Scroll + Idx) == Sel) {
              CanvasFillRect (&mCanvas, ModalX + 12, RowY, ModalW - 28, RowH - 4, COLOR_BG_ROW_HOVER);
              CanvasFillRect (&mCanvas, ModalX + 12, RowY, LAYOUT_ACCENT_BAR_W, RowH - 4, COLOR_ACCENT);
            }

            PromptCol = ((Scroll + Idx) == Sel) ? COLOR_TEXT_PRIMARY : COLOR_TEXT_SECONDARY;
            PromptTxt = (Entry->Prompt != NULL) ? Entry->Prompt : mChrome->EntryFallback;

            if (Entry->Target.IsCurrentForm || (Entry->Path == NULL) || (Entry->Path[0] == L'\0')) {
              DrawStringEllipsis (&mCanvas, RowTextX, TextY, PromptTxt, AvailW, 1, PromptCol);
            } else {
              INTN  PromptW = FontMeasureString (PromptTxt, 1);
              INTN  PathW   = FontMeasureString (Entry->Path, 1);

              if ((PromptW + SepW + PathW) <= AvailW) {
                FontDrawString (&mCanvas, RowTextX, TextY, PromptTxt, 1, PromptCol);
                FontDrawString (&mCanvas, RowTextX + PromptW, TextY, PathSep, 1, COLOR_TEXT_DIM);
                FontDrawString (&mCanvas, RowTextX + PromptW + SepW, TextY, Entry->Path, 1, COLOR_TEXT_DIM);
              } else {
                INTN  MaxPromptW = (AvailW * 55) / 100;
                INTN  UsedPromptW;
                INTN  RemW;

                if (MaxPromptW < 80) {
                  MaxPromptW = AvailW;
                }
                UsedPromptW = (PromptW < MaxPromptW) ? PromptW : MaxPromptW;
                DrawStringEllipsis (&mCanvas, RowTextX, TextY, PromptTxt, UsedPromptW, 1, PromptCol);

                RemW = AvailW - UsedPromptW - SepW;
                if (RemW > 36) {
                  FontDrawString (&mCanvas, RowTextX + UsedPromptW, TextY, PathSep, 1, COLOR_TEXT_DIM);
                  DrawStringEllipsis (&mCanvas, RowTextX + UsedPromptW + SepW, TextY, Entry->Path, RemW, 1, COLOR_TEXT_DIM);
                }
              }
            }
          }

          DrawScrollbar (
            ModalX + ModalW - 12,
            ListY,
            (INTN)(MaxRows * (UINTN)RowH),
            6,
            MaxRows,
            MatchCount,
            Scroll
            );
        }

        DrawStringEllipsis (
          &mCanvas,
          ModalX + 24,
          FooterY + ((50 - FontLineHeight ()) / 2),
          mChrome->SearchHint,
          ModalW - 48,
          1,
          COLOR_TEXT_DIM
          );

        InputGetCursor (&MouseX, &MouseY);
        CanvasDrawCursor (&mCanvas, MouseX, MouseY);
        CanvasPresentRect (&mCanvas, ModalX, ModalY, ModalW, ModalH);
        CanvasPresentCursor (&mCanvas);
        Redraw = FALSE;
      }

      InputWaitEvent (&Event);
      if (Event.Type == GuiInputF12) {
        HandleScreenshotEvent ();
        Redraw = TRUE;
      } else if (Event.Type == GuiInputSearch) {
        continue;
      } else if ((Event.Type == GuiInputChar) || (Event.Type == GuiInputPlus) || (Event.Type == GuiInputMinus)) {
        if (((QueryLen + 1) < ARRAY_SIZE (Query)) && (Event.Char >= 0x20) && (Event.Char <= 0xFF)) {
          Query[QueryLen++] = Event.Char;
          Query[QueryLen]   = L'\0';
          MatchesDirty       = TRUE;
          Redraw             = TRUE;
        }
      } else if ((Event.Type == GuiInputEnter) && (Event.Char == L' ')) {
        if ((QueryLen + 1) < ARRAY_SIZE (Query)) {
          Query[QueryLen++] = L' ';
          Query[QueryLen]   = L'\0';
          MatchesDirty       = TRUE;
          Redraw             = TRUE;
        }
      } else if (Event.Type == GuiInputBack) {
        if (QueryLen > 0) {
          QueryLen--;
          Query[QueryLen] = L'\0';
          MatchesDirty     = TRUE;
          Redraw           = TRUE;
        } else {
          break;
        }
      } else if (((Event.Type == GuiInputUp) || (Event.Type == GuiInputWheelUp)) && (MatchCount > 0) && (Sel > 0)) {
        Sel--;
        if (Sel < Scroll) {
          Scroll = Sel;
        }
        Redraw = TRUE;
      } else if (((Event.Type == GuiInputDown) || (Event.Type == GuiInputWheelDown)) &&
                 (MatchCount > 0) && ((Sel + 1) < MatchCount))
      {
        Sel++;
        if (Sel >= (Scroll + MaxRows)) {
          Scroll = Sel - MaxRows + 1;
        }
        Redraw = TRUE;
      } else if (Event.Type == GuiInputPageUp) {
        if ((MatchCount > 0) && (Sel > 0)) {
          Sel = (Sel > MaxRows) ? (Sel - MaxRows) : 0;
          if (Sel < Scroll) {
            Scroll = Sel;
          }
          Redraw = TRUE;
        }
      } else if (Event.Type == GuiInputPageDown) {
        if ((MatchCount > 0) && ((Sel + 1) < MatchCount)) {
          Sel = ((Sel + MaxRows) < MatchCount) ? (Sel + MaxRows) : (MatchCount - 1);
          if (Sel >= (Scroll + MaxRows)) {
            Scroll = Sel - MaxRows + 1;
          }
          Redraw = TRUE;
        }
      } else if (Event.Type == GuiInputMouseMove) {
        UINTN  NewSel = Sel;
        if ((MatchCount > 0) &&
            (Event.MouseX >= ModalX) && (Event.MouseX < (ModalX + ModalW)) &&
            (Event.MouseY >= ListY) && (Event.MouseY < (ListY + (INTN)(MaxRows * (UINTN)RowH))))
        {
          UINTN  Hover = (UINTN)((Event.MouseY - ListY) / RowH);
          if ((Scroll + Hover) < MatchCount) {
            NewSel = Scroll + Hover;
          }
        }
        if (NewSel != Sel) {
          Sel = NewSel;
          if (Sel < Scroll) {
            Scroll = Sel;
          }
          if (Sel >= (Scroll + MaxRows)) {
            Scroll = Sel - MaxRows + 1;
          }
          Redraw = TRUE;
        } else {
          CanvasDrawCursorFast (&mCanvas, Event.MouseX, Event.MouseY);
        }
      } else if (Event.Type == GuiInputMouseClick) {
        if ((Event.MouseX < ModalX) || (Event.MouseX >= (ModalX + ModalW)) ||
            (Event.MouseY < ModalY) || (Event.MouseY >= (ModalY + ModalH)))
        {
          break;
        }
        if ((MatchCount > 0) &&
            (Event.MouseX >= ModalX) && (Event.MouseX < (ModalX + ModalW)) &&
            (Event.MouseY >= ListY) && (Event.MouseY < (ListY + (INTN)(MaxRows * (UINTN)RowH))))
        {
          UINTN  Clicked = (UINTN)((Event.MouseY - ListY) / RowH);
          if ((Scroll + Clicked) < MatchCount) {
            CopyMem (ChosenTarget, &Index.Entries[Matches[Scroll + Clicked]].Target, sizeof (GUI_SEARCH_TARGET));
            Result = TRUE;
            break;
          }
        }
      } else if (Event.Type == GuiInputEnter) {
        if (MatchCount > 0) {
          CopyMem (ChosenTarget, &Index.Entries[Matches[Sel]].Target, sizeof (GUI_SEARCH_TARGET));
          Result = TRUE;
          break;
        }
      } else if ((Event.Type == GuiInputEsc) || (Event.Type == GuiInputMouseRightClick)) {
        break;
      }
    }
  }

  FreePool (Matches);
  FreeSearchIndex (&Index);
  return Result;
}

STATIC
UINT64
StepNumericDown (
  IN UINT64  Cur,
  IN UINT64  Min,
  IN UINT64  Step
  )
{
  if (Step == 0) {
    Step = 1;
  }
  if ((Cur <= Min) || ((Cur - Min) <= Step)) {
    return Min;
  }
  return Cur - Step;
}

STATIC
UINT64
StepNumericUp (
  IN UINT64  Cur,
  IN UINT64  Max,
  IN UINT64  Step
  )
{
  if (Step == 0) {
    Step = 1;
  }
  if ((Cur >= Max) || ((Max - Cur) <= Step)) {
    return Max;
  }
  return Cur + Step;
}

STATIC
BOOLEAN
RunNumericModal (
  IN  FORM_DISPLAY_ENGINE_FORM       *FormData,
  IN  FORM_DISPLAY_ENGINE_STATEMENT  *Stmt,
  OUT EFI_HII_VALUE                  *NewValue
  )
{
  EFI_IFR_NUMERIC  *NumOp;
  UINT64           MinVal;
  UINT64           MaxVal;
  UINT64           StepVal;
  UINT64           CurVal;
  EFI_STRING_ID    PromptId;
  EFI_STRING_ID    HelpId;
  EFI_STRING_ID    TextTwoId;
  EFI_STRING       Title;
  INTN             ModalW;
  INTN             ModalH;
  INTN             ModalX;
  INTN             ModalY;
  INTN             MinusX;
  INTN             PlusX;
  INTN             BtnY;
  INTN             BtnW;
  INTN             BtnH;
  INTN             ApplyX;
  INTN             CancelX;
  INTN             ActionY;
  GUI_INPUT_EVENT  Event;
  INTN             MouseX;
  INTN             MouseY;
  CHAR16           ValBuf[64];

  if ((Stmt == NULL) || (Stmt->OpCode == NULL)) {
    return FALSE;
  }

  mChrome = GuiChromeRefresh ();
  NumOp   = (EFI_IFR_NUMERIC *)Stmt->OpCode;
  CurVal  = HiiValueToUint64 (Stmt->CurrentValue.Type, &Stmt->CurrentValue.Value);
  MinVal  = 0;
  MaxVal  = 0;
  StepVal = 1;

  switch (NumOp->Flags & EFI_IFR_NUMERIC_SIZE) {
    case EFI_IFR_NUMERIC_SIZE_1:
      MinVal  = NumOp->data.u8.MinValue;
      MaxVal  = NumOp->data.u8.MaxValue;
      StepVal = (NumOp->data.u8.Step != 0) ? NumOp->data.u8.Step : 1;
      break;
    case EFI_IFR_NUMERIC_SIZE_2:
      MinVal  = NumOp->data.u16.MinValue;
      MaxVal  = NumOp->data.u16.MaxValue;
      StepVal = (NumOp->data.u16.Step != 0) ? NumOp->data.u16.Step : 1;
      break;
    case EFI_IFR_NUMERIC_SIZE_4:
      MinVal  = NumOp->data.u32.MinValue;
      MaxVal  = NumOp->data.u32.MaxValue;
      StepVal = (NumOp->data.u32.Step != 0) ? NumOp->data.u32.Step : 1;
      break;
    case EFI_IFR_NUMERIC_SIZE_8:
      MinVal  = NumOp->data.u64.MinValue;
      MaxVal  = NumOp->data.u64.MaxValue;
      StepVal = (NumOp->data.u64.Step != 0) ? NumOp->data.u64.Step : 1;
      break;
    default:
      break;
  }

  ModalW  = 580;
  ModalH  = 316;
  FitModalToCanvas (&ModalW, &ModalH, &ModalX, &ModalY);
  BtnW    = 72;
  BtnH    = 48;
  BtnY    = ModalY + 86;
  MinusX  = ModalX + 40;
  PlusX   = ModalX + ModalW - 40 - BtnW;
  {
    INTN  ActionW = 2 * 160 + 20;
    INTN  ActionX = ModalX + (ModalW - ActionW) / 2;
    ApplyX  = ActionX;
    CancelX = ActionX + 160 + 20;
  }
  ActionY = ModalY + ModalH - 76;

  GetStatementHeader (Stmt, &PromptId, &HelpId, &TextTwoId);
  Title = HiiGetString (FormData->HiiHandle, PromptId, NULL);

  CanvasRestoreCursor (&mCanvas);
  CanvasFillRectAlpha (&mCanvas, 0, 0, (INTN)mCanvas.Width, (INTN)mCanvas.Height, GUI_RGB (0, 0, 0), 160);
  CanvasPresent (&mCanvas);

  {
    BOOLEAN  Redraw = TRUE;
    INTN     SliderX = ModalX + 40;
    INTN     SliderY = ModalY + 166;
    INTN     SliderW = ModalW - 80;
    INTN     SliderH = 12;

    while (TRUE) {
      if (Redraw) {
        INTN    ValW;
        INTN    FillW = 0;
        CHAR16  RangeBuf[64];

        CanvasClearCursor (&mCanvas);
        if ((MaxVal > MinVal) && (CurVal >= MinVal)) {
          UINT64  Span = MaxVal - MinVal;
          UINT64  Off  = (CurVal > MaxVal) ? Span : (CurVal - MinVal);
          FillW = (INTN)(((Off / Span) * (UINT64)SliderW) + (((Off % Span) * (UINT64)SliderW) / Span));
        }

        CanvasFillRect (&mCanvas, ModalX, ModalY, ModalW, ModalH, COLOR_BG_MODAL);
        CanvasDrawBorder (&mCanvas, ModalX, ModalY, ModalW, ModalH, LAYOUT_BORDER_W, COLOR_ACCENT);

        DrawStringEllipsis (
          &mCanvas,
          ModalX + 24,
          ModalY + 20,
          (Title != NULL) ? Title : mChrome->EditNumberTitle,
          ModalW - 48,
          1,
          COLOR_ACCENT
          );
        CanvasFillRect (&mCanvas, ModalX + 20, ModalY + 62, ModalW - 40, 2, COLOR_BORDER);

        CanvasFillRect (&mCanvas, MinusX, BtnY, BtnW, BtnH, COLOR_BG_ROW_HOVER);
        CanvasDrawBorder (&mCanvas, MinusX, BtnY, BtnW, BtnH, 1, COLOR_BORDER);
        DrawCenteredClipped (MinusX, BtnY, BtnW, BtnH, L"-", COLOR_TEXT_PRIMARY);

        CanvasFillRect (&mCanvas, PlusX, BtnY, BtnW, BtnH, COLOR_BG_ROW_HOVER);
        CanvasDrawBorder (&mCanvas, PlusX, BtnY, BtnW, BtnH, 1, COLOR_BORDER);
        DrawCenteredClipped (PlusX, BtnY, BtnW, BtnH, L"+", COLOR_TEXT_PRIMARY);

        if ((NumOp->Flags & EFI_IFR_DISPLAY) == EFI_IFR_DISPLAY_UINT_HEX) {
          UnicodeSPrint (ValBuf, sizeof (ValBuf), L"0x%lx", CurVal);
          UnicodeSPrint (RangeBuf, sizeof (RangeBuf), L"Min: 0x%lx   Max: 0x%lx", MinVal, MaxVal);
        } else {
          UnicodeSPrint (ValBuf, sizeof (ValBuf), L"%lu", CurVal);
          UnicodeSPrint (RangeBuf, sizeof (RangeBuf), L"Min: %lu   Max: %lu", MinVal, MaxVal);
        }

        ValW = FontMeasureString (ValBuf, 1);
        if (ValW > (ModalW - 2 * (BtnW + 56))) {
          ValW = ModalW - 2 * (BtnW + 56);
        }
        if (ValW > 0) {
          DrawStringEllipsis (&mCanvas, ModalX + (ModalW - ValW) / 2, BtnY + 8, ValBuf, ValW, 1, COLOR_TEXT_PRIMARY);
        }

        CanvasFillRect (&mCanvas, SliderX, SliderY, SliderW, SliderH, COLOR_BG_ROW_HOVER);
        if (FillW > 0) {
          CanvasFillRect (&mCanvas, SliderX, SliderY, FillW, SliderH, COLOR_ACCENT);
        }
        if (SliderW > 0) {
          CanvasDrawBorder (&mCanvas, SliderX, SliderY, SliderW, SliderH, 1, COLOR_BORDER);
          CanvasFillRect (&mCanvas, SliderX + FillW - 6, SliderY - 6, 12, SliderH + 12, COLOR_TEXT_PRIMARY);
        }
        DrawStringEllipsis (&mCanvas, SliderX, SliderY + 22, RangeBuf, ModalW - 80, 1, COLOR_TEXT_DIM);

        CanvasFillRect (&mCanvas, ApplyX, ActionY, 160, 44, COLOR_ACCENT);
        DrawCenteredClipped (ApplyX, ActionY, 160, 44, mChrome->ApplyLabel, COLOR_TEXT_PRIMARY);

        CanvasFillRect (&mCanvas, CancelX, ActionY, 160, 44, COLOR_BG_ROW_HOVER);
        CanvasDrawBorder (&mCanvas, CancelX, ActionY, 160, 44, 1, COLOR_BORDER);
        DrawCenteredClipped (CancelX, ActionY, 160, 44, mChrome->CancelLabel, COLOR_TEXT_SECONDARY);

        InputGetCursor (&MouseX, &MouseY);
        CanvasDrawCursor (&mCanvas, MouseX, MouseY);
        CanvasPresentRect (&mCanvas, ModalX, ModalY, ModalW, ModalH);
        CanvasPresentCursor (&mCanvas);
        Redraw = FALSE;
      }

      InputWaitEvent (&Event);
      if (Event.Type == GuiInputF12) {
        HandleScreenshotEvent ();
        Redraw = TRUE;
      } else if ((Event.Type == GuiInputLeft) || (Event.Type == GuiInputDown) || (Event.Type == GuiInputWheelDown)) {
        UINT64  NewVal = StepNumericDown (CurVal, MinVal, StepVal);
        if (NewVal != CurVal) {
          CurVal = NewVal;
          Redraw = TRUE;
        }
      } else if ((Event.Type == GuiInputRight) || (Event.Type == GuiInputUp) || (Event.Type == GuiInputWheelUp)) {
        UINT64  NewVal = StepNumericUp (CurVal, MaxVal, StepVal);
        if (NewVal != CurVal) {
          CurVal = NewVal;
          Redraw = TRUE;
        }
      } else if (Event.Type == GuiInputMouseMove) {
        CanvasDrawCursorFast (&mCanvas, Event.MouseX, Event.MouseY);
      } else if (Event.Type == GuiInputMouseClick) {
        if ((Event.MouseX < ModalX) || (Event.MouseX >= (ModalX + ModalW)) ||
            (Event.MouseY < ModalY) || (Event.MouseY >= (ModalY + ModalH)) ||
            ((Event.MouseX >= CancelX) && (Event.MouseX < (CancelX + 160)) &&
             (Event.MouseY >= ActionY) && (Event.MouseY < (ActionY + 44))))
        {
          if (Title != NULL) {
            FreePool (Title);
          }
          return FALSE;
        } else if ((Event.MouseX >= MinusX) && (Event.MouseX < (MinusX + BtnW)) &&
                   (Event.MouseY >= BtnY) && (Event.MouseY < (BtnY + BtnH)))
        {
          UINT64  NewVal = StepNumericDown (CurVal, MinVal, StepVal);
          if (NewVal != CurVal) {
            CurVal = NewVal;
            Redraw = TRUE;
          }
        } else if ((Event.MouseX >= PlusX) && (Event.MouseX < (PlusX + BtnW)) &&
                   (Event.MouseY >= BtnY) && (Event.MouseY < (BtnY + BtnH)))
        {
          UINT64  NewVal = StepNumericUp (CurVal, MaxVal, StepVal);
          if (NewVal != CurVal) {
            CurVal = NewVal;
            Redraw = TRUE;
          }
        } else if ((MaxVal > MinVal) && (SliderW > 0) &&
                   (Event.MouseX >= SliderX) && (Event.MouseX <= (SliderX + SliderW)) &&
                   (Event.MouseY >= (SliderY - 12)) && (Event.MouseY <= (SliderY + SliderH + 12)))
        {
          UINT64  Span   = MaxVal - MinVal;
          UINT64  RelX   = (UINT64)(Event.MouseX - SliderX);
          UINT64  Target = MinVal + ((RelX * (Span / (UINT64)SliderW)) +
                                     ((RelX * (Span % (UINT64)SliderW)) / (UINT64)SliderW));
          if (StepVal > 1) {
            Target = MinVal + (((Target - MinVal) / StepVal) * StepVal);
          }
          Target = (Target > MaxVal) ? MaxVal : Target;
          if (Target != CurVal) {
            CurVal = Target;
            Redraw = TRUE;
          }
        } else if ((Event.MouseX >= ApplyX) && (Event.MouseX < (ApplyX + 160)) &&
                   (Event.MouseY >= ActionY) && (Event.MouseY < (ActionY + 44)))
        {
          CopyMem (NewValue, &Stmt->CurrentValue, sizeof (EFI_HII_VALUE));
          Uint64ToHiiValue (Stmt->CurrentValue.Type, CurVal, &NewValue->Value);
          if (Title != NULL) {
            FreePool (Title);
          }
          return TRUE;
        }
      } else if (Event.Type == GuiInputEnter) {
        CopyMem (NewValue, &Stmt->CurrentValue, sizeof (EFI_HII_VALUE));
        Uint64ToHiiValue (Stmt->CurrentValue.Type, CurVal, &NewValue->Value);
        if (Title != NULL) {
          FreePool (Title);
        }
        return TRUE;
      } else if ((Event.Type == GuiInputEsc) || (Event.Type == GuiInputBack) || (Event.Type == GuiInputMouseRightClick)) {
        if (Title != NULL) {
          FreePool (Title);
        }
        return FALSE;
      }
    }
  }
}


STATIC
BOOLEAN
RunOrderedListModal (
  IN  FORM_DISPLAY_ENGINE_FORM       *FormData,
  IN  FORM_DISPLAY_ENGINE_STATEMENT  *Stmt,
  OUT EFI_HII_VALUE                  *NewValue
  )
{
  EFI_IFR_ORDERED_LIST     *OrderList;
  LIST_ENTRY               *Link;
  DISPLAY_QUESTION_OPTION  *FirstOpt;
  UINT8                    ValType;
  UINT64                   OrderedVals[MAX_ONE_OF_OPTIONS];
  DISPLAY_QUESTION_OPTION  *OrderedOpts[MAX_ONE_OF_OPTIONS];
  UINTN                    ItemCount;
  UINTN                    SelIdx;
  UINTN                    Scroll;
  UINTN                    MaxRows;
  EFI_STRING_ID            PromptId;
  EFI_STRING_ID            HelpId;
  EFI_STRING_ID            TextTwoId;
  EFI_STRING               Title;
  INTN                     ModalW;
  INTN                     ModalH;
  INTN                     ModalX;
  INTN                     ModalY;
  INTN                     ListY;
  INTN                     BtnY;
  INTN                     UpX;
  INTN                     DownX;
  INTN                     ApplyX;
  INTN                     CancelX;
  INTN                     BtnW;
  GUI_INPUT_EVENT          Event;
  INTN                     MouseX;
  INTN                     MouseY;

  if ((Stmt == NULL) || (Stmt->OpCode == NULL) ||
      (Stmt->CurrentValue.Buffer == NULL) || (Stmt->CurrentValue.BufferLen == 0) ||
      IsListEmpty (&Stmt->OptionListHead))
  {
    return FALSE;
  }

  mChrome = GuiChromeRefresh ();
  OrderList = (EFI_IFR_ORDERED_LIST *)Stmt->OpCode;
  FirstOpt  = DISPLAY_QUESTION_OPTION_FROM_LINK (GetFirstNode (&Stmt->OptionListHead));
  if ((FirstOpt == NULL) || (FirstOpt->OptionOpCode == NULL)) {
    return FALSE;
  }
  ValType   = FirstOpt->OptionOpCode->Type;
  ItemCount = 0;

  for (UINTN Idx = 0; (Idx < OrderList->MaxContainers) && (ItemCount < MAX_ONE_OF_OPTIONS); Idx++) {
    UINT64  Val = GetArrayData (Stmt->CurrentValue.Buffer, ValType, Idx);
    if (Val == 0) {
      break;
    }
    for (Link = GetFirstNode (&Stmt->OptionListHead);
         !IsNull (&Stmt->OptionListHead, Link);
         Link = GetNextNode (&Stmt->OptionListHead, Link))
    {
      DISPLAY_QUESTION_OPTION  *Opt = DISPLAY_QUESTION_OPTION_FROM_LINK (Link);
      if ((Opt->OptionOpCode != NULL) &&
          (HiiValueToUint64 (Opt->OptionOpCode->Type, &Opt->OptionOpCode->Value) == Val))
      {
        OrderedVals[ItemCount] = Val;
        OrderedOpts[ItemCount] = Opt;
        ItemCount++;
        break;
      }
    }
  }

  if (ItemCount == 0) {
    return FALSE;
  }

  SelIdx  = 0;
  Scroll  = 0;
  MaxRows = (ItemCount > 8) ? 8 : ItemCount;
  ModalW  = 780;
  {
    INTN  FixedH    = 86 + 84;
    INTN  AvailRows = ((INTN)mCanvas.Height - (MODAL_MARGIN * 2) - FixedH) / LAYOUT_ROW_H;
    if (AvailRows < 1) {
      AvailRows = 1;
    }
    if (MaxRows > (UINTN)AvailRows) {
      MaxRows = (UINTN)AvailRows;
    }
    ModalH = FixedH + (INTN)(MaxRows * (UINTN)LAYOUT_ROW_H);
  }
  FitModalToCanvas (&ModalW, &ModalH, &ModalX, &ModalY);
  ListY   = ModalY + 78;
  BtnW    = 150;
  BtnY    = ModalY + ModalH - 64;
  {
    INTN  SrcGap = 14;
    INTN  MinW   = ModalW - 48;
    INTN  TotalW = (4 * BtnW) + (3 * SrcGap);
    if (TotalW > MinW) {
      SrcGap = 8;
      BtnW   = (MinW - (3 * SrcGap)) / 4;
      if (BtnW < 32) {
        BtnW = 32;
      }
      TotalW = (4 * BtnW) + (3 * SrcGap);
    }
    UpX     = ModalX + (ModalW - TotalW) / 2;
    DownX   = UpX + BtnW + SrcGap;
    ApplyX  = DownX + BtnW + SrcGap;
    CancelX = ApplyX + BtnW + SrcGap;
  }

  GetStatementHeader (Stmt, &PromptId, &HelpId, &TextTwoId);
  Title = HiiGetString (FormData->HiiHandle, PromptId, NULL);

  CanvasRestoreCursor (&mCanvas);
  CanvasFillRectAlpha (&mCanvas, 0, 0, (INTN)mCanvas.Width, (INTN)mCanvas.Height, GUI_RGB (0, 0, 0), 160);
  CanvasPresent (&mCanvas);

  {
    BOOLEAN  Redraw = TRUE;

    while (TRUE) {
      UINTN  Idx;

      if (Redraw) {
        CanvasClearCursor (&mCanvas);
        CanvasFillRect (&mCanvas, ModalX, ModalY, ModalW, ModalH, COLOR_BG_MODAL);
        CanvasDrawBorder (&mCanvas, ModalX, ModalY, ModalW, ModalH, LAYOUT_BORDER_W, COLOR_ACCENT);

        DrawStringEllipsis (
          &mCanvas,
          ModalX + 24,
          ModalY + 20,
          (Title != NULL) ? Title : mChrome->ChangeBootOrderTitle,
          ModalW - 48,
          1,
          COLOR_ACCENT
          );
        CanvasFillRect (&mCanvas, ModalX + 20, ModalY + 64, ModalW - 40, 2, COLOR_BORDER);

        for (Idx = 0; (Idx < MaxRows) && ((Scroll + Idx) < ItemCount); Idx++) {
          UINTN       CurIdx = Scroll + Idx;
          INTN        RowY   = ListY + (INTN)Idx * LAYOUT_ROW_H;
          EFI_STRING  OptStr = HiiGetString (FormData->HiiHandle, OrderedOpts[CurIdx]->OptionOpCode->Option, NULL);
          CHAR16      LineBuf[192];

          if (CurIdx == SelIdx) {
            CanvasFillRect (&mCanvas, ModalX + 12, RowY, ModalW - 28, LAYOUT_ROW_H - 4, COLOR_BG_ROW_HOVER);
            CanvasFillRect (&mCanvas, ModalX + 12, RowY, LAYOUT_ACCENT_BAR_W, LAYOUT_ROW_H - 4, COLOR_ACCENT);
          }

          UnicodeSPrint (LineBuf, sizeof (LineBuf), L"%u. %s", (UINT32)(CurIdx + 1), (OptStr != NULL) ? OptStr : mChrome->EntryFallback);
          DrawStringEllipsis (
            &mCanvas,
            ModalX + 28,
            RowY + (LAYOUT_ROW_H - 4 - FontLineHeight ()) / 2,
            LineBuf,
            ModalW - 68,
            1,
            (CurIdx == SelIdx) ? COLOR_TEXT_PRIMARY : COLOR_TEXT_SECONDARY
            );
          if (OptStr != NULL) {
            FreePool (OptStr);
          }
        }

        DrawScrollbar (
          ModalX + ModalW - 12,
          ListY,
          (INTN)(MaxRows * (UINTN)LAYOUT_ROW_H),
          6,
          MaxRows,
          ItemCount,
          Scroll
          );

        {
          CONST CHAR16  *UpLbl    = mChrome->OrderedUp;
          CONST CHAR16  *DownLbl  = mChrome->OrderedDown;
          CONST CHAR16  *ApplyLbl = mChrome->ApplyLabel;
          CONST CHAR16  *CancLbl  = mChrome->CancelLabel;

          CanvasFillRect (&mCanvas, UpX, BtnY, BtnW, 42, COLOR_BG_ROW_HOVER);
          CanvasDrawBorder (&mCanvas, UpX, BtnY, BtnW, 42, 1, COLOR_BORDER);
          DrawCenteredClipped (UpX, BtnY, BtnW, 42, UpLbl, (SelIdx > 0) ? COLOR_TEXT_PRIMARY : COLOR_TEXT_DIM);

          CanvasFillRect (&mCanvas, DownX, BtnY, BtnW, 42, COLOR_BG_ROW_HOVER);
          CanvasDrawBorder (&mCanvas, DownX, BtnY, BtnW, 42, 1, COLOR_BORDER);
          DrawCenteredClipped (DownX, BtnY, BtnW, 42, DownLbl, ((SelIdx + 1) < ItemCount) ? COLOR_TEXT_PRIMARY : COLOR_TEXT_DIM);

          CanvasFillRect (&mCanvas, ApplyX, BtnY, BtnW, 42, COLOR_ACCENT);
          DrawCenteredClipped (ApplyX, BtnY, BtnW, 42, ApplyLbl, COLOR_TEXT_PRIMARY);

          CanvasFillRect (&mCanvas, CancelX, BtnY, BtnW, 42, COLOR_BG_ROW_HOVER);
          CanvasDrawBorder (&mCanvas, CancelX, BtnY, BtnW, 42, 1, COLOR_BORDER);
          DrawCenteredClipped (CancelX, BtnY, BtnW, 42, CancLbl, COLOR_TEXT_SECONDARY);
        }

        InputGetCursor (&MouseX, &MouseY);
        CanvasDrawCursor (&mCanvas, MouseX, MouseY);
        CanvasPresentRect (&mCanvas, ModalX, ModalY, ModalW, ModalH);
        CanvasPresentCursor (&mCanvas);
        Redraw = FALSE;
      }

      InputWaitEvent (&Event);
      if (Event.Type == GuiInputF12) {
        HandleScreenshotEvent ();
        Redraw = TRUE;
      } else if (((Event.Type == GuiInputUp) || (Event.Type == GuiInputWheelUp)) && (SelIdx > 0)) {
        SelIdx--;
        if (SelIdx < Scroll) {
          Scroll = SelIdx;
        }
        Redraw = TRUE;
      } else if (((Event.Type == GuiInputDown) || (Event.Type == GuiInputWheelDown)) && ((SelIdx + 1) < ItemCount)) {
        SelIdx++;
        if (SelIdx >= (Scroll + MaxRows)) {
          Scroll = SelIdx - MaxRows + 1;
        }
        Redraw = TRUE;
      } else if ((Event.Type == GuiInputPlus) && (SelIdx > 0)) {
        UINT64                   TmpV = OrderedVals[SelIdx - 1];
        DISPLAY_QUESTION_OPTION  *TmpO = OrderedOpts[SelIdx - 1];
        OrderedVals[SelIdx - 1] = OrderedVals[SelIdx];
        OrderedOpts[SelIdx - 1] = OrderedOpts[SelIdx];
        OrderedVals[SelIdx]     = TmpV;
        OrderedOpts[SelIdx]     = TmpO;
        SelIdx--;
        if (SelIdx < Scroll) {
          Scroll = SelIdx;
        }
        Redraw = TRUE;
      } else if ((Event.Type == GuiInputMinus) && ((SelIdx + 1) < ItemCount)) {
        UINT64                   TmpV = OrderedVals[SelIdx + 1];
        DISPLAY_QUESTION_OPTION  *TmpO = OrderedOpts[SelIdx + 1];
        OrderedVals[SelIdx + 1] = OrderedVals[SelIdx];
        OrderedOpts[SelIdx + 1] = OrderedOpts[SelIdx];
        OrderedVals[SelIdx]     = TmpV;
        OrderedOpts[SelIdx]     = TmpO;
        SelIdx++;
        if (SelIdx >= (Scroll + MaxRows)) {
          Scroll = SelIdx - MaxRows + 1;
        }
        Redraw = TRUE;
      } else if (Event.Type == GuiInputMouseMove) {
        CanvasDrawCursorFast (&mCanvas, Event.MouseX, Event.MouseY);
      } else if (Event.Type == GuiInputMouseClick) {
        if ((Event.MouseX < ModalX) || (Event.MouseX >= (ModalX + ModalW)) ||
            (Event.MouseY < ModalY) || (Event.MouseY >= (ModalY + ModalH)) ||
            ((Event.MouseX >= CancelX) && (Event.MouseX < (CancelX + BtnW)) &&
             (Event.MouseY >= BtnY) && (Event.MouseY < (BtnY + 42))))
        {
          if (Title != NULL) {
            FreePool (Title);
          }
          return FALSE;
        } else if ((Event.MouseY >= ListY) && (Event.MouseY < (ListY + (INTN)(MaxRows * (UINTN)LAYOUT_ROW_H)))) {
          UINTN  Clicked = (UINTN)((Event.MouseY - ListY) / LAYOUT_ROW_H);
          if ((Scroll + Clicked) < ItemCount) {
            if ((Scroll + Clicked) != SelIdx) {
              SelIdx = Scroll + Clicked;
              Redraw = TRUE;
            }
          }
        } else if ((Event.MouseX >= UpX) && (Event.MouseX < (UpX + BtnW)) &&
                   (Event.MouseY >= BtnY) && (Event.MouseY < (BtnY + 42)) && (SelIdx > 0))
        {
          UINT64                   TmpV = OrderedVals[SelIdx - 1];
          DISPLAY_QUESTION_OPTION  *TmpO = OrderedOpts[SelIdx - 1];
          OrderedVals[SelIdx - 1] = OrderedVals[SelIdx];
          OrderedOpts[SelIdx - 1] = OrderedOpts[SelIdx];
          OrderedVals[SelIdx]     = TmpV;
          OrderedOpts[SelIdx]     = TmpO;
          SelIdx--;
          if (SelIdx < Scroll) {
            Scroll = SelIdx;
          }
          Redraw = TRUE;
        } else if ((Event.MouseX >= DownX) && (Event.MouseX < (DownX + BtnW)) &&
                   (Event.MouseY >= BtnY) && (Event.MouseY < (BtnY + 42)) && ((SelIdx + 1) < ItemCount))
        {
          UINT64                   TmpV = OrderedVals[SelIdx + 1];
          DISPLAY_QUESTION_OPTION  *TmpO = OrderedOpts[SelIdx + 1];
          OrderedVals[SelIdx + 1] = OrderedVals[SelIdx];
          OrderedOpts[SelIdx + 1] = OrderedOpts[SelIdx];
          OrderedVals[SelIdx]     = TmpV;
          OrderedOpts[SelIdx]     = TmpO;
          SelIdx++;
          if (SelIdx >= (Scroll + MaxRows)) {
            Scroll = SelIdx - MaxRows + 1;
          }
          Redraw = TRUE;
        } else if ((Event.MouseX >= ApplyX) && (Event.MouseX < (ApplyX + BtnW)) &&
                   (Event.MouseY >= BtnY) && (Event.MouseY < (BtnY + 42)))
        {
          UINT8  *OutBuf = AllocateZeroPool (Stmt->CurrentValue.BufferLen);
          if (OutBuf != NULL) {
            for (Idx = 0; Idx < ItemCount; Idx++) {
              SetArrayData (OutBuf, ValType, Idx, OrderedVals[Idx]);
            }
            if (CompareMem (OutBuf, Stmt->CurrentValue.Buffer, Stmt->CurrentValue.BufferLen) == 0) {
              FreePool (OutBuf);
              if (Title != NULL) {
                FreePool (Title);
              }
              return FALSE;
            }
            CopyMem (NewValue, &Stmt->CurrentValue, sizeof (EFI_HII_VALUE));
            NewValue->Type      = EFI_IFR_TYPE_BUFFER;
            NewValue->Buffer    = OutBuf;
            NewValue->BufferLen = Stmt->CurrentValue.BufferLen;
            if (Title != NULL) {
              FreePool (Title);
            }
            return TRUE;
          }
        }
      } else if (Event.Type == GuiInputEnter) {
        UINT8  *OutBuf = AllocateZeroPool (Stmt->CurrentValue.BufferLen);
        if (OutBuf != NULL) {
          for (Idx = 0; Idx < ItemCount; Idx++) {
            SetArrayData (OutBuf, ValType, Idx, OrderedVals[Idx]);
          }
          if (CompareMem (OutBuf, Stmt->CurrentValue.Buffer, Stmt->CurrentValue.BufferLen) == 0) {
            FreePool (OutBuf);
            if (Title != NULL) {
              FreePool (Title);
            }
            return FALSE;
          }
          CopyMem (NewValue, &Stmt->CurrentValue, sizeof (EFI_HII_VALUE));
          NewValue->Type      = EFI_IFR_TYPE_BUFFER;
          NewValue->Buffer    = OutBuf;
          NewValue->BufferLen = Stmt->CurrentValue.BufferLen;
          if (Title != NULL) {
            FreePool (Title);
          }
          return TRUE;
        }
      } else if ((Event.Type == GuiInputEsc) || (Event.Type == GuiInputBack) || (Event.Type == GuiInputMouseRightClick)) {
        if (Title != NULL) {
          FreePool (Title);
        }
        return FALSE;
      }
    }
  }
}


STATIC
UINTN
FindNextSelectable (
  IN FORM_DISPLAY_ENGINE_STATEMENT  **Items,
  IN UINTN                          Count,
  IN UINTN                          FromIdx,
  IN INTN                           Dir
  )
{
  INTN  Idx = (INTN)FromIdx + Dir;

  while ((Idx >= 0) && (Idx < (INTN)Count)) {
    if (IsStatementSelectable (Items[Idx])) {
      return (UINTN)Idx;
    }
    Idx += Dir;
  }

  return FromIdx;
}

STATIC
BOOLEAN
ConfirmDiscardAndExit (
  VOID
  )
{
  CONST CHAR16  *Btns[2];

  mChrome = GuiChromeRefresh ();
  Btns[0] = mChrome->DiscardBtn;
  Btns[1] = mChrome->KeepEditingBtn;
  return RunChoiceModal (
           mChrome->DiscardModalTitle,
           mChrome->DiscardModalMsg,
           Btns,
           2,
           1,
           1
           ) == 0;
}

STATIC
BOOLEAN
ConfirmSaveAndExit (
  VOID
  )
{
  CONST CHAR16  *Btns[2];

  mChrome = GuiChromeRefresh ();
  Btns[0] = mChrome->SaveBtn;
  Btns[1] = mChrome->CancelLabel;
  return RunChoiceModal (
           mChrome->SaveModalTitle,
           mChrome->SaveModalMsg,
           Btns,
           2,
           0,
           1
           ) == 0;
}

STATIC
BOOLEAN
ConfirmLoadDefaults (
  VOID
  )
{
  CONST CHAR16  *Btns[2];

  mChrome = GuiChromeRefresh ();
  Btns[0] = mChrome->DefaultsBtn;
  Btns[1] = mChrome->CancelLabel;
  return RunChoiceModal (
           mChrome->DefaultsModalTitle,
           mChrome->DefaultsModalMsg,
           Btns,
           2,
           1,
           1
           ) == 0;
}

STATIC
VOID
DrawFormRow (
  IN FORM_DISPLAY_ENGINE_FORM       *FormData,
  IN FORM_DISPLAY_ENGINE_STATEMENT  *Stmt,
  IN BOOLEAN                        Selected,
  IN INTN                           MainX,
  IN INTN                           RowY,
  IN INTN                           MainW
  )
{
  EFI_STRING_ID                  PromptId;
  EFI_STRING_ID                  HelpId;
  EFI_STRING_ID                  TextTwoId;
  EFI_STRING                     Prompt;
  CHAR16                         ValBuf[128];
  BOOLEAN                        ValAccent;
  BOOLEAN                        Selectable;
  BOOLEAN                        IsSubtitle;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  TxtCol;
  INTN                           TxtY;
  INTN                           MaxValW;
  INTN                           ValW;
  INTN                           RightReserve;
  INTN                           MaxPromptW;
  UINT8                          Op;

  if ((FormData == NULL) || (Stmt == NULL) || (Stmt->OpCode == NULL)) {
    return;
  }

  Op         = Stmt->OpCode->OpCode;
  TxtY       = RowY + (LAYOUT_ROW_H - 4 - FontLineHeight ()) / 2;
  Selectable = IsStatementSelectable (Stmt);
  IsSubtitle = (Op == EFI_IFR_SUBTITLE_OP);

  GetStatementHeader (Stmt, &PromptId, &HelpId, &TextTwoId);
  Prompt = (PromptId != 0) ? HiiGetString (FormData->HiiHandle, PromptId, NULL) : NULL;

  if (Selected && Selectable) {
    CanvasFillRect (&mCanvas, MainX + 8, RowY, MainW - 24, LAYOUT_ROW_H - 4, COLOR_BG_ROW_HOVER);
    CanvasFillRect (&mCanvas, MainX + 8, RowY, LAYOUT_ACCENT_BAR_W, LAYOUT_ROW_H - 4, COLOR_ACCENT);
  }

  if ((Stmt->Attribute & HII_DISPLAY_GRAYOUT) != 0) {
    TxtCol = COLOR_TEXT_DIM;
  } else if (IsSubtitle) {
    TxtCol = COLOR_ACCENT;
  } else if (!Selectable) {
    TxtCol = COLOR_TEXT_SECONDARY;
  } else {
    TxtCol = COLOR_TEXT_PRIMARY;
  }

  ValBuf[0]    = L'\0';
  ValAccent    = FALSE;
  ValW         = 0;
  MaxValW      = (MainW - 56) / 2;
  if (MaxValW < 40) {
    MaxValW = 40;
  }
  RightReserve = 36;
  if (Op == EFI_IFR_CHECKBOX_OP) {
    RightReserve = 28 + 54 + 20;
  } else {
    FormatStatementValue (FormData, Stmt, ValBuf, sizeof (ValBuf), &ValAccent);
    if (ValBuf[0] != L'\0') {
      ValW = FontMeasureString (ValBuf, LAYOUT_FONT_SCALE);
      if (ValW > MaxValW) {
        ValW = MaxValW;
      }
      RightReserve = 28 + ValW + 20;
    }
  }

  MaxPromptW = MainW - 28 - RightReserve;
  if (MaxPromptW < 24) {
    MaxPromptW = 24;
  }
  if (Prompt != NULL) {
    DrawStringEllipsis (&mCanvas, MainX + 28, TxtY, Prompt, MaxPromptW, LAYOUT_FONT_SCALE, TxtCol);
    FreePool (Prompt);
  }

  if (IsSubtitle) {
    CanvasFillRect (&mCanvas, MainX + 28, RowY + LAYOUT_ROW_H - 8, MainW - 56, 1, COLOR_BORDER);
  }

  if (Op == EFI_IFR_CHECKBOX_OP) {
    CanvasDrawToggleSwitch (
      &mCanvas,
      MainX + MainW - 28 - 54,
      RowY + (LAYOUT_ROW_H - 4 - 26) / 2,
      54,
      26,
      (Stmt->CurrentValue.Value.b != FALSE)
      );
  } else if (ValBuf[0] != L'\0') {
    INTN  RawValW = FontMeasureString (ValBuf, LAYOUT_FONT_SCALE);
    INTN  DrawValW = (RawValW <= MaxValW) ? RawValW : MaxValW;
    INTN  DrawValX = MainX + MainW - 28 - DrawValW;
    if (DrawValW > 0) {
      DrawStringEllipsis (
        &mCanvas,
        DrawValX,
        TxtY,
        ValBuf,
        DrawValW,
        LAYOUT_FONT_SCALE,
        ValAccent ? COLOR_ACCENT : COLOR_TEXT_SECONDARY
        );
    }
  }
}

STATIC
VOID
DrawHelpContent (
  IN FORM_DISPLAY_ENGINE_FORM       *FormData,
  IN FORM_DISPLAY_ENGINE_STATEMENT  **Items,
  IN UINTN                          ItemCount,
  IN UINTN                          Selected,
  IN INTN                           HelpX,
  IN INTN                           HelpY,
  IN INTN                           HelpW,
  IN INTN                           HelpDividerY
  )
{
  INTN   ContentX = HelpX + LAYOUT_BORDER_W;
  INTN   ContentY = HelpY + LAYOUT_BORDER_W;
  INTN   ContentW = HelpW - (LAYOUT_BORDER_W * 2);
  INTN   ContentH = HelpDividerY + 1 - ContentY;
  INTN   TextX    = HelpX + 20;
  INTN   TextY    = HelpY + 76;
  INTN   TextW    = HelpW - 40;
  INTN   TextH    = (HelpDividerY - 8) - TextY;
  INTN   SummaryY = 0;
  INTN   SummaryH = 0;

  if ((ContentW <= 0) || (ContentH <= 0)) {
    return;
  }

  CanvasFillRect (&mCanvas, ContentX, ContentY, ContentW, ContentH, COLOR_BG_CARD);
  FontDrawString (&mCanvas, HelpX + 20, HelpY + 18, mChrome->HelpTitle, LAYOUT_FONT_SCALE, COLOR_ACCENT);
  CanvasFillRect (&mCanvas, HelpX + 20, HelpY + 56, HelpW - 40, 2, COLOR_BORDER);

  if (mShowSystemSummary) {
    INTN  MaxHelpH = FontLineHeight () + 36;
    if (TextH > MaxHelpH) {
      TextH = MaxHelpH;
    }
    if (TextH < 0) {
      TextH = 0;
    }
    SummaryY = TextY + TextH + 12;
    SummaryH = (HelpDividerY - 8) - SummaryY;
    if (SummaryH > 250) {
      SummaryH = 250;
    }
    if (SummaryH < 40) {
      SummaryH = 0;
    }
  }

  if ((ItemCount > 0) && (TextH > 0)) {
    EFI_STRING_ID  SelPromptId;
    EFI_STRING_ID  SelHelpId;
    EFI_STRING_ID  SelTextTwoId;

    GetStatementHeader (Items[Selected], &SelPromptId, &SelHelpId, &SelTextTwoId);
    if (SelHelpId != 0) {
      EFI_STRING  HelpStr = HiiGetString (FormData->HiiHandle, SelHelpId, NULL);
      if (HelpStr != NULL) {
        if ((TextW > 0) && (TextH > 0)) {
          FontDrawStringWrappedClipped (&mCanvas, TextX, TextY, TextW, TextH, HelpStr, LAYOUT_FONT_SCALE, COLOR_TEXT_SECONDARY);
        }
        FreePool (HelpStr);
      }
    }
  }

  if (mShowSystemSummary && (SummaryH >= 40)) {
    DrawSystemSummaryCard (TextX, SummaryY, TextW, SummaryH);
  }

  if (HelpDividerY > HelpY + LAYOUT_BORDER_W) {
    CanvasFillRect (&mCanvas, HelpX + 20, HelpDividerY, HelpW - 40, 1, COLOR_BORDER);
  }
}
STATIC
VOID
RefreshFormSelection (
  IN FORM_DISPLAY_ENGINE_FORM       *FormData,
  IN FORM_DISPLAY_ENGINE_STATEMENT  **Items,
  IN UINTN                          ItemCount,
  IN UINTN                          OldSelected,
  IN UINTN                          NewSelected,
  IN UINTN                          OldScroll,
  IN UINTN                          NewScroll,
  IN UINTN                          MaxVisibleRows,
  IN INTN                           MainX,
  IN INTN                           MainY,
  IN INTN                           MainW,
  IN INTN                           MainH,
  IN INTN                           HelpX,
  IN INTN                           HelpY,
  IN INTN                           HelpW,
  IN INTN                           HelpDividerY
  )
{
  INTN  MouseX;
  INTN  MouseY;
  INTN  HelpContentX = HelpX + LAYOUT_BORDER_W;
  INTN  HelpContentY = HelpY + LAYOUT_BORDER_W;
  INTN  HelpContentW = HelpW - (LAYOUT_BORDER_W * 2);
  INTN  HelpContentH = HelpDividerY + 1 - HelpContentY;

  CanvasClearCursor (&mCanvas);

  if (OldScroll != NewScroll) {
    CanvasFillRect (
      &mCanvas,
      MainX + LAYOUT_BORDER_W,
      MainY + LAYOUT_BORDER_W,
      MainW - (LAYOUT_BORDER_W * 2),
      MainH - (LAYOUT_BORDER_W * 2),
      COLOR_BG_CARD
      );

    for (UINTN Row = 0; (Row < MaxVisibleRows) && ((NewScroll + Row) < ItemCount); Row++) {
      INTN  RowY = MainY + LAYOUT_CARD_PAD + (INTN)Row * LAYOUT_ROW_H;
      DrawFormRow (FormData, Items[NewScroll + Row], (NewScroll + Row) == NewSelected, MainX, RowY, MainW);
    }

    DrawScrollbar (
      MainX + MainW - 12,
      MainY + LAYOUT_CARD_PAD,
      (INTN)(MaxVisibleRows * (UINTN)LAYOUT_ROW_H),
      6,
      MaxVisibleRows,
      ItemCount,
      NewScroll
      );

    CanvasPresentRect (
      &mCanvas,
      MainX + LAYOUT_BORDER_W,
      MainY + LAYOUT_BORDER_W,
      MainW - (LAYOUT_BORDER_W * 2),
      MainH - (LAYOUT_BORDER_W * 2)
      );

    DrawHelpContent (FormData, Items, ItemCount, NewSelected, HelpX, HelpY, HelpW, HelpDividerY);
    if ((HelpContentW > 0) && (HelpContentH > 0)) {
      CanvasPresentRect (&mCanvas, HelpContentX, HelpContentY, HelpContentW, HelpContentH);
    }
  } else {
    UINTN  OldRow = (OldSelected >= NewScroll) ? (OldSelected - NewScroll) : MAX_UINTN;
    UINTN  NewRow = (NewSelected >= NewScroll) ? (NewSelected - NewScroll) : MAX_UINTN;

    if ((OldRow < MaxVisibleRows) && ((NewScroll + OldRow) < ItemCount)) {
      INTN  RowY = MainY + LAYOUT_CARD_PAD + (INTN)OldRow * LAYOUT_ROW_H;
      CanvasFillRect (&mCanvas, MainX + 8, RowY, MainW - 24, LAYOUT_ROW_H - 4, COLOR_BG_CARD);
      DrawFormRow (FormData, Items[NewScroll + OldRow], FALSE, MainX, RowY, MainW);
      CanvasPresentRect (&mCanvas, MainX + 8, RowY, MainW - 24, LAYOUT_ROW_H - 4);
    }

    if ((NewRow < MaxVisibleRows) && (NewRow != OldRow) && ((NewScroll + NewRow) < ItemCount)) {
      INTN  RowY = MainY + LAYOUT_CARD_PAD + (INTN)NewRow * LAYOUT_ROW_H;
      CanvasFillRect (&mCanvas, MainX + 8, RowY, MainW - 24, LAYOUT_ROW_H - 4, COLOR_BG_CARD);
      DrawFormRow (FormData, Items[NewScroll + NewRow], TRUE, MainX, RowY, MainW);
      CanvasPresentRect (&mCanvas, MainX + 8, RowY, MainW - 24, LAYOUT_ROW_H - 4);
    }

    DrawHelpContent (FormData, Items, ItemCount, NewSelected, HelpX, HelpY, HelpW, HelpDividerY);
    if ((HelpContentW > 0) && (HelpContentH > 0)) {
      CanvasPresentRect (&mCanvas, HelpContentX, HelpContentY, HelpContentW, HelpContentH);
    }
  }

  InputGetCursor (&MouseX, &MouseY);
  CanvasDrawCursor (&mCanvas, MouseX, MouseY);
  CanvasPresentCursor (&mCanvas);
}

EFI_STATUS
GuiRenderForm (
  IN  FORM_DISPLAY_ENGINE_FORM  *FormData,
  OUT USER_INPUT                *UserInputData
  )
{
  EFI_STATUS                     Status;
  LIST_ENTRY                     *Link;
  FORM_DISPLAY_ENGINE_STATEMENT  *Items[MAX_VISIBLE_STATEMENTS];
  UINTN                          ItemCount;
  UINTN                          Selected;
  UINTN                          ScrollOffset;
  UINTN                          MaxVisibleRows;
  CHAR16                         HeaderText[128];
  CONST CHAR16                   *QLabels[4];
  EFI_STRING                     FormTitle;
  BOOLEAN                        IsRootForm;
  BOOLEAN                        IsFrontPage;
  INTN                           MainX;
  INTN                           MainY;
  INTN                           MainW;
  INTN                           MainH;
  INTN                           HelpX;
  INTN                           HelpY;
  INTN                           HelpW;
  INTN                           HelpH;
  INTN                           QBtnW;
  INTN                           QBtnH;
  INTN                           QBtnX[4];
  INTN                           QBtnYPos[4];
  INTN                           HelpDividerY;
  GUI_INPUT_EVENT                Event;
  INTN                           MouseX;
  INTN                           MouseY;
  UINTN                          Idx;

  if (UserInputData == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (UserInputData, sizeof (USER_INPUT));
  if (FormData == NULL) {
    UserInputData->Action = BROWSER_ACTION_FORM_EXIT;
    return EFI_INVALID_PARAMETER;
  }

  Status = EnsureGuiReady ();
  if (EFI_ERROR (Status)) {
    UserInputData->Action = BROWSER_ACTION_FORM_EXIT;
    return Status;
  }

  mChrome = GuiChromeRefresh ();
  QLabels[0] = mChrome->BackLabel;
  QLabels[1] = mChrome->DiscardLabel;
  QLabels[2] = mChrome->DefaultsLabel;
  QLabels[3] = mChrome->SaveLabel;

  FormTitle  = (FormData->FormTitle != 0) ? HiiGetString (FormData->HiiHandle, FormData->FormTitle, NULL) : NULL;
  IsFrontPage = CompareGuid (&FormData->FormSetGuid, &mFrontPageFormSetGuid);
  IsRootForm = ((FormTitle != NULL) && WideEqualsTrimmedNoCase (FormTitle, L"Front Page")) ||
               (CompareGuid (&FormData->FormSetGuid, &mFrontPageFormSetGuid) && (FormData->FormId == 0x1000));
  mShowSystemSummary = IsFrontPage;
  if (mShowSystemSummary) {
    CollectSystemSummary ();
  }
  if (IsRootForm) {
    //
    // Returning to the Front Page always starts a fresh trail rooted there.
    //
    mBreadcrumbCount = 0;
  }
  UpdateBreadcrumbTrail (FormData, FormTitle);

  ItemCount = 0;
  Selected  = 0;

  for (Link = GetFirstNode (&FormData->StatementListHead);
       !IsNull (&FormData->StatementListHead, Link) && (ItemCount < MAX_VISIBLE_STATEMENTS);
       Link = GetNextNode (&FormData->StatementListHead, Link))
  {
    FORM_DISPLAY_ENGINE_STATEMENT  *Stmt = FORM_DISPLAY_ENGINE_STATEMENT_FROM_LINK (Link);
    EFI_STRING_ID                  PromptId;
    EFI_STRING_ID                  HelpId;
    EFI_STRING_ID                  TextTwoId;
    EFI_STRING                     PromptStr;
    EFI_STRING                     TextTwoStr;
    BOOLEAN                        Keep;

    if ((Stmt->Attribute & HII_DISPLAY_SUPPRESS) != 0) {
      continue;
    }

    GetStatementHeader (Stmt, &PromptId, &HelpId, &TextTwoId);
    PromptStr  = (PromptId != 0) ? HiiGetString (FormData->HiiHandle, PromptId, NULL) : NULL;
    TextTwoStr = (TextTwoId != 0) ? HiiGetString (FormData->HiiHandle, TextTwoId, NULL) : NULL;
    Keep       = (!IsBlankString (PromptStr) || !IsBlankString (TextTwoStr)) && !IsLegacyBackEntry (PromptStr);

    if (PromptStr != NULL) {
      FreePool (PromptStr);
    }
    if (TextTwoStr != NULL) {
      FreePool (TextTwoStr);
    }

    if (!Keep) {
      continue;
    }

    if (Stmt == FormData->HighLightedStatement) {
      Selected = ItemCount;
    }

    Items[ItemCount++] = Stmt;
  }

  if ((ItemCount > 0) && !IsStatementSelectable (Items[Selected])) {
    for (Idx = 0; Idx < ItemCount; Idx++) {
      if (IsStatementSelectable (Items[Idx])) {
        Selected = Idx;
        break;
      }
    }
  }

  //
  // Drive active global-search auto-navigation without flashing intermediate forms.
  //
  if (mPendingNav.Active) {
    BOOLEAN  StuckOnSameForm = FALSE;

    if (mPendingNav.HasLastForm &&
        (mPendingNav.LastFormId == FormData->FormId) &&
        (CompareGuid (&mPendingNav.LastFormSetGuid, &FormData->FormSetGuid) ||
         ((IsZeroGuid (&mPendingNav.LastFormSetGuid) || IsZeroGuid (&FormData->FormSetGuid)) &&
          (mPendingNav.LastHiiHandle == FormData->HiiHandle))))
    {
      StuckOnSameForm = TRUE;
    }

    if ((mPendingNav.StepBudget == 0) || StuckOnSameForm) {
      ClearPendingNav ();
    } else {
      CopyGuid (&mPendingNav.LastFormSetGuid, &FormData->FormSetGuid);
      mPendingNav.LastHiiHandle = FormData->HiiHandle;
      mPendingNav.LastFormId    = FormData->FormId;
      mPendingNav.HasLastForm   = TRUE;
      mPendingNav.StepBudget--;

      if ((mPendingNav.ExitCount > 0) && IsRootForm) {
        mPendingNav.ExitCount = 0;
      }

      if (mPendingNav.ExitCount > 0) {
        mPendingNav.ExitCount--;
        PopBreadcrumb (FormData);
        if (FormTitle != NULL) {
          FreePool (FormTitle);
        }
        UserInputData->Action = BROWSER_ACTION_FORM_EXIT;
        return EFI_SUCCESS;
      }

      if (mPendingNav.NextHop < mPendingNav.HopCount) {
        FORM_DISPLAY_ENGINE_STATEMENT  *HopStmt = FindHopStatement (
                                                    FormData,
                                                    Items,
                                                    ItemCount,
                                                    &mPendingNav.Hops[mPendingNav.NextHop]
                                                    );
        if (HopStmt != NULL) {
          mPendingNav.NextHop++;
          if (FormTitle != NULL) {
            FreePool (FormTitle);
          }
          UserInputData->SelectedStatement = HopStmt;
          CopyMem (&UserInputData->InputValue, &HopStmt->CurrentValue, sizeof (EFI_HII_VALUE));
          return EFI_SUCCESS;
        }
        ClearPendingNav ();
      } else {
        //
        // Arrived on destination form: highlight target QuestionId if visible.
        //
        BOOLEAN  FormMatches = ((mPendingNav.DestFormId == 0) || (FormData->FormId == mPendingNav.DestFormId)) &&
                               (IsZeroGuid (&mPendingNav.DestFormSetGuid) ||
                                CompareGuid (&FormData->FormSetGuid, &mPendingNav.DestFormSetGuid));
        if (FormMatches && (mPendingNav.DestQuestionId != 0)) {
          for (Idx = 0; Idx < ItemCount; Idx++) {
            if (IsStatementSelectable (Items[Idx]) &&
                (GetStatementQuestionId (Items[Idx]) == mPendingNav.DestQuestionId))
            {
              Selected = Idx;
              break;
            }
          }
        }
        ClearPendingNav ();
      }
    }
  }

  MainX          = LAYOUT_PADDING;
  MainY          = LAYOUT_HEADER_H + LAYOUT_PADDING;
  MainW          = ((INTN)mCanvas.Width * LAYOUT_MAIN_SPLIT) / 100 - LAYOUT_PADDING;
  if (MainW < 160) {
    MainW = 160;
  }
  MainH          = (INTN)mCanvas.Height - LAYOUT_HEADER_H - LAYOUT_FOOTER_H - (LAYOUT_PADDING * 2);
  if (MainH < (LAYOUT_ROW_H + (LAYOUT_CARD_PAD * 2))) {
    MainH = LAYOUT_ROW_H + (LAYOUT_CARD_PAD * 2);
  }
  HelpX          = MainX + MainW + LAYOUT_PADDING;
  HelpY          = MainY;
  HelpW          = (INTN)mCanvas.Width - HelpX - LAYOUT_PADDING;
  if (HelpW < 160) {
    INTN  MinHelpW = 160;
    if (MinHelpW > (((INTN)mCanvas.Width - (LAYOUT_PADDING * 3)) / 2)) {
      MinHelpW = ((INTN)mCanvas.Width - (LAYOUT_PADDING * 3)) / 2;
    }
    if (MinHelpW < 80) {
      MinHelpW = 80;
    }
    MainW = (INTN)mCanvas.Width - (LAYOUT_PADDING * 3) - MinHelpW;
    if (MainW < 120) {
      MainW = 120;
    }
    HelpX = MainX + MainW + LAYOUT_PADDING;
    HelpW = (INTN)mCanvas.Width - HelpX - LAYOUT_PADDING;
  }
  HelpH          = MainH;
  MaxVisibleRows = (MainH > LAYOUT_ROW_H) ? (UINTN)((MainH - (LAYOUT_CARD_PAD * 2)) / LAYOUT_ROW_H) : 1;
  if (MaxVisibleRows == 0) {
    MaxVisibleRows = 1;
  }
  ScrollOffset   = (Selected >= MaxVisibleRows) ? (Selected - MaxVisibleRows + 1) : 0;

  {
    INTN          MaxLblW     = 0;
    INTN          InnerW      = HelpW - 40;
    INTN          Gap         = 10;
    INTN          StackGap    = 8;
    INTN          MinQBtnY;
    INTN          BtnMinW;

    for (Idx = 0; Idx < 4; Idx++) {
      INTN  LblW = FontMeasureString (QLabels[Idx], 1);
      if (LblW > MaxLblW) {
        MaxLblW = LblW;
      }
    }
    BtnMinW = MaxLblW + 16;

    QBtnH = 42;
    if (InnerW >= ((4 * BtnMinW) + (3 * Gap))) {
      QBtnW = (InnerW - (3 * Gap)) / 4;
      for (Idx = 0; Idx < 4; Idx++) {
        QBtnX[Idx]    = HelpX + 20 + (INTN)Idx * (QBtnW + Gap);
        QBtnYPos[Idx] = HelpY + HelpH - 64;
      }
    } else if (InnerW >= ((2 * BtnMinW) + Gap)) {
      INTN  TopY = HelpY + HelpH - 16 - ((2 * QBtnH) + StackGap);
      if (TopY < (HelpY + 96)) {
        TopY = HelpY + 96;
      }
      QBtnW = (InnerW - Gap) / 2;
      for (Idx = 0; Idx < 4; Idx++) {
        QBtnX[Idx]    = HelpX + 20 + (INTN)(Idx % 2) * (QBtnW + Gap);
        QBtnYPos[Idx] = TopY + (INTN)(Idx / 2) * (QBtnH + StackGap);
      }
    } else {
      INTN  TopY = HelpY + HelpH - 16 - ((4 * QBtnH) + (3 * StackGap));
      if (TopY < (HelpY + 96)) {
        TopY = HelpY + 96;
      }
      QBtnW = (InnerW > 40) ? InnerW : 40;
      for (Idx = 0; Idx < 4; Idx++) {
        QBtnX[Idx]    = HelpX + 20;
        QBtnYPos[Idx] = TopY + (INTN)Idx * (QBtnH + StackGap);
      }
    }

    MinQBtnY = QBtnYPos[0];
    for (Idx = 1; Idx < 4; Idx++) {
      if (QBtnYPos[Idx] < MinQBtnY) {
        MinQBtnY = QBtnYPos[Idx];
      }
    }
    HelpDividerY = MinQBtnY - 18;
  }

  {
    BOOLEAN  NeedFullRedraw = TRUE;

    while (TRUE) {
      INTN  HeaderTextY;
      INTN  TeleW;
      INTN  HeaderAvail;
      INTN  TeleDrawW;
      INTN  TeleX;
      INTN  TitleMaxW;
      INTN  BadgeW;
      INTN  BadgeH;
      INTN  BadgeX;
      INTN  BadgeY;
      INTN  RightEdge;
      INTN  BadgeGap;
      INTN  MinTitleW;
      INTN  MaxTeleW;

      if (NeedFullRedraw) {
        CanvasClear (&mCanvas, COLOR_BG_MAIN);

        // Header Bar
        CanvasFillRect (&mCanvas, 0, 0, (INTN)mCanvas.Width, LAYOUT_HEADER_H, COLOR_BG_HEADER);
        CanvasFillRect (&mCanvas, 0, LAYOUT_HEADER_H - 3, (INTN)mCanvas.Width, 3, COLOR_ACCENT);
        HeaderTextY = (LAYOUT_HEADER_H - FontLineHeight ()) / 2 - 2;
        HeaderAvail = (INTN)mCanvas.Width - (LAYOUT_PADDING * 2);
        if (HeaderAvail < 40) {
          HeaderAvail = 40;
        }
        RightEdge = (INTN)mCanvas.Width - LAYOUT_PADDING;
        BadgeGap  = 16;

        TelemetryFormatHeader (HeaderText, sizeof (HeaderText));
        TeleW = FontMeasureString (HeaderText, LAYOUT_FONT_SCALE);

        BadgeW = 0;
        BadgeH = 32;
        BadgeX = 0;
        BadgeY = (LAYOUT_HEADER_H - BadgeH) / 2 - 1;
        if (mFormModified) {
          BadgeW = FontMeasureString (mChrome->UnsavedBadge, LAYOUT_FONT_SCALE) + 24;
          if (BadgeW > HeaderAvail) {
            BadgeW = HeaderAvail;
          }
        }

        //
        // Reserve the right-side telemetry and * Unsaved badge first so the
        // left breadcrumb can only clip/ellipsize inside the remaining space.
        //
        MinTitleW = 120;
        if (MinTitleW > (HeaderAvail / 3)) {
          MinTitleW = HeaderAvail / 3;
        }
        MaxTeleW = HeaderAvail - MinTitleW;
        if (BadgeW > 0) {
          MaxTeleW -= (BadgeW + BadgeGap);
        }
        if (MaxTeleW < 1) {
          MaxTeleW = 1;
        }
        TeleDrawW = (TeleW < MaxTeleW) ? TeleW : MaxTeleW;
        if (TeleDrawW < 1) {
          TeleDrawW = 1;
        }
        TeleX = RightEdge - TeleDrawW;

        if (mFormModified && (BadgeW > 0)) {
          BadgeX = TeleX - BadgeGap - BadgeW;
          if (BadgeX < LAYOUT_PADDING) {
            BadgeX = LAYOUT_PADDING;
          }
          TitleMaxW = BadgeX - BadgeGap - LAYOUT_PADDING;
        } else {
          TitleMaxW = TeleX - BadgeGap - LAYOUT_PADDING;
        }
        if (TitleMaxW < 0) {
          TitleMaxW = 0;
        }

        DrawBreadcrumbTrail (
          LAYOUT_PADDING,
          HeaderTextY,
          TitleMaxW,
          COLOR_TEXT_PRIMARY
          );

        DrawStringEllipsis (
          &mCanvas,
          TeleX,
          HeaderTextY,
          HeaderText,
          TeleDrawW,
          LAYOUT_FONT_SCALE,
          COLOR_TEXT_SECONDARY
          );

        if (mFormModified && (BadgeW > 0)) {
          CanvasFillRect (&mCanvas, BadgeX, BadgeY, BadgeW, BadgeH, COLOR_BG_ROW_HOVER);
          CanvasDrawBorder (&mCanvas, BadgeX, BadgeY, BadgeW, BadgeH, 1, COLOR_ACCENT);
          DrawCenteredClipped (BadgeX, BadgeY, BadgeW, BadgeH, mChrome->UnsavedBadge, COLOR_ACCENT);
        }

        // Main Statements Card
        CanvasFillRect (&mCanvas, MainX, MainY, MainW, MainH, COLOR_BG_CARD);
        CanvasDrawBorder (&mCanvas, MainX, MainY, MainW, MainH, LAYOUT_BORDER_W, COLOR_BORDER);

        if (ItemCount == 0) {
          CONST CHAR16  *EmptyMsg = mChrome->EmptyPageMsg;
          DrawStringEllipsis (
            &mCanvas,
            MainX + 20,
            MainY + MainH / 2 - FontLineHeight () / 2,
            EmptyMsg,
            MainW - 40,
            LAYOUT_FONT_SCALE,
            COLOR_TEXT_DIM
            );
        }

        for (Idx = 0; (Idx < MaxVisibleRows) && ((ScrollOffset + Idx) < ItemCount); Idx++) {
          UINTN  CurIdx = ScrollOffset + Idx;
          INTN   RowY   = MainY + LAYOUT_CARD_PAD + (INTN)Idx * LAYOUT_ROW_H;

          DrawFormRow (FormData, Items[CurIdx], CurIdx == Selected, MainX, RowY, MainW);
        }

        // Subtle vertical scrollbar when form exceeds visible rows
        DrawScrollbar (
          MainX + MainW - 12,
          MainY + LAYOUT_CARD_PAD,
          (INTN)(MaxVisibleRows * (UINTN)LAYOUT_ROW_H),
          6,
          MaxVisibleRows,
          ItemCount,
          ScrollOffset
          );

        // Right Help & Quick Actions Panel
        CanvasFillRect (&mCanvas, HelpX, HelpY, HelpW, HelpH, COLOR_BG_CARD);
        CanvasDrawBorder (&mCanvas, HelpX, HelpY, HelpW, HelpH, LAYOUT_BORDER_W, COLOR_BORDER);
        DrawHelpContent (FormData, Items, ItemCount, Selected, HelpX, HelpY, HelpW, HelpDividerY);

        // Quick Action Buttons in Right Panel
        {
          for (Idx = 0; Idx < 4; Idx++) {
            EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Bg     = (Idx == 3) ? COLOR_ACCENT : COLOR_BG_ROW_HOVER;
            EFI_GRAPHICS_OUTPUT_BLT_PIXEL  TxtCol = (Idx == 0 && IsRootForm) ? COLOR_TEXT_DIM : COLOR_TEXT_PRIMARY;

            CanvasFillRect (&mCanvas, QBtnX[Idx], QBtnYPos[Idx], QBtnW, QBtnH, Bg);
            if (Idx != 3) {
              CanvasDrawBorder (&mCanvas, QBtnX[Idx], QBtnYPos[Idx], QBtnW, QBtnH, 1, COLOR_BORDER);
            }
            DrawCenteredClipped (QBtnX[Idx], QBtnYPos[Idx], QBtnW, QBtnH, QLabels[Idx], TxtCol);
          }
        }

        // Footer Keybind Bar
        CanvasFillRect (&mCanvas, 0, (INTN)mCanvas.Height - LAYOUT_FOOTER_H, (INTN)mCanvas.Width, LAYOUT_FOOTER_H, COLOR_BG_FOOTER);
        CanvasFillRect (&mCanvas, 0, (INTN)mCanvas.Height - LAYOUT_FOOTER_H, (INTN)mCanvas.Width, 2, COLOR_BORDER);
        DrawStringEllipsis (
          &mCanvas,
          LAYOUT_PADDING,
          (INTN)mCanvas.Height - LAYOUT_FOOTER_H + (LAYOUT_FOOTER_H - FontLineHeight ()) / 2 - 2,
          mChrome->FooterHint,
          (INTN)mCanvas.Width - (LAYOUT_PADDING * 2),
          LAYOUT_FONT_SCALE,
          COLOR_TEXT_SECONDARY
          );

        InputGetCursor (&MouseX, &MouseY);
        CanvasDrawCursor (&mCanvas, MouseX, MouseY);
        CanvasPresent (&mCanvas);
        NeedFullRedraw = FALSE;
      }

      InputWaitEvent (&Event);
      if (Event.Type == GuiInputF12) {
        HandleScreenshotEvent ();
        NeedFullRedraw = TRUE;
        continue;
      } else if (Event.Type == GuiInputF9) {
        if (ConfirmLoadDefaults ()) {
          if (FormTitle != NULL) {
            FreePool (FormTitle);
          }
          mFormModified                     = FALSE;
          UserInputData->SelectedStatement  = NULL;
          UserInputData->Action             = BROWSER_ACTION_DEFAULT;
          UserInputData->DefaultId          = EFI_HII_DEFAULT_CLASS_STANDARD;
          return EFI_SUCCESS;
        }
        NeedFullRedraw = TRUE;
        continue;
      } else if ((Event.Type == GuiInputSearch) ||
                 ((Event.Type == GuiInputChar) && (Event.Char == L'/')))
      {
        GUI_SEARCH_TARGET  SearchTarget;
        if (RunSearchModal (FormData, Items, ItemCount, &SearchTarget)) {
          if (SearchTarget.IsCurrentForm) {
            if ((SearchTarget.LocalItemIndex < ItemCount) && IsStatementSelectable (Items[SearchTarget.LocalItemIndex])) {
              Selected = SearchTarget.LocalItemIndex;
              if (Selected < ScrollOffset) {
                ScrollOffset = Selected;
              }
              if (Selected >= (ScrollOffset + MaxVisibleRows)) {
                ScrollOffset = Selected - MaxVisibleRows + 1;
              }
            }
          } else {
            ClearPendingNav ();
            mPendingNav.Active         = TRUE;
            mPendingNav.ExitCount      = SearchTarget.ExitCount;
            mPendingNav.HopCount       = (SearchTarget.HopCount <= SEARCH_MAX_HOPS) ? SearchTarget.HopCount : SEARCH_MAX_HOPS;
            mPendingNav.NextHop        = 0;
            if (mPendingNav.HopCount > 0) {
              CopyMem (mPendingNav.Hops, SearchTarget.Hops, mPendingNav.HopCount * sizeof (GUI_SEARCH_HOP));
            }
            CopyGuid (&mPendingNav.DestFormSetGuid, &SearchTarget.DestFormSetGuid);
            mPendingNav.DestFormId     = SearchTarget.DestFormId;
            mPendingNav.DestQuestionId = SearchTarget.DestQuestionId;
            mPendingNav.StepBudget     = SEARCH_NAV_STEP_BUDGET;
            CopyGuid (&mPendingNav.LastFormSetGuid, &FormData->FormSetGuid);
            mPendingNav.LastHiiHandle  = FormData->HiiHandle;
            mPendingNav.LastFormId     = FormData->FormId;
            mPendingNav.HasLastForm    = TRUE;

            if ((mPendingNav.ExitCount > 0) && !IsRootForm) {
              mPendingNav.ExitCount--;
              mPendingNav.StepBudget--;
              PopBreadcrumb (FormData);
              if (FormTitle != NULL) {
                FreePool (FormTitle);
              }
              UserInputData->Action = BROWSER_ACTION_FORM_EXIT;
              return EFI_SUCCESS;
            }

            mPendingNav.ExitCount = 0;
            if (mPendingNav.NextHop < mPendingNav.HopCount) {
              FORM_DISPLAY_ENGINE_STATEMENT  *HopStmt = FindHopStatement (
                                                          FormData,
                                                          Items,
                                                          ItemCount,
                                                          &mPendingNav.Hops[mPendingNav.NextHop]
                                                          );
              if (HopStmt != NULL) {
                mPendingNav.NextHop++;
                mPendingNav.StepBudget--;
                if (FormTitle != NULL) {
                  FreePool (FormTitle);
                }
                UserInputData->SelectedStatement = HopStmt;
                CopyMem (&UserInputData->InputValue, &HopStmt->CurrentValue, sizeof (EFI_HII_VALUE));
                return EFI_SUCCESS;
              }
            }

            ClearPendingNav ();
          }
        }
        NeedFullRedraw = TRUE;
        continue;
      } else if ((Event.Type == GuiInputUp) || (Event.Type == GuiInputWheelUp)) {
        UINTN  NewSel = FindNextSelectable (Items, ItemCount, Selected, -1);
        if (NewSel != Selected) {
          UINTN  OldSelected = Selected;
          UINTN  OldScroll   = ScrollOffset;
          Selected = NewSel;
          if (Selected < ScrollOffset) {
            ScrollOffset = Selected;
          }
          RefreshFormSelection (
            FormData,
            Items,
            ItemCount,
            OldSelected,
            Selected,
            OldScroll,
            ScrollOffset,
            MaxVisibleRows,
            MainX,
            MainY,
            MainW,
            MainH,
            HelpX,
            HelpY,
            HelpW,
            HelpDividerY
            );
        }
      } else if ((Event.Type == GuiInputDown) || (Event.Type == GuiInputWheelDown)) {
        UINTN  NewSel = FindNextSelectable (Items, ItemCount, Selected, 1);
        if (NewSel != Selected) {
          UINTN  OldSelected = Selected;
          UINTN  OldScroll   = ScrollOffset;
          Selected = NewSel;
          if (Selected >= (ScrollOffset + MaxVisibleRows)) {
            ScrollOffset = Selected - MaxVisibleRows + 1;
          }
          RefreshFormSelection (
            FormData,
            Items,
            ItemCount,
            OldSelected,
            Selected,
            OldScroll,
            ScrollOffset,
            MaxVisibleRows,
            MainX,
            MainY,
            MainW,
            MainH,
            HelpX,
            HelpY,
            HelpW,
            HelpDividerY
            );
        }
      } else if (Event.Type == GuiInputPageUp) {
        UINTN  Target = (Selected >= MaxVisibleRows) ? (Selected - MaxVisibleRows) : 0;
        while ((Target < Selected) && !IsStatementSelectable (Items[Target])) {
          Target++;
        }
        if ((Target != Selected) && IsStatementSelectable (Items[Target])) {
          UINTN  OldSelected = Selected;
          UINTN  OldScroll   = ScrollOffset;
          Selected = Target;
          if (Selected < ScrollOffset) {
            ScrollOffset = Selected;
          }
          RefreshFormSelection (
            FormData,
            Items,
            ItemCount,
            OldSelected,
            Selected,
            OldScroll,
            ScrollOffset,
            MaxVisibleRows,
            MainX,
            MainY,
            MainW,
            MainH,
            HelpX,
            HelpY,
            HelpW,
            HelpDividerY
            );
        }
      } else if (Event.Type == GuiInputPageDown) {
        UINTN  Target = ((Selected + MaxVisibleRows) < ItemCount) ? (Selected + MaxVisibleRows) : (ItemCount > 0 ? ItemCount - 1 : 0);
        while ((Target > Selected) && !IsStatementSelectable (Items[Target])) {
          Target--;
        }
        if ((Target != Selected) && IsStatementSelectable (Items[Target])) {
          UINTN  OldSelected = Selected;
          UINTN  OldScroll   = ScrollOffset;
          Selected = Target;
          if (Selected >= (ScrollOffset + MaxVisibleRows)) {
            ScrollOffset = Selected - MaxVisibleRows + 1;
          }
          RefreshFormSelection (
            FormData,
            Items,
            ItemCount,
            OldSelected,
            Selected,
            OldScroll,
            ScrollOffset,
            MaxVisibleRows,
            MainX,
            MainY,
            MainW,
            MainH,
            HelpX,
            HelpY,
            HelpW,
            HelpDividerY
            );
        }
      } else if (Event.Type == GuiInputMouseMove) {
        UINTN  NewSel = Selected;
        if ((Event.MouseX >= MainX) && (Event.MouseX < (MainX + MainW)) &&
            (Event.MouseY >= (MainY + LAYOUT_CARD_PAD)) &&
            (Event.MouseY < (MainY + LAYOUT_CARD_PAD + (INTN)(MaxVisibleRows * (UINTN)LAYOUT_ROW_H))))
        {
          UINTN  HoverRow = (UINTN)((Event.MouseY - (MainY + LAYOUT_CARD_PAD)) / LAYOUT_ROW_H);
          if (((ScrollOffset + HoverRow) < ItemCount) && IsStatementSelectable (Items[ScrollOffset + HoverRow])) {
            NewSel = ScrollOffset + HoverRow;
          }
        }

        if (NewSel != Selected) {
          UINTN  OldSelected = Selected;
          Selected = NewSel;
          RefreshFormSelection (
            FormData,
            Items,
            ItemCount,
            OldSelected,
            Selected,
            ScrollOffset,
            ScrollOffset,
            MaxVisibleRows,
            MainX,
            MainY,
            MainW,
            MainH,
            HelpX,
            HelpY,
            HelpW,
            HelpDividerY
            );
        } else {
          CanvasDrawCursorFast (&mCanvas, Event.MouseX, Event.MouseY);
        }
      } else if ((Event.Type == GuiInputEnter) || (Event.Type == GuiInputMouseClick)) {
        if (Event.Type == GuiInputMouseClick) {
          BOOLEAN  QuickHandled = FALSE;

          // Check Right-Panel Quick Action Buttons first
          for (Idx = 0; Idx < 4; Idx++) {
            if ((Event.MouseX >= QBtnX[Idx]) && (Event.MouseX < (QBtnX[Idx] + QBtnW)) &&
                (Event.MouseY >= QBtnYPos[Idx]) && (Event.MouseY < (QBtnYPos[Idx] + QBtnH)))
            {
              QuickHandled = TRUE;
              if (Idx == 0) {
                if (!IsRootForm) {
                  if (FormTitle != NULL) {
                    FreePool (FormTitle);
                  }
                  UserInputData->Action = BROWSER_ACTION_FORM_EXIT;
                  return EFI_SUCCESS;
                }
              } else if (Idx == 1) {
                if (!mFormModified) {
                  if (FormTitle != NULL) {
                    FreePool (FormTitle);
                  }
                  mFormModified = FALSE;
                  UserInputData->Action = BROWSER_ACTION_EXIT;
                  return EFI_SUCCESS;
                }
                if (ConfirmDiscardAndExit ()) {
                  if (FormTitle != NULL) {
                    FreePool (FormTitle);
                  }
                  mFormModified = FALSE;
                  UserInputData->Action = BROWSER_ACTION_EXIT;
                  return EFI_SUCCESS;
                }
                NeedFullRedraw = TRUE;
              } else if (Idx == 2) {
                if (ConfirmLoadDefaults ()) {
                  if (FormTitle != NULL) {
                    FreePool (FormTitle);
                  }
                  mFormModified                    = FALSE;
                  UserInputData->SelectedStatement = NULL;
                  UserInputData->Action            = BROWSER_ACTION_DEFAULT;
                  UserInputData->DefaultId         = EFI_HII_DEFAULT_CLASS_STANDARD;
                  return EFI_SUCCESS;
                }
                NeedFullRedraw = TRUE;
              } else {
                if (ConfirmSaveAndExit ()) {
                  if (FormTitle != NULL) {
                    FreePool (FormTitle);
                  }
                  mFormModified = FALSE;
                  UserInputData->Action = BROWSER_ACTION_SUBMIT | BROWSER_ACTION_EXIT;
                  return EFI_SUCCESS;
                }
                NeedFullRedraw = TRUE;
              }
              break;
            }
          }
          if (QuickHandled) {
            continue;
          }

          if ((Event.MouseX < MainX) || (Event.MouseX >= (MainX + MainW)) ||
              (Event.MouseY < (MainY + LAYOUT_CARD_PAD)) ||
              (Event.MouseY >= (MainY + LAYOUT_CARD_PAD + (INTN)(MaxVisibleRows * (UINTN)LAYOUT_ROW_H))))
          {
            continue;
          }

          {
            UINTN  ClickRow = (UINTN)((Event.MouseY - (MainY + LAYOUT_CARD_PAD)) / LAYOUT_ROW_H);
            if (((ScrollOffset + ClickRow) >= ItemCount) || !IsStatementSelectable (Items[ScrollOffset + ClickRow])) {
              continue;
            }
            if ((ScrollOffset + ClickRow) != Selected) {
              UINTN  OldSelected = Selected;
              Selected = ScrollOffset + ClickRow;
              RefreshFormSelection (
                FormData,
                Items,
                ItemCount,
                OldSelected,
                Selected,
                ScrollOffset,
                ScrollOffset,
                MaxVisibleRows,
                MainX,
                MainY,
                MainW,
                MainH,
                HelpX,
                HelpY,
                HelpW,
                HelpDividerY
                );
            }
          }
        }

        if ((ItemCount > 0) && IsStatementSelectable (Items[Selected])) {
          FORM_DISPLAY_ENGINE_STATEMENT  *Stmt = Items[Selected];
          UINT8                          Op    = Stmt->OpCode->OpCode;

          if ((Stmt->Attribute & (HII_DISPLAY_GRAYOUT | HII_DISPLAY_READONLY | HII_DISPLAY_LOCK)) != 0) {
            continue;
          }

          if (Op == EFI_IFR_CHECKBOX_OP) {
            if (FormTitle != NULL) {
              FreePool (FormTitle);
            }
            mFormModified = TRUE;
            UserInputData->SelectedStatement = Stmt;
            CopyMem (&UserInputData->InputValue, &Stmt->CurrentValue, sizeof (EFI_HII_VALUE));
            UserInputData->InputValue.Value.b = !Stmt->CurrentValue.Value.b;
            return EFI_SUCCESS;
          }

          if (Op == EFI_IFR_ONE_OF_OP) {
            EFI_HII_VALUE  Chosen;
            if (RunOneOfModal (FormData, Stmt, &Chosen)) {
              if (HiiValueToUint64 (Chosen.Type, &Chosen.Value) !=
                  HiiValueToUint64 (Stmt->CurrentValue.Type, &Stmt->CurrentValue.Value))
              {
                mFormModified = TRUE;
              }
              if (FormTitle != NULL) {
                FreePool (FormTitle);
              }
              UserInputData->SelectedStatement = Stmt;
              CopyMem (&UserInputData->InputValue, &Chosen, sizeof (EFI_HII_VALUE));
              return EFI_SUCCESS;
            }
            NeedFullRedraw = TRUE;
            continue;
          }

          if (Op == EFI_IFR_ORDERED_LIST_OP) {
            EFI_HII_VALUE  Chosen;
            if (RunOrderedListModal (FormData, Stmt, &Chosen)) {
              if (FormTitle != NULL) {
                FreePool (FormTitle);
              }
              mFormModified = TRUE;
              UserInputData->SelectedStatement = Stmt;
              CopyMem (&UserInputData->InputValue, &Chosen, sizeof (EFI_HII_VALUE));
              return EFI_SUCCESS;
            }
            NeedFullRedraw = TRUE;
            continue;
          }

          if (Op == EFI_IFR_NUMERIC_OP) {
            EFI_HII_VALUE  Chosen;
            if (RunNumericModal (FormData, Stmt, &Chosen)) {
              if (HiiValueToUint64 (Chosen.Type, &Chosen.Value) !=
                  HiiValueToUint64 (Stmt->CurrentValue.Type, &Stmt->CurrentValue.Value))
              {
                mFormModified = TRUE;
              }
              if (FormTitle != NULL) {
                FreePool (FormTitle);
              }
              UserInputData->SelectedStatement = Stmt;
              CopyMem (&UserInputData->InputValue, &Chosen, sizeof (EFI_HII_VALUE));
              return EFI_SUCCESS;
            }
            NeedFullRedraw = TRUE;
            continue;
          }

          if (FormTitle != NULL) {
            FreePool (FormTitle);
          }
          UserInputData->SelectedStatement = Stmt;
          CopyMem (&UserInputData->InputValue, &Stmt->CurrentValue, sizeof (EFI_HII_VALUE));
          return EFI_SUCCESS;
        }
      } else if ((Event.Type == GuiInputBack) || (Event.Type == GuiInputMouseRightClick)) {
        if (!IsRootForm) {
          PopBreadcrumb (FormData);
          if (FormTitle != NULL) {
            FreePool (FormTitle);
          }
          UserInputData->Action = BROWSER_ACTION_FORM_EXIT;
          return EFI_SUCCESS;
        }
      } else if (Event.Type == GuiInputEsc) {
        if (!mFormModified) {
          if (FormTitle != NULL) {
            FreePool (FormTitle);
          }
          mFormModified = FALSE;
          UserInputData->Action = BROWSER_ACTION_EXIT;
          return EFI_SUCCESS;
        }
        if (ConfirmDiscardAndExit ()) {
          if (FormTitle != NULL) {
            FreePool (FormTitle);
          }
          mFormModified = FALSE;
          UserInputData->Action = BROWSER_ACTION_EXIT;
          return EFI_SUCCESS;
        }
        NeedFullRedraw = TRUE;
      } else if (Event.Type == GuiInputF10) {
        if (ConfirmSaveAndExit ()) {
          if (FormTitle != NULL) {
            FreePool (FormTitle);
          }
          mFormModified = FALSE;
          UserInputData->Action = BROWSER_ACTION_SUBMIT | BROWSER_ACTION_EXIT;
          return EFI_SUCCESS;
        }
        NeedFullRedraw = TRUE;
      }
    }
  }
}

VOID
GuiExitDisplay (
  VOID
  )
{
  ClearPendingNav ();
  mBreadcrumbCount   = 0;
  mFormModified      = FALSE;
  mShowSystemSummary = FALSE;
  if (mCanvasReady) {
    CanvasClear (&mCanvas, GUI_RGB (0, 0, 0));
    CanvasPresent (&mCanvas);
    CanvasFree (&mCanvas);
    mCanvasReady = FALSE;
  }
}

UINTN
GuiConfirmDataChange (
  VOID
  )
{
  CONST CHAR16  *Btns[3];
  UINTN         Choice;

  if (EFI_ERROR (EnsureGuiReady ())) {
    return BROWSER_ACTION_SUBMIT;
  }

  mChrome       = GuiChromeRefresh ();
  Btns[0]       = mChrome->ConfirmSaveChoice;
  Btns[1]       = mChrome->ConfirmDiscardChoice;
  Btns[2]       = mChrome->ConfirmCancelChoice;
  Choice = RunChoiceModal (
             mChrome->UnsavedChangesTitle,
             mChrome->UnsavedChangesMsg,
             Btns,
             3,
             0,
             2
             );
  if (Choice == 0) {
    mFormModified = FALSE;
    return BROWSER_ACTION_SUBMIT;
  }
  if (Choice == 1) {
    mFormModified = FALSE;
    return BROWSER_ACTION_DISCARD;
  }

  return BROWSER_ACTION_NONE;
}

EFI_STATUS
GuiCreatePopup (
  IN  EFI_HII_POPUP_STYLE      PopupStyle,
  IN  EFI_HII_POPUP_TYPE       PopupType,
  IN  EFI_HII_HANDLE           HiiHandle,
  IN  EFI_STRING_ID            Message,
  OUT EFI_HII_POPUP_SELECTION  *UserSelection OPTIONAL
  )
{
  EFI_STRING        MsgStr;
  CONST CHAR16      *OkBtns[1];
  CONST CHAR16      *YnBtns[2];
  UINTN             Choice;

  (VOID)PopupStyle;
  if (EFI_ERROR (EnsureGuiReady ())) {
    if (UserSelection != NULL) {
      *UserSelection = EfiHiiPopupSelectionYes;
    }
    return EFI_SUCCESS;
  }

  mChrome = GuiChromeRefresh ();
  OkBtns[0] = mChrome->OkLabel;
  YnBtns[0] = mChrome->YesLabel;
  YnBtns[1] = mChrome->NoLabel;

  MsgStr = ((Message != 0) && (HiiHandle != NULL)) ? HiiGetString (HiiHandle, Message, NULL) : NULL;

  if (PopupType == EfiHiiPopupTypeOk) {
    RunChoiceModal (mChrome->NoticeTitle, MsgStr, OkBtns, 1, 0, 0);
    if (UserSelection != NULL) {
      *UserSelection = EfiHiiPopupSelectionOk;
    }
  } else {
    Choice = RunChoiceModal (mChrome->ConfirmationTitle, MsgStr, YnBtns, 2, 1, 1);
    if (UserSelection != NULL) {
      *UserSelection = (Choice == 0) ? EfiHiiPopupSelectionYes : EfiHiiPopupSelectionNo;
    }
  }

  if (MsgStr != NULL) {
    FreePool (MsgStr);
  }

  return EFI_SUCCESS;
}

BOOLEAN
GuiConfirmReset (
  VOID
  )
{
  CONST CHAR16  *Btns[2];
  BOOLEAN       DidInitCanvas;
  BOOLEAN       Confirmed;

  DidInitCanvas = !mCanvasReady;
  if (EFI_ERROR (EnsureGuiReady ())) {
    return TRUE;
  }

  InputFlush ();
  mChrome = GuiChromeRefresh ();
  Btns[0] = mChrome->ResetBtn;
  Btns[1] = mChrome->ResetCancelBtn;
  Confirmed = (RunChoiceModalInternal (
                 mChrome->ResetModalTitle,
                 mChrome->ResetModalMsg,
                 Btns,
                 2,
                 0,
                 1,
                 TRUE
                 ) == 0);
  if (DidInitCanvas && !Confirmed) {
    GuiExitDisplay ();
  }

  return Confirmed;
}
