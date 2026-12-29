/** @file
  DriverBinding, ComponentName, Interrupt Handlers, ExitBootServices, and
  Entry Point for CIX Sky1 GMAC SNP DXE Driver.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved
  Copyright (c) 2023, CIX, Ltd. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "GmacSnpDxe.h"

STATIC EFI_HARDWARE_INTERRUPT_PROTOCOL  *gInterrupt = NULL;

STATIC CONST MAC_ADDR_DEVICE_PATH  mMacAddrDevicePathTemplate = {
  {
    MESSAGING_DEVICE_PATH,
    MSG_MAC_ADDR_DP,
    {
      (UINT8)(sizeof (MAC_ADDR_DEVICE_PATH)),
      (UINT8)(sizeof (MAC_ADDR_DEVICE_PATH) >> 8)
    }
  },
  { { 0 } },
  0
};

/* --------------------------------------------------------------------------
 * Component Name / Component Name 2 Protocols
 * -------------------------------------------------------------------------- */

STATIC EFI_UNICODE_STRING_TABLE  mDriverNameTable[] = {
  { "eng;en", L"SNP GMAC Driver" },
  { NULL,     NULL               }
};

STATIC
EFI_STATUS
EFIAPI
GmacComponentNameGetDriverName (
  IN  EFI_COMPONENT_NAME_PROTOCOL  *This,
  IN  CHAR8                        *Language,
  OUT CHAR16                       **DriverName
  );

STATIC
EFI_STATUS
EFIAPI
GmacComponentNameGetControllerName (
  IN  EFI_COMPONENT_NAME_PROTOCOL  *This,
  IN  EFI_HANDLE                   ControllerHandle,
  IN  EFI_HANDLE                   ChildHandle OPTIONAL,
  IN  CHAR8                        *Language,
  OUT CHAR16                       **ControllerName
  );

GLOBAL_REMOVE_IF_UNREFERENCED
EFI_COMPONENT_NAME_PROTOCOL  gGmacSnpDxeComponentName = {
  GmacComponentNameGetDriverName,
  GmacComponentNameGetControllerName,
  "eng"
};

GLOBAL_REMOVE_IF_UNREFERENCED
EFI_COMPONENT_NAME2_PROTOCOL  gGmacSnpDxeComponentName2 = {
  (EFI_COMPONENT_NAME2_GET_DRIVER_NAME)GmacComponentNameGetDriverName,
  (EFI_COMPONENT_NAME2_GET_CONTROLLER_NAME)GmacComponentNameGetControllerName,
  "en"
};

STATIC
EFI_STATUS
EFIAPI
GmacComponentNameGetDriverName (
  IN  EFI_COMPONENT_NAME_PROTOCOL  *This,
  IN  CHAR8                        *Language,
  OUT CHAR16                       **DriverName
  )
{
  return LookupUnicodeString2 (
           Language,
           This->SupportedLanguages,
           mDriverNameTable,
           DriverName,
           (BOOLEAN)(This == &gGmacSnpDxeComponentName)
           );
}

STATIC
EFI_STATUS
EFIAPI
GmacComponentNameGetControllerName (
  IN  EFI_COMPONENT_NAME_PROTOCOL  *This,
  IN  EFI_HANDLE                   ControllerHandle,
  IN  EFI_HANDLE                   ChildHandle OPTIONAL,
  IN  CHAR8                        *Language,
  OUT CHAR16                       **ControllerName
  )
{
  return EFI_UNSUPPORTED;
}

/* --------------------------------------------------------------------------
 * Hardware Interrupt Handlers (GMAC0 Q0..Q7, GMAC1 Q0..Q7)
 * -------------------------------------------------------------------------- */

