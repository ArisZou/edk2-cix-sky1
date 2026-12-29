/** @file
  USB Device Control DXE Driver for CIX Sky1 Platform.

  Copyright 2024 Cix Technology Group Co., Ltd. All Rights Reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PostCodeLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/UsbfnIo.h>

#define POSTCODE_USB_DEV_CONTROL_START 0xE304
#define POSTCODE_USB_DEV_CONTROL_DONE  0xE305

//
// Protocol definition for gEfiUsbDeviceControlGuid
//
typedef struct _EFI_USB_DEVICE_CONTROL_PROTOCOL EFI_USB_DEVICE_CONTROL_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI *EFI_USB_DEVICE_CONTROL_HANDLE_EVENT)(
  IN     EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN OUT UINT32                           *Event,
  IN OUT UINTN                            *DataSize,
  OUT    VOID                             *Data
  );

typedef
EFI_STATUS
(EFIAPI *EFI_USB_DEVICE_CONTROL_START)(
  IN EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN VOID                             *Descriptors
  );

typedef
EFI_STATUS
(EFIAPI *EFI_USB_DEVICE_CONTROL_STOP)(
  IN EFI_USB_DEVICE_CONTROL_PROTOCOL  *This
  );

typedef
EFI_STATUS
(EFIAPI *EFI_USB_DEVICE_CONTROL_ALLOC_BUFFER)(
  IN  EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN  UINTN                            Size,
  OUT VOID                             **Buffer
  );

typedef
EFI_STATUS
(EFIAPI *EFI_USB_DEVICE_CONTROL_FREE_BUFFER)(
  IN EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN VOID                             *Buffer
  );

typedef
EFI_STATUS
(EFIAPI *EFI_USB_DEVICE_CONTROL_TRANSFER)(
  IN EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN UINT8                            EndpointIndex,
  IN EFI_USBFN_ENDPOINT_DIRECTION     Direction,
  IN OUT UINTN                        *BufferSize,
  IN OUT VOID                         *Buffer
  );

typedef
EFI_STATUS
(EFIAPI *EFI_USB_DEVICE_CONTROL_GET_DESCRIPTOR)(
  IN  EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN  UINT8                            SpeedIndex,
  OUT VOID                             **Descriptor
  );

struct _EFI_USB_DEVICE_CONTROL_PROTOCOL {
  EFI_USB_DEVICE_CONTROL_HANDLE_EVENT    HandleEvent;
  EFI_USB_DEVICE_CONTROL_START           Start;
  EFI_USB_DEVICE_CONTROL_GET_DESCRIPTOR  GetDescriptor;
  EFI_USB_DEVICE_CONTROL_ALLOC_BUFFER    AllocateBuffer;
  EFI_USB_DEVICE_CONTROL_FREE_BUFFER     FreeBuffer;
  EFI_USB_DEVICE_CONTROL_TRANSFER        Transfer;
  EFI_USB_DEVICE_CONTROL_STOP            Stop;
};

//
// Internal State
//
STATIC EFI_USBFN_IO_PROTOCOL  *mUsbfnIo = NULL;
STATIC VOID                   **mDeviceDescriptors = NULL;
STATIC EFI_USB_BUS_SPEED      mCurrentBusSpeed = UsbBusSpeedUnknown;

/**
  Locate the USB Function I/O protocol if not already cached.

  @retval EFI_SUCCESS   The protocol was successfully located.
  @retval others        Failed to locate protocol.
**/
STATIC
EFI_STATUS
LocateUsbfnIo (
  VOID
  )
{
  EFI_STATUS  Status;

  if (mUsbfnIo != NULL) {
    return EFI_SUCCESS;
  }

  Status = gBS->LocateProtocol (
                  &gEfiUsbfnIoProtocolGuid,
                  NULL,
                  (VOID **)&mUsbfnIo
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Locate UsbFnIo Protocol Failed\n"));
    mUsbfnIo = NULL;
    return Status;
  }

  return EFI_SUCCESS;
}

