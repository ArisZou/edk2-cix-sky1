/** @file
  PCIe Initialization DXE Driver for CIX Sky1 SoC.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/PciSegmentLib.h>
#include <Library/PostCodeLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <IndustryStandard/Pci.h>
#include <Protocol/ResetId.h>
#include <Protocol/ClockId.h>
#include <Protocol/PowerId.h>

#define MAX_PCIE_ROOT_PORTS           5

#define CIX_SKY1_HARVEST_REG          0x16000508
#define HARVEST_PCIE_DISABLED_BIT     BIT23

#define DWC_PCIE_LINK_STATUS_REG      0x1420
#define DWC_PCIE_LINK_UP_BIT          BIT0

typedef struct {
  UINT32   PortIndex;
  BOOLEAN  Enabled;
  UINT8    Lanes;
  UINT8    Gen;
  UINT32   ResetId;
  UINT32   AxiClkId;
  UINT32   ApbClkId;
  UINT32   PhyApbClkId;
  UINT32   RefClkId;
  UINT32   PhyRefClkId;
  UINT8    BusBase;
  UINT8    BusLimit;
  UINT64   DbiBase;
} SKY1_PCIE_CONTROLLER_INFO;

/*
 * Sky1 maps all 5 Root Bridges onto a single ECAM window (0x20000000) with
 * disjoint bus ranges matching PlatformPcieLib (mPcieResourceAppeture).
 */
STATIC SKY1_PCIE_CONTROLLER_INFO mPciePorts[MAX_PCIE_ROOT_PORTS] = {
  {
    0, FALSE, 4, 3, PCIE0_RESET_N,
    CLK_TREE_PCIE_CTRL0_CLK, CLK_TREE_PCIE_X8CTRL_APB, CLK_TREE_PCIE_X8_PHY_APB,
    CLK_TREE_PCIE_REF_B0, CLK_TREE_PCIE_REF_PHY_X8,
    0xC0, 0xFF, 0x20000000
  },
  {
    1, FALSE, 2, 3, PCIE1_RESET_N,
    CLK_TREE_PCIE_CTRL1_CLK, CLK_TREE_PCIE_X4CTRL_APB, CLK_TREE_PCIE_X4_PHY_APB,
    CLK_TREE_PCIE_REF_B1, CLK_TREE_PCIE_REF_PHY_X4,
    0x90, 0xAF, 0x20100000
  },
  {
    2, FALSE, 1, 3, PCIE2_RESET_N,
    CLK_TREE_PCIE_CTRL2_CLK, CLK_TREE_PCIE_X2CTRL_APB, CLK_TREE_PCIE_X211_PHY_APB,
    CLK_TREE_PCIE_REF_B2, CLK_TREE_PCIE_REF_PHY_X211,
    0x60, 0x7F, 0x20200000
  },
  {
    3, FALSE, 1, 3, PCIE3_RESET_N,
    CLK_TREE_PCIE_CTRL3_CLK, CLK_TREE_PCIE_X1_0CTRL_APB, CLK_TREE_PCIE_X211_PHY_APB,
    CLK_TREE_PCIE_REF_B3, CLK_TREE_PCIE_REF_PHY_X211,
    0x30, 0x4F, 0x20300000
  },
  {
    4, FALSE, 1, 3, PCIE4_RESET_N,
    CLK_TREE_PCIE_CTRL4_CLK, CLK_TREE_PCIE_X1_1CTRL_APB, CLK_TREE_PCIE_X211_PHY_APB,
    CLK_TREE_PCIE_REF_B4, CLK_TREE_PCIE_REF_PHY_X211,
    0x00, 0x1F, 0x20400000
  },
};

STATIC CIX_RESET_PROTOCOL  *mResetProtocol = NULL;
STATIC CIX_CLOCK_PROTOCOL  *mClockProtocol = NULL;
STATIC CIX_POWER_PROTOCOL  *mPowerProtocol = NULL;

