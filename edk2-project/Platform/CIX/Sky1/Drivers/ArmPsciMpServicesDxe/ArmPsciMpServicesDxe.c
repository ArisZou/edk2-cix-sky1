/** @file
  ARM MP Services Protocol implementation using PSCI CPU_ON.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/ArmLib.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <IndustryStandard/ArmStdSmc.h>
#include <Protocol/MpService.h>
#include <Guid/ArmMpCoreInfo.h>

#define CPU_STATE_READY       0
#define CPU_STATE_BUSY        1
#define CPU_STATE_FINISHED    2
#define CPU_STATE_SHUTDOWN    3
#define CPU_STATE_OFF         4

#define AP_STACK_SIZE         0x2000

typedef struct {
  VOID                       *StackTop;
  EFI_PROCESSOR_INFORMATION  Info;
  volatile UINT32            State;
  EFI_AP_PROCEDURE           Procedure;
  VOID                       *ProcedureArgument;
  UINT8                      *Stack;
  volatile UINT64            *FinishedCount;
  BOOLEAN                    Started;
} __attribute__((aligned(64))) CPU_MP_DATA;

STATIC CPU_MP_DATA                *mCpuData = NULL;
STATIC UINT64                     *mMpIdrList = NULL;
STATIC UINTN                      mNumCpus = 1;
STATIC UINTN                      mNumEnabledProcessors = 1;
STATIC UINTN                      mBspIndex = 0;
STATIC EFI_MP_SERVICES_PROTOCOL   mMpServicesProtocol;
STATIC volatile UINT64            mFinishedCount __attribute__((aligned(64))) = 0;

/**
  Worker function executing on AP.
**/
VOID
EFIAPI
ApProcedureRunner (
  IN UINTN  ProcessorNumber
  )
{
  CPU_MP_DATA       *ApData;
  EFI_AP_PROCEDURE  Procedure;
  VOID              *Argument;

  ApData = &mCpuData[ProcessorNumber];

  while (TRUE) {
    while ((ApData->State != CPU_STATE_BUSY) && (ApData->State != CPU_STATE_SHUTDOWN)) {
      ArmCallWFE ();
    }

    if (ApData->State == CPU_STATE_SHUTDOWN) {
      ARM_SMC_ARGS  SmcArgs;

      ApData->State = CPU_STATE_OFF;
      ArmDataMemoryBarrier ();
      ArmCallSEV ();

      ZeroMem (&SmcArgs, sizeof (SmcArgs));
      SmcArgs.Arg0 = ARM_SMC_ID_PSCI_CPU_OFF;
      ArmCallSmc (&SmcArgs);
      while (TRUE) {
        ArmCallWFI ();
      }
    }

    Procedure = ApData->Procedure;
    Argument  = ApData->ProcedureArgument;

    if (Procedure != NULL) {
      Procedure (Argument);
    }

    if (ApData->FinishedCount != NULL) {
      __atomic_add_fetch (ApData->FinishedCount, 1, __ATOMIC_SEQ_CST);
    }

    ApData->Procedure         = NULL;
    ApData->ProcedureArgument = NULL;
    ArmDataMemoryBarrier ();
    ApData->State = CPU_STATE_FINISHED;
    ArmDataMemoryBarrier ();
    ArmCallSEV ();
  }
}

/**
  Secondary Core entry trampoline point.
**/
VOID
EFIAPI
SecondaryCoreEntry (
  VOID
  )
{
  UINT64  CurrentMpIdr;
  UINTN   Index;

  CurrentMpIdr = ArmReadMpidr () & 0xFF00FFFFFFULL;

  for (Index = 0; Index < mNumCpus; Index++) {
    if ((mMpIdrList[Index] & 0xFF00FFFFFFULL) == CurrentMpIdr) {
      ApProcedureRunner (Index);
      break;
    }
  }

  while (TRUE) {
    ArmCallWFI ();
  }
}

