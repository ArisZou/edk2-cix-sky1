/** @file
  PCIe downstream bus enumeration and MPS configuration helpers for CIX Sky1 SoC.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "PcieInitDxe.h"

/**
  Convert a packed PCIe address into a PciSegmentLib address.

  PackedAddr layout:
    [7:0]   Segment
    [15:8]  Bus
    [20:16] Device
    [23:21] Function
    [31:24] PCIe Capability Offset (ignored here)

  @param[in] PackedAddr  Packed PCIe BDF/Segment/Cap address.

  @return PciSegmentLib address for register offset 0.
**/
UINT64
PackToPciSegAddr (
  IN UINT32  PackedAddr
  )
{
  UINT16  Segment;
  UINT8   Bus;
  UINT8   Device;
  UINT8   Function;

  Segment  = (UINT16)(PackedAddr & 0xFF);
  Bus      = (UINT8)((PackedAddr >> 8) & 0xFF);
  Device   = (UINT8)((PackedAddr >> 16) & 0x1F);
  Function = (UINT8)((PackedAddr >> 21) & 0x07);

  return PCI_SEGMENT_LIB_ADDRESS (Segment, Bus, Device, Function, 0);
}

/**
  Classify a PCIe device's port type using PCIe Capabilities Register [7:4].

  @param[in] PackedAddr  Packed PCIe address with CapPtr in bits [31:24].

  @retval PCIE_PORT_TYPE_INVALID            No PCIe capability pointer.
  @retval PCIE_PORT_TYPE_ENDPOINT           Endpoint or other non-bridge port.
  @retval PCIE_PORT_TYPE_UPSTREAM_SWITCH    Switch Upstream Port (Device/Port Type 5).
  @retval PCIE_PORT_TYPE_ROOT_OR_DOWNSTREAM Root Port (4) or Switch Downstream Port (6).
**/
UINT8
GetPciePortType (
  IN UINT32  PackedAddr
  )
{
  UINT8   CapPtr;
  UINT16  PcieCapReg;
  UINT8   DevicePortType;

  CapPtr = (UINT8)((PackedAddr >> 24) & 0xFF);
  if (CapPtr == 0) {
    return PCIE_PORT_TYPE_INVALID;
  }

  PcieCapReg     = PciSegmentRead16 (PackToPciSegAddr (PackedAddr) + CapPtr + 0x02);
  DevicePortType = (UINT8)((PcieCapReg >> 4) & 0x0F);

  if (DevicePortType == 0x05) {
    return PCIE_PORT_TYPE_UPSTREAM_SWITCH;
  }

  if ((DevicePortType == 0x04) || (DevicePortType == 0x06)) {
    return PCIE_PORT_TYPE_ROOT_OR_DOWNSTREAM;
  }

  return PCIE_PORT_TYPE_ENDPOINT;
}

/**
  Find a PCI capability by ID in standard configuration space.

  Handles CardBus bridges (HeaderType 2 -> capability pointer at 0x14) as well
  as Type 0/1 headers (capability pointer at 0x34), and validates CapPtr >= 0x40.

  @param[in] SegAddr  PciSegmentLib address at register offset 0.
  @param[in] CapId    Capability ID to locate (e.g. EFI_PCI_CAPABILITY_ID_PCIEXP).

  @return Capability offset in configuration space, or 0 if not found.
**/
UINT8
FindCapId (
  IN UINT64  SegAddr,
  IN UINT8   CapId
  )
{
  UINT8   Status;
  UINT8   HeaderType;
  UINT8   CapPtrOffset;
  UINT8   CapPtr;
  UINT16  CapHeader;
  UINT8   CurrentId;

  Status = PciSegmentRead8 (SegAddr + PCI_PRIMARY_STATUS_OFFSET);
  if ((Status & EFI_PCI_STATUS_CAPABILITY) == 0) {
    return 0;
  }

  HeaderType   = PciSegmentRead8 (SegAddr + PCI_HEADER_TYPE_OFFSET) & HEADER_LAYOUT_CODE;
  CapPtrOffset = (HeaderType == HEADER_TYPE_CARDBUS_BRIDGE) ? 0x14 : PCI_CAPBILITY_POINTER_OFFSET;
  CapPtr       = PciSegmentRead8 (SegAddr + CapPtrOffset) & 0xFC;

  while (CapPtr != 0) {
    CapHeader = PciSegmentRead16 (SegAddr + CapPtr);
    CurrentId = (UINT8)(CapHeader & 0xFF);
    if (CurrentId == 0xFF) {
      return 0;
    }

    if (CurrentId == CapId) {
      if (CapPtr < 0x40) {
        ASSERT (FALSE);
        return 0;
      }

      DEBUG ((DEBUG_INFO, "CapId %x,%x->%02x\n", (UINT32)(SegAddr >> 12), CurrentId, CapPtr));
      return CapPtr;
    }

    CapPtr = (UINT8)((CapHeader >> 8) & 0xFF);
  }

  return 0;
}

