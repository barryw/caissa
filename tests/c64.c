/* As much of a C64 as the game of examples/chess needs, as a shared library for test_chess.py: the processor in 64 KB of
 * RAM, the KERNAL's clock and queue of keys, and its GETIN. */
#include "../tools/sim/nmos6502.h"

enum { CLOCK = 0xA0, WAITING = 0xC6, QUEUE = 0x0277, GETIN = 0xFFE4, RTS = 0x60, JIFFY = 16421 };

static cpu6502_t cpu;
static uint64_t next_jiffy;
static uint16_t watched;
static int stored;

static void store(cpu6502_t *c, uint16_t address, uint8_t value)
{
    c->mem[address] = value;
    stored |= address == watched;
}

uint8_t *memory(void) { return cpu.mem; }

void start(uint16_t pc)
{
    cpu6502_reset(&cpu);
    cpu.pc = pc;
    cpu.write_hook = store;
    cpu.mem[GETIN] = RTS;
    next_jiffy = JIFFY;
}

/* Returns 1 as soon as something is stored at this address, 0 after so many cycles. */
int run(uint16_t address, uint64_t cycles)
{
    watched = address;
    stored = 0;
    for (uint64_t end = cpu.cycles + cycles; cpu.cycles < end && !stored; nmos6502_step(&cpu)) {
        if (cpu.cycles >= next_jiffy) {
            next_jiffy += JIFFY;
            if (!++cpu.mem[CLOCK + 2] && !++cpu.mem[CLOCK + 1]) cpu.mem[CLOCK]++;
        }
        if (cpu.pc == GETIN) {
            cpu.a = 0;
            if (cpu.mem[WAITING]) {
                cpu.a = cpu.mem[QUEUE];
                cpu.mem[WAITING]--;
                for (int i = 0; i < 9; i++) cpu.mem[QUEUE + i] = cpu.mem[QUEUE + i + 1];
            }
            cpu.x = cpu.y = 0xEA;               /* the KERNAL does not keep them */
        }
    }
    return stored;
}
