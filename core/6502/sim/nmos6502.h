/* The NMOS 6502 with the undocumented opcodes that core/6502 may use.
 *
 * Every tool of core/6502 steps the processor with this instead of cpu6502_step,
 * which takes undocumented opcodes for NOPs of 2 cycles. These run here, page-cross
 * cycles included: LAX from memory, SAX, DCP, ISC, SLO, RLA, SRE, RRA, SBX, ALR,
 * ARR, ANC. Any other undocumented opcode ends the program with an error, and so do
 * ARR, RRA and ISC in decimal mode, which is not implemented for them. Documented
 * opcodes go to cpu6502_step. Memory is reached through the hooks when they are set.
 *
 * core/test/vice_opcodes.py compares it with VICE. */
#ifndef NMOS6502_H
#define NMOS6502_H

#include "cpu6502.h"

uint8_t nmos6502_step(cpu6502_t *c);    /* one instruction; returns its opcode */

#endif
