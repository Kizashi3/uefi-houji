/** @file
  Menu loop with SimpleTextIn and SimpleTextInputEx support.

  Qualcomm ButtonsDxe may expose the phone buttons through the extended text
  input protocol without publishing a usable ConIn handle.  Poll both protocol
  variants so BDS' ConIn connection result does not decide whether the menu can
  receive volume and power keys.
**/

#include "Internal.h"
#include <Protocol/SimpleTextInEx.h>

#include "HoujiKeys.h"

#define TICK_MS 50

#ifndef SCAN_SUSPEND
#define SCAN_SUSPEND 0x0102
#endif

STATIC
BOOLEAN
IsUsableMenuKey (IN CONST EFI_INPUT_KEY *Key)
{
  return (Key != NULL) && ((Key->ScanCode != 0) || (Key->UnicodeChar != 0));
}

STATIC
EFI_STATUS
ReadSimpleTextInKey (OUT EFI_INPUT_KEY *Key)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN Count;
  UINTN Index;
  EFI_SIMPLE_TEXT_INPUT_PROTOCOL *Input;

  ZeroMem (Key, sizeof (*Key));
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleTextInProtocolGuid,
                                    NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  for (Index = 0; Index < Count; Index++) {
    Input = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index],
                                       &gEfiSimpleTextInProtocolGuid,
                                       (VOID **)&Input))) {
      continue;
    }
    ZeroMem (Key, sizeof (*Key));
    if ((Input != NULL) && !EFI_ERROR (Input->ReadKeyStroke (Input, Key)) &&
        IsUsableMenuKey (Key)) {
      FreePool (Handles);
      return EFI_SUCCESS;
    }
  }
  FreePool (Handles);
  return EFI_NOT_READY;
}

STATIC
EFI_STATUS
ReadSimpleTextInExKey (OUT EFI_INPUT_KEY *Key)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN Count;
  UINTN Index;
  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL *Input;
  EFI_KEY_DATA KeyData;

  Status = gBS->LocateHandleBuffer (ByProtocol,
                                    &gEfiSimpleTextInputExProtocolGuid,
                                    NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  for (Index = 0; Index < Count; Index++) {
    Input = NULL;
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index],
                                       &gEfiSimpleTextInputExProtocolGuid,
                                       (VOID **)&Input))) {
      continue;
    }
    ZeroMem (&KeyData, sizeof (KeyData));
    if ((Input != NULL) &&
        !EFI_ERROR (Input->ReadKeyStrokeEx (Input, &KeyData)) &&
        IsUsableMenuKey (&KeyData.Key)) {
      *Key = KeyData.Key;
      FreePool (Handles);
      return EFI_SUCCESS;
    }
  }
  FreePool (Handles);
  return EFI_NOT_READY;
}

STATIC
BOOLEAN
HasMenuInput (VOID)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN Count;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleTextInProtocolGuid,
                                    NULL, &Count, &Handles);
  if (!EFI_ERROR (Status)) {
    FreePool (Handles);
    return TRUE;
  }
  Status = gBS->LocateHandleBuffer (ByProtocol,
                                    &gEfiSimpleTextInputExProtocolGuid,
                                    NULL, &Count, &Handles);
  if (!EFI_ERROR (Status)) {
    FreePool (Handles);
    return TRUE;
  }
  return FALSE;
}

STATIC
EFI_STATUS
ReadMenuKey (OUT EFI_INPUT_KEY *Key)
{
  EFI_STATUS Status;

  Status = HkReadKey (Key);
  if (!EFI_ERROR (Status)) { return Status; }
  Status = ReadSimpleTextInKey (Key);
  if (!EFI_ERROR (Status)) {
    return Status;
  }
  Status = ReadSimpleTextInExKey (Key);
  return EFI_ERROR (Status) ? EFI_NOT_READY : Status;
}

STATIC
VOID
DrawCountdown (IN UNIXNU_UI *Ui, IN UNIXNU_CONFIG *Config,
               IN INTN RemainingMs, IN BOOLEAN HasInput)
{
  CHAR16 Line[128];
  if (RemainingMs >= 0) {
    UnicodeSPrint (Line, sizeof (Line), L"Booting %s in %u s",
                   Config->Entries[Config->DefaultIndex].Title,
                   (UINT32)((RemainingMs + 999) / 1000));
  } else {
    UnicodeSPrint (Line, sizeof (Line), L"Select an entry");
  }
  UniXNUUiDrawStatus (Ui, 0, Line);
}

