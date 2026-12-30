/** @file
  Open-source CIX Sky1 USB-C Host DXE driver.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Library/Sky1UsbLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Protocol/ClockId.h>
#include <Protocol/ConfigParamsManageProtocol.h>
#include <Protocol/ResetId.h>

#define USBC_STRAP_CLEAR_MASK  0x000FF000U
#define USBC_STRAP_INIT_VAL    0x00055000U

//
// Binary-verified ABI views for gCixTypecPhyProtocolGuid and gCixPdProtocolGuid
//
typedef struct _SKY1_TYPEC_PHY_PROTOCOL SKY1_TYPEC_PHY_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI *SKY1_TYPEC_PHY_OP)(
  IN SKY1_TYPEC_PHY_PROTOCOL  *This
  );

typedef
UINT8
(EFIAPI *SKY1_TYPEC_PHY_GET_INDEX)(
  IN SKY1_TYPEC_PHY_PROTOCOL  *This
  );

struct _SKY1_TYPEC_PHY_PROTOCOL {
  VOID                      *Reserved0[3];      /* +0x00..+0x17 */
  SKY1_TYPEC_PHY_OP         U3PhyInit;          /* +0x18 */
  VOID                      *Reserved1[5];      /* +0x20..+0x47 */
  SKY1_TYPEC_PHY_GET_INDEX  GetPhyControlIndex; /* +0x48 */
  SKY1_TYPEC_PHY_OP         EnterHostMode;      /* +0x50 */
};

STATIC_ASSERT (OFFSET_OF (SKY1_TYPEC_PHY_PROTOCOL, U3PhyInit) == 0x18, "U3PhyInit offset mismatch");
STATIC_ASSERT (OFFSET_OF (SKY1_TYPEC_PHY_PROTOCOL, GetPhyControlIndex) == 0x48, "GetPhyControlIndex offset mismatch");
STATIC_ASSERT (OFFSET_OF (SKY1_TYPEC_PHY_PROTOCOL, EnterHostMode) == 0x50, "EnterHostMode offset mismatch");

typedef struct {
  UINT32    Reserved0;  /* +0x00 */
  UINT32    Mode;       /* +0x04 */
} SKY1_PD_PORT_STATUS;

typedef
EFI_STATUS
(EFIAPI *SKY1_PD_REGISTER_ALERT_INT)(
  IN UINT8  PdIdx
  );

typedef
EFI_STATUS
(EFIAPI *SKY1_PD_GET_PORT_STATUS)(
  IN  UINT8                PdIdx,
  OUT SKY1_PD_PORT_STATUS  *PortStatus
  );

typedef struct {
  VOID                        *Reserved0;             /* +0x00 */
  SKY1_PD_REGISTER_ALERT_INT  RegisterAlertInterrupt; /* +0x08 */
  SKY1_PD_GET_PORT_STATUS     GetPortStatus;          /* +0x10 */
} SKY1_PD_PROTOCOL;

STATIC_ASSERT (OFFSET_OF (SKY1_PD_PROTOCOL, RegisterAlertInterrupt) == 0x08, "RegisterAlertInterrupt offset mismatch");
STATIC_ASSERT (OFFSET_OF (SKY1_PD_PROTOCOL, GetPortStatus) == 0x10, "GetPortStatus offset mismatch");

extern EFI_GUID  gCixTypecPhyProtocolGuid;
extern EFI_GUID  gCixPdProtocolGuid;

typedef struct {
  UINT32       CtrlIndex;
  UINT16       EnableOffset;
  UINT16       DataRoleOffset;
  UINT32       StrapClearMask;
  CONST CHAR8  *Name;
} USBC_PORT_ENTRY;

STATIC CONST UINT32 mUsbCPreInitResets[] = {
  0x41U, 0x42U, 0x45U, 0x46U,
  0x47U, 0x48U, 0x4BU, 0x4CU,
  0x4DU, 0x4EU, 0x51U, 0x52U,
};

//
// Controller index (0..4) -> PD port index mapping verified from UsbCHostDxe.efi @0x4768
//
STATIC CONST INT8 mCtrlToPdIdx[5] = { 0, 1, -1, 3, 2 };

