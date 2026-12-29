/** @file
  Open-source CIX Sky1 TRNG (True Random Number Generator) library.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MailBoxLib.h>
#include <Library/TrngLib.h>

/**
  Generates a random number by using Hardware RNG in SMpro.

  @param[out] Buffer      Buffer to receive the random number.
  @param[in]  BufferSize  Number of bytes in Buffer.

  @retval EFI_SUCCESS           The random value was returned successfully.
  @retval EFI_DEVICE_ERROR      A random value could not be retrieved
                                due to a hardware or firmware error.
  @retval EFI_INVALID_PARAMETER Buffer is NULL or BufferSize is zero.
**/
EFI_STATUS
EFIAPI
GenerateRandomNumbers (
  OUT UINT8  *Buffer,
  IN  UINTN  BufferSize
  )
{
  EFI_STATUS           Status;
  MBOX_TRNG_PARAMETER  Params;
  MBOX_TRNG_RESPONSE   Response;
  UINTN                Loops;
  UINTN                Remainder;
  UINTN                Index;
  UINTN                Len;

  if ((Buffer == NULL) || (BufferSize == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  Loops     = BufferSize / MAX_TRNG_SIZE;
  Remainder = BufferSize % MAX_TRNG_SIZE;

  for (Index = 0; Index <= Loops; Index++) {
    Len = (Index != Loops) ? MAX_TRNG_SIZE : Remainder;
    if (Len == 0) {
      continue;
    }

    Params.TrngLen = (UINT32)Len;
    Status         = MboxGetTrng (&Params, &Response);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "%a: failed to get random number!\n", __FUNCTION__));
      return EFI_DEVICE_ERROR;
    }

    if (Response.ErrCode != 0) {
      DEBUG ((
        DEBUG_ERROR,
        "%a: failed to get random number, error code 0x%x\n",
        __FUNCTION__,
        Response.ErrCode
        ));
      return EFI_DEVICE_ERROR;
    }

    CopyMem (Buffer + (Index * MAX_TRNG_SIZE), Response.Trng, Len);
  }

  return EFI_SUCCESS;
}
