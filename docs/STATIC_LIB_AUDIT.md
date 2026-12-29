# Static `.lib` Blob Inventory (`OPI6Plus.dsc` + `Sky1Common.dsc.inc`)

Total proprietary static `.lib` blobs referenced: **38**

| Rank | Library | Size (B) | DWARF | Exported Symbols | Status / Notes |
|---:|---|---:|:---:|---:|---|
| 1 | `CixSipLib.lib` (`Silicon/CIX/Sky1/Library/CixSipLib/CixSipLib.inf`) | 6410 | Yes | 1 | Open-source (`edk2-project`); `WakeupCfg` |
| 2 | `TrngLib.lib` (`Silicon/CIX/Sky1/Library/TrngLib/TrngLib.inf`) | 10198 | Yes | 1 | Open-source (`edk2-project`); `GenerateRandomNumbers` |
| 3 | `DisplayLib.lib` (`Silicon/CIX/Sky1/Library/DisplayLib/DisplayLib.inf`) | 10054 | Yes | 2 | Open-source (`edk2-project`); `DisplaySetCrtcInfo, DisplaySetFramebuffer` |
| 4 | `OpnLib.lib` (`Silicon/CIX/Sky1/Library/OpnLib/OpnLib.inf`) | 19682 | Yes | 2 | Open-source (`edk2-project`); `GetOpnInfo, GetProcessVersion` |
| 5 | `PlatformPcieLib.lib` (`Silicon/CIX/Sky1/Library/PlatformPcieLib/PlatformPcieLib.inf`) | 7722 | Yes | 2 | Open-source (`edk2-project`); `PcieIsLinkUp, mPcieResourceAppeture` |
| 6 | `ShMemLib.lib` (`Silicon/CIX/Sky1/Library/ShMemLib/ShMemLib.inf`) | 8482 | Yes | 2 | Open-source (`edk2-project`); `SmemGetAddr, gSmemInfo` |
| 7 | `HwHarvestLib.lib` (`Silicon/CIX/Sky1/Library/HwHarvestLib/HwHarvestLib.inf`) | 16270 | Yes | 3 | Proprietary binary; `HwHarvestGetCpuCoreHarvestMask, IsApWatchdogEnable, IsIpHarvested` |
| 8 | `HwMutexLib.lib` (`Silicon/CIX/Sky1/Library/HwMutexLib/HwMutexLib.inf`) | 15134 | Yes | 3 | Proprietary binary; `HwMutexLock, HwMutexUnlock, mMutexBase` |
| 9 | `EfusePublicKeyLib.lib` (`Platform/CIX/Sky1/Library/EfusePublicKeyLib/EfusePublicKeyLib.inf`) | 23310 | Yes | 4 | Proprietary binary; `PrintEfuseErrCode, PrivilegedBurnEfusePublicKey, PrivilegedGetEfusePublicKeyStatus, crc16_ccitt` |
| 10 | `PinMuxLib.lib` (`Silicon/CIX/Sky1/Library/PinMuxLib/PinMuxLib.inf`) | 18160 | Yes | 4 | Proprietary binary; `PinMuxConfig, PinMuxInit, mPinMuxS0Base, mPinMuxS5Base` |
| 11 | `SocInitLib.lib` (`Silicon/CIX/Sky1/Library/SocInitLib/SocInitLib.inf`) | 15288 | Yes | 5 | Proprietary binary; `GetRtlVersion, GetSocComponentStatus, GetSocConfig, GetSocUartBaseAddress, SetSocFchIpClockAndReset` |
| 12 | `HwMutexRuntimeLib.lib` (`Silicon/CIX/Sky1/Library/HwMutexLib/HwMutexRuntimeLib.inf`) | 54780 | Yes | 6 | Proprietary binary; `HwMutexInitEventNotify, HwMutexInitVirtualAddressChangeNotify, HwMutexLibConstructor, HwMutexLock, HwMutexUnlock...` |
| 13 | `SpiLib.lib` (`Silicon/CIX/Sky1/Library/SpiLib/SpiLib.inf`) | 44524 | Yes | 6 | Proprietary binary; `GetMmioBaseAddress, LibSpiChipSelect, LibSpiChipUnselect, SpiClkConfig, SpiInit...` |
| 14 | `CsuPmIpcLib.lib` (`Silicon/CIX/Sky1/Library/CsuPmIpcLib/CsuPmIpcLib.inf`) | 29576 | Yes | 7 | Proprietary binary; `CsuPmIpcCommandExecute, CsuPmIpcCommandGetPayload, CsuPmMsgClockCountDecrase, CsuPmMsgGetFirmwareVersion, CsuPmMsgGetPmicVersion...` |
| 15 | `PinMuxRuntimeLib.lib` (`Silicon/CIX/Sky1/Library/PinMuxLib/PinMuxRuntimeLib.inf`) | 62098 | Yes | 7 | Proprietary binary; `PinMuxConfig, PinMuxInit, PinMuxInitEventNotify, PinMuxInitVirtualAddressChangeNotify, PinMuxLibConstructor...` |
| 16 | `CixMtlLib.lib` (`Silicon/CIX/Sky1/Library/CixMtlLib/CixMtlLib.inf`) | 36910 | Yes | 8 | Proprietary binary; `MtlGetChannel, MtlGetChannelPayload, MtlReceiveMessage, MtlReceiveMessageCsuPm, MtlSendMessage...` |
| 17 | `MailBoxLib.lib` (`Silicon/CIX/Sky1/Library/MailBoxLib/MailBoxLib.inf`) | 93338 | Yes | 8 | Proprietary binary; `MBox2ReceiveData, MBox2SendData, MBoxEchoRequest, MailBoxLibConstructor, MboxEnableGasketFencing...` |
| 18 | `LaunchEfiLib.lib` (`Platform/CIX/Sky1/Library/LaunchEfiLib/LaunchEfiLib.inf`) | 73650 | Yes | 9 | Proprietary binary; `CreatePlatformBootOptionFromDevicePath, FindRamdiskDevicePath, IsRamdiskDevicePath, LaunchGrubFromRam, LaunchRamBufferEfi...` |
| 19 | `FchTimerLib.lib` (`Silicon/CIX/Sky1/Library/FchTimerLib/FchTimerLib.inf`) | 22804 | Yes | 9 | Proprietary binary; `FchTimerDisablePwm, FchTimerEnablePwm, FchTimerGetPwmDuty, FchTimerGetPwmHighTime, FchTimerGetPwmPeriod...` |
| 20 | `BaseHidParseReportLib.lib` (`Platform/CIX/Sky1/Library/BaseHidParseReportLib/BaseHidParseReportLib.inf`) | 79054 | Yes | 10 | Proprietary binary; `HidGetReportById, HidGetReportFieldByUsage, HidGetReportFieldData, HidGetUsageOffset, HidParseReportDescriptor...` |
| 21 | `CpuInfoLib.lib` (`Silicon/CIX/Sky1/Library/CpuInfoLib/CpuInfoLib.inf`) | 55486 | Yes | 11 | Proprietary binary; `CpuInfoLibConstructor, GetCpuBootCoreId, GetCpuCoreMask, GetCpuCorePerfDomainId, GetCpuShareInfo...` |
| 22 | `I2cLib.lib` (`Silicon/CIX/Sky1/Library/I2cLib/I2cLib.inf`) | 73122 | Yes | 11 | Proprietary binary; `I2cEnvInit, I2cGetBusClk, I2cGetMemBase, I2cInitialize, I2cLibConstructor...` |
| 23 | `FchDmaLib.lib` (`Silicon/CIX/Sky1/Library/FchDmaLib/FchDmaLib.inf`) | 54066 | Yes | 12 | Proprietary binary; `DisableDmaDesTrigIn, DisableDmaSrcTrigIn, DmaChDevNs, DmaChPollComplete, DmaChWaitStatus...` |
| 24 | `OpteeLib.lib` (`Platform/CIX/Sky1/Library/OpteeLib/OpteeLib.inf`) | 56604 | Yes | 15 | Proprietary binary; `IsOpteePresent, OpteeCloseFwSession, OpteeCloseSession, OpteeFwInvokeFunction, OpteeGetFwNsBufferInfo...` |
| 25 | `UsbLib.lib` (`Silicon/CIX/Sky1/Library/UsbLib/UsbLib.inf`) | 99328 | Yes | 15 | Proprietary binary; `DisableOverCurrentDetect, EnablePdAlertInterrupt, GetControlIndexFronPhyIndex, GetPhyIndexFronControlIndex, GetUsbControlIndex...` |
| 26 | `GpioLib.lib` (`Silicon/CIX/Sky1/Library/GpioLib/GpioLib.inf`) | 64260 | Yes | 17 | Proprietary binary; `GpioConfig, GpioGet, GpioGetBank, GpioGetConfig, GpioGetIntMask...` |
| 27 | `MiniFastbootLib.lib` (`Platform/CIX/Sky1/Library/FastbootLib/MiniFastbootLib.inf`) | 264956 | Yes | 19 | Proprietary binary; `Atoi, ConfigDesc, Fastboot, FastbootCmdsInit, FastbootData...` |
| 28 | `GpioRuntimeLib.lib` (`Silicon/CIX/Sky1/Library/GpioLib/GpioRuntimeLib.inf`) | 109262 | Yes | 20 | Proprietary binary; `GpioConfig, GpioGet, GpioGetBank, GpioGetConfig, GpioGetIntMask...` |
| 29 | `DtbUpdateLib.lib` (`Platform/CIX/Sky1/Library/DtbUpdateLib/DtbUpdateLib.inf`) | 124604 | Yes | 21 | Proprietary binary; `DumpAudioDtbStatus, DumpCpuDtbStatus, DumpCsiDtbStatus, DumpDtbStatus, DumpGmacDtbStatus...` |
| 30 | `NorFlashBasicStmmLib.lib` (`Silicon/CIX/Sky1/Library/NorFlashBasicLib/NorFlashBasicStmmLib.inf`) | 104626 | Yes | 23 | Proprietary binary; `GetNorFlashPayloadSize, NorFlashBasicErase, NorFlashBasicLibContructor, NorFlashBasicRead, NorFlashBasicWrite...` |
| 31 | `NorFlashStmmRuntimeLib.lib` (`Silicon/CIX/Sky1/Library/NorFlashLib/NorFlashStmmRuntimeLib.inf`) | 149940 | Yes | 25 | Proprietary binary; `GetNorFlashHostBaseAddr, GetNorFlashPayloadSize, GetNorFlashSdmaBaseAddr, InitCommunicateBuffer, NorFlashAddressChangeEvent...` |
| 32 | `FctMiscLib.lib` (`Platform/CIX/Sky1/Library/FctMiscLib/FctMiscLib.inf`) | 139506 | Yes | 32 | Proprietary binary; `CheckHotKeyStatus, CheckMemoryAddressIsReadOnly, DisplayMemTestInfo, DisplayTotalMemoryTested, FailAddress...` |
| 33 | `ArmScmiLib.lib` (`Silicon/CIX/Sky1/Library/ArmScmiLib/ArmScmiLib.inf`) | 146396 | Yes | 33 | Proprietary binary; `BaseDiscoverImplVersion, BaseDiscoverListProtocols, BaseDiscoverSubVendor, BaseDiscoverVendor, BaseDiscoverVendorDetails...` |
| 34 | `BootLib.lib` (`Platform/CIX/Sky1/Library/BootLib/BootLib.inf`) | 471714 | Yes | 39 | Proprietary binary; `AddBootConfigFromBootInfo, AppendToDtList, BootLinux, BootStatsSetTimeStamp, CheckImageHeader...` |
| 35 | `AvbLib.lib` (`Platform/CIX/Sky1/Library/avb/AvbLib.inf`) | 854788 | Yes | 115 | Proprietary binary; `AvbGetSizeOfPartition, AvbGetSizeOfPartitionBackdoor, AvbGetUniqueGuidForPartition, AvbGetUniqueGuidForPartitionBackdoor, AvbOpsFree...` |
| 36 | `SerialOutStmmRuntimeLib.lib` (`Silicon/CIX/Sky1/Library/SerialOutStmmLib/SerialOutStmmRuntimeLib.inf`) | 48540 | No | 3 | Proprietary binary; `SerialOutAddressChangeEvent, SerialOutLogPrint, SerialOutStmmRuntimeLibConstructor` |
| 37 | `DxeRuntimeDebugLibSerialPort.lib` (`Platform/CIX/Sky1/Library/DxeRuntimeDebugLibSerialPort/DxeRuntimeDebugLibSerialPort.inf`) | 48262 | No | 14 | Proprietary binary; `DebugAssert, DebugAssertEnabled, DebugBPrint, DebugClearMemory, DebugClearMemoryEnabled...` |
| 38 | `NorFlashLib.lib` (`Silicon/CIX/Sky1/Library/NorFlashLib/NorFlashLib.inf`) | 126014 | No | 18 | Proprietary binary; `GetNorFlashHostBaseAddr, GetNorFlashSdmaBaseAddr, NorFlashErase, NorFlashPlatformInitialization, NorFlashRead...` |

