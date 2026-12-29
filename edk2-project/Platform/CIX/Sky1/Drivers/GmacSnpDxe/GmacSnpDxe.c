/** @file
  Simple Networking Protocol Driver (SNP) DXE Driver for CIX Sky1 GMAC
  (Cadence GEM / MACB Ethernet Controller + RTL8211F PHY).

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved
  Copyright (c) 2023, CIX, Ltd. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "GmacSnpDxe.h"

/* --------------------------------------------------------------------------
 * Descriptor Ring & Clock Helpers
 * -------------------------------------------------------------------------- */

STATIC
UINT32
GmacDmaDescSize (
  IN UINT8  HwDmaCap
  )
{
  switch (HwDmaCap) {
    case HW_DMA_CAP_64B:
    case HW_DMA_CAP_PTP:
      return 16;
    case (HW_DMA_CAP_64B | HW_DMA_CAP_PTP):
      return 24;
    default:
      return 8;
  }
}

STATIC
UINT32
GmacDmaDescIdx (
  IN UINT8   HwDmaCap,
  IN UINT32  Index
  )
{
  switch (HwDmaCap) {
    case HW_DMA_CAP_64B:
    case HW_DMA_CAP_PTP:
      return Index * 2;
    case (HW_DMA_CAP_64B | HW_DMA_CAP_PTP):
      return Index * 3;
    default:
      return Index;
  }
}

STATIC
GMAC_DMA_DESC *
GmacTxDesc (
  IN GMAC_QUEUE  *Queue,
  IN UINT32      Index
  )
{
  MAC_DRIVER  *MacDriver;
  UINT32      Entry;

  MacDriver = Queue->MacDriver;
  Entry     = Index & (MacDriver->TxRingSize - 1);
  return &Queue->TxRing[GmacDmaDescIdx (MacDriver->HwDmaCap, Entry)];
}

STATIC
GMAC_DMA_DESC *
GmacRxDesc (
  IN GMAC_QUEUE  *Queue,
  IN UINT32      Index
  )
{
  MAC_DRIVER  *MacDriver;
  UINT32      Entry;

  MacDriver = Queue->MacDriver;
  Entry     = Index & (MacDriver->RxRingSize - 1);
  return &Queue->RxRing[GmacDmaDescIdx (MacDriver->HwDmaCap, Entry)];
}

STATIC
GMAC_BUF_INFO *
GmacTxSkb (
  IN GMAC_QUEUE  *Queue,
  IN UINT32      Index
  )
{
  MAC_DRIVER  *MacDriver;
  UINT32      Entry;

  MacDriver = Queue->MacDriver;
  Entry     = Index & (MacDriver->TxRingSize - 1);
  return &Queue->TxSkb[Entry];
}

STATIC
UINT32
GmacMdcClkDiv (
  IN UINT32  ApbClockMHz
  )
{
  if (ApbClockMHz <= 20) {
    return 0U << GEM_NCFGR_CLK_SHIFT;
  } else if (ApbClockMHz <= 40) {
    return 1U << GEM_NCFGR_CLK_SHIFT;
  } else if (ApbClockMHz <= 80) {
    return 2U << GEM_NCFGR_CLK_SHIFT;
  } else if (ApbClockMHz <= 120) {
    return 3U << GEM_NCFGR_CLK_SHIFT;
  } else if (ApbClockMHz <= 160) {
    return 4U << GEM_NCFGR_CLK_SHIFT;
  } else if (ApbClockMHz <= 240) {
    return 5U << GEM_NCFGR_CLK_SHIFT;
  } else if (ApbClockMHz <= 320) {
    return 6U << GEM_NCFGR_CLK_SHIFT;
  } else if (ApbClockMHz <= 540) {
    return 7U << GEM_NCFGR_CLK_SHIFT;
  }

  return 5U << GEM_NCFGR_CLK_SHIFT;
}

/* --------------------------------------------------------------------------
 * MDIO / PHY Helpers (Cadence GEM_MAN + RTL8211F Paged Access)
 * -------------------------------------------------------------------------- */

STATIC
EFI_STATUS
PhyMdioWaitIdle (
  IN UINTN  BaseAddr
  )
{
  UINT32  Count;
  UINT32  Val;

  for (Count = 0; Count < 100; Count++) {
    Val = MmioRead32 (BaseAddr + GEM_NSR);
    MicroSecondDelay (1);
    if ((Val & GEM_NSR_IDLE) != 0) {
      return EFI_SUCCESS;
    }
  }

  return EFI_TIMEOUT;
}

