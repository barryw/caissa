/* The processor of tools/match/g65sc02.h in 64 KB of RAM, as a shared library for test_chesscard.py. */
#include <stdint.h>

uint8_t mem[65536];
#define READ(a) mem[(uint16_t)(a)]
#define WRITE(a, v) (mem[(uint16_t)(a)] = (uint8_t)(v))
#include "../tools/match/g65sc02.h"

G65sc02 *registers(void) { return &cpu; }
void step(void) { cpu_step(); }
void reset(void) { cpu_reset(); }

/* Runs until an instruction jumps to itself, as Dormann's tests end; returns where. */
int run_to_trap(uint64_t cycles) {
    for (uint64_t end = cpu.cycles + cycles; cpu.cycles < end;) {
        uint16_t pc = cpu.pc;
        cpu_step();
        if (cpu.pc == pc) return pc;
    }
    return -1;
}
