/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef HOUJI_CP_DEVICE_STUB_H
#define HOUJI_CP_DEVICE_STUB_H
#include <Uefi.h>
typedef struct {
  UINT32 Version, Stage, Failed, AuditCode, Tables, Leaves, SplitsNeeded, SpareUsed;
  UINT64 Root, Tcr, MairBefore, MairAfter, BeforeLevel, AfterLevel;
  UINT64 BeforeDescriptor, AfterDescriptor;
  UINT64 ParBeforeRead, ParBeforeWrite, ParAfterRead, ParAfterWrite;
  UINT64 NeighborBefore[2], NeighborAfter[2];
  EFI_STATUS Status;
} ARM_HOUJI_CP_DEVICE_REPORT;
EFI_STATUS ArmSetHoujiCpDeviceNgNre (ARM_HOUJI_CP_DEVICE_REPORT *Report);
#endif