STATIC
EFI_STATUS
PhyRead (
  IN  UINT32  PhyAddr,
  IN  UINT32  RegAddr,
  OUT UINT32  *Data,
  IN  UINTN   BaseAddr
  )
{
  EFI_STATUS  Status;
  UINT32      Man;

  Status = PhyMdioWaitIdle (BaseAddr);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Man = GEM_MAN_SOF_C22 |
        GEM_MAN_OP_READ |
        ((PhyAddr & 0x1FU) << GEM_MAN_PHYA_SHIFT) |
        ((RegAddr & 0x1FU) << GEM_MAN_REGA_SHIFT) |
        GEM_MAN_CODE;
  MmioWrite32 (BaseAddr + GEM_MAN, Man);

  Status = PhyMdioWaitIdle (BaseAddr);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  *Data = MmioRead32 (BaseAddr + GEM_MAN) & GEM_MAN_DATA_MASK;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
PhyWrite (
  IN UINT32  PhyAddr,
  IN UINT32  RegAddr,
  IN UINT32  Data,
  IN UINTN   BaseAddr
  )
{
  EFI_STATUS  Status;
  UINT32      Man;

  Status = PhyMdioWaitIdle (BaseAddr);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Man = GEM_MAN_SOF_C22 |
        GEM_MAN_OP_WRITE |
        ((PhyAddr & 0x1FU) << GEM_MAN_PHYA_SHIFT) |
        ((RegAddr & 0x1FU) << GEM_MAN_REGA_SHIFT) |
        GEM_MAN_CODE |
        (Data & GEM_MAN_DATA_MASK);
  MmioWrite32 (BaseAddr + GEM_MAN, Man);

  return PhyMdioWaitIdle (BaseAddr);
}

STATIC
VOID
PhyReadPageA43 (
  IN  PHY_DRIVER  *PhyDriver,
  IN  UINT32      RegAddr,
  OUT UINT32      *Data,
  IN  UINTN       BaseAddr
  )
{
  UINT32  OldPage;

  OldPage = 0;
  PhyRead (PhyDriver->PhyAddr, RTL8211F_PAGSR, &OldPage, BaseAddr);
  if (OldPage != RTL8211F_PAGE_PHYSR) {
    PhyWrite (PhyDriver->PhyAddr, RTL8211F_PAGSR, RTL8211F_PAGE_PHYSR, BaseAddr);
  }

  PhyRead (PhyDriver->PhyAddr, RegAddr, Data, BaseAddr);
  PhyWrite (PhyDriver->PhyAddr, RTL8211F_PAGSR, OldPage, BaseAddr);
}

STATIC
VOID
PhyModifyPageD08 (
  IN PHY_DRIVER  *PhyDriver,
  IN UINT32      RegAddr,
  IN UINT32      Mask,
  IN UINT32      Set,
  IN UINTN       BaseAddr
  )
{
  UINT32  OldPage;
  UINT32  Val;

  OldPage = 0;
  Val     = 0;
  PhyRead (PhyDriver->PhyAddr, RTL8211F_PAGSR, &OldPage, BaseAddr);
  if (OldPage != RTL8211F_PAGE_MIICR) {
    PhyWrite (PhyDriver->PhyAddr, RTL8211F_PAGSR, RTL8211F_PAGE_MIICR, BaseAddr);
  }

  PhyRead (PhyDriver->PhyAddr, RegAddr, &Val, BaseAddr);
  Val = (Val & ~Mask) | Set;
  PhyWrite (PhyDriver->PhyAddr, RegAddr, Val, BaseAddr);

  PhyWrite (PhyDriver->PhyAddr, RTL8211F_PAGSR, OldPage, BaseAddr);
}

STATIC
EFI_STATUS
PhySoftReset (
  IN PHY_DRIVER  *PhyDriver,
  IN UINTN       BaseAddr
  )
{
  EFI_STATUS  Status;
  UINT32      Val;
  UINT32      Count;

  PhyWrite (PhyDriver->PhyAddr, MII_BMCR, MII_BMCR_RESET, BaseAddr);

  for (Count = 0; Count < 5000; Count++) {
    Status = PhyRead (PhyDriver->PhyAddr, MII_BMCR, &Val, BaseAddr);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    if ((Val & MII_BMCR_RESET) == 0) {
      return EFI_SUCCESS;
    }

    MicroSecondDelay (1);
  }

  DEBUG ((DEBUG_ERROR, "%a: reset timeout\n", __func__));
  return EFI_TIMEOUT;
}

STATIC
VOID
PhyAutoNego (
  IN PHY_DRIVER  *PhyDriver,
  IN UINTN       BaseAddr
  )
{
  EFI_STATUS  Status;
  UINT32      Val;

  Status = PhyRead (PhyDriver->PhyAddr, MII_BMSR, &Val, BaseAddr);
  if (EFI_ERROR (Status)) {
    return;
  }

  if ((Val & MII_BMSR_ANEGCAPABLE) == 0) {
    DEBUG ((DEBUG_ERROR, "%a: Auto-negotiation is not supported\n", __func__));
    return;
  }

  Status = PhyRead (PhyDriver->PhyAddr, MII_ADVERTISE, &Val, BaseAddr);
  if (EFI_ERROR (Status)) {
    return;
  }

  Val |= MII_ADVERTISE_ALL;
  PhyWrite (PhyDriver->PhyAddr, MII_ADVERTISE, Val, BaseAddr);

  /*
   * Stock behavior: clear 1000BASE-T advertisement bits (bits 9:8) in CTRL1000
   * to match the configured TX clock rate in CixPkg.dec (PcdGmac*ClockMHz = 100).
   */
  Status = PhyRead (PhyDriver->PhyAddr, MII_CTRL1000, &Val, BaseAddr);
  if (EFI_ERROR (Status)) {
    return;
  }

  Val &= ~(MII_CTRL1000_1000FULL | MII_CTRL1000_1000HALF);
  PhyWrite (PhyDriver->PhyAddr, MII_CTRL1000, Val, BaseAddr);

  Status = PhyRead (PhyDriver->PhyAddr, MII_BMCR, &Val, BaseAddr);
  if (EFI_ERROR (Status)) {
    return;
  }

  Val |= (MII_BMCR_ANENABLE | MII_BMCR_ANRESTART);
  PhyWrite (PhyDriver->PhyAddr, MII_BMCR, Val, BaseAddr);
}

STATIC
EFI_STATUS
PhyDetectDevice (
  IN PHY_DRIVER  *PhyDriver,
  IN UINTN       BaseAddr
  )
{
  EFI_STATUS  Status;
  UINT32      PhyAddr;
  UINT32      PhyId1;
  UINT32      PhyId2;
  UINT32      PhyIntSr;

  PhyDriver->PhyAddr        = 0;
  PhyDriver->PhyCurrentLink = 0;
  PhyDriver->PhyOldLink     = 0;

  for (PhyAddr = 1; PhyAddr < 32; PhyAddr++) {
    Status = PhyRead (PhyAddr, MII_PHYSID1, &PhyId1, BaseAddr);
    if (EFI_ERROR (Status)) {
      continue;
    }

    Status = PhyRead (PhyAddr, MII_PHYSID2, &PhyId2, BaseAddr);
    if (EFI_ERROR (Status)) {
      continue;
    }

    if ((PhyId1 != 0xFFFFU) && (PhyId2 != 0xFFFFU)) {
      DEBUG ((
        DEBUG_INFO,
        "Ethernet PHY detected\nPHY_ID1 0x%04X, PHY_ID2 0x%04X, PHY_ADDR 0x%02X\n",
        PhyId1,
        PhyId2,
        PhyAddr
        ));
      PhyDriver->PhyAddr = PhyAddr;

      PhyIntSr = 0;
      PhyReadPageA43 (PhyDriver, RTL8211F_PHYINTSR, &PhyIntSr, BaseAddr);
      DEBUG ((DEBUG_INFO, "PHY Interrupt Status 0x%x\n", PhyIntSr));

      /* Enable RTL8211F RGMII TX and RX internal delays on page 0x0d08 */
      PhyModifyPageD08 (
        PhyDriver,
        RTL8211F_MIICR1,
        RTL8211F_MIICR1_TX_DELAY,
        RTL8211F_MIICR1_TX_DELAY,
        BaseAddr
        );
      PhyModifyPageD08 (
        PhyDriver,
        RTL8211F_MIICR2,
        RTL8211F_MIICR2_RX_DELAY,
        RTL8211F_MIICR2_RX_DELAY,
        BaseAddr
        );

      return EFI_SUCCESS;
    }
  }

  DEBUG ((DEBUG_ERROR, "%a: fail to detect ethernet PHY\n", __func__));
  return EFI_DEVICE_ERROR;
}

STATIC
VOID
PhyReadCapability (
  IN  PHY_DRIVER  *PhyDriver,
  OUT UINT32      *Speed,
  OUT UINT32      *Duplex,
  IN  UINTN       BaseAddr
  )
{
  EFI_STATUS  Status;
  UINT32      Val;
  UINT32      PartnerAbilityGb;
  UINT32      AdvertisingGb;
  UINT32      PartnerAbility;
  UINT32      Advertising;
  UINT32      CommonGb;
  UINT32      Common;

  *Speed  = SPEED_10;
  *Duplex = DUPLEX_HALF;

  Val = 0;
  PhyRead (PhyDriver->PhyAddr, MII_BMSR, &Val, BaseAddr);
  DEBUG ((DEBUG_INFO, "%a: BMSR %x\n", __func__, Val));

  Val = 0;
  PhyReadPageA43 (PhyDriver, RTL8211F_PHYSR, &Val, BaseAddr);
  DEBUG ((DEBUG_INFO, "%a: PHYSR %x\n", __func__, Val));

  Val = 0;
  PhyReadPageA43 (PhyDriver, RTL8211F_PHYINTSR, &Val, BaseAddr);
  DEBUG ((DEBUG_INFO, "%a: PHYINTSR %x\n", __func__, Val));

  PartnerAbilityGb = 0;
  Status           = PhyRead (PhyDriver->PhyAddr, MII_STAT1000, &PartnerAbilityGb, BaseAddr);
  DEBUG ((DEBUG_INFO, "%a: PartnerAbilityGb %x\n", __func__, PartnerAbilityGb));
  if (EFI_ERROR (Status)) {
    return;
  }

  AdvertisingGb = 0;
  Status        = PhyRead (PhyDriver->PhyAddr, MII_CTRL1000, &AdvertisingGb, BaseAddr);
  DEBUG ((DEBUG_INFO, "%a: AdvertisingGb %x\n", __func__, AdvertisingGb));
  if (EFI_ERROR (Status)) {
    return;
  }

  PartnerAbility = 0;
  Status         = PhyRead (PhyDriver->PhyAddr, MII_LPA, &PartnerAbility, BaseAddr);
  DEBUG ((DEBUG_INFO, "%a: PartnerAbility %x\n", __func__, PartnerAbility));
  if (EFI_ERROR (Status)) {
    return;
  }

  Advertising = 0;
  Status      = PhyRead (PhyDriver->PhyAddr, MII_ADVERTISE, &Advertising, BaseAddr);
  DEBUG ((DEBUG_INFO, "%a: Advertising %x\n", __func__, Advertising));
  if (EFI_ERROR (Status)) {
    return;
  }

  CommonGb = PartnerAbilityGb & (AdvertisingGb << 2);
  if ((CommonGb & (MII_STAT1000_1000FULL | MII_STAT1000_1000HALF)) != 0) {
    *Speed  = SPEED_1000;
    *Duplex = ((CommonGb & MII_STAT1000_1000FULL) != 0) ? DUPLEX_FULL : DUPLEX_HALF;
  } else {
    Common = PartnerAbility & Advertising;
    if ((Common & (MII_ADVERTISE_100FULL | MII_ADVERTISE_100HALF)) != 0) {
      *Speed  = SPEED_100;
      *Duplex = ((Common & MII_ADVERTISE_100FULL) != 0) ? DUPLEX_FULL : DUPLEX_HALF;
    } else if ((Common & (MII_ADVERTISE_10FULL | MII_ADVERTISE_10HALF)) != 0) {
      *Speed  = SPEED_10;
      *Duplex = ((Common & MII_ADVERTISE_10FULL) != 0) ? DUPLEX_FULL : DUPLEX_HALF;
    } else {
      *Speed  = SPEED_10;
      *Duplex = DUPLEX_HALF;
    }
  }

  DEBUG ((DEBUG_INFO, "PHY ability: "));
  switch (*Speed) {
    case SPEED_1000:
      DEBUG ((DEBUG_INFO, "1 Gbps - "));
      break;
    case SPEED_100:
      DEBUG ((DEBUG_INFO, "100 Mbps - "));
      break;
    case SPEED_10:
      DEBUG ((DEBUG_INFO, "10 Mbps - "));
      break;
    default:
      DEBUG ((DEBUG_INFO, "Invalid link speed"));
      break;
  }

  if (*Duplex == DUPLEX_FULL) {
    DEBUG ((DEBUG_INFO, "Full Duplex\n"));
  } else {
    DEBUG ((DEBUG_INFO, "Half Duplex\n"));
  }
}

STATIC
EFI_STATUS
PhyLinkAdjustGmacConfig (
  IN PHY_DRIVER  *PhyDriver,
  IN UINTN       BaseAddr
  )
{
  EFI_STATUS  Status;
  UINT32      Bmsr;
  UINT32      Speed;
  UINT32      Duplex;
  UINT32      Ncfgr;

  /* Read BMSR twice since link status bit is latching-low */
  Bmsr   = 0;
  Status = PhyRead (PhyDriver->PhyAddr, MII_BMSR, &Bmsr, BaseAddr);
  if (!EFI_ERROR (Status)) {
    Status = PhyRead (PhyDriver->PhyAddr, MII_BMSR, &Bmsr, BaseAddr);
    if (!EFI_ERROR (Status)) {
      Status = ((Bmsr & MII_BMSR_LSTATUS) != 0) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
    }
  }

  PhyDriver->PhyCurrentLink = (Status == EFI_SUCCESS) ? 1 : 0;

  if ((PhyDriver->PhyOldLink != PhyDriver->PhyCurrentLink) && (Status == EFI_SUCCESS)) {
    DEBUG ((DEBUG_INFO, "Link is up - network cable is plugged\n"));

    PhyReadCapability (PhyDriver, &Speed, &Duplex, BaseAddr);

    Ncfgr = MmioRead32 (BaseAddr + GEM_NCFGR);
    Ncfgr &= ~(GEM_NCFGR_SPD | GEM_NCFGR_FD);
    if (Duplex != DUPLEX_HALF) {
      Ncfgr |= GEM_NCFGR_FD;
    }

    if (Speed == SPEED_100) {
      Ncfgr |= GEM_NCFGR_SPD;
    }

    Ncfgr &= ~GEM_NCFGR_GBE;
    if (Speed == SPEED_1000) {
      Ncfgr |= GEM_NCFGR_GBE;
    }

    MmioWrite32 (BaseAddr + GEM_NCFGR, Ncfgr);
  }

  PhyDriver->PhyOldLink = PhyDriver->PhyCurrentLink;

  /*
   * Stock quirk preserved: PhyLinkAdjustGmacConfig unconditionally returns
   * EFI_SUCCESS so SnpInitialize succeeds even when no cable is plugged in.
   */
  return EFI_SUCCESS;
}

/* --------------------------------------------------------------------------
 * Clock, Reset, Hardware Mutex, and RCSU Helpers
 * -------------------------------------------------------------------------- */

STATIC
VOID
GmacQuiesceRegs (
  IN UINTN  BaseAddr
  )
{
  UINT32  Val;
  UINT32  Queue;

  Val = MmioRead32 (BaseAddr + GEM_NCR);
  Val = (Val & ~(GEM_NCR_RE | GEM_NCR_TE)) | GEM_NCR_CLRSTAT;
  MmioWrite32 (BaseAddr + GEM_NCR, Val);

  MmioWrite32 (BaseAddr + GEM_TSR, 0xFFFFFFFFU);
  MmioWrite32 (BaseAddr + GEM_RSR, 0xFFFFFFFFU);

  /* Queue 0 */
  MmioWrite32 (BaseAddr + GEM_IDR, 0xFFFFFFFFU);
  (VOID)MmioRead32 (BaseAddr + GEM_ISR);

  /* Priority queues 1..7 */
  for (Queue = 1; Queue < GMAC_MAX_QUEUES; Queue++) {
    MmioWrite32 (BaseAddr + GEM_IDRPQ (Queue), 0xFFFFFFFFU);
    (VOID)MmioRead32 (BaseAddr + GEM_ISRPQ (Queue));
  }
}

STATIC
VOID
GmacStop (
  IN MAC_DRIVER  *MacDriver
  )
{
  UINT32      Val;
  UINT32      QueueIdx;
  GMAC_QUEUE  *Queue;

  Val = MmioRead32 (MacDriver->BaseAddr + GEM_NCR);
  Val = (Val & ~(GEM_NCR_RE | GEM_NCR_TE)) | GEM_NCR_CLRSTAT;
  MmioWrite32 (MacDriver->BaseAddr + GEM_NCR, Val);

  MmioWrite32 (MacDriver->BaseAddr + GEM_TSR, 0xFFFFFFFFU);
  MmioWrite32 (MacDriver->BaseAddr + GEM_RSR, 0xFFFFFFFFU);

  for (QueueIdx = 0; QueueIdx < MacDriver->NumQueues; QueueIdx++) {
    Queue = &MacDriver->Queues[QueueIdx];
    MmioWrite32 (MacDriver->BaseAddr + Queue->IDR, 0xFFFFFFFFU);
    (VOID)MmioRead32 (MacDriver->BaseAddr + Queue->ISR);
    if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
      MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, 0xFFFFFFFFU);
    }
  }
}

STATIC
VOID
GmacClkRstInit (
  IN MAC_DRIVER  *MacDriver
  )
{
  EFI_STATUS          Status;
  CIX_RESET_PROTOCOL  *ResetProtocol;
  CIX_CLOCK_PROTOCOL  *ClockProtocol;
  UINT32              Idx;

  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&ResetProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: locate gCixResetProtocolGuid failed, status %r\n", __func__, Status));
    return;
  }

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&ClockProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: locate gCixClockProtocolGuid failed, status %r\n", __func__, Status));
    return;
  }

  if (MacDriver->BaseAddr == ETH0_BASE) {
    ResetProtocol->ResetDeassert (GMAC_RCSU_RESET_N);
    ResetProtocol->ResetDeassert (GMAC0_RST_N);

    ClockProtocol->ClockEnable (CLK_TREE_GMAC0_ACLK);
    ClockProtocol->ClockEnable (CLK_TREE_GMAC0_PCLK);
    ClockProtocol->ClockEnable (CLK_TREE_GMAC0_DIV_TXCLK);
    ClockProtocol->ClockEnable (CLK_TREE_GMAC0_RGMII0_TXCLK);

    ClockProtocol->RateSet (CLK_TREE_GMAC0_DIV_ACLK, 250000000ULL);
    if (MacDriver->ClockMHz == SPEED_1000) {
      ClockProtocol->RateSet (CLK_TREE_GMAC0_DIV_TXCLK, 125000000ULL);
    } else if (MacDriver->ClockMHz == SPEED_100) {
      ClockProtocol->RateSet (CLK_TREE_GMAC0_DIV_TXCLK, 25000000ULL);
    } else if (MacDriver->ClockMHz == SPEED_10) {
      ClockProtocol->RateSet (CLK_TREE_GMAC0_DIV_TXCLK, 2500000ULL);
    }

    Status = HwMutexLock (ETH_LOCAL_RCSU_MUTEX_ID, MUTEX_AP_UEFI_INSTANCE_1);
    if ((MacDriver->ClockMHz == SPEED_100) || (MacDriver->ClockMHz == SPEED_10)) {
      MmioOr32 (ETH_LOCAL_RCSU_BASE + ETH_LOCAL_RCSU_GMAC0_CFG0, ETH_LOCAL_RCSU_GMAC_CFG0_RMII_10_100);
    }

    if (Status == EFI_SUCCESS) {
      for (Idx = 0; Idx < 7; Idx++) {
        ResetProtocol->ResetDeassert (GMAC_GMAC0_SW_ARESET_N + Idx);
      }

      HwMutexUnlock (ETH_LOCAL_RCSU_MUTEX_ID, MUTEX_AP_UEFI_INSTANCE_1);
    }
  } else if (MacDriver->BaseAddr == ETH1_BASE) {
    ResetProtocol->ResetDeassert (GMAC_RCSU_RESET_N);
    ResetProtocol->ResetDeassert (GMAC1_RST_N);

    ClockProtocol->ClockEnable (CLK_TREE_GMAC1_ACLK);
    ClockProtocol->ClockEnable (CLK_TREE_GMAC1_PCLK);
    ClockProtocol->ClockEnable (CLK_TREE_GMAC1_DIV_TXCLK);
    ClockProtocol->ClockEnable (CLK_TREE_GMAC1_RGMII0_TXCLK);

    ClockProtocol->RateSet (CLK_TREE_GMAC1_DIV_ACLK, 250000000ULL);
    if (MacDriver->ClockMHz == SPEED_1000) {
      ClockProtocol->RateSet (CLK_TREE_GMAC1_DIV_TXCLK, 125000000ULL);
    } else if (MacDriver->ClockMHz == SPEED_100) {
      ClockProtocol->RateSet (CLK_TREE_GMAC1_DIV_TXCLK, 25000000ULL);
    } else if (MacDriver->ClockMHz == SPEED_10) {
      ClockProtocol->RateSet (CLK_TREE_GMAC1_DIV_TXCLK, 2500000ULL);
    }

    Status = HwMutexLock (ETH_LOCAL_RCSU_MUTEX_ID, MUTEX_AP_UEFI_INSTANCE_1);
    if ((MacDriver->ClockMHz == SPEED_100) || (MacDriver->ClockMHz == SPEED_10)) {
      MmioOr32 (ETH_LOCAL_RCSU_BASE + ETH_LOCAL_RCSU_GMAC1_CFG0, ETH_LOCAL_RCSU_GMAC_CFG0_RMII_10_100);
    }

    if (Status == EFI_SUCCESS) {
      for (Idx = 0; Idx < 7; Idx++) {
        ResetProtocol->ResetDeassert (GMAC_GMAC1_SW_ARESET_N + Idx);
      }

      HwMutexUnlock (ETH_LOCAL_RCSU_MUTEX_ID, MUTEX_AP_UEFI_INSTANCE_1);
    }
  }
}