/**
  Wakeup AP via PSCI CPU_ON SMC.
**/
STATIC
EFI_STATUS
PsciCpuOn (
  IN UINT64  TargetCpuMpIdr,
  IN UINT64  EntryPoint,
  IN UINT64  Context
  )
{
  ARM_SMC_ARGS  SmcArgs;

  ZeroMem (&SmcArgs, sizeof (SmcArgs));
  SmcArgs.Arg0 = ARM_SMC_ID_PSCI_CPU_ON_AARCH64;
  SmcArgs.Arg1 = TargetCpuMpIdr;
  SmcArgs.Arg2 = EntryPoint;
  SmcArgs.Arg3 = Context;

  ArmCallSmc (&SmcArgs);

  if (((INT64)SmcArgs.Arg0 == ARM_SMC_PSCI_RET_SUCCESS) ||
      ((INT64)SmcArgs.Arg0 == ARM_SMC_PSCI_RET_ALREADY_ON)) {
    return EFI_SUCCESS;
  }

  return EFI_DEVICE_ERROR;
}

/**
  Checks if the caller is the BSP.
**/
STATIC
BOOLEAN
IsBsp (
  VOID
  )
{
  UINTN       ProcessorNumber;
  EFI_STATUS  Status;

  Status = mMpServicesProtocol.WhoAmI (&mMpServicesProtocol, &ProcessorNumber);
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  return (ProcessorNumber == mBspIndex);
}

