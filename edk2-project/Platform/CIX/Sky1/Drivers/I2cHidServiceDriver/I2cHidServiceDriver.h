/** @file
  Clean-room I2C HID Service UEFI Driver definitions.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#ifndef I2C_HID_SERVICE_DRIVER_H_
#define I2C_HID_SERVICE_DRIVER_H_

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/GpioLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>
#include <Library/BaseHidParseReportLib.h>
#include <Protocol/CixHidService.h>
#include <Protocol/I2cHidDeviceProtocol.h>
#include <Protocol/ComponentName.h>
#include <Protocol/ComponentName2.h>
#include <Protocol/DevicePath.h>
#include <Protocol/DriverBinding.h>
#include <Protocol/I2cMaster.h>

#define I2C_HID_POLL_PERIOD_MS  1

typedef struct {
  UINTN                OperationCount;
  EFI_I2C_OPERATION    Operation[2];
} I2C_WR_RD_REQUEST_PACKET;

EFI_STATUS
EFIAPI
I2cHidGetReportDescriptor (
  IN     CIX_I2C_HID_PRIVATE  *This,
  IN OUT VOID                 **ReportDescriptor,
  OUT    UINTN                *ReportLength
  );

EFI_STATUS
EFIAPI
I2cHidSendingOutputReport (
  IN CIX_I2C_HID_PRIVATE  *This,
  IN UINT8                *Buffer,
  IN UINTN                Size
  );

EFI_STATUS
EFIAPI
I2cHidRegisterCallback (
  IN CIX_I2C_HID_PRIVATE    *This,
  IN UINT8                  ReportId,
  IN VOID                   *Context,
  IN HANDLER_DATA_FUCNTION  Handler
  );

EFI_STATUS
EFIAPI
I2cHidCancelCallback (
  IN CIX_I2C_HID_PRIVATE  *This,
  IN UINT8                ReportId
  );

EFI_STATUS
EFIAPI
I2cHidStartRetrieveData (
  IN CIX_I2C_HID_PRIVATE  *This
  );

EFI_STATUS
EFIAPI
I2cHidStopRetrieveData (
  IN CIX_I2C_HID_PRIVATE  *This
  );

BOOLEAN
EFIAPI
I2cHidGetInterruptStatus (
  IN CIX_I2C_HID_PRIVATE  *This
  );

VOID
EFIAPI
I2cHidPollingHandler (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  );

extern EFI_COMPONENT_NAME_PROTOCOL   gI2cHidServiceComponentName;
extern EFI_COMPONENT_NAME2_PROTOCOL  gI2cHidServiceComponentName2;

#endif // I2C_HID_SERVICE_DRIVER_H_
