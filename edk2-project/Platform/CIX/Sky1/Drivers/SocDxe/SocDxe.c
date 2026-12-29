/** @file
  SocDxe.c - CIX Sky1 SoC DXE Driver

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MailBoxLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

#include <Protocol/ClockId.h>
#include <Protocol/MemOutputBuffer.h>
#include <Protocol/ResetId.h>
#include <Protocol/SocInfoProtocol.h>

#define SMEM_INFO_SOC_ADDR          0x83E00000ULL
#define SE_HANDOFF_DATA_SIZE        0x1000U

#define FCH_PINMUX_BASE             0x160070F0ULL
#define FCH_PINMUX_REG_COUNT        6U
#define FCH_PINMUX_STRIDE           4U
#define FCH_PINMUX_FUNC_MASK        (0x3U << 7)
#define FCH_PINMUX_FUNC_VAL         (0x1U << 7)

#define BOOT_STRAP_REG_BASE         0x04120000ULL
#define BOOT_STRAP_REG_DIR          (BOOT_STRAP_REG_BASE + 0x00)
#define BOOT_STRAP_REG_SET          (BOOT_STRAP_REG_BASE + 0x04)
#define BOOT_STRAP_REG_CLR          (BOOT_STRAP_REG_BASE + 0x08)
#define BOOT_STRAP_REG_IN           (BOOT_STRAP_REG_BASE + 0x10)
#define BOOT_STRAP_REG_STATUS       (BOOT_STRAP_REG_BASE + 0x1C)

#define MEM_INFO_FALLBACK_AVAIL_MB  0x4000U

STATIC
EFI_STATUS
EFIAPI
GetSocInfo (
  IN     SOC_INFO_TYPE  Type,
  IN OUT UINT32         **SocInfo,
  IN OUT UINT32         *SocInfoSize
  );

STATIC CIX_SOC_INFO_PROTOCOL  mSocInfoProtocol = {
  NULL,
  NULL,
  NULL,
  GetSocInfo
};

/**
  Retrieve specific SoC information such as Serial Number or Chip ID.
**/
STATIC
EFI_STATUS
EFIAPI
GetSocInfo (
  IN     SOC_INFO_TYPE  Type,
  IN OUT UINT32         **SocInfo,
  IN OUT UINT32         *SocInfoSize
  )
{
  UINT8  *SourcePtr;

  if ((SocInfo == NULL) || (SocInfoSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (mSocInfoProtocol.SeHandoffData == NULL) {
    return EFI_NOT_FOUND;
  }

  if (Type == SerialNum) {
    SourcePtr = (UINT8 *)mSocInfoProtocol.SeHandoffData + 0x74;
  } else if (Type == ChipId) {
    SourcePtr = (UINT8 *)mSocInfoProtocol.SeHandoffData + 0x7C;
  } else {
    return EFI_INVALID_PARAMETER;
  }

  *SocInfoSize = 8;
  *SocInfo     = AllocateCopyPool (8, SourcePtr);
  if (*SocInfo == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  return EFI_SUCCESS;
}

/**
  Initialize FCH Hub clocks, resets, and pinmux registers.
**/
STATIC
EFI_STATUS
SocFchHubInit (
  VOID
  )
{
  EFI_STATUS          Status;
  CIX_RESET_PROTOCOL  *ResetProtocol;
  CIX_CLOCK_PROTOCOL  *ClockProtocol;
  UINT32              Idx;
  UINTN               RegAddr;
  UINT32              Val;

  Status = gBS->LocateProtocol (
                  &gCixResetProtocolGuid,
                  NULL,
                  (VOID **)&ResetProtocol
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to locate reset protocol: %r\n", __func__, Status));
    return Status;
  }

  Status = gBS->LocateProtocol (
                  &gCixClockProtocolGuid,
                  NULL,
                  (VOID **)&ClockProtocol
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to locate clock protocol: %r\n", __func__, Status));
    return Status;
  }

  Status = ClockProtocol->ClockEnable (CLK_TREE_FCH_APB_CLK);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to enable CLK_TREE_FCH_APB_CLK: %r\n", __func__, Status));
  }

  Status = ClockProtocol->ClockEnable (CLK_TREE_FCH_GPIO_APB);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to enable CLK_TREE_FCH_GPIO_APB: %r\n", __func__, Status));
  }

  Status = ClockProtocol->ClockEnable (CLK_TREE_FCH_APB_IO_S0);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to enable CLK_TREE_FCH_APB_IO_S0: %r\n", __func__, Status));
  }

  Status = ResetProtocol->ResetDeassert (FCH_RCSU_RESET_N);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to deassert FCH_RCSU_RESET_N: %r\n", __func__, Status));
  }

  Status = ResetProtocol->ResetDeassert (FCH_GPIO_APB_RST_N);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to deassert FCH_GPIO_APB_RST_N: %r\n", __func__, Status));
  }

  for (Idx = 0; Idx < FCH_PINMUX_REG_COUNT; Idx++) {
    RegAddr = (UINTN)(FCH_PINMUX_BASE + (Idx * FCH_PINMUX_STRIDE));
    Val     = MmioRead32 (RegAddr);
    Val     = (Val & ~FCH_PINMUX_FUNC_MASK) | FCH_PINMUX_FUNC_VAL;
    MmioWrite32 (RegAddr, Val);
  }

  return EFI_SUCCESS;
}

