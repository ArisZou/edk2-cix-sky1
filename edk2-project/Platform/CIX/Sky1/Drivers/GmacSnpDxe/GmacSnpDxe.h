/** @file
  Simple Networking Protocol Driver (SNP) DXE Driver for CIX Sky1 GMAC
  (Cadence GEM / MACB Ethernet Controller).

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved
  Copyright (c) 2023, CIX, Ltd. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef __GMAC_SNP_DXE_H__
#define __GMAC_SNP_DXE_H__

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CixPostCodeLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/DmaLib.h>
#include <Library/HwMutexLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/NetLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/ClockId.h>
#include <Protocol/ComponentName.h>
#include <Protocol/ComponentName2.h>
#include <Protocol/ConfigParamsManageProtocol.h>
#include <Protocol/DevicePath.h>
#include <Protocol/DriverBinding.h>
#include <Protocol/HardwareInterrupt.h>
#include <Protocol/NonDiscoverableDevice.h>
#include <Protocol/ResetId.h>
#include <Protocol/SimpleNetwork.h>
#include <InterruptId.h>
#include <MemoryMap.h>

#define SNP_DRIVER_SIGNATURE  SIGNATURE_32 ('s', 'n', 'd', 's')

#define GMAC_MAX_QUEUES       8
#define GMAC_TX_RING_SIZE     512
#define GMAC_RX_RING_SIZE     512
#define GMAC_JUMBO_MAX_LEN    0x2800
#define GMAC_STD_BUF_SIZE     0x600
#define GMAC_DMA_BURST_LEN    16
#define GMAC_TX_RECYCLE_INC   32
#define GMAC_TX_RECYCLE_MAX   0xFFFF

/* Cadence GEM / MACB Register Offsets */
#define GEM_NCR                  0x0000
#define   GEM_NCR_LLB            BIT1
#define   GEM_NCR_RE             BIT2
#define   GEM_NCR_TE             BIT3
#define   GEM_NCR_MPE            BIT4
#define   GEM_NCR_CLRSTAT        BIT5
#define   GEM_NCR_TSTART         BIT9
#define   GEM_NCR_THALT          BIT10
#define   GEM_NCR_2PT5G          BIT28

#define GEM_NCFGR                0x0004
#define   GEM_NCFGR_SPD          BIT0
#define   GEM_NCFGR_FD           BIT1
#define   GEM_NCFGR_JFRAME       BIT3
#define   GEM_NCFGR_CAF          BIT4
#define   GEM_NCFGR_NBC          BIT5
#define   GEM_NCFGR_MTI          BIT6
#define   GEM_NCFGR_MAXFS        BIT8
#define   GEM_NCFGR_GBE          BIT10
#define   GEM_NCFGR_PAE          BIT13
#define   GEM_NCFGR_RFCS         BIT17
#define   GEM_NCFGR_CLK_SHIFT    18
#define   GEM_NCFGR_DBW_SHIFT    21
#define   GEM_NCFGR_RXCOEN       BIT24

#define GEM_NSR                  0x0008
#define   GEM_NSR_IDLE           BIT2

#define GEM_USRIO                0x000C
#define   GEM_USRIO_MII          BIT0

#define GEM_DCFGR                0x0010
#define   GEM_DCFGR_FBLDO_MASK   0x0000001FU
#define   GEM_DCFGR_ENDIA_PKT    BIT6
#define   GEM_DCFGR_ENDIA_DESC   BIT7
#define   GEM_DCFGR_RXBMS_FULL   (0x3U << 8)
#define   GEM_DCFGR_TXCOEN       BIT11
#define   GEM_DCFGR_DRBS_SHIFT   16
#define   GEM_DCFGR_DRBS_MASK    0x00FF0000U
#define   GEM_DCFGR_ADDR64       BIT30

#define GEM_TSR                  0x0014
#define   GEM_TSR_UBR            BIT0
#define   GEM_TSR_TGO            BIT3
#define   GEM_TSR_COMP           BIT5

#define GEM_RBQP                 0x0018
#define GEM_TBQP                 0x001C
#define GEM_RSR                  0x0020
#define GEM_ISR                  0x0024
#define GEM_IER                  0x0028
#define GEM_IDR                  0x002C
#define GEM_IMR                  0x0030

/* Interrupt status/enable/disable/mask bits */
#define GEM_INT_RCOMP            BIT1
#define GEM_INT_RXUBR            BIT2
#define GEM_INT_TXUBR            BIT3
#define GEM_INT_TUND             BIT4
#define GEM_INT_RLE              BIT5
#define GEM_INT_TXERR            BIT6
#define GEM_INT_TCOMP            BIT7
#define GEM_INT_RXOVR            BIT10
#define GEM_INT_HRESP            BIT11

