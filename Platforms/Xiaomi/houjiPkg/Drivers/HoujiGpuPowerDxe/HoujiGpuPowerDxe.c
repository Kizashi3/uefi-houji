/** @file
  Late UEFI power-only prepare using the upstream houji GpuPower.c path.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include "GpuPowerOnlyHandoff.h"

EFI_STATUS EFIAPI HoujiGpuPowerOnlyPrepare (EFI_HANDLE ImageHandle, struct hph_record *Record);

UINTN
EFIAPI
ProbePrint (
  IN CONST CHAR16 *Format,
  ...
  )
{
  CHAR16   Text[2048];
  VA_LIST  Args;
  UINTN    Length;

  VA_START (Args, Format);
  Length = UnicodeVSPrint (Text, sizeof (Text), Format, Args);
  VA_END (Args);
  DEBUG ((DEBUG_ERROR, "%s", Text));
  return Length;
}

VOID
EFIAPI
ProbeTraceAppendRecord (
  IN UINT64 Sequence,
  IN UINT32 Step,
  IN UINT64 Counter,
  IN UINT64 Address,
  IN UINT64 Value
  )
{
  (VOID)Sequence;
  (VOID)Step;
  (VOID)Counter;
  (VOID)Address;
  (VOID)Value;
}

EFI_STATUS
EFIAPI
ProbeCheckpoint (
  IN CONST CHAR8 *Stage
  )
{
  DEBUG ((DEBUG_ERROR, "HOUJI GPU POWER CHECKPOINT: %a\n", Stage));
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
HoujiGpuPowerDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  struct hph_record Record;
  EFI_STATUS        Status;

  (VOID)SystemTable;
  DEBUG ((DEBUG_ERROR, "HOUJI GPU POWER DXE FULL: entry; watchdog armed for 30 s\n"));
  gBS->SetWatchdogTimer (30, 0, 0, NULL);
  Status = HoujiGpuPowerOnlyPrepare (ImageHandle, &Record);
  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  DEBUG ((DEBUG_ERROR, "HOUJI GPU POWER DXE FULL: result=%r complete=%u phase=%u code=%u\n",
          Status, Record.complete, Record.phase, Record.code));
  return EFI_SUCCESS;
}
