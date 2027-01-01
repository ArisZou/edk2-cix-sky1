/** @file
  Live SPI NOR csu_pm_config.bin (PMCF v3.0 @ 0x3FC000) editor with bit-exact CRC verification
  and EC manual fan duty helper.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/UefiRuntimeServicesTableLib.h>
#include "SetupManager.h"
#include "PmConfigFlash.h"
#include <Protocol/BlockIo.h>
#include <Protocol/DiskIo.h>
#include <Protocol/HiiPopup.h>
#include <Protocol/EcPlatformProtocol.h>
#include <Library/HiiLib.h>
#include <Library/DxeServicesLib.h>

#define PMCF_FLASH_OFFSET  0x3FC000ULL
#define PMCF_FLASH_SIZE    4096
#define PMCF_SIGNATURE     0x46434D50U  // 'PMCF'
#define PMCF_V30_LEN       0xDC0U
#define PMCF_WRITE_TRIES   3

// Verified exact byte offsets in Orange Pi 6 Plus PMCF v3.0
#define OFF_THERMAL_TRIP_SOC   0x076
#define OFF_VMIN_DISABLE       0xD03
#define OFF_VMIN_PROFILE       0xD07
#define OFF_NOC_IDLE_ENABLE    0xD0B
#define OFF_SPT_ENABLE_MASK    0xD1F
#define OFF_SPT_SETPOINT_FAST  0xD23
#define OFF_SPT_SETPOINT_SLOW  0xD27
#define OFF_SPT_SETPOINT_DIE   0xD2F
#define OFF_WDT_TIMEOUT        0xD47
#define OFF_OPP_100M_ENABLE    0xD4B

#define PMCF_THERMAL_TRIP_MIN_C   75U
#define PMCF_THERMAL_TRIP_MAX_C   115U
#define PMCF_SPT_FAST_MIN_MW      15000U
#define PMCF_SPT_FAST_MAX_MW      65000U
#define PMCF_SPT_SLOW_MIN_MW      15000U
#define PMCF_SPT_SLOW_MAX_MW      55000U
#define PMCF_SPT_DIE_MIN_C        70U
#define PMCF_SPT_DIE_MAX_C        105U
#define PMCF_WDT_MIN_SEC          5U
#define PMCF_WDT_MAX_SEC          60U

STATIC EFI_GUID  mPmConfigVarGuid = PM_CONFIG_VAR_GUID;

//
// Firmware file with the factory csu_pm_config.bin of the board, added by the
// board .fdf.  Boards without it (other flash layout, no vendor file) cannot
// reset the PMCF from Setup.
//
STATIC EFI_GUID  mPmConfigStockFileGuid = {
  0x64be59e4, 0x9126, 0x4dfe, { 0xa9, 0x8c, 0xe2, 0xbe, 0x44, 0x39, 0xba, 0xe1 }
};

//
// The last block known to be good on the flash.  When a write leaves the block
// damaged, the next try has nothing else to start from or to go back to.
//
STATIC UINT8    mLastGoodPmcf[PMCF_FLASH_SIZE];
STATIC BOOLEAN  mHaveLastGoodPmcf = FALSE;

STATIC VOID
WriteU32 (
  IN OUT UINT8   *Buf,
  IN     UINTN   Offset,
  IN     UINT32  Val
  )
{
  CopyMem (Buf + Offset, &Val, sizeof (UINT32));
}

STATIC UINT32
ReadU32 (
  IN CONST UINT8  *Buf,
  IN       UINTN  Offset
  )
{
  UINT32  Val;

  CopyMem (&Val, Buf + Offset, sizeof (UINT32));
  return Val;
}

STATIC UINT32
PackConfigData (
  IN BOOLEAN  Valid,
  IN UINT32   RawValue
  )
{
  if (!Valid) {
    return 0xFFFFFFFFU;
  }

  return (RawValue << 1) | 0U;  // bit 0 = 0 means PM_CONFIG_VALID
}

STATIC VOID
ComputePmcfChecksum (
  IN OUT UINT8   *Buf,
  IN     UINT32  Length,
  OUT    UINT32  *OutCrc1,
  OUT    UINT32  *OutCrc2
  )
{
  UINT32  Idx;
  UINT32  Cka;
  UINT32  Ckb;

  WriteU32 (Buf, 16, 0);
  WriteU32 (Buf, 20, 0);
  Cka = 0;
  Ckb = 0;
  for (Idx = 0; (Idx * 4) < Length; Idx++) {
    Cka += ReadU32 (Buf, Idx * 4);
    Ckb += Cka;
  }

  WriteU32 (Buf, 16, Cka);
  WriteU32 (Buf, 20, Ckb);
  if (OutCrc1 != NULL) {
    *OutCrc1 = Cka;
  }

  if (OutCrc2 != NULL) {
    *OutCrc2 = Ckb;
  }
}

/**
  Check the header and both checksums of a PMCF block.
**/
STATIC BOOLEAN
IsPmcfValid (
  IN CONST UINT8  *Buf
  )
{
  UINT32  Length;
  UINT32  Offset;
  UINT32  Cka;
  UINT32  Ckb;

  Length = ReadU32 (Buf, 8);
  if ((ReadU32 (Buf, 12) != PMCF_SIGNATURE) || (Length < PMCF_V30_LEN) || (Length > PMCF_FLASH_SIZE) || ((Length & 3U) != 0)) {
    return FALSE;
  }

  Cka = 0;
  Ckb = 0;
  for (Offset = 0; Offset < Length; Offset += 4) {
    if ((Offset != 16) && (Offset != 20)) {
      Cka += ReadU32 (Buf, Offset);
    }

    Ckb += Cka;
  }

  return (BOOLEAN)((ReadU32 (Buf, 16) == Cka) && (ReadU32 (Buf, 20) == Ckb));
}

