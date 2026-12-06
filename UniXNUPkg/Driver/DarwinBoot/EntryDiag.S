// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <AsmMacroLib.h>

// Entire block is copied into the owned RAM window. All references are PC-relative.
  .balign 2048
ASM_FUNC(DarwinDiagBlobStart)
  .rept 16
  b DarwinDiagException
  .space 124
  .endr

ASM_FUNC(DarwinDiagException)
  msr daifset, #15
  adr x16, DarwinDiagContext
  stp x0, x1, [x16, #128]
  stp x20, x21, [x16, #144]
  stp x22, x23, [x16, #160]
  stp x24, x25, [x16, #176]
  mrs x0, esr_el1
  str x0, [x16, #48]
  mrs x0, elr_el1
  str x0, [x16, #56]
  mrs x0, far_el1
  str x0, [x16, #64]
  mrs x0, spsr_el1
  str x0, [x16, #72]
  mrs x0, sctlr_el1
  str x0, [x16, #80]
  mrs x1, vbar_el1
  str x1, [x16, #88]
  mrs x1, tcr_el1
  str x1, [x16, #96]
  mrs x1, ttbr0_el1
  str x1, [x16, #104]
  mrs x1, ttbr1_el1
  str x1, [x16, #112]
  bic x0, x0, #1
  bic x0, x0, #4
  bic x0, x0, #0x1000
  dsb sy
  msr sctlr_el1, x0
  isb
  tlbi vmalle1
  dsb sy
  isb
  adr x19, DarwinDiagContext
  ldr x20, [x19]
  cbz x20, DiagHalt
  ldr x21, [x19, #8]
  ldr x22, [x19, #16]
  ldr x23, [x19, #24]
  lsr x23, x23, #3
  mov x24, #0
  adr x25, DiagMessages
DiagNextLine:
  ldrh w0, [x25]
  cbz w0, DiagHalt
  // First 2 bytes hold context offset, then an ASCII label with a 16-digit value.
  add x26, x25, #2
  cmp w0, #255
  b.eq DiagNoNumber
  ldr x0, [x19, x0]
  add x1, x26, #9
  bl DiagHex
DiagNoNumber:
  mov x0, x26
  mov x1, x24
  bl DiagLine
  add x24, x24, #1
  add x25, x25, #34
  cmp x24, #11
  b.lo DiagNextLine
DiagHalt:
  dsb sy
  wfe
  b DiagHalt

// x0=value, x1=16-byte ASCII destination.
DiagHex:
  mov x2, #60
1:
  lsr x3, x0, x2
  and w3, w3, #15
  cmp w3, #10
  add w4, w3, #48
  add w5, w3, #55
  csel w3, w4, w5, lo
  strb w3, [x1], #1
  subs x2, x2, #4
  b.ge 1b
  ret

// x0=ASCII string, x1=line. Scale 3, 6x14 cells, framebuffer BGRA.
// x19..x26 are preserved without using a stack.
DiagLine:
  mov x8, x0
  mov x7, #42
  madd x7, x1, x7, x23
  mul x7, x7, x21
  add x7, x7, x20
  adr x6, DiagFontRows
  mov w5, #0
DiagChar:
  ldrb w0, [x8], #1
  cbz w0, DiagLineDone
  cmp w0, #127
  b.hi DiagLineDone
  mov w1, #12
  madd x0, x0, x1, x6
  mov x2, #0
DiagPixelY:
  mov x3, #0
  mov x4, #3
  udiv x9, x2, x4
  cmp x9, #12
  b.hs DiagBlankRow
  ldrb w10, [x0, x9]
  b DiagPixelX
DiagBlankRow:
  mov w10, #0
DiagPixelX:
  udiv x9, x3, x4
  lsr w11, w10, w9
  and w11, w11, #1
  neg w11, w11
  madd x12, x2, x21, x7
  add x12, x12, x5, lsl #2
  str w11, [x12, x3, lsl #2]
  add x3, x3, #1
  cmp x3, #18
  b.lo DiagPixelX
  add x2, x2, #1
  cmp x2, #42
  b.lo DiagPixelY
  add w5, w5, #18
  sub x9, x22, #18
  cmp x5, x9
  b.lo DiagChar
DiagLineDone:
  dsb sy
  ret

  .balign 16
ASM_FUNC(DarwinDiagContext)
  .space 256
DiagMessages:
  .hword 255
  .asciz "HOUJI D3: EARLY EXCEPTION"
  .space 6
  .hword 32
  .asciz "STAGE    0000000000000000"
  .space 6
  .hword 48
  .asciz "ESR      0000000000000000"
  .space 6
  .hword 56
  .asciz "ELR      0000000000000000"
  .space 6
  .hword 64
  .asciz "FAR      0000000000000000"
  .space 6
  .hword 72
  .asciz "SPSR     0000000000000000"
  .space 6
  .hword 80
  .asciz "SCTLR    0000000000000000"
  .space 6
  .hword 88
  .asciz "VBAR     0000000000000000"
  .space 6
  .hword 96
  .asciz "TCR      0000000000000000"
  .space 6
  .hword 104
  .asciz "TTBR0    0000000000000000"
  .space 6
  .hword 112
  .asciz "TTBR1    0000000000000000"
  .space 6
  .hword 0
  .balign 16
DiagFontRows:
#include "DiagFontRows.inc"
ASM_FUNC(DarwinDiagBlobEnd)
  nop
