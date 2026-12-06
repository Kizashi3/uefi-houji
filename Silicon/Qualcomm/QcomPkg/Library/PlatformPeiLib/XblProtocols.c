#include <Library/MemoryMapHelperLib.h>
#include <Library/AssemblyUtilsLib.h>
#include <Library/BaseMemoryLib.h>
#include <Protocol/EFIKernelInterface.h>

// houji (SM8650) XBL hand-off addresses recovered from the stock UEFI ELF.
// The ELF PT_LOAD maps file offset 0x1000 to 0xA7000000, so the live XBL
// residue window keeps its statically initialised protocol objects there:
//   0xA703FD38: EFI_KERNEL_PROTOCOL (Version 0x0001000B, full function tables)
//   0xA703F0E8: DTB extension protocol (Version 0x00010002)
// The stock XBL HOB producers pass exactly these object addresses (not the
// GUID objects) to BuildGuidDataHob(), and EnvDxeEnhanced caches the HOB
// payload before dereferencing Scheduler->Lock/Thread/Timer.
#define HOUJI_XBL_RESIDUE_BASE              0xA7000000
#define HOUJI_XBL_RESIDUE_LENGTH            0x00100000
#define HOUJI_XBL_SCHEDULER_PROTOCOL_ADDR   0xA703FD38
#define HOUJI_XBL_DTB_EXTENSION_ADDR        0xA703F0E8
#define HOUJI_XBL_DTB_EXTENSION_VERSION     0x00010002

extern volatile UINT32 gXblProbeState;

STATIC
BOOLEAN
IsHoujiXblAddress (
  IN EFI_PHYSICAL_ADDRESS Address
  )
{
  return (BOOLEAN)(Address >= HOUJI_XBL_RESIDUE_BASE &&
                   Address <  HOUJI_XBL_RESIDUE_BASE + HOUJI_XBL_RESIDUE_LENGTH);
}

STATIC
BOOLEAN
TryKnownHoujiXblHandoff (
  OUT EFI_PHYSICAL_ADDRESS *SchedulerInterfaceAddr,
  OUT EFI_PHYSICAL_ADDRESS *DtbExtensionAddr
  )
{
  volatile EFI_KERNEL_PROTOCOL *Scheduler =
    (volatile EFI_KERNEL_PROTOCOL *)HOUJI_XBL_SCHEDULER_PROTOCOL_ADDR;
  volatile UINT32 *DtbVersion =
    (volatile UINT32 *)HOUJI_XBL_DTB_EXTENSION_ADDR;
  volatile UINT64 *DtbFirstInterface =
    (volatile UINT64 *)(HOUJI_XBL_DTB_EXTENSION_ADDR + sizeof (UINT64));

  // Validate the scheduler object before trusting it. A stale or unmapped
  // window must never reach BuildXblHobs()/CreateFvList().
  if ((Scheduler->Version >> 16) != 1 ||
      Scheduler->Lock == NULL ||
      !IsHoujiXblAddress ((EFI_PHYSICAL_ADDRESS)(UINTN)Scheduler->Lock) ||
      Scheduler->Lock->InitLock == NULL ||
      !IsHoujiXblAddress ((EFI_PHYSICAL_ADDRESS)(UINTN)Scheduler->Lock->InitLock) ||
      Scheduler->Thread == NULL ||
      !IsHoujiXblAddress ((EFI_PHYSICAL_ADDRESS)(UINTN)Scheduler->Thread)) {
    return FALSE;
  }

  // Validate the DTB extension object using its stock version and first
  // interface pointer.
  if (*DtbVersion != HOUJI_XBL_DTB_EXTENSION_VERSION ||
      *DtbFirstInterface == 0 ||
      !IsHoujiXblAddress (*DtbFirstInterface)) {
    return FALSE;
  }

  *SchedulerInterfaceAddr = HOUJI_XBL_SCHEDULER_PROTOCOL_ADDR;
  *DtbExtensionAddr       = HOUJI_XBL_DTB_EXTENSION_ADDR;

  // State 9 means the known houji hand-off was validated and will be used.
  gXblProbeState = 9;
  return TRUE;
}


