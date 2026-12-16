/** @file
  CIX Sky1 PM Configuration Update DXE Driver.

  Copyright 2022 - 2024 Cix Technology (Shanghai) Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

#define PM_I2C_BASE              0x040D0000
#define PM_I2C_REG_04            (PM_I2C_BASE + 0x04)
#define PM_I2C_REG_STATUS        (PM_I2C_BASE + 0x18)
#define PM_I2C_REG_TIMING_LOW    (PM_I2C_BASE + 0x24)
#define PM_I2C_REG_TIMING_HIGH   (PM_I2C_BASE + 0x28)
#define PM_I2C_REG_SLAVE_ADDR    (PM_I2C_BASE + 0x2C)
#define PM_I2C_REG_ENABLE        (PM_I2C_BASE + 0x30)
#define PM_I2C_REG_FE8           (PM_I2C_BASE + 0xFE8)

#define PM_CONFIG_BUFFER_SIZE    0x1000
#define PLATFORM_SETUP_VAR_SIZE  0xA9

#define PM_CONFIG_OFFSET_SPEED1  0x0C
#define PM_CONFIG_OFFSET_SPEED2  0x10
#define PM_CONFIG_OFFSET_SPEED3  0x14
#define PM_CONFIG_OFFSET_SPEED4  0x18
#define PM_CONFIG_OFFSET_SPEED5  0x1C
#define PM_CONFIG_OFFSET_SPEED0  0x20
#define PM_CONFIG_OFFSET_SPEED6  0x24

//
// Protocol for PM Configuration Block Access
//
#define CIX_PM_CONFIG_PROTOCOL_GUID \
  { 0x1CCDCCB1, 0xC853, 0x45CF, { 0x82, 0x5D, 0x90, 0x29, 0x12, 0x55, 0x80, 0x54 } }

//
// Setup Save Notify GUID
//
#define CIX_SETUP_SAVE_VARIABLE_GUID \
  { 0x6EA036ED, 0xDEE0, 0x54B4, { 0x08, 0x22, 0x7C, 0x8A, 0x47, 0x3E, 0xA5, 0xAA } }

//
// Platform Setup Variable GUID
//
#define PLATFORM_SETUP_VARIABLE_GUID \
  { 0xBF2A5B5E, 0x599A, 0x4329, { 0xBA, 0xA4, 0x6D, 0x6E, 0xAA, 0xAC, 0x8B, 0xC1 } }

//
// EC Platform Protocol GUID
//
#define CIX_EC_PLATFORM_PROTOCOL_GUID \
  { 0x57C82214, 0x10C5, 0x43C5, { 0xAB, 0x6D, 0x47, 0x15, 0x5A, 0xD1, 0x3D, 0xC5 } }

STATIC EFI_GUID  mPmConfigProtocolGuid       = CIX_PM_CONFIG_PROTOCOL_GUID;
STATIC EFI_GUID  mCixSetupSaveVariableGuid   = CIX_SETUP_SAVE_VARIABLE_GUID;
STATIC EFI_GUID  mPlatformSetupVariableGuid  = PLATFORM_SETUP_VARIABLE_GUID;
STATIC EFI_GUID  mCixEcPlatformProtocolGuid  = CIX_EC_PLATFORM_PROTOCOL_GUID;

typedef struct _CIX_PM_CONFIG_PROTOCOL CIX_PM_CONFIG_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI *CIX_PM_CONFIG_TRANSFER)(
  IN UINTN                    TransferType,
  IN OUT VOID                 *Buffer,
  IN UINTN                    BufferSize,
  IN UINTN                    Mode,
  IN UINTN                    SubMode
  );

struct _CIX_PM_CONFIG_PROTOCOL {
  UINT64                      Reserved[4];
  CIX_PM_CONFIG_TRANSFER      Transfer;
};

typedef struct _CIX_EC_PLATFORM_PROTOCOL CIX_EC_PLATFORM_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI *CIX_EC_PLATFORM_ACTION)(
  IN CIX_EC_PLATFORM_PROTOCOL *This,
  OUT VOID                    *Context
  );

struct _CIX_EC_PLATFORM_PROTOCOL {
  UINT64                      Reserved[2];
  CIX_EC_PLATFORM_ACTION      PrepareEc;
};

#define PM_I2C_BUSY_TIMEOUT_US   100000
#define PM_I2C_POLL_INTERVAL_US  10

/**
  Initialize PM I2C controller configuration.

  @retval EFI_SUCCESS  I2C controller initialized or already configured.
  @retval EFI_TIMEOUT  Timed out waiting for I2C bus to become idle.
**/
STATIC
EFI_STATUS
PmConfigInitHardware (
  VOID
  )
{
  UINTN  Timeout;

  MmioRead32 (PM_I2C_REG_FE8);

  if (((MmioRead32 (PM_I2C_REG_ENABLE) & BIT0) != 0) &&
      (MmioRead32 (PM_I2C_REG_SLAVE_ADDR) == 0x70) &&
      (MmioRead32 (PM_I2C_REG_TIMING_LOW) == 0x36) &&
      (MmioRead32 (PM_I2C_REG_TIMING_HIGH) == 0x10))
  {
    return EFI_SUCCESS;
  }

  //
  // Wait until I2C bus is not busy (bit 7 set) with bounded timeout
  //
  Timeout = PM_I2C_BUSY_TIMEOUT_US / PM_I2C_POLL_INTERVAL_US;
  while ((MmioRead32 (PM_I2C_REG_STATUS) & BIT7) == 0) {
    if (Timeout-- == 0) {
      DEBUG ((DEBUG_ERROR, "%a: Timed out waiting for PM I2C idle\n", __func__));
      return EFI_TIMEOUT;
    }
    gBS->Stall (PM_I2C_POLL_INTERVAL_US);
  }

  MmioWrite32 (PM_I2C_REG_ENABLE, 0);
  MmioWrite32 (PM_I2C_REG_TIMING_LOW, 0x36);
  MmioWrite32 (PM_I2C_REG_TIMING_HIGH, 0x10);
  MmioWrite32 (PM_I2C_REG_SLAVE_ADDR, 0x70);
  MmioWrite32 (PM_I2C_REG_04, 0);
  MmioWrite32 (PM_I2C_REG_ENABLE, 0x301);

  return EFI_SUCCESS;
}