/**
  Check if a PCIe device is a bridge with an assigned secondary bus.

  @param[in]  PackedAddr  Packed PCIe address of the parent device.
  @param[out] ChildPack   Initialized child packed address (Segment, SecondaryBus, Dev/Func = 0xFF).

  @retval TRUE   Device is a bridge with SecondaryBus != 0.
  @retval FALSE  Not a bridge or SecondaryBus == 0.
**/
BOOLEAN
HasChildBus (
  IN  UINT32  PackedAddr,
  OUT UINT32  *ChildPack
  )
{
  UINT64  SegAddr;
  UINT8   BaseClass;
  UINT32  BusReg;
  UINT8   SecondaryBus;
  UINT8   Bus;
  UINT8   Device;
  UINT8   Function;

  Bus      = (UINT8)((PackedAddr >> 8) & 0xFF);
  Device   = (UINT8)((PackedAddr >> 16) & 0x1F);
  Function = (UINT8)((PackedAddr >> 21) & 0x07);

  *ChildPack = (*ChildPack & 0xFF00FF00U) | (PackedAddr & 0xFFU) | 0x00FF0000U;

  SegAddr   = PackToPciSegAddr (PackedAddr);
  BaseClass = PciSegmentRead8 (SegAddr + PCI_CLASSCODE_OFFSET + 2);
  if (BaseClass != PCI_CLASS_BRIDGE) {
    DEBUG ((DEBUG_INFO, "HasChildBus%02x:%02x:%02x: no\n", Bus, Device, Function));
    return FALSE;
  }

  BusReg       = PciSegmentRead32 (SegAddr + PCI_BRIDGE_PRIMARY_BUS_REGISTER_OFFSET);
  SecondaryBus = (UINT8)((BusReg >> 8) & 0xFF);
  *ChildPack   = (*ChildPack & 0xFFFF00FFU) | ((UINT32)SecondaryBus << 8);

  if (SecondaryBus == 0) {
    DEBUG ((DEBUG_INFO, "HasChildBus%02x:%02x:%02x: no\n", Bus, Device, Function));
    return FALSE;
  }

  DEBUG ((DEBUG_INFO, "HasChildBus%02x:%02x:%02x: yes, %x\n", Bus, Device, Function, SecondaryBus));
  return TRUE;
}

