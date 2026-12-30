/** @file
  Open-source CIX Sky1 USB Type-C / DisplayPort Combo PHY DXE driver.

  Clean-room replacement for Silicon/CIX/Sky1/Drivers/TypecPhyDxe.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/HwHarvestLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/ShMemLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>
#include <Protocol/ClockId.h>
#include <Protocol/ConfigParamsManageProtocol.h>
#include <Protocol/PlatformConfigParamsManageProtocol.h>
#include <Protocol/ResetId.h>
#include <Protocol/TypecPhy.h>
#include <UsbDpPhy.h>
#include <UsbDpPhyRegister.h>

#define TYPEC_PHY_SIGNATURE  SIGNATURE_32 ('T', 'Y', 'P', 'C')
#define TYPEC_PHY_PORT_COUNT 4U

//
// Internal PHY mode bitmask (CurMode / NextMode)
//
#define PHY_MODE_OFF     0U
#define PHY_MODE_USB     BIT0  /* 1: USB3 only */
#define PHY_MODE_DP      BIT1  /* 2: DP 4-lane only */
#define PHY_MODE_USB_DP  (PHY_MODE_USB | PHY_MODE_DP) /* 3: USB3 + DP 2-lane */

//
// Cadence CDNSP OTG wrapper registers (relative to OtgBaseAddress)
//
#define CDNSP_OTGCMD_OFFSET        0x10U
#define CDNSP_OTGSTS_OFFSET        0x14U
#define CDNSP_OTGSTATE_OFFSET      0x18U

#define CDNSP_OTGCMD_ENTER_HOST    0x0000000AU
#define CDNSP_OTGCMD_EXIT_HOST     0x00000300U
#define CDNSP_OTGSTS_HOST_READY    BIT27
#define CDNSP_OTGSTATE_HOST_MASK   0x00000038U

#define HOST_ON_POLL_COUNT         20U
#define HOST_ON_POLL_DELAY_US      5U
#define HOST_IDLE_POLL_COUNT       400U
#define HOST_IDLE_POLL_DELAY_US    10000U

#define DTS_SHMEM_MIN_SIZE         5U

typedef struct {
  UINT64          OtgBaseAddress;
  UINT32          PhyPrstId;
  UINT32          PhyRstId;
  UINT32          PhyClkId;
  UINT8           DpuIdx;
  HARVEST_TYPE    DpuHarvestType;
} TYPEC_PHY_PORT_DESC;

typedef struct {
  UINT32                Signature;
  EFI_HANDLE            Handle;
  TYPEC_PHY_PROTOCOL    Protocol;
  BOOLEAN               Flip;
  UINT8                 CurMode;
  UINT8                 NextMode;
  UINT8                 ControlIndex;
  UINT32                PhyPrstId;
  UINT32                PhyRstId;
  UINT32                PhyClkId;
  UINT64                OtgBaseAddress;
} TYPEC_PHY_PRIVATE_DATA;

#define TYPEC_PHY_PRIVATE_FROM_PROTOCOL(This) \
  CR ((TYPEC_PHY_PROTOCOL *)(This), TYPEC_PHY_PRIVATE_DATA, Protocol, TYPEC_PHY_SIGNATURE)

STATIC CIX_CLOCK_PROTOCOL                         *mClockProtocol        = NULL;
STATIC CIX_RESET_PROTOCOL                         *mResetProtocol        = NULL;
STATIC CIX_PLATFORM_CONFIG_PARAMS_MANAGE_PROTOCOL *mPlatformConfigParams = NULL;

STATIC CONST UINT8 mDpLaneCountTable[3] = { 0U, 4U, 2U };

