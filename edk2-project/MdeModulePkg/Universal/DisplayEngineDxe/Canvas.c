/** @file
  Double-buffered 32-bit GOP framebuffer canvas implementation.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "Canvas.h"
#include "Theme.h"
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>

EFI_STATUS
CanvasInit (
  OUT GUI_CANVAS  *Canvas
  )
{
  EFI_STATUS  Status;

  ZeroMem (Canvas, sizeof (GUI_CANVAS));
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Canvas->Gop);
  if (EFI_ERROR (Status) || (Canvas->Gop == NULL) || (Canvas->Gop->Mode == NULL)) {
    return EFI_UNSUPPORTED;
  }

  Canvas->Width      = Canvas->Gop->Mode->Info->HorizontalResolution;
  Canvas->Height     = Canvas->Gop->Mode->Info->VerticalResolution;
  Canvas->BackBuffer = AllocateZeroPool (Canvas->Width * Canvas->Height * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (Canvas->BackBuffer == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  return EFI_SUCCESS;
}

VOID
CanvasFree (
  IN OUT GUI_CANVAS  *Canvas
  )
{
  if (Canvas->BackBuffer != NULL) {
    FreePool (Canvas->BackBuffer);
    Canvas->BackBuffer = NULL;
  }
}

VOID
CanvasClear (
  IN OUT GUI_CANVAS                     *Canvas,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  CanvasFillRect (Canvas, 0, 0, (INTN)Canvas->Width, (INTN)Canvas->Height, Color);
}

VOID
CanvasFillRect (
  IN OUT GUI_CANVAS                     *Canvas,
  IN     INTN                           X,
  IN     INTN                           Y,
  IN     INTN                           W,
  IN     INTN                           H,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN  X0, Y0, X1, Y1, Row, Col;

  if ((Canvas->BackBuffer == NULL) || (W <= 0) || (H <= 0)) {
    return;
  }

  X0 = (X < 0) ? 0 : X;
  Y0 = (Y < 0) ? 0 : Y;
  X1 = ((X + W) > (INTN)Canvas->Width)  ? (INTN)Canvas->Width  : (X + W);
  Y1 = ((Y + H) > (INTN)Canvas->Height) ? (INTN)Canvas->Height : (Y + H);

  for (Row = Y0; Row < Y1; Row++) {
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Line = Canvas->BackBuffer + ((UINTN)Row * Canvas->Width);
    for (Col = X0; Col < X1; Col++) {
      Line[Col] = Color;
    }
  }
}

VOID
CanvasFillRectAlpha (
  IN OUT GUI_CANVAS                     *Canvas,
  IN     INTN                           X,
  IN     INTN                           Y,
  IN     INTN                           W,
  IN     INTN                           H,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color,
  IN     UINT8                          Alpha
  )
{
  INTN   X0, Y0, X1, Y1, Row, Col;
  UINTN  InvAlpha = 255 - Alpha;

  if ((Canvas->BackBuffer == NULL) || (W <= 0) || (H <= 0)) {
    return;
  }

  X0 = (X < 0) ? 0 : X;
  Y0 = (Y < 0) ? 0 : Y;
  X1 = ((X + W) > (INTN)Canvas->Width)  ? (INTN)Canvas->Width  : (X + W);
  Y1 = ((Y + H) > (INTN)Canvas->Height) ? (INTN)Canvas->Height : (Y + H);

  for (Row = Y0; Row < Y1; Row++) {
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Line = Canvas->BackBuffer + ((UINTN)Row * Canvas->Width);
    for (Col = X0; Col < X1; Col++) {
      Line[Col].Red   = (UINT8)((Color.Red   * Alpha + Line[Col].Red   * InvAlpha) / 255);
      Line[Col].Green = (UINT8)((Color.Green * Alpha + Line[Col].Green * InvAlpha) / 255);
      Line[Col].Blue  = (UINT8)((Color.Blue  * Alpha + Line[Col].Blue  * InvAlpha) / 255);
    }
  }
}

VOID
CanvasDrawBorder (
  IN OUT GUI_CANVAS                     *Canvas,
  IN     INTN                           X,
  IN     INTN                           Y,
  IN     INTN                           W,
  IN     INTN                           H,
  IN     INTN                           Thickness,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  CanvasFillRect (Canvas, X, Y, W, Thickness, Color);
  CanvasFillRect (Canvas, X, Y + H - Thickness, W, Thickness, Color);
  CanvasFillRect (Canvas, X, Y, Thickness, H, Color);
  CanvasFillRect (Canvas, X + W - Thickness, Y, Thickness, H, Color);
}

VOID
CanvasDrawCursor (
  IN OUT GUI_CANVAS  *Canvas,
  IN     INTN        X,
  IN     INTN        Y
  )
{
  INTN  Row;

  for (Row = 0; Row < 16; Row++) {
    INTN  Span = (Row < 12) ? (Row + 1) : (16 - Row);
    CanvasFillRect (Canvas, X - 1, Y + Row, Span + 2, 1, COLOR_CURSOR_OUTLINE);
    CanvasFillRect (Canvas, X, Y + Row, Span, 1, COLOR_CURSOR_FILL);
  }
}

EFI_STATUS
CanvasPresent (
  IN GUI_CANVAS  *Canvas
  )
{
  if ((Canvas->Gop == NULL) || (Canvas->BackBuffer == NULL)) {
    return EFI_NOT_READY;
  }

  return Canvas->Gop->Blt (
                        Canvas->Gop,
                        Canvas->BackBuffer,
                        EfiBltBufferToVideo,
                        0,
                        0,
                        0,
                        0,
                        Canvas->Width,
                        Canvas->Height,
                        0
                        );
}
