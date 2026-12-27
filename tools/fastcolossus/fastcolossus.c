/* fastcolossus.c -- run real Colossus 4.0 on the fast cpu6502 functional core.
 *
 * VICE in warp mode is too slow for matches of hundreds of games.
 *
 * Colossus needs a full C64 environment, not flat RAM: KERNAL/BASIC ROM, $01
 * banking, CIA1 timers + the 60Hz jiffy IRQ, VIC raster. We layer that over
 * cpu6502.c via its read/write hooks and load a VICE-captured ready-state
 * snapshot (build/colossus_extract/runtime/ready*, see docs/colossus.md).
 *
 * Drives one Colossus process across a whole game over stdin/stdout, so its internal board state
 * stays live between moves. It is started in the repository root and says READY. Line protocol,
 * numbers in hex but for n:
 *   P addr b0 b1 ...   poke RAM                                -> OK
 *   R n                run n CPU cycles with the jiffy IRQ     -> OK
 *   M addr len         dump len RAM bytes from addr            -> M b0 b1 ...
 *   Q                  quit
 */
#include "cpu6502.h"
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RUNTIME "build/colossus_extract/runtime/"

/* ---- C64 memory environment layered over cpu6502.c's mem[] (= RAM) ---- */
typedef struct {
    uint8_t basic[0x2000];    /* $A000-$BFFF */
    uint8_t kernal[0x2000];   /* $E000-$FFFF */
    uint8_t chargen[0x1000];  /* $D000-$DFFF when banked in */
    uint8_t io[0x1000];       /* $D000-$DFFF I/O shadow (VIC/SID/CIA regs) */
    uint64_t dc0d_acked;      /* last jiffy period whose CIA1 ICR was read */
} c64_t;

static int loram(cpu6502_t *c)  { return c->mem[1] & 1; }
static int hiram(cpu6502_t *c)  { return c->mem[1] & 2; }
static int charen(cpu6502_t *c) { return c->mem[1] & 4; }

/* PAL timing as the C# runner served it: Colossus reads these as entropy/index
 * and (critically) needs the jiffy IRQ to not freeze check-evasion state. */
static int      raster(cpu6502_t *c) { return (int)((c->cycles / 63) % 312); }
static uint16_t timerA(cpu6502_t *c) { return (uint16_t)(16421 - (c->cycles % 16422)); }
static uint16_t timerB(cpu6502_t *c) { return (uint16_t)(0xFFFF - (c->cycles % 0x10000)); }

/* CIA1 Time-of-Day clock ($DC08-$DC0B): tenths tick at 10 Hz. Colossus POLLS the
 * TOD for its game clock -- a static value freezes that poll (the stall). PAL CPU
 * ~985248 Hz -> ~98525 cycles per tenth. Live (unlatched) reads are enough for the
 * tenths-polling that was hanging. */
static uint8_t  bcd(int v)            { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
static long     tod_tenths(cpu6502_t *c) { return (long)(c->cycles / 98525); }

static uint8_t c64_read(cpu6502_t *c, uint16_t a) {
    c64_t *m = (c64_t *)c->hook_ctx;
    if (a == 0x0000 || a == 0x0001) return c->mem[a];           /* CPU port */
    if (a >= 0xA000 && a <= 0xBFFF)
        return (loram(c) && hiram(c)) ? m->basic[a - 0xA000] : c->mem[a];
    if (a >= 0xD000 && a <= 0xDFFF) {
        if (!loram(c) && !hiram(c)) return c->mem[a];           /* RAM */
        if (!charen(c))            return m->chargen[a - 0xD000];
        switch (a) {                                            /* I/O */
            case 0xDC08: return bcd((int)(tod_tenths(c) % 10));         /* TOD 1/10 s */
            case 0xDC09: return bcd((int)((tod_tenths(c) / 10) % 60));  /* TOD seconds */
            case 0xDC0A: return bcd((int)((tod_tenths(c) / 600) % 60)); /* TOD minutes */
            case 0xDC0B: { int h = (int)((tod_tenths(c) / 36000) % 12); return bcd(h ? h : 12); }
            case 0xD012: return (uint8_t)(raster(c) & 0xFF);
            case 0xD011: return (uint8_t)((m->io[0x11] & 0x7F) | (((raster(c) >> 8) & 1) << 7));
            case 0xDC04: return (uint8_t)(timerA(c) & 0xFF);
            case 0xDC05: return (uint8_t)(timerA(c) >> 8);
            case 0xDC06: return (uint8_t)(timerB(c) & 0xFF);
            case 0xDC07: return (uint8_t)(timerB(c) >> 8);
            case 0xDC00: return 0xFF;   /* keyboard matrix port A: no key (we use the buffer) */
            case 0xDC01: return 0xFF;   /* keyboard matrix port B */
            case 0xDC0D: {              /* CIA1 ICR: Timer A underflow, latched, clear-on-read */
                uint64_t period = c->cycles / 16422;
                if (period > m->dc0d_acked) { m->dc0d_acked = period; return 0x81; } /* IRQ|TA */
                return 0x00;
            }
            default:     return m->io[a - 0xD000];
        }
    }
    if (a >= 0xE000 && hiram(c)) return m->kernal[a - 0xE000];
    return c->mem[a];
}

static void c64_write(cpu6502_t *c, uint16_t a, uint8_t v) {
    c64_t *m = (c64_t *)c->hook_ctx;
    /* Writes to the I/O window hit I/O; writes everywhere else (incl. under ROM)
     * hit the underlying RAM. */
    if (a >= 0xD000 && a <= 0xDFFF && (loram(c) || hiram(c)) && charen(c)) {
        m->io[a - 0xD000] = v;
        return;
    }
    c->mem[a] = v;
}

/* ---- helpers ---- */
static void load64k(const char *path, uint8_t *dst) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    size_t n = fread(dst, 1, 0x10000, f);
    fclose(f);
    if (n != 0x10000) { fprintf(stderr, "%s: read %zu bytes (want 65536)\n", path, n); exit(2); }
}

