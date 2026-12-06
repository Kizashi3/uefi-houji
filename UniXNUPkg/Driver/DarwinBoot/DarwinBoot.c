// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <Uefi.h>
#include <Pi/PiDxeCis.h>
#include <Guid/FileInfo.h>
#include <Library/BaseLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiLib.h>
#include <Protocol/UniXNULoader.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/BlockIo.h>
#include <Protocol/Cpu.h>
#include <Protocol/SerialIo.h>
#include "BootArgs.h"
#include "BootVideo.h"
#include "PackedRamdisk.h"
#include "WindowSize.h"
#include "HoujiWifiAdtHandoff.h"

#define WINDOW_SIZE  0x80000000ULL /* HOUJI: 2GB window for @apfs closure */
#define BLOCK_SIZE   SIZE_2MB
#define MAX_SEGMENTS 64

// High DDR chunk the phone's device tree lists as OS memory (12 GB device):
// memory@0x980000000 + 0x180000000. The UEFI memory map does not cover it.
#define HOUJI_HIGH_DDR_BASE 0x980000000ULL
#define UNIXNU_WINDOW_HIGH_BASE 0x800000000ULL
#define UNIXNU_WINDOW_FIXED_BASE 0x8C0000000ULL
#define HOUJI_HIGH_DDR_SIZE 0x180000000ULL

typedef struct {
  UINT64  Address;
  UINT64  Size;
  UINT64  FileOffset;
  UINT64  FileSize;
  UINT32  Protection;
} SEGMENT;

typedef struct {
  SEGMENT  Segments[MAX_SEGMENTS];
  UINTN    Count;
  UINT64   Base;
  UINT64   End;
  UINT64   Entry;
  UINT64   Symoff;
  UINT64   Nsyms;
  UINT64   Stroff;
  UINT64   Strsize;
} KERNEL;

STATIC EFI_HANDLE  mImage;
UINT64 EFIAPI DarwinCurrentEl (VOID);
VOID EFIAPI DarwinEnter (UINT64 Args, UINT64 Entry, UINT64 Memory, UINT64 Size, UINT64 VideoBase, UINT64 VideoBytes, UINT64 DiagAddress, UINT64 PramBase);
extern UINT8 DarwinDiagStart[], DarwinDiagEnd[], DarwinDiagContext[], DarwinDiagException[],
         DarwinExcStackFall[];
extern UINT8 DarwinDiagKernelEntry[], DarwinDiagAfterOslar[], DarwinDiagTablesReady[];
extern UINT8 DarwinDiagBeforeMmu[], DarwinDiagAfterMmu[], DarwinDiagArmInit[];
extern UINT8 DarwinDiagFbTable[];
extern UINT8 DarwinDiagCopyArgs[], DarwinDiagCpuData[], DarwinDiagPlatform[];
extern UINT8 DarwinDiagPutcState[], DarwinDiagPutcFont[], DarwinDiagPutcResume[], DarwinDiagPutcDraw[];

STATIC VOID PatchConsoleMirror (KERNEL *Kernel, UINT64 Address, UINT64 DiagAddress, UINT64 Video[6]);
extern UINT8 DarwinDiagVmInit[], DarwinDiagPanic[];
extern UINT8 DarwinLateStart[], DarwinLateEnd[], DarwinLateRoot[], DarwinLateRenderAddress[];
extern UINT8 DarwinLateRender[], DarwinLateTables[], DarwinDiagAsciiFont[];
extern UINT8 DarwinLateVmReturned[], DarwinLateSerialBefore[], DarwinLateStartup[], DarwinLateKprintf[];
extern UINT8 DarwinLateConsole[], DarwinLatePrintf[], DarwinLatePlatform[], DarwinLateMachine[], DarwinLatePanic[], DarwinLatePanicData[];
extern UINT8 DarwinLateMachineAfter[], DarwinLateMachineAfterData[];
extern UINT8 DarwinLateVmReturnedReturn[], DarwinLateSerialBeforeReturn[], DarwinLateStartupReturn[], DarwinLateKprintfReturn[];
extern UINT8 DarwinLateConsoleReturn[], DarwinLatePrintfReturn[], DarwinLatePlatformReturn[], DarwinLateMachineReturn[];
extern UINT8 DarwinShaInitDesc[], DarwinShaInitFn[], DarwinShaUpdateDesc[], DarwinShaUpdateFn[], DarwinShaFinalDesc[];
extern UINT8 DarwinShaInitDescData[], DarwinShaInitFnData[], DarwinShaUpdateDescData[], DarwinShaUpdateFnData[], DarwinShaFinalDescData[];
extern UINT8 DarwinLatePmgrWait[], DarwinLatePmgrCast[], DarwinLatePmgrRead[];
extern UINT8 DarwinLatePmgrWaitReturn[], DarwinLatePmgrCastReturn[], DarwinLatePmgrReadReturn[];
extern UINT8 DarwinLateMachineConf[], DarwinLateMachineConfReturn[];
extern UINT8 DarwinLateKernelBootstrap[], DarwinLateKernelBootstrapData[];

#define READ_SYSREG(Name)  ({ UINT64 Value_; __asm__ volatile ("mrs %0, " #Name : "=r" (Value_)); Value_; })

STATIC UINT32 U32 (CONST VOID *P) { return ReadUnaligned32 ((CONST UINT32 *)P); }
STATIC UINT64 U64 (CONST VOID *P) { return ReadUnaligned64 ((CONST UINT64 *)P); }

#define PRAM_DIAG_BASE  0xA7000000ULL
#define PRAM_DIAG_MAGIC 0x44524157U
STATIC VOID DiagDraw (CONST CHAR16 *Text, UINTN Row);

STATIC
VOID
PrintPramBreadcrumb (
  VOID
  )
{
  volatile UINT8 *P;
  UINT32 Magic;
  UINT32 Stage;
  P = (volatile UINT8 *)(UINTN)PRAM_DIAG_BASE;
  Magic = *(volatile UINT32 *)(P + 0);
  Stage = *(volatile UINT32 *)(P + 8);
  if (Magic == PRAM_DIAG_MAGIC) {
    Print (L"DARWINBOOT: previous handoff breadcrumb stage=%u entry=0x%lx args=0x%lx video=0x%lx bytes=0x%lx\n",
           (UINT64)Stage, *(volatile UINT64 *)(P + 16), *(volatile UINT64 *)(P + 24),
           *(volatile UINT64 *)(P + 32), *(volatile UINT64 *)(P + 40));
  } else {
    Print (L"DARWINBOOT: no previous handoff breadcrumb (magic=0x%x)\n", Magic);
  }
}


// The diag blob sits in the physmap alias of the boot window, which arm_vm_init maps
// execute-never, so a branch into it aborts instead of running.  Hooks that can fire
// after the MMU is on (panic, exception-stack) are gated by this switch; disabling
// them keeps the kernel's own panic printing intact.
#define RUNTIME_BLOB_HOOKS  0
// Absolute-address kernel patches: kept behind this flag while the patch sites are
// being re-derived against a rebuilt kernel image.
STATIC BOOLEAN  mKernelPatches = TRUE;
STATIC UINT64 MappedFileOffset (KERNEL *Kernel, UINT64 Address, UINT64 FileOffset, UINT64 Bytes);
STATIC UINT64 KernelSymbolValue (KERNEL *Kernel, UINT64 Address, CONST CHAR8 *Name);

//
// QEMU bring-up: an EL1h synchronous exception with SP outside the exception stack ends
// in check_exception_stack, which spins on wfi forever.  Every stall of this port ends
// there with an empty panic record, so the fault itself is never reported.  Route the
// spin into the "stack is valid" fallthrough the function already has: the kernel then
// builds the frame and panics normally, which prints ESR/ELR/FAR into the log.  Found
// by symbol and by the wfi-then-branch-to-itself pattern, so it survives a rebuild.
//
STATIC EFI_STATUS
PatchExceptionStackHang (
  KERNEL  *Kernel,
  UINT64  Address,
  UINT64  DiagAddress
  )
{
  UINT64  Link;
  UINT64  Site;
  UINT64  Hang;
  UINT64  Pass;
  UINT64  Target;
  UINT64  ExcTop;
  UINT64  Tramp;
  UINT64  *Context;
  UINT32  Word;
  INT64   Immediate;

  Link = KernelSymbolValue (Kernel, Address, "_check_exception_stack");
  if (Link == 0) {
    Link = KernelSymbolValue (Kernel, Address, "check_exception_stack");
  }
  if (Link == 0) {
    Print (L"HOUJI-XSTACK-v1: _check_exception_stack is not in the symbol table\n");
    return EFI_UNSUPPORTED;
  }
  // nlist values are link addresses; the image lives at Address.
  Site = Address + Link - Kernel->Base;
  Hang = 0;
  for (Pass = Site; Pass + 8 <= Site + 0x60; Pass += 4) {
    if (U32 ((VOID *)(UINTN)Pass) != 0xD503207FU) {
      continue;
    }
    Word = U32 ((VOID *)(UINTN)(Pass + 4));
    if ((Word & 0xFC000000U) != 0x14000000U) {
      continue;
    }
    Immediate = (INT64)(Word & 0x03ffffffU);
    if ((Immediate & 0x02000000) != 0) { Immediate -= 0x04000000; }
    if ((UINT64)((INT64)(Pass + 4) + (Immediate << 2)) == Pass) {
      Hang = Pass;
      break;
    }
  }
  if (Hang == 0) {
    Print (L"HOUJI-XSTACK-v1: no wfi spin within 0x60 of 0x%lx\n", Site);
    return EFI_UNSUPPORTED;
  }
  // The valid path is "mov x18, #0" followed by a branch to the frame-creation code.
  Target = 0;
  for (Pass = Site; Pass + 8 <= Hang; Pass += 4) {
    if (U32 ((VOID *)(UINTN)Pass) != 0xD2800012U) {
      continue;
    }
    Word = U32 ((VOID *)(UINTN)(Pass + 4));
    if ((Word & 0xFC000000U) != 0x14000000U) {
      continue;
    }
    Immediate = (INT64)(Word & 0x03ffffffU);
    if ((Immediate & 0x02000000) != 0) { Immediate -= 0x04000000; }
    Target = (UINT64)((INT64)(Pass + 4) + (Immediate << 2));
  }
  if ((Target == 0) || (Target < Address) ||
      (Target > Address + Kernel->End - Kernel->Base)) {
    Print (L"HOUJI-XSTACK-v1: valid path 0x%lx not reachable from 0x%lx\n", Target, Hang);
    return EFI_UNSUPPORTED;
  }
  // The frame the prologue builds needs a stack the kernel itself reserved: excepstack_top
  // is a linker symbol whose link address becomes the runtime KVA with the same slide the
  // loader gave the image, which is how start.s picks SP_EL1.
  Link = KernelSymbolValue (Kernel, Address, "_excepstack_top");
  if (Link == 0) {
    Link = KernelSymbolValue (Kernel, Address, "excepstack_top");
  }
  if (Link == 0) {
    Print (L"HOUJI-XSTACK-v2: _excepstack_top is not in the symbol table\n");
    return EFI_UNSUPPORTED;
  }
  ExcTop  = Address + Link - Kernel->Base;
  Tramp   = DiagAddress + (UINTN)(DarwinExcStackFall - DarwinDiagStart);
  Context = (UINT64 *)(UINTN)(DiagAddress + (DarwinDiagContext - DarwinDiagStart));
  Context[80] = ExcTop;
  Context[81] = Target;
  Immediate = ((INT64)Tramp - (INT64)Hang) >> 2;
  if ((Immediate < -0x2000000) || (Immediate > 0x1ffffff)) {
    Print (L"HOUJI-XSTACK-v2: trampoline 0x%lx is out of branch range from 0x%lx\n", Tramp, Hang);
    return EFI_UNSUPPORTED;
  }
  WriteUnaligned32 ((UINT32 *)(UINTN)Hang, 0x14000000U | ((UINT32)(Immediate & 0x03ffffffU)));
  WriteUnaligned32 ((UINT32 *)(UINTN)(Hang + 4), 0xD503207FU);
  Print (L"HOUJI-XSTACK-v2: spin 0x%lx routes to trampoline 0x%lx, excepstack_top 0x%lx, continue 0x%lx\n",
         Hang, Tramp, ExcTop, Target);
  return EFI_SUCCESS;
}

//
// QEMU bring-up: the shared-region trace level is a writable __DATA global, so raise
// it to SHARED_REGION_TRACE_DEBUG_LVL before XNU runs. That enables the INFO/DEBUG
// traces along shared_region_map_and_slide_2_np(), which is the path launchd's dyld
// stops on: check_np() reports an empty region and no shared-region pager is ever
// created. Resolved by name so it survives a kernel rebuild.
//
STATIC EFI_STATUS
PatchSharedRegionTrace (
  KERNEL  *Kernel,
  UINT64  Address
  )
{
  UINT64  Link;
  UINT64  Site;
  UINT32  Level;

  Link = KernelSymbolValue (Kernel, Address, "_shared_region_trace_level");
  if (Link == 0) {
    Print (L"HOUJI-SRTRACE-v1: _shared_region_trace_level not in the symbol table\n");
    return EFI_UNSUPPORTED;
  }
  // nlist values are link addresses; the image lives at Address.
  Site = Address + Link - Kernel->Base;
  Level = U32 ((VOID *)(UINTN)Site);
  if (Level > 3U) {
    Print (L"HOUJI-SRTRACE-v1: 0x%lx holds %d, not a trace level\n", Link, Level);
    return EFI_UNSUPPORTED;
  }
  WriteUnaligned32 ((UINT32 *)(UINTN)Site, 3U);
  Print (L"HOUJI-SRTRACE-v1: shared_region_trace_level %d -> 3 at 0x%lx\n", Level, Link);
  return EFI_SUCCESS;
}

//
// QEMU bring-up: AMFI latches PMGRAON through an ApplePMGRNub service and panics with
// "AMFI: No PMGR?" when the platform has no pmgr node. The cold stub is signature-checked
// before it is replaced by a return, so an image without that check is left untouched.
//
//
// QEMU bring-up: AMFI's missing ApplePMGRNub makes it rewrite security-mode-change-enable
// thousands of times per second, and the kernel prints a System Event for each one, which
// evicts the boot log from the ring. record_system_event() returns void, so stop it here.
//
//
// The kernel persists every kprintf byte in the DT panic region (embedded panic header +
// log). After a reset the loader is the only thing that can show it, because the kernel
// console is not visible on this platform.
//
STATIC
EFI_STATUS
ReadRootFromDevice (
  IN CONST UNIXNU_LOADER_BOOT_REQUEST  *Request,
  IN VOID                              *Buffer,
  IN UINTN                             Bytes
  );

