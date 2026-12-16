/** @file
  Open-source CIX Sky1 Platform PCIe library.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/PlatformPcieLib.h>

#define PCIE_LINK_STATUS_OFFSET  0x1420
#define PCIE_LINK_UP_BIT         BIT0

PCI_ROOT_BRIDGE_RESOURCE_APPETURE  mPcieResourceAppeture[PCIE_MAX_ROOTBRIDGE] = {
  {
    0,
    FixedPcdGet8 (PcdPcieRootPort0BusBase),
    FixedPcdGet8 (PcdPcieRootPort0BusLimit),
    PCI_HB0RB0_IO_BASE,
    PCI_HB0RB0_IO_SIZE,
    PCI_HB0RB0_MEM_BASE,
    PCI_HB0RB0_MEM_SIZE,
    PCI_HB0RB0_MEM_ABOVE_4G_BASE,
    PCI_HB0RB0_MEM_ABOVE_4G_SIZE,
    PCI_HB0RB0_MEM_BASE,
    PCI_HB0RB0_MEM_SIZE,
    PCI_HB0RB0_MEM_ABOVE_4G_BASE,
    PCI_HB0RB0_MEM_ABOVE_4G_SIZE,
  },
  {
    0,
    FixedPcdGet8 (PcdPcieRootPort1BusBase),
    FixedPcdGet8 (PcdPcieRootPort1BusLimit),
    PCI_HB0RB1_IO_BASE,
    PCI_HB0RB1_IO_SIZE,
    PCI_HB0RB1_MEM_BASE,
    PCI_HB0RB1_MEM_SIZE,
    PCI_HB0RB1_MEM_ABOVE_4G_BASE,
    PCI_HB0RB1_MEM_ABOVE_4G_SIZE,
    PCI_HB0RB1_MEM_BASE,
    PCI_HB0RB1_MEM_SIZE,
    PCI_HB0RB1_MEM_ABOVE_4G_BASE,
    PCI_HB0RB1_MEM_ABOVE_4G_SIZE,
  },
  {
    0,
    FixedPcdGet8 (PcdPcieRootPort2BusBase),
    FixedPcdGet8 (PcdPcieRootPort2BusLimit),
    PCI_HB0RB2_IO_BASE,
    PCI_HB0RB2_IO_SIZE,
    PCI_HB0RB2_MEM_BASE,
    PCI_HB0RB2_MEM_SIZE,
    PCI_HB0RB2_MEM_ABOVE_4G_BASE,
    PCI_HB0RB2_MEM_ABOVE_4G_SIZE,
    PCI_HB0RB2_MEM_BASE,
    PCI_HB0RB2_MEM_SIZE,
    PCI_HB0RB2_MEM_ABOVE_4G_BASE,
    PCI_HB0RB2_MEM_ABOVE_4G_SIZE,
  },
  {
    0,
    FixedPcdGet8 (PcdPcieRootPort3BusBase),
    FixedPcdGet8 (PcdPcieRootPort3BusLimit),
    PCI_HB0RB3_IO_BASE,
    PCI_HB0RB3_IO_SIZE,
    PCI_HB0RB3_MEM_BASE,
    PCI_HB0RB3_MEM_SIZE,
    PCI_HB0RB3_MEM_ABOVE_4G_BASE,
    PCI_HB0RB3_MEM_ABOVE_4G_SIZE,
    PCI_HB0RB3_MEM_BASE,
    PCI_HB0RB3_MEM_SIZE,
    PCI_HB0RB3_MEM_ABOVE_4G_BASE,
    PCI_HB0RB3_MEM_ABOVE_4G_SIZE,
  },
  {
    0,
    FixedPcdGet8 (PcdPcieRootPort4BusBase),
    FixedPcdGet8 (PcdPcieRootPort4BusLimit),
    PCI_HB0RB4_IO_BASE,
    PCI_HB0RB4_IO_SIZE,
    PCI_HB0RB4_MEM_BASE,
    PCI_HB0RB4_MEM_SIZE,
    PCI_HB0RB4_MEM_ABOVE_4G_BASE,
    PCI_HB0RB4_MEM_ABOVE_4G_SIZE,
    PCI_HB0RB4_MEM_BASE,
    PCI_HB0RB4_MEM_SIZE,
    PCI_HB0RB4_MEM_ABOVE_4G_BASE,
    PCI_HB0RB4_MEM_ABOVE_4G_SIZE,
  },
};

/**
  Check whether a PCIe root port link is up.

  @param[in] RbPciBar  Root bridge PCIe controller register base address.

  @retval TRUE   Link is up.
  @retval FALSE  Link is down.
**/
BOOLEAN
PcieIsLinkUp (
  IN UINTN  RbPciBar
  )
{
  return (MmioRead32 (RbPciBar + PCIE_LINK_STATUS_OFFSET) & PCIE_LINK_UP_BIT) != 0;
}
