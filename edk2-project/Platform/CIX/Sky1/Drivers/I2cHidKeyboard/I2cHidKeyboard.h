/** @file
  I2C HID Keyboard UEFI Driver definitions.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#ifndef I2C_HID_KEYBOARD_H_
#define I2C_HID_KEYBOARD_H_

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/BaseHidParseReportLib.h>
#include <Protocol/CixHidService.h>
#include <Protocol/ComponentName.h>
#include <Protocol/ComponentName2.h>
#include <Protocol/DriverBinding.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextInEx.h>

#define HID_KB_DEV_SIGNATURE     SIGNATURE_32 ('H', 'K', 'D', 'S')
#define HID_KB_NOTIFY_SIGNATURE  SIGNATURE_32 ('H', 'K', 'C', 'X')

#define HID_KB_FIFO_SIZE         32
#define HID_KB_NOTIFY_FIFO_SIZE  33
#define HID_KB_REPEAT_DELAY_MS   500
#define HID_KB_REPEAT_RATE_MS    33

#define HID_KEY_MAP_COUNT        0xE8
#define HID_MODIFIER_COUNT       8

//
// HID Keyboard LED bitmask (Usage Page 0x08: Num=bit0, Caps=bit1, Scroll=bit2)
//
#define HID_KB_LED_NUM_LOCK     BIT0
#define HID_KB_LED_CAPS_LOCK    BIT1
#define HID_KB_LED_SCROLL_LOCK  BIT2

typedef struct {
  UINT8    BitMask;
  UINT8    HidUsage;
} HID_MODIFIER_MAP;

typedef struct {
  UINT16    HidUsage;
  UINT16    ScanCode;
  CHAR16    UnshiftedUnicode;
  CHAR16    ShiftedUnicode;
  UINT32    EfiKey;
  UINT32    ShiftState;
  UINT8     ToggleState;
} HID_KEY_MAP_ENTRY;

typedef struct {
  UINT8    Usage;
  UINT8    Down;
} HID_KEY_EVENT;

typedef struct {
  HID_KEY_EVENT    Buffer[HID_KB_FIFO_SIZE];
  UINT8            Head;
  UINT8            Tail;
} HID_KEY_FIFO;

typedef struct {
  UINTN                       Signature;
  EFI_KEY_DATA                KeyData;
  EFI_KEY_NOTIFY_FUNCTION     NotifyFunction;
  EFI_EVENT                   NotifyEvent;
  EFI_KEY_DATA                Queue[HID_KB_NOTIFY_FIFO_SIZE];
  UINTN                       Head;
  UINTN                       Tail;
  LIST_ENTRY                  NotifyEntry;
} HID_KB_NOTIFY_ENTRY;

#define HID_KB_NOTIFY_FROM_ENTRY(a) \
  CR (a, HID_KB_NOTIFY_ENTRY, NotifyEntry, HID_KB_NOTIFY_SIGNATURE)

typedef struct {
  UINTN                                Signature;
  EFI_SIMPLE_TEXT_INPUT_PROTOCOL       SimpleInput;
  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL    SimpleInputEx;
  LIST_ENTRY                           NotifyList;

  EFI_EVENT                            RepeatTimer;
  EFI_EVENT                            LedEvent;
  EFI_EVENT                            ResetEvent;

  HID_KEY_EVENT                        RepeatKey;
  UINT8                                LedState;
  BOOLEAN                              IsSupportPartialKey;
  UINT32                               KeyShiftState;
  EFI_KEY_TOGGLE_STATE                 KeyToggleState;

  HID_KEY_FIFO                         KeyFifo;

  CIX_HID_DEVICE_PROTOCOL              *CixHidDev;
  HID_REPORT                           *InputReport;
  HID_REPORT                           *OutputReport;
  HID_REPORT                           *FeatureReport;
  UINT8                                ReportId;

  HID_REPORT_FIELD                     *ModifierField;
  HID_REPORT_FIELD                     *KeyField;
  HID_REPORT_FIELD                     *LedField;

  UINT8                                *LastModifierBuf;
  UINTN                                LastModifierLen;
  UINT8                                *LastKeyBuf;
  UINTN                                LastKeyCount;
} HID_KB_DEV;

#define HID_KB_DEV_FROM_SIMPLE_INPUT(a) \
  CR (a, HID_KB_DEV, SimpleInput, HID_KB_DEV_SIGNATURE)

#define HID_KB_DEV_FROM_SIMPLE_INPUT_EX(a) \
  CR (a, HID_KB_DEV, SimpleInputEx, HID_KB_DEV_SIGNATURE)

extern CONST HID_MODIFIER_MAP     mHidModifierMap[HID_MODIFIER_COUNT];
extern CONST HID_KEY_MAP_ENTRY    mHidKeyMap[HID_KEY_MAP_COUNT];
extern EFI_COMPONENT_NAME_PROTOCOL   gI2cHidKeyboardComponentName;
extern EFI_COMPONENT_NAME2_PROTOCOL  gI2cHidKeyboardComponentName2;

#endif // I2C_HID_KEYBOARD_H_