STATIC CONST USBC_PORT_ENTRY mUsbCPorts[] = {
  { 0U, SKY1_USB_CFG_USBC_DRD0_EN_OFFSET,      SKY1_USB_CFG_USBC_DRD0_ROLE_OFFSET, 0x00003000U, "Usb TypeC drd Control0"  },
  { 1U, SKY1_USB_CFG_USBC_HOST_EN_OFFSET (0),  0U,                                 0x0000C000U, "Usb TypeC Host Control0" },
  { 4U, SKY1_USB_CFG_USBC_HOST_EN_OFFSET (1),  0U,                                 0x00030000U, "Usb TypeC Host Control1" },
  { 3U, SKY1_USB_CFG_USBC_HOST_EN_OFFSET (2),  0U,                                 0x000C0000U, "Usb TypeC Host Control2" },
};

STATIC
VOID
TypecPhyInit (
  IN UINT8    PhyIdx,
  IN BOOLEAN  U3Enable
  )
{
  EFI_STATUS               Status;
  UINTN                    HandleCount;
  EFI_HANDLE               *HandleBuffer;
  UINTN                    Idx;
  SKY1_TYPEC_PHY_PROTOCOL  *TypecPhy;
  BOOLEAN                  Matched;

  HandleCount  = 0;
  HandleBuffer = NULL;
  Matched      = FALSE;

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gCixTypecPhyProtocolGuid,
                  NULL,
                  &HandleCount,
                  &HandleBuffer
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a Locate Handle Buffer %g state %r\n", __func__, &gCixTypecPhyProtocolGuid, Status));
    return;
  }

  for (Idx = 0; Idx < HandleCount; Idx++) {
    TypecPhy = NULL;
    Status   = gBS->HandleProtocol (
                      HandleBuffer[Idx],
                      &gCixTypecPhyProtocolGuid,
                      (VOID **)&TypecPhy
                      );
    if (EFI_ERROR (Status) || (TypecPhy == NULL)) {
      DEBUG ((DEBUG_ERROR, "%a Handle Protocol %g status: %r\n", __func__, &gCixTypecPhyProtocolGuid, Status));
      goto Done;
    }

    if ((TypecPhy->GetPhyControlIndex (TypecPhy) & 0xFFU) != PhyIdx) {
      continue;
    }

    Matched = TRUE;
    if (U3Enable) {
      Status = TypecPhy->U3PhyInit (TypecPhy);
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "%a Typec phy %d, U3 Phy Init %r\n", __func__, PhyIdx, Status));
      }
    } else {
      Status = TypecPhy->EnterHostMode (TypecPhy);
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "%a Typec phy %d, enter host mode %r \n", __func__, PhyIdx, Status));
      }
    }

    break;
  }

  if (!Matched) {
    DEBUG ((DEBUG_ERROR, "%a Typec phy %d %r\n", __func__, PhyIdx, EFI_NOT_FOUND));
  }

Done:
  if (HandleBuffer != NULL) {
    FreePool (HandleBuffer);
  }
}

STATIC
VOID
EnablePdAlertInterrupt (
  IN UINT32  CtrlIndex
  )
{
  EFI_STATUS           Status;
  INT8                 PdIdx;
  SKY1_PD_PROTOCOL     *PdProtocol;
  SKY1_PD_PORT_STATUS  PortStatus;

  if (CtrlIndex >= ARRAY_SIZE (mCtrlToPdIdx)) {
    return;
  }

  PdIdx = mCtrlToPdIdx[CtrlIndex];
  if (PdIdx < 0) {
    return;
  }

  PdProtocol = NULL;
  Status     = gBS->LocateProtocol (&gCixPdProtocolGuid, NULL, (VOID **)&PdProtocol);
  if (EFI_ERROR (Status) || (PdProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a Locate Protocol %g %r\n", __func__, &gCixPdProtocolGuid, Status));
    return;
  }

  PortStatus.Reserved0 = 0;
  PortStatus.Mode      = 0;

  Status = PdProtocol->GetPortStatus ((UINT8)PdIdx, &PortStatus);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a pd[%d] unable to get port status set default usb\n", __func__, PdIdx));
    TypecPhyInit ((UINT8)PdIdx, TRUE);
  } else if ((PortStatus.Mode == 0U) || (PortStatus.Mode == 4U) || (PortStatus.Mode == 6U)) {
    TypecPhyInit ((UINT8)PdIdx, FALSE);
    DEBUG ((DEBUG_ERROR, "%a no device connect or dp only no need to config usb3 phy\n", __func__));
  } else {
    TypecPhyInit ((UINT8)PdIdx, TRUE);
  }

  Status = PdProtocol->RegisterAlertInterrupt ((UINT8)PdIdx);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a RegisterAlertInterrupt %r\n", __func__, Status));
  }
}

