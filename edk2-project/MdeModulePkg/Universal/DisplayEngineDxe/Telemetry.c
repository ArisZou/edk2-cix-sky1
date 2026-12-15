/** @file
  Live hardware telemetry implementation.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "Telemetry.h"
#include <Library/PrintLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

VOID
TelemetryFormatHeader (
  OUT CHAR16  *Buffer,
  IN  UINTN   BufferSize
  )
{
  EFI_TIME    Time;
  EFI_STATUS  Status;

  Status = gRT->GetTime (&Time, NULL);
  if (!EFI_ERROR (Status)) {
    UnicodeSPrint (
      Buffer,
      BufferSize,
      L"Orange Pi 6 Plus | CIX Sky1 | %04u-%02u-%02u %02u:%02u",
      Time.Year,
      Time.Month,
      Time.Day,
      Time.Hour,
      Time.Minute
      );
  } else {
    UnicodeSPrint (Buffer, BufferSize, L"Orange Pi 6 Plus | CIX Sky1 UEFI");
  }
}
