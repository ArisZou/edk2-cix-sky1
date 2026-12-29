/** @file
  LCD Graphics Output Protocol DXE Driver for CIX Sky1 ARM64 SoC.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DisplayLib.h>
#include <Library/HwHarvestLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/DevicePath.h>
#include <Protocol/CrtcProtocol.h>
#include <Protocol/ConnectorProtocol.h>
#include <Protocol/ConfigParamsManageProtocol.h>
#include <Protocol/PlatformConfigParamsManageProtocol.h>

#define LCD_INSTANCE_SIGNATURE  SIGNATURE_32 ('l', 'c', 'd', '0')

#define LCD_INSTANCE_FROM_GOP_THIS(a) \
  CR (a, LCD_INSTANCE, Gop, LCD_INSTANCE_SIGNATURE)

#define DRM_MODE_FLAG_PHSYNC  (1U << 0)
#define DRM_MODE_FLAG_NHSYNC  (1U << 1)
#define DRM_MODE_FLAG_PVSYNC  (1U << 2)
#define DRM_MODE_FLAG_NVSYNC  (1U << 3)

typedef enum {
  LCD_BITS_PER_PIXEL_1 = 0,
  LCD_BITS_PER_PIXEL_2,
  LCD_BITS_PER_PIXEL_4,
  LCD_BITS_PER_PIXEL_8,
  LCD_BITS_PER_PIXEL_16_555,
  LCD_BITS_PER_PIXEL_24,
  LCD_BITS_PER_PIXEL_16_565,
  LCD_BITS_PER_PIXEL_12_444
} LCD_BPP;

typedef struct {
  UINT16    Resolution;
  UINT16    Sync;
  UINT16    BackPorch;
  UINT16    FrontPorch;
} SCAN_TIMINGS;

typedef struct {
  UINT32          OscFreq;
  SCAN_TIMINGS    Horizontal;
  SCAN_TIMINGS    Vertical;
  UINT32          HSyncPol;
  UINT32          VSyncPol;
  UINT32          Reserved[2];
} DISPLAY_MODE;

STATIC_ASSERT (sizeof (DISPLAY_MODE) == 0x24, "DISPLAY_MODE must be 36 bytes");

typedef struct {
  VENDOR_DEVICE_PATH          Guid;
  EFI_DEVICE_PATH_PROTOCOL    End;
} LCD_GRAPHICS_DEVICE_PATH;

typedef struct {
  UINT32                                  Signature;
  EFI_HANDLE                              Handle;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION    ModeInfo;
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE       Mode;
  EFI_GRAPHICS_OUTPUT_PROTOCOL            Gop;
  LCD_GRAPHICS_DEVICE_PATH                DevicePath;
  EFI_EVENT                               ExitBootServicesEvent;
} LCD_INSTANCE;

STATIC CONST DISPLAY_MODE  mDisplayModes[] = {
  {
    148500000,               // 148.5 MHz pixel clock (Hz)
    { 1920, 32, 200, 48 },   // H: 1920, 1968, 2000, 2200
    { 1080,  5,  37,  3 },   // V: 1080, 1083, 1088, 1125
    0,                       // HSyncPol (0 -> NHSYNC)
    0,                       // VSyncPol (0 -> NVSYNC)
    { 0, 0 }
  }
};

#define LCD_MAX_MODE  (sizeof (mDisplayModes) / sizeof (mDisplayModes[0]))

STATIC BOOLEAN     mDisplayInitialized = FALSE;
STATIC LIST_ENTRY  mDisplayStateList;

STATIC
EFI_STATUS
EFIAPI
LcdGraphicsQueryMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL          *This,
  IN  UINT32                                ModeNumber,
  OUT UINTN                                 *SizeOfInfo,
  OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  **Info
  );

STATIC
EFI_STATUS
EFIAPI
LcdGraphicsSetMode (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *This,
  IN UINT32                        ModeNumber
  );

STATIC
EFI_STATUS
EFIAPI
LcdGraphicsBlt (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL       *This,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL      *BltBuffer   OPTIONAL,
  IN EFI_GRAPHICS_OUTPUT_BLT_OPERATION  BltOperation,
  IN UINTN                              SourceX,
  IN UINTN                              SourceY,
  IN UINTN                              DestinationX,
  IN UINTN                              DestinationY,
  IN UINTN                              Width,
  IN UINTN                              Height,
  IN UINTN                              Delta        OPTIONAL
  );

STATIC LCD_INSTANCE  mLcdTemplate = {
  LCD_INSTANCE_SIGNATURE,
  NULL, // Handle
  {     // ModeInfo
    0,
    0,
    0,
    PixelBlueGreenRedReserved8BitPerColor,
    { 0, 0, 0, 0 },
    0
  },
  {     // Mode
    0,
    0,
    NULL,
    0,
    0,
    0
  },
  {     // Gop
    LcdGraphicsQueryMode,
    LcdGraphicsSetMode,
    LcdGraphicsBlt,
    NULL
  },
  {     // DevicePath
    {
      {
        HARDWARE_DEVICE_PATH,
        HW_VENDOR_DP,
        {
          (UINT8)(sizeof (VENDOR_DEVICE_PATH)),
          (UINT8)((sizeof (VENDOR_DEVICE_PATH)) >> 8)
        }
      },
      // FILE_GUID: 70cb8a73-5b96-32b9-8f78-f6248a92f3fe
      { 0x70cb8a73, 0x5b96, 0x32b9, { 0x8f, 0x78, 0xf6, 0x24, 0x8a, 0x92, 0xf3, 0xfe } }
    },
    {
      END_DEVICE_PATH_TYPE,
      END_ENTIRE_DEVICE_PATH_SUBTYPE,
      {
        sizeof (EFI_DEVICE_PATH_PROTOCOL),
        0
      }
    }
  },
  NULL  // ExitBootServicesEvent
};

/**
  Return bytes per pixel for the requested LCD_BPP format.
**/
STATIC
EFI_STATUS
GetBytesPerPixel (
  IN  LCD_BPP  Bpp,
  OUT UINTN    *BytesPerPixel
  )
{
  switch (Bpp) {
    case LCD_BITS_PER_PIXEL_24:
      *BytesPerPixel = 4;
      return EFI_SUCCESS;
    case LCD_BITS_PER_PIXEL_16_565:
    case LCD_BITS_PER_PIXEL_16_555:
    case LCD_BITS_PER_PIXEL_12_444:
      *BytesPerPixel = 2;
      return EFI_SUCCESS;
    default:
      return EFI_INVALID_PARAMETER;
  }
}

