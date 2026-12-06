// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <AsmMacroLib.h>

ASM_FUNC(DarwinCurrentEl)
  mrs x0, CurrentEL
  ret

// This blob is copied into the owned RAM window and installed as VBAR_EL1.
// It catches an exception that happens before XNU installs LowExceptionVectorBase.
  .align 11
  .globl DarwinDiagStart
DarwinDiagStart:
  .rept 16
  b DarwinDiagException
  .space 124
  .endr

DarwinDiagException:
  msr daifset, #15
  adr x16, DarwinDiagContext
  ldr x14, [x16]
  ldr x15, [x16, #8]
  lsr x9, x15, #5
  bic x9, x9, #7
  add x11, x14, x9
  lsr x10, x9, #3
  mov w12, #0xffff
  movk w12, #0xffff, lsl #16
1:
  stp w12, w12, [x11], #8
  subs x10, x10, #1
  b.ne 1b
  dsb sy
  // Save the first exception registers in the context area for later reads.
  mrs x0, esr_el1
  str x0, [x16, #32]
  mrs x0, elr_el1
  str x0, [x16, #40]
  mrs x0, far_el1
  str x0, [x16, #48]
2:
  wfe
  b 2b

  .balign 16
  .globl DarwinDiagContext
DarwinDiagContext:
  .space 64
  .globl DarwinDiagEnd
DarwinDiagEnd:
  nop

// x0=boot args, x1=entry, x2=owned base, x3=owned size,
// x4=framebuffer base, x5=framebuffer bytes, x6=diagnostic vector base.
ASM_FUNC(DarwinEnter)
  mov x16, x6
  msr daifset, #15
  msr vbar_el1, x16
  isb
  mov x14, x4
  mov x15, x5
  cbz x14, 2f
  mov w12, #0xff00
  movk w12, #0xff00, lsl #16
  lsr x9, x15, #6
  lsr x10, x9, #3
  mov x11, x14
1:
  stp w12, w12, [x11], #8
  subs x10, x10, #1
  b.ne 1b
  dsb sy
2:
  add x5, x2, x3
  mrs x6, ctr_el0
  ubfx x6, x6, #16, #4
  mov x7, #4
  lsl x6, x7, x6
  sub x7, x6, #1
  bic x4, x2, x7
  dsb sy
3:
  dc civac, x4
  add x4, x4, x6
  cmp x4, x5
  b.lo 3b
  dsb sy
  cbz x14, 4f
  mov w12, #0x00ff
  movk w12, #0xff00, lsl #16
  lsr x9, x15, #6
  lsr x10, x9, #3
  add x11, x14, x9
5:
  stp w12, w12, [x11], #8
  subs x10, x10, #1
  b.ne 5b
  dsb sy
4:
  ic iallu
  dsb sy
  isb
  mrs x4, sctlr_el1
  bic x4, x4, #1
  bic x4, x4, #4
  bic x4, x4, #0x1000
  msr sctlr_el1, x4
  isb
  tlbi vmalle1
  dsb sy
  isb
  cbz x14, 6f
  mov w12, #0x00ff
  movk w12, #0xffff, lsl #16
  lsr x9, x15, #6
  lsr x10, x9, #3
  add x11, x14, x9
  mov x8, #2
  mul x9, x9, x8
  add x11, x11, x9
7:
  stp w12, w12, [x11], #8
  subs x10, x10, #1
  b.ne 7b
  dsb sy
6:
  br x1
