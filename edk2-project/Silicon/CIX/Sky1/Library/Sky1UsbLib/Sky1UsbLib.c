/** @file
  Open-source CIX Sky1 USB Host shared library implementation.

  Provides the table-driven controller descriptor table, DRD timing/LFPS
  configuration, clock/reset initialization with error unwind, and Type-A PHY
  initialization sequence shared across Usb20HostDxe, Usb32HostDxe, and
  UsbCHostDxe.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/Sky1UsbLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/ClockId.h>
#include <Protocol/ConfigParamsManageProtocol.h>
#include <Protocol/ResetId.h>

#define SKY1_USB_DRD_MODE_REG          0x003CU
#define SKY1_USB_DRD_CFG_REG           0xA174U
#define SKY1_USB_DRD_CFG_LOCK_BIT      BIT31
#define SKY1_USB_DRD_CFG_CTRL_REG      0xA17CU
#define SKY1_USB_DRD_CFG_CTRL_VAL      0x00000007U
#define SKY1_USB_DRD_LFPS_CTRL_REG     0xA230U
#define SKY1_USB_DRD_LFPS_CLEAR_MASK   0x00C00000U

#define SKY1_USB_XHCI_GUCTL_REG        0x2040U
#define SKY1_USB_XHCI_GUCTL_U3_DIS     BIT31
#define SKY1_USB_XHCI_GUCTL_U2_MASK    0x00000007U

#define SKY1_USB_SPEED_LIMIT_HS        3U
#define SKY1_USB_SPEED_LIMIT_SS        4U

typedef struct {
  UINT64    Offset;
  UINT64    Value;
} SKY1_USB_DRD_TIMING_ENTRY;

typedef struct {
  UINT32    RegOffset;
  UINT32    Value;
} SKY1_USB_PHY_REG_PAIR;

//
// 16-entry DRD timing / LFPS register table (values > 0xFFFFFFFE write as 0)
//
STATIC CONST SKY1_USB_DRD_TIMING_ENTRY mDrdTimingTable[SKY1_USB_DRD_TIMING_COUNT] = {
  { 0xA1E8ULL, 0x0000000000000001ULL },
  { 0xA1ECULL, 0x0000000000000007ULL },
  { 0xA1F0ULL, 0x000000000000004FULL },
  { 0xA1F4ULL, 0x000000000000031FULL },
  { 0xA1F8ULL, 0x00000000000003E7ULL },
  { 0xA1FCULL, 0x0000000000001F3FULL },
  { 0xA200ULL, 0x000000000001387FULL },
  { 0xA204ULL, 0x00000000000C34FFULL },
  { 0xA208ULL, 0xFFFFFFFFFFFFFFFFULL },
  { 0xA20CULL, 0xFFFFFFFFFFFFFFFFULL },
  { 0xA210ULL, 0xFFFFFFFFFFFFFFFFULL },
  { 0xA214ULL, 0x0000000000000002ULL },
  { 0xA218ULL, 0x0000000000000003ULL },
  { 0xA21CULL, 0x000000000000001FULL },
  { 0xA220ULL, 0x000000000000013FULL },
  { 0xA224ULL, 0x0000000000000C7FULL },
};

//
// 126-entry Type-A USB 3.2 PHY register sequence (word offsets shifted left by 2)
//
STATIC CONST SKY1_USB_PHY_REG_PAIR mTypeAPhySeq[SKY1_USB_TYPEA_PHY_SEQ_COUNT] = {
  { 0x0022U, 0x0018U }, { 0x002AU, 0x0030U }, { 0x002CU, 0x00F0U }, { 0x0032U, 0x0030U },
  { 0x0034U, 0x00F0U }, { 0x0064U, 0x0078U }, { 0x0065U, 0x0078U }, { 0x0074U, 0x0018U },
  { 0x0104U, 0x001DU }, { 0x010CU, 0x001DU }, { 0x0114U, 0x02D0U }, { 0x0128U, 0x0137U },
  { 0x8044U, 0x0018U }, { 0x8244U, 0x0018U }, { 0x8045U, 0x0078U }, { 0x8245U, 0x0078U },
  { 0x804CU, 0x0018U }, { 0x824CU, 0x0018U }, { 0x804DU, 0x0078U }, { 0x824DU, 0x0078U },
  { 0x4123U, 0x0960U }, { 0x4323U, 0x0960U }, { 0xC00EU, 0x0000U }, { 0x01A1U, 0x8600U },
  { 0x40E6U, 0x0000U }, { 0x42E6U, 0x0000U }, { 0x40E7U, 0x0001U }, { 0x42E7U, 0x0001U },
  { 0x40E5U, 0x0041U }, { 0x42E5U, 0x0041U }, { 0x0094U, 0x0004U }, { 0x00D4U, 0x0004U },
  { 0x01C3U, 0x003FU }, { 0x01A4U, 0x0B17U }, { 0x01C4U, 0x0B17U }, { 0x01A5U, 0x0E01U },
  { 0x01C5U, 0x0E01U }, { 0x01A6U, 0x0D05U }, { 0x01C6U, 0x0D05U }, { 0x0090U, 0x01A0U },
  { 0x00D0U, 0x01A0U }, { 0x0091U, 0xAAABU }, { 0x00D1U, 0xAAABU }, { 0x0092U, 0x0002U },
  { 0x00D2U, 0x0002U }, { 0x0093U, 0x0116U }, { 0x00D3U, 0x0116U }, { 0x01A0U, 0x1002U },
  { 0x01C0U, 0x1002U }, { 0x0098U, 0x0001U }, { 0x00D8U, 0x0001U }, { 0x0099U, 0x0416U },
  { 0x00D9U, 0x0416U }, { 0x009AU, 0x007CU }, { 0x00DAU, 0x007CU }, { 0x009BU, 0x0003U },
  { 0x00DBU, 0x0003U }, { 0x0084U, 0x00F0U }, { 0x00C4U, 0x00F0U }, { 0x0085U, 0x0004U },
  { 0x00C5U, 0x0004U }, { 0x0086U, 0x02F8U }, { 0x00C6U, 0x02F8U }, { 0x0088U, 0x02F6U },
  { 0x00C8U, 0x02F6U }, { 0x0082U, 0x0003U }, { 0x00C2U, 0x0003U }, { 0x009CU, 0x00BFU },
  { 0x00DCU, 0x00BFU }, { 0x009EU, 0x00BFU }, { 0x00DEU, 0x00BFU }, { 0x009FU, 0x0005U },
  { 0x00DFU, 0x0005U }, { 0xC01CU, 0x0A0AU }, { 0xC01EU, 0x1000U }, { 0xC01FU, 0x0010U },
  { 0x0041U, 0x8200U }, { 0x0047U, 0x8200U }, { 0x4100U, 0x02FFU }, { 0x4300U, 0x02FFU },
  { 0x4101U, 0x06AFU }, { 0x4301U, 0x06AFU }, { 0x4102U, 0x06AEU }, { 0x4302U, 0x06AEU },
  { 0x4103U, 0x06AEU }, { 0x4303U, 0x06AEU }, { 0x8000U, 0x0D1DU }, { 0x8200U, 0x0D1DU },
  { 0x8001U, 0x0D1DU }, { 0x8201U, 0x0D1DU }, { 0x8002U, 0x0D00U }, { 0x8202U, 0x0D00U },
  { 0x8003U, 0x0500U }, { 0x8203U, 0x0500U }, { 0x4040U, 0x2A82U }, { 0x4240U, 0x2A82U },
  { 0x404DU, 0x0014U }, { 0x424DU, 0x0014U }, { 0x8090U, 0x0013U }, { 0x8290U, 0x0013U },
  { 0x8108U, 0x0000U }, { 0x8308U, 0x0000U }, { 0x8149U, 0x0C02U }, { 0x8349U, 0x0C02U },
  { 0x8177U, 0x0330U }, { 0x8377U, 0x0330U }, { 0x8178U, 0x0300U }, { 0x8378U, 0x0300U },
  { 0x40EBU, 0x0003U }, { 0x42EBU, 0x0003U }, { 0x81E8U, 0x1004U }, { 0x83E8U, 0x1004U },
  { 0x81E5U, 0x00F9U }, { 0x83E5U, 0x00F9U }, { 0x81E2U, 0x0C01U }, { 0x83E2U, 0x0C01U },
  { 0x81E3U, 0x0002U }, { 0x83E3U, 0x0002U }, { 0x81F5U, 0x0000U }, { 0x83F5U, 0x0000U },
  { 0x81F4U, 0x0031U }, { 0x83F4U, 0x0031U }, { 0x8080U, 0x018CU }, { 0x8280U, 0x018CU },
  { 0x8082U, 0x0003U }, { 0x8282U, 0x0003U },
};

//
// Per-controller wrapper configurations
//
STATIC CONST SKY1_USB_WRAPPER_REG mWrapperCfg10[1] = { { 0x10U, 0x33U, 0U } };
STATIC CONST SKY1_USB_WRAPPER_REG mWrapperCfg14[1] = { { 0x14U, 0x33U, 0U } };
STATIC CONST SKY1_USB_WRAPPER_REG mWrapperCfg24[1] = { { 0x24U, 0x33U, 0U } };

//
// Per-controller reset and clock tables
//
STATIC CONST UINT32 mResetIds[SKY1_USB_CONTROLLER_COUNT][SKY1_USB_RESET_COUNT] = {
  { 0x47U, 0x4DU }, /* [0] USB-C DRD0  (0x09018000) */
  { 0x48U, 0x4EU }, /* [1] USB-C Host0 (0x09088000) */
  { 0x53U, 0x57U }, /* [2] USB2.0 Ctrl0 (0x09268000) */
  { 0x4CU, 0x52U }, /* [3] USB-C Host2 (0x09168000) */
  { 0x4BU, 0x51U }, /* [4] USB-C Host1 (0x090F8000) */
  { 0x49U, 0x4FU }, /* [5] USB3.2 DRD0 (0x091D8000) */
  { 0x4AU, 0x50U }, /* [6] USB3.2 DRD1 (0x091E8000) */
  { 0x56U, 0x5AU }, /* [7] USB2.0 Ctrl3 (0x092F8000) */
  { 0x55U, 0x59U }, /* [8] USB2.0 Ctrl2 (0x092C8000) */
  { 0x54U, 0x58U }, /* [9] USB2.0 Ctrl1 (0x09298000) */
};