UINTN
UniXNUMenuRun (IN UNIXNU_UI *Ui, IN UNIXNU_CONFIG *Config, IN BOOLEAN Countdown)
{
  EFI_STATUS Status;
  EFI_INPUT_KEY Key;
  UINTN Selected;
  UINTN Previous;
  UINTN Index;
  BOOLEAN HasInput;
  BOOLEAN UserActive;
  INTN RemainingMs;
  UINTN RotateMs;
  UINTN RotateAccum;
  INTN LastShownSecond;
  UINTN Count;
  UINTN DiagnosticTicks;
  BOOLEAN ShowKeys;

  mHkProbeOnly = StrnCmp (Config->Title, L"houji keys-probe v1", 18) == 0;
  ShowKeys = mHkProbeOnly || (StrnCmp (Config->Title, L"houji keys-observer v1", 21) == 0);
  DiagnosticTicks = 0;
  if (ShowKeys && (Ui->Notice[0] == L'\0')) {
    StrCpyS (Ui->Notice, ARRAY_SIZE (Ui->Notice), L"KEYS v1 diagnostic");
  }
  Count = Config->EntryCount;
  Selected = Config->DefaultIndex;
  HasInput = mHkEnabled || HasMenuInput ();
  UniXNULog ("[HOUJI MENU] input protocols present=%a", HasInput ? "yes" : "no");

  if (!Countdown) {
    RemainingMs = HasInput ? -1 : (INTN)Config->FallbackTimeout * 1000;
  } else if (Config->Timeout < 0) {
    RemainingMs = HasInput ? -1 : (INTN)Config->FallbackTimeout * 1000;
  } else {
    RemainingMs = Config->Timeout * 1000;
  }
  if (!HasInput && (Config->FallbackTimeout == 0) &&
      (!Countdown || (Config->Timeout < 0))) {
    RemainingMs = -1;
  }
  RotateMs = Config->RotateSeconds * 1000;

  UniXNUUiDrawFrame (Ui, Config);
  for (Index = 0; Index < Count; Index++) {
    UniXNUUiDrawEntry (Ui, Config, Index, Index == Selected);
  }
  UniXNUUiDrawStatus (Ui, 1, HasInput ?
    L"Up/Down: select    Enter: boot    1-9: boot entry    Esc: stop timer" :
    ((RemainingMs < 0) ? L"No input device: waiting for a boot entry" :
                          L"No input device: the default entry boots when the timer ends"));
  if (Ui->Notice[0] != L'\0') {
    UniXNUUiDrawStatus (Ui, 2, Ui->Notice);
  }
  UniXNULog ("[HOUJI MENU] shown entries=%u default=%u '%a' timeout=%dms input=%a rotate=%ums",
             (UINT32)Count, (UINT32)Config->DefaultIndex,
             (Config->Entries[Config->DefaultIndex].Id != NULL) ?
               Config->Entries[Config->DefaultIndex].Id : "?",
             (INT32)RemainingMs, HasInput ? "yes" : "no", (UINT32)RotateMs);
  if (ShowKeys) {
    UniXNUUiDrawStatus (Ui, 0, L"KEYS v1: checking protocol dependencies");
    UniXNUUiDrawStatus (Ui, 1, L"Initializing HLOS observer reader...");
    HkInit (Config);
    HkDrawStatus (Ui);
  }
  if (RemainingMs == 0) {
    return Config->DefaultIndex;
  }

  UserActive = FALSE;
  RotateAccum = 0;
  LastShownSecond = -2;
  for (;;) {
    INTN Second = (RemainingMs < 0) ? -1 : (RemainingMs + 999) / 1000;
    if (Second != LastShownSecond) {
      if (!ShowKeys) { DrawCountdown (Ui, Config, RemainingMs, HasInput); }
      LastShownSecond = Second;
    }
    Previous = Selected;
    Status = ReadMenuKey (&Key);
    if (ShowKeys && ((DiagnosticTicks++ % 10) == 0 || !EFI_ERROR (Status))) { HkDrawStatus (Ui); }
    if (!EFI_ERROR (Status)) {
      UniXNULog ("[HOUJI MENU] key scan=0x%04x unicode=0x%04x",
                 (UINT32)Key.ScanCode, (UINT32)Key.UnicodeChar);
      if (!UserActive) {
        UserActive = TRUE;
        RemainingMs = -1;
        Selected = Config->DefaultIndex;
      }
      if ((Key.ScanCode == SCAN_UP) || (Key.UnicodeChar == L'k')) {
        Selected = (Selected + Count - 1) % Count;
      } else if ((Key.ScanCode == SCAN_DOWN) || (Key.UnicodeChar == L'j')) {
        Selected = (Selected + 1) % Count;
      } else if (Key.ScanCode == SCAN_HOME) {
        Selected = 0;
      } else if (Key.ScanCode == SCAN_END) {
        Selected = Count - 1;
      } else if ((Key.UnicodeChar >= L'1') && (Key.UnicodeChar <= L'9') &&
                 ((UINTN)(Key.UnicodeChar - L'1') < Count)) {
        Selected = Key.UnicodeChar - L'1';
        UniXNULog ("[HOUJI MENU] numeric boot entry=%u", (UINT32)Selected);
        break;
      } else if ((Key.UnicodeChar == CHAR_CARRIAGE_RETURN) ||
                 (Key.UnicodeChar == CHAR_LINEFEED) || (Key.UnicodeChar == L' ') ||
                 (Key.ScanCode == SCAN_RIGHT) || (Key.ScanCode == SCAN_SUSPEND)) {
        UniXNULog ("[HOUJI MENU] confirm boot entry=%u", (UINT32)Selected);
        break;
      }
    }

    // A virtual console may report a successful read with an empty key.  The
    // countdown must still advance on every timer tick, independently of the
    // input protocol result.
    gBS->Stall (TICK_MS * 1000);
    if ((Status == EFI_NOT_READY) && !UserActive && (RemainingMs > 0)) {
      RemainingMs -= TICK_MS;
      if (RemainingMs <= 0) {
        UniXNULog ("[HOUJI MENU] timeout boot default=%u", (UINT32)Config->DefaultIndex);
        Selected = Config->DefaultIndex;
        break;
      }
    }
    if (!UserActive && (RotateMs > 0) && (Count > 1)) {
      RotateAccum += TICK_MS;
      if (RotateAccum >= RotateMs) {
        RotateAccum = 0;
        Selected = (Selected + 1) % Count;
      }
    }
    if (Selected != Previous) {
      UniXNUUiDrawEntry (Ui, Config, Previous, FALSE);
      UniXNUUiDrawEntry (Ui, Config, Selected, TRUE);
    }
  }
  return Selected;
}


