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
#include <Protocol/HiiPopup.h>

#include "FormRenderer.h"
#include "Canvas.h"
#include "Font.h"
#include "Input.h"
#include "Telemetry.h"
#include "Theme.h"

#define MAX_VISIBLE_STATEMENTS  256

STATIC GUI_CANVAS  mCanvas;
STATIC BOOLEAN     mCanvasReady = FALSE;

STATIC
VOID
GetStatementHeader (
  IN  FORM_DISPLAY_ENGINE_STATEMENT  *Stmt,
  OUT EFI_STRING_ID                  *Prompt,
  OUT EFI_STRING_ID                  *Help
  )
{
  EFI_IFR_STATEMENT_HEADER  *Hdr;

  *Prompt = 0;
  *Help   = 0;
  if ((Stmt == NULL) || (Stmt->OpCode == NULL)) {
    return;
  }

  // Every interactive IFR opcode places EFI_IFR_STATEMENT_HEADER immediately after EFI_IFR_OP_HEADER
  Hdr     = (EFI_IFR_STATEMENT_HEADER *)((UINT8 *)Stmt->OpCode + sizeof (EFI_IFR_OP_HEADER));
  *Prompt = Hdr->Prompt;
  *Help   = Hdr->Help;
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
  EFI_STRING                     FormTitle;
  INTN                           MainX, MainY, MainW, MainH;
  INTN                           HelpX, HelpY, HelpW, HelpH;
  GUI_INPUT_EVENT                Event;
  INTN                           MouseX, MouseY;

  ZeroMem (UserInputData, sizeof (USER_INPUT));
  Status = EnsureGuiReady ();
  if (EFI_ERROR (Status)) {
    UserInputData->Action = BROWSER_ACTION_FORM_EXIT;
    return Status;
  }

  ItemCount = 0;
  for (Link = GetFirstNode (&FormData->StatementListHead);
       !IsNull (&FormData->StatementListHead, Link) && (ItemCount < MAX_VISIBLE_STATEMENTS);
       Link = GetNextNode (&FormData->StatementListHead, Link))
  {
    FORM_DISPLAY_ENGINE_STATEMENT  *Stmt = FORM_DISPLAY_ENGINE_STATEMENT_FROM_LINK (Link);
    if ((Stmt->Attribute & HII_DISPLAY_NONE) != 0) {
      continue;
    }

    Items[ItemCount++] = Stmt;
  }

  Selected     = 0;
  ScrollOffset = 0;
  MainX        = LAYOUT_PADDING;
  MainY        = LAYOUT_HEADER_H + LAYOUT_PADDING;
  MainW        = ((INTN)mCanvas.Width * 62) / 100 - LAYOUT_PADDING;
  MainH        = (INTN)mCanvas.Height - LAYOUT_HEADER_H - LAYOUT_FOOTER_H - (LAYOUT_PADDING * 2);
  HelpX        = MainX + MainW + LAYOUT_PADDING;
  HelpY        = MainY;
  HelpW        = (INTN)mCanvas.Width - HelpX - LAYOUT_PADDING;
  HelpH        = MainH;

  MaxVisibleRows = (MainH > LAYOUT_ROW_H) ? (UINTN)((MainH - 24) / LAYOUT_ROW_H) : 1;

  while (TRUE) {
    UINTN  Idx;

    CanvasClear (&mCanvas, COLOR_BG_MAIN);

    // Header Bar
    CanvasFillRect (&mCanvas, 0, 0, (INTN)mCanvas.Width, LAYOUT_HEADER_H, COLOR_BG_HEADER);
    CanvasFillRect (&mCanvas, 0, LAYOUT_HEADER_H - 3, (INTN)mCanvas.Width, 3, COLOR_ACCENT);
    FormTitle = HiiGetString (FormData->HiiHandle, FormData->FormTitle, NULL);
    FontDrawString (
      &mCanvas,
      LAYOUT_PADDING,
      24,
      (FormTitle != NULL) ? FormTitle : L"UEFI Setup",
      LAYOUT_FONT_SCALE,
      COLOR_TEXT_PRIMARY
      );
    if (FormTitle != NULL) {
      FreePool (FormTitle);
    }

    TelemetryFormatHeader (HeaderText, sizeof (HeaderText));
    FontDrawString (&mCanvas, (INTN)mCanvas.Width - 780, 26, HeaderText, LAYOUT_FONT_SCALE, COLOR_TEXT_SECONDARY);

    // Main Statements Card
    CanvasFillRect (&mCanvas, MainX, MainY, MainW, MainH, COLOR_BG_CARD);
    CanvasDrawBorder (&mCanvas, MainX, MainY, MainW, MainH, 2, COLOR_BORDER);

    for (Idx = 0; (Idx < MaxVisibleRows) && ((ScrollOffset + Idx) < ItemCount); Idx++) {
      UINTN                          CurIdx = ScrollOffset + Idx;
      INTN                           RowY   = MainY + 12 + (INTN)Idx * LAYOUT_ROW_H;
      EFI_STRING_ID                  PromptId, HelpId;
      EFI_STRING                     Prompt;
      EFI_GRAPHICS_OUTPUT_BLT_PIXEL  TxtCol = COLOR_TEXT_PRIMARY;

      GetStatementHeader (Items[CurIdx], &PromptId, &HelpId);
      Prompt = HiiGetString (FormData->HiiHandle, PromptId, NULL);

      if (CurIdx == Selected) {
        CanvasFillRect (&mCanvas, MainX + 6, RowY, MainW - 12, LAYOUT_ROW_H - 4, COLOR_BG_ROW_HOVER);
        CanvasFillRect (&mCanvas, MainX + 6, RowY, 5, LAYOUT_ROW_H - 4, COLOR_ACCENT);
      }

      if ((Items[CurIdx]->Attribute & HII_DISPLAY_GRAYOUT) != 0) {
        TxtCol = COLOR_TEXT_DIM;
      }

      if (Prompt != NULL) {
        FontDrawString (&mCanvas, MainX + 24, RowY + 8, Prompt, LAYOUT_FONT_SCALE, TxtCol);
        FreePool (Prompt);
      }
    }

    // Right Help Panel
    CanvasFillRect (&mCanvas, HelpX, HelpY, HelpW, HelpH, COLOR_BG_CARD);
    CanvasDrawBorder (&mCanvas, HelpX, HelpY, HelpW, HelpH, 2, COLOR_BORDER);
    FontDrawString (&mCanvas, HelpX + 20, HelpY + 18, L"HELP / INFO", LAYOUT_FONT_SCALE, COLOR_ACCENT);
    CanvasFillRect (&mCanvas, HelpX + 20, HelpY + 62, HelpW - 40, 2, COLOR_BORDER);

    if (ItemCount > 0) {
      EFI_STRING_ID  SelPromptId, SelHelpId;
      GetStatementHeader (Items[Selected], &SelPromptId, &SelHelpId);
      if (SelHelpId != 0) {
        EFI_STRING  HelpStr = HiiGetString (FormData->HiiHandle, SelHelpId, NULL);
        if (HelpStr != NULL) {
          FontDrawStringWrapped (&mCanvas, HelpX + 20, HelpY + 80, HelpW - 40, HelpStr, LAYOUT_FONT_SCALE, COLOR_TEXT_SECONDARY);
          FreePool (HelpStr);
        }
      }
    }

    // Footer Keybind Bar
    CanvasFillRect (&mCanvas, 0, (INTN)mCanvas.Height - LAYOUT_FOOTER_H, (INTN)mCanvas.Width, LAYOUT_FOOTER_H, COLOR_BG_FOOTER);
    CanvasFillRect (&mCanvas, 0, (INTN)mCanvas.Height - LAYOUT_FOOTER_H, (INTN)mCanvas.Width, 2, COLOR_BORDER);
    FontDrawString (
      &mCanvas,
      LAYOUT_PADDING,
      (INTN)mCanvas.Height - LAYOUT_FOOTER_H + 8,
      L"Up/Down: Navigate   Enter/Click: Select   Esc: Back   F10: Save",
      LAYOUT_FONT_SCALE,
      COLOR_TEXT_SECONDARY
      );

    InputGetCursor (&MouseX, &MouseY);
    CanvasDrawCursor (&mCanvas, MouseX, MouseY);
    CanvasPresent (&mCanvas);

    InputWaitEvent (&Event);
    if ((Event.Type == GuiInputUp) && (Selected > 0)) {
      Selected--;
      if (Selected < ScrollOffset) {
        ScrollOffset = Selected;
      }
    } else if ((Event.Type == GuiInputDown) && ((Selected + 1) < ItemCount)) {
      Selected++;
      if (Selected >= (ScrollOffset + MaxVisibleRows)) {
        ScrollOffset = Selected - MaxVisibleRows + 1;
      }
    } else if (Event.Type == GuiInputMouseMove) {
      if ((Event.MouseX >= MainX) && (Event.MouseX < (MainX + MainW)) &&
          (Event.MouseY >= (MainY + 12)) && (Event.MouseY < (MainY + MainH)))
      {
        UINTN  HoverRow = (UINTN)((Event.MouseY - (MainY + 12)) / LAYOUT_ROW_H);
        if ((ScrollOffset + HoverRow) < ItemCount) {
          Selected = ScrollOffset + HoverRow;
        }
      }
    } else if ((Event.Type == GuiInputEnter) || (Event.Type == GuiInputMouseClick)) {
      if (ItemCount > 0) {
        UserInputData->SelectedStatement = Items[Selected];
        CopyMem (&UserInputData->InputValue, &Items[Selected]->CurrentValue, sizeof (EFI_HII_VALUE));
        return EFI_SUCCESS;
      }
    } else if (Event.Type == GuiInputEsc) {
      UserInputData->Action = BROWSER_ACTION_FORM_EXIT;
      return EFI_SUCCESS;
    } else if (Event.Type == GuiInputF10) {
      UserInputData->Action = BROWSER_ACTION_NONE;
      return EFI_SUCCESS;
    }
  }
}

VOID
GuiExitDisplay (
  VOID
  )
{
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
  // Return Action of Submit (1), Discard (2), None (0)
  return 1;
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
  (VOID)PopupStyle;
  (VOID)PopupType;
  (VOID)HiiHandle;
  (VOID)Message;

  if (UserSelection != NULL) {
    *UserSelection = EfiHiiPopupSelectionYes;
  }

  return EFI_SUCCESS;
}
