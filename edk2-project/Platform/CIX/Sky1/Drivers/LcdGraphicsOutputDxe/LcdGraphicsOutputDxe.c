/** @file
  LCD Graphics Output Protocol DXE Driver for CIX Sky1 ARM64 SoC.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/DevicePath.h>

#define CIX_LCD_SIGNATURE  SIGNATURE_32('l', 'c', 'd', '0')

#define CIX_HARVEST_REG_ADDR  0x16000508

#pragma pack(1)
typedef struct {
  UINT32    PixelClockKhz;
  UINT16    HActive;
  UINT16    HBlank;
  UINT16    HSyncWidth;
  UINT16    HSyncOffset;
  UINT16    VActive;
  UINT16    VBlank;
  UINT16    VSyncOffset;
  UINT16    VSyncWidth;
  UINT32    HBorder;
  UINT32    VBorder;
  UINT32    Flags;
} CIX_DETAILED_TIMING_MODE;

typedef struct {
  VENDOR_DEVICE_PATH          VendorDevicePath;
  EFI_DEVICE_PATH_PROTOCOL    End;
} CIX_LCD_DEVICE_PATH;
#pragma pack()

typedef struct _CIX_CRTC_PROTOCOL CIX_CRTC_PROTOCOL;
typedef struct _CIX_CONNECTOR_PROTOCOL CIX_CONNECTOR_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI *CIX_CRTC_SET_MODE)(
  IN CIX_CRTC_PROTOCOL       *This,
  IN VOID                    *ConnectorContext
  );

struct _CIX_CRTC_PROTOCOL {
  UINT64                Id;
  VOID                  *Context;
  CIX_CRTC_SET_MODE     SetMode;
};

typedef
EFI_STATUS
(EFIAPI *CIX_CONNECTOR_INIT)(
  IN CIX_CONNECTOR_PROTOCOL  *This,
  IN VOID                    *ConnectorContext
  );

struct _CIX_CONNECTOR_PROTOCOL {
  UINT64                 Id;
  VOID                   *Context;
  CIX_CONNECTOR_INIT     Init;
};

typedef struct {
  LIST_ENTRY                 Link;
  CIX_CRTC_PROTOCOL          *Crtc;
  CIX_CONNECTOR_PROTOCOL     *Connector;
  VOID                       *PrivateData;
  UINT32                     PlaneX;
  UINT32                     PlaneY;
  UINT32                     PlaneW;
  UINT32                     PlaneH;
  UINT32                     SrcX;
  UINT32                     SrcY;
  UINT32                     SrcW;
  UINT32                     SrcH;
  UINT32                     PixelFormat;
  UINT32                     FbPitch;
  UINT64                     FbAddress;
  UINT32                     PixelClockKhz;
  UINT32                     HDisplay;
  UINT32                     HSyncStart;
  UINT32                     HSyncEnd;
  UINT32                     HTotal;
  UINT32                     VDisplay;
  UINT32                     VSyncStart;
  UINT32                     VSyncEnd;
  UINT32                     VTotal;
  UINT32                     Flags;
  UINT8                      Reserved[0x32C - 0xB0];
  UINT8                      Connected;
} CIX_DISPLAY_CONNECTOR_NODE;

typedef struct {
  UINT32                              Signature;
  EFI_HANDLE                          Handle;
  EFI_GRAPHICS_OUTPUT_PROTOCOL        Gop;
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE   GopMode;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION GopModeInfo;
  CIX_LCD_DEVICE_PATH                 DevicePath;
  EFI_PHYSICAL_ADDRESS                FrameBufferBase;
  UINTN                               FrameBufferSize;
  UINT32                              CurrentMode;
  BOOLEAN                             Initialized;
} CIX_LCD_INSTANCE;

STATIC CONST CIX_DETAILED_TIMING_MODE mDisplayModes[] = {
  {
    148500, // 148.5 MHz
    1920,   // HActive
    280,    // HBlank
    44,     // HSyncWidth
    88,     // HSyncOffset
    1080,   // VActive
    45,     // VBlank
    4,      // VSyncOffset
    5,      // VSyncWidth
    0,      // HBorder
    0,      // VBorder
    0       // Flags
  },
  {
    74250,  // 74.25 MHz
    1280,   // HActive
    370,    // HBlank
    40,     // HSyncWidth
    110,    // HSyncOffset
    720,    // VActive
    30,     // VBlank
    5,      // VSyncOffset
    5,      // VSyncWidth
    0,      // HBorder
    0,      // VBorder
    0       // Flags
  },
  {
    25175,  // 25.175 MHz
    640,    // HActive
    160,    // HBlank
    96,     // HSyncWidth
    16,     // HSyncOffset
    480,    // VActive
    45,     // VBlank
    10,     // VSyncOffset
    2,      // VSyncWidth
    0,      // HBorder
    0,      // VBorder
    0       // Flags
  }
};

#define CIX_DISPLAY_MODE_COUNT  (sizeof (mDisplayModes) / sizeof (mDisplayModes[0]))

STATIC LIST_ENTRY        mConnectorList;
STATIC BOOLEAN           mDisplayHardwareReady = FALSE;
STATIC CIX_LCD_INSTANCE  mGraphicsInstance;

STATIC CONST CIX_LCD_DEVICE_PATH mDevicePathTemplate = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      {
        (UINT8)(sizeof (VENDOR_DEVICE_PATH)),
        (UINT8)((sizeof (VENDOR_DEVICE_PATH)) >> 8)
      }
    },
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
};

/**
  Check SoC Display hardware harvest register configuration.
**/
STATIC
UINT32
CixHarvestGetLaneConfig (
  IN UINT32  Param
  )
{
  UINT32  HarvestReg;

  HarvestReg = MmioRead32 (CIX_HARVEST_REG_ADDR);
  DEBUG ((DEBUG_INFO, "[harvest]: 0x%08x\n", HarvestReg));

  switch (Param) {
    case 0x0F:
      return (HarvestReg >> 19) & 1;
    case 0x10:
      return (HarvestReg >> 20) & 1;
    case 0x11:
      return (HarvestReg >> 21) & 1;
    case 0x12:
      return (HarvestReg >> 22) & 1;
    default:
      return (HarvestReg >> 18) & 1;
  }
}

