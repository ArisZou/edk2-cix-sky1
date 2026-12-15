/** @file
  Unified keyboard and mouse input module.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef GUI_INPUT_H_
#define GUI_INPUT_H_

#include <Uefi.h>

typedef enum {
  GuiInputNone = 0,
  GuiInputUp,
  GuiInputDown,
  GuiInputEnter,
  GuiInputEsc,
  GuiInputF10,
  GuiInputMouseMove,
  GuiInputMouseClick
} GUI_INPUT_TYPE;

typedef struct {
  GUI_INPUT_TYPE  Type;
  INTN            MouseX;
  INTN            MouseY;
} GUI_INPUT_EVENT;

VOID
InputInit (
  IN UINTN  ScreenWidth,
  IN UINTN  ScreenHeight
  );

VOID
InputGetCursor (
  OUT INTN  *MouseX,
  OUT INTN  *MouseY
  );

VOID
InputWaitEvent (
  OUT GUI_INPUT_EVENT  *Event
  );

#endif
