/** @file
  File access through EFI_SIMPLE_FILE_SYSTEM_PROTOCOL and image path
  resolution. Read-only by design: UniXNU never opens a file for writing.

  Copyright (c) 2026, UniXNU contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <PiDxe.h>
#include "Internal.h"

#include <Guid/FileInfo.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/PrintLib.h>
#include <Protocol/UniXNURamImage.h>
#include <Protocol/BlockIo.h>
#include <Protocol/FirmwareVolume2.h>

CHAR16 *
UniXNUAsciiToUnicode (
  IN CONST CHAR8  *String
  )
{
  CHAR16  *Out;
  UINTN   Len;
  UINTN   Index;

  if (String == NULL) {
    return NULL;
  }

  Len = AsciiStrLen (String);
  Out = AllocatePool ((Len + 1) * sizeof (CHAR16));
  if (Out == NULL) {
    return NULL;
  }

  for (Index = 0; Index < Len; Index++) {
    //
    // UTF-8 continuation/lead bytes cannot be shown by the built-in font.
    //
    Out[Index] = ((UINT8)String[Index] < 0x80) ? (CHAR16)String[Index] : L'?';
  }

  Out[Len] = L'\0';
  return Out;
}

INTN
UniXNUStriCmp (
  IN CONST CHAR16  *A,
  IN CONST CHAR16  *B
  )
{
  CHAR16  Ca;
  CHAR16  Cb;

  do {
    Ca = *A++;
    Cb = *B++;
    if ((Ca >= L'a') && (Ca <= L'z')) {
      Ca = (CHAR16)(Ca - L'a' + L'A');
    }

    if ((Cb >= L'a') && (Cb <= L'z')) {
      Cb = (CHAR16)(Cb - L'a' + L'A');
    }
  } while (Ca != L'\0' && Ca == Cb);

  return (INTN)Ca - (INTN)Cb;
}

CHAR16 *
UniXNUNormalizePath (
  IN CONST CHAR16  *Base OPTIONAL,
  IN CONST CHAR8   *Path
  )
{
  UINTN    BaseLen;
  UINTN    PathLen;
  UINTN    Size;
  CHAR16   *Out;
  UINTN    O;
  UINTN    Index;
  BOOLEAN  Absolute;
  CHAR8    C;

  if (Path == NULL) {
    return NULL;
  }

  Absolute = (Path[0] == '\\' || Path[0] == '/');
  BaseLen  = (Base != NULL && !Absolute) ? StrLen (Base) : 0;
  PathLen  = AsciiStrLen (Path);
  Size     = (BaseLen + PathLen + 3) * sizeof (CHAR16);
  Out      = AllocateZeroPool (Size);
  if (Out == NULL) {
    return NULL;
  }

  O = 0;
  if (BaseLen > 0) {
    CopyMem (Out, Base, BaseLen * sizeof (CHAR16));
    O = BaseLen;
    if (Out[O - 1] != L'\\') {
      Out[O++] = L'\\';
    }
  } else {
    Out[O++] = L'\\';
  }

  for (Index = 0; Index < PathLen; Index++) {
    C = (Path[Index] == '/') ? '\\' : Path[Index];
    //
    // Collapse separators so "a//b" and a leading separator do not double up.
    //
    if ((C == '\\') && (O > 0) && (Out[O - 1] == L'\\')) {
      continue;
    }

    Out[O++] = ((UINT8)C < 0x80) ? (CHAR16)C : L'_';
  }

  Out[O] = L'\0';
  return Out;
}

STATIC
EFI_STATUS
OpenRoot (
  IN  EFI_HANDLE         Volume,
  OUT EFI_FILE_PROTOCOL  **Root
  )
{
  EFI_STATUS                       Status;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;

  if (Volume == NULL) {
    return EFI_NOT_FOUND;
  }

  Status = gBS->HandleProtocol (Volume, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return Fs->OpenVolume (Fs, Root);
}

STATIC
EFI_STATUS
OpenPath (
  IN  EFI_HANDLE         Volume,
  IN  CONST CHAR16       *Path,
  OUT EFI_FILE_PROTOCOL  **File
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *Root;

  Status = OpenRoot (Volume, &Root);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = Root->Open (Root, File, (CHAR16 *)Path, EFI_FILE_MODE_READ, 0);
  Root->Close (Root);
  return Status;
}

STATIC
EFI_FILE_INFO *
GetInfo (
  IN EFI_FILE_PROTOCOL  *File
  )
{
  EFI_STATUS     Status;
  UINTN          Size;
  EFI_FILE_INFO  *Info;

  Size   = 0;
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &Size, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    return NULL;
  }

  Info = AllocatePool (Size);
  if (Info == NULL) {
    return NULL;
  }

  Status = File->GetInfo (File, &gEfiFileInfoGuid, &Size, Info);
  if (EFI_ERROR (Status)) {
    FreePool (Info);
    return NULL;
  }

  return Info;
}

STATIC
EFI_STATUS
ReadFileInternal (
  IN  EFI_HANDLE    Volume,
  IN  CONST CHAR16  *Path,
  IN  BOOLEAN       PageAligned,
  OUT VOID          **Buffer,
  OUT UINTN         *Size
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *File;
  EFI_FILE_INFO      *Info;
  UINTN              ReadSize;
  VOID               *Data;

  *Buffer = NULL;
  *Size   = 0;

  Status = OpenPath (Volume, Path, &File);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Info = GetInfo (File);
  if (Info == NULL) {
    File->Close (File);
    return EFI_DEVICE_ERROR;
  }

  if ((Info->Attribute & EFI_FILE_DIRECTORY) != 0) {
    FreePool (Info);
    File->Close (File);
    return EFI_NOT_FOUND;
  }

  ReadSize = (UINTN)Info->FileSize;
  FreePool (Info);

  //
  // One spare zero byte so text files can be treated as C strings.
  //
  if (PageAligned) {
    Data = AllocatePages (EFI_SIZE_TO_PAGES (ReadSize + 1));
    if (Data != NULL) {
      ZeroMem (Data, ReadSize + 1);
    }
  } else {
    Data = AllocateZeroPool (ReadSize + 1);
  }
  if (Data == NULL) {
    File->Close (File);
    return EFI_OUT_OF_RESOURCES;
  }

  //
  // The FAT driver rejects one transfer larger than its block layer allows, so multi-gigabyte
  // ramdisks have to be streamed in chunks.
  //
  {
    UINTN       Done  = 0;
    CONST UINTN Chunk = 1U * 1024U * 1024U;

    while (Done < ReadSize) {
      UINTN Want = MIN (Chunk, ReadSize - Done);

      Status = File->Read (File, &Want, (UINT8 *)Data + Done);
      if (EFI_ERROR (Status)) {
        break;
      }
      if (Want == 0) {
        Status = EFI_VOLUME_CORRUPTED;
        break;
      }
      Done += Want;
      // read progress: one line per 128 MiB so a slow stick is visibly working
      if ((Done >> 27) != ((Done - Want) >> 27)) {
        UniXNULog ("file %s at %u MB", Path, (UINT32)(Done >> 20));
      }
    }
    if (!EFI_ERROR (Status) && (Done != ReadSize)) {
      Status = EFI_VOLUME_CORRUPTED;
    }
    ReadSize = Done;
  }
  File->Close (File);
  if (EFI_ERROR (Status)) {
    if (PageAligned) {
      FreePages (Data, EFI_SIZE_TO_PAGES (ReadSize + 1));
    } else {
      FreePool (Data);
    }
    return Status;
  }

  *Buffer = Data;
  *Size   = ReadSize;
  return EFI_SUCCESS;
}

EFI_STATUS
UniXNUReadFile (
  IN  EFI_HANDLE    Volume,
  IN  CONST CHAR16  *Path,
  OUT VOID          **Buffer,
  OUT UINTN         *Size
  )
{
  return ReadFileInternal (Volume, Path, FALSE, Buffer, Size);
}

EFI_STATUS
UniXNUReadFilePages (
  IN  EFI_HANDLE    Volume,
  IN  CONST CHAR16  *Path,
  OUT VOID          **Buffer,
  OUT UINTN         *Size
  )
{
  return ReadFileInternal (Volume, Path, TRUE, Buffer, Size);
}

BOOLEAN
UniXNUFileExists (
  IN EFI_HANDLE    Volume,
  IN CONST CHAR16  *Path
  )
{
  EFI_FILE_PROTOCOL  *File;

  if (EFI_ERROR (OpenPath (Volume, Path, &File))) {
    return FALSE;
  }

  File->Close (File);
  return TRUE;
}

EFI_STATUS
UniXNUListDirectory (
  IN  EFI_HANDLE    Volume,
  IN  CONST CHAR16  *Path,
  OUT CHAR16        ***Names,
  OUT UINTN         *Count
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *Dir;
  UINT8              Buffer[SIZE_OF_EFI_FILE_INFO + 512];
  EFI_FILE_INFO      *Info;
  UINTN              Size;
  CHAR16             **List;
  UINTN              Used;
  UINTN              Cap;

  *Names = NULL;
  *Count = 0;

  Status = OpenPath (Volume, Path, &Dir);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Cap  = 16;
  Used = 0;
  List = AllocateZeroPool (Cap * sizeof (CHAR16 *));
  if (List == NULL) {
    Dir->Close (Dir);
    return EFI_OUT_OF_RESOURCES;
  }

  Info = (EFI_FILE_INFO *)Buffer;
  for ( ; ;) {
    Size   = sizeof (Buffer);
    Status = Dir->Read (Dir, &Size, Info);
    if (EFI_ERROR (Status) || (Size == 0)) {
      break;
    }

    if ((StrCmp (Info->FileName, L".") == 0) || (StrCmp (Info->FileName, L"..") == 0)) {
      continue;
    }

    if (Used == Cap) {
      List = ReallocatePool (Cap * sizeof (CHAR16 *), Cap * 2 * sizeof (CHAR16 *), List);
      Cap *= 2;
      if (List == NULL) {
        Dir->Close (Dir);
        return EFI_OUT_OF_RESOURCES;
      }
    }

    List[Used++] = AllocateCopyPool (StrSize (Info->FileName), Info->FileName);
  }

  Dir->Close (Dir);
  *Names = List;
  *Count = Used;
  return EFI_SUCCESS;
}

STATIC
BOOLEAN
ParseGuid16 (
  IN  CONST CHAR16  *Text,
  OUT EFI_GUID      *Guid
  )
{
  CHAR8  Ascii[37];
  UINTN  Index;

  if (StrLen (Text) != 36) {
    return FALSE;
  }

  for (Index = 0; Index < 36; Index++) {
    Ascii[Index] = (CHAR8)Text[Index];
  }

  Ascii[36] = '\0';
  return !RETURN_ERROR (AsciiStrToGuid (Ascii, Guid));
}

//
// "fv:<GUID>": the first firmware volume containing that file.
//
STATIC
EFI_DEVICE_PATH_PROTOCOL *
ResolveFvFile (
  IN CONST CHAR16  *GuidText
  )
{
  EFI_STATUS                         Status;
  EFI_GUID                           FileGuid;
  EFI_HANDLE                         *Handles;
  UINTN                              Count;
  UINTN                              Index;
  EFI_FIRMWARE_VOLUME2_PROTOCOL      *Fv;
  EFI_FV_FILETYPE                    Type;
  EFI_FV_FILE_ATTRIBUTES             Attributes;
  UINT32                             AuthStatus;
  UINTN                              Size;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH  Node;
  EFI_DEVICE_PATH_PROTOCOL           *Result;

  if (!ParseGuid16 (GuidText, &FileGuid)) {
    return NULL;
  }

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiFirmwareVolume2ProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return NULL;
  }

  Result = NULL;
  for (Index = 0; Index < Count && Result == NULL; Index++) {
    Status = gBS->HandleProtocol (Handles[Index], &gEfiFirmwareVolume2ProtocolGuid, (VOID **)&Fv);
    if (EFI_ERROR (Status)) {
      continue;
    }

    Status = Fv->ReadFile (Fv, &FileGuid, NULL, &Size, &Type, &Attributes, &AuthStatus);
    if (EFI_ERROR (Status)) {
      continue;
    }

    EfiInitializeFwVolDevicepathNode (&Node, &FileGuid);
    Result = AppendDevicePathNode (DevicePathFromHandle (Handles[Index]), (EFI_DEVICE_PATH_PROTOCOL *)&Node);
  }

  FreePool (Handles);
  return Result;
}

EFI_DEVICE_PATH_PROTOCOL *
UniXNUResolveImagePath (
  IN EFI_HANDLE    Volume,
  IN CONST CHAR16  *Path
  )
{
  if (Path == NULL) {
    return NULL;
  }

  //
  // Normalized paths start with a separator; "fv:" survives as "\fv:".
  //
  if (StrnCmp (Path, L"\\fv:", 4) == 0) {
    return ResolveFvFile (Path + 4);
  }

  if (Volume == NULL) {
    return NULL;
  }

  return FileDevicePath (Volume, Path);
}

#define UNIXNU_RAMDISK_ALIGN  0x4000

//
// High DDR window the phone's device tree exposes beyond the UEFI memory map.
// Same range DarwinBoot uses for the boot window.
//
#define UNIXNU_HIGH_DDR_BASE  0x980000000ULL
#define UNIXNU_HIGH_DDR_SIZE  0x180000000ULL

STATIC EFI_PHYSICAL_ADDRESS  mApfsAllocBase;
STATIC UINTN                 mApfsAllocPages;

/**
  Read the APFS container at LBA 0 of a block device into pages.

  The device is identified by the NXSB magic, not by name, so the same code works
  for a GPT partition or a whole LUN.  Reads are chunked because a single
  ReadBlocks call for a multi-gigabyte image is not portable.
**/
STATIC CHAR8 mApfsError[80];