// Bring-up-only state for the framebuffer probe in PlatformPeim().
// 0 = no FD_Reserved region, 1 = region found, 2 = signature found,
// 3 = parser reached a candidate function, 4 = at least one GUID resolved,
// 5 = signature found in the legacy 0xA7000000 XBL residue window,
// 6 = direct Scheduler GUID reference found, 7 = direct DTB GUID reference
// found, 8 = both direct GUID references found.  States 6-8 are diagnostic
// only: they must not be used as protocol interface addresses.
volatile UINT32 gXblProbeState = 0;

VOID
ParseAdrpInstruction (
  IN  UINT32                Instruction,
  IN  UINT64                InstructionLocation,
  OUT EFI_PHYSICAL_ADDRESS *BaseAddress,
  OUT UINT32               *Register)
{
  // Extract IMMHI & IMMLO
  UINT32 ImmHi = (Instruction >> 5)  & 0x7FFFF;
  UINT32 ImmLo = (Instruction >> 29) & 0x3;

  // Create IMM21
  INT32 Imm21 = (INT32)((ImmHi << 2) | ImmLo);

  // Sign-extend the 21-bit page offset before converting it to a physical
  // address.  Keeping this value signed is required for ADRP targets below
  // the instruction page.
  if (Imm21 & 0x100000) {
    Imm21 |= (INT32)0xFFE00000;
  }

  // Pass Values
  *BaseAddress = (EFI_PHYSICAL_ADDRESS)((INT64)(InstructionLocation & ~0xFFF) + ((INT64)Imm21 << 12));
  *Register    = Instruction & 0x1F;
}

VOID
ParseAddInstruction (
  IN  UINT32  Instruction,
  OUT UINT32 *AddressOffset,
  OUT UINT32 *SourceRegister,
  OUT UINT32 *TargetRegister)
{
  // Pass Values
  *AddressOffset  = (Instruction >> 10) & 0xFFF;
  *SourceRegister = (Instruction >> 5)  & 0x1F;
  *TargetRegister = Instruction         & 0x1F;

  // ADD (immediate) encodes sh=1 as an additional 12-bit page shift.
  if (((Instruction >> 22) & 0x1) != 0) {
    *AddressOffset <<= 12;
  }
}

STATIC
VOID
ProbeGuidReferencesInWindow (
  IN EFI_PHYSICAL_ADDRESS WindowStart,
  IN EFI_PHYSICAL_ADDRESS WindowEnd
  )
{
  EFI_PHYSICAL_ADDRESS SchedulerGuidAddress = 0;
  EFI_PHYSICAL_ADDRESS DtbGuidAddress       = 0;

  // Locate the GUID objects in the live XBL residue window.  This is only a
  // diagnostic pass: the addresses found here are GUID data addresses, not
  // Scheduler/DTB protocol interface addresses.
  for (EFI_PHYSICAL_ADDRESS Address = WindowStart;
       Address + sizeof (EFI_GUID) <= WindowEnd;
       Address += sizeof (UINT32)) {
    if (CompareGuid ((EFI_GUID *)Address, &gEfiSchedulerInterfaceHobGuid) == 0) {
      SchedulerGuidAddress = Address;
    }
    if (CompareGuid ((EFI_GUID *)Address, &gEfiDtbExtensionHobGuid) == 0) {
      DtbGuidAddress = Address;
    }
  }

  if (SchedulerGuidAddress == 0 && DtbGuidAddress == 0) {
    return;
  }

  // Search the entire residue window for ADRP+ADD references to those GUID
  // objects.  The references are not necessarily in the small generic HOB
  // registration wrapper identified by A9017BFDD10083FF.
  BOOLEAN SchedulerReferenced = FALSE;
  BOOLEAN DtbReferenced       = FALSE;
  for (EFI_PHYSICAL_ADDRESS Current = WindowStart;
       Current + ARM64_TOTAL_INSTRUCTION_LENGTH (2) <= WindowEnd;
       Current += ARM64_INSTRUCTION_LENGTH) {
    UINT32 Adrp = ARM64_INSTRUCTION (Current);
    if ((Adrp & 0x9F000000) != 0x90000000) {
      continue;
    }

    EFI_PHYSICAL_ADDRESS BaseAddress;
    UINT32               Register;
    ParseAdrpInstruction (Adrp, Current, &BaseAddress, &Register);

    for (UINT32 Next = 1; Next <= 12; Next++) {
      UINT32 Add = ARM64_INSTRUCTION (Current + ARM64_TOTAL_INSTRUCTION_LENGTH (Next));
      if ((Add & 0xFFC00000) != 0x91000000 ||
          ((Add >> 5) & 0x1F) != Register) {
        continue;
      }

      UINT32 Shift = ((Add >> 22) & 0x1) != 0 ? 12 : 0;
      EFI_PHYSICAL_ADDRESS Address = BaseAddress +
        (((Add >> 10) & 0xFFF) << Shift);
      if (Address == SchedulerGuidAddress) {
        SchedulerReferenced = TRUE;
      }
      if (Address == DtbGuidAddress) {
        DtbReferenced = TRUE;
      }
    }
  }

  if (SchedulerReferenced && DtbReferenced) {
    gXblProbeState = 8;
  } else if (SchedulerReferenced) {
    gXblProbeState = 6;
  } else if (DtbReferenced) {
    gXblProbeState = 7;
  }
}

