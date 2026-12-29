/** @file
  CIX Sky1 DisplayLib definitions reconstructed from DisplayLib.obj DWARF
  and verified against DpuDxe.efi / LcdGraphicsOutputDxe.efi binary ABIs.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef _DISPLAY_LIB_H_
#define _DISPLAY_LIB_H_

#include <Uefi.h>

struct CIX_CRTC_PROTOCOL;
struct CIX_CONNECTOR_PROTOCOL;

typedef struct {
  UINT32   Clock;
  UINT32   HDisplay;
  UINT32   HSyncStart;
  UINT32   HSyncEnd;
  UINT32   HTotal;
  UINT32   VDisplay;
  UINT32   VSyncStart;
  UINT32   VSyncEnd;
  UINT32   VTotal;
  UINT32   VRefresh;
  UINT32   VScan;
  UINT32   Flags;
  UINT32   PictureAspectRatio;
  UINT32   HSkew;
  UINT32   Type;

  UINT32   CrtcClock;
  UINT32   CrtcHDisplay;
  UINT32   CrtcHBlankStart;
  UINT32   CrtcHBblankEnd;   /* Exact CIX DisplayLib.obj DWARF spelling */
  UINT32   CrtcHSyncStart;
  UINT32   CrtcHSyncEnd;
  UINT32   CrtcHTotal;
  UINT32   CrtcHSkew;
  UINT32   CrtcVDisplay;
  UINT32   CrtcVBlankStart;
  UINT32   CrtcVBlankEnd;
  UINT32   CrtcVSyncStart;
  UINT32   CrtcVSyncEnd;
  UINT32   CrtcVTotal;
  BOOLEAN  Invalid;
} DRM_DISPLAY_MODE;

typedef struct {
  struct CIX_CRTC_PROTOCOL  *Crtc;       /* +0x10 in DISPLAY_STATE */
  VOID                      *Private;    /* +0x18 in DISPLAY_STATE */
  UINT32                    CrtcID;      /* +0x20 in DISPLAY_STATE */
  UINT32                    MaxOutput;   /* +0x24 */
  UINT32                    Format;      /* +0x28 */
  UINT32                    FbPitch;     /* +0x2C */
  UINT32                    XVirtual;    /* +0x30 */
  UINT32                    SrcX;        /* +0x34 */
  UINT32                    SrcY;        /* +0x38 */
  UINT32                    SrcW;        /* +0x3C */
  UINT32                    SrcH;        /* +0x40 */
  UINT32                    CrtcX;       /* +0x44 */
  UINT32                    CrtcY;       /* +0x48 */
  UINT32                    CrtcW;       /* +0x4C */
  UINT32                    CrtcH;       /* +0x50 */
  UINT32                    FbSize;      /* +0x54 */
  UINT64                    DmaAddress;  /* +0x58 */
} CRTC_STATE;

typedef struct {
  struct CIX_CONNECTOR_PROTOCOL  *Connector;    /* +0x60 in DISPLAY_STATE */
  UINT8                          Type;          /* +0x68 in DISPLAY_STATE */
  UINT8                          Reserved0[3];  /* +0x69 */
  UINT32                         OutputMode;    /* +0x6C */
  UINT32                         ColorSpace;    /* +0x70 */
  UINT32                         BusFormat;     /* +0x74 */
  UINT32                         OutputType;    /* +0x78 */
  DRM_DISPLAY_MODE               Mode;          /* +0x7C..+0xF3 (120 bytes) */
  UINT32                         Overscan[3];   /* +0xF4..+0xFF */
  UINT8                          Edid[512];     /* +0x100..+0x2FF */
  UINT8                          Reserved1[5];  /* +0x300..+0x304 */
  UINT8                          Bpc;           /* +0x305 */
  UINT8                          Reserved2[10]; /* +0x306..+0x30F */
  VOID                           *Private;      /* +0x310 in DISPLAY_STATE */
} CONNECTOR_STATE;

typedef struct {
  LIST_ENTRY       ListHead;       /* +0x000 */
  CRTC_STATE       CrtcState;      /* +0x010 */
  CONNECTOR_STATE  ConnState;      /* +0x060 */
  UINT32           ModeNumber;     /* +0x318 */
  UINT8            Reserved3[16];  /* +0x31C..+0x32B */
  BOOLEAN          IsEnable;       /* +0x32C */
  UINT8            PortIndex;      /* +0x32D */
  BOOLEAN          PortEnable[5];  /* +0x32E..+0x332 */
  UINT8            PortOrder[5];   /* +0x333..+0x337 */
  UINT8            Reserved4[8];   /* +0x338..+0x33F */
} DISPLAY_STATE;

STATIC_ASSERT (sizeof (DRM_DISPLAY_MODE) == 120, "DRM_DISPLAY_MODE must be 120 bytes");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, CrtcState.Crtc) == 0x010, "Crtc offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, CrtcState.Private) == 0x018, "Crtc Private offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, CrtcState.CrtcID) == 0x020, "CrtcID offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, CrtcState.XVirtual) == 0x030, "XVirtual offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, CrtcState.DmaAddress) == 0x058, "DmaAddress offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, ConnState.Connector) == 0x060, "Connector offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, ConnState.Type) == 0x068, "ConnState.Type offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, ConnState.Mode) == 0x07C, "Mode offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, ConnState.Edid) == 0x100, "Edid offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, ConnState.Bpc) == 0x305, "Bpc offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, ConnState.Private) == 0x310, "ConnState.Private offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, ModeNumber) == 0x318, "ModeNumber offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, IsEnable) == 0x32C, "IsEnable offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, PortIndex) == 0x32D, "PortIndex offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, PortEnable) == 0x32E, "PortEnable offset mismatch");
STATIC_ASSERT (OFFSET_OF (DISPLAY_STATE, PortOrder) == 0x333, "PortOrder offset mismatch");
STATIC_ASSERT (sizeof (DISPLAY_STATE) == 0x340, "DISPLAY_STATE must be 0x340 bytes");

EFI_STATUS
EFIAPI
DisplaySetCrtcInfo (
  IN OUT DRM_DISPLAY_MODE  *Mode,
  IN     UINT32            AdjustFlags
  );

EFI_STATUS
EFIAPI
DisplaySetFramebuffer (
  OUT EFI_PHYSICAL_ADDRESS  *VramBaseAddress,
  OUT UINTN                 *VramSize
  );

#endif