## Exported Symbols Detail

### `CixSipLib.lib` (1 symbols, DWARF=True)
- `WakeupCfg`

### `TrngLib.lib` (1 symbols, DWARF=True)
- `GenerateRandomNumbers`

### `DisplayLib.lib` (2 symbols, DWARF=True)
- `DisplaySetCrtcInfo`
- `DisplaySetFramebuffer`

### `OpnLib.lib` (2 symbols, DWARF=True)
- `GetOpnInfo`
- `GetProcessVersion`

### `PlatformPcieLib.lib` (2 symbols, DWARF=True)
- `PcieIsLinkUp`
- `mPcieResourceAppeture`

### `ShMemLib.lib` (2 symbols, DWARF=True)
- `SmemGetAddr`
- `gSmemInfo`

### `HwHarvestLib.lib` (3 symbols, DWARF=True)
- `HwHarvestGetCpuCoreHarvestMask`
- `IsApWatchdogEnable`
- `IsIpHarvested`

### `HwMutexLib.lib` (3 symbols, DWARF=True)
- `HwMutexLock`
- `HwMutexUnlock`
- `mMutexBase`

### `EfusePublicKeyLib.lib` (4 symbols, DWARF=True)
- `PrintEfuseErrCode`
- `PrivilegedBurnEfusePublicKey`
- `PrivilegedGetEfusePublicKeyStatus`
- `crc16_ccitt`