EFI_PHYSICAL_ADDRESS
ParseHobFunction (
  IN EFI_PHYSICAL_ADDRESS  FunctionStart,
  IN EFI_GUID             *ProtocolGuid)
{
  EFI_PHYSICAL_ADDRESS ProtocolAddress  = 0;
  UINT64               AdrpRegValue[32] = {0};
  BOOLEAN              GuidMatched      = FALSE;

  // Walk only a bounded basic block. XBL functions on newer SoCs may not
  // have the exact prologue used by older platforms, and an unconditional
  // scan until RET could otherwise run into unrelated memory.
  for (UINT32 InstructionIndex = 0;
       InstructionIndex < 96;
       InstructionIndex++) {
    EFI_PHYSICAL_ADDRESS Current = FunctionStart + ARM64_TOTAL_INSTRUCTION_LENGTH (InstructionIndex);
    // Get Current Instruction
    UINT32 Instruction = ARM64_INSTRUCTION (Current);

    // Check for Return Instruction
    if (Instruction == 0xD65F03C0) {
      break;
    }

    // Check for ADRP Instruction
    if ((Instruction & 0x9F000000) == 0x90000000) {
      EFI_PHYSICAL_ADDRESS BaseAddress;
      UINT32               Register;

      // Parse ADRP Instruction
      ParseAdrpInstruction (Instruction, Current, &BaseAddress, &Register);

      // Save ADRP Value
      AdrpRegValue[Register] = BaseAddress;
    }

    // Check for ADD Instruction
    if ((Instruction & 0xFFC00000) == 0x91000000) {
      UINT32 AddressOffset;
      UINT32 SourceRegister;
      UINT32 TargetRegister;

      // Parse ADD Instruction
      ParseAddInstruction (Instruction, &AddressOffset, &SourceRegister, &TargetRegister);

      // The ADD instruction uses SourceRegister as its base (Xn), while
      // TargetRegister is the destination (Xd).  The old code indexed the
      // ADRP table with TargetRegister, which only worked when Xd == Xn.
      if (AdrpRegValue[SourceRegister] == 0) {
        continue;
      }

      // Resolve the address without destroying the ADRP value.  Keeping the
      // source register intact also allows a later ADD using the same ADRP.
      EFI_PHYSICAL_ADDRESS Address = AdrpRegValue[SourceRegister] + AddressOffset;
      AdrpRegValue[TargetRegister] = Address;

      // A GUID object must be naturally addressable.  The previous broad
      // scan could accidentally match bytes at an unaligned address and then
      // pass that value as a protocol interface pointer, causing a synchronous
      // exception later in CreateFvList().
      if ((Address & (sizeof (UINT32) - 1)) != 0) {
        continue;
      }

      // CompareGuid() returns zero when the two GUIDs are equal.
      if (CompareGuid ((EFI_GUID *)Address, ProtocolGuid) == 0) {
        // The ADRP+ADD result identifies the GUID object, not the protocol
        // interface.  The old implementation returned this data address as
        // SchedulerInterfaceAddr/DtbExtensionAddr; BuildXblHobs() then
        // dereferenced GUID bytes as an EFI_KERNEL_PROTOCOL and faulted at
        // 0xA2D02DE4.  Keep this path diagnostic-only until the XBL query
        // routine is decoded to recover the actual value.
        if (gXblProbeState < 4) {
          gXblProbeState = 4;
        }
      }
    }
  }

  // Return Protocol Address
  return GuidMatched == TRUE ? ProtocolAddress : 0;
}

