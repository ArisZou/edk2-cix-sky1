/** @file
  Simple Networking Protocol Driver (SNP) DXE Driver for CIX Sky1 GMAC.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved
  Copyright (c) 2023, CIX, Ltd. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/DmaLib.h>
#include <Library/IoLib.h>
#include <Library/NetLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/SimpleNetwork.h>
#include <Protocol/DevicePath.h>
#include <Protocol/DriverBinding.h>
#include <Protocol/NonDiscoverableDevice.h>
#include <Protocol/ClockId.h>
#include <Protocol/ResetId.h>
#include <Protocol/ConfigParamsManageProtocol.h>
#include <MemoryMap.h>

#define SNP_DRIVER_SIGNATURE  SIGNATURE_32('s', 'n', 'd', 's')

#define GMAC_MAC_CONFIG                  0x0000
#define   GMAC_CONFIG_RE                 BIT0
#define   GMAC_CONFIG_TE                 BIT1
#define   GMAC_CONFIG_DM                 BIT13
#define   GMAC_CONFIG_FES                BIT14
#define   GMAC_CONFIG_PS                 BIT15

#define GMAC_MAC_PACKET_FILTER           0x0008
#define   GMAC_PKT_FILTER_PR             BIT0
#define   GMAC_PKT_FILTER_PM             BIT4
#define   GMAC_PKT_FILTER_DBF            BIT5
#define   GMAC_PKT_FILTER_RA             BIT31

#define GMAC_MAC_MDIO_ADDR               0x0200
#define   GMAC_MDIO_ADDR_GB              BIT0
#define   GMAC_MDIO_ADDR_GOC_WRITE       (0x1U << 2)
#define   GMAC_MDIO_ADDR_GOC_READ        (0x3U << 2)
#define   GMAC_MDIO_ADDR_CR_250_300      (0x5U << 8)
#define   GMAC_MDIO_ADDR_RDA_SHIFT       16
#define   GMAC_MDIO_ADDR_PA_SHIFT        21
#define GMAC_MAC_MDIO_DATA               0x0204
#define   GMAC_MDIO_DATA_MASK            0xFFFFU
#define GMAC_MAC_ADDR0_HIGH              0x0300
#define GMAC_MAC_ADDR0_LOW               0x0304

/* IEEE 802.3 MII PHY registers */
#define MII_BMCR                         0x00
#define MII_BMSR                         0x01
#define   MII_BMSR_LSTATUS               BIT2
#define MII_PHYSID1                      0x02
#define MII_PHYSID2                      0x03
#define MII_ADVERTISE                    0x04
#define MII_LPA                          0x05
#define   MII_LPA_100FULL                BIT8
#define   MII_LPA_100HALF                BIT7
#define   MII_LPA_10FULL                 BIT6
#define   MII_LPA_10HALF                 BIT5
#define MII_CTRL1000                     0x09
#define MII_STAT1000                     0x0A
#define   MII_STAT1000_1000FULL          BIT11
#define   MII_STAT1000_1000HALF          BIT10

#define GMAC_MAX_PHY_ADDR                32
#define GMAC_MDIO_TIMEOUT_US             10000

#define GMAC_DMA_MODE                    0x1000
#define   GMAC_DMA_MODE_SWR              BIT0
#define GMAC_DMA_SYS_BUS_MODE            0x1004
#define GMAC_DMA_CH0_CTRL                0x1100
#define GMAC_DMA_CH0_TX_CTRL             0x1104
#define   GMAC_DMA_CH_TX_START           BIT0
#define GMAC_DMA_CH0_RX_CTRL             0x1108
#define   GMAC_DMA_CH_RX_START           BIT0
#define GMAC_DMA_CH0_TXDESC_LIST_ADDR    0x1114
#define GMAC_DMA_CH0_RXDESC_LIST_ADDR    0x111C
#define GMAC_DMA_CH0_TXDESC_TAIL_PTR     0x1120
#define GMAC_DMA_CH0_RXDESC_TAIL_PTR     0x1128
#define GMAC_DMA_CH0_TXDESC_RING_LEN     0x112C
#define GMAC_DMA_CH0_RXDESC_RING_LEN     0x1130
#define GMAC_DMA_CH0_STATUS              0x1160
#define   GMAC_DMA_STATUS_TI             BIT0
#define   GMAC_DMA_STATUS_RI             BIT6
#define   GMAC_DMA_STATUS_NIS            BIT15

#define GMAC_DEFAULT_BASE_ADDR           0x09320000ULL
#define DESC_RING_SIZE                   16
#define RX_BUFFER_SIZE                   2048

#pragma pack(1)
typedef struct {
  UINT32 Des0;
  UINT32 Des1;
  UINT32 Des2;
  UINT32 Des3;
} GMAC_DMA_DESC;

typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} GMAC_DEVICE_PATH;
#pragma pack()

#define DESC_TX_OWN                     BIT31
#define DESC_TX_IOC                     BIT30
#define DESC_TX_FD                      BIT29
#define DESC_TX_LD                      BIT28
#define DESC_RX_OWN                     BIT31
#define DESC_RX_IOC                     BIT30
#define DESC_RX_BUF1V                   BIT24

typedef struct {
  UINT32                         Signature;
  EFI_LOCK                       Lock;
  EFI_SIMPLE_NETWORK_PROTOCOL    Snp;
  EFI_SIMPLE_NETWORK_MODE        Mode;
  EFI_HANDLE                     ControllerHandle;
  GMAC_DEVICE_PATH               DevicePath;

  EFI_PHYSICAL_ADDRESS           MacBase;
  BOOLEAN                        IsGmac1;
  BOOLEAN                        InstalledDevicePath;
  EFI_EVENT                      ExitBootServicesEvent;

  CIX_CLOCK_PROTOCOL             *ClockProtocol;
  CIX_RESET_PROTOCOL             *ResetProtocol;

  BOOLEAN                        PhyDetected;
  UINT8                          PhyAddr;
  UINT32                         LinkSpeedMbps;
  BOOLEAN                        FullDuplex;

  GMAC_DMA_DESC                  *TxRing;
  PHYSICAL_ADDRESS               TxRingPhys;

  GMAC_DMA_DESC                  *RxRing;
  PHYSICAL_ADDRESS               RxRingPhys;

  VOID                           *RxBuffers[DESC_RING_SIZE];
  PHYSICAL_ADDRESS               RxBuffersPhys[DESC_RING_SIZE];

  UINT32                         TxCurrent;
  UINT32                         RxCurrent;
  VOID                           *TxBuffers[DESC_RING_SIZE];
} GMAC_SNP_INSTANCE;

#define GMAC_SNP_INSTANCE_FROM_SNP(a) \
  CR (a, GMAC_SNP_INSTANCE, Snp, SNP_DRIVER_SIGNATURE)

STATIC CONST GMAC_DEVICE_PATH mGmacDevicePathTemplate = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      {
        (UINT8)(sizeof (VENDOR_DEVICE_PATH)),
        (UINT8)((sizeof (VENDOR_DEVICE_PATH)) >> 8)
      }
    },
    {
      0x843FF72C, 0xB918, 0x4153,
      { 0x97, 0x21, 0x75, 0xA6, 0xDF, 0xC0, 0x9D, 0xD6 }
    }
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    {
      sizeof (EFI_DEVICE_PATH_PROTOCOL),
      0
    }
  }
};