### `PinMuxLib.lib` (4 symbols, DWARF=True)
- `PinMuxConfig`
- `PinMuxInit`
- `mPinMuxS0Base`
- `mPinMuxS5Base`

### `SocInitLib.lib` (5 symbols, DWARF=True)
- `GetRtlVersion`
- `GetSocComponentStatus`
- `GetSocConfig`
- `GetSocUartBaseAddress`
- `SetSocFchIpClockAndReset`

### `HwMutexRuntimeLib.lib` (6 symbols, DWARF=True)
- `HwMutexInitEventNotify`
- `HwMutexInitVirtualAddressChangeNotify`
- `HwMutexLibConstructor`
- `HwMutexLock`
- `HwMutexUnlock`
- `mMutexBase`

### `SpiLib.lib` (6 symbols, DWARF=True)
- `GetMmioBaseAddress`
- `LibSpiChipSelect`
- `LibSpiChipUnselect`
- `SpiClkConfig`
- `SpiInit`
- `SpiTransfer`

### `CsuPmIpcLib.lib` (7 symbols, DWARF=True)
- `CsuPmIpcCommandExecute`
- `CsuPmIpcCommandGetPayload`
- `CsuPmMsgClockCountDecrase`
- `CsuPmMsgGetFirmwareVersion`
- `CsuPmMsgGetPmicVersion`
- `CsuPmMsgRegisterS3ScritTable`
- `CsuPmMsgSend`

