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
#include <Protocol/I2s.h>
#include <Protocol/ClockId.h>
#include <Protocol/ResetId.h>
#include <Protocol/PowerId.h>
#include <MemoryMap.h>

//
// Sky1 PinMux Base Addresses
//
#define SKY1_PINMUX_BASE0            0x04170000ULL
#define SKY1_PINMUX_BASE1            0x16007000ULL

//
// Sky1 Audio I2S_MC Register Offsets (relative to AUDIO_I2S_BASE(n))
//
#define I2S_MC_CTRL_REG              0x0000
#define   I2S_MC_CTRL_EN             BIT0
#define   I2S_MC_CTRL_TX_EN          BIT1
#define   I2S_MC_CTRL_RX_EN          BIT2
#define   I2S_MC_CTRL_FIFO_RST       BIT3
#define I2S_MC_STAT_REG              0x0004
#define   I2S_MC_STAT_TX_EMPTY       BIT0
#define   I2S_MC_STAT_TX_FULL        BIT1
#define   I2S_MC_STAT_RX_EMPTY       BIT2
#define   I2S_MC_STAT_RDY            BIT7
#define I2S_MC_CLK_CFG_REG           0x0008
#define I2S_MC_TX_FIFO_REG           0x0010
#define I2S_MC_RX_FIFO_REG           0x0014

#define I2S_POLL_TIMEOUT_US          100000U
#define I2S_POLL_STEP_US             10U

typedef struct {
  UINT32  Domain;
  UINT32  Offset;
  UINT32  DriveStrength;
  UINT32  PullUp;
  UINT32  PullDown;
  UINT32  SlewRate;
  UINT8   Mux;
} PIN_MUX_ENTRY;

//
// Sky1 Default I2S0 Pinmux Table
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
  UINT32  SampleRate;
  UINT32  TxAudioResolution;
  UINT32  RxAudioResolution;
  BOOLEAN IsMaster;
} I2S_MC_CONFIG_DATA;

typedef struct {
  UINT32                   Signature;
  EFI_HANDLE               Handle;
  EFI_I2S_MASTER_PROTOCOL  I2sProtocol;
  EFI_PHYSICAL_ADDRESS     BaseAddress;
  UINT32                   I2sId;
  I2S_MC_CONFIG_DATA       ConfigData;
  CIX_POWER_PROTOCOL       *PowerProtocol;
  CIX_CLOCK_PROTOCOL       *ClockProtocol;
  CIX_RESET_PROTOCOL       *ResetProtocol;
} SKY1_I2S_DEVICE;

