/** @file
  PaintDxe2.c - houji bring-up diagnostic driver, depex-free.
  Paints the framebuffer solid white at earliest possible dispatch.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/DebugLib.h>

#define HOJI_FB_BASE   0xFC400000
#define HOJI_FB_WIDTH  1200
#define HOJI_FB_HEIGHT 2670

EFI_STATUS
EFIAPI
PaintDxe2Entry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  volatile UINT32 *Fb = (volatile UINT32 *)(UINTN)HOJI_FB_BASE;
  UINTN          i;
  volatile UINTN d;

  for (i = 0; i < (UINTN)HOJI_FB_WIDTH * (UINTN)HOJI_FB_HEIGHT; i++) {
    Fb[i] = 0xFFFFFFFF;  /* white */
  }

  for (d = 0; d < 200000000; d++) { }

  return EFI_SUCCESS;
}
