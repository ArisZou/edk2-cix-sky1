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

//
// Protocol Definitions
//
#define EFI_I2S_MASTER_PROTOCOL_GUID \
  { 0xf845b0dc, 0x3ab3, 0x11ef, { 0x87, 0xd4, 0xc3, 0xf6, 0xce, 0x87, 0xef, 0x83 } }

typedef struct _EFI_I2S_MASTER_PROTOCOL EFI_I2S_MASTER_PROTOCOL;

typedef enum {
  I2sResolution16Bit = 16,
  I2sResolution24Bit = 24,
  I2sResolution32Bit = 32
} I2S_RESOLUTION;

typedef struct {
  UINT64         SampleRate;
  UINT64         Resolution;
  BOOLEAN        IsMaster;
} I2S_STREAM_CONFIG;

typedef struct {
  I2S_STREAM_CONFIG  RxConfig;
  I2S_STREAM_CONFIG  TxConfig;
} I2S_CONTROLLER_CONFIG;

typedef
EFI_STATUS
(EFIAPI *EFI_I2S_SET_CONFIG)(
  IN EFI_I2S_MASTER_PROTOCOL   *This,
  IN I2S_CONTROLLER_CONFIG     *Config
  );

typedef
EFI_STATUS
(EFIAPI *EFI_I2S_START)(
  IN EFI_I2S_MASTER_PROTOCOL   *This,
  IN BOOLEAN                   IsTx
  );

typedef
EFI_STATUS
(EFIAPI *EFI_I2S_STOP)(
  IN EFI_I2S_MASTER_PROTOCOL   *This,
  IN BOOLEAN                   IsTx
  );

typedef
EFI_STATUS
(EFIAPI *EFI_I2S_TRANSMIT)(
  IN EFI_I2S_MASTER_PROTOCOL   *This,
  IN VOID                      *Data,
  IN UINTN                     DataSize
  );

struct _EFI_I2S_MASTER_PROTOCOL {
  EFI_I2S_SET_CONFIG    SetConfig;
  EFI_I2S_START         Start;
  EFI_I2S_STOP          Stop;
  EFI_I2S_TRANSMIT      Transmit;
};

//
// Hardware Register Definitions & Base Addresses
//
#define SKY1_PINMUX_BASE0            0x04170000ULL
#define SKY1_PINMUX_BASE1            0x16007000ULL

#define I2S_BASE_ADDRESS             0x040D0000ULL

#define I2S_REG_TX_FIFO              0x00
#define I2S_REG_RX_FIFO              0x04
#define I2S_REG_CONTROL              0x18
#define I2S_REG_DIV0                 0x24
#define I2S_REG_DIV1                 0x28
#define I2S_REG_DIV2                 0x2C
#define I2S_REG_STATUS               0x30

typedef struct {
  UINT32 Domain;
  UINT32 Offset;
  UINT32 DriveStrength;
  UINT32 PullUp;
  UINT32 PullDown;
  UINT32 SlewRate;
  UINT8  Mux;
} PIN_MUX_ENTRY;

//
// Sky1 Default I2S Pinmux Table
//
STATIC CONST PIN_MUX_ENTRY mSky1I2sPinMuxTable[] = {
  // Domain, Offset, DriveStrength, PullUp, PullDown, SlewRate, Mux
  { 0, 0x0040, 0x2, 0x0, 0x0, 0x0, 0x1 }, // I2S MCLK
  { 0, 0x0044, 0x2, 0x0, 0x0, 0x0, 0x1 }, // I2S SCLK
  { 0, 0x0048, 0x2, 0x0, 0x0, 0x0, 0x1 }, // I2S LRCK
  { 0, 0x004C, 0x2, 0x0, 0x0, 0x0, 0x1 }, // I2S DOUT
  { 0, 0x0050, 0x2, 0x0, 0x1, 0x0, 0x1 }, // I2S DIN
};

