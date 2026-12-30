/** @file

  DXE MM Communication driver using the OP-TEE StandaloneMM PTA conduit.

  Copyright (c) 2016-2021, Arm Limited. All rights reserved.<BR>

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Library/ArmLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/OpteeLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

#include <Protocol/MmCommunication2.h>

#include "MmCommunicate.h"

//
// Address and length of the pre-allocated NS communication buffer shared with
// the OP-TEE StandaloneMM environment.
//
STATIC ARM_MEMORY_REGION_DESCRIPTOR  mNsCommBuffMemRegion;

//
// Address and length of the OP-TEE message/command buffer converted at runtime.
//
STATIC ARM_MEMORY_REGION_DESCRIPTOR  mOpteeCommBuffMemRegion;

//
// Notification event when virtual address map is set.
//
STATIC EFI_EVENT  mSetVirtualAddressMapEvent;

//
// Handle to install the MM Communication Protocol.
//
STATIC EFI_HANDLE  mMmCommunicateHandle;

//
// OP-TEE StandaloneMM PTA UUID.
//
STATIC CONST EFI_GUID  mStmmPtaUuid = OPTEE_STMM_PTA_GUID;

/**
  Open an OP-TEE session to the StandaloneMM PTA with retry.

  @param[out] OpenSessionArg  Populated OP-TEE open session arguments.

  @retval EFI_SUCCESS         Session opened successfully.
  @retval EFI_DEVICE_ERROR    Failed after OPTEE_COMM_MAX_RETRIES attempts.
**/
STATIC
EFI_STATUS
OpenStmmSessionWithRetry (
  OUT OPTEE_OPEN_SESSION_ARG  *OpenSessionArg
  )
{
  EFI_STATUS  Status;
  UINTN       Attempt;

  ZeroMem (OpenSessionArg, sizeof (*OpenSessionArg));
  CopyGuid (&OpenSessionArg->Uuid, &mStmmPtaUuid);

  for (Attempt = 0; Attempt < OPTEE_COMM_MAX_RETRIES; Attempt++) {
    Status = OpteeOpenSession (OpenSessionArg);
    if (!EFI_ERROR (Status) && (OpenSessionArg->Return == OPTEE_SUCCESS)) {
      return EFI_SUCCESS;
    }

    DEBUG ((
      DEBUG_ERROR,
      "OP-TEE Open Session failed with return: %08x and return origin: %d\n",
      OpenSessionArg->Return,
      OpenSessionArg->ReturnOrigin
      ));
    MicroSecondDelay (OPTEE_COMM_RETRY_US);
  }

  return EFI_DEVICE_ERROR;
}

/**
  Invoke a function on an open StandaloneMM PTA session with retry.

  @param[in, out] InvokeArg   OP-TEE invoke function arguments.

  @retval EFI_SUCCESS         Function invoked successfully.
  @retval EFI_DEVICE_ERROR    Failed after OPTEE_COMM_MAX_RETRIES attempts.
**/
STATIC
EFI_STATUS
InvokeStmmFunctionWithRetry (
  IN OUT OPTEE_INVOKE_FUNCTION_ARG  *InvokeArg
  )
{
  EFI_STATUS  Status;
  UINTN       Attempt;

  for (Attempt = 0; Attempt < OPTEE_COMM_MAX_RETRIES; Attempt++) {
    Status = OpteeInvokeFunction (InvokeArg);
    if (!EFI_ERROR (Status) && (InvokeArg->Return == OPTEE_SUCCESS)) {
      return EFI_SUCCESS;
    }

    DEBUG ((
      DEBUG_ERROR,
      "OP-TEE Invoke Function failed with return: %x and return origin: %d\n",
      InvokeArg->Return,
      InvokeArg->ReturnOrigin
      ));
    MicroSecondDelay (OPTEE_COMM_RETRY_US);
  }

  return EFI_DEVICE_ERROR;
}