//
// The container is stored as two plain partition images: the first
// UNIXNU_SEG0_BYTES at the start of userdata, the rest at the start of super.
// Neither exceeds the phone's fastboot download buffer.
//
#define UNIXNU_SEG0_BYTES  790081536ULL

STATIC
BOOLEAN
NameIsAscii (
  IN CONST UINT8  *Name,
  IN CONST CHAR8  *Want
  )
{
  UINTN  Index;

  for (Index = 0; Want[Index] != 0; Index++) {
    UINT16 Ch = ReadUnaligned16 ((CONST UINT16 *)(Name + Index * 2));
    if ((Ch >= L'A') && (Ch <= L'Z')) {
      Ch = (UINT16)(Ch - L'A' + L'a');
    }
    if (Ch != (UINT16)Want[Index]) {
      return FALSE;
    }
  }
  return ReadUnaligned16 ((CONST UINT16 *)(Name + Index * 2)) == 0;
}

STATIC
BOOLEAN
ApfsGptFindName (
  IN  EFI_BLOCK_IO_PROTOCOL  *BlockIo,
  IN  CONST CHAR8            *Want,
  OUT EFI_LBA                *BaseLba
  )
{
  EFI_STATUS  Status;
  UINT8       *Sector;
  UINT8       *Entries;
  UINT64      EntryLba;
  UINT32      EntryCount;
  UINT32      EntrySize;
  UINT32      Index;
  UINT64      Bytes;
  BOOLEAN     Found;

  if ((BlockIo == NULL) || (BlockIo->Media == NULL)) {
    return FALSE;
  }
  Found   = FALSE;
  Sector  = AllocatePool (32768);
  Entries = AllocatePool (32768);
  if ((Sector == NULL) || (Entries == NULL)) {
    goto Done;
  }
  Status = BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, 1, 4096, Sector);
  if (EFI_ERROR (Status) || (CompareMem (Sector, "EFI PART", 8) != 0)) {
    goto Done;
  }
  EntryLba   = ReadUnaligned64 ((CONST UINT64 *)(Sector + 0x48));
  EntryCount = ReadUnaligned32 ((CONST UINT32 *)(Sector + 0x50));
  EntrySize  = ReadUnaligned32 ((CONST UINT32 *)(Sector + 0x54));
  if ((EntryCount == 0) || (EntryCount > 128) || (EntrySize < 128) || (EntrySize > 256) ||
      ((UINT64)EntryCount * EntrySize > 32768)) {
    goto Done;
  }
  Bytes = ((UINT64)EntryCount * EntrySize + 4095) & ~4095ULL;
  Status = BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, EntryLba, (UINTN)Bytes, Entries);
  if (EFI_ERROR (Status)) {
    goto Done;
  }
  for (Index = 0; Index < EntryCount; Index++) {
    CONST UINT8  *Entry = Entries + (UINTN)Index * EntrySize;
    UINT32       Word;

    for (Word = 0; Word < 4; Word++) {
      if (ReadUnaligned32 ((CONST UINT32 *)(Entry + Word * 4)) != 0) {
        break;
      }
    }
    if (Word == 4) {
      continue;
    }
    if (NameIsAscii (Entry + 0x38, Want)) {
      *BaseLba = (EFI_LBA)ReadUnaligned64 ((CONST UINT64 *)(Entry + 0x20));
      Found    = TRUE;
      break;
    }
  }

