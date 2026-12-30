/** @file
  Cadence PCIe Initialization DXE Driver for CIX Sky1 SoC.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "PcieInitDxe.h"
#include "PciePhyConfig.h"

STATIC CIX_POWER_PROTOCOL  *mPowerProtocol = NULL;
STATIC CIX_RESET_PROTOCOL  *mResetProtocol = NULL;
STATIC CIX_CLOCK_PROTOCOL  *mClockProtocol = NULL;
STATIC BOOLEAN             mX211PhyInited  = FALSE;

//
// Exact per-port Cadence descriptors (stock PcieInitDxe.efi @ 0xAD34, 5 x 61 B).
//
STATIC CONST SKY1_PCIE_PORT_DESC  mPciePortDescs[SKY1_PCIE_PORT_COUNT] = {
  { 0, 3, 4, 0xEF6CEF6C, 0x0, 0x20, 0x00C3FF0F, 0x300, 0x320, 0x400, 0x420, 0x16, mPciePort0IoConfig, mPciePort0PhyResetRelease },
  { 1, 2, 4, 0xEF6CEF6C, 0x0, 0x20, 0x00C3FF0F, 0x300, 0x320, 0x400, 0x420, 0x15, mPciePort1IoConfig, mPciePort1PhyResetRelease },
  { 2, 1, 4, 0xEF6CEF6C, 0x0, 0x20, 0x00C3FF0F, 0x340, 0x3A0, 0x440, 0x4A0, 0x15, mPciePort2IoConfig, mPciePort2PhyResetRelease },
  { 3, 0, 4, 0xEF6CEF6C, 0x0, 0x20, 0x00C3FF0F, 0x380, 0x3A0, 0x480, 0x4A0, 0x14, mPciePort3IoConfig, mPciePort3PhyResetRelease },
  { 4, 0, 4, 0xEF6CEF6C, 0x0, 0x20, 0x00C3FF0F, 0x360, 0x3A0, 0x460, 0x4A0, 0x14, mPciePort4IoConfig, mPciePort4PhyResetRelease },
};

//
// Exact per-port MMIO base tables (stock PcieInitDxe.efi @ 0xAE65, 5 x 44 B).
//
STATIC CONST SKY1_PCIE_PORT_BASES  mPciePortBases[SKY1_PCIE_PORT_COUNT] = {
  { 0x0A010000, 0x0A011000, 0x0A014C00, 0x0A019000, 0x0A01B000, 0x0A01C000, 0x0A01D000, 0x0A01E000, 0x0A020000, 0x0B000000, 0x0A000000 },
  { 0x0A070000, 0x0A071000, 0x0A074C00, 0x0A079000, 0x0A07B000, 0x0A07C000, 0x0A07D000, 0x0A07E000, 0x0A080000, 0x0B000000, 0x0A060000 },
  { 0x0A0C0000, 0x0A0C1000, 0x0A0C4C00, 0x0A0C9000, 0x0A0CB000, 0x0A0CC000, 0x0A0CD000, 0x0A0CE000, 0x0A0F0000, 0x0B000000, 0x0A060000 },
  { 0x0A0E0000, 0x0A0E1000, 0x0A0E4C00, 0x0A0E9000, 0x0A0EB000, 0x0A0EC000, 0x0A0ED000, 0x0A0EE000, 0x0A0F0000, 0x0B000000, 0x0A060000 },
  { 0x0A0D0000, 0x0A0D1000, 0x0A0D4C00, 0x0A0D9000, 0x0A0DB000, 0x0A0DC000, 0x0A0DD000, 0x0A0DE000, 0x0A0F0000, 0x0B000000, 0x0A060000 },
};

STATIC CONST CHAR8 *CONST  mLtssmStateNames[0x2C] = {
  " DETECT_QUIET",                   // 0x00
  " DETECT_ACTIVE",                  // 0x01
  " POLLING_ACTIVE",                 // 0x02
  " POLLING_COMPLIANCE",             // 0x03
  " POLLING_CONFIGURATION",          // 0x04
  " CONFIGURATION_LINKWIDTH_START",  // 0x05
  " CONFIGURATION_LINKWIDTH_ACCEPT", // 0x06
  " CONFIGURATION_LANENUM_ACCEPT",   // 0x07
  " CONFIGURATION_LANENUM_WAIT",     // 0x08
  " CONFIGURATION_COMPLETE",         // 0x09
  " CONFIGURATION_IDLE",             // 0x0A
  " RECOVERY_RCVRLOCK",              // 0x0B
  " RECOVERY_SPEED",                 // 0x0C
  " RECOVERY_RCVRCFG",               // 0x0D
  " RECOVERY_IDLE",                  // 0x0E
  NULL,                              // 0x0F
  " L0",                             // 0x10
  " RX_L0S_ENTRY",                   // 0x11
  " RX_L0S_IDLE",                    // 0x12
  " RX_L0S_FTS",                     // 0x13
  " TX_L0S_ENTRY",                   // 0x14
  " TX_L0S_IDLE",                    // 0x15
  " TX_L0S_FTS",                     // 0x16
  " L1_ENTRY",                       // 0x17
  " L1_IDLE",                        // 0x18
  " L2_IDLE",                        // 0x19
  " L2_TRANSMITWAKE",                // 0x1A
  NULL,                              // 0x1B
  NULL,                              // 0x1C
  NULL,                              // 0x1D
  NULL,                              // 0x1E
  NULL,                              // 0x1F
  " DISABLED",                       // 0x20
  " LOOPBACK_ENTRY_MASTER",          // 0x21
  " LOOPBACK_ACTIVE_MASTER",         // 0x22
  " LOOPBACK_EXIT_MASTER",           // 0x23
  " LOOPBACK_ENTRY_SLAVE",           // 0x24
  " LOOPBACK_ACTIVE_SLAVE",          // 0x25
  " LOOPBACK_EXIT_SLAVE",            // 0x26
  " HOT_RESET",                      // 0x27
  " RECOVERY_EQUALIZATION_PHASE_0",  // 0x28
  " RECOVERY_EQUALIZATION_PHASE_1",  // 0x29
  " RECOVERY_EQUALIZATION_PHASE_2",  // 0x2A
  " RECOVERY_EQUALIZATION_PHASE_3",  // 0x2B
};

/**
  Poll an MMIO register until (MmioRead32(Address) & Mask) == Expected.

  @param[in] Address   MMIO register address.
  @param[in] Mask      Bitmask to test.
  @param[in] Expected  Expected masked value.

  @retval EFI_SUCCESS  Condition met within 10 ms.
  @retval EFI_TIMEOUT  Condition not met after 2000 x 5 us iterations.
**/
STATIC
EFI_STATUS
WaitRegisterBits (
  IN UINTN   Address,
  IN UINT32  Mask,
  IN UINT32  Expected
  )
{
  UINT32  Iteration;

  for (Iteration = 0; Iteration < PCIE_POLL_TIMEOUT_ITERATIONS; Iteration++) {
    if ((MmioRead32 (Address) & Mask) == Expected) {
      return EFI_SUCCESS;
    }

    MicroSecondDelay (PCIE_POLL_INTERVAL_US);
  }

  return EFI_TIMEOUT;
}

