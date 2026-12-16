/** @file
  MemConfigUpdateDxe Driver for CIX Sky1.

  This DXE driver listens for the Setup Save Variable callback event, reads
  the memory initialization output buffer produced by pre-EFI/bootloader stages,
  and updates the memory configuration fields in the platform setup variable.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiLib.h>

#define MEM_OUTPUT_BUFFER_ADDR       0x83C00000
#define MEM_OUTPUT_BUFFER_MAJOR_VER  1
#define MEM_OUTPUT_BUFFER_MINOR_VER  0
#define MEM_OUTPUT_BUFFER_SIG        0x424F4443  // "CDOB"

#define DDR_TYPE_LPDDR4X             0
#define DDR_TYPE_LPDDR5              1

#define PLATFORM_SETUP_VAR_NAME      L"PlatformSetup"

#pragma pack(1)
typedef struct {
  UINT32    Signature;
  UINT16    MajorVer;
  UINT16    MinorVer;
  UINT8     DdrType;
  UINT8     ChannelMask;
  UINT8     RanksPerChannel;
  UINT8     EccType;
  UINT32    TotalSize;     // MB
  UINT32    AvailableSize; // MB
  UINT16    MaxFreq;
  UINT8     Reserved[2];
} MEM_INIT_OUTPUT_BUFFER;

typedef struct {
  UINT8     DdrType;
  UINT8     ChannelMask;
  UINT8     RanksPerChannel;
  UINT8     EccType;
  UINT32    TotalSize;
  UINT32    AvailableSize;
  UINT16    MaxFreq;
  UINT8     Reserved[50];
} PLATFORM_SETUP_MEMORY_CONFIG;
#pragma pack()

STATIC EFI_EVENT  mSetupSaveEvent = NULL;

/**
  Notification callback when the setup configuration variables are saved.

  @param[in] Event    The Event that is being signaled.
  @param[in] Context  Pointer to the context data.

**/
STATIC
VOID
EFIAPI
OnSetupSaveVariableCallback (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS                    Status;
  MEM_INIT_OUTPUT_BUFFER        *MemOutput;
  PLATFORM_SETUP_MEMORY_CONFIG  SetupMemConfig;
  UINTN                         VarSize;
  UINT32                        Attributes;

  MemOutput = (MEM_INIT_OUTPUT_BUFFER *)(UINTN)MEM_OUTPUT_BUFFER_ADDR;

  // Validate the memory output buffer populated by earlier stages
  if (MemOutput->Signature != MEM_OUTPUT_BUFFER_SIG) {
    DEBUG ((
      DEBUG_WARN,
      "%a: Invalid MemOutputBuffer signature (0x%08X != 0x%08X)\n",
      __FUNCTION__,
      MemOutput->Signature,
      MEM_OUTPUT_BUFFER_SIG
      ));
    return;
  }

  if (MemOutput->MajorVer != MEM_OUTPUT_BUFFER_MAJOR_VER) {
    DEBUG ((
      DEBUG_WARN,
      "%a: Incompatible MemOutputBuffer major version (%d != %d)\n",
      __FUNCTION__,
      MemOutput->MajorVer,
      MEM_OUTPUT_BUFFER_MAJOR_VER
      ));
    return;
  }

  VarSize = sizeof (PLATFORM_SETUP_MEMORY_CONFIG);
  ZeroMem (&SetupMemConfig, sizeof (SetupMemConfig));

  Status = gRT->GetVariable (
                  PLATFORM_SETUP_VAR_NAME,
                  &gPlatformSetupVariableGuid,
                  &Attributes,
                  &VarSize,
                  &SetupMemConfig
                  );

  if (EFI_ERROR (Status)) {
    Attributes = EFI_VARIABLE_NON_VOLATILE |
                 EFI_VARIABLE_BOOTSERVICE_ACCESS |
                 EFI_VARIABLE_RUNTIME_ACCESS;
  }

  // Synchronize configuration from DDR init buffer to setup variable
  SetupMemConfig.DdrType         = MemOutput->DdrType;
  SetupMemConfig.ChannelMask     = MemOutput->ChannelMask;
  SetupMemConfig.RanksPerChannel = MemOutput->RanksPerChannel;
  SetupMemConfig.EccType         = MemOutput->EccType;
  SetupMemConfig.TotalSize       = MemOutput->TotalSize;
  SetupMemConfig.AvailableSize   = MemOutput->AvailableSize;
  SetupMemConfig.MaxFreq         = MemOutput->MaxFreq;

  Status = gRT->SetVariable (
                  PLATFORM_SETUP_VAR_NAME,
                  &gPlatformSetupVariableGuid,
                  Attributes,
                  sizeof (PLATFORM_SETUP_MEMORY_CONFIG),
                  &SetupMemConfig
                  );

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Failed to set %s variable: %r\n", __FUNCTION__, PLATFORM_SETUP_VAR_NAME, Status));
  } else {
    DEBUG ((
      DEBUG_INFO,
      "%a: Successfully updated memory config: Type=%u, Size=%u MB, MaxFreq=%u MHz\n",
      __FUNCTION__,
      SetupMemConfig.DdrType,
      SetupMemConfig.TotalSize,
      SetupMemConfig.MaxFreq
      ));
  }
}

/**
  Entry point of the MemConfigUpdateDxe driver.

  @param[in] ImageHandle  The firmware allocated handle for the EFI image.
  @param[in] SystemTable  A pointer to the EFI System Table.

  @retval EFI_SUCCESS   The driver initialized successfully.
  @retval Others        An error occurred during event creation.

**/
EFI_STATUS
EFIAPI
MemConfigUpdateDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  OnSetupSaveVariableCallback,
                  NULL,
                  &gSetupSaveVariableCallBackGuid,
                  &mSetupSaveEvent
                  );

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MemConfigUpdateDxeEntryPoint: CreateEvent failed: %r\n", Status));
    return Status;
  }

  return EFI_SUCCESS;
}
