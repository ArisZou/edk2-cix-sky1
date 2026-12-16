/** @file
  SocDxe.c - CIX Sky1 SoC Driver

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>
#include <Library/GpioLib.h>
#include <Library/PinMuxLib.h>
#include <Library/ShMemLib.h>
#include <Library/MailBoxLib.h>

#include <Protocol/SocInfoProtocol.h>
#include <Protocol/MemOutputBuffer.h>
#include <Protocol/ResetId.h>
#include <Protocol/ClockId.h>

#define BOOT_STRAP_REG_BASE       0x04120000
#define BOOT_STRAP_REG_DIR        (BOOT_STRAP_REG_BASE + 0x00)
#define BOOT_STRAP_REG_SET        (BOOT_STRAP_REG_BASE + 0x04)
#define BOOT_STRAP_REG_CLR        (BOOT_STRAP_REG_BASE + 0x08)
#define BOOT_STRAP_REG_IN         (BOOT_STRAP_REG_BASE + 0x10)
#define BOOT_STRAP_REG_STATUS     (BOOT_STRAP_REG_BASE + 0x1C)

STATIC SE_HANDOFF_DATA         mSeHandoffData;
STATIC BOOT_MODE               mBootMode;
STATIC MEM_INIT_OUTPUT_BUFFER  mMemInfo;

/**
  Retrieve specific SoC information such as Serial Number or Chip ID.

  @param[in]       Type         Type of information requested (SerialNum or ChipId).
  @param[in, out]  SocInfo      Pointer to buffer allocated to store the info.
  @param[in, out]  SocInfoSize  Size of the returned data.

  @retval EFI_SUCCESS           Data retrieved successfully.
  @retval EFI_INVALID_PARAMETER SocInfo pointer is NULL.
  @retval EFI_NOT_FOUND         Underlying handoff data is unavailable.
**/
EFI_STATUS
EFIAPI
GetSocInfo (
  IN     SOC_INFO_TYPE  Type,
  IN OUT UINT32         **SocInfo,
  IN OUT UINT32         *SocInfoSize
  )
{
  UINT32  *SourcePtr;

  if (SocInfo == NULL || SocInfoSize == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (Type == SerialNum) {
    SourcePtr = mSeHandoffData.SocInfo.SerialNum;
  } else if (Type == ChipId) {
    SourcePtr = mSeHandoffData.SocInfo.ChipId;
  } else {
    return EFI_INVALID_PARAMETER;
  }

  *SocInfoSize = 8;
  *SocInfo     = AllocateCopyPool (*SocInfoSize, SourcePtr);
  if (*SocInfo == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  return EFI_SUCCESS;
}

STATIC CIX_SOC_INFO_PROTOCOL mSocInfoProtocol = {
  &mSeHandoffData,
  &mBootMode,
  &mMemInfo,
  GetSocInfo
};

/**
  Read Boot Mode strapping pin value.

  @param[out] BootStrapVal   Pointer to receive the bootstrap pin status.
**/
STATIC
VOID
ReadBootStrapPin (
  OUT UINT8  *BootStrapVal
  )
{
  UINT32  Val;

  if (BootStrapVal == NULL) {
    return;
  }

  // Configure strapping pin as input if needed
  Val = MmioRead32 (BOOT_STRAP_REG_DIR);
  MmioWrite32 (BOOT_STRAP_REG_DIR, Val & ~0x1U);

  Val = MmioRead32 (BOOT_STRAP_REG_SET);
  MmioWrite32 (BOOT_STRAP_REG_SET, Val | 0x1U);

  Val = MmioRead32 (BOOT_STRAP_REG_CLR);
  MmioWrite32 (BOOT_STRAP_REG_CLR, Val & ~0x1U);

  MmioWrite32 (BOOT_STRAP_REG_STATUS, 0x1);

  // Read actual pin state
  Val = MmioRead32 (BOOT_STRAP_REG_IN);
  *BootStrapVal = (UINT8)(Val & 0x1U);
}

/**
  Initialize SoC Hand-off data, Boot mode, and memory configuration.
**/
STATIC
VOID
InitSocHandoffData (
  VOID
  )
{
  EFI_PHYSICAL_ADDRESS    SeHandoffAddr;
  MEM_INIT_OUTPUT_BUFFER  *HwMemInfo;
  UINT8                   BootStrap;

  ZeroMem (&mSeHandoffData, sizeof (mSeHandoffData));
  ZeroMem (&mBootMode, sizeof (mBootMode));
  ZeroMem (&mMemInfo, sizeof (mMemInfo));

  SeHandoffAddr = PcdGet64 (PcdSeHandoffInfoBaseAddr);
  if (SeHandoffAddr != 0) {
    CopyMem (&mSeHandoffData, (VOID *)(UINTN)SeHandoffAddr, sizeof (mSeHandoffData));
  }

  HwMemInfo = (MEM_INIT_OUTPUT_BUFFER *)(UINTN)MEM_OUTPUT_BUFFER_ADDR;
  if (HwMemInfo->Signature == MEM_OUTPUT_BUFFER_SIG) {
    CopyMem (&mMemInfo, HwMemInfo, sizeof (MEM_INIT_OUTPUT_BUFFER));
  } else {
    // Fill default fallback values from PCD
    mMemInfo.Signature     = MEM_OUTPUT_BUFFER_SIG;
    mMemInfo.MajorVer      = MEM_OUTPUT_BUFFER_MAJOR_VER;
    mMemInfo.MinorVer      = MEM_OUTPUT_BUFFER_MINOR_VER;
    mMemInfo.TotalSize     = (UINT32)(PcdGet64 (PcdSystemMemorySize) / SIZE_1MB);
    mMemInfo.AvailableSize = mMemInfo.TotalSize;
  }

  BootStrap = 1;
  ReadBootStrapPin (&BootStrap);
  mBootMode.Sts.BootStrap = BootStrap;

  DEBUG ((
    DEBUG_INFO,
    "SocDxe: BootStrap = %d, ChipId: 0x%08x%08x, Serial: 0x%08x%08x\n",
    mBootMode.Sts.BootStrap,
    mSeHandoffData.SocInfo.ChipId[1],
    mSeHandoffData.SocInfo.ChipId[0],
    mSeHandoffData.SocInfo.SerialNum[1],
    mSeHandoffData.SocInfo.SerialNum[0]
    ));
}

/**
  Initialize SoC mailbox communication and enable critical hardware fences.
**/
STATIC
VOID
InitSocMailboxAndFencing (
  VOID
  )
{
  EFI_STATUS                     Status;
  MBOX_GASKET_FENCING_PARAMETER  FencingParam;
  MBOX_GASKET_FENCING_RESPONSE   FencingResp;

  Status = MBoxEchoRequest ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "SocDxe: MBoxEchoRequest status: %r\n", Status));
  }

  // Fencing for XSPI / FCH
  ZeroMem (&FencingParam, sizeof (FencingParam));
  ZeroMem (&FencingResp, sizeof (FencingResp));
  FencingParam.Id = FCH_XSPI_RANGE_ID;

  Status = MboxEnableGasketFencing (&FencingParam, &FencingResp);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "SocDxe: MboxEnableGasketFencing status: %r\n", Status));
  }
}

