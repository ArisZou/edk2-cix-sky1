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
#include <Library/DisplayLib.h>
#include <Library/IoLib.h>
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

#define CIX_LCD_SIGNATURE     SIGNATURE_32('l', 'c', 'd', '0')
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

typedef struct {
  UINT32                                Signature;
  EFI_HANDLE                            Handle;
  EFI_GRAPHICS_OUTPUT_PROTOCOL          Gop;
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE     GopMode;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  GopModeInfo;
  CIX_LCD_DEVICE_PATH                   DevicePath;
  EFI_PHYSICAL_ADDRESS                  FrameBufferBase;
  UINTN                                 FrameBufferSize;
  UINT32                                CurrentMode;
  BOOLEAN                               Initialized;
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
  Hardware initialization sequence for display controllers (DisplayInit).
**/
STATIC
EFI_STATUS
DisplayInit (
  IN CIX_LCD_INSTANCE  *Instance
  )
{
  LIST_ENTRY                      *Node;
  DISPLAY_STATE                   *DisplayState;
  CONST CIX_DETAILED_TIMING_MODE  *Mode;
  EFI_STATUS                      Status;
  UINT32                          ModeIndex;
  DRM_DISPLAY_MODE                *DrmMode;

  Status = EFI_SUCCESS;
  if (Instance->FrameBufferBase == 0) {
    Instance->FrameBufferBase = FixedPcdGet64 (PcdArmLcdDdrFrameBufferBase);
    Instance->FrameBufferSize = FixedPcdGet32 (PcdArmLcdDdrFrameBufferSize);
  }

  ZeroMem ((VOID *)(UINTN)Instance->FrameBufferBase, Instance->FrameBufferSize);

  Instance->GopMode.SizeOfInfo      = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  Instance->GopMode.FrameBufferBase = Instance->FrameBufferBase;
  Instance->GopMode.FrameBufferSize = Instance->FrameBufferSize;

  for (Node = GetFirstNode (&mConnectorList);
       !IsNull (&mConnectorList, Node);
       Node = GetNextNode (&mConnectorList, Node)) {
    DisplayState = (DISPLAY_STATE *)Node;

    if (!DisplayState->IsEnable) {
      continue;
    }

    if ((DisplayState->ConnState.Connector != NULL) &&
        (DisplayState->ConnState.Connector->Init != NULL)) {
      Status = DisplayState->ConnState.Connector->Init (
                 DisplayState->ConnState.Connector,
                 DisplayState
                 );
    }

    ModeIndex = DisplayState->ModeNumber;
    if (ModeIndex >= CIX_DISPLAY_MODE_COUNT) {
      ModeIndex = 0;
    }
    Mode = &mDisplayModes[ModeIndex];

    DrmMode             = &DisplayState->ConnState.Mode;
    DrmMode->Clock      = Mode->PixelClockKhz;
    DrmMode->HDisplay   = Mode->HActive;
    DrmMode->HSyncStart = Mode->HActive + Mode->HSyncOffset;
    DrmMode->HSyncEnd   = DrmMode->HSyncStart + Mode->HSyncWidth;
    DrmMode->HTotal     = Mode->HActive + Mode->HBlank;

    DrmMode->VDisplay   = Mode->VActive;
    DrmMode->VSyncStart = Mode->VActive + Mode->VSyncOffset;
    DrmMode->VSyncEnd   = DrmMode->VSyncStart + Mode->VSyncWidth;
    DrmMode->VTotal     = Mode->VActive + Mode->VBlank;

    DrmMode->Flags      = Mode->Flags |
                          ((Mode->VBorder == 0) ? 8 : 4) |
                          ((Mode->HBorder == 0) ? 2 : 1);

    DEBUG ((
      DEBUG_INFO,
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

    DisplayState->CrtcState.SrcX       = 0;
    DisplayState->CrtcState.SrcY       = 0;
    DisplayState->CrtcState.SrcW       = DrmMode->HDisplay;
    DisplayState->CrtcState.SrcH       = DrmMode->VDisplay;
    DisplayState->CrtcState.CrtcX      = 0;
    DisplayState->CrtcState.CrtcY      = 0;
    DisplayState->CrtcState.CrtcW      = DrmMode->HDisplay;
    DisplayState->CrtcState.CrtcH      = DrmMode->VDisplay;
    DisplayState->CrtcState.XVirtual   = DrmMode->HDisplay & 0x07FFFFFF;
    DisplayState->CrtcState.FbPitch    = DrmMode->HDisplay * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL);
    DisplayState->CrtcState.DmaAddress = Instance->FrameBufferBase;

    if ((DisplayState->CrtcState.Crtc != NULL) &&
        (DisplayState->CrtcState.Crtc->Init != NULL)) {
      Status = DisplayState->CrtcState.Crtc->Init (
                 DisplayState->CrtcState.Crtc,
                 DisplayState
                 );
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "LcdGraphicsOutputDxe: CRTC Init failed: %r\n", Status));
        return Status;
      }
    }
  }

  mDisplayHardwareReady = TRUE;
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
  CIX_LCD_INSTANCE  *Instance;
  EFI_STATUS        Status;

  if ((This == NULL) || (Info == NULL) || (SizeOfInfo == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = CR (This, CIX_LCD_INSTANCE, Gop, CIX_LCD_SIGNATURE);

  if (!mDisplayHardwareReady) {
    Status = DisplayInit (Instance);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  if (ModeNumber >= This->Mode->MaxMode) {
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
  LIST_ENTRY        *Node;
  DISPLAY_STATE     *DisplayState;
  EFI_STATUS        Status;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = CR (This, CIX_LCD_INSTANCE, Gop, CIX_LCD_SIGNATURE);

  if (ModeNumber >= This->Mode->MaxMode) {
    return EFI_UNSUPPORTED;
  }

  Instance->CurrentMode                      = ModeNumber;
  Instance->GopMode.Mode                     = ModeNumber;
  Instance->GopModeInfo.HorizontalResolution = mDisplayModes[ModeNumber].HActive;
  Instance->GopModeInfo.VerticalResolution   = mDisplayModes[ModeNumber].VActive;
  Instance->GopModeInfo.PixelsPerScanLine    = mDisplayModes[ModeNumber].HActive;
  Instance->GopModeInfo.PixelFormat          = PixelBlueGreenRedReserved8BitPerColor;

  for (Node = GetFirstNode (&mConnectorList);
       !IsNull (&mConnectorList, Node);
       Node = GetNextNode (&mConnectorList, Node)) {
    DisplayState = (DISPLAY_STATE *)Node;
    DisplayState->ModeNumber = ModeNumber;
  }

  Status = DisplayInit (Instance);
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
  EFI_STATUS                     Status;

  if ((This == NULL) || (Width == 0) || (Height == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = CR (This, CIX_LCD_INSTANCE, Gop, CIX_LCD_SIGNATURE);

  if (!mDisplayHardwareReady) {
    Status = DisplayInit (Instance);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  ScreenWidth  = Instance->GopModeInfo.HorizontalResolution;
  ScreenHeight = Instance->GopModeInfo.VerticalResolution;
  FbBase       = (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)(UINTN)Instance->FrameBufferBase;

  switch (BltOperation) {
    case EfiBltVideoFill:
      if ((BltBuffer == NULL) || (DestinationX + Width > ScreenWidth) || (DestinationY + Height > ScreenHeight)) {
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
      if ((BltBuffer == NULL) || (DestinationX + Width > ScreenWidth) || (DestinationY + Height > ScreenHeight)) {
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
      if ((BltBuffer == NULL) || (SourceX + Width > ScreenWidth) || (SourceY + Height > ScreenHeight)) {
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
  Entry point for LcdGraphicsOutputDxe driver (Initialize @ 0x3570).
**/
EFI_STATUS
EFIAPI
LcdGraphicsOutputDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                                   Status;
  EFI_EVENT                                    ExitBootServicesEvent;
  CIX_CONFIG_PARAMS_MANAGE_PROTOCOL            *ConfigParamsManage;
  CONFIG_PARAMS_DATA_BLOCK                     *ConfigParams;
  CIX_PLATFORM_CONFIG_PARAMS_MANAGE_PROTOCOL   *PlatformConfigParamsManage;
  EFI_HANDLE                                   *HandleBuffer;
  UINTN                                        NumHandles;
  UINTN                                        Index;
  UINTN                                        PortIdx;
  DISPLAY_STATE                                *DisplayState;
  LIST_ENTRY                                   *Node;
  CIX_CRTC_PROTOCOL                            *CrtcProbe;

  Status = gBS->LocateProtocol (
                  &gCixConfigParamsManageProtocolGuid,
                  NULL,
                  (VOID **)&ConfigParamsManage
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: config parameters invalid %r\n", __func__, Status));
    return EFI_UNSUPPORTED;
  }
  ConfigParams = ConfigParamsManage->Data;

  ZeroMem (&mGraphicsInstance, sizeof (CIX_LCD_INSTANCE));
  mGraphicsInstance.Signature                        = CIX_LCD_SIGNATURE;
  mGraphicsInstance.CurrentMode                      = 0;
  mGraphicsInstance.FrameBufferBase                  = FixedPcdGet64 (PcdArmLcdDdrFrameBufferBase);
  mGraphicsInstance.FrameBufferSize                  = FixedPcdGet32 (PcdArmLcdDdrFrameBufferSize);

  mGraphicsInstance.GopModeInfo.Version              = 0;
  mGraphicsInstance.GopModeInfo.HorizontalResolution = mDisplayModes[0].HActive;
  mGraphicsInstance.GopModeInfo.VerticalResolution   = mDisplayModes[0].VActive;
  mGraphicsInstance.GopModeInfo.PixelFormat          = PixelBlueGreenRedReserved8BitPerColor;
  mGraphicsInstance.GopModeInfo.PixelsPerScanLine    = mDisplayModes[0].HActive;

  mGraphicsInstance.GopMode.MaxMode                  = CIX_DISPLAY_MODE_COUNT;
  mGraphicsInstance.GopMode.Mode                     = 0;
  mGraphicsInstance.GopMode.Info                     = &mGraphicsInstance.GopModeInfo;
  mGraphicsInstance.GopMode.SizeOfInfo               = sizeof (EFI_GRAPHICS_OUTPUT_MODE_INFORMATION);
  mGraphicsInstance.GopMode.FrameBufferBase          = mGraphicsInstance.FrameBufferBase;
  mGraphicsInstance.GopMode.FrameBufferSize          = mGraphicsInstance.FrameBufferSize;

  mGraphicsInstance.Gop.QueryMode                    = LcdGraphicsQueryMode;
  mGraphicsInstance.Gop.SetMode                      = LcdGraphicsSetMode;
  mGraphicsInstance.Gop.Blt                          = LcdGraphicsBlt;
  mGraphicsInstance.Gop.Mode                         = &mGraphicsInstance.GopMode;

  CopyMem (&mGraphicsInstance.DevicePath, &mDevicePathTemplate, sizeof (CIX_LCD_DEVICE_PATH));

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &mGraphicsInstance.Handle,
                  &gEfiDevicePathProtocolGuid,
                  &mGraphicsInstance.DevicePath,
                  &gEfiGraphicsOutputProtocolGuid,
                  &mGraphicsInstance.Gop,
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
    DEBUG ((DEBUG_ERROR, "%a: Can not locate gCixConnectorProtocolGuid. Status=%r\n", __func__, Status));
    return Status;
  }

  Status = gBS->LocateProtocol (
                  &gCixCrtcProtocolGuid,
                  NULL,
                  (VOID **)&CrtcProbe
                  );
  if (EFI_ERROR (Status)) {
    FreePool (HandleBuffer);
    return Status;
  }

  InitializeListHead (&mConnectorList);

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
      FreePool (DisplayState);
      FreePool (HandleBuffer);
      return Status;
    }

    Status = gBS->HandleProtocol (
                    HandleBuffer[Index],
                    &gCixConnectorProtocolGuid,
                    (VOID **)&DisplayState->ConnState.Connector
                    );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a: HandleProtocol gCixConnectorProtocolGuid [%d] failed. Status=%r\n", __func__, Index, Status));
      FreePool (DisplayState);
      FreePool (HandleBuffer);
      return Status;
    }

    DisplayState->IsEnable = FALSE;
    for (PortIdx = 0; PortIdx < 5; PortIdx++) {
      DisplayState->PortOrder[PortIdx] = ConfigParams->Dpu.DpPriority[PortIdx];
      if (!ConfigParams->Dpu.DpEnable[PortIdx]) {
        DisplayState->PortEnable[PortIdx] = FALSE;
      } else {
        DisplayState->PortEnable[PortIdx] = (CixHarvestGetLaneConfig ((UINT32)(0x0E + PortIdx)) == 0);
      }
    }

    InsertTailList (&mConnectorList, &DisplayState->ListHead);
  }

  FreePool (HandleBuffer);

  for (PortIdx = 0; PortIdx < 5; PortIdx++) {
    for (Node = GetFirstNode (&mConnectorList);
         !IsNull (&mConnectorList, Node);
         Node = GetNextNode (&mConnectorList, Node)) {
      DisplayState = (DISPLAY_STATE *)Node;
      DisplayState->PortIndex = DisplayState->PortOrder[PortIdx];

      if ((DisplayState->PortIndex >= 5) || !DisplayState->PortEnable[DisplayState->PortIndex]) {
        continue;
      }

      if ((DisplayState->ConnState.Connector != NULL) &&
          (DisplayState->ConnState.Connector->Preinit != NULL)) {
        Status = DisplayState->ConnState.Connector->Preinit (
                   DisplayState->ConnState.Connector,
                   DisplayState
                   );
        if (EFI_ERROR (Status)) {
          continue;
        }
      }

      DisplayState->CrtcState.CrtcID = DisplayState->ConnState.Type;

      if ((DisplayState->CrtcState.Crtc != NULL) &&
          (DisplayState->CrtcState.Crtc->Preinit != NULL)) {
        Status = DisplayState->CrtcState.Crtc->Preinit (
                   DisplayState->CrtcState.Crtc,
                   DisplayState
                   );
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
        goto ExitCleanup;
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
                      LcdGraphicsExitBootServices,
                      &mGraphicsInstance,
                      &ExitBootServicesEvent
                      );
      if (EFI_ERROR (Status)) {
        DEBUG ((
          DEBUG_ERROR,
          "LcdGraphicsOutputDxeInitialize: Can not install the ExitBootServicesEvent handler. Exit Status=%r\n",
          Status
          ));
        goto ExitCleanup;
      }

      return Status;
    }
  }

ExitCleanup:
  DEBUG ((DEBUG_ERROR, "%s: DisplayPreInit fail (%r) \n", __func__, Status));
  gBS->UninstallMultipleProtocolInterfaces (
         mGraphicsInstance.Handle,
         &gEfiDevicePathProtocolGuid,
         &mGraphicsInstance.DevicePath,
         &gEfiGraphicsOutputProtocolGuid,
         &mGraphicsInstance.Gop,
         NULL
         );
  return Status;
}
