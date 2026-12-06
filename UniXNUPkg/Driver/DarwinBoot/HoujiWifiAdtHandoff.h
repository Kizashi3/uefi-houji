/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef HOUJI_WIFI_ADT_HANDOFF_H
#define HOUJI_WIFI_ADT_HANDOFF_H
#include "GpuPowerAdt.h"
#include "WifiPcieReport.h"

STATIC EFI_STATUS
HoujiWifiBindAdt (VOID *Tree, UINTN TreeSize)
{
  STATIC EFI_GUID Guid = {0xf5b737f6, 0x3b39, 0x438d,
                          {0x84, 0xc0, 0x17, 0xcb, 0x11, 0x07, 0x00, 0x03}};
  STATIC CONST UINT8 Request[168] = {'H', 'W', 'F', '1'};
  typedef struct {
    UINT64 Version;
    EFI_STATUS (EFIAPI *Prepare)(struct gw_report *, UINTN);
  } WIFI_PROTOCOL;
  WIFI_PROTOCOL *Protocol = NULL;
  struct gw_report Report;
  UINTN Offset;
  EFI_STATUS Status;
  STATIC_ASSERT(sizeof(Report) == sizeof(Request), "Wi-Fi report ABI");

  int Slot = gpa_adt_find_named_any(Tree, TreeSize, sizeof(Request), "houji-wifi-pcie", &Offset);
  if (Slot == GPA_ADT_ABSENT) {
    return EFI_NOT_FOUND;
  }
  if (Slot != GPA_ADT_PRESENT ||
      !gpa_adt_equal((UINT8 *)Tree + Offset, Request, sizeof(Request))) {
    return EFI_COMPROMISED_DATA;
  }
  Status = gBS->LocateProtocol(&Guid, NULL, (VOID **)&Protocol);
  if (EFI_ERROR(Status)) {
    return Status;
  }
  if (Protocol == NULL || Protocol->Version != 5 || Protocol->Prepare == NULL) {
    return EFI_UNSUPPORTED;
  }
  ZeroMem(&Report, sizeof(Report));
  Status = Protocol->Prepare(&Report, sizeof(Report));
  if (Report.version == 5) {
    CopyMem((UINT8 *)Tree + Offset, &Report, sizeof(Report));
  }
  return Status;
}
#endif