/**
  Check if PCIe controller is disabled by SoC Harvester fuses.
**/
STATIC
BOOLEAN
IsPcieHarvested (
  VOID
  )
{
  UINT32 Value;

  Value = MmioRead32 (CIX_SKY1_HARVEST_REG);
  DEBUG ((DEBUG_INFO, "[harvest]: 0x%08x\n", Value));
  return ((Value & HARVEST_PCIE_DISABLED_BIT) != 0);
}

/**
  Check link status of controller DBI base.
**/
STATIC
BOOLEAN
IsLinkUp (
  IN UINT64 DbiBase
  )
{
  UINT32 Status;

  Status = MmioRead32 (DbiBase + DWC_PCIE_LINK_STATUS_REG);
  return ((Status & DWC_PCIE_LINK_UP_BIT) != 0);
}

/**
  Find PCIe Capability offset in configuration space.
**/
STATIC
UINT8
FindPcieCapability (
  IN UINT64 Address
  )
{
  UINT8   CapabilityOffset;
  UINT8   CapId;
  UINT16  Status;

  Status = PciSegmentRead16 (Address + PCI_PRIMARY_STATUS_OFFSET);
  if ((Status & EFI_PCI_STATUS_CAPABILITY) == 0) {
    return 0;
  }

  CapabilityOffset = PciSegmentRead8 (Address + PCI_CAPBILITY_POINTER_OFFSET) & 0xFC;

  while (CapabilityOffset != 0 && CapabilityOffset != 0xFF) {
    CapId = PciSegmentRead8 (Address + CapabilityOffset);
    if (CapId == EFI_PCI_CAPABILITY_ID_PCIEXP) {
      return CapabilityOffset;
    }
    CapabilityOffset = PciSegmentRead8 (Address + CapabilityOffset + 1) & 0xFC;
  }

  return 0;
}

/**
  Determine device header type: 1 for Bridge/Root Port, 2 for CardBus, 0 for Endpoint.
**/
STATIC
UINT8
GetPciHeaderType (
  IN UINT64 Address
  )
{
  UINT8 HeaderType;

  HeaderType = PciSegmentRead8 (Address + PCI_HEADER_TYPE_OFFSET);
  return (HeaderType & HEADER_LAYOUT_CODE);
}

/**
  Scan for next function/device on bus.
**/
STATIC
BOOLEAN
FindNextPcieDevice (
  IN     UINT8   HeaderType,
  IN OUT UINT32  *PciAddressPack
  )
{
  UINT8    Bus;
  UINT8    Device;
  UINT8    Function;
  UINT16   VendorId;
  UINT8    CapOffset;
  UINT64   Address;
  BOOLEAN  Advance;

  Bus      = (UINT8)((*PciAddressPack >> 8) & 0xFF);
  Device   = (UINT8)((*PciAddressPack >> 16) & 0x1F);
  Function = (UINT8)((*PciAddressPack >> 21) & 0x07);
  Advance  = ((*PciAddressPack >> 24) != 0);

  while (TRUE) {
    if (Advance) {
      Function++;
      if (Function >= 8) {
        Function = 0;
        Device++;
        if (Device >= 32) {
          return FALSE;
        }
      }
    }
    Advance = TRUE;

    if (HeaderType == 1) {
      // Bridge/Root Port: only examine device 0
      if (Device > 0 || Function > 0) {
        return FALSE;
      }
    }

    Address = PCI_SEGMENT_LIB_ADDRESS (0, Bus, Device, Function, 0);
    VendorId = PciSegmentRead16 (Address + PCI_VENDOR_ID_OFFSET);
    if (VendorId == 0xFFFF || VendorId == 0x0000) {
      if (Function == 0) {
        // Multi-function not present, skip to next device
        Function = 7;
      }
      continue;
    }

    CapOffset = FindPcieCapability (Address);
    if (CapOffset != 0) {
      *PciAddressPack = (CapOffset << 24) | (Function << 21) | (Device << 16) | (Bus << 8);
      return TRUE;
    }
  }
}