#define GEM_TX_ERR_MASK          (GEM_INT_TUND | GEM_INT_RLE | GEM_INT_TXERR)
#define GEM_TX_INT_MASK          (GEM_INT_TXUBR | GEM_TX_ERR_MASK | GEM_INT_TCOMP)
#define GEM_COMMON_INT_MASK      (GEM_TX_INT_MASK | GEM_INT_HRESP)

#define GEM_MAN                  0x0034
#define   GEM_MAN_SOF_C22        (0x1U << 30)
#define   GEM_MAN_OP_WRITE       (0x1U << 28)
#define   GEM_MAN_OP_READ        (0x2U << 28)
#define   GEM_MAN_PHYA_SHIFT     23
#define   GEM_MAN_REGA_SHIFT     18
#define   GEM_MAN_CODE           (0x2U << 16)
#define   GEM_MAN_DATA_MASK      0xFFFFU

#define GEM_PBUFTXCUTTHRU        0x0040
#define   GEM_PBUFTXCUTTHRU_VAL  0x8000017FU
#define GEM_JML                  0x0048
#define GEM_HRB                  0x0080
#define GEM_HRT                  0x0084
#define GEM_SA1B                 0x0088
#define GEM_SA1T                 0x008C
#define GEM_SA2B                 0x0090
#define GEM_SA2T                 0x0094
#define GEM_SA3B                 0x0098
#define GEM_SA3T                 0x009C
#define GEM_SA4B                 0x00A0
#define GEM_SA4T                 0x00A4

/* Hardware Statistics Registers */
#define GEM_OCTTXLO              0x0100
#define GEM_OCTTXHI              0x0104
#define GEM_FRMTXOK              0x0108
#define GEM_BCFRMTX              0x010C
#define GEM_MCFRMTX              0x0110
#define GEM_SCF                  0x0138
#define GEM_MCF                  0x013C
#define GEM_ECOL                 0x0140
#define GEM_LCOL                 0x0144
#define GEM_OCTRXLO              0x0150
#define GEM_OCTRXHI              0x0154
#define GEM_FRMRXOK              0x0158
#define GEM_BCFRMRX              0x015C
#define GEM_MCFRMRX              0x0160
#define GEM_USIZEFRMS            0x0184
#define GEM_OSIZEFRMS            0x0188
#define GEM_FCSE                 0x0190

/* Design Configuration Registers */
#define GEM_DCFG1                0x0280
#define   GEM_DCFG1_IRQCOR       BIT23
#define   GEM_DCFG1_DBW_SHIFT    25
#define   GEM_DCFG1_DBW_MASK     0x7U
#define GEM_DCFG6                0x0294
#define   GEM_DCFG6_DAW64        BIT23
#define GEM_DCFG10               0x02A4
#define   GEM_DCFG10_RXBD_SHIFT  8
#define   GEM_DCFG10_TXBD_SHIFT  12

/* Priority Queue Registers (q = 1..7) */
#define GEM_ISRPQ(q)             (0x0400U + (((q) - 1U) * 4U))
#define GEM_TBQPQ(q)             (0x0440U + (((q) - 1U) * 4U))
#define GEM_RBQPQ(q)             (0x0480U + (((q) - 1U) * 4U))
#define GEM_RBQSQ(q)             (0x04A0U + (((q) - 1U) * 4U))
#define GEM_TBQPH                0x04C8
#define GEM_RBQPH                0x04D4
#define GEM_TX_Q_SEG_ALLOC_Q0TO7 0x05A0
#define GEM_IERPQ(q)             (0x0600U + (((q) - 1U) * 4U))
#define GEM_IDRPQ(q)             (0x0620U + (((q) - 1U) * 4U))
#define GEM_IMRPQ(q)             (0x0640U + (((q) - 1U) * 4U))

/* Driver Capability Flags */
#define GMAC_CAPS_ISR_CLEAR_ON_WRITE  BIT0
#define GMAC_CAPS_JUMBO               BIT5
#define GMAC_CAPS_BD_RD_PREFETCH      BIT7
#define GMAC_CAPS_NEEDS_RSTONUBR      BIT8
#define GMAC_CAPS_2PT5G               BIT9
#define GMAC_CAPS_IS_GEM              BIT31

/* Hardware DMA Descriptor Capabilities */
#define HW_DMA_CAP_32B                0x00
#define HW_DMA_CAP_64B                BIT0
#define HW_DMA_CAP_PTP                BIT1

