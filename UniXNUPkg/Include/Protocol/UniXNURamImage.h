/** @file
  RAM image published by a platform driver (initrd = "@ram").

  Copyright (c) 2026, UniXNU contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef _UNIXNU_RAM_IMAGE_PROTOCOL_H_
#define _UNIXNU_RAM_IMAGE_PROTOCOL_H_

#define UNIXNU_RAM_IMAGE_PROTOCOL_REVISION_1  1

typedef struct {
  UINT32     Revision;
  /// Physical base of the image buffer. It must stay valid across
  /// ExitBootServices because the kernel may use it as an in-place ramdisk.
  EFI_PHYSICAL_ADDRESS    Base;
  /// Capacity of the buffer in bytes.
  UINT64                  Size;
  /// Highest byte offset written so far, maintained by the producer.
  UINT64                  BytesWritten;
} UNIXNU_RAM_IMAGE_PROTOCOL;

extern EFI_GUID  gUniXNURamImageProtocolGuid;

#endif