Done:
  if (Sector != NULL) { FreePool (Sector); }
  if (Entries != NULL) { FreePool (Entries); }
  return Found;
}

STATIC
BOOLEAN
NameIsUserdata (
  IN CONST UINT8  *Name
  )
{
  STATIC CONST CHAR16  Want[] = L"userdata";
  UINTN                Index;

  for (Index = 0; Index < 8; Index++) {
    UINT16 Ch = ReadUnaligned16 ((CONST UINT16 *)(Name + Index * 2));
    if ((Ch >= L'A') && (Ch <= L'Z')) {
      Ch = (UINT16)(Ch - L'A' + L'a');
    }
    if (Ch != Want[Index]) {
      return FALSE;
    }
  }
  return ReadUnaligned16 ((CONST UINT16 *)(Name + 16)) == 0;
}

STATIC CHAR8 mGptNote[96];

STATIC
BOOLEAN
ApfsGptFind (
  IN  EFI_BLOCK_IO_PROTOCOL  *BlockIo,
  OUT EFI_LBA                *BaseLba,
  OUT UINT8                  *Probe
  )
{
  EFI_STATUS  Status;
  UINT8       *Sector;
  UINT8       *Entries;
  UINT64      EntryLba;
  UINT32      EntryCount;
  UINT32      EntrySize;
  UINT32      Index;
  UINT64      Bytes;
  UINT64      BestLba;
  UINT64      BestSize;
  UINT64      AltLba;
  UINT64      FirstLba;
  UINT64      LastLba;
  BOOLEAN     Named;
  UINT32      AltSig0;
  UINT32      AltSig1;
  BOOLEAN     AltNxsb;

  mGptNote[0] = '\0';
  if ((BlockIo == NULL) || (BlockIo->Media == NULL)) {
    return FALSE;
  }
  Sector  = AllocatePool (32768);
  Entries = AllocatePool (32768);
  if ((Sector == NULL) || (Entries == NULL)) {
    if (Sector != NULL) { FreePool (Sector); }
    if (Entries != NULL) { FreePool (Entries); }
    return FALSE;
  }
  Status = BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, 1, 4096, Sector);
  if (EFI_ERROR (Status) || (CompareMem (Sector, "EFI PART", 8) != 0)) {
    AsciiSPrint (mGptNote, sizeof (mGptNote), "no gpt hdr %r %08x",
                 Status, ReadUnaligned32 ((CONST UINT32 *)Sector));
    goto Done;
  }
  EntryLba   = ReadUnaligned64 ((CONST UINT64 *)(Sector + 0x48));
  EntryCount = ReadUnaligned32 ((CONST UINT32 *)(Sector + 0x50));
  EntrySize  = ReadUnaligned32 ((CONST UINT32 *)(Sector + 0x54));
  if ((EntryCount == 0) || (EntryCount > 128) || (EntrySize < 128) || (EntrySize > 256) ||
      ((UINT64)EntryCount * EntrySize > 32768)) {
    AsciiSPrint (mGptNote, sizeof (mGptNote), "gpt %u x %u", EntryCount, EntrySize);
    goto Done;
  }
  Bytes = ((UINT64)EntryCount * EntrySize + 4095) & ~4095ULL;
  Status = BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, EntryLba, (UINTN)Bytes, Entries);
  if (EFI_ERROR (Status)) {
    AsciiSPrint (mGptNote, sizeof (mGptNote), "gpt ents %r", Status);
    goto Done;
  }

  //
  // Prefer the entry literally named "userdata"; otherwise take the largest
  // non-empty entry, which is what an Android GPT puts userdata in anyway.
  //
  BestLba  = 0;
  BestSize = 0;
  Named    = FALSE;
  for (Index = 0; Index < EntryCount; Index++) {
    CONST UINT8  *Entry = Entries + (UINTN)Index * EntrySize;
    UINT32       Word;

    for (Word = 0; Word < 4; Word++) {
      if (ReadUnaligned32 ((CONST UINT32 *)(Entry + Word * 4)) != 0) {
        break;
      }
    }
    if (Word == 4) {
      continue;
    }
    FirstLba = ReadUnaligned64 ((CONST UINT64 *)(Entry + 0x20));
    LastLba  = ReadUnaligned64 ((CONST UINT64 *)(Entry + 0x28));
    if ((LastLba < FirstLba) || NameIsUserdata (Entry + 0x38)) {
      if ((LastLba >= FirstLba) && NameIsUserdata (Entry + 0x38)) {
        BestLba  = FirstLba;
        Named    = TRUE;
        break;
      }
      continue;
    }
    if ((!Named) && ((LastLba - FirstLba) > BestSize)) {
      BestSize = LastLba - FirstLba;
      BestLba  = FirstLba;
    }
  }
  if (BestLba == 0) {
    AsciiSPrint (mGptNote, sizeof (mGptNote), "gpt %u ents no cand", EntryCount);
    goto Done;
  }
  Status = BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, (EFI_LBA)BestLba, 4096, Probe);
  if (EFI_ERROR (Status)) {
    AsciiSPrint (mGptNote, sizeof (mGptNote), "lba %lu read %r", BestLba, Status);
    goto Done;
  }
  {
    UINT32 Sig0 = ReadUnaligned32 ((CONST UINT32 *)Probe);
    UINT32 Sig1 = ReadUnaligned32 ((CONST UINT32 *)(Probe + 0x20));

    //
    // A writer that treats GPT LBAs as 512-byte sectors while this driver reads
    // 4096-byte blocks lands the image eight times lower. Check that offset too.
    //
    AltLba   = (BestLba * 512) / BlockIo->Media->BlockSize;
    AltSig0  = 0;
    AltSig1  = 0;
    AltNxsb  = FALSE;
    if ((AltLba != 0) && (AltLba != BestLba)) {
      if (!EFI_ERROR (BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId,
                                           (EFI_LBA)AltLba, 4096, Sector))) {
        AltSig0 = ReadUnaligned32 ((CONST UINT32 *)Sector);
        AltSig1 = ReadUnaligned32 ((CONST UINT32 *)(Sector + 0x20));
        AltNxsb = (CompareMem (Sector + 0x20, "NXSB", 4) == 0);
      }
    }
    AsciiSPrint (mGptNote, sizeof (mGptNote), "%a@%lu h%08x alt%lu h%08x",
                 Named ? "ud" : "big", BestLba, Sig0, AltLba, AltSig0);
    if (CompareMem (Probe + 0x20, "NXSB", 4) == 0) {
      *BaseLba = (EFI_LBA)BestLba;
      FreePool (Sector);
      FreePool (Entries);
      return TRUE;
    }
    if (AltNxsb) {
      *BaseLba = (EFI_LBA)AltLba;
      FreePool (Sector);
      FreePool (Entries);
      return TRUE;
    }
    (VOID)Sig1;
    (VOID)AltSig1;
  }

