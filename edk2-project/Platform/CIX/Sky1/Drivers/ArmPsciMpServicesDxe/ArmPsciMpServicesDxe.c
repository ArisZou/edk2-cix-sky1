/** @file
  ARM MP Services Protocol implementation using PSCI CPU_ON/CPU_OFF.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  Copyright (c) 2022, Qualcomm Innovation Center, Inc. All rights reserved.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Guid/ArmMpCoreInfo.h>
#include <IndustryStandard/ArmStdSmc.h>
#include <Library/ArmLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/DmaLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/MpService.h>

#define AP_STACK_SIZE            0x1000
#define ARM_MPIDR_AFFINITY_MASK  (ARM_CORE_AFF3 | ARM_CORE_AFF2 | ARM_CORE_AFF1 | ARM_CORE_AFF0)
#define ARM_MPIDR_MT_BIT         BIT24

#define CIX_SIP_PI_TEST_SMC_ID   0xC200000EULL

#define BSP_TO_AP_MAILBOX_BASE   0x240000000ULL
#define BSP_MAILBOX_MAGIC        0x5A5A5A5AULL
#define AP_MAILBOX_MAGIC         0x55AA55AAU

typedef enum {
  CpuStateIdle,
  CpuStateReady,
  CpuStateBlocked,
  CpuStateBusy,
  CpuStateFinished,
  CpuStateDisabled
} CPU_STATE;

typedef struct {
  EFI_PROCESSOR_INFORMATION  Info;
  EFI_AP_PROCEDURE           Procedure;
  VOID                       *ProcedureArgument;
  volatile CPU_STATE         State;
  UINT32                     Reserved0;
  UINT64                     Reserved1;
  UINTN                      Timeout;
  UINT64                     Reserved2;
  VOID                       *Ttbr0;
  UINTN                      Tcr;
  UINTN                      Mair;
  UINTN                      ProcessorNumber;
} CPU_AP_DATA;

typedef struct {
  UINTN        NumberOfProcessors;
  UINTN        NumberOfEnabledProcessors;
  EFI_EVENT    CheckAPsEvent;
  EFI_EVENT    WaitEvent;
  UINTN        FinishCount;
  UINTN        StartCount;
  UINTN        *FailedList;
  UINTN        FailedListIndex;
  BOOLEAN      SingleThread;
  UINT8        Reserved0[7];
  UINTN        BspNumber;
  CPU_AP_DATA  *CpuData;
  BOOLEAN      NonBlockingMode;
  UINT8        Reserved1[7];
  BOOLEAN      *Finished;
  UINT64       Reserved2[2];
} CPU_MP_DATA;

typedef struct {
  UINT64  EntryPoint;
  UINT64  Mpidr;
  UINT32  BspStatus;
  UINT32  ApStatus;
} BSP_TO_AP_MAILBOX;

typedef
EFI_STATUS
(EFIAPI *CIX_MP_SERVICES_WAIT_AP_FINISHED)(
  IN UINTN  CoreMask
  );

typedef
EFI_STATUS
(EFIAPI *CIX_MP_SERVICES_WAIT_ALL_APS_FINISHED)(
  VOID
  );

typedef struct {
  EFI_MP_SERVICES_PROTOCOL               Protocol;
  CIX_MP_SERVICES_WAIT_AP_FINISHED       WaitApFinished;
  CIX_MP_SERVICES_WAIT_ALL_APS_FINISHED  WaitAllApsFinished;
} CIX_MP_SERVICES_PROTOCOL_EXT;

STATIC_ASSERT (sizeof (CPU_AP_DATA) == 0x80, "CPU_AP_DATA size mismatch");
STATIC_ASSERT (sizeof (CPU_MP_DATA) == 0x78, "CPU_MP_DATA size mismatch");
STATIC_ASSERT (sizeof (BSP_TO_AP_MAILBOX) == 0x18, "BSP_TO_AP_MAILBOX size mismatch");

extern VOID EFIAPI ApEntryPoint (VOID);

//
// Referenced by AArch64 assembly trampoline (ApEntryPoint).
//
UINT64  *gProcessorIDs = NULL;
UINTN   gApStacksBase  = 0;

STATIC CPU_MP_DATA      mCpuMpData;
STATIC volatile UINT32  mRunningCpuMask = 0;

STATIC CIX_MP_SERVICES_PROTOCOL_EXT  mMpServicesProtocol;

/**
  Execute CIX Sky1 SiP PI test SMC (0xC200000E) and log EL3 register state.
**/
STATIC
VOID
SiPPiTest (
  VOID
  )
{
  ARM_SMC_ARGS  SmcArgs;

  ZeroMem (&SmcArgs, sizeof (SmcArgs));
  SmcArgs.Arg0 = CIX_SIP_PI_TEST_SMC_ID;
  ArmCallSmc (&SmcArgs);

  DEBUG ((
    DEBUG_ERROR,
    "SiP_PI_Test(MPIDR:%lx, ACTLR_EL3:%lx, MDCR_EL3:%lx, SMC_CALL_STA:%r)\n",
    ArmReadMpidr (),
    SmcArgs.Arg1,
    SmcArgs.Arg2,
    SmcArgs.Arg0
    ));
}