/**
  Poll LTSSM state in RCSU status register until 10 consecutive L0/RX_L0S samples.

  @param[in] Bases      Port MMIO base addresses.
  @param[in] Desc       Port descriptor.
  @param[in] TimeoutMs  Timeout in milliseconds (10 samples per ms @ 100 us each).

  @retval EFI_SUCCESS    Link reached stable L0/RX_L0S.
  @retval EFI_NOT_READY  Timed out before link stabilized.
**/
STATIC
EFI_STATUS
WaitLinkUp (
  IN CONST SKY1_PCIE_PORT_BASES  *Bases,
  IN CONST SKY1_PCIE_PORT_DESC   *Desc,
  IN UINT32                      TimeoutMs
  )
{
  UINT32  MaxIterations;
  UINT32  Iteration;
  UINT32  Consecutive;
  UINT32  PrevState;
  UINT32  State;

  DEBUG ((DEBUG_INFO, "Waiting for L0 state \n"));

  MaxIterations = TimeoutMs * 10;
  Consecutive   = 0;
  PrevState     = 0xFFFFFFFF;

  for (Iteration = 0; Iteration < MaxIterations; Iteration++) {
    MicroSecondDelay (100);

    State = (MmioRead32 ((UINTN)Bases->RcsuBase + Desc->RcsuStatusReg) >> RCSU_LTSSM_STATE_SHIFT) & RCSU_LTSSM_STATE_MASK;

    if ((State > 0x2B) || ((State >= 0x1B) && (State <= 0x20))) {
      DEBUG ((DEBUG_INFO, "Pcie Get Link Training State Failed\n"));
      State = 0;
    } else if (State != PrevState) {
      if (mLtssmStateNames[State] != NULL) {
        DEBUG ((DEBUG_INFO, "%a\n", mLtssmStateNames[State]));
      }
    }

    if ((State == PCIE_LTSSM_L0) || (State == PCIE_LTSSM_RX_L0S_ENTRY) || (State == PCIE_LTSSM_RX_L0S_FTS)) {
      Consecutive++;
      if (Consecutive == PCIE_LINK_UP_CONSECUTIVE_SAMPLES) {
        DEBUG ((DEBUG_INFO, "Done.ii=%d\n", Iteration));
        return EFI_SUCCESS;
      }
    } else {
      Consecutive = 0;
    }

    if ((Iteration % 100) == 0) {
      DEBUG ((DEBUG_INFO, "."));
    }

    PrevState = State;
  }

  return EFI_NOT_READY;
}

/**
  Initialize NI700 PCIe hub clock and reset.
**/
STATIC
VOID
PcieHubInit (
  VOID
  )
{
  EFI_STATUS  Status;

  Status = EFI_SUCCESS;

  if (mClockProtocol != NULL) {
    Status = mClockProtocol->ClockEnable (CLK_TREE_PCIE_NI700_CLK);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "PCIE NI700 Clock Enable Status:%r\n", Status));
      DEBUG ((DEBUG_ERROR, "Pcie HUb init status:%r\n", Status));
      return;
    }
  }

  if (mResetProtocol != NULL) {
    Status = mResetProtocol->ResetDeassert (PCIE_NI700_RESET_N);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "PCIE NI700 Reset release Status:%r\n", Status));
    }
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Pcie HUb init status:%r\n", Status));
  }
}