STATIC
VOID
GmacWriteMacAddress (
  IN GMAC_SNP_INSTANCE    *Instance,
  IN EFI_MAC_ADDRESS      *Mac
  )
{
  UINT32  Low;
  UINT32  High;

  Low = (Mac->Addr[0]) |
        (Mac->Addr[1] << 8) |
        (Mac->Addr[2] << 16) |
        (Mac->Addr[3] << 24);
  High = (Mac->Addr[4]) |
         (Mac->Addr[5] << 8) |
         BIT31;

  MmioWrite32 ((UINTN)(Instance->MacBase + GMAC_MAC_ADDR0_LOW), Low);
  MmioWrite32 ((UINTN)(Instance->MacBase + GMAC_MAC_ADDR0_HIGH), High);
}

STATIC
EFI_STATUS
GmacClkRstInit (
  IN GMAC_SNP_INSTANCE  *Instance
  )
{
  EFI_STATUS  Status;
  UINT32      Index;
  UINT32      SwResetBase;

  if (Instance->ResetProtocol == NULL) {
    Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&Instance->ResetProtocol);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_WARN, "%a: locate gCixResetProtocolGuid failed: %r\n", __func__, Status));
    }
  }

  if (Instance->ClockProtocol == NULL) {
    Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&Instance->ClockProtocol);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_WARN, "%a: locate gCixClockProtocolGuid failed: %r\n", __func__, Status));
    }
  }

  if (Instance->ResetProtocol != NULL) {
    Instance->ResetProtocol->ResetDeassert (GMAC_RCSU_RESET_N);
    Instance->ResetProtocol->ResetDeassert (Instance->IsGmac1 ? GMAC1_RST_N : GMAC0_RST_N);
  }

  if (Instance->ClockProtocol != NULL) {
    if (Instance->IsGmac1) {
      Instance->ClockProtocol->ClockEnable (CLK_TREE_GMAC1_ACLK);
      Instance->ClockProtocol->ClockEnable (CLK_TREE_GMAC1_PCLK);
      Instance->ClockProtocol->ClockEnable (CLK_TREE_GMAC1_DIV_TXCLK);
      Instance->ClockProtocol->ClockEnable (CLK_TREE_GMAC1_RGMII0_TXCLK);
      Instance->ClockProtocol->RateSet (CLK_TREE_GMAC1_DIV_ACLK, 250000000ULL);
      Instance->ClockProtocol->RateSet (CLK_TREE_GMAC1_DIV_TXCLK, 125000000ULL);
    } else {
      Instance->ClockProtocol->ClockEnable (CLK_TREE_GMAC0_ACLK);
      Instance->ClockProtocol->ClockEnable (CLK_TREE_GMAC0_PCLK);
      Instance->ClockProtocol->ClockEnable (CLK_TREE_GMAC0_DIV_TXCLK);
      Instance->ClockProtocol->ClockEnable (CLK_TREE_GMAC0_RGMII0_TXCLK);
      Instance->ClockProtocol->RateSet (CLK_TREE_GMAC0_DIV_ACLK, 250000000ULL);
      Instance->ClockProtocol->RateSet (CLK_TREE_GMAC0_DIV_TXCLK, 125000000ULL);
    }
  }

  if (Instance->ResetProtocol != NULL) {
    SwResetBase = Instance->IsGmac1 ? GMAC_GMAC1_SW_ARESET_N : GMAC_GMAC0_SW_ARESET_N;
    for (Index = 0; Index < 7; Index++) {
      Instance->ResetProtocol->ResetDeassert (SwResetBase + Index);
    }
  }

  return EFI_SUCCESS;
}

STATIC
VOID
GmacClkRstShutdown (
  IN GMAC_SNP_INSTANCE  *Instance
  )
{
  UINT32  Index;
  UINT32  SwResetBase;

  if (Instance->ResetProtocol != NULL) {
    SwResetBase = Instance->IsGmac1 ? GMAC_GMAC1_SW_ARESET_N : GMAC_GMAC0_SW_ARESET_N;
    for (Index = 7; Index > 0; Index--) {
      Instance->ResetProtocol->ResetAssert (SwResetBase + Index - 1);
    }
    Instance->ResetProtocol->ResetAssert (Instance->IsGmac1 ? GMAC1_RST_N : GMAC0_RST_N);
  }

  if (Instance->ClockProtocol != NULL) {
    if (Instance->IsGmac1) {
      Instance->ClockProtocol->ClockDisable (CLK_TREE_GMAC1_RGMII0_TXCLK);
      Instance->ClockProtocol->ClockDisable (CLK_TREE_GMAC1_DIV_TXCLK);
      Instance->ClockProtocol->ClockDisable (CLK_TREE_GMAC1_PCLK);
      Instance->ClockProtocol->ClockDisable (CLK_TREE_GMAC1_ACLK);
    } else {
      Instance->ClockProtocol->ClockDisable (CLK_TREE_GMAC0_RGMII0_TXCLK);
      Instance->ClockProtocol->ClockDisable (CLK_TREE_GMAC0_DIV_TXCLK);
      Instance->ClockProtocol->ClockDisable (CLK_TREE_GMAC0_PCLK);
      Instance->ClockProtocol->ClockDisable (CLK_TREE_GMAC0_ACLK);
    }
  }
}