/**
  Return LCD_BPP for the given GOP mode number.
**/
STATIC
EFI_STATUS
LcdPlatformGetBpp (
  IN  UINT32   ModeNumber,
  OUT LCD_BPP  *Bpp
  )
{
  if (ModeNumber >= LCD_MAX_MODE) {
    return EFI_INVALID_PARAMETER;
  }

  *Bpp = LCD_BITS_PER_PIXEL_24;
  return EFI_SUCCESS;
}

/**
  Initialize display hardware and populate CRTC/Connector modes.
**/
STATIC
EFI_STATUS
InitializeDisplay (
  IN LCD_INSTANCE  *Instance
  )
{
  EFI_STATUS          Status;
  EFI_PHYSICAL_ADDRESS  VramBaseAddress;
  UINTN               VramSize;
  LIST_ENTRY          *Node;
  DISPLAY_STATE       *DisplayState;
  CONST DISPLAY_MODE  *Mode;
  DRM_DISPLAY_MODE    *DrmMode;
  CIX_CRTC_PROTOCOL   *Crtc;
  CIX_CONNECTOR_PROTOCOL *Connector;

  Status          = EFI_SUCCESS;
  VramBaseAddress = FixedPcdGet64 (PcdArmLcdDdrFrameBufferBase);
  VramSize        = FixedPcdGet32 (PcdArmLcdDdrFrameBufferSize);

  ZeroMem ((VOID *)(UINTN)VramBaseAddress, VramSize);

  Instance->Gop.Mode->SizeOfInfo      = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  Instance->Gop.Mode->FrameBufferBase = VramBaseAddress;

  for (Node = GetFirstNode (&mDisplayStateList);
       !IsNull (&mDisplayStateList, Node);
       Node = GetNextNode (&mDisplayStateList, Node))
  {
    DisplayState = (DISPLAY_STATE *)Node;
    if (!DisplayState->IsEnable) {
      continue;
    }

    Connector = DisplayState->ConnState.Connector;
    Crtc      = DisplayState->CrtcState.Crtc;

    if ((Connector != NULL) && (Connector->Init != NULL)) {
      Status = Connector->Init (Connector, DisplayState);
    }

    Mode    = &mDisplayModes[DisplayState->ModeNumber];
    DrmMode = &DisplayState->ConnState.Mode;

    DrmMode->Clock      = Mode->OscFreq / 1000;
    DrmMode->HDisplay   = Mode->Horizontal.Resolution;
    DrmMode->HSyncStart = DrmMode->HDisplay + Mode->Horizontal.FrontPorch;
    DrmMode->HSyncEnd   = DrmMode->HSyncStart + Mode->Horizontal.Sync;
    DrmMode->HTotal     = DrmMode->HSyncEnd + Mode->Horizontal.BackPorch;

    DrmMode->VDisplay   = Mode->Vertical.Resolution;
    DrmMode->VSyncStart = DrmMode->VDisplay + Mode->Vertical.FrontPorch;
    DrmMode->VSyncEnd   = DrmMode->VSyncStart + Mode->Vertical.Sync;
    DrmMode->VTotal     = DrmMode->VSyncEnd + Mode->Vertical.BackPorch;

    DrmMode->VScan      = 0;
    DrmMode->Flags      = ((Mode->HSyncPol != 0) ? DRM_MODE_FLAG_PHSYNC : DRM_MODE_FLAG_NHSYNC) |
                          ((Mode->VSyncPol != 0) ? DRM_MODE_FLAG_PVSYNC : DRM_MODE_FLAG_NVSYNC);

    DEBUG ((
      DEBUG_INIT | DEBUG_INFO,
      "[INIT]detailed mode clock %u kHz, flags[%x]\n"
      "          H: %04d %04d %04d %04d\n"
      "          V: %04d %04d %04d %04d\n"
      "      bus_format: %x\n",
      DrmMode->Clock,
      DrmMode->Flags,
      DrmMode->HDisplay,
      DrmMode->HSyncStart,
      DrmMode->HSyncEnd,
      DrmMode->HTotal,
      DrmMode->VDisplay,
      DrmMode->VSyncStart,
      DrmMode->VSyncEnd,
      DrmMode->VTotal,
      DisplayState->ConnState.BusFormat
      ));

    DisplayState->CrtcState.Format     = 0;
    DisplayState->CrtcState.FbPitch    = 0;
    DisplayState->CrtcState.XVirtual   = DrmMode->HDisplay & 0x07FFFFFFU;
    DisplayState->CrtcState.SrcX       = 0;
    DisplayState->CrtcState.SrcY       = 0;
    DisplayState->CrtcState.SrcW       = DrmMode->HDisplay;
    DisplayState->CrtcState.SrcH       = DrmMode->VDisplay;
    DisplayState->CrtcState.CrtcX      = 0;
    DisplayState->CrtcState.CrtcY      = 0;
    DisplayState->CrtcState.CrtcW      = DrmMode->HDisplay;
    DisplayState->CrtcState.CrtcH      = DrmMode->VDisplay;
    DisplayState->CrtcState.DmaAddress = VramBaseAddress;

    if ((Crtc != NULL) && (Crtc->Init != NULL)) {
      Status = Crtc->Init (Crtc, DisplayState);
      if (EFI_ERROR (Status)) {
        return Status;
      }
    }
  }

  mDisplayInitialized = TRUE;
  return Status;
}