/**
  Enable per-port AXI, Core APB, PHY APB, and PHY reference clocks.

  Preserves exact stock Port 3/4 clock ID swap (0xAF/0xAE, 0xA6/0xA5, 0xE1/0xE0)
  and X211 reference clock fallthrough on Ports 2 and 3.

  @param[in] PortId  Port index (0..4).
**/
STATIC
VOID
EnablePortClocks (
  IN UINT8  PortId
  )
{
  UINT32  Index;
  UINT32  RegVal;

  DEBUG ((DEBUG_INFO, "Enable Pcie Axi clock gate\n"));
  if (mClockProtocol != NULL) {
    switch (PortId) {
      case 0:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_CTRL0_CLK);  // 0xAB
        break;
      case 1:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_CTRL1_CLK);  // 0xAC
        break;
      case 2:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_CTRL2_CLK);  // 0xAD
        break;
      case 3:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_CTRL4_CLK);  // 0xAF (stock Port 3/4 swap)
        break;
      case 4:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_CTRL3_CLK);  // 0xAE (stock Port 3/4 swap)
        break;
      default:
        break;
    }
  }

  DEBUG ((DEBUG_INFO, "Enable Pcie Core APB clock gate\n"));
  if (mClockProtocol != NULL) {
    switch (PortId) {
      case 0:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_X8CTRL_APB);    // 0xA2
        break;
      case 1:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_X4CTRL_APB);    // 0xA3
        break;
      case 2:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_X2CTRL_APB);    // 0xA4
        break;
      case 3:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_X1_1CTRL_APB);  // 0xA6 (stock Port 3/4 swap)
        break;
      case 4:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_X1_0CTRL_APB);  // 0xA5 (stock Port 3/4 swap)
        break;
      default:
        break;
    }
  }

  DEBUG ((DEBUG_INFO, "Enable Pcie PHY APB clock gate\n"));
  if (mClockProtocol != NULL) {
    switch (PortId) {
      case 0:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_X8_PHY_APB);    // 0xA7
        break;
      case 1:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_X4_PHY_APB);    // 0xA8
        break;
      case 2:
      case 3:
      case 4:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_X211_PHY_APB);  // 0xA9
        break;
      default:
        break;
    }
  }

  DEBUG ((DEBUG_INFO, "Enable Pcie PHY ref clock gate\n"));
  if (mClockProtocol != NULL) {
    switch (PortId) {
      case 0:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_REF_PHY_X8);    // 0xE2
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_REF_B0);        // 0xDD
        break;
      case 1:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_REF_PHY_X4);    // 0xE3
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_REF_B1);        // 0xDE
        break;
      case 2:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_REF_PHY_X211);  // 0xE4
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_REF_B2);        // 0xDF
        // Intentional fallthrough matching stock PcieInitDxe.efi (0x43CC..0x4424)
      case 3:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_REF_PHY_X211);  // 0xE4
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_REF_B4);        // 0xE1 (stock Port 3/4 swap)
        // Intentional fallthrough matching stock PcieInitDxe.efi
      case 4:
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_REF_PHY_X211);  // 0xE4
        mClockProtocol->ClockEnable (CLK_TREE_PCIE_REF_B3);        // 0xE0 (stock Port 3/4 swap)
        break;
      default:
        break;
    }
  }

  DEBUG ((DEBUG_INFO, "Dump PCIE Clock Config Register\n"));
  for (Index = 0; Index < PCIE_CLK_DUMP_COUNT; Index++) {
    RegVal = MmioRead32 ((UINTN)PCIE_CLK_DUMP_BASE + (Index * 4));
    DEBUG ((DEBUG_INFO, "Base Address:0x%08X Offset:0x%08X Value:0x%08X\n", PCIE_CLK_DUMP_BASE, Index * 4, RegVal));
  }

  DEBUG ((DEBUG_INFO, "Dump PCIE PHY Clock Config Register\n"));
  for (Index = 0; Index < PCIE_PHY_CLK_DUMP_COUNT; Index++) {
    RegVal = MmioRead32 ((UINTN)PCIE_PHY_CLK_DUMP_BASE + (Index * 4));
    DEBUG ((DEBUG_INFO, "Base Address:0x%08X Offset:0x%08X Value:0x%08X\n", PCIE_PHY_CLK_DUMP_BASE, Index * 4, RegVal));
  }
}

/**
  Deassert per-port PCIe controller reset (preserving stock Port 3/4 swap: 0x32/0x31).

  @param[in] PortId  Port index (0..4).
**/
STATIC
VOID
DeassertPortReset (
  IN UINT8  PortId
  )
{
  if (mResetProtocol == NULL) {
    return;
  }

  switch (PortId) {
    case 0:
      mResetProtocol->ResetDeassert (PCIE0_RESET_N);  // 0x2E
      break;
    case 1:
      mResetProtocol->ResetDeassert (PCIE1_RESET_N);  // 0x2F
      break;
    case 2:
      mResetProtocol->ResetDeassert (PCIE2_RESET_N);  // 0x30
      break;
    case 3:
      mResetProtocol->ResetDeassert (PCIE4_RESET_N);  // 0x32 (stock Port 3/4 swap)
      break;
    case 4:
      mResetProtocol->ResetDeassert (PCIE3_RESET_N);  // 0x31 (stock Port 3/4 swap)
      break;
    default:
      break;
  }
}

