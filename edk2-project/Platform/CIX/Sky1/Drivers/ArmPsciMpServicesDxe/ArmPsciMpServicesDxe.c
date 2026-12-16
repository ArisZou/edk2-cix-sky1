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

#define AP_STACK_SIZE         0x2000

#pragma pack(1)
typedef struct {
  VOID                       *StackTop;
  EFI_PROCESSOR_INFORMATION  Info;
  volatile UINT32            State;
  EFI_AP_PROCEDURE           Procedure;
  VOID                       *ProcedureArgument;
  EFI_EVENT                  WaitEvent;
  UINT8                      *Stack;
  UINT64                     *FinishedCount;
  BOOLEAN                    *FailedFlag;
  volatile UINT32            SpinLock;
} CPU_MP_DATA;
#pragma pack()

STATIC CPU_MP_DATA                *mCpuData = NULL;
STATIC UINT64                     *mMpIdrList = NULL;
STATIC UINTN                      mNumCpus = 1;
STATIC UINTN                      mNumEnabledProcessors = 1;
STATIC UINTN                      mBspIndex = 0;
STATIC EFI_MP_SERVICES_PROTOCOL   mMpServicesProtocol;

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
    while (ApData->State != CPU_STATE_BUSY) {
      ArmCallWFE ();
    }

    Procedure = ApData->Procedure;
    Argument  = ApData->ProcedureArgument;

    if (Procedure != NULL) {
      Procedure (Argument);
    }

    if (ApData->WaitEvent != NULL) {
      gBS->SignalEvent (ApData->WaitEvent);
    }

    if (ApData->FinishedCount != NULL) {
      (*ApData->FinishedCount)++;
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
  UINT64      FinishedCount;
  UINTN       ExpectedCount;
  UINT64      WaitTicks;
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
    if (mCpuData[Index].State == CPU_STATE_BUSY) {
      return EFI_NOT_READY;
    }
  }

  FinishedCount = 0;
  ExpectedCount = 0;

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
    mCpuData[Index].WaitEvent         = WaitEvent;
    mCpuData[Index].FinishedCount     = &FinishedCount;
    ArmDataMemoryBarrier ();
    mCpuData[Index].State = CPU_STATE_BUSY;
    ArmDataMemoryBarrier ();
    ArmCallSEV ();

    if (SingleThread) {
      while (mCpuData[Index].State == CPU_STATE_BUSY) {
        MicroSecondDelay (10);
      }
    }
  }

  if (WaitEvent != NULL) {
    return EFI_SUCCESS;
  }

  // Synchronous wait
  StartTicks = GetPerformanceCounter ();
  WaitTicks  = MicroSecondDelay (TimeoutInMicroSeconds);

  while (FinishedCount < ExpectedCount) {
    if (TimeoutInMicroSeconds != 0) {
      if ((GetPerformanceCounter () - StartTicks) >= WaitTicks) {
        Status = EFI_TIMEOUT;
        goto Exit;
      }
    }
    MicroSecondDelay (10);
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
  UINT64  WaitTicks;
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

  if (mCpuData[ProcessorNumber].State == CPU_STATE_BUSY) {
    return EFI_NOT_READY;
  }

  if (Finished != NULL) {
    *Finished = FALSE;
  }

  mCpuData[ProcessorNumber].Procedure         = Procedure;
  mCpuData[ProcessorNumber].ProcedureArgument = ProcedureArgument;
  mCpuData[ProcessorNumber].WaitEvent         = WaitEvent;
  mCpuData[ProcessorNumber].FinishedCount     = NULL;
  ArmDataMemoryBarrier ();
  mCpuData[ProcessorNumber].State = CPU_STATE_BUSY;
  ArmDataMemoryBarrier ();
  ArmCallSEV ();

  if (WaitEvent != NULL) {
    return EFI_SUCCESS;
  }

  StartTicks = GetPerformanceCounter ();
  WaitTicks  = MicroSecondDelay (TimeoutInMicroSeconds);

  while (mCpuData[ProcessorNumber].State == CPU_STATE_BUSY) {
    if (TimeoutInMicroSeconds != 0) {
      if ((GetPerformanceCounter () - StartTicks) >= WaitTicks) {
        return EFI_TIMEOUT;
      }
    }
    MicroSecondDelay (10);
  }

  if (Finished != NULL) {
    *Finished = TRUE;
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

  GuidHob = GetFirstGuidHob (&gArmMpCoreInfoGuid);
  if (GuidHob != NULL) {
    ArmCoreInfo = (ARM_CORE_INFO *)GET_GUID_HOB_DATA (GuidHob);
    mNumCpus    = GET_GUID_HOB_DATA_SIZE (GuidHob) / sizeof (ARM_CORE_INFO);
  } else {
    ArmCoreInfo = NULL;
    mNumCpus    = 1;
  }

  mMpIdrList = AllocateZeroPool (mNumCpus * sizeof (UINT64));
  mCpuData   = AllocateZeroPool (mNumCpus * sizeof (CPU_MP_DATA));
  if ((mMpIdrList == NULL) || (mCpuData == NULL)) {
    return EFI_OUT_OF_RESOURCES;
  }

  CurrentMpIdr = ArmReadMpidr () & 0xFF00FFFFFFULL;
  mNumEnabledProcessors = mNumCpus;

  for (Index = 0; Index < mNumCpus; Index++) {
    if (ArmCoreInfo != NULL) {
      mMpIdrList[Index] = ArmCoreInfo[Index].Mpidr & 0xFF00FFFFFFULL;
    } else {
      mMpIdrList[Index] = CurrentMpIdr;
    }

    mCpuData[Index].Info.ProcessorId = Index;
    mCpuData[Index].Info.StatusFlag  = PROCESSOR_ENABLED_BIT | PROCESSOR_HEALTH_STATUS_BIT;
    mCpuData[Index].Info.Location.Package = (UINT32)((mMpIdrList[Index] >> 16) & 0xFF);
    mCpuData[Index].Info.Location.Core    = (UINT32)((mMpIdrList[Index] >> 8) & 0xFF);
    mCpuData[Index].Info.Location.Thread  = (UINT32)(mMpIdrList[Index] & 0xFF);
    mCpuData[Index].State = CPU_STATE_READY;

    if (mMpIdrList[Index] == CurrentMpIdr) {
      mBspIndex = Index;
      mCpuData[Index].Info.StatusFlag |= PROCESSOR_AS_BSP_BIT;
    } else {
      mCpuData[Index].Stack = AllocatePages (EFI_SIZE_TO_PAGES (AP_STACK_SIZE));
      if (mCpuData[Index].Stack != NULL) {
        extern VOID EFIAPI SecondaryCoreEntryAsm (VOID);
        mCpuData[Index].StackTop = mCpuData[Index].Stack + AP_STACK_SIZE;
        WriteBackDataCacheRange (mMpIdrList, mNumCpus * sizeof (UINT64));
        WriteBackDataCacheRange (&mCpuData[Index], sizeof (CPU_MP_DATA));
        // Power on secondary core via PSCI
        Status = PsciCpuOn (
                   mMpIdrList[Index],
                   (UINT64)SecondaryCoreEntryAsm,
                   (UINT64)&mCpuData[Index]
                   );
        if (EFI_ERROR (Status)) {
          DEBUG ((DEBUG_WARN, "Failed to power on CPU %lu: %r\n", Index, Status));
        }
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

  return Status;
}
