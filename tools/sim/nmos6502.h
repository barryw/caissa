/* The NMOS 6502 with the undocumented opcodes that src/ may use.
 *
 * Every tool here steps the processor with this instead of cpu6502_step,
 * which takes undocumented opcodes for NOPs of 2 cycles. These run here, page-cross
 * cycles included: LAX from memory, SAX, DCP, ISC, SLO, RLA, SRE, RRA, SBX, ALR,
 * ARR, ANC. Any other undocumented opcode ends the program with an error, and so do
 * ARR, RRA and ISC in decimal mode, which is not implemented for them. Documented
 * opcodes go to cpu6502_step. Memory is reached through the hooks when they are set.
 *
 * tests/vice_opcodes.py compares it with VICE. */
#ifndef NMOS6502_H
#define NMOS6502_H

#include <stddef.h>

#include "cpu6502.h"

uint8_t nmos6502_step(cpu6502_t *c);    /* one instruction; returns its opcode */

/* Compiled with -DCOVERAGE, which only `make coverage` does, nmos6502_step notes what runs, and the tools call this when the
 * image is in memory. At the end of the program a new file in the directory of the environment variable COVERAGE_6502 has
 * the size bytes of the image as they were loaded, and then for each of them what happened there: */
enum { COVERAGE_RAN = 1, COVERAGE_TAKEN = 2, COVERAGE_NOT_TAKEN = 4 };      /* the last two for branches */
void coverage_begin(const cpu6502_t *c, uint16_t start, size_t size);

#endif