STATIC
EFI_STATUS
GmacMdioRead (
  IN  GMAC_SNP_INSTANCE  *Instance,
  IN  UINT8              PhyAddr,
  IN  UINT8              RegAddr,
  OUT UINT16             *Value
  )
{
  UINT32  Timeout;
  UINT32  RegVal;

  if (Value == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Timeout = GMAC_MDIO_TIMEOUT_US;
  while ((MmioRead32 ((UINTN)(Instance->MacBase + GMAC_MAC_MDIO_ADDR)) & GMAC_MDIO_ADDR_GB) && (Timeout > 0)) {
    MicroSecondDelay (1);
    Timeout--;
  }
  if (Timeout == 0) {
    return EFI_TIMEOUT;
  }

  RegVal = ((UINT32)(PhyAddr & 0x1F) << GMAC_MDIO_ADDR_PA_SHIFT) |
           ((UINT32)(RegAddr & 0x1F) << GMAC_MDIO_ADDR_RDA_SHIFT) |
           GMAC_MDIO_ADDR_CR_250_300 |
           GMAC_MDIO_ADDR_GOC_READ |
           GMAC_MDIO_ADDR_GB;
  MmioWrite32 ((UINTN)(Instance->MacBase + GMAC_MAC_MDIO_ADDR), RegVal);

  Timeout = GMAC_MDIO_TIMEOUT_US;
  while ((MmioRead32 ((UINTN)(Instance->MacBase + GMAC_MAC_MDIO_ADDR)) & GMAC_MDIO_ADDR_GB) && (Timeout > 0)) {
    MicroSecondDelay (1);
    Timeout--;
  }
  if (Timeout == 0) {
    return EFI_TIMEOUT;
  }

  *Value = (UINT16)(MmioRead32 ((UINTN)(Instance->MacBase + GMAC_MAC_MDIO_DATA)) & GMAC_MDIO_DATA_MASK);
  return EFI_SUCCESS;
}

STATIC
VOID
GmacPhyDetect (
  IN GMAC_SNP_INSTANCE  *Instance
  )
{
  UINT8   Addr;
  UINT16  Id1;
  UINT16  Id2;

  Instance->PhyDetected = FALSE;
  for (Addr = 0; Addr < GMAC_MAX_PHY_ADDR; Addr++) {
    if (!EFI_ERROR (GmacMdioRead (Instance, Addr, MII_PHYSID1, &Id1)) &&
        !EFI_ERROR (GmacMdioRead (Instance, Addr, MII_PHYSID2, &Id2))) {
      if ((Id1 != 0xFFFF) && (Id1 != 0x0000) && (Id2 != 0xFFFF) && (Id2 != 0x0000)) {
        Instance->PhyAddr     = Addr;
        Instance->PhyDetected = TRUE;
        DEBUG ((DEBUG_INFO, "GMAC: PHY detected at addr 0x%02x (ID1=0x%04x ID2=0x%04x)\n", Addr, Id1, Id2));
        return;
      }
    }
  }

  DEBUG ((DEBUG_WARN, "GMAC: no Ethernet PHY detected on MDIO\n"));
}

STATIC
VOID
GmacPhyUpdateLink (
  IN GMAC_SNP_INSTANCE  *Instance
  )
{
  EFI_STATUS  Status;
  UINT16      Bmsr;
  UINT16      Lpa;
  UINT16      Adv;
  UINT16      Stat1000;
  UINT16      Ctrl1000;
  UINT32      Speed;
  BOOLEAN     FullDuplex;
  UINT32      MacCfg;
  UINT64      TxClkRate;

  if (!Instance->PhyDetected) {
    Instance->Mode.MediaPresent = FALSE;
    return;
  }

  /* BMSR link status bit is latching-low; read twice for live state. */
  Status = GmacMdioRead (Instance, Instance->PhyAddr, MII_BMSR, &Bmsr);
  if (EFI_ERROR (Status)) {
    Instance->Mode.MediaPresent = FALSE;
    return;
  }
  Status = GmacMdioRead (Instance, Instance->PhyAddr, MII_BMSR, &Bmsr);
  if (EFI_ERROR (Status) || ((Bmsr & MII_BMSR_LSTATUS) == 0)) {
    Instance->Mode.MediaPresent = FALSE;
    return;
  }

  Instance->Mode.MediaPresent = TRUE;

  Speed      = 1000;
  FullDuplex = TRUE;
  if (!EFI_ERROR (GmacMdioRead (Instance, Instance->PhyAddr, MII_CTRL1000, &Ctrl1000)) &&
      !EFI_ERROR (GmacMdioRead (Instance, Instance->PhyAddr, MII_STAT1000, &Stat1000))) {
    if (((Ctrl1000 & BIT9) && (Stat1000 & MII_STAT1000_1000FULL)) ||
        ((Ctrl1000 & BIT8) && (Stat1000 & MII_STAT1000_1000HALF))) {
      Speed      = 1000;
      FullDuplex = (Stat1000 & MII_STAT1000_1000FULL) != 0;
      goto ApplyConfig;
    }
  }

  if (!EFI_ERROR (GmacMdioRead (Instance, Instance->PhyAddr, MII_ADVERTISE, &Adv)) &&
      !EFI_ERROR (GmacMdioRead (Instance, Instance->PhyAddr, MII_LPA, &Lpa))) {
    UINT16 Common = Adv & Lpa;
    if (Common & MII_LPA_100FULL) {
      Speed      = 100;
      FullDuplex = TRUE;
    } else if (Common & MII_LPA_100HALF) {
      Speed      = 100;
      FullDuplex = FALSE;
    } else if (Common & MII_LPA_10FULL) {
      Speed      = 10;
      FullDuplex = TRUE;
    } else if (Common & MII_LPA_10HALF) {
      Speed      = 10;
      FullDuplex = FALSE;
    }
  }

ApplyConfig:
  if ((Speed != Instance->LinkSpeedMbps) || (FullDuplex != Instance->FullDuplex)) {
    Instance->LinkSpeedMbps = Speed;
    Instance->FullDuplex    = FullDuplex;

    MacCfg = MmioRead32 ((UINTN)(Instance->MacBase + GMAC_MAC_CONFIG));
    MacCfg &= ~(GMAC_CONFIG_DM | GMAC_CONFIG_FES | GMAC_CONFIG_PS);
    if (FullDuplex) {
      MacCfg |= GMAC_CONFIG_DM;
    }
    if (Speed == 100) {
      MacCfg |= GMAC_CONFIG_PS | GMAC_CONFIG_FES;
      TxClkRate = 25000000ULL;
    } else if (Speed == 10) {
      MacCfg |= GMAC_CONFIG_PS;
      TxClkRate = 2500000ULL;
    } else {
      TxClkRate = 125000000ULL;
    }
    MmioWrite32 ((UINTN)(Instance->MacBase + GMAC_MAC_CONFIG), MacCfg);

    if (Instance->ClockProtocol != NULL) {
      Instance->ClockProtocol->RateSet (
        Instance->IsGmac1 ? CLK_TREE_GMAC1_DIV_TXCLK : CLK_TREE_GMAC0_DIV_TXCLK,
        TxClkRate
        );
    }
  }
}

STATIC
VOID
GmacProgramDmaAndMac (
  IN GMAC_SNP_INSTANCE  *Instance
  )
{
  UINTN  Index;
  UINTN  DescSize;

  DescSize = sizeof (GMAC_DMA_DESC) * DESC_RING_SIZE;

  for (Index = 0; Index < DESC_RING_SIZE; Index++) {
    Instance->RxRing[Index].Des0 = (UINT32)Instance->RxBuffersPhys[Index];
    Instance->RxRing[Index].Des1 = (UINT32)(Instance->RxBuffersPhys[Index] >> 32);
    Instance->RxRing[Index].Des2 = 0;
    Instance->RxRing[Index].Des3 = DESC_RX_OWN | DESC_RX_IOC | DESC_RX_BUF1V;

    Instance->TxBuffers[Index]   = NULL;
    Instance->TxRing[Index].Des0 = 0;
    Instance->TxRing[Index].Des1 = 0;
    Instance->TxRing[Index].Des2 = 0;
    Instance->TxRing[Index].Des3 = 0;
  }

  WriteBackDataCacheRange (Instance->TxRing, DescSize);
  WriteBackDataCacheRange (Instance->RxRing, DescSize);
  MemoryFence ();

  Instance->TxCurrent = 0;
  Instance->RxCurrent = 0;

  MmioWrite32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_TXDESC_LIST_ADDR), (UINT32)Instance->TxRingPhys);
  MmioWrite32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_RXDESC_LIST_ADDR), (UINT32)Instance->RxRingPhys);
  MmioWrite32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_TXDESC_RING_LEN), DESC_RING_SIZE - 1);
  MmioWrite32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_RXDESC_RING_LEN), DESC_RING_SIZE - 1);

  GmacWriteMacAddress (Instance, &Instance->Mode.CurrentAddress);

  MmioOr32 (
    (UINTN)(Instance->MacBase + GMAC_MAC_CONFIG),
    GMAC_CONFIG_RE | GMAC_CONFIG_TE | GMAC_CONFIG_DM | GMAC_CONFIG_FES
    );
  MmioOr32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_TX_CTRL), GMAC_DMA_CH_TX_START);
  MmioOr32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_RX_CTRL), GMAC_DMA_CH_RX_START);

  MmioWrite32 (
    (UINTN)(Instance->MacBase + GMAC_DMA_CH0_RXDESC_TAIL_PTR),
    (UINT32)(Instance->RxRingPhys + DescSize)
    );
}