BOOLEAN
UniXNUMenuConfirm (
  IN  UNIXNU_UI      *Ui,
  IN  UNIXNU_ENTRY   *Entry,
  OUT UINTN      *Choice
  )
{
  EFI_INPUT_KEY  Key;
  EFI_STATUS     Status;
  UINTN          Shown;
  UINTN          Items;
  CHAR16         Line[160];

  *Choice = 0;
  if (!mHkEnabled && !HasMenuInput ()) {
    UniXNULog ("menu: confirmation needs an input device, cancelled");
    return FALSE;
  }

  //
  // With choices the items are the choices and then Cancel, and Cancel is shown first, so the first press cannot confirm anything.
  //
  Items = (Entry->ConfirmCount > 0) ? Entry->ConfirmCount + 1 : 0;
  Shown = Items > 0 ? Items - 1 : 0;

  UnicodeSPrint (Line, sizeof (Line), L"%s", Entry->Confirm);
  UniXNUUiDrawStatus (Ui, 0, Line);
  UniXNUUiDrawStatus (Ui, 2, Items > 0 ? L"Volume keys: choose     Power key: confirm" : L"Power key = confirm     any other key = cancel");

  //
  // The press that chose the entry, and anything typed since, must not answer the question.
  //
  gBS->Stall (500000);
  {
    UINTN Drain;
    for (Drain = 0; Drain < 20; Drain++) {
      ReadMenuKey (&Key);
      gBS->Stall (TICK_MS * 1000);
    }
  }

  for ( ; ;) {
    if (Items > 0) {
      UnicodeSPrint (Line, sizeof (Line), L"<  %s  >", (Shown + 1 == Items) ? L"Cancel" : Entry->ConfirmTitles[Shown]);
      UniXNUUiDrawStatus (Ui, 1, Line);
    } else {
      UniXNUUiDrawStatus (Ui, 1, L"");
    }

    Status = ReadMenuKey (&Key);
    gBS->Stall (TICK_MS * 1000);
    if (EFI_ERROR (Status)) { continue; }

    if (Items > 0) {
      if (Key.ScanCode == SCAN_UP) {
        Shown = (Shown + Items - 1) % Items;
        continue;
      }

      if (Key.ScanCode == SCAN_DOWN) {
        Shown = (Shown + 1) % Items;
        continue;
      }
    }

    if ((Key.UnicodeChar == CHAR_CARRIAGE_RETURN) || (Key.UnicodeChar == CHAR_LINEFEED) ||
        (Key.ScanCode == SCAN_RIGHT) || (Key.ScanCode == SCAN_SUSPEND)) {
      if (Items > 0) {
        if (Shown + 1 == Items) {
          return FALSE;
        }

        *Choice = Shown;
      }

      UniXNULog ("menu: confirmed '%a' choice %u", (Entry->Id != NULL) ? Entry->Id : "?", (UINT32)*Choice);
      return TRUE;
    }

    return FALSE;
  }
}

