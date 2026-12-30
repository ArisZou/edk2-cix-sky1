/** @file
  MemConfigUpdateDxe.c - CIX Sky1 Memory Configuration Update DXE Driver

  Listens for gSetupSaveVariableCallBackGuid, reads PlatformSetupVar, updates
  the BSET block inside the on-flash CDCB memory configuration table via
  gCixFirmwareUpdateProtocolGuid, recomputes BlockChecksum, and writes back
  the 4 KiB region only when a field changed.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

#include <PlatformSetupVar.h>
#include <Protocol/CixFwUpdateProtocol.h>

#define PLATFORM_SETUP_VAR_NAME                L"PlatformSetupVar"
#define MEM_CONF_FLASH_SIZE                    0x1000U
#define MEM_QUICK_CONFIG_SIZE                  0x20U

#define MEM_CONFIG_HEADER_SIGNATURE            0x42434443U  /* "CDCB" */
#define MEM_CONFIG_BLOCK_BIOS_SETUP_GUID       0x1007U
#define MEM_CONFIG_BLOCK_BIOS_SETUP_SIGNATURE  0x54455342U  /* "BSET" */

#define UPDATE_FIELD(Dst, Src, Changed)  \
  do {                                   \
    if ((Dst) != (Src)) {                \
      (Dst)     = (Src);                 \
      (Changed) = TRUE;                  \
    }                                    \
  } while (FALSE)

#pragma pack(push, 1)
typedef struct {
  UINT32    Signature;
  UINT32    Reserved0;
  UINT16    MajorVer;
  UINT16    MinorVer;
  UINT16    BlockTbOffset;
  UINT8     BlockCount;
  UINT8     Reserved1;
  UINT8     HeaderSize;
  UINT8     HeaderCheckSum;
  UINT16    TotalSize;
  UINT32    Reserved2[10];
  UINT32    HashValue;
} MEM_CONFIG_HEADER;

typedef struct {
  UINT16    Guid;
  UINT16    Offset;
} MEM_CONFIG_BLOCK_TABLE_ENTRY;

typedef struct {
  UINT32    Signature;
  UINT32    Reserved0;
  UINT16    BlockSize;
  UINT8     BlockChecksum;
  UINT8     CompBit;
  UINT16    BoardMask;
  UINT16    Reserved2;
} MEM_CONFIG_BLOCK_HEADER;

typedef struct {
  MEM_CONFIG_BLOCK_HEADER    Header;
  UINT16                     MemFreq;
  UINT8                      WckAlwaysOn;
  UINT8                      DataMask;
  UINT8                      RfmEn;
  UINT8                      AutoPrechargeEn;
  UINT8                      PbrEn;
  UINT8                      PortPriority;
  UINT8                      BdwP0;
  UINT8                      BdwP1;
  UINT8                      MbistEn;
  UINT8                      MbistMode;
  UINT8                      EyeScanEn;
  UINT8                      BpEn;
  UINT8                      ChannelMask;
  UINT8                      WrLEcc;
  UINT8                      RdLEcc;
  UINT8                      RPriorityP0;
  UINT8                      WPriorityP0;
  UINT8                      BdwOvflowP0;
  UINT8                      RPriorityP1;
  UINT8                      WPriorityP1;
  UINT8                      BdwOvflowP1;
  UINT8                      WrPostamble;
  UINT8                      RdPostamble;
  UINT8                      WrDbi;
  UINT8                      RdDbi;
  UINT8                      IEcc;
  UINT8                      DdrIrqPrt;
} MEM_CONFIG_BIOS_SETUP;
#pragma pack(pop)

STATIC_ASSERT (sizeof (MEM_CONFIG_HEADER) == 0x40, "MEM_CONFIG_HEADER size mismatch");
STATIC_ASSERT (sizeof (MEM_CONFIG_BLOCK_TABLE_ENTRY) == 4, "MEM_CONFIG_BLOCK_TABLE_ENTRY size mismatch");
STATIC_ASSERT (sizeof (MEM_CONFIG_BLOCK_HEADER) == 0x10, "MEM_CONFIG_BLOCK_HEADER size mismatch");
STATIC_ASSERT (sizeof (MEM_CONFIG_BIOS_SETUP) == 0x2D, "MEM_CONFIG_BIOS_SETUP size mismatch");

#define MEM_CONFIG_BIOS_SETUP_MIN_SIZE  (OFFSET_OF (MEM_CONFIG_BIOS_SETUP, IEcc) + sizeof (((MEM_CONFIG_BIOS_SETUP *)0)->IEcc))

STATIC_ASSERT (MEM_CONFIG_BIOS_SETUP_MIN_SIZE == 0x2C, "MEM_CONFIG_BIOS_SETUP_MIN_SIZE mismatch");

