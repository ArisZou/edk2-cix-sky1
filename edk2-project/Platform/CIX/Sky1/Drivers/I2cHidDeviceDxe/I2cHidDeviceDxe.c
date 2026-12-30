/** @file
  Clean-room I2C HID Device Proxy DXE Driver.

  Installs a dedicated EFI_I2C_MASTER_PROTOCOL + CIX_I2C_HOST_DEVICE_PATH
  proxy handle for the platform I2C HID bus and forwards transactions to the
  underlying physical I2cDxe controller matching PcdHidI2cBus.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/I2cLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/I2cDevicePath.h>
#include <Protocol/I2cHidDeviceProtocol.h>
#include <Protocol/I2cMaster.h>

#define I2C_HID_DESCRIPTOR_REGISTER  0x0001

STATIC_ASSERT (
  sizeof (I2C_BUS_PRIVATE) == 0x4a,
  "I2C_BUS_PRIVATE packed size must match I2cHidServiceDriver ABI (0x4a bytes)"
  );

STATIC_ASSERT (
  OFFSET_OF (I2C_BUS_PRIVATE, I2cMaster) == 0x2a,
  "I2C_BUS_PRIVATE.I2cMaster offset must match I2cHidServiceDriver ABI (0x2a)"
  );

STATIC_ASSERT (
  sizeof (CIX_I2C_HOST_DEVICE_PATH) == 41,
  "CIX_I2C_HOST_DEVICE_PATH packed size must be 41 bytes"
  );

STATIC_ASSERT (
  OFFSET_OF (I2C_DEVICE_PATH, Bus) == 28,
  "I2C_DEVICE_PATH.Bus offset must be 28"
  );

STATIC_ASSERT (
  OFFSET_OF (I2C_DEVICE_PATH, End) == 29,
  "I2C_DEVICE_PATH vendor node length must be 29"
  );

STATIC CONST EFI_GUID  mI2cHidDeviceGuid = {
  0x4eb901ee, 0x45d5, 0x4921, { 0xb2, 0x8d, 0x15, 0x90, 0x88, 0x9a, 0x9f, 0x7a }
};

STATIC CONST EFI_I2C_CONTROLLER_CAPABILITIES  mI2cControllerCapabilities = {
  sizeof (EFI_I2C_CONTROLLER_CAPABILITIES),
  MAX_UINT32,
  MAX_UINT32,
  MAX_UINT32
};

STATIC CONST CIX_I2C_HOST_DEVICE_PATH  mI2cHostDevicePathTemplate = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      {
        (UINT8)(OFFSET_OF (CIX_I2C_HOST_DEVICE_PATH, End)),
        (UINT8)(OFFSET_OF (CIX_I2C_HOST_DEVICE_PATH, End) >> 8)
      }
    },
    CIX_I2C_HID_DEVICE_PATH_GUID
  },
  0,
  { 0, 0, 0, { 0, 0, 0, 0, 0, 0, 0, 0 } },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    {
      (UINT8)(sizeof (EFI_DEVICE_PATH_PROTOCOL)),
      (UINT8)(sizeof (EFI_DEVICE_PATH_PROTOCOL) >> 8)
    }
  }
};

/**
  Locate the physical I2cDxe EFI_I2C_MASTER_PROTOCOL instance matching
  PcdHidI2cBus, excluding our own proxy handle.

  @param[in]  SelfHandle     Handle of this proxy driver instance.
  @param[out] RealI2cMaster  Matched physical EFI_I2C_MASTER_PROTOCOL pointer.

  @retval EFI_SUCCESS        Matching physical I2C master found.
  @retval EFI_NOT_FOUND      No physical I2cDxe handle matched PcdHidI2cBus.
  @retval Other              Error returned by LocateHandleBuffer/HandleProtocol.

**/
STATIC
EFI_STATUS
FindPhysicalI2cMaster (
  IN  EFI_HANDLE               SelfHandle,
  OUT EFI_I2C_MASTER_PROTOCOL  **RealI2cMaster
  )
{
  EFI_STATUS                Status;
  EFI_HANDLE                *Handles;
  UINTN                     HandleCount;
  UINTN                     Index;
  EFI_DEVICE_PATH_PROTOCOL  *DevicePath;
  I2C_DEVICE_PATH           *I2cDp;
  UINT8                     TargetBus;

  if (RealI2cMaster == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  *RealI2cMaster = NULL;
  Handles        = NULL;
  HandleCount    = 0;

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiI2cMasterProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "gEfiI2cMasterProtocolGuid not found yet, status: %r\n", Status));
    return Status;
  }

  TargetBus = PcdGet8 (PcdHidI2cBus);
  Status    = EFI_NOT_FOUND;

  for (Index = 0; Index < HandleCount; Index++) {
    if (Handles[Index] == SelfHandle) {
      continue;
    }

    DevicePath = NULL;
    if (EFI_ERROR (
          gBS->HandleProtocol (
                 Handles[Index],
                 &gEfiDevicePathProtocolGuid,
                 (VOID **)&DevicePath
                 )
          ) ||
        (DevicePath == NULL))
    {
      continue;
    }

    if ((DevicePathType (DevicePath) != HARDWARE_DEVICE_PATH) ||
        (DevicePathSubType (DevicePath) != HW_VENDOR_DP) ||
        (DevicePathNodeLength (DevicePath) != OFFSET_OF (I2C_DEVICE_PATH, End)))
    {
      continue;
    }

    I2cDp = (I2C_DEVICE_PATH *)DevicePath;
    if (!CompareGuid (&I2cDp->Vendor.Guid, &gCixI2cDevicePathGuid) ||
        (I2cDp->Bus != TargetBus))
    {
      continue;
    }

    Status = gBS->HandleProtocol (
                    Handles[Index],
                    &gEfiI2cMasterProtocolGuid,
                    (VOID **)RealI2cMaster
                    );
    break;
  }

  if (Handles != NULL) {
    FreePool (Handles);
  }

  return Status;
}