VOID
GmacClkRstExitBootServicesShutdown (
  IN BOOLEAN  Gmac0Enable,
  IN BOOLEAN  Gmac1Enable
  )
{
  EFI_STATUS          Status;
  CIX_RESET_PROTOCOL  *ResetProtocol;
  CIX_CLOCK_PROTOCOL  *ClockProtocol;
  INT32               Idx;

  if (!Gmac0Enable && !Gmac1Enable) {
    return;
  }

  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&ResetProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: locate gCixResetProtocolGuid failed, %r\n", __func__, Status));
    return;
  }

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&ClockProtocol);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: locate gCixClockProtocolGuid failed, %r\n", __func__, Status));
    return;
  }

  DEBUG ((DEBUG_INFO, "%a: ExitBootServices: disabling GMAC clocks and asserting reset for OS probe\n", __func__));

  if (Gmac0Enable) {
    GmacQuiesceRegs (ETH0_BASE);

    if (HwMutexLock (ETH_LOCAL_RCSU_MUTEX_ID, MUTEX_AP_UEFI_INSTANCE_1) == EFI_SUCCESS) {
      for (Idx = 6; Idx >= 0; Idx--) {
        ResetProtocol->ResetAssert (GMAC_GMAC0_SW_ARESET_N + (UINT32)Idx);
      }

      HwMutexUnlock (ETH_LOCAL_RCSU_MUTEX_ID, MUTEX_AP_UEFI_INSTANCE_1);
    }

    ResetProtocol->ResetAssert (GMAC0_RST_N);

    ClockProtocol->ClockDisable (CLK_TREE_GMAC0_RGMII0_TXCLK);
    ClockProtocol->ClockDisable (CLK_TREE_GMAC0_DIV_TXCLK);
    ClockProtocol->ClockDisable (CLK_TREE_GMAC0_PCLK);
    ClockProtocol->ClockDisable (CLK_TREE_GMAC0_ACLK);
  }

  if (Gmac1Enable) {
    GmacQuiesceRegs (ETH1_BASE);

    if (HwMutexLock (ETH_LOCAL_RCSU_MUTEX_ID, MUTEX_AP_UEFI_INSTANCE_1) == EFI_SUCCESS) {
      for (Idx = 6; Idx >= 0; Idx--) {
        ResetProtocol->ResetAssert (GMAC_GMAC1_SW_ARESET_N + (UINT32)Idx);
      }

      HwMutexUnlock (ETH_LOCAL_RCSU_MUTEX_ID, MUTEX_AP_UEFI_INSTANCE_1);
    }

    ResetProtocol->ResetAssert (GMAC1_RST_N);

    ClockProtocol->ClockDisable (CLK_TREE_GMAC1_RGMII0_TXCLK);
    ClockProtocol->ClockDisable (CLK_TREE_GMAC1_DIV_TXCLK);
    ClockProtocol->ClockDisable (CLK_TREE_GMAC1_PCLK);
    ClockProtocol->ClockDisable (CLK_TREE_GMAC1_ACLK);
  }

  DEBUG ((DEBUG_INFO, "%a: ExitBootServices: GMAC teardown finished (RCSU held in reset)\n", __func__));
}

/* --------------------------------------------------------------------------
 * MAC Address & Queue Base Programming
 * -------------------------------------------------------------------------- */

STATIC
VOID
GmacSetMacAddress (
  IN EFI_MAC_ADDRESS  *MacAddress,
  IN UINTN            BaseAddr
  )
{
  UINT32  Bottom;
  UINT32  Top;

  Bottom = ((UINT32)MacAddress->Addr[0]) |
           ((UINT32)MacAddress->Addr[1] << 8) |
           ((UINT32)MacAddress->Addr[2] << 16) |
           ((UINT32)MacAddress->Addr[3] << 24);
  Top = ((UINT32)MacAddress->Addr[4]) |
        ((UINT32)MacAddress->Addr[5] << 8);

  MmioWrite32 (BaseAddr + GEM_SA1B, Bottom);
  MmioWrite32 (BaseAddr + GEM_SA1T, Top);

  DEBUG ((DEBUG_INFO, "MAC: Set MAC address 0 (low) 0x%08X \n", MmioRead32 (BaseAddr + GEM_SA1B)));
  DEBUG ((DEBUG_INFO, "MAC: Set MAC address 0 (high) 0x%08X \n", MmioRead32 (BaseAddr + GEM_SA1T) & 0xFFFFU));

  MmioWrite32 (BaseAddr + GEM_SA2B, 0);
  MmioWrite32 (BaseAddr + GEM_SA2T, 0);
  MmioWrite32 (BaseAddr + GEM_SA3B, 0);
  MmioWrite32 (BaseAddr + GEM_SA3T, 0);
  MmioWrite32 (BaseAddr + GEM_SA4B, 0);
  MmioWrite32 (BaseAddr + GEM_SA4T, 0);
}

STATIC
VOID
GmacSetQueueBase (
  IN MAC_DRIVER  *MacDriver
  )
{
  UINT32      QueueIdx;
  GMAC_QUEUE  *Queue;

  for (QueueIdx = 0; QueueIdx < MacDriver->NumQueues; QueueIdx++) {
    Queue = &MacDriver->Queues[QueueIdx];

    MmioWrite32 (MacDriver->BaseAddr + Queue->RBQP, (UINT32)Queue->RxRingDma);
    if ((MacDriver->HwDmaCap & HW_DMA_CAP_64B) != 0) {
      MmioWrite32 (MacDriver->BaseAddr + Queue->RBQPH, (UINT32)(Queue->RxRingDma >> 32));
    }

    MmioWrite32 (MacDriver->BaseAddr + Queue->TBQP, (UINT32)Queue->TxRingDma);
    if ((MacDriver->HwDmaCap & HW_DMA_CAP_64B) != 0) {
      MmioWrite32 (MacDriver->BaseAddr + Queue->TBQPH, (UINT32)(Queue->TxRingDma >> 32));
    }
  }
}

/* --------------------------------------------------------------------------
 * DMA Ring & Buffer Allocation / Teardown / Fill
 * -------------------------------------------------------------------------- */

STATIC
VOID
GmacFreeConsistent (
  IN MAC_DRIVER  *MacDriver
  )
{
  UINT32         QueueIdx;
  UINT32         Idx;
  GMAC_QUEUE     *Queue;
  GMAC_BUF_INFO  *RxSkb;
  UINT32         RingBytes;

  for (QueueIdx = 0; QueueIdx < MacDriver->NumQueues; QueueIdx++) {
    Queue = &MacDriver->Queues[QueueIdx];
    if (Queue->RxSkb != NULL) {
      for (Idx = 0; Idx < MacDriver->RxRingSize; Idx++) {
        RxSkb = &Queue->RxSkb[Idx];
        if (RxSkb->Mapping != NULL) {
          DmaUnmap (RxSkb->Mapping);
          RxSkb->Mapping = NULL;
        }

        if (RxSkb->Buf != NULL) {
          DmaFreeBuffer (EFI_SIZE_TO_PAGES (MacDriver->RxBufferSize), RxSkb->Buf);
          RxSkb->Length = 0;
          RxSkb->Buf    = NULL;
        }
      }

      FreePool (Queue->RxSkb);
      Queue->RxSkb = NULL;
    }
  }

  for (QueueIdx = 0; QueueIdx < MacDriver->NumQueues; QueueIdx++) {
    Queue = &MacDriver->Queues[QueueIdx];

    if (Queue->TxSkb != NULL) {
      FreePool (Queue->TxSkb);
      Queue->TxSkb = NULL;
    }

    if (Queue->TxRing != NULL) {
      if (Queue->TxRingMapping != NULL) {
        DmaUnmap (Queue->TxRingMapping);
        Queue->TxRingMapping = NULL;
      }

      RingBytes = GmacDmaDescSize (MacDriver->HwDmaCap) * MacDriver->TxRingSize +
                  MacDriver->TxBdRdPrefetch;
      DmaFreeBuffer (EFI_SIZE_TO_PAGES (RingBytes), Queue->TxRing);
      Queue->TxRing = NULL;
    }

    if (Queue->RxRing != NULL) {
      if (Queue->RxRingMapping != NULL) {
        DmaUnmap (Queue->RxRingMapping);
        Queue->RxRingMapping = NULL;
      }

      RingBytes = GmacDmaDescSize (MacDriver->HwDmaCap) * MacDriver->RxRingSize +
                  MacDriver->RxBdRdPrefetch;
      DmaFreeBuffer (EFI_SIZE_TO_PAGES (RingBytes), Queue->RxRing);
      Queue->RxRing = NULL;
    }
  }
}

STATIC
EFI_STATUS
GmacAllocConsistent (
  IN MAC_DRIVER  *MacDriver
  )
{
  EFI_STATUS  Status;
  UINT32      QueueIdx;
  GMAC_QUEUE  *Queue;
  UINTN       Size;
  UINTN       Pages;

  for (QueueIdx = 0; QueueIdx < MacDriver->NumQueues; QueueIdx++) {
    Queue = &MacDriver->Queues[QueueIdx];

    /* Allocate and map TX descriptor ring */
    Size   = (UINTN)GmacDmaDescSize (MacDriver->HwDmaCap) * MacDriver->TxRingSize + MacDriver->TxBdRdPrefetch;
    Pages  = EFI_SIZE_TO_PAGES (Size);
    Status = DmaAllocateBuffer (EfiBootServicesData, Pages, (VOID **)&Queue->TxRing);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a: fail to allocate Tx ring DMA buffer, %r\n", __func__, Status));
      Queue->TxRing = NULL;
      goto ErrOut;
    }

    Size = EFI_PAGES_TO_SIZE (Pages);
    ZeroMem (Queue->TxRing, Size);

    Status = DmaMap (
               MapOperationBusMasterCommonBuffer,
               Queue->TxRing,
               &Size,
               &Queue->TxRingDma,
               &Queue->TxRingMapping
               );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a: Tx ring buffer DMA mapping error, %r\n", __func__, Status));
      Queue->TxRingMapping = NULL;
      goto ErrOut;
    }

    Queue->TxSkb = AllocateZeroPool (sizeof (GMAC_BUF_INFO) * MacDriver->TxRingSize);
    if (Queue->TxSkb == NULL) {
      goto ErrOut;
    }

    DEBUG ((DEBUG_INFO, "allocated %d Tx socket buffer entries at %p\n", MacDriver->TxRingSize, Queue->TxSkb));

    /* Allocate and map RX descriptor ring */
    Size   = (UINTN)GmacDmaDescSize (MacDriver->HwDmaCap) * MacDriver->RxRingSize + MacDriver->RxBdRdPrefetch;
    Pages  = EFI_SIZE_TO_PAGES (Size);
    Status = DmaAllocateBuffer (EfiBootServicesData, Pages, (VOID **)&Queue->RxRing);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a: fail to allocate Rx ring DMA buffer, %r\n", __func__, Status));
      Queue->RxRing = NULL;
      goto ErrOut;
    }

    Size = EFI_PAGES_TO_SIZE (Pages);
    ZeroMem (Queue->RxRing, Size);

    Status = DmaMap (
               MapOperationBusMasterCommonBuffer,
               Queue->RxRing,
               &Size,
               &Queue->RxRingDma,
               &Queue->RxRingMapping
               );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a: Rx ring buffer DMA mapping error, %r\n", __func__, Status));
      Queue->RxRingMapping = NULL;
      goto ErrOut;
    }

    Queue->RxSkb = AllocateZeroPool (sizeof (GMAC_BUF_INFO) * MacDriver->RxRingSize);
    if (Queue->RxSkb == NULL) {
      goto ErrOut;
    }

    DEBUG ((DEBUG_INFO, "allocated %d Rx socket buffer entries at %p\n", MacDriver->RxRingSize, Queue->RxSkb));
  }

  return EFI_SUCCESS;

ErrOut:
  GmacFreeConsistent (MacDriver);
  return EFI_OUT_OF_RESOURCES;
}