STATIC EFI_EVENT  mSetupSaveEvent = NULL;

/**
  Compute the 8-bit inverted byte sum used by CDCB headers and blocks.
**/
STATIC
UINT8
GenCheckSum (
  IN CONST UINT8  *Buf,
  IN UINT32       Size
  )
{
  UINT32  Idx;
  UINT8   Sum;

  Sum = 0;
  for (Idx = 0; Idx < Size; Idx++) {
    Sum = (UINT8)(Sum + Buf[Idx]);
  }

  return (UINT8)(~Sum);
}

/**
  Validate the CDCB header, locate the BSET block, apply PlatformSetupVar
  changes, and recompute BlockChecksum if anything changed.

  @param[in]  SetupVar  Pointer to PlatformSetupVar data.
  @param[in]  MemConf   Pointer to the 4 KiB MEM_CONF flash buffer.
  @param[out] Modified  TRUE if BSET was updated and flash write-back is needed.
**/
STATIC
EFI_STATUS
GetMemConfigBiosBlockAndUpdate (
  IN  CONST PLATFORM_SETUP_DATA  *SetupVar,
  IN  UINT8                      *MemConf,
  OUT BOOLEAN                    *Modified
  )
{
  MEM_CONFIG_HEADER             *CdcbHeader;
  MEM_CONFIG_BLOCK_TABLE_ENTRY  *Table;
  UINT32                        TableOffset;
  UINT32                        TableEnd;
  UINT32                        Idx;
  UINT8                         Sum;
  UINT32                        BlockOffset;
  MEM_CONFIG_BIOS_SETUP         *Bset;
  BOOLEAN                       Changed;
  UINT8                         Val;

  *Modified = FALSE;

  CdcbHeader = (MEM_CONFIG_HEADER *)(MemConf + MEM_QUICK_CONFIG_SIZE);
  if (CdcbHeader->Signature != MEM_CONFIG_HEADER_SIGNATURE) {
    DEBUG ((DEBUG_ERROR, "Error: Incorrect CDCB header signature!\n"));
    return EFI_NOT_FOUND;
  }

  if ((CdcbHeader->HeaderSize == 0) ||
      (CdcbHeader->HeaderSize > (MEM_CONF_FLASH_SIZE - MEM_QUICK_CONFIG_SIZE)))
  {
    DEBUG ((DEBUG_ERROR, "Error: Invalid CDCB header size %u!\n", CdcbHeader->HeaderSize));
    return EFI_NOT_FOUND;
  }

  Sum = 0;
  for (Idx = 0; Idx < CdcbHeader->HeaderSize; Idx++) {
    Sum = (UINT8)(Sum + ((UINT8 *)CdcbHeader)[Idx]);
  }

  if (Sum != 0xFF) {
    DEBUG ((DEBUG_ERROR, "Error: CDCB header checksum failed!\n"));
    return EFI_NOT_FOUND;
  }

  TableOffset = MEM_QUICK_CONFIG_SIZE + (UINT32)CdcbHeader->BlockTbOffset;
  TableEnd    = TableOffset + ((UINT32)CdcbHeader->BlockCount * sizeof (MEM_CONFIG_BLOCK_TABLE_ENTRY));
  if ((CdcbHeader->BlockTbOffset < sizeof (MEM_CONFIG_HEADER)) ||
      (TableEnd > MEM_CONF_FLASH_SIZE))
  {
    DEBUG ((DEBUG_ERROR, "Error: CDCB block table out of bounds!\n"));
    return EFI_NOT_FOUND;
  }

  Table = (MEM_CONFIG_BLOCK_TABLE_ENTRY *)(MemConf + TableOffset);
  for (Idx = 0; Idx < CdcbHeader->BlockCount; Idx++) {
    DEBUG ((DEBUG_INFO, "CDCB block Guid=0x%04x Offset=0x%04x\n", Table[Idx].Guid, Table[Idx].Offset));

    if (Table[Idx].Guid != MEM_CONFIG_BLOCK_BIOS_SETUP_GUID) {
      continue;
    }

    BlockOffset = MEM_QUICK_CONFIG_SIZE + (UINT32)Table[Idx].Offset;
    if ((BlockOffset > MEM_CONF_FLASH_SIZE) ||
        ((MEM_CONF_FLASH_SIZE - BlockOffset) < MEM_CONFIG_BIOS_SETUP_MIN_SIZE))
    {
      DEBUG ((DEBUG_ERROR, "Error: BSET block offset 0x%x out of bounds!\n", BlockOffset));
      return EFI_NOT_FOUND;
    }

    Bset = (MEM_CONFIG_BIOS_SETUP *)(MemConf + BlockOffset);
    if (Bset->Header.Signature != MEM_CONFIG_BLOCK_BIOS_SETUP_SIGNATURE) {
      DEBUG ((DEBUG_ERROR, "Error: Incorrect BSET header signature!\n"));
      return EFI_NOT_FOUND;
    }

    if ((Bset->Header.BlockSize < MEM_CONFIG_BIOS_SETUP_MIN_SIZE) ||
        (Bset->Header.BlockSize > (MEM_CONF_FLASH_SIZE - BlockOffset)))
    {
      DEBUG ((DEBUG_ERROR, "Error: BSET block size %u out of bounds!\n", Bset->Header.BlockSize));
      return EFI_NOT_FOUND;
    }

    Changed = FALSE;

    UPDATE_FIELD (Bset->MemFreq,         SetupVar->MemFreq,         Changed);
    UPDATE_FIELD (Bset->ChannelMask,     SetupVar->MemHarvesting,   Changed);
    UPDATE_FIELD (Bset->WckAlwaysOn,     SetupVar->WckAlwaysOn,     Changed);
    UPDATE_FIELD (Bset->DataMask,        SetupVar->DataMask,        Changed);
    UPDATE_FIELD (Bset->RfmEn,           SetupVar->RfmEn,           Changed);
    UPDATE_FIELD (Bset->AutoPrechargeEn, SetupVar->AutoPrechargeEn, Changed);
    UPDATE_FIELD (Bset->PbrEn,           SetupVar->PbrEn,           Changed);
    UPDATE_FIELD (Bset->MbistEn,         SetupVar->MbistEn,         Changed);
    UPDATE_FIELD (Bset->MbistMode,       SetupVar->MbistMode,       Changed);
    UPDATE_FIELD (Bset->WrLEcc,          SetupVar->MemWrLEcc,       Changed);
    UPDATE_FIELD (Bset->RdLEcc,          SetupVar->MemRdLEcc,       Changed);
    UPDATE_FIELD (Bset->IEcc,            SetupVar->MemIEcc,         Changed);
    UPDATE_FIELD (Bset->WrDbi,           SetupVar->MemWrDbi,        Changed);
    UPDATE_FIELD (Bset->RdDbi,           SetupVar->MemRdDbi,        Changed);
    UPDATE_FIELD (Bset->PortPriority,    SetupVar->PortPriority,    Changed);

    if (SetupVar->PortPriority == 0) {
      Val = (SetupVar->MemRPriorityP0Override != 0) ? SetupVar->MemRPriorityP0 : 0xFF;
      UPDATE_FIELD (Bset->RPriorityP0, Val, Changed);

      Val = (SetupVar->MemWPriorityP0Override != 0) ? SetupVar->MemWPriorityP0 : 0xFF;
      UPDATE_FIELD (Bset->WPriorityP0, Val, Changed);

      Val = (SetupVar->MemRPriorityP1Override != 0) ? SetupVar->MemRPriorityP1 : 0xFF;
      UPDATE_FIELD (Bset->RPriorityP1, Val, Changed);

      Val = (SetupVar->MemWPriorityP1Override != 0) ? SetupVar->MemWPriorityP1 : 0xFF;
      UPDATE_FIELD (Bset->WPriorityP1, Val, Changed);
    } else if (SetupVar->PortPriority == 1) {
      Val = (SetupVar->BdwP0Override != 0) ? SetupVar->BdwP0 : 0xFF;
      UPDATE_FIELD (Bset->BdwP0, Val, Changed);

      Val = (SetupVar->BdwP1Override != 0) ? SetupVar->BdwP1 : 0xFF;
      UPDATE_FIELD (Bset->BdwP1, Val, Changed);

      UPDATE_FIELD (Bset->BdwOvflowP0, SetupVar->MemBdwOvflowP0, Changed);
      UPDATE_FIELD (Bset->BdwOvflowP1, SetupVar->MemBdwOvflowP1, Changed);
    }

    UPDATE_FIELD (Bset->BpEn,      SetupVar->MemBreakPoint, Changed);
    UPDATE_FIELD (Bset->EyeScanEn, SetupVar->MemEyeScan,    Changed);

    if (Changed) {
      Bset->Header.BlockChecksum = 0;
      Bset->Header.BlockChecksum = GenCheckSum ((CONST UINT8 *)Bset, Bset->Header.BlockSize);
      *Modified                  = TRUE;
    }

    break;
  }

  return EFI_SUCCESS;
}

