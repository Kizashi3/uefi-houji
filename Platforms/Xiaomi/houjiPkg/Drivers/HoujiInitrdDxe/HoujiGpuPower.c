/** @file
  Minimal UEFI power-only handoff for the houji Adreno 750.

  AOP ACD, CX GDSC, GPUCC branch/rate setup and the HUB clock are prepared
  here. CM3 remains held in reset; no SMMU, TCM, firmware, HFI or GPU command
  is touched. XNU performs those later from its own mappings.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/IoLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/EFIClock.h>

#define GPP_FIRMWARE_TYPES 1
#include "GpuPowerPolicy.h"
#include "GpuQmpTransport.h"

#define GPU_LOG(...) DEBUG ((DEBUG_ERROR, __VA_ARGS__))

STATIC EFI_CLOCK_PROTOCOL  *mClock;
STATIC UINTN               mIds[GPP_RESOURCE_COUNT];
STATIC BOOLEAN             mAttempted;
STATIC BOOLEAN             mQmpTouched;
STATIC BOOLEAN             mQmpUncertain;
STATIC UINT64              mCounterFrequency;
STATIC struct qpt_state    mQmp;
STATIC CONST VOID          *mQmpLease;

STATIC EFI_GUID mGlinkGuid = {
  0x3bfcf64d, 0x00cd, 0x41cb,
  { 0xbe, 0xa5, 0xa7, 0x6c, 0x3a, 0x24, 0x3d, 0xed }
};

STATIC
EFI_STATUS
MapMmio (
  IN UINT64 Base,
  IN UINT64 Length
  )
{
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR Desc;
  EFI_STATUS                    Status;

  Status = gDS->GetMemorySpaceDescriptor (Base, &Desc);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if ((Base < Desc.BaseAddress) || (Length > Desc.Length) ||
      (Base - Desc.BaseAddress > Desc.Length - Length)) {
    return EFI_UNSUPPORTED;
  }
  if (Desc.GcdMemoryType == EfiGcdMemoryTypeNonExistent) {
    Status = gDS->AddMemorySpace (EfiGcdMemoryTypeMemoryMappedIo, Base, Length, EFI_MEMORY_UC);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  } else if (Desc.GcdMemoryType != EfiGcdMemoryTypeMemoryMappedIo) {
    return EFI_ACCESS_DENIED;
  }
  return gDS->SetMemorySpaceAttributes (Base, Length, EFI_MEMORY_UC);
}

STATIC
VOID
CallBegin (
  IN CONST CHAR8 *Operation,
  IN UINTN       Resource,
  IN UINT32      Requested
  )
{
  GPU_LOG (
    "HOUJI GPU POWER: native begin op=%a resource=%u name=%a requested=%u provider_wait=not-preemptible\n",
    Operation, (UINT32)Resource, gpp_resource_name ((unsigned)Resource), Requested
    );
}

STATIC
VOID
CallEnd (
  IN CONST CHAR8 *Operation,
  IN UINTN       Resource,
  IN EFI_STATUS  Status,
  IN UINT32      Actual
  )
{
  GPU_LOG (
    "HOUJI GPU POWER: native end op=%a resource=%u status=%lx actual=%u\n",
    Operation, (UINT32)Resource, (UINT64)Status, Actual
    );
}

STATIC
GPP_U64
Resolve (
  IN VOID *Cookie
  )
{
  EFI_STATUS Status;
  UINTN      Index;
  UINTN      Other;
  BOOLEAN    Enabled;
  BOOLEAN    On;
  CONST UINT64 Maps[][2] = {
    { 0x171000, 0x1000 },
    { 0x3d90000, 0xa000 },
    { 0x3d7e000, 0x1000 },
    { QPT_MSGRAM_PA, 0x1000 },
    { 0x406000, 0x1000 }
  };

  (VOID)Cookie;
  Status = gBS->LocateProtocol (&gEfiClockProtocolGuid, NULL, (VOID **)&mClock);
  GPU_LOG ("HOUJI GPU POWER: ClockDxe locate status=%lx\n", (UINT64)Status);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if ((mClock == NULL) || (mClock->Version != 0x1000a) ||
      (mClock->GetClockID == NULL) || (mClock->GetClockPowerDomainID == NULL) ||
      (mClock->EnableClockPowerDomain == NULL) || (mClock->EnableClock == NULL) ||
      (mClock->SetClockFreqHz == NULL) || (mClock->GetClockFreqHz == NULL) ||
      (mClock->IsClockEnabled == NULL) || (mClock->IsClockOn == NULL)) {
    return EFI_UNSUPPORTED;
  }
  GPU_LOG ("HOUJI GPU POWER: ClockDxe ABI=%lx\n", mClock->Version);

  for (Index = 0; Index < GPP_ACD; Index++) {
    CallBegin ("resolve", Index, 0);
    Status = (Index == GPP_CX) ?
      mClock->GetClockPowerDomainID (mClock, gpp_resource_name ((unsigned)Index), &mIds[Index]) :
      mClock->GetClockID (mClock, gpp_resource_name ((unsigned)Index), &mIds[Index]);
    CallEnd ("resolve", Index, Status, (UINT32)mIds[Index]);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    if ((mIds[Index] > MAX_UINT32) ||
        ((mIds[Index] & 0xffff0000u) != (Index == GPP_CX ? 0x20000u : 0x10000u))) {
      return EFI_COMPROMISED_DATA;
    }
    for (Other = 0; Other < Index; Other++) {
      if ((mIds[Index] == mIds[Other]) &&
          !((Index == GPP_GMU_CLK && Other == GPP_GMU_RATE) ||
            (Index == GPP_HUB_CLK && Other == GPP_HUB_RATE))) {
        return EFI_COMPROMISED_DATA;
      }
    }
  }
  if ((mIds[GPP_GMU_RATE] != mIds[GPP_GMU_CLK]) ||
      (mIds[GPP_HUB_RATE] != mIds[GPP_HUB_CLK])) {
    return EFI_COMPROMISED_DATA;
  }

  for (Index = 0; Index < ARRAY_SIZE (Maps); Index++) {
    Status = MapMmio (Maps[Index][0], Maps[Index][1]);
    GPU_LOG ("HOUJI GPU POWER: map base=%lx bytes=%lx status=%lx\n",
             Maps[Index][0], Maps[Index][1], (UINT64)Status);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  Enabled = FALSE;
  On = FALSE;
  CallBegin ("is-enabled", GPP_CFG, 0);
  Status = mClock->IsClockEnabled (mClock, mIds[GPP_CFG], &Enabled);
  CallEnd ("is-enabled", GPP_CFG, Status, Enabled);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  CallBegin ("is-on", GPP_CFG, 0);
  Status = mClock->IsClockOn (mClock, mIds[GPP_CFG], &On);
  CallEnd ("is-on", GPP_CFG, Status, On);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  __asm__ volatile ("mrs %0,cntfrq_el0" : "=r" (mCounterFrequency));
  if ((mCounterFrequency == 0) || (mCounterFrequency > 1000000000ULL)) {
    return EFI_UNSUPPORTED;
  }
  return EFI_SUCCESS;
}

STATIC
GPP_U64
Resource (
  IN VOID     *Cookie,
  IN unsigned Id,
  IN unsigned Operation,
  IN UINT32   Requested,
  OUT UINT32  *Actual
  )
{
  EFI_STATUS Status;
  BOOLEAN    Enabled;
  BOOLEAN    On;
  UINT32     Previous;

  (VOID)Cookie;
  if ((Id >= GPP_ACD) || (Actual == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  *Actual = 0;
  if (Operation == GPP_ENABLE) {
    if (Id == GPP_CX) {
      CallBegin ("enable-domain", Id, Requested);
      Status = mClock->EnableClockPowerDomain (mClock, mIds[Id]);
      CallEnd ("enable-domain", Id, Status, 0);
      return Status;
    }
    if ((Id == GPP_GMU_RATE) || (Id == GPP_HUB_RATE)) {
      return EFI_INVALID_PARAMETER;
    }
    Enabled = FALSE;
    On = FALSE;
    CallBegin ("is-enabled", Id, 0);
    Status = mClock->IsClockEnabled (mClock, mIds[Id], &Enabled);
    CallEnd ("is-enabled", Id, Status, Enabled);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    CallBegin ("is-on", Id, 0);
    Status = mClock->IsClockOn (mClock, mIds[Id], &On);
    CallEnd ("is-on", Id, Status, On);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    if (Enabled) {
      GPU_LOG ("HOUJI GPU POWER: inherited enabled resource=%u on=%u; retaining native state\n", Id, On);
      return EFI_SUCCESS;
    }
    CallBegin ("enable-clock", Id, Requested);
    Status = mClock->EnableClock (mClock, mIds[Id]);
    CallEnd ("enable-clock", Id, Status, 0);
    return Status;
  }
  if ((Id != GPP_GMU_RATE) && (Id != GPP_HUB_RATE)) {
    return EFI_INVALID_PARAMETER;
  }
  if (Operation == GPP_SET_RATE) {
    Previous = 0;
    CallBegin ("get-previous-configured-hz", Id, 0);
    Status = mClock->GetClockFreqHz (mClock, mIds[Id], &Previous);
    CallEnd ("get-previous-configured-hz", Id, Status, Previous);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    CallBegin ("set-configured-hz-exact", Id, Requested);
    Status = mClock->SetClockFreqHz (mClock, mIds[Id], Requested, EFI_CLOCK_FREQUENCY_HZ_EXACT, Actual);
    CallEnd ("set-configured-hz-exact", Id, Status, *Actual);
    return Status;
  }
  if (Operation == GPP_GET_RATE) {
    CallBegin ("get-configured-hz", Id, 0);
    Status = mClock->GetClockFreqHz (mClock, mIds[Id], Actual);
    CallEnd ("get-configured-hz", Id, Status, *Actual);
    return Status;
  }
  return EFI_INVALID_PARAMETER;
}

STATIC
GPP_U64
Read (
  IN VOID    *Cookie,
  IN unsigned Reg,
  OUT UINT32 *Value
  )
{
  UINT64 Address;

  (VOID)Cookie;
  Address = gpp_register_address (Reg);
  if ((Address == 0) || (Value == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  *Value = MmioRead32 ((UINTN)Address);
  __asm__ volatile ("dsb sy" ::: "memory");
  return EFI_SUCCESS;
}

STATIC
GPP_U64
Delay (
  IN VOID    *Cookie,
  IN unsigned Microseconds
  )
{
  (VOID)Cookie;
  return gBS->Stall (Microseconds);
}

STATIC
UINT32
QmpRead (
  IN VOID   *Cookie,
  IN UINT32 Offset
  )
{
  (VOID)Cookie;
  if ((Offset & 3) || (Offset > QPT_MSGRAM_BYTES - 4)) {
    return MAX_UINT32;
  }
  return MmioRead32 (QPT_MSGRAM_PA + Offset);
}

STATIC
VOID
QmpWrite (
  IN VOID   *Cookie,
  IN UINT32 Offset,
  IN UINT32 Value
  )
{
  (VOID)Cookie;
  if (!(Offset & 3) && (Offset <= QPT_MSGRAM_BYTES - 4)) {
    MmioWrite32 (QPT_MSGRAM_PA + Offset, Value);
  }
}

STATIC
VOID
QmpBarrier (
  IN VOID *Cookie
  )
{
  (VOID)Cookie;
  __asm__ volatile ("dsb sy" ::: "memory");
}

STATIC
VOID
QmpKick (
  IN VOID *Cookie
  )
{
  (VOID)Cookie;
  MmioWrite32 (QPT_DOORBELL_PA, QPT_DOORBELL_VALUE);
}

STATIC
UINT64
QmpNow (
  IN VOID *Cookie
  )
{
  UINT64 Ticks;

  (VOID)Cookie;
  __asm__ volatile ("mrs %0,cntpct_el0" : "=r" (Ticks));
  return (Ticks / mCounterFrequency) * 1000000ULL +
         ((Ticks % mCounterFrequency) * 1000000ULL) / mCounterFrequency;
}

STATIC
VOID
QmpDelay (
  IN VOID    *Cookie,
  IN unsigned Microseconds
  )
{
  (VOID)Cookie;
  (VOID)gBS->Stall (Microseconds);
}

STATIC
int
QmpClaim (
  IN VOID       *Cookie,
  IN CONST VOID *Owner
  )
{
  (VOID)Cookie;
  if (mQmpLease != NULL) {
    return 0;
  }
  mQmpLease = Owner;
  return 1;
}

STATIC
int
QmpOwns (
  IN VOID       *Cookie,
  IN CONST VOID *Owner
  )
{
  (VOID)Cookie;
  return mQmpLease == Owner;
}

STATIC
VOID
QmpRelease (
  IN VOID       *Cookie,
  IN CONST VOID *Owner
  )
{
  (VOID)Cookie;
  if (mQmpLease == Owner) {
    mQmpLease = NULL;
  }
}

STATIC
GPP_U64
Acd (
  IN VOID *Cookie
  )
{
  EFI_STATUS Status;
  EFI_TPL    OldTpl;
  VOID       *NativeProvider;
  unsigned   Error;
  STATIC CONST UINT32 Message[8] = {
    0x616c637bu, 0x203a7373u, 0x2c757067u, 0x73657220u,
    0x6361203au, 0x76202c64u, 0x203a6c61u, 0x00007d30u
  };
  CONST struct qpt_io Io = {
    NULL, QPT_MSGRAM_BYTES, QmpRead, QmpWrite, QmpBarrier, QmpKick,
    QmpNow, QmpDelay, QmpClaim, QmpOwns, QmpRelease
  };

  (VOID)Cookie;
  NativeProvider = NULL;
  Status = gBS->LocateProtocol (&mGlinkGuid, NULL, &NativeProvider);
  GPU_LOG ("HOUJI GPU POWER: AOP provider query status=%lx present=%u\n",
           (UINT64)Status, NativeProvider != NULL);
  if (Status != EFI_NOT_FOUND) {
    mQmpUncertain = TRUE;
    return EFI_ERROR (Status) ? Status : EFI_ACCESS_DENIED;
  }

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  Status = gBS->LocateProtocol (&mGlinkGuid, NULL, &NativeProvider);
  if (Status != EFI_NOT_FOUND) {
    mQmpUncertain = TRUE;
    gBS->RestoreTPL (OldTpl);
    return EFI_ERROR (Status) ? Status : EFI_ACCESS_DENIED;
  }

  mQmpTouched = TRUE;
  Error = qpt_open (&Io, &mQmp);
  GPU_LOG ("HOUJI GPU POWER: AOP open code=%u phase=%u leased=%u owned=%u\n",
           Error, mQmp.phase, mQmp.leased, mQmp.owned);
  if (!Error) {
    Error = qpt_send (&Io, &mQmp, Message, sizeof (Message));
    GPU_LOG ("HOUJI GPU POWER: AOP acd=0 send code=%u phase=%u pending=%u publication=%u elapsed_us=%Lu\n",
             Error, mQmp.phase, mQmp.pending, mQmp.publication_verified, mQmp.wait_elapsed_us);
  }
  if (!Error) {
    Error = qpt_close (&Io, &mQmp);
    GPU_LOG ("HOUJI GPU POWER: AOP close code=%u phase=%u leased=%u owned=%u pending=%u\n",
             Error, mQmp.phase, mQmp.leased, mQmp.owned, mQmp.pending);
  }
  if (Error) {
    mQmpUncertain = TRUE;
  }
  gBS->RestoreTPL (OldTpl);
  if (Error) {
    GPU_LOG ("HOUJI GPU POWER: AOP failed code=%u phase=%u last_offset=%x last_value=%x retain=%u; CX blocked\n",
             Error, mQmp.phase, mQmp.last_offset, mQmp.last_value, mQmpUncertain);
    return (Error == QPT_TIMEOUT) ? EFI_TIMEOUT :
           (Error == QPT_BUSY) ? EFI_ACCESS_DENIED : EFI_DEVICE_ERROR;
  }
  GPU_LOG ("HOUJI GPU POWER: AOP acd=0 consumed and channel closed\n");
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
PrepareHub (
  VOID
  )
{
  EFI_STATUS Status;
  UINT32     BeforeHz;
  UINT32     Actual;
  UINT32     Readback;
  BOOLEAN    Enabled;
  BOOLEAN    On;

  BeforeHz = 0;
  Actual = 0;
  Readback = 0;
  Enabled = FALSE;
  On = FALSE;
  Status = mClock->GetClockFreqHz (mClock, mIds[GPP_HUB_RATE], &BeforeHz);
  GPU_LOG ("HOUJI GPU HUB: before configured=%u status=%r\n", BeforeHz, Status);
  if (Status == EFI_NOT_STARTED) {
    CallBegin ("set-cold-HUB-hz-exact", GPP_HUB_RATE, 200000000);
    Status = mClock->SetClockFreqHz (mClock, mIds[GPP_HUB_RATE], 200000000,
                                     EFI_CLOCK_FREQUENCY_HZ_EXACT, &Actual);
    CallEnd ("set-cold-HUB-hz-exact", GPP_HUB_RATE, Status, Actual);
    if (EFI_ERROR (Status) || (Actual != 200000000)) {
      return EFI_DEVICE_ERROR;
    }
  } else if (EFI_ERROR (Status) || (BeforeHz != 200000000)) {
    return EFI_DEVICE_ERROR;
  }

  Status = mClock->GetClockFreqHz (mClock, mIds[GPP_HUB_RATE], &Readback);
  if (EFI_ERROR (Status) || (Readback != 200000000)) {
    GPU_LOG ("HOUJI GPU HUB: readback failed status=%r hz=%u\n", Status, Readback);
    return EFI_DEVICE_ERROR;
  }
  Status = mClock->IsClockEnabled (mClock, mIds[GPP_HUB_CLK], &Enabled);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (!Enabled) {
    CallBegin ("enable-cold-HUB", GPP_HUB_CLK, 1);
    Status = mClock->EnableClock (mClock, mIds[GPP_HUB_CLK]);
    CallEnd ("enable-cold-HUB", GPP_HUB_CLK, Status, 0);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }
  Status = mClock->IsClockOn (mClock, mIds[GPP_HUB_CLK], &On);
  if (EFI_ERROR (Status) || !On) {
    GPU_LOG ("HOUJI GPU HUB: on check status=%r on=%u\n", Status, On);
    return EFI_DEVICE_ERROR;
  }
  GPU_LOG ("HOUJI GPU HUB: configured=%u enabled=%u on=%u CBCR=%08x CM3=%08x GMU_RCG=%08x\n",
           Readback, Enabled, On, MmioRead32 (0x3d993e8),
           MmioRead32 (0x3d7e000), MmioRead32 (0x3d9913c));
  if (MmioRead32 (0x3d7e000) != 1) {
    return EFI_DEVICE_ERROR;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
HoujiGpuPowerPrepare (
  VOID
  )
{
  struct gpp_report Report;
  struct gpp_io     Io;
  unsigned          Code;
  EFI_STATUS        Status;

  if (mAttempted) {
    return EFI_ALREADY_STARTED;
  }
  mAttempted = TRUE;
  gpp_report_init (&Report);
  Io.cookie = NULL;
  Io.resolve = Resolve;
  Io.acd = Acd;
  Io.resource = Resource;
  Io.read = Read;
  Io.delay = Delay;

  GPU_LOG ("HOUJI GPU POWER: power-only handoff begin; CM3 remains reset\n");
  Code = gpp_prepare (&Io, &Report);
  GPU_LOG ("HOUJI GPU POWER: policy code=%u phase=%u op=%u resource=%u attempted=%x confirmed=%x flags=%x\n",
           Code, Report.phase, Report.operation, Report.resource,
           Report.attempted, Report.confirmed, Report.flags);
  if (Code == GPP_OK) {
    GPU_LOG ("HOUJI GPU POWER: policy completed; no reset release was requested\n");
    return EFI_SUCCESS;
  }
  if ((Code != GPP_ERR_INITIAL) || (Report.phase != GPP_PHASE_CLOCKS) ||
      (Report.resource != GPP_GMU_CLK) ||
      ((Report.confirmed & ((1u << GPP_CX) | (1u << GPP_ACD))) !=
       ((1u << GPP_CX) | (1u << GPP_ACD))) ||
      ((Report.flags & GPP_ACD_CONSUMED) == 0) ||
      ((Report.values[GPP_REG_CX] & 1u) != 0) ||
      ((Report.values[GPP_REG_CX_HW] & 0x80000000u) == 0) ||
      ((Report.values[GPP_REG_GMU] & 1u) == 0) ||
      (MmioRead32 (0x3d7e000) != 1)) {
    GPU_LOG ("HOUJI GPU POWER: power-only state not qualified; XNU will continue with the old path\n");
    return EFI_DEVICE_ERROR;
  }
  Status = PrepareHub ();
  GPU_LOG ("HOUJI GPU POWER: HUB preparation status=%r\n", Status);
  return Status;
}