STATIC CONST TYPEC_PHY_PORT_DESC mPortDesc[TYPEC_PHY_PORT_COUNT] = {
  {
    0x09010000ULL,
    USB_DP_PHY0_PRST_N,
    USB_DP_PHY0_RST_N,
    CLK_TREE_USB3C_DRD_PHY3_GATE,
    0U,
    DpuCore0
  },
  {
    0x09080000ULL,
    USB_DP_PHY1_PRST_N,
    USB_DP_PHY1_RST_N,
    CLK_TREE_USB3C_0_PHY3_GATE,
    1U,
    DpuCore1
  },
  {
    0x090F0000ULL,
    USB_DP_PHY2_PRST_N,
    USB_DP_PHY2_RST_N,
    CLK_TREE_USB3C_1_PHY3_GATE,
    3U,
    DpuCore3
  },
  {
    0x09160000ULL,
    USB_DP_PHY3_PRST_N,
    USB_DP_PHY3_RST_N,
    CLK_TREE_USB3C_2_PHY3_GATE,
    4U,
    DpuCore4
  }
};

STATIC
UINT32
GetPortPhyBaseAddress (
  IN UINT8  ControlIndex
  )
{
  switch (ControlIndex) {
    case 0U:
      return FixedPcdGet32 (PcdTypecDrdPhyBaseAddress);
    case 1U:
      return FixedPcdGet32 (PcdTypec0PhyBaseAddress);
    case 2U:
      return FixedPcdGet32 (PcdTypec1PhyBaseAddress);
    case 3U:
      return FixedPcdGet32 (PcdTypec2PhyBaseAddress);
    default:
      return 0U;
  }
}