STATIC CONST UINT32 mClockIds[SKY1_USB_CONTROLLER_COUNT][SKY1_USB_CLOCK_COUNT] = {
  { 0x83U, 0x8DU, 0x68U, 0x69U }, /* [0] */
  { 0x84U, 0x8EU, 0x6CU, 0x6DU }, /* [1] */
  { 0x7FU, 0x89U, 0x5CU, 0x5DU }, /* [2] */
  { 0x86U, 0x90U, 0x74U, 0x75U }, /* [3] */
  { 0x85U, 0x8FU, 0x70U, 0x71U }, /* [4] */
  { 0x87U, 0x91U, 0x78U, 0x79U }, /* [5] */
  { 0x88U, 0x92U, 0x7BU, 0x7CU }, /* [6] */
  { 0x82U, 0x8CU, 0x62U, 0x63U }, /* [7] */
  { 0x81U, 0x8BU, 0x60U, 0x61U }, /* [8] */
  { 0x80U, 0x8AU, 0x5EU, 0x5FU }, /* [9] */
};

//
// PHY initialization step sequences
//
STATIC CONST SKY1_USB_PHY_STEP mPhyStepsUsb2Ctrl0[] = {
  { SKY1_USB_PHY_STEP_RESET, 0x3DU, 0U, 0U },
};
STATIC CONST SKY1_USB_PHY_STEP mPhyStepsUsb2Ctrl1[] = {
  { SKY1_USB_PHY_STEP_RESET, 0x3EU, 0U, 0U },
};
STATIC CONST SKY1_USB_PHY_STEP mPhyStepsUsb2Ctrl2[] = {
  { SKY1_USB_PHY_STEP_RESET, 0x3FU, 0U, 0U },
};
STATIC CONST SKY1_USB_PHY_STEP mPhyStepsUsb2Ctrl3[] = {
  { SKY1_USB_PHY_STEP_RESET, 0x40U, 0U, 0U },
};
STATIC CONST SKY1_USB_PHY_STEP mPhyStepsUsb32TypeA[] = {
  { SKY1_USB_PHY_STEP_RESET,      0x3BU, 0U, 0U },
  { SKY1_USB_PHY_STEP_RESET,      0x3CU, 0U, 0U },
  { SKY1_USB_PHY_STEP_CLOCK,      0x7EU, 1U, 0U },
  { SKY1_USB_PHY_STEP_RESET,      0x3BU, 1U, 0U },
  { SKY1_USB_PHY_STEP_MMIO_TABLE, 0x00U, 0U, 0U },
  { SKY1_USB_PHY_STEP_RESET,      0x3CU, 1U, 0U },
  { SKY1_USB_PHY_STEP_RESET,      0x43U, 0U, 0U },
  { SKY1_USB_PHY_STEP_RESET,      0x44U, 0U, 0U },
};