/* IRQ delivery (standard NMOS, vectoring through $FFFE which banks to KERNAL). */
static void deliver_irq(cpu6502_t *c) {
    c->mem[0x100 + c->sp] = (uint8_t)(c->pc >> 8);   c->sp--;
    c->mem[0x100 + c->sp] = (uint8_t)(c->pc & 0xFF); c->sp--;
    c->mem[0x100 + c->sp] = (uint8_t)((c->status & ~FLAG_B) | FLAG_U); c->sp--;
    c->status |= FLAG_I;
    c->pc = (uint16_t)c64_read(c, 0xFFFE) | ((uint16_t)c64_read(c, 0xFFFF) << 8);
    c->cycles += 7;
}

static int run_server(cpu6502_t *c) {
    uint64_t next_irq = 16421;
    int irq_pending = 0;
    char line[1024];
    setvbuf(stdout, NULL, _IOLBF, 0);
    fprintf(stdout, "READY\n"); fflush(stdout);
    while (fgets(line, sizeof line, stdin)) {
        char *cmd = strtok(line, " \t\r\n");
        if (!cmd) continue;
        if (cmd[0] == 'Q') { return 0; }
        else if (cmd[0] == 'R') {
            char *tok = strtok(NULL, " \t\r\n");
            long n = tok ? atol(tok) : 0;
            uint64_t target = c->cycles + (uint64_t)n;
            while (c->cycles < target) {
                /* Latch the jiffy IRQ until the I flag clears (the line stays asserted,
                 * like the CIA). Dropping it when I=1 was starving Colossus's timing. */
                if (c->cycles >= next_irq) { next_irq += 16421; irq_pending = 1; }
                if (irq_pending && !(c->status & FLAG_I)) { deliver_irq(c); irq_pending = 0; }
                cpu6502_step(c);
            }
            fprintf(stdout, "OK\n");
        }
        else if (cmd[0] == 'P') {
            char *ta = strtok(NULL, " \t\r\n");
            unsigned addr = ta ? (unsigned)strtol(ta, NULL, 16) : 0;
            char *tok;
            while ((tok = strtok(NULL, " \t\r\n")))
                c->mem[(addr++) & 0xFFFF] = (uint8_t)strtol(tok, NULL, 16);
            fprintf(stdout, "OK\n");
        }
        else if (cmd[0] == 'M') {
            char *ta = strtok(NULL, " \t\r\n");
            char *tl = strtok(NULL, " \t\r\n");
            unsigned addr = ta ? (unsigned)strtol(ta, NULL, 16) : 0;
            unsigned len  = tl ? (unsigned)strtol(tl, NULL, 16) : 0;
            fputs("M", stdout);
            for (unsigned i = 0; i < len; i++)
                fprintf(stdout, " %02x", c->mem[(addr + i) & 0xFFFF]);
            fputc('\n', stdout);
        }
        else { fprintf(stdout, "ERR\n"); }
        fflush(stdout);
    }
    return 0;
}

int main(void) {
    const char *ram_path = RUNTIME "ready.ram.bin";
    const char *cpu_path = RUNTIME "ready_cpu.ram.bin";

    cpu6502_t *c = calloc(1, sizeof *c);
    c64_t *m = calloc(1, sizeof *m);

    /* RAM view -> mem[]; CPU view -> extract banked ROM/IO. */
    load64k(ram_path, c->mem);
    uint8_t *cpuview = malloc(0x10000);
    load64k(cpu_path, cpuview);
    memcpy(m->basic,  cpuview + 0xA000, 0x2000);
    memcpy(m->kernal, cpuview + 0xE000, 0x2000);
    memcpy(m->io,     cpuview + 0xD000, 0x1000);
    free(cpuview);

    /* Chargen ROM ($D000-$DFFF when charen=0): not in the cpu-view snapshot
     * (captured with I/O banked). Colossus copies chargen to build its board
     * glyphs at setup; without it that routine spins. */
    const char *cg = getenv("FC_CHARGEN");
    char cgbuf[512];
    if (!cg) { snprintf(cgbuf, sizeof cgbuf, "%s/Git/vice-macos/vice/data/C64/chargen-901225-01.bin", getenv("HOME")); cg = cgbuf; }
    FILE *cf = fopen(cg, "rb");
    if (cf) { if (fread(m->chargen, 1, 0x1000, cf) != 0x1000) fprintf(stderr, "warn: short chargen\n"); fclose(cf); }
    else fprintf(stderr, "warn: no chargen at %s (board glyphs will be blank)\n", cg);

    c->read_hook = c64_read;
    c->write_hook = c64_write;
    c->hook_ctx = m;

    /* The RAM-view snapshot's $00/$01 are the bytes UNDER the CPU port, not the
     * effective banking latch (which a RAM dump can't capture). Force the normal
     * running-C64 banking so KERNAL+BASIC+I/O are visible: $01=$37, DDR $00=$2F.
     * Without this, $01=0 banks everything to RAM and PC=$F155 executes garbage. */
    c->mem[0x0000] = 0x2F;
    c->mem[0x0001] = 0x36;  /* KERNAL+IO in, BASIC OUT (game banking) */

    /* The registers when it waits for input, as VICE showed them. */
    c->pc = 61781;          /* 0xF155, KERNAL keyboard-wait loop */
    c->sp = 0xF5;
    c->a = c->x = c->y = 0;
    c->status = FLAG_U | FLAG_Z | FLAG_C;   /* C=1 Z=1 */

    return run_server(c);
}
