/** @file
  AArch64 PSCI secondary core entry trampoline.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  Copyright (c) 2022, Qualcomm Innovation Center, Inc. All rights reserved.<BR>
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <AsmMacroIoLibV8.h>
#include <IndustryStandard/ArmStdSmc.h>

#define AP_STACK_SIZE           0x1000
#define CIX_SIP_PI_TEST_SMC_ID  0xC200000E

ASM_FUNC(ApEntryPoint)
  // Execute CIX Sky1 SiP PI test SMC on AP bringup (matches stock 0x3e00..0x3e04)
  MOV32 (w0, CIX_SIP_PI_TEST_SMC_ID)
  mov   x1, xzr
  mov   x2, xzr
  mov   x3, xzr
  smc   #0

  // Read MPIDR_EL1 affinity bits (Aff3..Aff0: mask 0xFF00FFFFFF)
  mrs   x0, mpidr_el1
  and   x0, x0, #0xffffffff00ffffff
  and   x0, x0, #0xffffffffff

  // Scan gProcessorIDs[] (terminated by MAX_UINT64) for matching MPIDR
  adrp  x1, ASM_PFX(gProcessorIDs)
  ldr   x1, [x1, :lo12:ASM_PFX(gProcessorIDs)]
  mov   x2, #0
1:
  ldr   x3, [x1, x2, lsl #3]
  cmn   x3, #1
  b.eq  2f
  add   x2, x2, #1
  cmp   x0, x3
  b.ne  1b

  // Compute top of per-AP stack: gApStacksBase + (Index + 1) * AP_STACK_SIZE
  adrp  x0, ASM_PFX(gApStacksBase)
  ldr   x0, [x0, :lo12:ASM_PFX(gApStacksBase)]
  mov   x1, #AP_STACK_SIZE
  mul   x3, x2, x1
  add   sp, x0, x3
  mov   x29, xzr

  bl    ASM_PFX(ApProcedure)

2:
  // Power off this AP via PSCI_CPU_OFF
  MOV32 (w0, ARM_SMC_ID_PSCI_CPU_OFF)
  smc   #0
  b     .
