/** @file
  Common UI chrome localization driven by the UEFI PlatformLang variable.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef GUI_LOCALIZATION_H_
#define GUI_LOCALIZATION_H_

#include <Uefi.h>

typedef struct {
  CONST CHAR16  *HelpTitle;
  CONST CHAR16  *BackLabel;
  CONST CHAR16  *DiscardLabel;
  CONST CHAR16  *SaveLabel;
  CONST CHAR16  *ApplyLabel;
  CONST CHAR16  *CancelLabel;
  CONST CHAR16  *OkLabel;
  CONST CHAR16  *YesLabel;
  CONST CHAR16  *NoLabel;
  CONST CHAR16  *FooterHint;
  CONST CHAR16  *OneOfHint;
  CONST CHAR16  *UnsavedBadge;
  CONST CHAR16  *EmptyPageMsg;
  CONST CHAR16  *ConfirmTitle;
  CONST CHAR16  *NoticeTitle;
  CONST CHAR16  *ConfirmationTitle;
  CONST CHAR16  *SelectOptionTitle;
  CONST CHAR16  *EditNumberTitle;
  CONST CHAR16  *ChangeBootOrderTitle;
  CONST CHAR16  *EntryFallback;
  CONST CHAR16  *OrderedUp;
  CONST CHAR16  *OrderedDown;
  CONST CHAR16  *SaveModalTitle;
  CONST CHAR16  *SaveModalMsg;
  CONST CHAR16  *SaveBtn;
  CONST CHAR16  *DiscardModalTitle;
  CONST CHAR16  *DiscardModalMsg;
  CONST CHAR16  *DiscardBtn;
  CONST CHAR16  *KeepEditingBtn;
  CONST CHAR16  *ResetModalTitle;
  CONST CHAR16  *ResetModalMsg;
  CONST CHAR16  *ResetBtn;
  CONST CHAR16  *ResetCancelBtn;
  CONST CHAR16  *UnsavedChangesTitle;
  CONST CHAR16  *UnsavedChangesMsg;
  CONST CHAR16  *ConfirmSaveChoice;
  CONST CHAR16  *ConfirmDiscardChoice;
  CONST CHAR16  *ConfirmCancelChoice;
  CONST CHAR16  *DefaultsLabel;
  CONST CHAR16  *DefaultsModalTitle;
  CONST CHAR16  *DefaultsModalMsg;
  CONST CHAR16  *DefaultsBtn;
  CONST CHAR16  *ScreenshotSavedPrefix;
  CONST CHAR16  *ScreenshotError;
  CONST CHAR16  *SearchTitle;
  CONST CHAR16  *SearchPlaceholder;
  CONST CHAR16  *SearchHint;
  CONST CHAR16  *SearchNoResults;
  CONST CHAR16  *SummaryTitle;
  CONST CHAR16  *SummaryCpu;
  CONST CHAR16  *SummaryBoard;
  CONST CHAR16  *SummaryRam;
  CONST CHAR16  *SummaryBios;
  CONST CHAR16  *SummaryStorage;
  CONST CHAR16  *SummaryNetwork;
  CONST CHAR16  *SummaryLanguage;
  CONST CHAR16  *SummarySecureBoot;
  CONST CHAR16  *ValueUnknown;
  CONST CHAR16  *ValueNone;
  CONST CHAR16  *ValueEnabled;
  CONST CHAR16  *ValueDisabled;
} GUI_CHROME_STRINGS;

/**
  Re-read the PlatformLang UEFI variable and return the active chrome table.
  Calling this at the start of every form/modal render makes language changes
  take effect immediately without restarting the display engine.
**/
CONST GUI_CHROME_STRINGS *
GuiChromeRefresh (
  VOID
  );

#endif