/**
  Program Cadence PCIe PHY register table for the given port.

  @param[in] Bases   Port MMIO bases.
  @param[in] PortId  Port index (0..4).
**/
STATIC
VOID
ProgramPciePhy (
  IN CONST SKY1_PCIE_PORT_BASES  *Bases,
  IN UINT8                       PortId
  )
{
  CONST PCIE_PHY_REG_ENTRY  *Table;
  UINT32                    Count;
  UINT32                    Index;

  DEBUG ((DEBUG_INFO, "Program PCIe PHY register Start\n"));

  Table = NULL;
  Count = 0;

  switch (PortId) {
    case 0:
      DEBUG ((DEBUG_INFO, "PCIE X8 PHY Config\n"));
      Table = mPcieX8X4PhyConfig;
      Count = ARRAY_SIZE (mPcieX8X4PhyConfig);
      break;
    case 1:
      DEBUG ((DEBUG_INFO, "PCIE X4 PHY Config\n"));
      Table = mPcieX8X4PhyConfig;
      Count = ARRAY_SIZE (mPcieX8X4PhyConfig);
      break;
    case 2:
    case 3:
    case 4:
      DEBUG ((DEBUG_INFO, "PCIE X211 PHY Config\n"));
      if (!mX211PhyInited) {
        mX211PhyInited = TRUE;
        Table          = mPcieX211PhyConfig;
        Count          = ARRAY_SIZE (mPcieX211PhyConfig);
      }
      break;
    default:
      break;
  }

  DEBUG ((DEBUG_INFO, "PCIE PHY Controller Base Address:%X\n", Bases->PhyBase));

  for (Index = 0; Index < Count; Index++) {
    DEBUG ((
      DEBUG_INFO,
      "Address:%08X  Offset:%08X Data:%08X\n",
      Bases->PhyBase,
      Table[Index].RegIdx,
      Table[Index].Value
      ));
    MmioWrite32 ((UINTN)Bases->PhyBase + ((UINTN)Table[Index].RegIdx << 2), Table[Index].Value);
  }

  DEBUG ((DEBUG_INFO, "Program PCIe PHY register End\n"));
}

/**
  Program Cadence Root Port core, LM, and Gen3/Gen4 equalization preset registers.

  @param[in] Bases  Port MMIO bases.
  @param[in] Desc   Port descriptor.
**/
STATIC
VOID
PcieHostRootPortInit (
  IN CONST SKY1_PCIE_PORT_BASES  *Bases,
  IN CONST SKY1_PCIE_PORT_DESC   *Desc
  )
{
  DEBUG ((DEBUG_INFO, "PcieHostRootPortInit Entry\n"));
  DEBUG ((DEBUG_INFO, "%a cfg Address: %X\n", __func__, Bases->CtrlBase));

  MmioWrite32 ((UINTN)Bases->CtrlBase + 0x0C8, 0x00013810);
  MmioOr32 ((UINTN)Bases->CtrlBase + 0x0D0, BIT28);

  DEBUG ((DEBUG_INFO, "%a ip Address: %X\n", __func__, Bases->LmBase));
  MmioWrite32 ((UINTN)Bases->LmBase + 0x414, 0x1F000000);

  DEBUG ((DEBUG_INFO, "%a ip Address: %X\n", __func__, Bases->LmBase));
  MmioWrite32 ((UINTN)Bases->LmBase + 0x41C, 0x03141C05);

  DEBUG ((DEBUG_INFO, "%a LTSSM Timer Control\n", __func__));
  MmioWrite32 ((UINTN)Bases->LmBase + 0x560, 0x07A203D1);

  DEBUG ((DEBUG_INFO, "%a Set Preset start cfg Address: %X\n", __func__, Bases->CtrlBase));
  MmioWrite32 ((UINTN)Bases->CtrlBase + 0x30C, 0x27072707);
  MmioWrite32 ((UINTN)Bases->CtrlBase + 0x310, 0x27072707);
  MmioWrite32 ((UINTN)Bases->CtrlBase + 0x314, 0x27072707);
  MmioWrite32 ((UINTN)Bases->CtrlBase + 0x318, 0x27072707);
  MmioWrite32 ((UINTN)Bases->CtrlBase + 0x9E0, 0x66666666);
  MmioWrite32 ((UINTN)Bases->CtrlBase + 0x9E4, 0x66666666);
  DEBUG ((DEBUG_INFO, "%a Set Preset end cfg Address: %X\n", __func__, Bases->CtrlBase));

  MmioWrite32 ((UINTN)Bases->LmBase + 0x724, 0x80000688);
  (VOID)MmioRead32 ((UINTN)Bases->LmBase + 0x1418);
  MmioWrite32 ((UINTN)Bases->LmBase + 0x1418, Desc->LmReg1418);
  MmioAnd32 ((UINTN)Bases->LmBase + 0x1430, ~0x7U);

  DEBUG ((DEBUG_INFO, "%a End\n", __func__));
}