STATIC SKY1_USB_PHY_CONFIG mPhyCfgUsb2Ctrl0 = { FALSE, { 0 }, mPhyStepsUsb2Ctrl0, ARRAY_SIZE (mPhyStepsUsb2Ctrl0) };
STATIC SKY1_USB_PHY_CONFIG mPhyCfgUsb2Ctrl1 = { FALSE, { 0 }, mPhyStepsUsb2Ctrl1, ARRAY_SIZE (mPhyStepsUsb2Ctrl1) };
STATIC SKY1_USB_PHY_CONFIG mPhyCfgUsb2Ctrl2 = { FALSE, { 0 }, mPhyStepsUsb2Ctrl2, ARRAY_SIZE (mPhyStepsUsb2Ctrl2) };
STATIC SKY1_USB_PHY_CONFIG mPhyCfgUsb2Ctrl3 = { FALSE, { 0 }, mPhyStepsUsb2Ctrl3, ARRAY_SIZE (mPhyStepsUsb2Ctrl3) };
STATIC SKY1_USB_PHY_CONFIG mPhyCfgUsb32Shared = { FALSE, { 0 }, mPhyStepsUsb32TypeA, ARRAY_SIZE (mPhyStepsUsb32TypeA) };

//
// 10-entry Sky1 USB host controller descriptor table (stride = 0x50)
//
STATIC CONST SKY1_USB_CONTROLLER_DESC mUsbCtrlTable[SKY1_USB_CONTROLLER_COUNT] = {
  /* [0] USB-C DRD0 */
  { 0x09000300ULL, 0x09010000ULL, 0x09018000ULL, 0x09030000ULL, 0x8000ULL, mWrapperCfg10, 1ULL, mResetIds[0], mClockIds[0], NULL },
  /* [1] USB-C Host0 */
  { 0x09070300ULL, 0x09080000ULL, 0x09088000ULL, 0x090A0000ULL, 0x8000ULL, mWrapperCfg10, 1ULL, mResetIds[1], mClockIds[1], NULL },
  /* [2] USB2.0 Ctrl0 */
  { 0x09250300ULL, 0x09260000ULL, 0x09268000ULL, 0x09270000ULL, 0x8000ULL, mWrapperCfg10, 1ULL, mResetIds[2], mClockIds[2], &mPhyCfgUsb2Ctrl0 },
  /* [3] USB-C Host2 */
  { 0x09150300ULL, 0x09160000ULL, 0x09168000ULL, 0x09180000ULL, 0x8000ULL, mWrapperCfg10, 1ULL, mResetIds[3], mClockIds[3], NULL },
  /* [4] USB-C Host1 */
  { 0x090E0300ULL, 0x090F0000ULL, 0x090F8000ULL, 0x09110000ULL, 0x8000ULL, mWrapperCfg10, 1ULL, mResetIds[4], mClockIds[4], NULL },
  /* [5] USB3.2 DRD0 */
  { 0x091C0300ULL, 0x091D0000ULL, 0x091D8000ULL, 0x09210000ULL, 0x8000ULL, mWrapperCfg14, 1ULL, mResetIds[5], mClockIds[5], &mPhyCfgUsb32Shared },
  /* [6] USB3.2 DRD1 */
  { 0x091C0300ULL, 0x091E0000ULL, 0x091E8000ULL, 0x09210000ULL, 0x8000ULL, mWrapperCfg24, 1ULL, mResetIds[6], mClockIds[6], &mPhyCfgUsb32Shared },
  /* [7] USB2.0 Ctrl3 */
  { 0x092E0300ULL, 0x092F0000ULL, 0x092F8000ULL, 0x09300000ULL, 0x8000ULL, mWrapperCfg10, 1ULL, mResetIds[7], mClockIds[7], &mPhyCfgUsb2Ctrl3 },
  /* [8] USB2.0 Ctrl2 */
  { 0x092B0300ULL, 0x092C0000ULL, 0x092C8000ULL, 0x092E0000ULL, 0x8000ULL, mWrapperCfg10, 1ULL, mResetIds[8], mClockIds[8], &mPhyCfgUsb2Ctrl2 },
  /* [9] USB2.0 Ctrl1 */
  { 0x09280300ULL, 0x09290000ULL, 0x09298000ULL, 0x092A0000ULL, 0x8000ULL, mWrapperCfg10, 1ULL, mResetIds[9], mClockIds[9], &mPhyCfgUsb2Ctrl1 },
};