STATIC VOID __attribute__ ((unused))
ShowPreviousBootLog (
  UINT64  PramBase,
  UINT64  PramSize
  )
{
  CONST UINT32 *Header = (CONST UINT32 *)(UINTN)PramBase;
  CONST CHAR8  *Text;
  UINT32       LogOffset;
  UINT32       LogLen;
  UINTN        Length;
  UINTN        Index;
  UINTN        Lines;
  UINTN        Row;
  CHAR16       Line[160];

  if (PramBase == 0) { PramBase = 0xA7000000ULL; }
  if (PramSize < 0x1000) { PramSize = 0x400000ULL; }
  Header = (CONST UINT32 *)(UINTN)PramBase;
  {
    // Persistence probe: boot N shows N only when DRAM survives the previous warm reset.
    UINT32 *Words = (UINT32 *)(UINTN)PramBase;
    if (Words[0] != 0x46554e4bU) {
      CONST CHAR8 *Marker = "LOADER-MARKER";
      UINTN Index;
      Words[0] = 0x46554e4bU;
      Words[1] = 0;
      Words[2] = 0x4c524d4bU;
      Words[3] = 0;
      Words[4] = 0;
      Words[5] = 0x40;
      Words[6] = 16;
      Words[7] = 0;
      for (Index = 0; Index < 16; Index++) {
        ((CHAR8 *)(UINTN)PramBase)[0x40 + Index] = Marker[Index];
      }
    }
    Words[7]++;
  }
  {
    CHAR16 Status[120];
    UnicodeSPrint (Status, sizeof (Status), L"PRAM %lx+%lx magic %x probe %x",
                   PramBase, PramSize, Header[0], Header[7]);
    DiagDraw (Status, 15);
  }
  if (Header[0] == 0) {
    DiagDraw (L"PREV BOOT: no persisted log", 16);
    return;
  }
  // embedded_panic_header: magic(4) crc(4) version(4) flags(8) log_offset(4) log_len(4)
  LogOffset = Header[5];
  LogLen = Header[6];
  if ((LogOffset < 0x40) || (LogOffset >= PramSize)) { return; }
  if ((LogLen == 0) || (LogLen > PramSize - LogOffset)) { LogLen = (UINT32)(PramSize - LogOffset); }
  Text = (CONST CHAR8 *)(UINTN)(PramBase + LogOffset);
  Length = LogLen;
  // Skip forward to the last 24 line starts.
  Lines = 0;
  Index = Length;
  while (Index > 0 && Lines < 24) {
    Index--;
    if (Text[Index] == '\n') { Lines++; }
  }
  Row = 16;
  while (Index < Length && Row < 60) {
    UINTN Start = Index;
    UINTN Chars = 0;
    while (Index < Length && Text[Index] != '\n' && Chars < 150) {
      CHAR8 Character = Text[Index];
      Line[Chars] = (Character >= 0x20 && Character < 0x7f) ? (CHAR16)Character : L' ';
      Chars++;
      Index++;
    }
    while (Index < Length && Text[Index] != '\n') { Index++; }
    if (Index < Length) { Index++; }
    if (Chars == 0 && Start == Index) { break; }
    Line[Chars] = 0;
    DiagDraw (Line, Row++);
  }
  Print (L"DARWINBOOT: previous boot log shown (%lu bytes)\n", (UINT64)Length);
}

STATIC EFI_STATUS
PatchSystemEventFlood (
  KERNEL  *Kernel,
  UINT64  Address
  )
{
  UINT64 Site = KernelSymbolValue (Kernel, Address, "_record_system_event");
  UINT64 at;

  if ((Kernel->Base != 0xfffffff003dc8000ULL) || (Kernel->End < 0xfffffff008000000ULL) || (Kernel->End > 0xfffffff008400000ULL)) {
    return EFI_UNSUPPORTED;
  }
  if (Site == 0) {
    Print (L"HOUJI-EVENTS-v2: _record_system_event not found; System Event log left on\n");
    return EFI_UNSUPPORTED;
  }
  at = Address + Site - Kernel->Base;
  if ((U32 ((VOID *)(UINTN)at) != 0xd103c3ffU) ||
      (U32 ((VOID *)(UINTN)(at + 4)) != 0xa90b5ff8U) ||
      (U32 ((VOID *)(UINTN)(at + 8)) != 0xa90c57f6U) ||
      (U32 ((VOID *)(UINTN)(at + 12)) != 0xa90d4ff4U)) {
    Print (L"HOUJI-EVENTS-v2: signature mismatch at 0x%lx; System Event log left on\n", Site);
    return EFI_UNSUPPORTED;
  }
  WriteUnaligned32 ((UINT32 *)(UINTN)at, 0xd65f03c0U);
  Print (L"HOUJI-EVENTS-v2: System Event log silenced at 0x%lx\n", Site);
  return EFI_SUCCESS;
}

//
// The SystemOS cryptex is a sealed volume; a RELEASE kernel will not root from its live fs.
// Clear the sealed bit in the in-memory ramdisk copy (container superblock) and repair the
// Fletcher checksum so the mount can proceed for diagnostics. Nothing is written to disk.
//
STATIC VOID
UnsealRamdiskVolume (
  VOID   *Ramdisk,
  UINTN  Size
  )
{
  UINT8 *Bytes = (UINT8 *)Ramdisk;
  UINTN Block;

  if ((Bytes == NULL) || (Size < EFI_PAGE_SIZE)) { return; }
  for (Block = 0; (Block < Size / EFI_PAGE_SIZE) && (Block < 65536); Block++) {
    UINT8  *At = Bytes + Block * EFI_PAGE_SIZE;
    UINT64 *Incompat;
    UINT32 *Words;
    UINT64  A = 0, C = 0, X, Y;
    UINTN   Index;

    if (CompareMem (At + 32, "APSB", 4) != 0) { continue; }
    Incompat = (UINT64 *)(UINTN)(At + 0x38);
    // Present the volume as snapshot-less: without a snap meta tree the kernel must root from
    // the live filesystem, which is what a self-built test ramdisk provides.
    *(UINT64 *)(UINTN)(At + 0x98) = 0;   // apfs_snap_meta_tree_oid
    *(UINT64 *)(UINTN)(At + 0xD8) = 0;   // apfs_num_snapshots
    *Incompat &= ~0x20ULL;
    Words = (UINT32 *)(UINTN)At;
    for (Index = 2; Index < 1024; Index++) {
      A = (A + Words[Index]) % 0xffffffffULL;
      C = (C + A) % 0xffffffffULL;
    }
    X = (0xffffffffULL - (A + C) % 0xffffffffULL) % 0xffffffffULL;
    Y = (0xffffffffULL - (A + X) % 0xffffffffULL) % 0xffffffffULL;
    Words[0] = (UINT32)X;
    Words[1] = (UINT32)Y;
    Print (L"DARWINBOOT: cleared sealed flag on the ramdisk volume at block %lu\n", (UINT64)Block);
  }
}