/**
  GOP QueryMode implementation.
**/
STATIC
EFI_STATUS
EFIAPI
LcdGraphicsQueryMode (
  IN  EFI_GRAPHICS_OUTPUT_PROTOCOL          *This,
  IN  UINT32                                ModeNumber,
  OUT UINTN                                 *SizeOfInfo,
  OUT EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  **Info
  )
{
  EFI_STATUS    Status;
  LCD_INSTANCE  *Instance;

  Instance = LCD_INSTANCE_FROM_GOP_THIS (This);

  if (!mDisplayInitialized) {
    Status = InitializeDisplay (Instance);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  if ((This == NULL) || (Info == NULL) || (SizeOfInfo == NULL) ||
      (ModeNumber >= This->Mode->MaxMode))
  {
    DEBUG ((DEBUG_ERROR, "LcdGraphicsQueryMode: ERROR - For mode number %d : Invalid Parameter.\n", ModeNumber));
    return EFI_INVALID_PARAMETER;
  }

  *Info = AllocatePool (sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION));
  if (*Info == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  *SizeOfInfo                   = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  (*Info)->Version              = 0;
  (*Info)->HorizontalResolution = mDisplayModes[ModeNumber].Horizontal.Resolution;
  (*Info)->VerticalResolution   = mDisplayModes[ModeNumber].Vertical.Resolution;
  (*Info)->PixelsPerScanLine    = mDisplayModes[ModeNumber].Horizontal.Resolution;
  (*Info)->PixelFormat          = PixelBlueGreenRedReserved8BitPerColor;
  ZeroMem (&(*Info)->PixelInformation, sizeof (EFI_PIXEL_BITMASK));

  return EFI_SUCCESS;
}

/**
  GOP SetMode implementation.
**/
STATIC
EFI_STATUS
EFIAPI
LcdGraphicsSetMode (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL  *This,
  IN UINT32                        ModeNumber
  )
{
  EFI_STATUS                     Status;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  FillColour;
  LCD_INSTANCE                   *Instance;
  LCD_BPP                        Bpp;
  UINTN                          BytesPerPixel;
  LIST_ENTRY                     *Node;
  DISPLAY_STATE                  *DisplayState;
  CIX_CRTC_PROTOCOL              *Crtc;
  CIX_CONNECTOR_PROTOCOL         *Connector;

  Instance = LCD_INSTANCE_FROM_GOP_THIS (This);

  if (!mDisplayInitialized) {
    Status = InitializeDisplay (Instance);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  if (ModeNumber >= This->Mode->MaxMode) {
    DEBUG ((DEBUG_ERROR, "LcdGraphicsSetMode: ERROR - Unsupported mode number %d .\n", ModeNumber));
    return EFI_UNSUPPORTED;
  }

  This->Mode->Mode                      = ModeNumber;
  Instance->ModeInfo.Version            = 0;
  Instance->ModeInfo.HorizontalResolution = mDisplayModes[ModeNumber].Horizontal.Resolution;
  Instance->ModeInfo.VerticalResolution   = mDisplayModes[ModeNumber].Vertical.Resolution;
  Instance->ModeInfo.PixelFormat          = PixelBlueGreenRedReserved8BitPerColor;
  Instance->ModeInfo.PixelsPerScanLine    = mDisplayModes[ModeNumber].Horizontal.Resolution;

  Status = LcdPlatformGetBpp (ModeNumber, &Bpp);
  if (!EFI_ERROR (Status)) {
    Status = GetBytesPerPixel (Bpp, &BytesPerPixel);
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "LcdGraphicsSetMode: ERROR - Couldn't get bytes per pixel, status: %r\n", Status));
    return Status;
  }

  This->Mode->FrameBufferSize = Instance->ModeInfo.HorizontalResolution *
                                Instance->ModeInfo.VerticalResolution *
                                BytesPerPixel;

  Status = EFI_SUCCESS;
  for (Node = GetFirstNode (&mDisplayStateList);
       !IsNull (&mDisplayStateList, Node);
       Node = GetNextNode (&mDisplayStateList, Node))
  {
    DisplayState = (DISPLAY_STATE *)Node;
    if (DisplayState->IsEnable) {
      Crtc      = DisplayState->CrtcState.Crtc;
      Connector = DisplayState->ConnState.Connector;
      if ((Crtc != NULL) && (Crtc->Enable != NULL)) {
        Crtc->Enable (Crtc, DisplayState);
      }

      if ((Connector != NULL) && (Connector->Enable != NULL)) {
        Connector->Enable (Connector, DisplayState);
      }
    }

    SetMem (&FillColour, sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL), 0x0);
    Status = This->Blt (
               This,
               &FillColour,
               EfiBltVideoFill,
               0,
               0,
               0,
               0,
               This->Mode->Info->HorizontalResolution,
               This->Mode->Info->VerticalResolution,
               0
               );
  }

  return Status;
}

