/** @file
  Open-source CIX Sky1 DisplayLib implementation.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Base.h>
#include <Library/BaseLib.h>
#include <Library/DisplayLib.h>
#include <Library/MemoryAllocationLib.h>

#define CRTC_INTERLACE_HALVE_V  BIT0
#define CRTC_NO_DBLSCAN         BIT2
#define CRTC_NO_VSCAN           BIT3

#define DRM_MODE_FLAG_INTERLACE  BIT4
#define DRM_MODE_FLAG_DBLSCAN    BIT5
#define DRM_MODE_FLAG_CLKDIV2    BIT12

#define DRM_MODE_TYPE_BUILTIN    BIT0
#define DRM_MODE_TYPE_CRTC_C     BIT2

/**
  Populate CRTC timing fields in a DRM_DISPLAY_MODE structure.

  @param[in,out] Mode         Display mode whose Crtc* fields are computed.
  @param[in]     AdjustFlags  CRTC adjustment flags (CRTC_INTERLACE_HALVE_V, etc.).

  @retval EFI_SUCCESS      CRTC fields populated successfully.
  @retval EFI_UNSUPPORTED  Mode is NULL or has an unsupported mode type.
**/
EFI_STATUS
EFIAPI
DisplaySetCrtcInfo (
  IN OUT DRM_DISPLAY_MODE  *Mode,
  IN     UINT32            AdjustFlags
  )
{
  if ((Mode == NULL) || ((Mode->Type & (DRM_MODE_TYPE_BUILTIN | DRM_MODE_TYPE_CRTC_C)) == DRM_MODE_TYPE_BUILTIN)) {
    return EFI_UNSUPPORTED;
  }

  Mode->CrtcClock = Mode->Clock;
  if ((Mode->Flags & DRM_MODE_FLAG_CLKDIV2) != 0) {
    Mode->CrtcClock <<= 1;
  }

  Mode->CrtcHDisplay   = Mode->HDisplay;
  Mode->CrtcHSyncStart = Mode->HSyncStart;
  Mode->CrtcHSyncEnd   = Mode->HSyncEnd;
  Mode->CrtcHTotal     = Mode->HTotal;
  Mode->CrtcHSkew      = Mode->HSkew;
  Mode->CrtcVDisplay   = Mode->VDisplay;
  Mode->CrtcVSyncStart = Mode->VSyncStart;
  Mode->CrtcVSyncEnd   = Mode->VSyncEnd;
  Mode->CrtcVTotal     = Mode->VTotal;

  if (((Mode->Flags & DRM_MODE_FLAG_INTERLACE) != 0) &&
      ((AdjustFlags & CRTC_INTERLACE_HALVE_V) != 0))
  {
    Mode->CrtcVDisplay   >>= 1;
    Mode->CrtcVSyncStart >>= 1;
    Mode->CrtcVSyncEnd   >>= 1;
    Mode->CrtcVTotal     >>= 1;
  }

  if (((AdjustFlags & CRTC_NO_DBLSCAN) == 0) &&
      ((Mode->Flags & DRM_MODE_FLAG_DBLSCAN) != 0))
  {
    Mode->CrtcVDisplay   <<= 1;
    Mode->CrtcVSyncStart <<= 1;
    Mode->CrtcVSyncEnd   <<= 1;
    Mode->CrtcVTotal     <<= 1;
  }

  if (((AdjustFlags & CRTC_NO_VSCAN) == 0) && (Mode->VScan > 1)) {
    Mode->CrtcVDisplay   *= Mode->VScan;
    Mode->CrtcVSyncStart *= Mode->VScan;
    Mode->CrtcVSyncEnd   *= Mode->VScan;
    Mode->CrtcVTotal     *= Mode->VScan;
  }

  Mode->CrtcVBlankStart = MIN (Mode->CrtcVDisplay, Mode->CrtcVSyncStart);
  Mode->CrtcVBlankEnd   = MAX (Mode->CrtcVTotal, Mode->CrtcVSyncEnd);
  Mode->CrtcHBlankStart = MIN (Mode->CrtcHDisplay, Mode->CrtcHSyncStart);
  Mode->CrtcHBblankEnd  = MAX (Mode->CrtcHTotal, Mode->CrtcHSyncEnd);

  return EFI_SUCCESS;
}

/**
  Allocate the 128 MiB display framebuffer from pool memory.

  @param[out] VramBaseAddress  Allocated framebuffer physical base address.
  @param[out] VramSize         Allocated framebuffer size in bytes (128 MiB).

  @retval EFI_SUCCESS            Framebuffer allocated successfully.
  @retval EFI_INVALID_PARAMETER  Output pointer is NULL.
  @retval EFI_OUT_OF_RESOURCES   Pool allocation failed.
**/
EFI_STATUS
EFIAPI
DisplaySetFramebuffer (
  OUT EFI_PHYSICAL_ADDRESS  *VramBaseAddress,
  OUT UINTN                 *VramSize
  )
{
  VOID  *Buffer;

  if ((VramBaseAddress == NULL) || (VramSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  *VramSize = SIZE_128MB;
  Buffer    = AllocatePool (SIZE_128MB);
  if (Buffer == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  *VramBaseAddress = (EFI_PHYSICAL_ADDRESS)(UINTN)Buffer;
  return EFI_SUCCESS;
}