typedef struct {
  UINT32                     Signature;
  EFI_HANDLE                 Handle;
  EFI_I2S_MASTER_PROTOCOL    I2sProtocol;
  EFI_PHYSICAL_ADDRESS       BaseAddress;
  I2S_CONTROLLER_CONFIG      Config;
} SKY1_I2S_DEVICE;

#define I2S_DEV_SIGNATURE   SIGNATURE_32('I', '2', 'S', 'M')
#define I2S_DEV_FROM_THIS(a) CR(a, SKY1_I2S_DEVICE, I2sProtocol, I2S_DEV_SIGNATURE)

STATIC EFI_GUID mEfiI2sMasterProtocolGuid = EFI_I2S_MASTER_PROTOCOL_GUID;

//
// Internal Hardware Access Helper Routines
//

STATIC
VOID
Sky1PinMuxConfig (
  IN CONST PIN_MUX_ENTRY  *Table,
  IN UINTN                Count
  )
{
  UINTN   Index;
  UINT64  Base;
  UINT32  Val;

  for (Index = 0; Index < Count; Index++) {
    if (Table[Index].Domain == 0xFF) {
      continue;
    }

    Base = (Table[Index].Domain == 0) ? SKY1_PINMUX_BASE0 : SKY1_PINMUX_BASE1;
    Base += Table[Index].Offset;

    Val = MmioRead32 (Base);

    if (Table[Index].DriveStrength != 0xFF) {
      Val = (Val & ~0x180U) | ((Table[Index].DriveStrength & 0x3U) << 7);
    }
    if (Table[Index].PullUp != 0xFF) {
      Val = (Val & ~0x40U) | ((Table[Index].PullUp & 0x1U) << 6);
    }
    if (Table[Index].PullDown != 0xFF) {
      Val = (Val & ~0x20U) | ((Table[Index].PullDown & 0x1U) << 5);
    }
    if (Table[Index].SlewRate != 0xFF) {
      Val = (Val & ~0x10U) | ((Table[Index].SlewRate & 0x1U) << 4);
    }
    if (Table[Index].Mux != 0xFF) {
      Val = (Val & ~0x0FU) | (Table[Index].Mux & 0x0FU);
    }

    MmioWrite32 (Base, Val);
  }
}

STATIC
VOID
Sky1I2sHwInit (
  IN EFI_PHYSICAL_ADDRESS Base
  )
{
  UINT32 Status;

  // Poll ready
  do {
    Status = MmioRead32 (Base + I2S_REG_CONTROL);
  } while ((Status & BIT7) == 0);

  // Initialize clock dividers and controller state
  MmioWrite32 (Base + I2S_REG_STATUS, 0x0);
  MmioWrite32 (Base + I2S_REG_DIV0,   0x36);
  MmioWrite32 (Base + I2S_REG_DIV1,   0x10);
  MmioWrite32 (Base + I2S_REG_DIV2,   0x70);
  MmioWrite32 (Base + I2S_REG_RX_FIFO, 0x0);
  MmioWrite32 (Base + I2S_REG_STATUS, 0x301);
}

STATIC
VOID
Sky1I2sDumpConfig (
  IN CONST I2S_CONTROLLER_CONFIG *Config
  )
{
  DEBUG ((DEBUG_INFO, "I2S_MC ConfigDump()\n"));
  DEBUG ((DEBUG_INFO, "  Rx(Resolution:%ld SampleRate:%ld IsMaster:%d)\n",
          Config->RxConfig.Resolution, Config->RxConfig.SampleRate, Config->RxConfig.IsMaster));
  DEBUG ((DEBUG_INFO, "  Tx(Resolution:%ld SampleRate:%ld IsMaster:%d)\n",
          Config->TxConfig.Resolution, Config->TxConfig.SampleRate, Config->TxConfig.IsMaster));
}

//
// Protocol Implementation
//

