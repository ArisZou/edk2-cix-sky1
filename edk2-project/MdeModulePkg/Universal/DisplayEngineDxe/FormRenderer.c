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
#include <Protocol/HiiPopup.h>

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

STATIC CONST EFI_GUID  mFrontPageFormSetGuid = {
  0x9e0c30bc, 0x3f06, 0x4ba6, { 0x82, 0x88, 0x09, 0x17, 0x9b, 0x85, 0x5d, 0xbe }
};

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
      FontDrawString (&mCanvas, CurX, Y, Sep, LAYOUT_FONT_SCALE, COLOR_TEXT_DIM);
      CurX += SepW;
    }

    SegMaxW = (X + MaxWidth) - CurX;
    if (SegMaxW <= 0) {
      break;
    }
    Color = (Idx + 1 == mBreadcrumbCount) ? LastColor : COLOR_TEXT_SECONDARY;
    SegW  = FontMeasureString (mBreadcrumbs[Idx].Title, LAYOUT_FONT_SCALE);
    if (Idx + 1 == mBreadcrumbCount) {
      DrawStringEllipsis (&mCanvas, CurX, Y, mBreadcrumbs[Idx].Title, SegMaxW, LAYOUT_FONT_SCALE, Color);
    } else {
      FontDrawString (&mCanvas, CurX, Y, mBreadcrumbs[Idx].Title, LAYOUT_FONT_SCALE, Color);
    }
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
RunChoiceModal (
  IN CONST CHAR16  *Title,
  IN CONST CHAR16  *Message,
  IN CONST CHAR16  **Buttons,
  IN UINTN         ButtonCount,
  IN UINTN         DefaultBtn,
  IN UINTN         CancelBtn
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

  if ((ButtonCount == 0) || (ButtonCount > 3)) {
    return CancelBtn;
  }

  if (Buttons == NULL) {
    return CancelBtn;
  }

  mChrome = GuiChromeRefresh ();
  Sel       = (DefaultBtn < ButtonCount) ? DefaultBtn : 0;
  ModalW    = (ButtonCount == 3) ? 720 : 620;
  ModalH    = 248;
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

  {
    BOOLEAN  Redraw = TRUE;

    while (TRUE) {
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
      if ((Event.Type == GuiInputLeft) && (Sel > 0)) {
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
          return CancelBtn;
        }
        for (Idx = 0; Idx < ButtonCount; Idx++) {
          INTN  BX = StartBtnX + (INTN)Idx * (BtnW + BtnGap);
          if ((Event.MouseX >= BX) && (Event.MouseX < (BX + BtnW)) &&
              (Event.MouseY >= BtnY) && (Event.MouseY < (BtnY + BtnH)))
          {
            return Idx;
          }
        }
      } else if (Event.Type == GuiInputEnter) {
        return Sel;
      } else if ((Event.Type == GuiInputEsc) || (Event.Type == GuiInputBack) || (Event.Type == GuiInputMouseRightClick)) {
        return CancelBtn;
      }
    }
  }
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
      if (((Event.Type == GuiInputUp) || (Event.Type == GuiInputWheelUp)) && (SelOpt > 0)) {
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
      if ((Event.Type == GuiInputLeft) || (Event.Type == GuiInputDown) || (Event.Type == GuiInputWheelDown)) {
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
      if (((Event.Type == GuiInputUp) || (Event.Type == GuiInputWheelUp)) && (SelIdx > 0)) {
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

  if ((ContentW <= 0) || (ContentH <= 0)) {
    return;
  }

  CanvasFillRect (&mCanvas, ContentX, ContentY, ContentW, ContentH, COLOR_BG_CARD);
  FontDrawString (&mCanvas, HelpX + 20, HelpY + 18, mChrome->HelpTitle, LAYOUT_FONT_SCALE, COLOR_ACCENT);
  CanvasFillRect (&mCanvas, HelpX + 20, HelpY + 56, HelpW - 40, 2, COLOR_BORDER);

  if (ItemCount > 0) {
    EFI_STRING_ID  SelPromptId;
    EFI_STRING_ID  SelHelpId;
    EFI_STRING_ID  SelTextTwoId;

    GetStatementHeader (Items[Selected], &SelPromptId, &SelHelpId, &SelTextTwoId);
    if (SelHelpId != 0) {
      EFI_STRING  HelpStr = HiiGetString (FormData->HiiHandle, SelHelpId, NULL);
      if (HelpStr != NULL) {
        INTN  TextX  = HelpX + 20;
        INTN  TextY  = HelpY + 76;
        INTN  TextW  = HelpW - 40;
        INTN  TextH  = (HelpDividerY - 8) - TextY;
        if ((TextW > 0) && (TextH > 0)) {
          FontDrawStringWrappedClipped (&mCanvas, TextX, TextY, TextW, TextH, HelpStr, LAYOUT_FONT_SCALE, COLOR_TEXT_SECONDARY);
        }
        FreePool (HelpStr);
      }
    }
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
  CONST CHAR16                   *QLabels[3];
  EFI_STRING                     FormTitle;
  BOOLEAN                        IsRootForm;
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
  INTN                           QBtnX[3];
  INTN                           QBtnYPos[3];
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
  QLabels[2] = mChrome->SaveLabel;

  FormTitle  = (FormData->FormTitle != 0) ? HiiGetString (FormData->HiiHandle, FormData->FormTitle, NULL) : NULL;
  IsRootForm = ((FormTitle != NULL) && WideEqualsTrimmedNoCase (FormTitle, L"Front Page")) ||
               (CompareGuid (&FormData->FormSetGuid, &mFrontPageFormSetGuid) && (FormData->FormId == 0x1000));
  if (IsRootForm) {
    //
    // Returning to the Front Page always starts a fresh trail rooted there.
    //
    mBreadcrumbCount = 0;
  }
  UpdateBreadcrumbTrail (FormData, FormTitle);
  if (FormData->SettingChangedFlag) {
    mFormModified = TRUE;
  }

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
    INTN          MinQBtnY;

    for (Idx = 0; Idx < 3; Idx++) {
      INTN  LblW = FontMeasureString (QLabels[Idx], 1);
      if (LblW > MaxLblW) {
        MaxLblW = LblW;
      }
    }

    QBtnH = 42;
    if (InnerW >= ((3 * (MaxLblW + 16)) + (2 * Gap))) {
      QBtnW = (InnerW - (2 * Gap)) / 3;
      for (Idx = 0; Idx < 3; Idx++) {
        QBtnX[Idx]   = HelpX + 20 + (INTN)Idx * (QBtnW + Gap);
        QBtnYPos[Idx] = HelpY + HelpH - 64;
      }
    } else {
      INTN  StackGap = 8;
      INTN  TopY;
      QBtnW = (InnerW > 40) ? InnerW : 40;
      TopY  = HelpY + HelpH - 16 - ((3 * QBtnH) + (2 * StackGap));
      if (TopY < (HelpY + 96)) {
        TopY = HelpY + 96;
      }
      for (Idx = 0; Idx < 3; Idx++) {
        QBtnX[Idx]   = HelpX + 20;
        QBtnYPos[Idx] = TopY + (INTN)Idx * (QBtnH + StackGap);
      }
    }

    MinQBtnY = QBtnYPos[0];
    for (Idx = 1; Idx < 3; Idx++) {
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

        TelemetryFormatHeader (HeaderText, sizeof (HeaderText));
        TeleW = FontMeasureString (HeaderText, LAYOUT_FONT_SCALE);
        if (TeleW > (HeaderAvail / 2)) {
          TeleDrawW = HeaderAvail / 2;
          if (TeleDrawW < 120) {
            TeleDrawW = 120;
          }
        } else {
          TeleDrawW = TeleW;
        }
        if (TeleDrawW > HeaderAvail - 80) {
          TeleDrawW = HeaderAvail - 80;
          if (TeleDrawW < 1) {
            TeleDrawW = 1;
          }
        }
        TeleX = (INTN)mCanvas.Width - LAYOUT_PADDING - TeleDrawW;

        BadgeW = 0;
        BadgeH = 32;
        BadgeX = 0;
        BadgeY = (LAYOUT_HEADER_H - BadgeH) / 2 - 1;
        if (mFormModified) {
          BadgeW = FontMeasureString (mChrome->UnsavedBadge, LAYOUT_FONT_SCALE) + 24;
          BadgeX = TeleX - 16 - BadgeW;
          if (BadgeX < (LAYOUT_PADDING + 120)) {
            BadgeX = LAYOUT_PADDING + 120;
          }
        }

        if (mFormModified) {
          TitleMaxW = BadgeX - 16 - LAYOUT_PADDING;
        } else {
          TitleMaxW = HeaderAvail - TeleDrawW - 24;
        }
        if (TitleMaxW < 40) {
          TitleMaxW = 40;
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
          for (Idx = 0; Idx < 3; Idx++) {
            EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Bg     = (Idx == 2) ? COLOR_ACCENT : COLOR_BG_ROW_HOVER;
            EFI_GRAPHICS_OUTPUT_BLT_PIXEL  TxtCol = (Idx == 0 && IsRootForm) ? COLOR_TEXT_DIM : COLOR_TEXT_PRIMARY;

            CanvasFillRect (&mCanvas, QBtnX[Idx], QBtnYPos[Idx], QBtnW, QBtnH, Bg);
            if (Idx != 2) {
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
      if ((Event.Type == GuiInputUp) || (Event.Type == GuiInputWheelUp)) {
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
          for (Idx = 0; Idx < 3; Idx++) {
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
                if (!mFormModified && !FormData->SettingChangedFlag) {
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
        if (!mFormModified && !FormData->SettingChangedFlag) {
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
  mBreadcrumbCount = 0;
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

  if (EFI_ERROR (EnsureGuiReady ())) {
    return TRUE;
  }

  mChrome = GuiChromeRefresh ();
  Btns[0] = mChrome->ResetBtn;
  Btns[1] = mChrome->ResetCancelBtn;
  return RunChoiceModal (
           mChrome->ResetModalTitle,
           mChrome->ResetModalMsg,
           Btns,
           2,
           1,
           1
           ) == 0;
}