/**
  Polls and handles device controller events.

  @param[in]      This        Pointer to protocol instance.
  @param[in, out] Event       Receives the processed event type.
  @param[in, out] DataSize    Size of data returned in buffer.
  @param[out]     Data        Buffer to store event payload.

  @retval EFI_SUCCESS         Event handled successfully.
  @retval EFI_INVALID_PARAMETER Parameter is invalid.
**/
STATIC
EFI_STATUS
EFIAPI
UsbDeviceControlHandleEvent (
  IN     EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN OUT UINT32                           *Event,
  IN OUT UINTN                            *DataSize,
  OUT    VOID                             *Data
  )
{
  EFI_STATUS                 Status;
  EFI_USBFN_MESSAGE          Message;
  EFI_USBFN_MESSAGE_PAYLOAD  Payload;
  UINTN                      PayloadSize;

  if (Event == NULL) {
    DEBUG ((DEBUG_ERROR, "UsbDeviceControlHandleEvent: Invalid Parameter\n"));
    return EFI_INVALID_PARAMETER;
  }

  *Event = 0;
  if (mUsbfnIo == NULL) {
    Status = LocateUsbfnIo ();
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  PayloadSize = sizeof (EFI_USBFN_MESSAGE_PAYLOAD);
  Status = mUsbfnIo->EventHandler (mUsbfnIo, &Message, &PayloadSize, &Payload);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "gUsbfnIo EventHandler failed: %r\n", Status));
    return Status;
  }

  if (Message == EfiUsbMsgNone) {
    return Status;
  }

  switch (Message) {
    case EfiUsbMsgSetupPacket:
      // Check request type byte (local_20._1_1_ == 0x09)
      if (Payload.udr.bRequest != 0x09) {
        return Status;
      }
      if ((Data == NULL) || (DataSize == NULL)) {
        return EFI_INVALID_PARAMETER;
      }
      if (*DataSize < 8) {
        *DataSize = 8;
        return EFI_BUFFER_TOO_SMALL;
      }
      *Event = 1;
      *DataSize = 8;
      CopyMem (Data, &Payload, 8);
      break;

    case EfiUsbMsgEndpointStatusChangedRx:
      if ((Data == NULL) || (DataSize == NULL)) {
        return EFI_INVALID_PARAMETER;
      }
      if (*DataSize < sizeof (EFI_USBFN_TRANSFER_RESULT)) {
        *DataSize = sizeof (EFI_USBFN_TRANSFER_RESULT);
        return EFI_BUFFER_TOO_SMALL;
      }
      *Event = 2;
      *DataSize = sizeof (EFI_USBFN_TRANSFER_RESULT);
      CopyMem (Data, &Payload, sizeof (EFI_USBFN_TRANSFER_RESULT));
      break;

    case EfiUsbMsgEndpointStatusChangedTx:
      if ((Data == NULL) || (DataSize == NULL)) {
        return EFI_INVALID_PARAMETER;
      }
      if (*DataSize < sizeof (EFI_USBFN_TRANSFER_RESULT)) {
        *DataSize = sizeof (EFI_USBFN_TRANSFER_RESULT);
        return EFI_BUFFER_TOO_SMALL;
      }
      *Event = 3;
      *DataSize = sizeof (EFI_USBFN_TRANSFER_RESULT);
      CopyMem (Data, &Payload, sizeof (EFI_USBFN_TRANSFER_RESULT));
      break;

    case EfiUsbMsgBusEventDetach:
      DEBUG ((DEBUG_INFO, "Receive disconnect Signal \n"));
      if ((Data == NULL) || (DataSize == NULL)) {
        return EFI_INVALID_PARAMETER;
      }
      if (*DataSize < sizeof (UINT32)) {
        *DataSize = sizeof (UINT32);
        return EFI_BUFFER_TOO_SMALL;
      }
      *Event = 4;
      *DataSize = sizeof (UINT32);
      CopyMem (Data, &Payload, sizeof (UINT32));
      break;

    case EfiUsbMsgBusEventReset:
      DEBUG ((DEBUG_INFO, "Receive Reset Signal \n"));
      *Event = 6;
      return Status;

    case EfiUsbMsgBusEventSpeed:
      mCurrentBusSpeed = Payload.busspd;
      DEBUG ((DEBUG_INFO, "Update Bus Speed to %d \n", (UINTN)mCurrentBusSpeed));
      if ((Data == NULL) || (DataSize == NULL)) {
        return EFI_INVALID_PARAMETER;
      }
      if (*DataSize < sizeof (UINT32)) {
        *DataSize = sizeof (UINT32);
        return EFI_BUFFER_TOO_SMALL;
      }
      *Event = 9;
      *DataSize = sizeof (UINT32);
      CopyMem (Data, &Payload, sizeof (UINT32));
      break;

    default:
      DEBUG ((DEBUG_ERROR, "UnSupport Event Message(%d)\n", (UINTN)Message));
      return Status;
  }

  return Status;
}