/**
  Check recursively for downstream bus presence.
**/
STATIC
BOOLEAN
HasChildBus (
  IN  UINT64 Address,
  OUT UINT32 *ChildAddressPack
  )
{
  UINT8   HeaderType;
  UINT32  SecondaryBus;

  HeaderType = PciSegmentRead8 (Address + PCI_CLASSCODE_OFFSET + 2);
  if (HeaderType == PCI_CLASS_BRIDGE) {
    SecondaryBus = PciSegmentRead32 (Address + PCI_BRIDGE_PRIMARY_BUS_REGISTER_OFFSET);
    *ChildAddressPack = (SecondaryBus & 0x0000FF00);
    if (((SecondaryBus >> 8) & 0xFF) != 0) {
      return TRUE;
    }
  }
  return FALSE;
}

/**
  Recursively traverse PCIe hierarchy to discover the minimum supported MPS (Max Payload Size).
**/
STATIC
UINT16
RecursiveMpsCheck (
  IN UINT64 Address
  )
{
  UINT8   CapOffset;
  UINT16  DevCap;
  UINT16  MinMps;
  UINT32  ChildPack;
  UINT8   HdrType;

  CapOffset = (UINT8)(Address >> 24);
  if (CapOffset == 0) {
    CapOffset = FindPcieCapability (Address);
  }
  if (CapOffset == 0) {
    return 0;
  }

  DevCap = PciSegmentRead16 (Address + CapOffset + 0x04);
  MinMps = DevCap & 0x07;

  if (MinMps != 0 && HasChildBus (Address, &ChildPack)) {
    HdrType = GetPciHeaderType (Address);
    while (FindNextPcieDevice (HdrType, &ChildPack)) {
      UINT16 ChildMps = RecursiveMpsCheck (PCI_SEGMENT_LIB_ADDRESS (0,
                                            (ChildPack >> 8) & 0xFF,
                                            (ChildPack >> 16) & 0x1F,
                                            (ChildPack >> 21) & 0x07,
                                            0) | ((UINT64)(ChildPack >> 24) << 24));
      if (ChildMps < MinMps) {
        MinMps = ChildMps;
      }
    }
  }

  return MinMps;
}

/**
  Recursively configure Max Payload Size (MPS) across the PCIe hierarchy.
**/
STATIC
VOID
PcieRecursiveMpsConfiguration (
  IN UINT64 Address,
  IN UINT16 TargetMps
  )
{
  UINT32  ChildPack;
  UINT8   HdrType;
  UINT8   CapOffset;
  UINT16  DevCtl;

  if (HasChildBus (Address, &ChildPack)) {
    HdrType = GetPciHeaderType (Address);
    while (FindNextPcieDevice (HdrType, &ChildPack)) {
      PcieRecursiveMpsConfiguration (PCI_SEGMENT_LIB_ADDRESS (0,
                                      (ChildPack >> 8) & 0xFF,
                                      (ChildPack >> 16) & 0x1F,
                                      (ChildPack >> 21) & 0x07,
                                      0) | ((UINT64)(ChildPack >> 24) << 24),
                                      TargetMps);
    }
  }

  CapOffset = (UINT8)(Address >> 24);
  if (CapOffset == 0) {
    CapOffset = FindPcieCapability (Address);
  }

  if (CapOffset != 0) {
    DevCtl = PciSegmentRead16 (Address + CapOffset + 0x08);
    DevCtl &= ~0x00E0;
    DevCtl |= ((TargetMps & 0x07) << 5);
    PciSegmentWrite16 (Address + CapOffset + 0x08, DevCtl);
  }
}

