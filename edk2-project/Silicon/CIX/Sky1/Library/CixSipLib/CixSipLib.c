/** @file
  Open-source CIX Sky1 SiP SMC library.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Library/ArmSmcLib.h>
#include <Library/CixSipLib.h>

#define CIX_SIP_PDC_SET_WAKEUP_CMD  2

/**
  Configure wakeup source via TF-A SiP SMC.

  @param[in] Source  Wakeup IRQ source number.
  @param[in] On      TRUE to enable wakeup, FALSE to disable.
**/
VOID
WakeupCfg (
  IN UINT32   Source,
  IN BOOLEAN  On
  )
{
  ARM_SMC_ARGS  SmcArgs;

  SmcArgs.Arg0 = CIX_SIP_SVC_PDC_SET_WAKEUP;
  SmcArgs.Arg1 = CIX_SIP_PDC_SET_WAKEUP_CMD;
  SmcArgs.Arg2 = (UINTN)Source;
  SmcArgs.Arg3 = (UINTN)On;
  ArmCallSmc (&SmcArgs);
}