/**
  Iterate to the next PCIe-capable device/function on a child bus.

  For Switch Upstream Ports (ParentPortType == PCIE_PORT_TYPE_UPSTREAM_SWITCH),
  scans Devices 0..31. For Root Ports and Switch Downstream Ports, scans Device 0
  only while still enumerating all functions (0..7) on multi-function endpoints.

  @param[in]     ParentPortType  Port type of the parent bridge from GetPciePortType().
  @param[in,out] ChildPack       Packed child address cursor; byte 2 starts at 0xFF.

  @retval TRUE   A PCIe device was found; ChildPack is updated including CapPtr.
  @retval FALSE  No more PCIe devices on this bus.
**/
BOOLEAN
IsPcieDevice (
  IN     UINT8   ParentPortType,
  IN OUT UINT32  *ChildPack
  )
{
  UINT8   MaxDevice;
  UINT8   Segment;
  UINT8   Bus;
  UINT8   DevFunc;
  UINT8   Device;
  UINT8   Function;
  UINT8   HeaderType;
  UINT64  Func0Addr;
  UINT64  SegAddr;
  UINT16  VendorId;
  UINT8   CapPtr;

  MaxDevice = (ParentPortType == PCIE_PORT_TYPE_UPSTREAM_SWITCH) ? 31 : 0;

  while (TRUE) {
    if (ParentPortType == PCIE_PORT_TYPE_ENDPOINT) {
      return FALSE;
    }

    Segment = (UINT8)(*ChildPack & 0xFF);
    Bus     = (UINT8)((*ChildPack >> 8) & 0xFF);
    DevFunc = (UINT8)((*ChildPack >> 16) & 0xFF);

    if (DevFunc == 0xFF) {
      DevFunc = 0x00;
    } else {
      Device   = DevFunc & 0x1F;
      Function = (DevFunc >> 5) & 0x07;

      if (Function == 0x07) {
        if (Device == MaxDevice) {
          *ChildPack = (*ChildPack & 0xFF00FFFFU) | 0x00FF0000U;
          return FALSE;
        }

        DevFunc = (UINT8)((Device + 1) & 0x1F);
      } else if (Function == 0x00) {
        Func0Addr  = PCI_SEGMENT_LIB_ADDRESS (Segment, Bus, Device, 0, 0);
        HeaderType = PciSegmentRead8 (Func0Addr + PCI_HEADER_TYPE_OFFSET);
        if ((HeaderType == 0xFF) || ((HeaderType & HEADER_TYPE_MULTI_FUNCTION) == 0)) {
          if (Device == MaxDevice) {
            *ChildPack = (*ChildPack & 0xFF00FFFFU) | 0x00FF0000U;
            return FALSE;
          }

          DevFunc = (UINT8)((Device + 1) & 0x1F);
        } else {
          DevFunc = (UINT8)(DevFunc + 0x20);
        }
      } else {
        DevFunc = (UINT8)(DevFunc + 0x20);
      }
    }

    *ChildPack = (*ChildPack & 0xFF00FFFFU) | ((UINT32)DevFunc << 16);

    SegAddr  = PackToPciSegAddr (*ChildPack);
    VendorId = PciSegmentRead16 (SegAddr + PCI_VENDOR_ID_OFFSET);
    if (VendorId == 0xFFFF) {
      continue;
    }

    CapPtr = FindCapId (SegAddr, EFI_PCI_CAPABILITY_ID_PCIEXP);
    if (CapPtr == 0) {
      DEBUG ((
        DEBUG_INFO,
        "IsPcieDevice %02x:%02x:%02x - legacy\n",
        Bus,
        DevFunc & 0x1F,
        (DevFunc >> 5) & 0x07
        ));
      continue;
    }

    *ChildPack = (*ChildPack & 0x00FFFFFFU) | ((UINT32)CapPtr << 24);
    DEBUG ((
      DEBUG_INFO,
      "IsPcieDevice %02x:%02x:%02x - yes\n",
      Bus,
      DevFunc & 0x1F,
      (DevFunc >> 5) & 0x07
      ));
    return TRUE;
  }
}