STATIC
VOID
GmacRxFill (
  IN MAC_DRIVER  *MacDriver
  )
{
  EFI_STATUS        Status;
  UINT32            QueueIdx;
  UINT32            Idx;
  GMAC_QUEUE        *Queue;
  GMAC_DMA_DESC     *Desc;
  GMAC_DMA_DESC_64  *Desc64;
  GMAC_BUF_INFO     *RxSkb;
  UINT32            Entry;
  UINTN             Pages;
  UINTN             Size;
  PHYSICAL_ADDRESS  DmaAddr;

  for (QueueIdx = 0; QueueIdx < MacDriver->NumQueues; QueueIdx++) {
    Queue = &MacDriver->Queues[QueueIdx];
    Desc  = NULL;

    /* Initialize TX descriptor ring (CPU-owned) */
    for (Idx = 0; Idx < MacDriver->TxRingSize; Idx++) {
      Desc = GmacTxDesc (Queue, Idx);
      if ((MacDriver->HwDmaCap & HW_DMA_CAP_64B) != 0) {
        Desc64        = (GMAC_DMA_DESC_64 *)(Desc + 1);
        Desc64->Addrh = 0;
        ArmDataMemoryBarrier ();
      }

      Desc->Addr = 0;
      Desc->Ctrl = GEM_TXCTRL_USED;
    }

    if (Desc != NULL) {
      Desc->Ctrl |= GEM_TXCTRL_WRAP;
    }

    Queue->TxHead         = 0;
    Queue->TxTail         = 0;
    Queue->RxPreparedHead = 0;
    Queue->RxTail         = 0;

    /* Allocate and fill RX buffers & descriptors */
    while (Queue->RxPreparedHead < MacDriver->RxRingSize) {
      Entry = Queue->RxPreparedHead & (MacDriver->RxRingSize - 1);
      ArmDataSynchronizationBarrier ();
      Desc  = GmacRxDesc (Queue, Entry);
      RxSkb = &Queue->RxSkb[Entry];

      if (RxSkb->Buf == NULL) {
        Size   = MacDriver->RxBufferSize;
        Pages  = EFI_SIZE_TO_PAGES (Size);
        Status = DmaAllocateBuffer (EfiBootServicesData, Pages, &RxSkb->Buf);
        if (EFI_ERROR (Status)) {
          DEBUG ((DEBUG_ERROR, "%a: fail to allocate DMA Rx buffer, %r\n", __func__, Status));
          RxSkb->Buf = NULL;
          break;
        }

        Size   = EFI_PAGES_TO_SIZE (Pages);
        Status = DmaMap (
                   MapOperationBusMasterCommonBuffer,
                   RxSkb->Buf,
                   &Size,
                   &RxSkb->DmaAddr,
                   &RxSkb->Mapping
                   );
        if (EFI_ERROR (Status)) {
          DEBUG ((DEBUG_ERROR, "%a: Rx buffer DMA mapping error, %r\n", __func__, Status));
          RxSkb->Mapping = NULL;
          break;
        }

        RxSkb->Length = (UINT32)Size;
        DmaAddr       = RxSkb->DmaAddr;
        if (Entry == (MacDriver->RxRingSize - 1)) {
          DmaAddr |= GEM_RXADDR_WRAP;
        }

        Desc->Ctrl = 0;
        ArmDataMemoryBarrier ();

        if ((MacDriver->HwDmaCap & HW_DMA_CAP_64B) != 0) {
          Desc64        = (GMAC_DMA_DESC_64 *)(Desc + 1);
          Desc64->Addrh = (UINT32)(DmaAddr >> 32);
          ArmDataMemoryBarrier ();
        }

        Desc->Addr = (UINT32)DmaAddr;
      }

      Queue->RxPreparedHead++;
    }

    ArmDataSynchronizationBarrier ();
  }
}

/* --------------------------------------------------------------------------
 * TX & RX Data Path
 * -------------------------------------------------------------------------- */

STATIC
VOID
GmacTxUnmap (
  IN GMAC_BUF_INFO  *TxSkb
  )
{
  if (TxSkb->Mapping != NULL) {
    DmaUnmap (TxSkb->Mapping);
    TxSkb->Mapping = NULL;
    if (TxSkb->Buf != NULL) {
      DmaFreeBuffer (EFI_SIZE_TO_PAGES (TxSkb->Length), TxSkb->Buf);
      TxSkb->Buf = NULL;
    }

    if (TxSkb->DmaAddr != 0) {
      TxSkb->DmaAddr = 0;
    }
  }
}

STATIC
EFI_STATUS
GmacTxMap (
  IN GMAC_QUEUE  *Queue,
  IN VOID        *Buffer,
  IN UINTN       BufferSize
  )
{
  EFI_STATUS        Status;
  MAC_DRIVER        *MacDriver;
  UINT32            Entry;
  UINT32            Remaining;
  UINT32            ChunkLen;
  UINTN             Pages;
  UINTN             MapSize;
  UINT8             *SrcPtr;
  GMAC_BUF_INFO     *TxSkb;
  GMAC_DMA_DESC     *Desc;
  GMAC_DMA_DESC_64  *Desc64;
  UINT32            Idx;
  UINT32            Ctrl;
  BOOLEAN           IsLastFrag;

  MacDriver = Queue->MacDriver;
  Entry     = Queue->TxHead;
  Remaining = (UINT32)BufferSize;
  SrcPtr    = (UINT8 *)Buffer;
  TxSkb     = NULL;

  while (Remaining > 0) {
    TxSkb    = GmacTxSkb (Queue, Entry);
    ChunkLen = (Remaining > MacDriver->MaxTxLength) ? MacDriver->MaxTxLength : Remaining;
    Pages    = EFI_SIZE_TO_PAGES (ChunkLen);

    Status = DmaAllocateBuffer (EfiBootServicesData, Pages, &TxSkb->Buf);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a: fail to allocate Tx DMA buffer, %r\n", __func__, Status));
      TxSkb->Buf = NULL;
      goto MapErr;
    }

    CopyMem (TxSkb->Buf, SrcPtr, ChunkLen);

    MapSize = ChunkLen;
    Status  = DmaMap (
                MapOperationBusMasterCommonBuffer,
                TxSkb->Buf,
                &MapSize,
                &TxSkb->DmaAddr,
                &TxSkb->Mapping
                );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a: Tx buffer DMA mapping error, %r\n", __func__, Status));
      TxSkb->Mapping = NULL;
      goto MapErr;
    }

    TxSkb->LastFrag = FALSE;
    TxSkb->Length   = ChunkLen;
    SrcPtr         += ChunkLen;
    Remaining      -= ChunkLen;
    Entry++;
  }

  if (TxSkb == NULL) {
    DEBUG ((DEBUG_ERROR, "%a: empty socket buffer\n", __func__));
    return EFI_DEVICE_ERROR;
  }

  TxSkb->LastFrag = TRUE;

  /* Mark sentinel descriptor after new chain as CPU-owned */
  Desc = GmacTxDesc (Queue, Entry);
  Ctrl = GEM_TXCTRL_USED;
  if ((Entry & (MacDriver->TxRingSize - 1)) == (MacDriver->TxRingSize - 1)) {
    Ctrl |= GEM_TXCTRL_WRAP;
  }

  Desc->Ctrl = Ctrl;

  /* Populate descriptors in reverse order so DMA sees valid chain atomically */
  IsLastFrag = TRUE;
  Idx        = Entry;
  do {
    Idx--;
    TxSkb = GmacTxSkb (Queue, Idx);
    Desc  = GmacTxDesc (Queue, Idx);

    Ctrl = TxSkb->Length;
    if (IsLastFrag) {
      Ctrl |= GEM_TXCTRL_LAST;
    }

    if ((Idx & (MacDriver->TxRingSize - 1)) == (MacDriver->TxRingSize - 1)) {
      Ctrl |= GEM_TXCTRL_WRAP;
    }

    if (Idx == Queue->TxHead) {
      Ctrl &= ~GEM_TXCTRL_NOCRC;
    }

    if ((MacDriver->HwDmaCap & HW_DMA_CAP_64B) != 0) {
      Desc64        = (GMAC_DMA_DESC_64 *)(Desc + 1);
      Desc64->Addrh = (UINT32)(TxSkb->DmaAddr >> 32);
      ArmDataMemoryBarrier ();
    }

    Desc->Addr = (UINT32)TxSkb->DmaAddr;
    ArmDataMemoryBarrier ();
    Desc->Ctrl = Ctrl;

    IsLastFrag = FALSE;
  } while (Idx != Queue->TxHead);

  Queue->TxHead = Entry;
  ArmDataMemoryBarrier ();

  return EFI_SUCCESS;

MapErr:
  DEBUG ((DEBUG_ERROR, "%a: Tx DMA map failed\n", __func__));
  for (Idx = Queue->TxHead; Idx != Entry; Idx++) {
    GmacTxUnmap (GmacTxSkb (Queue, Idx));
  }

  return EFI_DEVICE_ERROR;
}

STATIC
VOID
GmacTxErrorHandle (
  IN GMAC_QUEUE  *Queue
  )
{
  MAC_DRIVER        *MacDriver;
  UINT32            QueueNum;
  UINT32            Timeout;
  UINT32            Tail;
  GMAC_DMA_DESC     *Desc;
  GMAC_DMA_DESC_64  *Desc64;
  GMAC_BUF_INFO     *TxSkb;
  UINT32            Ctrl;
  BOOLEAN           HasError;
  UINT32            Tsr;

  MacDriver = Queue->MacDriver;
  QueueNum  = (UINT32)(Queue - &MacDriver->Queues[0]);

  DEBUG ((DEBUG_INFO, "queue %u, Tx tail %u, Tx head %u\n", QueueNum, Queue->TxTail, Queue->TxHead));

  /* Halt TX and wait for TGO to clear */
  MmioOr32 (MacDriver->BaseAddr + GEM_NCR, GEM_NCR_THALT);
  for (Timeout = 10; Timeout > 0; Timeout--) {
    if ((MmioRead32 (MacDriver->BaseAddr + GEM_TSR) & GEM_TSR_TGO) == 0) {
      break;
    }

    MicroSecondDelay (250);
  }

  if (Timeout == 0) {
    DEBUG ((DEBUG_ERROR, "%a: halt Tx timed out\n", __func__));
  }

  /* Drain and release all pending TX descriptors */
  Tail = Queue->TxTail;
  while (Tail != Queue->TxHead) {
    Desc  = GmacTxDesc (Queue, Tail);
    Ctrl  = Desc->Ctrl;
    TxSkb = GmacTxSkb (Queue, Tail);

    HasError = ((Ctrl & GEM_TXCTRL_TX_ERR_EXHAUST) != 0);
    if ((Ctrl & GEM_TXCTRL_USED) != 0) {
      if (!HasError) {
        Queue->TxPackets++;
        Queue->TxBytes += TxSkb->Length;
      }

      while (!TxSkb->LastFrag) {
        GmacTxUnmap (TxSkb);
        Tail++;
        TxSkb = GmacTxSkb (Queue, Tail);
        if (!HasError) {
          Queue->TxBytes += TxSkb->Length;
        }
      }

      GmacTxUnmap (TxSkb);
      Tail++;
    } else {
      if (HasError) {
        DEBUG ((DEBUG_ERROR, "%a: Tx buffers exhausted mid-frame\n", __func__));
      }

      Desc->Ctrl = Ctrl | GEM_TXCTRL_USED;
      GmacTxUnmap (TxSkb);
      Tail++;
    }
  }

  /* Reset TX ring head descriptor and reload queue base pointer */
  Desc = GmacTxDesc (Queue, 0);
  if ((MacDriver->HwDmaCap & HW_DMA_CAP_64B) != 0) {
    Desc64        = (GMAC_DMA_DESC_64 *)(Desc + 1);
    Desc64->Addrh = 0;
    ArmDataMemoryBarrier ();
  }

  Desc->Addr = 0;
  Desc->Ctrl = GEM_TXCTRL_USED;
  ArmDataSynchronizationBarrier ();

  MmioWrite32 (MacDriver->BaseAddr + Queue->TBQP, (UINT32)Queue->TxRingDma);
  if ((MacDriver->HwDmaCap & HW_DMA_CAP_64B) != 0) {
    MmioWrite32 (MacDriver->BaseAddr + Queue->TBQPH, (UINT32)(Queue->TxRingDma >> 32));
  }

  Queue->TxHead = 0;
  Queue->TxTail = 0;

  Tsr = MmioRead32 (MacDriver->BaseAddr + GEM_TSR);
  MmioWrite32 (MacDriver->BaseAddr + GEM_TSR, Tsr);

  MmioWrite32 (MacDriver->BaseAddr + Queue->IER, GEM_TX_INT_MASK);
  MmioOr32 (MacDriver->BaseAddr + GEM_NCR, GEM_NCR_TSTART);
}

