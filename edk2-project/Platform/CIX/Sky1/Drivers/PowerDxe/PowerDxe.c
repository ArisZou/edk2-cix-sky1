/** @file
  Open-source CIX Sky1 Power Domain DXE driver.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/CixMtlLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Protocol/PowerId.h>

#define SCMI_PROTOCOL_ID_POWER         0x11U
#define SCMI_MESSAGE_HEADER(Proto, Id) (((Proto) << 10) | ((Id) & 0xFFU))
#define SCMI_CHANNEL_TIMEOUT_US        20000000U
#define CIX_SIP_POWER_COUNT_CLEAR      0xC200000AULL

STATIC
EFI_STATUS
PowerStateSet (
  IN UINT32   Domain,
  IN BOOLEAN  PowerOn
  )
{
  MTL_CHANNEL  *Channel;
  UINT32       *Payload;
  UINT32       ExpectedHeader;
  UINT32       MessageHeader;
  UINT32       PayloadLength;
  EFI_STATUS   Status;

  Status = MtlGetChannel (MTL_CHANNEL_TYPE_LOW, &Channel);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = MtlWaitUntilChannelFree (Channel, SCMI_CHANNEL_TIMEOUT_US);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Timeout on channel\n"));
    return Status;
  }

  Payload    = MtlGetChannelPayload (Channel);
  Payload[0] = 0;
  Payload[1] = Domain;
  Payload[2] = PowerOn ? 0U : (1U << 30);

  ExpectedHeader = SCMI_MESSAGE_HEADER (SCMI_PROTOCOL_ID_POWER, POWER_STATE_SET);
  PayloadLength  = 3 * sizeof (UINT32);

  Status = MtlSendMessageSmc (Channel, ExpectedHeader, PayloadLength);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = MtlReceiveMessage (Channel, &MessageHeader, &PayloadLength);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[%a][%d] Receive message fail\n", __func__, __LINE__));
    return Status;
  }

  if (MessageHeader != ExpectedHeader) {
    return EFI_DEVICE_ERROR;
  }

  Payload = MtlGetChannelPayload (Channel);
  if (Payload[0] != 0) {
    DEBUG ((
      DEBUG_ERROR,
      "SCMI error: ProtocolId = 0x%x, MessageId = 0x%x, error = %d\n",
      SCMI_PROTOCOL_ID_POWER,
      POWER_STATE_SET,
      Payload[0]
      ));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
Sky1PowerDomainOn (
  IN UINT32  Domain
  )
{
  EFI_STATUS    Status;
  ARM_SMC_ARGS  SmcArgs = { 0 };

  Status = PowerStateSet (Domain, TRUE);
  DEBUG ((DEBUG_VERBOSE, " PowerId [%d] PowerDomainPowerOn\n", Domain));
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, " Power [%d] power on failed.\n", Domain));
    return Status;
  }

  SmcArgs.Arg0 = CIX_SIP_POWER_COUNT_CLEAR;
  SmcArgs.Arg1 = Domain;
  ArmCallSmc (&SmcArgs);
  if (SmcArgs.Arg0 != 0) {
    Status = EFI_INVALID_PARAMETER;
  }

  DEBUG ((DEBUG_INFO, " PowerCount clear %d %r.\n", Domain, Status));
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
Sky1PowerDomainOff (
  IN UINT32  Domain
  )
{
  EFI_STATUS  Status;

  Status = PowerStateSet (Domain, FALSE);
  DEBUG ((DEBUG_VERBOSE, " PowerId [%d] PowerDomainPowerOff\n", Domain));
  return Status;
}

STATIC CIX_POWER_PROTOCOL mCixPowerProtocol = {
  Sky1PowerDomainOn,
  Sky1PowerDomainOff
};

EFI_STATUS
EFIAPI
PowerDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  DEBUG ((DEBUG_VERBOSE, "%a start.\n", __func__));
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &ImageHandle,
                  &gCixPowerProtocolGuid,
                  &mCixPowerProtocol,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to install power protocol (Status == %r)\n", __func__, Status));
  }

  return Status;
}