/**
  Override RCSU lane width / max speed straps and propagate Link Capabilities speed to Link Control 2.

  @param[in] Bases     Port MMIO bases.
  @param[in] Desc      Port descriptor.
  @param[in] Width     Configured lane width enum from ConfigData[0x38 + Port].
  @param[in] MaxSpeed  Configured max speed gen from ConfigData[0x3D + Port].
**/
STATIC
VOID
PcieCapabilityConfigOverride (
  IN CONST SKY1_PCIE_PORT_BASES  *Bases,
  IN CONST SKY1_PCIE_PORT_DESC   *Desc,
  IN UINT8                       Width,
  IN UINT8                       MaxSpeed
  )
{
  UINT32  StrapAddr;
  UINT32  Val;
  UINT32  LinkCap;
  UINT32  LinkCtl2;

  StrapAddr = Bases->RcsuBase + Desc->RcsuStrapReg;
  Val       = MmioRead32 ((UINTN)StrapAddr);
  DEBUG ((DEBUG_INFO, "%a %d  Address %X Value: %X\n", __func__, __LINE__, StrapAddr, Val));

  Val = (Val & 0xFFFC0FFFU) | (((UINT32)(Width & 0x7U)) << 15) | (((UINT32)(MaxSpeed & 0x7U)) << 12);
  MmioWrite32 ((UINTN)StrapAddr, Val);

  Val = MmioRead32 ((UINTN)StrapAddr);
  DEBUG ((DEBUG_INFO, "%a %d  Address %X Value: %X\n", __func__, __LINE__, StrapAddr, Val));

  LinkCap  = MmioRead32 ((UINTN)Bases->CtrlBase + 0x0CC);
  LinkCtl2 = MmioRead32 ((UINTN)Bases->CtrlBase + 0x0F0);
  LinkCtl2 = (LinkCtl2 & ~0xFU) | (LinkCap & 0xFU);
  MmioWrite32 ((UINTN)Bases->CtrlBase + 0x0F0, LinkCtl2);
}

/**
  Log negotiated PCIe link info from Cadence Local Management registers.

  @param[in] PortId  Port index (0..4).
  @param[in] Bases   Port MMIO bases.
**/
STATIC
VOID
LogPcieLinkInfo (
  IN UINT32                      PortId,
  IN CONST SKY1_PCIE_PORT_BASES  *Bases
  )
{
  UINT32  Lm420;
  UINT32  Lm424;
  UINT32  SpeedCode;
  UINT32  SpeedGen;
  UINT32  LaneCode;

  DEBUG ((DEBUG_INFO, "RootPort %d Pcie Link Info \n", PortId));
  DEBUG ((DEBUG_INFO, "----------------------------------------\n"));

  Lm420 = MmioRead32 ((UINTN)Bases->LmBase + 0x420);
  DEBUG ((DEBUG_INFO, " Remote is %a\n", ((Lm420 >> 28) & 1) ? "upconfigurable" : "not upconfigurable"));

  SpeedCode = (MmioRead32 ((UINTN)Bases->LmBase + 0x420) >> 7) & 0x7;
  SpeedGen  = (SpeedCode <= 3) ? (SpeedCode + 1) : 1;
  DEBUG ((DEBUG_INFO, " Negotiated link speed is "));
  switch (SpeedGen) {
    case 2:
      DEBUG ((DEBUG_INFO, "5GT\n"));
      break;
    case 3:
      DEBUG ((DEBUG_INFO, "8GT\n"));
      break;
    case 4:
      DEBUG ((DEBUG_INFO, "16GT\n"));
      break;
    default:
      DEBUG ((DEBUG_INFO, "2.5GT\n"));
      break;
  }

  LaneCode = (MmioRead32 ((UINTN)Bases->LmBase + 0x420) >> 4) & 0x7;
  if (LaneCode >= 5) {
    LaneCode = 0;
  }

  DEBUG ((DEBUG_INFO, " Negotiated Lane Count is "));
  switch (LaneCode) {
    case 0:
      DEBUG ((DEBUG_INFO, "x1\n"));
      break;
    case 1:
      DEBUG ((DEBUG_INFO, "x2\n"));
      break;
    case 2:
      DEBUG ((DEBUG_INFO, "x4\n"));
      break;
    case 3:
      DEBUG ((DEBUG_INFO, "x8\n"));
      break;
    default:
      break;
  }

  Lm424 = MmioRead32 ((UINTN)Bases->LmBase + 0x424);
  DEBUG ((DEBUG_INFO, " Negotiated lane map is %x'h\n", Lm424 & 0xFFFF));

  (VOID)MmioRead32 ((UINTN)Bases->LmBase + 0x424);
  DEBUG ((DEBUG_INFO, "Lane numbers not reversed\n"));

  Lm420 = MmioRead32 ((UINTN)Bases->LmBase + 0x420);
  DEBUG ((DEBUG_INFO, " Received Link ID is %lx'h\n", (UINT64)((Lm420 >> 12) & 0xFF)));

  Lm420 = MmioRead32 ((UINTN)Bases->LmBase + 0x420);
  if ((Lm420 & BIT0) != 0) {
    DEBUG ((DEBUG_INFO, " Link training complete\n"));
  } else {
    DEBUG ((DEBUG_INFO, " Link training not complete\n"));
  }

  DEBUG ((DEBUG_INFO, "----------------------------------------\n"));
}