STATIC
EFI_STATUS
GmacTransferHandleLoop (
  IN GMAC_QUEUE  *Queue
  )
{
  MAC_DRIVER     *MacDriver;
  UINT32         StatusReg;
  UINT32         Retries;
  UINT32         Head;
  UINT32         Tail;
  UINT32         Packets;
  GMAC_DMA_DESC  *Desc;
  GMAC_BUF_INFO  *TxSkb;
  BOOLEAN        LastFrag;
  UINT32         Ncr;
  UINT32         QueueIdx;
  UINT32         HwIdx;
  UINT32         HeadIdx;

  MacDriver = Queue->MacDriver;
  StatusReg = 0;

  for (Retries = 3000; Retries > 0; Retries--) {
    StatusReg = MmioRead32 (MacDriver->BaseAddr + Queue->ISR);
    MicroSecondDelay (10);
    if ((StatusReg & GEM_INT_TCOMP) != 0) {
      break;
    }
  }

  if (Retries == 0) {
    DEBUG ((DEBUG_ERROR, "%a: IRQ status 0x%x, Tx complete status bit not set\n", __func__, StatusReg));
    return EFI_NOT_READY;
  }

  while ((StatusReg & GEM_TX_INT_MASK) != 0) {
    if ((StatusReg & (GEM_INT_TCOMP | GEM_INT_TXUBR)) != 0) {
      DEBUG ((DEBUG_NET, "transmit handler\n"));
      MmioWrite32 (MacDriver->BaseAddr + Queue->IDR, GEM_INT_TCOMP);

      if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
        MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_INT_TCOMP | GEM_INT_TXUBR);
        MmioWrite32 (MacDriver->BaseAddr + GEM_TSR, GEM_TSR_UBR | GEM_TSR_COMP);
      }

      if ((StatusReg & GEM_INT_TXUBR) != 0) {
        Queue->TxRestart = TRUE;
        ArmDataSynchronizationBarrier ();
      }

      Head    = Queue->TxHead;
      Tail    = Queue->TxTail;
      Packets = 0;

      while ((Packets < GMAC_TX_RING_SIZE) && (Tail != Head)) {
        Desc = GmacTxDesc (Queue, Tail);
        ArmDataSynchronizationBarrier ();
        if ((Desc->Ctrl & GEM_TXCTRL_USED) == 0) {
          break;
        }

        do {
          TxSkb    = GmacTxSkb (Queue, Tail);
          LastFrag = TxSkb->LastFrag;
          if (TxSkb->Buf != NULL) {
            Queue->TxBytes += TxSkb->Length;
          }

          if (LastFrag) {
            Queue->TxPackets++;
            Packets++;
          }

          GmacTxUnmap (TxSkb);
          Tail++;
        } while (!LastFrag);
      }

      Queue->TxTail = Tail;
      ArmDataMemoryBarrier ();

      if (Queue->TxRestart) {
        Queue->TxRestart = FALSE;
        DEBUG ((DEBUG_NET, "Tx restart\n"));
        if (Queue->TxHead != Queue->TxTail) {
          HwIdx = (MmioRead32 (MacDriver->BaseAddr + Queue->TBQP) /
                   GmacDmaDescSize (MacDriver->HwDmaCap)) &
                  (MacDriver->TxRingSize - 1);
          HwIdx   = GmacDmaDescIdx (MacDriver->HwDmaCap, HwIdx);
          HeadIdx = GmacDmaDescIdx (MacDriver->HwDmaCap, Queue->TxHead & (MacDriver->TxRingSize - 1));
          if (HwIdx != HeadIdx) {
            MmioOr32 (MacDriver->BaseAddr + GEM_NCR, GEM_NCR_TSTART);
          }
        }
      }

      MmioWrite32 (MacDriver->BaseAddr + Queue->IER, GEM_INT_TCOMP);
    }

    if ((StatusReg & GEM_TX_ERR_MASK) != 0) {
      DEBUG ((DEBUG_INFO, "transmit error handler\n"));
      MmioWrite32 (MacDriver->BaseAddr + Queue->IDR, GEM_TX_INT_MASK);
      GmacTxErrorHandle (Queue);

      if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
        MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_TX_ERR_MASK);
      }

      DEBUG ((DEBUG_ERROR, "%a: Tx error happen, IRQ status 0x%x\n", __func__, StatusReg));
      return EFI_DEVICE_ERROR;
    }

    if ((StatusReg & GEM_INT_RXUBR) != 0) {
      DEBUG ((DEBUG_INFO, "Rx used bit read handler\n"));
      Ncr = MmioRead32 (MacDriver->BaseAddr + GEM_NCR);
      MmioWrite32 (MacDriver->BaseAddr + GEM_NCR, Ncr & ~GEM_NCR_RE);
      ArmDataSynchronizationBarrier ();
      MmioWrite32 (MacDriver->BaseAddr + GEM_NCR, Ncr | GEM_NCR_RE);
      if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
        MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_INT_RXUBR);
      }
    }

    if ((StatusReg & GEM_INT_RXOVR) != 0) {
      DEBUG ((DEBUG_INFO, "recive overrun handler\n"));
      MacDriver->RxOverrunCount++;
      if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
        MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_INT_RXOVR);
      }
    }

    if ((StatusReg & GEM_INT_HRESP) != 0) {
      DEBUG ((DEBUG_INFO, "HRESP error handler\n"));
      for (QueueIdx = 0; QueueIdx < MacDriver->NumQueues; QueueIdx++) {
        MmioWrite32 (
          MacDriver->BaseAddr + MacDriver->Queues[QueueIdx].IDR,
          MacDriver->RxIrqMask | GEM_COMMON_INT_MASK
          );
      }

      Ncr = MmioRead32 (MacDriver->BaseAddr + GEM_NCR) & ~(GEM_NCR_RE | GEM_NCR_TE);
      MmioWrite32 (MacDriver->BaseAddr + GEM_NCR, Ncr);

      GmacRxFill (MacDriver);
      GmacSetQueueBase (MacDriver);

      for (QueueIdx = 0; QueueIdx < MacDriver->NumQueues; QueueIdx++) {
        MmioWrite32 (
          MacDriver->BaseAddr + MacDriver->Queues[QueueIdx].IER,
          MacDriver->RxIrqMask | GEM_COMMON_INT_MASK
          );
      }

      MmioWrite32 (MacDriver->BaseAddr + GEM_NCR, Ncr | GEM_NCR_RE | GEM_NCR_TE);
      DEBUG ((DEBUG_ERROR, "%a: DMA bus error, HRESP not OK\n", __func__));

      if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
        MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_INT_HRESP);
      }
    }

    MicroSecondDelay (10);
    StatusReg = MmioRead32 (MacDriver->BaseAddr + Queue->ISR);
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
GmacStartTransfer (
  IN GMAC_QUEUE  *Queue,
  IN VOID        *Buffer,
  IN UINTN       BufferSize
  )
{
  EFI_STATUS  Status;
  MAC_DRIVER  *MacDriver;
  UINT32      FreeCount;
  UINTN       Needed;

  MacDriver = Queue->MacDriver;
  FreeCount = (Queue->TxTail - 1 - Queue->TxHead) & (MacDriver->TxRingSize - 1);
  Needed    = (BufferSize - 1 + MacDriver->MaxTxLength) / MacDriver->MaxTxLength;

  if (FreeCount < Needed) {
    DEBUG ((
      DEBUG_ERROR,
      "%a: no free space on queue, Tx Head %u, Tx Tail %u\n",
      __func__,
      Queue->TxHead,
      Queue->TxTail
      ));
    return EFI_DEVICE_ERROR;
  }

  Status = GmacTxMap (Queue, Buffer, BufferSize);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  MmioOr32 (MacDriver->BaseAddr + GEM_NCR, GEM_NCR_TSTART);

  FreeCount = (Queue->TxTail - 1 - Queue->TxHead) & (MacDriver->TxRingSize - 1);
  if (FreeCount == 0) {
    DEBUG ((
      DEBUG_INFO,
      "no free space on queue, Tx head %u, Tx tail %u, Tx ring size %u\n",
      Queue->TxHead,
      Queue->TxTail,
      MacDriver->TxRingSize
      ));
  }

  return GmacTransferHandleLoop (Queue);
}

STATIC
BOOLEAN
GmacRx (
  IN  GMAC_QUEUE  *Queue,
  OUT VOID        *Buffer,
  IN  UINTN       BufferSize,
  OUT UINTN       *BytesReceived
  )
{
  MAC_DRIVER     *MacDriver;
  UINTN          Remaining;
  BOOLEAN        Received;
  UINT32         Entry;
  GMAC_DMA_DESC  *Desc;
  UINT32         Ctrl;
  GMAC_BUF_INFO  *RxSkb;
  UINTN          FrameLen;

  MacDriver      = Queue->MacDriver;
  Remaining      = BufferSize;
  Received       = FALSE;
  *BytesReceived = 0;

  while ((Remaining > 0) && !Received) {
    Entry = Queue->RxTail & (MacDriver->RxRingSize - 1);
    Desc  = GmacRxDesc (Queue, Entry);
    ArmDataSynchronizationBarrier ();

    if ((Desc->Addr & GEM_RXADDR_USED) == 0) {
      MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_INT_RCOMP);
      Received = FALSE;
      break;
    }

    ArmDataMemoryBarrier ();
    Ctrl = Desc->Ctrl;
    Queue->RxTail++;

    if ((Ctrl & GEM_RXCTRL_WHOLE_FRAME) != GEM_RXCTRL_WHOLE_FRAME) {
      DEBUG ((DEBUG_ERROR, "%a: not whole frame pointed by descriptor\n", __func__));
      Queue->RxDropped++;
      Received = TRUE;
      break;
    }

    RxSkb = &Queue->RxSkb[Entry];
    if (RxSkb->Buf == NULL) {
      DEBUG ((DEBUG_ERROR, "%a: inconsistent Rx descriptor chain\n", __func__));
      Queue->RxDropped++;
      Received = TRUE;
      break;
    }

    FrameLen = Ctrl & MacDriver->RxFrmLenMask;
    if (FrameLen > Remaining) {
      DEBUG ((
        DEBUG_INFO,
        "buffer (size %u) is too small, %u bytes lost\n",
        (UINT32)Remaining,
        (UINT32)(FrameLen - Remaining)
        ));
      FrameLen = Remaining;
    }

    *BytesReceived += FrameLen;
    Remaining      -= FrameLen;

    DEBUG ((
      DEBUG_NET,
      "entry %u (addr %llx, len %u)\n",
      Entry,
      (UINT64)(UINTN)RxSkb->Buf,
      (UINT32)FrameLen
      ));

    CopyMem (Buffer, RxSkb->Buf, FrameLen);

    Queue->RxPackets++;
    Queue->RxBytes += RxSkb->Length;
    Received        = TRUE;
  }

  /* Replenish consumed RX descriptors back to DMA */
  while (((Queue->RxTail - 1 - Queue->RxPreparedHead) & (MacDriver->RxRingSize - 1)) != 0) {
    Entry = Queue->RxPreparedHead & (MacDriver->RxRingSize - 1);
    ArmDataSynchronizationBarrier ();
    Desc       = GmacRxDesc (Queue, Entry);
    Desc->Ctrl = 0;
    ArmDataMemoryBarrier ();
    Desc->Addr &= ~GEM_RXADDR_USED;
    Queue->RxPreparedHead++;
  }

  ArmDataSynchronizationBarrier ();
  return Received;
}

STATIC
VOID
GmacGetStatistic (
  IN  MAC_DRIVER              *MacDriver,
  OUT EFI_NETWORK_STATISTICS  *Stats
  )
{
  UINTN   BaseAddr;
  UINT32  Scf;
  UINT32  Mcf;
  UINT32  Ecol;
  UINT32  Lcol;

  DEBUG ((DEBUG_INFO, "MAC: %a\n", __func__));

  BaseAddr = MacDriver->BaseAddr;

  Stats->RxTotalFrames     = MacDriver->Queues[0].RxPackets;
  Stats->RxUndersizeFrames = MmioRead32 (BaseAddr + GEM_USIZEFRMS) & 0x3FFU;
  Stats->RxOversizeFrames  = MmioRead32 (BaseAddr + GEM_OSIZEFRMS) & 0x3FFU;
  Stats->RxBroadcastFrames = MmioRead32 (BaseAddr + GEM_BCFRMRX);
  Stats->RxMulticastFrames = MmioRead32 (BaseAddr + GEM_MCFRMRX);

  /*
   * Intentional bug fix over stock: stock erroneously added GEM_OCTRXLO to
   * Stats->TxTotalBytes instead of Stats->RxTotalBytes before overwriting
   * TxTotalBytes below.
   */
  Stats->RxTotalBytes = ((UINT64)MmioRead32 (BaseAddr + GEM_OCTRXHI) << 32) +
                        MmioRead32 (BaseAddr + GEM_OCTRXLO);

  Stats->RxGoodFrames     = MmioRead32 (BaseAddr + GEM_FRMRXOK);
  Stats->RxCrcErrorFrames = MmioRead32 (BaseAddr + GEM_FCSE) & 0x3FFU;
  Stats->RxDroppedFrames  = MacDriver->Queues[0].RxDropped;
  Stats->TxTotalFrames    = MacDriver->Queues[0].TxPackets;
  Stats->TxGoodFrames     = MmioRead32 (BaseAddr + GEM_FRMTXOK);
  Stats->TxBroadcastFrames = MmioRead32 (BaseAddr + GEM_BCFRMTX);
  Stats->TxMulticastFrames = MmioRead32 (BaseAddr + GEM_MCFRMTX);
  Stats->TxTotalBytes     = ((UINT64)MmioRead32 (BaseAddr + GEM_OCTTXHI) << 32) +
                            MmioRead32 (BaseAddr + GEM_OCTTXLO);

  Scf  = MmioRead32 (BaseAddr + GEM_SCF) & 0x3FFFFU;
  Mcf  = MmioRead32 (BaseAddr + GEM_MCF) & 0x3FFFFU;
  Ecol = MmioRead32 (BaseAddr + GEM_ECOL) & 0x3FFU;
  Lcol = MmioRead32 (BaseAddr + GEM_LCOL) & 0x3FFU;

  Stats->Collisions = (UINT64)(Scf + Mcf + Ecol + Lcol);
}

/* --------------------------------------------------------------------------
 * Controller Open & Initialization
 * -------------------------------------------------------------------------- */