/**
  Hardware initialization sequence for display controllers.
**/
STATIC
EFI_STATUS
CixLcdInitializeHardware (
  IN CIX_LCD_INSTANCE  *Instance
  )
{
  LIST_ENTRY                  *Node;
  CIX_DISPLAY_CONNECTOR_NODE  *ConnectorNode;
  CONST CIX_DETAILED_TIMING_MODE *Mode;
  EFI_STATUS                  Status;
  UINT32                      ModeIndex;

  Status = EFI_SUCCESS;
  if (Instance->FrameBufferBase == 0) {
    Instance->FrameBufferBase = FixedPcdGet64 (PcdArmLcdDdrFrameBufferBase);
    Instance->FrameBufferSize = FixedPcdGet32 (PcdArmLcdDdrFrameBufferSize);
  }

  ZeroMem ((VOID *)(UINTN)Instance->FrameBufferBase, Instance->FrameBufferSize);

  Instance->GopMode.FrameBufferSize = Instance->FrameBufferSize;
  Instance->GopMode.FrameBufferBase = Instance->FrameBufferBase;

  for (Node = GetFirstNode (&mConnectorList);
       !IsNull (&mConnectorList, Node);
       Node = GetNextNode (&mConnectorList, Node)) {
    ConnectorNode = (CIX_DISPLAY_CONNECTOR_NODE *)Node;

    if (ConnectorNode->Connected == 0) {
      continue;
    }

    if ((ConnectorNode->Connector != NULL) &&
        (ConnectorNode->Connector->Init != NULL)) {
      ConnectorNode->Connector->Init (ConnectorNode->Connector, ConnectorNode);
    }

    ModeIndex = Instance->CurrentMode;
    if (ModeIndex >= CIX_DISPLAY_MODE_COUNT) {
      ModeIndex = 0;
    }
    Mode = &mDisplayModes[ModeIndex];

    ConnectorNode->PixelClockKhz = Mode->PixelClockKhz;
    ConnectorNode->HDisplay      = Mode->HActive;
    ConnectorNode->HSyncStart    = Mode->HActive + Mode->HSyncOffset;
    ConnectorNode->HSyncEnd      = ConnectorNode->HSyncStart + Mode->HSyncWidth;
    ConnectorNode->HTotal        = Mode->HActive + Mode->HBlank;

    ConnectorNode->VDisplay      = Mode->VActive;
    ConnectorNode->VSyncStart    = Mode->VActive + Mode->VSyncOffset;
    ConnectorNode->VSyncEnd      = ConnectorNode->VSyncStart + Mode->VSyncWidth;
    ConnectorNode->VTotal        = Mode->VActive + Mode->VBlank;

    ConnectorNode->Flags         = Mode->Flags | ((Mode->VBorder == 0) ? 8 : 4) | ((Mode->HBorder == 0) ? 2 : 1);

    DEBUG ((
      DEBUG_INFO,
      "[INIT]detailed mode clock %u kHz, flags[%x]\n"
      "          H: %04d %04d %04d %04d\n"
      "          V: %04d %04d %04d %04d\n",
      ConnectorNode->PixelClockKhz,
      ConnectorNode->Flags,
      ConnectorNode->HDisplay,
      ConnectorNode->HSyncStart,
      ConnectorNode->HSyncEnd,
      ConnectorNode->HTotal,
      ConnectorNode->VDisplay,
      ConnectorNode->VSyncStart,
      ConnectorNode->VSyncEnd,
      ConnectorNode->VTotal
      ));

    ConnectorNode->PlaneX       = 0;
    ConnectorNode->PlaneY       = 0;
    ConnectorNode->PlaneW       = ConnectorNode->HDisplay;
    ConnectorNode->PlaneH       = ConnectorNode->VDisplay;
    ConnectorNode->SrcX         = 0;
    ConnectorNode->SrcY         = 0;
    ConnectorNode->SrcW         = ConnectorNode->HDisplay;
    ConnectorNode->SrcH         = ConnectorNode->VDisplay;
    ConnectorNode->PixelFormat  = ConnectorNode->HDisplay & 0x07FFFFFF;
    ConnectorNode->FbPitch      = ConnectorNode->HDisplay * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
    ConnectorNode->FbAddress    = Instance->FrameBufferBase;

    if ((ConnectorNode->Crtc != NULL) &&
        (ConnectorNode->Crtc->SetMode != NULL)) {
      Status = ConnectorNode->Crtc->SetMode (ConnectorNode->Crtc, ConnectorNode);
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "LcdGraphicsOutputDxe: CRTC SetMode failed: %r\n", Status));
        return Status;
      }
    }
  }

  mDisplayHardwareReady = TRUE;
  return EFI_SUCCESS;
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
  CIX_LCD_INSTANCE  *Instance;

  if ((This == NULL) || (Info == NULL) || (SizeOfInfo == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = CR (This, CIX_LCD_INSTANCE, Gop, CIX_LCD_SIGNATURE);

  if (!mDisplayHardwareReady) {
    CixLcdInitializeHardware (Instance);
  }

  if (ModeNumber >= CIX_DISPLAY_MODE_COUNT) {
    DEBUG ((DEBUG_ERROR, "LcdGraphicsQueryMode: ERROR - For mode number %d : Invalid Parameter.\n", ModeNumber));
    return EFI_INVALID_PARAMETER;
  }

  *Info = AllocatePool (sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION));
  if (*Info == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  *SizeOfInfo = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  (*Info)->Version              = 0;
  (*Info)->HorizontalResolution = mDisplayModes[ModeNumber].HActive;
  (*Info)->VerticalResolution   = mDisplayModes[ModeNumber].VActive;
  (*Info)->PixelFormat          = PixelBlueGreenRedReserved8BitPerColor;
  ZeroMem (&(*Info)->PixelInformation, sizeof (EFI_PIXEL_BITMASK));
  (*Info)->PixelsPerScanLine    = mDisplayModes[ModeNumber].HActive;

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
  CIX_LCD_INSTANCE  *Instance;
  EFI_STATUS        Status;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = CR (This, CIX_LCD_INSTANCE, Gop, CIX_LCD_SIGNATURE);

  if (ModeNumber >= CIX_DISPLAY_MODE_COUNT) {
    return EFI_UNSUPPORTED;
  }

  Instance->CurrentMode                          = ModeNumber;
  Instance->GopMode.Mode                         = ModeNumber;
  Instance->GopModeInfo.HorizontalResolution     = mDisplayModes[ModeNumber].HActive;
  Instance->GopModeInfo.VerticalResolution       = mDisplayModes[ModeNumber].VActive;
  Instance->GopModeInfo.PixelsPerScanLine        = mDisplayModes[ModeNumber].HActive;
  Instance->GopModeInfo.PixelFormat              = PixelBlueGreenRedReserved8BitPerColor;

  Status = CixLcdInitializeHardware (Instance);
  if (EFI_ERROR (Status)) {
    return Status;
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
  CIX_LCD_INSTANCE               *Instance;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *FbBase;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *DstLine;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL  *SrcLine;
  UINTN                          ScreenWidth;
  UINTN                          ScreenHeight;
  UINTN                          Row;
  INTN                           YStep;

  if ((This == NULL) || (Width == 0) || (Height == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  Instance     = CR (This, CIX_LCD_INSTANCE, Gop, CIX_LCD_SIGNATURE);
  ScreenWidth  = Instance->GopModeInfo.HorizontalResolution;
  ScreenHeight = Instance->GopModeInfo.VerticalResolution;
  FbBase       = (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)(UINTN)Instance->FrameBufferBase;

  switch (BltOperation) {
    case EfiBltVideoFill:
      if ((DestinationX + Width > ScreenWidth) || (DestinationY + Height > ScreenHeight)) {
        return EFI_INVALID_PARAMETER;
      }
      for (Row = 0; Row < Height; Row++) {
        SetMem32 (
          (VOID *)(FbBase + (DestinationY + Row) * ScreenWidth + DestinationX),
          Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL),
          *(UINT32 *)BltBuffer
          );
      }
      break;

    case EfiBltBufferToVideo:
      if ((DestinationX + Width > ScreenWidth) || (DestinationY + Height > ScreenHeight)) {
        return EFI_INVALID_PARAMETER;
      }
      if (Delta == 0) {
        Delta = Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
      }
      for (Row = 0; Row < Height; Row++) {
        CopyMem (
          FbBase + (DestinationY + Row) * ScreenWidth + DestinationX,
          (UINT8 *)BltBuffer + (SourceY + Row) * Delta + SourceX * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL),
          Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
          );
      }
      break;

    case EfiBltVideoToBltBuffer:
      if ((SourceX + Width > ScreenWidth) || (SourceY + Height > ScreenHeight)) {
        return EFI_INVALID_PARAMETER;
      }
      if (Delta == 0) {
        Delta = Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
      }
      for (Row = 0; Row < Height; Row++) {
        CopyMem (
          (UINT8 *)BltBuffer + (DestinationY + Row) * Delta + DestinationX * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL),
          FbBase + (SourceY + Row) * ScreenWidth + SourceX,
          Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL)
          );
      }
      break;

    case EfiBltVideoToVideo:
      if ((SourceX + Width > ScreenWidth) || (SourceY + Height > ScreenHeight) ||
          (DestinationX + Width > ScreenWidth) || (DestinationY + Height > ScreenHeight)) {
        return EFI_INVALID_PARAMETER;
      }

      if (DestinationY > SourceY) {
        SourceY      = SourceY + Height - 1;
        DestinationY = DestinationY + Height - 1;
        YStep        = -1;
      } else {
        YStep        = 1;
      }

      for (Row = 0; Row < Height; Row++) {
        DstLine = FbBase + DestinationY * ScreenWidth + DestinationX;
        SrcLine = FbBase + SourceY * ScreenWidth + SourceX;
        CopyMem (DstLine, SrcLine, Width * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
        DestinationY += YStep;
        SourceY      += YStep;
      }
      break;

    default:
      return EFI_INVALID_PARAMETER;
  }

  WriteBackInvalidateDataCacheRange (
    (VOID *)(UINTN)Instance->FrameBufferBase,
    Instance->FrameBufferSize
    );

  return EFI_SUCCESS;
}

/**
  ExitBootServices event callback to optionally shut down GOP.
**/
STATIC
VOID
EFIAPI
LcdGraphicsExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  CIX_LCD_INSTANCE  *Instance;

  Instance = (CIX_LCD_INSTANCE *)Context;

  if (FeaturePcdGet (PcdGopDisableOnExitBootServices)) {
    if (Instance->FrameBufferBase != 0) {
      ZeroMem ((VOID *)(UINTN)Instance->FrameBufferBase, Instance->FrameBufferSize);
    }
  }
}

