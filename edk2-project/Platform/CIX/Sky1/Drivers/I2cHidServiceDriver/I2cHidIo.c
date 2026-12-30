/** @file
  I2C HID transport, descriptor, command, and polling I/O routines.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include "I2cHidServiceDriver.h"

EFI_STATUS
EFIAPI
ReadDataFromDevice (
  IN     CIX_I2C_HID_PRIVATE  *This,
  IN OUT UINT8                *Buffer,
  IN     UINTN                Size
  )
{
  EFI_I2C_REQUEST_PACKET  RequestPacket;
  EFI_STATUS              Status;
  EFI_STATUS              I2cStatus;
  UINTN                   SlaveAddr;

  if ((This == NULL) || (This->I2cMaster == NULL) || (Buffer == NULL) || (Size == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (&RequestPacket, sizeof (RequestPacket));
  RequestPacket.OperationCount             = I2C_RD_OP_COUNT;
  RequestPacket.Operation[0].Flags         = I2C_FLAG_READ;
  RequestPacket.Operation[0].LengthInBytes = (UINT32)Size;
  RequestPacket.Operation[0].Buffer        = Buffer;

  I2cStatus = EFI_SUCCESS;
  SlaveAddr = PcdGet8 (PcdHidI2cSlaveAddress);

  Status = This->I2cMaster->StartRequest (
                              This->I2cMaster,
                              SlaveAddr,
                              &RequestPacket,
                              NULL,
                              &I2cStatus
                              );
  if (EFI_ERROR (I2cStatus)) {
    return I2cStatus;
  }

  return Status;
}

EFI_STATUS
EFIAPI
WriteDataToDevice (
  IN     EFI_I2C_MASTER_PROTOCOL  *This,
  IN OUT UINT8                    *Buffer,
  IN     UINTN                    Size
  )
{
  EFI_I2C_REQUEST_PACKET  RequestPacket;
  EFI_STATUS              Status;
  EFI_STATUS              I2cStatus;
  UINTN                   SlaveAddr;

  if ((This == NULL) || (Buffer == NULL) || (Size == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (&RequestPacket, sizeof (RequestPacket));
  RequestPacket.OperationCount             = I2C_WR_OP_COUNT;
  RequestPacket.Operation[0].Flags         = I2C_FLAG_WRITE;
  RequestPacket.Operation[0].LengthInBytes = (UINT32)Size;
  RequestPacket.Operation[0].Buffer        = Buffer;

  I2cStatus = EFI_SUCCESS;
  SlaveAddr = PcdGet8 (PcdHidI2cSlaveAddress);

  Status = This->StartRequest (
                   This,
                   SlaveAddr,
                   &RequestPacket,
                   NULL,
                   &I2cStatus
                   );
  if (EFI_ERROR (I2cStatus)) {
    return I2cStatus;
  }

  return Status;
}

EFI_STATUS
EFIAPI
I2cGetHidDescriptor (
  IN     EFI_I2C_MASTER_PROTOCOL  *This,
  IN OUT VOID                     *Buffer
  )
{
  I2C_BUS_PRIVATE           *I2cBusPrivate;
  I2C_WR_RD_REQUEST_PACKET  RequestPacket;
  UINT16                    HidDescReg;
  I2C_HID_DESCRIPTOR        LocalDesc;
  EFI_STATUS                Status;
  EFI_STATUS                I2cStatus;
  UINTN                     SlaveAddr;

  if ((This == NULL) || (Buffer == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  I2cBusPrivate = I2C_BUS_PRIVATE_FROM_THIS (This);
  HidDescReg    = (UINT16)I2cBusPrivate->HidAddress;

  ZeroMem (&LocalDesc, sizeof (LocalDesc));
  ZeroMem (&RequestPacket, sizeof (RequestPacket));
  RequestPacket.OperationCount             = I2C_WR_THEN_RD_OP_COUNT;
  RequestPacket.Operation[0].Flags         = I2C_FLAG_WRITE;
  RequestPacket.Operation[0].LengthInBytes = sizeof (HidDescReg);
  RequestPacket.Operation[0].Buffer        = (UINT8 *)&HidDescReg;
  RequestPacket.Operation[1].Flags         = I2C_FLAG_READ;
  RequestPacket.Operation[1].LengthInBytes = HID_DESCROPTOR_LENGTH;
  RequestPacket.Operation[1].Buffer        = (UINT8 *)&LocalDesc;

  I2cStatus = EFI_SUCCESS;
  SlaveAddr = PcdGet8 (PcdHidI2cSlaveAddress);

  Status = This->StartRequest (
                   This,
                   SlaveAddr,
                   (EFI_I2C_REQUEST_PACKET *)&RequestPacket,
                   NULL,
                   &I2cStatus
                   );
  if (EFI_ERROR (I2cStatus)) {
    return I2cStatus;
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((LocalDesc.wHidDescLength != HID_DESCROPTOR_LENGTH) ||
      (LocalDesc.bcdVersion != HID_BCD_VERSION))
  {
    return EFI_UNSUPPORTED;
  }

  CopyMem (Buffer, &LocalDesc, HID_DESCROPTOR_LENGTH);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
I2cHidSetPowerRequest (
  IN CIX_I2C_HID_PRIVATE  *This,
  IN UINT8                PowerState
  )
{
  UINT16  CmdPacket[2];

  if ((This == NULL) || (This->I2cMaster == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  CmdPacket[0] = This->HidDescriptor.wCommandRegister;
  CmdPacket[1] = (UINT16)COMMAND_SET_ARRAY (HID_SET_POWER, TYPE_CMD_RESERVED, PowerState);

  return WriteDataToDevice (This->I2cMaster, (UINT8 *)CmdPacket, sizeof (CmdPacket));
}

EFI_STATUS
EFIAPI
I2cHidSetResetRequest (
  IN CIX_I2C_HID_PRIVATE  *This
  )
{
  UINT16  CmdPacket[2];

  if ((This == NULL) || (This->I2cMaster == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  CmdPacket[0] = This->HidDescriptor.wCommandRegister;
  CmdPacket[1] = (UINT16)COMMAND_SET_ARRAY (HID_RESET, TYPE_CMD_RESERVED, 0);

  return WriteDataToDevice (This->I2cMaster, (UINT8 *)CmdPacket, sizeof (CmdPacket));
}

EFI_STATUS
EFIAPI
I2cHidGetReportDescriptor (
  IN     CIX_I2C_HID_PRIVATE  *This,
  IN OUT VOID                 **ReportDescriptor,
  OUT    UINTN                *ReportLength
  )
{
  I2C_WR_RD_REQUEST_PACKET  RequestPacket;
  UINT16                    ReportDescReg;
  UINT16                    ReportDescLen;
  VOID                      *Buffer;
  EFI_STATUS                Status;
  EFI_STATUS                I2cStatus;
  UINTN                     SlaveAddr;

  if ((This == NULL) || (This->I2cMaster == NULL) ||
      (ReportDescriptor == NULL) || (ReportLength == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  ReportDescLen = This->HidDescriptor.wReportDescLength;
  ReportDescReg = This->HidDescriptor.wReportDescRegister;
  if (ReportDescLen == 0) {
    return EFI_UNSUPPORTED;
  }

  Buffer = AllocateZeroPool (ReportDescLen);
  if (Buffer == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  This->ReportDescriptor = Buffer;

  ZeroMem (&RequestPacket, sizeof (RequestPacket));
  RequestPacket.OperationCount             = I2C_WR_THEN_RD_OP_COUNT;
  RequestPacket.Operation[0].Flags         = I2C_FLAG_WRITE;
  RequestPacket.Operation[0].LengthInBytes = sizeof (ReportDescReg);
  RequestPacket.Operation[0].Buffer        = (UINT8 *)&ReportDescReg;
  RequestPacket.Operation[1].Flags         = I2C_FLAG_READ;
  RequestPacket.Operation[1].LengthInBytes = ReportDescLen;
  RequestPacket.Operation[1].Buffer        = (UINT8 *)Buffer;

  I2cStatus = EFI_SUCCESS;
  SlaveAddr = PcdGet8 (PcdHidI2cSlaveAddress);

  Status = This->I2cMaster->StartRequest (
                              This->I2cMaster,
                              SlaveAddr,
                              (EFI_I2C_REQUEST_PACKET *)&RequestPacket,
                              NULL,
                              &I2cStatus
                              );
  if (EFI_ERROR (I2cStatus)) {
    Status = I2cStatus;
  }

  if (EFI_ERROR (Status)) {
    FreePool (Buffer);
    This->ReportDescriptor = NULL;
    return Status;
  }

  *ReportDescriptor = Buffer;
  *ReportLength     = ReportDescLen;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
I2cHidSendingOutputReport (
  IN CIX_I2C_HID_PRIVATE  *This,
  IN UINT8                *Buffer,
  IN UINTN                Size
  )
{
  UINT16      MaxOutputLen;
  UINT16      PacketLen;
  UINTN       TotalLen;
  UINT8       *TxBuf;
  EFI_STATUS  Status;

  if ((This == NULL) || (This->I2cMaster == NULL) || (Buffer == NULL) || (Size == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  MaxOutputLen = This->HidDescriptor.wMaxOutputLength;
  if ((MaxOutputLen < 2) || (Size > (UINTN)(MaxOutputLen - 2))) {
    return EFI_INVALID_PARAMETER;
  }

  PacketLen = (UINT16)(Size + 2);
  TotalLen  = sizeof (UINT16) + PacketLen;

  TxBuf = AllocateZeroPool (TotalLen);
  if (TxBuf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  CopyMem (TxBuf, &This->HidDescriptor.wOutputRegister, sizeof (UINT16));
  CopyMem (TxBuf + 2, &PacketLen, sizeof (UINT16));
  CopyMem (TxBuf + 4, Buffer, Size);

  Status = WriteDataToDevice (This->I2cMaster, TxBuf, TotalLen);
  FreePool (TxBuf);
  return Status;
}

EFI_STATUS
EFIAPI
I2cHidRegisterCallback (
  IN CIX_I2C_HID_PRIVATE    *This,
  IN UINT8                  ReportId,
  IN VOID                   *Context,
  IN HANDLER_DATA_FUCNTION  Handler
  )
{
  HANDLER_NOTIFY  *Notify;
  EFI_TPL         OldTpl;

  if ((This == NULL) || (Context == NULL) || (Handler == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  OldTpl = gBS->RaiseTPL (TPL_CALLBACK);

  if (This->HandlerNotifyEnum.DispatchNotify[ReportId] != NULL) {
    gBS->RestoreTPL (OldTpl);
    return EFI_INVALID_PARAMETER;
  }

  Notify = AllocateZeroPool (sizeof (HANDLER_NOTIFY));
  if (Notify == NULL) {
    gBS->RestoreTPL (OldTpl);
    return EFI_OUT_OF_RESOURCES;
  }

  Notify->Signature      = I2C_HID_IO_HANDLER_NOTIFY_SIGNATURE;
  Notify->ReportId       = ReportId;
  Notify->Context        = Context;
  Notify->HandleFunction = Handler;

  InsertTailList (&This->HandlerNotifyEnum.NotifyList, &Notify->NotifyEntry);
  This->HandlerNotifyEnum.DispatchNotify[ReportId] = Notify;

  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
I2cHidCancelCallback (
  IN CIX_I2C_HID_PRIVATE  *This,
  IN UINT8                ReportId
  )
{
  HANDLER_NOTIFY  *Notify;
  EFI_TPL         OldTpl;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  OldTpl = gBS->RaiseTPL (TPL_CALLBACK);

  Notify = This->HandlerNotifyEnum.DispatchNotify[ReportId];
  if (Notify == NULL) {
    gBS->RestoreTPL (OldTpl);
    return EFI_NOT_FOUND;
  }

  //
  // Clear dispatch slot before freeing to prevent use-after-free in polling handler
  //
  This->HandlerNotifyEnum.DispatchNotify[ReportId] = NULL;
  RemoveEntryList (&Notify->NotifyEntry);

  gBS->RestoreTPL (OldTpl);

  FreePool (Notify);
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
I2cHidStartRetrieveData (
  IN CIX_I2C_HID_PRIVATE  *This
  )
{
  if ((This == NULL) || (This->TimerEvent == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  return gBS->SetTimer (
                This->TimerEvent,
                TimerPeriodic,
                EFI_TIMER_PERIOD_MILLISECONDS (I2C_HID_POLL_PERIOD_MS)
                );
}

EFI_STATUS
EFIAPI
I2cHidStopRetrieveData (
  IN CIX_I2C_HID_PRIVATE  *This
  )
{
  if ((This == NULL) || (This->TimerEvent == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  return gBS->SetTimer (This->TimerEvent, TimerCancel, 0);
}

BOOLEAN
EFIAPI
I2cHidGetInterruptStatus (
  IN CIX_I2C_HID_PRIVATE  *This
  )
{
  I2C_BUS_PRIVATE  *I2cBusPrivate;
  BOOLEAN          Triggered;
  EFI_STATUS       Status;

  if ((This == NULL) || (This->I2cMaster == NULL)) {
    return FALSE;
  }

  I2cBusPrivate = I2C_BUS_PRIVATE_FROM_THIS (This->I2cMaster);
  Triggered     = FALSE;
  Status        = GpioGetIntStatusByPin (I2cBusPrivate->InterruptPin, &Triggered);
  if (EFI_ERROR (Status)) {
    return FALSE;
  }

  return Triggered;
}

VOID
EFIAPI
I2cHidPollingHandler (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  CIX_I2C_HID_PRIVATE  *HidIo;
  EFI_STATUS           Status;
  UINT16               PacketLen;
  UINT8                ReportId;
  UINT8                *Payload;
  HANDLER_NOTIFY       *Notify;

  HidIo = (CIX_I2C_HID_PRIVATE *)Context;
  if ((HidIo == NULL) || (HidIo->GetInterruptStatus == NULL) || (HidIo->I2cReadData == NULL)) {
    return;
  }

  if (!HidIo->GetInterruptStatus (HidIo)) {
    return;
  }

  ZeroMem (HidIo->I2cReadData, HidIo->HidDescriptor.wMaxInputLength);
  Status = ReadDataFromDevice (HidIo, HidIo->I2cReadData, HidIo->HidDescriptor.wMaxInputLength);
  if (EFI_ERROR (Status)) {
    return;
  }

  PacketLen = *(UINT16 *)HidIo->I2cReadData;
  if (PacketLen == 0) {
    return;
  }

  if (HidIo->ReportNumbered[INPUT_REPORT]) {
    ReportId = HidIo->I2cReadData[2];
    Payload  = &HidIo->I2cReadData[3];
  } else {
    ReportId = 0;
    Payload  = &HidIo->I2cReadData[2];
  }

  Notify = HidIo->HandlerNotifyEnum.DispatchNotify[ReportId];
  if ((Notify != NULL) && (Notify->HandleFunction != NULL)) {
    Notify->HandleFunction (Notify->Context, Payload);
  }
}