STATIC UINT16
ClampU16 (
  IN UINT16  Value,
  IN UINT16  MinValue,
  IN UINT16  MaxValue
  )
{
  if (Value < MinValue) {
    return MinValue;
  }

  if (Value > MaxValue) {
    return MaxValue;
  }

  return Value;
}

STATIC VOID
ShowPmPopup (
  IN EFI_HII_HANDLE  HiiHandle,
  IN EFI_STRING_ID   MsgToken
  )
{
  EFI_HII_POPUP_PROTOCOL   *Popup;
  EFI_HII_POPUP_SELECTION  Selection;

  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiHiiPopupProtocolGuid, NULL, (VOID **)&Popup)) && (Popup != NULL)) {
    Popup->CreatePopup (Popup, EfiHiiPopupStyleInfo, EfiHiiPopupTypeOk, HiiHandle, MsgToken, &Selection);
  }
}

STATIC BOOLEAN
ConfirmPmcfFlashWrite (
  IN EFI_HII_HANDLE  HiiHandle
  )
{
  EFI_STATUS                Status;
  EFI_HII_POPUP_PROTOCOL    *Popup;
  EFI_HII_POPUP_SELECTION   Selection;

  //
  // Fail closed: require an explicit Warning Yes/No confirmation before any
  // write to SPI NOR.  If no popup protocol is available, do not touch flash.
  //
  Popup     = NULL;
  Selection = EfiHiiPopupSelectionNo;
  Status    = gBS->LocateProtocol (&gEfiHiiPopupProtocolGuid, NULL, (VOID **)&Popup);
  if (EFI_ERROR (Status) || (Popup == NULL)) {
    return FALSE;
  }

  Status = Popup->CreatePopup (
                    Popup,
                    EfiHiiPopupStyleWarning,
                    EfiHiiPopupTypeYesNo,
                    HiiHandle,
                    STRING_TOKEN (STR_PMCF_WARN_FLASH),
                    &Selection
                    );
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  return (BOOLEAN)(Selection == EfiHiiPopupSelectionYes);
}

