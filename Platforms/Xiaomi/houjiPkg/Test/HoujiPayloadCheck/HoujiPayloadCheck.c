/** Read-only payload CRC qualification. */
#include <Uefi.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#include <Library/UefiLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/MemoryAllocationLib.h>
typedef struct { CHAR16 *Path; UINTN Size; UINT32 Crc; } CHECK;
STATIC CHECK mChecks[] = {
  { L"\\EFI\\UniXNU\\Payloads\\kernel.macho", 57618432, 0x5594c751U },
  { L"\\EFI\\UniXNU\\Payloads\\kernel.macho.adt", 16996, 0x69d22510U },
  { L"\\EFI\\UniXNU\\unixnu.toml", 1425, 0xa08ac6d4U },
  { L"\\EFI\\UniXNU\\Payloads\\scratch-apfs.raw", 100663296, 0xdc61b6dbU },
  { L"\\EFI\\UniXNU\\Payloads\\kernel.macho.trustcache", 67816, 0x1b0a7d15U },
};
EFI_STATUS EFIAPI UefiMain(EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable) {
  EFI_STATUS S; EFI_LOADED_IMAGE_PROTOCOL *Loaded; EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
  EFI_FILE_PROTOCOL *Root=NULL, *File=NULL; VOID *Data=NULL; UINTN I, Got, Failed=0; UINT32 Crc;
  (VOID)SystemTable;
  Print(L"\nHOUJI-CHECK: v29 natural dyld continuation 20261102\nRead-only file check; no kernel execution.\n");
  S=gBS->HandleProtocol(Image,&gEfiLoadedImageProtocolGuid,(VOID **)&Loaded);
  if (EFI_ERROR(S)) { goto Done; }
  S=gBS->HandleProtocol(Loaded->DeviceHandle,&gEfiSimpleFileSystemProtocolGuid,(VOID **)&Fs);
  if (EFI_ERROR(S)) { goto Done; }
  S=Fs->OpenVolume(Fs,&Root); if (EFI_ERROR(S)) { goto Done; }
  for (I=0; I<sizeof(mChecks)/sizeof(mChecks[0]); I++) {
    S=Root->Open(Root,&File,mChecks[I].Path,EFI_FILE_MODE_READ,0);
    if (!EFI_ERROR(S)) {
      Data=AllocatePool(mChecks[I].Size+1);
      if (Data==NULL) { S=EFI_OUT_OF_RESOURCES; }
      else {
        Got=mChecks[I].Size+1; S=File->Read(File,&Got,Data);
        if (!EFI_ERROR(S) && Got!=mChecks[I].Size) { S=EFI_BAD_BUFFER_SIZE; }
        if (!EFI_ERROR(S)) {
          S=gBS->CalculateCrc32(Data,Got,&Crc);
          if (!EFI_ERROR(S) && Crc!=mChecks[I].Crc) { S=EFI_CRC_ERROR; }
        }
      }
    }
    Print(L"HOUJI-CHECK: %s %s (%r)\n",EFI_ERROR(S)?L"FAIL":L"PASS",mChecks[I].Path,S);
    if (EFI_ERROR(S)) { Failed++; }
    if (Data!=NULL) { FreePool(Data); Data=NULL; }
    if (File!=NULL) { File->Close(File); File=NULL; }
  }
  S=Failed?EFI_CRC_ERROR:EFI_SUCCESS;
Done:
  if (Root!=NULL) { Root->Close(Root); }
  Print(L"HOUJI-CHECK: RESULT %s (%r)\nReturns to menu in 15 seconds.\n",EFI_ERROR(S)?L"FAIL":L"PASS",S);
  gBS->Stall(15000000); return S;
}
