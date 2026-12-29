/** @file
  Open-source CIX Sky1 Shared Memory library.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Library/BaseLib.h>
#include <Library/ShMemLib.h>

SHARED_MEM_INFO  gSmemInfo[] = {
  { SMEM_INFO_SOC,            (VOID *)(UINTN)0x83E00000, 0x1000 },
  { SMEM_INFO_MEM,            (VOID *)(UINTN)0x83C00000, 0x1000 },
  { SMEM_VER_SE,              (VOID *)(UINTN)0x83E01000, 0x80   },
  { SMEM_VER_PM,              (VOID *)(UINTN)0x83E01180, 0x80   },
  { SMEM_VER_PBL,             (VOID *)(UINTN)0x83E01080, 0x80   },
  { SMEM_VER_ATF,             (VOID *)(UINTN)0x83E01100, 0x80   },
  { SMEM_VER_TEE,             (VOID *)(UINTN)0x83E01200, 0x80   },
  { SMEM_VER_UEFI,            (VOID *)(UINTN)0x83E01280, 0x80   },
  { SMEM_VER_STMM,            (VOID *)(UINTN)0x83E01500, 0x80   },
  { SMEM_VER_EC,              (VOID *)(UINTN)0x83E01300, 0x80   },
  { SMEM_INFO_BOARD,          (VOID *)(UINTN)0x83E01380, 0x80   },
  { SMEM_MAILBOX_AP_TO_ATF,   (VOID *)(UINTN)0x84380000, 0x1000 },
  { SMEM_ADDR_UEFI_MEM_BOTTOM,(VOID *)(UINTN)0x83E02000, 0x80   },
  { SMEM_VER_PD,              (VOID *)(UINTN)0x83E01400, 0x80   },
  { SMEM_FW_BOOT_PERF,        (VOID *)(UINTN)0x83E04000, 0x1000 },
  { SMEM_DTS_PROPERTY,        (VOID *)(UINTN)0x83E05000, 0x400  },
  { SMEM_CONFIG_TFA,          (VOID *)(UINTN)0x80400000, 0x1000 },
};

/**
  Look up the base address and size of a shared memory region.

  @param[in]  SmemType  Shared memory region identifier.
  @param[out] SmemSize  Optional pointer to receive the region size in bytes.

  @return Base address of the shared memory region, or NULL if not found.
**/
VOID *
SmemGetAddr (
  IN  SMEM_MEM_TYPE  SmemType,
  OUT UINT32         *SmemSize
  )
{
  UINTN  Index;

  for (Index = 0; Index < ARRAY_SIZE (gSmemInfo); Index++) {
    if (gSmemInfo[Index].SmemType == SmemType) {
      if (SmemSize != NULL) {
        *SmemSize = gSmemInfo[Index].SmemSize;
      }

      return gSmemInfo[Index].SmemAddr;
    }
  }

  return NULL;
}
