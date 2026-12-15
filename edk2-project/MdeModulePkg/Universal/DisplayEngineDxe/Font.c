/** @file
  Scalable HII glyph renderer (swappable for a baked anti-aliased atlas).

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "Font.h"
#include <Protocol/HiiFont.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>

STATIC EFI_HII_FONT_PROTOCOL  *mHiiFont = NULL;

EFI_STATUS
FontInit (
  VOID
  )
{
  if (mHiiFont != NULL) {
    return EFI_SUCCESS;
  }

  return gBS->LocateProtocol (&gEfiHiiFontProtocolGuid, NULL, (VOID **)&mHiiFont);
}

STATIC
INTN
FontDrawChar (
  IN OUT GUI_CANVAS                     *Canvas,
  IN     INTN                           X,
  IN     INTN                           Y,
  IN     CHAR16                         Ch,
  IN     INTN                           Scale,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  EFI_STATUS        Status;
  EFI_IMAGE_OUTPUT  *Blt;
  UINTN             Baseline;
  UINTN             Row, Col;
  INTN              Advance;

  if (mHiiFont == NULL) {
    return 8 * Scale;
  }

  Blt    = NULL;
  Status = mHiiFont->GetGlyph (mHiiFont, Ch, NULL, &Blt, &Baseline);
  if (EFI_ERROR (Status) || (Blt == NULL)) {
    return 8 * Scale;
  }

  Advance = (INTN)Blt->Width * Scale;
  if (Blt->Image.Bitmap != NULL) {
    for (Row = 0; Row < Blt->Height; Row++) {
      for (Col = 0; Col < Blt->Width; Col++) {
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Px = Blt->Image.Bitmap[Row * Blt->Width + Col];
        if ((Px.Red != 0) || (Px.Green != 0) || (Px.Blue != 0)) {
          CanvasFillRect (Canvas, X + (INTN)Col * Scale, Y + (INTN)Row * Scale, Scale, Scale, Color);
        }
      }
    }

    FreePool (Blt->Image.Bitmap);
  }

  FreePool (Blt);
  return Advance;
}

VOID
FontDrawString (
  IN OUT GUI_CANVAS                     *Canvas,
  IN     INTN                           X,
  IN     INTN                           Y,
  IN     CONST CHAR16                   *Str,
  IN     INTN                           Scale,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN  CurX = X;

  if ((Str == NULL) || (Scale <= 0)) {
    return;
  }

  while (*Str != L'\0') {
    if (*Str == L'\n') {
      CurX = X;
      Y   += 19 * Scale + 4;
    } else if (*Str != L'\r') {
      CurX += FontDrawChar (Canvas, CurX, Y, *Str, Scale, Color);
    }

    Str++;
  }
}

VOID
FontDrawStringWrapped (
  IN OUT GUI_CANVAS                     *Canvas,
  IN     INTN                           X,
  IN     INTN                           Y,
  IN     INTN                           MaxWidth,
  IN     CONST CHAR16                   *Str,
  IN     INTN                           Scale,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  INTN  CurX  = X;
  INTN  CurY  = Y;
  INTN  StepY = 19 * Scale + 6;

  if ((Str == NULL) || (Scale <= 0) || (MaxWidth <= 0)) {
    return;
  }

  while (*Str != L'\0') {
    if (*Str == L'\n') {
      CurX  = X;
      CurY += StepY;
    } else if (*Str != L'\r') {
      if ((CurX + 8 * Scale) > (X + MaxWidth)) {
        CurX  = X;
        CurY += StepY;
      }

      CurX += FontDrawChar (Canvas, CurX, CurY, *Str, Scale, Color);
    }

    Str++;
  }
}