VOID
GetXblHobAddresses (
  OUT EFI_PHYSICAL_ADDRESS *SchedulerInterfaceAddr,
  OUT EFI_PHYSICAL_ADDRESS *DtbExtensionAddr)
{
  EFI_MEMORY_REGION_DESCRIPTOR ReservedFd = {0};

  // Use the decoded houji XBL hand-off first. This is the same data the stock
  // XBL would place in its Scheduler/DTB extension HOBs, validated before use.
  if (TryKnownHoujiXblHandoff (SchedulerInterfaceAddr, DtbExtensionAddr)) {
    return;
  }

  // Locate Reserved FD Region
  LocateMemoryRegionByName ("FD Reserved", &ReservedFd);
  LocateMemoryRegionByName ("FD_Reserved", &ReservedFd);

  // Verify Reserved FD Region
  if (ReservedFd.Address == 0 && ReservedFd.Length == 0) {
    gXblProbeState = 0;
    return;
  }
  gXblProbeState = 1;

  // Scan the platform-declared residue window first. On houji the working
  // UEFI window was relocated to 0xA2C00000, but XBL may still leave its HOB
  // registration code at the legacy 0xA7000000 location. Keep the fallback
  // explicit so a relocated FD does not hide the original XBL hand-off area.
  EFI_PHYSICAL_ADDRESS ScanStart = ReservedFd.Address;
  EFI_PHYSICAL_ADDRESS ScanEnd   = ReservedFd.Address + ReservedFd.Length;

  for (UINT32 Pass = 0; Pass < 2; Pass++) {
    if (Pass == 1) {
      ScanStart = 0xA7000000;
      ScanEnd   = ScanStart + 0x00100000;
      if (ScanStart == ReservedFd.Address) {
        break;
      }
    }

    for (EFI_PHYSICAL_ADDRESS Current = ScanStart; Current < ScanEnd; Current += ARM64_INSTRUCTION_LENGTH) {
      // Check for Basic HOB Registration Function.
      if (*(UINT64 *)Current != 0xA9017BFDD10083FF) {
        continue;
      }

      gXblProbeState = (Pass == 1) ? 5 : 2;

      // Older code required the eighth instruction to be MOV W8,#0. That
      // check is not stable across SM8650 XBL builds: the same prologue
      // signature also appears in wrappers whose eighth instruction differs.
      // Treat the signature as a candidate and let ParseHobFunction decide
      // whether it contains one of the target GUID references.
      if (gXblProbeState < 3) {
        gXblProbeState = 3;
      }

      // Get Scheduler Protocol Address.
      if (*SchedulerInterfaceAddr == 0) {
        *SchedulerInterfaceAddr = ParseHobFunction (Current, &gEfiSchedulerInterfaceHobGuid);
      }

      // Get DTB Extension Protocol Address.
      if (*DtbExtensionAddr == 0) {
        *DtbExtensionAddr = ParseHobFunction (Current, &gEfiDtbExtensionHobGuid);
      }

      if (*SchedulerInterfaceAddr != 0 && *DtbExtensionAddr != 0) {
        return;
      }
    }

    // The signature function is only a small wrapper.  Perform a second,
    // diagnostic-only pass over the complete live residue window so we can
    // confirm where the target GUIDs are referenced in this XBL build.
    ProbeGuidReferencesInWindow (ScanStart, ScanEnd);
  }
}