/**
  Update PM config register value if changed.

  @param[in, out] DwordPtr   Pointer to the 32-bit PM configuration entry.
  @param[in]      NewValue   16-bit new configuration value from setup.

  @return BOOLEAN  TRUE if modified, FALSE otherwise.
**/
STATIC
BOOLEAN
PmUpdateSetting (
  IN OUT UINT32  *DwordPtr,
  IN     UINT16  NewValue
  )
{
  UINT32  Existing;

  Existing = (*DwordPtr) >> 1;
  if ((UINT32)NewValue != Existing) {
    *DwordPtr = ((*DwordPtr & BIT0) | ((UINT32)NewValue << 1) | BIT0);
    return TRUE;
  }

  return FALSE;
}

/**
  Notify callback when Setup variables are updated/saved.

  @param[in] Event    Event whose notification function is being invoked.
  @param[in] Context  Pointer to the notification function's context.
**/
STATIC
VOID
EFIAPI
PmConfigUpdateCallback (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS                 Status;
  UINT8                      *SetupVar;
  UINT8                      *PmConfigBuf;
  UINTN                      VarSize;
  CIX_PM_CONFIG_PROTOCOL     *PmConfigProto;
  CIX_EC_PLATFORM_PROTOCOL   *EcPlatformProto;
  BOOLEAN                    Changed;
  UINT8                      EcContext[8];
  UINT32                     Sum;
  UINT32                     TotalSum;
  UINTN                      Index;

  SetupVar    = NULL;
  PmConfigBuf = NULL;
  VarSize     = PLATFORM_SETUP_VAR_SIZE;

  SetupVar = AllocateZeroPool (PLATFORM_SETUP_VAR_SIZE);
  if (SetupVar == NULL) {
    return;
  }

  Status = gRT->GetVariable (
                  L"PlatformSetupVar",
                  &mPlatformSetupVariableGuid,
                  NULL,
                  &VarSize,
                  SetupVar
                  );
  if (EFI_ERROR (Status)) {
    goto Exit;
  }

  PmConfigBuf = AllocateZeroPool (PM_CONFIG_BUFFER_SIZE);
  if (PmConfigBuf == NULL) {
    goto Exit;
  }

  Status = gBS->LocateProtocol (&mPmConfigProtocolGuid, NULL, (VOID **)&PmConfigProto);
  if (EFI_ERROR (Status) || (PmConfigProto == NULL)) {
    goto Exit;
  }

  //
  // Read current PM config image from storage
  //
  Status = PmConfigProto->Transfer (4, PmConfigBuf, PM_CONFIG_BUFFER_SIZE, 2, 0);
  if (EFI_ERROR (Status)) {
    goto Exit;
  }

  Changed = FALSE;

  //
  // Check and apply setup configuration items
  // Offset 0x7F -> PM Offset 0x20
  //
  if (PmUpdateSetting ((UINT32 *)(PmConfigBuf + PM_CONFIG_OFFSET_SPEED0), *(UINT16 *)(SetupVar + 0x7F))) {
    Changed = TRUE;
  }

  //
  // Offset 0x81 -> PM Offset 0x24
  //
  if (PmUpdateSetting ((UINT32 *)(PmConfigBuf + PM_CONFIG_OFFSET_SPEED6), *(UINT16 *)(SetupVar + 0x81))) {
    Changed = TRUE;
  }

  //
  // Offset 0x83 -> PM Offset 0x0C
  //
  if (PmUpdateSetting ((UINT32 *)(PmConfigBuf + PM_CONFIG_OFFSET_SPEED1), *(UINT16 *)(SetupVar + 0x83))) {
    Changed = TRUE;
  }

  //
  // Offset 0x85 -> PM Offset 0x10
  //
  if (PmUpdateSetting ((UINT32 *)(PmConfigBuf + PM_CONFIG_OFFSET_SPEED2), *(UINT16 *)(SetupVar + 0x85))) {
    Changed = TRUE;
  }

  //
  // Offset 0x87 -> PM Offset 0x14
  //
  if (PmUpdateSetting ((UINT32 *)(PmConfigBuf + PM_CONFIG_OFFSET_SPEED3), *(UINT16 *)(SetupVar + 0x87))) {
    Changed = TRUE;
  }

  //
  // Offset 0x89 -> PM Offset 0x18
  //
  if (PmUpdateSetting ((UINT32 *)(PmConfigBuf + PM_CONFIG_OFFSET_SPEED4), *(UINT16 *)(SetupVar + 0x89))) {
    Changed = TRUE;
  }

  //
  // Offset 0x8B -> PM Offset 0x1C
  //
  if (PmUpdateSetting ((UINT32 *)(PmConfigBuf + PM_CONFIG_OFFSET_SPEED5), *(UINT16 *)(SetupVar + 0x8B))) {
    Changed = TRUE;
  }

  if (!Changed) {
    goto Exit;
  }

  //
  // Notify EC platform protocol before write
  //
  Status = gBS->LocateProtocol (&mCixEcPlatformProtocolGuid, NULL, (VOID **)&EcPlatformProto);
  if (EFI_ERROR (Status) || (EcPlatformProto == NULL)) {
    goto Exit;
  }

  ZeroMem (EcContext, sizeof (EcContext));
  Status = EcPlatformProto->PrepareEc (EcPlatformProto, EcContext);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: PrepareEc failed: %r\n", __func__, Status));
    goto Exit;
  }

  //
  // Update header and calculate checksums
  //
  *(UINT64 *)(PmConfigBuf + 0x00) = 0x0000000100000000ULL;
  *(UINT32 *)(PmConfigBuf + 0x08) = 1;

  Sum      = 0;
  TotalSum = 0;
  for (Index = 0; Index < 0x9B; Index++) {
    Sum      += *(UINT32 *)(PmConfigBuf + (Index * sizeof (UINT32)));
    TotalSum += Sum;
  }

  *(UINT32 *)(PmConfigBuf + 0x26C) = Sum;
  *(UINT32 *)(PmConfigBuf + 0x270) = TotalSum;

  //
  // Write updated PM configuration image
  //
  Status = PmConfigProto->Transfer (4, PmConfigBuf, PM_CONFIG_BUFFER_SIZE, 1, 0);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: PM config transfer failed: %r\n", __func__, Status));
  }

Exit:
  if (PmConfigBuf != NULL) {
    FreePool (PmConfigBuf);
  }

  if (SetupVar != NULL) {
    FreePool (SetupVar);
  }
}

/**
  The entry point for PmConfigUpdateDxe driver.

  @param[in] ImageHandle    The firmware allocated handle for the EFI image.
  @param[in] SystemTable    A pointer to the EFI System Table.

  @retval EFI_SUCCESS       The entry point is executed successfully.
  @retval other             Some error occurred when executing this entry point.
**/
EFI_STATUS
EFIAPI
PmConfigUpdateDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Event;
  VOID        *Registration;

  //
  // Configure hardware PM registers
  //
  Status = PmConfigInitHardware ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Create event for PM config update on setup changes
  //
  Status = gBS->CreateEvent (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  PmConfigUpdateCallback,
                  NULL,
                  &Event
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Register notification for Setup Save protocol / event
  //
  Status = gBS->RegisterProtocolNotify (
                  &mCixSetupSaveVariableGuid,
                  Event,
                  &Registration
                  );

  return Status;
}