//
// Controller index -> CONFIG_PARAMS_DATA_BLOCK speed-limit byte offset (0 = none)
//
STATIC CONST UINT16 mSpeedCfgOffset[SKY1_USB_CONTROLLER_COUNT] = {
  SKY1_USB_CFG_USBC_DRD0_SPD_OFFSET,    /* [0] USB-C DRD0  */
  SKY1_USB_CFG_USBC_HOST_SPD_OFFSET (0),/* [1] USB-C Host0 */
  0U,                                   /* [2] USB2.0 Ctrl0 */
  SKY1_USB_CFG_USBC_HOST_SPD_OFFSET (2),/* [3] USB-C Host2 */
  SKY1_USB_CFG_USBC_HOST_SPD_OFFSET (1),/* [4] USB-C Host1 */
  SKY1_USB_CFG_USB32_DRD_SPD_OFFSET (0),/* [5] USB3.2 DRD0 */
  SKY1_USB_CFG_USB32_DRD_SPD_OFFSET (1),/* [6] USB3.2 DRD1 */
  0U,                                   /* [7] USB2.0 Ctrl3 */
  0U,                                   /* [8] USB2.0 Ctrl2 */
  0U,                                   /* [9] USB2.0 Ctrl1 */
};

CONST SKY1_USB_CONTROLLER_DESC *
EFIAPI
Sky1UsbGetControllerDesc (
  IN UINT32  Index
  )
{
  if (Index >= SKY1_USB_CONTROLLER_COUNT) {
    return NULL;
  }

  return &mUsbCtrlTable[Index];
}

