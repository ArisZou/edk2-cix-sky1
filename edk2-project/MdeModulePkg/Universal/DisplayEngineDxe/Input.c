/** @file
  Unified keyboard + SimplePointer mouse polling loop.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "Input.h"
#include <Protocol/SimplePointer.h>
#include <Library/UefiBootServicesTableLib.h>

STATIC EFI_SIMPLE_POINTER_PROTOCOL  *mPointer    = NULL;
STATIC INTN                         mMouseX      = 0;
STATIC INTN                         mMouseY      = 0;
STATIC INTN                         mScreenW     = 1920;
STATIC INTN                         mScreenH     = 1080;
STATIC BOOLEAN                      mPrevLeftBtn = FALSE;

VOID
InputInit (
  IN UINTN  ScreenWidth,
  IN UINTN  ScreenHeight
  )
{
  mScreenW = (INTN)ScreenWidth;
  mScreenH = (INTN)ScreenHeight;
  mMouseX  = mScreenW / 2;
  mMouseY  = mScreenH / 2;
  gBS->LocateProtocol (&gEfiSimplePointerProtocolGuid, NULL, (VOID **)&mPointer);
}

VOID
InputGetCursor (
  OUT INTN  *MouseX,
  OUT INTN  *MouseY
  )
{
  *MouseX = mMouseX;
  *MouseY = mMouseY;
}

VOID
InputWaitEvent (
  OUT GUI_INPUT_EVENT  *Event
  )
{
  EFI_INPUT_KEY             Key;
  EFI_SIMPLE_POINTER_STATE  PtrState;
  EFI_STATUS                Status;

  Event->Type   = GuiInputNone;
  Event->MouseX = mMouseX;
  Event->MouseY = mMouseY;

  while (TRUE) {
    if (gST->ConIn != NULL) {
      Status = gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
      if (!EFI_ERROR (Status)) {
        if (Key.ScanCode == SCAN_UP) {
          Event->Type = GuiInputUp;
          return;
        } else if (Key.ScanCode == SCAN_DOWN) {
          Event->Type = GuiInputDown;
          return;
        } else if (Key.ScanCode == SCAN_ESC) {
          Event->Type = GuiInputEsc;
          return;
        } else if (Key.ScanCode == SCAN_F10) {
          Event->Type = GuiInputF10;
          return;
        } else if ((Key.UnicodeChar == CHAR_CARRIAGE_RETURN) || (Key.UnicodeChar == L' ')) {
          Event->Type = GuiInputEnter;
          return;
        }
      }
    }

    if (mPointer != NULL) {
      Status = mPointer->GetState (mPointer, &PtrState);
      if (!EFI_ERROR (Status)) {
        BOOLEAN  Moved = (PtrState.RelativeMovementX != 0) || (PtrState.RelativeMovementY != 0);
        mMouseX += (INTN)(PtrState.RelativeMovementX / 16);
        mMouseY += (INTN)(PtrState.RelativeMovementY / 16);
        if (mMouseX < 0) {
          mMouseX = 0;
        }

        if (mMouseY < 0) {
          mMouseY = 0;
        }

        if (mMouseX >= mScreenW) {
          mMouseX = mScreenW - 1;
        }

        if (mMouseY >= mScreenH) {
          mMouseY = mScreenH - 1;
        }

        Event->MouseX = mMouseX;
        Event->MouseY = mMouseY;

        if (PtrState.LeftButton && !mPrevLeftBtn) {
          mPrevLeftBtn = TRUE;
          Event->Type  = GuiInputMouseClick;
          return;
        }

        mPrevLeftBtn = PtrState.LeftButton;
        if (Moved) {
          Event->Type = GuiInputMouseMove;
          return;
        }
      }
    }

    gBS->Stall (10000);
  }
}