/**
  Starts the USB Device Controller.

  @param[in] This          Pointer to protocol instance.
  @param[in] Descriptors   Pointer to descriptor array.

  @retval EFI_SUCCESS      Started successfully.
**/
STATIC
EFI_STATUS
EFIAPI
UsbDeviceControlStart (
  IN EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN VOID                             *Descriptors
  )
{
  EFI_STATUS  Status;

  if (Descriptors == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Status = LocateUsbfnIo ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mDeviceDescriptors = (VOID **)Descriptors;

  return mUsbfnIo->StartController (mUsbfnIo);
}

/**
  Retrieves descriptor pointer according to speed index.

  @param[in]  This         Pointer to protocol instance.
  @param[in]  SpeedIndex   Speed index.
  @param[out] Descriptor   Pointer to store returned descriptor address.

  @retval EFI_SUCCESS      Descriptor retrieved.
**/
STATIC
EFI_STATUS
EFIAPI
UsbDeviceControlGetDescriptor (
  IN  EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN  UINT8                            SpeedIndex,
  OUT VOID                             **Descriptor
  )
{
  if ((Descriptor == NULL) || (mDeviceDescriptors == NULL) || (SpeedIndex > UsbBusSpeedMaximum)) {
    return EFI_INVALID_PARAMETER;
  }

  *Descriptor = mDeviceDescriptors[SpeedIndex];
  DEBUG ((DEBUG_INFO, "UsbDeviceControlGetDes: SpeedIndex(%d)\n", (UINTN)SpeedIndex));

  return EFI_SUCCESS;
}

/**
  Allocates a transfer buffer.

  @param[in]  This         Pointer to protocol instance.
  @param[in]  Size         Buffer size to allocate.
  @param[out] Buffer       Pointer to returned memory.

  @retval EFI_SUCCESS      Buffer allocated.
**/
STATIC
EFI_STATUS
EFIAPI
UsbDeviceControlAllocRequest (
  IN  EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN  UINTN                            Size,
  OUT VOID                             **Buffer
  )
{
  EFI_STATUS  Status;

  DEBUG ((DEBUG_INFO, "UsbDeviceControlAllocRequest, size = %d\n", Size));

  Status = LocateUsbfnIo ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = mUsbfnIo->AllocateTransferBuffer (mUsbfnIo, Size, Buffer);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "AllocateTransferBuffer failed: %r\n", Status));
  }

  return Status;
}

/**
  Frees an allocated transfer buffer.

  @param[in] This          Pointer to protocol instance.
  @param[in] Buffer        Buffer to free.

  @retval EFI_SUCCESS      Buffer freed.
**/
STATIC
EFI_STATUS
EFIAPI
UsbDeviceControlFreeBuffer (
  IN EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN VOID                             *Buffer
  )
{
  EFI_STATUS  Status;

  DEBUG ((DEBUG_INFO, "UsbDeviceControl: FreeRequestBuffer\n"));

  Status = LocateUsbfnIo ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = mUsbfnIo->FreeTransferBuffer (mUsbfnIo, Buffer);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Free TransferBuffer failed: %r\n", Status));
  }

  return Status;
}

/**
  Submits a USB data transfer.

  @param[in]      This           Pointer to protocol instance.
  @param[in]      EndpointIndex  Endpoint number.
  @param[in]      Direction      Transfer direction (In/Out).
  @param[in, out] BufferSize     Buffer size.
  @param[in, out] Buffer         Data buffer.

  @retval EFI_SUCCESS            Transfer completed/submitted.
**/
STATIC
EFI_STATUS
EFIAPI
UsbDeviceControlTransfer (
  IN EFI_USB_DEVICE_CONTROL_PROTOCOL  *This,
  IN UINT8                            EndpointIndex,
  IN EFI_USBFN_ENDPOINT_DIRECTION     Direction,
  IN OUT UINTN                        *BufferSize,
  IN OUT VOID                         *Buffer
  )
{
  EFI_STATUS  Status;

  if (mUsbfnIo == NULL) {
    Status = LocateUsbfnIo ();
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  Status = mUsbfnIo->Transfer (
                       mUsbfnIo,
                       EndpointIndex & 0x0F,
                       Direction,
                       BufferSize,
                       Buffer
                       );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Failed to submit data transfer: %r\n", Status));
  }

  return Status;
}

/**
  Stops the USB Device Controller.

  @param[in] This          Pointer to protocol instance.

  @retval EFI_SUCCESS      Stopped successfully.
**/
STATIC
EFI_STATUS
EFIAPI
UsbDeviceControlStop (
  IN EFI_USB_DEVICE_CONTROL_PROTOCOL  *This
  )
{
  EFI_STATUS  Status;

  Status = LocateUsbfnIo ();
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return mUsbfnIo->StopController (mUsbfnIo);
}

//
// Protocol template
//
STATIC EFI_USB_DEVICE_CONTROL_PROTOCOL  mUsbDeviceControl = {
  UsbDeviceControlHandleEvent,
  UsbDeviceControlStart,
  UsbDeviceControlGetDescriptor,
  UsbDeviceControlAllocRequest,
  UsbDeviceControlFreeBuffer,
  UsbDeviceControlTransfer,
  UsbDeviceControlStop
};

/**
  Driver Entry Point for UsbDeviceControlDxe.

  @param[in] ImageHandle  Image handle of this driver.
  @param[in] SystemTable  Pointer to SystemTable.

  @retval EFI_SUCCESS     Driver installed successfully.
  @retval others          Installation failed.
**/
EFI_STATUS
EFIAPI
UsbDeviceControlDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  PostCode (POSTCODE_USB_DEV_CONTROL_START);

  Status = gBS->InstallProtocolInterface (
                  &ImageHandle,
                  &gEfiUsbDeviceControlGuid,
                  EFI_NATIVE_INTERFACE,
                  &mUsbDeviceControl
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "Failed to install Usb device control protocol: %r \n", Status));
  }

  PostCode (POSTCODE_USB_DEV_CONTROL_DONE);

  return Status;
}
