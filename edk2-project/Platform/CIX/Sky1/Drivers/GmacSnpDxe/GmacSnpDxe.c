/** @file
  Simple Networking Protocol Driver (SNP) DXE Driver for CIX Sky1 GMAC.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved
  Copyright (c) 2023, CIX, Ltd. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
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
#define GMAC_MAC_MDIO_DATA               0x0204
#define GMAC_MAC_ADDR0_HIGH              0x0300
#define GMAC_MAC_ADDR0_LOW               0x0304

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

  GMAC_DMA_DESC                  *TxRing;
  PHYSICAL_ADDRESS               TxRingPhys;
  VOID                           *TxRingMap;

  GMAC_DMA_DESC                  *RxRing;
  PHYSICAL_ADDRESS               RxRingPhys;
  VOID                           *RxRingMap;

  VOID                           *RxBuffers[DESC_RING_SIZE];
  PHYSICAL_ADDRESS               RxBuffersPhys[DESC_RING_SIZE];
  VOID                           *RxBuffersMap[DESC_RING_SIZE];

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

  Status = GmacHwReset (Instance);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  DescSize = sizeof (GMAC_DMA_DESC) * DESC_RING_SIZE;
  NumberOfPages = EFI_SIZE_TO_PAGES (DescSize);

  // Allocate Tx Ring
  Status = DmaAllocateBuffer (
             AllocateAnyPages,
             EfiBootServicesData,
             NumberOfPages,
             (VOID **)&Instance->TxRing
             );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Instance->TxRingPhys = (PHYSICAL_ADDRESS)(UINTN)Instance->TxRing;
  ZeroMem (Instance->TxRing, DescSize);

  // Allocate Rx Ring
  Status = DmaAllocateBuffer (
             AllocateAnyPages,
             EfiBootServicesData,
             NumberOfPages,
             (VOID **)&Instance->RxRing
             );
  if (EFI_ERROR (Status)) {
    DmaFreeBuffer (NumberOfPages, Instance->TxRing);
    Instance->TxRing = NULL;
    return Status;
  }

  Instance->RxRingPhys = (PHYSICAL_ADDRESS)(UINTN)Instance->RxRing;
  ZeroMem (Instance->RxRing, DescSize);

  // Allocate Rx Buffers
  for (Index = 0; Index < DESC_RING_SIZE; Index++) {
    Status = DmaAllocateBuffer (
               AllocateAnyPages,
               EfiBootServicesData,
               EFI_SIZE_TO_PAGES (RX_BUFFER_SIZE),
               &Instance->RxBuffers[Index]
               );
    if (EFI_ERROR (Status)) {
      return Status;
    }
    Instance->RxBuffersPhys[Index] = (PHYSICAL_ADDRESS)(UINTN)Instance->RxBuffers[Index];

    Instance->RxRing[Index].Des0 = (UINT32)Instance->RxBuffersPhys[Index];
    Instance->RxRing[Index].Des1 = (UINT32)(Instance->RxBuffersPhys[Index] >> 32);
    Instance->RxRing[Index].Des2 = 0;
    Instance->RxRing[Index].Des3 = DESC_RX_OWN | DESC_RX_IOC | DESC_RX_BUF1V;
  }

  for (Index = 0; Index < DESC_RING_SIZE; Index++) {
    Instance->TxBuffers[Index]   = NULL;
    Instance->TxRing[Index].Des0 = 0;
    Instance->TxRing[Index].Des1 = 0;
    Instance->TxRing[Index].Des2 = 0;
    Instance->TxRing[Index].Des3 = 0;
  }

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

  return GmacHwReset (Instance);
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
      DmaFreeBuffer (EFI_SIZE_TO_PAGES (RX_BUFFER_SIZE), Instance->RxBuffers[Index]);
      Instance->RxBuffers[Index] = NULL;
    }
  }

  if (Instance->RxRing != NULL) {
    DmaFreeBuffer (EFI_SIZE_TO_PAGES (sizeof (GMAC_DMA_DESC) * DESC_RING_SIZE), Instance->RxRing);
    Instance->RxRing = NULL;
  }

  if (Instance->TxRing != NULL) {
    DmaFreeBuffer (EFI_SIZE_TO_PAGES (sizeof (GMAC_DMA_DESC) * DESC_RING_SIZE), Instance->TxRing);
    Instance->TxRing = NULL;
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
      if ((Instance->TxBuffers[Index] != NULL) &&
          ((Instance->TxRing[Index].Des3 & DESC_TX_OWN) == 0)) {
        *TxBuf = Instance->TxBuffers[Index];
        Instance->TxBuffers[Index] = NULL;
        break;
      }
    }
  }

  Instance->Mode.MediaPresent = TRUE;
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

  if (Desc->Des3 & DESC_RX_OWN) {
    return EFI_NOT_READY;
  }

  FrameLength = Desc->Des3 & 0x7FFF;
  if (FrameLength > *BufferSize) {
    *BufferSize = FrameLength;
    return EFI_BUFFER_TOO_SMALL;
  }

  Pkt = (UINT8 *)Instance->RxBuffers[Current];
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
  Instance->Mode.MediaPresent         = TRUE;

  Instance->Mode.PermanentAddress.Addr[0] = 0x00;
  Instance->Mode.PermanentAddress.Addr[1] = 0x55;
  Instance->Mode.PermanentAddress.Addr[2] = 0x7B;
  Instance->Mode.PermanentAddress.Addr[3] = 0xB5;
  Instance->Mode.PermanentAddress.Addr[4] = 0x7D;
  Instance->Mode.PermanentAddress.Addr[5] = 0xF7;
  CopyMem (&Instance->Mode.CurrentAddress, &Instance->Mode.PermanentAddress, sizeof (EFI_MAC_ADDRESS));
  SetMem (&Instance->Mode.BroadcastAddress, sizeof (EFI_MAC_ADDRESS), 0xFF);

  CopyMem (&Instance->DevicePath, &mGmacDevicePathTemplate, sizeof (GMAC_DEVICE_PATH));

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &ControllerHandle,
                  &gEfiSimpleNetworkProtocolGuid,
                  &Instance->Snp,
                  &gEfiDevicePathProtocolGuid,
                  &Instance->DevicePath,
                  NULL
                  );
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

  Status = gBS->UninstallMultipleProtocolInterfaces (
                  ControllerHandle,
                  &gEfiSimpleNetworkProtocolGuid,
                  &Instance->Snp,
                  &gEfiDevicePathProtocolGuid,
                  &Instance->DevicePath,
                  NULL
                  );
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
