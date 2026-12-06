/** @file
  UniXNURun() and logging.

  Copyright (c) 2026, UniXNU contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "Internal.h"

#include <Protocol/BlockIo.h>
#include <Protocol/PciRootBridgeIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/UsbIo.h>
#include <Protocol/SerialIo.h>
#include <Guid/FileSystemVolumeLabelInfo.h>

STATIC EFI_SERIAL_IO_PROTOCOL  *mSerial;

//
// Last log lines kept so a failed boot can show them on screen: the phone has no
// serial port, and the firmware console is wiped when the menu repaints.
//
#define UNIXNU_LOG_RING  32
STATIC CHAR8  mLogRing[UNIXNU_LOG_RING][96];
STATIC UINTN  mLogCount;
STATIC CHAR8  mFatDiag[80];

CONST CHAR8 *
UniXNULogLine (
  IN UINTN  Back
  )
{
  if ((Back >= UNIXNU_LOG_RING) || (Back >= mLogCount)) {
    return NULL;
  }
  return mLogRing[(mLogCount - 1 - Back) % UNIXNU_LOG_RING];
}

VOID
UniXNULogInit (
  VOID
  )
{
  if (EFI_ERROR (gBS->LocateProtocol (&gEfiSerialIoProtocolGuid, NULL, (VOID **)&mSerial))) {
    mSerial = NULL;
  }
}

VOID
EFIAPI
UniXNULog (
  IN CONST CHAR8  *Format,
  ...
  )
{
  VA_LIST  Args;
  CHAR8    Line[256];
  UINTN    Prefix;
  UINTN    Size;

  Prefix = AsciiSPrint (Line, sizeof (Line), "UNIXNU: ");
  VA_START (Args, Format);
  AsciiVSPrint (Line + Prefix, sizeof (Line) - Prefix - 2, Format, Args);
  VA_END (Args);
  {
    CHAR8 *Slot = mLogRing[mLogCount % UNIXNU_LOG_RING];
    UINTN  Len  = AsciiStrLen (Line + Prefix);
    if (Len >= sizeof (mLogRing[0])) {
      Len = sizeof (mLogRing[0]) - 1;
    }
    CopyMem (Slot, Line + Prefix, Len);
    Slot[Len] = '\0';
    mLogCount++;
  }
  AsciiStrCatS (Line, sizeof (Line), "\r\n");

  DEBUG ((PcdGet32 (PcdUniXNUDebugLevel), "%a", Line));
  if (mSerial != NULL) {
    Size = AsciiStrLen (Line);
    mSerial->Write (mSerial, &Size, Line);
  }
}


STATIC
VOID
UniXNULogFatVolumes (
  VOID
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count;
  UINTN       Index;

  Handles = NULL;
  Count   = 0;
  if (EFI_ERROR (gBS->LocateHandleBuffer (
                        ByProtocol,
                        &gEfiSimpleFileSystemProtocolGuid,
                        NULL,
                        &Count,
                        &Handles
                        ))) {
    UniXNULog ("diag: no FAT volume exposed");
    return;
  }

  AsciiSPrint (mFatDiag, sizeof (mFatDiag), "FAT=%u", (UINT32) Count);
  UniXNULog ("diag: %u FAT volume(s) exposed", (UINT32) Count);
  for (Index = 0; Index < Count; Index++) {
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
    EFI_FILE_PROTOCOL                *Root;
    EFI_FILE_SYSTEM_VOLUME_LABEL     *Label;
    UINTN                             Size;
    CHAR8                             Name[48];
    UINTN                             Pos;

    Name[0] = '\0';
    Fs      = NULL;
    Root    = NULL;
    Label   = NULL;
    if (!EFI_ERROR (gBS->HandleProtocol (
                           Handles[Index],
                           &gEfiSimpleFileSystemProtocolGuid,
                           (VOID **) &Fs
                           )) &&
        !EFI_ERROR (Fs->OpenVolume (Fs, &Root))) {
      Size = 0;
      if (Root->GetInfo (
             Root,
             &gEfiFileSystemVolumeLabelInfoIdGuid,
             &Size,
             NULL
             ) == EFI_BUFFER_TOO_SMALL) {
        Label = AllocateZeroPool (Size);
        if ((Label != NULL) &&
            !EFI_ERROR (Root->GetInfo (
                          Root,
                          &gEfiFileSystemVolumeLabelInfoIdGuid,
                          &Size,
                          Label
                          ))) {
          for (Pos = 0;
               Pos + 1 < sizeof (Name) && Label->VolumeLabel[Pos] != L'\0';
               Pos++) {
            Name[Pos] = (CHAR8) ((Label->VolumeLabel[Pos] > 0x20 &&
                                  Label->VolumeLabel[Pos] < 0x7f)
                                   ? Label->VolumeLabel[Pos] : '?');
          }
          Name[Pos] = '\0';
        }
      }
      if (Label != NULL) {
        FreePool (Label);
      }
      Root->Close (Root);
    }
    UniXNULog ("diag: fat[%u] label=%a", (UINT32) Index, Name);
    {
      UINTN  Used = AsciiStrLen (mFatDiag);
      if (Used + 2 < sizeof (mFatDiag)) {
        AsciiSPrint (
          mFatDiag + Used,
          sizeof (mFatDiag) - Used,
          " [%u]%a",
          (UINT32) Index,
          Name
          );
      }
    }
  }

  if (Handles != NULL) {
    FreePool (Handles);
  }
}

STATIC
UINTN
ProtocolHandleCount (
  IN EFI_GUID  *Guid
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  *Handles;
  UINTN       Count;

  Count = 0;
  Status = gBS->LocateHandleBuffer (ByProtocol, Guid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return 0;
  }
  FreePool (Handles);
  return Count;
}

STATIC
VOID
AppendBlockInfo (
  IN OUT CHAR16  *Buffer,
  IN     UINTN   Size
  )
{
  EFI_STATUS             Status;
  EFI_HANDLE             *Handles;
  UINTN                  Count;
  UINTN                  Index;
  EFI_BLOCK_IO_PROTOCOL  *BlockIo;
  UINT64                 Largest;
  UINTN                  Disks;
  CHAR16                 Line[48];

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return;
  }

  Largest = 0;
  Disks   = 0;
  for (Index = 0; Index < Count; Index++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo))) {
      continue;
    }
    if ((BlockIo->Media == NULL) || !BlockIo->Media->MediaPresent) {
      continue;
    }
    Disks++;
    if (BlockIo->Media->LastBlock != 0) {
      UINT64 Bytes = MultU64x32 (BlockIo->Media->LastBlock + 1, BlockIo->Media->BlockSize);
      if (Bytes > Largest) {
        Largest = Bytes;
      }
    }
  }
  FreePool (Handles);

  UnicodeSPrint (Line, sizeof (Line), L"    blk %u max %luMB", (UINT32)Disks, Largest >> 20);
  StrCatS (Buffer, Size / sizeof (CHAR16), Line);
  UnicodeSPrint (
    Line,
    sizeof (Line),
    L" pci%u usb%u fs%u",
    (UINT32)ProtocolHandleCount (&gEfiPciRootBridgeIoProtocolGuid),
    (UINT32)ProtocolHandleCount (&gEfiUsbIoProtocolGuid),
    (UINT32)ProtocolHandleCount (&gEfiSimpleFileSystemProtocolGuid)
    );
  StrCatS (Buffer, Size / sizeof (CHAR16), Line);
}

EFI_STATUS
EFIAPI
UniXNURun (
  IN EFI_HANDLE      ImageHandle,
  IN UNIXNU_HOST  Host
  )
{
  EFI_STATUS       Status;
  UNIXNU_CONFIG        Config;
  UNIXNU_UI            Ui;
  UNIXNU_INJECT_STATS  Stats;
  UINTN            Index;
  BOOLEAN          Countdown;
  BOOLEAN          HasBootEntry;
  UNIXNU_ENTRY         *Entry;
  UNIXNU_ENTRY         BootCopy;

  //
  // A boot manager waits for people; the 5 minute BDS watchdog does not.
  //
  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  UniXNULogInit ();
  UniXNULog (
    "UniXNU %a starting as %a, firmware %s rev 0x%x",
    UNIXNU_VERSION_STRING,
    (Host == UniXNUHostFirmware) ? "firmware boot option" : "application",
    (gST->FirmwareVendor != NULL) ? gST->FirmwareVendor : L"?",
    gST->FirmwareRevision
    );

  //
  // Started straight from BDS, storage may not be connected yet.
  //
  if (Host == UniXNUHostFirmware) {
    UniXNUConnectAll ();
  }

  UniXNULogFatVolumes ();
  UniXNUConfigLoad (ImageHandle, &Config);
  UniXNULog (
    "config: %u entries, %u drivers, %u dt patches, %u acpi tables, %u slices, %u kits loaded, %u skipped",
    (UINT32)Config.EntryCount,
    (UINT32)Config.DriverCount,
    (UINT32)Config.PatchCount,
    (UINT32)Config.AcpiCount,
    (UINT32)Config.SliceCount,
    (UINT32)Config.KitsLoaded,
    (UINT32)Config.KitsSkipped
    );

  UniXNUPublishSlices (&Config);

  //
  // Drivers before the UI: an injected driver may provide the display or
  // the input device the menu needs.
  //
  ZeroMem (&Stats, sizeof (Stats));
  UniXNUInjectDrivers (ImageHandle, &Config, &Stats);
  UniXNUInjectAcpi (&Config, &Stats);

  UniXNUUiInit (&Config, &Ui);
  UnicodeSPrint (
    Ui.Info,
    sizeof (Ui.Info),
    L"drivers %u loaded / %u failed    kits %u    acpi %u",
    (UINT32)Stats.DriversLoaded,
    (UINT32)Stats.DriversFailed,
    (UINT32)Config.KitsLoaded,
    (UINT32)Stats.AcpiInstalled
    );
  AppendBlockInfo (Ui.Info, sizeof (Ui.Info));
  UnicodeSPrint (Ui.Notice, sizeof (Ui.Notice), L"diag %a", mFatDiag);

  HasBootEntry = FALSE;
  for (Index = 0; Index < Config.EntryCount; Index++) {
    if (Config.Entries[Index].Type != UniXNUEntryAction) {
      HasBootEntry = TRUE;
      break;
    }
  }

  Countdown = HasBootEntry;
  if (!HasBootEntry) {
    // There is no payload to boot. Keep the loader visible so the diagnostic
    // state can be recorded instead of returning to BDS and showing no boot option.
    Config.FallbackTimeout = 0;
    Config.RotateSeconds  = 0;
    UniXNULog ("config: no boot payload; keeping menu open");
  }

  for ( ; ;) {
    Index  = UniXNUMenuRun (&Ui, &Config, Countdown);
    Entry  = &Config.Entries[Index];
    BootCopy = *Entry;
    if (Entry->Confirm != NULL) {
      UINTN  Choice;

      if (!UniXNUMenuConfirm (&Ui, Entry, &Choice)) {
        UniXNULog ("menu: entry %u not confirmed", (UINT32)Index);
        UnicodeSPrint (Ui.Notice, sizeof (Ui.Notice), L"'%s' cancelled", Entry->Title);
        Countdown = FALSE;
        continue;
      }

      if (Entry->ConfirmCount > 0) {
        //
        // The chosen option's arguments follow the entry's own, on a copy: the entry itself stays as configured.
        //
        UINTN  Length = (Entry->Args != NULL ? StrLen (Entry->Args) : 0) + 1 + StrLen (Entry->ConfirmArgs[Choice]) + 1;

        BootCopy.Args = AllocateZeroPool (Length * sizeof (CHAR16));
        if (BootCopy.Args != NULL) {
          UnicodeSPrint (BootCopy.Args, Length * sizeof (CHAR16), L"%s %s", Entry->Args != NULL ? Entry->Args : L"", Entry->ConfirmArgs[Choice]);
        } else {
          BootCopy.Args = Entry->Args;
        }
      }
    }

    Status = UniXNUBootEntry (ImageHandle, &Config, &BootCopy);
    if ((Entry->Type == UniXNUEntryAction) && (Entry->Action == UniXNUActionExit)) {
      return EFI_SUCCESS;
    }

    //
    // The payload returned or failed: back to the menu, without the
    // countdown so a broken default cannot loop on a machine with input.
    //
    if (UniXNUApfsLastError ()[0] != '\0') {
      UnicodeSPrint (Ui.Notice, sizeof (Ui.Notice), L"'%s': %r (%a)",
                     Entry->Title, Status, UniXNUApfsLastError ());
    } else {
      UnicodeSPrint (Ui.Notice, sizeof (Ui.Notice), L"'%s' returned: %r", Entry->Title, Status);
    }
    UniXNULog ("menu: entry %u returned %r", (UINT32)Index, Status);
    {
      CONST CHAR8 *L0 = UniXNULogLine (0);
      CONST CHAR8 *L1 = UniXNULogLine (1);
      CONST CHAR8 *L2 = UniXNULogLine (2);
      UnicodeSPrint (
        Ui.Info,
        sizeof (Ui.Info),
        L"%a | %a | %a",
        (L2 != NULL) ? L2 : "",
        (L1 != NULL) ? L1 : "",
        (L0 != NULL) ? L0 : ""
        );
    }
    //
    // Leave the loader's own failure text on screen for a moment before the
    // menu repaints over it; the phone has no serial log to fall back on.
    //
    gBS->Stall (6 * 1000 * 1000);
    gBS->SetWatchdogTimer (0, 0, 0, NULL);
    // A returned payload must not leave a stale virtual input protocol able to
    // suppress the configured timeout.  Use fallback_timeout when configured;
    // zero keeps the diagnostic menu open for manual inspection.
    Countdown = (Config.FallbackTimeout > 0);
  }
}