STATIC EFI_STATUS
PatchAmfiLibraryValidation (
  KERNEL  *Kernel,
  UINT64  Address
  )
{
  CONST UINT64 Site = 0xfffffff004704710ULL;
  UINT64 at;

  if (Kernel->Base != 0xfffffff003dc8000ULL) {
    return EFI_UNSUPPORTED;
  }
  at = Address + Site - Kernel->Base;
  if ((U32 ((VOID *)(UINTN)(at - 0x18)) != 0xf0ffb8e0U) ||
      (U32 ((VOID *)(UINTN)(at - 0x14)) != 0x91330000U) ||
      (U32 ((VOID *)(UINTN)(at - 0x10)) != 0xd0ffb943U) ||
      (U32 ((VOID *)(UINTN)(at - 0x0c)) != 0x91173063U) ||
      (U32 ((VOID *)(UINTN)(at - 0x08)) != 0x52800202U) ||
      (U32 ((VOID *)(UINTN)at) != 0x52800015U)) {
    Print (L"HOUJI-AMFI-LV-v1: library validation signature mismatch at 0x%lx\n", Site);
    return EFI_UNSUPPORTED;
  }
  WriteUnaligned32 ((UINT32 *)(UINTN)at, 0x52800035U);
  Print (L"HOUJI-AMFI-LV-v1: library validation rejection now returns success at 0x%lx\n", Site);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
PatchImg4Ignition (
  KERNEL  *Kernel,
  UINT64  Address
  )
{
  CONST UINT64 Site = 0xfffffff0046e4330ULL;
  UINT64 at;

  if (Kernel->Base != 0xfffffff003dc8000ULL) {
    return EFI_UNSUPPORTED;
  }
  at = Address + Site - Kernel->Base;
  if ((U32 ((VOID *)(UINTN)at) != 0xa9bb67faU) ||
      (U32 ((VOID *)(UINTN)(at + 4)) != 0xa9015ff8U) ||
      (U32 ((VOID *)(UINTN)(at + 8)) != 0xa90257f6U) ||
      (U32 ((VOID *)(UINTN)(at + 12)) != 0xa9034ff4U)) {
    Print (L"HOUJI-IMG4-v2: ignition handler signature mismatch at 0x%lx\n", Site);
    return EFI_UNSUPPORTED;
  }
  WriteUnaligned32 ((UINT32 *)(UINTN)at, 0x52800040U);
  WriteUnaligned32 ((UINT32 *)(UINTN)(at + 4), 0xd65f03c0U);
  Print (L"HOUJI-IMG4-v2: ignition_blob handler now returns ENOENT at 0x%lx\n", Site);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
PatchNvramDiags (
  KERNEL  *Kernel,
  UINT64  Address
  )
{
  CONST UINT64 Site = 0xfffffff0078e0514ULL;
  UINT64 at;

  if (Kernel->Base != 0xfffffff003dc8000ULL) {
    return EFI_UNSUPPORTED;
  }
  at = Address + Site - Kernel->Base;
  if ((U32 ((VOID *)(UINTN)at) != 0xd101c3ffU) ||
      (U32 ((VOID *)(UINTN)(at + 4)) != 0xa90267faU) ||
      (U32 ((VOID *)(UINTN)(at + 8)) != 0xa9035ff8U) ||
      (U32 ((VOID *)(UINTN)(at + 12)) != 0xa90457f6U)) {
    Print (L"HOUJI-NODZ-v1: logVariable signature mismatch at 0x%lx\n", Site);
    return EFI_UNSUPPORTED;
  }
  WriteUnaligned32 ((UINT32 *)(UINTN)at, 0xd65f03c0U);
  Print (L"HOUJI-NODZ-v1: IODTNVRAMDiags::logVariable disabled at 0x%lx\n", Site);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
PatchAmfiPmgrTrap (
  KERNEL  *Kernel,
  UINT64  Address
  )
{
  CONST UINT64 Site = 0xfffffff004717684ULL;
  UINT64 at;

  if ((Kernel->Base != 0xfffffff003dc8000ULL) || (Kernel->End < 0xfffffff008000000ULL) || (Kernel->End > 0xfffffff008400000ULL)) {
    return EFI_UNSUPPORTED;
  }
  at = Address + Site - Kernel->Base;
  if ((U32 ((VOID *)(UINTN)at) != 0xf0ffb868U) ||
      (U32 ((VOID *)(UINTN)(at + 4)) != 0x91011108U) ||
      (U32 ((VOID *)(UINTN)(at + 8)) != 0x52801309U) ||
      (U32 ((VOID *)(UINTN)(at + 16)) != 0xf0ffb860U) ||
      (U32 ((VOID *)(UINTN)(at + 20)) != 0x910ad400U)) {
    Print (L"HOUJI-AMFI-v1: PMGR trap signature mismatch at 0x%lx; AMFI left intact\n", Site);
    return EFI_UNSUPPORTED;
  }
  WriteUnaligned32 ((UINT32 *)(UINTN)at, 0xd2800020U);
  WriteUnaligned32 ((UINT32 *)(UINTN)(at + 4), 0xd65f03c0U);
  Print (L"HOUJI-AMFI-v2: PMGR latch now returns 1 at 0x%lx\n", Site);
  return EFI_SUCCESS;
}

STATIC
UINT64
MappedFileOffset (
  KERNEL  *Kernel,
  UINT64  Address,
  UINT64  FileOffset,
  UINT64  Bytes
  )
{
  UINTN    Index;
  SEGMENT  *Segment;

  for (Index = 0; Index < Kernel->Count; Index++) {
    Segment = &Kernel->Segments[Index];
    if ((Segment->Size == 0) || (FileOffset < Segment->FileOffset) ||
        (FileOffset > Segment->FileOffset + Segment->FileSize)) { continue; }
    if (Bytes > Segment->FileOffset + Segment->FileSize - FileOffset) { continue; }
    return Address + (Segment->Address - Kernel->Base) + (FileOffset - Segment->FileOffset);
  }
  return 0;
}

STATIC
UINT64
KernelSymbolValue (
  KERNEL       *Kernel,
  UINT64       Address,
  CONST CHAR8  *Name
  )
{
  UINT64  Symbols;
  UINT64  Strings;
  UINT64  String;
  UINT64  Entry;
  UINT64  Value;
  UINTN   Index;
  UINTN   Position;
  UINTN   NameLength;
  CHAR8   *SymbolName;

  NameLength = AsciiStrLen (Name);
  if ((Kernel->Nsyms == 0) || (NameLength == 0) || (Kernel->Strsize <= NameLength)) { return 0; }
  Symbols = MappedFileOffset (Kernel, Address, Kernel->Symoff, Kernel->Nsyms * 16);
  Strings = MappedFileOffset (Kernel, Address, Kernel->Stroff, Kernel->Strsize);
  if ((Symbols == 0) || (Strings == 0)) { return 0; }
  for (Index = 0; Index < (UINTN)Kernel->Nsyms; Index++) {
    Entry = Symbols + Index * 16;
    // nlist_64 is strx (4), type (1), sect (1), desc (2), value (8); type bit 7 marks N_STAB.
    if (((*(UINT8 *)(UINTN)(Entry + 4)) & 0xe0) != 0) { continue; }
    String = U32 ((VOID *)(UINTN)Entry);
    if ((String == 0) || (String > Kernel->Strsize - NameLength - 1)) { continue; }
    SymbolName = (CHAR8 *)(UINTN)(Strings + String);
    for (Position = 0; Position <= NameLength; Position++) {
      if (SymbolName[Position] != Name[Position]) { break; }
    }
    if (Position != NameLength + 1) { continue; }
    Value = U64 ((VOID *)(UINTN)(Entry + 8));
    if ((Value < Kernel->Base) || (Value >= Kernel->End)) { return 0; }
    return Value;
  }
  return 0;
}

STATIC
EFI_STATUS
PatchKernelProgress (
  KERNEL *Kernel,
  EFI_PHYSICAL_ADDRESS Address,
  UINT64 Used,
  UINT64 DiagAddress,
  CONST UINT64 Video[6]
  )
{
  UINT64 Entry = Address + Kernel->Entry - Kernel->Base;
  UINT64 Start, ArmInit, Panic, Sites[11], Destinations[11], Returns[6], Callees[4];
  CONST CHAR8 *PanicSource;
  UINT64 *Context = (UINT64 *)(UINTN)(DiagAddress + (DarwinDiagContext - DarwinDiagStart));
  CONST UINT32 Expected[5] = { 0xd5034fdfU, 0xd5033b9fU, 0xd518c000U, 0xf2e00001U, 0xd10343ffU };
  UINT32 Branches[11], Words[11], Word;
  CONST UINT32 CallOffsets[4] = { 0x58c, 0x5a4, 0x5b0, 0x774 };
  INT64 Immediate;
  UINTN Index;

  Word = U32 ((VOID *)(UINTN)Entry);
  if ((Word & 0xfc000000U) != 0x14000000U) { return EFI_UNSUPPORTED; }
  Immediate = (INT64)(Word & 0x03ffffffU);
  if ((Immediate & 0x02000000) != 0) { Immediate -= 0x04000000; }
  Start = (UINT64)((INT64)Entry + Immediate * 4);
  if ((Start < Address) || (Start > Address + Used - 0x400) ||
      (U32 ((VOID *)(UINTN)Start) != 0xd510109fU)) { return EFI_UNSUPPORTED; }
  // Decode start_first_cpu's ADRP/ADD LR pair instead of hardcoding arm_init.
  Word = U32 ((VOID *)(UINTN)(Start + 0x68));
  if ((Word & 0x9f00001fU) != 0x9000001eU) { return EFI_UNSUPPORTED; }
  Immediate = ((Word >> 29) & 3U) | (((Word >> 5) & 0x7ffffU) << 2);
  if ((Immediate & 0x100000) != 0) { Immediate -= 0x200000; }
  ArmInit = (UINT64)((INT64)((Start + 0x68) & ~0xfffULL) + Immediate * 4096);
  Word = U32 ((VOID *)(UINTN)(Start + 0x6c));
  if ((Word & 0xffc003ffU) != 0x910003deU) { return EFI_UNSUPPORTED; }
  ArmInit += (Word >> 10) & 0xfffU;
  if ((ArmInit < Address) || (ArmInit > Address + Used - 4)) { return EFI_UNSUPPORTED; }
  // This observer supports 4K, 38/39-bit bootstrap translation only.
  // A framebuffer spanning multiple L1 slots would require extra spare tables.
  if (((UINTN)(DarwinDiagFbTable - DarwinDiagStart) & EFI_PAGE_MASK) != 0) { return EFI_LOAD_ERROR; }
  if ((Video[0] == 0) || (Video[2] == 0) || (Video[4] == 0) ||
      (Video[2] > MAX_UINT64 / Video[4]) ||
      (Video[0] > MAX_UINT64 - Video[2] * Video[4]) ||
      ((Video[0] >> 30) != ((Video[0] + Video[2] * Video[4] - 1) >> 30))) { return EFI_UNSUPPORTED; }
  Sites[0] = Entry;
  Sites[1] = Start + 4;
  Sites[2] = Start + 0x22c;
  Sites[3] = Start + 0x2e0;
  Sites[4] = Start + 0x2fc;
  Sites[5] = ArmInit;
  Destinations[0] = DiagAddress + (DarwinDiagKernelEntry - DarwinDiagStart);
  Destinations[1] = DiagAddress + (DarwinDiagAfterOslar - DarwinDiagStart);
  Destinations[2] = DiagAddress + (DarwinDiagTablesReady - DarwinDiagStart);
  Destinations[3] = DiagAddress + (DarwinDiagBeforeMmu - DarwinDiagStart);
  Destinations[4] = DiagAddress + (DarwinDiagAfterMmu - DarwinDiagStart);
  Destinations[5] = DiagAddress + (DarwinDiagArmInit - DarwinDiagStart);
  Returns[0] = Start;
  for (Index = 1; Index < 5; Index++) { Returns[Index] = Sites[Index] + 4; }
  Returns[5] = Kernel->Base + ArmInit - Address + 4;
  for (Index = 0; Index < 4; Index++) { Sites[6 + Index] = ArmInit + CallOffsets[Index]; }
  // This exact kernel's panic() signature is checked before patching.
  Panic = KernelSymbolValue (Kernel, Address, "_panic");
  // nlist values are link addresses; the hook table works in window addresses.
  Sites[10] = (Panic != 0) ? (Address + Panic - Kernel->Base) : (ArmInit - 0x34ba0);
  PanicSource = (Panic != 0) ? "nlist" : "pinned delta";
  Print (L"HOUJI-CINIT-v14: panic site=0x%lx vm=0x%lx source=%a\n", Sites[10], Panic, PanicSource);
  Destinations[6] = DiagAddress + (DarwinDiagCopyArgs - DarwinDiagStart);
  Destinations[7] = DiagAddress + (DarwinDiagCpuData - DarwinDiagStart);
  Destinations[8] = DiagAddress + (DarwinDiagPlatform - DarwinDiagStart);
  Destinations[9] = DiagAddress + (DarwinDiagVmInit - DarwinDiagStart);
  Destinations[10] = DiagAddress + (DarwinDiagPanic - DarwinDiagStart);
  // Validate every site and branch before modifying any kernel instruction.
  for (Index = 0; Index < 11; Index++) {
    UINT32 ExpectedWord;
    if ((Sites[Index] < Address) || (Sites[Index] > Address + Used - 4)) {
      Print (L"HOUJI-CINIT-v14: site outside image site=%u\n", (UINT32)Index);
      return EFI_UNSUPPORTED;
    }
    Words[Index] = U32 ((VOID *)(UINTN)Sites[Index]);
    if ((Index >= 6) && (Index < 10)) {
      // arm_init's own sequence is the same in a from-source kernel, but its callees link
      // at different distances, so this can only check the branch class and the target
      // range; the decoded address is what the stub replays.
      if ((Words[Index] & 0xfc000000U) != 0x94000000U) {
        Print (L"HOUJI-CINIT-v14: site %u is not a call (word 0x%08x)\n",
               (UINT32)Index, Words[Index]);
        return EFI_UNSUPPORTED;
      }
      Immediate = (INT64)(Words[Index] & 0x03ffffffU);
      if ((Immediate & 0x02000000) != 0) { Immediate -= 0x04000000; }
      Callees[Index - 6] = (UINT64)((INT64)Sites[Index] + Immediate * 4);
      if ((Callees[Index - 6] < Address) || (Callees[Index - 6] > Address + Used - 4)) {
        Print (L"HOUJI-CINIT-v14: call %u target 0x%lx outside image\n",
               (UINT32)(Index - 6), Callees[Index - 6]);
        return EFI_UNSUPPORTED;
      }
    } else {
      ExpectedWord = (Index < 6) ? ((Index == 0) ? U32 ((VOID *)(UINTN)Entry) : Expected[Index - 1])
                                 : 0xd10083ffU;
      if (Words[Index] != ExpectedWord) {
        Print (L"HOUJI-CINIT-v14: signature mismatch site=%u word=0x%08x want=0x%08x\n",
               (UINT32)Index, Words[Index], ExpectedWord);
        return EFI_UNSUPPORTED;
      }
    }
    Immediate = (INT64)Destinations[Index] - (INT64)Sites[Index];
    if ((Immediate < -0x08000000) || (Immediate >= 0x08000000) || ((Immediate & 3) != 0)) { return EFI_UNSUPPORTED; }
    Branches[Index] = 0x14000000U | ((UINT32)(Immediate >> 2) & 0x03ffffffU);
  }
  for (Index = 0; Index < 6; Index++) { Context[28 + Index] = Returns[Index]; }
  for (Index = 0; Index < 4; Index++) {
    Context[46 + Index * 2] = Kernel->Base + Sites[6 + Index] - Address + 4;
    Context[47 + Index * 2] = Kernel->Base + Callees[Index] - Address;
  }
  Context[54] = Kernel->Base + Sites[10] - Address;
  Context[55] = 0xd10083ffU;
  for (Index = 0; Index < 11; Index++) {
    if ((Index == 10) && !RUNTIME_BLOB_HOOKS) {
      // Keep the validation and reporting above, but do not redirect panic(): the
      // branch would abort on the execute-never blob and swallow the panic text.
      Print (L"HOUJI-CINIT-v14: panic hook left inactive (blob is XN at runtime)\n",
             Sites[Index]);
    } else {
      WriteUnaligned32 ((UINT32 *)(UINTN)Sites[Index], Branches[Index]);
    }
    Print (L"HOUJI-CINIT-v14: hook %u site=0x%lx target=0x%lx\n",
           (UINT32)Index, Sites[Index], Destinations[Index]);
    if ((Index >= 6) && (Index < 10)) {
      Print (L"HOUJI-CINIT-v14: call %u word=0x%08x callee=0x%lx\n",
             (UINT32)(Index - 6), Words[Index], Kernel->Base + Callees[Index - 6] - Address);
    }
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
PatchEarlyVectors (
  KERNEL                *Kernel,
  EFI_PHYSICAL_ADDRESS  Address,
  UINT64                Used,
  UINT64                DiagAddress
  )
{
  UINT64 Entry;
  UINT64 Target;
  UINT64 LowVector;
  INT64  Immediate;
  UINT32 Word;
  UINTN  Index;
  UINT64 Handler;

  Entry = Address + Kernel->Entry - Kernel->Base;
  Word = U32 ((VOID *)(UINTN)Entry);
  if ((Word & 0xfc000000U) != 0x14000000U) { Print (L"HOUJI-D3: vector probe entry word=0x%x\n", Word); return EFI_UNSUPPORTED; }
  Immediate = (INT64)(Word & 0x03ffffffU);
  if ((Immediate & 0x02000000) != 0) { Immediate -= 0x04000000; }
  Target = (UINT64)((INT64)Entry + (Immediate << 2));
  if ((Target < Address) || (Target + 32 > Address + Used)) { Print (L"HOUJI-D3: vector probe target range\n"); return EFI_UNSUPPORTED; }

  // start_first_cpu computes LowExceptionVectorBase with ADRP/ADD at +16/+20.
  Word = U32 ((VOID *)(UINTN)(Target + 16));
  if ((Word & 0x9f00001fU) != 0x90000000U) { Print (L"HOUJI-D3: vector probe adrp word=0x%x\n", Word); return EFI_UNSUPPORTED; }
  Immediate = ((Word >> 29) & 3U) | (((Word >> 5) & 0x7ffffU) << 2);
  if ((Immediate & 0x100000) != 0) { Immediate -= 0x200000; }
  LowVector = ((Target + 16) & ~0xfffULL) + (Immediate << 12);
  Word = U32 ((VOID *)(UINTN)(Target + 20));
  if ((Word & 0xffc003ffU) != 0x91000000U) { Print (L"HOUJI-D3: vector probe add word=0x%x\n", Word); return EFI_UNSUPPORTED; }
  LowVector += (Word >> 10) & 0xfffU;
  if ((LowVector < Address) || (LowVector + 2048 > Address + Used) ||
      ((LowVector & 2047) != 0)) { Print (L"HOUJI-D3: vector probe low range low=0x%lx\n", LowVector); return EFI_UNSUPPORTED; }

  Handler = DiagAddress + (UINTN)(DarwinDiagException - DarwinDiagStart);
  Print (L"HOUJI-D3: vector probe entry=0x%lx target=0x%lx low=0x%lx handler=0x%lx used=0x%lx\n", Entry, Target, LowVector, Handler, Used);
  for (Index = 0; Index < 16; Index++) {
    UINT64 Slot = LowVector + Index * 128;
    if (U32 ((VOID *)(UINTN)Slot) != 0x14000000U) {
      Print (L"HOUJI-D3: vector probe slot=%lu addr=0x%lx word=0x%x\n", (UINT64)Index, Slot, U32 ((VOID *)(UINTN)Slot));
      return EFI_UNSUPPORTED;
    }
    Immediate = (INT64)Handler - (INT64)(Slot + 4);
    if ((Immediate < -0x08000000) || (Immediate >= 0x08000000) || ((Immediate & 3) != 0)) {
      Print (L"HOUJI-D3: vector probe branch range slot=0x%lx handler=0x%lx\n", Slot, Handler);
      return EFI_UNSUPPORTED;
    }
    WriteUnaligned32 ((UINT32 *)(UINTN)Slot, 0xd2800011U | ((UINT32)Index << 5));
    WriteUnaligned32 ((UINT32 *)(UINTN)(Slot + 4),
                      0x14000000U | ((UINT32)(Immediate >> 2) & 0x03ffffffU));
  }
  Print (L"HOUJI-D3: patched early vectors at 0x%lx -> 0x%lx\n", LowVector, Handler);
  return EFI_SUCCESS;
}


STATIC
EFI_STATUS
ReadBootVideo (UINT64 Video[6])
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL           *Gop;
  EFI_STATUS                            Status;

  ZeroMem (Video, 6 * sizeof (*Video));
  Status = gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID **)&Gop);
  if (EFI_ERROR (Status)) {
    Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  }
  if (Status == EFI_NOT_FOUND) { return EFI_SUCCESS; }
  if (EFI_ERROR (Status)) { return Status; }
  return DarwinBootVideoFromGop (Gop, Video);
}

STATIC
EFI_STATUS
ReadFile (
  EFI_FILE_PROTOCOL *Root,
  CONST CHAR16      *Path,
  UINTN             Limit,
  VOID              **Data,
  UINTN             *Size
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *File;
  EFI_FILE_INFO      *Info;
  UINTN              InfoSize;
  UINTN              Actual;

  *Data = NULL;
  *Size = 0;
  Status = Root->Open (Root, &File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR (Status)) { return Status; }
  Info = NULL;
  InfoSize = 0;
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) { goto Done; }
  Info = AllocatePool (InfoSize);
  if (Info == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Done; }
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (EFI_ERROR (Status)) { goto Done; }
  if ((Info->Attribute & EFI_FILE_DIRECTORY) || (Info->FileSize == 0) || (Info->FileSize > Limit)) {
    Print (L"DARWINBOOT: %s attr %lx size %lu limit %lu\n", Path, (UINT64)Info->Attribute, (UINT64)Info->FileSize, (UINT64)Limit);
    Status = EFI_BAD_BUFFER_SIZE;
    goto Done;
  }
  *Size = (UINTN)Info->FileSize;
  *Data = AllocatePool (*Size);
  if (*Data == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Done; }
  Actual = *Size;
  Status = File->Read (File, &Actual, *Data);
  if (!EFI_ERROR (Status) && (Actual != *Size)) { Status = EFI_DEVICE_ERROR; }
Done:
  if (Info != NULL) { FreePool (Info); }
  File->Close (File);
  if (EFI_ERROR (Status) && (*Data != NULL)) { FreePool (*Data); *Data = NULL; }
  return Status;
}

STATIC
EFI_STATUS
ParseKernel (CONST UINT8 *Data, UINTN Size, KERNEL *Kernel)
{
  UINTN    Offset;
  UINTN    End;
  UINTN    Index;
  UINTN    Other;
  UINT32   Count;
  UINT32   Command;
  UINT32   Length;
  SEGMENT  *Segment;
  BOOLEAN  HasEntry;
  BOOLEAN  Executable;

  if ((Size < 32) || (U32 (Data) != 0xfeedfacf) || (U32 (Data + 4) != 0x100000c) ||
      (U32 (Data + 8) != 0) || (U32 (Data + 12) != 2)) {
    return EFI_UNSUPPORTED;
  }
  if (U32 (Data + 20) > Size - 32) { return EFI_LOAD_ERROR; }
  ZeroMem (Kernel, sizeof (*Kernel));
  Count = U32 (Data + 16);
  End = 32 + U32 (Data + 20);
  Offset = 32;
  HasEntry = FALSE;
  for (Index = 0; Index < Count; Index++) {
    if (End - Offset < 8) { return EFI_LOAD_ERROR; }
    Command = U32 (Data + Offset);
    Length = U32 (Data + Offset + 4);
    if ((Length < 8) || (Length & 7) || (Length > End - Offset)) { return EFI_LOAD_ERROR; }
    if (Command == 0x19) {
      if ((Length < 72) || (U32 (Data + Offset + 64) > (Length - 72) / 80) ||
          (Kernel->Count == MAX_SEGMENTS)) { return EFI_LOAD_ERROR; }
      if (U64 (Data + Offset + 32) != 0) {
        Segment = &Kernel->Segments[Kernel->Count++];
        Segment->Address = U64 (Data + Offset + 24);
        Segment->Size = U64 (Data + Offset + 32);
        Segment->FileOffset = U64 (Data + Offset + 40);
        Segment->FileSize = U64 (Data + Offset + 48);
        Segment->Protection = U32 (Data + Offset + 60);
        if ((Segment->Size > WINDOW_SIZE) || (Segment->Address > MAX_UINT64 - Segment->Size) ||
            (Segment->FileSize > Segment->Size) || (Segment->FileOffset > Size) ||
            (Segment->FileSize > Size - Segment->FileOffset)) { return EFI_LOAD_ERROR; }
      }
    } else if (Command == 0x2) {
      if (Length < 24) { return EFI_LOAD_ERROR; }
      Kernel->Symoff = U32 (Data + Offset + 8);
      Kernel->Nsyms = U32 (Data + Offset + 12);
      Kernel->Stroff = U32 (Data + Offset + 16);
      Kernel->Strsize = U32 (Data + Offset + 20);
    } else if (Command == 5) {
      if (HasEntry || (Length != 288) || (U32 (Data + Offset + 8) != 6) ||
          (U32 (Data + Offset + 12) != 68)) { return EFI_LOAD_ERROR; }
      Kernel->Entry = U64 (Data + Offset + 272);
      HasEntry = TRUE;
    }
    Offset += Length;
  }
  if ((Offset != End) || !HasEntry || (Kernel->Count == 0)) { return EFI_LOAD_ERROR; }
  Kernel->Base = MAX_UINT64;
  Executable = FALSE;
  for (Index = 0; Index < Kernel->Count; Index++) {
    Segment = &Kernel->Segments[Index];
    Kernel->Base = MIN (Kernel->Base, Segment->Address);
    Kernel->End = MAX (Kernel->End, Segment->Address + Segment->Size);
    if ((Kernel->Entry >= Segment->Address) && (Kernel->Entry - Segment->Address < Segment->FileSize) &&
        ((Segment->Protection & 4) != 0)) { Executable = TRUE; }
    for (Other = 0; Other < Index; Other++) {
      if ((Segment->Address < Kernel->Segments[Other].Address + Kernel->Segments[Other].Size) &&
          (Kernel->Segments[Other].Address < Segment->Address + Segment->Size)) { return EFI_LOAD_ERROR; }
    }
  }
  if (!Executable || (Kernel->Entry & 3) || (Kernel->Base & EFI_PAGE_MASK) ||
      (Kernel->Base > MAX_UINT64 - WINDOW_SIZE) ||
      (Kernel->End - Kernel->Base > WINDOW_SIZE - SIZE_2MB)) { return EFI_LOAD_ERROR; }
  return EFI_SUCCESS;
}

STATIC
BOOLEAN
AdtNode (CONST UINT8 *Data, UINTN Size, UINTN *Offset, UINTN Depth, UINTN ParentPath, UINTN *RamdiskOffset, UINTN *TrustCacheOffset, UINTN *AddonOffset, UINT64 *WindowSize, BOOLEAN *KeepPacked, UINT64 *PramBase, UINT64 *PramSize)
{
  UINT32 Properties;
  UINT32 Children;
  UINT32 Length;
  UINTN  Index;
  UINTN  Path;
  UINTN  Candidate;
  UINTN  TrustCandidate;
  UINTN  AddonCandidate;
  UINTN  MemoryCandidate;
  UINTN  PramRegCandidate;
  CONST UINT8 *Name;
  UINTN  NameLength;

  Name = NULL;
  NameLength = 0;
  Candidate = MAX_UINTN;
  TrustCandidate = MAX_UINTN;
  AddonCandidate = MAX_UINTN;
  MemoryCandidate = MAX_UINTN;
  PramRegCandidate = MAX_UINTN;
  if ((Depth > 64) || (Size - *Offset < 8)) { return FALSE; }
  Properties = U32 (Data + *Offset);
  Children = U32 (Data + *Offset + 4);
  *Offset += 8;
  if (Properties > (Size - *Offset) / 36) { return FALSE; }
  for (Index = 0; Index < Properties; Index++) {
    if (Size - *Offset < 36) { return FALSE; }
    if (ScanMem8 (Data + *Offset, 32, 0) == NULL) { return FALSE; }
    Length = U32 (Data + *Offset + 32);
    *Offset += 36;
    if (Length > Size - *Offset) { return FALSE; }
    if (AsciiStrCmp ((CONST CHAR8 *)(Data + *Offset - 36), "name") == 0) {
      if (Name != NULL) { return FALSE; }
      Name = Data + *Offset;
      NameLength = Length;
    }
    if ((AsciiStrCmp ((CONST CHAR8 *)(Data + *Offset - 36), "RAMDisk") == 0) ||
        (AsciiStrCmp ((CONST CHAR8 *)(Data + *Offset - 36), "PackedRAMDisk") == 0)) {
      if (AsciiStrCmp ((CONST CHAR8 *)(Data + *Offset - 36), "PackedRAMDisk") == 0) {
        if (*KeepPacked) { return FALSE; }
        *KeepPacked = TRUE;
      }
      if ((Candidate != MAX_UINTN) || (Length != 16)) { return FALSE; }
      Candidate = *Offset;
    }
    if (AsciiStrCmp ((CONST CHAR8 *)(Data + *Offset - 36), "TrustCache") == 0) {
      if ((TrustCandidate != MAX_UINTN) || (Length != 16)) { return FALSE; }
      TrustCandidate = *Offset;
    }
    if (AsciiStrCmp ((CONST CHAR8 *)(Data + *Offset - 36), "GpuAddon") == 0) {
      if ((AddonCandidate != MAX_UINTN) || (Length != 16)) { return FALSE; }
      AddonCandidate = *Offset;
    }
    if ((Depth == 1) && (AsciiStrCmp ((CONST CHAR8 *)(Data + *Offset - 36), "reg") == 0)) {
      if ((PramRegCandidate != MAX_UINTN) || (Length != 16)) { return FALSE; }
      PramRegCandidate = *Offset;
    }
    if (AsciiStrCmp ((CONST CHAR8 *)(Data + *Offset - 36), "darwinboot-memory-size") == 0) {
      if ((MemoryCandidate != MAX_UINTN) || (Length != 8)) { return FALSE; }
      MemoryCandidate = *Offset;
    }
    *Offset += Length;
    if (ALIGN_VALUE (*Offset, 4) > Size) { return FALSE; }
    *Offset = ALIGN_VALUE (*Offset, 4);
  }
  Path = 3;
  if (Depth == 0) { Path = 0; }
  if ((Depth == 1) && (ParentPath == 0) && (NameLength == 7) && (CompareMem (Name, "chosen", 7) == 0)) { Path = 1; }
  if ((Depth == 2) && (ParentPath == 1) && (NameLength == 11) && (CompareMem (Name, "memory-map", 11) == 0)) { Path = 2; }
  if ((Depth == 1) && (NameLength == 4) && (CompareMem (Name, "pram", 4) == 0)) {
    if ((PramRegCandidate == MAX_UINTN) || (*PramBase != 0) ||
        (U64 (Data + PramRegCandidate) == 0) ||
        (U64 (Data + PramRegCandidate + 8) < sizeof (UINT64)) ||
        (U64 (Data + PramRegCandidate) > MAX_UINT64 - U64 (Data + PramRegCandidate + 8))) {
      return FALSE;
    }
    *PramBase = U64 (Data + PramRegCandidate);
    *PramSize = U64 (Data + PramRegCandidate + 8);
  }
  if ((Path == 2) && (Candidate != MAX_UINTN)) {
    if (*RamdiskOffset != MAX_UINTN) { return FALSE; }
    *RamdiskOffset = Candidate;
  }
  if ((Path == 2) && (TrustCandidate != MAX_UINTN)) {
    if (*TrustCacheOffset != MAX_UINTN) { return FALSE; }
    *TrustCacheOffset = TrustCandidate;
  }
  if ((Path == 2) && (AddonCandidate != MAX_UINTN)) {
    if (*AddonOffset != MAX_UINTN) { return FALSE; }
    *AddonOffset = AddonCandidate;
  }
  if (MemoryCandidate != MAX_UINTN) {
    if ((Path != 1) || (*WindowSize != 0)) { return FALSE; }
    *WindowSize = U64 (Data + MemoryCandidate);
    if (!DarwinWindowSizeValid (*WindowSize)) { return FALSE; }
  }
  if (Children > (Size - *Offset) / 8) { return FALSE; }
  for (Index = 0; Index < Children; Index++) {
    if (!AdtNode (Data, Size, Offset, Depth + 1, Path, RamdiskOffset, TrustCacheOffset, AddonOffset, WindowSize, KeepPacked, PramBase, PramSize)) { return FALSE; }
  }
  return TRUE;
}

STATIC
BOOLEAN
ValidTrustCaches (CONST UINT8 *Data, UINTN Size)
{
  UINTN Count;
  UINTN Index;
  UINTN Start;
  UINTN End;
  UINTN Entries;
  UINTN Entry;

  if (Size < 8) { return FALSE; }
  Count = U32 (Data);
  if ((Count == 0) || (Count > 128) || (Count > (Size - 4) / 4)) { return FALSE; }
  for (Index = 0; Index < Count; Index++) {
    Start = U32 (Data + 4 + Index * 4);
    End = (Index + 1 < Count) ? U32 (Data + 8 + Index * 4) : Size;
    if ((Start < 4 + Count * 4) || (Start & 3) || (End > Size) ||
        (End < Start) || (End - Start < 24) || (U32 (Data + Start) != 2)) { return FALSE; }
    Entries = U32 (Data + Start + 20);
    if ((Entries > (End - Start - 24) / 24) || (End - Start != 24 + Entries * 24)) { return FALSE; }
    for (Entry = 0; Entry < Entries; Entry++) {
      CONST UINT8 *Hash = Data + Start + 24 + Entry * 24;
      if ((Hash[20] < 1) || (Hash[20] > 4) ||
          ((Entry != 0) && (CompareMem (Hash - 24, Hash, 20) >= 0))) { return FALSE; }
    }
  }
  return TRUE;
}

STATIC
EFI_STATUS
GetMap (EFI_MEMORY_DESCRIPTOR **Map, UINTN *Capacity, UINTN *Size, UINTN *Key, UINTN *Stride)
{
  EFI_STATUS Status;
  UINT32     Version;
  UINTN      Attempt;

  for (Attempt = 0; Attempt < 3; Attempt++) {
    *Size = *Capacity;
    Status = gBS->GetMemoryMap (Size, *Map, Key, Stride, &Version);
    if (Status != EFI_BUFFER_TOO_SMALL) { return Status; }
    if (*Map != NULL) { FreePool (*Map); }
    *Capacity = *Size + 32 * sizeof (EFI_MEMORY_DESCRIPTOR);
    *Map = AllocatePool (*Capacity);
    if (*Map == NULL) { return EFI_OUT_OF_RESOURCES; }
  }
  return EFI_OUT_OF_RESOURCES;
}

// End of the run of EfiConventionalMemory that begins at Start: the UEFI map often lists physically
// adjacent free ranges as separate descriptors, so extend over every descriptor that continues the run.
STATIC
UINT64
RunEnd (EFI_MEMORY_DESCRIPTOR *Map, UINTN Size, UINTN Stride, UINT64 Start, UINT64 End)
{
  EFI_MEMORY_DESCRIPTOR *Descriptor;
  UINTN                 Offset;
  BOOLEAN               Extended;

  do {
    Extended = FALSE;
    for (Offset = 0; Offset + Stride <= Size; Offset += Stride) {
      Descriptor = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + Offset);
      if ((Descriptor->Type == EfiConventionalMemory) && (Descriptor->PhysicalStart == End) &&
          (Descriptor->NumberOfPages != 0) && (Descriptor->NumberOfPages < (MAX_UINT64 - End) / EFI_PAGE_SIZE)) {
        End += EFI_PAGES_TO_SIZE (Descriptor->NumberOfPages);
        Extended = TRUE;
      }
    }
  } while (Extended);
  (VOID)Start;
  return End;
}