/**
  Forward SetBusFrequency to the underlying physical I2cDxe master.

  @param[in]     This           Pointer to the proxy EFI_I2C_MASTER_PROTOCOL.
  @param[in,out] BusClockHertz  Requested/configured bus frequency in Hertz.

  @retval EFI_SUCCESS           Frequency updated.
  @retval EFI_INVALID_PARAMETER This is NULL or has an invalid signature.
  @retval EFI_OUT_OF_RESOURCES  Proxy I2C MMIO base is not configured.
  @retval EFI_NOT_FOUND         Matching physical I2cDxe master not found.

**/
STATIC
EFI_STATUS
EFIAPI
I2cHidSetBusFrequency (
  IN CONST EFI_I2C_MASTER_PROTOCOL  *This,
  IN OUT UINTN                      *BusClockHertz
  )
{
  EFI_STATUS               Status;
  I2C_BUS_PRIVATE          *Private;
  EFI_I2C_MASTER_PROTOCOL  *RealI2cMaster;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Private = I2C_BUS_PRIVATE_FROM_THIS (This);
  if (Private->Signature != I2C_BUS_PRIVATE_SIGNATURE) {
    return EFI_INVALID_PARAMETER;
  }

  if ((Private->I2cBase == 0) || (Private->I2cBase == MAX_UINT32)) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = FindPhysicalI2cMaster (Private->Handle, &RealI2cMaster);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return RealI2cMaster->SetBusFrequency (RealI2cMaster, BusClockHertz);
}

/**
  Reset the proxy I2C master (no-op matching stock behavior).

  @param[in] This               Pointer to the proxy EFI_I2C_MASTER_PROTOCOL.

  @retval EFI_SUCCESS           Proxy I2C MMIO base is valid.
  @retval EFI_INVALID_PARAMETER This is NULL or has an invalid signature.
  @retval EFI_OUT_OF_RESOURCES  Proxy I2C MMIO base is not configured.

**/
STATIC
EFI_STATUS
EFIAPI
I2cHidReset (
  IN CONST EFI_I2C_MASTER_PROTOCOL  *This
  )
{
  I2C_BUS_PRIVATE  *Private;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Private = I2C_BUS_PRIVATE_FROM_THIS (This);
  if (Private->Signature != I2C_BUS_PRIVATE_SIGNATURE) {
    return EFI_INVALID_PARAMETER;
  }

  if ((Private->I2cBase == 0) || (Private->I2cBase == MAX_UINT32)) {
    return EFI_OUT_OF_RESOURCES;
  }

  return EFI_SUCCESS;
}

