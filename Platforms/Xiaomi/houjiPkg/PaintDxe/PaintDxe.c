/** @file
  PaintDxe.c - houji bring-up diagnostic driver.
  Paints the pre-lit framebuffer solid blue at earliest DXE dispatch,
  then delays ~1s so the color is visible. Diagnostic only.

  Copyright (c) 2026, houji porting project.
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
PaintDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  volatile UINT32 *Fb = (volatile UINT32 *)(UINTN)HOJI_FB_BASE;
  UINTN          i;
  volatile UINTN d;

  // Full-screen blue fill (XRGB8888)
  for (i = 0; i < (UINTN)HOJI_FB_WIDTH * (UINTN)HOJI_FB_HEIGHT; i++) {
    Fb[i] = 0xFFFFFF00;  /* yellow */
  }

  // Visible delay
  for (d = 0; d < 200000000; d++) { }

  return EFI_SUCCESS;
}