### `PinMuxRuntimeLib.lib` (7 symbols, DWARF=True)
- `PinMuxConfig`
- `PinMuxInit`
- `PinMuxInitEventNotify`
- `PinMuxInitVirtualAddressChangeNotify`
- `PinMuxLibConstructor`
- `mPinMuxS0Base`
- `mPinMuxS5Base`

### `CixMtlLib.lib` (8 symbols, DWARF=True)
- `MtlGetChannel`
- `MtlGetChannelPayload`
- `MtlReceiveMessage`
- `MtlReceiveMessageCsuPm`
- `MtlSendMessage`
- `MtlSendMessageCsuPm`
- `MtlSendMessageSmc`
- `MtlWaitUntilChannelFree`

### `MailBoxLib.lib` (8 symbols, DWARF=True)
- `MBox2ReceiveData`
- `MBox2SendData`
- `MBoxEchoRequest`
- `MailBoxLibConstructor`
- `MboxEnableGasketFencing`
- `MboxGetFwVersion`
- `MboxGetTrng`
- `MboxMemTagExtensionControl`

### `LaunchEfiLib.lib` (9 symbols, DWARF=True)
- `CreatePlatformBootOptionFromDevicePath`
- `FindRamdiskDevicePath`
- `IsRamdiskDevicePath`
- `LaunchGrubFromRam`
- `LaunchRamBufferEfi`
- `PrintDevicePath`
- `RegisterBootImgAsDisk`
- `UninstallGrubRamdisk`
- `pFileName`

### `FchTimerLib.lib` (9 symbols, DWARF=True)
- `FchTimerDisablePwm`
- `FchTimerEnablePwm`
- `FchTimerGetPwmDuty`
- `FchTimerGetPwmHighTime`
- `FchTimerGetPwmPeriod`
- `FchTimerInitPwm`
- `FchTimerSetPwmDuty`
- `FchTimerSetPwmHighTime`
- `FchTimerSetPwmPeriod`