/* Descriptor Control/Address Bits */
#define GEM_RXADDR_USED               BIT0
#define GEM_RXADDR_WRAP               BIT1
#define GEM_RXCTRL_SOF                BIT14
#define GEM_RXCTRL_EOF                BIT15
#define GEM_RXCTRL_WHOLE_FRAME        (GEM_RXCTRL_SOF | GEM_RXCTRL_EOF)

#define GEM_TXCTRL_LAST               BIT15
#define GEM_TXCTRL_NOCRC              BIT16
#define GEM_TXCTRL_TX_ERR_EXHAUST     BIT27
#define GEM_TXCTRL_WRAP               BIT30
#define GEM_TXCTRL_USED               BIT31

/* IEEE 802.3 MII PHY Registers & RTL8211F Paged Registers */
#define MII_BMCR                      0x00
#define   MII_BMCR_ANRESTART          BIT9
#define   MII_BMCR_ANENABLE           BIT12
#define   MII_BMCR_RESET              BIT15
#define MII_BMSR                      0x01
#define   MII_BMSR_LSTATUS            BIT2
#define   MII_BMSR_ANEGCAPABLE        BIT3
#define MII_PHYSID1                   0x02
#define MII_PHYSID2                   0x03
#define MII_ADVERTISE                 0x04
#define   MII_ADVERTISE_10HALF        BIT5
#define   MII_ADVERTISE_10FULL        BIT6
#define   MII_ADVERTISE_100HALF       BIT7
#define   MII_ADVERTISE_100FULL       BIT8
#define   MII_ADVERTISE_ALL           (MII_ADVERTISE_10HALF | MII_ADVERTISE_10FULL | \
                                       MII_ADVERTISE_100HALF | MII_ADVERTISE_100FULL)
#define MII_LPA                       0x05
#define MII_CTRL1000                  0x09
#define   MII_CTRL1000_1000HALF       BIT8
#define   MII_CTRL1000_1000FULL       BIT9
#define MII_STAT1000                  0x0A
#define   MII_STAT1000_1000HALF       BIT10
#define   MII_STAT1000_1000FULL       BIT11

#define RTL8211F_PAGSR                0x1F
#define RTL8211F_PAGE_PHYSR           0x0A43
#define   RTL8211F_PHYSR              0x1A
#define   RTL8211F_PHYINTSR           0x1D
#define RTL8211F_PAGE_MIICR           0x0D08
#define   RTL8211F_MIICR1             0x11
#define   RTL8211F_MIICR1_TX_DELAY    BIT8
#define   RTL8211F_MIICR2             0x15
#define   RTL8211F_MIICR2_RX_DELAY    BIT3

#define PHY_INTERFACE_RGMII           4

#define SPEED_10                      10
#define SPEED_100                     100
#define SPEED_1000                    1000

#define DUPLEX_HALF                   0
#define DUPLEX_FULL                   1

/* Local RCSU CFG0 bit for 10/100M mode */
#define ETH_LOCAL_RCSU_GMAC_CFG0_RMII_10_100  BIT28

typedef struct {
  UINT32    Addr;
  UINT32    Ctrl;
} GMAC_DMA_DESC;

typedef struct {
  UINT32    Addrh;
  UINT32    Resvd;
} GMAC_DMA_DESC_64;

typedef struct {
  VOID                *Buf;
  PHYSICAL_ADDRESS    DmaAddr;
  UINT32              Length;
  VOID                *Mapping;
  BOOLEAN             LastFrag;
} GMAC_BUF_INFO;

typedef struct _MAC_DRIVER MAC_DRIVER;

typedef struct {
  MAC_DRIVER          *MacDriver;
  UINT32              ISR;
  UINT32              IER;
  UINT32              IDR;
  UINT32              IMR;
  UINT32              TBQP;
  UINT32              TBQPH;
  UINT32              RBQS;
  UINT32              RBQP;
  UINT32              RBQPH;
  UINT32              TxHead;
  UINT32              TxTail;
  GMAC_DMA_DESC       *TxRing;
  GMAC_BUF_INFO       *TxSkb;
  PHYSICAL_ADDRESS    TxRingDma;
  BOOLEAN             TxRestart;
  UINT32              RxPreparedHead;
  UINT32              RxTail;
  GMAC_DMA_DESC       *RxRing;
  GMAC_BUF_INFO       *RxSkb;
  PHYSICAL_ADDRESS    RxRingDma;
  UINT32              RxPackets;
  UINT32              RxBytes;
  UINT32              RxDropped;
  UINT32              TxPackets;
  UINT32              TxBytes;
  VOID                *TxRingMapping;
  VOID                *RxRingMapping;
} GMAC_QUEUE;

