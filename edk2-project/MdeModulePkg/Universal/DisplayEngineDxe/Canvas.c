/** @file
  Double-buffered 32-bit GOP framebuffer canvas implementation.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "Canvas.h"
#include "Theme.h"
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define CURSOR_BOX_X_PAD  2
#define CURSOR_BOX_W      24
#define CURSOR_BOX_H      24

STATIC EFI_GRAPHICS_OUTPUT_BLT_PIXEL  mCursorSaved[CURSOR_BOX_W * CURSOR_BOX_H];
STATIC BOOLEAN                        mCursorHasSaved = FALSE;
STATIC INTN                           mSavedBoxX      = 0;
STATIC INTN                           mSavedBoxY      = 0;

EFI_STATUS
CanvasInit (
  OUT GUI_CANVAS  *Canvas
  )
{
  EFI_STATUS  Status;
  UINTN       PixelCount;

  if (Canvas == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (Canvas, sizeof (GUI_CANVAS));
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Canvas->Gop);
  if (EFI_ERROR (Status) || (Canvas->Gop == NULL) ||
      (Canvas->Gop->Mode == NULL) || (Canvas->Gop->Mode->Info == NULL))
  {
    return EFI_UNSUPPORTED;
  }

  Canvas->Width  = Canvas->Gop->Mode->Info->HorizontalResolution;
  Canvas->Height = Canvas->Gop->Mode->Info->VerticalResolution;
  if ((Canvas->Width == 0) || (Canvas->Height == 0)) {
    Canvas->Gop = NULL;
    return EFI_UNSUPPORTED;
  }

  if (Canvas->Width > MAX_UINTN / Canvas->Height) {
    Canvas->Gop = NULL;
    return EFI_OUT_OF_RESOURCES;
  }

  PixelCount = Canvas->Width * Canvas->Height;
  if (PixelCount > MAX_UINTN / sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)) {
    Canvas->Gop = NULL;
    return EFI_OUT_OF_RESOURCES;
  }

  Canvas->BackBuffer = AllocateZeroPool (PixelCount * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (Canvas->BackBuffer == NULL) {
    Canvas->Gop    = NULL;
    Canvas->Width  = 0;
    Canvas->Height = 0;
    return EFI_OUT_OF_RESOURCES;
  }

  mCursorHasSaved = FALSE;
  mSavedBoxX      = 0;
  mSavedBoxY      = 0;
  return EFI_SUCCESS;
}

VOID
CanvasFree (
  IN OUT GUI_CANVAS  *Canvas
  )
{
  if (Canvas == NULL) {
    return;
  }

  if (Canvas->BackBuffer != NULL) {
    FreePool (Canvas->BackBuffer);
    Canvas->BackBuffer = NULL;
  }

  Canvas->Gop    = NULL;
  Canvas->Width  = 0;
  Canvas->Height = 0;
  mCursorHasSaved = FALSE;
  mSavedBoxX      = 0;
  mSavedBoxY      = 0;
}

VOID
CanvasClear (
  IN OUT GUI_CANVAS                     *Canvas,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  if ((Canvas == NULL) || (Canvas->BackBuffer == NULL)) {
    return;
  }

  mCursorHasSaved = FALSE;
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

  if ((Canvas == NULL) || (Canvas->BackBuffer == NULL) || (W <= 0) || (H <= 0)) {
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

  if ((Canvas == NULL) || (Canvas->BackBuffer == NULL) || (W <= 0) || (H <= 0)) {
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
CanvasDrawToggleSwitch (
  IN OUT GUI_CANVAS  *Canvas,
  IN     INTN        X,
  IN     INTN        Y,
  IN     INTN        W,
  IN     INTN        H,
  IN     BOOLEAN     Checked
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  TrackCol;
  INTN                           KnobSize;
  INTN                           KnobX;
  INTN                           KnobY;

  TrackCol = Checked ? COLOR_ACCENT : COLOR_BG_ROW_HOVER;
  CanvasFillRect (Canvas, X + 2, Y, W - 4, H, TrackCol);
  CanvasFillRect (Canvas, X, Y + 2, W, H - 4, TrackCol);

  if (!Checked) {
    CanvasDrawBorder (Canvas, X + 1, Y + 1, W - 2, H - 2, 1, COLOR_BORDER);
  }

  KnobSize = H - 6;
  KnobY    = Y + 3;
  KnobX    = Checked ? (X + W - KnobSize - 4) : (X + 4);
  CanvasFillRect (Canvas, KnobX, KnobY, KnobSize, KnobSize, COLOR_TEXT_PRIMARY);
}

STATIC
VOID
SaveCursorBox (
  IN GUI_CANVAS  *Canvas,
  IN INTN        BoxX,
  IN INTN        BoxY
  )
{
  INTN  Row;
  INTN  Col;

  if ((Canvas == NULL) || (Canvas->BackBuffer == NULL)) {
    return;
  }

  for (Row = 0; Row < CURSOR_BOX_H; Row++) {
    INTN  Py = BoxY + Row;
    for (Col = 0; Col < CURSOR_BOX_W; Col++) {
      INTN  Px = BoxX + Col;
      if ((Px >= 0) && (Px < (INTN)Canvas->Width) && (Py >= 0) && (Py < (INTN)Canvas->Height)) {
        mCursorSaved[Row * CURSOR_BOX_W + Col] = Canvas->BackBuffer[(UINTN)Py * Canvas->Width + (UINTN)Px];
      }
    }
  }

  mSavedBoxX      = BoxX;
  mSavedBoxY      = BoxY;
  mCursorHasSaved = TRUE;
}

STATIC
VOID
RestoreCursorBox (
  IN OUT GUI_CANVAS  *Canvas
  )
{
  INTN  Row;
  INTN  Col;

  if (!mCursorHasSaved || (Canvas == NULL) || (Canvas->BackBuffer == NULL)) {
    return;
  }

  for (Row = 0; Row < CURSOR_BOX_H; Row++) {
    INTN  Py = mSavedBoxY + Row;
    if ((Py < 0) || (Py >= (INTN)Canvas->Height)) {
      continue;
    }

    for (Col = 0; Col < CURSOR_BOX_W; Col++) {
      INTN  Px = mSavedBoxX + Col;
      if ((Px >= 0) && (Px < (INTN)Canvas->Width)) {
        Canvas->BackBuffer[(UINTN)Py * Canvas->Width + (UINTN)Px] = mCursorSaved[Row * CURSOR_BOX_W + Col];
      }
    }
  }

  mCursorHasSaved = FALSE;
}

VOID
CanvasResetCursor (
  VOID
  )
{
  mCursorHasSaved = FALSE;
}

VOID
CanvasRestoreCursor (
  IN OUT GUI_CANVAS  *Canvas
  )
{
  RestoreCursorBox (Canvas);
}

VOID
CanvasClearCursor (
  IN OUT GUI_CANVAS  *Canvas
  )
{
  INTN  OldBoxX;
  INTN  OldBoxY;

  if ((Canvas == NULL) || !mCursorHasSaved) {
    return;
  }

  OldBoxX = mSavedBoxX;
  OldBoxY = mSavedBoxY;
  RestoreCursorBox (Canvas);
  CanvasPresentRect (Canvas, OldBoxX, OldBoxY, CURSOR_BOX_W, CURSOR_BOX_H);
}

VOID
CanvasDrawCursor (
  IN OUT GUI_CANVAS  *Canvas,
  IN     INTN        X,
  IN     INTN        Y
  )
{
  INTN  Row;

  if ((Canvas == NULL) || (Canvas->BackBuffer == NULL)) {
    return;
  }

  if (mCursorHasSaved) {
    RestoreCursorBox (Canvas);
  }

  SaveCursorBox (Canvas, X - CURSOR_BOX_X_PAD, Y - 1);
  for (Row = 0; Row < 16; Row++) {
    INTN  Span = (Row < 12) ? (Row + 1) : (16 - Row);
    CanvasFillRect (Canvas, X - 1, Y + Row, Span + 2, 1, COLOR_CURSOR_OUTLINE);
    CanvasFillRect (Canvas, X, Y + Row, Span, 1, COLOR_CURSOR_FILL);
  }
}

VOID
CanvasDrawCursorFast (
  IN OUT GUI_CANVAS  *Canvas,
  IN     INTN        X,
  IN     INTN        Y
  )
{
  INTN  OldX;
  INTN  OldY;
  INTN  NewBoxX;
  INTN  NewBoxY;
  INTN  DiffX;
  INTN  DiffY;
  INTN  MinX;
  INTN  MinY;
  INTN  MaxX;
  INTN  MaxY;

  OldX    = mSavedBoxX;
  OldY    = mSavedBoxY;
  NewBoxX = X - CURSOR_BOX_X_PAD;
  NewBoxY = Y - 1;

  if (mCursorHasSaved) {
    RestoreCursorBox (Canvas);

    DiffX = (NewBoxX > OldX) ? (NewBoxX - OldX) : (OldX - NewBoxX);
    DiffY = (NewBoxY > OldY) ? (NewBoxY - OldY) : (OldY - NewBoxY);

    if ((DiffX < 96) && (DiffY < 96)) {
      MinX = (OldX < NewBoxX) ? OldX : NewBoxX;
      MinY = (OldY < NewBoxY) ? OldY : NewBoxY;
      MaxX = ((OldX > NewBoxX) ? OldX : NewBoxX) + CURSOR_BOX_W;
      MaxY = ((OldY > NewBoxY) ? OldY : NewBoxY) + CURSOR_BOX_H;

      CanvasDrawCursor (Canvas, X, Y);
      CanvasPresentRect (Canvas, MinX, MinY, MaxX - MinX, MaxY - MinY);
      return;
    }

    CanvasPresentRect (Canvas, OldX, OldY, CURSOR_BOX_W, CURSOR_BOX_H);
  }

  CanvasDrawCursor (Canvas, X, Y);
  CanvasPresentRect (Canvas, NewBoxX, NewBoxY, CURSOR_BOX_W, CURSOR_BOX_H);
}

EFI_STATUS
CanvasPresent (
  IN GUI_CANVAS  *Canvas
  )
{
  if ((Canvas == NULL) || (Canvas->Gop == NULL) || (Canvas->BackBuffer == NULL) ||
      (Canvas->Width == 0) || (Canvas->Height == 0))
  {
    return EFI_NOT_READY;
  }

  return CanvasPresentRect (Canvas, 0, 0, (INTN)Canvas->Width, (INTN)Canvas->Height);
}

EFI_STATUS
CanvasPresentCursor (
  IN GUI_CANVAS  *Canvas
  )
{
  if ((Canvas == NULL) || !mCursorHasSaved) {
    return EFI_NOT_READY;
  }

  return CanvasPresentRect (Canvas, mSavedBoxX, mSavedBoxY, CURSOR_BOX_W, CURSOR_BOX_H);
}

EFI_STATUS
CanvasPresentRect (
  IN GUI_CANVAS  *Canvas,
  IN INTN        X,
  IN INTN        Y,
  IN INTN        W,
  IN INTN        H
  )
{
  INTN   X0;
  INTN   Y0;
  INTN   X1;
  INTN   Y1;
  INTN   LimitW;
  INTN   LimitH;
  UINTN  PresentWidth;
  UINTN  PresentHeight;

  if ((Canvas == NULL) || (Canvas->Gop == NULL) || (Canvas->BackBuffer == NULL) ||
      (Canvas->Gop->Mode == NULL) || (Canvas->Gop->Mode->Info == NULL))
  {
    return EFI_NOT_READY;
  }

  LimitW = (INTN)Canvas->Width;
  LimitH = (INTN)Canvas->Height;
  if ((INTN)Canvas->Gop->Mode->Info->HorizontalResolution < LimitW) {
    LimitW = (INTN)Canvas->Gop->Mode->Info->HorizontalResolution;
  }
  if ((INTN)Canvas->Gop->Mode->Info->VerticalResolution < LimitH) {
    LimitH = (INTN)Canvas->Gop->Mode->Info->VerticalResolution;
  }
  if ((LimitW <= 0) || (LimitH <= 0)) {
    return EFI_SUCCESS;
  }

  X0 = (X < 0) ? 0 : X;
  Y0 = (Y < 0) ? 0 : Y;
  X1 = ((X + W) > LimitW) ? LimitW : (X + W);
  Y1 = ((Y + H) > LimitH) ? LimitH : (Y + H);

  if ((X1 <= X0) || (Y1 <= Y0)) {
    return EFI_SUCCESS;
  }

  PresentWidth  = (UINTN)(X1 - X0);
  PresentHeight = (UINTN)(Y1 - Y0);

  return Canvas->Gop->Blt (
                        Canvas->Gop,
                        Canvas->BackBuffer,
                        EfiBltBufferToVideo,
                        (UINTN)X0,
                        (UINTN)Y0,
                        (UINTN)X0,
                        (UINTN)Y0,
                        PresentWidth,
                        PresentHeight,
                        Canvas->Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
                        );
}

#pragma pack(1)
typedef struct {
  UINT16    Type;
  UINT32    Size;
  UINT16    Reserved1;
  UINT16    Reserved2;
  UINT32    OffBits;
} GUI_BMP_FILE_HEADER;

typedef struct {
  UINT32    Size;
  INT32     Width;
  INT32     Height;
  UINT16    Planes;
  UINT16    BitCount;
  UINT32    Compression;
  UINT32    SizeImage;
  INT32     XPelsPerMeter;
  INT32     YPelsPerMeter;
  UINT32    ClrUsed;
  UINT32    ClrImportant;
} GUI_BMP_INFO_HEADER;
#pragma pack()

STATIC
BOOLEAN
IsUsbOrRemovableVolume (
  IN EFI_HANDLE  Handle
  )
{
  EFI_BLOCK_IO_PROTOCOL     *BlockIo;
  EFI_DEVICE_PATH_PROTOCOL  *Node;
  UINT16                    NodeLen;

  BlockIo = NULL;
  if (!EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo)) &&
      (BlockIo != NULL) && (BlockIo->Media != NULL) && BlockIo->Media->RemovableMedia)
  {
    return TRUE;
  }

  Node = NULL;
  if (EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiDevicePathProtocolGuid, (VOID **)&Node)) || (Node == NULL)) {
    return FALSE;
  }

  while (Node->Type != END_DEVICE_PATH_TYPE) {
    NodeLen = (UINT16)(Node->Length[0] | ((UINT16)Node->Length[1] << 8));
    if (NodeLen < sizeof (EFI_DEVICE_PATH_PROTOCOL)) {
      break;
    }

    if ((Node->Type == MESSAGING_DEVICE_PATH) &&
        ((Node->SubType == MSG_USB_DP) || (Node->SubType == MSG_USB_CLASS_DP) || (Node->SubType == MSG_USB_WWID_DP)))
    {
      return TRUE;
    }

    Node = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)Node + NodeLen);
  }

  return FALSE;
}

STATIC
EFI_STATUS
WriteAll (
  IN EFI_FILE_PROTOCOL  *File,
  IN CONST VOID         *Buffer,
  IN UINTN              Size
  )
{
  EFI_STATUS  Status;
  UINTN       Written;

  if (Size == 0) {
    return EFI_SUCCESS;
  }

  Written = Size;
  Status  = File->Write (File, &Written, (VOID *)Buffer);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (Written != Size) {
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
WriteScreenshotBmp (
  IN GUI_CANVAS         *Canvas,
  IN EFI_FILE_PROTOCOL  *File
  )
{
  GUI_BMP_FILE_HEADER  FileHeader;
  GUI_BMP_INFO_HEADER  InfoHeader;
  EFI_STATUS           Status;
  UINT64               RowSize64;
  UINT64               ImageSize64;
  UINTN                RowSize;
  UINTN                RowsPerChunk;
  UINTN                RowBase;
  UINTN                RowCount;
  UINTN                Row;
  UINTN                Col;
  UINT8                *RowBuffer;

  if ((Canvas == NULL) || (Canvas->BackBuffer == NULL) || (File == NULL) ||
      (Canvas->Width == 0) || (Canvas->Height == 0) ||
      (Canvas->Width > 0x7FFFFFFF) || (Canvas->Height > 0x7FFFFFFF))
  {
    return EFI_INVALID_PARAMETER;
  }

  RowSize64 = (((UINT64)Canvas->Width * 3) + 3) & ~((UINT64)3);
  if ((RowSize64 == 0) || (RowSize64 > MAX_UINT32) ||
      (Canvas->Height > (MAX_UINT32 - sizeof (GUI_BMP_FILE_HEADER) - sizeof (GUI_BMP_INFO_HEADER)) / RowSize64))
  {
    return EFI_OUT_OF_RESOURCES;
  }

  ImageSize64 = RowSize64 * Canvas->Height;
  RowSize     = (UINTN)RowSize64;

  ZeroMem (&FileHeader, sizeof (FileHeader));
  ZeroMem (&InfoHeader, sizeof (InfoHeader));
  FileHeader.Type      = 0x4D42;
  FileHeader.Size      = (UINT32)(sizeof (FileHeader) + sizeof (InfoHeader) + ImageSize64);
  FileHeader.OffBits   = (UINT32)(sizeof (FileHeader) + sizeof (InfoHeader));
  InfoHeader.Size      = sizeof (InfoHeader);
  InfoHeader.Width     = (INT32)Canvas->Width;
  InfoHeader.Height    = (INT32)Canvas->Height;
  InfoHeader.Planes    = 1;
  InfoHeader.BitCount  = 24;
  InfoHeader.SizeImage = (UINT32)ImageSize64;

  Status = WriteAll (File, &FileHeader, sizeof (FileHeader));
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = WriteAll (File, &InfoHeader, sizeof (InfoHeader));
  if (EFI_ERROR (Status)) {
    return Status;
  }

  RowsPerChunk = 262144 / RowSize;
  if (RowsPerChunk < 1) {
    RowsPerChunk = 1;
  }
  if (RowsPerChunk > Canvas->Height) {
    RowsPerChunk = Canvas->Height;
  }
  if ((RowsPerChunk > MAX_UINTN / RowSize) ||
      (RowSize * RowsPerChunk > MAX_UINTN))
  {
    return EFI_OUT_OF_RESOURCES;
  }

  RowBuffer = AllocateZeroPool (RowSize * RowsPerChunk);
  if (RowBuffer == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = EFI_SUCCESS;
  for (RowBase = 0; RowBase < Canvas->Height; RowBase += RowsPerChunk) {
    RowCount = Canvas->Height - RowBase;
    if (RowCount > RowsPerChunk) {
      RowCount = RowsPerChunk;
    }

    for (Row = 0; Row < RowCount; Row++) {
      UINTN                          SrcY = Canvas->Height - 1 - (RowBase + Row);
      UINT8                          *Dst = RowBuffer + (Row * RowSize);
      EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *Src = Canvas->BackBuffer + (SrcY * Canvas->Width);

      for (Col = 0; Col < Canvas->Width; Col++) {
        Dst[(Col * 3) + 0] = Src[Col].Blue;
        Dst[(Col * 3) + 1] = Src[Col].Green;
        Dst[(Col * 3) + 2] = Src[Col].Red;
      }
    }

    Status = WriteAll (File, RowBuffer, RowSize * RowCount);
    if (EFI_ERROR (Status)) {
      break;
    }
  }

  FreePool (RowBuffer);
  return Status;
}

STATIC
EFI_STATUS
TrySaveScreenshotToVolume (
  IN  EFI_HANDLE  Handle,
  IN  GUI_CANVAS  *Canvas,
  OUT CHAR16      *FileName,
  IN  UINTN       FileNameChars
  )
{
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Sfs;
  EFI_BLOCK_IO_PROTOCOL            *BlockIo;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  EFI_FILE_PROTOCOL                *Test;
  EFI_STATUS                       Status;
  CHAR16                           Candidate[32];
  UINTN                            Index;
  BOOLEAN                          Found;
  BOOLEAN                          Created;

  Sfs     = NULL;
  BlockIo = NULL;
  Root    = NULL;
  File    = NULL;
  Status  = gBS->HandleProtocol (Handle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Sfs);
  if (EFI_ERROR (Status) || (Sfs == NULL)) {
    return EFI_UNSUPPORTED;
  }

  if (!EFI_ERROR (gBS->HandleProtocol (Handle, &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo)) &&
      (BlockIo != NULL) && (BlockIo->Media != NULL))
  {
    if (!BlockIo->Media->MediaPresent) {
      return EFI_NO_MEDIA;
    }
    if (BlockIo->Media->ReadOnly) {
      return EFI_WRITE_PROTECTED;
    }
  }

  Status = Sfs->OpenVolume (Sfs, &Root);
  if (EFI_ERROR (Status) || (Root == NULL)) {
    return Status;
  }

  Found = FALSE;
  Index = 1;
  for ( ; Index <= 9999; Index++) {
    Test = NULL;
    UnicodeSPrint (Candidate, sizeof (Candidate), L"uefi-%03u.bmp", (UINT32)Index);
    Status = Root->Open (Root, &Test, Candidate, EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR (Status)) {
      if (Test != NULL) {
        Test->Close (Test);
      }
      continue;
    }
    if (Status == EFI_NOT_FOUND) {
      Found = TRUE;
      break;
    }
    break;
  }

  if (!Found) {
    Root->Close (Root);
    return (Index > 9999) ? EFI_OUT_OF_RESOURCES : Status;
  }

  File    = NULL;
  Created = FALSE;
  Status  = Root->Open (
                     Root,
                     &File,
                     Candidate,
                     EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE,
                     EFI_FILE_ARCHIVE
                     );
  if (EFI_ERROR (Status) || (File == NULL)) {
    Root->Close (Root);
    return EFI_ERROR (Status) ? Status : EFI_DEVICE_ERROR;
  }
  Created = TRUE;

  Status = WriteScreenshotBmp (Canvas, File);
  if (!EFI_ERROR (Status)) {
    Status = File->Flush (File);
  }
  if (EFI_ERROR (Status)) {
    if (Created) {
      File->Delete (File);
    }
    Root->Close (Root);
    return Status;
  }

  Status = File->Close (File);
  Root->Close (Root);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((FileName != NULL) && (FileNameChars > 0)) {
    UnicodeSPrint (FileName, FileNameChars * sizeof (CHAR16), L"%s", Candidate);
  }

  return EFI_SUCCESS;
}

EFI_STATUS
CanvasSaveScreenshot (
  IN OUT GUI_CANVAS  *Canvas,
  OUT CHAR16         *FileName,
  IN UINTN           FileNameChars
  )
{
  EFI_STATUS  Status;
  EFI_STATUS  LastStatus;
  EFI_HANDLE  *Handles;
  UINTN       HandleCount;
  UINTN       Pass;
  UINTN       Idx;

  if ((Canvas == NULL) || (Canvas->BackBuffer == NULL) ||
      (Canvas->Width == 0) || (Canvas->Height == 0))
  {
    return EFI_INVALID_PARAMETER;
  }
  if ((FileName != NULL) && (FileNameChars > 0)) {
    FileName[0] = L'\0';
  }

  Handles      = NULL;
  HandleCount  = 0;
  LastStatus   = EFI_NOT_FOUND;
  Status       = gBS->LocateHandleBuffer (
                        ByProtocol,
                        &gEfiSimpleFileSystemProtocolGuid,
                        NULL,
                        &HandleCount,
                        &Handles
                        );
  if (EFI_ERROR (Status) || (Handles == NULL)) {
    return EFI_NOT_FOUND;
  }

  for (Pass = 0; Pass < 2; Pass++) {
    for (Idx = 0; Idx < HandleCount; Idx++) {
      BOOLEAN  Preferred = IsUsbOrRemovableVolume (Handles[Idx]);
      if ((Pass == 0) != Preferred) {
        continue;
      }

      Status = TrySaveScreenshotToVolume (Handles[Idx], Canvas, FileName, FileNameChars);
      if (!EFI_ERROR (Status)) {
        FreePool (Handles);
        return EFI_SUCCESS;
      }
      LastStatus = Status;
    }
  }

  FreePool (Handles);
  return EFI_ERROR (LastStatus) ? LastStatus : EFI_NOT_FOUND;
}
