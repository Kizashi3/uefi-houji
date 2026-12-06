/** @file
  Entry execution.

  Copyright (c) 2026, UniXNU contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "Internal.h"

#include <Guid/Fdt.h>
#include <Protocol/UniXNULoader.h>

STATIC
EFI_STATUS
RunAction (
  IN UNIXNU_ENTRY  *Entry
  )
{
  switch (Entry->Action) {
    case UniXNUActionReset:
      UniXNULog ("action: reset");
      gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
      break;
    case UniXNUActionShutdown:
      UniXNULog ("action: shutdown");
      gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);
      break;
    case UniXNUActionExit:
      UniXNULog ("action: exit");
      return EFI_SUCCESS;
    default:
      break;
  }

  return EFI_UNSUPPORTED;
}

//
// Seam for Darwin-style payloads; see Docs/Boundaries.md.
//
STATIC
EFI_STATUS
RunXnu (
  IN UNIXNU_CONFIG *Config,
  IN UNIXNU_ENTRY  *Entry,
  IN VOID      *Fdt,
  IN UINTN     FdtSize,
  IN VOID      *Ramdisk,
  IN UINTN     RamdiskSize,
  IN VOID      *RootIo,
  IN UINT64    RootLba,
  IN UINT64    RootSeg0,
  IN UINT64    RootTail,
  IN UINT64    RootTotal
  )
{
  EFI_STATUS                     Status;
  UNIXNU_LOADER_PROTOCOL  *Loader;
  UNIXNU_LOADER_BOOT_REQUEST     Request;
  UNIXNU_LOADER_KEXT             *Kexts;
  UINTN                         KextCount;

  Status = gBS->LocateProtocol (&gUniXNULoaderProtocolGuid, NULL, (VOID **)&Loader);
  if (EFI_ERROR (Status)) {
    UniXNULog ("xnu: no loader protocol installed; UniXNU does not provide one");
    return EFI_UNSUPPORTED;
  }

  if (((Loader->Revision != UNIXNU_LOADER_REVISION_1) &&
       (Loader->Revision != UNIXNU_LOADER_REVISION)) || (Loader->Boot == NULL))
  {
    UniXNULog ("xnu: unsupported loader revision or missing Boot callback");
    return EFI_UNSUPPORTED;
  }

  Status = UniXNUStageKexts (Config, Entry, &Kexts, &KextCount);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((KextCount != 0) && (Loader->Revision == UNIXNU_LOADER_REVISION_1)) {
    UniXNULog ("xnu: loader revision 1 cannot accept kexts");
    UniXNUFreeKexts (Kexts, KextCount);
    return EFI_UNSUPPORTED;
  }

  ZeroMem (&Request, sizeof (Request));
  Request.Volume         = Entry->Volume;
  Request.KernelPath     = Entry->Path;
  Request.BootArgs       = Entry->Args;
  Request.DeviceTree     = Fdt;
  Request.DeviceTreeSize = FdtSize;
  Request.Ramdisk        = Ramdisk;
  Request.RamdiskSize    = RamdiskSize;
  Request.Kexts          = Kexts;
  Request.KextCount      = KextCount;
  Request.InitrdBlockIo  = RootIo;
  Request.InitrdLba      = RootLba;
  Request.InitrdSeg0Bytes = RootSeg0;
  Request.InitrdTailLba  = RootTail;
  Request.InitrdTotalBytes = RootTotal;
  UniXNULog ("xnu: handing off %u staged kext(s) to loader", (UINT32)KextCount);
  Status = Loader->Boot (Loader, &Request);
  UniXNUFreeKexts (Kexts, KextCount);
  return Status;
}

EFI_STATUS
UniXNUBootEntry (
  IN EFI_HANDLE  ImageHandle,
  IN UNIXNU_CONFIG   *Config,
  IN UNIXNU_ENTRY    *Entry
  )
{
  EFI_STATUS                 Status;
  VOID                       *Fdt;
  UINTN                      FdtSize;
  VOID                       *Initrd;
  UINTN                      InitrdSize;
  BOOLEAN                    RawTransport;
  EFI_HANDLE                 InitrdHandle;
  EFI_DEVICE_PATH_PROTOCOL   *Path;
  EFI_HANDLE                 Image;
  EFI_LOADED_IMAGE_PROTOCOL  *Loaded;
  UINTN                      ExitDataSize;
  CHAR16                     *ExitData;
  VOID                       *FirmwareFdt;
  VOID                       *RootIo;
  UINT64                     RootLba;
  UINT64                     RootSeg0;
  UINT64                     RootTail;
  UINT64                     RootTotal;
  BOOLEAN                    ForceSplit;

  UniXNULog ("boot: entry '%a' (%s)", (Entry->Id != NULL) ? Entry->Id : "?", Entry->Title);

  if (Entry->KextConfigError) {
    UniXNULog ("kext: invalid entry configuration; boot refused");
    return EFI_INVALID_PARAMETER;
  }

  if (Entry->Type == UniXNUEntryAction) {
    return RunAction (Entry);
  }

  Fdt          = NULL;
  FdtSize      = 0;
  RootIo       = NULL;
  RootLba      = 0;
  RootSeg0     = 0;
  RootTail     = 0;
  RootTotal    = 0;
  RawTransport = FALSE;
  Initrd       = NULL;
  InitrdSize   = 0;
  InitrdHandle = NULL;

  UniXNUSetEntryVariables (Entry);

  if (EFI_ERROR (EfiGetSystemConfigurationTable (&gFdtTableGuid, &FirmwareFdt))) {
    FirmwareFdt = NULL;
  }

  Status = UniXNUPrepareDeviceTree (Config, Entry, &Fdt, &FdtSize);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (Entry->Initrd != NULL) {
    if ((Entry->Type == UniXNUEntryXnu) && (StrCmp (Entry->Initrd, L"@ram") == 0)) {
      Status = UniXNUAwaitRamImage (&Initrd, &InitrdSize);
      if (!EFI_ERROR (Status)) {
        RawTransport = TRUE;
        UniXNULog ("boot: initrd from ram image, %u bytes", (UINT32)InitrdSize);
      }
    } else if ((Entry->Type == UniXNUEntryXnu) &&
               ((StrCmp (Entry->Initrd, L"@apfs") == 0) ||
                (StrCmp (Entry->Initrd, L"@apfs-split") == 0))) {
      //
      // Locate only: the loader reads the container into its own boot window,
      // because a separate multi-gigabyte buffer does not fit the firmware's
      // mapped DRAM on the phone. The "-split" form forces the tail out of the
      // super partition, for containers flashed as two partition images.
      //
      ForceSplit = (StrCmp (Entry->Initrd, L"@apfs-split") == 0);
      Status = UniXNULocateRootDevice (&RootIo, &RootLba, &RootSeg0, &RootTail,
                                       &RootTotal, ForceSplit);
      if (!EFI_ERROR (Status)) {
        RawTransport = TRUE;
        InitrdSize   = (UINTN)RootTotal;
        UniXNULog ("boot: root on block device, %u bytes, seg0 %u MB, tail lba %lu",
                   (UINT32)RootTotal, (UINT32)(RootSeg0 >> 20), RootTail);
      }
    } else if (Entry->Type == UniXNUEntryXnu) {
      //
      // The kernel memory disk addresses the image in 4 KiB pages, so an in-place
      // ramdisk may not start at a pool allocation offset.
      //
      Status = UniXNUReadFilePages (Entry->Volume, Entry->Initrd, &Initrd, &InitrdSize);
    } else {
      Status = UniXNUReadFile (Entry->Volume, Entry->Initrd, &Initrd, &InitrdSize);
    }
    if (EFI_ERROR (Status)) {
      UniXNULog ("boot: cannot read initrd %s: %r", Entry->Initrd, Status);
      if ((StrCmp (Entry->Initrd, L"@apfs") == 0) && (UniXNUApfsLastError ()[0] != '\0')) {
        UniXNULog ("boot: apfs %a", UniXNUApfsLastError ());
      }
      goto Done;
    }

    if (Entry->Type != UniXNUEntryXnu) {
      Status = UniXNUInstallInitrd (Initrd, InitrdSize, &InitrdHandle);
      if (EFI_ERROR (Status)) {
        UniXNULog ("boot: cannot publish initrd: %r", Status);
        goto Done;
      }

      UniXNULog ("boot: initrd %s, %u bytes on LoadFile2 initrd media", Entry->Initrd, (UINT32)InitrdSize);
    }
  }

  if (Entry->Type == UniXNUEntryXnu) {
    Status = RunXnu (Config, Entry, Fdt, FdtSize, Initrd, InitrdSize,
                     RootIo, RootLba, RootSeg0, RootTail, RootTotal);
    goto Done;
  }

  //
  // efi and linux: a Linux kernel with the EFI stub is an EFI image whose
  // command line is its LoadOptions; initrd and DTB are published above.
  //
  Path = UniXNUResolveImagePath (Entry->Volume, Entry->Path);
  if (Path == NULL) {
    UniXNULog ("boot: cannot resolve %s", Entry->Path);
    Status = EFI_NOT_FOUND;
    goto Done;
  }

  Image  = NULL;
  Status = gBS->LoadImage (FALSE, ImageHandle, Path, NULL, 0, &Image);
  FreePool (Path);
  if (EFI_ERROR (Status)) {
    if ((Status == EFI_SECURITY_VIOLATION) && (Image != NULL)) {
      gBS->UnloadImage (Image);
    }

    UniXNULog ("boot: LoadImage %s: %r", Entry->Path, Status);
    goto Done;
  }

  if ((Entry->Args != NULL) &&
      !EFI_ERROR (gBS->HandleProtocol (Image, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded)))
  {
    Loaded->LoadOptions     = Entry->Args;
    Loaded->LoadOptionsSize = (UINT32)StrSize (Entry->Args);
  }

  UniXNULog ("boot: starting %s", Entry->Path);
  ExitData     = NULL;
  ExitDataSize = 0;
  Status       = gBS->StartImage (Image, &ExitDataSize, &ExitData);
  UniXNULog ("boot: %s returned %r", Entry->Path, Status);
  if (ExitData != NULL) {
    FreePool (ExitData);
  }

Done:
  //
  // The payload came back: put the firmware's own tree back so the next
  // entry starts from the same state.
  //
  if (Fdt != NULL) {
    gBS->InstallConfigurationTable (&gFdtTableGuid, FirmwareFdt);
  }

  UniXNUUninstallInitrd (InitrdHandle);
  if ((Initrd != NULL) && !RawTransport) {
    if (Entry->Type == UniXNUEntryXnu) {
      FreePages (Initrd, EFI_SIZE_TO_PAGES (InitrdSize + 1));
    } else {
      FreePool (Initrd);
    }
  }

  return Status;
}
