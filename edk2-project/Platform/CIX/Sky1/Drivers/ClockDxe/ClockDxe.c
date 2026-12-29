/** @file
  Open-source CIX Sky1 Clock Protocol DXE driver.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/CsuPmIpcLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Protocol/ArmScmiClock2Protocol.h>
#include <Protocol/ClockId.h>

STATIC SCMI_CLOCK2_PROTOCOL  *mScmiClock2Protocol = NULL;

STATIC
EFI_STATUS
EFIAPI
Sky1ClockEnable (
  IN UINT32  ClockId
  )
{
  EFI_STATUS  Status;

  if (mScmiClock2Protocol == NULL) {
    return EFI_UNSUPPORTED;
  }

  DEBUG ((DEBUG_INFO, "ClockId [%d] ClockEnable\n", ClockId));
  Status = mScmiClock2Protocol->Enable (mScmiClock2Protocol, ClockId, TRUE);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "clock [%d] enable failed.\n", ClockId));
    return Status;
  }

  Status = CsuPmMsgClockCountDecrase (ClockId);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, " clock [%d] count clear failed.\n", ClockId));
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
Sky1ClockDisable (
  IN UINT32  ClockId
  )
{
  EFI_STATUS  Status;

  if (mScmiClock2Protocol == NULL) {
    return EFI_UNSUPPORTED;
  }

  Status = mScmiClock2Protocol->Enable (mScmiClock2Protocol, ClockId, FALSE);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, " clock [%d] disable failed.\n", ClockId));
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
Sky1ClockRateSet (
  IN UINT32  ClockId,
  IN UINT64  Rate
  )
{
  EFI_STATUS  Status;

  if (mScmiClock2Protocol == NULL) {
    return EFI_UNSUPPORTED;
  }

  DEBUG ((DEBUG_INFO, "ClockId [%d] ClockRateSet\n", ClockId));
  Status = mScmiClock2Protocol->RateSet (mScmiClock2Protocol, ClockId, Rate);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, " clock [%d] RateSet failed.\n", ClockId));
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
Sky1ClockRateGet (
  IN UINT32  ClockId,
  OUT UINT64 *Rate
  )
{
  EFI_STATUS  Status;

  if (mScmiClock2Protocol == NULL) {
    return EFI_UNSUPPORTED;
  }

  // Safety check beyond stock (matches ClockAttributeGet's NULL check).
  if (Rate == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Status = mScmiClock2Protocol->RateGet (mScmiClock2Protocol, ClockId, Rate);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, " clock [%d] RateGet failed.\n", ClockId));
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
Sky1ClockAttributeGet (
  IN UINT32    ClockId,
  OUT BOOLEAN  *Enabled
  )
{
  EFI_STATUS  Status;
  CHAR8       ClockName[SCMI_MAX_STR_LEN];

  if (mScmiClock2Protocol == NULL) {
    return EFI_UNSUPPORTED;
  }

  if (Enabled == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Status = mScmiClock2Protocol->GetClockAttributes (
                                  mScmiClock2Protocol,
                                  ClockId,
                                  Enabled,
                                  ClockName
                                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "fail to get clock [%d] attribute.\n", ClockId));
  } else {
    DEBUG ((DEBUG_INFO, "ClockId [%d] Clock Enabled: %x\n", ClockId, *Enabled));
  }

  return Status;
}

STATIC CIX_CLOCK_PROTOCOL mCixClockProtocol = {
  Sky1ClockEnable,
  Sky1ClockDisable,
  Sky1ClockRateSet,
  Sky1ClockRateGet,
  Sky1ClockAttributeGet
};

EFI_STATUS
EFIAPI
ClockDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  DEBUG ((DEBUG_INFO, "%a start.\n", __func__));
  Status = gBS->LocateProtocol (
                  &gArmScmiClock2ProtocolGuid,
                  NULL,
                  (VOID **)&mScmiClock2Protocol
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "gArmScmiClock2ProtocolGuid NOT found.\n"));
    return Status;
  }

  Status = gBS->InstallProtocolInterface (
                  &ImageHandle,
                  &gCixClockProtocolGuid,
                  EFI_NATIVE_INTERFACE,
                  &mCixClockProtocol
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to install clock protocol (Status == %r)\n", __func__, Status));
  }

  return Status;
}