Done:
  FreePool (Sector);
  FreePool (Entries);
  return FALSE;
}

EFI_STATUS
UniXNULocateRootDevice (
  OUT VOID     **BlockIo,
  OUT UINT64   *BaseLba,
  OUT UINT64   *Seg0Bytes,
  OUT UINT64   *TailLba,
  OUT UINT64   *Total,
  IN  BOOLEAN  ForceSplit
  )
{
  EFI_STATUS             Status;
  EFI_HANDLE             *Handles;
  UINTN                  Count;
  UINTN                  Index;
  EFI_BLOCK_IO_PROTOCOL  *Dev;
  EFI_BLOCK_IO_PROTOCOL  *Best;
  EFI_BLOCK_IO_PROTOCOL  *Large;
  UINT8                  *Probe;
  EFI_LBA                Base;
  EFI_LBA                Tail;
  UINT64                 Largest;
  UINT32                 BlockSize;
  UINT64                 BlockCount;
  UINT64                 Bytes;

  *BlockIo   = NULL;
  *BaseLba   = 0;
  *Seg0Bytes = 0;
  *TailLba   = 0;
  *Total     = 0;
  Best   = NULL;
  Large  = NULL;
  Base   = 0;
  Largest = 0;
  mApfsError[0] = '\0';

  Probe = AllocatePool (4096);
  if (Probe == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    FreePool (Probe);
    return Status;
  }
  for (Index = 0; Index < Count; Index++) {
    UINT64 Size;

    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&Dev))) {
      continue;
    }
    if ((Dev->Media == NULL) || !Dev->Media->MediaPresent ||
        (Dev->Media->BlockSize < 512) || (Dev->Media->LastBlock == 0)) {
      continue;
    }
    if (EFI_ERROR (Dev->ReadBlocks (Dev, Dev->Media->MediaId, 0, 4096, Probe))) {
      continue;
    }
    Size = MultU64x32 (Dev->Media->LastBlock + 1, Dev->Media->BlockSize);
    if (Size > Largest) {
      Largest = Size;
      Large   = Dev;
    }
    if (CompareMem (Probe + 0x20, "NXSB", 4) == 0) {
      Best = Dev;
      Base = 0;
      break;
    }
  }
  if (Best == NULL) {
    if (ApfsGptFind (Large, &Base, Probe)) {
      Best = Large;
    } else {
      FreePool (Handles);
      FreePool (Probe);
      return EFI_NOT_FOUND;
    }
  }
  FreePool (Handles);

  BlockSize  = ReadUnaligned32 ((CONST UINT32 *)(Probe + 0x24));
  BlockCount = ReadUnaligned64 ((CONST UINT64 *)(Probe + 0x28));
  FreePool (Probe);
  if (((BlockSize != 4096) && (BlockSize != 16384)) || (BlockCount == 0) ||
      (BlockCount > ((8ULL << 30) / BlockSize))) {
    AsciiSPrint (mApfsError, sizeof (mApfsError), "container %u/%lu", BlockSize, BlockCount);
    return EFI_COMPROMISED_DATA;
  }
  Bytes = BlockCount * BlockSize;
  *Seg0Bytes = (Bytes < UNIXNU_SEG0_BYTES) ? Bytes : UNIXNU_SEG0_BYTES;
  if (Bytes > *Seg0Bytes) {
    UINT64 NeedBlocks = (Bytes + Best->Media->BlockSize - 1) / Best->Media->BlockSize;

    if (!ForceSplit && ((Base + NeedBlocks) <= (Best->Media->LastBlock + 1))) {
      //
      // The container continues on the same device (QEMU, or a single partition
      // large enough): read it in one run.
      //
      *Seg0Bytes = Bytes;
      *TailLba   = 0;
    } else if (ApfsGptFindName (Large, "super", &Tail)) {
      *TailLba = (UINT64)Tail;
      UniXNULog ("apfs split: base=%lu tail=%lu seg0=%lu total=%lu blk=%u last=%lu sameIo=%a",
                 (UINT64)Base, (UINT64)Tail, (UINT64)*Seg0Bytes, (UINT64)Bytes,
                 Best->Media->BlockSize, (UINT64)Best->Media->LastBlock,
                 (Best == Large) ? "yes" : "no");
    } else {
      AsciiSPrint (mApfsError, sizeof (mApfsError), "no super for %u MB tail",
                   (UINT32)((Bytes - *Seg0Bytes) >> 20));
      return EFI_NOT_FOUND;
    }
  }
  *BlockIo = (VOID *)Best;
  *BaseLba = (UINT64)Base;
  *Total   = Bytes;
  return EFI_SUCCESS;
}