// Large diagnostic text straight into the GOP framebuffer: the UEFI text console font is too small to
// photograph. 5x12 glyphs from DiagFont.h scaled 4x, white on a black box; wraps at the right edge.
#include "DiagFont.h"
STATIC CONST UINT64 mDiagFont[] = GLYPH_FONT;

STATIC
EFI_STATUS
PatchLateBridge (KERNEL *Kernel, UINT64 Address, UINT64 DiagAddress, UINT64 DiagBytes, CONST UINT64 Video[6])
{
  CONST UINT32 Offsets[8] = { 0x78c, 0x790, 0x79c, 0x7a8, 0x8bc, 0x8c4, 0x8dc, 0x9a8 };
  UINT32 Call[8];
  BOOLEAN CryptoBridge;
  CONST UINT8 *Hooks[8] = { DarwinLateVmReturned, DarwinLateSerialBefore, DarwinLateStartup, DarwinLateKprintf,
                           DarwinLateConsole, DarwinLatePrintf, DarwinLatePlatform, DarwinLateMachine };
  CONST UINT8 *Returns[8] = { DarwinLateVmReturnedReturn, DarwinLateSerialBeforeReturn, DarwinLateStartupReturn, DarwinLateKprintfReturn,
                             DarwinLateConsoleReturn, DarwinLatePrintfReturn, DarwinLatePlatformReturn, DarwinLateMachineReturn };
  UINT64 *Context = (UINT64 *)(UINTN)(DiagAddress + (DarwinDiagContext - DarwinDiagStart));
  UINT64 Entry = Address + Kernel->Entry - Kernel->Base;
  UINT64 ArmInit = Address + Context[33] - Kernel->Base - 4;
  UINT64 Stub = ALIGN_VALUE (Entry + 8, 8);
  UINT64 StubBytes = DarwinLateEnd - DarwinLateStart;
  UINT64 Root = DiagAddress + (DarwinLateTables - DarwinDiagStart);
  UINT64 *L1 = (UINT64 *)(UINTN)Root;
  UINT64 *RamL2 = L1 + 512;
  UINT64 *FbL2 = RamL2 + 512;
  UINT64 RamBlock = DiagAddress & ~0x1fffffULL;
  UINT64 FbBlock = Video[0] & ~0x1fffffULL;
  UINT64 FbEnd = ALIGN_VALUE (Video[0] + Video[2] * Video[4], SIZE_2MB);
  UINT64 RamIndex = (RamBlock >> 30) & 511;
  UINT64 FbIndex = (FbBlock >> 30) & 511;
  UINT64 *Map;
  UINTN Index;
  INT64 Delta;
  UINT64 Target, Site, Dest;
  CONST UINT64 ShaSites[5] = { 0xfffffff007873a54ULL, 0xfffffff007873a6cULL, 0xfffffff007873a94ULL,
                               0xfffffff007873a98ULL, 0xfffffff007873ab0ULL };
  CONST UINT32 ShaWords[5] = { 0xf9402100U, 0xf9400102U, 0xf9402100U, 0xf9400504U, 0xf9402100U };
  CONST UINT64 ShaTargets[5] = { 0xfffffff005ca8760ULL, 0xfffffff0046af53cULL, 0xfffffff005ca8760ULL,
                                 0xfffffff0046afa5cULL, 0xfffffff005ca8760ULL };
  CONST UINT8 *ShaHooks[5] = { DarwinShaInitDesc, DarwinShaInitFn, DarwinShaUpdateDesc, DarwinShaUpdateFn, DarwinShaFinalDesc };
  CONST UINT8 *ShaData[5] = { DarwinShaInitDescData, DarwinShaInitFnData, DarwinShaUpdateDescData, DarwinShaUpdateFnData, DarwinShaFinalDescData };
  EFI_PHYSICAL_ADDRESS Descriptor, Getter;
  CONST UINT64 PmgrSites[3] = { 0xfffffff0046fe770ULL, 0xfffffff0046fe784ULL, 0xfffffff0046fe790ULL };
  CONST UINT32 PmgrWords[3] = { 0x9400660bU, 0x940065c7U, 0x940065a9U };
  CONST UINT8 *PmgrHooks[3] = { DarwinLatePmgrWait, DarwinLatePmgrCast, DarwinLatePmgrRead };
  CONST UINT8 *PmgrReturns[3] = { DarwinLatePmgrWaitReturn, DarwinLatePmgrCastReturn, DarwinLatePmgrReadReturn };
  CONST UINT64 MachineStartupSite = 0xfffffff0073efc60ULL;
  CONST UINT64 MachineConfTarget = 0xfffffff0073ef9f0ULL;
  CONST UINT64 KernelBootstrapTarget = 0xfffffff0072b41b8ULL;
  UINT64 MachineStartup, MachineConfSite, KernelBootstrapSite, Hook, HookData;

  if ((StubBytes > 0xa00) || (Stub + StubBytes >= ((Entry + 0x1000) & ~0xfffULL)) ||
      ((Root & EFI_PAGE_MASK) != 0) || (DiagAddress + DiagBytes > RamBlock + SIZE_2MB) ||
      (Video[0] + Video[2] * Video[4] > 0x100000000ULL)) { return EFI_UNSUPPORTED; }
  for (Index = 0; Index < StubBytes; Index++) {
    if (*(UINT8 *)(UINTN)(Stub + Index) != 0) {
      Print (L"HOUJI-LATE-v14: no free executable padding at 0x%lx\n", Stub);
      return EFI_UNSUPPORTED;
    }
  }
  for (Index = 0; Index < 8; Index++) {
    // arm_init's late sequence is the same in a from-source kernel; only the distance to
    // each callee moves, so check the branch class and decode the target here.
    Site = ArmInit + Offsets[Index];
    Call[Index] = U32 ((VOID *)(UINTN)Site);
    if ((Call[Index] & 0xfc000000U) != 0x94000000U) {
      Print (L"HOUJI-LATE-v14: arm_init+0x%lx is not a call (word 0x%08x)\n",
              (UINT64)Offsets[Index], Call[Index]);
      return EFI_UNSUPPORTED;
    }
    Dest = Stub + (Hooks[Index] - DarwinLateStart);
    Delta = (INT64)Dest - (INT64)Site;
    if ((Delta < -0x08000000) || (Delta >= 0x08000000) || ((Delta & 3) != 0)) {
      Print (L"HOUJI-LATE-v14: hook out of branch range at 0x%lx\n", Site);
      return EFI_UNSUPPORTED;
    }
  }
  // Pin this compatibility path to the supplied image's mapped extent.
  if ((Kernel->Base != 0xfffffff003dc8000ULL) || (Kernel->End < 0xfffffff008000000ULL) || (Kernel->End > 0xfffffff008400000ULL)) {
    Print (L"HOUJI-LATE-v14: image extent 0x%lx..0x%lx is not the pinned cache\n",
           Kernel->Base, Kernel->End);
    return EFI_UNSUPPORTED;
  }
  // The corecrypto hooks are absolute addresses of the released prelinked cache. A
  // from-source link puts different code under them (the CI image has SHA256 where SHA512
  // is expected) and moves the panic-state pins along with arm_init, so validate the whole
  // family first and skip it when it does not describe this image. No provider-global or
  // readiness writes either way.
  Descriptor = Address + ShaTargets[0] - Kernel->Base;
  Getter = Address + 0xfffffff0046d76f4ULL - Kernel->Base;
  CryptoBridge = (U64 ((VOID *)(UINTN)Descriptor) == 64) &&
                 (U64 ((VOID *)(UINTN)(Descriptor + 8)) == 64) &&
                 (U64 ((VOID *)(UINTN)(Descriptor + 16)) == 128) &&
                 (U32 ((VOID *)(UINTN)Getter) == 0xb000ae80U) &&
                 (U32 ((VOID *)(UINTN)(Getter + 4)) == 0x911d8000U) &&
                 (U32 ((VOID *)(UINTN)(Getter + 8)) == 0xd65f03c0U) &&
                 (U64 ((VOID *)(UINTN)(Address + ShaTargets[1] - Kernel->Base)) == 0xa9014ff4d100c3ffULL) &&
                 (U64 ((VOID *)(UINTN)(Address + ShaTargets[3] - Kernel->Base)) == 0xa9015ff8d10143ffULL) &&
                 (U32 ((VOID *)(UINTN)(Address + 0xfffffff0079b2270ULL - Kernel->Base)) == 0x97ff26ebU) &&
                 (U32 ((VOID *)(UINTN)(Address + 0xfffffff0079b20ecULL - Kernel->Base)) == 0xaa0103f4U);
  for (Index = 0; Index < 5; Index++) {
    Site = Address + ShaSites[Index] - Kernel->Base;
    if (U32 ((VOID *)(UINTN)Site) != ShaWords[Index]) { CryptoBridge = FALSE; break; }
    Delta = (INT64)(Stub + (ShaHooks[Index] - DarwinLateStart)) - (INT64)Site;
    if ((Delta < -0x08000000) || (Delta >= 0x08000000) || ((Delta & 3) != 0)) {
      Print (L"HOUJI-LATE-v14: sha hook out of branch range at 0x%lx\n", Site);
      return EFI_UNSUPPORTED;
    }
  }
  if (!CryptoBridge) {
    Print (L"HOUJI-LATE-v14: corecrypto pins are not this image; sha observation skipped\n");
  }
  for (Index = 0; Index < 3; Index++) {
    Site = Address + PmgrSites[Index] - Kernel->Base;
    if (U32 ((VOID *)(UINTN)Site) != PmgrWords[Index]) { return EFI_UNSUPPORTED; }
    Delta = (INT64)(Stub + (PmgrHooks[Index] - DarwinLateStart)) - (INT64)Site;
    if ((Delta < -0x08000000) || (Delta >= 0x08000000) || ((Delta & 3) != 0)) { return EFI_UNSUPPORTED; }
  }
  if (U32 ((VOID *)(UINTN)(Address + 0xfffffff00471769cULL - Kernel->Base)) != 0x940003b4U) { return EFI_UNSUPPORTED; }
  MachineStartup = Address + MachineStartupSite - Kernel->Base;
  if ((U32 ((VOID *)(UINTN)(MachineStartup + 8)) != 0x97ffff62U) ||
      (U32 ((VOID *)(UINTN)(MachineStartup + 0x10)) != 0x17fb1152U)) {
    return EFI_UNSUPPORTED;
  }
  ZeroMem (L1, 12288);
  L1[RamIndex] = (Root + EFI_PAGE_SIZE) | 3;
  RamL2[(RamBlock >> 21) & 511] = RamBlock | 0x701;
  if (RamIndex == FbIndex) { Map = RamL2; }
  else { L1[FbIndex] = (Root + 2 * EFI_PAGE_SIZE) | 3; Map = FbL2; }
  for (; FbBlock < FbEnd; FbBlock += SIZE_2MB) {
    Index = (FbBlock >> 21) & 511;
    if (Map[Index] != 0) { return EFI_UNSUPPORTED; }
    Map[Index] = FbBlock | 0x0060000000000605ULL;
  }
  CopyMem ((VOID *)(UINTN)Stub, DarwinLateStart, StubBytes);
  for (Index = 0; Index < 3; Index++) {
    Target = PmgrSites[Index] + ((UINT64)(PmgrWords[Index] & 0x03ffffffU) * 4);
    Dest = Stub + (PmgrReturns[Index] - DarwinLateStart);
    WriteUnaligned64 ((UINT64 *)(UINTN)Dest, PmgrSites[Index] + 4);
    WriteUnaligned64 ((UINT64 *)(UINTN)(Dest + 8), Target);
    Site = Address + PmgrSites[Index] - Kernel->Base;
    Delta = (INT64)(Stub + (PmgrHooks[Index] - DarwinLateStart)) - (INT64)Site;
    WriteUnaligned32 ((UINT32 *)(UINTN)Site, 0x14000000U | ((UINT32)(Delta >> 2) & 0x03ffffffU));
    WriteBackDataCacheRange ((VOID *)(UINTN)Site, 4);
    InvalidateInstructionCacheRange ((VOID *)(UINTN)Site, 4);
  }
  MachineConfSite = MachineStartup + 8;
  Hook = Stub + (DarwinLateMachineConf - DarwinLateStart);
  Delta = (INT64)Hook - (INT64)MachineConfSite;
  if ((Delta < -0x08000000) || (Delta >= 0x08000000) || ((Delta & 3) != 0)) { return EFI_UNSUPPORTED; }
  HookData = Stub + (DarwinLateMachineConfReturn - DarwinLateStart);
  WriteUnaligned64 ((UINT64 *)(UINTN)HookData, 0xfffffff0073efc6cULL);
  WriteUnaligned64 ((UINT64 *)(UINTN)(HookData + 8), MachineConfTarget);
  WriteUnaligned32 ((UINT32 *)(UINTN)MachineConfSite,
                    0x14000000U | ((UINT32)(Delta >> 2) & 0x03ffffffU));
  WriteBackDataCacheRange ((VOID *)(UINTN)MachineConfSite, 4);
  InvalidateInstructionCacheRange ((VOID *)(UINTN)MachineConfSite, 4);

  KernelBootstrapSite = MachineStartup + 0x10;
  Hook = Stub + (DarwinLateKernelBootstrap - DarwinLateStart);
  Delta = (INT64)Hook - (INT64)KernelBootstrapSite;
  if ((Delta < -0x08000000) || (Delta >= 0x08000000) || ((Delta & 3) != 0)) { return EFI_UNSUPPORTED; }
  HookData = Stub + (DarwinLateKernelBootstrapData - DarwinLateStart);
  WriteUnaligned64 ((UINT64 *)(UINTN)HookData, KernelBootstrapTarget);
  WriteUnaligned32 ((UINT32 *)(UINTN)KernelBootstrapSite,
                    0x14000000U | ((UINT32)(Delta >> 2) & 0x03ffffffU));
  WriteBackDataCacheRange ((VOID *)(UINTN)KernelBootstrapSite, 4);
  InvalidateInstructionCacheRange ((VOID *)(UINTN)KernelBootstrapSite, 4);
  Context[76] = 0xfffffff0047176a0ULL;
  if (Video[4] > 1600) {
    Context[75] = Video[0] + (Video[4] / 4 + 14 * 56) * Video[2] + 9 * 24 * 4;
  }
  if (CryptoBridge) {
    for (Index = 0; Index < 5; Index++) {
      Dest = Stub + (ShaData[Index] - DarwinLateStart);
      WriteUnaligned64 ((UINT64 *)(UINTN)Dest, ShaTargets[Index]);
      WriteUnaligned64 ((UINT64 *)(UINTN)(Dest + 8), ShaSites[Index] + 4);
      Site = Address + ShaSites[Index] - Kernel->Base;
      Delta = (INT64)(Stub + (ShaHooks[Index] - DarwinLateStart)) - (INT64)Site;
      WriteUnaligned32 ((UINT32 *)(UINTN)Site, 0x14000000U | ((UINT32)(Delta >> 2) & 0x03ffffffU));
      WriteBackDataCacheRange ((VOID *)(UINTN)Site, 4);
      InvalidateInstructionCacheRange ((VOID *)(UINTN)Site, 4);
    }
    Context[68] = 0xfffffff0079b2274ULL;
  }
  WriteUnaligned64 ((UINT64 *)(UINTN)(Stub + (DarwinLateRoot - DarwinLateStart)), Root);
  WriteUnaligned64 ((UINT64 *)(UINTN)(Stub + (DarwinLateRenderAddress - DarwinLateStart)),
                    DiagAddress + (DarwinLateRender - DarwinDiagStart));
  for (Index = 0; Index < 8; Index++) {
    Site = ArmInit + Offsets[Index];
    Delta = Call[Index] & 0x03ffffffU;
    if ((Delta & 0x02000000) != 0) { Delta -= 0x04000000; }
    Target = (UINT64)((INT64)(Kernel->Base + Site - Address) + Delta * 4);
    if (Index == 7) {
      // Keep the original machine call target, but observe its return through
      // a second bridge. The after-bridge returns to the displaced site.
      WriteUnaligned64 ((UINT64 *)(UINTN)(Stub + (Returns[Index] - DarwinLateStart)),
                        Stub + (DarwinLateMachineAfter - DarwinLateStart));
      WriteUnaligned64 ((UINT64 *)(UINTN)(Stub + (DarwinLateMachineAfterData - DarwinLateStart) + 0),
                        0);
      WriteUnaligned64 ((UINT64 *)(UINTN)(Stub + (DarwinLateMachineAfterData - DarwinLateStart) + 8),
                        Kernel->Base + Site - Address + 4);
    } else {
      WriteUnaligned64 ((UINT64 *)(UINTN)(Stub + (Returns[Index] - DarwinLateStart)), Kernel->Base + Site - Address + 4);
    }
    WriteUnaligned64 ((UINT64 *)(UINTN)(Stub + (Returns[Index] - DarwinLateStart) + 8), Target);
    Dest = Stub + (Hooks[Index] - DarwinLateStart);
    Delta = (INT64)Dest - (INT64)Site;
    WriteUnaligned32 ((UINT32 *)(UINTN)Site, 0x14000000U | ((UINT32)(Delta >> 2) & 0x03ffffffU));
    Print (L"HOUJI-LATE-v14: late %lu arm_init+0x%lx word=0x%08x callee=0x%lx\n",
           (UINT64)Index, (UINT64)Offsets[Index], Call[Index], Target);
  }
  Site = Address + Context[54] - Kernel->Base;
  Dest = Stub + (DarwinLatePanic - DarwinLateStart);
  // The bridge replays the prologue at the site, so enter the real panic after it.
  WriteUnaligned64 ((UINT64 *)(UINTN)(Stub + (DarwinLatePanicData - DarwinLateStart)),
                    Context[54] + 4);
  Delta = (INT64)Dest - (INT64)Site;
  if ((Delta < -0x08000000) || (Delta >= 0x08000000) || ((Delta & 3) != 0)) { return EFI_UNSUPPORTED; }
  WriteUnaligned32 ((UINT32 *)(UINTN)Site, 0x14000000U | ((UINT32)(Delta >> 2) & 0x03ffffffU));
  CopyMem ((VOID *)(UINTN)(DiagAddress + (DarwinDiagAsciiFont - DarwinDiagStart)), mDiagFont, sizeof (mDiagFont));
  Context[64] = Kernel->Base;
  Context[65] = Kernel->End;
  if (Video[3] >= 480) {
    UINT64 TextY = (Video[4] < 1000) ? Video[4] / 4 + 5 * 56 : Video[4] / 2;
    Context[62] = (Video[3] - 96) / 24;
    if (TextY + 56 <= Video[4]) {
      Context[61] = Video[0] + TextY * Video[2] + 96 * 4;
      Context[66] = MIN (160, ((Video[4] - TextY) / 56) * Context[62]);
    }
  }
  WriteBackDataCacheRange ((VOID *)(UINTN)Stub, StubBytes);
  InvalidateInstructionCacheRange ((VOID *)(UINTN)Stub, StubBytes);
  Print (L"HOUJI-PMGR-v17: late bridge=0x%lx root=0x%lx render=0x%lx\n", Stub, Root, DiagAddress + (DarwinLateRender - DarwinDiagStart));
  return EFI_SUCCESS;
}

