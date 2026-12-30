/** @file
  Clean-room I2C HID Keyboard UEFI Driver.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include "I2cHidKeyboard.h"

//
// ComponentName / ComponentName2
//
STATIC EFI_UNICODE_STRING_TABLE  mI2cHidKeyboardDriverNameTable[] = {
  { "eng;en", L"Cix I2c Hid keyboard Driver" },
  { NULL,     NULL                           }
};

STATIC
EFI_STATUS
EFIAPI
I2cHidKeyboardComponentNameGetDriverName (
  IN  EFI_COMPONENT_NAME2_PROTOCOL  *This,
  IN  CHAR8                         *Language,
  OUT CHAR16                        **DriverName
  )
{
  return LookupUnicodeString2 (
           Language,
           This->SupportedLanguages,
           mI2cHidKeyboardDriverNameTable,
           DriverName,
           (BOOLEAN)(This == &gI2cHidKeyboardComponentName2)
           );
}

STATIC
EFI_STATUS
EFIAPI
I2cHidKeyboardComponentNameGetControllerName (
  IN  EFI_COMPONENT_NAME2_PROTOCOL  *This,
  IN  EFI_HANDLE                    ControllerHandle,
  IN  EFI_HANDLE                    ChildHandle        OPTIONAL,
  IN  CHAR8                         *Language,
  OUT CHAR16                        **ControllerName
  )
{
  return EFI_UNSUPPORTED;
}

EFI_COMPONENT_NAME_PROTOCOL  gI2cHidKeyboardComponentName = {
  (EFI_COMPONENT_NAME_GET_DRIVER_NAME)I2cHidKeyboardComponentNameGetDriverName,
  (EFI_COMPONENT_NAME_GET_CONTROLLER_NAME)I2cHidKeyboardComponentNameGetControllerName,
  "eng"
};

EFI_COMPONENT_NAME2_PROTOCOL  gI2cHidKeyboardComponentName2 = {
  I2cHidKeyboardComponentNameGetDriverName,
  I2cHidKeyboardComponentNameGetControllerName,
  "en"
};

//
// Key FIFO helpers
//
STATIC
BOOLEAN
IsFifoEmpty (
  IN CONST HID_KEY_FIFO  *Fifo
  )
{
  return (BOOLEAN)(Fifo->Head == Fifo->Tail);
}

STATIC
EFI_STATUS
PopKeyFifo (
  IN OUT HID_KEY_FIFO   *Fifo,
  OUT    HID_KEY_EVENT  *KeyEvent
  )
{
  if (Fifo->Head == Fifo->Tail) {
    return EFI_NOT_READY;
  }

  *KeyEvent  = Fifo->Buffer[Fifo->Head];
  Fifo->Head = (UINT8)((Fifo->Head + 1) & (HID_KB_FIFO_SIZE - 1));
  return EFI_SUCCESS;
}

STATIC
VOID
PushKeyFifo (
  IN OUT HID_KEY_FIFO         *Fifo,
  IN CONST HID_KEY_EVENT      *KeyEvent
  )
{
  HID_KEY_EVENT  Discard;
  UINT8          NextTail;

  NextTail = (UINT8)((Fifo->Tail + 1) & (HID_KB_FIFO_SIZE - 1));
  if (NextTail == Fifo->Head) {
    PopKeyFifo (Fifo, &Discard);
  }

  Fifo->Buffer[Fifo->Tail] = *KeyEvent;
  Fifo->Tail               = NextTail;
}

STATIC
BOOLEAN
IsUsageInBuffer (
  IN CONST UINT8  *Buffer,
  IN UINTN        Length,
  IN UINT8        Usage
  )
{
  UINTN  Index;

  for (Index = 0; Index < Length; Index++) {
    if (Buffer[Index] == Usage) {
      return TRUE;
    }
  }

  return FALSE;
}

//
// Event callbacks (Repeat timer, LED output report, Ctrl-Alt-Del warm reset, KeyNotify)
//
STATIC
VOID
StopRepeatTimer (
  IN OUT HID_KB_DEV  *KbDev
  )
{
  if (KbDev->RepeatTimer != NULL) {
    gBS->CloseEvent (KbDev->RepeatTimer);
    KbDev->RepeatTimer = NULL;
  }
}

STATIC
VOID
EFIAPI
HidKbRepeatTimerHandler (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  HID_KB_DEV  *KbDev;

  KbDev = (HID_KB_DEV *)Context;
  if (KbDev == NULL || KbDev->RepeatKey.Down == 0) {
    return;
  }

  PushKeyFifo (&KbDev->KeyFifo, &KbDev->RepeatKey);
  gBS->SetTimer (
         KbDev->RepeatTimer,
         TimerRelative,
         EFI_TIMER_PERIOD_MILLISECONDS (HID_KB_REPEAT_RATE_MS)
         );
}

STATIC
VOID
EFIAPI
HidKbLedEventHandler (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  HID_KB_DEV               *KbDev;
  CIX_HID_DEVICE_PROTOCOL  *CixHidDev;
  CIX_I2C_HID_PRIVATE      *HidIo;
  UINT8                    ReportBuf[2];

  KbDev = (HID_KB_DEV *)Context;
  if (KbDev == NULL || KbDev->CixHidDev == NULL || KbDev->CixHidDev->CixHidService == NULL) {
    return;
  }

  CixHidDev = KbDev->CixHidDev;
  HidIo     = &CixHidDev->CixHidService->I2cHidPrivate;
  if (HidIo->SendingOutputReport == NULL) {
    return;
  }

  ReportBuf[0] = CixHidDev->ReportId;
  ReportBuf[1] = KbDev->LedState;
  HidIo->SendingOutputReport (HidIo, ReportBuf, sizeof (ReportBuf));
}

STATIC
VOID
EFIAPI
HidKbResetEventHandler (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  gRT->ResetSystem (EfiResetWarm, EFI_SUCCESS, 0, NULL);
}

STATIC
VOID
EFIAPI
HidKbKeyNotifyEventHandler (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  HID_KB_NOTIFY_ENTRY  *Entry;
  EFI_KEY_DATA         KeyData;
  EFI_TPL              OldTpl;

  Entry = (HID_KB_NOTIFY_ENTRY *)Context;
  if (Entry == NULL || Entry->NotifyFunction == NULL) {
    return;
  }

  while (TRUE) {
    OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
    if (Entry->Head == Entry->Tail) {
      gBS->RestoreTPL (OldTpl);
      break;
    }

    KeyData     = Entry->Queue[Entry->Head];
    Entry->Head = (Entry->Head + 1) % HID_KB_NOTIFY_FIFO_SIZE;
    gBS->RestoreTPL (OldTpl);

    Entry->NotifyFunction (&KeyData);
  }
}

STATIC
BOOLEAN
IsKeyNotifyMatch (
  IN CONST EFI_KEY_DATA  *RegisteredData,
  IN CONST EFI_KEY_DATA  *InputData
  )
{
  if ((RegisteredData->Key.ScanCode != SCAN_NULL) ||
      (RegisteredData->Key.UnicodeChar != CHAR_NULL))
  {
    if ((RegisteredData->Key.ScanCode != InputData->Key.ScanCode) ||
        (RegisteredData->Key.UnicodeChar != InputData->Key.UnicodeChar))
    {
      return FALSE;
    }
  }

  if ((RegisteredData->KeyState.KeyShiftState & EFI_SHIFT_STATE_VALID) != 0) {
    if (RegisteredData->KeyState.KeyShiftState != InputData->KeyState.KeyShiftState) {
      return FALSE;
    }
  }

  if ((RegisteredData->KeyState.KeyToggleState & EFI_TOGGLE_STATE_VALID) != 0) {
    if (RegisteredData->KeyState.KeyToggleState != InputData->KeyState.KeyToggleState) {
      return FALSE;
    }
  }

  return TRUE;
}

STATIC
VOID
DispatchKeyNotifies (
  IN HID_KB_DEV          *KbDev,
  IN CONST EFI_KEY_DATA  *KeyData
  )
{
  LIST_ENTRY           *Link;
  HID_KB_NOTIFY_ENTRY  *Entry;
  UINTN                NextTail;

  for (Link = GetFirstNode (&KbDev->NotifyList);
       !IsNull (&KbDev->NotifyList, Link);
       Link = GetNextNode (&KbDev->NotifyList, Link))
  {
    Entry = HID_KB_NOTIFY_FROM_ENTRY (Link);
    if (!IsKeyNotifyMatch (&Entry->KeyData, KeyData)) {
      continue;
    }

    NextTail = (Entry->Tail + 1) % HID_KB_NOTIFY_FIFO_SIZE;
    if (NextTail == Entry->Head) {
      Entry->Head = (Entry->Head + 1) % HID_KB_NOTIFY_FIFO_SIZE;
    }

    Entry->Queue[Entry->Tail] = *KeyData;
    Entry->Tail               = NextTail;
    gBS->SignalEvent (Entry->NotifyEvent);
  }
}

STATIC
VOID
SyncLedStateFromToggle (
  IN OUT HID_KB_DEV  *KbDev
  )
{
  UINT8  Led;

  Led = 0;
  if ((KbDev->KeyToggleState & EFI_NUM_LOCK_ACTIVE) != 0) {
    Led |= HID_KB_LED_NUM_LOCK;
  }

  if ((KbDev->KeyToggleState & EFI_CAPS_LOCK_ACTIVE) != 0) {
    Led |= HID_KB_LED_CAPS_LOCK;
  }

  if ((KbDev->KeyToggleState & EFI_SCROLL_LOCK_ACTIVE) != 0) {
    Led |= HID_KB_LED_SCROLL_LOCK;
  }

  KbDev->LedState = Led;
  if (KbDev->LedEvent != NULL) {
    gBS->SignalEvent (KbDev->LedEvent);
  }
}

//
// HID key state and translation
//
STATIC
BOOLEAN
IsModifierOrToggleKey (
  IN UINT8  Usage
  )
{
  if (Usage >= HID_KEY_MAP_COUNT) {
    return FALSE;
  }

  return (BOOLEAN)((mHidKeyMap[Usage].ShiftState != 0) ||
                   (mHidKeyMap[Usage].ToggleState != 0));
}

STATIC
VOID
UpdateModifierAndToggleState (
  IN OUT HID_KB_DEV           *KbDev,
  IN CONST HID_KEY_EVENT      *KeyEvent
  )
{
  UINT32  ShiftBit;
  UINT8   ToggleBit;

  if (KeyEvent->Usage >= HID_KEY_MAP_COUNT) {
    return;
  }

  ShiftBit  = mHidKeyMap[KeyEvent->Usage].ShiftState;
  ToggleBit = mHidKeyMap[KeyEvent->Usage].ToggleState;

  if (ShiftBit != 0) {
    if (KeyEvent->Down != 0) {
      KbDev->KeyShiftState |= ShiftBit;
    } else {
      KbDev->KeyShiftState &= ~ShiftBit;
    }

    KbDev->KeyShiftState |= EFI_SHIFT_STATE_VALID;
  }

  if ((ToggleBit != 0) && (KeyEvent->Down != 0)) {
    KbDev->KeyToggleState ^= ToggleBit;
    KbDev->KeyToggleState |= EFI_TOGGLE_STATE_VALID;
    SyncLedStateFromToggle (KbDev);
  }
}

STATIC
VOID
FillCurrentKeyState (
  IN  HID_KB_DEV     *KbDev,
  OUT EFI_KEY_STATE  *KeyState
  )
{
  KeyState->KeyShiftState  = KbDev->KeyShiftState | EFI_SHIFT_STATE_VALID;
  KeyState->KeyToggleState = KbDev->KeyToggleState | EFI_TOGGLE_STATE_VALID;
  if (KbDev->IsSupportPartialKey) {
    KeyState->KeyToggleState |= EFI_KEY_STATE_EXPOSED;
  }
}

STATIC
EFI_STATUS
ConvertHidUsageToKeyData (
  IN  HID_KB_DEV    *KbDev,
  IN  UINT8         Usage,
  OUT EFI_KEY_DATA  *KeyData
  )
{
  CONST HID_KEY_MAP_ENTRY  *Map;
  BOOLEAN                  ShiftActive;
  BOOLEAN                  CapsActive;
  BOOLEAN                  NumActive;
  CHAR16                   Unicode;
  UINT16                   ScanCode;

  if (Usage >= HID_KEY_MAP_COUNT) {
    return EFI_NOT_READY;
  }

  Map      = &mHidKeyMap[Usage];
  ScanCode = Map->ScanCode;
  Unicode  = Map->UnshiftedUnicode;

  FillCurrentKeyState (KbDev, &KeyData->KeyState);

  //
  // Ctrl-Alt-Del warm reset
  //
  if ((ScanCode == SCAN_DELETE) &&
      ((KbDev->KeyShiftState & (EFI_LEFT_CONTROL_PRESSED | EFI_RIGHT_CONTROL_PRESSED)) != 0) &&
      ((KbDev->KeyShiftState & (EFI_LEFT_ALT_PRESSED | EFI_RIGHT_ALT_PRESSED)) != 0))
  {
    if (KbDev->ResetEvent != NULL) {
      gBS->SignalEvent (KbDev->ResetEvent);
    }

    KeyData->Key.ScanCode    = SCAN_NULL;
    KeyData->Key.UnicodeChar = CHAR_NULL;
    return EFI_SUCCESS;
  }

  ShiftActive = (BOOLEAN)((KbDev->KeyShiftState & (EFI_LEFT_SHIFT_PRESSED | EFI_RIGHT_SHIFT_PRESSED)) != 0);
  CapsActive  = (BOOLEAN)((KbDev->KeyToggleState & EFI_CAPS_LOCK_ACTIVE) != 0);
  NumActive   = (BOOLEAN)((KbDev->KeyToggleState & EFI_NUM_LOCK_ACTIVE) != 0);

  //
  // Numeric keypad keys (0x59..0x63) have both ScanCode (arrows/nav) and UnshiftedUnicode (digits/dot)
  //
  if ((Usage >= 0x59) && (Usage <= 0x63)) {
    if (NumActive && !ShiftActive) {
      ScanCode = SCAN_NULL;
    } else {
      Unicode = CHAR_NULL;
    }
  } else {
    if (ShiftActive && (Map->ShiftedUnicode != CHAR_NULL)) {
      Unicode = Map->ShiftedUnicode;
    }

    if (CapsActive) {
      if ((Unicode >= L'a') && (Unicode <= L'z')) {
        Unicode = Map->ShiftedUnicode;
      } else if ((Unicode >= L'A') && (Unicode <= L'Z')) {
        Unicode = Map->UnshiftedUnicode;
      }
    }
  }

  KeyData->Key.ScanCode    = ScanCode;
  KeyData->Key.UnicodeChar = Unicode;

  if ((ScanCode == SCAN_NULL) && (Unicode == CHAR_NULL) && !KbDev->IsSupportPartialKey) {
    return EFI_NOT_READY;
  }

  return EFI_SUCCESS;
}

//
// HID Input Report callback invoked by I2cHidServiceDriver
//
STATIC
VOID
EFIAPI
I2cHidKeyboardReportCallback (
  IN VOID   *Context,
  IN UINT8  *Data
  )
{
  HID_KB_DEV     *KbDev;
  UINT8          *CurMod;
  UINT8          *CurKeys;
  UINTN          Index;
  UINT8          OldModByte;
  UINT8          CurModByte;
  UINT8          DiffMod;
  HID_KEY_EVENT  KeyEvent;
  EFI_KEY_DATA   KeyData;
  EFI_STATUS     Status;
  EFI_TPL        OldTpl;

  KbDev = (HID_KB_DEV *)Context;
  if ((KbDev == NULL) || (Data == NULL) ||
      (KbDev->ModifierField == NULL) || (KbDev->KeyField == NULL))
  {
    return;
  }

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);

  CurMod  = Data + (KbDev->ModifierField->ReportOffset >> 3);
  CurKeys = Data + (KbDev->KeyField->ReportOffset >> 3);

  //
  // 1. Diff modifier byte (8 bits -> Usages 0xE0..0xE7)
  //
  OldModByte = KbDev->LastModifierBuf[0];
  CurModByte = CurMod[0];
  DiffMod    = (UINT8)(OldModByte ^ CurModByte);

  for (Index = 0; Index < HID_MODIFIER_COUNT; Index++) {
    if ((DiffMod & mHidModifierMap[Index].BitMask) != 0) {
      KeyEvent.Usage = mHidModifierMap[Index].HidUsage;
      KeyEvent.Down  = ((CurModByte & mHidModifierMap[Index].BitMask) != 0) ? 1 : 0;
      PushKeyFifo (&KbDev->KeyFifo, &KeyEvent);
    }
  }

  //
  // 2. Diff keycode array (released keys, then newly pressed keys)
  //
  for (Index = 0; Index < KbDev->LastKeyCount; Index++) {
    UINT8  OldUsage;
    UINT8  CurUsage;

    OldUsage = KbDev->LastKeyBuf[Index];
    if ((OldUsage > 3) && (OldUsage < HID_KEY_MAP_COUNT) &&
        !IsUsageInBuffer (CurKeys, KbDev->LastKeyCount, OldUsage))
    {
      KeyEvent.Usage = OldUsage;
      KeyEvent.Down  = 0;
      if (mHidKeyMap[OldUsage].ShiftState != 0) {
        PushKeyFifo (&KbDev->KeyFifo, &KeyEvent);
      }

      if (OldUsage == KbDev->RepeatKey.Usage) {
        ZeroMem (&KbDev->RepeatKey, sizeof (KbDev->RepeatKey));
        StopRepeatTimer (KbDev);
      }
    }

    CurUsage = CurKeys[Index];
    if ((CurUsage > 3) && (CurUsage < HID_KEY_MAP_COUNT) &&
        !IsUsageInBuffer (KbDev->LastKeyBuf, KbDev->LastKeyCount, CurUsage))
    {
      KeyEvent.Usage = CurUsage;
      KeyEvent.Down  = 1;
      PushKeyFifo (&KbDev->KeyFifo, &KeyEvent);

      if (!IsModifierOrToggleKey (CurUsage)) {
        KbDev->RepeatKey = KeyEvent;
        StopRepeatTimer (KbDev);
        Status = gBS->CreateEvent (
                        EVT_TIMER | EVT_NOTIFY_SIGNAL,
                        TPL_NOTIFY,
                        HidKbRepeatTimerHandler,
                        KbDev,
                        &KbDev->RepeatTimer
                        );
        if (!EFI_ERROR (Status)) {
          gBS->SetTimer (
                 KbDev->RepeatTimer,
                 TimerRelative,
                 EFI_TIMER_PERIOD_MILLISECONDS (HID_KB_REPEAT_DELAY_MS)
                 );
        }

        //
        // Dispatch registered key notifications immediately on press
        //
        if (!IsListEmpty (&KbDev->NotifyList)) {
          Status = ConvertHidUsageToKeyData (KbDev, CurUsage, &KeyData);
          if (!EFI_ERROR (Status)) {
            DispatchKeyNotifies (KbDev, &KeyData);
          }
        }
      }
    }
  }

  CopyMem (KbDev->LastModifierBuf, CurMod, KbDev->LastModifierLen);
  CopyMem (KbDev->LastKeyBuf, CurKeys, KbDev->LastKeyCount);

  gBS->RestoreTPL (OldTpl);
}

//
// Shared key-read worker
//
STATIC
EFI_STATUS
ReadNextKeyData (
  IN  HID_KB_DEV    *KbDev,
  IN  BOOLEAN       IncludePartial,
  OUT EFI_KEY_DATA  *KeyData
  )
{
  HID_KEY_EVENT  KeyEvent;
  EFI_STATUS     Status;
  EFI_TPL        OldTpl;

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);

  while (TRUE) {
    Status = PopKeyFifo (&KbDev->KeyFifo, &KeyEvent);
    if (EFI_ERROR (Status)) {
      ZeroMem (&KeyData->Key, sizeof (KeyData->Key));
      if (IncludePartial && KbDev->IsSupportPartialKey) {
        FillCurrentKeyState (KbDev, &KeyData->KeyState);
      } else {
        ZeroMem (&KeyData->KeyState, sizeof (KeyData->KeyState));
      }

      gBS->RestoreTPL (OldTpl);
      return EFI_NOT_READY;
    }

    if (IsModifierOrToggleKey (KeyEvent.Usage)) {
      UpdateModifierAndToggleState (KbDev, &KeyEvent);
      if (IncludePartial && KbDev->IsSupportPartialKey) {
        KeyData->Key.ScanCode    = SCAN_NULL;
        KeyData->Key.UnicodeChar = CHAR_NULL;
        FillCurrentKeyState (KbDev, &KeyData->KeyState);
        DispatchKeyNotifies (KbDev, KeyData);
        gBS->RestoreTPL (OldTpl);
        return EFI_SUCCESS;
      }

      continue;
    }

    if (KeyEvent.Down == 0) {
      continue;
    }

    Status = ConvertHidUsageToKeyData (KbDev, KeyEvent.Usage, KeyData);
    if (!EFI_ERROR (Status)) {
      gBS->RestoreTPL (OldTpl);
      return EFI_SUCCESS;
    }
  }
}

//
// EFI_SIMPLE_TEXT_INPUT_PROTOCOL implementation
//
STATIC
EFI_STATUS
EFIAPI
HidKbReset (
  IN EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  IN BOOLEAN                         ExtendedVerification
  )
{
  HID_KB_DEV  *KbDev;
  EFI_TPL     OldTpl;

  KbDev  = HID_KB_DEV_FROM_SIMPLE_INPUT (This);
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);

  ZeroMem (&KbDev->KeyFifo, sizeof (KbDev->KeyFifo));
  ZeroMem (&KbDev->RepeatKey, sizeof (KbDev->RepeatKey));
  StopRepeatTimer (KbDev);

  if (KbDev->LastModifierBuf != NULL) {
    ZeroMem (KbDev->LastModifierBuf, KbDev->LastModifierLen);
  }

  if (KbDev->LastKeyBuf != NULL) {
    ZeroMem (KbDev->LastKeyBuf, KbDev->LastKeyCount);
  }

  KbDev->KeyShiftState  = EFI_SHIFT_STATE_VALID;
  KbDev->KeyToggleState = EFI_TOGGLE_STATE_VALID;
  SyncLedStateFromToggle (KbDev);

  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
HidKbReadKeyStroke (
  IN  EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  OUT EFI_INPUT_KEY                   *Key
  )
{
  HID_KB_DEV    *KbDev;
  EFI_KEY_DATA  KeyData;
  EFI_STATUS    Status;

  if (Key == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  KbDev  = HID_KB_DEV_FROM_SIMPLE_INPUT (This);
  Status = ReadNextKeyData (KbDev, FALSE, &KeyData);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  *Key = KeyData.Key;
  return EFI_SUCCESS;
}

STATIC
VOID
EFIAPI
HidKbWaitForKey (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  HID_KB_DEV     *KbDev;
  HID_KEY_EVENT  KeyEvent;
  EFI_KEY_DATA   KeyData;
  EFI_TPL        OldTpl;

  KbDev  = (HID_KB_DEV *)Context;
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);

  while (!IsFifoEmpty (&KbDev->KeyFifo)) {
    KeyEvent = KbDev->KeyFifo.Buffer[KbDev->KeyFifo.Head];
    if (IsModifierOrToggleKey (KeyEvent.Usage)) {
      PopKeyFifo (&KbDev->KeyFifo, &KeyEvent);
      UpdateModifierAndToggleState (KbDev, &KeyEvent);
      continue;
    }

    if (KeyEvent.Down == 0) {
      PopKeyFifo (&KbDev->KeyFifo, &KeyEvent);
      continue;
    }

    if (!EFI_ERROR (ConvertHidUsageToKeyData (KbDev, KeyEvent.Usage, &KeyData)) &&
        ((KeyData.Key.ScanCode != SCAN_NULL) || (KeyData.Key.UnicodeChar != CHAR_NULL)))
    {
      gBS->SignalEvent (Event);
      break;
    }

    PopKeyFifo (&KbDev->KeyFifo, &KeyEvent);
  }

  gBS->RestoreTPL (OldTpl);
}

//
// EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL implementation
//
STATIC
EFI_STATUS
EFIAPI
HidKbResetEx (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN BOOLEAN                            ExtendedVerification
  )
{
  HID_KB_DEV  *KbDev;
  EFI_STATUS  Status;

  KbDev  = HID_KB_DEV_FROM_SIMPLE_INPUT_EX (This);
  Status = KbDev->SimpleInput.Reset (&KbDev->SimpleInput, ExtendedVerification);
  if (!EFI_ERROR (Status)) {
    KbDev->IsSupportPartialKey = FALSE;
  }

  return Status;
}

STATIC
EFI_STATUS
EFIAPI
HidKbReadKeyStrokeEx (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  OUT EFI_KEY_DATA                       *KeyData
  )
{
  HID_KB_DEV  *KbDev;

  if (KeyData == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  KbDev = HID_KB_DEV_FROM_SIMPLE_INPUT_EX (This);
  return ReadNextKeyData (KbDev, TRUE, KeyData);
}

STATIC
VOID
EFIAPI
HidKbWaitForKeyEx (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  HID_KB_DEV  *KbDev;

  KbDev = (HID_KB_DEV *)Context;
  if (!IsFifoEmpty (&KbDev->KeyFifo)) {
    gBS->SignalEvent (Event);
  }
}

STATIC
EFI_STATUS
EFIAPI
HidKbSetState (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN EFI_KEY_TOGGLE_STATE               *KeyToggleState
  )
{
  HID_KB_DEV  *KbDev;
  EFI_TPL     OldTpl;

  if (KeyToggleState == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if ((*KeyToggleState & EFI_TOGGLE_STATE_VALID) == 0) {
    return EFI_UNSUPPORTED;
  }

  KbDev  = HID_KB_DEV_FROM_SIMPLE_INPUT_EX (This);
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);

  KbDev->KeyToggleState      = *KeyToggleState;
  KbDev->IsSupportPartialKey = (BOOLEAN)((*KeyToggleState & EFI_KEY_STATE_EXPOSED) != 0);
  SyncLedStateFromToggle (KbDev);

  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
HidKbRegisterKeyNotify (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN  EFI_KEY_DATA                       *KeyData,
  IN  EFI_KEY_NOTIFY_FUNCTION            KeyNotificationFunction,
  OUT VOID                               **NotifyHandle
  )
{
  HID_KB_DEV           *KbDev;
  HID_KB_NOTIFY_ENTRY  *Entry;
  EFI_STATUS           Status;
  EFI_TPL              OldTpl;

  if ((KeyData == NULL) || (KeyNotificationFunction == NULL) || (NotifyHandle == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  KbDev = HID_KB_DEV_FROM_SIMPLE_INPUT_EX (This);

  Entry = AllocateZeroPool (sizeof (HID_KB_NOTIFY_ENTRY));
  if (Entry == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Entry->Signature      = HID_KB_NOTIFY_SIGNATURE;
  Entry->KeyData        = *KeyData;
  Entry->NotifyFunction = KeyNotificationFunction;

  Status = gBS->CreateEvent (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  HidKbKeyNotifyEventHandler,
                  Entry,
                  &Entry->NotifyEvent
                  );
  if (EFI_ERROR (Status)) {
    FreePool (Entry);
    return Status;
  }

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  InsertTailList (&KbDev->NotifyList, &Entry->NotifyEntry);
  gBS->RestoreTPL (OldTpl);

  *NotifyHandle = Entry;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
HidKbUnregisterKeyNotify (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN VOID                               *NotificationHandle
  )
{
  HID_KB_DEV           *KbDev;
  LIST_ENTRY           *Link;
  HID_KB_NOTIFY_ENTRY  *Entry;
  EFI_TPL              OldTpl;

  if (NotificationHandle == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  KbDev  = HID_KB_DEV_FROM_SIMPLE_INPUT_EX (This);
  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);

  for (Link = GetFirstNode (&KbDev->NotifyList);
       !IsNull (&KbDev->NotifyList, Link);
       Link = GetNextNode (&KbDev->NotifyList, Link))
  {
    Entry = HID_KB_NOTIFY_FROM_ENTRY (Link);
    if (Entry == NotificationHandle) {
      RemoveEntryList (&Entry->NotifyEntry);
      gBS->RestoreTPL (OldTpl);
      if (Entry->NotifyEvent != NULL) {
        gBS->CloseEvent (Entry->NotifyEvent);
      }

      FreePool (Entry);
      return EFI_SUCCESS;
    }
  }

  gBS->RestoreTPL (OldTpl);
  return EFI_INVALID_PARAMETER;
}

//
// Resource cleanup helper
//
STATIC
VOID
CleanupHidKbDev (
  IN OUT HID_KB_DEV  *KbDev
  )
{
  LIST_ENTRY           *Link;
  HID_KB_NOTIFY_ENTRY  *Entry;

  if (KbDev == NULL) {
    return;
  }

  StopRepeatTimer (KbDev);

  if (KbDev->SimpleInput.WaitForKey != NULL) {
    gBS->CloseEvent (KbDev->SimpleInput.WaitForKey);
    KbDev->SimpleInput.WaitForKey = NULL;
  }

  if (KbDev->SimpleInputEx.WaitForKeyEx != NULL) {
    gBS->CloseEvent (KbDev->SimpleInputEx.WaitForKeyEx);
    KbDev->SimpleInputEx.WaitForKeyEx = NULL;
  }

  if (KbDev->LedEvent != NULL) {
    gBS->CloseEvent (KbDev->LedEvent);
    KbDev->LedEvent = NULL;
  }

  if (KbDev->ResetEvent != NULL) {
    gBS->CloseEvent (KbDev->ResetEvent);
    KbDev->ResetEvent = NULL;
  }

  while (!IsListEmpty (&KbDev->NotifyList)) {
    Link  = GetFirstNode (&KbDev->NotifyList);
    Entry = HID_KB_NOTIFY_FROM_ENTRY (Link);
    RemoveEntryList (Link);
    if (Entry->NotifyEvent != NULL) {
      gBS->CloseEvent (Entry->NotifyEvent);
    }

    FreePool (Entry);
  }

  if (KbDev->LastModifierBuf != NULL) {
    FreePool (KbDev->LastModifierBuf);
    KbDev->LastModifierBuf = NULL;
  }

  if (KbDev->LastKeyBuf != NULL) {
    FreePool (KbDev->LastKeyBuf);
    KbDev->LastKeyBuf = NULL;
  }
}

//
// EFI_DRIVER_BINDING_PROTOCOL implementation
//
STATIC
EFI_STATUS
EFIAPI
I2cHidKeyboardSupported (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  )
{
  EFI_STATUS               Status;
  CIX_HID_DEVICE_PROTOCOL  *CixHidDev;

  Status = gBS->OpenProtocol (
                  Controller,
                  &gCixHidDeviceProtocolGuid,
                  (VOID **)&CixHidDev,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  gBS->CloseProtocol (
         Controller,
         &gCixHidDeviceProtocolGuid,
         This->DriverBindingHandle,
         Controller
         );

  if (CixHidDev->HidDevType != HID_DEV_TYPE_KEYBOARD) {
    return EFI_UNSUPPORTED;
  }

  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiSimpleTextInProtocolGuid,
                  NULL,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_TEST_PROTOCOL
                  );
  if (!EFI_ERROR (Status)) {
    return EFI_ALREADY_STARTED;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
I2cHidKeyboardStart (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  )
{
  EFI_STATUS               Status;
  CIX_HID_DEVICE_PROTOCOL  *CixHidDev;
  CIX_HID_SERVICE_BINDING  *HidService;
  HID_KB_DEV               *KbDev;
  BOOLEAN                  ProtocolsInstalled;

  ProtocolsInstalled = FALSE;
  KbDev              = NULL;

  Status = gBS->OpenProtocol (
                  Controller,
                  &gCixHidDeviceProtocolGuid,
                  (VOID **)&CixHidDev,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_BY_DRIVER
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  HidService = CixHidDev->CixHidService;
  if (HidService == NULL) {
    Status = EFI_UNSUPPORTED;
    goto ErrorExit;
  }

  KbDev = AllocateZeroPool (sizeof (HID_KB_DEV));
  if (KbDev == NULL) {
    Status = EFI_OUT_OF_RESOURCES;
    goto ErrorExit;
  }

  KbDev->Signature      = HID_KB_DEV_SIGNATURE;
  KbDev->CixHidDev      = CixHidDev;
  KbDev->ReportId       = CixHidDev->ReportId;
  KbDev->KeyShiftState  = EFI_SHIFT_STATE_VALID;
  KbDev->KeyToggleState = EFI_TOGGLE_STATE_VALID;
  InitializeListHead (&KbDev->NotifyList);

  //
  // Locate HID reports and required fields before installing protocols
  //
  KbDev->InputReport   = HidGetReportById (&HidService->HidReportList, KbDev->ReportId, INPUT_REPORT);
  KbDev->OutputReport  = HidGetReportById (&HidService->HidReportList, KbDev->ReportId, OUTPUT_REPORT);
  KbDev->FeatureReport = HidGetReportById (&HidService->HidReportList, KbDev->ReportId, FEATURE_REPORT);

  if (KbDev->InputReport == NULL) {
    Status = EFI_UNSUPPORTED;
    goto ErrorExit;
  }

  KbDev->ModifierField = HidGetReportFieldByUsage (
                           KbDev->InputReport,
                           SET_USAGE (HID_UP_KEYBOARD, HID_KEYBOARD_LEFT_CTRL)
                           );
  KbDev->KeyField = HidGetReportFieldByUsage (
                      KbDev->InputReport,
                      SET_USAGE (HID_UP_KEYBOARD, 0)
                      );
  if ((KbDev->ModifierField == NULL) || (KbDev->KeyField == NULL)) {
    Status = EFI_UNSUPPORTED;
    goto ErrorExit;
  }

  KbDev->LastModifierLen = KbDev->ModifierField->ReportCount >> 3;
  if (KbDev->LastModifierLen == 0) {
    KbDev->LastModifierLen = 1;
  }

  KbDev->LastKeyCount = KbDev->KeyField->ReportCount;
  if (KbDev->LastKeyCount == 0) {
    Status = EFI_UNSUPPORTED;
    goto ErrorExit;
  }

  KbDev->LastModifierBuf = AllocateZeroPool (KbDev->LastModifierLen);
  KbDev->LastKeyBuf      = AllocateZeroPool (KbDev->LastKeyCount);
  if ((KbDev->LastModifierBuf == NULL) || (KbDev->LastKeyBuf == NULL)) {
    Status = EFI_OUT_OF_RESOURCES;
    goto ErrorExit;
  }

  if (KbDev->OutputReport != NULL) {
    KbDev->LedField = HidGetReportFieldByUsage (
                        KbDev->OutputReport,
                        SET_USAGE (HID_UP_LED, HID_LED_NUM_LOCK)
                        );
  }

  //
  // Initialize SimpleTextIn and SimpleTextInputEx protocols and events
  //
  KbDev->SimpleInput.Reset         = HidKbReset;
  KbDev->SimpleInput.ReadKeyStroke = HidKbReadKeyStroke;

  KbDev->SimpleInputEx.Reset               = HidKbResetEx;
  KbDev->SimpleInputEx.ReadKeyStrokeEx     = HidKbReadKeyStrokeEx;
  KbDev->SimpleInputEx.SetState            = HidKbSetState;
  KbDev->SimpleInputEx.RegisterKeyNotify   = HidKbRegisterKeyNotify;
  KbDev->SimpleInputEx.UnregisterKeyNotify = HidKbUnregisterKeyNotify;

  Status = gBS->CreateEvent (
                  EVT_NOTIFY_WAIT,
                  TPL_NOTIFY,
                  HidKbWaitForKey,
                  KbDev,
                  &KbDev->SimpleInput.WaitForKey
                  );
  if (EFI_ERROR (Status)) {
    goto ErrorExit;
  }

  Status = gBS->CreateEvent (
                  EVT_NOTIFY_WAIT,
                  TPL_NOTIFY,
                  HidKbWaitForKeyEx,
                  KbDev,
                  &KbDev->SimpleInputEx.WaitForKeyEx
                  );
  if (EFI_ERROR (Status)) {
    goto ErrorExit;
  }

  if (KbDev->LedField != NULL) {
    Status = gBS->CreateEvent (
                    EVT_NOTIFY_SIGNAL,
                    TPL_CALLBACK,
                    HidKbLedEventHandler,
                    KbDev,
                    &KbDev->LedEvent
                    );
    if (EFI_ERROR (Status)) {
      goto ErrorExit;
    }
  }

  Status = gBS->CreateEvent (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  HidKbResetEventHandler,
                  KbDev,
                  &KbDev->ResetEvent
                  );
  if (EFI_ERROR (Status)) {
    goto ErrorExit;
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Controller,
                  &gEfiSimpleTextInProtocolGuid,
                  &KbDev->SimpleInput,
                  &gEfiSimpleTextInputExProtocolGuid,
                  &KbDev->SimpleInputEx,
                  NULL
                  );
  DEBUG ((DEBUG_INFO, "InstallHidKeyboard: done (%r).\n", Status));
  if (EFI_ERROR (Status)) {
    goto ErrorExit;
  }

  ProtocolsInstalled = TRUE;

  Status = HidService->I2cHidPrivate.RegisterCallback (
                                       &HidService->I2cHidPrivate,
                                       KbDev->ReportId,
                                       KbDev,
                                       I2cHidKeyboardReportCallback
                                       );
  if (EFI_ERROR (Status)) {
    goto ErrorExit;
  }

  return EFI_SUCCESS;

ErrorExit:
  if (ProtocolsInstalled) {
    gBS->UninstallMultipleProtocolInterfaces (
           Controller,
           &gEfiSimpleTextInProtocolGuid,
           &KbDev->SimpleInput,
           &gEfiSimpleTextInputExProtocolGuid,
           &KbDev->SimpleInputEx,
           NULL
           );
  }

  if (KbDev != NULL) {
    CleanupHidKbDev (KbDev);
    FreePool (KbDev);
  }

  gBS->CloseProtocol (
         Controller,
         &gCixHidDeviceProtocolGuid,
         This->DriverBindingHandle,
         Controller
         );
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
I2cHidKeyboardStop (
  IN EFI_DRIVER_BINDING_PROTOCOL  *This,
  IN EFI_HANDLE                   Controller,
  IN UINTN                        NumberOfChildren,
  IN EFI_HANDLE                   *ChildHandleBuffer
  )
{
  EFI_STATUS                      Status;
  EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *SimpleInput;
  CIX_HID_DEVICE_PROTOCOL         *CixHidDev;
  HID_KB_DEV                      *KbDev;

  Status = gBS->OpenProtocol (
                  Controller,
                  &gEfiSimpleTextInProtocolGuid,
                  (VOID **)&SimpleInput,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_GET_PROTOCOL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->OpenProtocol (
                  Controller,
                  &gCixHidDeviceProtocolGuid,
                  (VOID **)&CixHidDev,
                  This->DriverBindingHandle,
                  Controller,
                  EFI_OPEN_PROTOCOL_GET_PROTOCOL
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  KbDev = HID_KB_DEV_FROM_SIMPLE_INPUT (SimpleInput);

  if ((CixHidDev->CixHidService != NULL) &&
      (CixHidDev->CixHidService->I2cHidPrivate.CancelCallback != NULL))
  {
    CixHidDev->CixHidService->I2cHidPrivate.CancelCallback (
                                              &CixHidDev->CixHidService->I2cHidPrivate,
                                              CixHidDev->ReportId
                                              );
  }

  gBS->CloseProtocol (
         Controller,
         &gCixHidDeviceProtocolGuid,
         This->DriverBindingHandle,
         Controller
         );

  gBS->UninstallMultipleProtocolInterfaces (
         Controller,
         &gEfiSimpleTextInProtocolGuid,
         &KbDev->SimpleInput,
         &gEfiSimpleTextInputExProtocolGuid,
         &KbDev->SimpleInputEx,
         NULL
         );

  CleanupHidKbDev (KbDev);
  FreePool (KbDev);

  return EFI_SUCCESS;
}

EFI_DRIVER_BINDING_PROTOCOL  gI2cHidKeyboardDriverBinding = {
  I2cHidKeyboardSupported,
  I2cHidKeyboardStart,
  I2cHidKeyboardStop,
  0x10,
  NULL,
  NULL
};

EFI_STATUS
EFIAPI
I2cHidKeyboardEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  return EfiLibInstallDriverBindingComponentName2 (
           ImageHandle,
           SystemTable,
           &gI2cHidKeyboardDriverBinding,
           ImageHandle,
           &gI2cHidKeyboardComponentName,
           &gI2cHidKeyboardComponentName2
           );
}
