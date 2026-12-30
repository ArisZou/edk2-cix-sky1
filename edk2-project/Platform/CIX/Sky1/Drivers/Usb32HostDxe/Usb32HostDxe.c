/** @file
  Open-source CIX Sky1 USB 3.2 Host DXE driver.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/NonDiscoverableDeviceRegistrationLib.h>
#include <Library/Sky1UsbLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Protocol/ClockId.h>
#include <Protocol/ConfigParamsManageProtocol.h>
#include <Protocol/ResetId.h>

#define USB32_STRAP_CLEAR_MASK        0x00000F00U
#define USB32_STRAP_INIT_VAL          0x00000500U
#define USB32_DRD_HOST_MODE_VAL       0x00003000U

//
// Verified byte offsets inside CONFIG_PARAMS_DATA_BLOCK for PHY overrides
//
#define USB_CFG_PHY_RESET_OFFSET      0x014CU
#define USB_CFG_PHY_RESET_COUNT       10U
#define USB_CFG_USB20_PHY_OFFSET      0x0174U
#define USB_CFG_USB32_PHY_OFFSET      0x257CU
#define USB_CFG_PHY_OVERRIDE_COUNT    0x400U
#define USB_CFG_PHY_OVERRIDE_STRIDE   9U
#define USB_PHY_TYPE_USB20            1U
#define USB_PHY_TYPE_USB32            2U

typedef struct {
  UINT32       CtrlIndex;
  UINT16       EnableOffset;
  UINT16       DataRoleOffset;
  CONST CHAR8  *Name;
} USB32_PORT_ENTRY;

STATIC CONST UINT32 mUsb32PreInitResets[] = {
  0x43U, 0x44U, 0x3BU, 0x3CU,
  0x49U, 0x4AU, 0x4FU, 0x50U,
};

STATIC CONST USB32_PORT_ENTRY mUsb32Ports[] = {
  {
    5U,
    SKY1_USB_CFG_USB32_DRD_EN_OFFSET (0),
    SKY1_USB_CFG_USB32_DRD_ROLE_OFFSET (0),
    "Usb3.0 drd Control0",
  },
  {
    6U,
    SKY1_USB_CFG_USB32_DRD_EN_OFFSET (1),
    SKY1_USB_CFG_USB32_DRD_ROLE_OFFSET (1),
    "Usb3.0 drd Control1",
  },
};

STATIC
UINT32
ReadUnalignedLe32 (
  IN CONST UINT8  *Ptr
  )
{
  return ((UINT32)Ptr[0]) |
         ((UINT32)Ptr[1] << 8) |
         ((UINT32)Ptr[2] << 16) |
         ((UINT32)Ptr[3] << 24);
}

STATIC
VOID
ApplyPhyRegOverrides (
  IN CONST UINT8  *TableBase,
  IN UINT8        ExpectedType
  )
{
  UINTN        Idx;
  CONST UINT8  *Entry;
  UINT32       Addr;
  UINT32       Value;

  for (Idx = 0; Idx < USB_CFG_PHY_OVERRIDE_COUNT; Idx++) {
    Entry = TableBase + (Idx * USB_CFG_PHY_OVERRIDE_STRIDE);
    if (Entry[0] != ExpectedType) {
      continue;
    }

    Addr  = ReadUnalignedLe32 (Entry + 1);
    Value = ReadUnalignedLe32 (Entry + 5);
    if (Addr != 0U) {
      MmioWrite32 ((UINTN)Addr, Value);
    }
  }
}

STATIC
VOID
UsbTypeAPhyOverride (
  VOID
  )
{
  EFI_STATUS                         Status;
  CIX_CONFIG_PARAMS_MANAGE_PROTOCOL  *ConfigParams;
  CIX_RESET_PROTOCOL                 *ResetProtocol;
  CONST UINT8                        *RawCfg;
  UINTN                              Idx;
  UINT32                             ResetId;

  ConfigParams  = NULL;
  ResetProtocol = NULL;

  Status = gBS->LocateProtocol (&gCixConfigParamsManageProtocolGuid, NULL, (VOID **)&ConfigParams);
  if (EFI_ERROR (Status) || (ConfigParams == NULL) || (ConfigParams->Data == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: config parameters invalid %r\n", __func__, Status));
    return;
  }

  Status = gBS->LocateProtocol (&gCixResetProtocolGuid, NULL, (VOID **)&ResetProtocol);
  if (EFI_ERROR (Status) || (ResetProtocol == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: locate gCixResetProtocolGuid failed, status %r\n", __func__, Status));
    return;
  }

  RawCfg = (CONST UINT8 *)ConfigParams->Data;

  for (Idx = 0; Idx < USB_CFG_PHY_RESET_COUNT; Idx++) {
    ResetId = ReadUnalignedLe32 (RawCfg + USB_CFG_PHY_RESET_OFFSET + (Idx * sizeof (UINT32)));
    if (ResetId != 0U) {
      ResetProtocol->ResetDeassert (ResetId);
    }
  }

  ApplyPhyRegOverrides (RawCfg + USB_CFG_USB32_PHY_OFFSET, USB_PHY_TYPE_USB32);
  ApplyPhyRegOverrides (RawCfg + USB_CFG_USB20_PHY_OFFSET, USB_PHY_TYPE_USB20);
}

STATIC
EFI_STATUS
EFIAPI
Usb32HostInitCallback (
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

  Sky1UsbDrdSetMode (Index, USB32_DRD_HOST_MODE_VAL);
  Status = Sky1UsbTypeAPhyInit (Index);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  UsbTypeAPhyOverride ();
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

  for (Idx = 0; Idx < ARRAY_SIZE (mUsb32PreInitResets); Idx++) {
    ResetProtocol->ResetAssert (mUsb32PreInitResets[Idx]);
  }

  Sky1UsbUpdateStrapReg (USB32_STRAP_CLEAR_MASK, USB32_STRAP_INIT_VAL);
  DEBUG ((DEBUG_INFO, "%a: clear status\n", __func__));

  for (Idx = 0; Idx < ARRAY_SIZE (mUsb32Ports); Idx++) {
    if (Sky1UsbConfigReadByte (ConfigParams->Data, mUsb32Ports[Idx].DataRoleOffset) != 0U) {
      continue;
    }

    if (Sky1UsbConfigReadByte (ConfigParams->Data, mUsb32Ports[Idx].EnableOffset) == 0U) {
      continue;
    }

    Desc = Sky1UsbGetControllerDesc (mUsb32Ports[Idx].CtrlIndex);
    if (Desc == NULL) {
      continue;
    }

    Status = RegisterNonDiscoverableMmioDevice (
               NonDiscoverableDeviceTypeXhci,
               NonDiscoverableDeviceDmaTypeCoherent,
               Usb32HostInitCallback,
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
      DEBUG ((DEBUG_INFO, "Enable %a \n", mUsb32Ports[Idx].Name));
    }
  }
}

EFI_STATUS
EFIAPI
InitializeUsb32Host (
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
