// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <AsmMacroLib.h>

ASM_FUNC(DarwinCurrentEl)
  mrs x0, CurrentEL
  ret

// This blob is copied into the owned RAM window and installed as VBAR_EL1.
// It catches an exception that happens before XNU installs LowExceptionVectorBase.
  // The copied blob and its spare L2 table need the same 4K alignment.
  .align 12
  .globl DarwinDiagStart
DarwinDiagStart:
  .set .Lvector_slot, 0
  .rept 16
  mov x17, #.Lvector_slot
  b DarwinDiagException
  .space 120
  .set .Lvector_slot, .Lvector_slot + 1
  .endr

  .globl DarwinDiagException
DarwinDiagException:
  msr daifset, #15
  adr x16, DarwinDiagContext
  // Keep the first exception even if a diagnostic access itself faults.
  ldr x8, [x16, #128]
  cbz x8, .Lfirst_exception
  mrs x8, esr_el1
  str x8, [x16, #112]
  mrs x8, elr_el1
  str x8, [x16, #120]
  b .Lexception_halt
.Lfirst_exception:
  stp x0, x1, [x16, #352]
  mov x8, #1
  str x8, [x16, #128]
  str x17, [x16, #72]
  ldr x8, [x16, #56]
  str x8, [x16, #64]
  mrs x8, esr_el1
  str x8, [x16, #32]
  mrs x8, elr_el1
  str x8, [x16, #40]
  mrs x8, far_el1
  str x8, [x16, #48]
  mrs x8, sctlr_el1
  str x8, [x16, #80]
  str x30, [x16, #88]
  mov x8, sp
  str x8, [x16, #96]
  mrs x8, vbar_el1
  str x8, [x16, #104]
  mov x19, x16
  mov w17, #14
  bl DarwinDiagShowStep
  ldr x20, [x19, #16]
  ldr x21, [x19, #24]
  cbz x20, .Lexception_halt
  // PRE and SLOT occupy the unused line above ENTRY.
  mov x8, #168
  mul x22, x21, x8
  sub x22, x20, x22
  sub x1, x22, #480
  ldr x0, [x19, #64]
  lsl x0, x0, #60
  mov x2, x21
  mov x3, #1
  bl DarwinDiagDrawHex
  add x1, x22, #288
  ldr x0, [x19, #72]
  lsl x0, x0, #60
  mov x2, x21
  mov x3, #1
  bl DarwinDiagDrawHex
  // ESR/ELR/FAR start at x=96 on lines 5, 6 and 7.
  mov x8, #56
  madd x22, x21, x8, x20
  sub x22, x22, #576
  ldr x0, [x19, #32]
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
  mov x8, #56
  madd x22, x21, x8, x22
  ldr x0, [x19, #40]
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
  mov x8, #56
  madd x22, x21, x8, x22
  ldr x0, [x19, #48]
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
  // Preserve the first fault's arguments, caller and stack for C-init faults.
  ldr x8, [x19, #448]
  cbz x8, .Lregisters_done
  mov x8, #56
  madd x22, x21, x8, x22
  ldr x0, [x19, #352]
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
  mov x8, #56
  madd x22, x21, x8, x22
  ldr x0, [x19, #88]
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
  mov x8, #56
  madd x22, x21, x8, x22
  ldr x0, [x19, #96]
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
.Lregisters_done:
  adr x16, DarwinDiagContext
  mov x8, #1
  str x8, [x16, #136]
  dc cvac, x16
  dsb sy
.Lexception_halt:
  wfe
  b .Lexception_halt

// w17=hex step (0..A, B=mapping refused, E=exception).
// Only x8-x13 and x17 are clobbered.
// Context offsets 16/24 are the stage digit address and framebuffer stride.
// No stack or firmware calls; the blob is safe to copy to identity-mapped RAM.
  .globl DarwinDiagShowStep
DarwinDiagShowStep:
  adr x8, DarwinDiagContext
  str x17, [x8, #56]
  ldr x9, [x8, #16]
  ldr x10, [x8, #24]
  cbz x9, 24f
  adr x8, DarwinDiagHexGlyphs
  add x8, x8, x17, lsl #3
  mov x11, #0
20:
  lsr x13, x11, #3
  ldrb w17, [x8, x13]
  mov x12, #0
21:
  mov w13, #0
  cmp x12, #40
  b.hs 22f
  lsr x13, x12, #3
  lsrv w13, w17, w13
  and w13, w13, #1
  neg w13, w13
22:
  str w13, [x9, x12, lsl #2]
  add x12, x12, #1
  cmp x12, #48
  b.lo 21b
  // Clean every affected cache line using this CPU's actual line size.
  mrs x17, ctr_el0
  ubfx x17, x17, #16, #4
  mov x12, #4
  lsl x17, x12, x17
  sub x12, x17, #1
  bic x12, x9, x12
  add x13, x9, #192
23:
  dc cvac, x12
  add x12, x12, x17
  cmp x12, x13
  b.lo 23b
  add x9, x9, x10
  add x11, x11, #1
  cmp x11, #56
  b.lo 20b
  dsb sy
24:
  ret

// x0=value, x1=leftmost framebuffer pixel, x2=stride, x3=hex digits.
// High nibble first; no stack, runtime services, or calls to another function.
  .balign 4
  .globl DarwinDiagDrawHex
DarwinDiagDrawHex:
.Lhex_digit:
  lsr x17, x0, #60
  adr x8, DarwinDiagHexGlyphs
  add x8, x8, x17, lsl #3
  mov x9, x1
  mov x10, x2
  mov x11, #0
.Lhex_row:
  mov w17, #0
  cmp x11, #28
  b.hs .Lhex_blank_row
  lsr x13, x11, #2
  ldrb w17, [x8, x13]
.Lhex_blank_row:
  mov x12, #0
.Lhex_pixel:
  mov w13, #0
  cmp x12, #20
  b.hs .Lhex_store
  lsr x13, x12, #2
  lsrv w13, w17, w13
  and w13, w13, #1
  neg w13, w13
.Lhex_store:
  str w13, [x9, x12, lsl #2]
  add x12, x12, #1
  cmp x12, #24
  b.lo .Lhex_pixel
  mrs x17, ctr_el0
  ubfx x17, x17, #16, #4
  mov x12, #4
  lsl x17, x12, x17
  sub x12, x17, #1
  bic x12, x9, x12
  add x13, x9, #96
.Lhex_clean:
  dc cvac, x12
  add x12, x12, x17
  cmp x12, x13
  b.lo .Lhex_clean
  add x9, x9, x10
  add x11, x11, #1
  cmp x11, #56
  b.lo .Lhex_row
  add x1, x1, #96
  lsl x0, x0, #4
  subs x3, x3, #1
  b.ne .Lhex_digit
  dsb sy
  ret

  .balign 8
DarwinDiagHexGlyphs:
  .byte 14,17,25,21,19,17,14,0 // 0
  .byte 4,6,4,4,4,4,14,0     // 1
  .byte 14,17,16,8,4,2,31,0  // 2
  .byte 15,16,16,14,16,16,15,0 // 3
  .byte 8,12,10,9,31,8,8,0   // 4
  .byte 31,1,1,15,16,16,15,0 // 5
  .byte 14,1,1,15,17,17,14,0 // 6
  .byte 31,16,8,4,2,2,2,0   // 7
  .byte 14,17,17,14,17,17,14,0 // 8
  .byte 14,17,17,30,16,16,14,0 // 9
  .byte 14,17,17,31,17,17,17,0 // A
  .byte 15,17,17,15,17,17,15,0 // B
  .byte 14,17,1,1,1,17,14,0  // C
  .byte 15,17,17,17,17,17,15,0 // D
  .byte 31,1,1,15,1,1,31,0   // E
  .byte 31,1,1,15,1,1,1,0    // F

// Kernel instruction hooks. x16/x17 are scratch at the six verified sites;
// preserve all renderer-clobbered live registers, LR and NZCV without a stack.
// Inline save/restore avoids a firmware or kernel stack dependency.
.macro PROGRESS digit
  adr x16, DarwinDiagContext
  stp x8, x9, [x16, #160]
  stp x10, x11, [x16, #176]
  stp x12, x13, [x16, #192]
  str x30, [x16, #208]
  mrs x8, nzcv
  str x8, [x16, #216]
  mov w17, #\digit
  bl DarwinDiagShowStep
  adr x16, DarwinDiagContext
  ldr x8, [x16, #216]
  msr nzcv, x8
  ldp x8, x9, [x16, #160]
  ldp x10, x11, [x16, #176]
  ldp x12, x13, [x16, #192]
  ldr x30, [x16, #208]
.endm

  .globl DarwinDiagKernelEntry
DarwinDiagKernelEntry:
  PROGRESS 5
  ldr x16, [x16, #224]
  br x16

  .globl DarwinDiagAfterOslar
DarwinDiagAfterOslar:
  msr daifset, #15
  PROGRESS 6
  ldr x16, [x16, #232]
  br x16

  .globl DarwinDiagTablesReady
DarwinDiagTablesReady:
  dsb ish
  PROGRESS 7
  ldr x16, [x16, #240]
  br x16

  .globl DarwinDiagBeforeMmu
DarwinDiagBeforeMmu:
  // x0 is XNU's intended high VBAR; defer it until arm_init is reached.
  // Keep our identity-mapped emergency vectors across the MMU transition.
  adr x16, DarwinDiagContext
  str x0, [x16, #272]
  stp x8, x9, [x16, #280]
  stp x10, x11, [x16, #296]
  stp x12, x13, [x16, #312]
  mrs x8, nzcv
  str x8, [x16, #328]
  mrs x8, tcr_el1
  ubfx x9, x8, #14, #2
  cbnz x9, .Lmap_refused
  and x9, x8, #63
  cmp x9, #25
  b.eq .Lmap_geometry_ok
  cmp x9, #26
  b.ne .Lmap_refused
.Lmap_geometry_ok:
  ldr x8, [x16]
  cbz x8, .Lmap_ready
  ldr x9, [x16, #8]
  cbz x9, .Lmap_ready
  add x9, x8, x9
  bic x8, x8, #0x1fffff
.Lmap_block:
  ubfx x10, x8, #30, #9
  ldr x11, [x25, x10, lsl #3]
  cbnz x11, .Lmap_existing_l1
  adr x11, DarwinDiagFbTable
  orr x12, x11, #3
  str x12, [x25, x10, lsl #3]
  b .Lmap_l2
.Lmap_existing_l1:
  and x12, x11, #3
  cmp x12, #3
  b.ne .Lmap_refused
  and x11, x11, #0xfffffffff000
.Lmap_l2:
  ubfx x10, x8, #21, #9
  ldr x12, [x11, x10, lsl #3]
  cbnz x12, .Lmap_refused
  // AF, outer shareable, AttrIdx 1 (device nGnRnE in XNU's MAIR).
  mov x12, #0x605
  orr x12, x12, x8
  orr x12, x12, #0x60000000000000
  str x12, [x11, x10, lsl #3]
  add x8, x8, #0x200000
  cmp x8, x9
  b.lo .Lmap_block
.Lmap_ready:
  adr x8, DarwinDiagStart
  msr vbar_el1, x8
  dsb sy
  tlbi vmalle1
  dsb sy
  isb
  ldr x8, [x16, #328]
  msr nzcv, x8
  ldp x8, x9, [x16, #280]
  ldp x10, x11, [x16, #296]
  ldp x12, x13, [x16, #312]
  PROGRESS 8
  ldr x16, [x16, #248]
  br x16
.Lmap_refused:
  mov w17, #11
  bl DarwinDiagShowStep
  b .Lexception_halt

  .globl DarwinDiagAfterMmu
DarwinDiagAfterMmu:
  PROGRESS 9
  // Replay the displaced first MOVK in the verification sequence.
  movk x1, #0, lsl #48
  ldr x16, [x16, #256]
  br x16

  .globl DarwinDiagArmInit
DarwinDiagArmInit:
  PROGRESS 10
  // Keep emergency vectors until arm_vm_init replaces the bootstrap map.
  sub sp, sp, #0xd0
  ldr x16, [x16, #264]
  br x16

// All hooks below replace BL at verified ABI call boundaries. x16/x17 are
// caller-clobbered; preserve arguments and replay the original call by tail
// branching with LR set to its original continuation.
.macro C_CALL name, digit, offset
  .globl \name
\name:
  PROGRESS \digit
  ldr x30, [x16, #\offset]
  ldr x16, [x16, #(\offset + 8)]
  br x16
.endm
C_CALL DarwinDiagCopyArgs, 11, 368
C_CALL DarwinDiagCpuData, 12, 384
C_CALL DarwinDiagPlatform, 13, 400

  .globl DarwinDiagVmInit
DarwinDiagVmInit:
  PROGRESS 15
  // Late panic output uses the bridge in verified kernel executable padding.
  ldr x17, [x16, #272]
  msr vbar_el1, x17
  isb
  // x8/x9 are caller-clobbered at this original BL; x0-x7 stay intact.
  ldr x30, [x16, #416]
  ldr x16, [x16, #424]
  br x16

  .globl DarwinDiagPanic
DarwinDiagPanic:
  // An intentional BRK identifies panic() separately from a hardware fault.
  // x0=format, LR=caller; the stackless first-fault handler captures both.
  brk #0x513
  b .

  .globl DarwinLateRender
DarwinLateRender:
  adr x8, DarwinDiagContext
  cmp w17, #10
  b.ne 1f
  str x0, [x8, #592]
  str x1, [x8, #624]
1:
  stp x14, x15, [x8, #464]
  str x16, [x8, #480]
  cmp w17, #14
  b.eq .Llate_panic
  bl DarwinDiagShowStep
  adr x16, DarwinDiagContext
  ldp x14, x15, [x16, #464]
  ldr x16, [x16, #480]
  br x16
.Llate_panic:
  ldr x9, [x8, #128]
  cbnz x9, .Lexception_halt
  mov x9, #1
  str x9, [x8, #128]
  str x0, [x8, #352]
  str x30, [x8, #88]
  ldr x9, [x8, #608]
  cmp x30, x9
  b.ne 1f
  str x21, [x8, #592]
  mov x9, #1
  str x9, [x8, #616]
1:
  ldr x9, [sp]
  str x9, [x8, #536]
  mov x9, sp
  str x9, [x8, #96]
  ldr x9, [x8, #56]
  str x9, [x8, #64]
  // Recognize the signature-checked panic_with_thread_kernel_state caller.
  // x20 still holds its original arm_saved_state pointer at this boundary.
  ldr x9, [x8, #544]
  cmp x30, x9
  b.ne .Llate_state_done
  tst x20, #7
  b.ne .Llate_state_done
  lsr x9, x20, #38
  mov x10, #0x3ffffff
  cmp x9, x10
  b.ne .Llate_state_done
  // Check both pages of the complete 0x128-byte frame before any reads.
  mrs x11, par_el1
  at s1e1r, x20
  isb
  mrs x9, par_el1
  tbnz x9, #0, .Llate_state_par_done
  add x10, x20, #0x127
  at s1e1r, x10
  isb
  mrs x9, par_el1
.Llate_state_par_done:
  msr par_el1, x11
  tbnz x9, #0, .Llate_state_done
  ldr x9, [x20]
  mov x10, #21
  movk x10, #72, lsl #32
  cmp x9, x10
  b.ne .Llate_state_done
  str x20, [x8, #552]
  ldr w9, [x20, #0x120]
  str x9, [x8, #32]
  ldr x9, [x20, #0x108]
  str x9, [x8, #40]
  ldr x9, [x20, #0x118]
  str x9, [x8, #48]
  ldr x9, [x20, #8]
  str x9, [x8, #568]
  ldr x9, [x20, #0xf8]
  str x9, [x8, #576]
  ldr x9, [x20, #0x100]
  str x9, [x8, #584]
  mov x9, #1
  str x9, [x8, #560]
.Llate_state_done:
  mov x19, x8
  bl DarwinDiagShowStep
  ldr x16, [x19, #480]
  ldp x14, x15, [x19, #464]
  br x16
.Llate_state_draw:
  ldr x20, [x19, #16]
  ldr x21, [x19, #24]
  cbz x20, .Lexception_halt
  mov x8, #168
  mul x22, x21, x8
  sub x22, x20, x22
  sub x1, x22, #480
  ldr x0, [x19, #64]
  lsl x0, x0, #60
  mov x2, x21
  mov x3, #1
  bl DarwinDiagDrawHex
  // For a verified saved state, render the original fault rather than the
  // later panic caller. Generic explicit panics retain dashed ESR/ELR/FAR.
  ldr x8, [x19, #560]
  cbz x8, .Llate_registers
  mov x8, #56
  madd x22, x21, x8, x20
  sub x22, x22, #576
  ldr x0, [x19, #32]
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
  mov x8, #56
  madd x22, x21, x8, x22
  ldr x0, [x19, #40]
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
  mov x8, #56
  madd x22, x21, x8, x22
  ldr x0, [x19, #48]
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
.Llate_registers:
  ldr x8, [x19, #448]
  cbz x8, .Llate_text_start
  mov x8, #224
  madd x22, x21, x8, x20
  sub x22, x22, #576
  ldr x0, [x19, #352]
  ldr x8, [x19, #560]
  cbz x8, 1f
  ldr x0, [x19, #568]
1:
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
  mov x8, #56
  madd x22, x21, x8, x22
  ldr x0, [x19, #88]
  ldr x8, [x19, #560]
  cbz x8, 1f
  ldr x0, [x19, #576]
1:
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
  mov x8, #56
  madd x22, x21, x8, x22
  ldr x0, [x19, #96]
  ldr x8, [x19, #560]
  cbz x8, 1f
  ldr x0, [x19, #584]
1:
  mov x1, x22
  mov x2, x21
  mov x3, #16
  bl DarwinDiagDrawHex
.Llate_text_start:
  ldr x8, [x19, #616]
  cbz x8, 1f
  ldr x1, [x19, #600]
  cbz x1, 1f
  ldr x0, [x19, #592]
  ldr x2, [x19, #24]
  mov x3, #16
  bl DarwinDiagDrawHex
1:
  // A dedicated bounded text region begins at framebuffer row 1/2.
  ldr x20, [x19, #352]
  ldr x21, [x19, #488]
  cbz x21, .Llate_panic_done
  ldr x22, [x19, #24]
  ldr x25, [x19, #496]
  // Only read format strings in the loaded kernel's verified VA window.
  ldr x8, [x19, #512]
  // Darwin AArch64 variadic arguments begin at the caller's stack pointer.
  // If the format starts with %s, prefer that bounded first string argument.
  cmp x20, x8
  b.lo .Llate_panic_done
  ldr x9, [x19, #520]
  sub x9, x9, #160
  cmp x20, x9
  b.hs .Llate_panic_done
  ldrh w10, [x20]
  mov w11, #0x7325
  cmp w10, w11
  b.ne .Lpanic_source_ready
  ldr x10, [x19, #536]
  cmp x10, x8
  b.lo .Lpanic_source_ready
  cmp x10, x9
  b.hs .Lpanic_source_ready
  mov x20, x10
.Lpanic_source_ready:
  cmp x20, x8
  b.lo .Llate_panic_done
  ldr x8, [x19, #520]
  sub x8, x8, #160
  cmp x20, x8
  b.hs .Llate_panic_done
  mov x23, #0
  mov x24, #0
.Lpanic_character:
  ldr x8, [x19, #528]
  cmp x23, x8
  b.hs .Llate_panic_done
  ldrb w26, [x20, x23]
  cbz w26, .Llate_panic_done
  cmp w26, #32
  b.lo .Lpanic_space
  cmp w26, #126
  b.ls .Lpanic_glyph
.Lpanic_space:
  mov w26, #32
.Lpanic_glyph:
  sub x26, x26, #32
  adr x27, DarwinDiagAsciiFont
  ldr x26, [x27, x26, lsl #3]
  mov x8, #0
  mov x27, x21
.Lpanic_row:
  lsr x10, x8, #2
  cmp x10, #6
  b.hs .Lpanic_low_rows
  lsr x11, x26, #32
  b .Lpanic_row_bits
.Lpanic_low_rows:
  sub x10, x10, #6
  mov w11, w26
.Lpanic_row_bits:
  add x10, x10, x10, lsl #2
  lsr x11, x11, x10
  mov x9, #0
.Lpanic_pixel:
  mov w12, #0
  cmp x9, #20
  b.hs .Lpanic_store
  lsr x13, x9, #2
  lsr x12, x11, x13
  and w12, w12, #1
  neg w12, w12
.Lpanic_store:
  str w12, [x27, x9, lsl #2]
  add x9, x9, #1
  cmp x9, #24
  b.lo .Lpanic_pixel
  add x27, x27, x22
  add x8, x8, #1
  cmp x8, #48
  b.lo .Lpanic_row
  add x21, x21, #96
  add x23, x23, #1
  add x24, x24, #1
  cmp x24, x25
  b.lo .Lpanic_character
  mov x24, #0
  mov x8, #56
  mul x8, x8, x22
  mov x9, #96
  mul x9, x9, x25
  sub x21, x21, x9
  add x21, x21, x8
  b .Lpanic_character
.Llate_panic_done:
  mov x8, #1
  str x8, [x19, #504]
  dsb sy
  b .Lexception_halt

  .globl DarwinExcStackFall
DarwinExcStackFall:
  // check_exception_stack spins on "wfi" when an EL1h exception arrives with sp outside
  // the exception stack; that stall ended every stall of this port with an empty record.
  // Keep x0/x1 (the prologue stores them into the frame), use only x4/x5, record the raw
  // fault, then continue the prologue on the kernel's own exception stack so sleh can
  // panic with the real ESR/ELR/FAR.
  adr   x4, DarwinDiagContext
  ldr   x5, [x4, #656]
  add   x5, x5, #1
  str   x5, [x4, #656]
  mrs   x5, ELR_EL1
  str   x5, [x4, #664]
  mrs   x5, ESR_EL1
  str   x5, [x4, #672]
  mrs   x5, FAR_EL1
  str   x5, [x4, #680]
  mov   x5, sp
  str   x5, [x4, #688]
  str   x18, [x4, #712]
  // coming from the fail path x18 is cpu_data_ptr->excepstack_top, which is the runtime
  // stack the kernel actually checks; fall back to the linker value only when it is 0.
  ldr   x5, [x4, #640]
  cbnz  x18, .Lexc_fall_top
  mov   x18, x5
.Lexc_fall_top:
  cbz   x18, .Lexc_fall_continue
  sub   x18, x18, #16
  mov   sp, x18
.Lexc_fall_continue:
  mov   x18, #0
  ldr   x4, [x4, #648]
  br    x4

  .balign 16
  .globl DarwinDiagContext
DarwinDiagContext:
  .space 1024
  .globl DarwinDiagAsciiFont
DarwinDiagAsciiFont:
  .space 760
  .balign 4096
  .globl DarwinDiagFbTable
DarwinDiagFbTable:
  .space 4096
  .globl DarwinLateTables
DarwinLateTables:
  .space 12288
  .globl DarwinDiagEnd
DarwinDiagEnd:
  nop

// x0=boot args, x1=entry, x2=owned base, x3=owned size,
// x4=framebuffer base, x5=framebuffer bytes, x6=diagnostic vector base,
// x7=PRAM diagnostic record base.
ASM_FUNC(DarwinEnter)
  // Install the emergency vector first. If the PRAM access itself faults,
  // the observer can still record ESR/ELR/FAR instead of hanging silently.
  mov x16, x6
  msr daifset, #15
  msr vbar_el1, x16
  isb
  mov x20, x7
  // Call the copied renderer, whose context lives in the owned window.
  mov x21, #(DarwinDiagShowStep - DarwinDiagStart)
  add x21, x16, x21
  mov w17, #1
  blr x21
  cbz x20, 14f
  mov w8, #0x4157
  movk w8, #0x4452, lsl #16
  str w8, [x20]
  mov w8, #1
  str w8, [x20, #8]
  str x1, [x20, #16]
  str x0, [x20, #24]
  str x4, [x20, #32]
  str x5, [x20, #40]
  dc civac, x20
  dsb sy
14:
  mov x14, x4
  mov x15, x5
  cbz x14, 12f
  mov w12, #0xff00
  movk w12, #0xff00, lsl #16
  lsr x9, x15, #6
  // Pair stores must remain 8-byte aligned with the MMU disabled.
  bic x9, x9, #7
  lsr x10, x9, #3
  mov x11, x14
  cbz x10, 12f
1:
  stp w12, w12, [x11], #8
  subs x10, x10, #1
  b.ne 1b
  dsb sy
  // Stage 2: framebuffer marker is visible and the vector observer is live.
  cbz x20, 15f
  mov w8, #2
  str w8, [x20, #8]
  dc civac, x20
  dsb sy
15:
2:
  // Draw a pre-MMU handoff marker at the framebuffer start.  This is kept
  // before cache and translation teardown so a missing marker identifies the
  // teardown path itself rather than the XNU branch.
  cbz x14, 12f
  cmp x15, #4096
  b.lo 12f
  mov w12, #0x00ff
  movk w12, #0x00ff, lsl #16
  mov x11, x14
  mov x10, #512
11:
  stp w12, w12, [x11], #8
  subs x10, x10, #1
  b.ne 11b
  dc civac, x14
  dsb sy
12:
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
  mov w17, #2
  blr x21
  // Stage 3: cache/MMU handoff is beginning.
  cbz x20, 16f
  mov w8, #3
  str w8, [x20, #8]
  dc civac, x20
  dsb sy
16:
  cbz x14, 4f
  mov w12, #0x00ff
  movk w12, #0xff00, lsl #16
  lsr x9, x15, #6
  // Pair stores must remain 8-byte aligned with the MMU disabled.
  bic x9, x9, #7
  lsr x10, x9, #3
  add x11, x14, x9
  cbz x10, 4f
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
  mov w17, #3
  blr x21
  cbz x14, 6f
  mov w12, #0x00ff
  movk w12, #0xffff, lsl #16
  lsr x9, x15, #6
  // Pair stores must remain 8-byte aligned with the MMU disabled.
  bic x9, x9, #7
  lsr x10, x9, #3
  add x11, x14, x9
  mov x8, #2
  mul x9, x9, x8
  add x11, x11, x9
  cbz x10, 6f
7:
  stp w12, w12, [x11], #8
  subs x10, x10, #1
  b.ne 7b
  dsb sy
6:
  // Mark the final handoff immediately before entering the XNU entry point.
  // The bottom framebuffer row becomes magenta, distinguishing a post-branch
  // XNU stall from a pre-branch loader stall.
  cbz x14, 9f
  cmp x15, #4096
  b.lo 9f
  mov w12, #0x00ff
  movk w12, #0x00ff, lsl #16
  add x11, x14, x15
  sub x11, x11, #4096
  mov x10, #512
8:
  cbz x14, 9f
  stp w12, w12, [x11], #8
  subs x10, x10, #1
  b.ne 8b
  // Push the marker row to the display before changing MMU state.
  add x4, x14, x15
  sub x4, x4, #4096
  mov x5, #64
10:
  dc civac, x4
  add x4, x4, x5
  add x6, x14, x15
  cmp x4, x6
  b.lo 10b
  dsb sy
  // Stage 4: all loader work is complete; the next instruction enters XNU.
  cbz x20, 17f
  mov w8, #4
  str w8, [x20, #8]
  dc civac, x20
  dsb sy
17:
9:
  mov w17, #4
  blr x21
  br x1

// Copied into verified executable padding immediately after __start.
// x0-x7 and callee-saved registers are untouched; no stack is accessed.
  .balign 8
  .globl DarwinLateStart
DarwinLateStart:
.macro LATE_HOOK name, digit
  .globl \name
\name:
  mov w17, #\digit
  adr x16, 991f
  b .Lbridge_enter
991:
  dsb sy
  msr ttbr0_el1, x14
  msr tcr_el1, x15
  isb
  tlbi vmalle1
  dsb sy
  isb
  ldr x30, 992f
  ldr x16, 993f
  br x16
  .balign 8
  .globl \name\()Return
\name\()Return:
992: .quad 0
993: .quad 0
.endm
LATE_HOOK DarwinLateVmReturned, 1
LATE_HOOK DarwinLateSerialBefore, 2
LATE_HOOK DarwinLateStartup, 3
LATE_HOOK DarwinLateKprintf, 4
LATE_HOOK DarwinLateConsole, 5
LATE_HOOK DarwinLatePrintf, 6
LATE_HOOK DarwinLatePlatform, 7
LATE_HOOK DarwinLateMachine, 8

// The machine helper is the first late call whose return path matters on
// real hardware. Route its LR through a second bridge so the display can
// distinguish "entered machine" from "machine returned" without changing
// the callee's arguments or return registers.
  .globl DarwinLateMachineAfter
DarwinLateMachineAfter:
  mov w17, #15
  adr x16, 995f
  b .Lbridge_enter
995:
  dsb sy
  msr ttbr0_el1, x14
  msr tcr_el1, x15
  isb
  tlbi vmalle1
  dsb sy
  isb
  ldr x30, 996f
  ldr x16, 997f
  br x16
  .balign 8
  .globl DarwinLateMachineAfterData
DarwinLateMachineAfterData:
996: .quad 0
997: .quad 0

LATE_HOOK DarwinLateMachineConf, 12

// machine_startup tail-calls kernel_bootstrap. Mark the transition without
// manufacturing a return address for the noreturn callee.
  .globl DarwinLateKernelBootstrap
DarwinLateKernelBootstrap:
  mov w17, #13
  adr x16, 998f
  b .Lbridge_enter
998:
  dsb sy
  msr ttbr0_el1, x14
  msr tcr_el1, x15
  isb
  tlbi vmalle1
  dsb sy
  isb
  ldr x16, 999f
  br x16
  .balign 8
  .globl DarwinLateKernelBootstrapData
DarwinLateKernelBootstrapData:
999: .quad 0

LATE_HOOK DarwinLatePmgrWait, 9
LATE_HOOK DarwinLatePmgrCast, 10
LATE_HOOK DarwinLatePmgrRead, 11
  .globl DarwinLatePanic
DarwinLatePanic:
  mov w17, #14
  adr x16, .Lbridge_panic_replay
.Lbridge_enter:
  mrs x14, ttbr0_el1
  mrs x15, tcr_el1
  ldr x8, DarwinLateRoot
  msr ttbr0_el1, x8
  bic x9, x15, #0x3f
  mov x10, #26
  orr x9, x9, x10
  bic x9, x9, #0xc000
  bic x9, x9, #0x80
  msr tcr_el1, x9
  isb
  tlbi vmalle1
  dsb sy
  isb
  ldr x8, DarwinLateRenderAddress
  br x8
// panic() never returns, so holding the CPU here hides the reason for the panic.
// Restore the kernel's own TTBR0/TCR (x14/x15 saved by .Lbridge_enter and preserved by
// the renderer through context +464/+472), replay the prologue word the loader verified
// at the patched site, and tail-branch into the real panic so XNU prints the fault, the
// saved state and the backtrace.
.Lbridge_panic_replay:
  dsb sy
  msr ttbr0_el1, x14
  msr tcr_el1, x15
  isb
  tlbi vmalle1
  dsb sy
  isb
  sub sp, sp, #32
  ldr x16, DarwinLatePanicData
  br x16
  .balign 8
  .globl DarwinLatePanicData
DarwinLatePanicData:
  .quad 0
.Lbridge_panic_halt:
  wfe
  b .Lbridge_panic_halt
// Before provider registration, use the identical prelinked SHA-512
// primitives. Once registered, replay the original provider-table loads.
// Literal addresses are filled only after exact kernel signatures validate.
.macro SHA_DISPATCH name, reg, offset
  .balign 8
  .globl \name
\name:
  cbnz x8, 991f
  ldr \reg, 993f
  b 992f
991:
  ldr \reg, [x8, #\offset]
992:
  ldr x16, 994f
  br x16
  .balign 8
  .globl \name\()Data
\name\()Data:
993: .quad 0
994: .quad 0
.endm
SHA_DISPATCH DarwinShaInitDesc, x0, 64
SHA_DISPATCH DarwinShaInitFn, x2, 0
SHA_DISPATCH DarwinShaUpdateDesc, x0, 64
SHA_DISPATCH DarwinShaUpdateFn, x4, 8
SHA_DISPATCH DarwinShaFinalDesc, x0, 64
  .balign 8
  .globl DarwinLateRoot
DarwinLateRoot: .quad 0
  .globl DarwinLateRenderAddress
DarwinLateRenderAddress: .quad 0
  .globl DarwinLateEnd
DarwinLateEnd:
  nop

// ---------------------------------------------------------------------------
// Console mirror: draw every kernel console character to the frame buffer.
// _console_write_char is patched to branch here; this code executes the three
// displaced instructions (sub sp / stp / add x29) and resumes at +12.
// ---------------------------------------------------------------------------
  .align 3
  .globl DarwinDiagPutc
DarwinDiagPutc:
  stp x29, x30, [sp, #-16]!
  stp x0, x1, [sp, #-16]!
  stp x2, x3, [sp, #-16]!
  bl DarwinDiagPutcDraw
  ldp x2, x3, [sp], #16
  ldp x0, x1, [sp], #16
  ldp x29, x30, [sp], #16
  .globl DarwinDiagPutcResume
DarwinDiagPutcResume:
  b DarwinDiagPutcResume

  .align 3
  .globl DarwinDiagPutcState
DarwinDiagPutcState:
  .quad 0            // fb base
  .quad 0            // stride in pixels
  .quad 0            // columns
  .quad 0            // rows
  .quad 0            // font pointer
  .quad 0            // cursor x
  .quad 0            // cursor y
  .quad 0            // scale

  .globl DarwinDiagPutcFont
DarwinDiagPutcFont:
  .space 95 * 8

  .globl DarwinDiagPutcDraw
DarwinDiagPutcDraw:
  stp x29, x30, [sp, #-16]!
  stp x19, x20, [sp, #-16]!
  stp x21, x22, [sp, #-16]!
  stp x23, x24, [sp, #-16]!
  adr x19, DarwinDiagPutcState
  and w1, w0, #0xff
  cmp w1, #10
  b.eq .Lputc_nl
  cmp w1, #13
  b.eq .Lputc_done
  cmp w1, #32
  b.lt .Lputc_done
  cmp w1, #127
  b.ge .Lputc_done

  ldr x2, [x19, #32]
  sub w3, w1, #32
  lsl x3, x3, #3
  ldr x4, [x2, x3]          // glyph bits
  ldr x5, [x19, #0]         // fb
  ldr x6, [x19, #8]         // stride pixels
  ldr x7, [x19, #40]        // cx
  ldr x8, [x19, #48]        // cy
  ldr x9, [x19, #56]        // scale
  mov x10, #14
  mul x10, x8, x10
  mul x10, x10, x9          // py
  mov x11, #6
  mul x11, x7, x11
  mul x11, x11, x9          // px
  mov x20, #0               // gy
.Lputc_row:
  cmp x20, #12
  b.ge .Lputc_adv
  cmp x20, #6
  b.ge .Lputc_low
  lsr x21, x4, #32
  mov x9, #5
  mul x9, x20, x9
  lsr x21, x21, x9
  b .Lputc_cols
.Lputc_low:
  mov x21, x4
  mov x9, #0xFFFFFFFF
  and x21, x21, x9
  sub x9, x20, #6
  mov x22, #5
  mul x9, x9, x22
  lsr x21, x21, x9
.Lputc_cols:
  mov x22, #0               // column
.Lputc_col:
  cmp x22, #5
  b.ge .Lputc_nextrow
  tbz x21, #0, .Lputc_skip
  mov x23, #0               // dy
.Lputc_dy:
  ldr x9, [x19, #56]
  cmp x23, x9
  b.ge .Lputc_skip
  mov x24, #0               // dx
.Lputc_dx:
  ldr x9, [x19, #56]
  cmp x24, x9
  b.ge .Lputc_dy_next
  ldr x9, [x19, #56]
  mul x12, x20, x9
  add x12, x12, x23
  add x12, x12, x10
  mul x12, x12, x6
  mul x13, x22, x9
  add x13, x13, x24
  add x13, x13, x11
  add x12, x12, x13
  add x12, x5, x12, lsl #2
  mov w13, #0xFFFFFFFF
  str w13, [x12]
  add x24, x24, #1
  b .Lputc_dx
.Lputc_dy_next:
  add x23, x23, #1
  b .Lputc_dy
.Lputc_skip:
  lsr x21, x21, #1
  add x22, x22, #1
  b .Lputc_col
.Lputc_nextrow:
  add x20, x20, #1
  b .Lputc_row
.Lputc_adv:
  ldr x7, [x19, #40]
  add x7, x7, #1
  ldr x9, [x19, #16]
  cmp x7, x9
  b.lt .Lputc_store
  mov x7, #0
  ldr x8, [x19, #48]
  add x8, x8, #1
  str x8, [x19, #48]
.Lputc_store:
  str x7, [x19, #40]
  b .Lputc_wrap
.Lputc_nl:
  mov x7, #0
  str x7, [x19, #40]
  ldr x8, [x19, #48]
  add x8, x8, #1
  str x8, [x19, #48]
.Lputc_wrap:
  ldr x8, [x19, #48]
  ldr x9, [x19, #24]
  cmp x8, x9
  b.lt .Lputc_done
  mov x8, #0
  str x8, [x19, #48]
.Lputc_done:
  ldp x23, x24, [sp], #16
  ldp x21, x22, [sp], #16
  ldp x19, x20, [sp], #16
  ldp x29, x30, [sp], #16
  ret