/**
  Program post-linkup controller registers and 4 outbound ATU regions.

  @param[in] PortId  Port index (0..4).
  @param[in] Bases   Port MMIO bases.
  @param[in] Desc    Port descriptor.
**/
STATIC
VOID
ProgramPostLinkupAndAtu (
  IN UINT32                      PortId,
  IN CONST SKY1_PCIE_PORT_BASES  *Bases,
  IN CONST SKY1_PCIE_PORT_DESC   *Desc
  )
{
  UINT32  RegVal;
  UINT32  Region;
  UINT32  Word;
  UINT32  Offset;

  MmioWrite32 ((UINTN)Bases->MiscBase + 0x14, 0x00344918);
  (VOID)MmioRead32 ((UINTN)Bases->MiscBase + 0x14);

  MmioWrite32 ((UINTN)Bases->CtrlBase + 0x08, 0x06040000);
  MmioWrite32 ((UINTN)Bases->LmBase + 0x1420, Desc->LmReg1420);
  MmioWrite32 ((UINTN)Bases->LmBase + 0x141C, (UINT32)(mPcieResourceAppeture[PortId].BusBase << 8));

  RegVal = MmioRead32 ((UINTN)Bases->AxiSlaveBase);
  RegVal = (RegVal & 0xFC00FC00U) | (Desc->AxiReg0Lo & 0x3FFU) | ((Desc->AxiReg0Hi & 0x3FFU) << 16);
  MmioWrite32 ((UINTN)Bases->AxiSlaveBase, RegVal);

  MmioWrite32 ((UINTN)Bases->AxiSlaveBase + 0x100, 0);
  MmioWrite32 ((UINTN)Bases->AxiSlaveBase + 0x104, 0);
  MmioWrite32 ((UINTN)Bases->AxiSlaveBase + 0x108, 0);

  DEBUG ((DEBUG_INFO, "Root Port %d ATU Config Start \n", PortId));
  MmioWrite32 ((UINTN)Bases->MiscBase + 0x18, 0);

  for (Region = 0; Region < SKY1_PCIE_ATU_REGION_COUNT; Region++) {
    for (Word = 0; Word < SKY1_PCIE_ATU_REGION_WORDS; Word++) {
      Offset = SKY1_PCIE_ATU_BASE_OFFSET + (Region * SKY1_PCIE_ATU_REGION_STRIDE) + (Word * 4);
      MmioWrite32 ((UINTN)Bases->AxiSlaveBase + Offset, mPcieAtuRegions[PortId][Region][Word]);
    }
  }

  DEBUG ((DEBUG_INFO, "============Root Port %d ATU Dump===================== \n", PortId));
  for (Region = 0; Region < SKY1_PCIE_ATU_REGION_COUNT; Region++) {
    DEBUG ((DEBUG_INFO, "NRegion:%d\n", Region));
    for (Word = 0; Word < SKY1_PCIE_ATU_REGION_WORDS; Word++) {
      Offset = SKY1_PCIE_ATU_BASE_OFFSET + (Region * SKY1_PCIE_ATU_REGION_STRIDE) + (Word * 4);
      RegVal = MmioRead32 ((UINTN)Bases->AxiSlaveBase + Offset);
      DEBUG ((DEBUG_INFO, "Base Address:0x%08X Offset:0x%08X Value:0x%08X\n", Bases->AxiSlaveBase, Offset, RegVal));
    }
  }
}

