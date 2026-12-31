/* As much of a C64 as the programs of examples/ need, as a shared library for test_chess.py and test_docs.py: the processor
 * in 64 KB of RAM, some of it under the I/O and the KERNAL, the KERNAL's clock and queue of keys, its GETIN and CHROUT and, if they are asked for, its interrupts. */
#include <stdbool.h>
#include "../tools/sim/nmos6502.h"

enum { CLOCK = 0xA0, WAITING = 0xC6, QUEUE = 0x0277, GETIN = 0xFFE4, CHROUT = 0xFFD2, RTS = 0x60, JIFFY = 16421,
       IRQ = 0x0314, IRQ_ENDS = 0xEA31, RTI = 0x40 };

static cpu6502_t cpu;
static uint64_t next_jiffy;
static uint16_t watched;
static int stored;
static int interrupts, waits;           /* waits: an interrupt, until I is clear */
static char printed[256];
static uint8_t characters;

/* The RAM under the I/O and, for what no screen shows, the last 4 KB of the KERNAL. Seen with $34 in $01; what is written
 * to the KERNAL goes there always. */
static uint8_t under[65536];
static bool hidden(uint16_t address) { return address >> 12 == 0xD || address >> 12 == 0xF; }

uint8_t *memory_under(void) { return under; }

static uint8_t load(cpu6502_t *c, uint16_t address)
{
    return hidden(address) && c->mem[1] == 0x34 ? under[address] : c->mem[address];
}

static void store(cpu6502_t *c, uint16_t address, uint8_t value)
{
    if (hidden(address) && (c->mem[1] == 0x34 || address >= 0xF000)) under[address] = value;
    else c->mem[address] = value;
    stored |= address == watched;
}

uint8_t *memory(void) { return cpu.mem; }
const char *output(void) { return printed; }
uint64_t cycles(void) { return cpu.cycles; }
void stack(uint8_t sp) { cpu.sp = sp; }
void go_to(uint16_t pc) { cpu.pc = pc; }

/* From now on, the first after so many cycles. The program finds the KERNAL's address in the vector. */
void interrupts_after(uint64_t first)
{
    interrupts = 1;
    next_jiffy = cpu.cycles + first;
    cpu.mem[IRQ] = IRQ_ENDS & 0xFF;
    cpu.mem[IRQ + 1] = IRQ_ENDS >> 8;
}
void next_interrupt_after(uint64_t first) { next_jiffy = cpu.cycles + first; }

static void push(uint8_t value) { cpu.mem[0x100 + cpu.sp--] = value; }

/* As the processor and the KERNAL begin one, and with pull as they end it. */
static void interrupt(void)
{
    waits = 0;
    push(cpu.pc >> 8);
    push(cpu.pc & 0xFF);
    push((cpu.status & ~0x10) | 0x20);
    push(cpu.a);
    push(cpu.x);
    push(cpu.y);
    cpu.status |= FLAG_I;
    cpu.pc = cpu.mem[IRQ] | cpu.mem[IRQ + 1] << 8;
    cpu.cycles += 36;
}
static uint8_t pull(void) { return cpu.mem[0x100 + ++cpu.sp]; }

void start(uint16_t pc)
{
    cpu6502_reset(&cpu);
    cpu.pc = pc;
    cpu.write_hook = store;
    cpu.read_hook = load;
    cpu.mem[1] = 0x37;
    cpu.mem[GETIN] = cpu.mem[CHROUT] = RTS;
    next_jiffy = JIFFY;
    interrupts = waits = characters = 0;
    printed[0] = 0;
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
            waits = interrupts;
        }
        if (waits && !(cpu.status & FLAG_I)) interrupt();
        if (interrupts && cpu.pc == IRQ_ENDS) {
            cpu.y = pull();
            cpu.x = pull();
            cpu.a = pull();
            cpu.mem[IRQ_ENDS] = RTI;            /* the step after this ends it */
        }
        if (cpu.pc == CHROUT && characters < sizeof printed - 1) {
            printed[characters++] = cpu.a;
            printed[characters] = 0;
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