STATIC
VOID
EFIAPI
GmacSnpExitBootServicesHandler (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  GMAC_SNP_INSTANCE  *Instance;

  Instance = (GMAC_SNP_INSTANCE *)Context;
  if ((Instance == NULL) || (Instance->Signature != SNP_DRIVER_SIGNATURE)) {
    return;
  }

  if (Instance->Mode.State != EfiSimpleNetworkInitialized) {
    return;
  }

  /* Halt TX/RX DMA and MAC TX/RX before OS reclaims BootServices memory. */
  MmioAnd32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_TX_CTRL), ~GMAC_DMA_CH_TX_START);
  MmioAnd32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_RX_CTRL), ~GMAC_DMA_CH_RX_START);
  MmioAnd32 ((UINTN)(Instance->MacBase + GMAC_MAC_CONFIG), ~(GMAC_CONFIG_RE | GMAC_CONFIG_TE));
  MmioWrite32 (
    (UINTN)(Instance->MacBase + GMAC_DMA_CH0_STATUS),
    GMAC_DMA_STATUS_TI | GMAC_DMA_STATUS_RI | GMAC_DMA_STATUS_NIS
    );
  MemoryFence ();

  GmacClkRstShutdown (Instance);
}

STATIC
EFI_STATUS
GmacHwReset (
  IN GMAC_SNP_INSTANCE  *Instance
  )
{
  UINT32  Timeout;

  MmioOr32 ((UINTN)(Instance->MacBase + GMAC_DMA_MODE), GMAC_DMA_MODE_SWR);
  Timeout = 1000;
  while ((MmioRead32 ((UINTN)(Instance->MacBase + GMAC_DMA_MODE)) & GMAC_DMA_MODE_SWR) && (Timeout > 0)) {
    MicroSecondDelay (10);
    Timeout--;
  }

  if (Timeout == 0) {
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
GmacSnpStart (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp
  )
{
  GMAC_SNP_INSTANCE  *Instance;

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = GMAC_SNP_INSTANCE_FROM_SNP (Snp);
  if (Instance->Signature != SNP_DRIVER_SIGNATURE) {
    return EFI_DEVICE_ERROR;
  }

  if (Instance->Mode.State == EfiSimpleNetworkStopped) {
    if (Instance->ExitBootServicesEvent == NULL) {
      gBS->CreateEvent (
             EVT_SIGNAL_EXIT_BOOT_SERVICES,
             TPL_CALLBACK,
             GmacSnpExitBootServicesHandler,
             Instance,
             &Instance->ExitBootServicesEvent
             );
    }
    Instance->Mode.State = EfiSimpleNetworkStarted;
    return EFI_SUCCESS;
  }

  return EFI_ALREADY_STARTED;
}

EFI_STATUS
EFIAPI
GmacSnpStop (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp
  )
{
  GMAC_SNP_INSTANCE  *Instance;

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = GMAC_SNP_INSTANCE_FROM_SNP (Snp);
  if (Instance->Signature != SNP_DRIVER_SIGNATURE) {
    return EFI_DEVICE_ERROR;
  }

  if (Instance->Mode.State == EfiSimpleNetworkStopped) {
    return EFI_NOT_STARTED;
  }

  if (Instance->ExitBootServicesEvent != NULL) {
    gBS->CloseEvent (Instance->ExitBootServicesEvent);
    Instance->ExitBootServicesEvent = NULL;
  }

  Instance->Mode.State = EfiSimpleNetworkStopped;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
GmacSnpInitialize (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp,
  IN UINTN                       ExtraRxBufferSize OPTIONAL,
  IN UINTN                       ExtraTxBufferSize OPTIONAL
  )
{
  GMAC_SNP_INSTANCE     *Instance;
  EFI_STATUS            Status;
  UINTN                 Index;
  UINTN                 DescSize;
  UINTN                 NumberOfPages;

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = GMAC_SNP_INSTANCE_FROM_SNP (Snp);
  if (Instance->Signature != SNP_DRIVER_SIGNATURE) {
    return EFI_DEVICE_ERROR;
  }

  if (Instance->Mode.State == EfiSimpleNetworkInitialized) {
    return EFI_SUCCESS;
  }

  if (Instance->Mode.State != EfiSimpleNetworkStarted) {
    return EFI_NOT_STARTED;
  }

  Status = GmacClkRstInit (Instance);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = GmacHwReset (Instance);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  DescSize = sizeof (GMAC_DMA_DESC) * DESC_RING_SIZE;
  NumberOfPages = EFI_SIZE_TO_PAGES (DescSize);

  // Allocate Tx Ring (< 4 GiB so 32-bit DMA descriptor list registers are safe)
  Instance->TxRingPhys = 0xFFFFFFFFULL;
  Status = gBS->AllocatePages (
                  AllocateMaxAddress,
                  EfiBootServicesData,
                  NumberOfPages,
                  &Instance->TxRingPhys
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Instance->TxRing = (GMAC_DMA_DESC *)(UINTN)Instance->TxRingPhys;
  ZeroMem (Instance->TxRing, DescSize);

  // Allocate Rx Ring (< 4 GiB)
  Instance->RxRingPhys = 0xFFFFFFFFULL;
  Status = gBS->AllocatePages (
                  AllocateMaxAddress,
                  EfiBootServicesData,
                  NumberOfPages,
                  &Instance->RxRingPhys
                  );
  if (EFI_ERROR (Status)) {
    gBS->FreePages (Instance->TxRingPhys, NumberOfPages);
    Instance->TxRing     = NULL;
    Instance->TxRingPhys = 0;
    return Status;
  }

  Instance->RxRing = (GMAC_DMA_DESC *)(UINTN)Instance->RxRingPhys;
  ZeroMem (Instance->RxRing, DescSize);

  // Allocate Rx Buffers (< 4 GiB)
  for (Index = 0; Index < DESC_RING_SIZE; Index++) {
    Instance->RxBuffersPhys[Index] = 0xFFFFFFFFULL;
    Status = gBS->AllocatePages (
                    AllocateMaxAddress,
                    EfiBootServicesData,
                    EFI_SIZE_TO_PAGES (RX_BUFFER_SIZE),
                    &Instance->RxBuffersPhys[Index]
                    );
    if (EFI_ERROR (Status)) {
      while (Index > 0) {
        Index--;
        gBS->FreePages (Instance->RxBuffersPhys[Index], EFI_SIZE_TO_PAGES (RX_BUFFER_SIZE));
        Instance->RxBuffers[Index]     = NULL;
        Instance->RxBuffersPhys[Index] = 0;
      }
      gBS->FreePages (Instance->RxRingPhys, NumberOfPages);
      Instance->RxRing     = NULL;
      Instance->RxRingPhys = 0;
      gBS->FreePages (Instance->TxRingPhys, NumberOfPages);
      Instance->TxRing     = NULL;
      Instance->TxRingPhys = 0;
      return Status;
    }
    Instance->RxBuffers[Index] = (VOID *)(UINTN)Instance->RxBuffersPhys[Index];
  }

  GmacProgramDmaAndMac (Instance);
  GmacPhyDetect (Instance);
  GmacPhyUpdateLink (Instance);

  Instance->Mode.State = EfiSimpleNetworkInitialized;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
GmacSnpReset (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp,
  IN BOOLEAN                     ExtendedVerification
  )
{
  GMAC_SNP_INSTANCE  *Instance;
  EFI_STATUS         Status;

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = GMAC_SNP_INSTANCE_FROM_SNP (Snp);
  if (Instance->Signature != SNP_DRIVER_SIGNATURE) {
    return EFI_DEVICE_ERROR;
  }

  if (Instance->Mode.State != EfiSimpleNetworkInitialized) {
    return EFI_NOT_STARTED;
  }

  Status = GmacHwReset (Instance);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  GmacProgramDmaAndMac (Instance);
  GmacPhyUpdateLink (Instance);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
GmacSnpShutdown (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp
  )
{
  GMAC_SNP_INSTANCE  *Instance;
  UINTN              Index;

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = GMAC_SNP_INSTANCE_FROM_SNP (Snp);
  if (Instance->Signature != SNP_DRIVER_SIGNATURE) {
    return EFI_DEVICE_ERROR;
  }

  if (Instance->Mode.State != EfiSimpleNetworkInitialized) {
    return EFI_NOT_STARTED;
  }

  MmioAnd32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_TX_CTRL), ~GMAC_DMA_CH_TX_START);
  MmioAnd32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_RX_CTRL), ~GMAC_DMA_CH_RX_START);
  MmioAnd32 ((UINTN)(Instance->MacBase + GMAC_MAC_CONFIG), ~(GMAC_CONFIG_RE | GMAC_CONFIG_TE));

  for (Index = 0; Index < DESC_RING_SIZE; Index++) {
    if (Instance->RxBuffers[Index] != NULL) {
      gBS->FreePages (Instance->RxBuffersPhys[Index], EFI_SIZE_TO_PAGES (RX_BUFFER_SIZE));
      Instance->RxBuffers[Index]     = NULL;
      Instance->RxBuffersPhys[Index] = 0;
    }
  }

  if (Instance->RxRing != NULL) {
    gBS->FreePages (Instance->RxRingPhys, EFI_SIZE_TO_PAGES (sizeof (GMAC_DMA_DESC) * DESC_RING_SIZE));
    Instance->RxRing     = NULL;
    Instance->RxRingPhys = 0;
  }

  if (Instance->TxRing != NULL) {
    gBS->FreePages (Instance->TxRingPhys, EFI_SIZE_TO_PAGES (sizeof (GMAC_DMA_DESC) * DESC_RING_SIZE));
    Instance->TxRing     = NULL;
    Instance->TxRingPhys = 0;
  }

  Instance->Mode.State = EfiSimpleNetworkStarted;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
GmacSnpReceiveFilters (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp,
  IN UINT32                      Enable,
  IN UINT32                      Disable,
  IN BOOLEAN                     ResetMCastFilter,
  IN UINTN                       MCastFilterCnt OPTIONAL,
  IN EFI_MAC_ADDRESS             *MCastFilter OPTIONAL
  )
{
  GMAC_SNP_INSTANCE  *Instance;
  UINT32             Filter;

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = GMAC_SNP_INSTANCE_FROM_SNP (Snp);
  if (Instance->Signature != SNP_DRIVER_SIGNATURE) {
    return EFI_DEVICE_ERROR;
  }

  if (Instance->Mode.State != EfiSimpleNetworkInitialized) {
    return EFI_NOT_STARTED;
  }

  Filter = MmioRead32 ((UINTN)(Instance->MacBase + GMAC_MAC_PACKET_FILTER));

  if (Enable & EFI_SIMPLE_NETWORK_RECEIVE_PROMISCUOUS) {
    Filter |= GMAC_PKT_FILTER_PR;
  }
  if (Disable & EFI_SIMPLE_NETWORK_RECEIVE_PROMISCUOUS) {
    Filter &= ~GMAC_PKT_FILTER_PR;
  }

  if (Enable & EFI_SIMPLE_NETWORK_RECEIVE_MULTICAST) {
    Filter |= GMAC_PKT_FILTER_PM;
  }
  if (Disable & EFI_SIMPLE_NETWORK_RECEIVE_MULTICAST) {
    Filter &= ~GMAC_PKT_FILTER_PM;
  }

  if (Enable & EFI_SIMPLE_NETWORK_RECEIVE_BROADCAST) {
    Filter &= ~GMAC_PKT_FILTER_DBF;
  }
  if (Disable & EFI_SIMPLE_NETWORK_RECEIVE_BROADCAST) {
    Filter |= GMAC_PKT_FILTER_DBF;
  }

  MmioWrite32 ((UINTN)(Instance->MacBase + GMAC_MAC_PACKET_FILTER), Filter);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
GmacSnpStationAddress (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp,
  IN BOOLEAN                     Reset,
  IN EFI_MAC_ADDRESS             *NewMac OPTIONAL
  )
{
  GMAC_SNP_INSTANCE  *Instance;

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = GMAC_SNP_INSTANCE_FROM_SNP (Snp);
  if (Instance->Signature != SNP_DRIVER_SIGNATURE) {
    return EFI_DEVICE_ERROR;
  }

  if (Instance->Mode.State != EfiSimpleNetworkInitialized) {
    return EFI_NOT_STARTED;
  }

  if (Reset) {
    CopyMem (&Instance->Mode.CurrentAddress, &Instance->Mode.PermanentAddress, sizeof (EFI_MAC_ADDRESS));
  } else {
    if (NewMac == NULL) {
      return EFI_INVALID_PARAMETER;
    }
    CopyMem (&Instance->Mode.CurrentAddress, NewMac, sizeof (EFI_MAC_ADDRESS));
  }

  GmacWriteMacAddress (Instance, &Instance->Mode.CurrentAddress);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
GmacSnpStatistics (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp,
  IN BOOLEAN                     Reset,
  IN OUT UINTN                   *StatSize OPTIONAL,
  OUT EFI_NETWORK_STATISTICS     *Statistics OPTIONAL
  )
{
  return EFI_UNSUPPORTED;
}

EFI_STATUS
EFIAPI
GmacSnpMCastIpToMac (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp,
  IN BOOLEAN                     IPv6,
  IN EFI_IP_ADDRESS              *IP,
  OUT EFI_MAC_ADDRESS            *MAC
  )
{
  if ((Snp == NULL) || (IP == NULL) || (MAC == NULL)) {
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
GmacSnpNvData (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp,
  IN BOOLEAN                     ReadWrite,
  IN UINTN                       Offset,
  IN UINTN                       BufferSize,
  IN OUT VOID                    *Buffer
  )
{
  return EFI_UNSUPPORTED;
}

EFI_STATUS
EFIAPI
GmacSnpGetStatus (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp,
  OUT UINT32                     *InterruptStatus OPTIONAL,
  OUT VOID                       **TxBuf OPTIONAL
  )
{
  GMAC_SNP_INSTANCE  *Instance;
  UINT32             DmaStatus;
  UINTN              Index;

  if (Snp == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = GMAC_SNP_INSTANCE_FROM_SNP (Snp);
  if (Instance->Signature != SNP_DRIVER_SIGNATURE) {
    return EFI_DEVICE_ERROR;
  }

  if (Instance->Mode.State != EfiSimpleNetworkInitialized) {
    return EFI_NOT_STARTED;
  }

  DmaStatus = MmioRead32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_STATUS));

  if (InterruptStatus != NULL) {
    *InterruptStatus = 0;
    if (DmaStatus & GMAC_DMA_STATUS_RI) {
      *InterruptStatus |= EFI_SIMPLE_NETWORK_RECEIVE_INTERRUPT;
    }
    if (DmaStatus & GMAC_DMA_STATUS_TI) {
      *InterruptStatus |= EFI_SIMPLE_NETWORK_TRANSMIT_INTERRUPT;
    }
  }

  MmioWrite32 ((UINTN)(Instance->MacBase + GMAC_DMA_CH0_STATUS), DmaStatus & (GMAC_DMA_STATUS_TI | GMAC_DMA_STATUS_RI | GMAC_DMA_STATUS_NIS));

  if (TxBuf != NULL) {
    *TxBuf = NULL;
    for (Index = 0; Index < DESC_RING_SIZE; Index++) {
      if (Instance->TxBuffers[Index] != NULL) {
        InvalidateDataCacheRange (&Instance->TxRing[Index], sizeof (GMAC_DMA_DESC));
        if ((Instance->TxRing[Index].Des3 & DESC_TX_OWN) == 0) {
          *TxBuf = Instance->TxBuffers[Index];
          Instance->TxBuffers[Index] = NULL;
          break;
        }
      }
    }
  }

  GmacPhyUpdateLink (Instance);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
GmacSnpTransmit (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp,
  IN UINTN                       HeaderSize,
  IN UINTN                       BufferSize,
  IN VOID                        *Buffer,
  IN EFI_MAC_ADDRESS             *SrcAddr OPTIONAL,
  IN EFI_MAC_ADDRESS             *DestAddr OPTIONAL,
  IN UINT16                      *Protocol OPTIONAL
  )
{
  GMAC_SNP_INSTANCE      *Instance;
  GMAC_DMA_DESC          *Desc;
  PHYSICAL_ADDRESS       PhysAddr;
  UINT32                 Current;
  UINT8                  *Frame;

  if ((Snp == NULL) || (Buffer == NULL) || (BufferSize == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = GMAC_SNP_INSTANCE_FROM_SNP (Snp);
  if (Instance->Signature != SNP_DRIVER_SIGNATURE) {
    return EFI_DEVICE_ERROR;
  }

  if (Instance->Mode.State != EfiSimpleNetworkInitialized) {
    return EFI_NOT_STARTED;
  }

  Current = Instance->TxCurrent;
  Desc = &Instance->TxRing[Current];

  InvalidateDataCacheRange (Desc, sizeof (GMAC_DMA_DESC));
  if (Desc->Des3 & DESC_TX_OWN) {
    return EFI_NOT_READY;
  }

  if (HeaderSize != 0) {
    if ((DestAddr == NULL) || (Protocol == NULL)) {
      return EFI_INVALID_PARAMETER;
    }
    Frame = (UINT8 *)Buffer;
    CopyMem (&Frame[0], DestAddr, 6);
    if (SrcAddr != NULL) {
      CopyMem (&Frame[6], SrcAddr, 6);
    } else {
      CopyMem (&Frame[6], &Instance->Mode.CurrentAddress, 6);
    }
    Frame[12] = (UINT8)(*Protocol >> 8);
    Frame[13] = (UINT8)(*Protocol & 0xFF);
  }

  PhysAddr = (PHYSICAL_ADDRESS)(UINTN)Buffer;
  Instance->TxBuffers[Current] = Buffer;

  Desc->Des0 = (UINT32)PhysAddr;
  Desc->Des1 = (UINT32)(PhysAddr >> 32);
  Desc->Des2 = (UINT32)BufferSize;
  Desc->Des3 = DESC_TX_OWN | DESC_TX_IOC | DESC_TX_FD | DESC_TX_LD | (UINT32)BufferSize;

  WriteBackDataCacheRange (Buffer, BufferSize);
  WriteBackDataCacheRange (Desc, sizeof (GMAC_DMA_DESC));
  MemoryFence ();

  Instance->TxCurrent = (Current + 1) % DESC_RING_SIZE;

  MmioWrite32 (
    (UINTN)(Instance->MacBase + GMAC_DMA_CH0_TXDESC_TAIL_PTR),
    (UINT32)(Instance->TxRingPhys + sizeof (GMAC_DMA_DESC) * Instance->TxCurrent)
    );

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
GmacSnpReceive (
  IN EFI_SIMPLE_NETWORK_PROTOCOL *Snp,
  OUT UINTN                      *HeaderSize OPTIONAL,
  IN OUT UINTN                   *BufferSize,
  OUT VOID                       *Buffer,
  OUT EFI_MAC_ADDRESS            *SrcAddr OPTIONAL,
  OUT EFI_MAC_ADDRESS            *DestAddr OPTIONAL,
  OUT UINT16                     *Protocol OPTIONAL
  )
{
  GMAC_SNP_INSTANCE  *Instance;
  GMAC_DMA_DESC      *Desc;
  UINT32             Current;
  UINTN              FrameLength;
  UINT8              *Pkt;

  if ((Snp == NULL) || (BufferSize == NULL) || (Buffer == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Instance = GMAC_SNP_INSTANCE_FROM_SNP (Snp);
  if (Instance->Signature != SNP_DRIVER_SIGNATURE) {
    return EFI_DEVICE_ERROR;
  }

  if (Instance->Mode.State != EfiSimpleNetworkInitialized) {
    return EFI_NOT_STARTED;
  }

  Current = Instance->RxCurrent;
  Desc = &Instance->RxRing[Current];

  InvalidateDataCacheRange (Desc, sizeof (GMAC_DMA_DESC));
  if (Desc->Des3 & DESC_RX_OWN) {
    return EFI_NOT_READY;
  }

  FrameLength = Desc->Des3 & 0x7FFF;
  if (FrameLength > *BufferSize) {
    *BufferSize = FrameLength;
    return EFI_BUFFER_TOO_SMALL;
  }

  Pkt = (UINT8 *)Instance->RxBuffers[Current];
  InvalidateDataCacheRange (Pkt, FrameLength);
  CopyMem (Buffer, Pkt, FrameLength);
  *BufferSize = FrameLength;

  if (HeaderSize != NULL) {
    *HeaderSize = 14;
  }
  if (DestAddr != NULL) {
    CopyMem (DestAddr, &Pkt[0], 6);
  }
  if (SrcAddr != NULL) {
    CopyMem (SrcAddr, &Pkt[6], 6);
  }
  if (Protocol != NULL) {
    *Protocol = (UINT16)((Pkt[12] << 8) | Pkt[13]);
  }

  Desc->Des0 = (UINT32)Instance->RxBuffersPhys[Current];
  Desc->Des1 = (UINT32)(Instance->RxBuffersPhys[Current] >> 32);
  Desc->Des2 = 0;
  Desc->Des3 = DESC_RX_OWN | DESC_RX_IOC | DESC_RX_BUF1V;

  WriteBackDataCacheRange (Desc, sizeof (GMAC_DMA_DESC));
  MemoryFence ();

  Instance->RxCurrent = (Current + 1) % DESC_RING_SIZE;
  MmioWrite32 (
    (UINTN)(Instance->MacBase + GMAC_DMA_CH0_RXDESC_TAIL_PTR),
    (UINT32)(Instance->RxRingPhys + sizeof (GMAC_DMA_DESC) * Current)
    );

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
GmacDriverBindingSupported (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   ControllerHandle,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath OPTIONAL
  )
{
  EFI_STATUS                        Status;
  NON_DISCOVERABLE_DEVICE           *Dev;
  NON_DISCOVERABLE_DEVICE_RESOURCE  *Res;

  Status = gBS->OpenProtocol (
                  ControllerHandle,
                  &gEdkiiNonDiscoverableDeviceProtocolGuid,
                  (VOID **)&Dev,
                  This->DriverBindingHandle,
                  ControllerHandle,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = EFI_UNSUPPORTED;
  if ((Dev != NULL) && (Dev->Resources != NULL)) {
    Res = Dev->Resources;
    while (Res->Type != NonDiscoverableDeviceResourceEnd) {
      if (Res->Type == NonDiscoverableDeviceResourceMemory) {
        if ((Res->AddrRangeMin & ~0x10000ULL) == GMAC_DEFAULT_BASE_ADDR) {
          Status = EFI_SUCCESS;
          break;
        }
      }
      Res++;
    }
  }

  gBS->CloseProtocol (
         ControllerHandle,
         &gEdkiiNonDiscoverableDeviceProtocolGuid,
         This->DriverBindingHandle,
         ControllerHandle
         );

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
GmacDriverBindingStart (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   ControllerHandle,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath OPTIONAL
  )
{
  EFI_STATUS                        Status;
  NON_DISCOVERABLE_DEVICE           *Dev;
  NON_DISCOVERABLE_DEVICE_RESOURCE  *Res;
  GMAC_SNP_INSTANCE                 *Instance;
  EFI_PHYSICAL_ADDRESS              MacBase;

  Status = gBS->OpenProtocol (
                  ControllerHandle,
                  &gEdkiiNonDiscoverableDeviceProtocolGuid,
                  (VOID **)&Dev,
                  This->DriverBindingHandle,
                  ControllerHandle,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  MacBase = GMAC_DEFAULT_BASE_ADDR;
  if ((Dev != NULL) && (Dev->Resources != NULL)) {
    Res = Dev->Resources;
    while (Res->Type != NonDiscoverableDeviceResourceEnd) {
      if (Res->Type == NonDiscoverableDeviceResourceMemory) {
        MacBase = Res->AddrRangeMin;
        break;
      }
      Res++;
    }
  }

  Status = gBS->AllocatePool (
                  EfiBootServicesData,
                  sizeof (GMAC_SNP_INSTANCE),
                  (VOID **)&Instance
                  );
  if (EFI_ERROR (Status)) {
    gBS->CloseProtocol (
           ControllerHandle,
           &gEdkiiNonDiscoverableDeviceProtocolGuid,
           This->DriverBindingHandle,
           ControllerHandle
           );
    return Status;
  }

  ZeroMem (Instance, sizeof (GMAC_SNP_INSTANCE));

  Instance->Signature            = SNP_DRIVER_SIGNATURE;
  Instance->MacBase              = MacBase;
  Instance->IsGmac1              = (MacBase == ETH1_BASE);
  Instance->ControllerHandle     = ControllerHandle;
  EfiInitializeLock (&Instance->Lock, TPL_NOTIFY);

  Instance->Snp.Revision         = EFI_SIMPLE_NETWORK_PROTOCOL_REVISION;
  Instance->Snp.Start            = GmacSnpStart;
  Instance->Snp.Stop             = GmacSnpStop;
  Instance->Snp.Initialize       = GmacSnpInitialize;
  Instance->Snp.Reset            = GmacSnpReset;
  Instance->Snp.Shutdown         = GmacSnpShutdown;
  Instance->Snp.ReceiveFilters   = GmacSnpReceiveFilters;
  Instance->Snp.StationAddress   = GmacSnpStationAddress;
  Instance->Snp.Statistics       = GmacSnpStatistics;
  Instance->Snp.MCastIpToMac     = GmacSnpMCastIpToMac;
  Instance->Snp.NvData           = GmacSnpNvData;
  Instance->Snp.GetStatus        = GmacSnpGetStatus;
  Instance->Snp.Transmit         = GmacSnpTransmit;
  Instance->Snp.Receive          = GmacSnpReceive;
  Instance->Snp.Mode             = &Instance->Mode;

  Instance->Mode.State           = EfiSimpleNetworkStopped;
  Instance->Mode.HwAddressSize   = 6;
  Instance->Mode.MediaHeaderSize = 14;
  Instance->Mode.MaxPacketSize   = 1500;
  Instance->Mode.NvRamSize       = 0;
  Instance->Mode.NvRamAccessSize = 0;
  Instance->Mode.ReceiveFilterMask = EFI_SIMPLE_NETWORK_RECEIVE_UNICAST |
                                    EFI_SIMPLE_NETWORK_RECEIVE_MULTICAST |
                                    EFI_SIMPLE_NETWORK_RECEIVE_BROADCAST |
                                    EFI_SIMPLE_NETWORK_RECEIVE_PROMISCUOUS;
  Instance->Mode.ReceiveFilterSetting = EFI_SIMPLE_NETWORK_RECEIVE_UNICAST |
                                        EFI_SIMPLE_NETWORK_RECEIVE_BROADCAST;
  Instance->Mode.MaxMCastFilterCount = 0;
  Instance->Mode.MCastFilterCount    = 0;
  Instance->Mode.MacAddressChangeable = TRUE;
  Instance->Mode.MultipleTxSupported  = TRUE;
  Instance->Mode.MediaPresentSupported = TRUE;
  Instance->Mode.MediaPresent         = FALSE;

  /*
   * Read the provisioned MAC address from ConfigParamsManageProtocol if available;
   * otherwise fall back to a locally-administered default test MAC address.
   */
  {
    CIX_CONFIG_PARAMS_MANAGE_PROTOCOL  *ConfigParams;
    CONFIG_PARAMS_DATA_ENTRY           Entry;
    UINT64                             MacVal;
    UINTN                              BufSize;
    EFI_STATUS                         CfgStatus;

    MacVal    = 0;
    BufSize   = sizeof (MacVal);
    CfgStatus = gBS->LocateProtocol (&gCixConfigParamsManageProtocolGuid, NULL, (VOID **)&ConfigParams);
    if (!EFI_ERROR (CfgStatus) && (ConfigParams != NULL) && (ConfigParams->FindEntry != NULL)) {
      CfgStatus = ConfigParams->FindEntry (
                                  ConfigParams,
                                  Instance->IsGmac1 ? PARAMS_DATA_GMAC1_MACADDRESS_ID : PARAMS_DATA_GMAC0_MACADDRESS_ID,
                                  &Entry,
                                  &MacVal,
                                  &BufSize
                                  );
    }

    if (!EFI_ERROR (CfgStatus) && (MacVal != 0)) {
      Instance->Mode.PermanentAddress.Addr[0] = (UINT8)(MacVal & 0xFF);
      Instance->Mode.PermanentAddress.Addr[1] = (UINT8)((MacVal >> 8) & 0xFF);
      Instance->Mode.PermanentAddress.Addr[2] = (UINT8)((MacVal >> 16) & 0xFF);
      Instance->Mode.PermanentAddress.Addr[3] = (UINT8)((MacVal >> 24) & 0xFF);
      Instance->Mode.PermanentAddress.Addr[4] = (UINT8)((MacVal >> 32) & 0xFF);
      Instance->Mode.PermanentAddress.Addr[5] = (UINT8)((MacVal >> 40) & 0xFF);
    } else {
      /* Fallback dummy MAC when no valid address is provisioned in ConfigParams. */
      Instance->Mode.PermanentAddress.Addr[0] = 0x00;
      Instance->Mode.PermanentAddress.Addr[1] = 0x55;
      Instance->Mode.PermanentAddress.Addr[2] = 0x7B;
      Instance->Mode.PermanentAddress.Addr[3] = 0xB5;
      Instance->Mode.PermanentAddress.Addr[4] = 0x7D;
      Instance->Mode.PermanentAddress.Addr[5] = 0xF7;
    }
  }
  CopyMem (&Instance->Mode.CurrentAddress, &Instance->Mode.PermanentAddress, sizeof (EFI_MAC_ADDRESS));
  SetMem (&Instance->Mode.BroadcastAddress, sizeof (EFI_MAC_ADDRESS), 0xFF);

  CopyMem (&Instance->DevicePath, &mGmacDevicePathTemplate, sizeof (GMAC_DEVICE_PATH));

  {
    EFI_DEVICE_PATH_PROTOCOL  *ExistingDp;

    Status = gBS->HandleProtocol (
                    ControllerHandle,
                    &gEfiDevicePathProtocolGuid,
                    (VOID **)&ExistingDp
                    );
    if (EFI_ERROR (Status)) {
      Instance->InstalledDevicePath = TRUE;
      Status = gBS->InstallMultipleProtocolInterfaces (
                      &ControllerHandle,
                      &gEfiSimpleNetworkProtocolGuid,
                      &Instance->Snp,
                      &gEfiDevicePathProtocolGuid,
                      &Instance->DevicePath,
                      NULL
                      );
    } else {
      Instance->InstalledDevicePath = FALSE;
      Status = gBS->InstallMultipleProtocolInterfaces (
                      &ControllerHandle,
                      &gEfiSimpleNetworkProtocolGuid,
                      &Instance->Snp,
                      NULL
                      );
    }
  }
  if (EFI_ERROR (Status)) {
    gBS->FreePool (Instance);
    gBS->CloseProtocol (
           ControllerHandle,
           &gEdkiiNonDiscoverableDeviceProtocolGuid,
           This->DriverBindingHandle,
           ControllerHandle
           );
    return Status;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
GmacDriverBindingStop (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   ControllerHandle,
  IN UINTN                        NumberOfChildren,
  IN EFI_HANDLE                   *ChildHandleBuffer OPTIONAL
  )
{
  EFI_STATUS                   Status;
  EFI_SIMPLE_NETWORK_PROTOCOL  *Snp;
  GMAC_SNP_INSTANCE            *Instance;

  Status = gBS->OpenProtocol (
                  ControllerHandle,
                  &gEfiSimpleNetworkProtocolGuid,
                  (VOID **)&Snp,
                  This->DriverBindingHandle,
                  ControllerHandle,
                  EFI_OPEN_PROTOCOL_GET_PROTOCOL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Instance = GMAC_SNP_INSTANCE_FROM_SNP (Snp);

  if (Instance->ExitBootServicesEvent != NULL) {
    gBS->CloseEvent (Instance->ExitBootServicesEvent);
    Instance->ExitBootServicesEvent = NULL;
  }

  if (Instance->InstalledDevicePath) {
    Status = gBS->UninstallMultipleProtocolInterfaces (
                    ControllerHandle,
                    &gEfiSimpleNetworkProtocolGuid,
                    &Instance->Snp,
                    &gEfiDevicePathProtocolGuid,
                    &Instance->DevicePath,
                    NULL
                    );
  } else {
    Status = gBS->UninstallMultipleProtocolInterfaces (
                    ControllerHandle,
                    &gEfiSimpleNetworkProtocolGuid,
                    &Instance->Snp,
                    NULL
                    );
  }
  if (EFI_ERROR (Status)) {
    return Status;
  }

  gBS->CloseProtocol (
         ControllerHandle,
         &gEdkiiNonDiscoverableDeviceProtocolGuid,
         This->DriverBindingHandle,
         ControllerHandle
         );

  gBS->FreePool (Instance);
  return EFI_SUCCESS;
}

STATIC EFI_DRIVER_BINDING_PROTOCOL  mGmacDriverBinding = {
  GmacDriverBindingSupported,
  GmacDriverBindingStart,
  GmacDriverBindingStop,
  0x10,
  NULL,
  NULL
};

EFI_STATUS
EFIAPI
GmacSnpDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  UINTN       NumHandles;
  EFI_HANDLE  *HandleBuffer;
  UINTN       Index;

  Status = EfiLibInstallDriverBindingComponentName2 (
             ImageHandle,
             SystemTable,
             &mGmacDriverBinding,
             ImageHandle,
             NULL,
             NULL
             );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  // Connect discovered controllers
  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEdkiiNonDiscoverableDeviceProtocolGuid,
                  NULL,
                  &NumHandles,
                  &HandleBuffer
                  );
  if (!EFI_ERROR (Status)) {
    for (Index = 0; Index < NumHandles; Index++) {
      gBS->ConnectController (HandleBuffer[Index], NULL, NULL, TRUE);
    }
    gBS->FreePool (HandleBuffer);
  }

  return EFI_SUCCESS;
}