/**
  Forward StartRequest verbatim to the underlying physical I2cDxe master.

  @param[in]  This              Pointer to the proxy EFI_I2C_MASTER_PROTOCOL.
  @param[in]  SlaveAddress      7-bit or 10-bit I2C slave address.
  @param[in]  RequestPacket     I2C transaction packet.
  @param[in]  Event             Optional completion event.
  @param[out] I2cStatus         Optional transfer status output.

  @retval EFI_SUCCESS           Transaction completed.
  @retval EFI_INVALID_PARAMETER This is NULL or has an invalid signature.
  @retval EFI_OUT_OF_RESOURCES  Proxy I2C MMIO base is not configured.
  @retval EFI_NOT_FOUND         Matching physical I2cDxe master not found.

**/
STATIC
EFI_STATUS
EFIAPI
I2cHidStartRequest (
  IN  CONST EFI_I2C_MASTER_PROTOCOL  *This,
  IN  UINTN                          SlaveAddress,
  IN  EFI_I2C_REQUEST_PACKET         *RequestPacket,
  IN  EFI_EVENT                      Event      OPTIONAL,
  OUT EFI_STATUS                     *I2cStatus OPTIONAL
  )
{
  EFI_STATUS               Status;
  I2C_BUS_PRIVATE          *Private;
  EFI_I2C_MASTER_PROTOCOL  *RealI2cMaster;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Private = I2C_BUS_PRIVATE_FROM_THIS (This);
  if (Private->Signature != I2C_BUS_PRIVATE_SIGNATURE) {
    return EFI_INVALID_PARAMETER;
  }

  if ((Private->I2cBase == 0) || (Private->I2cBase == MAX_UINT32)) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = FindPhysicalI2cMaster (Private->Handle, &RealI2cMaster);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return RealI2cMaster->StartRequest (
                          RealI2cMaster,
                          SlaveAddress,
                          RequestPacket,
                          Event,
                          I2cStatus
                          );
}

/**
  EndOfDxe callback: enable connection on our CIX_I2C_HOST_DEVICE_PATH and
  connect I2cHidServiceDriver / I2cHidKeyboard recursively.

  @param[in] Event    The EndOfDxe notification event.
  @param[in] Context  Unused.

**/
STATIC
VOID
EFIAPI
I2cHidEndOfDxeNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS                Status;
  EFI_HANDLE                *Handles;
  UINTN                     HandleCount;
  UINTN                     Index;
  EFI_DEVICE_PATH_PROTOCOL  *DevicePath;
  CIX_I2C_HOST_DEVICE_PATH  *HostDp;

  if (Event != NULL) {
    gBS->CloseEvent (Event);
  }

  Handles     = NULL;
  HandleCount = 0;

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiI2cMasterProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    goto Exit;
  }

  for (Index = 0; Index < HandleCount; Index++) {
    DevicePath = NULL;
    if (EFI_ERROR (
          gBS->HandleProtocol (
                 Handles[Index],
                 &gEfiDevicePathProtocolGuid,
                 (VOID **)&DevicePath
                 )
          ) ||
        (DevicePath == NULL))
    {
      continue;
    }

    if ((DevicePathType (DevicePath) != HARDWARE_DEVICE_PATH) ||
        (DevicePathSubType (DevicePath) != HW_VENDOR_DP) ||
        (DevicePathNodeLength (DevicePath) != OFFSET_OF (CIX_I2C_HOST_DEVICE_PATH, End)))
    {
      continue;
    }

    HostDp = (CIX_I2C_HOST_DEVICE_PATH *)DevicePath;
    if (!CompareGuid (&HostDp->DevicePath.Guid, &gCixI2cHidDevicePathGuid)) {
      continue;
    }

    HostDp->Connect = 1;
    DEBUG ((DEBUG_INFO, "ConnectController HID Host Controller\n"));
    gBS->ConnectController (Handles[Index], NULL, NULL, TRUE);
  }

