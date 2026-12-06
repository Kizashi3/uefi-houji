/**
  Copyright (c) 2011-2014, ARM Limited. All rights reserved.
  Copyright (c) 2014, Linaro Limited. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Library/PcdLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/PrintLib.h>
#include <Library/HobLib.h>

#include <Protocol/EFIKernelInterface.h>

#include "ShimLibraries/EFIShim.h"
#include "Include/FvList.h"

#include "PlatformPei.h"

extern volatile UINT32 gXblProbeState;

//
// Shim Library Loader
//
EFI_SHIM_LIBRARY_LOADER
ShLibraryLoader = {
  0x00010001,
  ShimInstallLib,
  ShimLoadLib
};

STATIC
VOID
PaintPlatformPeiProbe (
  IN UINT32 Color
  )
{
  // Direct framebuffer marker: DEBUG output from SEC can be overwritten by
  // later DXE output, so use a small persistent stripe as an execution proof.
  volatile UINT32 *FrameBuffer = (volatile UINT32 *)(UINTN)0xFC400000;
  UINTN             Row;
  UINTN             Column;

  // Keep the marker away from the scrolling text at the upper-left corner.
  // The lower-right corner is not touched by the early serial renderer.
  for (Row = 2600; Row < 2664; Row++) {
    for (Column = 1136; Column < 1200; Column++) {
      FrameBuffer[Row * 1200 + Column] = Color;
    }
  }
  __asm__ volatile ("dsb sy" ::: "memory");
}

UINTN*
CreateFvList (IN EFI_KERNEL_PROTOCOL *SchedulerProtocol)
{
  EFI_STATUS  Status;
  UINTN      *FvListAddr;

  // Allocate Memory
  FvListAddr = AllocateZeroPool (FV_LIST_STRUCTURE_SIZE * MAX_FV_ENTRIES);
  if (FvListAddr == NULL) {
    DEBUG ((EFI_D_ERROR, "%a: Failed to Allocate Memory for FV List!\n", __FUNCTION__));
    goto exit;
  }

  // Go thru each FV Entry
  for (UINT8 i = 0; i < MAX_FV_ENTRIES; i++) {
    LockHandle *FvEntryHandle;
    CHAR8       FvEntryName[16];

    // Set FV Entry Name
    AsciiSPrint (FvEntryName, ARRAY_SIZE (FvEntryName), "FVLCK%u", i);

    // Init FV Entry Lock
    Status = SchedulerProtocol->Lock->InitLock (FvEntryName, &FvEntryHandle);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_ERROR, "%a: Failed to Init FV Entry %u Lock! Status = %r\n", __FUNCTION__, i, Status));
      goto exit;
    }

    // Add FV Entry Lock Handle
    FV_LIST_LOCK_HANDLE (FvListAddr, i) = (UINT64)FvEntryHandle;
  }

  return FvListAddr;

exit:
  // Free Buffer
  if (FvListAddr != NULL) {
    FreePool (FvListAddr);
  }

  return NULL;
}

VOID
BuildXblHobs (
  IN EFI_PHYSICAL_ADDRESS SchedulerInterfaceAddr,
  IN EFI_PHYSICAL_ADDRESS DtbExtensionAddr)
{
  EFI_MEMORY_REGION_DESCRIPTOR InfoBlkRegion        = {0};
  UINTN                        ShimLibLoaderAddress = (UINTN)&ShLibraryLoader;
  BOOLEAN                      Prodmode             = FALSE;

  // Locate "Info Blk" Memory Region
  LocateMemoryRegionByName ("Info Blk", &InfoBlkRegion);
  LocateMemoryRegionByName ("Info_Blk", &InfoBlkRegion);

  // Verify Memory Region
  if (!InfoBlkRegion.Address) {
    DEBUG ((EFI_D_ERROR, "Failed to Locate \"Info Blk\" Memory Region!\n"));
  } else {
    // Build Info Blk HOB
    BuildGuidDataHob (&gEfiInfoBlkHobGuid, &InfoBlkRegion.Address, sizeof (InfoBlkRegion.Address));
  }

  // Build Shim HOB
  BuildGuidDataHob (&gEfiShimLibraryHobGuid, &ShimLibLoaderAddress, sizeof (ShimLibLoaderAddress));

  // Build Prodmode HOB
  BuildGuidDataHob (&gEfiProdmodeHobGuid, &Prodmode, sizeof (Prodmode));

  // Check Scheduler Address
  if (SchedulerInterfaceAddr) {
    // Build Scheduler Interface HOB
    BuildGuidDataHob (&gEfiSchedulerInterfaceHobGuid, &SchedulerInterfaceAddr, sizeof (SchedulerInterfaceAddr));

    // NOTE (houji bring-up): do NOT build the FV List HOB here. The stock
    // CreateFvList() calls SchedulerProtocol->Lock->InitLock(), which is an
    // LK mutex that reads the current-thread pointer from tpidr_el1.  Our SEC
    // repurposes tpidr_el1 to hold the HOB-list pointer, so invoking the LK
    // lock faults (Synchronous Exception in the LK mutex path).  EnvDxeEnhanced
    // does not consume gEfiFvListHobGuid (verified: no FVLCK/FvList strings and
    // no FvList GUID reference), so omitting it is safe for the current stage.
  }

  // Build DTB Extension HOB
  if (DtbExtensionAddr) {
    BuildGuidDataHob (&gEfiDtbExtensionHobGuid, &DtbExtensionAddr, sizeof (DtbExtensionAddr));
  }
}

EFI_STATUS
EFIAPI
PlatformPeim ()
{
  // Set Default Values
  EFI_PHYSICAL_ADDRESS SchedulerInterfaceAddr = 0;
  EFI_PHYSICAL_ADDRESS DtbExtensionAddr       = 0;

  // Build FV HOB
  BuildFvHob (PcdGet64 (PcdFvBaseAddress), PcdGet32 (PcdFvSize));

  // Get XBL HOB Addresses
  GetXblHobAddresses (&SchedulerInterfaceAddr, &DtbExtensionAddr);

  // Keep this probe in the Qualcomm PlatformPeiLib itself.  It is deliberately
  // emitted after GetXblHobAddresses() so it proves which implementation was
  // linked into SEC and records the two values used to build private HOBs.
  DEBUG ((EFI_D_WARN,
    "HOBPROBE-QCOM: Scheduler=0x%llx DtbExt=0x%llx\n",
    SchedulerInterfaceAddr,
    DtbExtensionAddr
    ));

  // Encode the result directly in the framebuffer. Green means the Qualcomm
  // PlatformPeim ran and recovered no private XBL address; blue means at least
  // one address was recovered. This survives later text output and scrolling.
  // Diagnostic colors: green=no region, yellow=region found, red=signature
  // found, white=candidate function, blue=GUID resolved, magenta=legacy
  // 0xA7000000 window matched.
  switch (gXblProbeState) {
    case 1: PaintPlatformPeiProbe (0x00FFFF00); break; // yellow
    case 2: PaintPlatformPeiProbe (0x000000FF); break; // red
    case 3: PaintPlatformPeiProbe (0x00FFFFFF); break; // white
    case 4: PaintPlatformPeiProbe (0x00FF0000); break; // blue
    case 5: PaintPlatformPeiProbe (0x00FF00FF); break; // magenta: legacy signature
    case 6: PaintPlatformPeiProbe (0x000080FF); break; // orange: scheduler GUID reference
    case 7: PaintPlatformPeiProbe (0x00FF80FF); break; // violet: DTB GUID reference
    case 8: PaintPlatformPeiProbe (0x00FFFFFF); break; // white: both references
    case 9: PaintPlatformPeiProbe (0x0000FFFF); break; // cyan: validated houji hand-off
    default: PaintPlatformPeiProbe (0x0000FF00); break; // green
  }

  // Build XBL HOBs
  BuildXblHobs (SchedulerInterfaceAddr, DtbExtensionAddr);

  return EFI_SUCCESS;
}