/**
  PcieInitDxe Entry Point.

  @param[in] ImageHandle  Image handle for this driver.
  @param[in] SystemTable  Pointer to the EFI System Table.

  @retval EFI_SUCCESS  PCIe initialization completed.
  @retval Others       A required CIX protocol was not found or ConfigData is NULL.
**/
EFI_STATUS
EFIAPI
PcieInitDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                         Status;
  CIX_CONFIG_PARAMS_MANAGE_PROTOCOL  *ConfigParamsManageProtocol;
  UINT8                              *ConfigBytes;
  UINT32                             Port;
  CONST SKY1_PCIE_PORT_DESC          *Desc;
  CONST SKY1_PCIE_PORT_BASES         *Bases;
  UINT8                              PerstGpio;
  UINT8                              PerstPolarity;
  UINT16                             TimeoutMs;
  UINT32                             Index;
  UINT32                             RegVal;

  PostCode (SKY1_PCIE_POSTCODE_ENTRY);

  Status = gBS->LocateProtocol (&gCixPowerProtocolGuid, NULL, (VOID **)&mPowerProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[%a][%d]locate gPowerProtocolGuid failed.\n", __func__, __LINE__));
    return Status;
  }

  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&mResetProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[%a][%d]locate gResetProtocolGuid failed.\n", __func__, __LINE__));
    return Status;
  }

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&mClockProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[%a][%d]locate gClockProtocolGuid failed.\n", __func__, __LINE__));
    return Status;
  }

  Status = gBS->LocateProtocol (&gCixConfigParamsManageProtocolGuid, NULL, (VOID **)&ConfigParamsManageProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[%a][%d]Could not locate CIX Config Params Manage Protocol\n", __func__, __LINE__));
    return Status;
  }

  if (ConfigParamsManageProtocol->Data == NULL) {
    DEBUG ((DEBUG_ERROR, "[%a]ConfigData is NULL\n", __func__));
    return EFI_OUT_OF_RESOURCES;
  }

  ConfigBytes = (UINT8 *)ConfigParamsManageProtocol->Data;

  PcieHubInit ();

  DEBUG ((DEBUG_INFO, "Pcie Root port init start:\n"));

  for (Port = 0; Port < SKY1_PCIE_PORT_COUNT; Port++) {
    Desc  = &mPciePortDescs[Port];
    Bases = &mPciePortBases[Port];

    DEBUG ((DEBUG_INFO, "Root Port %d: %s\n", Port, (ConfigBytes[CFG_OFF_PCIE_RP_ENABLE + Port] != 0) ? L"Enable" : L"Disable"));

    if (ConfigBytes[CFG_OFF_PCIE_RP_ENABLE + Port] == 0) {
      ConfigBytes[CFG_OFF_PCIE_RP_LINK_UP_STATUS + Port] = 0;
      continue;
    }

    TimeoutMs = ReadUnaligned16 ((CONST UINT16 *)(ConfigBytes + CFG_OFF_PCIE_RP_LINK_UP_TIMEOUT + (Port * sizeof (UINT16))));

    if (Desc->PortId == 0) {
      if (IsIpHarvested (PcieX8) != 0) {
        DEBUG ((DEBUG_INFO, "PCIE X8 controller is Harvested!\n"));
        continue;
      }

      if (mPowerProtocol != NULL) {
        Status = mPowerProtocol->PowerDomainPowerOn (PD_PCIE_CTRL0);
        if (EFI_ERROR (Status)) {
          DEBUG ((DEBUG_ERROR, "PCIE X8 controller power on Status:%r\n", Status));
          continue;
        }
      }
    }

    EnablePortClocks (Desc->PortId);

    DEBUG ((DEBUG_INFO, "Pcie Port %d Reset Sequence Ready to Go...\n", Port));
    DEBUG ((DEBUG_INFO, "PCIe RCSU base address %X\n", Bases->RcsuBase));
    DEBUG ((DEBUG_INFO, "controller base address %X\n", Bases->CtrlBase));
    DEBUG ((DEBUG_INFO, "controller LM base address %X\n", Bases->LmBase));
    DEBUG ((DEBUG_INFO, "controller AXI slave base address %X\n", Bases->AxiSlaveBase));
    DEBUG ((DEBUG_INFO, "PCIe PHY base address %X\n", Bases->PhyBase));

    //
    // Assert PERST# and release controller reset.
    //
    PerstGpio     = ConfigBytes[CFG_OFF_PCIE_RP_PERST_GPIO + Port];
    PerstPolarity = ConfigBytes[CFG_OFF_PCIE_RP_PERST_POLARITY + Port];
    GpioSet (PerstGpio, (IO_INOUT_VALUE_SEL)(PerstPolarity != 0 ? 1 : 0));

    DeassertPortReset (Desc->PortId);

    //
    // RCSU IO config writes.
    //
    DEBUG ((DEBUG_INFO, "IO Config Setting\n"));
    for (Index = 0;
         !((Desc->IoConfigTable[Index].Offset == PCIE_REG_END_MARKER) &&
           (Desc->IoConfigTable[Index].Value == PCIE_REG_END_MARKER));
         Index++)
    {
      DEBUG ((DEBUG_INFO, "Address:%X Value:%X\n", Desc->IoConfigTable[Index].Offset, Desc->IoConfigTable[Index].Value));
      MmioWrite32 ((UINTN)Bases->RcsuBase + Desc->IoConfigTable[Index].Offset, Desc->IoConfigTable[Index].Value);
    }

    //
    // Poll pma_cmn_macro_pwr_en_ack (BIT9, 10 ms).
    //
    DEBUG ((DEBUG_INFO, "Polling pma_cmn_macro_pwr_en_ack status...\n"));
    Status = WaitRegisterBits (
               (UINTN)Bases->RcsuBase + Desc->RcsuPhyStatusReg,
               RCSU_PHY_PMA_CMN_PWR_ACK_BIT,
               RCSU_PHY_PMA_CMN_PWR_ACK_BIT
               );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "Wait for pma_cmn_macro_pwr_en_ack to high Status:%r\n", Status));
      DEBUG ((DEBUG_ERROR, "Pcie Port %d Reset Sequence failed\n", Port));
      continue;
    }

    //
    // Program Cadence PHY register table.
    //
    ProgramPciePhy (Bases, Desc->PortId);

    //
    // Release PHY resets via RCSU RMW OR.
    //
    DEBUG ((DEBUG_INFO, "Program RCSU register to release phy_p**_rst_n and phy_rst_n\n"));
    for (Index = 0;
         !((Desc->PhyResetReleaseTable[Index].Offset == PCIE_REG_END_MARKER) &&
           (Desc->PhyResetReleaseTable[Index].Value == PCIE_REG_END_MARKER));
         Index++)
    {
      RegVal = MmioRead32 ((UINTN)Bases->RcsuBase + Desc->PhyResetReleaseTable[Index].Offset);
      RegVal |= Desc->PhyResetReleaseTable[Index].Value;
      DEBUG ((DEBUG_INFO, "Address:%X Value:%X\n", Desc->PhyResetReleaseTable[Index].Offset, Desc->PhyResetReleaseTable[Index].Value));
      MmioWrite32 ((UINTN)Bases->RcsuBase + Desc->PhyResetReleaseTable[Index].Offset, RegVal);
    }

    //
    // Poll pm_rst_n (BIT18, 10 ms).
    //
    DEBUG ((DEBUG_INFO, "Polling pm_rst_n status...\n"));
    Status = WaitRegisterBits (
               (UINTN)Bases->RcsuBase + Desc->RcsuStatusReg,
               RCSU_PM_RST_N_BIT,
               RCSU_PM_RST_N_BIT
               );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "waitfor pm_rst_n become high status:%r\n", Status));
      DEBUG ((DEBUG_ERROR, "Pcie Port %d Reset Sequence failed\n", Port));
      continue;
    }

    //
    // Program Cadence PCIe core registers.
    //
    DEBUG ((DEBUG_INFO, "Program Pcie core register Start\n"));
    PcieHostRootPortInit (Bases, Desc);
    DEBUG ((DEBUG_INFO, "Program Pcie core register End\n"));

    //
    // Poll ip_reg_init_in == 0 (BIT4, 10 ms).
    //
    DEBUG ((DEBUG_INFO, "Polling ip_reg_init_in status...\n"));
    Status = WaitRegisterBits (
               (UINTN)Bases->RcsuBase + Desc->RcsuStatusReg,
               RCSU_IP_REG_INIT_IN_BIT,
               0
               );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "waitfor ip_reg_init_in progress status:%r\n", Status));
      DEBUG ((DEBUG_ERROR, "Pcie Port %d Reset Sequence failed\n", Port));
      continue;
    }

    DEBUG ((DEBUG_INFO, "Pcie Port %d Reset Sequence Successful!\n", Port));

    //
    // Apply RCSU width/speed straps and Link Capabilities -> Link Control 2 override.
    //
    PcieCapabilityConfigOverride (
      Bases,
      Desc,
      ConfigBytes[CFG_OFF_PCIE_RP_WIDTH + Desc->PortId],
      ConfigBytes[CFG_OFF_PCIE_RP_MAX_SPEED + Desc->PortId]
      );

    //
    // Wait 100 us, deassert PERST#, configure Base4 + LM + enable link training.
    //
    MicroSecondDelay (100);
    GpioSet (PerstGpio, (IO_INOUT_VALUE_SEL)(PerstPolarity != 0 ? 0 : 1));

    MmioWrite32 ((UINTN)Bases->Base4 + 0x18, 0x83E06000);
    MmioWrite32 ((UINTN)Bases->Base4 + 0x1C, 0x00000000);
    MmioOr32 ((UINTN)Bases->LmBase + 0x100C, 0xF80000FFU);

    DEBUG ((DEBUG_INFO, "Program RCSU register to strap link_training_enable\n"));
    MmioOr32 ((UINTN)Bases->RcsuBase + Desc->RcsuStrapReg + 0x04, RCSU_LINK_TRAINING_ENABLE_BIT);

    //
    // Wait for stable L0 link-up and verify via PlatformPcieLib::PcieIsLinkUp.
    //
    Status = WaitLinkUp (Bases, Desc, TimeoutMs);
    if (EFI_ERROR (Status)) {
      RegVal = MmioRead32 ((UINTN)Bases->RcsuBase + Desc->RcsuStatusReg);
      DEBUG ((DEBUG_ERROR, "Root Port %d: Link Up Fail,Ltssm State:%x\n", Port, RegVal));
      ConfigBytes[CFG_OFF_PCIE_RP_LINK_UP_STATUS + Port] = 0;
      continue;
    }

    if (!PcieIsLinkUp ((UINTN)Bases->CtrlBase)) {
      DEBUG ((DEBUG_ERROR, "Root Port %d: Link Up Fail\n", Port));
      ConfigBytes[CFG_OFF_PCIE_RP_LINK_UP_STATUS + Port] = 0;
      continue;
    }

    DEBUG ((DEBUG_INFO, "Root Port %d: Link Up Success\n", Port));
    ConfigBytes[CFG_OFF_PCIE_RP_LINK_UP_STATUS + Port] = 1;

    LogPcieLinkInfo (Port, Bases);
    ProgramPostLinkupAndAtu (Port, Bases, Desc);

    //
    // Optional Base[6] writes when ConfigData[0x6F + Port] == 1.
    //
    if (ConfigBytes[CFG_OFF_PCIE_RP_BASE6_ENABLE + Port] == 1) {
      MmioWrite32 ((UINTN)Bases->Base6 + 0x08, 0x00000111);
      MmioWrite32 ((UINTN)Bases->Base6 + 0x04, 0x0F807A12);
    }

    MmioOr32 ((UINTN)Bases->LmBase + 0x1170, 0x00000009);

    RegVal = MmioRead32 ((UINTN)Bases->CtrlBase + 0x0C4);
    RegVal = (RegVal & ~0x7U) | (UINT32)ConfigBytes[CFG_OFF_PCIE_RP_MAX_PAYLOAD + Desc->PortId];
    MmioWrite32 ((UINTN)Bases->CtrlBase + 0x0C4, RegVal);

    if (MmioRead32 ((UINTN)Bases->AxiSlaveBase + 0x04) != 0) {
      MmioWrite32 ((UINTN)Bases->AxiSlaveBase + 0x04, 0);
    }

    RootportDownstreamConfiguration (Port);

    //
    // ASPM support and control overrides.
    //
    RegVal = MmioRead32 ((UINTN)Bases->CtrlBase + 0x0CC);
    RegVal = (RegVal & 0xFFFFF3FFU) | ((UINT32)ConfigBytes[CFG_OFF_PCIE_RP_ASPM_SUPPORT + Desc->PortId] << 10);
    MmioWrite32 ((UINTN)Bases->CtrlBase + 0x0CC, RegVal);

    RegVal = MmioRead32 ((UINTN)Bases->CtrlBase + 0x0D0);
    RegVal = (RegVal & 0xFFFFFFFCU) | (UINT32)ConfigBytes[CFG_OFF_PCIE_RP_ASPM_CONTROL + Desc->PortId];
    MmioWrite32 ((UINTN)Bases->CtrlBase + 0x0D0, RegVal);
  }

  PostCode (SKY1_PCIE_POSTCODE_EXIT);
  return EFI_SUCCESS;
}
