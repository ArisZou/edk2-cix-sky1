/** @file
  QEMU-only CIX Sky1 platform mock for exposing SetupManagerDxe.

  Provides:
    - CIX_SOC_INFO_PROTOCOL (16 GiB LPDDR5 @ 6400 MT/s)
    - CIX_FW_VERSION_PROTOCOL
    - EC_PLATFORM_PROTOCOL (board id, PD/EC versions, live temp/fan)
    - an in-memory 8 MiB NOR flash with a factory PMCF v3.0 at 0x3FC000,
      exposed through Block I/O and the CIX NOR flash device path node
      (DiskIoDxe attaches EFI_DISK_IO_PROTOCOL)
    - default PlatformSetupVar, SystemTableVar, PmConfigVar and
      NetworkStackVar variables

  This file is only referenced by the generated Build/ArmVirtUiTest
  DSC/FDF.  Real OPI6Plus builds never include it.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Guid/NetworkStackSetup.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/EcPlatformProtocol.h>
#include <Protocol/FwVersionProtocol.h>
#include <Protocol/SocInfoProtocol.h>
#include <PlatformSetupVar.h>

#include "../../../edk2-project/Platform/CIX/Sky1/Drivers/SetupManagerDxe/PmConfigVar.h"

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiLib.h>

#define MOCK_FLASH_SIZE         SIZE_8MB
#define MOCK_FLASH_BLOCK_SIZE   SIZE_4KB
#define MOCK_FLASH_MEDIA_ID     1
#define MOCK_PMCF_OFFSET        0x3FC000ULL
#define MOCK_PMCF_SIZE          4096U
#define MOCK_PMCF_V30_LEN       0xDC0U
#define MOCK_PMCF_SIGNATURE     0x46434D50U  // 'PMCF'

#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  UINT8                       Index;
  EFI_DEVICE_PATH_PROTOCOL    End;
} MOCK_FLASH_DEVICE_PATH;
#pragma pack()

STATIC SE_HANDOFF_DATA          mSeHandoffData;
STATIC BOOT_MODE                mBootMode;
STATIC MEM_INIT_OUTPUT_BUFFER   mMemInfo;
STATIC CIX_SOC_INFO_PROTOCOL    mSocInfoProtocol;
STATIC CIX_FW_VERSION_PROTOCOL  mFwVersionProtocol;
STATIC EC_PLATFORM_PROTOCOL     mEcPlatformProtocol;

STATIC UINT8                    *mFlash;
STATIC EFI_BLOCK_IO_MEDIA       mFlashMedia;
STATIC EFI_BLOCK_IO_PROTOCOL    mFlashBlockIo;
STATIC MOCK_FLASH_DEVICE_PATH   mFlashDevicePath;

STATIC UINT16                   mFanDuty = 35;
STATIC UINT8                    mFanAuto = EC_FAN_MODE_AUTO;
STATIC UINT32                   mPvtTempC = 42;

STATIC EFI_GUID  mPmConfigVarGuid = PM_CONFIG_VAR_GUID;

//
// In-memory NOR flash block I/O
//
STATIC
EFI_STATUS
EFIAPI
MockFlashReset (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  (VOID)This;
  (VOID)ExtendedVerification;
  return EFI_SUCCESS;
}

STATIC
BOOLEAN
MockFlashRangeValid (
  IN EFI_LBA  Lba,
  IN UINTN    BufferSize
  )
{
  UINT64  Offset;

  if (BufferSize == 0) {
    return TRUE;
  }

  Offset = MultU64x32 (Lba, MOCK_FLASH_BLOCK_SIZE);
  if ((Offset > MOCK_FLASH_SIZE) || (BufferSize > MOCK_FLASH_SIZE - Offset)) {
    return FALSE;
  }

  return TRUE;
}

STATIC
EFI_STATUS
EFIAPI
MockFlashReadBlocks (
  IN  EFI_BLOCK_IO_PROTOCOL  *This,
  IN  UINT32                 MediaId,
  IN  EFI_LBA                Lba,
  IN  UINTN                  BufferSize,
  OUT VOID                   *Buffer
  )
{
  UINT64  Offset;

  (VOID)This;
  if ((MediaId != mFlashMedia.MediaId) || (Buffer == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (!MockFlashRangeValid (Lba, BufferSize)) {
    return EFI_INVALID_PARAMETER;
  }

  Offset = MultU64x32 (Lba, MOCK_FLASH_BLOCK_SIZE);
  CopyMem (Buffer, mFlash + Offset, BufferSize);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MockFlashWriteBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  UINT64  Offset;

  (VOID)This;
  if ((MediaId != mFlashMedia.MediaId) || (Buffer == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (!MockFlashRangeValid (Lba, BufferSize)) {
    return EFI_INVALID_PARAMETER;
  }

  Offset = MultU64x32 (Lba, MOCK_FLASH_BLOCK_SIZE);
  CopyMem (mFlash + Offset, Buffer, BufferSize);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MockFlashFlushBlocks (
  IN EFI_BLOCK_IO_PROTOCOL  *This
  )
{
  (VOID)This;
  return EFI_SUCCESS;
}

//
// PMCF v3.0 factory blob (mirrors PmConfigResetStockSpi)
//
STATIC
VOID
WriteU32 (
  IN OUT UINT8   *Buf,
  IN     UINTN   Offset,
  IN     UINT32  Val
  )
{
  CopyMem (Buf + Offset, &Val, sizeof (Val));
}

STATIC
UINT32
ReadU32 (
  IN CONST UINT8  *Buf,
  IN       UINTN  Offset
  )
{
  UINT32  Val;

  CopyMem (&Val, Buf + Offset, sizeof (Val));
  return Val;
}

STATIC
VOID
ComputePmcfChecksum (
  IN OUT UINT8   *Buf,
  IN     UINT32  Length
  )
{
  UINT32  Idx;
  UINT32  Cka;
  UINT32  Ckb;

  WriteU32 (Buf, 16, 0);
  WriteU32 (Buf, 20, 0);
  Cka = 0;
  Ckb = 0;
  for (Idx = 0; (Idx * 4) < Length; Idx++) {
    Cka += ReadU32 (Buf, Idx * 4);
    Ckb += Cka;
  }

  WriteU32 (Buf, 16, Cka);
  WriteU32 (Buf, 20, Ckb);
}

STATIC
VOID
InitMockFlash (
  VOID
  )
{
  UINT8  *Buf;

  SetMem (mFlash, MOCK_FLASH_SIZE, 0xFF);

  Buf = mFlash + MOCK_PMCF_OFFSET;
  SetMem (Buf, MOCK_PMCF_SIZE, 0xFF);
  WriteU32 (Buf, 0x000, 0x00000003U);
  WriteU32 (Buf, 0x004, 0x0790D625U);
  WriteU32 (Buf, 0x008, MOCK_PMCF_V30_LEN);
  WriteU32 (Buf, 0x00C, MOCK_PMCF_SIGNATURE);
  WriteU32 (Buf, 0xCF8, 0x3AFFFFFFU);
  WriteU32 (Buf, 0xCFC, 0x005B7418U);
  WriteU32 (Buf, 0xD00, 0xFF000384U);
  WriteU32 (Buf, 0xD08, 0x04FFFFFFU);
  WriteU32 (Buf, 0xD0C, 0x01000000U);
  WriteU32 (Buf, 0xD10, 0x01000000U);
  WriteU32 (Buf, 0xD14, 0x01000000U);
  WriteU32 (Buf, 0xD18, 0x01000000U);
  WriteU32 (Buf, 0xD1C, 0xFF000000U);
  WriteU32 (Buf, 0xD44, 0x80FFFFFFU);
  WriteU32 (Buf, 0xD48, 0xFF009896U);
  ComputePmcfChecksum (Buf, MOCK_PMCF_V30_LEN);
}

//
// CIX_SOC_INFO_PROTOCOL
//
STATIC
EFI_STATUS
EFIAPI
MockGetSocInfo (
  SOC_INFO_TYPE  Type,
  IN OUT UINT32  **SocInfo,
  IN OUT UINT32  *SocInfoSize
  )
{
  if ((SocInfo == NULL) || (SocInfoSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (Type == SerialNum) {
    *SocInfo     = mSeHandoffData.SocInfo.SerialNum;
    *SocInfoSize = sizeof (mSeHandoffData.SocInfo.SerialNum);
  } else if (Type == ChipId) {
    *SocInfo     = mSeHandoffData.SocInfo.ChipId;
    *SocInfoSize = sizeof (mSeHandoffData.SocInfo.ChipId);
  } else {
    return EFI_INVALID_PARAMETER;
  }

  return EFI_SUCCESS;
}

//
// CIX_FW_VERSION_PROTOCOL
//
STATIC CHAR16  *mFwVersionStrings[FwVerBoardId + 1] = {
  L"QEMU-SE-1.0",
  L"QEMU-PM-1.0",
  L"QEMU-PBL-1.0",
  L"QEMU-ATF-2.10",
  L"QEMU-TEE-3.22",
  L"QEMU-EC-0.01",
  L"QEMU-STMM-1.0",
  L"OPI6Plus-QEMU",
  L"OPI6Plus"
};

STATIC
EFI_STATUS
EFIAPI
MockGetFwVersion (
  FW_VERSION_TYPE  FwVerType,
  IN OUT CHAR16    **FwVerBuff,
  IN OUT UINT32    *FwVerSize
  )
{
  if (FwVerBuff == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if ((UINTN)FwVerType >= ARRAY_SIZE (mFwVersionStrings)) {
    return EFI_UNSUPPORTED;
  }

  *FwVerBuff = mFwVersionStrings[FwVerType];
  if (FwVerSize != NULL) {
    *FwVerSize = (UINT32)((StrLen (*FwVerBuff) + 1) * sizeof (CHAR16));
  }

  return EFI_SUCCESS;
}

//
// EC_PLATFORM_PROTOCOL
//
STATIC
EFI_STATUS
EFIAPI
MockEcTransfer (
  IN  EC_PLATFORM_PROTOCOL  *This,
  IN  EC_COMMAND_ID         Command,
  IN  EC_PARAM              *Params,
  OUT EC_RESPONSE           *Response
  )
{
  (VOID)This;

  if (Response != NULL) {
    ZeroMem (Response, sizeof (*Response));
  }

  switch (Command) {
    case EC_COMMAND_GET_EC_VERSION:
      if (Response == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      AsciiStrCpyS (Response->Version.String, sizeof (Response->Version.String), "V0.01-QEMU");
      break;

    case EC_COMMAND_GET_BOARD_ID:
      if (Response == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      Response->BoardId.Id.Sku    = 4;  // PHECDA
      Response->BoardId.Id.Memory = 3;  // 8GB Samsung LP5 315b
      Response->BoardId.Id.Rev    = 1;  // Rev B
      break;

    case EC_COMMAND_GET_PD_VERSION:
      if (Response == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      Response->PdVer.Pd1Ver = 0x0100;
      Response->PdVer.Pd2Ver = 0x0201;
      break;

    case EC_COMMAND_GET_FAN_RPM:
      if (Response == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      Response->FanGetRpm.FanRpm.Rpm = (mFanDuty > 0) ? 1800 : 0;
      break;

    case EC_COMMAND_SET_FAN_RPM:
      if (Params == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      break;

    case EC_COMMAND_GET_FAN_DUTY:
      if (Response == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      Response->PwmGetDuty.Duty = mFanDuty;
      break;

    case EC_COMMAND_SET_FAN_DUTY:
      if (Params == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      mFanDuty = Params->PwmSetDuty.Duty;
      if (mFanDuty > 100) {
        mFanDuty = 100;
      }

      break;

    case EC_COMMAND_SET_THERMAL_AUTO_FAN_CTL:
      if (Params == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      mFanAuto = Params->ThermalAutoFanCtl.FanAutoFlg;
      if (mFanAuto == EC_FAN_MODE_AUTO) {
        mFanDuty = 35;
      } else if (mFanAuto == EC_FAN_MODE_PERF) {
        mFanDuty = 70;
      }

      break;

    case EC_COMMAND_GET_PVT_TEMP:
      if (Response == NULL) {
        return EFI_INVALID_PARAMETER;
      }

      Response->PvtTemp.PvtTempH = (UINT8)mPvtTempC;
      Response->PvtTemp.PvtTempL = 0;
      break;

    default:
      break;
  }

  return EFI_SUCCESS;
}

//
// Default setup variables
//
STATIC
VOID
EnsureVariable (
  IN CHAR16    *Name,
  IN EFI_GUID  *Guid,
  IN UINTN     Size,
  IN VOID      *Data
  )
{
  EFI_STATUS  Status;
  UINT8       *Existing;
  UINTN       ExistingSize;

  Existing = AllocateZeroPool (Size);
  if (Existing == NULL) {
    return;
  }

  ExistingSize = Size;
  Status       = gRT->GetVariable (Name, Guid, NULL, &ExistingSize, Existing);
  FreePool (Existing);
  if (!EFI_ERROR (Status) && (ExistingSize == Size)) {
    return;
  }

  if (!EFI_ERROR (Status) || (Status != EFI_NOT_FOUND)) {
    gRT->SetVariable (Name, Guid, 0, 0, NULL);
  }

  Status = gRT->SetVariable (
                  Name,
                  Guid,
                  EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS,
                  Size,
                  Data
                  );
  DEBUG ((DEBUG_INFO, "MockSky1: set %s (%u bytes): %r\n", Name, (UINT32)Size, Status));
}

STATIC
VOID
InitDefaultVariables (
  VOID
  )
{
  PLATFORM_SETUP_DATA  Setup;
  SYSTEM_TABLE         SystemTable;
  PM_CONFIG_SETUP_DATA PmConfig;
  NETWORK_STACK        NetworkStack;
  UINTN                Idx;

  ZeroMem (&Setup, sizeof (Setup));

  for (Idx = 0; Idx < MAX_PCIE_PORT_NUM; Idx++) {
    Setup.PcieRpEnable[Idx]        = 1;
    Setup.PcieWidth[Idx]           = (Idx < 2) ? 2 : 0;  // x4 RP0/RP1
    Setup.PcieMaxSpeed[Idx]        = 3;                  // Gen4
    Setup.PcieTargetLinkSpeed[Idx] = 4;
    Setup.PcieAspmMaxSupport[Idx]  = 2;
    Setup.PcieAspm[Idx]            = 0;
    Setup.PcieMaxPayload[Idx]      = 2;
    Setup.PcieMaxReadRequest[Idx]  = 3;
    Setup.PcieL1Substates[Idx]     = 0;
    Setup.PcieDtiEnable[Idx]       = 0;
    Setup.PcieLinkTimeout[Idx]     = 300;
  }

  Setup.I2cEnable[0]  = 1;
  Setup.I2cEnable[1]  = 1;
  Setup.I2cEnable[2]  = 1;
  Setup.I2cEnable[3]  = 1;
  Setup.I2cEnable[4]  = 1;
  Setup.I2cEnable[5]  = 1;
  Setup.I2cEnable[6]  = 1;
  Setup.I2cEnable[7]  = 1;
  Setup.I2cBusFreq[0] = 400000;
  Setup.I2cBusFreq[1] = 100000;
  Setup.I2cBusFreq[2] = 100000;
  Setup.I2cBusFreq[3] = 400000;
  Setup.I2cBusFreq[4] = 100000;
  Setup.I2cBusFreq[5] = 100000;
  Setup.I2cBusFreq[6] = 50000;
  Setup.I2cBusFreq[7] = 100000;

  Setup.GmacEnable[0]  = 0;
  Setup.GmacEnable[1]  = 0;
  Setup.GmacMacAddr[0] = 0x3A0E03040506ULL;
  Setup.GmacMacAddr[1] = 0x3A0E03040507ULL;

  Setup.Usb2Control0Enable      = 1;
  Setup.Usb2Control1Enable      = 1;
  Setup.Usb2Control2Enable      = 1;
  Setup.Usb2Control3Enable      = 1;
  Setup.Usb3Control0Enable      = 1;
  Setup.Usb3Control1Enable      = 1;
  Setup.Usb3Control0DataRole    = 0;
  Setup.UsbCDrdControl0Enable   = 1;
  Setup.UsbCDrdControl0DataRole = 0;
  Setup.UsbCControl0Enable      = 1;
  Setup.UsbCControl1Enable      = 1;
  Setup.UsbCControl2Enable      = 1;

  Setup.MemFreq           = 0xFFFF;
  Setup.MemBreakPoint     = 0xFF;
  Setup.MemEyeScan        = 0xFF;
  Setup.MemHarvesting     = 0xFF;
  Setup.WckAlwaysOn       = 0xFF;
  Setup.DataMask          = 0xFF;
  Setup.RfmEn             = 0xFF;
  Setup.AutoPrechargeEn   = 0xFF;
  Setup.PbrEn             = 0xFF;
  Setup.MbistEn           = 0xFF;
  Setup.MbistMode         = 0xFF;
  Setup.MemWrLEcc         = 0xFF;
  Setup.MemRdLEcc         = 0xFF;
  Setup.PortPriority      = 0xFF;
  Setup.BdwP0             = 30;
  Setup.BdwP1             = 70;
  Setup.MemRPriorityP0    = 4;
  Setup.MemWPriorityP0    = 4;
  Setup.MemBdwOvflowP0    = 0xFF;
  Setup.MemRPriorityP1    = 4;
  Setup.MemWPriorityP1    = 4;
  Setup.MemBdwOvflowP1    = 0xFF;
  Setup.MemIEcc           = 0xFF;
  Setup.MemWrDbi          = 0xFF;
  Setup.MemRdDbi          = 0xFF;

  Setup.StateAfterG3      = 0;
  Setup.DtbMenuEntry      = 0;
  Setup.SocWatchdogTimer  = 1;

  Setup.VddSocVoltage         = 750;
  Setup.VddGpuVoltage         = 800;
  Setup.VddDpuVoltage         = 800;
  Setup.VddCpuBigCore0Voltage = 800;
  Setup.VddCpuBigCore1Voltage = 800;
  Setup.VddCpuMidCore0Voltage = 800;
  Setup.VddCpuMidCore1Voltage = 800;
  Setup.VddCpuLitCoreVoltage  = 800;

  Setup.GfxPower         = 1;
  Setup.TouchPanelPower  = 1;
  Setup.TpmPower         = 1;
  Setup.WwanPower        = 1;
  Setup.PcieX2SlotPower  = 1;
  Setup.FingerPrintPower = 1;
  Setup.WlanPower        = 1;
  Setup.M2SsdPower       = 1;
  Setup.OnBoardLanPower  = 1;
  Setup.IspCamera0Power  = 0;
  Setup.IspCamera1Power  = 0;
  Setup.IspCamera2Power  = 0;
  Setup.IspCamera3Power  = 0;

  Setup.CpuCoreClkGating     = 0;
  Setup.DsuClkGating         = 0;
  Setup.GicdClkGating        = 0;
  Setup.Ci700ClkGating       = 0;
  Setup.SysNi700ClkGating    = 0;
  Setup.MmNi700ClkGating     = 0;
  Setup.PcieNi700ClkGating   = 0;
  Setup.SmnNi700ClkGating    = 0;
  Setup.GpuClkGating         = 0;
  Setup.Dpu0ClkGating        = 0;
  Setup.Dpu1ClkGating        = 0;
  Setup.Dpu2ClkGating        = 0;
  Setup.Dpu3ClkGating        = 0;
  Setup.Dpu4ClkGating        = 0;
  Setup.VpuClkGating         = 0;

  Setup.CpuCoreNum = 12;
  for (Idx = 0; Idx < MAX_CPU_CORE_NUM; Idx++) {
    Setup.CpuCoreEnable[Idx] = 1;
  }

  Setup.CpuShareInfo        = 0;
  Setup.RtcWakeup           = 0;
  Setup.LightSensorCtrl     = 1;
  Setup.CpuLpiState         = 3;
  Setup.SpcrEnable          = 0;
  Setup.CpuFMax             = 0;
  Setup.EcFanMode           = 0;
  Setup.CpuCppcType         = 1;
  Setup.DebugMode           = 0;
  Setup.TPMDeviceSelect     = 1;
  Setup.SmmuEnable          = 1;
  Setup.SPEEnable           = 0;
  Setup.FastBootHotKeyEnable = 0;
  Setup.ForceToRecovery     = 0;
  Setup.PcieBarWindow       = 0;

  EnsureVariable (L"PlatformSetupVar", &gPlatformSetupVariableGuid, sizeof (Setup), &Setup);

  ZeroMem (&SystemTable, sizeof (SystemTable));
  SystemTable.SystemTableSelect = 0;  // ACPI
  EnsureVariable (L"SystemTableVar", &gCixGlobalVariableGuid, sizeof (SystemTable), &SystemTable);

  ZeroMem (&PmConfig, sizeof (PmConfig));
  PmConfig.ThermalTripMode = 0;
  PmConfig.ThermalTripC    = 105;
  PmConfig.SptFastPowerMw  = 45000;
  PmConfig.SptSlowPowerMw  = 35000;
  PmConfig.SptDieTempC     = 95;
  PmConfig.WdtTimeoutSec   = 0;
  PmConfig.ManualFanDuty   = 35;
  EnsureVariable (PM_CONFIG_VAR_NAME, &mPmConfigVarGuid, sizeof (PmConfig), &PmConfig);

  ZeroMem (&NetworkStack, sizeof (NetworkStack));
  NetworkStack.Enable   = 0;
  NetworkStack.Ipv4Pxe  = 1;
  NetworkStack.Ipv6Pxe  = 1;
  NetworkStack.Ipv4Http = 1;
  NetworkStack.Ipv6Http = 1;
  EnsureVariable (L"NetworkStackVar", &gEfiNetworkStackSetupGuid, sizeof (NetworkStack), &NetworkStack);
}

STATIC
VOID
EFIAPI
MockVariablesReady (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  VOID  *Interface;

  (VOID)Context;
  Interface = NULL;
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiVariableWriteArchProtocolGuid, NULL, &Interface))) {
    return;
  }

  InitDefaultVariables ();
  if (Event != NULL) {
    gBS->CloseEvent (Event);
  }
}

EFI_STATUS
EFIAPI
MockSky1DxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  FlashHandle;

  (VOID)SystemTable;

  mFlash = AllocatePool (MOCK_FLASH_SIZE);
  if (mFlash == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  InitMockFlash ();

  //
  // CIX_SOC_INFO_PROTOCOL
  //
  ZeroMem (&mSeHandoffData, sizeof (mSeHandoffData));
  mSeHandoffData.SocInfo.SerialNum[0] = 0x12345678;
  mSeHandoffData.SocInfo.SerialNum[1] = 0x9ABCDEF0;
  mSeHandoffData.SocInfo.ChipId[0]    = 0x0C180000;
  mSeHandoffData.SocInfo.ChipId[1]    = 0x00000100;
  mBootMode.Sts.BootStrap             = 1;

  ZeroMem (&mMemInfo, sizeof (mMemInfo));
  mMemInfo.Signature        = MEM_OUTPUT_BUFFER_SIG;
  mMemInfo.MajorVer         = MEM_OUTPUT_BUFFER_MAJOR_VER;
  mMemInfo.MinorVer         = MEM_OUTPUT_BUFFER_MINOR_VER;
  mMemInfo.DdrType          = DDR_TYPE_LPDDR5;
  mMemInfo.ChannelMask      = 0x0F;
  mMemInfo.RanksPerChannel  = 2;
  mMemInfo.EccType          = 0;
  mMemInfo.TotalSize        = 16384;  // MB -> 16GB
  mMemInfo.AvailableSize    = 16000;
  mMemInfo.MaxFreq          = 3200;   // *2 -> 6400MHz

  mSocInfoProtocol.SeHandoffData = &mSeHandoffData;
  mSocInfoProtocol.BootMode      = &mBootMode;
  mSocInfoProtocol.MemInfo       = &mMemInfo;
  mSocInfoProtocol.GetSocInfo    = MockGetSocInfo;

  //
  // CIX_FW_VERSION_PROTOCOL
  //
  ZeroMem (&mFwVersionProtocol, sizeof (mFwVersionProtocol));
  AsciiStrCpyS (mFwVersionProtocol.FwHeader.Signature, sizeof (mFwVersionProtocol.FwHeader.Signature), "$UEFI_FIRMWARE$");
  mFwVersionProtocol.FwHeader.HeaderVersion = FW_PROTOCOL_VERSION;
  AsciiStrCpyS (mFwVersionProtocol.FwHeader.FwVersion, sizeof (mFwVersionProtocol.FwHeader.FwVersion), "OPI6Plus-QEMU");
  mFwVersionProtocol.GetFwVersion = MockGetFwVersion;

  //
  // EC_PLATFORM_PROTOCOL
  //
  ZeroMem (&mEcPlatformProtocol, sizeof (mEcPlatformProtocol));
  mEcPlatformProtocol.Handle   = NULL;
  mEcPlatformProtocol.Version  = CIX_EC_PLATFORM_PROTOCOL_VERSION;
  mEcPlatformProtocol.Transfer = MockEcTransfer;

  //
  // In-memory NOR flash block device
  //
  ZeroMem (&mFlashMedia, sizeof (mFlashMedia));
  mFlashMedia.MediaId     = MOCK_FLASH_MEDIA_ID;
  mFlashMedia.MediaPresent = TRUE;
  mFlashMedia.BlockSize   = MOCK_FLASH_BLOCK_SIZE;
  mFlashMedia.IoAlign     = 4;
  mFlashMedia.LastBlock   = (MOCK_FLASH_SIZE / MOCK_FLASH_BLOCK_SIZE) - 1;

  ZeroMem (&mFlashBlockIo, sizeof (mFlashBlockIo));
  mFlashBlockIo.Revision    = EFI_BLOCK_IO_PROTOCOL_REVISION2;
  mFlashBlockIo.Media       = &mFlashMedia;
  mFlashBlockIo.Reset       = MockFlashReset;
  mFlashBlockIo.ReadBlocks  = MockFlashReadBlocks;
  mFlashBlockIo.WriteBlocks = MockFlashWriteBlocks;
  mFlashBlockIo.FlushBlocks = MockFlashFlushBlocks;

  ZeroMem (&mFlashDevicePath, sizeof (mFlashDevicePath));
  mFlashDevicePath.Vendor.Header.Type    = HARDWARE_DEVICE_PATH;
  mFlashDevicePath.Vendor.Header.SubType = HW_VENDOR_DP;
  SetDevicePathNodeLength (&mFlashDevicePath.Vendor, sizeof (VENDOR_DEVICE_PATH) + 1);
  CopyGuid (&mFlashDevicePath.Vendor.Guid, &gCixNorFlashDevicePathGuid);
  mFlashDevicePath.Index = 0;
  SetDevicePathEndNode (&mFlashDevicePath.End);

  FlashHandle = NULL;
  Status      = gBS->InstallMultipleProtocolInterfaces (
                       &FlashHandle,
                       &gEfiDevicePathProtocolGuid,
                       &mFlashDevicePath,
                       &gEfiBlockIoProtocolGuid,
                       &mFlashBlockIo,
                       NULL
                       );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MockSky1: install flash protocols failed: %r\n", Status));
    return Status;
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                   &ImageHandle,
                   &gCixSocInfoProtocolGuid,
                   &mSocInfoProtocol,
                   &gCixFwVersionProtocolGuid,
                   &mFwVersionProtocol,
                   &gCixEcPlatformProtocolGuid,
                   &mEcPlatformProtocol,
                   NULL
                   );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MockSky1: install CIX protocols failed: %r\n", Status));
    return Status;
  }

  //
  // Variable services may not be ready yet at this point (the mock is placed
  // right after VariableRuntimeDxe in the FV), so create the setup variables
  // as soon as the variable write architectural protocol is installed.
  //
  {
    EFI_EVENT  Registration;

    Registration = NULL;
    EfiCreateProtocolNotifyEvent (
      &gEfiVariableWriteArchProtocolGuid,
      TPL_CALLBACK,
      MockVariablesReady,
      NULL,
      &Registration
      );
  }

  DEBUG ((DEBUG_INFO, "MockSky1: ready (16GB LPDDR5, EC temp %uC, fan %u%%)\n", mPvtTempC, mFanDuty));
  return EFI_SUCCESS;
}