/**
  Recursively assign PCI bus numbers across Root Ports and downstream switches.

  Supports both pre-assigned bridges (P path) and newly-assigned bridges (E/L path),
  recording newly-assigned bridges in BridgeList (up to 50 entries).

  @param[in]     PackedAddr  Packed PCIe address of the current device.
  @param[in]     NextBus     Next available bus number to assign.
  @param[in]     BusLimit    Maximum bus number allowed in this hierarchy.
  @param[in,out] BridgeList  List of bridges assigned during this traversal.

  @return Highest bus number used under PackedAddr.
**/
UINT8
RecursiveBusAssignment (
  IN     UINT32            PackedAddr,
  IN     UINT8             NextBus,
  IN     UINT8             BusLimit,
  IN OUT PCIE_BRIDGE_LIST  *BridgeList
  )
{
  UINT64  SegAddr;
  UINT8   PortType;
  UINT8   PrimaryBus;
  UINT8   Device;
  UINT8   Function;
  UINT32  BusReg;
  UINT8   SecondaryBus;
  UINT8   SubordinateBus;
  UINT8   ChildNextBus;
  UINT8   MaxBus;
  UINT32  ChildPack;

  PrimaryBus = (UINT8)((PackedAddr >> 8) & 0xFF);
  Device     = (UINT8)((PackedAddr >> 16) & 0x1F);
  Function   = (UINT8)((PackedAddr >> 21) & 0x07);
  ChildPack  = (PackedAddr & 0xFFU) | 0x00FF0000U;

  SegAddr  = PackToPciSegAddr (PackedAddr);
  PortType = GetPciePortType (PackedAddr);

  if ((PrimaryBus >= BusLimit) || (PortType <= PCIE_PORT_TYPE_ENDPOINT)) {
    return PrimaryBus;
  }

  BusReg       = PciSegmentRead32 (SegAddr + PCI_BRIDGE_PRIMARY_BUS_REGISTER_OFFSET);
  SecondaryBus = (UINT8)((BusReg >> 8) & 0xFF);

  if (SecondaryBus != 0) {
    //
    // Pre-assigned bridge path.
    //
    SubordinateBus = (UINT8)((BusReg >> 16) & 0xFF);
    ChildNextBus   = (UINT8)(SecondaryBus + 1);
    ChildPack      = (ChildPack & 0xFFFF00FFU) | ((UINT32)SecondaryBus << 8);

    DEBUG ((
      DEBUG_INFO,
      "RecursiveBusAssignmentP %x:%x:%x -> %x,%x,%x \n",
      PrimaryBus,
      Device,
      Function,
      PrimaryBus,
      ChildNextBus,
      SubordinateBus
      ));

    while (IsPcieDevice (PortType, &ChildPack)) {
      ChildNextBus = (UINT8)(RecursiveBusAssignment (ChildPack, ChildNextBus, SubordinateBus, BridgeList) + 1);
    }

    return SubordinateBus;
  }

  //
  // Newly-assigned bridge path.
  //
  BusReg = (UINT32)PrimaryBus | ((UINT32)NextBus << 8) | ((UINT32)BusLimit << 16);
  PciSegmentWrite32 (SegAddr + PCI_BRIDGE_PRIMARY_BUS_REGISTER_OFFSET, BusReg);

  if (BridgeList->Count < PCIE_MAX_BRIDGE_LIST_ENTRIES) {
    BridgeList->Bridge[BridgeList->Count++] = PackedAddr;
  } else {
    ASSERT (FALSE);
  }

  DEBUG ((
    DEBUG_INFO,
    "RecursiveBusAssignmentE %x:%x:%x -> %x,%x,%x \n",
    PrimaryBus,
    Device,
    Function,
    PrimaryBus,
    NextBus,
    BusLimit
    ));

  MaxBus       = NextBus;
  ChildNextBus = (UINT8)(NextBus + 1);
  ChildPack    = (ChildPack & 0xFFFF00FFU) | ((UINT32)NextBus << 8);

  while (IsPcieDevice (PortType, &ChildPack)) {
    MaxBus       = RecursiveBusAssignment (ChildPack, ChildNextBus, BusLimit, BridgeList);
    ChildNextBus = (UINT8)(MaxBus + 1);
  }

  BusReg = (BusReg & 0xFF00FFFFU) | ((UINT32)MaxBus << 16);
  PciSegmentWrite32 (SegAddr + PCI_BRIDGE_PRIMARY_BUS_REGISTER_OFFSET, BusReg);

  DEBUG ((
    DEBUG_INFO,
    "RecursiveBusAssignmentL %x:%x:%x -> %x,%x,%x \n",
    PrimaryBus,
    Device,
    Function,
    PrimaryBus,
    NextBus,
    MaxBus
    ));

  return MaxBus;
}

