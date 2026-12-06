_Head:
  adr   x1, _Payload
  b     _Start

#if REQUIRES_KERNEL_HEADER == 1
_StackBase:
  .quad FD_BASE
_StackSize:
  .quad FD_SIZE
  .quad 0
  .quad 0
  .quad 0
  .quad 0
  .ascii "ARM\x64"
  .long 0
#endif

/* TEST25: copy the FD to its LINKED base 0xA2D00000 (houji.toml uefi_fd.base),
   cache-maintain the full 3 MiB, then jump to 0xA2D00000.
   Root cause fixed: tests 18-24 copied to 0xA7000000 (stock uefi.img ELF base),
   but SecEntry literal = 0xA2D01C38 only resolves correctly at 0xA2D00000. */
_Start:
  mov   x20, #0xFC40
  lsl   x20, x20, #16

  /* Green */
  mov   w21, #0xFF00
  movk  w21, #0xFF00, lsl #16
  bl    _FillFrame
  bl    _Delay

  /* Cyan */
  mov   w21, #0xFF00
  movk  w21, #0xFFFF, lsl #16
  bl    _FillFrame
  bl    _Delay

  /* Yellow */
  mov   w21, #0xFF00
  movk  w21, #0xFFFF, lsl #16
  bl    _FillFrame
  bl    _Delay

  /* Red: copy begins. */
  mov   w21, #0xFFFF0000
  bl    _FillFrame
  dsb   sy
  isb

  /* Copy the complete 0x300000-byte UEFI FD to 0xA2D00000. */
  mov   x7, #0xA2D0
  lsl   x7, x7, #16
  adr   x8, _Payload
  mov   x9, #0x30000
1:
  ldp   x10, x11, [x8], #16
  stp   x10, x11, [x7], #16
  subs  x9, x9, #1
  b.ne  1b
  dsb   sy

  /* Data cache clean (dc cvau) over 0x300000 / 64 = 0xC000 lines. */
  mov   x7, #0xA2D0
  lsl   x7, x7, #16
  mov   x9, #0xC000
2:
  dc    cvau, x7
  add   x7, x7, #64
  subs  x9, x9, #1
  b.ne  2b
  dsb   sy

  /* Instruction cache invalidate (ic ivau) over the same 3 MiB. */
  mov   x7, #0xA2D0
  lsl   x7, x7, #16
  mov   x9, #0xC000
3:
  ic    ivau, x7
  add   x7, x7, #64
  subs  x9, x9, #1
  b.ne  3b
  dsb   sy
  isb

  /* White: copy + cache maintenance at 0xA2D00000 completed. */
  mov   w21, #0xFFFFFFFF
  bl    _FillFrame
  bl    _Delay

  /* Purple: final marker, then jump into the FD at its linked base. */
  mov   w21, #0xFF
  movk  w21, #0xFF80, lsl #16
  bl    _FillFrame
  dsb   sy
  isb

  /* Jump to FD entry 0xA2D00000. x0 keeps the DTB pointer from ABL. */
  mov   x5, #0xA2D0
  lsl   x5, x5, #16
  br    x5

4:
  wfe
  b     4b

_FillFrame:
  mov   x22, x20
  mov   x23, #0xE3A0
  movk  x23, #0x30, lsl #16
5:
  str   w21, [x22], #4
  subs  x23, x23, #1
  b.ne  5b
  dsb   sy
  isb
  ret

_Delay:
  mov   x24, #0x5F5E
  movk  x24, #0x1000, lsl #16
6:
  subs  x24, x24, #1
  b.ne  6b
  ret

.text
.align 4
_Payload:
