/** @file
  CIX Sky1 USB Host shared library interface.

  Reconstructed cleanly from Sky1 USB host controller specifications and
  verified against Usb20HostDxe.efi, Usb32HostDxe.efi, and UsbCHostDxe.efi.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef _SKY1_USB_LIB_H_
#define _SKY1_USB_LIB_H_

#include <Uefi.h>
#include <Protocol/NonDiscoverableDevice.h>

#define SKY1_USB_CONTROLLER_COUNT     10U
#define SKY1_USB_CLOCK_COUNT          4U
#define SKY1_USB_RESET_COUNT          2U
#define SKY1_USB_DRD_TIMING_COUNT     16U
#define SKY1_USB_TYPEA_PHY_SEQ_COUNT  126U

#define SKY1_USB_PMCTRL_STRAP_REG     0x16000424U

//
// Verified byte offsets inside CONFIG_PARAMS_DATA_BLOCK
//
#define SKY1_USB_CFG_USB20_EN_OFFSET(n)       (141U + ((n) * 2U))
#define SKY1_USB_CFG_USB32_DRD_EN_OFFSET(n)   (149U + ((n) * 4U))
#define SKY1_USB_CFG_USB32_DRD_SPD_OFFSET(n)  (150U + ((n) * 4U))
#define SKY1_USB_CFG_USB32_DRD_ROLE_OFFSET(n) (151U + ((n) * 4U))
#define SKY1_USB_CFG_USBC_DRD0_EN_OFFSET      157U
#define SKY1_USB_CFG_USBC_DRD0_SPD_OFFSET     158U
#define SKY1_USB_CFG_USBC_DRD0_ROLE_OFFSET    159U
#define SKY1_USB_CFG_USBC_HOST_EN_OFFSET(n)   (161U + ((n) * 2U))
#define SKY1_USB_CFG_USBC_HOST_SPD_OFFSET(n)  (162U + ((n) * 2U))

//
// PHY init step opcodes
//
#define SKY1_USB_PHY_STEP_RESET       0U
#define SKY1_USB_PHY_STEP_CLOCK       1U
#define SKY1_USB_PHY_STEP_MMIO_TABLE  4U

typedef struct {
  UINT32    Offset;
  UINT32    Value;
  UINT32    Reserved;
} SKY1_USB_WRAPPER_REG;

typedef struct {
  UINT32    Type;
  UINT32    Id;
  UINT32    State;
  UINT32    Reserved;
} SKY1_USB_PHY_STEP;

typedef struct {
  BOOLEAN                   Initialized;
  UINT8                     Reserved[7];
  CONST SKY1_USB_PHY_STEP   *Steps;
  UINT64                    StepCount;
} SKY1_USB_PHY_CONFIG;

typedef struct {
  UINT64                       WrapperBase;      /* +0x00 */
  UINT64                       DrdBase;          /* +0x08 */
  UINT64                       XhciBase;         /* +0x10 */
  UINT64                       PhyBase;          /* +0x18 */
  UINT64                       XhciSize;         /* +0x20 */
  CONST SKY1_USB_WRAPPER_REG   *WrapperCfg;      /* +0x28 */
  UINT64                       WrapperCfgCount;  /* +0x30 */
  CONST UINT32                 *ResetIds;        /* +0x38 */
  CONST UINT32                 *ClockIds;        /* +0x40 */
  SKY1_USB_PHY_CONFIG          *PhyConfig;       /* +0x48 */
} SKY1_USB_CONTROLLER_DESC;

STATIC_ASSERT (sizeof (SKY1_USB_CONTROLLER_DESC) == 0x50, "SKY1_USB_CONTROLLER_DESC must be 0x50 bytes");
STATIC_ASSERT (OFFSET_OF (SKY1_USB_CONTROLLER_DESC, XhciBase) == 0x10, "XhciBase offset mismatch");
STATIC_ASSERT (OFFSET_OF (SKY1_USB_CONTROLLER_DESC, PhyConfig) == 0x48, "PhyConfig offset mismatch");

