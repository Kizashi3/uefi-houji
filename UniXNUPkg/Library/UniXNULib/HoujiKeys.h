/** Experimental Xiaomi 14 button reader.
 * Wiring: captured houji Android FDT. Arbiter layout: Linux spmi-pmic-arb.c.
 * Only SPMI EXT_READL commands through v7 observer channels are issued.
 * No PMIC configuration, interrupt registration, or RW-channel access.
 */
#include <Library/IoLib.h>

#define HK_CORE 0x0C400000U
#define HK_CNFG 0x0C42D000U
#define HK_OBSERVER 0x0C440000U

STATIC EFI_GUID mHkPmicGpio = {0x4bc5c6d7,0x4ca4,0x8835,{0xd1,0xbc,0xd2,0x9c,0xc2,0x02,0x5d,0x4a}};
STATIC EFI_GUID mHkPmicPon = {0x9ba45b66,0xefa4,0x441c,{0xa3,0xe4,0xed,0x22,0x24,0x78,0x6b,0xe2}};
STATIC EFI_GUID mHkTlmm = {0xad9aec18,0x7bf0,0x4809,{0x9e,0x96,0x30,0x12,0x30,0x9f,0x3d,0xf7}};
STATIC BOOLEAN mHkEnabled;
STATIC BOOLEAN mHkArmed;
STATIC BOOLEAN mHkProbeOnly;
STATIC UINT32 mHkVersion;
STATIC UINT32 mHkCount;
STATIC INTN mHkPonApid = -1;
STATIC INTN mHkGpioApid = -1;
STATIC EFI_STATUS mHkStatus = EFI_NOT_STARTED;
STATIC UINT8 mHkPon;
STATIC UINT8 mHkGpio;
STATIC UINT8 mHkStable;
STATIC UINT8 mHkCandidate;
STATIC UINTN mHkDebounce;
STATIC UINTN mHkFailures;
STATIC UINTN mHkEvents;
STATIC BOOLEAN mHkPmicGpioPresent;
STATIC BOOLEAN mHkPmicPonPresent;
STATIC BOOLEAN mHkTlmmPresent;

STATIC BOOLEAN HkHasProtocol (EFI_GUID *Guid)
{
  VOID *Interface = NULL;
  return !EFI_ERROR (gBS->LocateProtocol (Guid, NULL, &Interface)) && Interface != NULL;
}

STATIC UINTN HkInputCount (EFI_GUID *Guid)
{
  EFI_HANDLE *Handles;
  UINTN Count = 0;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, Guid, NULL, &Count, &Handles))) {
    FreePool (Handles);
  }
  return Count;
}

STATIC INTN HkFindApid (UINT16 Ppid)
{
  UINT32 I, Mapping, Owner;
  INTN Found = -1;
  for (I = 0; I < mHkCount; I++) {
    Mapping = MmioRead32 (HK_CORE + 0x2000 + I * 4);
    if ((Mapping != 0) && (((Mapping >> 8) & 0xfff) == Ppid)) {
      Owner = MmioRead32 (HK_CNFG + I * 4) & 7;
      if ((Found < 0) || (Owner == 0)) {
        Found = (INTN)I;
      }
    }
  }
  return Found;
}

STATIC EFI_STATUS HkReadByte (INTN Apid, UINT8 Offset, UINT8 *Value)
{
  UINTN Base;
  UINT32 Status, I;
  if ((Apid < 0) || ((UINTN)Apid >= mHkCount)) {
    return EFI_NOT_FOUND;
  }
  // HLOS EE=0, observer stride=0x20, EXT_READL opcode=1, byte count minus 1=0.
  Base = HK_OBSERVER + (UINTN)Apid * 0x20;
  MmioWrite32 (Base, (1U << 27) | ((UINT32)Offset << 4));
  for (I = 0; I < 1000; I++) {
    Status = MmioRead32 (Base + 8);
    if ((Status & 1) != 0) {
      if ((Status & 4) != 0) { return EFI_ACCESS_DENIED; }
      if ((Status & 0x0a) != 0) { return EFI_DEVICE_ERROR; }
      *Value = (UINT8)MmioRead32 (Base + 0x18);
      return EFI_SUCCESS;
    }
    gBS->Stall (1);
  }
  return EFI_TIMEOUT;
}