/**
  Initialize FCH XSPI clocks and resets.
**/
STATIC
EFI_STATUS
SocXspiInit (
  VOID
  )
{
  EFI_STATUS          Status;
  CIX_RESET_PROTOCOL  *ResetProtocol;
  CIX_CLOCK_PROTOCOL  *ClockProtocol;

  Status = gBS->LocateProtocol (
                  &gCixResetProtocolGuid,
                  NULL,
                  (VOID **)&ResetProtocol
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to locate reset protocol: %r\n", __func__, Status));
    return Status;
  }

  Status = gBS->LocateProtocol (
                  &gCixClockProtocolGuid,
                  NULL,
                  (VOID **)&ClockProtocol
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to locate clock protocol: %r\n", __func__, Status));
    return Status;
  }

  Status = ClockProtocol->ClockEnable (CLK_TREE_FCH_XSPI_FUNC);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to enable CLK_TREE_FCH_XSPI_FUNC: %r\n", __func__, Status));
  }

  Status = ClockProtocol->ClockEnable (CLK_TREE_FCH_XSPI_MACLK);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to enable CLK_TREE_FCH_XSPI_MACLK: %r\n", __func__, Status));
  }

  Status = ClockProtocol->ClockEnable (CLK_TREE_FCH_XSPI_APB);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to enable CLK_TREE_FCH_XSPI_APB: %r\n", __func__, Status));
  }

  Status = ResetProtocol->ResetDeassert (FCH_XSPI_SYS_RST_N);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to deassert FCH_XSPI_SYS_RST_N: %r\n", __func__, Status));
  }

  Status = ResetProtocol->ResetDeassert (FCH_XSPI_REG_RST_N);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to deassert FCH_XSPI_REG_RST_N: %r\n", __func__, Status));
  }

  return EFI_SUCCESS;
}

/**
  Copy SE handoff data from SMEM_INFO_SOC (0x83E00000) into an allocated 4 KB buffer.
**/
STATIC
VOID
GetSeHandoffData (
  VOID
  )
{
  SE_HANDOFF_DATA  *Buffer;

  Buffer = AllocatePool (SE_HANDOFF_DATA_SIZE);
  if (Buffer == NULL) {
    DEBUG ((DEBUG_ERROR, "%a: failed to allocate SE handoff buffer\n", __func__));
    return;
  }

  CopyMem (Buffer, (CONST VOID *)(UINTN)SMEM_INFO_SOC_ADDR, SE_HANDOFF_DATA_SIZE);
  mSocInfoProtocol.SeHandoffData = Buffer;
}