### `BaseHidParseReportLib.lib` (10 symbols, DWARF=True)
- `HidGetReportById`
- `HidGetReportFieldByUsage`
- `HidGetReportFieldData`
- `HidGetUsageOffset`
- `HidParseReportDescriptor`
- `HidReportDump`
- `HidReportFieldDump`
- `HidReportFreeResource`
- `HidReportListDump`
- `HidSetReportFieldData`

### `CpuInfoLib.lib` (11 symbols, DWARF=True)
- `CpuInfoLibConstructor`
- `GetCpuBootCoreId`
- `GetCpuCoreMask`
- `GetCpuCorePerfDomainId`
- `GetCpuShareInfo`
- `GetCpuTopology`
- `GetCurrentCpuFreq`
- `GetMaxCpuFreq`
- `GetPerfDomainLevelArra`
- `GetValidCpuCoreNum`
- `PsdMap`

### `I2cLib.lib` (11 symbols, DWARF=True)
- `I2cEnvInit`
- `I2cGetBusClk`
- `I2cGetMemBase`
- `I2cInitialize`
- `I2cLibConstructor`
- `I2cLibExitBootServicesNotifyEvent`
- `I2cMasterReset`
- `I2cMasterXfer`
- `I2cMasterXferProc`
- `I2cSetClk`
- `mI2cLibAtRuntime`

### `FchDmaLib.lib` (12 symbols, DWARF=True)
- `DisableDmaDesTrigIn`
- `DisableDmaSrcTrigIn`
- `DmaChDevNs`
- `DmaChPollComplete`
- `DmaChWaitStatus`
- `DmaClkRstCfg`
- `DmaDevNs`
- `DmaSetChNonSecure`
- `DmaSetChPrivileged`
- `DmaSetTrigInNonSecure`
- `StartDmaHwDesTrigIn`
- `StartDmaSwSrcTrigIn`

### `OpteeLib.lib` (15 symbols, DWARF=True)
- `IsOpteePresent`
- `OpteeCloseFwSession`
- `OpteeCloseSession`
- `OpteeFwInvokeFunction`
- `OpteeGetFwNsBufferInfo`
- `OpteeGetFwOpteeCommunicateBufferInfo`
- `OpteeGetNsBufferInfo`
- `OpteeInit`
- `OpteeInvokeFunction`
- `OpteeLibConstructor`
- `OpteeOpenFwSession`
- `OpteeOpenSession`
- `OpteeUpdateFwNsRuntimeBufferInfo`
- `OpteeUpdateFwOpteeCommunicateNsRuntimeBufferInfo`
- `OpteeUpdateNsRuntimeBufferInfo`

### `UsbLib.lib` (15 symbols, DWARF=True)
- `DisableOverCurrentDetect`
- `EnablePdAlertInterrupt`
- `GetControlIndexFronPhyIndex`
- `GetPhyIndexFronControlIndex`
- `GetUsbControlIndex`
- `GetUsbHostInfoArray`
- `TypecPhyInit`
- `Usb3ARegConf`
- `UsbHostInfoArray`
- `UsbHostInit`
- `UsbHostModifyAxCache`
- `UsbHostModifyTimerCount`
- `UsbTypeAPhyInit`
- `UsbTypeAPhyOverride`
- `UsbTypeCPhyInit`

### `GpioLib.lib` (17 symbols, DWARF=True)
- `GpioConfig`
- `GpioGet`
- `GpioGetBank`
- `GpioGetConfig`
- `GpioGetIntMask`
- `GpioGetIntMaskByPin`
- `GpioGetIntStatus`
- `GpioGetIntStatusByPin`
- `GpioInit`
- `GpioSet`
- `mGpio0S0Base`
- `mGpio0S5Base`
- `mGpio1S0Base`
- `mGpio1S5Base`
- `mGpio2S0Base`
- `mGpio2S5Base`
- `mGpio3S0Base`

### `MiniFastbootLib.lib` (19 symbols, DWARF=True)
- `Atoi`
- `ConfigDesc`
- `Fastboot`
- `FastbootCmdsInit`
- `FastbootData`
- `FastbootFail`
- `FastbootInfo`
- `FastbootOkay`
- `FastbootRegister`
- `FastbootUsbDeviceEnd`
- `FastbootUsbDeviceStart`
- `GetChannelWithPhysicalAddress`
- `GetFastbootDeviceData`
- `GetFastbootState`
- `GetXfrSize`
- `IsIn`
- `ProcessReceiveBuffer`
- `ProcessSendBuffer`
- `SplitStringBySpace`