STATIC
EFI_STATUS
EFIAPI
I2sSetConfig (
  IN EFI_I2S_MASTER_PROTOCOL   *This,
  IN I2S_CONTROLLER_CONFIG     *Config
  )
{
  SKY1_I2S_DEVICE *Dev;

  if (This == NULL || Config == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Dev = I2S_DEV_FROM_THIS (This);
  CopyMem (&Dev->Config, Config, sizeof (I2S_CONTROLLER_CONFIG));
  Sky1I2sDumpConfig (&Dev->Config);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
I2sStart (
  IN EFI_I2S_MASTER_PROTOCOL   *This,
  IN BOOLEAN                   IsTx
  )
{
  SKY1_I2S_DEVICE *Dev;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Dev = I2S_DEV_FROM_THIS (This);
  MmioOr32 (Dev->BaseAddress + I2S_REG_STATUS, IsTx ? BIT0 : BIT1);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
I2sStop (
  IN EFI_I2S_MASTER_PROTOCOL   *This,
  IN BOOLEAN                   IsTx
  )
{
  SKY1_I2S_DEVICE *Dev;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Dev = I2S_DEV_FROM_THIS (This);
  MmioAnd32 (Dev->BaseAddress + I2S_REG_STATUS, ~(IsTx ? BIT0 : BIT1));

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
I2sTransmit (
  IN EFI_I2S_MASTER_PROTOCOL   *This,
  IN VOID                      *Data,
  IN UINTN                     DataSize
  )
{
  SKY1_I2S_DEVICE *Dev;
  UINT8           *Ptr;
  UINTN           Remaining;
  UINT32          Control;

  if (This == NULL || Data == NULL || DataSize == 0) {
    return EFI_INVALID_PARAMETER;
  }

  Dev = I2S_DEV_FROM_THIS (This);
  Ptr = (UINT8 *)Data;
  Remaining = DataSize;

  while (Remaining > 0) {
    // Wait for FIFO not full
    do {
      Control = MmioRead32 (Dev->BaseAddress + I2S_REG_CONTROL);
    } while ((Control & BIT5) != 0);

    MmioWrite8 (Dev->BaseAddress + I2S_REG_TX_FIFO, *Ptr++);
    Remaining--;
  }

  return EFI_SUCCESS;
}

/**
  Entry point for the I2S DXE driver.

  @param[in] ImageHandle    Handle of driver image.
  @param[in] SystemTable    Pointer to EFI System Table.

  @retval EFI_SUCCESS       The driver initialized successfully.
  @retval EFI_OUT_OF_RESOURCES Failed to allocate memory.
**/
EFI_STATUS
EFIAPI
I2sDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS       Status;
  SKY1_I2S_DEVICE  *Dev;

  Dev = AllocateZeroPool (sizeof (SKY1_I2S_DEVICE));
  if (Dev == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Dev->Signature                 = I2S_DEV_SIGNATURE;
  Dev->BaseAddress               = I2S_BASE_ADDRESS;
  Dev->I2sProtocol.SetConfig     = I2sSetConfig;
  Dev->I2sProtocol.Start         = I2sStart;
  Dev->I2sProtocol.Stop          = I2sStop;
  Dev->I2sProtocol.Transmit      = I2sTransmit;

  Dev->Config.TxConfig.SampleRate = 48000;
  Dev->Config.TxConfig.Resolution = I2sResolution16Bit;
  Dev->Config.TxConfig.IsMaster   = TRUE;

  Dev->Config.RxConfig.SampleRate = 48000;
  Dev->Config.RxConfig.Resolution = I2sResolution16Bit;
  Dev->Config.RxConfig.IsMaster   = TRUE;

  // Configure I2S pinmux routing
  Sky1PinMuxConfig (mSky1I2sPinMuxTable, ARRAY_SIZE (mSky1I2sPinMuxTable));

  // Initialize hardware configuration registers
  Sky1I2sHwInit (Dev->BaseAddress);

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Dev->Handle,
                  &mEfiI2sMasterProtocolGuid,
                  &Dev->I2sProtocol,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    FreePool (Dev);
    return Status;
  }

  return EFI_SUCCESS;
}