STATIC
EFI_STATUS
EFIAPI
UsbCHostInitCallback (
  IN NON_DISCOVERABLE_DEVICE  *This
  )
{
  EFI_STATUS  Status;
  UINT32      Index;

  Index  = 0;
  Status = Sky1UsbLookupIndex (This, &Index);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Sky1UsbHostInit (Index);
  if (EFI_ERROR (Status)) {
    DEBUG ((
      DEBUG_ERROR,
      "USB Controller init Failed for %llx (0x%r)\n",
      This->Resources[0].AddrRangeMin,
      Status
      ));
    return Status;
  }

  EnablePdAlertInterrupt (Index);
  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
UsbEndOfDxeCallback (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS                         Status;
  CIX_CONFIG_PARAMS_MANAGE_PROTOCOL  *ConfigParams;
  CIX_RESET_PROTOCOL                 *ResetProtocol;
  CIX_CLOCK_PROTOCOL                 *ClockProtocol;
  CONST SKY1_USB_CONTROLLER_DESC     *Desc;
  UINTN                              Idx;
  UINT32                             StrapVal;

  gBS->CloseEvent (Event);

  ConfigParams  = NULL;
  ResetProtocol = NULL;
  ClockProtocol = NULL;

  Status = gBS->LocateProtocol (&gCixConfigParamsManageProtocolGuid, NULL, (VOID **)&ConfigParams);
  if (EFI_ERROR (Status) || (ConfigParams == NULL) || (ConfigParams->Data == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: config parameters invalid %r\n", __func__, Status));
    return;
  }

  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&ResetProtocol);
  if (EFI_ERROR (Status) || (ResetProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to get sky1 reset protocol (Status == %r)\n", __func__, Status));
    return;
  }

  Status = gBS->LocateProtocol (&gCixClockProtocolGuid, NULL, (VOID **)&ClockProtocol);
  if (EFI_ERROR (Status) || (ClockProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: failed to get sky1 clock protocol (Status == %r)\n", __func__, Status));
    return;
  }

  for (Idx = 0; Idx < ARRAY_SIZE (mUsbCPreInitResets); Idx++) {
    ResetProtocol->ResetAssert (mUsbCPreInitResets[Idx]);
  }

  Sky1UsbUpdateStrapReg (USBC_STRAP_CLEAR_MASK, USBC_STRAP_INIT_VAL);
  DEBUG ((DEBUG_INFO, "%a: clear status\n", __func__));

  for (Idx = 0; Idx < ARRAY_SIZE (mUsbCPorts); Idx++) {
    if ((mUsbCPorts[Idx].DataRoleOffset != 0U) &&
        (Sky1UsbConfigReadByte (ConfigParams->Data, mUsbCPorts[Idx].DataRoleOffset) != 0U))
    {
      continue;
    }

    if (Sky1UsbConfigReadByte (ConfigParams->Data, mUsbCPorts[Idx].EnableOffset) == 0U) {
      continue;
    }

    Desc = Sky1UsbGetControllerDesc (mUsbCPorts[Idx].CtrlIndex);
    if (Desc == NULL) {
      continue;
    }

    StrapVal = Sky1UsbUpdateStrapReg (mUsbCPorts[Idx].StrapClearMask, 0U);
    DEBUG ((DEBUG_INFO, "update usb mode stap = 0x%x\n", StrapVal));

    Status = RegisterNonDiscoverableMmioDevice (
               NonDiscoverableDeviceTypeXhci,
               NonDiscoverableDeviceDmaTypeCoherent,
               UsbCHostInitCallback,
               NULL,
               1,
               Desc->XhciBase,
               (UINTN)Desc->XhciSize
               );
    if (EFI_ERROR (Status)) {
      DEBUG ((
        DEBUG_ERROR,
        "Failed to register USB device 0x%llx, error 0x%r \n",
        Desc->XhciBase,
        Status
        ));
    } else {
      DEBUG ((DEBUG_INFO, "Enable %a \n", mUsbCPorts[Idx].Name));
    }
  }
}

EFI_STATUS
EFIAPI
InitializeUsbCHost (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_EVENT  EndOfDxeEvent;

  DEBUG ((DEBUG_INFO, "%a: entry\n", __func__));

  return gBS->CreateEventEx (
                EVT_NOTIFY_SIGNAL,
                TPL_CALLBACK,
                UsbEndOfDxeCallback,
                NULL,
                &gEfiEndOfDxeEventGroupGuid,
                &EndOfDxeEvent
                );
}