STATIC
EFI_STATUS
GmacOpen (
  IN MAC_DRIVER  *MacDriver
  )
{
  EFI_STATUS  Status;
  UINTN       BaseAddr;
  UINT32      Dcfg1;
  UINT32      Dcfg6;
  UINT32      Dcfg10;
  UINT32      QueueMask;
  UINT32      TmpMask;
  UINT32      QueueIdx;
  UINT32      Val;
  UINT32      Dbw;
  UINT32      Ncfgr;
  UINT32      DmaCfg;
  UINT32      RxBufSizeUnits;
  UINT32      PrefetchVal;
  GMAC_QUEUE  *Queue;

  BaseAddr = MacDriver->BaseAddr;
  DEBUG ((DEBUG_INFO, "MAC: host base address 0x%x\n", (UINT32)BaseAddr));

  /* Probe register bus endianness */
  MmioWrite32 (BaseAddr + GEM_NCR, GEM_NCR_LLB);
  Val = MmioRead8 (BaseAddr + GEM_NCR);
  MmioWrite32 (BaseAddr + GEM_NCR, 0);
  MacDriver->IsLittleEndian = (Val == GEM_NCR_LLB);

  /* Determine enabled queues and configure TX queue segment allocation */
  Dcfg6     = MmioRead32 (BaseAddr + GEM_DCFG6);
  QueueMask = ((Dcfg6 & 0xFFFFU) | 0x1U) & MacDriver->QueueEnMap;

  if (MacDriver->QueueSegmentNum[0] <= 4) {
    Val = MmioRead32 (BaseAddr + GEM_TX_Q_SEG_ALLOC_Q0TO7);
    Val = (Val & ~0x7U) | MacDriver->QueueSegmentNum[0];
    MmioWrite32 (BaseAddr + GEM_TX_Q_SEG_ALLOC_Q0TO7, Val);
  }

  for (QueueIdx = 1; QueueIdx < GMAC_MAX_QUEUES; QueueIdx++) {
    if ((QueueMask & (1U << QueueIdx)) != 0) {
      if (MacDriver->QueueSegmentNum[QueueIdx] <= 4) {
        Val = MmioRead32 (BaseAddr + GEM_TX_Q_SEG_ALLOC_Q0TO7);
        Val = (Val & ~(0x7U << (QueueIdx * 4))) |
              ((UINT32)MacDriver->QueueSegmentNum[QueueIdx] << (QueueIdx * 4));
        MmioWrite32 (BaseAddr + GEM_TX_Q_SEG_ALLOC_Q0TO7, Val);
      }
    } else {
      MmioOr32 (BaseAddr + GEM_TBQPQ (QueueIdx), BIT0);
      MmioOr32 (BaseAddr + GEM_RBQPQ (QueueIdx), BIT0);
    }
  }

  MacDriver->QueueMask = QueueMask;
  MacDriver->NumQueues = 0;
  TmpMask              = QueueMask;
  while (TmpMask != 0) {
    MacDriver->NumQueues++;
    TmpMask >>= 1;
  }

  DEBUG ((DEBUG_INFO, "MAC: queue number %u, queue mask 0x%x\n", MacDriver->NumQueues, MacDriver->QueueMask));

  /* Detect hardware capabilities from DCFG1 / DCFG6 / DCFG10 */
  Dcfg1 = MmioRead32 (BaseAddr + GEM_DCFG1);
  MacDriver->Caps = GMAC_CAPS_IS_GEM | GMAC_CAPS_JUMBO | GMAC_CAPS_BD_RD_PREFETCH;
  if ((Dcfg1 & GEM_DCFG1_IRQCOR) == 0) {
    MacDriver->Caps |= GMAC_CAPS_ISR_CLEAR_ON_WRITE;
  }

  Dcfg6 = MmioRead32 (BaseAddr + GEM_DCFG6);
  if ((Dcfg6 & GEM_DCFG6_DAW64) != 0) {
    MacDriver->HwDmaCap |= HW_DMA_CAP_64B;
  }

  MacDriver->DmaBurstLength = GMAC_DMA_BURST_LEN;
  MacDriver->JumboMaxLen    = GMAC_JUMBO_MAX_LEN;
  MacDriver->RxIrqMask      = ((MacDriver->Caps & GMAC_CAPS_NEEDS_RSTONUBR) != 0) ?
                              (GEM_INT_RCOMP | GEM_INT_RXUBR | GEM_INT_RXOVR) :
                              (GEM_INT_RCOMP | GEM_INT_RXOVR);

  if ((MacDriver->Caps & GMAC_CAPS_BD_RD_PREFETCH) != 0) {
    Dcfg10      = MmioRead32 (BaseAddr + GEM_DCFG10);
    PrefetchVal = (Dcfg10 >> GEM_DCFG10_RXBD_SHIFT) & 0xFU;
    if (PrefetchVal != 0) {
      MacDriver->RxBdRdPrefetch = (2U << (PrefetchVal - 1)) * GmacDmaDescSize (MacDriver->HwDmaCap);
    }

    Dcfg10      = MmioRead32 (BaseAddr + GEM_DCFG10);
    PrefetchVal = (Dcfg10 >> GEM_DCFG10_TXBD_SHIFT) & 0xFU;
    if (PrefetchVal != 0) {
      MacDriver->TxBdRdPrefetch = (2U << (PrefetchVal - 1)) * GmacDmaDescSize (MacDriver->HwDmaCap);
    }
  }

  MacDriver->PhyInterface = PHY_INTERFACE_RGMII;
  MacDriver->RxRingSize   = GMAC_RX_RING_SIZE;
  MacDriver->TxRingSize   = GMAC_TX_RING_SIZE;

  /* Map register offsets for each enabled queue */
  for (QueueIdx = 0; QueueIdx < GMAC_MAX_QUEUES; QueueIdx++) {
    if ((MacDriver->QueueMask & (1U << QueueIdx)) == 0) {
      continue;
    }

    Queue            = &MacDriver->Queues[QueueIdx];
    Queue->MacDriver = MacDriver;

    if (QueueIdx == 0) {
      Queue->ISR  = GEM_ISR;
      Queue->IER  = GEM_IER;
      Queue->IDR  = GEM_IDR;
      Queue->IMR  = GEM_IMR;
      Queue->TBQP = GEM_TBQP;
      Queue->RBQP = GEM_RBQP;
    } else {
      Queue->ISR  = GEM_ISRPQ (QueueIdx);
      Queue->IER  = GEM_IERPQ (QueueIdx);
      Queue->IDR  = GEM_IDRPQ (QueueIdx);
      Queue->IMR  = GEM_IMRPQ (QueueIdx);
      Queue->TBQP = GEM_TBQPQ (QueueIdx);
      Queue->RBQP = GEM_RBQPQ (QueueIdx);
      Queue->RBQS = GEM_RBQSQ (QueueIdx);
    }

    if ((MacDriver->HwDmaCap & HW_DMA_CAP_64B) != 0) {
      Queue->TBQPH = GEM_TBQPH;
      Queue->RBQPH = GEM_RBQPH;
    }
  }

  MacDriver->MaxTxLength = 0x3FC0;

  /* Enable management port (MDIO) and RGMII USRIO, configure initial NCFGR */
  MmioOr32 (BaseAddr + GEM_NCR, GEM_NCR_MPE);
  MmioOr32 (BaseAddr + GEM_USRIO, GEM_USRIO_MII);

  Ncfgr = GmacMdcClkDiv (MacDriver->ApbClockMHz);
  Dbw   = (MmioRead32 (BaseAddr + GEM_DCFG1) >> GEM_DCFG1_DBW_SHIFT) & GEM_DCFG1_DBW_MASK;
  if (Dbw == 2) {
    Ncfgr |= (1U << GEM_NCFGR_DBW_SHIFT);
  } else if (Dbw == 4) {
    Ncfgr |= (2U << GEM_NCFGR_DBW_SHIFT);
  }

  MmioWrite32 (BaseAddr + GEM_NCFGR, Ncfgr);

  if ((MacDriver->Caps & GMAC_CAPS_JUMBO) != 0) {
    MacDriver->RxBufferSize = GMAC_JUMBO_MAX_LEN;
    MacDriver->MaxTxLength  = GMAC_JUMBO_MAX_LEN;
  } else {
    MacDriver->RxBufferSize = GMAC_STD_BUF_SIZE;
    MacDriver->MaxTxLength  = GMAC_STD_BUF_SIZE;
  }

  Status = GmacAllocConsistent (MacDriver);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: unable to allocate DMA memory, %r\n", __func__, Status));
    return EFI_DEVICE_ERROR;
  }

  /* Quiesce hardware before configuring MAC & DMA */
  GmacStop (MacDriver);
  GmacSetMacAddress (&MacDriver->MacAddr, BaseAddr);

  /* Program NCFGR with MDC clock, FCS removal, jumbo/max frame size, and DBW */
  Ncfgr = GmacMdcClkDiv (MacDriver->ApbClockMHz);
  if ((MacDriver->Caps & GMAC_CAPS_JUMBO) != 0) {
    Ncfgr |= (GEM_NCFGR_JFRAME | GEM_NCFGR_RFCS);
  } else {
    Ncfgr |= (GEM_NCFGR_MAXFS | GEM_NCFGR_RFCS);
  }

  Dbw = (MmioRead32 (BaseAddr + GEM_DCFG1) >> GEM_DCFG1_DBW_SHIFT) & GEM_DCFG1_DBW_MASK;
  if (Dbw == 2) {
    Ncfgr |= (1U << GEM_NCFGR_DBW_SHIFT);
  } else if (Dbw == 4) {
    Ncfgr |= (2U << GEM_NCFGR_DBW_SHIFT);
  }

  MmioWrite32 (BaseAddr + GEM_NCFGR, Ncfgr);

  if (((MacDriver->Caps & GMAC_CAPS_JUMBO) != 0) && (MacDriver->JumboMaxLen != 0)) {
    MmioWrite32 (BaseAddr + GEM_JML, MacDriver->JumboMaxLen);
    MmioWrite32 (BaseAddr + GEM_PBUFTXCUTTHRU, GEM_PBUFTXCUTTHRU_VAL);
  }

  MacDriver->RxFrmLenMask = ((MacDriver->Caps & GMAC_CAPS_JUMBO) != 0) ? 0x3FFFU : 0x0FFFU;

  /* Configure DMA register and per-queue RX buffer sizes */
  RxBufSizeUnits = MacDriver->RxBufferSize >> 6;
  DmaCfg         = MmioRead32 (BaseAddr + GEM_DCFGR) & ~GEM_DCFGR_DRBS_MASK;

  for (QueueIdx = 0; QueueIdx < MacDriver->NumQueues; QueueIdx++) {
    if (QueueIdx == 0) {
      DmaCfg |= ((RxBufSizeUnits & 0xFFU) << GEM_DCFGR_DRBS_SHIFT);
    } else {
      MmioWrite32 (BaseAddr + MacDriver->Queues[QueueIdx].RBQS, RxBufSizeUnits);
    }
  }

  if (MacDriver->DmaBurstLength != 0) {
    DmaCfg = (DmaCfg & ~GEM_DCFGR_FBLDO_MASK) | MacDriver->DmaBurstLength;
  }

  if (MacDriver->IsLittleEndian) {
    DmaCfg = (DmaCfg & ~(GEM_DCFGR_ENDIA_PKT | GEM_DCFGR_ENDIA_DESC)) | GEM_DCFGR_RXBMS_FULL;
  } else {
    DmaCfg = (DmaCfg & ~GEM_DCFGR_ENDIA_DESC) | GEM_DCFGR_ENDIA_PKT | GEM_DCFGR_RXBMS_FULL;
  }

  if ((MacDriver->HwDmaCap & HW_DMA_CAP_64B) != 0) {
    DmaCfg |= (GEM_DCFGR_ADDR64 | GEM_DCFGR_TXCOEN);
  } else {
    DmaCfg = (DmaCfg & ~GEM_DCFGR_ADDR64) | GEM_DCFGR_TXCOEN;
  }

  MmioWrite32 (BaseAddr + GEM_DCFGR, DmaCfg);

  Val = MmioRead32 (BaseAddr + GEM_NCR);
  if (((MacDriver->Caps & GMAC_CAPS_2PT5G) != 0) &&
      (MacDriver->PhyInterface == PHY_INTERFACE_RGMII) &&
      ((Val & GEM_NCR_2PT5G) == 0))
  {
    MmioWrite32 (BaseAddr + GEM_NCR, Val | GEM_NCR_2PT5G);
  }

  /* Prepare final NCFGR with duplex, speed, pause, and RX checksum offload */
  Ncfgr = MmioRead32 (BaseAddr + GEM_NCFGR);
  Ncfgr &= ~(GEM_NCFGR_SPD | GEM_NCFGR_FD);
  if (MacDriver->DuplexEn) {
    Ncfgr |= GEM_NCFGR_FD;
  }

  if (MacDriver->ClockMHz == SPEED_100) {
    Ncfgr |= GEM_NCFGR_SPD;
  }

  Ncfgr &= ~GEM_NCFGR_GBE;
  if (MacDriver->ClockMHz == SPEED_1000) {
    Ncfgr |= (GEM_NCFGR_GBE | GEM_NCFGR_SPD);
  }

  Ncfgr &= ~GEM_NCFGR_PAE;
  if (MacDriver->RxPauseEn) {
    Ncfgr |= GEM_NCFGR_PAE;
  }

  Ncfgr |= GEM_NCFGR_RXCOEN;

  GmacRxFill (MacDriver);
  GmacSetQueueBase (MacDriver);

  for (QueueIdx = 0; QueueIdx < MacDriver->NumQueues; QueueIdx++) {
    MmioWrite32 (
      BaseAddr + MacDriver->Queues[QueueIdx].IER,
      MacDriver->RxIrqMask | GEM_COMMON_INT_MASK
      );
  }

  MmioWrite32 (BaseAddr + GEM_NCFGR, Ncfgr);
  MmioOr32 (BaseAddr + GEM_NCR, GEM_NCR_RE | GEM_NCR_TE);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