STATIC
VOID
DiagDraw (CONST CHAR16 *Text, UINTN Row)
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;
  UINT64                       Video[6];
  UINTN                        Scale = 4, X = 0, Y, Index, Gx, Gy, Dx, Dy, Cell, Line;
  UINT32                       *Fb;
  UINT64                       Glyph, Data;
  CHAR16                       Ch;

  if (EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop)) ||
      EFI_ERROR (DarwinBootVideoFromGop (Gop, Video))) { return; }
  Cell = 6 * Scale;
  Line = 14 * Scale;
  Y = Video[4] / 4 + Row * Line;
  Fb = (UINT32 *)(UINTN)Video[0];
  if (Y + Line > Video[4]) { return; }
  for (Gy = 0; Gy < Line; Gy++) {
    for (Gx = 0; Gx < Video[3]; Gx++) {
      Fb[(Y + Gy) * (Video[2] / 4) + Gx] = 0xFF000000;
    }
  }
  for (Index = 0; Text[Index] != 0; Index++) {
    Ch = Text[Index];
    if ((Ch < 32) || (Ch > 126)) { continue; }
    if (X + Cell > Video[3]) { X = 0; Y += Line; }
    if (Y + Line > Video[4]) { return; }
    Glyph = mDiagFont[Ch - 32];
    for (Gy = 0; Gy < 14 * Scale; Gy++) {
      for (Gx = 0; Gx < Cell; Gx++) {
        Fb[(Y + Gy) * (Video[2] / 4) + X + Gx] = 0xFF000000;
      }
    }
    for (Gy = 0; Gy < 12; Gy++) {
      Data = (Gy < 6) ? ((Glyph >> 32) >> (Gy * 5)) : ((Glyph & 0xFFFFFFFFULL) >> ((Gy - 6) * 5));
      for (Gx = 0; Gx < 5; Gx++) {
        if ((Data >> Gx) & 1) {
          for (Dy = 0; Dy < Scale; Dy++) {
            for (Dx = 0; Dx < Scale; Dx++) {
              Fb[(Y + Gy * Scale + Dy) * (Video[2] / 4) + X + Gx * Scale + Dx] = 0xFFFFFFFF;
            }
          }
        }
      }
    }
    X += Cell;
  }
}