/**
  Configure and read the boot mode strapping pin.
**/
STATIC
VOID
GetBootMode (
  VOID
  )
{
  BOOT_MODE  *Buffer;
  UINT32     Val;
  UINT32     PinState;

  Buffer = AllocateZeroPool (sizeof (BOOT_MODE));
  if (Buffer == NULL) {
    DEBUG ((DEBUG_ERROR, "%a: failed to allocate BootMode buffer\n", __func__));
    return;
  }

  Val = MmioRead32 ((UINTN)BOOT_STRAP_REG_DIR);
  MmioWrite32 ((UINTN)BOOT_STRAP_REG_DIR, Val & ~BIT0);

  Val = MmioRead32 ((UINTN)BOOT_STRAP_REG_SET);
  MmioWrite32 ((UINTN)BOOT_STRAP_REG_SET, Val | BIT0);

  Val = MmioRead32 ((UINTN)BOOT_STRAP_REG_CLR);
  MmioWrite32 ((UINTN)BOOT_STRAP_REG_CLR, Val & ~BIT0);

  MmioWrite32 ((UINTN)BOOT_STRAP_REG_STATUS, 1U);

  PinState = 0;
  if (((MmioRead32 ((UINTN)BOOT_STRAP_REG_DIR) & BIT0) == 0) &&
      ((MmioRead32 ((UINTN)BOOT_STRAP_REG_SET) & BIT0) != 0))
  {
    PinState = MmioRead32 ((UINTN)BOOT_STRAP_REG_IN) & BIT0;
  }

  Buffer->Data[0]           = (UINT8)(PinState & 0xFFU);
  mSocInfoProtocol.BootMode = Buffer;
}

/**
  Read and validate MEM_INIT_OUTPUT_BUFFER ("CDOB") from SMEM_INFO_MEM (0x83C00000).
**/
STATIC
VOID
GetMemInfo (
  VOID
  )
{
  CONST MEM_INIT_OUTPUT_BUFFER  *HwMemInfo;
  MEM_INIT_OUTPUT_BUFFER        *Buffer;

  HwMemInfo = (CONST MEM_INIT_OUTPUT_BUFFER *)(UINTN)MEM_OUTPUT_BUFFER_ADDR;
  if (HwMemInfo->Signature != MEM_OUTPUT_BUFFER_SIG) {
    DEBUG ((
      DEBUG_ERROR,
      "%a: invalid CDOB signature 0x%08x at 0x%08x\n",
      __func__,
      HwMemInfo->Signature,
      MEM_OUTPUT_BUFFER_ADDR
      ));
    mSocInfoProtocol.MemInfo = NULL;
    return;
  }

  if (HwMemInfo->MajorVer > MEM_OUTPUT_BUFFER_MAJOR_VER) {
    DEBUG ((DEBUG_ERROR, "%a: unsupported CDOB major version %u\n", __func__, HwMemInfo->MajorVer));
    CpuDeadLoop ();
  }

  Buffer = AllocatePool (sizeof (MEM_INIT_OUTPUT_BUFFER));
  if (Buffer == NULL) {
    DEBUG ((DEBUG_ERROR, "%a: failed to allocate MemInfo buffer\n", __func__));
    return;
  }

  CopyMem (Buffer, HwMemInfo, sizeof (MEM_INIT_OUTPUT_BUFFER));

  if ((Buffer->AvailableSize == 0U) || (Buffer->AvailableSize == 0xFFFFFFFFU)) {
    Buffer->AvailableSize = MEM_INFO_FALLBACK_AVAIL_MB;
  }

  mSocInfoProtocol.MemInfo = Buffer;
}

/**
  Enable gasket fencing for the FCH XSPI host range (Id = 1).
**/
STATIC
VOID
FenceFchXspiHost (
  VOID
  )
{
  EFI_STATUS                     Status;
  MBOX_GASKET_FENCING_PARAMETER  FencingParam;
  MBOX_GASKET_FENCING_RESPONSE   FencingResp;

  ZeroMem (&FencingParam, sizeof (FencingParam));
  ZeroMem (&FencingResp, sizeof (FencingResp));
  FencingParam.Id = FCH_XSPI_RANGE_ID;

  Status = MboxEnableGasketFencing (&FencingParam, &FencingResp);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: MboxEnableGasketFencing failed: %r\n", __func__, Status));
  }
}

/**
  The entry point for SocDxe driver.
**/
EFI_STATUS
EFIAPI
SocDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  SocFchHubInit ();
  SocXspiInit ();
  GetSeHandoffData ();
  GetBootMode ();
  GetMemInfo ();
  FenceFchXspiHost ();

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &ImageHandle,
                  &gCixSocInfoProtocolGuid,
                  &mSocInfoProtocol,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to install gCixSocInfoProtocolGuid: %r\n", __func__, Status));
  }

  return Status;
}
