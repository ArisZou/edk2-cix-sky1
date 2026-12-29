/** @file
  DPU Driver for CIX Sky1.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DisplayLib.h>
#include <Library/GpioLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/ClockId.h>
#include <Protocol/ConnectorProtocol.h>
#include <Protocol/CrtcProtocol.h>
#include <Protocol/EdidActive.h>
#include <Protocol/EdidDiscovered.h>
#include <Protocol/PowerId.h>
#include <Protocol/ResetId.h>
#include <Protocol/TypecPhy.h>

#include "DpuPhyTables.h"

#define DPU_MAX_POLL_COUNT         500U
#define DPU_AUX_MAX_POLL_COUNT     1000U
#define DPU_AUX_MAX_DEFER_RETRIES  64U
#define DPU_LT_MAX_TRIES           10U
#define DPU_LT_MAX_CR_LOOP         64U
#define DPU_LT_MAX_EQ_LOOP         5U

#define DPU_CRTC0_BASE             0x14010000U
#define DPU_CRTC1_BASE             0x14080000U
#define DPU_CRTC2_BASE             0x140F0000U
#define DPU_CRTC3_BASE             0x14160000U
#define DPU_CRTC4_BASE             0x141D0000U

#define EDP_CTRL_BASE              0x14140000U
#define EDP_PHY_CDB_BASE           0x1414C000U
#define EDP_PWM_BASE               0x04110000U

#define EDP_GPIO_BLON              154U
#define EDP_GPIO_DIGON             155U

#define USBDP0_CTRL_BASE           0x14060000U
#define USBDP1_CTRL_BASE           0x140D0000U
#define USBDP3_CTRL_BASE           0x141B0000U
#define USBDP4_CTRL_BASE           0x14220000U

typedef struct {
  UINT16  PixelClock;   // in 10 kHz units
  UINT16  HActive;
  UINT16  HBlanking;
  UINT16  HFrontPorch;
  UINT16  HSyncWidth;
  UINT16  VActive;
  UINT16  VBlanking;
  UINT16  VFrontPorch;
  UINT16  VSyncWidth;
  UINT16  Flags;
  UINT16  Reserved[5];
} DPU_DISPLAY_TIMING;

STATIC_ASSERT (sizeof (DPU_DISPLAY_TIMING) == 30, "DPU_DISPLAY_TIMING must be 30 bytes");

typedef struct {
  UINT32   RegBase;
  UINT32   OutCtrl;
  UINT32   InHSize;
  UINT32   OutHSize;
  UINT32   InVSize;
  UINT32   OutVSize;
  UINT32   HScaleTotal;
  UINT32   HScaleActive;
  UINT32   VScaleTotal;
  UINT32   LeftCrop;
  UINT32   RightCrop;
  BOOLEAN  EnSplit;      // +0x2C -> DPU scaler 0xD0 bit 1
  BOOLEAN  EnScaling;    // +0x2D -> DPU scaler 0xD0 bit 0
  BOOLEAN  EnImgEnh;     // +0x2E -> DPU scaler 0xD0 bit 8
  BOOLEAN  RightPart;    // +0x2F -> right-half split phase/crop mode
  BOOLEAN  Enable;       // +0x30
  UINT8    Pad[3];
} DPU_SCALER_CFG;

typedef struct {
  UINT64              BaseAddrRaw;
  BOOLEAN             Initialized;
  UINT64              Reserved0;
  UINT32              RegBase;
  UINT32              DmaAddrLow;
  UINT32              L0Base;
  UINT32              L0Ctrl;
  UINT32              L0HSize;
  UINT32              L0VSize;
  UINT32              L0Stride;
  UINT32              L0AddrLo;
  UINT32              L0AddrHi;
  BOOLEAN             L0Enable;
  UINT32              L1Base;
  UINT32              L1Ctrl;
  UINT32              L1HSize;
  UINT32              L1VSize;
  UINT32              L1Stride;
  UINT32              L1AddrLo;
  UINT32              L1AddrHi;
  BOOLEAN             L1Enable;
  DPU_SCALER_CFG      Scaler0;
  DPU_SCALER_CFG      Scaler1;
  UINT32              MergerBase;
  UINT32              MergerHSize;
  UINT32              MergerVSize;
  BOOLEAN             MergerEnable;
  UINT32              CompizBase;
  UINT32              CompizHSize;
  UINT32              CompizVSize;
  UINT32              CompizCtrl0;
  UINT32              CompizIn0Id;
  UINT32              CompizIn0HSize;
  UINT32              CompizIn0VSize;
  UINT32              CompizIn0HPos;
  UINT32              CompizIn0VPos;
  UINT32              CompizIn0Ctrl;
  UINT32              CompizIn1Id;
  UINT32              CompizIn1HSize;
  UINT32              CompizIn1VSize;
  UINT32              CompizIn1HPos;
  UINT32              CompizIn1VPos;
  UINT32              CompizIn1Ctrl;
  UINT32              TimingBase;
  UINT32              TimingCtrl;
  UINT32              TimingHVActive;
  UINT32              TimingHSync;
  UINT32              TimingVSync;
  UINT32              TimingPol;
  BOOLEAN             DualLink;
  BOOLEAN             TimingTestMode;
  UINT32              DoutBase;
  UINT32              DoutHSize;
  UINT32              DoutVSize;
  UINT32              DoutFormat;
  DPU_DISPLAY_TIMING  *Timing;
  BOOLEAN             UseScaler;
  BOOLEAN             Downscale;
  BOOLEAN             DualPipe;
} DPU_CRTC_PRIVATE;

typedef struct {
  UINT32  Reserved0;
  UINT32  Reserved1[5];
  UINT32  Status;
  UINT64  LinkRate;
  UINT32  LaneCount;
} DPU_LINK_INFO;

typedef struct {
  UINT32              PortId;
  UINT32              RegBase;
  DPU_LINK_INFO       *LinkInfo;
  UINT64              EqLoopCount;
  UINT64              CrCount[4];
  UINT8               LinkRate;
  UINT8               LaneCount;
  UINT8               TrainSet[4];
  UINT32              LtState;
  DPU_DISPLAY_TIMING  *Timing;
  BOOLEAN             EnhancedFrame;
  UINT8               MaxLinkRate;
  UINT8               MaxLaneCount;
  UINT8               TypecLaneCount;
  UINT32              SinkStatus;
  CIX_RESET_PROTOCOL  *ResetProtocol;
  CIX_CLOCK_PROTOCOL  *ClockProtocol;
  UINT8               Dpcd[15];
  TYPEC_PHY_PROTOCOL  *TypecPhy;
  BOOLEAN             DualLink;
  UINT32              LongDelayUs;
  BOOLEAN             PanelQuirk;
  UINT32              PanelId;
} DPU_CONN_PRIVATE;

STATIC DPU_DISPLAY_TIMING  mEdidTimingScratch;

// Exact training pattern lookup tables at VA 0x08fd0 and 0x08fd8.
STATIC CONST UINT8  mCtrlTrainPattern[8] = { 0, 1, 2, 3, 2, 2, 2, 4 };
STATIC CONST UINT8  mDpcdTrainPattern[8] = { 0, 1, 2, 3, 2, 2, 2, 7 };

// -----------------------------------------------------------------------------
// Low-level MMIO & Utility Helpers
// -----------------------------------------------------------------------------

STATIC
UINT32
DptxRead (
  IN UINT32  Base,
  IN UINT32  Offset
  )
{
  return MmioRead32 ((UINTN)(Base + 0x4000U + Offset));
}

STATIC
VOID
DptxWrite (
  IN UINT32  Base,
  IN UINT32  Offset,
  IN UINT32  Value
  )
{
  MmioWrite32 ((UINTN)(Base + 0x4000U + Offset), Value);
}

STATIC
VOID
UsbDpPhyWrite (
  IN UINT32  Base,
  IN UINT32  Offset,
  IN UINT32  Value
  )
{
  MmioWrite32 ((UINTN)(Base + 0xFF00U + Offset), Value);
}

STATIC
UINT32
DpLinkRateToKhz10 (
  IN UINT8  LinkRateCode
  )
{
  if (LinkRateCode == 2U) {
    return 2000000U;
  } else if (LinkRateCode == 4U) {
    return 0x149970U;
  } else if (LinkRateCode == 1U) {
    return 1000000U;
  }

  return (UINT32)LinkRateCode * 27000U;
}

STATIC
UINT8
DpGetLaneStatusBits (
  IN CONST UINT8  *Status,
  IN UINTN        Lane
  )
{
  return (UINT8)((Status[Lane >> 1] >> ((Lane & 1) << 2)) & 0x03U);
}

STATIC
UINT8
DpGetLanePreEmpBits (
  IN CONST UINT8  *Status,
  IN UINTN        Lane
  )
{
  return (UINT8)((Status[Lane >> 1] >> (((Lane & 1) << 2) + 2)) & 0x03U);
}

STATIC
INT32
DpCheckClockRecovery (
  IN CONST UINT8  *LaneStatus,
  IN UINTN        LaneCount
  )
{
  UINTN  Index;

  for (Index = 0; Index < LaneCount; Index++) {
    if (((LaneStatus[Index >> 1] >> ((Index & 1) << 2)) & 0x01U) == 0U) {
      return -1;
    }
  }

  return 0;
}

STATIC
INT32
DpCheckChannelEq (
  IN CONST UINT8  *LaneStatus,
  IN UINT8        AlignStatus,
  IN UINTN        LaneCount
  )
{
  UINTN  Index;

  if ((AlignStatus & 0x01U) == 0U) {
    return -1;
  }

  for (Index = 0; Index < LaneCount; Index++) {
    if (((LaneStatus[Index >> 1] >> ((Index & 1) << 2)) & 0x07U) != 0x07U) {
      return -1;
    }
  }

  return 0;
}

STATIC
VOID
EdpPwmBacklightEnable (
  VOID
  )
{
  UINT32  Reg;

  MmioWrite32 ((UINTN)(EDP_PWM_BASE + 0x28U), 75000U);
  MmioWrite32 ((UINTN)(EDP_PWM_BASE + 0x2CU), 125000U);
  Reg = MmioRead32 ((UINTN)(EDP_PWM_BASE + 0x24U));
  Reg = (Reg & 0xFFFFFFF8U) | 0x00024003U;
  MmioWrite32 ((UINTN)(EDP_PWM_BASE + 0x24U), Reg);
}

// -----------------------------------------------------------------------------
// AUX & I2C-over-AUX Helpers (Stock Register Protocol + Bounded Defer Retries)
// -----------------------------------------------------------------------------

STATIC
INT32
DptxAuxWaitReply (
  IN UINT32  Base
  )
{
  UINT32  Count;
  UINT32  IntrState;
  UINT32  AuxStatus;
  UINT32  ReplyCode;
  INT32   Ret;

  Ret = -1;
  for (Count = 0; Count < DPU_AUX_MAX_POLL_COUNT; Count++) {
    IntrState = DptxRead (Base, 0x130U);
    if ((IntrState & BIT3) != 0U) {
      DEBUG ((DEBUG_INFO, "kDPTX_INTERRUPT_STATE_REPLY_TIMEOUT\n"));
      Ret = -1;
      break;
    }

    if ((IntrState & BIT2) != 0U) {
      AuxStatus = DptxRead (Base, 0x14CU);
      if ((AuxStatus & BIT0) != 0U) {
        Ret = 0;
      } else {
        DEBUG ((DEBUG_INFO, "not kDPTX_AUX_STATUS_REPLY_RECEIVED! error\n"));
        Ret = -2;
      }

      break;
    }

    MicroSecondDelay (1U);
  }

  // Stock unconditionally reads reg 0x140 (AUX reply data count / clear) after polling.
  (VOID)DptxRead (Base, 0x140U);

  if (Ret != 0) {
    return -1;
  }

  ReplyCode = DptxRead (Base, 0x138U);
  if (ReplyCode == 0U) {
    return 0;
  }

  if ((ReplyCode == 2U) || (ReplyCode == 8U)) {
    return 1;
  }

  DEBUG ((DEBUG_INFO, "dptx_aux_wait_ack: can't be here %d\n", ReplyCode));
  return -1;
}

STATIC
INT32
DptxAuxWriteByte (
  IN UINT32  Base,
  IN UINT32  DpcdAddr,
  IN UINT32  Val
  )
{
  UINT32  Retry;
  INT32   Ret;

  DptxWrite (Base, 0x108U, DpcdAddr);
  DptxWrite (Base, 0x104U, Val);

  // Safety guard: bound DEFER retries (stock loops unbounded while Ret == 1).
  for (Retry = 0; Retry < DPU_AUX_MAX_DEFER_RETRIES; Retry++) {
    DptxWrite (Base, 0x100U, 0x800U);
    Ret = DptxAuxWaitReply (Base);
    if (Ret != 1) {
      return Ret;
    }
  }

  return -1;
}

STATIC
INT32
DptxAuxWrite (
  IN UINT32       Base,
  IN UINT32       DpcdAddr,
  IN CONST UINT8  *Buf,
  IN UINT32       Len
  )
{
  UINT32  Index;
  UINT32  Cmd;
  UINT32  Retry;
  INT32   Ret;

  if (Len == 0U) {
    return 0;
  }

  DptxWrite (Base, 0x108U, DpcdAddr);
  for (Index = 0; Index < Len; Index++) {
    DptxWrite (Base, 0x104U, Buf[Index]);
  }

  Cmd = (Len - 1U) + 0x800U;
  Ret = -1;
  // Safety guard: bound DEFER retries (stock loops unbounded while Ret == 1).
  for (Retry = 0; Retry < DPU_AUX_MAX_DEFER_RETRIES; Retry++) {
    DptxWrite (Base, 0x100U, Cmd);
    Ret = DptxAuxWaitReply (Base);
    if (Ret != 1) {
      break;
    }
  }

  return (Ret == 0) ? 0 : -1;
}

STATIC
INT32
DptxAuxRead (
  IN  UINT32  Base,
  IN  UINT32  DpcdAddr,
  OUT UINT8   *Buf,
  IN  UINT32  Len
  )
{
  UINT32  Cmd;
  UINT32  Index;
  UINT32  Retry;
  INT32   Ret;

  if (Len == 0U) {
    return 0;
  }

  Cmd = (Len - 1U) + 0x900U;
  Ret = -1;
  // Safety guard: bound DEFER retries (stock loops unbounded while Ret == 1).
  for (Retry = 0; Retry < DPU_AUX_MAX_DEFER_RETRIES; Retry++) {
    DptxWrite (Base, 0x108U, DpcdAddr);
    DptxWrite (Base, 0x100U, Cmd);
    Ret = DptxAuxWaitReply (Base);
    if (Ret != 1) {
      break;
    }
  }

  if (Ret == 0) {
    for (Index = 0; Index < Len; Index++) {
      Buf[Index] = (UINT8)DptxRead (Base, 0x134U);
    }

    return 0;
  }

  return -1;
}

STATIC
VOID
DptxAuxI2c (
  IN     UINT32  Base,
  IN     UINT32  Request,
  IN     UINT32  I2cAddr,
  IN OUT UINT8   *Buf,
  IN     UINT32  Len
  )
{
  UINT32   Cmd;
  UINT32   Index;
  UINT32   Retry;
  INT32    Ret;
  BOOLEAN  IsRead;

  DptxWrite (Base, 0x108U, I2cAddr);
  IsRead = FALSE;
  Cmd    = 0U;

  if (Request == 1U) {
    Cmd    = (Len == 0U) ? 0x1100U : (Len + 0xFFU);
    IsRead = TRUE;
  } else if (Request == 4U) {
    if (Len == 0U) {
      Cmd = 0x1400U;
    } else {
      Cmd = Len + 0x3FFU;
      for (Index = 0; Index < Len; Index++) {
        DptxWrite (Base, 0x104U, Buf[Index]);
      }
    }
  } else if (Request == 5U) {
    Cmd    = (Len == 0U) ? 0x1500U : (Len + 0x4FFU);
    IsRead = TRUE;
  }

  Ret = -1;
  // Safety guard: bound DEFER retries (stock loops unbounded while Ret == 1).
  for (Retry = 0; Retry < DPU_AUX_MAX_DEFER_RETRIES; Retry++) {
    DptxWrite (Base, 0x100U, Cmd);
    Ret = DptxAuxWaitReply (Base);
    if (Ret != 1) {
      break;
    }
  }

  if (Ret == -1) {
    DEBUG ((DEBUG_INFO, "dptx_aux_i2c failed\n"));
  } else if (IsRead && (Len != 0U)) {
    for (Index = 0; Index < Len; Index++) {
      Buf[Index] = (UINT8)DptxRead (Base, 0x134U);
    }
  }
}

// -----------------------------------------------------------------------------
// EDID Parsing & Protocol Installation
// -----------------------------------------------------------------------------

STATIC
EFI_STATUS
EdidInstallProtocol (
  IN UINT8  *EdidData
  )
{
  EFI_EDID_DISCOVERED_PROTOCOL  *EdidDiscovered;
  EFI_EDID_ACTIVE_PROTOCOL      *EdidActive;
  EFI_HANDLE                    Handle;
  EFI_STATUS                    Status;

  if (EdidData == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Handle         = NULL;
  EdidDiscovered = (EFI_EDID_DISCOVERED_PROTOCOL *)AllocatePool (sizeof (EFI_EDID_DISCOVERED_PROTOCOL) + 0x80U);
  if (EdidDiscovered == NULL) {
    DEBUG ((DEBUG_ERROR, "AllocatePool Error!\n[Fun]:%a\n[Line]:%d\n", __func__, __LINE__));
    return EFI_OUT_OF_RESOURCES;
  }

  EdidActive = (EFI_EDID_ACTIVE_PROTOCOL *)AllocatePool (sizeof (EFI_EDID_ACTIVE_PROTOCOL) + 0x80U);
  if (EdidActive == NULL) {
    // Safety fix over stock: avoid leaking EdidDiscovered if second allocation fails.
    FreePool (EdidDiscovered);
    DEBUG ((DEBUG_ERROR, "AllocatePool Error!\n[Fun]:%a\n[Line]:%d\n", __func__, __LINE__));
    return EFI_OUT_OF_RESOURCES;
  }

  EdidDiscovered->SizeOfEdid = 0x80U;
  EdidDiscovered->Edid       = (UINT8 *)(EdidDiscovered + 1);
  EdidActive->SizeOfEdid     = 0x80U;
  EdidActive->Edid           = (UINT8 *)(EdidActive + 1);

  CopyMem (EdidDiscovered->Edid, EdidData, 0x80U);
  CopyMem (EdidActive->Edid, EdidData, 0x80U);

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiEdidDiscoveredProtocolGuid,
                  EdidDiscovered,
                  &gEfiEdidActiveProtocolGuid,
                  EdidActive,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    FreePool (EdidDiscovered);
    FreePool (EdidActive);
    DEBUG ((DEBUG_ERROR, "Edid discovered protocol can not install!\n[Fun]:%a\n[Line]:%d\n", __func__, __LINE__));
    return Status;
  }

  return Status;
}

STATIC
EFI_STATUS
EdidGetTimingByIndex (
  IN  UINT32              ModeIndex,
  IN  CONST UINT8         *Edid,
  OUT DPU_DISPLAY_TIMING  **TimingOut
  )
{
  UINTN                     StdIdx;
  UINTN                     ValidCount;
  UINTN                     ByteIdx;
  UINTN                     BitIdx;
  UINTN                     Offset;
  BOOLEAN                   Matched;
  CONST DPU_DISPLAY_TIMING  *StdMode;
  UINT32                    StdH;
  UINT32                    StdV;
  UINT8                     B0;
  UINT8                     B1;
  UINT32                    Aspect;
  UINTN                     DtdTarget;
  UINT32                    DtdIdx;
  UINT16                    ValidDtd;
  CONST UINT8               *Dtd;
  UINT16                    PixelClock;

  if ((Edid == NULL) || (TimingOut == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  // First scan the 3 standard/fallback modes (640x480, 800x600, 1920x1080 @ 60 Hz)
  // against EDID Established Timings (bytes 0x23..0x25) and Standard Timings (0x26..0x35).
  ValidCount = 0;
  for (StdIdx = 0; StdIdx < ARRAY_SIZE (mDpuFallbackModes); StdIdx++) {
    StdMode = (CONST DPU_DISPLAY_TIMING *)(CONST VOID *)mDpuFallbackModes[StdIdx];
    Matched = FALSE;

    for (ByteIdx = 0; (ByteIdx < 3U) && !Matched; ByteIdx++) {
      for (BitIdx = 0; BitIdx < 8U; BitIdx++) {
        if (((Edid[0x23U + ByteIdx] >> BitIdx) & 1U) != 0U) {
          if ((mEdidEstablishedTimings[ByteIdx][BitIdx].HActive == StdMode->HActive) &&
              (mEdidEstablishedTimings[ByteIdx][BitIdx].VActive == StdMode->VActive) &&
              (mEdidEstablishedTimings[ByteIdx][BitIdx].Refresh == 60U))
          {
            Matched = TRUE;
            break;
          }
        }
      }
    }

    if (!Matched) {
      for (Offset = 0x26U; Offset < 0x36U; Offset += 2U) {
        B0 = Edid[Offset];
        B1 = Edid[Offset + 1U];
        if ((B0 == 1U) && (B1 == 1U)) {
          continue;
        }

        StdH   = ((UINT32)B0 + 31U) << 3;
        Aspect = (UINT32)(B1 >> 6);
        if (Aspect == 0U) {
          StdV = (StdH * 10U) >> 4;
          if ((StdH == 1360U) && (StdV == 765U)) {
            StdV = 768U;
          }
        } else if (Aspect == 1U) {
          StdV = (StdH * 3U) >> 2;
        } else if (Aspect == 2U) {
          StdV = (StdH * 4U) / 5U;
          if ((StdH == 1360U) && (StdV == 765U)) {
            StdV = 768U;
          }
        } else {
          StdV = (StdH * 9U) >> 4;
          if ((StdH == 1360U) && (StdV == 765U)) {
            StdV = 768U;
          }
        }

        if ((StdH == StdMode->HActive) &&
            (StdV == StdMode->VActive) &&
            ((B1 & 0x1FU) == 0U))
        {
          Matched = TRUE;
          break;
        }
      }
    }

    if (Matched) {
      if (ValidCount == ModeIndex) {
        *TimingOut = (DPU_DISPLAY_TIMING *)StdMode;
        return EFI_SUCCESS;
      }

      ValidCount++;
    }
  }

  // Remaining indices come from Detailed Timing Descriptors (DTD 0..3 at 0x36..0x7D).
  DtdTarget = (UINTN)ModeIndex - ValidCount;
  if (DtdTarget > 3U) {
    return EFI_INVALID_PARAMETER;
  }

  ValidDtd = 0U;
  for (DtdIdx = 0; DtdIdx < 4U; DtdIdx++) {
    // Stock skips DTD 0 if its pixel clock is 100 (1 MHz quirk).
    if ((DtdIdx == 0U) && (((UINT16)Edid[0x36U] | ((UINT16)Edid[0x37U] << 8)) == 100U)) {
      continue;
    }

    Dtd        = Edid + 0x36U + (DtdIdx * 0x12U);
    PixelClock = (UINT16)(Dtd[0] | ((UINT16)Dtd[1] << 8));
    if (PixelClock == 0U) {
      continue;
    }

    if ((Dtd[0x11] & 0x18U) != 0x18U) {
      DEBUG ((DEBUG_INFO, "EDID detailed timing with unsupported sync scheme found - not processing.\n"));
      continue;
    }

    if ((Dtd[0x11] & 0x60U) != 0U) {
      DEBUG ((DEBUG_INFO, "EDID detailed timing with unsupported stereo mode found - not processing.\n"));
      continue;
    }

    if (ValidDtd == (UINT16)DtdTarget) {
      ZeroMem (&mEdidTimingScratch, sizeof (mEdidTimingScratch));
      mEdidTimingScratch.PixelClock  = PixelClock;
      mEdidTimingScratch.HActive     = (UINT16)(((Dtd[0x04] & 0xF0U) << 4) + Dtd[0x02]);
      mEdidTimingScratch.VActive     = (UINT16)(((Dtd[0x07] & 0xF0U) << 4) + Dtd[0x05]);
      mEdidTimingScratch.HBlanking   = (UINT16)(((Dtd[0x04] & 0x0FU) << 8) + Dtd[0x03]);
      mEdidTimingScratch.VBlanking   = (UINT16)(((Dtd[0x07] & 0x0FU) << 8) + Dtd[0x06]);
      mEdidTimingScratch.HFrontPorch = (UINT16)(((Dtd[0x0B] & 0xC0U) << 2) + Dtd[0x08]);
      mEdidTimingScratch.HSyncWidth  = (UINT16)(((Dtd[0x0B] & 0x30U) << 4) + Dtd[0x09]);
      mEdidTimingScratch.VFrontPorch = (UINT16)(((Dtd[0x0B] & 0x0CU) << 2) + (Dtd[0x0A] >> 4));
      mEdidTimingScratch.VSyncWidth  = (UINT16)(((Dtd[0x0B] & 0x03U) << 4) | (Dtd[0x0A] & 0x0FU));
      if ((Dtd[0x11] & 0x02U) == 0U) {
        mEdidTimingScratch.Flags |= 0x100U;
      }

      if ((Dtd[0x11] & 0x04U) == 0U) {
        mEdidTimingScratch.Flags |= 0x200U;
      }

      if ((Dtd[0x11] & 0x80U) != 0U) {
        mEdidTimingScratch.Flags |= 0x001U;
      }

      *TimingOut = &mEdidTimingScratch;
      return EFI_SUCCESS;
    }

    ValidDtd++;
  }

  return EFI_INVALID_PARAMETER;
}

STATIC
UINT32
EdidCountModes (
  IN CONST UINT8  *Edid
  )
{
  UINT32              Count;
  DPU_DISPLAY_TIMING  *Timing;

  Count = 0;
  while (!EFI_ERROR (EdidGetTimingByIndex (Count, Edid, &Timing))) {
    Count++;
  }

  DEBUG ((DEBUG_INFO, "Found %d video modes supported by driver in monitor EDID.\n", Count));
  return Count;
}

STATIC
UINT32
EdidGetPanelId (
  IN CONST UINT8  *Edid
  )
{
  UINT32  PanelId;

  PanelId = ((UINT32)Edid[9] << 16) | ((UINT32)Edid[8] << 24) |
            ((UINT32)Edid[10] | ((UINT32)Edid[11] << 8));
  DEBUG ((DEBUG_INFO, "Panel id %d.\n", PanelId));
  return PanelId;
}

STATIC
VOID
DpReadEdidOverAux (
  IN  UINT32   RegBase,
  OUT UINT8    *Edid,
  IN  BOOLEAN  StopAfterBlock1
  )
{
  UINT8   OffsetBuf[8];
  UINT32  Offset;
  UINT32  ExtBlocks;
  UINT32  LastChunkOffset;

  OffsetBuf[0] = 0;
  DptxAuxI2c (RegBase, 4U, 0x50U, OffsetBuf, 0U);
  OffsetBuf[0] = 0;
  DptxAuxI2c (RegBase, 4U, 0x50U, OffsetBuf, 1U);
  DptxAuxI2c (RegBase, 5U, 0x50U, OffsetBuf, 0U);

  for (Offset = 0; Offset < 0x80U; Offset += 0x10U) {
    DptxAuxI2c (RegBase, 5U, 0x50U, Edid + Offset, 0x10U);
  }

  LastChunkOffset = 0x70U;
  ExtBlocks       = Edid[0x7E];
  if (ExtBlocks > 0U) {
    for (Offset = 0x80U; Offset < 0x100U; Offset += 0x10U) {
      DptxAuxI2c (RegBase, 5U, 0x50U, Edid + Offset, 0x10U);
    }

    LastChunkOffset = 0xF0U;
  }

  if (StopAfterBlock1) {
    DptxAuxI2c (RegBase, 1U, 0x50U, Edid + LastChunkOffset, 0U);
  }

  if (ExtBlocks > 1U) {
    OffsetBuf[0] = 0;
    DptxAuxI2c (RegBase, 4U, 0x30U, OffsetBuf, 0U);
    OffsetBuf[0] = 1;
    DptxAuxI2c (RegBase, 4U, 0x30U, OffsetBuf, 1U);
    OffsetBuf[0] = 0;
    DptxAuxI2c (RegBase, 4U, 0x50U, OffsetBuf, 1U);
    for (Offset = 0x100U; Offset < 0x180U; Offset += 0x10U) {
      DptxAuxI2c (RegBase, 5U, 0x50U, Edid + Offset, 0x10U);
    }

    LastChunkOffset = 0x170U;
  }

  if (ExtBlocks > 2U) {
    for (Offset = 0x180U; Offset < 0x200U; Offset += 0x10U) {
      DptxAuxI2c (RegBase, 5U, 0x50U, Edid + Offset, 0x10U);
    }

    LastChunkOffset = 0x1F0U;
  }

  if (!StopAfterBlock1) {
    DptxAuxI2c (RegBase, 1U, 0x50U, Edid + LastChunkOffset, 0U);
  }
}

// -----------------------------------------------------------------------------
// eDP & USB-DP PHY Helpers (Using DpuPhyTables.h)
// -----------------------------------------------------------------------------

STATIC
INT32
EdpPhyWaitCdbReady (
  VOID
  )
{
  UINT32  Count;

  for (Count = 0; Count < 100U; Count++) {
    if ((MmioRead32 ((UINTN)(EDP_PHY_CDB_BASE + 0x0CU)) & 1U) != 0U) {
      return 0;
    }

    MicroSecondDelay (5U);
  }

  DEBUG ((DEBUG_INFO, "[INIT] cdb ready timeout\n"));
  return 4;
}

STATIC
UINT32
EdpPhyCdbRead (
  IN UINT32  Addr
  )
{
  if (EdpPhyWaitCdbReady () == 0) {
    MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x00U), Addr);
    MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x08U), 2U);
    MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x18U), 1U);
    if (EdpPhyWaitCdbReady () == 0) {
      return MmioRead32 ((UINTN)(EDP_PHY_CDB_BASE + 0x10U));
    }
  }

  return 0U;
}

STATIC
VOID
EdpPhyCdbWrite (
  IN UINT32  Addr,
  IN UINT32  Value
  )
{
  if (EdpPhyWaitCdbReady () == 0) {
    MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x00U), Addr);
    MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x04U), Value & 0xFFFFU);
    MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x08U), 3U);
    MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x18U), 1U);
  }
}

STATIC
VOID
EdpPhyApplyTable (
  IN CONST DPU_PHY_REG_ENTRY  *Table,
  IN UINTN                    Count
  )
{
  UINTN  Index;

  for (Index = 0; Index < Count; Index++) {
    EdpPhyCdbWrite (Table[Index].Word1, Table[Index].Word2);
  }
}

STATIC
VOID
EdpPhyPwrStateAck (
  IN UINT32  TargetState
  )
{
  UINT32  Count;

  for (Count = 0; Count < 0x32U; Count++) {
    if ((MmioRead32 ((UINTN)(EDP_PHY_CDB_BASE + 0x64U)) & 0x1FU) == TargetState) {
      return;
    }

    MicroSecondDelay (1U);
  }

  DEBUG ((DEBUG_INFO, "[INIT] pwr state ack timeout\n"));
}

STATIC
VOID
UsbDpPhyPwrStateAck (
  IN UINT32  Base,
  IN UINT32  TargetState
  )
{
  UINT32  Count;

  for (Count = 0; Count < 0x32U; Count++) {
    if ((MmioRead32 ((UINTN)(Base + 0xFF64U)) & 0x1FU) == TargetState) {
      return;
    }

    MicroSecondDelay (1U);
  }

  DEBUG ((DEBUG_ERROR, "%a timeout! loop_cn = %d \n", "UsbDpPhyPwrStateAck", 0x32));
}

// -----------------------------------------------------------------------------
// Link Training Helpers
// -----------------------------------------------------------------------------

STATIC
VOID
DptxSetTrainingPattern (
  IN DPU_CONN_PRIVATE  *ConnPriv,
  IN UINT32            Pattern
  )
{
  UINT32  CtrlPattern;
  UINT32  DpcdPattern;
  INT32   Ret;

  if (Pattern >= ARRAY_SIZE (mCtrlTrainPattern)) {
    Pattern = 0U;
  }

  CtrlPattern = mCtrlTrainPattern[Pattern];
  DpcdPattern = mDpcdTrainPattern[Pattern];
  if (Pattern != 0U) {
    DpcdPattern |= 0x20U;
  }

  DptxWrite (ConnPriv->RegBase, 0x0CU, CtrlPattern);
  Ret = DptxAuxWriteByte (ConnPriv->RegBase, 0x102U, DpcdPattern);
  if (Ret < 0) {
    DEBUG ((DEBUG_WARN, "faiied to set DP_TRAINING_PATTERN_SET\n"));
  }
}

STATIC
VOID
DptxReduceLinkRate (
  IN DPU_CONN_PRIVATE  *ConnPriv
  )
{
  DptxSetTrainingPattern (ConnPriv, 0U);
  ConnPriv->LtState = 4U;
  DEBUG ((DEBUG_WARN, "DptxReduceLinkRate \n"));
}

STATIC
VOID
UsbDpReduceLinkRate (
  IN DPU_CONN_PRIVATE  *ConnPriv
  )
{
  DptxSetTrainingPattern (ConnPriv, 0U);
  ConnPriv->LtState = 4U;
  DEBUG ((DEBUG_WARN, "UsbDpReduceLinkRate \n"));
}

STATIC
VOID
DpUpdateTrainSet (
  IN  DPU_CONN_PRIVATE  *ConnPriv,
  IN  CONST UINT8       *AdjustReq,
  OUT UINT32            *LastSwingOut  OPTIONAL,
  OUT UINT32            *LastPreEmpOut OPTIONAL
  )
{
  UINTN   Lane;
  UINT32  Swing;
  UINT32  PreEmp;
  UINT8   Val;

  Swing  = 0U;
  PreEmp = 0U;

  for (Lane = 0; Lane < ConnPriv->LaneCount; Lane++) {
    Swing  = DpGetLaneStatusBits (AdjustReq, Lane);
    PreEmp = DpGetLanePreEmpBits (AdjustReq, Lane);
    Val    = (UINT8)((PreEmp << 3) | Swing);
    if (Swing == 3U) {
      Val |= 0x04U;
    }

    if (PreEmp == 3U) {
      Val |= 0x20U;
    }

    ConnPriv->TrainSet[Lane] = Val;
  }

  if (LastSwingOut != NULL) {
    *LastSwingOut = Swing;
  }

  if (LastPreEmpOut != NULL) {
    *LastPreEmpOut = PreEmp;
  }
}

STATIC
VOID
EdpSetPhyVoltages (
  IN DPU_CONN_PRIVATE  *ConnPriv,
  IN CONST UINT8       *AdjustReq
  )
{
  UINT32  Swing;
  UINT32  PreEmp;
  UINT32  Idx;
  UINT32  Val0;
  UINT32  Val1;
  UINT32  Val2;
  UINT32  Val3;
  UINT32  LaneCtrl;
  UINT32  LaneIdx;

  STATIC CONST UINT32  LaneCtrlAddr[4] = { 0x41E7U, 0x43E7U, 0x45E7U, 0x47E7U };
  STATIC CONST UINT32  LaneBase[4]     = { 0x4000U, 0x4200U, 0x4400U, 0x4600U };

  DpUpdateTrainSet (ConnPriv, AdjustReq, &Swing, &PreEmp);
  Idx = (PreEmp + (Swing * 4U)) & 0x0FU;
  DEBUG ((DEBUG_INFO, "set phy voltages index: %x \n", Idx));

  Val0 = mDpVoltageSwingTable[Idx][0];
  Val1 = mDpVoltageSwingTable[Idx][1];
  Val2 = mDpVoltageSwingTable[Idx][2];
  Val3 = mDpVoltageSwingTable[Idx][3];

  for (LaneIdx = 0; LaneIdx < 4U; LaneIdx++) {
    LaneCtrl = EdpPhyCdbRead (LaneCtrlAddr[LaneIdx]) & 0xFFFFU;
    EdpPhyCdbWrite (LaneCtrlAddr[LaneIdx], LaneCtrl | 1U);
    EdpPhyCdbWrite (LaneBase[LaneIdx] + 0x40U, Val0);
    EdpPhyCdbWrite (LaneBase[LaneIdx] + 0xC6U, Val1);
    EdpPhyCdbWrite (LaneBase[LaneIdx] + 0x50U, Val2);
    EdpPhyCdbWrite (LaneBase[LaneIdx] + 0x4CU, Val3);
    EdpPhyCdbWrite (LaneCtrlAddr[LaneIdx], LaneCtrl & 0xFFFEU);
  }
}

STATIC
VOID
DpTrainingCrIntervalDelay (
  IN CONST UINT8  *Dpcd
  )
{
  UINT32  Interval;

  Interval = Dpcd[0x0E] & 0x7FU;
  if (Interval > 4U) {
    DEBUG ((DEBUG_WARN, "AUX interval %d, out of range (max 4)\n", Interval));
  }

  if ((Interval == 0U) || (Dpcd[0] > 0x13U)) {
    MicroSecondDelay (400U);
  } else {
    MicroSecondDelay (Interval * 4U);
  }
}

STATIC
VOID
DpTrainingEqIntervalDelay (
  IN UINT8   TrainingAuxRdInterval,
  IN UINT32  UnitUs
  )
{
  UINT32  Interval;

  Interval = TrainingAuxRdInterval & 0x7FU;
  if (Interval > 4U) {
    DEBUG ((DEBUG_WARN, "AUX interval %d, out of range (max 4)\n", Interval));
  }

  if (Interval == 0U) {
    MicroSecondDelay (400U);
  } else {
    MicroSecondDelay (Interval * UnitUs);
  }
}

STATIC
VOID
DpProgramStream (
  IN DPU_CONN_PRIVATE  *ConnPriv
  )
{
  DPU_LINK_INFO       *LinkInfo;
  DPU_DISPLAY_TIMING  *Timing;
  UINT32              RegBase;
  UINT32              LinkKhz10;
  UINT32              MaxRate;
  UINT32              LinkBwKbps;
  UINT32              Nvid;
  UINT32              Mvid;
  UINT32              MvidInt;
  UINT32              MvidFrac;
  UINT32              TuSize;
  INT32               DataPerTu;
  UINT32              LaneCount;

  LinkInfo = ConnPriv->LinkInfo;
  Timing   = ConnPriv->Timing;
  RegBase  = ConnPriv->RegBase;

  DptxWrite (RegBase, 0x844U, 0x20U);
  DptxWrite (RegBase, 0x848U, 0U);

  LinkKhz10 = DpLinkRateToKhz10 ((UINT8)LinkInfo->LinkRate);
  MaxRate   = (UINT32)(((UINT64)(LinkInfo->LaneCount & 0xFFU) * (UINT64)LinkKhz10 * 8ULL) / 24ULL);
  if (MaxRate < Timing->PixelClock) {
    ConnPriv->SinkStatus = 0xFFFFFFFFU;
    return;
  }

  ConnPriv->SinkStatus = 1U;
  DptxWrite (RegBase, 0x850U, 0x40U);

  LinkBwKbps = (LinkKhz10 * LinkInfo->LaneCount) / 1000U;
  Nvid       = (LinkBwKbps != 0U) ? (((UINT32)Timing->PixelClock * 30U * 64U) / LinkBwKbps) : 0U;
  MvidInt    = Nvid / 1000U;
  MvidFrac   = ((Nvid - (MvidInt * 1000U)) * 16U) / 1000U;
  DptxWrite (RegBase, 0x850U, ((MvidInt & 0xFFU) << 16) | (MvidFrac << 24) | 0x40U);

  DptxWrite (RegBase, 0x820U, (UINT32)Timing->HActive + (UINT32)Timing->HBlanking);
  DptxWrite (RegBase, 0x824U, (UINT32)Timing->VActive + (UINT32)Timing->VBlanking);
  DptxWrite (RegBase, 0x828U, 3U);
  DptxWrite (RegBase, 0x82CU, (UINT32)Timing->HSyncWidth);
  DptxWrite (RegBase, 0x830U, (UINT32)Timing->VSyncWidth);
  DptxWrite (RegBase, 0x834U, (UINT32)Timing->HActive);
  DptxWrite (RegBase, 0x838U, (UINT32)Timing->VActive);
  DptxWrite (RegBase, 0x83CU, (UINT32)Timing->HBlanking - (UINT32)Timing->HFrontPorch);
  DptxWrite (RegBase, 0x840U, (UINT32)Timing->VBlanking - (UINT32)Timing->VFrontPorch);

  LaneCount = LinkInfo->LaneCount & 0xFFU;
  TuSize    = (LaneCount != 0U) ? (((LaneCount - 1U) + (((UINT32)Timing->HActive * 24U) >> 3)) / LaneCount) : 0U;
  DptxWrite (RegBase, 0x85CU, TuSize);

  DataPerTu = (INT32)LinkKhz10 / 40;
  Mvid      = (Timing->PixelClock != 0U)
              ? (UINT32)(((INT32)Timing->HBlanking * DataPerTu * 9) / ((INT32)Timing->PixelClock * 10))
              : 0U;

  DEBUG ((DEBUG_INFO, "trilin_dp_encoder_mode_set_stream %d, %d, %d\n", Timing->HBlanking, LinkKhz10, Timing->PixelClock));
  DptxWrite (RegBase, 0x808U, Mvid);

  if ((((UINT32)Timing->PixelClock * 10U) - 0x927C1U) <= 0x927BEU) {
    DptxWrite (RegBase, 0x858U, 2U);
  }

  DptxWrite (RegBase, 0x800U, 1U);
}

// -----------------------------------------------------------------------------
// DPU CRTC Callbacks
// -----------------------------------------------------------------------------

STATIC
VOID
DpuScalerConfig (
  IN DPU_SCALER_CFG  *Scaler
  )
{
  UINT32  InW;
  UINT32  OutW;
  UINT32  InH;
  UINT32  OutH;
  UINT32  HTap;
  UINT32  VTap;
  UINT32  RegBase;
  UINT32  CropReg;
  UINT32  HScaleTotal;
  UINT32  HScaleActive;
  UINT32  HSum;

  RegBase = Scaler->RegBase;
  InW     = Scaler->InHSize;
  OutW    = Scaler->OutHSize;
  InH     = Scaler->InVSize;
  OutH    = Scaler->OutVSize;

  if (OutW < InW) {
    if ((OutW + (OutW >> 1)) < InW) {
      if ((OutW * 2U) < InW) {
        HTap = (((OutW * 2U) + ((OutW * 3U) >> 2)) < InW) ? 0x66U : 0x65U;
      } else {
        HTap = 0x64U;
      }
    } else {
      HTap = 0x63U;
    }
  } else {
    HTap = 0x62U;
  }

  if (OutH < InH) {
    if ((OutH + (OutH >> 1)) < InH) {
      if ((OutH * 2U) < InH) {
        VTap = (((OutH * 2U) + ((OutH * 3U) >> 2)) < InH) ? 0x6E0000U : 0x6D0000U;
      } else {
        VTap = 0x6C0000U;
      }
    } else {
      VTap = 0x6B0000U;
    }
  } else {
    VTap = 0x6A0000U;
  }

  MmioWrite32 ((UINTN)(RegBase + 0xDCU), HTap | VTap);
  MmioWrite32 ((UINTN)(RegBase + 0xE0U), ((Scaler->InVSize & 0x1FFFU) << 16) | (Scaler->InHSize & 0x1FFFU));

  if (!Scaler->RightPart || (Scaler->InHSize == Scaler->OutHSize)) {
    MmioWrite32 ((UINTN)(RegBase + 0xE4U), ((Scaler->OutVSize & 0x1FFFU) << 16) | (Scaler->OutHSize & 0x1FFFU));
    CropReg = ((Scaler->RightCrop & 0xFFFU) << 16) | (Scaler->LeftCrop & 0xFFFU);
  } else if (!Scaler->EnImgEnh) {
    MmioWrite32 ((UINTN)(RegBase + 0xE4U), ((Scaler->OutVSize & 0x1FFFU) << 16) | ((Scaler->OutHSize - Scaler->LeftCrop) & 0x1FFFU));
    CropReg = (Scaler->RightCrop & 0xFFFU) << 16;
  } else {
    MmioWrite32 ((UINTN)(RegBase + 0xE4U), ((Scaler->OutVSize & 0x1FFFU) << 16) | (((Scaler->OutHSize + 1U) - Scaler->LeftCrop) & 0x1FFFU));
    CropReg = ((Scaler->RightCrop & 0xFFFU) << 16) + 1U;
  }

  MmioWrite32 ((UINTN)(RegBase + 0xE8U), CropReg);

  HScaleTotal  = Scaler->HScaleTotal;
  HScaleActive = Scaler->HScaleActive;
  HSum         = HScaleTotal;
  if (Scaler->RightPart) {
    UINT32  PhaseDiff;

    PhaseDiff = ((HScaleActive + Scaler->LeftCrop) - Scaler->OutHSize) - (Scaler->EnImgEnh ? 1U : 0U);
    HSum      = HScaleTotal + ((PhaseDiff * 2U) * HScaleTotal) - (((HScaleTotal - Scaler->InHSize) * HScaleActive) * 2U);
  }

  MmioWrite32 ((UINTN)(RegBase + 0xF0U), (HScaleActive != 0U) ? ((HSum << 15) / HScaleActive) : 0U);
  MmioWrite32 ((UINTN)(RegBase + 0xF4U), (HScaleActive != 0U) ? ((HScaleTotal << 16) / HScaleActive) : 0U);
  MmioWrite32 ((UINTN)(RegBase + 0xF8U), (Scaler->OutVSize != 0U) ? ((Scaler->VScaleTotal << 15) / Scaler->OutVSize) : 0U);
  MmioWrite32 ((UINTN)(RegBase + 0xFCU), (Scaler->OutVSize != 0U) ? ((Scaler->VScaleTotal << 16) / Scaler->OutVSize) : 0U);
  MmioWrite32 (
    (UINTN)(RegBase + 0xD0U),
    (Scaler->EnScaling ? 1U : 0U) |
    ((Scaler->EnSplit ? 1U : 0U) << 1) |
    ((Scaler->EnImgEnh ? 1U : 0U) << 8)
    );
  MmioWrite32 ((UINTN)(RegBase + 0x80U), Scaler->OutCtrl);
}

STATIC
EFI_STATUS
EFIAPI
DpuPreInit (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  EFI_STATUS          Status;
  CIX_CLOCK_PROTOCOL  *ClockProtocol;
  CIX_POWER_PROTOCOL  *PowerProtocol;
  CIX_RESET_PROTOCOL  *ResetProtocol;
  DPU_CRTC_PRIVATE    *CrtcPriv;
  UINT64              BaseAddr;

  if (DisplayState == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&ClockProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate cix clock Protocol %r\n", __func__, Status));
    return Status;
  }

  Status = gBS->LocateProtocol (&gCixPowerProtocolGuid, NULL, (VOID **)&PowerProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate cix power Protocol %r\n", __func__, Status));
    return Status;
  }

  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&ResetProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate cix reset Protocol %r\n", __func__, Status));
    return Status;
  }

  CrtcPriv = AllocateZeroPool (sizeof (DPU_CRTC_PRIVATE));
  if (CrtcPriv == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  switch (DisplayState->CrtcState.CrtcID) {
    case 0:
      ClockProtocol->ClockEnable (CLK_TREE_DPU_CLK);
      ClockProtocol->RateSet (CLK_TREE_DPU0_ACLK, 600000000ULL);
      ClockProtocol->ClockEnable (CLK_TREE_DPU0_ACLK);
      PowerProtocol->PowerDomainPowerOn (PD_DPU0);
      MicroSecondDelay (100U);
      ResetProtocol->ResetDeassert (DPU_RESET0_N);
      BaseAddr = DPU_CRTC0_BASE;
      break;

    case 1:
      ClockProtocol->ClockEnable (CLK_TREE_DPU_CLK);
      ClockProtocol->RateSet (CLK_TREE_DPU1_ACLK, 600000000ULL);
      ClockProtocol->ClockEnable (CLK_TREE_DPU1_ACLK);
      PowerProtocol->PowerDomainPowerOn (PD_DPU1);
      MicroSecondDelay (100U);
      ResetProtocol->ResetDeassert (DPU_RESET1_N);
      BaseAddr = DPU_CRTC1_BASE;
      break;

    case 2:
      ClockProtocol->ClockEnable (CLK_TREE_DPU_CLK);
      ClockProtocol->RateSet (CLK_TREE_DPU2_ACLK, 600000000ULL);
      ClockProtocol->ClockEnable (CLK_TREE_DPU2_ACLK);
      PowerProtocol->PowerDomainPowerOn (PD_DPU2);
      MicroSecondDelay (100U);
      ResetProtocol->ResetDeassert (DPU_RESET2_N);
      BaseAddr = DPU_CRTC2_BASE;
      break;

    case 3:
      ClockProtocol->ClockEnable (CLK_TREE_DPU_CLK);
      ClockProtocol->RateSet (CLK_TREE_DPU3_ACLK, 600000000ULL);
      ClockProtocol->ClockEnable (CLK_TREE_DPU3_ACLK);
      PowerProtocol->PowerDomainPowerOn (PD_DPU3);
      MicroSecondDelay (100U);
      ResetProtocol->ResetDeassert (DPU_RESET3_N);
      BaseAddr = DPU_CRTC3_BASE;
      break;

    case 4:
      ClockProtocol->ClockEnable (CLK_TREE_DPU_CLK);
      ClockProtocol->RateSet (CLK_TREE_DPU4_ACLK, 600000000ULL);
      ClockProtocol->ClockEnable (CLK_TREE_DPU4_ACLK);
      PowerProtocol->PowerDomainPowerOn (PD_DPU4);
      MicroSecondDelay (100U);
      ResetProtocol->ResetDeassert (DPU_RESET4_N);
      BaseAddr = DPU_CRTC4_BASE;
      break;

    default:
      DEBUG ((DEBUG_ERROR, "%a: invalid ID %d!\n", __func__, DisplayState->CrtcState.CrtcID));
      DisplayState->CrtcState.Private = CrtcPriv;
      return EFI_SUCCESS;
  }

  CrtcPriv->Reserved0             = 0ULL;
  CrtcPriv->BaseAddrRaw           = BaseAddr | 0x6000000000ULL;
  CrtcPriv->Initialized           = FALSE;
  DisplayState->CrtcState.Private = CrtcPriv;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DpuCrtcInit (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  DPU_CRTC_PRIVATE    *CrtcPriv;
  DPU_CONN_PRIVATE    *ConnPriv;
  DPU_DISPLAY_TIMING  *Timing;
  UINT64              SavedBaseAddrRaw;
  BOOLEAN             SavedInitialized;
  UINT32              RegBase;
  UINT32              DmaAddrLow;
  UINT32              FbWidth;
  UINT32              FbHeight;
  UINT32              OutW;
  UINT32              OutH;
  UINT32              LeftFbW;
  UINT32              RightFbW;
  UINT32              LeftOutW;
  UINT32              RightOutW;
  UINT32              HalfOutW;
  UINT32              Overlap;
  UINT32              HActive;
  UINT32              HFrontPorch;
  UINT32              VFrontPorch;
  UINT32              VBlanking;
  UINT32              HSyncWidth;
  UINT32              VSyncWidth;
  UINT32              HBackPorch;
  UINT32              VBackPorch;
  UINT32              TimingCtrl;

  if ((DisplayState == NULL) || (DisplayState->CrtcState.Private == NULL) ||
      (DisplayState->ConnState.Private == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  CrtcPriv = (DPU_CRTC_PRIVATE *)DisplayState->CrtcState.Private;
  ConnPriv = (DPU_CONN_PRIVATE *)DisplayState->ConnState.Private;
  Timing   = ConnPriv->Timing;
  if (Timing == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  // Stock zeroes all runtime state after BaseAddrRaw/Initialized/Reserved0 on every Init.
  SavedBaseAddrRaw = CrtcPriv->BaseAddrRaw;
  SavedInitialized = CrtcPriv->Initialized;
  ZeroMem (CrtcPriv, sizeof (DPU_CRTC_PRIVATE));
  CrtcPriv->BaseAddrRaw = SavedBaseAddrRaw;
  CrtcPriv->Initialized = SavedInitialized;

  RegBase    = (UINT32)CrtcPriv->BaseAddrRaw;
  DmaAddrLow = (UINT32)DisplayState->CrtcState.DmaAddress;

  CrtcPriv->RegBase    = RegBase;
  CrtcPriv->DmaAddrLow = DmaAddrLow;
  CrtcPriv->Timing     = Timing;

  DEBUG ((DEBUG_INFO, "DpuPipeInitMode (clock %d, width %d, height %d)\n", Timing->PixelClock, Timing->HActive, Timing->VActive));

  FbWidth  = 1920U;
  FbHeight = 1080U;
  OutW     = Timing->HActive;
  OutH     = Timing->VActive;

  if ((OutW != FbWidth) || (OutH != FbHeight)) {
    CrtcPriv->UseScaler = TRUE;
    if ((OutW >= 0xF00U) || (OutH >= 0x870U)) {
      CrtcPriv->Downscale = TRUE;
    }

    if (OutW > 0x800U) {
      CrtcPriv->DualPipe = TRUE;
    }
  }

  if (!CrtcPriv->DualPipe) {
    CrtcPriv->L0Enable = TRUE;
    CrtcPriv->L1Enable = FALSE;
    CrtcPriv->L0Base   = RegBase + 0x400U;
    CrtcPriv->L0Ctrl   = 0x30000001U;
    CrtcPriv->L0HSize  = FbWidth;
    CrtcPriv->L0VSize  = FbHeight;
    CrtcPriv->L0Stride = FbWidth * 4U;
    CrtcPriv->L0AddrLo = DmaAddrLow;
    CrtcPriv->L0AddrHi = 0U;

    if (CrtcPriv->UseScaler) {
      CrtcPriv->Scaler0.RegBase      = RegBase + 0x1200U;
      CrtcPriv->Scaler0.OutCtrl      = 0x1000U;
      CrtcPriv->Scaler0.Enable       = TRUE;
      CrtcPriv->Scaler0.InHSize      = FbWidth;
      CrtcPriv->Scaler0.InVSize      = FbHeight;
      CrtcPriv->Scaler0.OutHSize     = OutW;
      CrtcPriv->Scaler0.OutVSize     = OutH;
      CrtcPriv->Scaler0.HScaleTotal  = FbWidth;
      CrtcPriv->Scaler0.HScaleActive = OutW;
      CrtcPriv->Scaler0.VScaleTotal  = FbHeight;
      CrtcPriv->Scaler0.LeftCrop     = 0U;
      CrtcPriv->Scaler0.RightCrop    = 0U;
      CrtcPriv->Scaler0.EnSplit      = FALSE;
      CrtcPriv->Scaler0.EnScaling    = TRUE;
      CrtcPriv->Scaler0.EnImgEnh     = CrtcPriv->Downscale;
      CrtcPriv->Scaler0.RightPart    = FALSE;
    }

    CrtcPriv->CompizCtrl0    = 1U;
    CrtcPriv->CompizIn0Id    = 0x1000U;
    CrtcPriv->CompizIn0HSize = OutW;
    CrtcPriv->CompizIn0VSize = OutH;
    CrtcPriv->CompizIn0HPos  = 0U;
    CrtcPriv->CompizIn0VPos  = 0U;
    CrtcPriv->CompizIn0Ctrl  = 0xFF03U;
  } else {
    Overlap = CrtcPriv->UseScaler ? 8U : 0U;
    if (CrtcPriv->Downscale) {
      Overlap += 1U;
    }

    if (CrtcPriv->UseScaler) {
      LeftFbW  = ((FbWidth + 1U) >> 1) + Overlap;
      RightFbW = LeftFbW;
    } else if (CrtcPriv->Downscale) {
      LeftFbW  = ((FbWidth + 1U) >> 1) + Overlap;
      RightFbW = (FbWidth >> 1) + Overlap;
    } else {
      LeftFbW  = (((FbWidth + 1U) >> 1) + 1U) & 0xFFFFFFFEU;
      RightFbW = FbWidth - LeftFbW;
    }

    HalfOutW = (OutW + 1U) >> 1;
    if (!CrtcPriv->UseScaler && !CrtcPriv->Downscale) {
      HalfOutW = (HalfOutW + 1U) & 0xFFFFFFFEU;
    }

    LeftOutW  = (OutW * LeftFbW) / FbWidth;
    RightOutW = (OutW * RightFbW) / FbWidth;

    CrtcPriv->L0Enable = TRUE;
    CrtcPriv->L0Base   = RegBase + 0x400U;
    CrtcPriv->L0Ctrl   = 0x30000001U;
    CrtcPriv->L0HSize  = LeftFbW;
    CrtcPriv->L0VSize  = FbHeight;
    CrtcPriv->L0Stride = FbWidth * 4U;
    CrtcPriv->L0AddrLo = DmaAddrLow;
    CrtcPriv->L0AddrHi = 0U;

    CrtcPriv->L1Enable = TRUE;
    CrtcPriv->L1Base   = RegBase + 0x800U;
    CrtcPriv->L1Ctrl   = 0x30000001U;
    CrtcPriv->L1HSize  = RightFbW;
    CrtcPriv->L1VSize  = FbHeight;
    CrtcPriv->L1Stride = FbWidth * 4U;
    CrtcPriv->L1AddrLo = DmaAddrLow + ((FbWidth - RightFbW) * 4U);
    CrtcPriv->L1AddrHi = 0U;

    if (CrtcPriv->UseScaler) {
      CrtcPriv->Scaler0.RegBase      = RegBase + 0x1200U;
      CrtcPriv->Scaler0.OutCtrl      = 0x1000U;
      CrtcPriv->Scaler0.Enable       = TRUE;
      CrtcPriv->Scaler0.InHSize      = LeftFbW;
      CrtcPriv->Scaler0.InVSize      = FbHeight;
      CrtcPriv->Scaler0.OutHSize     = LeftOutW;
      CrtcPriv->Scaler0.OutVSize     = OutH;
      CrtcPriv->Scaler0.HScaleTotal  = FbWidth;
      CrtcPriv->Scaler0.HScaleActive = OutW;
      CrtcPriv->Scaler0.VScaleTotal  = FbHeight;
      CrtcPriv->Scaler0.LeftCrop     = 0U;
      CrtcPriv->Scaler0.RightCrop    = LeftOutW - HalfOutW;
      CrtcPriv->Scaler0.EnSplit      = TRUE;
      CrtcPriv->Scaler0.EnScaling    = TRUE;
      CrtcPriv->Scaler0.EnImgEnh     = CrtcPriv->Downscale;
      CrtcPriv->Scaler0.RightPart    = FALSE;

      CrtcPriv->Scaler1.RegBase      = RegBase + 0x1400U;
      CrtcPriv->Scaler1.OutCtrl      = 0x1020U;
      CrtcPriv->Scaler1.Enable       = TRUE;
      CrtcPriv->Scaler1.InHSize      = RightFbW;
      CrtcPriv->Scaler1.InVSize      = FbHeight;
      CrtcPriv->Scaler1.OutHSize     = RightOutW;
      CrtcPriv->Scaler1.OutVSize     = OutH;
      CrtcPriv->Scaler1.HScaleTotal  = FbWidth;
      CrtcPriv->Scaler1.HScaleActive = OutW;
      CrtcPriv->Scaler1.VScaleTotal  = FbHeight;
      CrtcPriv->Scaler1.LeftCrop     = (RightOutW - OutW) + HalfOutW;
      CrtcPriv->Scaler1.RightCrop    = 0U;
      CrtcPriv->Scaler1.EnSplit      = TRUE;
      CrtcPriv->Scaler1.EnScaling    = TRUE;
      CrtcPriv->Scaler1.EnImgEnh     = CrtcPriv->Downscale;
      CrtcPriv->Scaler1.RightPart    = TRUE;

      CrtcPriv->MergerBase   = RegBase + 0x1600U;
      CrtcPriv->MergerHSize  = OutW;
      CrtcPriv->MergerVSize  = OutH;
      CrtcPriv->MergerEnable = TRUE;

      CrtcPriv->CompizCtrl0    = 1U;
      CrtcPriv->CompizIn0Id    = 0x2200U;
      CrtcPriv->CompizIn0HSize = OutW;
      CrtcPriv->CompizIn0VSize = OutH;
      CrtcPriv->CompizIn0HPos  = 0U;
      CrtcPriv->CompizIn0VPos  = 0U;
      CrtcPriv->CompizIn0Ctrl  = 0xFF03U;
    } else {
      CrtcPriv->CompizCtrl0    = 2U;
      CrtcPriv->CompizIn0Id    = 0x1000U;
      CrtcPriv->CompizIn0HSize = LeftOutW;
      CrtcPriv->CompizIn0VSize = OutH;
      CrtcPriv->CompizIn0HPos  = 0U;
      CrtcPriv->CompizIn0VPos  = 0U;
      CrtcPriv->CompizIn0Ctrl  = 0xFF03U;

      CrtcPriv->CompizIn1Id    = 0x1020U;
      CrtcPriv->CompizIn1HSize = RightOutW;
      CrtcPriv->CompizIn1VSize = OutH;
      CrtcPriv->CompizIn1HPos  = HalfOutW;
      CrtcPriv->CompizIn1VPos  = 0U;
      CrtcPriv->CompizIn1Ctrl  = 0xFF03U;
    }
  }

  CrtcPriv->CompizBase  = RegBase + 0xE00U;
  CrtcPriv->CompizHSize = OutW;
  CrtcPriv->CompizVSize = OutH;

  CrtcPriv->DoutBase   = RegBase + 0x1A00U;
  CrtcPriv->DoutHSize  = OutW;
  CrtcPriv->DoutVSize  = OutH;
  CrtcPriv->DoutFormat = 8U;

  HActive     = Timing->HActive;
  HFrontPorch = Timing->HFrontPorch;
  HSyncWidth  = Timing->HSyncWidth;
  HBackPorch  = ((UINT32)Timing->HBlanking - HFrontPorch) - HSyncWidth;

  VFrontPorch = Timing->VFrontPorch;
  VSyncWidth  = Timing->VSyncWidth;
  VBlanking   = Timing->VBlanking;
  VBackPorch  = (VBlanking - VFrontPorch) - VSyncWidth;

  if (CrtcPriv->DualLink) {
    HActive     >>= 1;
    HFrontPorch >>= 1;
    HSyncWidth  >>= 1;
    HBackPorch  >>= 1;
  }

  CrtcPriv->TimingBase     = RegBase + 0x1E00U;
  CrtcPriv->TimingHVActive = ((UINT32)Timing->VActive << 16) | HActive;
  CrtcPriv->TimingHSync    = HFrontPorch | (HBackPorch << 16);
  CrtcPriv->TimingVSync    = VFrontPorch | (VBackPorch << 16);
  CrtcPriv->TimingPol      = ((VSyncWidth & 0xFFU) << 16) | (HSyncWidth & 0x3FFU) |
                             (((UINT32)Timing->Flags & 4U) << 26) |
                             (((UINT32)Timing->Flags & 1U) << 12);

  TimingCtrl = CrtcPriv->TimingTestMode ? 0x1003U : 3U;
  if (CrtcPriv->DualLink) {
    TimingCtrl |= 0x200000U;
  }

  CrtcPriv->TimingCtrl = TimingCtrl;

  // Program Layer 0
  MmioWrite32 ((UINTN)(CrtcPriv->L0Base + 0xE0U), CrtcPriv->L0HSize | (CrtcPriv->L0VSize << 16));
  MmioWrite32 ((UINTN)(CrtcPriv->L0Base + 0x100U), CrtcPriv->L0AddrLo);
  MmioWrite32 ((UINTN)(CrtcPriv->L0Base + 0x104U), CrtcPriv->L0AddrHi);
  MmioWrite32 ((UINTN)(CrtcPriv->L0Base + 0x108U), CrtcPriv->L0Stride);
  MmioWrite32 ((UINTN)(CrtcPriv->L0Base + 0xD0U), CrtcPriv->L0Ctrl);
  MmioWrite32 ((UINTN)(CrtcPriv->L0Base + 0xD8U), 0x10U);

  // Program Layer 1 if enabled
  if (CrtcPriv->L1Enable) {
    MmioWrite32 ((UINTN)(CrtcPriv->L1Base + 0xE0U), CrtcPriv->L1HSize | (CrtcPriv->L1VSize << 16));
    MmioWrite32 ((UINTN)(CrtcPriv->L1Base + 0x100U), CrtcPriv->L1AddrLo);
    MmioWrite32 ((UINTN)(CrtcPriv->L1Base + 0x104U), CrtcPriv->L1AddrHi);
    MmioWrite32 ((UINTN)(CrtcPriv->L1Base + 0x108U), CrtcPriv->L1Stride);
    MmioWrite32 ((UINTN)(CrtcPriv->L1Base + 0xD0U), CrtcPriv->L1Ctrl);
    MmioWrite32 ((UINTN)(CrtcPriv->L1Base + 0xD8U), 0x10U);
  }

  // Program Scalers
  if (CrtcPriv->Scaler0.Enable) {
    DpuScalerConfig (&CrtcPriv->Scaler0);
  }

  if (CrtcPriv->Scaler1.Enable) {
    DpuScalerConfig (&CrtcPriv->Scaler1);
  }

  // Program Merger
  if (CrtcPriv->MergerEnable) {
    MmioWrite32 ((UINTN)(CrtcPriv->MergerBase + 0x80U), 0x2100U);
    MmioWrite32 ((UINTN)(CrtcPriv->MergerBase + 0x84U), 0x2110U);
    MmioWrite32 ((UINTN)(CrtcPriv->MergerBase + 0xD4U), CrtcPriv->MergerHSize | (CrtcPriv->MergerVSize << 16));
    MmioWrite32 ((UINTN)(CrtcPriv->MergerBase + 0xD0U), 1U);
  }

  // Program Compiz (CU) with stock input-count validation
  if ((CrtcPriv->CompizCtrl0 != 1U) && (CrtcPriv->CompizCtrl0 != 2U)) {
    DEBUG ((DEBUG_ERROR, "dpu, cu input count(%x) is invalid!\n", CrtcPriv->CompizCtrl0));
  } else {
    MmioWrite32 ((UINTN)(CrtcPriv->CompizBase + 0xD4U), CrtcPriv->CompizHSize | (CrtcPriv->CompizVSize << 16));
    MmioWrite32 ((UINTN)(CrtcPriv->CompizBase + 0x80U), CrtcPriv->CompizIn0Id);
    MmioWrite32 ((UINTN)(CrtcPriv->CompizBase + 0xE0U), CrtcPriv->CompizIn0HSize | (CrtcPriv->CompizIn0VSize << 16));
    MmioWrite32 ((UINTN)(CrtcPriv->CompizBase + 0xE4U), CrtcPriv->CompizIn0HPos | (CrtcPriv->CompizIn0VPos << 16));
    MmioWrite32 ((UINTN)(CrtcPriv->CompizBase + 0xE8U), CrtcPriv->CompizIn0Ctrl);
    if (CrtcPriv->CompizCtrl0 == 2U) {
      MmioWrite32 ((UINTN)(CrtcPriv->CompizBase + 0x84U), CrtcPriv->CompizIn1Id);
      MmioWrite32 ((UINTN)(CrtcPriv->CompizBase + 0xF0U), CrtcPriv->CompizIn1HSize | (CrtcPriv->CompizIn1VSize << 16));
      MmioWrite32 ((UINTN)(CrtcPriv->CompizBase + 0xF4U), CrtcPriv->CompizIn1HPos | (CrtcPriv->CompizIn1VPos << 16));
      MmioWrite32 ((UINTN)(CrtcPriv->CompizBase + 0xF8U), CrtcPriv->CompizIn1Ctrl);
    }
  }

  // Program Dout
  MmioWrite32 ((UINTN)(CrtcPriv->DoutBase + 0x80U), 0x200U);
  MmioWrite32 ((UINTN)(CrtcPriv->DoutBase + 0xD4U), CrtcPriv->DoutHSize | (CrtcPriv->DoutVSize << 16));
  MmioWrite32 ((UINTN)(CrtcPriv->DoutBase + 0xD8U), CrtcPriv->DoutFormat);

  // Program Timing Generator
  MmioWrite32 ((UINTN)(CrtcPriv->TimingBase + 0xE0U), CrtcPriv->TimingHVActive);
  MmioWrite32 ((UINTN)(CrtcPriv->TimingBase + 0xE4U), CrtcPriv->TimingHSync);
  MmioWrite32 ((UINTN)(CrtcPriv->TimingBase + 0xE8U), CrtcPriv->TimingVSync);
  MmioWrite32 ((UINTN)(CrtcPriv->TimingBase + 0xECU), CrtcPriv->TimingPol);
  MmioWrite32 ((UINTN)(CrtcPriv->TimingBase + 0xD0U), CrtcPriv->TimingCtrl);

  // Commit configuration
  MmioWrite32 ((UINTN)(RegBase + 0xD0U), 3U);
  MmioWrite32 ((UINTN)(RegBase + 0xD4U), 1U);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DpuCrtcEnable (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DpuCrtcDisable (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC CIX_CRTC_PROTOCOL mCixCrtcProtocol = {
  NULL,
  DpuPreInit,
  DpuCrtcInit,
  NULL,
  NULL,
  NULL,
  DpuCrtcEnable,
  DpuCrtcDisable,
  NULL,
  { 0 },
  { { 0 } },
  FALSE,
  FALSE,
  FALSE
};

// -----------------------------------------------------------------------------
// Shared Connector Disable
// -----------------------------------------------------------------------------

STATIC
EFI_STATUS
EFIAPI
DpConnectorDisable (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  DPU_CONN_PRIVATE  *ConnPriv;

  if ((DisplayState == NULL) || (DisplayState->ConnState.Private == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  ConnPriv = (DPU_CONN_PRIVATE *)DisplayState->ConnState.Private;
  DptxWrite (ConnPriv->RegBase, 0x804U, 0U);
  DptxWrite (ConnPriv->RegBase, 0x90U, 0x1FU);
  DptxWrite (ConnPriv->RegBase, 0x94U, 0U);
  DptxWrite (ConnPriv->RegBase, 0x80U, 0U);
  return EFI_SUCCESS;
}

// -----------------------------------------------------------------------------
// eDP Connector Callbacks
// -----------------------------------------------------------------------------

STATIC
EFI_STATUS
EFIAPI
DptxConnectorPreInit (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  EFI_STATUS          Status;
  DPU_CONN_PRIVATE    *ConnPriv;
  DPU_LINK_INFO       *LinkInfo;
  CIX_CLOCK_PROTOCOL  *ClockProtocol;
  CIX_RESET_PROTOCOL  *ResetProtocol;
  UINT32              Retry;
  BOOLEAN             HpdHigh;
  UINT8               PowerState;

  if (DisplayState == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if ((DisplayState->PortIndex != 2U) || !DisplayState->PortEnable[2]) {
    return EFI_NOT_FOUND;
  }

  LinkInfo = AllocateZeroPool (sizeof (DPU_LINK_INFO));
  ConnPriv = AllocateZeroPool (sizeof (DPU_CONN_PRIVATE));
  if ((LinkInfo == NULL) || (ConnPriv == NULL)) {
    if (LinkInfo != NULL) {
      FreePool (LinkInfo);
    }

    if (ConnPriv != NULL) {
      FreePool (ConnPriv);
    }

    return EFI_OUT_OF_RESOURCES;
  }

  ConnPriv->LinkInfo              = LinkInfo;
  DisplayState->ConnState.Private = ConnPriv;

  // Enable eDP panel power (DP2_DIGON = GPIO 155) and wait T_DIGON.
  GpioConfig (EDP_GPIO_DIGON, OUTPUT, INOUT_HIGH, INTERRUPT_DISABLE, INTERRUPT_TYPE_DEFAULT);
  MicroSecondDelay ((UINTN)PcdGet64 (PcdEdpDIGONDelay) * 1000U);

  DisplayState->ConnState.Bpc  = 14U;
  ConnPriv->PortId             = 2U;
  ConnPriv->RegBase            = EDP_CTRL_BASE;
  DisplayState->ConnState.Type = 2U;

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&ClockProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate cix clock Protocol %r\n", __func__, Status));
    return Status;
  }

  ClockProtocol->ClockEnable (CLK_TREE_DPC2_APBCLK);
  ConnPriv->ClockProtocol = ClockProtocol;

  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&ResetProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate cix reset Protocol %r\n", __func__, Status));
    ClockProtocol->ClockDisable (CLK_TREE_DPC2_APBCLK);
    return Status;
  }

  ResetProtocol->ResetDeassert (DP_PHY_RST_N);
  ResetProtocol->ResetDeassert (DP_RESET2_N);
  MicroSecondDelay (1000U);
  ConnPriv->ResetProtocol = ResetProtocol;

  DptxWrite (ConnPriv->RegBase, 0x94U, 0U);
  DptxWrite (ConnPriv->RegBase, 0x90U, 0x1FU);
  DptxWrite (ConnPriv->RegBase, 0x10CU, 200U);
  DptxWrite (ConnPriv->RegBase, 0x80U, 1U);
  DptxWrite (ConnPriv->RegBase, 0x90U, 0U);
  DptxWrite (ConnPriv->RegBase, 0x94U, 1U);

  // eDP PHY pre-initialization sequence (VA 0x446c..0x4540).
  MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x14U), 1U);
  MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x54U), 0U);
  MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x58U), 0x0FU);
  MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x50U), 0U);
  MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x4CU), 0U);
  MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x48U), 0U);
  MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x40U), 0U);
  MicroSecondDelay (1U);
  MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x54U), 1U);
  MicroSecondDelay (1U);
  MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x54U), 3U);
  MicroSecondDelay (1U);
  MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x54U), 7U);
  MicroSecondDelay (5U);
  MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x54U), 0x0FU);
  MicroSecondDelay (100U);

  HpdHigh = FALSE;
  for (Retry = 0; Retry < 10U; Retry++) {
    if (DptxRead (ConnPriv->RegBase, 0x128U) == 1U) {
      HpdHigh = TRUE;
      break;
    }

    MicroSecondDelay (10000U);
  }

  if (!HpdHigh) {
    DEBUG ((DEBUG_ERROR, "No device was plugged on eDP port!\n"));
    ClockProtocol->ClockDisable (CLK_TREE_DPC2_APBCLK);
    return EFI_NOT_FOUND;
  }

  DptxAuxWriteByte (ConnPriv->RegBase, 0x600U, 2U);
  MicroSecondDelay (1000U);
  DptxAuxWriteByte (ConnPriv->RegBase, 0x600U, 1U);
  MicroSecondDelay (2000U);

  PowerState = 0U;
  for (Retry = 0; Retry < 100U; Retry++) {
    DptxAuxRead (ConnPriv->RegBase, 0x600U, &PowerState, 1U);
    if (PowerState == 1U) {
      DEBUG ((DEBUG_INFO, "One display device is found on eDP port!\n"));
      return EFI_SUCCESS;
    }
  }

  ClockProtocol->ClockDisable (CLK_TREE_DPC2_APBCLK);
  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
EFIAPI
DptxConnectorInit (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  DPU_CONN_PRIVATE    *ConnPriv;
  DPU_LINK_INFO       *LinkInfo;
  DPU_DISPLAY_TIMING  *Timing;
  EFI_STATUS          Status;
  UINT32              ModeCount;
  UINT32              TargetIdx;
  UINT8               *Edid;

  if ((DisplayState == NULL) || (DisplayState->ConnState.Private == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  ConnPriv = (DPU_CONN_PRIVATE *)DisplayState->ConnState.Private;
  LinkInfo = ConnPriv->LinkInfo;
  Edid     = DisplayState->ConnState.Edid;

  DpReadEdidOverAux (ConnPriv->RegBase, Edid, TRUE);

  Status = EdidInstallProtocol (Edid);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Install EdidDiscoverProtocol Error! Status:%r\n[Fun]:%a\n[Line]:%d\n", Status, __func__, __LINE__));
  }

  ModeCount = EdidCountModes (Edid);
  if (ModeCount == 0U) {
    DEBUG ((DEBUG_ERROR, "mode number should be > 0)\n"));
    TargetIdx = 0U;
  } else if (ModeCount > 3U) {
    TargetIdx = 3U;
  } else if (ModeCount == 3U) {
    TargetIdx = 2U;
  } else {
    TargetIdx = 0U;
  }

  Timing = NULL;
  if (EFI_ERROR (EdidGetTimingByIndex (TargetIdx, Edid, &Timing))) {
    // Safety fallback over stock (which leaves stack Timing uninitialized on 0 valid modes).
    Timing = (DPU_DISPLAY_TIMING *)(VOID *)mDpuFallbackModes[2];
  }

  ConnPriv->LongDelayUs = 0U;
  ConnPriv->PanelId     = EdidGetPanelId (Edid);
  DEBUG ((DEBUG_INFO, "PanelID: 0x%08X\n", ConnPriv->PanelId));

  if (ConnPriv->PanelId == 0x410CC254U) {
    ConnPriv->LongDelayUs = 2000000U;
  } else if (ConnPriv->PanelId == 0x30AE63A9U) {
    MicroSecondDelay (5000000U);
  }

  DEBUG ((DEBUG_INFO, "mode %d/%d (clock %d, width %d, height %d)\n", TargetIdx, ModeCount, Timing->PixelClock, Timing->HActive, Timing->VActive));
  ConnPriv->Timing = Timing;

  ConnPriv->ClockProtocol->RateSet (CLK_TREE_DP2_PIXEL0, (UINT64)Timing->PixelClock * 10000ULL);
  ConnPriv->ClockProtocol->ClockEnable (CLK_TREE_DP2_PIXEL0);
  ConnPriv->ClockProtocol->ClockEnable (CLK_TREE_DPC2_VIDCLK0);

  LinkInfo->Status = 0U;

  DptxWrite (ConnPriv->RegBase, 0x90U, 0U);
  DptxWrite (ConnPriv->RegBase, 0x94U, 1U);
  DptxWrite (ConnPriv->RegBase, 0x80U, 1U);
  DptxWrite (ConnPriv->RegBase, 0x24U, 0x12U);
  DptxWrite (ConnPriv->RegBase, 0x10CU, 200U);
  DptxWrite (ConnPriv->RegBase, 0x850U, 0x40U);

  DptxAuxRead (ConnPriv->RegBase, 0U, ConnPriv->Dpcd, 0x0FU);
  ConnPriv->MaxLinkRate  = ConnPriv->Dpcd[1];
  LinkInfo->LinkRate     = ConnPriv->Dpcd[1];
  ConnPriv->MaxLaneCount = ConnPriv->Dpcd[2] & 0x1FU;
  if (ConnPriv->MaxLaneCount > 4U) {
    ConnPriv->MaxLaneCount = 4U;
  }

  ConnPriv->EnhancedFrame = (ConnPriv->Dpcd[0] > 0x10U) && ((ConnPriv->Dpcd[2] & 0x80U) != 0U);
  ConnPriv->PanelQuirk    = ((ConnPriv->Dpcd[0x0DU] >> 3) & 1U) != 0U;

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DptxConnectorDetect (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return (EFI_STATUS)1;
}

STATIC
EFI_STATUS
EFIAPI
DptxConnectorEnable (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  DPU_CONN_PRIVATE  *ConnPriv;
  DPU_LINK_INFO     *LinkInfo;
  UINT32            Tries;
  UINT8             MaxLane;
  UINT64            MaxRate;
  INT32             Status;
  BOOLEAN           Done;
  UINTN             Lane;
  UINT8             LinkCfg[2];
  UINT8             DownspreadCfg[2];
  UINT8             LaneStatus[2];
  UINT8             AdjustReq[2];
  UINT8             AlignStatus;
  UINT32            LinkRateReg;
  UINT32            Count;
  UINT32            EqCnt;
  CONST UINT16      *SscTable;
  UINT32            Swing;
  UINT32            PreEmp;
  UINT32            Val;

  if ((DisplayState == NULL) || (DisplayState->ConnState.Private == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  ConnPriv = (DPU_CONN_PRIVATE *)DisplayState->ConnState.Private;
  LinkInfo = ConnPriv->LinkInfo;

  DptxWrite (ConnPriv->RegBase, 0x14U, 1U);
  MaxLane = ConnPriv->MaxLaneCount;
  MaxRate = LinkInfo->LinkRate;

  for (Tries = 0; Tries < DPU_LT_MAX_TRIES; Tries++) {
    MicroSecondDelay (20U);
    ConnPriv->LinkRate  = ConnPriv->MaxLinkRate;
    ConnPriv->LaneCount = ConnPriv->MaxLaneCount;
    if (ConnPriv->MaxLaneCount == 0U) {
      DEBUG ((DEBUG_WARN, "faiied to get Rx Max Lane count\n"));
    }

    if (MaxLane < ConnPriv->LaneCount) {
      ConnPriv->LaneCount = MaxLane;
    }

    if ((UINT8)MaxRate < ConnPriv->LinkRate) {
      ConnPriv->LinkRate = (UINT8)MaxRate;
    }

    LinkInfo->LinkRate  = MaxRate;
    LinkInfo->LaneCount = MaxLane;
    ConnPriv->LtState   = 0U;
    Status              = 0;
    Done                = FALSE;

    while ((Status == 0) && !Done) {
      switch (ConnPriv->LtState) {
        case 0:
          ConnPriv->EqLoopCount = 0ULL;
          ConnPriv->LtState     = 1U;
          for (Lane = 0; Lane < LinkInfo->LaneCount; Lane++) {
            ConnPriv->CrCount[Lane] = 0ULL;
          }

          DptxWrite (ConnPriv->RegBase, 0x04U, LinkInfo->LaneCount);
          DptxWrite (ConnPriv->RegBase, 0x00U, ConnPriv->LinkRate);
          LinkCfg[0] = ConnPriv->LinkRate;
          LinkCfg[1] = (UINT8)LinkInfo->LaneCount;
          if (ConnPriv->EnhancedFrame) {
            LinkCfg[1] |= 0x80U;
            DptxWrite (ConnPriv->RegBase, 0x08U, 1U);
          }

          Status = DptxAuxWrite (ConnPriv->RegBase, 0x100U, LinkCfg, 2U);
          if (Status != 0) {
            DEBUG ((DEBUG_INFO, "Link Training start failed!\n"));
            break;
          }

          DownspreadCfg[0] = 0x10U;
          DownspreadCfg[1] = 0x01U;
          Status           = DptxAuxWrite (ConnPriv->RegBase, 0x107U, DownspreadCfg, 2U);

          LinkRateReg = DptxRead (ConnPriv->RegBase, 0x00U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x14U), 0U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x14U), 1U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x54U), 0U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x54U), 0x0FU);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x50U), 0U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x4CU), 0U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x48U), 0U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x40U), 0U);

          if (LinkRateReg == 0x1EU) {
            EdpPhyApplyTable (mDpuPhyTable810, ARRAY_SIZE (mDpuPhyTable810));
            DEBUG ((DEBUG_INFO, "[INIT] phy init table 8.1Gbps done\n"));
          } else if (LinkRateReg == 0x14U) {
            EdpPhyApplyTable (mDpuPhyTable540, ARRAY_SIZE (mDpuPhyTable540));
            DEBUG ((DEBUG_INFO, "[INIT] phy init table 5.4Gbps done\n"));
          } else if (LinkRateReg == 0x0AU) {
            EdpPhyApplyTable (mDpuPhyTable270, ARRAY_SIZE (mDpuPhyTable270));
            DEBUG ((DEBUG_INFO, "[INIT] phy init table 2.7Gbps done\n"));
          } else if (LinkRateReg == 0x06U) {
            EdpPhyApplyTable (mDpuPhyTable162, ARRAY_SIZE (mDpuPhyTable162));
            DEBUG ((DEBUG_INFO, "[INIT] phy init table 1.62Gbps done\n"));
          }

          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x68U), 1U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x4CU), 0x0FU);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x48U), 0x0FU);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x58U), 0U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x40U), 1U);

          for (Count = 0; Count < DPU_MAX_POLL_COUNT; Count++) {
            if ((MmioRead32 ((UINTN)(EDP_PHY_CDB_BASE + 0x44U)) & 1U) != 0U) {
              break;
            }

            MicroSecondDelay (1U);
          }

          if (Count == DPU_MAX_POLL_COUNT) {
            DEBUG ((DEBUG_INFO, "[INIT] cmn ready timeout\n"));
          }

          for (Count = 0; Count < DPU_MAX_POLL_COUNT; Count++) {
            if ((MmioRead32 ((UINTN)(EDP_PHY_CDB_BASE + 0x6CU)) & 1U) != 0U) {
              break;
            }

            MicroSecondDelay (1U);
          }

          if (Count == DPU_MAX_POLL_COUNT) {
            DEBUG ((DEBUG_INFO, "[INIT] lane pll ack ready timeout\n"));
          }

          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x60U), 4U);
          EdpPhyPwrStateAck (4U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x60U), 0U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x60U), 1U);
          EdpPhyPwrStateAck (1U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x60U), 0U);
          MmioWrite32 ((UINTN)(EDP_PHY_CDB_BASE + 0x50U), 1U);

          SscTable = NULL;
          switch (ConnPriv->LinkRate) {
            case 0x06: SscTable = mDpuSscTable06; break;
            case 0x09: SscTable = mDpuSscTable09; break;
            case 0x0A: SscTable = mDpuSscTable0A; break;
            case 0x0C: SscTable = mDpuSscTable0C; break;
            case 0x14: SscTable = mDpuSscTable14; break;
            case 0x1E: SscTable = mDpuSscTable1E; break;
            default: break;
          }

          if (SscTable != NULL) {
            EdpPhyCdbWrite (0x40E7U, SscTable[0]);
            EdpPhyCdbWrite (0x42E7U, SscTable[0]);
            EdpPhyCdbWrite (0x44E7U, SscTable[0]);
            EdpPhyCdbWrite (0x46E7U, SscTable[0]);
            EdpPhyCdbWrite (0x0090U, SscTable[4]);
            EdpPhyCdbWrite (0x0091U, SscTable[6]);
            EdpPhyCdbWrite (0x0093U, SscTable[8]);
            EdpPhyCdbWrite (0x01A1U, SscTable[2]);
          }

          if (Status != 0) {
            DEBUG ((DEBUG_INFO, "Link Training start failed!\n"));
          }

          break;

        case 1:
          for (Lane = 0; Lane < ConnPriv->LaneCount; Lane++) {
            ConnPriv->TrainSet[Lane] = 0U;
          }

          DptxSetTrainingPattern (ConnPriv, 1U);
          (VOID)DptxAuxWrite (ConnPriv->RegBase, 0x103U, ConnPriv->TrainSet, ConnPriv->LaneCount);

          // Safety guard: bound CR loop (stock loops until CR lock, AUX fail, or max reached).
          Status = -1;
          for (Count = 0; Count < DPU_LT_MAX_CR_LOOP; Count++) {
            DpTrainingCrIntervalDelay (ConnPriv->Dpcd);
            Status = DptxAuxRead (ConnPriv->RegBase, 0x202U, LaneStatus, 2U);
            if (Status != 0) {
              break;
            }

            Status = DptxAuxRead (ConnPriv->RegBase, 0x206U, AdjustReq, 2U);
            if (Status != 0) {
              break;
            }

            if (DpCheckClockRecovery (LaneStatus, ConnPriv->LaneCount) == 0) {
              ConnPriv->LtState = 2U;
              DEBUG ((DEBUG_INFO, "Link Training Clock Recovery success\n"));
              Status = 0;
              break;
            }

            for (Lane = 0; Lane < ConnPriv->LaneCount; Lane++) {
              Val    = ConnPriv->TrainSet[Lane];
              Swing  = DpGetLaneStatusBits (AdjustReq, Lane);
              PreEmp = DpGetLanePreEmpBits (AdjustReq, Lane);
              if ((Swing == (Val & 3U)) && (PreEmp == ((Val >> 3) & 3U))) {
                ConnPriv->CrCount[Lane]++;
              }

              if ((ConnPriv->CrCount[Lane] == 5ULL) || (Swing == 3U) || (PreEmp == 3U)) {
                DEBUG ((DEBUG_INFO, "CR Max reached (%d,%d)\n", (UINT32)ConnPriv->CrCount[Lane], Swing));
                DptxReduceLinkRate (ConnPriv);
                Status = -1;
                break;
              }
            }

            if (Status != 0) {
              break;
            }

            EdpSetPhyVoltages (ConnPriv, AdjustReq);
            Status = DptxAuxWrite (ConnPriv->RegBase, 0x103U, ConnPriv->TrainSet, ConnPriv->LaneCount);
            if (Status != 0) {
              break;
            }

            Status = -1;
          }

          if (Status != 0) {
            DEBUG ((DEBUG_INFO, "Link Training CR failed!\n"));
          }

          break;

        case 2:
          DptxSetTrainingPattern (ConnPriv, 2U);
          Status = 0;
          for (EqCnt = 0; EqCnt < DPU_LT_MAX_EQ_LOOP; EqCnt++) {
            DpTrainingEqIntervalDelay (ConnPriv->Dpcd[0x0E], 4U);
            Status = DptxAuxRead (ConnPriv->RegBase, 0x202U, LaneStatus, 2U);
            if (Status != 0) {
              break;
            }

            if (DpCheckClockRecovery (LaneStatus, ConnPriv->LaneCount) != 0) {
              DptxReduceLinkRate (ConnPriv);
              Status = -1;
              break;
            }

            Status = DptxAuxRead (ConnPriv->RegBase, 0x206U, AdjustReq, 2U);
            if (Status != 0) {
              break;
            }

            Status = DptxAuxRead (ConnPriv->RegBase, 0x204U, &AlignStatus, 1U);
            if (Status != 0) {
              break;
            }

            EdpSetPhyVoltages (ConnPriv, AdjustReq);
            if (DpCheckChannelEq (LaneStatus, AlignStatus, ConnPriv->LaneCount) == 0) {
              DptxSetTrainingPattern (ConnPriv, 0U);
              DEBUG ((DEBUG_INFO, "Link Training success\n"));
              DEBUG ((DEBUG_INFO, "final link rate = 0x%.2x, Lane count = 0x%.2x\n", ConnPriv->LinkRate, ConnPriv->LaneCount));
              ConnPriv->LtState = 3U;
              Status            = 0;
              break;
            }

            ConnPriv->EqLoopCount++;
            if (ConnPriv->EqLoopCount > DPU_LT_MAX_EQ_LOOP) {
              DptxReduceLinkRate (ConnPriv);
              DEBUG ((DEBUG_INFO, "beyond MAX_EQ_LOOP\n"));
              Status = -1;
              break;
            }

            DptxAuxWrite (ConnPriv->RegBase, 0x103U, ConnPriv->TrainSet, ConnPriv->LaneCount);
          }

          if (Status != 0) {
            DEBUG ((DEBUG_INFO, "Link Training EQ failed!\n"));
          }

          break;

        case 3:
          Done = TRUE;
          break;

        case 4:
          DEBUG ((DEBUG_INFO, "Link Training FAILED!\n"));
          Status = -1;
          break;

        default:
          Done = TRUE;
          break;
      }
    }

    if (Done) {
      break;
    }

    MicroSecondDelay (1000000U);
  }

  DptxWrite (ConnPriv->RegBase, 0x14U, 0U);
  DpProgramStream (ConnPriv);

  if (ConnPriv->PanelQuirk) {
    EdpPwmBacklightEnable ();
    MicroSecondDelay (2000U);
    GpioConfig (EDP_GPIO_BLON, OUTPUT, INOUT_HIGH, INTERRUPT_DISABLE, INTERRUPT_TYPE_DEFAULT);
  } else if (ConnPriv->LongDelayUs != 0U) {
    for (Count = 0; Count < 0x14U; Count++) {
      (VOID)DptxRead (ConnPriv->RegBase, 0x128U);
      MicroSecondDelay (400000U);
    }

    DptxAuxWriteByte (ConnPriv->RegBase, 0x600U, 1U);
    DEBUG ((DEBUG_INFO, "Long delay for 4K monitors!\n"));
  }

  return EFI_SUCCESS;
}

STATIC CIX_CONNECTOR_PROTOCOL mEdpConnectorProtocol = {
  NULL,
  DptxConnectorPreInit,
  DptxConnectorInit,
  NULL,
  DptxConnectorDetect,
  NULL,
  NULL,
  NULL,
  DptxConnectorEnable,
  DpConnectorDisable,
  NULL
};

// -----------------------------------------------------------------------------
// USB-DP Connector Callbacks
// -----------------------------------------------------------------------------

STATIC
TYPEC_PHY_PROTOCOL *
RetrieveUsbDpPhy (
  IN UINT32  PortId
  )
{
  EFI_STATUS          Status;
  UINTN               HandleCount;
  EFI_HANDLE          *HandleBuffer;
  UINTN               Index;
  TYPEC_PHY_PROTOCOL  *TypecPhy;
  TYPEC_PHY_PROTOCOL  *MatchedPhy;
  UINT32              PhyIndex;

  HandleCount  = 0;
  HandleBuffer = NULL;
  MatchedPhy   = NULL;
  PhyIndex     = (PortId < 3U) ? PortId : (PortId - 1U);

  Status = gBS->LocateHandleBuffer (ByProtocol, &gCixTypecPhyProtocolGuid, NULL, &HandleCount, &HandleBuffer);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a Locate Handle Buffer %g state %r\n", __func__, &gCixTypecPhyProtocolGuid, Status));
    return NULL;
  }

  DEBUG ((DEBUG_INFO, "%a : retrieve combo phy %d (total %d)\n", __func__, PhyIndex & 0xFFU, HandleCount));
  for (Index = 0; Index < HandleCount; Index++) {
    Status = gBS->HandleProtocol (HandleBuffer[Index], &gCixTypecPhyProtocolGuid, (VOID **)&TypecPhy);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a Handle Protocol %g status: %r\n", __func__, &gCixTypecPhyProtocolGuid, Status));
      break;
    }

    if ((TypecPhy->GetPhyControlIndex (TypecPhy) & 0xFFU) == (PhyIndex & 0xFFU)) {
      MatchedPhy = TypecPhy;
      break;
    }
  }

  if (HandleBuffer != NULL) {
    FreePool (HandleBuffer);
  }

  return MatchedPhy;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorPreInit (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  EFI_STATUS          Status;
  UINT8               PortIndex;
  DPU_LINK_INFO       *LinkInfo;
  DPU_CONN_PRIVATE    *ConnPriv;
  CIX_CLOCK_PROTOCOL  *ClockProtocol;
  CIX_RESET_PROTOCOL  *ResetProtocol;
  TYPEC_PHY_PROTOCOL  *TypecPhy;
  UINT32              ClockId;
  UINT32              ResetId;
  UINT32              Retry;
  BOOLEAN             HpdHigh;
  UINT8               PowerState;
  UINT8               LaneCount;

  if (DisplayState == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  PortIndex = DisplayState->PortIndex;
  if ((PortIndex > 5U) || (PortIndex == 2U)) {
    return EFI_NOT_FOUND;
  }

  if (!DisplayState->PortEnable[PortIndex]) {
    return EFI_NOT_FOUND;
  }

  LinkInfo = AllocateZeroPool (sizeof (DPU_LINK_INFO));
  ConnPriv = AllocateZeroPool (sizeof (DPU_CONN_PRIVATE));
  if ((LinkInfo == NULL) || (ConnPriv == NULL)) {
    if (LinkInfo != NULL) {
      FreePool (LinkInfo);
    }

    if (ConnPriv != NULL) {
      FreePool (ConnPriv);
    }

    return EFI_OUT_OF_RESOURCES;
  }

  ConnPriv->LinkInfo              = LinkInfo;
  DisplayState->ConnState.Bpc     = 10U;
  DisplayState->ConnState.Private = ConnPriv;

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&ClockProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate cix clock Protocol %r\n", __func__, Status));
    return Status;
  }

  ConnPriv->ClockProtocol = ClockProtocol;
  Status                  = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&ResetProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate cix reset Protocol %r\n", __func__, Status));
    return Status;
  }

  ConnPriv->ResetProtocol = ResetProtocol;

  switch (PortIndex) {
    case 0:
      ClockId           = CLK_TREE_DPC0_APBCLK;
      ResetId           = DP_RESET0_N;
      ConnPriv->PortId  = 0U;
      ConnPriv->RegBase = USBDP0_CTRL_BASE;
      break;
    case 1:
      ClockId           = CLK_TREE_DPC1_APBCLK;
      ResetId           = DP_RESET1_N;
      ConnPriv->PortId  = 1U;
      ConnPriv->RegBase = USBDP1_CTRL_BASE;
      break;
    case 3:
      ClockId           = CLK_TREE_DPC3_APBCLK;
      ResetId           = DP_RESET3_N;
      ConnPriv->PortId  = 3U;
      ConnPriv->RegBase = USBDP3_CTRL_BASE;
      break;
    case 4:
      ClockId           = CLK_TREE_DPC4_APBCLK;
      ResetId           = DP_RESET4_N;
      ConnPriv->PortId  = 4U;
      ConnPriv->RegBase = USBDP4_CTRL_BASE;
      break;
    default:
      // Safety guard over stock: avoid using uninitialized ClockId/ResetId/RegBase.
      DEBUG ((DEBUG_ERROR, "Invalid Typec ID,  it can't be here!\n"));
      return EFI_NOT_FOUND;
  }

  ClockProtocol->ClockEnable (ClockId);
  ResetProtocol->ResetDeassert (ResetId);
  MicroSecondDelay (100U);

  DptxWrite (ConnPriv->RegBase, 0x94U, 0U);
  DptxWrite (ConnPriv->RegBase, 0x90U, 0x1FU);
  DptxWrite (ConnPriv->RegBase, 0x10CU, 200U);
  DptxWrite (ConnPriv->RegBase, 0x80U, 1U);
  DptxWrite (ConnPriv->RegBase, 0x90U, 0U);
  DptxWrite (ConnPriv->RegBase, 0x94U, 1U);

  UsbDpPhyWrite (ConnPriv->RegBase, 0x54U, 0U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x58U, 0x0FU);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x50U, 0U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x4CU, 0U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x48U, 0U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x40U, 0U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x5CU, 1U);
  MicroSecondDelay (1U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x54U, 1U);
  MicroSecondDelay (1U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x54U, 3U);
  MicroSecondDelay (1U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x54U, 7U);
  MicroSecondDelay (5U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x54U, 0x0FU);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x5CU, 0U);
  MicroSecondDelay (100U);

  TypecPhy = RetrieveUsbDpPhy (ConnPriv->PortId);
  if (TypecPhy != NULL) {
    HpdHigh = FALSE;
    for (Retry = 0; Retry < 3U; Retry++) {
      if (DptxRead (ConnPriv->RegBase, 0x128U) == 1U) {
        HpdHigh = TRUE;
        break;
      }

      MicroSecondDelay (10000U);
    }

    if (!HpdHigh) {
      DEBUG ((DEBUG_WARN, "HPD status is not enabled in 30ms!\n"));
    }

    DptxAuxWriteByte (ConnPriv->RegBase, 0x600U, 2U);
    MicroSecondDelay (1000U);
    DptxAuxWriteByte (ConnPriv->RegBase, 0x600U, 1U);
    MicroSecondDelay (2000U);

    PowerState = 0U;
    DptxAuxRead (ConnPriv->RegBase, 0x600U, &PowerState, 1U);
    if (PowerState == 1U) {
      LaneCount                = TypecPhy->DpPhyGetLaneNum (TypecPhy);
      ConnPriv->TypecLaneCount = LaneCount;
      ConnPriv->TypecPhy       = TypecPhy;
      if (LaneCount != 0U) {
        if (!HpdHigh) {
          for (Retry = 0; Retry < 6U; Retry++) {
            if (DptxRead (ConnPriv->RegBase, 0x128U) == 1U) {
              HpdHigh = TRUE;
              break;
            }

            MicroSecondDelay (10000U);
          }
        }

        if (HpdHigh) {
          DEBUG ((DEBUG_INFO, "One display device is found on typec port%d!\n", PortIndex));
          ConnPriv->PortId             = PortIndex;
          DisplayState->ConnState.Type = PortIndex;
          return EFI_SUCCESS;
        }

        DEBUG ((DEBUG_WARN, "HPD status is still not enabled!\n"));
      } else {
        DEBUG ((DEBUG_WARN, "Dptx->LaneCount is 0\n"));
      }
    } else {
      DEBUG ((DEBUG_WARN, "Power state is 0!\n"));
    }
  }

  UsbDpPhyWrite (ConnPriv->RegBase, 0x54U, 0U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x58U, 0x0FU);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x50U, 0U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x4CU, 0U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x48U, 0U);
  UsbDpPhyWrite (ConnPriv->RegBase, 0x40U, 0U);
  MicroSecondDelay (1U);
  ClockProtocol->ClockDisable (ClockId);
  DEBUG ((DEBUG_ERROR, "No device was plugged on Typec port%d!\n", PortIndex));
  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorInit (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  DPU_CONN_PRIVATE    *ConnPriv;
  DPU_LINK_INFO       *LinkInfo;
  DPU_DISPLAY_TIMING  *Timing;
  EFI_STATUS          Status;
  UINT32              ModeCount;
  UINT32              TargetIdx;
  UINT8               *Edid;
  UINTN               Idx;
  UINT8               SinkIrq;
  UINT32              Timeout;

  if ((DisplayState == NULL) || (DisplayState->ConnState.Private == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  ConnPriv = (DPU_CONN_PRIVATE *)DisplayState->ConnState.Private;
  LinkInfo = ConnPriv->LinkInfo;
  Edid     = DisplayState->ConnState.Edid;

  DpReadEdidOverAux (ConnPriv->RegBase, Edid, FALSE);

  Status = EdidInstallProtocol (Edid);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Install EdidDiscoverProtocol Error! Status:%r\n[Fun]:%a\n[Line]:%d\n", Status, __func__, __LINE__));
  }

  ModeCount = EdidCountModes (Edid);
  if (ModeCount == 0U) {
    DEBUG ((DEBUG_WARN, "mode number should be > 0)\n"));
    TargetIdx = 0U;
  } else if (ModeCount < 4U) {
    TargetIdx = (ModeCount == 3U) ? 2U : 0U;
  } else {
    TargetIdx = 3U;
  }

  Timing = NULL;
  if (EFI_ERROR (EdidGetTimingByIndex (TargetIdx, Edid, &Timing))) {
    // Safety fallback over stock (which leaves stack Timing uninitialized on 0 valid modes).
    Timing = (DPU_DISPLAY_TIMING *)(VOID *)mDpuFallbackModes[2];
  }

  ConnPriv->LongDelayUs = 0U;
  ConnPriv->PanelId     = EdidGetPanelId (Edid);
  DEBUG ((DEBUG_INFO, "PanelID: 0x%08X\n", ConnPriv->PanelId));

  if (ConnPriv->PanelId == 0x410CC254U) {
    ConnPriv->LongDelayUs = 20000000U;
  } else if (ConnPriv->PanelId == 0x30AE63A9U) {
    MicroSecondDelay (5000000U);
  }

  if (ModeCount == 4U) {
    if (Timing->HActive > 0x780U) {
      if (!EFI_ERROR (EdidGetTimingByIndex (2U, Edid, &Timing))) {
        ConnPriv->DualLink = TRUE;
      }
    }
  }

  if ((ModeCount >= 3U) && (Timing->HActive >= 0xF00U)) {
    for (Idx = 0; Idx < ARRAY_SIZE (mDpuFallbackModes); Idx++) {
      Timing = (DPU_DISPLAY_TIMING *)(VOID *)mDpuFallbackModes[Idx];
      if ((Timing->HActive == 0x780U) && (Timing->VActive == 0x438U)) {
        break;
      }
    }

    ConnPriv->DualLink = TRUE;
  }

  ConnPriv->Timing = Timing;
  DEBUG ((DEBUG_INFO, "total %d modes (current pixel clock %d, width %d, height %d)\n", ModeCount, Timing->PixelClock, Timing->HActive, Timing->VActive));

  switch (ConnPriv->PortId) {
    case 0:
      ConnPriv->ClockProtocol->RateSet (CLK_TREE_DP0_PIXEL0, (UINT64)Timing->PixelClock * 10000ULL);
      ConnPriv->ClockProtocol->ClockEnable (CLK_TREE_DP0_PIXEL0);
      ConnPriv->ClockProtocol->ClockEnable (CLK_TREE_DPC0_VIDCLK0);
      break;
    case 1:
      ConnPriv->ClockProtocol->RateSet (CLK_TREE_DP1_PIXEL0, (UINT64)Timing->PixelClock * 10000ULL);
      ConnPriv->ClockProtocol->ClockEnable (CLK_TREE_DP1_PIXEL0);
      ConnPriv->ClockProtocol->ClockEnable (CLK_TREE_DPC1_VIDCLK0);
      break;
    case 3:
      ConnPriv->ClockProtocol->RateSet (CLK_TREE_DP3_PIXEL0, (UINT64)Timing->PixelClock * 10000ULL);
      ConnPriv->ClockProtocol->ClockEnable (CLK_TREE_DP3_PIXEL0);
      ConnPriv->ClockProtocol->ClockEnable (CLK_TREE_DPC3_VIDCLK0);
      break;
    case 4:
      ConnPriv->ClockProtocol->RateSet (CLK_TREE_DP4_PIXEL0, (UINT64)Timing->PixelClock * 10000ULL);
      ConnPriv->ClockProtocol->ClockEnable (CLK_TREE_DP4_PIXEL0);
      ConnPriv->ClockProtocol->ClockEnable (CLK_TREE_DPC4_VIDCLK0);
      break;
    default:
      break;
  }

  LinkInfo->Status = 0U;
  SinkIrq          = 0U;
  DptxAuxRead (ConnPriv->RegBase, 0x111U, &SinkIrq, 1U);
  DptxAuxWriteByte (ConnPriv->RegBase, 0x111U, 0U);
  for (Timeout = 10U; (SinkIrq != 0U) && (Timeout != 0U); Timeout--) {
    MicroSecondDelay (50U);
    DptxAuxRead (ConnPriv->RegBase, 0x111U, &SinkIrq, 1U);
  }

  DptxWrite (ConnPriv->RegBase, 0x90U, 0U);
  DptxWrite (ConnPriv->RegBase, 0x94U, 1U);
  DptxWrite (ConnPriv->RegBase, 0x80U, 1U);
  DptxWrite (ConnPriv->RegBase, 0x24U, 0x12U);
  DptxWrite (ConnPriv->RegBase, 0x10CU, 200U);
  DptxWrite (ConnPriv->RegBase, 0x850U, 0x40U);

  DptxAuxRead (ConnPriv->RegBase, 0U, ConnPriv->Dpcd, 0x0FU);
  if (ConnPriv->TypecLaneCount == 0U) {
    ConnPriv->MaxLaneCount = ConnPriv->Dpcd[2] & 0x1FU;
    ConnPriv->MaxLinkRate  = 10U;
  } else {
    ConnPriv->MaxLaneCount = ConnPriv->TypecLaneCount;
    ConnPriv->MaxLinkRate  = (ConnPriv->TypecLaneCount == 2U) ? 20U : 10U;
  }

  if (ConnPriv->MaxLaneCount > 4U) {
    ConnPriv->MaxLaneCount = 4U;
  }

  LinkInfo->LinkRate      = ConnPriv->MaxLinkRate;
  ConnPriv->EnhancedFrame = (ConnPriv->Dpcd[0] > 0x10U) && ((ConnPriv->Dpcd[2] & 0x80U) != 0U);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorDetect (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return (EFI_STATUS)1;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorEnable (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  DPU_CONN_PRIVATE  *ConnPriv;
  DPU_LINK_INFO     *LinkInfo;
  UINT32            Tries;
  UINT8             MaxLane;
  UINT64            MaxRate;
  INT32             Status;
  BOOLEAN           Done;
  UINTN             Lane;
  UINT8             LinkCfg[2];
  UINT8             DownspreadCfg[2];
  UINT8             LaneStatus[2];
  UINT8             AdjustReq[2];
  UINT8             AlignStatus;
  UINT32            Count;
  UINT32            EqCnt;
  UINT32            Swing;
  UINT32            PreEmp;
  UINT32            Val;
  INT32             Remaining;

  if ((DisplayState == NULL) || (DisplayState->ConnState.Private == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  ConnPriv = (DPU_CONN_PRIVATE *)DisplayState->ConnState.Private;
  LinkInfo = ConnPriv->LinkInfo;

  DptxAuxWriteByte (ConnPriv->RegBase, 0x600U, 1U);
  DptxWrite (ConnPriv->RegBase, 0x14U, 1U);
  MaxLane = ConnPriv->MaxLaneCount;
  MaxRate = LinkInfo->LinkRate;

  for (Tries = 0; Tries < DPU_LT_MAX_TRIES; Tries++) {
    MicroSecondDelay (20U);
    ConnPriv->LinkRate  = ConnPriv->MaxLinkRate;
    ConnPriv->LaneCount = ConnPriv->MaxLaneCount;
    if (ConnPriv->MaxLaneCount == 0U) {
      DEBUG ((DEBUG_WARN, "Failed to get Rx Max Lane count\n"));
    }

    if (MaxLane < ConnPriv->LaneCount) {
      ConnPriv->LaneCount = MaxLane;
    }

    if ((UINT8)MaxRate < ConnPriv->LinkRate) {
      ConnPriv->LinkRate = (UINT8)MaxRate;
    }

    LinkInfo->LinkRate  = MaxRate;
    LinkInfo->LaneCount = MaxLane;
    DEBUG ((DEBUG_INFO, "UsbDpInitTraining \n"));
    ConnPriv->LtState = 0U;
    Status            = 0;
    Done              = FALSE;

    while ((Status == 0) && !Done) {
      switch (ConnPriv->LtState) {
        case 0:
          ConnPriv->EqLoopCount = 0ULL;
          ConnPriv->LtState     = 1U;
          for (Lane = 0; Lane < LinkInfo->LaneCount; Lane++) {
            ConnPriv->CrCount[Lane] = 0ULL;
          }

          DptxWrite (ConnPriv->RegBase, 0x04U, LinkInfo->LaneCount);
          DptxWrite (ConnPriv->RegBase, 0x00U, ConnPriv->LinkRate);
          LinkCfg[0] = ConnPriv->LinkRate;
          LinkCfg[1] = (UINT8)LinkInfo->LaneCount;
          if (ConnPriv->EnhancedFrame) {
            LinkCfg[1] |= 0x80U;
            DptxWrite (ConnPriv->RegBase, 0x08U, 1U);
          }

          Status = DptxAuxWrite (ConnPriv->RegBase, 0x100U, LinkCfg, 2U);
          if (Status != 0) {
            DEBUG ((DEBUG_INFO, "Link Training start failed!\n"));
            break;
          }

          DownspreadCfg[0] = 0x10U;
          DownspreadCfg[1] = 0x01U;
          Status           = DptxAuxWrite (ConnPriv->RegBase, 0x107U, DownspreadCfg, 2U);

          if (ConnPriv->TypecPhy != NULL) {
            ConnPriv->TypecPhy->DpPhyPowerOn (ConnPriv->TypecPhy);
          }

          UsbDpPhyWrite (ConnPriv->RegBase, 0x4CU, 0x0FU);
          UsbDpPhyWrite (ConnPriv->RegBase, 0x48U, 0x0FU);
          UsbDpPhyWrite (ConnPriv->RegBase, 0x58U, 0U);
          UsbDpPhyWrite (ConnPriv->RegBase, 0x40U, 1U);

          for (Count = 0; Count < DPU_MAX_POLL_COUNT; Count++) {
            if ((MmioRead32 ((UINTN)(ConnPriv->RegBase + 0xFF44U)) & 1U) != 0U) {
              break;
            }

            MicroSecondDelay (1U);
          }

          if (Count == DPU_MAX_POLL_COUNT) {
            DEBUG ((DEBUG_ERROR, "%a timeout! loop_cn = %d \n", "UsbDpPhyCmnReadyAck", DPU_MAX_POLL_COUNT));
          }

          UsbDpPhyWrite (ConnPriv->RegBase, 0x68U, 1U);
          for (Count = 0; Count < DPU_MAX_POLL_COUNT; Count++) {
            if ((MmioRead32 ((UINTN)(ConnPriv->RegBase + 0xFF6CU)) & 1U) != 0U) {
              break;
            }

            MicroSecondDelay (1U);
          }

          if (Count == DPU_MAX_POLL_COUNT) {
            DEBUG ((DEBUG_ERROR, "%a timeout! loop_cn = %d \n", "UsbDpPhyLanePllAckReady", DPU_MAX_POLL_COUNT));
          }

          UsbDpPhyWrite (ConnPriv->RegBase, 0x60U, 4U);
          UsbDpPhyPwrStateAck (ConnPriv->RegBase, 4U);
          UsbDpPhyWrite (ConnPriv->RegBase, 0x60U, 0U);
          UsbDpPhyWrite (ConnPriv->RegBase, 0x60U, 1U);
          UsbDpPhyPwrStateAck (ConnPriv->RegBase, 1U);
          UsbDpPhyWrite (ConnPriv->RegBase, 0x60U, 0U);
          UsbDpPhyWrite (ConnPriv->RegBase, 0x50U, 1U);

          if (Status != 0) {
            DEBUG ((DEBUG_INFO, "Link Training start failed!\n"));
          }

          break;

        case 1:
          for (Lane = 0; Lane < ConnPriv->LaneCount; Lane++) {
            ConnPriv->TrainSet[Lane] = 0U;
          }

          DptxSetTrainingPattern (ConnPriv, 1U);
          (VOID)DptxAuxWrite (ConnPriv->RegBase, 0x103U, ConnPriv->TrainSet, ConnPriv->LaneCount);

          // Safety guard: bound CR loop (stock loops until CR lock, AUX fail, or max reached).
          Status = -1;
          for (Count = 0; Count < DPU_LT_MAX_CR_LOOP; Count++) {
            DpTrainingCrIntervalDelay (ConnPriv->Dpcd);
            Status = DptxAuxRead (ConnPriv->RegBase, 0x202U, LaneStatus, 2U);
            if (Status != 0) {
              break;
            }

            Status = DptxAuxRead (ConnPriv->RegBase, 0x206U, AdjustReq, 2U);
            if (Status != 0) {
              break;
            }

            if (DpCheckClockRecovery (LaneStatus, ConnPriv->LaneCount) == 0) {
              ConnPriv->LtState = 2U;
              DEBUG ((DEBUG_INFO, "Link Training Clock Recovery success\n"));
              Status = 0;
              break;
            }

            for (Lane = 0; Lane < ConnPriv->LaneCount; Lane++) {
              Val    = ConnPriv->TrainSet[Lane];
              Swing  = DpGetLaneStatusBits (AdjustReq, Lane);
              PreEmp = DpGetLanePreEmpBits (AdjustReq, Lane);
              if ((Swing == (Val & 3U)) && (PreEmp == ((Val >> 3) & 3U))) {
                ConnPriv->CrCount[Lane]++;
              }

              if ((ConnPriv->CrCount[Lane] == 5ULL) || (Swing == 3U) || (PreEmp == 3U)) {
                DEBUG ((DEBUG_INFO, "CR Max reached (%d,%d)\n", (UINT32)ConnPriv->CrCount[Lane], Swing));
                UsbDpReduceLinkRate (ConnPriv);
                Status = -1;
                break;
              }
            }

            if (Status != 0) {
              break;
            }

            DpUpdateTrainSet (ConnPriv, AdjustReq, NULL, NULL);
            Status = DptxAuxWrite (ConnPriv->RegBase, 0x103U, ConnPriv->TrainSet, ConnPriv->LaneCount);
            if (Status != 0) {
              break;
            }

            Status = -1;
          }

          if (Status != 0) {
            DEBUG ((DEBUG_INFO, "Link Training CR failed!\n"));
          }

          break;

        case 2:
          DptxSetTrainingPattern (ConnPriv, 2U);
          Status = 0;
          for (EqCnt = 0; EqCnt < DPU_LT_MAX_EQ_LOOP; EqCnt++) {
            DpTrainingEqIntervalDelay (ConnPriv->Dpcd[0x0E], 4000U);
            Status = DptxAuxRead (ConnPriv->RegBase, 0x202U, LaneStatus, 2U);
            if (Status != 0) {
              break;
            }

            if (DpCheckClockRecovery (LaneStatus, ConnPriv->LaneCount) != 0) {
              UsbDpReduceLinkRate (ConnPriv);
              Status = -1;
              break;
            }

            Status = DptxAuxRead (ConnPriv->RegBase, 0x206U, AdjustReq, 2U);
            if (Status != 0) {
              break;
            }

            Status = DptxAuxRead (ConnPriv->RegBase, 0x204U, &AlignStatus, 1U);
            if (Status != 0) {
              break;
            }

            DpUpdateTrainSet (ConnPriv, AdjustReq, NULL, NULL);
            if (DpCheckChannelEq (LaneStatus, AlignStatus, ConnPriv->LaneCount) == 0) {
              DptxSetTrainingPattern (ConnPriv, 0U);
              DEBUG ((DEBUG_INFO, "Link Training success\n"));
              DEBUG ((DEBUG_INFO, "final link rate = 0x%.2x, Lane count = 0x%.2x\n", ConnPriv->LinkRate, ConnPriv->LaneCount));
              ConnPriv->LtState = 3U;
              Status            = 0;
              break;
            }

            ConnPriv->EqLoopCount++;
            if (ConnPriv->EqLoopCount > DPU_LT_MAX_EQ_LOOP) {
              UsbDpReduceLinkRate (ConnPriv);
              DEBUG ((DEBUG_INFO, "beyond MAX_EQ_LOOP\n"));
            }

            MicroSecondDelay (50000U);
            DptxAuxWrite (ConnPriv->RegBase, 0x103U, ConnPriv->TrainSet, ConnPriv->LaneCount);
          }

          if (Status != 0) {
            DEBUG ((DEBUG_INFO, "Link Training EQ failed!\n"));
          }

          break;

        case 3:
          Done = TRUE;
          break;

        case 4:
          DEBUG ((DEBUG_INFO, "Link Training FAILED!\n"));
          Status = -1;
          break;

        default:
          Done = TRUE;
          break;
      }
    }

    if (Done) {
      break;
    }

    MicroSecondDelay (400000U);
  }

  DptxWrite (ConnPriv->RegBase, 0x14U, 0U);
  DpProgramStream (ConnPriv);

  Remaining = (INT32)ConnPriv->LongDelayUs;
  if (Remaining != 0) {
    do {
      DptxAuxWriteByte (ConnPriv->RegBase, 0x600U, 1U);
      MicroSecondDelay (400000U);
      Remaining -= 400000;
    } while (Remaining >= 0);

    DptxAuxWriteByte (ConnPriv->RegBase, 0x600U, 1U);
  }

  return EFI_SUCCESS;
}

STATIC CIX_CONNECTOR_PROTOCOL mUsbDpConnectorProtocol = {
  NULL,
  UsbDpConnectorPreInit,
  UsbDpConnectorInit,
  NULL,
  UsbDpConnectorDetect,
  NULL,
  NULL,
  NULL,
  UsbDpConnectorEnable,
  DpConnectorDisable,
  NULL
};

// -----------------------------------------------------------------------------
// Driver Entry Point
// -----------------------------------------------------------------------------

EFI_STATUS
EFIAPI
DpuDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  Handle;

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gCixCrtcProtocolGuid,
                  &mCixCrtcProtocol,
                  NULL
                  );
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gCixConnectorProtocolGuid,
                  &mEdpConnectorProtocol,
                  NULL
                  );
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gCixConnectorProtocolGuid,
                  &mUsbDpConnectorProtocol,
                  NULL
                  );
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return EFI_SUCCESS;
}