/**
  Notification callback signaled when Setup variables are saved.
**/
STATIC
VOID
EFIAPI
MemConfigUpdateCallback (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS              Status;
  UINTN                   VarSize;
  PLATFORM_SETUP_DATA     *SetupVar;
  UINT8                   *MemConfBuf;
  CIX_FW_UPDATE_PROTOCOL  *FlashUpdateProtocol;
  UINT16                  FwRet;
  BOOLEAN                 Modified;

  DEBUG ((DEBUG_INFO, "%a\n", __func__));

  SetupVar            = NULL;
  MemConfBuf          = NULL;
  FlashUpdateProtocol = NULL;
  VarSize             = 0;

  Status = gRT->GetVariable (
                  PLATFORM_SETUP_VAR_NAME,
                  &gPlatformSetupVariableGuid,
                  NULL,
                  &VarSize,
                  NULL
                  );
  if (Status != EFI_BUFFER_TOO_SMALL) {
    DEBUG ((DEBUG_ERROR, "[%a][%d]: GetVariable size Status=%r VarSize=%lu\n", __func__, __LINE__, Status, (UINT64)VarSize));
    return;
  }

  DEBUG ((DEBUG_INFO, "[%a][%d]: GetVariable size Status=%r VarSize=%lu\n", __func__, __LINE__, Status, (UINT64)VarSize));

  if (VarSize < (OFFSET_OF (PLATFORM_SETUP_DATA, MemRdDbi) + sizeof (SetupVar->MemRdDbi))) {
    DEBUG ((
      DEBUG_ERROR,
      "[%a][%d]: PlatformSetupVar too small (%lu < %lu)\n",
      __func__,
      __LINE__,
      (UINT64)VarSize,
      (UINT64)(OFFSET_OF (PLATFORM_SETUP_DATA, MemRdDbi) + sizeof (SetupVar->MemRdDbi))
      ));
    return;
  }

  SetupVar = AllocateZeroPool (VarSize);
  if (SetupVar == NULL) {
    DEBUG ((DEBUG_ERROR, "[%a][%d]: AllocateZeroPool for SetupVar failed\n", __func__, __LINE__));
    return;
  }

  Status = gRT->GetVariable (
                  PLATFORM_SETUP_VAR_NAME,
                  &gPlatformSetupVariableGuid,
                  NULL,
                  &VarSize,
                  SetupVar
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[%a][%d]: GetVariable failed: %r\n", __func__, __LINE__, Status));
    goto Exit;
  }

  MemConfBuf = AllocateZeroPool (MEM_CONF_FLASH_SIZE);
  if (MemConfBuf == NULL) {
    DEBUG ((DEBUG_ERROR, "[%a][%d]: AllocateZeroPool for MemConfBuf failed\n", __func__, __LINE__));
    goto Exit;
  }

  Status = gBS->LocateProtocol (
                  &gCixFirmwareUpdateProtocolGuid,
                  NULL,
                  (VOID **)&FlashUpdateProtocol
                  );
  if (EFI_ERROR (Status) || (FlashUpdateProtocol == NULL) || (FlashUpdateProtocol->FirmwareRawEntryUpdate == NULL)) {
    DEBUG ((DEBUG_ERROR, "[%a][%d]: LocateProtocol gCixFirmwareUpdateProtocolGuid failed: %r\n", __func__, __LINE__, Status));
    goto Exit;
  }

  FwRet = FlashUpdateProtocol->FirmwareRawEntryUpdate (
                                 FIRMWARE_TYPE_MEM_CONF,
                                 MemConfBuf,
                                 MEM_CONF_FLASH_SIZE,
                                 ENTRY_READ,
                                 NULL
                                 );
  if ((FwRet & 0xFFU) != FIRMWARE_RET_SUCCESS) {
    DEBUG ((DEBUG_ERROR, "[%a][%d]: FirmwareRawEntryUpdate Read failed: 0x%04x\n", __func__, __LINE__, FwRet));
    goto Exit;
  }

  DEBUG ((DEBUG_INFO, "[%a][%d]: FirmwareRawEntryUpdate Read success\n", __func__, __LINE__));

  Modified = FALSE;
  Status   = GetMemConfigBiosBlockAndUpdate (SetupVar, MemConfBuf, &Modified);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_INFO, "GetMemConfigBiosBlockAndUpdate Status:%r\n", Status));
    goto Exit;
  }

  if (Modified) {
    FwRet = FlashUpdateProtocol->FirmwareRawEntryUpdate (
                                   FIRMWARE_TYPE_MEM_CONF,
                                   MemConfBuf,
                                   MEM_CONF_FLASH_SIZE,
                                   ENTRY_WRITE,
                                   NULL
                                   );
    if ((FwRet & 0xFFU) != FIRMWARE_RET_SUCCESS) {
      DEBUG ((DEBUG_ERROR, "[%a][%d]: FirmwareRawEntryUpdate Write failed: 0x%04x\n", __func__, __LINE__, FwRet));
    }
  }

Exit:
  if (MemConfBuf != NULL) {
    FreePool (MemConfBuf);
  }

  if (SetupVar != NULL) {
    FreePool (SetupVar);
  }
}

/**
  Entry point of the MemConfigUpdateDxe driver.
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
                  MemConfigUpdateCallback,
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