/**
  Get the number of CPUs and the number of enabled CPUs.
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

  *NumberOfProcessors        = mNumCpus;
  *NumberOfEnabledProcessors = mNumEnabledProcessors;
  return EFI_SUCCESS;
}

/**
  Get processor information.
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

  if (ProcessorNumber >= mNumCpus) {
    return EFI_NOT_FOUND;
  }

  CopyMem (ProcessorInfoBuffer, &mCpuData[ProcessorNumber].Info, sizeof (EFI_PROCESSOR_INFORMATION));
  return EFI_SUCCESS;
}

/**
  Startup all enabled APs.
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
  EFI_STATUS  Status;
  UINTN       Index;
  UINTN       ExpectedCount;
  UINT64      TimeoutNs;
  UINT64      StartTicks;

  if (!IsBsp ()) {
    return EFI_DEVICE_ERROR;
  }

  if (Procedure == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (mNumEnabledProcessors <= 1) {
    return EFI_NOT_STARTED;
  }

  // Check if any AP is busy
  for (Index = 0; Index < mNumCpus; Index++) {
    if (Index == mBspIndex) {
      continue;
    }
    if ((mCpuData[Index].Info.StatusFlag & PROCESSOR_ENABLED_BIT) == 0) {
      continue;
    }
    InvalidateDataCacheRange (&mCpuData[Index], sizeof (CPU_MP_DATA));
    if (mCpuData[Index].State == CPU_STATE_BUSY) {
      return EFI_NOT_READY;
    }
  }

  mFinishedCount = 0;
  WriteBackDataCacheRange ((VOID *)&mFinishedCount, sizeof (mFinishedCount));
  ExpectedCount = 0;
  TimeoutNs     = (UINT64)TimeoutInMicroSeconds * 1000ULL;

  for (Index = 0; Index < mNumCpus; Index++) {
    if (Index == mBspIndex) {
      continue;
    }
    if ((mCpuData[Index].Info.StatusFlag & PROCESSOR_ENABLED_BIT) == 0) {
      continue;
    }

    ExpectedCount++;
    mCpuData[Index].Procedure         = Procedure;
    mCpuData[Index].ProcedureArgument = ProcedureArgument;
    mCpuData[Index].FinishedCount     = &mFinishedCount;
    ArmDataMemoryBarrier ();
    mCpuData[Index].State = CPU_STATE_BUSY;
    ArmDataMemoryBarrier ();
    WriteBackDataCacheRange (&mCpuData[Index], sizeof (CPU_MP_DATA));
    ArmCallSEV ();

    if (SingleThread) {
      StartTicks = GetPerformanceCounter ();
      while (TRUE) {
        InvalidateDataCacheRange (&mCpuData[Index], sizeof (CPU_MP_DATA));
        if (mCpuData[Index].State != CPU_STATE_BUSY) {
          break;
        }
        if ((TimeoutInMicroSeconds != 0) &&
            (GetTimeInNanoSecond (GetPerformanceCounter () - StartTicks) >= TimeoutNs)) {
          return EFI_TIMEOUT;
        }
        MicroSecondDelay (10);
      }
    }
  }

  // Wait for APs to complete and signal WaitEvent from BSP if provided
  StartTicks = GetPerformanceCounter ();

  while (TRUE) {
    InvalidateDataCacheRange ((VOID *)&mFinishedCount, sizeof (mFinishedCount));
    if (mFinishedCount >= ExpectedCount) {
      break;
    }
    if ((TimeoutInMicroSeconds != 0) &&
        (GetTimeInNanoSecond (GetPerformanceCounter () - StartTicks) >= TimeoutNs)) {
      Status = EFI_TIMEOUT;
      goto Exit;
    }
    MicroSecondDelay (10);
  }

  if (WaitEvent != NULL) {
    gBS->SignalEvent (WaitEvent);
  }

  Status = EFI_SUCCESS;

Exit:
  return Status;
}

/**
  Startup specified AP.
**/
EFI_STATUS
EFIAPI
ArmPsciMpStartupThisAP (
  IN  EFI_MP_SERVICES_PROTOCOL  *This,
  IN  EFI_AP_PROCEDURE          Procedure,
  IN  UINTN                     ProcessorNumber,
  IN  EFI_EVENT                 WaitEvent OPTIONAL,
  IN  UINTN                     TimeoutInMicroSeconds,
  IN  VOID                      *ProcedureArgument OPTIONAL,
  OUT BOOLEAN                   *Finished OPTIONAL
  )
{
  UINT64  TimeoutNs;
  UINT64  StartTicks;

  if (!IsBsp ()) {
    return EFI_DEVICE_ERROR;
  }

  if (Procedure == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (ProcessorNumber >= mNumCpus || ProcessorNumber == mBspIndex) {
    return EFI_INVALID_PARAMETER;
  }

  if ((mCpuData[ProcessorNumber].Info.StatusFlag & PROCESSOR_ENABLED_BIT) == 0) {
    return EFI_NOT_STARTED;
  }

  InvalidateDataCacheRange (&mCpuData[ProcessorNumber], sizeof (CPU_MP_DATA));
  if (mCpuData[ProcessorNumber].State == CPU_STATE_BUSY) {
    return EFI_NOT_READY;
  }

  if (Finished != NULL) {
    *Finished = FALSE;
  }

  mCpuData[ProcessorNumber].Procedure         = Procedure;
  mCpuData[ProcessorNumber].ProcedureArgument = ProcedureArgument;
  mCpuData[ProcessorNumber].FinishedCount     = NULL;
  ArmDataMemoryBarrier ();
  mCpuData[ProcessorNumber].State = CPU_STATE_BUSY;
  ArmDataMemoryBarrier ();
  WriteBackDataCacheRange (&mCpuData[ProcessorNumber], sizeof (CPU_MP_DATA));
  ArmCallSEV ();

  TimeoutNs  = (UINT64)TimeoutInMicroSeconds * 1000ULL;
  StartTicks = GetPerformanceCounter ();

  while (TRUE) {
    InvalidateDataCacheRange (&mCpuData[ProcessorNumber], sizeof (CPU_MP_DATA));
    if (mCpuData[ProcessorNumber].State != CPU_STATE_BUSY) {
      break;
    }
    if ((TimeoutInMicroSeconds != 0) &&
        (GetTimeInNanoSecond (GetPerformanceCounter () - StartTicks) >= TimeoutNs)) {
      return EFI_TIMEOUT;
    }
    MicroSecondDelay (10);
  }

  if (Finished != NULL) {
    *Finished = TRUE;
  }

  if (WaitEvent != NULL) {
    gBS->SignalEvent (WaitEvent);
  }

  return EFI_SUCCESS;
}

/**
  Switch BSP.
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
  Enable or disable an AP.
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
  UINT32  StatusFlag;

  if (!IsBsp ()) {
    return EFI_DEVICE_ERROR;
  }

  if (ProcessorNumber >= mNumCpus) {
    return EFI_NOT_FOUND;
  }

  if (ProcessorNumber == mBspIndex) {
    return EFI_INVALID_PARAMETER;
  }

  StatusFlag = mCpuData[ProcessorNumber].Info.StatusFlag;
  if (mCpuData[ProcessorNumber].State == CPU_STATE_BUSY) {
    return EFI_NOT_READY;
  }

  if (EnableAP) {
    if ((StatusFlag & PROCESSOR_ENABLED_BIT) == 0) {
      mNumEnabledProcessors++;
    }
    StatusFlag |= PROCESSOR_ENABLED_BIT;
  } else {
    if ((StatusFlag & PROCESSOR_ENABLED_BIT) != 0) {
      mNumEnabledProcessors--;
    }
    StatusFlag &= ~PROCESSOR_ENABLED_BIT;
  }

  if (HealthFlag != NULL) {
    StatusFlag = (StatusFlag & ~PROCESSOR_HEALTH_STATUS_BIT) | (*HealthFlag & PROCESSOR_HEALTH_STATUS_BIT);
  }

  mCpuData[ProcessorNumber].Info.StatusFlag = StatusFlag;
  return EFI_SUCCESS;
}

/**
  Identify the caller's processor number.
**/
EFI_STATUS
EFIAPI
ArmPsciMpWhoAmI (
  IN  EFI_MP_SERVICES_PROTOCOL  *This,
  OUT UINTN                     *ProcessorNumber
  )
{
  UINT64  CurrentMpIdr;
  UINTN   Index;

  if (ProcessorNumber == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  CurrentMpIdr = ArmReadMpidr () & 0xFF00FFFFFFULL;

  for (Index = 0; Index < mNumCpus; Index++) {
    if ((mMpIdrList[Index] & 0xFF00FFFFFFULL) == CurrentMpIdr) {
      *ProcessorNumber = Index;
      return EFI_SUCCESS;
    }
  }

  return EFI_NOT_FOUND;
}

/**
  ExitBootServices handler to safely power off secondary APs via PSCI_CPU_OFF.
**/
STATIC
VOID
EFIAPI
ArmPsciMpExitBootServices (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINTN   Index;
  UINT64  StartTicks;
  UINT64  TimeoutNs;

  TimeoutNs = 50ULL * 1000ULL * 1000ULL; // 50 ms bounded wait

  for (Index = 0; Index < mNumCpus; Index++) {
    if ((Index == mBspIndex) || !mCpuData[Index].Started) {
      continue;
    }

    mCpuData[Index].State = CPU_STATE_SHUTDOWN;
    ArmDataMemoryBarrier ();
    WriteBackDataCacheRange (&mCpuData[Index], sizeof (CPU_MP_DATA));
  }

  ArmCallSEV ();

  for (Index = 0; Index < mNumCpus; Index++) {
    if ((Index == mBspIndex) || !mCpuData[Index].Started) {
      continue;
    }

    StartTicks = GetPerformanceCounter ();
    while (TRUE) {
      InvalidateDataCacheRange (&mCpuData[Index], sizeof (CPU_MP_DATA));
      if (mCpuData[Index].State == CPU_STATE_OFF) {
        break;
      }
      if (GetTimeInNanoSecond (GetPerformanceCounter () - StartTicks) >= TimeoutNs) {
        break;
      }
      MicroSecondDelay (10);
    }
  }
}

/**
  Entry point of ArmPsciMpServicesDxe.
**/
EFI_STATUS
EFIAPI
ArmPsciMpServicesDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                 Status;
  EFI_HOB_GUID_TYPE          *GuidHob;
  ARM_CORE_INFO              *ArmCoreInfo;
  UINTN                      Index;
  UINT64                     CurrentMpIdr;
  EFI_EVENT                  ExitBootServicesEvent;

  GuidHob = GetFirstGuidHob (&gArmMpCoreInfoGuid);
  if (GuidHob != NULL) {
    ArmCoreInfo = (ARM_CORE_INFO *)GET_GUID_HOB_DATA (GuidHob);
    mNumCpus    = GET_GUID_HOB_DATA_SIZE (GuidHob) / sizeof (ARM_CORE_INFO);
  } else {
    ArmCoreInfo = NULL;
    mNumCpus    = 1;
  }

  mMpIdrList = AllocateZeroPool (mNumCpus * sizeof (UINT64));
  mCpuData   = AllocateAlignedPages (EFI_SIZE_TO_PAGES (mNumCpus * sizeof (CPU_MP_DATA)), 64);
  if ((mMpIdrList == NULL) || (mCpuData == NULL)) {
    return EFI_OUT_OF_RESOURCES;
  }
  ZeroMem (mCpuData, mNumCpus * sizeof (CPU_MP_DATA));

  CurrentMpIdr = ArmReadMpidr () & 0xFF00FFFFFFULL;
  mNumEnabledProcessors = mNumCpus;

  for (Index = 0; Index < mNumCpus; Index++) {
    if (ArmCoreInfo != NULL) {
      mMpIdrList[Index] = ArmCoreInfo[Index].Mpidr & 0xFF00FFFFFFULL;
    } else {
      mMpIdrList[Index] = CurrentMpIdr;
    }

    mCpuData[Index].Info.ProcessorId = mMpIdrList[Index];
    mCpuData[Index].Info.StatusFlag  = PROCESSOR_ENABLED_BIT | PROCESSOR_HEALTH_STATUS_BIT;
    mCpuData[Index].Info.Location.Package = (UINT32)((mMpIdrList[Index] >> 16) & 0xFF);
    mCpuData[Index].Info.Location.Core    = (UINT32)((mMpIdrList[Index] >> 8) & 0xFF);
    mCpuData[Index].Info.Location.Thread  = (UINT32)(mMpIdrList[Index] & 0xFF);
    mCpuData[Index].State = CPU_STATE_READY;

    if (mMpIdrList[Index] == CurrentMpIdr) {
      mBspIndex = Index;
      mCpuData[Index].Info.StatusFlag |= PROCESSOR_AS_BSP_BIT;
    }
  }

  WriteBackDataCacheRange (&mNumCpus, sizeof (mNumCpus));
  WriteBackDataCacheRange (&mBspIndex, sizeof (mBspIndex));
  WriteBackDataCacheRange (mMpIdrList, mNumCpus * sizeof (UINT64));

  for (Index = 0; Index < mNumCpus; Index++) {
    if (Index == mBspIndex) {
      WriteBackDataCacheRange (&mCpuData[Index], sizeof (CPU_MP_DATA));
      continue;
    }

    mCpuData[Index].Stack = AllocatePages (EFI_SIZE_TO_PAGES (AP_STACK_SIZE));
    if (mCpuData[Index].Stack != NULL) {
      extern VOID EFIAPI SecondaryCoreEntryAsm (VOID);
      mCpuData[Index].StackTop = mCpuData[Index].Stack + AP_STACK_SIZE;
      WriteBackDataCacheRange (&mCpuData[Index], sizeof (CPU_MP_DATA));
      // Power on secondary core via PSCI
      Status = PsciCpuOn (
                 mMpIdrList[Index],
                 (UINT64)SecondaryCoreEntryAsm,
                 (UINT64)&mCpuData[Index]
                 );
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_WARN, "Failed to power on CPU %lu: %r\n", Index, Status));
      } else {
        mCpuData[Index].Started = TRUE;
      }
    }
  }

  mMpServicesProtocol.GetNumberOfProcessors = ArmPsciMpGetNumberOfProcessors;
  mMpServicesProtocol.GetProcessorInfo      = ArmPsciMpGetProcessorInfo;
  mMpServicesProtocol.StartupAllAPs         = ArmPsciMpStartupAllAPs;
  mMpServicesProtocol.StartupThisAP         = ArmPsciMpStartupThisAP;
  mMpServicesProtocol.SwitchBSP             = ArmPsciMpSwitchBSP;
  mMpServicesProtocol.EnableDisableAP       = ArmPsciMpEnableDisableAP;
  mMpServicesProtocol.WhoAmI                = ArmPsciMpWhoAmI;

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &ImageHandle,
                  &gEfiMpServiceProtocolGuid,
                  &mMpServicesProtocol,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->CreateEvent (
                  EVT_SIGNAL_EXIT_BOOT_SERVICES,
                  TPL_NOTIFY,
                  ArmPsciMpExitBootServices,
                  NULL,
                  &ExitBootServicesEvent
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "Failed to register ExitBootServices event for AP shutdown: %r\n", Status));
  }

  return EFI_SUCCESS;
}