### `GpioRuntimeLib.lib` (20 symbols, DWARF=True)
- `GpioConfig`
- `GpioGet`
- `GpioGetBank`
- `GpioGetConfig`
- `GpioGetIntMask`
- `GpioGetIntMaskByPin`
- `GpioGetIntStatus`
- `GpioGetIntStatusByPin`
- `GpioInit`
- `GpioInitEventNotify`
- `GpioInitVirtualAddressChangeNotify`
- `GpioLibConstructor`
- `GpioSet`
- `mGpio0S0Base`
- `mGpio0S5Base`
- `mGpio1S0Base`
- `mGpio1S5Base`
- `mGpio2S0Base`
- `mGpio2S5Base`
- `mGpio3S0Base`

### `DtbUpdateLib.lib` (21 symbols, DWARF=True)
- `DumpAudioDtbStatus`
- `DumpCpuDtbStatus`
- `DumpCsiDtbStatus`
- `DumpDtbStatus`
- `DumpGmacDtbStatus`
- `DumpPcieDtbStatus`
- `DumpUsbDtbStatus`
- `FastbootNvmeUpdateDtb`
- `UpdateAudioDtbStatus`
- `UpdateCpuDtbStatus`
- `UpdateCsiDtbStatus`
- `UpdateDpuDtbStatus`
- `UpdateDtb`
- `UpdateGmacDtbStatus`
- `UpdateGpuDtbStatus`
- `UpdateMmhubDtbStatus`
- `UpdateNpuDtbStatus`
- `UpdatePcieDtbStatus`
- `UpdateUART2Interrupts`
- `UpdateUsbDtbStatus`
- `UpdateVpuDtbStatus`

### `NorFlashBasicStmmLib.lib` (23 symbols, DWARF=True)
- `GetNorFlashPayloadSize`
- `NorFlashBasicErase`
- `NorFlashBasicLibContructor`
- `NorFlashBasicRead`
- `NorFlashBasicWrite`
- `NorFlashBasicWriteReadTransaction`
- `NorFlashDualEnable`
- `NorFlashEraseChip`
- `NorFlashQuadEnable`
- `NorFlashReadEnhVolConfigReg`
- `NorFlashReadId`
- `NorFlashReadStatusReg`
- `NorFlashWaitFlashIdle`
- `NorFlashWriteDisable`
- `NorFlashWriteEnable`
- `NorFlashWriteEnhVolConfigReg`
- `NorFlashWriteStatusReg`
- `mMmCommunication2`
- `mNorFlash`
- `mNorFlashBuffer`
- `mNorFlashBufferPayloadSize`
- `mNorFlashBufferPhysical`
- `mNorFlashBufferSize`

### `NorFlashStmmRuntimeLib.lib` (25 symbols, DWARF=True)
- `GetNorFlashHostBaseAddr`
- `GetNorFlashPayloadSize`
- `GetNorFlashSdmaBaseAddr`
- `InitCommunicateBuffer`
- `NorFlashAddressChangeEvent`
- `NorFlashErase`
- `NorFlashPlatformInitialization`
- `NorFlashRead`
- `NorFlashReadBlocks`
- `NorFlashReset`
- `NorFlashWrite`
- `NorFlashWriteBlocks`
- `NorFlashWriteReadTransaction`
- `SendCommunicateBuffer`
- `SpiNorErase`
- `SpiNorRead`
- `SpiNorWrite`
- `UpdateNorFlashHostBaseAddr`
- `UpdateNorFlashSdmaBaseAddr`
- `mMmCommunication2`
- `mNorFlash`
- `mNorFlashBuffer`
- `mNorFlashBufferPayloadSize`
- `mNorFlashBufferPhysical`
- `mNorFlashBufferSize`

### `FctMiscLib.lib` (32 symbols, DWARF=True)
- `CheckHotKeyStatus`
- `CheckMemoryAddressIsReadOnly`
- `DisplayMemTestInfo`
- `DisplayTotalMemoryTested`
- `FailAddress`
- `FctGetSpiNorFlashInfo`
- `FctGetVoltageInfoFromPmic`
- `FctMemoryTestEntry`
- `GetTotalMemoryToBeTested`
- `MemoryTestStart`
- `PerformAddressLineTest`
- `PerformDxePatternTest`
- `PerformDxeWalkingTest`
- `PerformMemoryTesting`
- `PerformRandomPatternTest`
- `ShowProgress`
- `TestAvailableMemory`
- `TestBackupBuffer`
- `gBufferMemoryBaseAddress`
- `gCacheSize`
- `gDsMemSpaceMaNumberOfDescriptors`
- `gDsMemSpaceMap`
- `gGetMemorySpaceMapFlag`
- `gImageBase`
- `gImageSize`
- `gMemTestAlgorithm`
- `gMemTestMode`
- `gMemoryDiagnosticsStruct`
- `gPercentageProgressInc`
- `gRegistration`
- `gSilentBoot`
- `gTestBackupbuffer`