STATIC VOID HkInit (UNIXNU_CONFIG *Config)
{
  mHkEnabled = FALSE;
  mHkProbeOnly = StrnCmp (Config->Title, L"houji keys-probe v1", 18) == 0;
  mHkPmicGpioPresent = HkHasProtocol (&mHkPmicGpio);
  mHkPmicPonPresent = HkHasProtocol (&mHkPmicPon);
  mHkTlmmPresent = HkHasProtocol (&mHkTlmm);
  if (mHkProbeOnly || (StrnCmp (Config->Title, L"houji keys-observer v1", 21) != 0)) {
    return;
  }
  // The title explicitly opts in. TLMM is an additional platform gate; this
  // prevents the phone MMIO path from executing in generic AAVMF/QEMU.
  if (!mHkTlmmPresent) { mHkStatus = EFI_UNSUPPORTED; return; }
  mHkVersion = MmioRead32 (HK_CORE);
  if ((mHkVersion < 0x70000000) || (mHkVersion >= 0x80000000)) {
    mHkStatus = EFI_UNSUPPORTED; return;
  }
  mHkCount = MmioRead32 (HK_CORE + 4) & 0x7ff;
  if ((mHkCount == 0) || (mHkCount > 1024)) {
    mHkStatus = EFI_COMPROMISED_DATA; return;
  }
  mHkPonApid = HkFindApid (0x013);
  mHkGpioApid = HkFindApid (0x18d);
  if ((mHkPonApid < 0) || (mHkGpioApid < 0)) {
    mHkStatus = EFI_NOT_FOUND; return;
  }
  mHkStatus = HkReadByte (mHkPonApid, 0x10, &mHkPon);
  if (!EFI_ERROR (mHkStatus)) {
    mHkStatus = HkReadByte (mHkGpioApid, 0x10, &mHkGpio);
  }
  mHkEnabled = !EFI_ERROR (mHkStatus);
  mHkArmed = FALSE; mHkCandidate = 0xff; mHkStable = 0;
  mHkDebounce = 0; mHkFailures = 0;
  UniXNULog ("[HOUJI KEYS] v1 version=%08x count=%u pon=%d gpio=%d status=%r",
    mHkVersion, mHkCount, (INT32)mHkPonApid, (INT32)mHkGpioApid, mHkStatus);
}

STATIC EFI_STATUS HkReadKey (EFI_INPUT_KEY *Key)
{
  UINT8 State, Rising;
  if (!mHkEnabled) { return EFI_NOT_READY; }
  mHkStatus = HkReadByte (mHkPonApid, 0x10, &mHkPon);
  if (!EFI_ERROR (mHkStatus)) {
    mHkStatus = HkReadByte (mHkGpioApid, 0x10, &mHkGpio);
  }
  if (EFI_ERROR (mHkStatus)) {
    if (++mHkFailures >= 3) { mHkEnabled = FALSE; }
    return EFI_NOT_READY;
  }
  mHkFailures = 0;
  State = ((mHkGpio & 1) == 0 ? 1 : 0) |
          ((mHkPon & 0x40) != 0 ? 2 : 0) |
          ((mHkPon & 0x80) != 0 ? 4 : 0);
  if (State != mHkCandidate) { mHkCandidate = State; mHkDebounce = 1; return EFI_NOT_READY; }
  if (mHkDebounce < 2) { mHkDebounce++; }
  if (mHkDebounce < 2) { return EFI_NOT_READY; }
  Rising = State & (UINT8)~mHkStable; mHkStable = State;
  // Release all keys after entering the menu before accepting input.
  if (!mHkArmed) { if (State == 0) { mHkArmed = TRUE; } return EFI_NOT_READY; }
  ZeroMem (Key, sizeof (*Key));
  // Ignore chords, including boot/reboot combinations. No held-key repeat.
  if (State == 1 && (Rising & 1) != 0) { Key->ScanCode = SCAN_UP; }
  else if (State == 2 && (Rising & 2) != 0) { Key->ScanCode = SCAN_DOWN; }
  else if (State == 4 && (Rising & 4) != 0) { Key->UnicodeChar = CHAR_CARRIAGE_RETURN; }
  else { return EFI_NOT_READY; }
  mHkEvents++;
  return EFI_SUCCESS;
}

STATIC VOID HkDrawStatus (UNIXNU_UI *Ui)
{
  CHAR16 Line[160];
  UnicodeSPrint (Line, sizeof (Line),
    L"KEYS v1 GPIO:%s PON:%s TLMM:%s In:%u Ex:%u",
    mHkPmicGpioPresent ? L"Y" : L"N", mHkPmicPonPresent ? L"Y" : L"N",
    mHkTlmmPresent ? L"Y" : L"N",
    (UINT32)HkInputCount (&gEfiSimpleTextInProtocolGuid),
    (UINT32)HkInputCount (&gEfiSimpleTextInputExProtocolGuid));
  UniXNUUiDrawStatus (Ui, 0, Line);
  if (mHkProbeOnly) {
    UnicodeSPrint (Line, sizeof (Line), L"PROBE ONLY: no hardware register access");
  } else {
    UnicodeSPrint (Line, sizeof (Line), L"ARB:%08x APID P:%d G:%d %r",
      mHkVersion, (INT32)mHkPonApid, (INT32)mHkGpioApid, mHkStatus);
  }
  UniXNUUiDrawStatus (Ui, 1, Line);
  UnicodeSPrint (Line, sizeof (Line), L"PON:%02x GPIO:%02x armed:%u events:%u | Vol +/- select; Power confirm",
    (UINT32)mHkPon, (UINT32)mHkGpio, mHkArmed ? 1U : 0U, (UINT32)mHkEvents);
  UniXNUUiDrawStatus (Ui, 2, Line);
}