/**
  Entry point for LcdGraphicsOutputDxe driver.
**/
EFI_STATUS
EFIAPI
LcdGraphicsOutputDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   ExitBootServicesEvent;

  InitializeListHead (&mConnectorList);

  CixHarvestGetLaneConfig (0x10);

  ZeroMem (&mGraphicsInstance, sizeof (CIX_LCD_INSTANCE));
  mGraphicsInstance.Signature                       = CIX_LCD_SIGNATURE;
  mGraphicsInstance.CurrentMode                     = 0;
  mGraphicsInstance.FrameBufferBase                 = FixedPcdGet64 (PcdArmLcdDdrFrameBufferBase);
  mGraphicsInstance.FrameBufferSize                 = FixedPcdGet32 (PcdArmLcdDdrFrameBufferSize);

  mGraphicsInstance.GopModeInfo.Version             = 0;
  mGraphicsInstance.GopModeInfo.HorizontalResolution = mDisplayModes[0].HActive;
  mGraphicsInstance.GopModeInfo.VerticalResolution   = mDisplayModes[0].VActive;
  mGraphicsInstance.GopModeInfo.PixelFormat         = PixelBlueGreenRedReserved8BitPerColor;
  mGraphicsInstance.GopModeInfo.PixelsPerScanLine   = mDisplayModes[0].HActive;

  mGraphicsInstance.GopMode.MaxMode                 = CIX_DISPLAY_MODE_COUNT;
  mGraphicsInstance.GopMode.Mode                    = 0;
  mGraphicsInstance.GopMode.Info                    = &mGraphicsInstance.GopModeInfo;
  mGraphicsInstance.GopMode.SizeOfInfo              = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  mGraphicsInstance.GopMode.FrameBufferBase         = mGraphicsInstance.FrameBufferBase;
  mGraphicsInstance.GopMode.FrameBufferSize         = mGraphicsInstance.FrameBufferSize;

  mGraphicsInstance.Gop.QueryMode                   = LcdGraphicsQueryMode;
  mGraphicsInstance.Gop.SetMode                     = LcdGraphicsSetMode;
  mGraphicsInstance.Gop.Blt                         = LcdGraphicsBlt;
  mGraphicsInstance.Gop.Mode                        = &mGraphicsInstance.GopMode;

  CopyMem (&mGraphicsInstance.DevicePath, &mDevicePathTemplate, sizeof (CIX_LCD_DEVICE_PATH));

  Status = CixLcdInitializeHardware (&mGraphicsInstance);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "LcdGraphicsOutputDxe: Display HW init deferred or partial: %r\n", Status));
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &mGraphicsInstance.Handle,
                  &gEfiDevicePathProtocolGuid,
                  &mGraphicsInstance.DevicePath,
                  &gEfiGraphicsOutputProtocolGuid,
                  &mGraphicsInstance.Gop,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "LcdGraphicsOutputDxe: Failed to install GOP protocols: %r\n", Status));
    return Status;
  }

  Status = gBS->CreateEvent (
                  EVT_SIGNAL_EXIT_BOOT_SERVICES,
                  TPL_NOTIFY,
                  LcdGraphicsExitBootServices,
                  &mGraphicsInstance,
                  &ExitBootServicesEvent
                  );

  return Status;
}