### `ArmScmiLib.lib` (33 symbols, DWARF=True)
- `BaseDiscoverImplVersion`
- `BaseDiscoverListProtocols`
- `BaseDiscoverSubVendor`
- `BaseDiscoverVendor`
- `BaseDiscoverVendorDetails`
- `BaseGetTotalProtocols`
- `BaseGetVersion`
- `ClockDescribeRates`
- `ClockEnable`
- `ClockGetClockAttributes`
- `ClockGetTotalClocks`
- `ClockGetVersion`
- `ClockRateGet`
- `ClockRateSet`
- `LibScmiVirtualAddressNotifyEvent`
- `PerformanceDescribeLevels`
- `PerformanceDomainAttributes`
- `PerformanceGetAttributes`
- `PerformanceGetVersion`
- `PerformanceLevelGet`
- `PerformanceLevelSet`
- `PerformanceLimitsGet`
- `PerformanceLimitsSet`
- `ScmiBaseProtocolInit`
- `ScmiClockProtocolInit`
- `ScmiCommandExecute`
- `ScmiCommandGetPayload`
- `ScmiGetProtocolAttributes`
- `ScmiGetProtocolMessageAttributes`
- `ScmiGetProtocolVersion`
- `ScmiLibConstructor`
- `ScmiPerformanceProtocolInit`
- `ScmiPmMailboxInitEventNotify`

### `BootLib.lib` (39 symbols, DWARF=True)
- `AddBootConfigFromBootInfo`
- `AppendToDtList`
- `BootLinux`
- `BootStatsSetTimeStamp`
- `CheckImageHeader`
- `DeleteDtList`
- `DeviceTreeValidate`
- `FdtGetPropLen`
- `FdtPathOffset`
- `FdtSetProp`
- `FdtUpdateNodeOffsetInList`
- `GetBoardDtb`
- `GetBootloaderVersion`
- `GetDtbIdx`
- `GetDtboIdx`
- `GetImage`
- `GetMemoryNode`
- `GetSocDtb`
- `GetUnlockStateFbmisc`
- `GetUserKey`
- `IsUnlocked`
- `LoadAndValidateDtboImg`
- `LoadImage`
- `LoadImageHeader`
- `PreparePlatformHardware`
- `ReadRollbackIndex`
- `RebootDevice`
- `SetUnlockStateFbmisc`
- `SetandGetLoadAddr`
- `ShutdownDevice`
- `ShutdownUefiBootServices`
- `UpdateBootConfig`
- `UpdateCmdLine`
- `UpdateDevUnlockState`
- `UpdateDeviceTree`
- `UpdateMemoryNode`
- `addBootConfigParameters`
- `addBootConfigTrailer`
- `is_gzip_package`

