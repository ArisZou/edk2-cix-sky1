/** @file
  QEMU-only CsuPmIpcLib stub.  Provides a plausible PMIC version without
  touching Sky1 PM IPC hardware.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/CsuPmIpcLib.h>
#include <Library/BaseMemoryLib.h>

EFI_STATUS
CsuPmMsgClockCountDecrase (
  IN UINT32  ClockId
  )
{
  (VOID)ClockId;
  return EFI_SUCCESS;
}

EFI_STATUS
CsuPmMsgGetFirmwareVersion (
  VOID
  )
{
  return EFI_SUCCESS;
}

EFI_STATUS
CsuPmMsgRegisterS3ScritTable (
  IN UINT32  AddressL32,
  IN UINT32  AddressH32,
  IN UINT32  CrcL32,
  IN UINT32  CrcH32
  )
{
  (VOID)AddressL32;
  (VOID)AddressH32;
  (VOID)CrcL32;
  (VOID)CrcH32;
  return EFI_SUCCESS;
}

EFI_STATUS
CsuPmMsgGetPmicVersion (
  IN OUT PMIC_VERSION_INFO  *Info
  )
{
  if (Info == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (Info, sizeof (*Info));
  Info->Count        = 1;
  Info->Version[0]   = 0x0102;
  return EFI_SUCCESS;
}

EFI_STATUS
CsuPmIpcCommandGetPayload (
  OUT UINT32  **Payload
  )
{
  if (Payload != NULL) {
    *Payload = NULL;
  }

  return EFI_SUCCESS;
}

EFI_STATUS
CsuPmIpcCommandExecute (
  IN     UINT32  MsgId,
  IN OUT UINT32  *PayloadLength,
  OUT    UINT32  **ReturnValues OPTIONAL
  )
{
  (VOID)MsgId;
  if (PayloadLength != NULL) {
    *PayloadLength = 0;
  }

  if (ReturnValues != NULL) {
    *ReturnValues = NULL;
  }

  return EFI_SUCCESS;
}

EFI_STATUS
CsuPmMsgSend (
  IN UINT32  MsgId,
  IN UINT32  *Payload,
  IN UINT32  PayloadLength
  )
{
  (VOID)MsgId;
  (VOID)Payload;
  (VOID)PayloadLength;
  return EFI_SUCCESS;
}