STATIC
EFI_STATUS
AllocateWindow (KERNEL *Kernel, UINT64 WindowSize, UINT64 ExcludeBase, UINT64 ExcludeSize, EFI_PHYSICAL_ADDRESS *Address)
{
  EFI_MEMORY_DESCRIPTOR *Map;
  EFI_MEMORY_DESCRIPTOR *Descriptor;
  EFI_STATUS            Status;
  UINTN                 Capacity;
  UINTN                 Size;
  UINTN                 Key;
  UINTN                 Stride;
  UINTN                 Offset;
  UINT64                End;
  UINT64                Candidate;
  UINT64                BestStart;
  UINT64                BestBytes;
  UINT64                RunBytes;
  UINTN                 Pass;

  *Address = 0;
  Map = NULL;
  Capacity = 0;
  BestStart = 0;
  BestBytes = 0;
  Status = GetMap (&Map, &Capacity, &Size, &Key, &Stride);
  if (EFI_ERROR (Status)) { if (Map != NULL) { FreePool (Map); } return Status; }
  Status = EFI_OUT_OF_RESOURCES;
  //
  // Prefer a fixed high base so the in-window panic log keeps the same physical
  // address across boots and the next launch can read it back.
  //
  Candidate = UNIXNU_WINDOW_FIXED_BASE + (Kernel->Base & (BLOCK_SIZE - 1));
  if ((ExcludeSize == 0) || (Candidate + WindowSize <= ExcludeBase) ||
      (ExcludeBase + ExcludeSize <= Candidate)) {
    Status = gBS->AllocatePages (AllocateAddress, EfiLoaderCode,
                                 EFI_SIZE_TO_PAGES (WindowSize), &Candidate);
    if (!EFI_ERROR (Status)) {
      *Address = Candidate;
      FreePool (Map);
      return Status;
    }
    Status = EFI_OUT_OF_RESOURCES;
  }
  //
  // Pass 0 only considers the high DRAM alias (0x8_00000000 and above), where the
  // phone's real large runs live; low descriptors above ~5 GiB are described but
  // not mapped. Pass 1 accepts any run so QEMU keeps its 1 GiB area.
  //
  for (Pass = 0; Pass < 2; Pass++) {
  for (Offset = 0; Offset + Stride <= Size; Offset += Stride) {
    Descriptor = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + Offset);
    if ((Descriptor->Type != EfiConventionalMemory) || (Descriptor->NumberOfPages == 0)) { continue; }
    End = RunEnd (Map, Size, Stride, Descriptor->PhysicalStart,
                  Descriptor->PhysicalStart + EFI_PAGES_TO_SIZE (Descriptor->NumberOfPages));
    RunBytes = End - Descriptor->PhysicalStart;
    if (RunBytes > BestBytes) { BestBytes = RunBytes; BestStart = Descriptor->PhysicalStart; }
    Candidate = ALIGN_VALUE (Descriptor->PhysicalStart, BLOCK_SIZE) + (Kernel->Base & (BLOCK_SIZE - 1));
    if ((ExcludeSize != 0) && (ExcludeBase < End) &&
        (Candidate < ExcludeBase + ExcludeSize) &&
        (ExcludeBase < Candidate + WindowSize)) {
      Candidate = ALIGN_VALUE (ExcludeBase + ExcludeSize, BLOCK_SIZE) +
                  (Kernel->Base & (BLOCK_SIZE - 1));
    }
    if ((Candidate < Descriptor->PhysicalStart) || (End < Candidate) || (End - Candidate < WindowSize)) { continue; }
    Status = gBS->AllocatePages (AllocateAddress, EfiLoaderCode, EFI_SIZE_TO_PAGES (WindowSize), &Candidate);
    if (!EFI_ERROR (Status)) {
      CHAR16 Won[96];

      // Record what the window actually cost, because on hardware the largest free run
      // decides which darwinboot-memory-size is even possible and nothing repaints later.
      UnicodeSPrint (Won, sizeof (Won), L"WINDOW %lx @ %lx BIG RUN %lx @ %lx",
                    WindowSize, Candidate, BestBytes, BestStart);
      DiagDraw (Won, 0);
      *Address = Candidate;
      break;
    }
  }
  if (!EFI_ERROR (Status)) { break; }
  }
  if (EFI_ERROR (Status)) {
    CHAR16 Line[96];
    UINTN  Row = 1;
    UnicodeSPrint (Line, sizeof (Line), L"NO WINDOW %lx BIG RUN %lx @ %lx", WindowSize, BestBytes, BestStart);
    DiagDraw (Line, 0);
    for (Offset = 0; Offset + Stride <= Size; Offset += Stride) {
      Descriptor = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + Offset);
      if ((Descriptor->Type == EfiConventionalMemory) && (Descriptor->NumberOfPages >= 0x400) && (Row < 8)) {
        UnicodeSPrint (Line, sizeof (Line), L"FREE %lx + %lx", Descriptor->PhysicalStart, EFI_PAGES_TO_SIZE (Descriptor->NumberOfPages));
        DiagDraw (Line, Row++);
      }
    }

  }
  FreePool (Map);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