#define I2S_DEV_SIGNATURE   SIGNATURE_32 ('I', '2', 'S', 'M')
#define I2S_DEV_FROM_THIS(a) CR (a, SKY1_I2S_DEVICE, I2sProtocol, I2S_DEV_SIGNATURE)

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
EFI_STATUS
AudioPowerAndClockInit (
  IN SKY1_I2S_DEVICE  *Dev
  )
{
  EFI_STATUS  Status;

  Status = gBS->LocateProtocol (&gCixPowerProtocolGuid, NULL, (VOID **)&Dev->PowerProtocol);
  if (EFI_ERROR (Status) || (Dev->PowerProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate CixPower Protocol failed: %r\n", __func__, Status));
    return EFI_ERROR (Status) ? Status : EFI_NOT_FOUND;
  }

  Status = Dev->PowerProtocol->PowerDomainPowerOn (PD_AUDIO);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: PowerDomainPowerOn(PD_AUDIO) failed: %r\n", __func__, Status));
    return Status;
  }

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&Dev->ClockProtocol);
  if (EFI_ERROR (Status) || (Dev->ClockProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate CixClock Protocol failed: %r\n", __func__, Status));
    return EFI_ERROR (Status) ? Status : EFI_NOT_FOUND;
  }

  Dev->ClockProtocol->ClockEnable (CLK_TREE_AUDIO_CLK0);
  Dev->ClockProtocol->ClockEnable (CLK_TREE_AUDIO_CLK1);
  Dev->ClockProtocol->ClockEnable (CLK_TREE_AUDIO_CLK4);
  Dev->ClockProtocol->ClockEnable (CLK_TREE_AUDIO_CLK5);

  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&Dev->ResetProtocol);
  if (EFI_ERROR (Status) || (Dev->ResetProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: Locate CixReset Protocol failed: %r\n", __func__, Status));
    return EFI_ERROR (Status) ? Status : EFI_NOT_FOUND;
  }

  Dev->ResetProtocol->ResetDeassert (AUDIO_RCSU_RESET_N);
  Dev->ResetProtocol->ResetDeassert (AUDIO_I2S0_SW_RESET_N + Dev->I2sId);

  /* Configure Audio subsystem local RCSU address remap */
  MmioWrite32 ((UINTN)(AUDIO_LOCAL_RCSU_BASE + AUDIO_LOCAL_RCSU_OUT_ADDR_REMAP), 0x20000000U);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
Sky1I2sHwInit (
  IN EFI_PHYSICAL_ADDRESS  Base
  )
{
  UINT32  Status;
  UINT32  RemainingUs;

  MmioOr32 ((UINTN)(Base + I2S_MC_CTRL_REG), I2S_MC_CTRL_FIFO_RST);
  MmioAnd32 ((UINTN)(Base + I2S_MC_CTRL_REG), ~I2S_MC_CTRL_FIFO_RST);

  RemainingUs = I2S_POLL_TIMEOUT_US;
  while (RemainingUs > 0) {
    Status = MmioRead32 ((UINTN)(Base + I2S_MC_STAT_REG));
    if ((Status & I2S_MC_STAT_RDY) != 0) {
      break;
    }
    MicroSecondDelay (I2S_POLL_STEP_US);
    RemainingUs -= I2S_POLL_STEP_US;
  }

  if (RemainingUs == 0) {
    DEBUG ((DEBUG_WARN, "%a: I2S controller ready poll timed out\n", __func__));
    return EFI_TIMEOUT;
  }

  MmioOr32 ((UINTN)(Base + I2S_MC_CTRL_REG), I2S_MC_CTRL_EN);
  return EFI_SUCCESS;
}

//
// Protocol Implementation
//

STATIC
EFI_STATUS
EFIAPI
I2sMasterInit (
  IN CONST EFI_I2S_MASTER_PROTOCOL  *This
  )
{
  SKY1_I2S_DEVICE  *Dev;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Dev = I2S_DEV_FROM_THIS (This);
  return Sky1I2sHwInit (Dev->BaseAddress);
}

STATIC
EFI_STATUS
EFIAPI
I2sMasterConfig (
  IN CONST EFI_I2S_MASTER_PROTOCOL  *This
  )
{
  SKY1_I2S_DEVICE  *Dev;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Dev = I2S_DEV_FROM_THIS (This);
  DEBUG ((
    DEBUG_INFO,
    "I2S_MC ConfigDump() SampleRate:%d TxRes:%d RxRes:%d IsMaster:%d\n",
    Dev->ConfigData.SampleRate,
    Dev->ConfigData.TxAudioResolution,
    Dev->ConfigData.RxAudioResolution,
    Dev->ConfigData.IsMaster
    ));

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
I2sMasterReset (
  IN CONST EFI_I2S_MASTER_PROTOCOL  *This
  )
{
  SKY1_I2S_DEVICE  *Dev;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Dev = I2S_DEV_FROM_THIS (This);
  if (Dev->ResetProtocol != NULL) {
    Dev->ResetProtocol->ResetAssert (AUDIO_I2S0_SW_RESET_N + Dev->I2sId);
    MicroSecondDelay (10);
    Dev->ResetProtocol->ResetDeassert (AUDIO_I2S0_SW_RESET_N + Dev->I2sId);
  }

  return Sky1I2sHwInit (Dev->BaseAddress);
}

STATIC
EFI_STATUS
EFIAPI
I2sMasterTransmit (
  IN CONST EFI_I2S_MASTER_PROTOCOL  *This,
  IN UINTN                          Channel,
  IN VOID                           *Data,
  IN UINTN                          Size
  )
{
  SKY1_I2S_DEVICE  *Dev;
  UINT32           *Ptr32;
  UINTN            Words;
  UINT32           Stat;
  UINT32           RemainingUs;

  if ((This == NULL) || (Data == NULL) || (Size == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  Dev   = I2S_DEV_FROM_THIS (This);
  Ptr32 = (UINT32 *)Data;
  Words = (Size + sizeof (UINT32) - 1) / sizeof (UINT32);

  MmioOr32 ((UINTN)(Dev->BaseAddress + I2S_MC_CTRL_REG), I2S_MC_CTRL_TX_EN);

  while (Words > 0) {
    RemainingUs = I2S_POLL_TIMEOUT_US;
    while (RemainingUs > 0) {
      Stat = MmioRead32 ((UINTN)(Dev->BaseAddress + I2S_MC_STAT_REG));
      if ((Stat & I2S_MC_STAT_TX_FULL) == 0) {
        break;
      }
      MicroSecondDelay (I2S_POLL_STEP_US);
      RemainingUs -= I2S_POLL_STEP_US;
    }

    if (RemainingUs == 0) {
      return EFI_TIMEOUT;
    }

    MmioWrite32 ((UINTN)(Dev->BaseAddress + I2S_MC_TX_FIFO_REG), *Ptr32++);
    Words--;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
I2sMasterReceive (
  IN CONST EFI_I2S_MASTER_PROTOCOL  *This,
  IN UINTN                          Channel,
  IN VOID                           *Data,
  IN UINTN                          ReceiveTimeInMicroSeconds
  )
{
  SKY1_I2S_DEVICE  *Dev;
  UINT32           *Out32;
  UINT32           Stat;
  UINTN            RemainingUs;

  if ((This == NULL) || (Data == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Dev         = I2S_DEV_FROM_THIS (This);
  Out32       = (UINT32 *)Data;
  RemainingUs = (ReceiveTimeInMicroSeconds > 0) ? ReceiveTimeInMicroSeconds : I2S_POLL_TIMEOUT_US;

  MmioOr32 ((UINTN)(Dev->BaseAddress + I2S_MC_CTRL_REG), I2S_MC_CTRL_RX_EN);

  while (RemainingUs > 0) {
    Stat = MmioRead32 ((UINTN)(Dev->BaseAddress + I2S_MC_STAT_REG));
    if ((Stat & I2S_MC_STAT_RX_EMPTY) == 0) {
      *Out32 = MmioRead32 ((UINTN)(Dev->BaseAddress + I2S_MC_RX_FIFO_REG));
      return EFI_SUCCESS;
    }
    MicroSecondDelay (I2S_POLL_STEP_US);
    RemainingUs = (RemainingUs > I2S_POLL_STEP_US) ? (RemainingUs - I2S_POLL_STEP_US) : 0;
  }

  return EFI_TIMEOUT;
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
  Dev->I2sId                     = 0;
  Dev->BaseAddress               = AUDIO_I2S_BASE (Dev->I2sId);
  Dev->I2sProtocol.Init          = I2sMasterInit;
  Dev->I2sProtocol.Config        = I2sMasterConfig;
  Dev->I2sProtocol.Reset         = I2sMasterReset;
  Dev->I2sProtocol.Transmit      = I2sMasterTransmit;
  Dev->I2sProtocol.Receive       = I2sMasterReceive;
  Dev->I2sProtocol.BaseAddress   = (UINTN)Dev->BaseAddress;
  Dev->I2sProtocol.ConfigData    = &Dev->ConfigData;

  Dev->ConfigData.SampleRate        = 48000;
  Dev->ConfigData.TxAudioResolution = 16;
  Dev->ConfigData.RxAudioResolution = 16;
  Dev->ConfigData.IsMaster          = TRUE;

  // Power on Audio domain, enable Audio clocks and deassert I2S reset
  Status = AudioPowerAndClockInit (Dev);
  if (EFI_ERROR (Status)) {
    FreePool (Dev);
    return Status;
  }

  // Configure I2S pinmux routing
  Sky1PinMuxConfig (mSky1I2sPinMuxTable, ARRAY_SIZE (mSky1I2sPinMuxTable));

  // Initialize hardware configuration registers (bounded timeout, non-fatal if no codec/clock)
  Status = Sky1I2sHwInit (Dev->BaseAddress);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "%a: Sky1I2sHwInit(I2S%d) returned %r\n", __func__, Dev->I2sId, Status));
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Dev->Handle,
                  &gEfiI2sMasterProtocolGuid,
                  &Dev->I2sProtocol,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    FreePool (Dev);
    return Status;
  }

  return EFI_SUCCESS;
}
