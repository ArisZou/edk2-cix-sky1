/** @file
  AArch64 PSCI secondary core entry trampoline.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <AsmMacroIoLibV8.h>

ASM_FUNC(SecondaryCoreEntryAsm)
  ldr   x1, [x0]
  mov   sp, x1
  bl    SecondaryCoreEntry
0:
  wfi
  b     0b