GmacDxeInitialization (
  IN MAC_DRIVER  *MacDriver
  )
{
  EFI_STATUS                         Status;
  CIX_CONFIG_PARAMS_MANAGE_PROTOCOL  *ConfigParams;
  CONFIG_PARAMS_DATA_BLOCK           *ConfigData;
  CONFIG_PARAMS_GMAC                 *GmacCfg;

  Status = gBS->LocateProtocol (
                  &gCixConfigParamsManageProtocolGuid,
                  NULL,
                  (VOID **)&ConfigParams
                  );
  if (EFI_ERROR (Status) || (ConfigParams == NULL) || (ConfigParams->Data == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: config parameters invalid %r\n", __func__, Status));
    return EFI_DEVICE_ERROR;
  }

  ConfigData = ConfigParams->Data;
  GmacCfg    = NULL;

  if (MacDriver->BaseAddr == ETH0_BASE) {
    GmacCfg = &ConfigData->Gmac[0];
  } else if (MacDriver->BaseAddr == ETH1_BASE) {
    GmacCfg = &ConfigData->Gmac[1];
  }

  if (GmacCfg != NULL) {
    MacDriver->ApbClockMHz        = GmacCfg->ApbClockMHz;
    MacDriver->ClockMHz           = GmacCfg->ClockMHz;
    MacDriver->QueueEnMap         = GmacCfg->QueueEnMap;
    MacDriver->QueueSegmentNum[0] = GmacCfg->Queue0SegmentNum;
    MacDriver->QueueSegmentNum[1] = GmacCfg->Queue1SegmentNum;
    MacDriver->QueueSegmentNum[2] = GmacCfg->Queue2SegmentNum;
    MacDriver->QueueSegmentNum[3] = GmacCfg->Queue3SegmentNum;
    MacDriver->QueueSegmentNum[4] = GmacCfg->Queue4SegmentNum;
    MacDriver->QueueSegmentNum[5] = GmacCfg->Queue5SegmentNum;
    MacDriver->QueueSegmentNum[6] = GmacCfg->Queue6SegmentNum;
    MacDriver->QueueSegmentNum[7] = GmacCfg->Queue7SegmentNum;
    MacDriver->DuplexEn           = GmacCfg->DuplexEn;
    MacDriver->RxPauseEn          = GmacCfg->RxPauseEn;
  }

  GmacClkRstInit (MacDriver);

  return GmacOpen (MacDriver);
}

/* --------------------------------------------------------------------------
 * EFI_SIMPLE_NETWORK_PROTOCOL Implementation
 * -------------------------------------------------------------------------- */

EFI_STATUS
EFIAPI
SnpStart (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp
  )
{
  SIMPLE_NETWORK_DRIVER  *SnpDriver;

  DEBUG ((DEBUG_INFO, "SNP: %a\r\n", __func__));

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  if ((SnpDriver->SnpMode.State == EfiSimpleNetworkStarted) ||
      (SnpDriver->SnpMode.State == EfiSimpleNetworkInitialized))
  {
    return EFI_ALREADY_STARTED;
  }

  SnpDriver->SnpMode.State = EfiSimpleNetworkStarted;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
SnpStop (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp
  )
{
  SIMPLE_NETWORK_DRIVER  *SnpDriver;

  DEBUG ((DEBUG_INFO, "SNP: %a\r\n", __func__));

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  GmacStop (&SnpDriver->MacDriver);

  if ((SnpDriver->SnpMode.State != EfiSimpleNetworkStarted) &&
      (SnpDriver->SnpMode.State != EfiSimpleNetworkInitialized))
  {
    return EFI_DEVICE_ERROR;
  }

  SnpDriver->SnpMode.State = EfiSimpleNetworkStopped;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
SnpInitialize (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN UINTN                        ExtraRxBufferSize OPTIONAL,
  IN UINTN                        ExtraTxBufferSize OPTIONAL
  )
{
  EFI_STATUS             Status;
  SIMPLE_NETWORK_DRIVER  *SnpDriver;
  UINTN                  BaseAddr;
  UINT32                 MacLow;
  UINT32                 MacHigh;

  DEBUG ((DEBUG_INFO, "SNP: %a\r\n", __func__));

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkInitialized) {
    return EFI_SUCCESS;
  }

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  Status = GmacDxeInitialization (&SnpDriver->MacDriver);
  if (EFI_ERROR (Status)) {
    return EFI_DEVICE_ERROR;
  }

  BaseAddr = SnpDriver->MacDriver.BaseAddr;

  Status = PhyDetectDevice (&SnpDriver->PhyDriver, BaseAddr);
  if (EFI_ERROR (Status)) {
    return EFI_DEVICE_ERROR;
  }

  Status = PhySoftReset (&SnpDriver->PhyDriver, BaseAddr);
  if (!EFI_ERROR (Status)) {
    PhyAutoNego (&SnpDriver->PhyDriver, BaseAddr);
  }

  GmacSetMacAddress (&SnpDriver->SnpMode.CurrentAddress, BaseAddr);

  MacHigh = MmioRead32 (BaseAddr + GEM_SA1T);
  MacLow  = MmioRead32 (BaseAddr + GEM_SA1B);
  SetMem (&SnpDriver->SnpMode.CurrentAddress, sizeof (EFI_MAC_ADDRESS), 0);
  SnpDriver->SnpMode.CurrentAddress.Addr[0] = (UINT8)(MacLow & 0xFFU);
  SnpDriver->SnpMode.CurrentAddress.Addr[1] = (UINT8)((MacLow >> 8) & 0xFFU);
  SnpDriver->SnpMode.CurrentAddress.Addr[2] = (UINT8)((MacLow >> 16) & 0xFFU);
  SnpDriver->SnpMode.CurrentAddress.Addr[3] = (UINT8)((MacLow >> 24) & 0xFFU);
  SnpDriver->SnpMode.CurrentAddress.Addr[4] = (UINT8)(MacHigh & 0xFFU);
  SnpDriver->SnpMode.CurrentAddress.Addr[5] = (UINT8)((MacHigh >> 8) & 0xFFU);

  DEBUG ((
    DEBUG_INFO,
    "MAC: Read MAC address = %02X:%02X:%02X:%02X:%02X:%02X\n",
    SnpDriver->SnpMode.CurrentAddress.Addr[0],
    SnpDriver->SnpMode.CurrentAddress.Addr[1],
    SnpDriver->SnpMode.CurrentAddress.Addr[2],
    SnpDriver->SnpMode.CurrentAddress.Addr[3],
    SnpDriver->SnpMode.CurrentAddress.Addr[4],
    SnpDriver->SnpMode.CurrentAddress.Addr[5]
    ));

  DEBUG ((DEBUG_INFO, "SNP:DXE: Auto-Negotiating Ethernet PHY Link ...\n"));
  Status = PhyLinkAdjustGmacConfig (&SnpDriver->PhyDriver, BaseAddr);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_INFO, "SNP:DXE: Link is Down - Network Cable is not plugged in?\n"));
    return EFI_DEVICE_ERROR;
  }

  SnpDriver->SnpMode.State = EfiSimpleNetworkInitialized;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
SnpReset (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN BOOLEAN                      ExtendedVerification
  )
{
  EFI_STATUS             Status;
  SIMPLE_NETWORK_DRIVER  *SnpDriver;

  DEBUG ((DEBUG_INFO, "SNP: %a\r\n", __func__));

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStarted) {
    return EFI_DEVICE_ERROR;
  }

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  Status = PhySoftReset (&SnpDriver->PhyDriver, SnpDriver->MacDriver.BaseAddr);
  if (EFI_ERROR (Status)) {
    SnpDriver->SnpMode.State = EfiSimpleNetworkStopped;
    return EFI_NOT_STARTED;
  }

  GmacStop (&SnpDriver->MacDriver);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
SnpShutdown (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp
  )
{
  SIMPLE_NETWORK_DRIVER  *SnpDriver;

  DEBUG ((DEBUG_INFO, "SNP: %a\r\n", __func__));

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStarted) {
    return EFI_DEVICE_ERROR;
  }

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  GmacStop (&SnpDriver->MacDriver);
  SnpDriver->SnpMode.State = EfiSimpleNetworkStarted;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
SnpReceiveFilters (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN UINT32                       Enable,
  IN UINT32                       Disable,
  IN BOOLEAN                      ResetMCastFilter,
  IN UINTN                        MCastFilterCnt OPTIONAL,
  IN EFI_MAC_ADDRESS              *MCastFilter OPTIONAL
  )
{
  SIMPLE_NETWORK_DRIVER  *SnpDriver;
  UINTN                  BaseAddr;
  UINT32                 Filter;
  UINT32                 Ncfgr;
  UINT32                 Hash[2];
  UINTN                  Idx;
  UINT32                 HashIdx;
  UINT32                 Bit;
  UINT32                 Pos;
  UINT32                 XorBit;

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStarted) {
    return EFI_DEVICE_ERROR;
  }

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  if (((Enable | Disable) & ~SnpDriver->SnpMode.ReceiveFilterMask) != 0) {
    return EFI_INVALID_PARAMETER;
  }

  Filter   = (SnpDriver->SnpMode.ReceiveFilterSetting | Enable) & ~Disable;
  BaseAddr = SnpDriver->MacDriver.BaseAddr;
  Ncfgr    = MmioRead32 (BaseAddr + GEM_NCFGR);

  if (ResetMCastFilter) {
    Ncfgr &= ~GEM_NCFGR_MTI;
    MmioWrite32 (BaseAddr + GEM_HRB, 0);
    MmioWrite32 (BaseAddr + GEM_HRT, 0);
  }

  if (((Filter & EFI_SIMPLE_NETWORK_RECEIVE_MULTICAST) != 0) &&
      (MCastFilterCnt != 0) &&
      !ResetMCastFilter &&
      (MCastFilter != NULL))
  {
    Hash[0] = 0;
    Hash[1] = 0;

    for (Idx = 0; Idx < MCastFilterCnt; Idx++) {
      HashIdx = 0;
      for (Bit = 0; Bit < 6; Bit++) {
        XorBit = 0;
        for (Pos = Bit; Pos < 48; Pos += 6) {
          XorBit ^= (MCastFilter[Idx].Addr[Pos >> 3] >> (Pos & 7)) & 0x1U;
        }

        HashIdx |= (XorBit << Bit);
      }

      Hash[HashIdx >> 5] |= (1U << (HashIdx & 0x1FU));
    }

    Ncfgr |= GEM_NCFGR_MTI;
    MmioWrite32 (BaseAddr + GEM_HRB, Hash[0]);
    MmioWrite32 (BaseAddr + GEM_HRT, Hash[1]);
  }

  if ((Filter & EFI_SIMPLE_NETWORK_RECEIVE_BROADCAST) != 0) {
    Ncfgr &= ~GEM_NCFGR_NBC;
  } else {
    Ncfgr |= GEM_NCFGR_NBC;
  }

  if ((Filter & EFI_SIMPLE_NETWORK_RECEIVE_PROMISCUOUS) != 0) {
    Ncfgr = (Ncfgr & ~GEM_NCFGR_RXCOEN) | GEM_NCFGR_CAF;
  } else {
    Ncfgr = (Ncfgr & ~GEM_NCFGR_CAF) | GEM_NCFGR_RXCOEN;
  }

  MmioWrite32 (BaseAddr + GEM_NCFGR, Ncfgr);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
SnpStationAddress (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN BOOLEAN                      Reset,
  IN EFI_MAC_ADDRESS              *NewMac OPTIONAL
  )
{
  return EFI_UNSUPPORTED;
}