STATIC EFI_STATUS
LocateNorFlashDiskIo (
  OUT EFI_DISK_IO_PROTOCOL  **DiskIoOut,
  OUT UINT32                *MediaIdOut
  )
{
  EFI_STATUS                Status;
  EFI_HANDLE                *Handles;
  UINTN                     HandleCount;
  UINTN                     Idx;
  EFI_DEVICE_PATH_PROTOCOL  *Dp;
  EFI_DEVICE_PATH_PROTOCOL  *Node;
  EFI_BLOCK_IO_PROTOCOL     *BlockIo;

  *DiskIoOut  = NULL;
  *MediaIdOut = 0;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiDiskIoProtocolGuid, NULL, &HandleCount, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (Idx = 0; Idx < HandleCount; Idx++) {
    Dp = DevicePathFromHandle (Handles[Idx]);
    if (Dp == NULL) {
      continue;
    }

    for (Node = Dp; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
      if ((DevicePathType (Node) == HARDWARE_DEVICE_PATH) &&
          (DevicePathSubType (Node) == HW_VENDOR_DP) &&
          CompareGuid (&((VENDOR_DEVICE_PATH *)Node)->Guid, &gCixNorFlashDevicePathGuid))
      {
        Status = gBS->HandleProtocol (Handles[Idx], &gEfiDiskIoProtocolGuid, (VOID **)DiskIoOut);
        if (!EFI_ERROR (Status)) {
          if (!EFI_ERROR (gBS->HandleProtocol (Handles[Idx], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo)) &&
              (BlockIo != NULL) &&
              (BlockIo->Media != NULL))
          {
            *MediaIdOut = BlockIo->Media->MediaId;
          }

          FreePool (Handles);
          return EFI_SUCCESS;
        }
      }
    }
  }

  FreePool (Handles);
  return EFI_NOT_FOUND;
}

/**
  Tell whether the PMCF block on the flash is exactly this one.
**/
STATIC BOOLEAN
PmcfOnFlashIs (
  IN  EFI_DISK_IO_PROTOCOL  *DiskIo,
  IN  UINT32                MediaId,
  IN  CONST UINT8           *Buf,
  OUT UINT8                 *Verify
  )
{
  if (EFI_ERROR (DiskIo->ReadDisk (DiskIo, MediaId, PMCF_FLASH_OFFSET, PMCF_FLASH_SIZE, Verify))) {
    return FALSE;
  }

  return (BOOLEAN)(CompareMem (Buf, Verify, PMCF_FLASH_SIZE) == 0);
}

STATIC BOOLEAN
WriteAndVerifyPmcf (
  IN  EFI_DISK_IO_PROTOCOL  *DiskIo,
  IN  UINT32                MediaId,
  IN  CONST UINT8           *Buf,
  OUT UINT8                 *Verify
  )
{
  if (EFI_ERROR (DiskIo->WriteDisk (DiskIo, MediaId, PMCF_FLASH_OFFSET, PMCF_FLASH_SIZE, (VOID *)Buf))) {
    return FALSE;
  }

  return PmcfOnFlashIs (DiskIo, MediaId, Buf, Verify);
}