/**
  Recursively assigns bus numbers across switches and downstream ports.
**/
STATIC
UINT8
RecursiveBusAssignment (
  IN UINT64 Address,
  IN UINT8  CurrentBus,
  IN UINT8  SubordinateBusLimit
  )
{
  UINT8   HeaderType;
  UINT32  BusConfig;
  UINT8   PrimaryBus;
  UINT8   SecondaryBus;
  UINT8   SubordinateBus;
  UINT32  ChildPack;

  PrimaryBus = (UINT8)((Address >> 8) & 0xFF);
  HeaderType = GetPciHeaderType (Address);

  if (PrimaryBus < SubordinateBusLimit && HeaderType == HEADER_TYPE_PCI_TO_PCI_BRIDGE) {
    BusConfig = PciSegmentRead32 (Address + PCI_BRIDGE_PRIMARY_BUS_REGISTER_OFFSET);
    SecondaryBus = (UINT8)((BusConfig >> 8) & 0xFF);

    if (SecondaryBus == 0) {
      SecondaryBus   = CurrentBus;
      SubordinateBus = SubordinateBusLimit;
      BusConfig = PrimaryBus | (SecondaryBus << 8) | (SubordinateBus << 16);
      PciSegmentWrite32 (Address + PCI_BRIDGE_PRIMARY_BUS_REGISTER_OFFSET, BusConfig);

      ChildPack = (SecondaryBus << 8);
      while (FindNextPcieDevice (HeaderType, &ChildPack)) {
        SecondaryBus = RecursiveBusAssignment (
                         PCI_SEGMENT_LIB_ADDRESS (0, (ChildPack >> 8) & 0xFF, (ChildPack >> 16) & 0x1F, (ChildPack >> 21) & 0x07, 0),
                         SecondaryBus + 1,
                         SubordinateBusLimit
                         );
      }

      BusConfig = (BusConfig & 0xFF00FFFF) | (SecondaryBus << 16);
      PciSegmentWrite32 (Address + PCI_BRIDGE_PRIMARY_BUS_REGISTER_OFFSET, BusConfig);
      return SecondaryBus;
    }
  }

  return CurrentBus;
}

/**
  Initialize a single Sky1 PCIe Root Port.
**/
STATIC
EFI_STATUS
InitializePciePort (
  IN SKY1_PCIE_CONTROLLER_INFO *PortInfo
  )
{
  EFI_STATUS  Status;
  UINT64      RootPortAddress;
  UINT16      MaxPayloadSize;
  UINT32      Timeout;

  DEBUG ((DEBUG_INFO, "PcieInitDxe: Initializing Port %d (Lanes: %d, Gen: %d, Bus 0x%02x..0x%02x)\n",
    PortInfo->PortIndex, PortInfo->Lanes, PortInfo->Gen, PortInfo->BusBase, PortInfo->BusLimit));

  // 1. Enable PCIe controller & PHY clocks before any DBI MMIO access
  if (mClockProtocol != NULL) {
    mClockProtocol->ClockEnable (PortInfo->AxiClkId);
    mClockProtocol->ClockEnable (PortInfo->ApbClkId);
    mClockProtocol->ClockEnable (PortInfo->PhyApbClkId);
    mClockProtocol->ClockEnable (PortInfo->RefClkId);
    mClockProtocol->ClockEnable (PortInfo->PhyRefClkId);
  }

  // 2. Deassert Reset via CIX_RESET_PROTOCOL
  if (mResetProtocol != NULL) {
    Status = mResetProtocol->ResetDeassert (PortInfo->ResetId);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "PcieInitDxe: Failed to deassert reset for port %d\n", PortInfo->PortIndex));
      return Status;
    }
  }

  // 3. Wait for Link Training (LTSSM)
  Timeout = 100;
  while (!IsLinkUp (PortInfo->DbiBase) && Timeout > 0) {
    MicroSecondDelay (1000);
    Timeout--;
  }

  if (Timeout == 0) {
    DEBUG ((DEBUG_WARN, "PcieInitDxe: Port %d Link Down (No device connected)\n", PortInfo->PortIndex));
    return EFI_NOT_READY;
  }

  DEBUG ((DEBUG_INFO, "PcieInitDxe: Port %d Link Up!\n", PortInfo->PortIndex));

  // 4. Configure ECAM Root Bridge Bus Hierarchy within its disjoint bus range
  RootPortAddress = PCI_SEGMENT_LIB_ADDRESS (0, PortInfo->BusBase, 0, 0, 0);

  RecursiveBusAssignment (RootPortAddress, (UINT8)(PortInfo->BusBase + 1), PortInfo->BusLimit);

  // 5. Negotiate and Balance MPS across Root Port & Connected Devices
  MaxPayloadSize = RecursiveMpsCheck (RootPortAddress);
  DEBUG ((DEBUG_INFO, "PcieInitDxe: Port %d Negotiated MPS = %d\n", PortInfo->PortIndex, MaxPayloadSize));
  PcieRecursiveMpsConfiguration (RootPortAddress, MaxPayloadSize);

  return EFI_SUCCESS;
}