/**
  Copy video rectangle without horizontal overlap (EfiBltVideoToVideo helper).
**/
STATIC
EFI_STATUS
VideoCopyNoHorizontalOverlap (
  IN LCD_BPP  BitsPerPixel,
  IN VOID     *FrameBufferBase,
  IN UINT32   HorizontalResolution,
  IN UINTN    SourceX,
  IN UINTN    SourceY,
  IN UINTN    DestinationX,
  IN UINTN    DestinationY,
  IN UINTN    Width,
  IN UINTN    Height
  )
{
  UINTN   SourceLine;
  UINTN   DestinationLine;
  UINTN   WidthInBytes;
  UINTN   LineCount;
  INTN    Step;
  UINT16  *SourcePixel16;
  UINT16  *DestinationPixel16;
  UINT32  *SourcePixel32;
  UINT32  *DestinationPixel32;

  if (DestinationY <= SourceY) {
    SourceLine      = SourceY;
    DestinationLine = DestinationY;
    Step            = 1;
  } else {
    SourceLine      = SourceY + Height - 1;
    DestinationLine = DestinationY + Height - 1;
    Step            = -1;
  }

  switch (BitsPerPixel) {
    case LCD_BITS_PER_PIXEL_24:
      WidthInBytes       = Width * 4;
      SourcePixel32      = (UINT32 *)FrameBufferBase + (SourceLine * HorizontalResolution) + SourceX;
      DestinationPixel32 = (UINT32 *)FrameBufferBase + (DestinationLine * HorizontalResolution) + DestinationX;
      for (LineCount = 0; LineCount < Height; LineCount++) {
        CopyMem (DestinationPixel32, SourcePixel32, WidthInBytes);
        SourcePixel32      += Step * (INTN)HorizontalResolution;
        DestinationPixel32 += Step * (INTN)HorizontalResolution;
      }
      break;

    case LCD_BITS_PER_PIXEL_16_565:
    case LCD_BITS_PER_PIXEL_16_555:
    case LCD_BITS_PER_PIXEL_12_444:
      WidthInBytes       = Width * 2;
      SourcePixel16      = (UINT16 *)FrameBufferBase + (SourceLine * HorizontalResolution) + SourceX;
      DestinationPixel16 = (UINT16 *)FrameBufferBase + (DestinationLine * HorizontalResolution) + DestinationX;
      for (LineCount = 0; LineCount < Height; LineCount++) {
        CopyMem (DestinationPixel16, SourcePixel16, WidthInBytes);
        SourcePixel16      += Step * (INTN)HorizontalResolution;
        DestinationPixel16 += Step * (INTN)HorizontalResolution;
      }
      break;

    default:
      DEBUG ((DEBUG_ERROR, "ArmVeGraphics_Blt: EfiBltVideoToVideo: INVALID Number of Bits Per Pixel: %d\n", BitsPerPixel));
      return EFI_INVALID_PARAMETER;
  }

  return EFI_SUCCESS;
}

