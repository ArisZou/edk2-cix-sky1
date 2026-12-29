/** @file
  I2S Master DXE Driver for CIX Sky1 SoC.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/PinMuxLib.h>
#include <Library/GpioLib.h>
#include <Protocol/I2s.h>
#include <Protocol/ClockId.h>
#include <Protocol/ResetId.h>
#include <Protocol/PowerId.h>
#include <Protocol/ConfigParamsManageProtocol.h>
#include <MemoryMap.h>

//
// Sky1 Audio I2S_MC Register Offsets (relative to AUDIO_I2S_BASE(n))
//
#define I2S_MC_CTRL_REG        0x0000
#define I2S_MC_SRES_REG        0x0008
#define I2S_MC_RFIFO_LVL_REG   0x0014
#define I2S_MC_FIFO_LVL0_REG   0x0018
#define I2S_MC_FIFO_LVL1_REG   0x001C
#define I2S_MC_DEV_CONF_REG    0x0020
#define I2S_MC_STAT_REG        0x0024
#define I2S_MC_FIFO_DATA_REG   0x003C
#define I2S_SC_FIFO_DATA_REG   0x0040

//
// I2S_MC Control Register Bit Masks
//
#define I2S_MC_CTRL_RESET_MASK     0xF86FFFFFU
#define I2S_MC_CTRL_FIFO_RST_MASK  0xFE7FFFFFU
#define I2S_MC_CTRL_RFIFO_RST_MASK 0xFEFFFFFFU
#define I2S_MC_CTRL_STOP_MASK      0xFDFFFF00U
#define I2S_MC_CTRL_TX_EN          BIT25
#define I2S_MC_CTRL_RX_EN          BIT26

//
// Audio DMAC Channel Register Offsets (relative to AUDIO_DMAC_CHANNEL(n))
//
#define AUD_DMAC_CH_CMD_REG          0x0000
#define AUD_DMAC_CH_STATUS_REG       0x0004
#define AUD_DMAC_CH_INTREN_REG       0x0008
#define AUD_DMAC_CH_CTRL_REG         0x000C
#define AUD_DMAC_CH_SRCADDR_REG      0x0010
#define AUD_DMAC_CH_DESADDR_REG      0x0018
#define AUD_DMAC_CH_XSIZE_REG        0x0020
#define AUD_DMAC_CH_XSIZEHI_REG      0x0024
#define AUD_DMAC_CH_SRCTRANSCFG_REG  0x0028
#define AUD_DMAC_CH_DESTRANSCFG_REG  0x002C
#define AUD_DMAC_CH_XADDRINC_REG     0x0030
#define AUD_DMAC_CH_DESTRIGINCFG_REG 0x0050

#define AUD_DMAC_DDR_CPU_ADDR        0xD0000000ULL
#define AUD_DMAC_DDR_INT_ADDR        0x40000000U
#define AUD_DMAC_MAX_XFER_BYTES      0x40000000ULL

//
// I2S_MC Clock & Sample Rate Limits (AUDIO_CLK0_FREQ / 8 = 36.864 MHz)
//
#define I2S_MC_CLK_FREQ        (AUDIO_CLK0_FREQ / 8ULL)
#define I2S_MC_MIN_SAMPLE_RATE 2250U
#define I2S_MC_MAX_SAMPLE_RATE 1536000U
#define I2S_MC_MAX_RESOLUTION  32U
#define I2S_MC_MAX_CHANNEL     7U
#define I2S_MC_TX_FIFO_BURST   14U
#define I2S_MC_RX_FIFO_BURST   16U
#define I2S_MC_ID_FIRST        3U
#define I2S_MC_ID_MAX          9U

#define I2S_GPIO_INVALID       0xFFFFFFFFU
#define I2S_PINMUX_IDX_INVALID 0xFFU

//
// AUD_CRU Clock Gating Mask for WDT, TIMER, MAILBOX0/1, HDA, DMA, SRAM
//
#define AUDIO_CRU_COMMON_CLK_GATE_MASK  0x0001FC00U

typedef struct {
  UINTN      RxSampleRate;
  UINTN      RxAudioResolution;
  BOOLEAN    RxIsMaster;
  UINTN      TxSampleRate;
  UINTN      TxAudioResolution;
  BOOLEAN    TxIsMaster;
  BOOLEAN    DmaEnable;
  BOOLEAN    PinMuxEnable;
} I2S_MC_CONFIG_DATA;

STATIC_ASSERT (sizeof (I2S_MC_CONFIG_DATA) == 0x30, "I2S_MC_CONFIG_DATA size must be 0x30");
STATIC_ASSERT (OFFSET_OF (I2S_MC_CONFIG_DATA, RxIsMaster) == 16, "RxIsMaster offset mismatch");
STATIC_ASSERT (OFFSET_OF (I2S_MC_CONFIG_DATA, TxSampleRate) == 24, "TxSampleRate offset mismatch");
STATIC_ASSERT (OFFSET_OF (I2S_MC_CONFIG_DATA, TxAudioResolution) == 32, "TxAudioResolution offset mismatch");
STATIC_ASSERT (OFFSET_OF (I2S_MC_CONFIG_DATA, TxIsMaster) == 40, "TxIsMaster offset mismatch");
STATIC_ASSERT (OFFSET_OF (I2S_MC_CONFIG_DATA, DmaEnable) == 41, "DmaEnable offset mismatch");
STATIC_ASSERT (OFFSET_OF (I2S_MC_CONFIG_DATA, PinMuxEnable) == 42, "PinMuxEnable offset mismatch");

typedef struct {
  UINTN                 I2sId;
  UINTN                 PinMuxTableLength;
  PINMUX_CFG            *PinMuxTable;
  UINTN                 GpioNum;
  IO_INOUT_VALUE_SEL    GpioDefaultVal;
} I2S_PINMUX_GPIO_CFG;

STATIC CIX_RESET_PROTOCOL  *mResetProtocol = NULL;

//
// PinMux tables for I2S5..I2S9 (matching stock I2sDxe.efi .data @ 0x7000..0x7497)
//
STATIC PINMUX_CFG  mI2s5PinMuxTable[] = {
  { S0_DOMAIN,       IO_S0_I2S2_RSCK,      IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_RWS,       IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_TSCK,      IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_TWS,       IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_DATA_IN0,  IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_DATA_IN1,  IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_DATA_OUT0, IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_DATA_OUT1, IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_GMAC1_RXD0,     IO_FUNC00,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { UNDEFINE_DOMAIN, IO_S0_S5_UNDEFINED,   IO_UNDEFINE, PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT }
};

STATIC PINMUX_CFG  mI2s6PinMuxTable[] = {
  { S0_DOMAIN,       IO_S0_I2S2_RSCK,      IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_RWS,       IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_TSCK,      IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_TWS,       IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_DATA_IN0,  IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_DATA_IN1,  IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_DATA_OUT0, IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_DATA_OUT1, IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_GMAC1_RXD0,     IO_FUNC00,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { UNDEFINE_DOMAIN, IO_S0_S5_UNDEFINED,   IO_UNDEFINE, PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT }
};

STATIC PINMUX_CFG  mI2s7PinMuxTable[] = {
  { S0_DOMAIN,       IO_S0_I2S3_RSCK,      IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_RWS,       IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_TSCK,      IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_TWS,       IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_DATA_IN0,  IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_DATA_IN1,  IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_DATA_OUT0, IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_DATA_OUT1, IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { UNDEFINE_DOMAIN, IO_S0_S5_UNDEFINED,   IO_UNDEFINE, PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT }
};

STATIC PINMUX_CFG  mI2s8PinMuxTable[] = {
  { S0_DOMAIN,       IO_S0_I2S3_RSCK,      IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_RWS,       IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_TSCK,      IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_TWS,       IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_DATA_IN0,  IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_DATA_IN1,  IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_DATA_OUT0, IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S3_DATA_OUT1, IO_FUNC03,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { UNDEFINE_DOMAIN, IO_S0_S5_UNDEFINED,   IO_UNDEFINE, PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT }
};

STATIC PINMUX_CFG  mI2s9PinMuxTable[] = {
  { S0_DOMAIN,       IO_S0_HDA_BITCLK,     IO_FUNC02,   PU_DISABLE, PD_ENABLE,  ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_HDA_SYNC,       IO_FUNC02,   PU_DISABLE, PD_ENABLE,  ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_HDA_SDOUT0,     IO_FUNC02,   PU_DISABLE, PD_ENABLE,  ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_HDA_SDIN0,      IO_FUNC02,   PU_ENABLE,  PD_DISABLE, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_HDA_RST_L,      IO_FUNC02,   PU_ENABLE,  PD_DISABLE, ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_HDA_SDIN1,      IO_FUNC02,   PU_DISABLE, PD_ENABLE,  ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_HDA_SDOUT1,     IO_FUNC02,   PU_DISABLE, PD_ENABLE,  ST_DEFAULT, DRV_STREN_DEFAULT },
  { S0_DOMAIN,       IO_S0_I2S2_DATA_OUT3, IO_FUNC02,   PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT },
  { UNDEFINE_DOMAIN, IO_S0_S5_UNDEFINED,   IO_UNDEFINE, PU_DEFAULT, PD_DEFAULT, ST_DEFAULT, DRV_STREN_DEFAULT }
};

STATIC CONST I2S_PINMUX_GPIO_CFG  mI2sPinMuxGpioConfig[] = {
  { 5, ARRAY_SIZE (mI2s5PinMuxTable), mI2s5PinMuxTable, 144,              INOUT_LOW },
  { 6, ARRAY_SIZE (mI2s6PinMuxTable), mI2s6PinMuxTable, 144,              INOUT_LOW },
  { 7, ARRAY_SIZE (mI2s7PinMuxTable), mI2s7PinMuxTable, I2S_GPIO_INVALID, INOUT_LOW },
  { 8, ARRAY_SIZE (mI2s8PinMuxTable), mI2s8PinMuxTable, I2S_GPIO_INVALID, INOUT_LOW },
  { 9, ARRAY_SIZE (mI2s9PinMuxTable), mI2s9PinMuxTable, I2S_GPIO_INVALID, INOUT_LOW }
};

STATIC
UINT8
I2sGetPinMuxIndex (
  IN UINTN  I2sId
  )
{
  switch (I2sId) {
    case 5:
      return 0;
    case 6:
      return 1;
    case 7:
      return 2;
    case 8:
      return 3;
    case 9:
      return 4;
    default:
      return I2S_PINMUX_IDX_INVALID;
  }
}

STATIC
EFI_STATUS
I2sPinMuxGpioConfig (
  IN UINTN  I2sId
  )
{
  EFI_STATUS                 Status;
  UINT8                      Index;
  CONST I2S_PINMUX_GPIO_CFG  *Cfg;

  Index = I2sGetPinMuxIndex (I2sId);
  if (Index >= ARRAY_SIZE (mI2sPinMuxGpioConfig)) {
    Status = EFI_NOT_FOUND;
    DEBUG ((DEBUG_ERROR, "I2sPinMuxGpioConfig(%d) %r\n", I2sId, Status));
    return Status;
  }

  Cfg = &mI2sPinMuxGpioConfig[Index];
  PinMuxInit (Cfg->PinMuxTable, (UINT32)Cfg->PinMuxTableLength);

  if (Cfg->GpioNum != I2S_GPIO_INVALID) {
    Status = GpioConfig (
               (UINT32)Cfg->GpioNum,
               OUTPUT,
               Cfg->GpioDefaultVal,
               INTERRUPT_ENABLE_DEFAULT,
               INTERRUPT_TYPE_DEFAULT
               );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "I2sPinMuxGpioConfig(%d) %r\n", I2sId, Status));
      return Status;
    }
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
I2sX_InitPower (
  IN UINTN  I2sId
  )
{
  EFI_STATUS  Status;

  MmioOr32 (AUDIO_AUD_CRU_BASE + AUDIO_AUD_CRU_INFO_CK_GATING, (1U << I2sId));
  DEBUG ((
    DEBUG_INFO,
    "I2S REG(70011010)=[%08X]\n",
    MmioRead32 (AUDIO_AUD_CRU_BASE + AUDIO_AUD_CRU_INFO_CK_GATING)
    ));

  MmioBitFieldWrite32 (
    AUDIO_AUD_CRU_BASE + AUDIO_AUD_CRU_INFO_CK_DIV,
    AUDIO_CRU_CLK_DIV_I2Sx_L (I2sId),
    AUDIO_CRU_CLK_DIV_I2Sx_H (I2sId),
    AUDIO_CRL_CLK_DIV_VAL_8
    );

  if ((I2sId == 3) || (I2sId == 4)) {
    MmioBitFieldWrite32 (
      AUDIO_AUD_CRU_BASE + AUDIO_AUD_CRU_INFO_CK_MUX,
      2 * I2sId,
      2 * I2sId + 1,
      AUDIO_CRU_CLK_MUX_I2S_2BIT_SEL_CLK0
      );
  } else {
    MmioBitFieldWrite32 (
      AUDIO_AUD_CRU_BASE + AUDIO_AUD_CRU_INFO_CK_MUX,
      2 * I2sId,
      2 * I2sId,
      AUDIO_CRU_CLK_MUX_I2S_1BIT_SEL_CLK0
      );
  }

  Status = mResetProtocol->ResetAssert (AUDIO_I2S0_SW_RESET_N + (UINT32)I2sId);
  ASSERT_EFI_ERROR (Status);

  Status = mResetProtocol->ResetDeassert (AUDIO_I2S0_SW_RESET_N + (UINT32)I2sId);
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "I2sX_InitPower(%d) %r\n", I2sId, Status));
    return Status;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
AudioPowerInit (
  VOID
  )
{
  EFI_STATUS          Status;
  CIX_CLOCK_PROTOCOL  *ClockProtocol;
  CIX_POWER_PROTOCOL  *PowerProtocol;

  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&mResetProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate cix reset Protocol %r\n", __func__, Status));
    return Status;
  }

  mResetProtocol->ResetDeassert (AUDIO_RCSU_RESET_N);
  mResetProtocol->ResetDeassert (AUDIO_HIFI5_NOC_RESET_N);
  mResetProtocol->ResetDeassert (AUDIO_HIFI5_RESET_N);
  MicroSecondDelay (500);

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&ClockProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate CixClock Protocol %r\n", __func__, Status));
    return Status;
  }

  Status = ClockProtocol->ClockEnable (CLK_TREE_AUDIO_CLK0);
  ASSERT_EFI_ERROR (Status);
  Status = ClockProtocol->ClockEnable (CLK_TREE_AUDIO_CLK2);
  ASSERT_EFI_ERROR (Status);
  Status = ClockProtocol->RateSet (CLK_TREE_AUDIO_CLK2, AUDIO_CLK2_FREQ);
  ASSERT_EFI_ERROR (Status);
  Status = ClockProtocol->ClockEnable (CLK_TREE_AUDIO_CLK1);
  ASSERT_EFI_ERROR (Status);
  Status = ClockProtocol->ClockEnable (CLK_TREE_AUDIO_CLK3);
  ASSERT_EFI_ERROR (Status);
  Status = ClockProtocol->ClockEnable (CLK_TREE_AUDIO_CLK4);
  ASSERT_EFI_ERROR (Status);
  Status = ClockProtocol->ClockEnable (CLK_TREE_AUDIO_CLK5);
  ASSERT_EFI_ERROR (Status);
  MicroSecondDelay (50);

  Status = gBS->LocateProtocol (&gCixPowerProtocolGuid, NULL, (VOID **)&PowerProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate CixPower Protocol %r\n", __func__, Status));
    return Status;
  }

  Status = PowerProtocol->PowerDomainPowerOn (PD_AUDIO);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: PowerDomainPowerOn(PD_AUDIO) %r\n", __func__, Status));
    return Status;
  }

  MmioWrite32 (AUDIO_LOCAL_RCSU_BASE + AUDIO_LOCAL_RCSU_OUT_ADDR_REMAP, 0x20000000U);
  MmioWrite16 (AUDIO_AUD_CRU_BASE + AUDIO_AUD_CRU_INFO_REMAP0, 6);
  MmioWrite16 (AUDIO_AUD_CRU_BASE + AUDIO_AUD_CRU_INFO_REMAP0, 9);
  MmioOr32 (AUDIO_AUD_CRU_BASE + AUDIO_AUD_CRU_INFO_CK_GATING, AUDIO_CRU_COMMON_CLK_GATE_MASK);
  MmioWrite16 (AUDIO_AUD_CRU_BASE + AUDIO_AUD_CRU_INFO_SW_RESETN, 0xFFFFU);

  return EFI_SUCCESS;
}

STATIC
VOID
I2sTxDmacConfig (
  IN UINTN  DmacChBase,
  IN VOID   *Data,
  IN UINTN  SampleSize,
  IN UINTN  SampleWidth
  )
{
  UINTN   I2sId;
  UINT32  DestAddr;
  UINT32  TranSize;
  UINT32  XSizeLow;
  UINT32  XSizeHigh;

  ASSERT (SampleSize < ((UINT32)0xFFFFFFFF));
  ASSERT (SampleWidth < sizeof (UINT32));

  DEBUG ((
    DEBUG_INFO,
    "%a Data(%p)-SampleSize(%x)-SampleWidth(%d) \n",
    __func__,
    Data,
    SampleSize,
    SampleWidth
    ));

  I2sId = AUDIO_DMAC_CHANNEL_ADDR2ID (DmacChBase);

  MmioOr32 (DmacChBase + AUD_DMAC_CH_INTREN_REG, BIT0);
  MmioAndThenOr32 (DmacChBase + AUD_DMAC_CH_CTRL_REG, 0xFFFFF1FFU, 0x00000200U);
  MmioOr32 (DmacChBase + AUD_DMAC_CH_CTRL_REG, 0x000000F0U);
  MmioOr32 (DmacChBase + AUD_DMAC_CH_CTRL_REG, BIT26);

  MmioOr32 (DmacChBase + AUD_DMAC_CH_DESTRIGINCFG_REG, 0x00000C00U);
  MmioAndThenOr32 (DmacChBase + AUD_DMAC_CH_DESTRIGINCFG_REG, 0xFFFFFCFFU, 0x00000200U);
  MmioAndThenOr32 (DmacChBase + AUD_DMAC_CH_DESTRIGINCFG_REG, 0xFFFFFF00U, (UINT32)(I2sId << 1));

  MmioAndThenOr32 (DmacChBase + AUD_DMAC_CH_DESTRANSCFG_REG, 0xFFF0FFFFU, 0x000E0000U);
  MmioAnd32 (DmacChBase + AUD_DMAC_CH_DESTRANSCFG_REG, 0xFFFFFF0FU);
  MmioAnd32 (DmacChBase + AUD_DMAC_CH_DESTRANSCFG_REG, 0xFFFFFFF0U);

  MmioAndThenOr32 (DmacChBase + AUD_DMAC_CH_SRCTRANSCFG_REG, 0xFFF0FFFFU, 0x000F0000U);
  MmioAndThenOr32 (DmacChBase + AUD_DMAC_CH_SRCTRANSCFG_REG, 0xFFFFFF0FU, 0x00000040U);
  MmioAndThenOr32 (DmacChBase + AUD_DMAC_CH_SRCTRANSCFG_REG, 0xFFFFFFF0U, 0x00000004U);

  DestAddr = (UINT32)(AUDIO_INTERNAL_DMAC_OFFSET + AUDIO_I2SX_SMN_OFFSET (I2sId));
  if (I2sId <= 2) {
    DestAddr += I2S_SC_FIFO_DATA_REG;
  } else {
    DestAddr += I2S_MC_FIFO_DATA_REG;
  }
  MmioWrite32 (DmacChBase + AUD_DMAC_CH_DESADDR_REG, DestAddr);

  if (SampleWidth == 2) {
    TranSize = 1;
  } else if ((SampleWidth == 3) || (SampleWidth == 4)) {
    TranSize = 2;
  } else {
    TranSize = 0;
  }
  MmioAndThenOr32 (DmacChBase + AUD_DMAC_CH_CTRL_REG, 0xFFFFFFF8U, TranSize);

  MmioWrite32 (DmacChBase + AUD_DMAC_CH_XADDRINC_REG, 1);

  ASSERT (SampleSize * SampleWidth < AUD_DMAC_MAX_XFER_BYTES);
  MmioWrite32 (DmacChBase + AUD_DMAC_CH_SRCADDR_REG, AUD_DMAC_DDR_INT_ADDR);
  CopyMem ((VOID *)(UINTN)AUD_DMAC_DDR_CPU_ADDR, Data, SampleSize * SampleWidth);

  XSizeLow  = (UINT32)((SampleSize & 0xFFFFU) | ((SampleSize & 0xFFFFU) << 16));
  XSizeHigh = (UINT32)((SampleSize & 0xFFFF0000U) | ((SampleSize >> 16) & 0xFFFFU));
  MmioWrite32 (DmacChBase + AUD_DMAC_CH_XSIZE_REG, XSizeLow);
  MmioWrite32 (DmacChBase + AUD_DMAC_CH_XSIZEHI_REG, XSizeHigh);

  MmioOr32 (DmacChBase + AUD_DMAC_CH_CMD_REG, BIT0);
  while ((MmioRead32 (DmacChBase + AUD_DMAC_CH_STATUS_REG) & BIT0) == 0) {
  }

  MmioOr32 (DmacChBase + AUD_DMAC_CH_STATUS_REG, BIT16);
  MmioOr32 (DmacChBase + AUD_DMAC_CH_CMD_REG, BIT3);
}

//
// EFI_I2S_MASTER_PROTOCOL Implementation
//

STATIC
EFI_STATUS
EFIAPI
I2sReset (
  IN CONST EFI_I2S_MASTER_PROTOCOL  *This
  )
{
  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  MmioAnd32 (This->BaseAddress + I2S_MC_CTRL_REG, I2S_MC_CTRL_RESET_MASK);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
I2sConfig (
  IN CONST EFI_I2S_MASTER_PROTOCOL  *This
  )
{
  UINTN               Base;
  I2S_MC_CONFIG_DATA  *Config;

  if ((This == NULL) || (This->ConfigData == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Base   = This->BaseAddress;
  Config = (I2S_MC_CONFIG_DATA *)This->ConfigData;

  DEBUG ((DEBUG_INFO, "I2S_MC ConfigDump() \n"));
  DEBUG ((
    DEBUG_INFO,
    "  Rx(Resolution:%d SampleRate:%d IsMaster:%d) \n",
    Config->RxAudioResolution,
    Config->RxSampleRate,
    Config->RxIsMaster
    ));
  DEBUG ((
    DEBUG_INFO,
    "  Tx(Resolution:%d SampleRate:%d IsMaster:%d) \n",
    Config->TxAudioResolution,
    Config->TxSampleRate,
    Config->TxIsMaster
    ));

  if ((Config->RxAudioResolution > I2S_MC_MAX_RESOLUTION) ||
      (Config->TxAudioResolution > I2S_MC_MAX_RESOLUTION) ||
      (Config->RxSampleRate <= I2S_MC_MIN_SAMPLE_RATE) ||
      (Config->RxSampleRate > I2S_MC_MAX_SAMPLE_RATE) ||
      (Config->TxSampleRate <= I2S_MC_MIN_SAMPLE_RATE) ||
      (Config->TxSampleRate > I2S_MC_MAX_SAMPLE_RATE))
  {
    DEBUG ((
      DEBUG_ERROR,
      "I2sMcAudioConfig(%d) %r\n",
      AUDIO_I2S_BASE2ID (Base),
      EFI_INVALID_PARAMETER
      ));
    return EFI_INVALID_PARAMETER;
  }

  DEBUG ((DEBUG_INFO, "DumpCtrlREG(Addr-%08x:0x%08X) \n", Base, MmioRead32 (Base + I2S_MC_CTRL_REG)));

  MmioBitFieldWrite32 (Base + I2S_MC_FIFO_LVL0_REG, 16, 31, 0x0F);
  MmioBitFieldWrite32 (Base + I2S_MC_FIFO_LVL0_REG, 0, 15, 0x02);
  MmioBitFieldWrite32 (Base + I2S_MC_FIFO_LVL1_REG, 16, 31, 0x0F);
  MmioBitFieldWrite32 (Base + I2S_MC_FIFO_LVL1_REG, 0, 15, 0x02);
  MmioWrite32 (Base + I2S_MC_DEV_CONF_REG, 0x208U);

  MmioBitFieldWrite32 (
    Base + I2S_MC_SRES_REG,
    0,
    10,
    (UINT32)(I2S_MC_CLK_FREQ / (Config->TxSampleRate << 6))
    );
  MmioBitFieldWrite32 (
    Base + I2S_MC_SRES_REG,
    11,
    15,
    (UINT32)(Config->TxAudioResolution - 1)
    );
  MmioBitFieldWrite32 (
    Base + I2S_MC_CTRL_REG,
    21,
    21,
    Config->TxIsMaster ? 1U : 0U
    );

  MmioBitFieldWrite32 (
    Base + I2S_MC_SRES_REG,
    16,
    26,
    (UINT32)(I2S_MC_CLK_FREQ / (Config->RxSampleRate << 6))
    );
  MmioBitFieldWrite32 (
    Base + I2S_MC_SRES_REG,
    27,
    31,
    (UINT32)(Config->RxAudioResolution - 1)
    );
  MmioBitFieldWrite32 (
    Base + I2S_MC_CTRL_REG,
    22,
    22,
    Config->RxIsMaster ? 1U : 0U
    );

  MmioBitFieldWrite32 (Base + I2S_MC_CTRL_REG, 8, 15, 0xFFU);

  DEBUG ((DEBUG_INFO, "DumpCtrlREG(Addr-%08x:0x%08X) \n", Base, MmioRead32 (Base + I2S_MC_CTRL_REG)));

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
I2sInit (
  IN CONST EFI_I2S_MASTER_PROTOCOL  *This
  )
{
  EFI_STATUS          Status;
  UINTN               I2sId;
  I2S_MC_CONFIG_DATA  *Config;

  if ((This == NULL) || (This->ConfigData == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  I2sId = AUDIO_I2S_BASE2ID (This->BaseAddress);
  ASSERT (I2sId <= I2S_MC_ID_MAX);

  Config = (I2S_MC_CONFIG_DATA *)This->ConfigData;
  if (Config->PinMuxEnable != 0) {
    Status = I2sPinMuxGpioConfig (I2sId);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  Status = I2sX_InitPower (I2sId);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  I2sReset (This);

  Status = I2sConfig (This);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "I2sMcConfig(%d) %r\n", I2sId, Status));
    return Status;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
I2sTransmit (
  IN CONST EFI_I2S_MASTER_PROTOCOL  *This,
  IN UINTN                          Channel,
  IN VOID                           *Data,
  IN UINTN                          Size
  )
{
  I2S_MC_CONFIG_DATA  *Config;
  EFI_TPL             OldTpl;
  UINTN               I2sId;
  UINT8               PinMuxIdx;
  UINTN               GpioNum;
  IO_INOUT_VALUE_SEL  GpioVal;
  UINTN               SampleWidth;
  UINTN               SampleSize;
  UINT8               *DataPtr;
  UINTN               Remaining;
  UINTN               Count;
  UINTN               Chunk;
  UINT8               BurstIdx;
  UINT8               *SamplePtr;
  UINT32              SampleVal;

  DEBUG ((DEBUG_INFO, "%a(CH:%d, Data:%p, Size:0x%X)\n", __func__, Channel, Data, Size));

  if ((This == NULL) || (This->ConfigData == NULL) || (Size == 0) || (Data == NULL) || (Channel > I2S_MC_MAX_CHANNEL)) {
    return EFI_INVALID_PARAMETER;
  }

  Config = (I2S_MC_CONFIG_DATA *)This->ConfigData;
  ASSERT (Size % (Config->TxAudioResolution / 8) == 0);

  OldTpl = gBS->RaiseTPL (TPL_HIGH_LEVEL);

  I2sId     = AUDIO_I2S_BASE2ID (This->BaseAddress);
  PinMuxIdx = I2sGetPinMuxIndex (I2sId);

  MmioOr32 (This->BaseAddress + I2S_MC_CTRL_REG, (1U << (Channel + 8)));
  MmioAnd32 (This->BaseAddress + I2S_MC_CTRL_REG, I2S_MC_CTRL_FIFO_RST_MASK);
  MmioBitFieldWrite32 (This->BaseAddress + I2S_MC_CTRL_REG, 0, 7, (UINT32)(1U << Channel));
  MmioOr32 (This->BaseAddress + I2S_MC_CTRL_REG, I2S_MC_CTRL_TX_EN);

  DEBUG ((
    DEBUG_INFO,
    "DumpCtrlREG(Addr-%08x:0x%08X) \n",
    This->BaseAddress,
    MmioRead32 (This->BaseAddress + I2S_MC_CTRL_REG)
    ));

  MicroSecondDelay (5);

  GpioNum = I2S_GPIO_INVALID;
  GpioVal = INOUT_LOW;
  if (PinMuxIdx < ARRAY_SIZE (mI2sPinMuxGpioConfig)) {
    GpioNum = mI2sPinMuxGpioConfig[PinMuxIdx].GpioNum;
    GpioVal = mI2sPinMuxGpioConfig[PinMuxIdx].GpioDefaultVal;
  }

  if (GpioNum != I2S_GPIO_INVALID) {
    GpioSet ((UINT32)GpioNum, (IO_INOUT_VALUE_SEL)(GpioVal ^ 1));
  }

  switch (Config->TxAudioResolution) {
    case 16:
      SampleWidth = 2;
      break;
    case 24:
      SampleWidth = 3;
      break;
    case 32:
      SampleWidth = 4;
      break;
    default:
      SampleWidth = 1;
      break;
  }

  SampleSize = Size / SampleWidth;
  ASSERT (Size % SampleWidth == 0);

  if (Config->DmaEnable == 1) {
    I2sTxDmacConfig (AUDIO_DMAC_CHANNEL (I2sId), Data, SampleSize, SampleWidth);
    DataPtr = (UINT8 *)Data;
  } else {
    DataPtr   = (UINT8 *)Data;
    Count     = 0;
    Remaining = SampleSize;

    while (Remaining != 0) {
      if ((MmioRead32 (This->BaseAddress + I2S_MC_STAT_REG) & 0x7U) != 0) {
        Chunk     = (Remaining <= (I2S_MC_TX_FIFO_BURST - 1)) ? Remaining : I2S_MC_TX_FIFO_BURST;
        SamplePtr = DataPtr;

        for (BurstIdx = (UINT8)Chunk; BurstIdx != 0; BurstIdx--) {
          if (SampleWidth == 3) {
            SampleVal = (UINT32)(*(UINT16 *)SamplePtr) | ((UINT32)SamplePtr[2] << 16);
          } else if (SampleWidth == 4) {
            SampleVal = *(UINT32 *)SamplePtr;
          } else if (SampleWidth == 2) {
            SampleVal = *(UINT16 *)SamplePtr;
          } else {
            SampleVal = *SamplePtr;
          }

          MmioWrite32 (This->BaseAddress + I2S_MC_FIFO_DATA_REG, SampleVal);
          SamplePtr += SampleWidth;
        }

        DataPtr   += SampleWidth * Chunk;
        Count     += Chunk;
        Remaining -= Chunk;
      }
    }

    DEBUG ((DEBUG_INFO, "%a %d Count(%X) \n", __func__, __LINE__, Count));
  }

  DEBUG ((DEBUG_INFO, "DataPtr(%p) Data(%p) \n", DataPtr, (UINT8 *)Data + Size));

  MmioAnd32 (This->BaseAddress + I2S_MC_CTRL_REG, I2S_MC_CTRL_STOP_MASK);

  if (GpioNum != I2S_GPIO_INVALID) {
    GpioSet ((UINT32)GpioNum, GpioVal);
  }

  gBS->RestoreTPL (OldTpl);

  DEBUG ((DEBUG_INFO, "%a(End)  \n", __func__));

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
I2sReceive (
  IN CONST EFI_I2S_MASTER_PROTOCOL  *This,
  IN UINTN                          Channel,
  IN VOID                           *Data,
  IN UINTN                          ReceiveTimeInMicroSeconds
  )
{
  UINT16  *OutPtr;
  UINTN   Remaining;
  UINTN   Index;
  UINT32  Level;

  if ((This == NULL) || (Data == NULL) || (Channel > I2S_MC_MAX_CHANNEL)) {
    return EFI_INVALID_PARAMETER;
  }

  MmioAnd32 (This->BaseAddress + I2S_MC_CTRL_REG, ~(1U << (Channel + 8)));
  MmioAnd32 (This->BaseAddress + I2S_MC_CTRL_REG, I2S_MC_CTRL_RFIFO_RST_MASK);
  MmioOr32 (This->BaseAddress + I2S_MC_CTRL_REG, (1U << Channel) | I2S_MC_CTRL_RX_EN);

  OutPtr    = (UINT16 *)Data;
  Remaining = ReceiveTimeInMicroSeconds;

  do {
    if ((MmioRead32 (This->BaseAddress + I2S_MC_STAT_REG) & 0x70U) != 0) {
      for (Index = 0; Index < I2S_MC_RX_FIFO_BURST; Index++) {
        OutPtr[Index] = (UINT16)MmioRead32 (This->BaseAddress + I2S_MC_FIFO_DATA_REG);
      }

      OutPtr += I2S_MC_RX_FIFO_BURST;
    } else {
      Level = MmioRead32 (This->BaseAddress + I2S_MC_RFIFO_LVL_REG) & 0xFFU;
      for (Index = 0; Index < Level; Index++) {
        OutPtr[Index] = (UINT16)MmioRead32 (This->BaseAddress + I2S_MC_FIFO_DATA_REG);
      }

      OutPtr += Level;
    }

    MicroSecondDelay (1);
  } while (Remaining-- != 0);

  MmioAnd32 (This->BaseAddress + I2S_MC_CTRL_REG, I2S_MC_CTRL_STOP_MASK);

  return EFI_SUCCESS;
}

STATIC EFI_I2S_MASTER_PROTOCOL  mI2sMasterProtocolTemplate = {
  I2sInit,
  I2sConfig,
  I2sReset,
  I2sTransmit,
  I2sReceive,
  AUDIO_I2S5_BASE,
  NULL
};

/**
  Entry point for the I2S DXE driver.

  @param[in] ImageHandle    Handle of driver image.
  @param[in] SystemTable    Pointer to EFI System Table.

  @retval EFI_SUCCESS       The driver initialized successfully.
  @retval EFI_UNSUPPORTED   Configuration parameters protocol not found.
**/
EFI_STATUS
EFIAPI
I2sDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                         Status;
  CIX_CONFIG_PARAMS_MANAGE_PROTOCOL  *ConfigManage;
  CONFIG_PARAMS_DATA_BLOCK           *ConfigData;
  UINTN                              Index;
  EFI_I2S_MASTER_PROTOCOL            *I2sProtocol;
  I2S_MC_CONFIG_DATA                 *I2sConfigData;
  EFI_HANDLE                         Handle;

  Status = AudioPowerInit ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "AudioPowerInit() %r\n", Status));
    return Status;
  }

  Status = gBS->LocateProtocol (
                  &gCixConfigParamsManageProtocolGuid,
                  NULL,
                  (VOID **)&ConfigManage
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: config parameters invalid %r\n", __func__, Status));
    return EFI_UNSUPPORTED;
  }

  ConfigData = ConfigManage->Data;

  for (Index = I2S_MC_ID_FIRST; Index <= I2S_MC_ID_MAX; Index++) {
    if (!ConfigData->Audio.I2sEn[Index]) {
      continue;
    }

    DEBUG ((DEBUG_INFO, "%a: I2s%d Enable\n", __func__, Index));

    I2sProtocol = AllocateCopyPool (sizeof (EFI_I2S_MASTER_PROTOCOL), &mI2sMasterProtocolTemplate);
    if (I2sProtocol == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }

    I2sProtocol->BaseAddress = AUDIO_I2S_BASE (Index);

    I2sConfigData = AllocateZeroPool (sizeof (I2S_MC_CONFIG_DATA));
    if (I2sConfigData == NULL) {
      FreePool (I2sProtocol);
      return EFI_OUT_OF_RESOURCES;
    }

    I2sConfigData->RxSampleRate      = 8000;
    I2sConfigData->RxAudioResolution = 16;
    I2sConfigData->RxIsMaster        = TRUE;
    I2sConfigData->TxSampleRate      = 8000;
    I2sConfigData->TxAudioResolution = 16;
    I2sConfigData->TxIsMaster        = TRUE;
    I2sConfigData->DmaEnable         = TRUE;
    I2sConfigData->PinMuxEnable      = FALSE;
    I2sProtocol->ConfigData          = I2sConfigData;

    Handle = NULL;
    Status = gBS->InstallProtocolInterface (
                    &Handle,
                    &gEfiI2sMasterProtocolGuid,
                    EFI_NATIVE_INTERFACE,
                    I2sProtocol
                    );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "InstallProtocolInterface(EfiI2sMasterProtocolGuid) %r\n", Status));
      FreePool (I2sConfigData);
      FreePool (I2sProtocol);
      return Status;
    }

    I2sProtocol->Init (I2sProtocol);
  }

  return EFI_SUCCESS;
}
