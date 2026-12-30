/** @file
  Clean-room I2C HID Service UEFI Driver.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include "I2cHidServiceDriver.h"

//
// ComponentName / ComponentName2
//
STATIC EFI_UNICODE_STRING_TABLE  mI2cHidServiceDriverNameTable[] = {
  { "eng;en", L"Cix Hid Service Driver" },
  { NULL,     NULL                      }
};

STATIC
EFI_STATUS
EFIAPI
I2cHidServiceComponentNameGetDriverName (
  IN  EFI_COMPONENT_NAME2_PROTOCOL  *This,
  IN  CHAR8                         *Language,
  OUT CHAR16                        **DriverName
  )
{
  return LookupUnicodeString2 (
           Language,
           This->SupportedLanguages,
           mI2cHidServiceDriverNameTable,
           DriverName,
           (BOOLEAN)(This == &gI2cHidServiceComponentName2)
           );
}

STATIC
EFI_STATUS
EFIAPI
I2cHidServiceComponentNameGetControllerName (
  IN  EFI_COMPONENT_NAME2_PROTOCOL  *This,
  IN  EFI_HANDLE                    ControllerHandle,
  IN  EFI_HANDLE                    ChildHandle        OPTIONAL,
  IN  CHAR8                         *Language,
  OUT CHAR16                        **ControllerName
  )
{
  return EFI_UNSUPPORTED;
}

EFI_COMPONENT_NAME_PROTOCOL  gI2cHidServiceComponentName = {
  (EFI_COMPONENT_NAME_GET_DRIVER_NAME)I2cHidServiceComponentNameGetDriverName,
  (EFI_COMPONENT_NAME_GET_CONTROLLER_NAME)I2cHidServiceComponentNameGetControllerName,
  "eng"
};

EFI_COMPONENT_NAME2_PROTOCOL  gI2cHidServiceComponentName2 = {
  I2cHidServiceComponentNameGetDriverName,
  I2cHidServiceComponentNameGetControllerName,
  "en"
};

//
// Child device installation helper
//
STATIC
EFI_STATUS
InstallHidChildDevice (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN CIX_HID_SERVICE_BINDING      *HidService,
  IN HID_REPORT                   *Report
  )
{
  EFI_STATUS                Status;
  EFI_DEVICE_PATH_PROTOCOL  *ParentDp;
  ACPI_HID_DEVICE_PATH      *AcpiNode;
  EFI_DEVICE_PATH_PROTOCOL  *ChildDp;
  CIX_HID_DEVICE_PROTOCOL   *HidDev;

  if (HidService->HidDeviceCount >= MAX_HID_DEVICE_IN_BINDING) {
    DEBUG ((DEBUG_ERROR, "HID Device Binding Overflow\n"));
    return EFI_OUT_OF_RESOURCES;
  }

  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiDevicePathProtocolGuid,
                  (VOID **)&ParentDp,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_GET_PROTOCOL
                  );
  if (EFI_ERROR (Status)) {
    return EFI_UNSUPPORTED;
  }

  AcpiNode = AllocateZeroPool (sizeof (ACPI_HID_DEVICE_PATH));
  if (AcpiNode == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  AcpiNode->Header.Type    = ACPI_DEVICE_PATH;
  AcpiNode->Header.SubType = ACPI_DP;
  SetDevicePathNodeLength (&AcpiNode->Header, sizeof (ACPI_HID_DEVICE_PATH));
  AcpiNode->HID = ((UINT32)HidService->I2cHidPrivate.VendorId << 16) |
                  (UINT32)HidService->I2cHidPrivate.DeviceId;
  AcpiNode->UID = Report->ReportId;

  ChildDp = AppendDevicePathNode (ParentDp, &AcpiNode->Header);
  FreePool (AcpiNode);
  if (ChildDp == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  HidDev = AllocateZeroPool (sizeof (CIX_HID_DEVICE_PROTOCOL));
  if (HidDev == NULL) {
    FreePool (ChildDp);
    return EFI_OUT_OF_RESOURCES;
  }

  HidDev->HidDevType    = Report->HidDevType;
  HidDev->ReportId      = Report->ReportId;
  HidDev->HidDp         = ChildDp;
  HidDev->CixHidService = HidService;

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &HidDev->Handle,
                  &gCixHidDeviceProtocolGuid,
                  HidDev,
                  &gEfiDevicePathProtocolGuid,
                  HidDev->HidDp,
                  NULL
                  );
  DEBUG ((DEBUG_INFO, "InstallHidDevice Status = %r, ReportId = 0x%x\n", Status, Report->ReportId));
  if (EFI_ERROR (Status)) {
    FreePool (ChildDp);
    FreePool (HidDev);
    return Status;
  }

  HidService->HidDeviceCount++;
  gBS->ConnectController (HidDev->Handle, NULL, NULL, TRUE);
  return EFI_SUCCESS;
}

STATIC
VOID
CleanupHidServiceBinding (
  IN OUT CIX_HID_SERVICE_BINDING  *HidService
  )
{
  CIX_I2C_HID_PRIVATE  *HidIo;
  LIST_ENTRY           *Link;
  HANDLER_NOTIFY       *Notify;

  if (HidService == NULL) {
    return;
  }

  HidIo = &HidService->I2cHidPrivate;

  if (HidIo->TimerEvent != NULL) {
    gBS->SetTimer (HidIo->TimerEvent, TimerCancel, 0);
    gBS->CloseEvent (HidIo->TimerEvent);
    HidIo->TimerEvent = NULL;
  }

  while (!IsListEmpty (&HidIo->HandlerNotifyEnum.NotifyList)) {
    Link   = GetFirstNode (&HidIo->HandlerNotifyEnum.NotifyList);
    Notify = HID_HANDLER_NOTIFY_FROM_NOTIFY_ENTRY (Link);
    HidIo->HandlerNotifyEnum.DispatchNotify[Notify->ReportId] = NULL;
    RemoveEntryList (Link);
    FreePool (Notify);
  }

  ZeroMem (
    HidIo->HandlerNotifyEnum.DispatchNotify,
    sizeof (HidIo->HandlerNotifyEnum.DispatchNotify)
    );

  if (HidIo->I2cReadData != NULL) {
    FreePool (HidIo->I2cReadData);
    HidIo->I2cReadData = NULL;
  }

  if (HidIo->ReportDescriptor != NULL) {
    FreePool (HidIo->ReportDescriptor);
    HidIo->ReportDescriptor = NULL;
  }

  HidReportFreeResource (&HidService->HidReportList);
}

//
// EFI_DRIVER_BINDING_PROTOCOL implementation
//
STATIC
EFI_STATUS
EFIAPI
I2cHidServiceSupported (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  )
{
  EFI_STATUS                Status;
  EFI_DEVICE_PATH_PROTOCOL  *DevicePath;
  CIX_I2C_HOST_DEVICE_PATH  *HostDp;
  EFI_I2C_MASTER_PROTOCOL   *I2cMaster;

  Status = gBS->OpenProtocol (
                  Controller,
                  &gCixHidServiceProtocolGuid,
                  NULL,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_TEST_PROTOCOL
                  );
  if (!EFI_ERROR (Status)) {
    return EFI_ALREADY_STARTED;
  }

  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiDevicePathProtocolGuid,
                  (VOID **)&DevicePath,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_GET_PROTOCOL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  HostDp = (CIX_I2C_HOST_DEVICE_PATH *)DevicePath;
  if ((DevicePathType (DevicePath) != HARDWARE_DEVICE_PATH) ||
      (DevicePathSubType (DevicePath) != HW_VENDOR_DP) ||
      (HostDp->Connect != 1) ||
      !CompareGuid (&HostDp->DevicePath.Guid, &gCixI2cHidDevicePathGuid))
  {
    return EFI_UNSUPPORTED;
  }

  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiI2cMasterProtocolGuid,
                  (VOID **)&I2cMaster,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  gBS->CloseProtocol (
         Controller,
         &gEfiI2cMasterProtocolGuid,
         This->DriverBindingHandle,
         Controller
         );

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
I2cHidServiceStart (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  )
{
  EFI_STATUS               Status;
  EFI_I2C_MASTER_PROTOCOL  *I2cMaster;
  I2C_HID_DESCRIPTOR       HidDesc;
  CIX_HID_SERVICE_BINDING  *HidService;
  CIX_I2C_HID_PRIVATE      *HidIo;
  UINT8                    Sentinel[2];
  VOID                     *ReportDesc;
  UINTN                    ReportDescLen;
  LIST_ENTRY               *Link;
  HID_REPORT               *Report;
  BOOLEAN                  ServiceInstalled;

  ServiceInstalled = FALSE;
  HidService       = NULL;

  Status = gBS->OpenProtocol (
                  Controller,
                  &gCixHidServiceProtocolGuid,
                  NULL,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_TEST_PROTOCOL
                  );
  if (!EFI_ERROR (Status)) {
    return EFI_ALREADY_STARTED;
  }

  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiI2cMasterProtocolGuid,
                  (VOID **)&I2cMaster,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = I2cGetHidDescriptor (I2cMaster, &HidDesc);
  DEBUG ((DEBUG_INFO, "Get HID Descriptor Status = %r\n", Status));
  if (EFI_ERROR (Status)) {
    goto ErrorExit;
  }

  HidService = AllocateZeroPool (sizeof (CIX_HID_SERVICE_BINDING));
  if (HidService == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto ErrorExit;
  }

  HidIo                      = &HidService->I2cHidPrivate;
  HidIo->Signature           = I2C_HID_DEV_SIGNATURE;
  HidIo->VendorId            = HidDesc.wVendorId;
  HidIo->DeviceId            = HidDesc.wProductId;
  HidIo->I2cMaster           = I2cMaster;
  HidIo->GetReportDescriptor = I2cHidGetReportDescriptor;
  HidIo->SendingOutputReport = I2cHidSendingOutputReport;
  HidIo->RegisterCallback    = I2cHidRegisterCallback;
  HidIo->CancelCallback      = I2cHidCancelCallback;
  HidIo->StartRetrieveData   = I2cHidStartRetrieveData;
  HidIo->StopRetrieveData    = I2cHidStopRetrieveData;
  HidIo->GetInterruptStatus  = I2cHidGetInterruptStatus;
  CopyMem (&HidIo->HidDescriptor, &HidDesc, sizeof (I2C_HID_DESCRIPTOR));
  InitializeListHead (&HidIo->HandlerNotifyEnum.NotifyList);

  if (HidDesc.wMaxInputLength == 0) {
    Status = EFI_UNSUPPORTED;
    goto ErrorExit;
  }

  HidIo->I2cReadData = AllocateZeroPool (HidDesc.wMaxInputLength);
  if (HidIo->I2cReadData == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto ErrorExit;
  }

  Status = I2cHidSetPowerRequest (HidIo, HID_POWER_ON);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[I2C HID] Set Power %r\n", Status));
    goto ErrorExit;
  }

  Status = I2cHidSetResetRequest (HidIo);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[I2C HID] Set Reset %r\n", Status));
    goto ErrorExit;
  }

  Status = ReadDataFromDevice (HidIo, Sentinel, sizeof (Sentinel));
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[I2C HID] Read sentinel %r\n", Status));
    goto ErrorExit;
  }

  Status = gBS->CreateEvent (
                  EVT_TIMER | EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  I2cHidPollingHandler,
                  HidIo,
                  &HidIo->TimerEvent
                  );
  if (EFI_ERROR (Status)) {
    goto ErrorExit;
  }

  ReportDesc    = NULL;
  ReportDescLen = 0;
  Status        = HidIo->GetReportDescriptor (HidIo, &ReportDesc, &ReportDescLen);
  DEBUG ((DEBUG_INFO, "[HID]GetReportDescriptor (%r)\n", Status));
  if (EFI_ERROR (Status)) {
    goto ErrorExit;
  }

  Status = HidParseReportDescriptor (
             (UINT8 *)ReportDesc,
             ReportDescLen,
             &HidService->HidReportList
             );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Hid Parser Report Descriptor error\n"));
    goto ErrorExit;
  }

  CopyMem (
    HidIo->ReportNumbered,
    HidService->HidReportList.ReportNumbered,
    sizeof (HidIo->ReportNumbered)
    );

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Controller,
                  &gCixHidServiceProtocolGuid,
                  HidService,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    goto ErrorExit;
  }

  ServiceInstalled = TRUE;

  for (Link = GetFirstNode (&HidService->HidReportList.ReportList[INPUT_REPORT]);
       !IsNull (&HidService->HidReportList.ReportList[INPUT_REPORT], Link);
       Link = GetNextNode (&HidService->HidReportList.ReportList[INPUT_REPORT], Link))
  {
    Report = HID_REPORT_FROM_LIST_NODE (Link);
    if (Report->HidDevType == HID_DEV_TYPE_UNSUPPORTED) {
      continue;
    }

    InstallHidChildDevice (This, Controller, HidService, Report);
  }

  HidIo->StartRetrieveData (HidIo);
  return EFI_SUCCESS;

ErrorExit:
  if (ServiceInstalled) {
    gBS->UninstallMultipleProtocolInterfaces (
           Controller,
           &gCixHidServiceProtocolGuid,
           HidService,
           NULL
           );
  }

  if (HidService != NULL) {
    CleanupHidServiceBinding (HidService);
    FreePool (HidService);
  }

  gBS->CloseProtocol (
         Controller,
         &gEfiI2cMasterProtocolGuid,
         This->DriverBindingHandle,
         Controller
         );
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
I2cHidServiceStop (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN UINTN                        NumberOfChildren,
  IN EFI_HANDLE                   *ChildHandleBuffer
  )
{
  EFI_STATUS               Status;
  UINTN                    Index;
  CIX_HID_DEVICE_PROTOCOL  *HidDev;
  CIX_HID_SERVICE_BINDING  *HidService;

  if (NumberOfChildren > 0) {
    for (Index = 0; Index < NumberOfChildren; Index++) {
      Status = gBS->OpenProtocol (
                      ChildHandleBuffer[Index],
                      &gCixHidDeviceProtocolGuid,
                      (VOID **)&HidDev,
                      This->DriverBindingHandle,
                      Controller,
                      EFI_OPEN_PROTOCOL_GET_PROTOCOL
                      );
      if (EFI_ERROR (Status)) {
        return Status;
      }

      Status = gBS->UninstallMultipleProtocolInterfaces (
                      ChildHandleBuffer[Index],
                      &gCixHidDeviceProtocolGuid,
                      HidDev,
                      &gEfiDevicePathProtocolGuid,
                      HidDev->HidDp,
                      NULL
                      );
      if (EFI_ERROR (Status)) {
        return Status;
      }

      if ((HidDev->CixHidService != NULL) && (HidDev->CixHidService->HidDeviceCount > 0)) {
        HidDev->CixHidService->HidDeviceCount--;
      }

      if (HidDev->HidDp != NULL) {
        FreePool (HidDev->HidDp);
        HidDev->HidDp = NULL;
      }

      FreePool (HidDev);
    }

    return EFI_SUCCESS;
  }

  Status = gBS->OpenProtocol (
                  Controller,
                  &gCixHidServiceProtocolGuid,
                  (VOID **)&HidService,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_GET_PROTOCOL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  HidService->I2cHidPrivate.StopRetrieveData (&HidService->I2cHidPrivate);

  Status = gBS->UninstallProtocolInterface (
                  Controller,
                  &gCixHidServiceProtocolGuid,
                  HidService
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  CleanupHidServiceBinding (HidService);
  FreePool (HidService);

  gBS->CloseProtocol (
         Controller,
         &gEfiI2cMasterProtocolGuid,
         This->DriverBindingHandle,
         Controller
         );

  return EFI_SUCCESS;
}

EFI_DRIVER_BINDING_PROTOCOL  gI2cHidServiceDriverBinding = {
  I2cHidServiceSupported,
  I2cHidServiceStart,
  I2cHidServiceStop,
  0x10,
  NULL,
  NULL
};

EFI_STATUS
EFIAPI
I2cHidServiceDriverEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  return EfiLibInstallDriverBindingComponentName2 (
           ImageHandle,
           SystemTable,
           &gI2cHidServiceDriverBinding,
           ImageHandle,
           &gI2cHidServiceComponentName,
           &gI2cHidServiceComponentName2
           );
}