/**
  Recursively discover the minimum supported Max Payload Size (MPS) in the hierarchy.

  @param[in] PackedAddr  Packed PCIe address of the current device.

  @return Encoded minimum MPS value (0..7) from Device Capabilities [2:0].
**/
UINT8
RecursiveMpsCheck (
  IN UINT32  PackedAddr
  )
{
  UINT8   CapPtr;
  UINT16  DevCap;
  UINT8   MinMps;
  UINT8   ChildMps;
  UINT8   PortType;
  UINT32  ChildPack;

  DEBUG ((
    DEBUG_INFO,
    "RecursiveMpsCheck %x:%x:%x\n",
    (PackedAddr >> 8) & 0xFF,
    (PackedAddr >> 16) & 0x1F,
    (PackedAddr >> 21) & 0x07
    ));

  CapPtr = (UINT8)((PackedAddr >> 24) & 0xFF);
  DevCap = PciSegmentRead16 (PackToPciSegAddr (PackedAddr) + CapPtr + 0x04);
  MinMps = (UINT8)(DevCap & 0x07);

  ChildPack = 0;
  if ((MinMps != 0) && HasChildBus (PackedAddr, &ChildPack)) {
    PortType = GetPciePortType (PackedAddr);
    while (IsPcieDevice (PortType, &ChildPack)) {
      ChildMps = RecursiveMpsCheck (ChildPack);
      if (ChildMps < MinMps) {
        MinMps = ChildMps;
      }
    }
  }

  return MinMps;
}

/**
  Recursively program Max Payload Size (MPS) into Device Control [7:5] using RMW.

  @param[in] PackedAddr  Packed PCIe address of the current device.
  @param[in] TargetMps   Encoded MPS value (0..7).
**/
VOID
PcieRecursiveMpsConfiguration (
  IN UINT32  PackedAddr,
  IN UINT8   TargetMps
  )
{
  UINT8   CapPtr;
  UINT8   PortType;
  UINT32  ChildPack;

  DEBUG ((
    DEBUG_INFO,
    "PcieRecursiveMpsConfiguration %x:%x:%x\n",
    (PackedAddr >> 8) & 0xFF,
    (PackedAddr >> 16) & 0x1F,
    (PackedAddr >> 21) & 0x07
    ));

  ChildPack = 0;
  if (HasChildBus (PackedAddr, &ChildPack)) {
    PortType = GetPciePortType (PackedAddr);
    while (IsPcieDevice (PortType, &ChildPack)) {
      PcieRecursiveMpsConfiguration (ChildPack, TargetMps);
    }
  }

  CapPtr = (UINT8)((PackedAddr >> 24) & 0xFF);
  PciSegmentAndThenOr16 (
    PackToPciSegAddr (PackedAddr) + CapPtr + 0x08,
    (UINT16)~0x00E0U,
    (UINT16)((TargetMps & 0x07U) << 5)
    );
}

/**
  Perform downstream bus enumeration and MPS balancing for a linked Root Port.

  @param[in] PortIndex  Root Port index (0..4) into mPcieResourceAppeture[].
**/
VOID
RootportDownstreamConfiguration (
  IN UINT32  PortIndex
  )
{
  UINT8             Segment;
  UINT8             BusBase;
  UINT8             BusLimit;
  UINT64            RootSegAddr;
  UINT16            VendorId;
  UINT8             CapPtr;
  UINT32            RootPackedAddr;
  PCIE_BRIDGE_LIST  BridgeList;
  UINT8             FinalMps;

  Segment  = (UINT8)mPcieResourceAppeture[PortIndex].Segment;
  BusBase  = (UINT8)mPcieResourceAppeture[PortIndex].BusBase;
  BusLimit = (UINT8)mPcieResourceAppeture[PortIndex].BusLimit;

  RootSegAddr = PCI_SEGMENT_LIB_ADDRESS (Segment, BusBase, 0, 0, 0);
  VendorId    = PciSegmentRead16 (RootSegAddr + PCI_VENDOR_ID_OFFSET);
  if (VendorId == 0xFFFF) {
    return;
  }

  CapPtr         = FindCapId (RootSegAddr, EFI_PCI_CAPABILITY_ID_PCIEXP);
  RootPackedAddr = (UINT32)Segment | ((UINT32)BusBase << 8) | ((UINT32)CapPtr << 24);

  DEBUG ((DEBUG_INFO, "RootportDownstreamConfiguration %x:%x:%x\n", 0, 0, CapPtr));

  BridgeList.Count = 0;
  RecursiveBusAssignment (RootPackedAddr, (UINT8)(BusBase + 1), BusLimit, &BridgeList);

  FinalMps = RecursiveMpsCheck (RootPackedAddr);
  DEBUG ((DEBUG_INFO, "Final Mps %x\n", FinalMps));

  PcieRecursiveMpsConfiguration (RootPackedAddr, FinalMps);
}
