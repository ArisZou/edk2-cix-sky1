/** @file
  Cadence PCIe Initialization DXE Driver definitions for CIX Sky1 SoC.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef PCIE_INIT_DXE_H_
#define PCIE_INIT_DXE_H_

#include <Uefi.h>
#include <IndustryStandard/Pci.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/GpioLib.h>
#include <Library/HwHarvestLib.h>
#include <Library/IoLib.h>
#include <Library/PciSegmentLib.h>
#include <Library/PlatformPcieLib.h>
#include <Library/PostCodeLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/ClockId.h>
#include <Protocol/ConfigParamsManageProtocol.h>
#include <Protocol/PowerId.h>
#include <Protocol/ResetId.h>

#define SKY1_PCIE_PORT_COUNT              5
#define SKY1_PCIE_ATU_REGION_COUNT        4
#define SKY1_PCIE_ATU_REGION_WORDS        12
#define SKY1_PCIE_ATU_REGION_STRIDE       0x80
#define SKY1_PCIE_ATU_BASE_OFFSET         0x1000

#define SKY1_PCIE_POSTCODE_ENTRY          0xE2C1
#define SKY1_PCIE_POSTCODE_EXIT           0xE300

//
// Byte offsets into CONFIG_PARAMS_DATA_BLOCK (verified against stock PcieInitDxe.efi).
//
#define CFG_OFF_PCIE_RP_ENABLE            0x33  // UINT8[5]  (+0x33..+0x37)
#define CFG_OFF_PCIE_RP_WIDTH             0x38  // UINT8[5]  (+0x38..+0x3C)
#define CFG_OFF_PCIE_RP_MAX_SPEED         0x3D  // UINT8[5]  (+0x3D..+0x41)
#define CFG_OFF_PCIE_RP_ASPM_SUPPORT      0x47  // UINT8[5]  (+0x47..+0x4B)
#define CFG_OFF_PCIE_RP_ASPM_CONTROL      0x4C  // UINT8[5]  (+0x4C..+0x50)
#define CFG_OFF_PCIE_RP_MAX_PAYLOAD       0x51  // UINT8[5]  (+0x51..+0x55)
#define CFG_OFF_PCIE_RP_LINK_UP_STATUS    0x60  // UINT8[5]  (+0x60..+0x64) [OUT]
#define CFG_OFF_PCIE_RP_PERST_GPIO        0x6A  // UINT8[5]  (+0x6A..+0x6E)
#define CFG_OFF_PCIE_RP_BASE6_ENABLE      0x6F  // UINT8[5]  (+0x6F..+0x73)
#define CFG_OFF_PCIE_RP_LINK_UP_TIMEOUT   0x74  // UINT16[5] (+0x74..+0x7D)
#define CFG_OFF_PCIE_RP_PERST_POLARITY    0x7E  // UINT8[5]  (+0x7E..+0x82)

//
// RCSU / Controller / LM / Misc / AXI Slave register offsets and bits.
//
#define RCSU_PHY_PMA_CMN_PWR_ACK_BIT      BIT9
#define RCSU_PM_RST_N_BIT                 BIT18
#define RCSU_IP_REG_INIT_IN_BIT           BIT4
#define RCSU_LINK_TRAINING_ENABLE_BIT     BIT0
#define RCSU_LTSSM_STATE_SHIFT            10
#define RCSU_LTSSM_STATE_MASK             0x3F

#define PCIE_POLL_TIMEOUT_ITERATIONS      2000  // 2000 * 5 us = 10 ms
#define PCIE_POLL_INTERVAL_US             5

#define PCIE_LINK_UP_CONSECUTIVE_SAMPLES  10
#define PCIE_LTSSM_L0                     0x10
#define PCIE_LTSSM_RX_L0S_ENTRY           0x11
#define PCIE_LTSSM_RX_L0S_FTS             0x13

#define PCIE_CLK_DUMP_BASE                0x06576000
#define PCIE_CLK_DUMP_COUNT               7     // 0x00..0x18
#define PCIE_PHY_CLK_DUMP_BASE            0x06576100
#define PCIE_PHY_CLK_DUMP_COUNT           31    // 0x00..0x78

#define PCIE_REG_END_MARKER               0xFFFFFFFF

//
// Port type classification returned by GetPciePortType().
//
#define PCIE_PORT_TYPE_INVALID            0
#define PCIE_PORT_TYPE_ENDPOINT           1
#define PCIE_PORT_TYPE_UPSTREAM_SWITCH    2
#define PCIE_PORT_TYPE_ROOT_OR_DOWNSTREAM 3

#define PCIE_MAX_BRIDGE_LIST_ENTRIES      50

#pragma pack(push, 1)

typedef struct {
  UINT32    Offset;
  UINT32    Value;
} PCIE_REG_PAIR;

typedef struct {
  UINT32    RegIdx;
  UINT32    Value;
} PCIE_PHY_REG_ENTRY;

typedef struct {
  UINT8                  PortId;
  UINT32                 DefaultWidthEnum;
  UINT32                 DefaultMaxSpeed;
  UINT32                 LmReg1420;
  UINT32                 AxiReg0Lo;
  UINT32                 AxiReg0Hi;
  UINT32                 LmReg1418;
  UINT32                 RcsuStrapReg;
  UINT32                 RcsuPhyCtrlReg;
  UINT32                 RcsuStatusReg;
  UINT32                 RcsuPhyStatusReg;
  UINT32                 AtuShift;
  CONST PCIE_REG_PAIR    *IoConfigTable;
  CONST PCIE_REG_PAIR    *PhyResetReleaseTable;
} SKY1_PCIE_PORT_DESC;

typedef struct {
  UINT32    CtrlBase;       // [0]  +0x00
  UINT32    LmBase;         // [1]  +0x04
  UINT32    MiscBase;       // [2]  +0x08
  UINT32    AxiSlaveBase;   // [3]  +0x0C
  UINT32    Base4;          // [4]  +0x10
  UINT32    Base5;          // [5]  +0x14
  UINT32    Base6;          // [6]  +0x18
  UINT32    Base7;          // [7]  +0x1C
  UINT32    PhyBase;        // [8]  +0x20
  UINT32    Base9;          // [9]  +0x24
  UINT32    RcsuBase;       // [10] +0x28
} SKY1_PCIE_PORT_BASES;

#pragma pack(pop)

//
// Packed PCIe device address used by PcieInitLib:
//   [7:0]   Segment
//   [15:8]  Bus
//   [20:16] Device (0..31)
//   [23:21] Function (0..7)
//   [31:24] PCIe Capability Pointer
//
typedef struct {
  UINT32    Count;
  UINT32    Bridge[PCIE_MAX_BRIDGE_LIST_ENTRIES];
} PCIE_BRIDGE_LIST;

UINT64
PackToPciSegAddr (
  IN UINT32  PackedAddr
  );

UINT8
GetPciePortType (
  IN UINT32  PackedAddr
  );

UINT8
FindCapId (
  IN UINT64  SegAddr,
  IN UINT8   CapId
  );

BOOLEAN
HasChildBus (
  IN  UINT32  PackedAddr,
  OUT UINT32  *ChildPack
  );

BOOLEAN
IsPcieDevice (
  IN     UINT8   ParentPortType,
  IN OUT UINT32  *ChildPack
  );

UINT8
RecursiveBusAssignment (
  IN     UINT32            PackedAddr,
  IN     UINT8             NextBus,
  IN     UINT8             BusLimit,
  IN OUT PCIE_BRIDGE_LIST  *BridgeList
  );

UINT8
RecursiveMpsCheck (
  IN UINT32  PackedAddr
  );

VOID
PcieRecursiveMpsConfiguration (
  IN UINT32  PackedAddr,
  IN UINT8   TargetMps
  );

VOID
RootportDownstreamConfiguration (
  IN UINT32  PortIndex
  );

#endif // PCIE_INIT_DXE_H_