EFI_STATUS
EFIAPI
SnpStatistics (
  IN     EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN     BOOLEAN                      Reset,
  IN OUT UINTN                        *StatSize OPTIONAL,
  OUT    EFI_NETWORK_STATISTICS       *Statistics OPTIONAL
  )
{
  SIMPLE_NETWORK_DRIVER  *SnpDriver;

  DEBUG ((DEBUG_INFO, "SNP: %a\r\n", __func__));

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStarted) {
    return EFI_DEVICE_ERROR;
  }

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  if ((StatSize == NULL) && (Statistics != NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (Reset) {
    ZeroMem (&SnpDriver->Stats, sizeof (EFI_NETWORK_STATISTICS));
  }

  /* Intentional safety guard: stock dereferenced StatSize even when NULL */
  if (StatSize == NULL) {
    return EFI_SUCCESS;
  }

  if (*StatSize < sizeof (EFI_NETWORK_STATISTICS)) {
    *StatSize = sizeof (EFI_NETWORK_STATISTICS);
    return EFI_BUFFER_TOO_SMALL;
  }

  if (Statistics == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  GmacGetStatistic (&SnpDriver->MacDriver, &SnpDriver->Stats);
  CopyMem (Statistics, &SnpDriver->Stats, sizeof (EFI_NETWORK_STATISTICS));
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
SnpMcastIptoMac (
  IN  EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN  BOOLEAN                      IPv6,
  IN  EFI_IP_ADDRESS               *IP,
  OUT EFI_MAC_ADDRESS              *MAC
  )
{
  SIMPLE_NETWORK_DRIVER  *SnpDriver;

  DEBUG ((DEBUG_INFO, "SNP: %a\r\n", __func__));

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStarted) {
    return EFI_DEVICE_ERROR;
  }

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  if ((IP == NULL) || (MAC == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (MAC, sizeof (EFI_MAC_ADDRESS));

  if (!IPv6) {
    MAC->Addr[0] = 0x01;
    MAC->Addr[1] = 0x00;
    MAC->Addr[2] = 0x5E;
    MAC->Addr[3] = IP->v4.Addr[1] & 0x7F;
    MAC->Addr[4] = IP->v4.Addr[2];
    MAC->Addr[5] = IP->v4.Addr[3];
  } else {
    /*
     * Intentional RFC 2464 fix over stock: stock copied IP->v6.Addr[8..11]
     * instead of the low 32 bits IP->v6.Addr[12..15].
     */
    MAC->Addr[0] = 0x33;
    MAC->Addr[1] = 0x33;
    MAC->Addr[2] = IP->v6.Addr[12];
    MAC->Addr[3] = IP->v6.Addr[13];
    MAC->Addr[4] = IP->v6.Addr[14];
    MAC->Addr[5] = IP->v6.Addr[15];
  }

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
SnpNvData (
  IN     EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN     BOOLEAN                      ReadWrite,
  IN     UINTN                        Offset,
  IN     UINTN                        BufferSize,
  IN OUT VOID                         *Buffer
  )
{
  return EFI_UNSUPPORTED;
}

EFI_STATUS
EFIAPI
SnpGetStatus (
  IN  EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  OUT UINT32                       *InterruptStatus OPTIONAL,
  OUT VOID                         **TxBuf OPTIONAL
  )
{
  EFI_STATUS             Status;
  SIMPLE_NETWORK_DRIVER  *SnpDriver;
  MAC_DRIVER             *MacDriver;
  GMAC_QUEUE             *Queue;
  UINT32                 Isr;
  UINT32                 Ncr;

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  if (SnpDriver->SnpMode.State != EfiSimpleNetworkInitialized) {
    return EFI_DEVICE_ERROR;
  }

  Status                        = PhyLinkAdjustGmacConfig (&SnpDriver->PhyDriver, SnpDriver->MacDriver.BaseAddr);
  SnpDriver->SnpMode.MediaPresent = !EFI_ERROR (Status);

  if (TxBuf != NULL) {
    if (SnpDriver->RecycledTxBufCount != 0) {
      SnpDriver->RecycledTxBufCount--;
      *TxBuf = SnpDriver->RecycledTxBuf[SnpDriver->RecycledTxBufCount];
    } else {
      *TxBuf = NULL;
    }
  }

  /* Intentional safety fix: zero *InterruptStatus before ORing active bits */
  if (InterruptStatus != NULL) {
    *InterruptStatus = 0;
  }

  MacDriver = &SnpDriver->MacDriver;
  Queue     = &MacDriver->Queues[0];
  Isr       = MmioRead32 (MacDriver->BaseAddr + Queue->ISR);

  if ((Isr & MacDriver->RxIrqMask) != 0) {
    DEBUG ((DEBUG_NET, "receive IRQ triggered %x\n", Isr));
    if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
      MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_INT_RCOMP);
    }

    if (InterruptStatus != NULL) {
      *InterruptStatus |= EFI_SIMPLE_NETWORK_RECEIVE_INTERRUPT;
    }
  }

  if ((Isr & GEM_INT_TCOMP) != 0) {
    DEBUG ((DEBUG_INFO, "transmit IRQ triggered\n"));
    MmioWrite32 (MacDriver->BaseAddr + Queue->IDR, GEM_INT_TCOMP);
    if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
      MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_INT_TCOMP);
    }

    if (InterruptStatus != NULL) {
      *InterruptStatus |= EFI_SIMPLE_NETWORK_TRANSMIT_INTERRUPT;
    }
  }

  if ((Isr & GEM_TX_ERR_MASK) != 0) {
    DEBUG ((DEBUG_INFO, "transmit error handler\n"));
    MmioWrite32 (MacDriver->BaseAddr + Queue->IDR, GEM_TX_INT_MASK);
    if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
      MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_TX_ERR_MASK);
    }
  }

  if ((Isr & GEM_INT_RXUBR) != 0) {
    DEBUG ((DEBUG_INFO, "Rx used bit read handler\n"));
    Ncr = MmioRead32 (MacDriver->BaseAddr + GEM_NCR);
    MmioWrite32 (MacDriver->BaseAddr + GEM_NCR, Ncr & ~GEM_NCR_RE);
    ArmDataSynchronizationBarrier ();
    MmioWrite32 (MacDriver->BaseAddr + GEM_NCR, Ncr | GEM_NCR_RE);
    if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
      MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_INT_RXUBR);
    }
  }

  if ((Isr & GEM_INT_RXOVR) != 0) {
    DEBUG ((DEBUG_INFO, "recive overrun handler\n"));
    MacDriver->RxOverrunCount++;
    if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
      MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_INT_RXOVR);
    }
  }

  if ((Isr & GEM_INT_HRESP) != 0) {
    DEBUG ((DEBUG_INFO, "Hresp error handler.\n"));
    if ((MacDriver->Caps & GMAC_CAPS_ISR_CLEAR_ON_WRITE) != 0) {
      MmioWrite32 (MacDriver->BaseAddr + Queue->ISR, GEM_INT_HRESP);
    }
  }

  (VOID)MmioRead32 (MacDriver->BaseAddr + Queue->ISR);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
SnpTransmit (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN UINTN                        HeaderSize,
  IN UINTN                        BufferSize,
  IN VOID                         *Buffer,
  IN EFI_MAC_ADDRESS              *SrcAddr OPTIONAL,
  IN EFI_MAC_ADDRESS              *DestAddr OPTIONAL,
  IN UINT16                       *Protocol OPTIONAL
  )
{
  EFI_STATUS             Status;
  SIMPLE_NETWORK_DRIVER  *SnpDriver;
  UINT8                  *Frame;
  EFI_MAC_ADDRESS        *EffectiveSrc;
  UINT32                 QueueIdx;
  VOID                   **NewBuf;

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  Status = EfiAcquireLockOrFail (&SnpDriver->Lock);
  if (EFI_ERROR (Status)) {
    return EFI_ACCESS_DENIED;
  }

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStopped) {
    Status = EFI_NOT_STARTED;
    goto Exit;
  }

  if (SnpDriver->SnpMode.State != EfiSimpleNetworkInitialized) {
    Status = EFI_DEVICE_ERROR;
    goto Exit;
  }

  if ((SnpDriver->MaxRecycledTxBuf + GMAC_TX_RECYCLE_INC) > GMAC_TX_RECYCLE_MAX) {
    Status = EFI_NOT_READY;
    goto Exit;
  }

  if (Buffer == NULL) {
    Status = EFI_INVALID_PARAMETER;
    goto Exit;
  }

  if (HeaderSize != 0) {
    if ((HeaderSize != SnpDriver->SnpMode.MediaHeaderSize) ||
        (DestAddr == NULL) ||
        (Protocol == NULL))
    {
      Status = EFI_INVALID_PARAMETER;
      goto Exit;
    }

    if (BufferSize < HeaderSize) {
      Status = EFI_BUFFER_TOO_SMALL;
      goto Exit;
    }

    /* Intentional safety fix: UEFI spec permits NULL SrcAddr -> use CurrentAddress */
    EffectiveSrc = (SrcAddr != NULL) ? SrcAddr : &SnpDriver->SnpMode.CurrentAddress;
    Frame        = (UINT8 *)Buffer;

    CopyMem (&Frame[0], DestAddr->Addr, NET_ETHER_ADDR_LEN);
    CopyMem (&Frame[6], EffectiveSrc->Addr, NET_ETHER_ADDR_LEN);
    Frame[12] = (UINT8)((*Protocol >> 8) & 0xFFU);
    Frame[13] = (UINT8)(*Protocol & 0xFFU);
  } else {
    if (BufferSize < SnpDriver->SnpMode.MediaHeaderSize) {
      Status = EFI_BUFFER_TOO_SMALL;
      goto Exit;
    }
  }

  Status = EFI_SUCCESS;
  for (QueueIdx = 0; QueueIdx < SnpDriver->MacDriver.NumQueues; QueueIdx++) {
    Status = GmacStartTransfer (&SnpDriver->MacDriver.Queues[QueueIdx], Buffer, BufferSize);
  }

  if (!EFI_ERROR (Status)) {
    if (SnpDriver->RecycledTxBufCount >= SnpDriver->MaxRecycledTxBuf) {
      NewBuf = AllocatePool (sizeof (VOID *) * (SnpDriver->MaxRecycledTxBuf + GMAC_TX_RECYCLE_INC));
      if (NewBuf == NULL) {
        Status = EFI_DEVICE_ERROR;
        goto Exit;
      }

      CopyMem (NewBuf, SnpDriver->RecycledTxBuf, sizeof (VOID *) * SnpDriver->RecycledTxBufCount);
      FreePool (SnpDriver->RecycledTxBuf);
      SnpDriver->RecycledTxBuf     = NewBuf;
      SnpDriver->MaxRecycledTxBuf += GMAC_TX_RECYCLE_INC;
    }

    /* Intentional fix: store Buffer even on the iteration that grew RecycledTxBuf */
    SnpDriver->RecycledTxBuf[SnpDriver->RecycledTxBufCount] = Buffer;
    SnpDriver->RecycledTxBufCount++;
  }

Exit:
  EfiReleaseLock (&SnpDriver->Lock);
  return Status;
}

EFI_STATUS
EFIAPI
SnpReceive (
  IN     EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  OUT    UINTN                        *HeaderSize OPTIONAL,
  IN OUT UINTN                        *BufferSize,
  OUT    VOID                         *Buffer,
  OUT    EFI_MAC_ADDRESS              *SrcAddr OPTIONAL,
  OUT    EFI_MAC_ADDRESS              *DestAddr OPTIONAL,
  OUT    UINT16                       *Protocol OPTIONAL
  )
{
  EFI_STATUS             Status;
  SIMPLE_NETWORK_DRIVER  *SnpDriver;
  UINTN                  OrigBufSize;
  UINTN                  RxLen;
  UINT32                 Attempt;
  BOOLEAN                Received;
  UINT8                  *Frame;

  if ((Snp == NULL) || (Buffer == NULL) || (BufferSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  if (SnpDriver->SnpMode.State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  if (SnpDriver->SnpMode.State != EfiSimpleNetworkInitialized) {
    return EFI_DEVICE_ERROR;
  }

  Status = EfiAcquireLockOrFail (&SnpDriver->Lock);
  if (EFI_ERROR (Status)) {
    return EFI_ACCESS_DENIED;
  }

  if (HeaderSize != NULL) {
    *HeaderSize = SnpDriver->SnpMode.MediaHeaderSize;
  }

  OrigBufSize = *BufferSize;
  *BufferSize = 0;

  Received = FALSE;
  for (Attempt = 0; Attempt < 3000; Attempt++) {
    Received     = GmacRx (&SnpDriver->MacDriver.Queues[0], Buffer, OrigBufSize, &RxLen);
    *BufferSize += RxLen;
    if (Received) {
      break;
    }
  }

  if (!Received) {
    EfiReleaseLock (&SnpDriver->Lock);
    return EFI_NOT_READY;
  }

  Frame = (UINT8 *)Buffer;

  if (DestAddr != NULL) {
    CopyMem (DestAddr->Addr, &Frame[0], NET_ETHER_ADDR_LEN);
    DEBUG ((
      DEBUG_INFO,
      "MAC: destination MAC address %02X:%02X:%02X:%02X:%02X:%02X\n",
      Frame[0],
      Frame[1],
      Frame[2],
      Frame[3],
      Frame[4],
      Frame[5]
      ));
  }

  if (SrcAddr != NULL) {
    CopyMem (SrcAddr->Addr, &Frame[6], NET_ETHER_ADDR_LEN);
    DEBUG ((
      DEBUG_INFO,
      "MAC: source MAC address %02X:%02X:%02X:%02X:%02X:%02X\n",
      Frame[6],
      Frame[7],
      Frame[8],
      Frame[9],
      Frame[10],
      Frame[11]
      ));
  }

  if (Protocol != NULL) {
    *Protocol = (UINT16)(((UINT16)Frame[12] << 8) | Frame[13]);
    DEBUG ((DEBUG_INFO, "MAC: protocol type %x\n", *Protocol));
  }

  EfiReleaseLock (&SnpDriver->Lock);
  return EFI_SUCCESS;
}