### `AvbLib.lib` (115 symbols, DWARF=True)
- `AvbGetSizeOfPartition`
- `AvbGetSizeOfPartitionBackdoor`
- `AvbGetUniqueGuidForPartition`
- `AvbGetUniqueGuidForPartitionBackdoor`
- `AvbOpsFree`
- `AvbOpsNew`
- `AvbReadFromPartition`
- `AvbReadFromPartitionBackdoor`
- `AvbReadIsDeviceUnlocked`
- `AvbReadPersistentValue`
- `AvbReadRollbackIndex`
- `AvbValidatePartitionPublicKey`
- `AvbValidateVbmetaPublicKey`
- `AvbWritePersistentValue`
- `AvbWriteRollbackIndex`
- `AvbWriteToPartition`
- `GetAVBVersion`
- `LoadImageAndAuth`
- `OpteeConfigQlib`
- `OpteeIsDeviceUnlocked`
- `OpteeReadPersistentValue`
- `OpteeReadRollbackIndex`
- `OpteeReadVbmetaPk`
- `OpteeSetDevicelockState`
- `OpteeWritePersistentValue`
- `OpteeWriteRollbackIndex`
- `OpteeWriteVbmetaPk`
- `VerifiedBootEnbled`
- `ab_data_init`
- `ab_data_update_crc_and_byteswap`
- `ab_data_verify_and_byteswap`
- `ab_flow`
- `ab_flow_result_to_string`
- `ab_get_active_slot`
- `ab_get_snapshot_merge_status`
- `ab_mark_slot_active`
- `ab_mark_slot_successful`
- `ab_mark_slot_unbootable`
- `ab_set_snapshot_merge_status`
- `avb_abort`
- `avb_add_root_digest_substitution`
- `avb_append_options`
- `avb_basename`
- `avb_be16toh`
- `avb_be32toh`
- `avb_be64toh`
- `avb_bin2hex`
- `avb_calloc`
- `avb_chain_partition_descriptor_validate_and_byteswap`
- `avb_crc32`
- `avb_descriptor_foreach`
- `avb_descriptor_get_all`
- `avb_descriptor_validate_and_byteswap`
- `avb_div_by_10`
- `avb_footer_validate_and_byteswap`
- `avb_free`
- `avb_free_cmdline_subst_list`
- `avb_get_algorithm_data`
- `avb_hash_descriptor_validate_and_byteswap`
- `avb_hashtree_descriptor_validate_and_byteswap`
- `avb_htobe16`
- `avb_htobe32`
- `avb_htobe64`
- `avb_kernel_cmdline_descriptor_validate_and_byteswap`
- `avb_malloc`
- `avb_malloc_`
- `avb_memcmp`
- `avb_memcpy`
- `avb_memset`
- `avb_new_cmdline_subst_list`
- `avb_print`
- `avb_printv`
- `avb_property_descriptor_validate_and_byteswap`
- `avb_property_lookup`
- `avb_property_lookup_uint64`
- `avb_replace`
- `avb_rsa_public_key_header_validate_and_byteswap`
- `avb_rsa_verify`
- `avb_safe_add`
- `avb_safe_add_to`
- `avb_safe_memcmp`
- `avb_sha256_final`
- `avb_sha256_init`
- `avb_sha256_update`
- `avb_sha512_final`
- `avb_sha512_init`
- `avb_sha512_update`
- `avb_slot_verify`
- `avb_slot_verify_data_calculate_vbmeta_digest`
- `avb_slot_verify_data_free`
- `avb_slot_verify_result_to_string`
- `avb_str_concat`
- `avb_strcmp`
- `avb_strdup`
- `avb_strdupv`
- `avb_strlen`
- `avb_strncmp`
- `avb_strstr`
- `avb_strv_find_str`
- `avb_sub_cmdline`
- `avb_uint64_to_base10`
- `avb_uppercase`
- `avb_validate_utf8`
- `avb_vbmeta_image_header_to_host_byte_order`
- `avb_vbmeta_image_verify`
- `avb_vbmeta_verify_result_to_string`
- `avb_version_string`
- `check_bcb`
- `cmd_to_target`
- `crc32`
- `dump_data`
- `read_ab_metadata`
- `read_bcb`
- `write_ab_metadata`
- `write_bcb`

### `SerialOutStmmRuntimeLib.lib` (3 symbols, DWARF=False)
- `SerialOutAddressChangeEvent`
- `SerialOutLogPrint`
- `SerialOutStmmRuntimeLibConstructor`

### `DxeRuntimeDebugLibSerialPort.lib` (14 symbols, DWARF=False)
- `DebugAssert`
- `DebugAssertEnabled`
- `DebugBPrint`
- `DebugClearMemory`
- `DebugClearMemoryEnabled`
- `DebugCodeEnabled`
- `DebugPrint`
- `DebugPrintEnabled`
- `DebugPrintLevelEnabled`
- `DebugPrintMarker`
- `DebugVPrint`
- `DxeRuntimeDebugLibSerialPortConstructor`
- `DxeRuntimeDebugLibSerialPortDestructor`
- `mVaListNull`

### `NorFlashLib.lib` (18 symbols, DWARF=False)
- `GetNorFlashHostBaseAddr`
- `GetNorFlashSdmaBaseAddr`
- `NorFlashErase`
- `NorFlashPlatformInitialization`
- `NorFlashRead`
- `NorFlashReadBlocks`
- `NorFlashReset`
- `NorFlashWrite`
- `NorFlashWriteBlocks`
- `NorFlashWriteReadTransaction`
- `SpiNorErase`
- `SpiNorRead`
- `SpiNorWrite`
- `UpdateNorFlashHostBaseAddr`
- `UpdateNorFlashSdmaBaseAddr`
- `mNorFlash`
- `mNorFlashHostBaseAddr`
- `mNorFlashSdmaBaseAddr`