Boot (
  IN UNIXNU_LOADER_PROTOCOL    *This,
  IN CONST UNIXNU_LOADER_BOOT_REQUEST *Request
  )
{
  EFI_STATUS                      Status;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL               *Root;
  VOID                            *Image;
  VOID                            *Tree;
  VOID                            *TrustCaches;
  VOID                            *Addon;
  UINTN                           ImageSize;
  UINTN                           TreeSize;
  UINTN                           TrustCacheSize;
  UINTN                           AddonSize;
  CHAR16                          *TreePath;
  UINTN                           Length;
  UINTN                           Index;
  UINTN                           Offset;
  KERNEL                          Kernel;
  EFI_PHYSICAL_ADDRESS            Address;
  UINT64                          ArgsAddress;
  UINT64                          TreeAddress;
  UINT64                          Used;
  UINT64                          WindowSize;
  UINT64                          RamdiskAddress;
  UINTN                           RamdiskOffset;
  UINTN                           RamdiskBytes;
  UINT64                          RamdiskPhysical;
  UINT64                          RamdiskReserveBytes;
  UINT64                          RamdiskReserve2Bytes;
  BOOLEAN                         RamdiskInPlace;
  UINTN                           RamdiskExpandedSize;
  BOOLEAN                         RamdiskPacked;
  BOOLEAN                         KeepPacked;
  UINT64                          PramBase;
  UINT64                          PramSize;
  UINTN                           TrustCacheOffset;
  UINT64                          TrustCacheAddress;
  UINTN                           AddonOffset;
  UINT64                          AddonAddress;
  DARWIN_BOOT_ARGS                *Args;
  EFI_MEMORY_DESCRIPTOR           *Map;
  UINTN                           Capacity;
  UINTN                           MapSize;
  UINTN                           Key;
  UINTN                           Stride;
  UINT32                          Version;
  UINTN                           Attempt;
  CHAR8                           CommandLine[1024];
  UINT64                          Video[6];
  UINT64                          DiagAddress;
  UINT64                          DiagBytes;
  UINT64                          *DiagContext;
  EFI_STATUS                      VectorStatus;

  (VOID)This;
  PrintPramBreadcrumb ();
  if ((Request == NULL) || (Request->Volume == NULL) || (Request->KernelPath == NULL)) { return EFI_INVALID_PARAMETER; }
  if ((Request->KextCount != 0) || (Request->DeviceTree != NULL) || (Request->DeviceTreeSize != 0) ||
      (DarwinCurrentEl () != 4)) {
    Print (L"DARWINBOOT: unsupported inputs or exception level; firmware retained\n");
    return EFI_UNSUPPORTED;
  }
  ZeroMem (CommandLine, sizeof (CommandLine));
  if (Request->BootArgs != NULL) {
    for (Index = 0; Request->BootArgs[Index] != 0; Index++) {
      if ((Index >= sizeof (CommandLine) - 1) || (Request->BootArgs[Index] > 0x7f)) {
        Print (L"DARWINBOOT: boot args rejected at %lu\n", (UINT64)Index);
        return EFI_BAD_BUFFER_SIZE;
      }
      CommandLine[Index] = (CHAR8)Request->BootArgs[Index];
    }
  }
  // The DT RAMDisk entry can name the physical range the bootloader already loaded, which
  // keeps multi-gigabyte roots out of the small staging window.
  RamdiskPhysical = (UINT64)(UINTN)Request->Ramdisk;
  RamdiskInPlace = (AsciiStrStr (CommandLine, "ramdisk-inplace") != NULL);
  RamdiskReserveBytes = 0;
  {
    CHAR8 *Reserve = AsciiStrStr (CommandLine, "ramdisk-reserve=");
    if (Reserve != NULL) {
      UINT64 Mib = 0;
      Reserve += 16;
      while ((*Reserve >= '0') && (*Reserve <= '9')) { Mib = Mib * 10 + (UINT64)(*Reserve - '0'); Reserve++; }
      if ((Mib >= 16) && (Mib <= 8192)) { RamdiskReserveBytes = Mib << 20; }
    }
  }
  RamdiskReserve2Bytes = 0;
  {
    CHAR8 *Reserve2 = AsciiStrStr (CommandLine, "ramdisk-reserve2=");
    if (Reserve2 != NULL) {
      UINT64 Mib = 0;
      Reserve2 += 17;
      while ((*Reserve2 >= '0') && (*Reserve2 <= '9')) { Mib = Mib * 10 + (UINT64)(*Reserve2 - '0'); Reserve2++; }
      if ((Mib >= 16) && (Mib <= 8192)) { RamdiskReserve2Bytes = Mib << 20; }
    }
  }
  if (RamdiskReserveBytes != 0) {
    RamdiskInPlace = TRUE;
    Print (L"DARWINBOOT: ramdisk reserve %lu MiB requested\n", RamdiskReserveBytes >> 20);
  }
  UnsealRamdiskVolume (Request->Ramdisk, Request->RamdiskSize);
  if (Request->InitrdBlockIo != NULL) {
    // The image is not staged yet; the loader reads it into the window below.
    RamdiskPacked       = FALSE;
    RamdiskExpandedSize = Request->RamdiskSize;
    RamdiskPhysical     = 0;
  } else if (RamdiskReserveBytes != 0) {
    RamdiskPacked       = FALSE;
    RamdiskExpandedSize = (UINTN)RamdiskReserveBytes;
    RamdiskPhysical     = 0;
  } else if (!RamdiskLayout (Request->Ramdisk, Request->RamdiskSize, &RamdiskExpandedSize, &RamdiskPacked)) {
    Print (L"DARWINBOOT: ramdisk layout rejected, %lu bytes\n", (UINT64)Request->RamdiskSize);
    return EFI_BAD_BUFFER_SIZE;
  }
  DiagDraw (L"HOUJI XNU: opening payload volume", 0);
  Root = NULL;
  Image = NULL;
  Tree = NULL;
  TrustCaches = NULL;
  Addon = NULL;
  AddonSize = 0;
  TreePath = NULL;
  Map = NULL;
  Address = 0;
  Capacity = 0;
  Status = gBS->HandleProtocol (Request->Volume, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
  if (EFI_ERROR (Status)) { return Status; }
  Status = Fs->OpenVolume (Fs, &Root);
  if (EFI_ERROR (Status)) { return Status; }
  DiagDraw (L"HOUJI XNU: reading kernel.macho", 0);
  Status = ReadFile (Root, Request->KernelPath, SIZE_128MB, &Image, &ImageSize);
  if (EFI_ERROR (Status)) { goto Fail; }
  DiagDraw (L"HOUJI XNU: validating ARM64 Mach-O", 0);
  Status = ParseKernel (Image, ImageSize, &Kernel);
  if (EFI_ERROR (Status)) { goto Fail; }
  Length = StrSize (Request->KernelPath);
  TreePath = AllocatePool (Length + 11 * sizeof (CHAR16));
  if (TreePath == NULL) { Status = EFI_OUT_OF_RESOURCES; goto Fail; }
  CopyMem (TreePath, Request->KernelPath, Length);
  StrCatS (TreePath, Length / sizeof (CHAR16) + 11, L".adt");
  DiagDraw (L"HOUJI XNU: reading companion ADT", 0);
  Status = ReadFile (Root, TreePath, SIZE_16MB, &Tree, &TreeSize);
  if (EFI_ERROR (Status)) { goto Fail; }
  Offset = 0;
  RamdiskOffset = MAX_UINTN;
  TrustCacheOffset = MAX_UINTN;
  AddonOffset = MAX_UINTN;
  WindowSize = 0;
  KeepPacked = FALSE;
  PramBase = 0;
  PramSize = 0;
  if (!AdtNode (Tree, TreeSize, &Offset, 0, 3, &RamdiskOffset, &TrustCacheOffset, &AddonOffset, &WindowSize, &KeepPacked, &PramBase, &PramSize) || (Offset != TreeSize)) { Status = EFI_COMPROMISED_DATA; goto Fail; }
  if (KeepPacked && (!RamdiskPacked || (RamdiskOffset == MAX_UINTN))) { Status = EFI_COMPROMISED_DATA; goto Fail; }
  if (WindowSize == 0) { WindowSize = WINDOW_SIZE; }
  if (Kernel.Base > MAX_UINT64 - WindowSize) { Status = EFI_LOAD_ERROR; goto Fail; }
  if ((Request->Ramdisk != NULL) || (Request->InitrdBlockIo != NULL) || (RamdiskReserveBytes != 0)) {
    if ((RamdiskOffset == MAX_UINTN) || (U64 ((UINT8 *)Tree + RamdiskOffset) != 0) ||
        (U64 ((UINT8 *)Tree + RamdiskOffset + 8) != 0)) { Status = EFI_COMPROMISED_DATA; goto Fail; }
  } else if (RamdiskOffset != MAX_UINTN) {
    Status = EFI_UNSUPPORTED;
    goto Fail;
  }
  CopyMem (TreePath, Request->KernelPath, Length);
  StrCatS (TreePath, Length / sizeof (CHAR16) + 11, L".trustcache");
  Status = ReadFile (Root, TreePath, SIZE_16MB, &TrustCaches, &TrustCacheSize);
  if (EFI_ERROR (Status) && (Status != EFI_NOT_FOUND)) { goto Fail; }
  if (TrustCaches != NULL) {
    if ((TrustCacheOffset == MAX_UINTN) || (U64 ((UINT8 *)Tree + TrustCacheOffset) != 0) ||
        (U64 ((UINT8 *)Tree + TrustCacheOffset + 8) != 0) || !ValidTrustCaches (TrustCaches, TrustCacheSize)) {
      Status = EFI_COMPROMISED_DATA;
      goto Fail;
    }
  } else if (TrustCacheOffset != MAX_UINTN) {
    Status = EFI_COMPROMISED_DATA;
    goto Fail;
  }
  //
  // The GPU addon (kernel.macho.gpuaddon, scripts/make-gpu-addon.py): files the kernel writes into the Data volume before its addon
  // mounts. Only its header is checked here; the kernel validates every entry.
  //
  CopyMem (TreePath, Request->KernelPath, Length);
  StrCatS (TreePath, Length / sizeof (CHAR16) + 11, L".gpuaddon");
  Status = ReadFile (Root, TreePath, SIZE_64MB, &Addon, &AddonSize);
  if (EFI_ERROR (Status) && (Status != EFI_NOT_FOUND)) { goto Fail; }
  if (Addon != NULL) {
    if ((AddonOffset == MAX_UINTN) || (U64 ((UINT8 *)Tree + AddonOffset) != 0) || (U64 ((UINT8 *)Tree + AddonOffset + 8) != 0) ||
        (AddonSize < 24) || (CompareMem (Addon, "NGPUADD2", 8) != 0) || (U64 ((UINT8 *)Addon + 16) != AddonSize)) {
      Status = EFI_COMPROMISED_DATA;
      goto Fail;
    }
  } else if (AddonOffset != MAX_UINTN) {
    Status = EFI_COMPROMISED_DATA;
    goto Fail;
  }
  Status = ReadBootVideo (Video);
  if (EFI_ERROR (Status)) { goto Fail; }
  if (PramSize != 0) {
    Print (L"DARWINBOOT: panic region 0x%lx + 0x%lx\n", PramBase, PramSize);
  }
  DiagDraw (L"HOUJI XNU: allocating owned RAM", 0);
  {
    UINT64 ExcludeBase = PramBase;
    UINT64 ExcludeSize = PramSize;

    // An in-place ramdisk stays staged where the bootloader put it. Never place the owned
    // window over it: zeroing the window would erase the volume before the kernel reads it.
    if (RamdiskInPlace && (RamdiskPhysical != 0) && (Request->RamdiskSize != 0)) {
      UINT64 RamdiskEnd = RamdiskPhysical + (UINT64)Request->RamdiskSize;
      UINT64 PramEnd = (PramSize != 0) ? (PramBase + PramSize) : 0;

      if (PramEnd == 0) {
        ExcludeBase = RamdiskPhysical;
        ExcludeSize = RamdiskEnd - RamdiskPhysical;
      } else {
        UINT64 End = (PramEnd > RamdiskEnd) ? PramEnd : RamdiskEnd;
        ExcludeBase = (PramBase < RamdiskPhysical) ? PramBase : RamdiskPhysical;
        ExcludeSize = End - ExcludeBase;
      }
    }
    Status = AllocateWindow (&Kernel, WindowSize, ExcludeBase, ExcludeSize, &Address);
    if (EFI_ERROR (Status)) {
      // The phone's UEFI memory map only describes the low ~1 GiB, but the device tree lists
      // the rest of the DDR as high memory (0x9_80000000 + 6 GiB). The kernel's physmap comes
      // from args->physBase/memSize, not from the UEFI map, so add that DDR to the GCD and map
      // it here, then retry the window allocation.
      EFI_STATUS Grow = gDS->AddMemorySpace (EfiGcdMemoryTypeSystemMemory,
                           HOUJI_HIGH_DDR_BASE, HOUJI_HIGH_DDR_SIZE, EFI_MEMORY_WB);
      if (!EFI_ERROR (Grow) || (Grow == EFI_ALREADY_STARTED)) {
        DiagDraw (L"HOUJI XNU: DDR map extended, retrying window", 0);
        gDS->SetMemorySpaceAttributes (HOUJI_HIGH_DDR_BASE, HOUJI_HIGH_DDR_SIZE, EFI_MEMORY_WB);
        Status = AllocateWindow (&Kernel, WindowSize, ExcludeBase, ExcludeSize, &Address);
      } else {
        Print (L"DARWINBOOT: high DDR add failed %r\n", Grow);
      }
    }
  }
  if (EFI_ERROR (Status)) { goto Fail; }
  //
  // Same rule as the app: a runtime-grown GCD range needs an explicit attribute
  // request before CpuDxe maps it, or the kernel copy faults.
  //
  {
    EFI_CPU_ARCH_PROTOCOL  *Cpu;

    //
    // The firmware leaves DRAM above ~5 GiB described but unmapped, and gDS only
    // forwards to CpuDxe when the attributes change. Ask CpuDxe directly so the
    // page tables cover the whole window.
    //
    if (!EFI_ERROR (gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&Cpu)) &&
        (Cpu != NULL) && (Cpu->SetMemoryAttributes != NULL)) {
      Cpu->SetMemoryAttributes (Cpu, (EFI_PHYSICAL_ADDRESS)(UINTN)Address,
                                WindowSize, EFI_MEMORY_WB);
    }
  }
  Print (L"DARWINBOOT: window 0x%lx mapped\n", (UINT64)Address);
  ArgsAddress = ALIGN_VALUE (Address + Kernel.End - Kernel.Base, SIZE_16KB);
  TreeAddress = ArgsAddress + EFI_PAGE_SIZE;
  RamdiskAddress = ALIGN_VALUE (TreeAddress + TreeSize, EFI_PAGE_SIZE);
  RamdiskBytes = RamdiskInPlace ? 0
                : ALIGN_VALUE (KeepPacked ? Request->RamdiskSize : RamdiskExpandedSize, EFI_PAGE_SIZE);
  TrustCacheAddress = RamdiskAddress + RamdiskBytes;
  AddonAddress = ALIGN_VALUE (TrustCacheAddress + TrustCacheSize, SIZE_16KB);
  Used = ALIGN_VALUE (AddonAddress + AddonSize, SIZE_16KB) - Address;
  if (Used > WindowSize - BLOCK_SIZE) {
    Print (L"DARWINBOOT: used %lu window %lu kernel %lu ramdisk %lu\n", (UINT64)Used, (UINT64)WindowSize, (UINT64)(Kernel.End - Kernel.Base), (UINT64)RamdiskBytes);
    Status = EFI_BAD_BUFFER_SIZE;
    goto Fail;
  }
  DiagDraw (L"HOUJI XNU: copying kernel and boot args", 0);
  ZeroMem ((VOID *)(UINTN)Address, (UINTN)Used);
  for (Index = 0; Index < Kernel.Count; Index++) {
    CopyMem ((VOID *)(UINTN)(Address + Kernel.Segments[Index].Address - Kernel.Base),
             (UINT8 *)Image + Kernel.Segments[Index].FileOffset, (UINTN)Kernel.Segments[Index].FileSize);
  }
  Args = (DARWIN_BOOT_ARGS *)(UINTN)ArgsAddress;
  Args->Revision = 2;
  Args->Version = 2;
  Args->VirtualBase = Kernel.Base;
  Args->PhysicalBase = Address;
  Args->MemorySize = WindowSize;
  Args->MemorySizeActual = WindowSize;
  Args->TopOfKernelData = Address + Used;
  CopyMem (Args->Video, Video, sizeof (Video));
  {
    EFI_SERIAL_IO_PROTOCOL  *Serial;
    CHAR8                    Buf[128];
    UINTN                    Len;

    if (!EFI_ERROR (gBS->LocateProtocol (&gEfiSerialIoProtocolGuid, NULL, (VOID **)&Serial)) &&
        (Serial != NULL)) {
      Len = AsciiSPrint (Buf, sizeof (Buf),
                         "DARWINBOOT: args video d=%lx disp=%lx row=%lx w=%lx h=%lx\r\n",
                         Args->Video[5], Args->Video[1], Args->Video[2], Args->Video[3], Args->Video[4]);
      Serial->Write (Serial, &Len, Buf);
    }
  }
  Args->DeviceTree = Kernel.Base + TreeAddress - Address;
  Args->DeviceTreeLength = (UINT32)TreeSize;
  CopyMem (Args->CommandLine, CommandLine, sizeof (CommandLine));
  CopyMem ((VOID *)(UINTN)TreeAddress, Tree, TreeSize);
  (VOID)HoujiWifiBindAdt ((VOID *)(UINTN)TreeAddress, TreeSize);
  if ((Request->Ramdisk != NULL) || (Request->InitrdBlockIo != NULL)) {
    if (!RamdiskInPlace) {
      if (Request->InitrdBlockIo != NULL) {
        Status = ReadRootFromDevice (Request, (VOID *)(UINTN)RamdiskAddress, (UINTN)RamdiskBytes);
        if (EFI_ERROR (Status)) {
          Print (L"DARWINBOOT: root read %r\n", Status);
          goto Fail;
        }
      } else if (KeepPacked) { CopyMem ((VOID *)(UINTN)RamdiskAddress, Request->Ramdisk, Request->RamdiskSize); }
      else { CopyRamdisk ((VOID *)(UINTN)RamdiskAddress, Request->Ramdisk, Request->RamdiskSize, RamdiskPacked); }
    }
    // In-place mode hands the kernel the physical range the bootloader loaded and the kernel
    // reserves it as md0; the staging window keeps only the kernel image.
    WriteUnaligned64 ((UINT64 *)(UINTN)(TreeAddress + RamdiskOffset),
                      RamdiskInPlace ? RamdiskPhysical : RamdiskAddress);
    WriteUnaligned64 ((UINT64 *)(UINTN)(TreeAddress + RamdiskOffset + 8),
                      KeepPacked ? Request->RamdiskSize
                      : (RamdiskInPlace ? (UINT64)RamdiskExpandedSize : RamdiskBytes));
    if (RamdiskInPlace) {
      // XNU maps this range on its own; push the loader's cached stores to memory first.
      WriteBackDataCacheRange ((VOID *)(UINTN)RamdiskPhysical, (UINTN)Request->RamdiskSize);
    } else if (Request->InitrdBlockIo != NULL) {
      Print (L"DARWINBOOT: dt ramdisk 0x%lx + 0x%lx\n", (UINT64)RamdiskAddress, (UINT64)RamdiskBytes);
    }
  }
  if (RamdiskReserveBytes != 0) {
    if ((RamdiskOffset == MAX_UINTN) || (Used + RamdiskReserveBytes + RamdiskReserve2Bytes + BLOCK_SIZE > WindowSize)) {
      Print (L"DARWINBOOT: ramdisk reserve does not fit used %lu reserve %lu window %lu\n",
             (UINT64)Used, RamdiskReserveBytes, (UINT64)WindowSize);
      Status = EFI_BAD_BUFFER_SIZE;
      goto Fail;
    }
    //
    // Both reserves go to the window tail as one contiguous block, with the md0 reserve at the
    // lower address. XNU clamps its VM page pool to the single DT RAMDisk base, so a reserve placed
    // below md0 stays inside the pool and the allocator rewrites it after the fill.
    //
    RamdiskPhysical =
      (Address + WindowSize - RamdiskReserveBytes - RamdiskReserve2Bytes) & ~(UINT64)(EFI_PAGE_SIZE - 1);
    RamdiskExpandedSize = (UINTN)RamdiskReserveBytes;
    //
    // The reserved ramdisk sits at the top of the owned window. Report the whole window so
    // the physical aperture (gPhysSize) covers the ramdisk and ml_static_ptovirt() can name
    // it; XNU clamps its VM page pool to the ramdisk base (ramdisk-outside-physmem.patch)
    // so the allocator never hands the volume pages out.
    //
    Args->MemorySize = WindowSize;
    Args->MemorySizeActual = WindowSize;
    WriteUnaligned64 ((UINT64 *)(UINTN)(TreeAddress + RamdiskOffset), RamdiskPhysical);
    WriteUnaligned64 ((UINT64 *)(UINTN)(TreeAddress + RamdiskOffset + 8), RamdiskReserveBytes);
    Print (L"DARWINBOOT: ramdisk reserved 0x%lx + 0x%lx, kernel memory 0x%lx\n",
           RamdiskPhysical, RamdiskReserveBytes, (UINT64)Args->MemorySize);
    {
      /*
       * HOUJI-DATA: the reserve doubles as the writable Data seed the kernel mounts at
       * /private/var. Read it straight into the reserve in bounded chunks: one large File->Read
       * faults on this device and a big late AllocatePool can fail after the owned window is
       * taken, which is why the whole-file ReadFile left the reserve empty. Absent or oversized
       * images leave the reserve untouched, so older layouts stay exactly as they were.
       */
      CHAR16             DataPath[] = L"\\EFI\\UniXNU\\Payloads\\scratch-apfs.raw";
      EFI_FILE_PROTOCOL *DataFile   = NULL;
      EFI_FILE_INFO     *DataInfo   = NULL;
      UINT8             *DataBuf    = NULL;
      UINTN              InfoLen    = 0;
      UINTN              Total      = 0;
      UINTN              Chunk      = 0;
      EFI_STATUS         DataStatus = Root->Open (Root, &DataFile, DataPath, EFI_FILE_MODE_READ, 0);
      if (!EFI_ERROR (DataStatus)) {
        DataStatus = DataFile->GetInfo (DataFile, &gEfiFileInfoGuid, &InfoLen, NULL);
        if (DataStatus == EFI_BUFFER_TOO_SMALL) {
          DataInfo = AllocatePool (InfoLen);
          DataStatus = (DataInfo != NULL)
            ? DataFile->GetInfo (DataFile, &gEfiFileInfoGuid, &InfoLen, DataInfo)
            : EFI_OUT_OF_RESOURCES;
        }
      }
      if (!EFI_ERROR (DataStatus) && (DataInfo != NULL) &&
          !(DataInfo->Attribute & EFI_FILE_DIRECTORY) && (DataInfo->FileSize != 0) &&
          ((UINT64)DataInfo->FileSize <= (UINT64)RamdiskReserveBytes)) {
        DataBuf = AllocatePool (SIZE_1MB);
        if (DataBuf != NULL) {
          Total = (UINTN)DataInfo->FileSize;
          while (Chunk < Total) {
            UINTN Want = Total - Chunk;
            if (Want > SIZE_1MB) { Want = SIZE_1MB; }
            DataStatus = DataFile->Read (DataFile, &Want, DataBuf);
            if (EFI_ERROR (DataStatus) || (Want == 0)) { break; }
            CopyMem ((VOID *)(UINTN)(RamdiskPhysical + Chunk), DataBuf, Want);
            Chunk += Want;
          }
          WriteBackDataCacheRange ((VOID *)(UINTN)RamdiskPhysical, Chunk);
          if ((Chunk == Total) && !EFI_ERROR (DataStatus)) {
            Print (L"DARWINBOOT: data ramdisk 0x%lx + %lu\n", RamdiskPhysical, (UINT64)Chunk);
          } else {
            Print (L"DARWINBOOT: data ramdisk partial %lu of %lu (%r)\n",
                   (UINT64)Chunk, (UINT64)Total, DataStatus);
          }
          FreePool (DataBuf);
        } else {
          Print (L"DARWINBOOT: data ramdisk no buffer\n");
        }
      } else {
        Print (L"DARWINBOOT: no data ramdisk (%r)\n", DataStatus);
      }
      if (DataInfo != NULL) { FreePool (DataInfo); }
      if (DataFile != NULL) { DataFile->Close (DataFile); }
    }
    if (RamdiskReserve2Bytes != 0) {
      UINT64       RamdiskPhysical2;
      CHAR8        Ext[64];

      RamdiskPhysical2 = (RamdiskPhysical + RamdiskReserveBytes) & ~(UINT64)(EFI_PAGE_SIZE - 1);
      if (RamdiskPhysical2 + RamdiskReserve2Bytes > Address + WindowSize) {
        Print (L"DARWINBOOT: ramdisk2 does not fit 0x%lx + 0x%lx window end 0x%lx\n",
              RamdiskPhysical2, RamdiskReserve2Bytes, Address + WindowSize);
        Status = EFI_BAD_BUFFER_SIZE;
        goto Fail;
      }
      AsciiSPrint (Ext, sizeof (Ext), " rd2=0x%lx:0x%lx", RamdiskPhysical2, (UINT64)RamdiskReserve2Bytes);
      AsciiStrCatS (Args->CommandLine, sizeof (Args->CommandLine), Ext);
      Print (L"DARWINBOOT: ramdisk2 reserved 0x%lx + 0x%lx\n", RamdiskPhysical2, RamdiskReserve2Bytes);
    }
  }
  if (TrustCaches != NULL) {
    CopyMem ((VOID *)(UINTN)TrustCacheAddress, TrustCaches, TrustCacheSize);
    WriteUnaligned64 ((UINT64 *)(UINTN)(TreeAddress + TrustCacheOffset), TrustCacheAddress);
    WriteUnaligned64 ((UINT64 *)(UINTN)(TreeAddress + TrustCacheOffset + 8), TrustCacheSize);
    FreePool (TrustCaches); TrustCaches = NULL;
  }
  if (Addon != NULL) {
    CopyMem ((VOID *)(UINTN)AddonAddress, Addon, AddonSize);
    WriteUnaligned64 ((UINT64 *)(UINTN)(TreeAddress + AddonOffset), AddonAddress);
    WriteUnaligned64 ((UINT64 *)(UINTN)(TreeAddress + AddonOffset + 8), AddonSize);
    FreePool (Addon); Addon = NULL;
  }
  DiagAddress = ALIGN_VALUE (Address + Used, SIZE_16KB);
  DiagBytes = ALIGN_VALUE ((UINTN)(DarwinDiagEnd - DarwinDiagStart), SIZE_16KB);
  if ((DiagAddress < Address) || (DiagAddress > MAX_UINT64 - DiagBytes) ||
      (DiagAddress + DiagBytes > Address + WindowSize - BLOCK_SIZE)) { Status = EFI_OUT_OF_RESOURCES; goto Fail; }
  CopyMem ((VOID *)(UINTN)DiagAddress, DarwinDiagStart, (UINTN)(DarwinDiagEnd - DarwinDiagStart));
  DiagContext = (UINT64 *)(UINTN)(DiagAddress + (DarwinDiagContext - DarwinDiagStart));
  DiagContext[0] = Video[0];
  DiagContext[1] = Video[2] * Video[4];
  // The assembly renderer uses validated GOP coordinates, never boot services.
  if ((Video[3] >= 480) && (Video[4] / 4 + 8 * 56 <= Video[4])) {
    DiagContext[2] = Video[0] + (Video[4] / 4 + 4 * 56) * Video[2] + 240 * 4;
    DiagContext[3] = Video[2];
    DiagContext[56] = (Video[4] / 4 + 11 * 56 <= Video[4]) ? 1 : 0;
  }
  WriteBackDataCacheRange ((VOID *)(UINTN)DiagAddress, DiagBytes);
  InvalidateInstructionCacheRange ((VOID *)(UINTN)DiagAddress, DiagBytes);
  // These patch stages only place diagnostics hooks. A multi-gigabyte window can push the
  // blob outside the vectors' branch range, which must not block the boot itself.
  VectorStatus = PatchEarlyVectors (&Kernel, Address, Used, DiagAddress);
  if (EFI_ERROR (VectorStatus)) { Print (L"DARWINBOOT: early vector probe skipped: %r\n", VectorStatus); }
  VectorStatus = PatchKernelProgress (&Kernel, Address, Used, DiagAddress, Video);
  // Isolation experiment for the run 108 kernel: the six absolute-address kernel
  // patches are skipped so an early fault can only come from the image itself.
  if (mKernelPatches) {
    PatchAmfiPmgrTrap (&Kernel, Address);
    PatchNvramDiags (&Kernel, Address);
    PatchImg4Ignition (&Kernel, Address);
    PatchAmfiLibraryValidation (&Kernel, Address);
    PatchSystemEventFlood (&Kernel, Address);
    PatchSharedRegionTrace (&Kernel, Address);
  }
  /* Console mirror disabled: the window is mapped execute-never. */
  if (RUNTIME_BLOB_HOOKS) { PatchExceptionStackHang (&Kernel, Address, DiagAddress); }
  if (EFI_ERROR (VectorStatus)) { Print (L"DARWINBOOT: progress hooks skipped: %r\n", VectorStatus); }
  VectorStatus = PatchLateBridge (&Kernel, Address, DiagAddress, DiagBytes, Video);
  if (EFI_ERROR (VectorStatus)) { Print (L"DARWINBOOT: late bridge skipped: %r\n", VectorStatus); }
  // Progress continuations were populated after the initial blob copy.
  WriteBackDataCacheRange ((VOID *)(UINTN)DiagAddress, DiagBytes);
  Used = DiagAddress + DiagBytes - Address;
  Args->TopOfKernelData = Address + Used;
  FreePool (Image); Image = NULL;
  FreePool (Tree); Tree = NULL;
  FreePool (TreePath); TreePath = NULL;
  Root->Close (Root); Root = NULL;
  Status = GetMap (&Map, &Capacity, &MapSize, &Key, &Stride);
  if (EFI_ERROR (Status)) { goto Fail; }
  Print (L"DARWINBOOT: ARM64 va=0x%lx pa=0x%lx args=0x%lx entry=0x%lx owned=0x%lx\n",
         Kernel.Base, Address, ArgsAddress, Address + Kernel.Entry - Kernel.Base, (UINT64)WindowSize);
  if (Request->Ramdisk != NULL) {
    Print (L"DARWINBOOT: ramdisk pa=0x%lx in=0x%lx expanded=0x%lx align=0x%lx inplace=%lu\n",
           RamdiskPhysical, (UINT64)Request->RamdiskSize, (UINT64)RamdiskExpandedSize,
           RamdiskPhysical & (EFI_PAGE_SIZE - 1), RamdiskInPlace ? 1 : 0);
  }
  Print (L"DARWINBOOT: video base=0x%lx display=%lu row=%lu width=%lu height=%lu depth=%lu\n",
         Video[0], Video[1], Video[2], Video[3], Video[4], Video[5]);
  Print (L"DARWINBOOT: inputs validated; exiting boot services\n");

  {
    CHAR16 Line[160];
    // Quiet diagnostics: the kernel console paints this framebuffer from the top, so loader
    // panels would cover the boot log. Keep only the serial record.
    UnicodeSPrint (Line, sizeof (Line), L"ENTRY %lx ARGS %lx",
                   Address + Kernel.Entry - Kernel.Base, ArgsAddress);
    Print (L"HOUJI-PMGR-v17: %s\n", Line);
    Print (L"HOUJI-PMGR-v17: STEP 0 before ExitBootServices\n");
    /* PRAM overlay removed: reboots power-cycle the DRAM. */
  }
  for (Attempt = 0; Attempt < 3; Attempt++) {
    MapSize = Capacity;
    Status = gBS->GetMemoryMap (&MapSize, Map, &Key, &Stride, &Version);
    if (EFI_ERROR (Status)) {
      if (Attempt == 0) { goto Fail; }
      CpuDeadLoop ();
    }
    Status = gBS->ExitBootServices (mImage, Key);
    if (!EFI_ERROR (Status)) {
      DarwinEnter (ArgsAddress, Address + Kernel.Entry - Kernel.Base, Address, WindowSize, Video[0], Video[2] * Video[4], DiagAddress, PramBase);
      CpuDeadLoop ();
    }
    if (Status != EFI_INVALID_PARAMETER) { CpuDeadLoop (); }
  }
  CpuDeadLoop ();
  return EFI_ABORTED;
Fail:
  if (Root != NULL) { Root->Close (Root); }
  if (Image != NULL) { FreePool (Image); }
  if (Tree != NULL) { FreePool (Tree); }
  if (TrustCaches != NULL) { FreePool (TrustCaches); }
  if (Addon != NULL) { FreePool (Addon); }
  if (TreePath != NULL) { FreePool (TreePath); }
  if (Map != NULL) { FreePool (Map); }
  if (Address != 0) { gBS->FreePages (Address, EFI_SIZE_TO_PAGES (WindowSize)); }
  {
    CHAR16 Line[128];
    UnicodeSPrint (Line, sizeof (Line), L"HOUJI XNU: load failed: %r", Status);
    DiagDraw (Line, 1);
    gBS->Stall (5000000);
  }
  Print (L"DARWINBOOT: boot refused: %r; firmware retained\n", Status);
  return Status;
}