/**
  Return a read-only pointer to the controller descriptor for Index.

  @param[in] Index   Controller table index (0..SKY1_USB_CONTROLLER_COUNT-1).

  @retval Pointer to descriptor, or NULL if Index is out of range.
**/
CONST SKY1_USB_CONTROLLER_DESC *
EFIAPI
Sky1UsbGetControllerDesc (
  IN UINT32  Index
  );

/**
  Look up the controller table index matching Device->Resources[0].AddrRangeMin.

  @param[in]  Device   Non-discoverable USB host device.
  @param[out] Index    Matched controller table index.

  @retval EFI_SUCCESS            Match found.
  @retval EFI_INVALID_PARAMETER  Device, Device->Resources, or Index is NULL.
  @retval EFI_UNSUPPORTED        No descriptor matches AddrRangeMin.
**/
EFI_STATUS
EFIAPI
Sky1UsbLookupIndex (
  IN  CONST NON_DISCOVERABLE_DEVICE  *Device,
  OUT UINT32                         *Index
  );

/**
  Initialize clocks, resets, wrapper registers, DRD timing/LFPS registers,
  and xHCI speed quirks for a Sky1 USB host controller.

  Unwinds all enabled clocks and deasserted resets on any error.

  @param[in] Index   Controller table index (0..SKY1_USB_CONTROLLER_COUNT-1).

  @retval EFI_SUCCESS            Controller initialized successfully.
  @retval EFI_INVALID_PARAMETER  Index out of range.
  @retval EFI_ABORTED            Clock enable or reset deassert failed.
  @retval others                 Protocol location failed.
**/
EFI_STATUS
EFIAPI
Sky1UsbHostInit (
  IN UINT32  Index
  );

/**
  Execute the PHY initialization sequence for a Sky1 USB controller.

  Idempotent per shared PHY configuration (guards via Initialized flag).
  Runs the 126-entry Type-A PHY MMIO register table for USB 3.2 controllers.

  @param[in] Index   Controller table index (0..SKY1_USB_CONTROLLER_COUNT-1).

  @retval EFI_SUCCESS            PHY initialized or no PHY config required.
  @retval EFI_INVALID_PARAMETER  Index out of range or invalid step opcode.
  @retval others                 Protocol location or reset/clock call failed.
**/
EFI_STATUS
EFIAPI
Sky1UsbTypeAPhyInit (
  IN UINT32  Index
  );

/**
  Write the DRD mode/strap control register at DrdBase + 0x3C.

  @param[in] Index   Controller table index.
  @param[in] Value   32-bit value to write.

  @retval EFI_SUCCESS            Written successfully.
  @retval EFI_INVALID_PARAMETER  Index out of range.
**/
EFI_STATUS
EFIAPI
Sky1UsbDrdSetMode (
  IN UINT32  Index,
  IN UINT32  Value
  );

/**
  Read-modify-write the Sky1 PMCTRL USB strap/status register (0x16000424).

  @param[in] ClearMask   Bits to clear.
  @param[in] SetValue    Bits to OR in after clearing ClearMask.

  @return The updated register value written back to hardware.
**/
UINT32
EFIAPI
Sky1UsbUpdateStrapReg (
  IN UINT32  ClearMask,
  IN UINT32  SetValue
  );

/**
  Read a single byte at a verified offset within CONFIG_PARAMS_DATA_BLOCK.

  @param[in] ConfigData  Pointer to CONFIG_PARAMS_DATA_BLOCK.
  @param[in] Offset      Byte offset within ConfigData.

  @return Byte value at Offset, or 0 if ConfigData is NULL.
**/
UINT8
EFIAPI
Sky1UsbConfigReadByte (
  IN CONST VOID  *ConfigData,
  IN UINTN       Offset
  );

#endif