EFI_STATUS
EFIAPI
Sky1UsbLookupIndex (
  IN  CONST NON_DISCOVERABLE_DEVICE  *Device,
  OUT UINT32                         *Index
  )
{
  UINT64  AddrRangeMin;
  UINT32  Idx;

  if ((Device == NULL) || (Device->Resources == NULL) || (Index == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  AddrRangeMin = Device->Resources[0].AddrRangeMin;
  DEBUG ((DEBUG_ERROR, "Device->Resources[0].AddrRangeMin = %llx\n", AddrRangeMin));

  for (Idx = 0; Idx < SKY1_USB_CONTROLLER_COUNT; Idx++) {
    if (mUsbCtrlTable[Idx].XhciBase == AddrRangeMin) {
      *Index = Idx;
      return EFI_SUCCESS;
    }
  }

  DEBUG ((DEBUG_ERROR, "not found the control conf\n"));
  return EFI_UNSUPPORTED;
}

EFI_STATUS
EFIAPI
Sky1UsbHostInit (
  IN UINT32  Index
  )
{
  EFI_STATUS                         Status;
  CIX_CLOCK_PROTOCOL                 *ClockProtocol;
  CIX_RESET_PROTOCOL                 *ResetProtocol;
  CIX_CONFIG_PARAMS_MANAGE_PROTOCOL  *ConfigParams;
  CONST SKY1_USB_CONTROLLER_DESC     *Desc;
  UINT32                             SavedDrdCfg;
  UINT32                             WriteVal;
  UINT32                             Step;
  UINT8                              SpeedLimit;

  if (Index >= SKY1_USB_CONTROLLER_COUNT) {
    return EFI_INVALID_PARAMETER;
  }

  ClockProtocol = NULL;
  ResetProtocol = NULL;
  ConfigParams  = NULL;

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&ClockProtocol);
  if (EFI_ERROR (Status) || (ClockProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: locate gCixClockProtocolGuid failed, status %r\n", __func__, Status));
    return EFI_ERROR (Status) ? Status : EFI_NOT_FOUND;
  }

  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&ResetProtocol);
  if (EFI_ERROR (Status) || (ResetProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: locate gCixResetProtocolGuid failed, status %r\n", __func__, Status));
    return EFI_ERROR (Status) ? Status : EFI_NOT_FOUND;
  }

  Status = gBS->LocateProtocol (&gCixConfigParamsManageProtocolGuid, NULL, (VOID **)&ConfigParams);
  if (EFI_ERROR (Status) || (ConfigParams == NULL) || (ConfigParams->Data == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: config parameters invalid %r\n", __func__, Status));
    return EFI_ERROR (Status) ? Status : EFI_NOT_FOUND;
  }

  Desc = &mUsbCtrlTable[Index];

  //
  // Assert controller resets before enabling clocks
  //
  ResetProtocol->ResetAssert (Desc->ResetIds[0]);
  ResetProtocol->ResetAssert (Desc->ResetIds[1]);

  //
  // Enable clocks in hardware order: [3], [2], [0], [1]
  //
  if (EFI_ERROR (ClockProtocol->ClockEnable (Desc->ClockIds[3]))) {
    return EFI_ABORTED;
  }

  if (EFI_ERROR (ClockProtocol->ClockEnable (Desc->ClockIds[2]))) {
    goto UnwindClk3;
  }

  if (EFI_ERROR (ClockProtocol->ClockEnable (Desc->ClockIds[0]))) {
    goto UnwindClk2;
  }

  if (EFI_ERROR (ClockProtocol->ClockEnable (Desc->ClockIds[1]))) {
    goto UnwindClk0;
  }

  //
  // Apply wrapper register configuration
  //
  for (Step = 0; Step < (UINT32)Desc->WrapperCfgCount; Step++) {
    MmioWrite32 (
      (UINTN)(Desc->WrapperBase + Desc->WrapperCfg[Step].Offset),
      Desc->WrapperCfg[Step].Value
      );
  }

  //
  // Release primary controller reset
  //
  if (EFI_ERROR (ResetProtocol->ResetDeassert (Desc->ResetIds[0]))) {
    goto UnwindClk1;
  }

  //
  // Program DRD configuration and 16-entry timing/LFPS table
  //
  SavedDrdCfg = MmioRead32 ((UINTN)(Desc->DrdBase + SKY1_USB_DRD_CFG_REG));
  MmioWrite32 ((UINTN)(Desc->DrdBase + SKY1_USB_DRD_CFG_REG), SavedDrdCfg | SKY1_USB_DRD_CFG_LOCK_BIT);
  MmioWrite32 ((UINTN)(Desc->DrdBase + SKY1_USB_DRD_CFG_CTRL_REG), SKY1_USB_DRD_CFG_CTRL_VAL);
  MmioWrite32 ((UINTN)(Desc->DrdBase + SKY1_USB_DRD_CFG_REG), SavedDrdCfg);

  MmioAnd32 ((UINTN)(Desc->DrdBase + SKY1_USB_DRD_LFPS_CTRL_REG), ~SKY1_USB_DRD_LFPS_CLEAR_MASK);

  for (Step = 0; Step < SKY1_USB_DRD_TIMING_COUNT; Step++) {
    WriteVal = (mDrdTimingTable[Step].Value > 0xFFFFFFFEULL)
                 ? 0U
                 : (UINT32)mDrdTimingTable[Step].Value;
    MmioWrite32 ((UINTN)(Desc->DrdBase + mDrdTimingTable[Step].Offset), WriteVal);
  }

  //
  // Release secondary controller reset
  //
  if (EFI_ERROR (ResetProtocol->ResetDeassert (Desc->ResetIds[1]))) {
    ResetProtocol->ResetAssert (Desc->ResetIds[0]);
    goto UnwindClk1;
  }

  //
  // Apply optional xHCI speed limit from ConfigParams
  //
  if (mSpeedCfgOffset[Index] != 0U) {
    SpeedLimit = Sky1UsbConfigReadByte (ConfigParams->Data, mSpeedCfgOffset[Index]);
    if (SpeedLimit == SKY1_USB_SPEED_LIMIT_SS) {
      MmioAnd32 ((UINTN)(Desc->XhciBase + SKY1_USB_XHCI_GUCTL_REG), ~SKY1_USB_XHCI_GUCTL_U3_DIS);
    } else if (SpeedLimit == SKY1_USB_SPEED_LIMIT_HS) {
      MmioOr32 ((UINTN)(Desc->XhciBase + SKY1_USB_XHCI_GUCTL_REG), SKY1_USB_XHCI_GUCTL_U2_MASK);
    }
  }

  return EFI_SUCCESS;

UnwindClk1:
  ClockProtocol->ClockDisable (Desc->ClockIds[1]);
UnwindClk0:
  ClockProtocol->ClockDisable (Desc->ClockIds[0]);
UnwindClk2:
  ClockProtocol->ClockDisable (Desc->ClockIds[2]);
UnwindClk3:
  ClockProtocol->ClockDisable (Desc->ClockIds[3]);
  return EFI_ABORTED;
}

EFI_STATUS
EFIAPI
Sky1UsbTypeAPhyInit (
  IN UINT32  Index
  )
{
  EFI_STATUS                      Status;
  CIX_CLOCK_PROTOCOL              *ClockProtocol;
  CIX_RESET_PROTOCOL              *ResetProtocol;
  CONST SKY1_USB_CONTROLLER_DESC  *Desc;
  SKY1_USB_PHY_CONFIG             *PhyCfg;
  UINT32                          Step;
  UINT32                          SeqIdx;

  if (Index >= SKY1_USB_CONTROLLER_COUNT) {
    return EFI_INVALID_PARAMETER;
  }

  Desc   = &mUsbCtrlTable[Index];
  PhyCfg = Desc->PhyConfig;
  if ((PhyCfg == NULL) || PhyCfg->Initialized) {
    return EFI_SUCCESS;
  }

  ClockProtocol = NULL;
  ResetProtocol = NULL;

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&ClockProtocol);
  if (EFI_ERROR (Status) || (ClockProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: locate gCixClockProtocolGuid failed, status %r\n", __func__, Status));
    return EFI_ERROR (Status) ? Status : EFI_NOT_FOUND;
  }

  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&ResetProtocol);
  if (EFI_ERROR (Status) || (ResetProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: locate gCixResetProtocolGuid failed, status %r\n", __func__, Status));
    return EFI_ERROR (Status) ? Status : EFI_NOT_FOUND;
  }

  for (Step = 0; Step < (UINT32)PhyCfg->StepCount; Step++) {
    CONST SKY1_USB_PHY_STEP  *Op = &PhyCfg->Steps[Step];

    if (Op->Type == SKY1_USB_PHY_STEP_RESET) {
      Status = (Op->State == 0U)
                 ? ResetProtocol->ResetAssert (Op->Id)
                 : ResetProtocol->ResetDeassert (Op->Id);
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "%a: reset step %u (id 0x%x, state %u) failed: %r\n", __func__, Step, Op->Id, Op->State, Status));
        return Status;
      }

      gBS->Stall (10);
    } else if (Op->Type == SKY1_USB_PHY_STEP_CLOCK) {
      Status = (Op->State != 0U)
                 ? ClockProtocol->ClockEnable (Op->Id)
                 : ClockProtocol->ClockDisable (Op->Id);
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "%a: clock step %u (id 0x%x, state %u) failed: %r\n", __func__, Step, Op->Id, Op->State, Status));
        return Status;
      }

      gBS->Stall (10);
    } else if (Op->Type == SKY1_USB_PHY_STEP_MMIO_TABLE) {
      for (SeqIdx = 0; SeqIdx < SKY1_USB_TYPEA_PHY_SEQ_COUNT; SeqIdx++) {
        MmioWrite32 (
          (UINTN)(Desc->PhyBase + ((UINT64)mTypeAPhySeq[SeqIdx].RegOffset << 2)),
          mTypeAPhySeq[SeqIdx].Value
          );
      }
    } else {
      DEBUG ((DEBUG_ERROR, "Invalid phy config type = %u\n", Op->Type));
      return EFI_INVALID_PARAMETER;
    }
  }

  PhyCfg->Initialized = TRUE;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
Sky1UsbDrdSetMode (
  IN UINT32  Index,
  IN UINT32  Value
  )
{
  if (Index >= SKY1_USB_CONTROLLER_COUNT) {
    return EFI_INVALID_PARAMETER;
  }

  MmioWrite32 ((UINTN)(mUsbCtrlTable[Index].DrdBase + SKY1_USB_DRD_MODE_REG), Value);
  return EFI_SUCCESS;
}

UINT32
EFIAPI
Sky1UsbUpdateStrapReg (
  IN UINT32  ClearMask,
  IN UINT32  SetValue
  )
{
  UINT32  Val;

  Val  = MmioRead32 (SKY1_USB_PMCTRL_STRAP_REG);
  Val  = (Val & ~ClearMask) | SetValue;
  MmioWrite32 (SKY1_USB_PMCTRL_STRAP_REG, Val);
  return Val;
}

UINT8
EFIAPI
Sky1UsbConfigReadByte (
  IN CONST VOID  *ConfigData,
  IN UINTN       Offset
  )
{
  if (ConfigData == NULL) {
    return 0U;
  }

  return ((CONST UINT8 *)ConfigData)[Offset];
}
