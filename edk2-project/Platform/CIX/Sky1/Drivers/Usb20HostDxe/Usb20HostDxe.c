/** @file
  Open-source CIX Sky1 USB 2.0 Host DXE driver.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/DebugLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Library/Sky1UsbLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Protocol/ClockId.h>
#include <Protocol/ConfigParamsManageProtocol.h>
#include <Protocol/ResetId.h>

#define USB20_STRAP_CLEAR_MASK  0x000000FFU
#define USB20_STRAP_INIT_VAL    0x00000055U

typedef struct {
  UINT32       CtrlIndex;
  UINT16       EnableOffset;
  CONST CHAR8  *Name;
} USB20_PORT_ENTRY;

STATIC CONST UINT32 mUsb20PreInitResets[] = {
  0x3DU, 0x3EU, 0x3FU, 0x40U,
  0x53U, 0x54U, 0x55U, 0x56U,
  0x57U, 0x58U, 0x59U, 0x5AU,
};

STATIC CONST USB20_PORT_ENTRY mUsb20Ports[] = {
  { 2U, SKY1_USB_CFG_USB20_EN_OFFSET (0), "Usb2.0 Control0" },
  { 9U, SKY1_USB_CFG_USB20_EN_OFFSET (1), "Usb2.0 Control1" },
  { 8U, SKY1_USB_CFG_USB20_EN_OFFSET (2), "Usb2.0 Control2" },
  { 7U, SKY1_USB_CFG_USB20_EN_OFFSET (3), "Usb2.0 Control3" },
};

STATIC
EFI_STATUS
EFIAPI
Usb20HostInitCallback (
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

  return Sky1UsbTypeAPhyInit (Index);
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

  for (Idx = 0; Idx < ARRAY_SIZE (mUsb20PreInitResets); Idx++) {
    ResetProtocol->ResetAssert (mUsb20PreInitResets[Idx]);
  }

  Sky1UsbUpdateStrapReg (USB20_STRAP_CLEAR_MASK, USB20_STRAP_INIT_VAL);
  DEBUG ((DEBUG_INFO, "%a: clear status\n", __func__));

  for (Idx = 0; Idx < ARRAY_SIZE (mUsb20Ports); Idx++) {
    if (Sky1UsbConfigReadByte (ConfigParams->Data, mUsb20Ports[Idx].EnableOffset) == 0U) {
      continue;
    }

    Desc = Sky1UsbGetControllerDesc (mUsb20Ports[Idx].CtrlIndex);
    if (Desc == NULL) {
      continue;
    }

    Status = RegisterNonDiscoverableMmioDevice (
               NonDiscoverableDeviceTypeXhci,
               NonDiscoverableDeviceDmaTypeCoherent,
               Usb20HostInitCallback,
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
      DEBUG ((DEBUG_INFO, "Enable %a \n", mUsb20Ports[Idx].Name));
    }
  }
}

EFI_STATUS
EFIAPI
InitializeUsb20Host (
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