/**
  GOP Blt implementation.
**/
STATIC
EFI_STATUS
EFIAPI
LcdGraphicsBlt (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL       *This,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL      *BltBuffer   OPTIONAL,
  IN EFI_GRAPHICS_OUTPUT_BLT_OPERATION  BltOperation,
  IN UINTN                              SourceX,
  IN UINTN                              SourceY,
  IN UINTN                              DestinationX,
  IN UINTN                              DestinationY,
  IN UINTN                              Width,
  IN UINTN                              Height,
  IN UINTN                              Delta        OPTIONAL
  )
{
  EFI_STATUS    Status;
  LCD_INSTANCE  *Instance;
  UINT32        HorizontalResolution;
  UINT32        VerticalResolution;
  UINT32        *FrameBuffer;
  UINT32        *BltPixels;
  UINT32        *TempBuffer;
  UINTN         WidthInBytes;
  UINTN         BltStride;
  UINTN         SrcY;
  UINTN         DstY;
  UINTN         Row;
  UINTN         DiffX;

  Instance = LCD_INSTANCE_FROM_GOP_THIS (This);

  if (!mDisplayInitialized) {
    Status = InitializeDisplay (Instance);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  HorizontalResolution = This->Mode->Info->HorizontalResolution;
  VerticalResolution   = This->Mode->Info->VerticalResolution;

  if ((Width == 0) || (Height == 0)) {
    DEBUG ((DEBUG_ERROR, "LcdGraphicsBlt: ERROR - Invalid dimension: Zero size area.\n"));
    return EFI_INVALID_PARAMETER;
  }

  if ((BltOperation == EfiBltVideoFill) ||
      (BltOperation == EfiBltVideoToBltBuffer) ||
      (BltOperation == EfiBltBufferToVideo))
  {
    ASSERT (BltBuffer != NULL);
    if (BltBuffer == NULL) {
      return EFI_INVALID_PARAMETER;
    }
  }

  if ((BltOperation == EfiBltVideoToBltBuffer) ||
      (BltOperation == EfiBltVideoToVideo))
  {
    if (((SourceY + Height) > VerticalResolution) ||
        ((SourceX + Width) > HorizontalResolution))
    {
      DEBUG ((DEBUG_INFO, "LcdGraphicsBlt: ERROR - Invalid source resolution.\n"));
      DEBUG ((DEBUG_INFO, "                      - SourceY=%d + Height=%d > VerticalResolution=%d.\n", SourceY, Height, VerticalResolution));
      DEBUG ((DEBUG_INFO, "                      - SourceX=%d + Width=%d > HorizontalResolution=%d.\n", SourceX, Width, HorizontalResolution));
      return EFI_INVALID_PARAMETER;
    }
  }

  if ((BltOperation == EfiBltVideoFill) ||
      (BltOperation == EfiBltBufferToVideo) ||
      (BltOperation == EfiBltVideoToVideo))
  {
    if (((DestinationY + Height) > VerticalResolution) ||
        ((DestinationX + Width) > HorizontalResolution))
    {
      DEBUG ((DEBUG_INFO, "LcdGraphicsBlt: ERROR - Invalid destination resolution.\n"));
      DEBUG ((DEBUG_INFO, "                      - DestinationY=%d + Height=%d > VerticalResolution=%d.\n", DestinationY, Height, VerticalResolution));
      DEBUG ((DEBUG_INFO, "                      - DestinationX=%d + Width=%d > HorizontalResolution=%d.\n", DestinationX, Width, HorizontalResolution));
      return EFI_INVALID_PARAMETER;
    }
  }

  FrameBuffer  = (UINT32 *)(UINTN)This->Mode->FrameBufferBase;
  WidthInBytes = Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);

  switch (BltOperation) {
    case EfiBltVideoFill:
      for (DstY = DestinationY; DstY < (DestinationY + Height); DstY++) {
        SetMem32 (
          FrameBuffer + (DstY * HorizontalResolution) + DestinationX,
          WidthInBytes,
          *(UINT32 *)BltBuffer
          );
      }
      return EFI_SUCCESS;

    case EfiBltVideoToBltBuffer:
      BltStride = ((Delta != 0) && (Delta != WidthInBytes)) ? (Delta / sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)) : Width;
      BltPixels = (UINT32 *)BltBuffer;
      for (Row = 0; Row < Height; Row++) {
        CopyMem (
          BltPixels + ((DestinationY + Row) * BltStride) + DestinationX,
          FrameBuffer + ((SourceY + Row) * HorizontalResolution) + SourceX,
          WidthInBytes
          );
      }
      return EFI_SUCCESS;

    case EfiBltBufferToVideo:
      BltStride = ((Delta != 0) && (Delta != WidthInBytes)) ? (Delta / sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)) : Width;
      BltPixels = (UINT32 *)BltBuffer;
      for (Row = 0; Row < Height; Row++) {
        CopyMem (
          FrameBuffer + ((DestinationY + Row) * HorizontalResolution) + DestinationX,
          BltPixels + ((SourceY + Row) * BltStride) + SourceX,
          WidthInBytes
          );
      }
      return EFI_SUCCESS;

    case EfiBltVideoToVideo:
      if (SourceY == DestinationY) {
        if (SourceX == DestinationX) {
          return EFI_SUCCESS;
        }

        DiffX = (SourceX > DestinationX) ? (SourceX - DestinationX) : (DestinationX - SourceX);
        if (DiffX < Width) {
          TempBuffer = AllocatePool (Height * WidthInBytes);
          if (TempBuffer == NULL) {
            return EFI_OUT_OF_RESOURCES;
          }

          for (SrcY = 0; SrcY < Height; SrcY++) {
            CopyMem (
              TempBuffer + (SrcY * Width),
              FrameBuffer + ((SourceY + SrcY) * HorizontalResolution) + SourceX,
              WidthInBytes
              );
          }

          for (DstY = 0; DstY < Height; DstY++) {
            CopyMem (
              FrameBuffer + ((DestinationY + DstY) * HorizontalResolution) + DestinationX,
              TempBuffer + (DstY * Width),
              WidthInBytes
              );
          }

          FreePool (TempBuffer);
          return EFI_SUCCESS;
        }
      }

      return VideoCopyNoHorizontalOverlap (
               LCD_BITS_PER_PIXEL_24,
               FrameBuffer,
               HorizontalResolution,
               SourceX,
               SourceY,
               DestinationX,
               DestinationY,
               Width,
               Height
               );

    default:
      DEBUG ((DEBUG_ERROR, "LcdGraphicsBlt: Invalid Operation\n"));
      return EFI_INVALID_PARAMETER;
  }
}