Exit:
  if (Handles != NULL) {
    FreePool (Handles);
  }
}

/**
  Entry point for I2cHidDeviceDxe.

  @param[in] ImageHandle  The firmware allocated handle for the EFI image.
  @param[in] SystemTable  A pointer to the EFI System Table.

  @retval EFI_SUCCESS           Proxy handle and EndOfDxe event installed.
  @retval EFI_DEVICE_ERROR      Configured PcdHidI2cBus has no valid MMIO base.
  @retval EFI_OUT_OF_RESOURCES  Memory allocation failed.
  @retval Other                 Protocol installation or event creation failed.

**/
EFI_STATUS
EFIAPI
I2cHidDeviceDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                Status;
  UINT8                     Bus;
  UINTN                     MmioBase;
  I2C_BUS_PRIVATE           *Private;
  CIX_I2C_HOST_DEVICE_PATH  *HostDp;
  EFI_EVENT                 EndOfDxeEvent;

  Bus      = PcdGet8 (PcdHidI2cBus);
  MmioBase = I2cGetMemBase (Bus);
  if ((MmioBase == 0) || (MmioBase == (UINTN)-1) || (MmioBase > MAX_UINT32)) {
    DEBUG ((DEBUG_ERROR, "%a: Invalid I2C bus %u MMIO base 0x%lx\n", __func__, Bus, (UINT64)MmioBase));
    return EFI_DEVICE_ERROR;
  }

  Private = AllocateZeroPool (sizeof (I2C_BUS_PRIVATE));
  if (Private == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  HostDp = AllocateZeroPool (sizeof (CIX_I2C_HOST_DEVICE_PATH));
  if (HostDp == NULL) {
    FreePool (Private);
    return EFI_OUT_OF_RESOURCES;
  }

  Private->Signature                           = I2C_BUS_PRIVATE_SIGNATURE;
  Private->Version                             = I2C_MASTER_VERSION;
  Private->Handle                              = NULL;
  Private->I2cBase                             = (UINT32)MmioBase;
  Private->HidAddress                          = I2C_HID_DESCRIPTOR_REGISTER;
  CopyGuid (&Private->Guid, &mI2cHidDeviceGuid);
  Private->InterruptPin                        = (UINT16)PcdGet8 (PcdHidI2cIrqPin);
  Private->I2cMaster.SetBusFrequency           = I2cHidSetBusFrequency;
  Private->I2cMaster.Reset                     = I2cHidReset;
  Private->I2cMaster.StartRequest              = I2cHidStartRequest;
  Private->I2cMaster.I2cControllerCapabilities = &mI2cControllerCapabilities;

  CopyMem (HostDp, &mI2cHostDevicePathTemplate, sizeof (CIX_I2C_HOST_DEVICE_PATH));
  CopyGuid (&HostDp->DeviceGuid, &Private->Guid);

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Private->Handle,
                  &gEfiI2cMasterProtocolGuid,
                  &Private->I2cMaster,
                  &gEfiDevicePathProtocolGuid,
                  HostDp,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Failed to install I2C HID proxy protocols: %r\n", __func__, Status));
    FreePool (HostDp);
    FreePool (Private);
    return Status;
  }

  EndOfDxeEvent = NULL;
  Status        = gBS->CreateEventEx (
                         EVT_NOTIFY_SIGNAL,
                         TPL_CALLBACK,
                         I2cHidEndOfDxeNotify,
                         NULL,
                         &gEfiEndOfDxeEventGroupGuid,
                         &EndOfDxeEvent
                         );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: Failed to create EndOfDxe event: %r\n", __func__, Status));
    gBS->UninstallMultipleProtocolInterfaces (
           Private->Handle,
           &gEfiI2cMasterProtocolGuid,
           &Private->I2cMaster,
           &gEfiDevicePathProtocolGuid,
           HostDp,
           NULL
           );
    FreePool (HostDp);
    FreePool (Private);
    return Status;
  }

  return EFI_SUCCESS;
}