STATIC
VOID
EFIAPI
Gmac0InterruptHandler (
  IN HARDWARE_INTERRUPT_SOURCE  Source,
  IN EFI_SYSTEM_CONTEXT         SystemContext
  )
{
  UINT32  QueueIdx;
  UINTN   IsrAddr;
  UINT32  IsrVal;

  DEBUG ((DEBUG_NET, "GMAC0 interrupt received on IRQ %d\n", (INT32)Source));

  if ((Source >= GMAC_GMAC0_INTR_Q0_INTERRUPT_ID) &&
      (Source <= GMAC_GMAC0_INTR_Q7_INTERRUPT_ID))
  {
    QueueIdx = (UINT32)(Source - GMAC_GMAC0_INTR_Q0_INTERRUPT_ID);
    IsrAddr  = (QueueIdx == 0) ? (ETH0_BASE + GEM_ISR) : (ETH0_BASE + GEM_ISRPQ (QueueIdx));
    IsrVal   = MmioRead32 (IsrAddr);
    MmioWrite32 (IsrAddr, IsrVal);
  }

  gInterrupt->EndOfInterrupt (gInterrupt, Source);
}

STATIC
VOID
EFIAPI
Gmac1InterruptHandler (
  IN HARDWARE_INTERRUPT_SOURCE  Source,
  IN EFI_SYSTEM_CONTEXT         SystemContext
  )
{
  UINT32  QueueIdx;
  UINTN   IsrAddr;
  UINT32  IsrVal;

  DEBUG ((DEBUG_NET, "GMAC1 interrupt received on IRQ %d\n", (INT32)Source));

  if ((Source >= GMAC_GMAC1_INTR_Q0_INTERRUPT_ID) &&
      (Source <= GMAC_GMAC1_INTR_Q7_INTERRUPT_ID))
  {
    QueueIdx = (UINT32)(Source - GMAC_GMAC1_INTR_Q0_INTERRUPT_ID);
    IsrAddr  = (QueueIdx == 0) ? (ETH1_BASE + GEM_ISR) : (ETH1_BASE + GEM_ISRPQ (QueueIdx));
    IsrVal   = MmioRead32 (IsrAddr);
    MmioWrite32 (IsrAddr, IsrVal);
  }

  gInterrupt->EndOfInterrupt (gInterrupt, Source);
}

/* --------------------------------------------------------------------------
 * ExitBootServices Handler
 * -------------------------------------------------------------------------- */

STATIC
VOID
EFIAPI
GmacSnpExitBootServicesHandler (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  CONFIG_PARAMS_GMAC  *GmacCfg;
  BOOLEAN             Gmac0Enable;
  BOOLEAN             Gmac1Enable;

  if (Context == NULL) {
    DEBUG ((DEBUG_ERROR, "%a: missing Context, force teardown both GMAC\n", __func__));
    Gmac0Enable = TRUE;
    Gmac1Enable = TRUE;
  } else {
    GmacCfg     = (CONFIG_PARAMS_GMAC *)Context;
    Gmac0Enable = GmacCfg[0].Enable;
    Gmac1Enable = GmacCfg[1].Enable;
  }

  GmacClkRstExitBootServicesShutdown (Gmac0Enable, Gmac1Enable);
  gBS->CloseEvent (Event);
}

/* --------------------------------------------------------------------------
 * EFI_DRIVER_BINDING_PROTOCOL Implementation
 * -------------------------------------------------------------------------- */