/**
  ExitBootServices event callback.
**/
STATIC
VOID
EFIAPI
LcdGraphicsExitBootServicesEvent (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (FeaturePcdGet (PcdGopDisableOnExitBootServices)) {
    // Stock CIX binary has PcdGopDisableOnExitBootServices == FALSE (no-op).
  }
}

/**
  Entry point for LcdGraphicsOutputDxe driver.
**/
EFI_STATUS
EFIAPI
LcdGraphicsOutputDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                                  Status;
  LCD_INSTANCE                                *Instance;
  CIX_CONFIG_PARAMS_MANAGE_PROTOCOL           *ConfigParamsManage;
  CONFIG_PARAMS_DATA_BLOCK                    *ConfigParams;
  CIX_PLATFORM_CONFIG_PARAMS_MANAGE_PROTOCOL  *PlatformConfigParamsManage;
  CIX_CRTC_PROTOCOL                           *CrtcProbe;
  EFI_HANDLE                                  *HandleBuffer;
  UINTN                                       NumHandles;
  UINTN                                       Index;
  UINTN                                       PortIdx;
  DISPLAY_STATE                               *DisplayState;
  LIST_ENTRY                                  *Node;
  CIX_CONNECTOR_PROTOCOL                      *Connector;
  CIX_CRTC_PROTOCOL                           *Crtc;

  Status = gBS->LocateProtocol (
                  &gCixConfigParamsManageProtocolGuid,
                  NULL,
                  (VOID **)&ConfigParamsManage
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: config parameters invalid %r\n", __FUNCTION__, Status));
    return EFI_UNSUPPORTED;
  }

  ConfigParams = ConfigParamsManage->Data;

  Instance = AllocateCopyPool (sizeof (LCD_INSTANCE), &mLcdTemplate);
  if (Instance == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Instance->Gop.Mode     = &Instance->Mode;
  Instance->Mode.MaxMode = LCD_MAX_MODE;
  Instance->Mode.Info    = &Instance->ModeInfo;

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Instance->Handle,
                  &gEfiGraphicsOutputProtocolGuid,
                  &Instance->Gop,
                  &gEfiDevicePathProtocolGuid,
                  &Instance->DevicePath,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "LcdGraphicsOutputDxeInitialize: Can not install the protocol. Exit Status=%r\n", Status));
    return Status;
  }

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gCixConnectorProtocolGuid,
                  NULL,
                  &NumHandles,
                  &HandleBuffer
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Can not locate gCixConnectorProtocolGuid. Status=%r\n", __FUNCTION__, Status));
    return Status;
  }

  Status = gBS->LocateProtocol (
                  &gCixCrtcProtocolGuid,
                  NULL,
                  (VOID **)&CrtcProbe
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Can not locate the CrtcProtocol. Exit Status=%r\n", Status));
    FreePool (HandleBuffer);
    return EFI_INVALID_PARAMETER;
  }

  InitializeListHead (&mDisplayStateList);

  for (Index = 0; Index < NumHandles; Index++) {
    DisplayState = AllocateZeroPool (sizeof (DISPLAY_STATE));
    if (DisplayState == NULL) {
      ASSERT (FALSE);
      FreePool (HandleBuffer);
      return EFI_OUT_OF_RESOURCES;
    }

    InitializeListHead (&DisplayState->ListHead);
    DisplayState->ModeNumber = 0;

    Status = gBS->LocateProtocol (
                    &gCixCrtcProtocolGuid,
                    NULL,
                    (VOID **)&DisplayState->CrtcState.Crtc
                    );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "Can not locate the CrtcProtocol. Exit Status=%r\n", Status));
      FreePool (DisplayState);
      FreePool (HandleBuffer);
      return EFI_INVALID_PARAMETER;
    }

    Status = gBS->HandleProtocol (
                    HandleBuffer[Index],
                    &gCixConnectorProtocolGuid,
                    (VOID **)&DisplayState->ConnState.Connector
                    );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a: HandleProtocol gCixConnectorProtocolGuid [%d] failed. Status=%r\n", __FUNCTION__, Index, Status));
      FreePool (DisplayState);
      FreePool (HandleBuffer);
      return Status;
    }

    DEBUG ((
      DEBUG_ERROR,
      "%a: HandleProtocol gCixConnectorProtocolGuid [%d] . Status=%r Connecotr: %x\n",
      __FUNCTION__,
      Index,
      Status,
      DisplayState->ConnState.Connector
      ));

    DisplayState->IsEnable = FALSE;
    for (PortIdx = 0; PortIdx < 5; PortIdx++) {
      DisplayState->PortOrder[PortIdx] = ConfigParams->Dpu.DpPriority[PortIdx];
      if (!ConfigParams->Dpu.DpEnable[PortIdx]) {
        DisplayState->PortEnable[PortIdx] = FALSE;
      } else {
        DisplayState->PortEnable[PortIdx] = (IsIpHarvested ((HARVEST_TYPE)(DpuCore0 + PortIdx)) == 0);
      }
    }

    if (ConfigParams->UsbCDrd[0].Enable && ConfigParams->UsbCDrd[0].DataRole) {
      DisplayState->PortEnable[0] = FALSE;
    }

    InsertTailList (&mDisplayStateList, &DisplayState->ListHead);
  }

  FreePool (HandleBuffer);

  for (PortIdx = 0; PortIdx < 5; PortIdx++) {
    for (Node = GetFirstNode (&mDisplayStateList);
         !IsNull (&mDisplayStateList, Node);
         Node = GetNextNode (&mDisplayStateList, Node))
    {
      DisplayState            = (DISPLAY_STATE *)Node;
      DisplayState->PortIndex = DisplayState->PortOrder[PortIdx];

      Connector = DisplayState->ConnState.Connector;
      Crtc      = DisplayState->CrtcState.Crtc;

      if ((Connector != NULL) && (Connector->Preinit != NULL)) {
        Status = Connector->Preinit (Connector, DisplayState);
        if (EFI_ERROR (Status)) {
          continue;
        }
      }

      DisplayState->CrtcState.CrtcID = DisplayState->ConnState.Type;

      if ((Crtc != NULL) && (Crtc->Preinit != NULL)) {
        Status = Crtc->Preinit (Crtc, DisplayState);
        if (EFI_ERROR (Status)) {
          continue;
        }
      }

      DisplayState->IsEnable = TRUE;

      Status = gBS->LocateProtocol (
                      &gCixPlatformConfigParamsManageProtocolGuid,
                      NULL,
                      (VOID **)&PlatformConfigParamsManage
                      );
      if (EFI_ERROR (Status)) {
        DEBUG ((
          DEBUG_ERROR,
          "Locate %g %r, fail to update Platform Config Param GopDisplayPort\n",
          &gCixPlatformConfigParamsManageProtocolGuid,
          Status
          ));
        goto PreInitFail;
      }

      PlatformConfigParamsManage->Data->GopDisplayPort = (UINT8)DisplayState->CrtcState.CrtcID;
      DEBUG ((
        DEBUG_INFO,
        "Update Platform Config Param GopDisplayPort=0x%X\n",
        PlatformConfigParamsManage->Data->GopDisplayPort
        ));

      Status = gBS->CreateEvent (
                      EVT_SIGNAL_EXIT_BOOT_SERVICES,
                      TPL_NOTIFY,
                      LcdGraphicsExitBootServicesEvent,
                      NULL,
                      &Instance->ExitBootServicesEvent
                      );
      if (EFI_ERROR (Status)) {
        DEBUG ((
          DEBUG_ERROR,
          "LcdGraphicsOutputDxeInitialize: Can not install the ExitBootServicesEvent handler. Exit Status=%r\n",
          Status
          ));
        goto UninstallProtocol;
      }

      return Status;
    }
  }

PreInitFail:
  DEBUG ((DEBUG_ERROR, "%a: DisplayPreInit fail (%r) \n", __FUNCTION__, Status));

UninstallProtocol:
  gBS->UninstallMultipleProtocolInterfaces (
         Instance->Handle,
         &gEfiGraphicsOutputProtocolGuid,
         &Instance->Gop,
         &gEfiDevicePathProtocolGuid,
         &Instance->DevicePath,
         NULL
         );
  return Status;
}
