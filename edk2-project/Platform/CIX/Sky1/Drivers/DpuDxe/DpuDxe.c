/** @file
  DPU Driver for CIX Sky1.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/DisplayLib.h>
#include <Protocol/CrtcProtocol.h>
#include <Protocol/ConnectorProtocol.h>
#include <Protocol/EdidDiscovered.h>
#include <Protocol/EdidActive.h>

STATIC
EFI_STATUS
EdidInstallProtocol (
  IN UINT8  *EdidData
  )
{
  EFI_EDID_DISCOVERED_PROTOCOL  *EdidDiscovered;
  EFI_EDID_ACTIVE_PROTOCOL      *EdidActive;
  EFI_HANDLE                    Handle;
  EFI_STATUS                    Status;

  if (EdidData == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Handle = NULL;
  EdidDiscovered = (EFI_EDID_DISCOVERED_PROTOCOL *)AllocatePool (0x90);
  if (EdidDiscovered == NULL) {
    DEBUG ((DEBUG_ERROR, "AllocatePool Error!\n[Fun]:%a\n[Line]:%d\n", __func__, __LINE__));
    return EFI_OUT_OF_RESOURCES;
  }

  EdidActive = (EFI_EDID_ACTIVE_PROTOCOL *)AllocatePool (0x90);
  if (EdidActive == NULL) {
    FreePool (EdidDiscovered);
    DEBUG ((DEBUG_ERROR, "AllocatePool Error!\n[Fun]:%a\n[Line]:%d\n", __func__, __LINE__));
    return EFI_OUT_OF_RESOURCES;
  }

  EdidDiscovered->SizeOfEdid = 0x80;
  EdidDiscovered->Edid       = (UINT8 *)(EdidDiscovered + 1);
  EdidActive->SizeOfEdid     = 0x80;
  EdidActive->Edid           = (UINT8 *)(EdidActive + 1);

  CopyMem (EdidDiscovered->Edid, EdidData, 0x80);
  CopyMem (EdidActive->Edid, EdidData, 0x80);

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiEdidDiscoveredProtocolGuid,
                  EdidDiscovered,
                  &gEfiEdidActiveProtocolGuid,
                  EdidActive,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    FreePool (EdidDiscovered);
    FreePool (EdidActive);
    DEBUG ((DEBUG_ERROR, "Edid discovered protocol can not install!\n[Fun]:%a\n[Line]:%d\n", __func__, __LINE__));
    return Status;
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
DpuCrtcPreinit (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DpuCrtcInit (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DpuCrtcDeinit (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DpuCrtcSetPlane (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DpuCrtcPrepare (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DpuCrtcEnable (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DpuCrtcDisable (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DpuCrtcUnprepare (
  IN     CIX_CRTC_PROTOCOL  *This,
  IN OUT DISPLAY_STATE      *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC CIX_CRTC_PROTOCOL mCixCrtcProtocol = {
  NULL,
  DpuCrtcPreinit,
  DpuCrtcInit,
  DpuCrtcDeinit,
  DpuCrtcSetPlane,
  DpuCrtcPrepare,
  DpuCrtcEnable,
  DpuCrtcDisable,
  DpuCrtcUnprepare,
  { 0 },
  { { 0 } },
  FALSE,
  FALSE,
  FALSE
};

STATIC
EFI_STATUS
EFIAPI
EdpConnectorPreinit (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
EdpConnectorInit (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
EdpConnectorDeinit (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
EdpConnectorDetect (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return (EFI_STATUS)1;
}

STATIC
EFI_STATUS
EFIAPI
EdpConnectorGetTiming (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
EdpConnectorGetEdid (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  if (DisplayState != NULL) {
    return EdidInstallProtocol (DisplayState->ConnState.Edid);
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
EdpConnectorPrepare (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
EdpConnectorEnable (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
EdpConnectorDisable (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
EdpConnectorUnprepare (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC CIX_CONNECTOR_PROTOCOL mEdpConnectorProtocol = {
  NULL,
  EdpConnectorPreinit,
  EdpConnectorInit,
  EdpConnectorDeinit,
  EdpConnectorDetect,
  EdpConnectorGetTiming,
  EdpConnectorGetEdid,
  EdpConnectorPrepare,
  EdpConnectorEnable,
  EdpConnectorDisable,
  EdpConnectorUnprepare
};

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorPreinit (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorInit (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorDeinit (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorDetect (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return (EFI_STATUS)1;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorGetTiming (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorGetEdid (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  if (DisplayState != NULL) {
    return EdidInstallProtocol (DisplayState->ConnState.Edid);
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorPrepare (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorEnable (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorDisable (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
UsbDpConnectorUnprepare (
  IN     CIX_CONNECTOR_PROTOCOL  *This,
  IN OUT DISPLAY_STATE           *DisplayState
  )
{
  return EFI_SUCCESS;
}

STATIC CIX_CONNECTOR_PROTOCOL mUsbDpConnectorProtocol = {
  NULL,
  UsbDpConnectorPreinit,
  UsbDpConnectorInit,
  UsbDpConnectorDeinit,
  UsbDpConnectorDetect,
  UsbDpConnectorGetTiming,
  UsbDpConnectorGetEdid,
  UsbDpConnectorPrepare,
  UsbDpConnectorEnable,
  UsbDpConnectorDisable,
  UsbDpConnectorUnprepare
};

EFI_STATUS
EFIAPI
DpuDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  Handle;

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gCixCrtcProtocolGuid,
                  &mCixCrtcProtocol,
                  NULL
                  );
  ASSERT_EFI_ERROR (Status);

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gCixConnectorProtocolGuid,
                  &mEdpConnectorProtocol,
                  NULL
                  );
  ASSERT_EFI_ERROR (Status);

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gCixConnectorProtocolGuid,
                  &mUsbDpConnectorProtocol,
                  NULL
                  );
  ASSERT_EFI_ERROR (Status);

  return EFI_SUCCESS;
}