STATIC
EFI_STATUS
EFIAPI
DriverSupported (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   ControllerHandle,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath OPTIONAL
  )
{
  EFI_STATUS               Status;
  NON_DISCOVERABLE_DEVICE  *Dev;

  Status = gBS->OpenProtocol (
                  ControllerHandle,
                  &gEdkiiNonDiscoverableDeviceProtocolGuid,
                  (VOID **)&Dev,
                  This->DriverBindingHandle,
                  ControllerHandle,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((Dev == NULL) ||
      (Dev->Resources == NULL) ||
      ((Dev->Resources->AddrRangeMin & ~0x10000ULL) != ETH0_BASE))
  {
    Status = EFI_UNSUPPORTED;
  }

  gBS->CloseProtocol (
         ControllerHandle,
         &gEdkiiNonDiscoverableDeviceProtocolGuid,
         This->DriverBindingHandle,
         ControllerHandle
         );

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
DriverStart (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   ControllerHandle,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath OPTIONAL
  )
{
  EFI_STATUS                         Status;
  CIX_CONFIG_PARAMS_MANAGE_PROTOCOL  *ConfigParams;
  CONFIG_PARAMS_DATA_BLOCK           *ConfigData;
  SIMPLE_NETWORK_DRIVER              *SnpDriver;
  MAC_ADDR_DEVICE_PATH               *MacDevicePath;
  EFI_DEVICE_PATH_PROTOCOL           *OldDevicePath;
  EFI_DEVICE_PATH_PROTOCOL           *NewDevicePath;
  UINT64                             MacVal;

  Status = gBS->LocateProtocol (
                  &gCixConfigParamsManageProtocolGuid,
                  NULL,
                  (VOID **)&ConfigParams
                  );
  if (EFI_ERROR (Status) || (ConfigParams == NULL) || (ConfigParams->Data == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: config parameters invalid %r\n", __func__, Status));
    return EFI_UNSUPPORTED;
  }

  ConfigData = ConfigParams->Data;

  SnpDriver = AllocatePages (EFI_SIZE_TO_PAGES (sizeof (SIMPLE_NETWORK_DRIVER)));
  if (SnpDriver == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  ZeroMem (SnpDriver, sizeof (SIMPLE_NETWORK_DRIVER));

  Status = gBS->OpenProtocol (
                  ControllerHandle,
                  &gEdkiiNonDiscoverableDeviceProtocolGuid,
                  (VOID **)&SnpDriver->Dev,
                  This->DriverBindingHandle,
                  ControllerHandle,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    FreePages (SnpDriver, EFI_SIZE_TO_PAGES (sizeof (SIMPLE_NETWORK_DRIVER)));
    return Status;
  }

  MacDevicePath = AllocateCopyPool (sizeof (MAC_ADDR_DEVICE_PATH), &mMacAddrDevicePathTemplate);
  if (MacDevicePath == NULL) {
    gBS->CloseProtocol (
           ControllerHandle,
           &gEdkiiNonDiscoverableDeviceProtocolGuid,
           This->DriverBindingHandle,
           ControllerHandle
           );
    FreePages (SnpDriver, EFI_SIZE_TO_PAGES (sizeof (SIMPLE_NETWORK_DRIVER)));
    return EFI_OUT_OF_RESOURCES;
  }

  SnpDriver->Signature = SNP_DRIVER_SIGNATURE;
  EfiInitializeLock (&SnpDriver->Lock, TPL_CALLBACK);

  SnpDriver->MacDriver.BaseAddr = (UINTN)SnpDriver->Dev->Resources->AddrRangeMin;

  /* Populate EFI_SIMPLE_NETWORK_PROTOCOL vtable */
  SnpDriver->Snp.Revision       = EFI_SIMPLE_NETWORK_PROTOCOL_REVISION;
  SnpDriver->Snp.Start          = SnpStart;
  SnpDriver->Snp.Stop           = SnpStop;
  SnpDriver->Snp.Initialize     = SnpInitialize;
  SnpDriver->Snp.Reset          = SnpReset;
  SnpDriver->Snp.Shutdown       = SnpShutdown;
  SnpDriver->Snp.ReceiveFilters = SnpReceiveFilters;
  SnpDriver->Snp.StationAddress = SnpStationAddress;
  SnpDriver->Snp.Statistics     = SnpStatistics;
  SnpDriver->Snp.MCastIpToMac   = SnpMcastIptoMac;
  SnpDriver->Snp.NvData         = SnpNvData;
  SnpDriver->Snp.GetStatus      = SnpGetStatus;
  SnpDriver->Snp.Transmit       = SnpTransmit;
  SnpDriver->Snp.Receive        = SnpReceive;
  SnpDriver->Snp.WaitForPacket  = NULL;
  SnpDriver->Snp.Mode           = &SnpDriver->SnpMode;

  SnpDriver->RecycledTxBuf    = AllocatePool (sizeof (VOID *) * GMAC_TX_RECYCLE_INC);
  SnpDriver->MaxRecycledTxBuf = GMAC_TX_RECYCLE_INC;
  if (SnpDriver->RecycledTxBuf == NULL) {
    FreePool (MacDevicePath);
    gBS->CloseProtocol (
           ControllerHandle,
           &gEdkiiNonDiscoverableDeviceProtocolGuid,
           This->DriverBindingHandle,
           ControllerHandle
           );
    FreePages (SnpDriver, EFI_SIZE_TO_PAGES (sizeof (SIMPLE_NETWORK_DRIVER)));
    return EFI_OUT_OF_RESOURCES;
  }

  /* Populate EFI_SIMPLE_NETWORK_MODE */
  SnpDriver->SnpMode.State                = EfiSimpleNetworkStopped;
  SnpDriver->SnpMode.HwAddressSize        = NET_ETHER_ADDR_LEN;
  SnpDriver->SnpMode.MediaHeaderSize      = sizeof (ETHER_HEAD);
  SnpDriver->SnpMode.MaxPacketSize        = SIZE_4KB;
  SnpDriver->SnpMode.NvRamSize            = 0;
  SnpDriver->SnpMode.NvRamAccessSize      = 0;
  SnpDriver->SnpMode.ReceiveFilterMask    = EFI_SIMPLE_NETWORK_RECEIVE_UNICAST |
                                            EFI_SIMPLE_NETWORK_RECEIVE_MULTICAST |
                                            EFI_SIMPLE_NETWORK_RECEIVE_BROADCAST |
                                            EFI_SIMPLE_NETWORK_RECEIVE_PROMISCUOUS |
                                            EFI_SIMPLE_NETWORK_RECEIVE_PROMISCUOUS_MULTICAST;
  SnpDriver->SnpMode.ReceiveFilterSetting = 0;
  SnpDriver->SnpMode.MaxMCastFilterCount  = MAX_MCAST_FILTER_CNT;
  SnpDriver->SnpMode.MCastFilterCount     = 0;
  ZeroMem (&SnpDriver->SnpMode.MCastFilter, sizeof (SnpDriver->SnpMode.MCastFilter));
  SnpDriver->SnpMode.IfType                = NET_IFTYPE_ETHERNET;
  SnpDriver->SnpMode.MacAddressChangeable  = TRUE;
  SnpDriver->SnpMode.MultipleTxSupported   = FALSE;
  SnpDriver->SnpMode.MediaPresentSupported = TRUE;
  SnpDriver->SnpMode.MediaPresent          = FALSE;
  SetMem (&SnpDriver->SnpMode.BroadcastAddress, sizeof (EFI_MAC_ADDRESS), 0xFF);

  /* Load provisioned MAC address from ConfigParams in network byte order */
  MacVal = 0;
  if (SnpDriver->MacDriver.BaseAddr == ETH0_BASE) {
    MacVal = ConfigData->Gmac[0].MacAddress;
  } else if (SnpDriver->MacDriver.BaseAddr == ETH1_BASE) {
    MacVal = ConfigData->Gmac[1].MacAddress;
  }

  SnpDriver->SnpMode.CurrentAddress.Addr[0] = (UINT8)((MacVal >> 40) & 0xFFU);
  SnpDriver->SnpMode.CurrentAddress.Addr[1] = (UINT8)((MacVal >> 32) & 0xFFU);
  SnpDriver->SnpMode.CurrentAddress.Addr[2] = (UINT8)((MacVal >> 24) & 0xFFU);
  SnpDriver->SnpMode.CurrentAddress.Addr[3] = (UINT8)((MacVal >> 16) & 0xFFU);
  SnpDriver->SnpMode.CurrentAddress.Addr[4] = (UINT8)((MacVal >> 8) & 0xFFU);
  SnpDriver->SnpMode.CurrentAddress.Addr[5] = (UINT8)(MacVal & 0xFFU);

  CopyMem (&SnpDriver->SnpMode.PermanentAddress, &SnpDriver->SnpMode.CurrentAddress, NET_ETHER_ADDR_LEN);
  CopyMem (&SnpDriver->MacDriver.MacAddr, &SnpDriver->SnpMode.CurrentAddress, NET_ETHER_ADDR_LEN);
  CopyMem (&MacDevicePath->MacAddress, &SnpDriver->SnpMode.CurrentAddress, NET_ETHER_ADDR_LEN);
  MacDevicePath->IfType = SnpDriver->SnpMode.IfType;

  Status = gBS->InstallProtocolInterface (
                  &ControllerHandle,
                  &gEfiSimpleNetworkProtocolGuid,
                  EFI_NATIVE_INTERFACE,
                  &SnpDriver->Snp
                  );
  if (EFI_ERROR (Status)) {
    FreePool (SnpDriver->RecycledTxBuf);
    FreePool (MacDevicePath);
    gBS->CloseProtocol (
           ControllerHandle,
           &gEdkiiNonDiscoverableDeviceProtocolGuid,
           This->DriverBindingHandle,
           ControllerHandle
           );
    FreePages (SnpDriver, EFI_SIZE_TO_PAGES (sizeof (SIMPLE_NETWORK_DRIVER)));
    return Status;
  }

  Status = gBS->HandleProtocol (
                  ControllerHandle,
                  &gEfiDevicePathProtocolGuid,
                  (VOID **)&OldDevicePath
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Gmac HandleProtocol(gEfiDevicePathProtocolGuid) Failed."));
    gBS->UninstallProtocolInterface (
           ControllerHandle,
           &gEfiSimpleNetworkProtocolGuid,
           &SnpDriver->Snp
           );
    FreePool (SnpDriver->RecycledTxBuf);
    FreePool (MacDevicePath);
    gBS->CloseProtocol (
           ControllerHandle,
           &gEdkiiNonDiscoverableDeviceProtocolGuid,
           This->DriverBindingHandle,
           ControllerHandle
           );
    FreePages (SnpDriver, EFI_SIZE_TO_PAGES (sizeof (SIMPLE_NETWORK_DRIVER)));
    return Status;
  }

  NewDevicePath = AppendDevicePathNode (OldDevicePath, (EFI_DEVICE_PATH_PROTOCOL *)MacDevicePath);
  Status        = gBS->ReinstallProtocolInterface (
                         ControllerHandle,
                         &gEfiDevicePathProtocolGuid,
                         OldDevicePath,
                         NewDevicePath
                         );
  if (EFI_ERROR (Status)) {
    gBS->UninstallProtocolInterface (
           ControllerHandle,
           &gEfiSimpleNetworkProtocolGuid,
           &SnpDriver->Snp
           );
    gBS->CloseProtocol (
           ControllerHandle,
           &gEdkiiNonDiscoverableDeviceProtocolGuid,
           This->DriverBindingHandle,
           ControllerHandle
           );
    FreePool (SnpDriver->RecycledTxBuf);
    FreePool (MacDevicePath);
    FreePages (SnpDriver, EFI_SIZE_TO_PAGES (sizeof (SIMPLE_NETWORK_DRIVER)));
    return Status;
  }

  SnpDriver->ControllerHandle = ControllerHandle;
  FreePool (OldDevicePath);
  FreePool (MacDevicePath);

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
DriverStop (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   ControllerHandle,
  IN UINTN                        NumberOfChildren,
  IN EFI_HANDLE                   *ChildHandleBuffer OPTIONAL
  )
{
  EFI_STATUS                   Status;
  EFI_SIMPLE_NETWORK_PROTOCOL  *Snp;
  SIMPLE_NETWORK_DRIVER        *SnpDriver;

  Status = gBS->HandleProtocol (
                  ControllerHandle,
                  &gEfiSimpleNetworkProtocolGuid,
                  (VOID **)&Snp
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: handle gEfiSimpleNetworkProtocolGuid protocol, %r\n", __func__, Status));
    return Status;
  }

  SnpDriver = INSTANCE_FROM_SNP_THIS (Snp);

  Status = gBS->UninstallMultipleProtocolInterfaces (
                  ControllerHandle,
                  &gEfiSimpleNetworkProtocolGuid,
                  &SnpDriver->Snp,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: uninstall multiple protocol interfaces, %r\n", __func__, Status));
    return Status;
  }

  gBS->CloseProtocol (
         ControllerHandle,
         &gEdkiiNonDiscoverableDeviceProtocolGuid,
         This->DriverBindingHandle,
         ControllerHandle
         );

  if (SnpDriver->RecycledTxBuf != NULL) {
    FreePool (SnpDriver->RecycledTxBuf);
  }

  FreePages (SnpDriver, EFI_SIZE_TO_PAGES (sizeof (SIMPLE_NETWORK_DRIVER)));
  return EFI_SUCCESS;
}

STATIC EFI_DRIVER_BINDING_PROTOCOL  mDriverBinding = {
  DriverSupported,
  DriverStart,
  DriverStop,
  0x0A,
  NULL,
  NULL
};

/* --------------------------------------------------------------------------
 * Driver Entry Point
 * -------------------------------------------------------------------------- */

EFI_STATUS
EFIAPI
GmacSnpDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                         Status;
  EFI_STATUS                         EventStatus;
  CIX_CONFIG_PARAMS_MANAGE_PROTOCOL  *ConfigParams;
  CONFIG_PARAMS_DATA_BLOCK           *ConfigData;
  EFI_EVENT                          ExitBootServicesEvent;
  UINT32                             Irq;

  POST_CODE (GmacInitDxeStart);

  Status = gBS->LocateProtocol (
                  &gCixConfigParamsManageProtocolGuid,
                  NULL,
                  (VOID **)&ConfigParams
                  );
  if (EFI_ERROR (Status) || (ConfigParams == NULL) || (ConfigParams->Data == NULL)) {
    DEBUG ((DEBUG_ERROR, "%a: config parameters invalid %r\n", __func__, Status));
    return EFI_UNSUPPORTED;
  }

  ConfigData = ConfigParams->Data;

  if (ConfigData->Gmac[0].Enable) {
    Status = RegisterNonDiscoverableMmioDevice (
               NonDiscoverableDeviceTypeAmba,
               NonDiscoverableDeviceDmaTypeNonCoherent,
               NULL,
               NULL,
               1,
               ETH0_BASE,
               SIZE_64KB
               );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "ERROR: RegisterNonDiscoverableMmioDevice Gmac0 Failed."));
    }

    ASSERT_EFI_ERROR (Status);
  }

  if (ConfigData->Gmac[1].Enable) {
    Status = RegisterNonDiscoverableMmioDevice (
               NonDiscoverableDeviceTypeAmba,
               NonDiscoverableDeviceDmaTypeNonCoherent,
               NULL,
               NULL,
               1,
               ETH1_BASE,
               SIZE_64KB
               );
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "ERROR: RegisterNonDiscoverableMmioDevice Gmac1 Failed."));
    }

    ASSERT_EFI_ERROR (Status);
  }

  Status = EfiLibInstallDriverBindingComponentName2 (
             ImageHandle,
             SystemTable,
             &mDriverBinding,
             ImageHandle,
             &gGmacSnpDxeComponentName,
             &gGmacSnpDxeComponentName2
             );
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    goto Done;
  }

  if (ConfigData->Gmac[0].Enable || ConfigData->Gmac[1].Enable) {
    EventStatus = gBS->CreateEvent (
                         EVT_SIGNAL_EXIT_BOOT_SERVICES,
                         TPL_NOTIFY,
                         GmacSnpExitBootServicesHandler,
                         &ConfigData->Gmac[0],
                         &ExitBootServicesEvent
                         );
    if (EFI_ERROR (EventStatus)) {
      DEBUG ((DEBUG_ERROR, "%a: CreateEvent ExitBootServices failed, %r\n", __func__, EventStatus));
    }
  }

  Status = gBS->LocateProtocol (
                  &gHardwareInterruptProtocolGuid,
                  NULL,
                  (VOID **)&gInterrupt
                  );
  if (EFI_ERROR (Status)) {
    goto Done;
  }

  if (ConfigData->Gmac[0].IntEn) {
    for (Irq = GMAC_GMAC0_INTR_Q0_INTERRUPT_ID; Irq <= GMAC_GMAC0_INTR_Q7_INTERRUPT_ID; Irq++) {
      gInterrupt->RegisterInterruptSource (gInterrupt, Irq, Gmac0InterruptHandler);
    }
  }

  if (ConfigData->Gmac[1].IntEn) {
    for (Irq = GMAC_GMAC1_INTR_Q0_INTERRUPT_ID; Irq <= GMAC_GMAC1_INTR_Q7_INTERRUPT_ID; Irq++) {
      gInterrupt->RegisterInterruptSource (gInterrupt, Irq, Gmac1InterruptHandler);
    }
  }

Done:
  POST_CODE (GmacInitDxeEnd);
  return Status;
}