CONST CHAR8 *
UniXNUApfsLastError (VOID)
{
  return mApfsError;
}

EFI_STATUS
UniXNUReadApfsPartition (
  OUT VOID   **Buffer,
  OUT UINTN  *Size
  )
{
  EFI_STATUS             Status;
  EFI_HANDLE             *Handles;
  UINTN                  Count;
  UINTN                  Index;
  EFI_BLOCK_IO_PROTOCOL  *BlockIo;
  EFI_BLOCK_IO_PROTOCOL  *Best;
  UINT64                 Largest;
  UINTN                  ReadErrors;
  EFI_BLOCK_IO_PROTOCOL  *Large;
  UINT32                 LargestBlock;
  UINT32                 LargestSig0;
  UINT32                 LargestSig1;
  UINT8                  *Probe;
  UINT32                 BlockSize;
  UINT64                 BlockCount;
  UINT64                 Total;
  UINT64                 Seg0Bytes;
  EFI_LBA                BaseLba;
  EFI_LBA                Seg1Lba;
  UINT8                  *Data;
  UINTN                  Chunk;
  UINTN                  Done;
  UINTN                  Step;
  UINTN                  MediaBlock;
  UINT64                 Checksum;
  UINTN                  Word;

  *Buffer = NULL;
  *Size   = 0;
  Best    = NULL;
  Largest = 0;
  ReadErrors = 0;
  Large      = NULL;
  BaseLba    = 0;
  Seg1Lba    = 0;
  LargestBlock = 0;
  LargestSig0  = 0;
  LargestSig1  = 0;
  mApfsError[0] = 0;
  Probe   = AllocatePool (4096);
  if (Probe == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    FreePool (Probe);
    return Status;
  }

  for (Index = 0; Index < Count; Index++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo))) {
      continue;
    }
    if ((BlockIo->Media == NULL) || !BlockIo->Media->MediaPresent ||
        (BlockIo->Media->BlockSize < 512) || (BlockIo->Media->LastBlock == 0)) {
      continue;
    }
    if (((BlockIo->Media->LastBlock + 1) * (UINT64)BlockIo->Media->BlockSize) < 4096) {
      continue;
    }
    if (EFI_ERROR (BlockIo->ReadBlocks (BlockIo, BlockIo->Media->MediaId, 0, 4096, Probe))) {
      ReadErrors++;
      continue;
    }
    {
      UINT64 Bytes = MultU64x32 (BlockIo->Media->LastBlock + 1, BlockIo->Media->BlockSize);
      if (Bytes > Largest) {
        Largest      = Bytes;
        LargestBlock = BlockIo->Media->BlockSize;
        (VOID)LargestBlock;
        LargestSig0  = ReadUnaligned32 ((CONST UINT32 *)Probe);
        LargestSig1  = ReadUnaligned32 ((CONST UINT32 *)(Probe + 0x20));
        (VOID)LargestSig1;
        Large        = BlockIo;
      }
    }
    if (CompareMem (Probe + 0x20, "NXSB", 4) == 0) {
      Best = BlockIo;
      break;
    }
  }
  FreePool (Handles);
  if (Best == NULL) {
    //
    // No handle carries the container at LBA 0. The phone's PartitionDxe does not
    // publish the userdata partition, so walk the GPT of the largest device and
    // read the container straight out of the partition.
    //
    if (ApfsGptFind (Large, &BaseLba, Probe)) {
      Best = Large;
      UniXNULog ("apfs: gpt container at lba %lu", (UINT64)BaseLba);
    } else {
      AsciiSPrint (mApfsError, sizeof (mApfsError),
                   "%a | %ublk %ubad %uMB hdr%08x",
                   mGptNote, (UINT32)Count, (UINT32)ReadErrors,
                   (UINT32)(Largest >> 20), LargestSig0);
      UniXNULog ("apfs: %a", mApfsError);
      FreePool (Probe);
      return EFI_NOT_FOUND;
    }
  }

  BlockSize  = ReadUnaligned32 ((CONST UINT32 *)(Probe + 0x24));
  BlockCount = ReadUnaligned64 ((CONST UINT64 *)(Probe + 0x28));
  FreePool (Probe);
  if ((BlockSize != 4096) && (BlockSize != 16384)) {
    AsciiSPrint (mApfsError, sizeof (mApfsError), "container block %u", BlockSize);
    return EFI_COMPROMISED_DATA;
  }
  if ((BlockCount == 0) || (BlockCount > ((8ULL << 30) / BlockSize))) {
    AsciiSPrint (mApfsError, sizeof (mApfsError), "container blocks %lu", BlockCount);
    return EFI_COMPROMISED_DATA;
  }
  Total = BlockCount * BlockSize;
  Seg0Bytes = (Total < UNIXNU_SEG0_BYTES) ? Total : UNIXNU_SEG0_BYTES;
  if (Total > Seg0Bytes) {
    if (!ApfsGptFindName (Large, "super", &Seg1Lba)) {
      AsciiSPrint (mApfsError, sizeof (mApfsError), "no super for %u MB tail",
                   (UINT32)((Total - Seg0Bytes) >> 20));
      return EFI_NOT_FOUND;
    }
    UniXNULog ("apfs: tail %u MB from super lba %lu",
               (UINT32)((Total - Seg0Bytes) >> 20), (UINT64)Seg1Lba);
  }

  //
  // 16 KiB alignment matters: the kernel boots with 16 KiB pages, and a
  // 4 KiB-aligned ramdisk took an unclassified kernel abort during mount.
  // AllocatePages gives the real base, so keep it and hand back an aligned
  // pointer; the buffer is released here, not by the caller.
  //
  if (mApfsAllocBase != 0) {
    FreePages ((VOID *)(UINTN)mApfsAllocBase, mApfsAllocPages);
    mApfsAllocBase  = 0;
    mApfsAllocPages = 0;
  }
  mApfsAllocPages = EFI_SIZE_TO_PAGES ((UINTN)Total + 1 + UNIXNU_RAMDISK_ALIGN);
  mApfsAllocBase  = 0;
  Status = gBS->AllocatePages (AllocateAnyPages, EfiLoaderData, mApfsAllocPages, &mApfsAllocBase);
  if (EFI_ERROR (Status)) {
    //
    // The phone's UEFI map only covers the low ~1 GiB; the rest of the DDR is
    // described by the device tree. Add that window to the GCD and retry, the
    // same way DarwinBoot grows memory for the boot window.
    //
    EFI_STATUS  Grow;
    Grow = gDS->AddMemorySpace (EfiGcdMemoryTypeSystemMemory,
                                UNIXNU_HIGH_DDR_BASE, UNIXNU_HIGH_DDR_SIZE,
                                EFI_MEMORY_UC | EFI_MEMORY_UCE | EFI_MEMORY_WC |
                                EFI_MEMORY_WT | EFI_MEMORY_WB);
    if (!EFI_ERROR (Grow) || (Grow == EFI_ALREADY_STARTED)) {
      gDS->SetMemorySpaceAttributes (UNIXNU_HIGH_DDR_BASE, UNIXNU_HIGH_DDR_SIZE, EFI_MEMORY_WB);
      Status = gBS->AllocatePages (AllocateAnyPages, EfiLoaderData, mApfsAllocPages, &mApfsAllocBase);
    }
    if (EFI_ERROR (Status)) {
      AsciiSPrint (mApfsError, sizeof (mApfsError), "ramdisk alloc %u MB: %r",
                   (UINT32)(Total >> 20), Status);
      mApfsAllocPages = 0;
      return EFI_OUT_OF_RESOURCES;
    }
  }
  Data = (UINT8 *)(UINTN)ALIGN_VALUE (mApfsAllocBase, UNIXNU_RAMDISK_ALIGN);
  //
  // Memory added to the GCD at runtime is not mapped by CpuDxe until its
  // attributes are requested; without this the first store into the buffer
  // raises a translation fault.
  //
  gDS->SetMemorySpaceAttributes ((EFI_PHYSICAL_ADDRESS)(UINTN)mApfsAllocBase,
                                 (UINT64)mApfsAllocPages * EFI_PAGE_SIZE,
                                 EFI_MEMORY_WB);
  UniXNULog ("apfs buffer at 0x%lx, %u MB", (UINT64)(UINTN)Data, (UINT32)(Total >> 20));
  ZeroMem (Data, Total + 1);

  //
  // ReadBlocks takes LBAs in *media* blocks. The APFS block size (4 KiB) is what
  // sizes the container, so only request and advance by multiples of the larger of
  // the two; a UFS LUN that reports 512-byte LBAs would otherwise be read from the
  // wrong offset.
  //
  MediaBlock = Best->Media->BlockSize;
  Step = (BlockSize > MediaBlock) ? BlockSize : MediaBlock;
  UniXNULog ("apfs media block %u, container block %u, total %u MB",
             (UINT32)MediaBlock, BlockSize, (UINT32)(Total >> 20));
  Done  = 0;
  Chunk = MIN ((UINTN)(8U << 20), (UINTN)Total) & ~(Step - 1);
  if (Chunk == 0) {
    Chunk = Step;
  }
  while (Done < Total) {
    EFI_BLOCK_IO_PROTOCOL  *Io       = Best;
    EFI_LBA                IoLba     = BaseLba;
    UINT64                 SegBase   = 0;
    UINT64                 SegBytes  = Seg0Bytes;
    UINT64                 OffsetInSeg;
    UINTN                  StepSeg;

    if (Done >= Seg0Bytes) {
      Io       = Large;
      IoLba    = Seg1Lba;
      SegBase  = Seg0Bytes;
      SegBytes = Total - Seg0Bytes;
    }
    OffsetInSeg = Done - SegBase;
    StepSeg = (BlockSize > Io->Media->BlockSize) ? BlockSize : Io->Media->BlockSize;
    if (Chunk > (UINTN)(Total - Done)) {
      Chunk = (UINTN)(Total - Done) & ~(StepSeg - 1);
    }
    if (Chunk > (UINTN)(SegBytes - OffsetInSeg)) {
      Chunk = (UINTN)(SegBytes - OffsetInSeg) & ~(StepSeg - 1);
    }
    if (Chunk == 0) {
      Chunk = StepSeg;
    }
    Status = Io->ReadBlocks (Io, Io->Media->MediaId,
                             (EFI_LBA)(IoLba + OffsetInSeg / Io->Media->BlockSize),
                             Chunk, Data + Done);
    if (EFI_ERROR (Status)) {
      //
      // Vendor block drivers (UFSDxe among them) cap one transfer well below
      // 8 MiB, so shrink the request and retry the same offset rather than
      // losing the whole read.
      //
      if (((Status == EFI_DEVICE_ERROR) || (Status == EFI_BAD_BUFFER_SIZE) ||
           (Status == EFI_INVALID_PARAMETER)) && (Chunk > StepSeg)) {
        UniXNULog ("apfs: %u MB read %r, halving", (UINT32)(Chunk >> 20), Status);
        Chunk = MAX (StepSeg, (Chunk / 2) & ~(StepSeg - 1));
        continue;
      }
      AsciiSPrint (mApfsError, sizeof (mApfsError), "read %r at %u MB (chunk %u MB)",
                   Status, (UINT32)(Done >> 20), (UINT32)(Chunk >> 20));
      FreePages ((VOID *)(UINTN)mApfsAllocBase, mApfsAllocPages);
      mApfsAllocBase  = 0;
      mApfsAllocPages = 0;
      return Status;
    }
    Done += Chunk;
    if ((Done >> 28) != ((Done - Chunk) >> 28)) {
      UniXNULog ("apfs partition at %u MB", (UINT32)(Done >> 20));
    }
  }
  if (Done != Total) {
    FreePages ((VOID *)(UINTN)mApfsAllocBase, mApfsAllocPages);
    mApfsAllocBase  = 0;
    mApfsAllocPages = 0;
    return EFI_VOLUME_CORRUPTED;
  }

  //
  // FNV-1a over 64-bit words. Printing it lets a device photo prove the image in
  // RAM matches the host file byte for byte; the same loop in Python reproduces it.
  //
  Checksum = 0xcbf29ce484222325ULL;
  for (Word = 0; Word + 8 <= (UINTN)Total; Word += 8) {
    Checksum = (Checksum ^ ReadUnaligned64 ((CONST UINT64 *)(Data + Word))) * 0x100000001b3ULL;
  }
  UniXNULog ("apfs read %u bytes cksum 0x%lx", (UINT32)Total, Checksum);

  *Buffer = Data;
  *Size   = (UINTN)Total;
  return EFI_SUCCESS;
}