/**
  PcieInitDxe Entry Point.
**/
EFI_STATUS
EFIAPI
PcieInitDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS Status;
  UINTN      Index;

  PostCode (0x05030F00);
  DEBUG ((DEBUG_INFO, "PcieInitDxe: Entry\n"));

  if (IsPcieHarvested ()) {
    DEBUG ((DEBUG_WARN, "PcieInitDxe: PCIe is fused off by SoC harvest registers.\n"));
    return EFI_UNSUPPORTED;
  }

  // Locate Power Protocol
  Status = gBS->LocateProtocol (&gCixPowerProtocolGuid, NULL, (VOID **)&mPowerProtocol);
  if (!EFI_ERROR (Status) && mPowerProtocol != NULL) {
    mPowerProtocol->PowerDomainPowerOn (PD_PCIE_CTRL0);
    mPowerProtocol->PowerDomainPowerOn (PD_PCIEHUB);
  }

  // Locate Reset and Clock Protocols
  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&mResetProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "PcieInitDxe: Failed to locate ResetProtocol (%r)\n", Status));
    return Status;
  }

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&mClockProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "PcieInitDxe: Failed to locate ClockProtocol (%r)\n", Status));
    return Status;
  }

  // Enable PCIe NI700 fabric clock and deassert NI700/RCSU resets before port access
  mClockProtocol->ClockEnable (CLK_TREE_PCIE_NI700_CLK);
  mResetProtocol->ResetDeassert (PCIE_NI700_RESET_N);
  mResetProtocol->ResetDeassert (NI700_PCIE_RCSU_RESET_N);
  mResetProtocol->ResetDeassert (PCIE_X8_RCSU_RESET_N);
  mResetProtocol->ResetDeassert (PCIE_X421_RCSU_RESET_N);

  // Read Port Configurations from PCDs: LaneNum and SpeedGen are UINT8
  mPciePorts[0].Enabled = PcdGetBool (PcdPcieRootPort0Enable);
  mPciePorts[0].Lanes   = PcdGet8 (PcdPcieRootPort0LaneNum);
  mPciePorts[0].Gen     = PcdGet8 (PcdPcieRootPort0SpeedGen);

  mPciePorts[1].Enabled = PcdGetBool (PcdPcieRootPort1Enable);
  mPciePorts[1].Lanes   = PcdGet8 (PcdPcieRootPort1LaneNum);
  mPciePorts[1].Gen     = PcdGet8 (PcdPcieRootPort1SpeedGen);

  mPciePorts[2].Enabled = PcdGetBool (PcdPcieRootPort2Enable);
  mPciePorts[2].Lanes   = PcdGet8 (PcdPcieRootPort2LaneNum);
  mPciePorts[2].Gen     = PcdGet8 (PcdPcieRootPort2SpeedGen);

  mPciePorts[3].Enabled = PcdGetBool (PcdPcieRootPort3Enable);
  mPciePorts[3].Lanes   = PcdGet8 (PcdPcieRootPort3LaneNum);
  mPciePorts[3].Gen     = PcdGet8 (PcdPcieRootPort3SpeedGen);

  mPciePorts[4].Enabled = PcdGetBool (PcdPcieRootPort4Enable);
  mPciePorts[4].Lanes   = PcdGet8 (PcdPcieRootPort4LaneNum);
  mPciePorts[4].Gen     = PcdGet8 (PcdPcieRootPort4SpeedGen);

  // Initialize Enabled PCIe Ports
  for (Index = 0; Index < MAX_PCIE_ROOT_PORTS; Index++) {
    if (mPciePorts[Index].Enabled) {
      InitializePciePort (&mPciePorts[Index]);
    }
  }

  DEBUG ((DEBUG_INFO, "PcieInitDxe: Initialization Complete\n"));
  return EFI_SUCCESS;
}