/**
  The entry point for SocDxe driver.

  @param[in]  ImageHandle    The firmware allocated handle for the EFI image.
  @param[in]  SystemTable    A pointer to the EFI System Table.

  @retval EFI_SUCCESS        The entry point is executed successfully.
  @retval other              Some error occurred during initialization.
**/
EFI_STATUS
EFIAPI
SocDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  VOID        *SmemAddr;
  UINT32      SmemSize;

  DEBUG ((DEBUG_INFO, "SocDxe: Initializing Sky1 SoC Driver...\n"));

  InitSocHandoffData ();
  InitSocMailboxAndFencing ();

  // Populate shared memory if region is reserved/available
  SmemSize = sizeof (mSeHandoffData);
  SmemAddr = SmemGetAddr (SMEM_INFO_SOC, &SmemSize);
  if (SmemAddr != NULL) {
    CopyMem (SmemAddr, &mSeHandoffData, MIN (SmemSize, (UINT32)sizeof (mSeHandoffData)));
  }

  SmemSize = sizeof (mMemInfo);
  SmemAddr = SmemGetAddr (SMEM_INFO_MEM, &SmemSize);
  if (SmemAddr != NULL) {
    CopyMem (SmemAddr, &mMemInfo, MIN (SmemSize, (UINT32)sizeof (mMemInfo)));
  }

  // Install the Soc Info Protocol
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &ImageHandle,
                  &gCixSocInfoProtocolGuid,
                  &mSocInfoProtocol,
                  NULL
                  );

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "SocDxe: Failed to install CIX SoC Info Protocol: %r\n", Status));
    return Status;
  }

  DEBUG ((DEBUG_INFO, "SocDxe: Driver initialized successfully.\n"));
  return EFI_SUCCESS;
}