/**
  Wait for an APFS container to appear in a driver-published RAM buffer.

  The producer is HoujiMsdRamDxe: the host PC writes the image through the USB
  mass storage gadget, so this only has to watch for the container superblock.
  Cache maintenance is write-back + invalidate because the buffer is written by
  the CPU (the gadget copies into it) and read here.
**/
EFI_STATUS
UniXNUAwaitRamImage (
  OUT VOID   **Buffer,
  OUT UINTN  *Size
  )
{
  EFI_STATUS                  Status;
  UNIXNU_RAM_IMAGE_PROTOCOL   *Image;
  UINT8                       *Bytes;
  UINT32                      BlockSize;
  UINT64                      BlockCount;
  UINT64                      Total;
  UINTN                       Seconds;
  UINT64                      Step;
  UINT64                      Chunk;

  *Buffer = NULL;
  *Size   = 0;

  Image  = NULL;
  Status = gBS->LocateProtocol (&gUniXNURamImageProtocolGuid, NULL, (VOID **)&Image);
  if (EFI_ERROR (Status) || (Image == NULL) || (Image->Base == 0) || (Image->Size < EFI_PAGE_SIZE)) {
    UniXNULog ("ram: no published image (%r)", Status);
    return EFI_NOT_FOUND;
  }

  Bytes = (UINT8 *)(UINTN)Image->Base;
  for (Seconds = 0; Seconds < 900; Seconds++) {
    WriteBackInvalidateDataCacheRange (Bytes, EFI_PAGE_SIZE);
    if (CompareMem (Bytes + 0x20, "NXSB", 4) == 0) {
      break;
    }
    if ((Seconds % 10) == 0) {
      UniXNULog ("ram: waiting for the host to start writing, %lu MB seen", Image->BytesWritten >> 20);
    }
    gBS->Stall (1000 * 1000);
  }
  if (Seconds >= 900) {
    UniXNULog ("ram: no APFS superblock after 900 s");
    return EFI_TIMEOUT;
  }

  BlockSize  = ReadUnaligned32 ((CONST UINT32 *)(Bytes + 0x24));
  BlockCount = ReadUnaligned64 ((CONST UINT64 *)(Bytes + 0x28));
  if ((BlockSize != 4096) && (BlockSize != 16384)) {
    return EFI_COMPROMISED_DATA;
  }
  if ((BlockCount == 0) || (BlockCount > (Image->Size / BlockSize))) {
    return EFI_COMPROMISED_DATA;
  }
  Total = BlockCount * BlockSize;

  //
  // The superblock arrives first, so the image is only usable once the host has
  // written every byte of it.
  //
  for (Seconds = 0; Seconds < 1800; Seconds++) {
    if (Image->BytesWritten >= Total) {
      break;
    }
    if ((Seconds % 10) == 0) {
      UniXNULog ("ram: %lu of %lu MB written", Image->BytesWritten >> 20, Total >> 20);
    }
    gBS->Stall (1000 * 1000);
  }
  if (Seconds >= 1800) {
    UniXNULog ("ram: host stopped at %lu MB", Image->BytesWritten >> 20);
    return EFI_TIMEOUT;
  }
  gBS->Stall (2000 * 1000);

  for (Step = 0; Step < Total; Step += Chunk) {
    Chunk = MIN ((UINT64)(64U << 20), Total - Step);
    WriteBackInvalidateDataCacheRange (Bytes + Step, (UINTN)Chunk);
  }

  *Buffer = Bytes;
  *Size   = (UINTN)Total;
  return EFI_SUCCESS;
}