//
// Read the container the app located (userdata head + super tail) straight into
// the boot window. Chunked because a single multi-gigabyte ReadBlocks is not
// portable and the phone's drivers cap transfer sizes.
//
STATIC
EFI_STATUS
ReadRootFromDevice (
  IN CONST UNIXNU_LOADER_BOOT_REQUEST  *Request,
  IN VOID                              *Buffer,
  IN UINTN                             Bytes
  )
{
  EFI_BLOCK_IO_PROTOCOL  *Io;
  EFI_STATUS             Status;
  UINT8                  *Dest;
  UINTN                  MediaBlock;
  UINTN                  Step;
  UINTN                  Chunk;
  UINT64                 Done;
  UINT64                 Total;

  Io = (EFI_BLOCK_IO_PROTOCOL *)Request->InitrdBlockIo;
  if ((Io == NULL) || (Io->Media == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  Total = Request->InitrdTotalBytes;
  if ((Total == 0) || (Total > (UINT64)Bytes)) {
    return EFI_BAD_BUFFER_SIZE;
  }
  MediaBlock = Io->Media->BlockSize;
  Step = (MediaBlock > 4096) ? MediaBlock : 4096;
  //
  // UFSDxe faults on large transfers (its DMA bounce buffer is not mapped by the
  // firmware), while 4 KiB reads go through the PIO path and work. Read the
  // root in 4 KiB pieces; it is slower but this is the only reliable size.
  //
  Chunk = 4096;
  Dest  = (UINT8 *)Buffer;
  for (Done = 0; Done < Total; ) {
    EFI_LBA  Lba;
    UINT64   SegBytes;
    UINT64   OffsetInSeg;
    UINTN    This;

    if (Done < Request->InitrdSeg0Bytes) {
      Lba         = (EFI_LBA)Request->InitrdLba;
      SegBytes    = Request->InitrdSeg0Bytes;
      OffsetInSeg = Done;
    } else {
      Lba         = (EFI_LBA)Request->InitrdTailLba;
      SegBytes    = Total - Request->InitrdSeg0Bytes;
      OffsetInSeg = Done - Request->InitrdSeg0Bytes;
    }
    This = Chunk;
    if (This > (UINTN)(Total - Done)) {
      This = (UINTN)(Total - Done);
    }
    if (This > (UINTN)(SegBytes - OffsetInSeg)) {
      This = (UINTN)(SegBytes - OffsetInSeg);
    }
    This &= ~(Step - 1);
    if (This == 0) {
      This = Step;
    }
    {
      EFI_LBA  StartLba   = (EFI_LBA)(Lba + OffsetInSeg / Io->Media->BlockSize);
      UINT64   NeedBlocks = (This + Io->Media->BlockSize - 1) / Io->Media->BlockSize;
      UINT64   LastAvail  = (UINT64)Io->Media->LastBlock + 1;
      UINT64   DestPhys   = (UINT64)(UINTN)(Dest + Done);
      BOOLEAN  IsTail     = (Done >= Request->InitrdSeg0Bytes);

      if ((Done == 0) || (Done == Request->InitrdSeg0Bytes)) {
        Print (L"DARWINBOOT: split seg=%u lba=%lu seg0=%lu total=%lu "
               L"mediablock=%u last=%lu dest=%lx\n",
               IsTail ? 1U : 0U, (UINT64)Lba,
               (UINT64)Request->InitrdSeg0Bytes, (UINT64)Total,
               Io->Media->BlockSize, (UINT64)Io->Media->LastBlock, DestPhys);
      }

      //
      // UFSDxe does not validate the LBA or the DMA target: a bad LBA is turned
      // straight into an unmapped address and CpuDxe ASSERTs on a level-1
      // translation fault. Reject here so the log shows the numbers instead.
      //
      if ((NeedBlocks > LastAvail) ||
          ((UINT64)StartLba > LastAvail - NeedBlocks) ||
          (Done + This > (UINT64)Bytes)) {
        Print (L"DARWINBOOT: split REJECT seg=%u startlba=%lu need=%lu last=%lu "
               L"done=%lu this=%u dest=%lx bytes=%lu total=%lu\n",
               IsTail ? 1U : 0U, (UINT64)StartLba, NeedBlocks, LastAvail,
               (UINT64)Done, (UINT32)This, DestPhys,
               (UINT64)Bytes, (UINT64)Total);
        return EFI_INVALID_PARAMETER;
      }
    }
    Status = Io->ReadBlocks (Io, Io->Media->MediaId,
                             (EFI_LBA)(Lba + OffsetInSeg / Io->Media->BlockSize),
                             This, Dest + Done);
    if (EFI_ERROR (Status) && (This > Step)) {
      Chunk = MAX (Step, (Chunk / 2) & ~(Step - 1));
      continue;
    }
    if (EFI_ERROR (Status)) {
      return Status;
    }
    Done += This;
    if ((Done >> 28) != ((Done - This) >> 28)) {
      DiagDraw (L"HOUJI XNU: reading root volume", 0);
    }
  }
  return EFI_SUCCESS;
}


//
// Mirror the kernel console to the frame buffer: _console_write_char is
// redirected to a resident blob that draws the character, then resumes the
// patched function. The blob and its data live in the owned window, so writes
// go through the physical address while pointers stored for runtime use are
// kernel virtual addresses.
//
STATIC VOID __attribute__ ((unused))
PatchConsoleMirror (
  KERNEL  *Kernel,
  UINT64  Address,
  UINT64  DiagAddress,
  UINT64  Video[6]
  )
{
  CONST UINT64  ConsOps = 0xfffffff00716a8e0ULL;   /* struct console_ops cons_ops[] */
  UINT64        blobVa;
  UINT64        statePhys;
  UINT64        fontPhys;
  UINT64        fontVa;
  UINT64        drawVa;
  UINT64        *State;
  UINTN         Index;

  if ((Kernel->Base != 0xfffffff003dc8000ULL) || (Kernel->End < 0xfffffff008000000ULL) ||
      (Kernel->End > 0xfffffff008400000ULL)) {
    return;
  }
  blobVa    = Kernel->Base + (DiagAddress - Address);
  statePhys = DiagAddress + (UINT64)((UINT8 *)DarwinDiagPutcState - DarwinDiagStart);
  fontPhys  = DiagAddress + (UINT64)((UINT8 *)DarwinDiagPutcFont - DarwinDiagStart);
  fontVa    = blobVa + (UINT64)((UINT8 *)DarwinDiagPutcFont - DarwinDiagStart);
  drawVa    = blobVa + (UINT64)((UINT8 *)DarwinDiagPutcDraw - DarwinDiagStart);

  State = (UINT64 *)(UINTN)statePhys;
  State[0] = Video[0];
  State[1] = Video[2] / 4;
  State[2] = Video[3] / 12;
  State[3] = Video[4] / 28;
  State[4] = fontVa;
  State[5] = 0;
  State[6] = 0;
  State[7] = 2;
  for (Index = 0; Index < 95; Index++) {
    ((UINT64 *)(UINTN)fontPhys)[Index] = mDiagFont[Index];
  }

  /* cons_ops[0].putc (serial) and cons_ops[1].putc (video). */
  WriteUnaligned64 ((UINT64 *)(UINTN)(Address + ConsOps - Kernel->Base), drawVa);
  WriteUnaligned64 ((UINT64 *)(UINTN)(Address + ConsOps + 16 - Kernel->Base), drawVa);
  Print (L"HOUJI-CONSOLE: vtable -> 0x%lx, fb 0x%lx, %lu cols x %lu rows\n",
         drawVa, Video[0], State[2], State[3]);
}

STATIC UNIXNU_LOADER_PROTOCOL mLoader = { UNIXNU_LOADER_REVISION, Boot };

STATIC
EFI_STATUS
EFIAPI
Unload (EFI_HANDLE ImageHandle)
{
  return gBS->UninstallMultipleProtocolInterfaces (ImageHandle, &gUniXNULoaderProtocolGuid, &mLoader, NULL);
}

EFI_STATUS
EFIAPI
DarwinBootEntry (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_LOADED_IMAGE_PROTOCOL *Loaded;
  EFI_STATUS               Status;
  VOID                     *Existing;

  (VOID)SystemTable;
  Status = gBS->LocateProtocol (&gUniXNULoaderProtocolGuid, NULL, &Existing);
  if (!EFI_ERROR (Status)) { return EFI_ALREADY_STARTED; }
  Status = gBS->HandleProtocol (ImageHandle, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded);
  if (EFI_ERROR (Status)) { return Status; }
  mImage = ImageHandle;
  Status = gBS->InstallMultipleProtocolInterfaces (&ImageHandle, &gUniXNULoaderProtocolGuid, &mLoader, NULL);
  if (!EFI_ERROR (Status)) {
    Loaded->Unload = Unload;
    Print (L"DARWINBOOT: loader v2 installed EL%u\n", (UINT32)(DarwinCurrentEl () >> 2));
  }
  return Status;
}
