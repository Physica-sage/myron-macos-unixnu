//
// Copyright (c) 2011 - 2017, ARM Limited. All rights reserved.
// Copyright (c) 2026, Project Silicium. All rights reserved.
//
// SPDX-License-Identifier: BSD-2-Clause-Patent
//

#include <AsmMacroLib.h>

#include <AArch64/AArch64.h>

//
// SCTRL_EL1 Bits
//
.set CTRL_XN_BIT,   BIT19
.set CTRL_SPAN_BIT, BIT23

//
// HCR_EL2 Bits
//
.set HCR_FIQ_BIT,    BIT3
.set HCR_IRQ_BIT,    BIT4
.set HCR_SERROR_BIT, BIT5

ASM_FUNC (SetupExceptionLevel1)
  // Re-Configure Access Control
  mov   x0, #CPACR_DEFAULT
  msr   cpacr_el1, x0

  // Disable SPAN & XN
  mrs   x0, sctlr_el1
  bic   x0, x0, #CTRL_XN_BIT
  orr   x0, x0, #CTRL_SPAN_BIT
  msr   sctlr_el1, x0

  // Synchronize Context
  isb

  ret

ASM_FUNC (SetupExceptionLevel2)
  // Clear SCTLR_EL2
  msr   sctlr_el2, xzr

  // Get current HCR_EL2 Configuration
  mrs   x0, hcr_el2

  // Redirect Interrupts to EL2
  orr   x0, x0, #HCR_FIQ_BIT
  orr   x0, x0, #HCR_IRQ_BIT
  orr   x0, x0, #HCR_SERROR_BIT

  // Write new HCR_EL2 Configuration
  msr   hcr_el2, x0

  // Setup EL1 Exceptions
  tst   x0, #ARM_HCR_E2H
  b.ne  SetupExceptionLevel1

  // Enable Architectural Features
  mov   x0, #AARCH64_CPTR_DEFAULT
  msr   cptr_el2, x0

  // Synchronize Context
  isb

  ret

ASM_FUNC (SecCleanInvalidateDataCacheAll)
  dmb   sy
  mrs   x0, clidr_el1
  and   x3, x0, #0x7000000          // LoC, shifted
  lsr   x3, x3, #23                 // LoC * 2
  cbz   x3, 5f
  mrs   x1, id_aa64mmfr2_el1
  ubfx  x8, x1, #20, #4             // CCIDX
  mov   x10, #0                     // level * 2
1:
  add   x2, x10, x10, lsr #1
  lsr   x1, x0, x2
  and   x1, x1, #7                  // cache type of this level
  cmp   x1, #2
  b.lt  4f                          // no data cache here
  msr   csselr_el1, x10
  isb
  mrs   x1, ccsidr_el1
  and   x2, x1, #7
  add   x2, x2, #4                  // log2 (line bytes)
  cbz   x8, 6f
  ubfx  x4, x1, #3, #21             // CCIDX: associativity - 1
  ubfx  x7, x1, #32, #24            // CCIDX: sets - 1
  b     7f
6:
  ubfx  x4, x1, #3, #10             // associativity - 1
  ubfx  x7, x1, #13, #15            // sets - 1
7:
  clz   w5, w4                      // bit position of the way field
2:
  mov   x9, x4
3:
  lsl   x6, x9, x5
  orr   x11, x10, x6                // way and level
  lsl   x6, x7, x2
  orr   x11, x11, x6                // set
  dc    cisw, x11
  subs  x9, x9, #1
  b.ge  3b
  subs  x7, x7, #1
  b.ge  2b
4:
  add   x10, x10, #2
  cmp   x3, x10
  b.gt  1b
5:
  mov   x10, #0
  msr   csselr_el1, x10
  dsb   sy
  isb
  ret

ASM_FUNCTION_REMOVE_IF_UNREFERENCED

ASM_FUNCTION_REMOVE_IF_UNREFERENCED
