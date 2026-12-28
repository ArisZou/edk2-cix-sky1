/** @file
  EDK2 Entry Point & Protocol Binding for Modular GUI Display Engine.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "FormRenderer.h"
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>

STATIC EFI_HANDLE  mDriverHandle = NULL;

#define EDKII_UI_CONFIRM_RESET_PROTOCOL_GUID \
  { 0x6c1f0d9a, 0x2b47, 0x4e83, { 0x9a, 0x51, 0x7d, 0xc4, 0x2e, 0x88, 0x63, 0xf0 } }

typedef
BOOLEAN
(EFIAPI *EDKII_UI_CONFIRM_RESET)(
  VOID
  );

typedef struct {
  EDKII_UI_CONFIRM_RESET  ConfirmReset;
} EDKII_UI_CONFIRM_RESET_PROTOCOL;

STATIC EFI_GUID  mConfirmResetProtocolGuid = EDKII_UI_CONFIRM_RESET_PROTOCOL_GUID;

STATIC
BOOLEAN
EFIAPI
ProtocolConfirmReset (
  VOID
  )
{
  return GuiConfirmReset ();
}

STATIC EDKII_UI_CONFIRM_RESET_PROTOCOL  mConfirmResetProtocol = {
  ProtocolConfirmReset
};

STATIC
EFI_STATUS
EFIAPI
ProtocolFormDisplay (
  IN  FORM_DISPLAY_ENGINE_FORM  *FormData,
  OUT USER_INPUT                *UserInputData
  )
{
  return GuiRenderForm (FormData, UserInputData);
}

STATIC
VOID
EFIAPI
ProtocolExitDisplay (
  VOID
  )
{
  GuiExitDisplay ();
}

STATIC
UINTN
EFIAPI
ProtocolConfirmDataChange (
  VOID
  )
{
  return GuiConfirmDataChange ();
}

STATIC
EFI_STATUS
EFIAPI
ProtocolCreatePopup (
  IN  EFI_HII_POPUP_PROTOCOL   *This,
  IN  EFI_HII_POPUP_STYLE      PopupStyle,
  IN  EFI_HII_POPUP_TYPE       PopupType,
  IN  EFI_HII_HANDLE           HiiHandle,
  IN  EFI_STRING_ID            Message,
  OUT EFI_HII_POPUP_SELECTION  *UserSelection OPTIONAL
  )
{
  (VOID)This;
  return GuiCreatePopup (PopupStyle, PopupType, HiiHandle, Message, UserSelection);
}

STATIC EDKII_FORM_DISPLAY_ENGINE_PROTOCOL  mFormDisplayEngine = {
  ProtocolFormDisplay,
  ProtocolExitDisplay,
  ProtocolConfirmDataChange
};

STATIC EFI_HII_POPUP_PROTOCOL  mHiiPopup = {
  EFI_HII_POPUP_PROTOCOL_REVISION,
  ProtocolCreatePopup
};

EFI_STATUS
EFIAPI
InitializeDisplayEngine (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  (VOID)SystemTable;
  mDriverHandle = ImageHandle;

  return gBS->InstallMultipleProtocolInterfaces (
                &mDriverHandle,
                &gEdkiiFormDisplayEngineProtocolGuid,
                &mFormDisplayEngine,
                &gEfiHiiPopupProtocolGuid,
                &mHiiPopup,
                &mConfirmResetProtocolGuid,
                &mConfirmResetProtocol,
                NULL
                );
}

EFI_STATUS
EFIAPI
UnloadDisplayEngine (
  IN EFI_HANDLE  ImageHandle
  )
{
  GuiExitDisplay ();
  return gBS->UninstallMultipleProtocolInterfaces (
                ImageHandle,
                &gEdkiiFormDisplayEngineProtocolGuid,
                &mFormDisplayEngine,
                &gEfiHiiPopupProtocolGuid,
                &mHiiPopup,
                &mConfirmResetProtocolGuid,
                &mConfirmResetProtocol,
                NULL
                );
}
