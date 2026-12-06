/** @file
  RAM-backed block device exported over the DWC3 USB mass storage gadget.

  The point is to let the host PC write a multi-gigabyte root image straight
  into phone RAM: the PC sees one mass-storage device, dd writes the APFS
  container to it, and the boot manager uses that memory as the in-place
  ramdisk. Nothing is written to UFS and no data is erased.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/EFIUsbMsd.h>
#include <Protocol/UniXNURamImage.h>

#define MSD_BLOCK_SIZE  512
// 1.5 GiB: the launchd closure volume is 0x5E2F6000 bytes.
#define MSD_IMAGE_BYTES  0x60000000ULL

#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} MSD_RAM_DEVICE_PATH;
#pragma pack()

STATIC MSD_RAM_DEVICE_PATH  mDevicePath = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      { (UINT8)sizeof (VENDOR_DEVICE_PATH), (UINT8)(sizeof (VENDOR_DEVICE_PATH) >> 8) }
    },
    { 0x2F6B4C19, 0x7A03, 0x4B77, { 0x9B, 0x41, 0x0C, 0xD8, 0x63, 0x5A, 0xEF, 0x24 } }
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
  }
};

STATIC UINT8                       *mRam;
STATIC EFI_BLOCK_IO_MEDIA          mMedia;
STATIC UNIXNU_RAM_IMAGE_PROTOCOL   mRamImage;

STATIC
EFI_STATUS
EFIAPI
MsdRamReset (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MsdRamRead (
  IN  EFI_BLOCK_IO_PROTOCOL  *This,
  IN  UINT32                 MediaId,
  IN  EFI_LBA                Lba,
  IN  UINTN                  BufferSize,
  OUT VOID                   *Buffer
  )
{
  if (BufferSize == 0) {
    return EFI_SUCCESS;
  }
  if ((Buffer == NULL) || (MediaId != mMedia.MediaId)) {
    return EFI_INVALID_PARAMETER;
  }
  if ((BufferSize % MSD_BLOCK_SIZE) != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }
  if ((Lba > mMedia.LastBlock) || ((BufferSize / MSD_BLOCK_SIZE) > (mMedia.LastBlock + 1 - Lba))) {
    return EFI_INVALID_PARAMETER;
  }
  CopyMem (Buffer, mRam + (UINTN)Lba * MSD_BLOCK_SIZE, BufferSize);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MsdRamWrite (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  UINT64  End;

  if (BufferSize == 0) {
    return EFI_SUCCESS;
  }
  if ((Buffer == NULL) || (MediaId != mMedia.MediaId)) {
    return EFI_INVALID_PARAMETER;
  }
  if ((BufferSize % MSD_BLOCK_SIZE) != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }
  if ((Lba > mMedia.LastBlock) || ((BufferSize / MSD_BLOCK_SIZE) > (mMedia.LastBlock + 1 - Lba))) {
    return EFI_INVALID_PARAMETER;
  }
  CopyMem (mRam + (UINTN)Lba * MSD_BLOCK_SIZE, Buffer, BufferSize);
  End = (UINT64)Lba * MSD_BLOCK_SIZE + BufferSize;
  if (End > mRamImage.BytesWritten) {
    mRamImage.BytesWritten = End;
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MsdRamFlush (
  IN EFI_BLOCK_IO_PROTOCOL  *This
  )
{
  return EFI_SUCCESS;
}

STATIC EFI_BLOCK_IO_PROTOCOL  mBlockIo = {
  EFI_BLOCK_IO_PROTOCOL_REVISION,
  &mMedia,
  MsdRamReset,
  MsdRamRead,
  MsdRamWrite,
  MsdRamFlush
};

STATIC
VOID
GrowMemory (
  IN UINT64  Base,
  IN UINT64  End
  )
{
  EFI_STATUS  Status;

  if (End <= Base) {
    return;
  }
  Status = gDS->AddMemorySpace (EfiGcdMemoryTypeSystemMemory, Base, End - Base,
             EFI_MEMORY_UC | EFI_MEMORY_UCE | EFI_MEMORY_WC | EFI_MEMORY_WT | EFI_MEMORY_WB);
  if (!EFI_ERROR (Status) || (Status == EFI_ALREADY_STARTED)) {
    gDS->SetMemorySpaceAttributes (Base, End - Base, EFI_MEMORY_WB);
  }
  DEBUG ((DEBUG_ERROR, "[HOUJI MSD] grow 0x%lx-0x%lx: %r\n", Base, End, Status));
}

EFI_STATUS
EFIAPI
HoujiMsdRamDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_USB_MSD_PROTOCOL       *Msd;
  EFI_PHYSICAL_ADDRESS       Base;
  EFI_HANDLE                 Handle;
  UINT8                      Lun;
  EFI_STATUS                 Status;

  // The 1.5 GiB buffer cannot come from the low DXE heap; grow the high DDR
  // windows first so AllocatePages has somewhere to put it.
  GrowMemory (0x8C0000000ULL, 0x980000000ULL);
  GrowMemory (0x980000000ULL, 0xB00000000ULL);

  // The host writes an APFS container here and the kernel maps it with 16 KiB
  // pages, so the published base must be 16 KiB aligned.
  #define MSD_ALIGN  0x4000
  Base   = 0;
  Status = gBS->AllocatePages (AllocateAnyPages, EfiLoaderData,
                    EFI_SIZE_TO_PAGES ((UINTN)MSD_IMAGE_BYTES + MSD_ALIGN), &Base);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "[HOUJI MSD] cannot allocate 0x%lx: %r\n", MSD_IMAGE_BYTES, Status));
    return Status;
  }
  Base = ALIGN_VALUE (Base, MSD_ALIGN);
  mRam = (UINT8 *)(UINTN)Base;

  mMedia.MediaId            = 51;
  mMedia.MediaPresent       = TRUE;
  mMedia.LogicalPartition   = FALSE;
  mMedia.ReadOnly           = FALSE;
  mMedia.WriteCaching       = FALSE;
  mMedia.BlockSize          = MSD_BLOCK_SIZE;
  mMedia.IoAlign            = 1;
  mMedia.LastBlock          = MSD_IMAGE_BYTES / MSD_BLOCK_SIZE - 1;
  mMedia.LowestAlignedLba   = 0;
  mMedia.LogicalBlocksPerPhysicalBlock = 1;

  mRamImage.Revision      = UNIXNU_RAM_IMAGE_PROTOCOL_REVISION_1;
  mRamImage.Base          = Base;
  mRamImage.Size          = MSD_IMAGE_BYTES;
  mRamImage.BytesWritten  = 0;

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (&Handle,
               &gEfiDevicePathProtocolGuid, &mDevicePath,
               &gEfiBlockIoProtocolGuid, &mBlockIo,
               &gUniXNURamImageProtocolGuid, &mRamImage,
               NULL);
  DEBUG ((DEBUG_ERROR, "[HOUJI MSD] ram disk 0x%lx+%lu: %r\n", Base, MSD_IMAGE_BYTES, Status));
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->LocateProtocol (&gEfiUsbMsdProtocolGuid, NULL, (VOID **)&Msd);
  if (EFI_ERROR (Status) || (Msd == NULL)) {
    DEBUG ((DEBUG_ERROR, "[HOUJI MSD] no USB MSD protocol: %r\n", Status));
    return EFI_UNSUPPORTED;
  }

  Lun = 0;
  if (!EFI_ERROR (Msd->QueryMaxLun (Msd, &Lun))) {
    DEBUG ((DEBUG_ERROR, "[HOUJI MSD] max lun %u\n", (UINT32)Lun));
  }
  Status = Msd->AssignBlkIoHandle (Msd, &mBlockIo, 0);
  DEBUG ((DEBUG_ERROR, "[HOUJI MSD] assign lun0: %r\n", Status));
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = Msd->StartDevice (Msd);
  DEBUG ((DEBUG_ERROR, "[HOUJI MSD] start device: %r\n", Status));
  return EFI_SUCCESS;
}
