/** @file
  Read-only, identity-checked Android ramdisk in houji's reserved Kernel RAM.
  Block I/O callbacks adapted from GiuliaInitrdDxe/ShengBootMemoryDxe.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Pi/PiDxeCis.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/GraphicsOutput.h>
#include "PayloadIdentity.h"
#include "Sdk/C/LzmaDec.h"
VOID HoujiWifiInstall (VOID);
#define RAM_BLOCK_SIZE 512
#define HOUJI_SCAN_START 0xA8000000ULL
// The ABL stages the ramdisk here and 0xB8000000 is the end of the window it keeps.
// Addresses above it are either not RAM or hypervisor-protected on houji.
#define HOUJI_SCAN_END   0xB8000000ULL
// The ABL copies only its 256 MiB staging window out of the download buffer; the rest of the
// fastboot image stays in the low download buffer, so scan that too.
// High DDR chunk the phone DT lists as OS memory. The UEFI memory map does not describe it;
// GrowMemory() adds and maps it so unpack buffers and the owned window can live there.
#define HOUJI_HIGH_DDR_BASE  0x980000000ULL
#define HOUJI_HIGH_DDR_SIZE  0x180000000ULL
// OS RAM tail past the ABL's 1 GiB UEFI map (still real RAM in the device tree).
#define HOUJI_OS_TAIL_BASE   0xBE6A0000ULL
#define HOUJI_OS_TAIL_END    0xD8000000ULL
// Pre-lit splash framebuffer the shim fills (1200x2670, 32 bpp).
#define HOUJI_FB_BASE   0xFC400000ULL
#define HOUJI_FB_PIXELS (1200ULL * 2670ULL)
STATIC_ASSERT (HOUJI_PAYLOAD_BYTES <= HOUJI_SCAN_END - HOUJI_SCAN_START, "payload fits reservation");
STATIC_ASSERT (HOUJI_PAYLOAD_BYTES % RAM_BLOCK_SIZE == 0, "sector aligned");
// The phone bootloader refuses downloads above 768 MiB, so the payload FAT ships LZMA-packed:
// "HOUJILZ1", u64 FAT bytes, u64 LZMA stream bytes, then a standard LZMA-alone stream.
#define HOUJI_LZMA_MAGIC       "HOUJILZ1"
#define HOUJI_LZMA_HEADER      24
#define HOUJI_LZMA_ALONE       13
#define HOUJI_MAX_LOGICAL      (4ULL << 30)
#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  EFI_DEVICE_PATH_PROTOCOL    End;
} RAM_BLOCK_DEVICE_PATH;
#pragma pack()

STATIC RAM_BLOCK_DEVICE_PATH  mDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { (UINT8)sizeof (VENDOR_DEVICE_PATH), (UINT8)(sizeof (VENDOR_DEVICE_PATH) >> 8) } },
    { 0xC392B5B7, 0xD8F1, 0x4B80, { 0x88, 0x5A, 0xC4, 0x65, 0x00, 0xF7, 0xD8, 0x36 } }
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC UINT8                    *mRamBase;
STATIC EFI_BLOCK_IO_MEDIA       mMedia;

STATIC
EFI_STATUS
EFIAPI
RamBlockReset (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
RamBlockRead (
  IN  EFI_BLOCK_IO_PROTOCOL  *This,
  IN  UINT32                 MediaId,
  IN  EFI_LBA                Lba,
  IN  UINTN                  BufferSize,
  OUT VOID                   *Buffer
  )
{
  if (BufferSize == 0) { return EFI_SUCCESS; }

  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (MediaId != mMedia.MediaId) {
    return EFI_MEDIA_CHANGED;
  }

  if ((BufferSize % RAM_BLOCK_SIZE) != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }

  if ((Lba > mMedia.LastBlock) || ((BufferSize / RAM_BLOCK_SIZE) > (mMedia.LastBlock + 1 - Lba))) {
    return EFI_INVALID_PARAMETER;
  }

  CopyMem (Buffer, mRamBase + Lba * RAM_BLOCK_SIZE, BufferSize);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
RamBlockWrite (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  return EFI_WRITE_PROTECTED;
}

STATIC
EFI_STATUS
EFIAPI
RamBlockFlush (
  IN EFI_BLOCK_IO_PROTOCOL  *This
  )
{
  return EFI_SUCCESS;
}

STATIC EFI_BLOCK_IO_PROTOCOL  mBlockIo = {
  EFI_BLOCK_IO_PROTOCOL_REVISION,
  &mMedia,
  RamBlockReset,
  RamBlockRead,
  RamBlockWrite,
  RamBlockFlush
};

STATIC
BOOLEAN
LooksLikePayloadFAT (
  IN CONST UINT8  *Sector,
  IN UINT64       Bytes
  )
{
  return (BOOLEAN)((Sector[510] == 0x55) && (Sector[511] == 0xAA) &&
    (ReadUnaligned16 ((CONST UINT16 *)(Sector + 11)) == RAM_BLOCK_SIZE) &&
    (CompareMem (Sector + 82, "FAT32   ", 8) == 0) &&
    (CompareMem (Sector + 71, "HOUJIXNU   ", 11) == 0) &&
    ((UINT64)ReadUnaligned32 ((CONST UINT32 *)(Sector + 32)) * RAM_BLOCK_SIZE == Bytes));
}

STATIC VOID *
EFIAPI
HoujiLzAlloc (
  ISzAllocPtr  P,
  size_t       Size
  )
{
  VOID  *Buffer = NULL;

  if (EFI_ERROR (gBS->AllocatePool (EfiLoaderData, Size, &Buffer))) {
    return NULL;
  }
  return Buffer;
}

STATIC VOID
EFIAPI
HoujiLzFree (
  ISzAllocPtr  P,
  VOID         *Address
  )
{
  if (Address != NULL) {
    gBS->FreePool (Address);
  }
}

STATIC CONST ISzAlloc  mHoujiLzAlloc = { HoujiLzAlloc, HoujiLzFree };

STATIC
EFI_STATUS
UnpackPayload (
  IN  UINT8   *Container,
  OUT UINT8   **Fat,
  OUT UINT64  *FatBytes
  )
{
  UINT64              Logical;
  UINT64              Stream;
  EFI_PHYSICAL_ADDRESS Buffer = 0;
  UINTN               Pages;
  SizeT               DestLen;
  SizeT               SrcLen;
  ELzmaStatus         LzmaStatus;
  SRes                Result;

  Stream = ReadUnaligned64 ((CONST UINT64 *)(Container + 16));
  // The builder pads the container to a 512-byte sector, so allow up to one sector of slack.
  if ((Stream == 0) || (HOUJI_PAYLOAD_BYTES < HOUJI_LZMA_HEADER + Stream) ||
      (HOUJI_PAYLOAD_BYTES >= HOUJI_LZMA_HEADER + Stream + RAM_BLOCK_SIZE)) {
    return EFI_COMPROMISED_DATA;
  }
  Logical = ReadUnaligned64 ((CONST UINT64 *)(Container + 8));
  if ((Logical == 0) || (Logical > HOUJI_MAX_LOGICAL) || (Logical % RAM_BLOCK_SIZE != 0) ||
      (Stream <= HOUJI_LZMA_ALONE) || (Stream > HOUJI_PAYLOAD_BYTES - HOUJI_LZMA_HEADER)) {
    return EFI_COMPROMISED_DATA;
  }
  Pages = EFI_SIZE_TO_PAGES ((UINTN)Logical);
  if (EFI_ERROR (gBS->AllocatePages (AllocateAnyPages, EfiLoaderData, Pages, &Buffer))) {
    DEBUG ((DEBUG_ERROR, "[HOUJI INITRD] cannot allocate 0x%lx bytes for the unpacked payload\n", Logical));
    return EFI_OUT_OF_RESOURCES;
  }
  DestLen = (SizeT)Logical;
  SrcLen = (SizeT)(Stream - HOUJI_LZMA_ALONE);
  Result = LzmaDecode (
             (Byte *)(UINTN)Buffer,
             &DestLen,
             (CONST Byte *)(Container + HOUJI_LZMA_HEADER + HOUJI_LZMA_ALONE),
             &SrcLen,
             (CONST Byte *)(Container + HOUJI_LZMA_HEADER),
             LZMA_PROPS_SIZE,
             LZMA_FINISH_END,
             &LzmaStatus,
             &mHoujiLzAlloc);
  if ((Result != SZ_OK) || (DestLen != (SizeT)Logical)) {
    DEBUG ((DEBUG_ERROR, "[HOUJI INITRD] LZMA failed %d decoded 0x%lx of 0x%lx\n",
            Result, (UINT64)DestLen, Logical));
    return EFI_COMPROMISED_DATA;
  }
  *Fat = (UINT8 *)(UINTN)Buffer;
  *FatBytes = Logical;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
MountPayload (
  UINT8   *Sector,
  UINT64  Bytes
  )
{
  EFI_HANDLE Handle = NULL;
  mRamBase = Sector;
  mMedia.MediaId = 29;
  mMedia.MediaPresent = TRUE;
  mMedia.ReadOnly = TRUE;
  mMedia.BlockSize = RAM_BLOCK_SIZE;
  mMedia.IoAlign = 1;
  mMedia.LastBlock = Bytes / RAM_BLOCK_SIZE - 1;
  return gBS->InstallMultipleProtocolInterfaces (&Handle,
    &gEfiDevicePathProtocolGuid, &mDevicePath,
    &gEfiBlockIoProtocolGuid, &mBlockIo, NULL);
}

STATIC EFI_STATUS
TryPayloadAt (UINT8 *Sector, UINT64 At)
{
  UINT8 *Fat;
  UINT64 Bytes;
  UINT64 FatBytes;
  UINT32 Crc;
  EFI_PHYSICAL_ADDRESS Reserve;
  EFI_STATUS Status;

  if (CompareMem (Sector, HOUJI_LZMA_MAGIC, 8) == 0) {
    // LZMA-packed payload: pin the staging range first so neither the unpack buffer nor the
    // owned window can be placed over the compressed bytes.
    Reserve = At;
    Status = gBS->AllocatePages (AllocateAddress, EfiLoaderData,
                   EFI_SIZE_TO_PAGES ((UINTN)HOUJI_PAYLOAD_BYTES), &Reserve);
    DEBUG ((DEBUG_ERROR, "[HOUJI INITRD] packed payload at 0x%lx bytes=0x%lx reserve=%r\n",
            At, HOUJI_PAYLOAD_BYTES, Status));
    Status = gBS->CalculateCrc32 (Sector, (UINTN)HOUJI_PAYLOAD_BYTES, &Crc);
    if (EFI_ERROR (Status)) { return Status; }
    if (Crc != HOUJI_PAYLOAD_CRC32) {
      DEBUG ((DEBUG_ERROR, "[HOUJI INITRD] packed CRC rejected at 0x%lx: %08x\n", At, Crc));
      return EFI_NOT_FOUND;
    }
    Status = UnpackPayload (Sector, &Fat, &FatBytes);
    if (EFI_ERROR (Status)) { return Status; }
    if (!LooksLikePayloadFAT (Fat, FatBytes)) { return EFI_COMPROMISED_DATA; }
    Status = MountPayload (Fat, FatBytes);
    DEBUG ((DEBUG_ERROR, "[HOUJI INITRD] packed FAT at 0x%lx unpacked=0x%lx read-only: %r\n",
            At, FatBytes, Status));
    return Status;
  }
  if (!LooksLikePayloadFAT (Sector, HOUJI_PAYLOAD_BYTES)) { return EFI_NOT_FOUND; }
  Bytes = (UINT64)ReadUnaligned32 ((CONST UINT32 *)(Sector + 32)) * RAM_BLOCK_SIZE;
  if (Bytes != HOUJI_PAYLOAD_BYTES) { return EFI_NOT_FOUND; }
  Status = gBS->CalculateCrc32 (Sector, (UINTN)Bytes, &Crc);
  if (EFI_ERROR (Status)) { return Status; }
  if (Crc != HOUJI_PAYLOAD_CRC32) {
    DEBUG ((DEBUG_ERROR, "[HOUJI INITRD] CRC rejected at 0x%lx: %08x\n", At, Crc));
    return EFI_NOT_FOUND;
  }
  Status = MountPayload (Sector, Bytes);
  DEBUG ((DEBUG_ERROR, "[HOUJI INITRD] FAT at 0x%lx size=0x%lx read-only: %r\n", At, Bytes, Status));
  return Status;
}

STATIC EFI_STATUS
ScanForPayload (UINT64 Start, UINT64 End, BOOLEAN FatToo)
{
  UINT64     At;
  UINT8      *Sector;
  EFI_STATUS Status;

  if ((End <= Start) || (End - Start < HOUJI_PAYLOAD_BYTES)) { return EFI_NOT_FOUND; }
  for (At = Start; At <= End - HOUJI_PAYLOAD_BYTES; At += RAM_BLOCK_SIZE) {
    Sector = (UINT8 *)(UINTN)At;
    if (CompareMem (Sector, HOUJI_LZMA_MAGIC, 8) == 0) {
      Status = TryPayloadAt (Sector, At);
      if (Status != EFI_NOT_FOUND) { return Status; }
    } else if (FatToo && LooksLikePayloadFAT (Sector, HOUJI_PAYLOAD_BYTES)) {
      Status = TryPayloadAt (Sector, At);
      if (Status != EFI_NOT_FOUND) { return Status; }
    }
  }
  return EFI_NOT_FOUND;
}

STATIC VOID
GrowMemory (UINT64 Base, UINT64 End)
{
  EFI_STATUS Status;

  if (End <= Base) { return; }
  // Capabilities must include UC: USB/XHCI DMA buffers call
  // SetMemorySpaceAttributes(EFI_MEMORY_UC) and the GCD rejects anything the
  // range was not registered as capable of.
  Status = gDS->AddMemorySpace (EfiGcdMemoryTypeSystemMemory, Base, End - Base,
             EFI_MEMORY_UC | EFI_MEMORY_UCE | EFI_MEMORY_WC | EFI_MEMORY_WT | EFI_MEMORY_WB);
  if (!EFI_ERROR (Status) || (Status == EFI_ALREADY_STARTED)) {
    gDS->SetMemorySpaceAttributes (Base, End - Base, EFI_MEMORY_WB);
  }
  DEBUG ((DEBUG_ERROR, "[HOUJI INITRD] grow 0x%lx-0x%lx: %r\n", Base, End, Status));
}

STATIC CONST struct {
  UINT64 Base;
  UINT64 End;
} mDdrRanges[] = {
  { 0x880000000ULL, 0x8AF900000ULL },
  { 0x8B0000000ULL, 0x8B7F00000ULL },
  { 0x8C0000000ULL, 0x980000000ULL },
  { 0x980000000ULL, 0xB00000000ULL },
  { HOUJI_OS_TAIL_BASE, HOUJI_OS_TAIL_END },
};

EFI_STATUS EFIAPI
HoujiInitrdDxeEntry (EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
  UINTN      Index;
  EFI_STATUS Status;

  HoujiWifiInstall ();
  DEBUG ((DEBUG_ERROR, "[HOUJI INITRD core63-screen-log] scan 0x%lx-0x%lx; bytes=0x%x crc=%08x\n",
          HOUJI_SCAN_START, HOUJI_SCAN_END, HOUJI_PAYLOAD_BYTES, HOUJI_PAYLOAD_CRC32));
  // Only mapped RAM; no MMIO or UFS writes. Grow the DDR window first, then look for the
  // container in the fastboot download buffer before the truncated ramdisk staging area.
  for (Index = 0; Index < sizeof (mDdrRanges) / sizeof (mDdrRanges[0]); Index++) {
    GrowMemory (mDdrRanges[Index].Base, mDdrRanges[Index].End);
  }
  //
  // Only the low ramdisk staging window is guaranteed readable: the fastboot
  // download buffer at 0x80100000 is hypervisor-protected (synchronous external
  // abort on the first read) and high DDR is only added for allocations, not safe
  // to sweep 512 bytes at a time.
  //
  Status = ScanForPayload (HOUJI_SCAN_START, HOUJI_SCAN_END, TRUE);
  if (Status == EFI_NOT_FOUND) {
    DEBUG ((DEBUG_ERROR, "[HOUJI INITRD] payload not found; no XNU handoff\n"));
  }
  return Status;
}