/**
  Replace the PMCF block.  If the new block cannot be written and verified, put
  the last good one back.

  @param[in]  Buf      A valid block of PMCF_FLASH_SIZE bytes.
  @param[out] Message  What to tell the user when this fails.
**/
STATIC EFI_STATUS
UpdatePmcf (
  IN  EFI_DISK_IO_PROTOCOL  *DiskIo,
  IN  UINT32                MediaId,
  IN  CONST UINT8           *Buf,
  OUT EFI_STRING_ID         *Message
  )
{
  EFI_STATUS  Status;
  UINT8       *Verify;
  UINTN       Try;

  *Message = STRING_TOKEN (STR_PMCF_ERR_SPI);
  Verify   = AllocatePool (PMCF_FLASH_SIZE);
  if (Verify == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = DiskIo->ReadDisk (DiskIo, MediaId, PMCF_FLASH_OFFSET, PMCF_FLASH_SIZE, Verify);
  if (EFI_ERROR (Status)) {
    FreePool (Verify);
    return Status;
  }

  if (IsPmcfValid (Verify)) {
    CopyMem (mLastGoodPmcf, Verify, PMCF_FLASH_SIZE);
    mHaveLastGoodPmcf = TRUE;
  }

  for (Try = 0; Try < PMCF_WRITE_TRIES; Try++) {
    if (WriteAndVerifyPmcf (DiskIo, MediaId, Buf, Verify)) {
      CopyMem (mLastGoodPmcf, Buf, PMCF_FLASH_SIZE);
      mHaveLastGoodPmcf = TRUE;
      FreePool (Verify);
      return EFI_SUCCESS;
    }
  }

  //
  // Say that nothing changed only when the flash really holds a good block: it
  // was never touched, or the last good block could be put back.
  //
  *Message = STRING_TOKEN (STR_PMCF_ERR_DAMAGED);
  if (mHaveLastGoodPmcf) {
    if (PmcfOnFlashIs (DiskIo, MediaId, mLastGoodPmcf, Verify)) {
      *Message = STRING_TOKEN (STR_PMCF_ERR_WRITE);
    } else {
      for (Try = 0; Try < PMCF_WRITE_TRIES; Try++) {
        if (WriteAndVerifyPmcf (DiskIo, MediaId, mLastGoodPmcf, Verify)) {
          *Message = STRING_TOKEN (STR_PMCF_ERR_WRITE);
          break;
        }
      }
    }
  }

  FreePool (Verify);
  return EFI_DEVICE_ERROR;
}

/**
  Get the factory PMCF block of this board and check it.

  @param[out] Buf  PMCF_FLASH_SIZE bytes.
**/
STATIC EFI_STATUS
GetStockPmcf (
  OUT UINT8  *Buf
  )
{
  EFI_STATUS  Status;
  VOID        *Stock;
  UINTN       Size;

  Stock  = NULL;
  Size   = 0;
  Status = GetSectionFromAnyFv (&mPmConfigStockFileGuid, EFI_SECTION_RAW, 0, &Stock, &Size);
  if (EFI_ERROR (Status)) {
    return EFI_NOT_FOUND;
  }

  if (Size != PMCF_FLASH_SIZE) {
    FreePool (Stock);
    return EFI_VOLUME_CORRUPTED;
  }

  CopyMem (Buf, Stock, PMCF_FLASH_SIZE);
  FreePool (Stock);

  return IsPmcfValid (Buf) ? EFI_SUCCESS : EFI_VOLUME_CORRUPTED;
}

EFI_STATUS
PmConfigApplyLiveFanDuty (
  IN UINT8  Duty
  )
{
  EFI_STATUS            Status;
  EC_PLATFORM_PROTOCOL  *Ec;
  EC_PARAM              Params;

  Status = gBS->LocateProtocol (&gCixEcPlatformProtocolGuid, NULL, (VOID **)&Ec);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((Duty >= 10) && (Duty <= 100)) {
    ZeroMem (&Params, sizeof (Params));
    Params.ThermalAutoFanCtl.FanAutoFlg = 0;  // manual mode
    Status = Ec->Transfer (Ec, EC_COMMAND_SET_THERMAL_AUTO_FAN_CTL, &Params, NULL);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    ZeroMem (&Params, sizeof (Params));
    Params.PwmSetDuty.Duty    = Duty;
    Params.PwmSetDuty.Index   = 0;
    Params.PwmSetDuty.PwmType = 0;
    Status = Ec->Transfer (Ec, EC_COMMAND_SET_FAN_DUTY, &Params, NULL);
  } else {
    ZeroMem (&Params, sizeof (Params));
    Params.ThermalAutoFanCtl.FanAutoFlg = EC_FAN_MODE_AUTO;
    Status = Ec->Transfer (Ec, EC_COMMAND_SET_THERMAL_AUTO_FAN_CTL, &Params, NULL);
  }

  return Status;
}

EFI_STATUS
PmConfigApplyToSpi (
  IN EFI_HII_HANDLE  HiiHandle
  )
{
  EFI_STATUS            Status;
  PM_CONFIG_SETUP_DATA  Cfg;
  EFI_DISK_IO_PROTOCOL  *DiskIo;
  UINT32                MediaId;
  UINT8                 *Buf;
  UINT32                Length;
  UINT16                ThermalTripC;
  UINT16                SptFastPowerMw;
  UINT16                SptSlowPowerMw;
  UINT16                SptDieTempC;
  UINT16                WdtTimeoutSec;
  EFI_STRING_ID         Message;

  if (!ConfirmPmcfFlashWrite (HiiHandle)) {
    return EFI_ABORTED;
  }

  ZeroMem (&Cfg, sizeof (Cfg));
  if (!HiiGetBrowserData (&mPmConfigVarGuid, PM_CONFIG_VAR_NAME, sizeof (Cfg), (UINT8 *)&Cfg)) {
    UINTN  DataSize = sizeof (Cfg);
    Status = gRT->GetVariable (PM_CONFIG_VAR_NAME, &mPmConfigVarGuid, NULL, &DataSize, &Cfg);
    if (EFI_ERROR (Status)) {
      ShowPmPopup (HiiHandle, STRING_TOKEN (STR_PMCF_ERR_SPI));
      return Status;
    }
  }

  Status = LocateNorFlashDiskIo (&DiskIo, &MediaId);
  if (EFI_ERROR (Status)) {
    ShowPmPopup (HiiHandle, STRING_TOKEN (STR_PMCF_ERR_SPI));
    return Status;
  }

  Buf = AllocatePool (PMCF_FLASH_SIZE);
  if (Buf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = DiskIo->ReadDisk (DiskIo, MediaId, PMCF_FLASH_OFFSET, PMCF_FLASH_SIZE, Buf);
  if (EFI_ERROR (Status)) {
    FreePool (Buf);
    ShowPmPopup (HiiHandle, STRING_TOKEN (STR_PMCF_ERR_SPI));
    return Status;
  }

  if (!IsPmcfValid (Buf) && mHaveLastGoodPmcf) {
    //
    // A failed write has damaged the block.  Never build on that.
    //
    CopyMem (Buf, mLastGoodPmcf, PMCF_FLASH_SIZE);
  }

  if (!IsPmcfValid (Buf)) {
    FreePool (Buf);
    ShowPmPopup (HiiHandle, STRING_TOKEN (STR_PMCF_ERR_HDR));
    return EFI_VOLUME_CORRUPTED;
  }

  //
  // Clamp every runtime-configurable field to its safe hardware range before
  // writing it into the PMCF image.
  //
  ThermalTripC    = ClampU16 (Cfg.ThermalTripC, PMCF_THERMAL_TRIP_MIN_C, PMCF_THERMAL_TRIP_MAX_C);
  SptFastPowerMw  = ClampU16 (Cfg.SptFastPowerMw, PMCF_SPT_FAST_MIN_MW, PMCF_SPT_FAST_MAX_MW);
  SptSlowPowerMw  = ClampU16 (Cfg.SptSlowPowerMw, PMCF_SPT_SLOW_MIN_MW, PMCF_SPT_SLOW_MAX_MW);
  SptDieTempC     = ClampU16 (Cfg.SptDieTempC, PMCF_SPT_DIE_MIN_C, PMCF_SPT_DIE_MAX_C);
  WdtTimeoutSec   = Cfg.WdtTimeoutSec;

  if (Cfg.ThermalTripMode == 1) {
    WriteU32 (Buf, OFF_THERMAL_TRIP_SOC, PackConfigData (TRUE, ThermalTripC));
  } else {
    WriteU32 (Buf, OFF_THERMAL_TRIP_SOC, PackConfigData (FALSE, 0));
  }

  if (Cfg.Opp100MMode == 1) {
    WriteU32 (Buf, OFF_OPP_100M_ENABLE, PackConfigData (TRUE, 0));
  } else if (Cfg.Opp100MMode == 2) {
    WriteU32 (Buf, OFF_OPP_100M_ENABLE, PackConfigData (TRUE, 1));
  } else {
    WriteU32 (Buf, OFF_OPP_100M_ENABLE, PackConfigData (FALSE, 0));
  }

  if (Cfg.VminDisableMode == 1) {
    WriteU32 (Buf, OFF_VMIN_DISABLE, PackConfigData (TRUE, 0));
  } else if (Cfg.VminDisableMode == 2) {
    WriteU32 (Buf, OFF_VMIN_DISABLE, PackConfigData (TRUE, 1));
  } else {
    WriteU32 (Buf, OFF_VMIN_DISABLE, PackConfigData (FALSE, 0));
  }

  if ((Cfg.VminProfileMode >= 1) && (Cfg.VminProfileMode <= 4)) {
    WriteU32 (Buf, OFF_VMIN_PROFILE, PackConfigData (TRUE, (UINT32)(Cfg.VminProfileMode - 1)));
  } else {
    WriteU32 (Buf, OFF_VMIN_PROFILE, PackConfigData (FALSE, 0));
  }

  if (Cfg.NocIdleMode == 1) {
    WriteU32 (Buf, OFF_NOC_IDLE_ENABLE, PackConfigData (TRUE, 0));
  } else if (Cfg.NocIdleMode == 2) {
    WriteU32 (Buf, OFF_NOC_IDLE_ENABLE, PackConfigData (TRUE, 1));
  } else if (Cfg.NocIdleMode == 3) {
    WriteU32 (Buf, OFF_NOC_IDLE_ENABLE, PackConfigData (TRUE, 2));
  } else {
    WriteU32 (Buf, OFF_NOC_IDLE_ENABLE, PackConfigData (TRUE, 2));
  }

  if (Cfg.SptMaskMode == 1) {
    WriteU32 (Buf, OFF_SPT_ENABLE_MASK, PackConfigData (TRUE, 0x0));
    WriteU32 (Buf, OFF_SPT_SETPOINT_FAST, PackConfigData (FALSE, 0));
    WriteU32 (Buf, OFF_SPT_SETPOINT_SLOW, PackConfigData (FALSE, 0));
    WriteU32 (Buf, OFF_SPT_SETPOINT_DIE, PackConfigData (FALSE, 0));
  } else if ((Cfg.SptMaskMode == 2) || (Cfg.SptMaskMode == 3)) {
    UINT32  Mask = (Cfg.SptMaskMode == 2) ? 0x3U : 0xFU;
    WriteU32 (Buf, OFF_SPT_ENABLE_MASK, PackConfigData (TRUE, Mask));
    WriteU32 (Buf, OFF_SPT_SETPOINT_FAST, PackConfigData (TRUE, SptFastPowerMw));
    WriteU32 (Buf, OFF_SPT_SETPOINT_SLOW, PackConfigData (TRUE, SptSlowPowerMw));
    WriteU32 (Buf, OFF_SPT_SETPOINT_DIE, PackConfigData (TRUE, SptDieTempC));
  } else {
    WriteU32 (Buf, OFF_SPT_ENABLE_MASK, PackConfigData (FALSE, 0));
    WriteU32 (Buf, OFF_SPT_SETPOINT_FAST, PackConfigData (FALSE, 0));
    WriteU32 (Buf, OFF_SPT_SETPOINT_SLOW, PackConfigData (FALSE, 0));
    WriteU32 (Buf, OFF_SPT_SETPOINT_DIE, PackConfigData (FALSE, 0));
  }

  if (WdtTimeoutSec == 0) {
    WriteU32 (Buf, OFF_WDT_TIMEOUT, PackConfigData (TRUE, 5000000U));
  } else {
    WdtTimeoutSec = ClampU16 (WdtTimeoutSec, PMCF_WDT_MIN_SEC, PMCF_WDT_MAX_SEC);
    WriteU32 (Buf, OFF_WDT_TIMEOUT, PackConfigData (TRUE, (UINT32)WdtTimeoutSec * 1000000U));
  }

  Length = ReadU32 (Buf, 8);
  ComputePmcfChecksum (Buf, Length, NULL, NULL);
  Status = UpdatePmcf (DiskIo, MediaId, Buf, &Message);
  FreePool (Buf);

  if (EFI_ERROR (Status)) {
    ShowPmPopup (HiiHandle, Message);
    return Status;
  }

  ShowPmPopup (HiiHandle, STRING_TOKEN (STR_PMCF_APPLY_OK));
  return EFI_SUCCESS;
}

EFI_STATUS
PmConfigResetStockSpi (
  IN EFI_HII_HANDLE  HiiHandle
  )
{
  EFI_STATUS            Status;
  EFI_DISK_IO_PROTOCOL  *DiskIo;
  UINT32                MediaId;
  UINT8                 *Buf;
  EFI_STRING_ID         Message;

  if (!ConfirmPmcfFlashWrite (HiiHandle)) {
    return EFI_ABORTED;
  }

  Status = LocateNorFlashDiskIo (&DiskIo, &MediaId);
  if (EFI_ERROR (Status)) {
    ShowPmPopup (HiiHandle, STRING_TOKEN (STR_PMCF_ERR_SPI));
    return Status;
  }

  Buf = AllocatePool (PMCF_FLASH_SIZE);
  if (Buf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = GetStockPmcf (Buf);
  if (EFI_ERROR (Status)) {
    FreePool (Buf);
    ShowPmPopup (HiiHandle, (Status == EFI_NOT_FOUND) ? STRING_TOKEN (STR_PMCF_ERR_NO_STOCK) : STRING_TOKEN (STR_PMCF_ERR_HDR));
    return Status;
  }

  Status = UpdatePmcf (DiskIo, MediaId, Buf, &Message);
  FreePool (Buf);

  if (EFI_ERROR (Status)) {
    ShowPmPopup (HiiHandle, Message);
    return Status;
  }

  ShowPmPopup (HiiHandle, STRING_TOKEN (STR_PMCF_RESET_OK));
  return EFI_SUCCESS;
}
