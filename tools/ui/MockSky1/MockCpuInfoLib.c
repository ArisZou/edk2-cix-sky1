/** @file
  QEMU-only CpuInfoLib stub.  Reports a 12-core Sky1-like topology without
  querying SCMI or hardware.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/CpuInfoLib.h>

#define MOCK_CPU_CORE_NUM  12

VOID
EFIAPI
GetCpuBootCoreId (
  IN OUT UINT8  *CpuBootCoreId
  )
{
  if (CpuBootCoreId != NULL) {
    *CpuBootCoreId = 0;
  }
}

VOID
EFIAPI
GetCpuCoreMask (
  IN OUT UINT32  *CpuCoreMask,
  OUT    UINT32  *MaxCpuCoreNum
  )
{
  if (CpuCoreMask != NULL) {
    *CpuCoreMask = (1U << MOCK_CPU_CORE_NUM) - 1U;
  }

  if (MaxCpuCoreNum != NULL) {
    *MaxCpuCoreNum = MOCK_CPU_CORE_NUM;
  }
}

VOID
EFIAPI
GetValidCpuCoreNum (
  IN OUT UINT8  *ValidCpuCoreNum
  )
{
  if (ValidCpuCoreNum != NULL) {
    *ValidCpuCoreNum = MOCK_CPU_CORE_NUM;
  }
}

VOID
EFIAPI
GetCpuShareInfo (
  IN OUT UINT32  *CpuShareInfo
  )
{
  if (CpuShareInfo != NULL) {
    *CpuShareInfo = 0;
  }
}

EFI_STATUS
EFIAPI
GetCpuCorePerfDomainId (
  IN     UINT32  CpuCoreId,
  IN OUT UINT32  *DomainId
  )
{
  (VOID)CpuCoreId;
  if (DomainId != NULL) {
    *DomainId = 0;
  }

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
GetPerfDomainLevelArra (
  IN     UINT32                  DomainId,
  IN OUT SCMI_PERFORMANCE_LEVEL  **LevelArra,
  IN OUT UINT32                  *NumLevels
  )
{
  (VOID)DomainId;
  if (LevelArra != NULL) {
    *LevelArra = NULL;
  }

  if (NumLevels != NULL) {
    *NumLevels = 0;
  }

  return EFI_NOT_FOUND;
}

UINTN
EFIAPI
GetMaxCpuFreq (
  VOID
  )
{
  return 2400000000ULL;
}

UINTN
EFIAPI
GetCurrentCpuFreq (
  VOID
  )
{
  return 2400000000ULL;
}

EFI_STATUS
EFIAPI
GetCpuTopology (
  CpuTopology  **CpuTopo
  )
{
  if (CpuTopo != NULL) {
    *CpuTopo = NULL;
  }

  return EFI_NOT_FOUND;
}