/**
  Identify the caller's processor number.

  @param[in]  This             A pointer to the EFI_MP_SERVICES_PROTOCOL instance.
  @param[out] ProcessorNumber  Pointer to the handle number of the calling processor.

  @retval EFI_SUCCESS            The current processor handle number was returned.
  @retval EFI_INVALID_PARAMETER  ProcessorNumber is NULL.
  @retval EFI_NOT_FOUND          The calling processor's MPIDR was not found.
**/
EFI_STATUS
EFIAPI
ArmPsciMpWhoAmI (
  IN  EFI_MP_SERVICES_PROTOCOL  *This,
  OUT UINTN                     *ProcessorNumber
  )
{
  UINT64  Mpidr;
  UINTN   Index;

  if (ProcessorNumber == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Mpidr = ArmReadMpidr () & ARM_MPIDR_AFFINITY_MASK;

  for (Index = 0; Index < mCpuMpData.NumberOfProcessors; Index++) {
    if (Mpidr == gProcessorIDs[Index]) {
      *ProcessorNumber = Index;
      return EFI_SUCCESS;
    }
  }

  //
  // Safety fix vs stock: return EFI_NOT_FOUND rather than leaving
  // *ProcessorNumber uninitialized and returning EFI_SUCCESS.
  //
  return EFI_NOT_FOUND;
}

/**
  Checks if the calling processor is the BSP.

  @retval TRUE   The calling processor is the BSP.
  @retval FALSE  The calling processor is an AP (or could not be identified).
**/
STATIC
BOOLEAN
IsCurrentProcessorBSP (
  VOID
  )
{
  EFI_STATUS  Status;
  UINTN       ProcessorNumber;

  Status = ArmPsciMpWhoAmI (&mMpServicesProtocol.Protocol, &ProcessorNumber);
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  return ((mCpuMpData.CpuData[ProcessorNumber].Info.StatusFlag & PROCESSOR_AS_BSP_BIT) != 0);
}

/**
  Get the number of logical processors and enabled processors in the system.

  @param[in]  This                       Pointer to EFI_MP_SERVICES_PROTOCOL.
  @param[out] NumberOfProcessors         Total number of logical processors.
  @param[out] NumberOfEnabledProcessors  Number of enabled logical processors.

  @retval EFI_SUCCESS            Retrieved processor counts.
  @retval EFI_DEVICE_ERROR       Caller is not the BSP.
  @retval EFI_INVALID_PARAMETER  An output pointer is NULL.
**/
EFI_STATUS
EFIAPI
ArmPsciMpGetNumberOfProcessors (
  IN  EFI_MP_SERVICES_PROTOCOL  *This,
  OUT UINTN                     *NumberOfProcessors,
  OUT UINTN                     *NumberOfEnabledProcessors
  )
{
  if ((NumberOfProcessors == NULL) || (NumberOfEnabledProcessors == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (!IsCurrentProcessorBSP ()) {
    return EFI_DEVICE_ERROR;
  }

  *NumberOfProcessors        = mCpuMpData.NumberOfProcessors;
  *NumberOfEnabledProcessors = mCpuMpData.NumberOfEnabledProcessors;
  return EFI_SUCCESS;
}

/**
  Get detailed MP-related information on the requested processor.

  @param[in]  This                 Pointer to EFI_MP_SERVICES_PROTOCOL.
  @param[in]  ProcessorNumber      Handle number of the processor (may include
                                   CPU_V2_EXTENDED_TOPOLOGY).
  @param[out] ProcessorInfoBuffer  Buffer to receive processor information.

  @retval EFI_SUCCESS            Processor information was returned.
  @retval EFI_DEVICE_ERROR       Caller is not the BSP.
  @retval EFI_INVALID_PARAMETER  ProcessorInfoBuffer is NULL.
  @retval EFI_NOT_FOUND          ProcessorNumber does not exist.
**/
EFI_STATUS
EFIAPI
ArmPsciMpGetProcessorInfo (
  IN  EFI_MP_SERVICES_PROTOCOL   *This,
  IN  UINTN                      ProcessorNumber,
  OUT EFI_PROCESSOR_INFORMATION  *ProcessorInfoBuffer
  )
{
  if (ProcessorInfoBuffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (!IsCurrentProcessorBSP ()) {
    return EFI_DEVICE_ERROR;
  }

  ProcessorNumber &= ~CPU_V2_EXTENDED_TOPOLOGY;

  if (ProcessorNumber >= mCpuMpData.NumberOfProcessors) {
    return EFI_NOT_FOUND;
  }

  CopyMem (
    ProcessorInfoBuffer,
    &mCpuMpData.CpuData[ProcessorNumber].Info,
    sizeof (EFI_PROCESSOR_INFORMATION)
    );

  return EFI_SUCCESS;
}

/**
  Startup all enabled APs (unsupported in stock Sky1 driver).
**/
EFI_STATUS
EFIAPI
ArmPsciMpStartupAllAPs (
  IN  EFI_MP_SERVICES_PROTOCOL  *This,
  IN  EFI_AP_PROCEDURE          Procedure,
  IN  BOOLEAN                   SingleThread,
  IN  EFI_EVENT                 WaitEvent OPTIONAL,
  IN  UINTN                     TimeoutInMicroSeconds,
  IN  VOID                      *ProcedureArgument OPTIONAL,
  OUT UINTN                     **FailedCpuList OPTIONAL
  )
{
  return EFI_UNSUPPORTED;
}

/**
  Switch BSP (unsupported in stock Sky1 driver).
**/
EFI_STATUS
EFIAPI
ArmPsciMpSwitchBSP (
  IN EFI_MP_SERVICES_PROTOCOL  *This,
  IN UINTN                     ProcessorNumber,
  IN BOOLEAN                   EnableOldBSP
  )
{
  return EFI_UNSUPPORTED;
}

/**
  C entry point executed on an AP after ApEntryPoint sets up the stack.

  Configures MMU and caches from the BSP's TCR/TTBR0/MAIR, runs the requested
  procedure, updates AP state and the Sky1 BSP-to-AP mailbox, and returns to
  ApEntryPoint which issues PSCI_CPU_OFF.
**/
VOID
EFIAPI
ApProcedure (
  VOID
  )
{
  EFI_STATUS                  Status;
  UINTN                       ProcessorNumber;
  CPU_AP_DATA                 *CpuData;
  EFI_AP_PROCEDURE            Procedure;
  VOID                        *ProcedureArgument;
  VOID                        *Ttbr0;
  UINTN                       Tcr;
  UINTN                       Mair;
  volatile BSP_TO_AP_MAILBOX  *Mailbox;

  Status = ArmPsciMpWhoAmI (&mMpServicesProtocol.Protocol, &ProcessorNumber);
  if (EFI_ERROR (Status)) {
    return;
  }

  CpuData           = &mCpuMpData.CpuData[ProcessorNumber];
  Procedure         = CpuData->Procedure;
  ProcedureArgument = CpuData->ProcedureArgument;
  Ttbr0             = CpuData->Ttbr0;
  Tcr               = CpuData->Tcr;
  Mair              = CpuData->Mair;

  ArmSetTCR (Tcr);
  ArmSetTTBR0 (Ttbr0);
  ArmSetMAIR (Mair);

  ArmDisableAlignmentCheck ();
  ArmEnableStackAlignmentCheck ();
  ArmEnableInstructionCache ();
  ArmEnableDataCache ();
  ArmEnableMmu ();

  if (Procedure != NULL) {
    Procedure (ProcedureArgument);
  }

  CpuData->State = CpuStateFinished;
  WriteBackDataCacheRange (CpuData, sizeof (CPU_AP_DATA));

  CpuData->State = CpuStateIdle;

  Mailbox = (volatile BSP_TO_AP_MAILBOX *)(UINTN)(BSP_TO_AP_MAILBOX_BASE +
                                                  ProcessorNumber * sizeof (BSP_TO_AP_MAILBOX));
  Mailbox->ApStatus = AP_MAILBOX_MAGIC;
}

/**
  Startup specified AP via PSCI_CPU_ON_AARCH64.

  @param[in]  This                   Pointer to EFI_MP_SERVICES_PROTOCOL.
  @param[in]  Procedure              Function to execute on the target AP.
  @param[in]  ProcessorNumber        Target processor handle number.
  @param[in]  WaitEvent              Optional event (stored in mCpuMpData.WaitEvent).
  @param[in]  TimeoutInMicroseconds  Timeout stored in CpuData->Timeout.
  @param[in]  ProcedureArgument      Optional argument passed to Procedure.
  @param[out] Finished               Optional completion flag (unused in stock).

  @retval EFI_SUCCESS            PSCI_CPU_ON succeeded for the AP.
  @retval EFI_DEVICE_ERROR       Caller is not the BSP.
  @retval EFI_INVALID_PARAMETER  Procedure is NULL, or target is BSP or disabled.
  @retval EFI_NOT_FOUND          ProcessorNumber does not exist.
  @retval EFI_NOT_READY          AP is busy or PSCI_CPU_ON failed.
**/
EFI_STATUS
EFIAPI
ArmPsciMpStartupThisAP (
  IN  EFI_MP_SERVICES_PROTOCOL  *This,
  IN  EFI_AP_PROCEDURE          Procedure,
  IN  UINTN                     ProcessorNumber,
  IN  EFI_EVENT                 WaitEvent OPTIONAL,
  IN  UINTN                     TimeoutInMicroseconds,
  IN  VOID                      *ProcedureArgument OPTIONAL,
  OUT BOOLEAN                   *Finished OPTIONAL
  )
{
  CPU_AP_DATA                 *CpuData;
  volatile BSP_TO_AP_MAILBOX  *Mailbox;
  ARM_SMC_ARGS                SmcArgs;

  if (!IsCurrentProcessorBSP ()) {
    return EFI_DEVICE_ERROR;
  }

  if (Procedure == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (ProcessorNumber >= mCpuMpData.NumberOfProcessors) {
    return EFI_NOT_FOUND;
  }

  CpuData = &mCpuMpData.CpuData[ProcessorNumber];

  if (((CpuData->Info.StatusFlag & PROCESSOR_AS_BSP_BIT) != 0) ||
      ((CpuData->Info.StatusFlag & PROCESSOR_ENABLED_BIT) == 0))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (CpuData->State != CpuStateIdle) {
    return EFI_NOT_READY;
  }

  SiPPiTest ();

  CpuData->Procedure         = Procedure;
  CpuData->ProcedureArgument = ProcedureArgument;
  CpuData->Timeout           = TimeoutInMicroseconds;

  mCpuMpData.FinishCount = 0;
  mCpuMpData.StartCount  = 1;
  CpuData->State         = CpuStateBusy;

  Mailbox = (volatile BSP_TO_AP_MAILBOX *)(UINTN)(BSP_TO_AP_MAILBOX_BASE +
                                                  ProcessorNumber * sizeof (BSP_TO_AP_MAILBOX));
  Mailbox->EntryPoint = (UINT64)(UINTN)ApProcedure;
  Mailbox->Mpidr      = gProcessorIDs[ProcessorNumber];
  *(volatile UINT64 *)&Mailbox->BspStatus = BSP_MAILBOX_MAGIC;

  CpuData->ProcessorNumber = ProcessorNumber;
  CpuData->Tcr             = ArmGetTCR ();
  CpuData->Mair            = ArmGetMAIR ();
  CpuData->Ttbr0           = ArmGetTTBR0BaseAddress ();

  WriteBackDataCacheRange (CpuData, sizeof (CPU_AP_DATA));

  ZeroMem (&SmcArgs, sizeof (SmcArgs));
  SmcArgs.Arg0 = ARM_SMC_ID_PSCI_CPU_ON_AARCH64;
  SmcArgs.Arg1 = gProcessorIDs[ProcessorNumber];
  SmcArgs.Arg2 = (UINTN)ApEntryPoint;

  ArmCallSmc (&SmcArgs);

  if ((INTN)SmcArgs.Arg0 == ARM_SMC_PSCI_RET_ALREADY_ON) {
    CpuData->State = CpuStateIdle;
    return EFI_NOT_READY;
  }

  if ((INTN)SmcArgs.Arg0 != ARM_SMC_PSCI_RET_SUCCESS) {
    DEBUG ((DEBUG_ERROR, "PSCI_CPU_ON call failed: %d\n", SmcArgs.Arg0));
    CpuData->State = CpuStateIdle;
    return EFI_NOT_READY;
  }

  mCpuMpData.WaitEvent = WaitEvent;
  if (ProcessorNumber < 32) {
    mRunningCpuMask |= (1U << ProcessorNumber);
  }

  return EFI_SUCCESS;
}

/**
  Enable or disable an AP.

  @param[in] This             Pointer to EFI_MP_SERVICES_PROTOCOL.
  @param[in] ProcessorNumber  Target AP handle number.
  @param[in] EnableAP         TRUE to enable, FALSE to disable.
  @param[in] HealthFlag       Optional health status flag.

  @retval EFI_SUCCESS            AP enabled/disabled state updated.
  @retval EFI_DEVICE_ERROR       Caller is not the BSP.
  @retval EFI_NOT_FOUND          ProcessorNumber does not exist.
  @retval EFI_INVALID_PARAMETER  ProcessorNumber specifies the BSP.
  @retval EFI_UNSUPPORTED        AP is not idle.
**/
EFI_STATUS
EFIAPI
ArmPsciMpEnableDisableAP (
  IN EFI_MP_SERVICES_PROTOCOL  *This,
  IN UINTN                     ProcessorNumber,
  IN BOOLEAN                   EnableAP,
  IN UINT32                    *HealthFlag OPTIONAL
  )
{
  CPU_AP_DATA  *CpuData;
  UINT32       StatusFlag;

  if (!IsCurrentProcessorBSP ()) {
    return EFI_DEVICE_ERROR;
  }

  //
  // Safety fix vs stock: validate ProcessorNumber before dereferencing CpuData.
  //
  if (ProcessorNumber >= mCpuMpData.NumberOfProcessors) {
    return EFI_NOT_FOUND;
  }

  CpuData    = &mCpuMpData.CpuData[ProcessorNumber];
  StatusFlag = CpuData->Info.StatusFlag;

  if ((StatusFlag & PROCESSOR_AS_BSP_BIT) != 0) {
    return EFI_INVALID_PARAMETER;
  }

  if (CpuData->State != CpuStateIdle) {
    return EFI_UNSUPPORTED;
  }

  if (EnableAP) {
    if ((StatusFlag & PROCESSOR_ENABLED_BIT) == 0) {
      mCpuMpData.NumberOfEnabledProcessors++;
    }

    StatusFlag |= PROCESSOR_ENABLED_BIT;
  } else {
    if ((StatusFlag & PROCESSOR_ENABLED_BIT) != 0) {
      mCpuMpData.NumberOfEnabledProcessors--;
    }

    StatusFlag &= ~PROCESSOR_ENABLED_BIT;
  }

  if (HealthFlag != NULL) {
    StatusFlag = (StatusFlag & ~PROCESSOR_HEALTH_STATUS_BIT) |
                 (*HealthFlag & PROCESSOR_HEALTH_STATUS_BIT);
  }

  CpuData->Info.StatusFlag = StatusFlag;
  return EFI_SUCCESS;
}

/**
  CIX Sky1 vendor extension (protocol slot 7, offset +0x38):
  Wait until all APs specified in CoreMask return to CpuStateIdle.

  @param[in] CoreMask  Bitmask of processor indices to wait for.

  @retval EFI_SUCCESS  All selected processors are idle.
**/
EFI_STATUS
EFIAPI
ArmPsciMpWaitApFinished (
  IN UINTN  CoreMask
  )
{
  UINTN  Index;

  for (Index = 0; Index < mCpuMpData.NumberOfProcessors; Index++) {
    if ((Index >= 32) || ((CoreMask & (UINTN)(INTN)(1 << Index)) == 0)) {
      continue;
    }

    while (mCpuMpData.CpuData[Index].State != CpuStateIdle) {
      MicroSecondDelay (10);
    }
  }

  return EFI_SUCCESS;
}

/**
  CIX Sky1 vendor extension (protocol slot 8, offset +0x40):
  Wait until mRunningCpuMask becomes zero.

  @retval EFI_SUCCESS  mRunningCpuMask is zero.
**/
EFI_STATUS
EFIAPI
ArmPsciMpWaitAllApsFinished (
  VOID
  )
{
  while (mRunningCpuMask != 0) {
  }

  return EFI_SUCCESS;
}

STATIC CIX_MP_SERVICES_PROTOCOL_EXT  mMpServicesProtocol = {
  {
    ArmPsciMpGetNumberOfProcessors,
    ArmPsciMpGetProcessorInfo,
    ArmPsciMpStartupAllAPs,
    ArmPsciMpStartupThisAP,
    ArmPsciMpSwitchBSP,
    ArmPsciMpEnableDisableAP,
    ArmPsciMpWhoAmI
  },
  ArmPsciMpWaitApFinished,
  ArmPsciMpWaitAllApsFinished
};

/**
  Entry point of ArmPsciMpServicesDxe.

  @param[in] ImageHandle  Handle for this image.
  @param[in] SystemTable  Pointer to the EFI System Table.

  @retval EFI_SUCCESS           Protocol installed successfully.
  @retval EFI_NOT_FOUND         Uniprocessor system (only 1 CPU reported).
  @retval EFI_OUT_OF_RESOURCES  Failed to allocate MP tables or AP stacks.
**/
EFI_STATUS
EFIAPI
ArmPsciMpServicesDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                 Status;
  EFI_LOADED_IMAGE_PROTOCOL  *LoadedImage;
  EFI_HOB_GUID_TYPE          *GuidHob;
  ARM_CORE_INFO              *ArmCoreInfoTable;
  UINTN                      NumberOfProcessors;
  UINTN                      Pages;
  UINTN                      NumberOfBytes;
  PHYSICAL_ADDRESS           DeviceAddress;
  VOID                       *Mapping;
  UINTN                      Index;
  UINT64                     CurrentMpidr;
  UINT64                     CoreMpidr;
  BOOLEAN                    IsBsp;
  CPU_AP_DATA                *CpuData;
  EFI_HANDLE                 Handle;

  SiPPiTest ();

  DEBUG ((DEBUG_INFO, "Init MP services\n"));

  Status = gBS->HandleProtocol (
                  ImageHandle,
                  &gEfiLoadedImageProtocolGuid,
                  (VOID **)&LoadedImage
                  );
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  WriteBackDataCacheRange (LoadedImage->ImageBase, LoadedImage->ImageSize);

  ArmCoreInfoTable = NULL;
  GuidHob          = GetFirstGuidHob (&gArmMpCoreInfoGuid);
  if (GuidHob != NULL) {
    ArmCoreInfoTable   = (ARM_CORE_INFO *)GET_GUID_HOB_DATA (GuidHob);
    NumberOfProcessors = GET_GUID_HOB_DATA_SIZE (GuidHob) / sizeof (ARM_CORE_INFO);
  } else {
    NumberOfProcessors = 1;
  }

  DEBUG ((DEBUG_INFO, "HOB reports %d CPUs\n", NumberOfProcessors));

  if (NumberOfProcessors == 1) {
    DEBUG ((DEBUG_WARN, "Trying to use EFI_MP_SERVICES_PROTOCOL on a UP system\n"));
    return EFI_NOT_FOUND;
  }

  ZeroMem (&mCpuMpData, sizeof (CPU_MP_DATA));
  mCpuMpData.NumberOfProcessors        = NumberOfProcessors;
  mCpuMpData.NumberOfEnabledProcessors = NumberOfProcessors;

  Pages  = EFI_SIZE_TO_PAGES (NumberOfProcessors * sizeof (CPU_AP_DATA));
  Status = DmaAllocateBuffer (
             EfiBootServicesData,
             Pages,
             (VOID **)&mCpuMpData.CpuData
             );
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  NumberOfBytes = NumberOfProcessors * sizeof (CPU_AP_DATA);
  Status        = DmaMap (
                    MapOperationBusMasterCommonBuffer,
                    mCpuMpData.CpuData,
                    &NumberOfBytes,
                    &DeviceAddress,
                    &Mapping
                    );
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    DmaFreeBuffer (Pages, mCpuMpData.CpuData);
    return Status;
  }

  gProcessorIDs = AllocatePool ((NumberOfProcessors + 1) * sizeof (UINT64));
  ASSERT (gProcessorIDs != NULL);
  if (gProcessorIDs == NULL) {
    DmaUnmap (Mapping);
    DmaFreeBuffer (Pages, mCpuMpData.CpuData);
    return EFI_OUT_OF_RESOURCES;
  }

  gApStacksBase = (UINTN)AllocatePages (
                           EFI_SIZE_TO_PAGES (NumberOfProcessors * AP_STACK_SIZE)
                           );
  ASSERT (gApStacksBase != 0);
  if (gApStacksBase == 0) {
    FreePool (gProcessorIDs);
    gProcessorIDs = NULL;
    DmaUnmap (Mapping);
    DmaFreeBuffer (Pages, mCpuMpData.CpuData);
    return EFI_OUT_OF_RESOURCES;
  }

  for (Index = 0; Index < NumberOfProcessors; Index++) {
    CurrentMpidr = ArmReadMpidr () & ARM_MPIDR_AFFINITY_MASK;
    CoreMpidr    = ArmCoreInfoTable[Index].Mpidr;
    CpuData      = &mCpuMpData.CpuData[Index];

    CpuData->Info.ProcessorId = CoreMpidr & ARM_MPIDR_AFFINITY_MASK;
    //
    // Safety fix vs stock: mask CoreMpidr affinity bits when matching BSP so
    // non-affinity flags (such as MT bit) in the HOB do not break BSP detection.
    //
    IsBsp = (CurrentMpidr == CpuData->Info.ProcessorId);

    CpuData->Info.StatusFlag = PROCESSOR_ENABLED_BIT | PROCESSOR_HEALTH_STATUS_BIT;
    if (IsBsp) {
      CpuData->Info.StatusFlag |= PROCESSOR_AS_BSP_BIT;
    }

    if ((CoreMpidr & ARM_MPIDR_MT_BIT) != 0) {
      CpuData->Info.Location.Package = (UINT32)GET_MPIDR_AFF2 (CoreMpidr);
      CpuData->Info.Location.Core    = (UINT32)GET_MPIDR_AFF1 (CoreMpidr);
      CpuData->Info.Location.Thread  = (UINT32)GET_MPIDR_AFF0 (CoreMpidr);
    } else {
      CpuData->Info.Location.Package = (UINT32)GET_MPIDR_AFF1 (CoreMpidr);
      CpuData->Info.Location.Core    = (UINT32)GET_MPIDR_AFF0 (CoreMpidr);
      CpuData->Info.Location.Thread  = 0;
    }

    CpuData->Info.ExtendedInformation.Location2.Package = 0;
    CpuData->Info.ExtendedInformation.Location2.Module  = 0;
    CpuData->Info.ExtendedInformation.Location2.Tile    = 0;
    CpuData->Info.ExtendedInformation.Location2.Die     = CpuData->Info.Location.Package;
    CpuData->Info.ExtendedInformation.Location2.Core    = CpuData->Info.Location.Core;
    CpuData->Info.ExtendedInformation.Location2.Thread  = CpuData->Info.Location.Thread;

    CpuData->State             = IsBsp ? CpuStateBusy : CpuStateIdle;
    CpuData->Procedure         = NULL;
    CpuData->ProcedureArgument = NULL;

    gProcessorIDs[Index] = CpuData->Info.ProcessorId;
  }

  gProcessorIDs[NumberOfProcessors] = MAX_UINT64;

  WriteBackDataCacheRange (&gProcessorIDs, sizeof (gProcessorIDs));
  WriteBackDataCacheRange (&gApStacksBase, sizeof (gApStacksBase));
  WriteBackDataCacheRange (gProcessorIDs, (NumberOfProcessors + 1) * sizeof (UINT64));

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiMpServiceProtocolGuid,
                  &mMpServicesProtocol,
                  NULL
                  );
  ASSERT_EFI_ERROR (Status);

  return Status;
}