/**
  Close an open StandaloneMM PTA session with retry.

  @param[in] Session          Session identifier returned by OpteeOpenSession.

  @retval EFI_SUCCESS         Session closed successfully.
  @retval EFI_DEVICE_ERROR    Failed after OPTEE_COMM_MAX_RETRIES attempts.
**/
STATIC
EFI_STATUS
CloseStmmSessionWithRetry (
  IN UINT32  Session
  )
{
  EFI_STATUS  Status;
  UINTN       Attempt;

  for (Attempt = 0; Attempt < OPTEE_COMM_MAX_RETRIES; Attempt++) {
    Status = OpteeCloseSession (Session);
    if (!EFI_ERROR (Status)) {
      return EFI_SUCCESS;
    }

    DEBUG ((
      DEBUG_ERROR,
      "OP-TEE Close Session failed with status: %r\n",
      Status
      ));
    MicroSecondDelay (OPTEE_COMM_RETRY_US);
  }

  return EFI_DEVICE_ERROR;
}

/**
  Communicates with a registered handler.

  This function provides a service to send and receive messages from a registered UEFI service.

  @param[in] This                     The EFI_MM_COMMUNICATION2_PROTOCOL instance.
  @param[in, out] CommBufferPhysical  Physical address of the MM communication buffer
  @param[in, out] CommBufferVirtual   Virtual address of the MM communication buffer
  @param[in, out] CommSize            The size of the data buffer being passed in. On input,
                                      when not omitted, the buffer should cover EFI_MM_COMMUNICATE_HEADER
                                      and the value of MessageLength field. On exit, the size
                                      of data being returned. Zero if the handler does not
                                      wish to reply with any data. This parameter is optional
                                      and may be NULL.

  @retval EFI_SUCCESS            The message was successfully posted.
  @retval EFI_INVALID_PARAMETER  CommBufferPhysical or CommBufferVirtual was NULL, or
                                 integer value pointed by CommSize does not cover
                                 EFI_MM_COMMUNICATE_HEADER and the value of MessageLength
                                 field.
  @retval EFI_BAD_BUFFER_SIZE    The buffer is too large for the MM implementation.
                                 If this error is returned, the MessageLength field
                                 in the CommBuffer header or the integer pointed by
                                 CommSize, are updated to reflect the maximum payload
                                 size the implementation can accommodate.
  @retval EFI_BUFFER_TOO_SMALL   The response returned by MM is larger than *CommSize.
  @retval EFI_DEVICE_ERROR       OP-TEE session open or invoke failed after retries.

**/
EFI_STATUS
EFIAPI
MmCommunication2Communicate (
  IN CONST EFI_MM_COMMUNICATION2_PROTOCOL  *This,
  IN OUT VOID                              *CommBufferPhysical,
  IN OUT VOID                              *CommBufferVirtual,
  IN OUT UINTN                             *CommSize OPTIONAL
  )
{
  EFI_MM_COMMUNICATE_HEADER  *CommunicateHeader;
  EFI_MM_COMMUNICATE_HEADER  *ResponseHeader;
  OPTEE_OPEN_SESSION_ARG     OpenSessionArg;
  OPTEE_INVOKE_FUNCTION_ARG  InvokeFunctionArg;
  EFI_STATUS                 Status;
  EFI_STATUS                 CloseStatus;
  UINTN                      BufferSize;
  UINTN                      ResponseSize;
  UINTN                      MaxPayloadSize;

  //
  // Check parameters
  //
  if ((CommBufferVirtual == NULL) || (CommBufferPhysical == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (mNsCommBuffMemRegion.Length <= MM_COMMUNICATE_HEADER_SIZE) {
    return EFI_DEVICE_ERROR;
  }

  Status            = EFI_SUCCESS;
  MaxPayloadSize    = mNsCommBuffMemRegion.Length - MM_COMMUNICATE_HEADER_SIZE;
  CommunicateHeader = CommBufferVirtual;

  //
  // Validate MessageLength without integer overflow before computing BufferSize.
  //
  if ((CommunicateHeader->MessageLength == 0) ||
      (CommunicateHeader->MessageLength > MaxPayloadSize))
  {
    CommunicateHeader->MessageLength = MaxPayloadSize;
    BufferSize                       = mNsCommBuffMemRegion.Length;
    Status                           = EFI_BAD_BUFFER_SIZE;
  } else {
    BufferSize = CommunicateHeader->MessageLength + MM_COMMUNICATE_HEADER_SIZE;
  }

  //
  // If CommSize is not omitted, perform size inspection before proceeding.
  //
  if (CommSize != NULL) {
    //
    // This case can be used by the consumer of this driver to find out the
    // max size that can be used for allocating CommBuffer.
    //
    if ((*CommSize == 0) || (*CommSize > mNsCommBuffMemRegion.Length)) {
      *CommSize = mNsCommBuffMemRegion.Length;
      Status    = EFI_BAD_BUFFER_SIZE;
    }

    //
    // CommSize should cover at least MessageLength + header size.
    //
    if (!EFI_ERROR (Status) && (*CommSize < BufferSize)) {
      Status = EFI_INVALID_PARAMETER;
    }
  }

  //
  // MessageLength or CommSize check has failed, return before touching shared memory.
  //
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Copy communication payload into the shared NS buffer.
  //
  CopyMem (
    (VOID *)(UINTN)mNsCommBuffMemRegion.VirtualBase,
    CommBufferVirtual,
    BufferSize
    );

  //
  // Open OP-TEE session to StandaloneMM PTA.
  //
  Status = OpenStmmSessionWithRetry (&OpenSessionArg);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Invoke PTA_STMM_CMD_COMMUNICATE with:
  //   Params[0] = VALUE_INOUT  (PhysicalBase, BufferSize, 0)
  //   Params[1] = VALUE_OUTPUT (0, 0, 0)
  //   Params[2..3] = NONE
  //
  ZeroMem (&InvokeFunctionArg, sizeof (InvokeFunctionArg));
  InvokeFunctionArg.Function                        = PTA_STMM_CMD_COMMUNICATE;
  InvokeFunctionArg.Session                         = OpenSessionArg.Session;
  InvokeFunctionArg.Params[0].Attribute             = OPTEE_MESSAGE_ATTRIBUTE_TYPE_VALUE_INOUT;
  InvokeFunctionArg.Params[0].Union.Value.A         = mNsCommBuffMemRegion.PhysicalBase;
  InvokeFunctionArg.Params[0].Union.Value.B         = BufferSize;
  InvokeFunctionArg.Params[0].Union.Value.C         = 0;
  InvokeFunctionArg.Params[1].Attribute             = OPTEE_MESSAGE_ATTRIBUTE_TYPE_VALUE_OUTPUT;
  InvokeFunctionArg.Params[1].Union.Value.A         = 0;
  InvokeFunctionArg.Params[1].Union.Value.B         = 0;
  InvokeFunctionArg.Params[1].Union.Value.C         = 0;
  InvokeFunctionArg.Params[2].Attribute             = OPTEE_MESSAGE_ATTRIBUTE_TYPE_NONE;
  InvokeFunctionArg.Params[3].Attribute             = OPTEE_MESSAGE_ATTRIBUTE_TYPE_NONE;

  Status = InvokeStmmFunctionWithRetry (&InvokeFunctionArg);

  //
  // Always close the session; log error cleanly without clobbering a successful
  // invoke response.
  //
  CloseStatus = CloseStmmSessionWithRetry (OpenSessionArg.Session);
  if (EFI_ERROR (CloseStatus)) {
    DEBUG ((
      DEBUG_ERROR,
      "%a: Failed to close OP-TEE session %u: %r\n",
      __func__,
      OpenSessionArg.Session,
      CloseStatus
      ));
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Determine returned response size from the shared NS buffer header, clamped
  // safely to the shared buffer length.
  //
  ResponseHeader = (EFI_MM_COMMUNICATE_HEADER *)(UINTN)mNsCommBuffMemRegion.VirtualBase;
  if (ResponseHeader->MessageLength > MaxPayloadSize) {
    ResponseSize = mNsCommBuffMemRegion.Length;
  } else {
    ResponseSize = ResponseHeader->MessageLength + MM_COMMUNICATE_HEADER_SIZE;
  }

  if (CommSize != NULL) {
    if (ResponseSize > *CommSize) {
      CopyMem (
        CommBufferVirtual,
        (VOID *)(UINTN)mNsCommBuffMemRegion.VirtualBase,
        *CommSize
        );
      *CommSize = ResponseSize;
      return EFI_BUFFER_TOO_SMALL;
    }

    *CommSize = ResponseSize;
  }

  CopyMem (
    CommBufferVirtual,
    (VOID *)(UINTN)mNsCommBuffMemRegion.VirtualBase,
    ResponseSize
    );

  return EFI_SUCCESS;
}

//
// MM Communication Protocol instance
//
STATIC EFI_MM_COMMUNICATION2_PROTOCOL  mMmCommunication2 = {
  MmCommunication2Communicate
};

/**
  Notification callback on SetVirtualAddressMap event.

  Converts both the NS MM communication buffer and the OP-TEE message buffer
  virtual pointers and updates OpteeLib runtime buffer state.

  @param  Event          SetVirtualAddressMap event.
  @param  Context        A context when the SetVirtualAddressMap triggered.

**/
STATIC
VOID
EFIAPI
NotifySetVirtualAddressMap (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS  Status;
  UINTN       OpteeBase;
  UINTN       OpteeSize;

  Status = gRT->ConvertPointer (
                  EFI_OPTIONAL_PTR,
                  (VOID **)&mNsCommBuffMemRegion.VirtualBase
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((
      DEBUG_ERROR,
      "NotifySetVirtualAddressMap(): Unable to convert MM runtime pointer. Status:0x%r\n",
      Status
      ));
  } else {
    OpteeUpdateNsRuntimeBufferInfo (
      (UINTN)mNsCommBuffMemRegion.VirtualBase,
      (UINTN)mNsCommBuffMemRegion.Length
      );
  }

  OpteeBase = 0;
  OpteeSize = 0;
  Status    = OpteeGetFwOpteeCommunicateBufferInfo (&OpteeBase, &OpteeSize);
  if (!EFI_ERROR (Status) && (OpteeSize != 0)) {
    mOpteeCommBuffMemRegion.VirtualBase = OpteeBase;
    mOpteeCommBuffMemRegion.Length      = OpteeSize;

    Status = gRT->ConvertPointer (
                    EFI_OPTIONAL_PTR,
                    (VOID **)&mOpteeCommBuffMemRegion.VirtualBase
                    );
    if (EFI_ERROR (Status)) {
      DEBUG ((
        DEBUG_ERROR,
        "NotifySetVirtualAddressMap(): Unable to convert MM runtime pointer. Status:0x%r\n",
        Status
        ));
    } else {
      OpteeUpdateFwOpteeCommunicateNsRuntimeBufferInfo (
        (UINTN)mOpteeCommBuffMemRegion.VirtualBase,
        (UINTN)mOpteeCommBuffMemRegion.Length
        );
    }
  }
}

STATIC EFI_GUID *CONST  mGuidedEventGuid[] = {
  &gEfiEndOfDxeEventGroupGuid,
  &gEfiEventExitBootServicesGuid,
  &gEfiEventReadyToBootGuid,
};

STATIC EFI_EVENT  mGuidedEvent[ARRAY_SIZE (mGuidedEventGuid)];

/**
  Event notification that is fired when GUIDed Event Group is signaled.

  @param  Event                 The Event that is being processed, not used.
  @param  Context               Event Context (pointer to event group GUID).

**/
STATIC
VOID
EFIAPI
MmGuidedEventNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_MM_COMMUNICATE_HEADER  Header;
  UINTN                      Size;

  //
  // Use Guid to initialize EFI_MM_COMMUNICATE_HEADER structure
  //
  CopyGuid (&Header.HeaderGuid, Context);
  Header.MessageLength = 1;
  Header.Data[0]       = 0;

  Size = sizeof (Header);
  MmCommunication2Communicate (&mMmCommunication2, &Header, &Header, &Size);
}

/**
  The Entry Point for MM Communication

  Initializes OP-TEE, discovers the shared NS communication buffer, probes the
  StandaloneMM PTA, installs EFI_MM_COMMUNICATION2_PROTOCOL, and registers
  runtime virtual-address-change and guided event notifications.

  @param  ImageHandle    The firmware allocated handle for the EFI image.
  @param  SystemTable    A pointer to the EFI System Table.

  @retval EFI_SUCCESS    The entry point is executed successfully.
  @retval EFI_NOT_FOUND  OP-TEE or the StandaloneMM PTA is unavailable.
  @retval Other          Some error occurred when executing this entry point.

**/
EFI_STATUS
EFIAPI
MmCommunication2Initialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS              Status;
  UINTN                   Index;
  UINTN                   NsBase;
  UINTN                   NsSize;
  OPTEE_OPEN_SESSION_ARG  OpenSessionArg;

  if (!IsOpteePresent ()) {
    return EFI_NOT_FOUND;
  }

  Status = OpteeInit ();
  if (EFI_ERROR (Status)) {
    return EFI_NOT_FOUND;
  }

  NsBase = 0;
  NsSize = 0;
  Status = OpteeGetNsBufferInfo (&NsBase, &NsSize);
  if (EFI_ERROR (Status)) {
    return EFI_NOT_FOUND;
  }

  mNsCommBuffMemRegion.PhysicalBase = NsBase;
  // During boot, Virtual and Physical are the same.
  mNsCommBuffMemRegion.VirtualBase = mNsCommBuffMemRegion.PhysicalBase;
  mNsCommBuffMemRegion.Length      = NsSize;

  ASSERT (mNsCommBuffMemRegion.PhysicalBase != 0);
  ASSERT (mNsCommBuffMemRegion.Length != 0);

  //
  // Probe the StandaloneMM PTA to confirm it is available.
  //
  ZeroMem (&OpenSessionArg, sizeof (OpenSessionArg));
  CopyGuid (&OpenSessionArg.Uuid, &mStmmPtaUuid);
  Status = OpteeOpenSession (&OpenSessionArg);
  if (EFI_ERROR (Status) || (OpenSessionArg.Return != OPTEE_SUCCESS)) {
    return EFI_NOT_FOUND;
  }

  OpteeCloseSession (OpenSessionArg.Session);

  //
  // Install the communication protocol.
  //
  Status = gBS->InstallProtocolInterface (
                  &mMmCommunicateHandle,
                  &gEfiMmCommunication2ProtocolGuid,
                  EFI_NATIVE_INTERFACE,
                  &mMmCommunication2
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((
      DEBUG_ERROR,
      "MmCommunicationInitialize: Failed to install MM communication protocol\n"
      ));
    return Status;
  }

  //
  // Register notification callback when virtual address is associated
  // with the physical address.
  //
  Status = gBS->CreateEvent (
                  EVT_SIGNAL_VIRTUAL_ADDRESS_CHANGE,
                  TPL_NOTIFY,
                  NotifySetVirtualAddressMap,
                  NULL,
                  &mSetVirtualAddressMapEvent
                  );
  ASSERT_EFI_ERROR (Status);

  for (Index = 0; Index < ARRAY_SIZE (mGuidedEventGuid); Index++) {
    Status = gBS->CreateEventEx (
                    EVT_NOTIFY_SIGNAL,
                    TPL_CALLBACK,
                    MmGuidedEventNotify,
                    mGuidedEventGuid[Index],
                    mGuidedEventGuid[Index],
                    &mGuidedEvent[Index]
                    );
    ASSERT_EFI_ERROR (Status);
    if (EFI_ERROR (Status)) {
      while (Index-- > 0) {
        gBS->CloseEvent (mGuidedEvent[Index]);
      }

      goto UninstallProtocol;
    }
  }

  return EFI_SUCCESS;

UninstallProtocol:
  gBS->UninstallProtocolInterface (
         mMmCommunicateHandle,
         &gEfiMmCommunication2ProtocolGuid,
         &mMmCommunication2
         );

  return EFI_INVALID_PARAMETER;
}