struct _MAC_DRIVER {
  UINT32             ApbClockMHz;
  UINT32             ClockMHz;
  UINT8              QueueEnMap;
  UINT8              QueueSegmentNum[GMAC_MAX_QUEUES];
  BOOLEAN            DuplexEn;
  BOOLEAN            RxPauseEn;
  UINTN              BaseAddr;
  EFI_MAC_ADDRESS    MacAddr;
  BOOLEAN            IsLittleEndian;
  UINT32             NumQueues;
  UINT32             QueueMask;
  GMAC_QUEUE         Queues[GMAC_MAX_QUEUES];
  UINT32             RxRingSize;
  UINT32             TxRingSize;
  UINT32             RxBufferSize;
  UINT32             RxOverrunCount;
  UINT32             Caps;
  UINT32             DmaBurstLength;
  UINT32             PhyInterface;
  UINT32             MaxTxLength;
  UINT32             RxFrmLenMask;
  UINT32             JumboMaxLen;
  UINT8              HwDmaCap;
  UINT32             RxBdRdPrefetch;
  UINT32             TxBdRdPrefetch;
  UINT32             RxIrqMask;
};

typedef struct {
  UINT32    PhyAddr;
  UINT32    PhyCurrentLink;
  UINT32    PhyOldLink;
} PHY_DRIVER;

typedef struct {
  UINT32                         Signature;
  EFI_HANDLE                     ControllerHandle;
  EFI_SIMPLE_NETWORK_PROTOCOL    Snp;
  EFI_SIMPLE_NETWORK_MODE        SnpMode;
  EFI_NETWORK_STATISTICS         Stats;
  MAC_DRIVER                     MacDriver;
  PHY_DRIVER                     PhyDriver;
  NON_DISCOVERABLE_DEVICE        *Dev;
  EFI_LOCK                       Lock;
  VOID                           **RecycledTxBuf;
  UINT32                         MaxRecycledTxBuf;
  UINT32                         RecycledTxBufCount;
} SIMPLE_NETWORK_DRIVER;

#define INSTANCE_FROM_SNP_THIS(a) \
  CR (a, SIMPLE_NETWORK_DRIVER, Snp, SNP_DRIVER_SIGNATURE)

/* SNP Protocol Function Declarations */
EFI_STATUS
EFIAPI
SnpStart (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp
  );

EFI_STATUS
EFIAPI
SnpStop (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp
  );

EFI_STATUS
EFIAPI
SnpInitialize (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN UINTN                        ExtraRxBufferSize OPTIONAL,
  IN UINTN                        ExtraTxBufferSize OPTIONAL
  );

EFI_STATUS
EFIAPI
SnpReset (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN BOOLEAN                      ExtendedVerification
  );

EFI_STATUS
EFIAPI
SnpShutdown (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp
  );

EFI_STATUS
EFIAPI
SnpReceiveFilters (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN UINT32                       Enable,
  IN UINT32                       Disable,
  IN BOOLEAN                      ResetMCastFilter,
  IN UINTN                        MCastFilterCnt OPTIONAL,
  IN EFI_MAC_ADDRESS              *MCastFilter OPTIONAL
  );

EFI_STATUS
EFIAPI
SnpStationAddress (
  IN EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN BOOLEAN                      Reset,
  IN EFI_MAC_ADDRESS              *NewMac OPTIONAL
  );

EFI_STATUS
EFIAPI
SnpStatistics (
  IN     EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN     BOOLEAN                      Reset,
  IN OUT UINTN                        *StatSize OPTIONAL,
  OUT    EFI_NETWORK_STATISTICS       *Statistics OPTIONAL
  );

EFI_STATUS
EFIAPI
SnpMcastIptoMac (
  IN  EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN  BOOLEAN                      IPv6,
  IN  EFI_IP_ADDRESS               *IP,
  OUT EFI_MAC_ADDRESS              *MAC
  );

EFI_STATUS
EFIAPI
SnpNvData (
  IN     EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  IN     BOOLEAN                      ReadWrite,
  IN     UINTN                        Offset,
  IN     UINTN                        BufferSize,
  IN OUT VOID                         *Buffer
  );

EFI_STATUS
EFIAPI
SnpGetStatus (
  IN  EFI_SIMPLE_NETWORK_PROTOCOL  *Snp,
  OUT UINT32                       *InterruptStatus OPTIONAL,
  OUT VOID                         **TxBuf OPTIONAL
  );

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
  );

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
  );

/* ExitBootServices teardown helper */
VOID
GmacClkRstExitBootServicesShutdown (
  IN BOOLEAN  Gmac0Enable,
  IN BOOLEAN  Gmac1Enable
  );

#endif // __GMAC_SNP_DXE_H__