STATIC
EFI_STATUS
TypecPhyPowerOffInternal (
  IN TYPEC_PHY_PRIVATE_DATA  *Private
  )
{
  DEBUG ((DEBUG_ERROR, "control index = %d ,enter TypecPhyPowerOff\n", Private->ControlIndex));

  mResetProtocol->ResetAssert (Private->PhyPrstId);
  mResetProtocol->ResetAssert (Private->PhyRstId);
  mClockProtocol->ClockDisable (Private->PhyClkId);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
TypecPhyInitInternal (
  IN TYPEC_PHY_PRIVATE_DATA  *Private
  )
{
  CONST CDNSP_REG_SEQ  *Seq;
  UINTN                SeqLen;
  UINTN                Idx;

  if ((Private->CurMode == Private->NextMode) ||
      ((Private->CurMode == PHY_MODE_USB) && (Private->NextMode == PHY_MODE_USB_DP)) ||
      ((Private->CurMode == PHY_MODE_DP) && (Private->NextMode == PHY_MODE_USB_DP)))
  {
    DEBUG ((DEBUG_ERROR, "control index = %d , no need reconfig \n", Private->ControlIndex));
    return EFI_SUCCESS;
  }

  DEBUG ((DEBUG_ERROR, "Control Index = %d, enter TypecPhyInit\n", Private->ControlIndex));

  mResetProtocol->ResetAssert (Private->PhyPrstId);
  mResetProtocol->ResetAssert (Private->PhyRstId);
  mClockProtocol->ClockEnable (Private->PhyClkId);
  gBS->Stall (10);
  mResetProtocol->ResetDeassert (Private->PhyPrstId);
  gBS->Stall (10);

  if (Private->NextMode == PHY_MODE_DP) {
    // Stock quirk: DpNormalRegConf is used for DP-only 4-lane regardless of Flip.
    Seq    = DpNormalRegConf;
    SeqLen = ARRAY_SIZE (DpNormalRegConf);
  } else if (Private->Flip) {
    Seq    = UsbDpFlipRegConf;
    SeqLen = ARRAY_SIZE (UsbDpFlipRegConf);
  } else {
    Seq    = UsbDpNormalRegConf;
    SeqLen = ARRAY_SIZE (UsbDpNormalRegConf);
  }

  DEBUG ((DEBUG_ERROR, "SequenceLength = %d, TypecPhy->Flip = %d\n", (UINT32)SeqLen, Private->Flip));

  for (Idx = 0; Idx < SeqLen; Idx++) {
    MmioWrite32 (
      (UINTN)Private->Protocol.PhyBaseAddress + ((UINTN)Seq[Idx].Address << 2),
      Seq[Idx].Value
      );
  }

  mResetProtocol->ResetDeassert (Private->PhyRstId);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
TypecSwitchSet (
  IN CONST TYPEC_PHY_PROTOCOL  *This,
  IN TYPEC_ORIENTATION         Oritation
  )
{
  TYPEC_PHY_PRIVATE_DATA  *Private;
  UINT32                  RegVal;
  UINT32                  BitMask;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Private = TYPEC_PHY_PRIVATE_FROM_PROTOCOL (This);
  if (Private->Signature != TYPEC_PHY_SIGNATURE) {
    return EFI_INVALID_PARAMETER;
  }

  if (Oritation == TYPEC_ORIENTATION_NONE) {
    return EFI_SUCCESS;
  }

  DEBUG ((DEBUG_ERROR, "Control Index = %d, Set Oritation = %d\n", Private->ControlIndex, Oritation));

  Private->Flip = (Oritation == TYPEC_ORIENTATION_REVERSE) ? TRUE : FALSE;

  RegVal  = MmioRead32 (RCSU_USB_TYPEC_CTRL_ADDRESS);
  BitMask = (1U << Private->ControlIndex);
  if (Private->Flip) {
    RegVal |= BitMask;
  } else {
    RegVal &= ~BitMask;
  }

  DEBUG ((
    DEBUG_ERROR,
    "Control Index = %d, Set Oritation = %d  update register to %x\n",
    Private->ControlIndex,
    Oritation,
    RegVal
    ));

  MmioWrite32 (RCSU_USB_TYPEC_CTRL_ADDRESS, RegVal);
  gBS->Stall (10);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
TypecMuxSet (
  IN CONST TYPEC_PHY_PROTOCOL  *This,
  IN TYPEC_MODE                Mode
  )
{
  TYPEC_PHY_PRIVATE_DATA  *Private;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Private = TYPEC_PHY_PRIVATE_FROM_PROTOCOL (This);
  if (Private->Signature != TYPEC_PHY_SIGNATURE) {
    return EFI_INVALID_PARAMETER;
  }

  DEBUG ((DEBUG_ERROR, "Control Index = %d, Set Mode = %d\n", Private->ControlIndex, Mode));

  switch (Mode) {
    case TYPEC_DP_STATE_C:
    case TYPEC_DP_STATE_E:
      Private->NextMode = PHY_MODE_DP;
      break;
    case TYPEC_DP_STATE_D:
      Private->NextMode = PHY_MODE_USB_DP;
      break;
    default:
      Private->NextMode = PHY_MODE_USB;
      break;
  }

  if ((mPlatformConfigParams != NULL) && (mPlatformConfigParams->Data != NULL)) {
    mPlatformConfigParams->Data->TypecMode[Private->ControlIndex] = Private->NextMode;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
EnterHostMode (
  IN CONST TYPEC_PHY_PROTOCOL  *This
  )
{
  TYPEC_PHY_PRIVATE_DATA  *Private;
  UINTN                   CmdAddr;
  UINTN                   StsAddr;
  UINT32                  Retry;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Private = TYPEC_PHY_PRIVATE_FROM_PROTOCOL (This);
  if (Private->Signature != TYPEC_PHY_SIGNATURE) {
    return EFI_INVALID_PARAMETER;
  }

  CmdAddr = (UINTN)(Private->OtgBaseAddress + CDNSP_OTGCMD_OFFSET);
  StsAddr = (UINTN)(Private->OtgBaseAddress + CDNSP_OTGSTS_OFFSET);

  MmioWrite32 (CmdAddr, CDNSP_OTGCMD_ENTER_HOST);
  DEBUG ((DEBUG_INFO, "dump reg:%llx:%x\n", (UINT64)CmdAddr, CDNSP_OTGCMD_ENTER_HOST));

  for (Retry = 0; Retry < HOST_ON_POLL_COUNT; Retry++) {
    if ((MmioRead32 (StsAddr) & CDNSP_OTGSTS_HOST_READY) != 0U) {
      return EFI_SUCCESS;
    }

    gBS->Stall (HOST_ON_POLL_DELAY_US);
  }

  DEBUG ((DEBUG_ERROR, "timeout for waiting host on\n"));
  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
EFIAPI
U3phyInit (
  IN CONST TYPEC_PHY_PROTOCOL  *This
  )
{
  TYPEC_PHY_PRIVATE_DATA  *Private;
  EFI_STATUS              Status;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Private = TYPEC_PHY_PRIVATE_FROM_PROTOCOL (This);
  if (Private->Signature != TYPEC_PHY_SIGNATURE) {
    return EFI_INVALID_PARAMETER;
  }

  DEBUG ((
    DEBUG_INFO,
    "Control Index = %d, enter U3phyInit curmode = %d, next mode = %d, \n",
    Private->ControlIndex,
    Private->CurMode,
    Private->NextMode
    ));

  if (((Private->NextMode & PHY_MODE_USB) == 0U) ||
      ((Private->CurMode & PHY_MODE_USB) != 0U))
  {
    return EFI_SUCCESS;
  }

  // Stock quirk: return status from EnterHostMode is ignored before TypecPhyInit.
  (VOID)EnterHostMode (This);

  Status = TypecPhyInitInternal (Private);
  // Stock quirk: CurMode BIT0 is set unconditionally after TypecPhyInit.
  Private->CurMode |= PHY_MODE_USB;

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
U3phyExit (
  IN CONST TYPEC_PHY_PROTOCOL  *This
  )
{
  TYPEC_PHY_PRIVATE_DATA  *Private;
  EFI_STATUS              Status;
  UINTN                   CmdAddr;
  UINTN                   StateAddr;
  UINT32                  Val;
  UINT32                  Retry;
  BOOLEAN                 HostIdle;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Private = TYPEC_PHY_PRIVATE_FROM_PROTOCOL (This);
  if (Private->Signature != TYPEC_PHY_SIGNATURE) {
    return EFI_INVALID_PARAMETER;
  }

  // Stock quirk: only tears down when CurMode == PHY_MODE_USB (1), not PHY_MODE_USB_DP (3).
  if (Private->CurMode != PHY_MODE_USB) {
    return EFI_SUCCESS;
  }

  // Stock quirk: CurMode is cleared before waiting for host idle.
  Private->CurMode = PHY_MODE_OFF;

  CmdAddr   = (UINTN)(Private->OtgBaseAddress + CDNSP_OTGCMD_OFFSET);
  StateAddr = (UINTN)(Private->OtgBaseAddress + CDNSP_OTGSTATE_OFFSET);

  MmioWrite32 (CmdAddr, CDNSP_OTGCMD_EXIT_HOST);
  Val = MmioRead32 (CmdAddr);
  DEBUG ((DEBUG_INFO, "dump reg:%llx:0x%x\n", (UINT64)CmdAddr, Val));

  HostIdle = FALSE;
  for (Retry = 0; Retry < HOST_IDLE_POLL_COUNT; Retry++) {
    gBS->Stall (HOST_IDLE_POLL_DELAY_US);
    if ((MmioRead32 (StateAddr) & CDNSP_OTGSTATE_HOST_MASK) == 0U) {
      HostIdle = TRUE;
      break;
    }
  }

  if (!HostIdle) {
    DEBUG ((DEBUG_ERROR, "timeout for waiting host enter idle\n"));
    return EFI_TIMEOUT;
  }

  Status = EFI_SUCCESS;
  if (Private->CurMode == PHY_MODE_OFF) {
    Status = TypecPhyPowerOffInternal (Private);
  }

  // Stock quirk: calls EnterHostMode immediately after powering off the PHY.
  (VOID)EnterHostMode (This);

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
DpPhyPowerOn (
  IN CONST TYPEC_PHY_PROTOCOL  *This
  )
{
  TYPEC_PHY_PRIVATE_DATA  *Private;
  EFI_STATUS              Status;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Private = TYPEC_PHY_PRIVATE_FROM_PROTOCOL (This);
  if (Private->Signature != TYPEC_PHY_SIGNATURE) {
    return EFI_INVALID_PARAMETER;
  }

  if ((Private->NextMode & PHY_MODE_DP) == 0U) {
    return EFI_SUCCESS;
  }

  Status = TypecPhyInitInternal (Private);
  Private->CurMode |= PHY_MODE_DP;

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
DpPhyPowerOff (
  IN CONST TYPEC_PHY_PROTOCOL  *This
  )
{
  TYPEC_PHY_PRIVATE_DATA  *Private;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Private = TYPEC_PHY_PRIVATE_FROM_PROTOCOL (This);
  if (Private->Signature != TYPEC_PHY_SIGNATURE) {
    return EFI_INVALID_PARAMETER;
  }

  Private->CurMode &= (UINT8)(~PHY_MODE_DP);
  if (Private->CurMode == PHY_MODE_OFF) {
    return TypecPhyPowerOffInternal (Private);
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DpPhyConfigure (
  IN CONST TYPEC_PHY_PROTOCOL  *This
  )
{
  return EFI_SUCCESS;
}

STATIC
UINT8
EFIAPI
DpPhyGetLaneNum (
  IN CONST TYPEC_PHY_PROTOCOL  *This
  )
{
  TYPEC_PHY_PRIVATE_DATA  *Private;

  if (This == NULL) {
    return 0U;
  }

  Private = TYPEC_PHY_PRIVATE_FROM_PROTOCOL (This);
  if (Private->Signature != TYPEC_PHY_SIGNATURE) {
    return 0U;
  }

  if ((Private->NextMode >= 1U) && (Private->NextMode <= ARRAY_SIZE (mDpLaneCountTable))) {
    return mDpLaneCountTable[Private->NextMode - 1U];
  }

  return 0U;
}

STATIC
UINT8
EFIAPI
GetPhyControlIndex (
  IN CONST TYPEC_PHY_PROTOCOL  *This
  )
{
  TYPEC_PHY_PRIVATE_DATA  *Private;

  if (This == NULL) {
    return 0U;
  }

  Private = TYPEC_PHY_PRIVATE_FROM_PROTOCOL (This);
  if (Private->Signature != TYPEC_PHY_SIGNATURE) {
    return 0U;
  }

  return Private->ControlIndex;
}

STATIC
VOID
EFIAPI
UpdateDtsProperty (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  PLATFORM_CONFIG_PARAMS_DATA_BLOCK  *PlatformData;
  UINT8                              *DtsBuf;
  UINT32                             DtsSize;
  UINTN                              Idx;
  UINT8                              Mode;
  UINT8                              DpIdx;

  if ((mPlatformConfigParams == NULL) || (mPlatformConfigParams->Data == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to get config data\n", __func__));
    goto Done;
  }

  PlatformData = mPlatformConfigParams->Data;
  DEBUG ((DEBUG_INFO, "%a: GopDisplayPort %d\n", __func__, PlatformData->GopDisplayPort));

  DtsSize = 0;
  DtsBuf  = (UINT8 *)SmemGetAddr (SMEM_DTS_PROPERTY, &DtsSize);
  if ((DtsBuf == NULL) || (DtsSize < DTS_SHMEM_MIN_SIZE)) {
    DEBUG ((DEBUG_ERROR, "%a: invalid SMEM_DTS_PROPERTY buffer (addr=%p size=%u)\n", __func__, DtsBuf, DtsSize));
    goto Done;
  }

  ZeroMem (DtsBuf, DtsSize);

  for (Idx = 0; Idx < TYPEC_PHY_PORT_COUNT; Idx++) {
    Mode  = PlatformData->TypecMode[Idx];
    DpIdx = mPortDesc[Idx].DpuIdx;

    if (Mode == 0U) {
      DtsBuf[Idx] = 2U;
    } else if (Mode == 1U) {
      DtsBuf[Idx] = 0U;
    } else if (PlatformData->GopDisplayPort == DpIdx) {
      if (Mode == 2U) {
        DtsBuf[Idx] = 3U;
      } else if (Mode == 3U) {
        DtsBuf[Idx] = 1U;
      } else {
        DtsBuf[Idx] = 0U;
      }
    } else {
      DtsBuf[Idx] = 0U;
    }
  }

  DtsBuf[4] = PlatformData->GopDisplayPort;

  DEBUG ((DEBUG_INFO, "%a: Dts Share Memory Data\n", __func__));
  for (Idx = 0; Idx < DTS_SHMEM_MIN_SIZE; Idx++) {
    DEBUG ((DEBUG_INFO, " %02X", DtsBuf[Idx]));
  }

  DEBUG ((DEBUG_INFO, "\n"));

Done:
  if (Event != NULL) {
    gBS->CloseEvent (Event);
  }
}

STATIC
VOID
InstallTypecPhy (
  IN UINT8  ControlIndex
  )
{
  TYPEC_PHY_PRIVATE_DATA     *Private;
  CONST TYPEC_PHY_PORT_DESC  *Desc;
  EFI_STATUS                 Status;

  if (ControlIndex >= TYPEC_PHY_PORT_COUNT) {
    return;
  }

  Private = AllocateZeroPool (sizeof (TYPEC_PHY_PRIVATE_DATA));
  if (Private == NULL) {
    return;
  }

  Desc = &mPortDesc[ControlIndex];

  Private->Signature                   = TYPEC_PHY_SIGNATURE;
  Private->Protocol.PhyBaseAddress     = GetPortPhyBaseAddress (ControlIndex);
  Private->Protocol.TypecSwitchSet     = TypecSwitchSet;
  Private->Protocol.TypecMuxSet        = TypecMuxSet;
  Private->Protocol.U3phyInit          = U3phyInit;
  Private->Protocol.U3phyExit          = U3phyExit;
  Private->Protocol.DpPhyPowerOn       = DpPhyPowerOn;
  Private->Protocol.DpPhyPowerOff      = DpPhyPowerOff;
  Private->Protocol.DpPhyConfigure     = DpPhyConfigure;
  Private->Protocol.DpPhyGetLaneNum    = DpPhyGetLaneNum;
  Private->Protocol.GetPhyControlIndex = GetPhyControlIndex;
  Private->Protocol.EnterHostMode      = EnterHostMode;

  Private->CurMode        = PHY_MODE_OFF;
  Private->NextMode       = PHY_MODE_OFF;
  Private->ControlIndex   = ControlIndex;
  Private->PhyPrstId      = Desc->PhyPrstId;
  Private->PhyRstId       = Desc->PhyRstId;
  Private->PhyClkId       = Desc->PhyClkId;
  Private->OtgBaseAddress = Desc->OtgBaseAddress;

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Private->Handle,
                  &gCixTypecPhyProtocolGuid,
                  &Private->Protocol,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "install Protocol(TypecPhy) Failled Status = %d\n", Status));
    FreePool (Private);
  }
}

EFI_STATUS
EFIAPI
TypecPhyDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                         Status;
  CIX_CONFIG_PARAMS_MANAGE_PROTOCOL  *ConfigParams;
  CONFIG_PARAMS_DATA_BLOCK           *ConfigData;
  EFI_EVENT                          ReadyToBootEvent;
  BOOLEAN                            DrdDeviceMode;
  BOOLEAN                            EnablePort;
  UINT8                              Idx;

  Status = gBS->LocateProtocol (
                  &gCixPlatformConfigParamsManageProtocolGuid,
                  NULL,
                  (VOID **)&mPlatformConfigParams
                  );
  if (EFI_ERROR (Status) || (mPlatformConfigParams == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: platform config parameters invalid %r\n", __func__, Status));
    return EFI_UNSUPPORTED;
  }

  ConfigParams = NULL;
  Status       = gBS->LocateProtocol (
                        &gCixConfigParamsManageProtocolGuid,
                        NULL,
                        (VOID **)&ConfigParams
                        );
  if (EFI_ERROR (Status) || (ConfigParams == NULL) || (ConfigParams->Data == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: config parameters invalid %r\n", __func__, Status));
    return EFI_UNSUPPORTED;
  }

  ConfigData = ConfigParams->Data;

  Status = gBS->LocateProtocol (
                  &gCixResetProtocolGuid,
                  NULL,
                  (VOID **)&mResetProtocol
                  );
  if (EFI_ERROR (Status) || (mResetProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to get sky1 reset protocol (Status == %r)\n", __func__, Status));
    return Status;
  }

  Status = gBS->LocateProtocol (
                  &gCixClockProtocolGuid,
                  NULL,
                  (VOID **)&mClockProtocol
                  );
  if (EFI_ERROR (Status) || (mClockProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to get sky1 clock protocol (Status == %r)\n", __func__, Status));
    return Status;
  }

  // Assert APB and core resets for all 4 Type-C combo PHYs (IDs 51..58).
  for (Idx = 0; Idx < TYPEC_PHY_PORT_COUNT; Idx++) {
    mResetProtocol->ResetAssert (mPortDesc[Idx].PhyPrstId);
  }

  for (Idx = 0; Idx < TYPEC_PHY_PORT_COUNT; Idx++) {
    mResetProtocol->ResetAssert (mPortDesc[Idx].PhyRstId);
  }

  // Port 0 (DRD): suppress TypecPhy in USB device role and clear TypecMode[0].
  DrdDeviceMode = (ConfigData->UsbCDrd[0].Enable && ConfigData->UsbCDrd[0].DataRole);
  if (DrdDeviceMode) {
    if (mPlatformConfigParams->Data != NULL) {
      mPlatformConfigParams->Data->TypecMode[0] = 0U;
    }
  }

  for (Idx = 0; Idx < TYPEC_PHY_PORT_COUNT; Idx++) {
    EnablePort = FALSE;

    if (Idx == 0U) {
      if (ConfigData->UsbCDrd[0].Enable && !ConfigData->UsbCDrd[0].DataRole) {
        EnablePort = TRUE;
      } else if (ConfigData->Dpu.DpEnable[mPortDesc[0].DpuIdx] &&
                 !DrdDeviceMode &&
                 (IsIpHarvested (mPortDesc[0].DpuHarvestType) == 0U))
      {
        EnablePort = TRUE;
      }
    } else {
      if (ConfigData->UsbC[Idx - 1U].Enable) {
        EnablePort = TRUE;
      } else if (ConfigData->Dpu.DpEnable[mPortDesc[Idx].DpuIdx] &&
                 (IsIpHarvested (mPortDesc[Idx].DpuHarvestType) == 0U))
      {
        EnablePort = TRUE;
      }
    }

    if (EnablePort) {
      InstallTypecPhy (Idx);
      DEBUG ((DEBUG_INFO, "Enable Typec Phy = %d\n", Idx));
    }
  }

  ReadyToBootEvent = NULL;
  Status           = EfiCreateEventReadyToBootEx (
                       TPL_CALLBACK,
                       UpdateDtsProperty,
                       NULL,
                       &ReadyToBootEvent
                       );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to create ReadyToBoot event (%r)\n", __func__, Status));
  }

  return EFI_SUCCESS;
}
