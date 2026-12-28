/* The program of a Mephisto MM V (Ed Schroeder, 1990) in a simulator of its machine. The ROM is not ours and not in the
 * repository: see mm5.py. The machine is that of MAME's hegenerglaser/mm2.cpp, without the module of openings.
 *
 *   mm5 ROM        reads lines, answers each with one:
 *     new                    ok
 *     display                display TEXT */
#define ROCKWELL
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static uint8_t bus_read(uint16_t a);
static void bus_write(uint16_t a, uint8_t v);
#define READ(a) bus_read(a)
#define WRITE(a, v) bus_write((a), (uint8_t)(v))
#include "g65sc02.h"

#define HZ 4915200u
#define NMI 8192u                       /* cycles */
#define MS (HZ / 1000)

static uint8_t ram[0x2000], rom[0x8000];
static uint8_t mux, lamps, latch;       /* of the board: the ranks (low is on) and files; the outputs of $3400 */
static uint32_t shift;                  /* the display: the newest byte is the highest */
static uint8_t pieces[8];               /* on the board, by rank, bit 0 for the file a */
static uint8_t keys[2];                 /* that are down, by row */
static uint64_t next_nmi;

static void fail(const char *why) {
    fprintf(stderr, "mm5: %s\n", why);
    exit(1);
}

static uint8_t bus_read(uint16_t a) {
    if (a >= 0x8000) return rom[a & 0x7FFF];
    if (a < 0x2000) return ram[a];
    if (a >> 10 == 0x2C00 >> 10) return keys[latch >> 7] >> (a & 7) & 1 ? 0x7F : 0xFF;
    if (a >> 10 == 0x3000 >> 10) {
        uint8_t seen = 0xFF;
        for (int rank = 0; rank < 8; rank++)
            if (!(mux >> rank & 1)) seen &= (uint8_t)~pieces[rank];
        return seen;
    }
    return 0xFF;
}

static void bus_write(uint16_t a, uint8_t v) {
    if (a < 0x2000) ram[a] = v;
    else switch (a >> 10) {
    case 0x2000 >> 10: shift = shift >> 8 | (uint32_t)v << 24; break;
    case 0x2400 >> 10: lamps = v; break;
    case 0x2800 >> 10: mux = v; break;
    case 0x3400 >> 10: latch = (uint8_t)((latch & ~(1 << (a & 7))) | (v >> 7) << (a & 7)); break;
    default: break;
    }
}

static void run(uint64_t cycles) {
    for (uint64_t end = cpu.cycles + cycles; cpu.cycles < end;) {
        if (cpu.cycles >= next_nmi) {
            cpu.nmi = true;
            next_nmi += NMI;
        }
        cpu_step();
    }
}

static void new_game(void) {
    static const uint8_t start[8] = { 0xFF, 0xFF, 0, 0, 0, 0, 0xFF, 0xFF };
    memset(ram, 0, sizeof ram);
    memset(&cpu, 0, sizeof cpu);
    memset(keys, 0, sizeof keys);
    memcpy(pieces, start, sizeof pieces);
    mux = 0xFF;
    lamps = latch = 0;
    shift = 0;
    next_nmi = NMI;
    cpu_reset();
    run(1000 * MS);
}

/* The four characters, by their seven segments; a dot is left out, and ? stands for what is no letter here. */
static const char *display(void) {
    static const struct { uint8_t segments; char is; } FONT[] = {
        { 0x00, ' ' }, { 0x73, 'P' }, { 0x38, 'L' }, { 0x77, 'A' }, { 0x6E, 'Y' },
    };
    static char text[5];
    uint32_t data = latch >> 7 ? ~shift : shift;
    for (int i = 0; i < 4; i++) {
        uint8_t segments = data >> (24 - 8 * i) & 0x7F;
        text[i] = '?';
        for (size_t k = 0; k < sizeof FONT / sizeof *FONT; k++)
            if (FONT[k].segments == segments) text[i] = FONT[k].is;
        if (getenv("MM5_RAW")) fprintf(stderr, "%02x ", segments);
    }
    return text;
}

int main(int argc, char **argv) {
    char line[256];
    FILE *file = argc == 2 ? fopen(argv[1], "rb") : NULL;

    if (!file) fail(argc == 2 ? "cannot open the ROM" : "usage: mm5 ROM");
    if (fread(rom, 1, sizeof rom, file) != sizeof rom || fgetc(file) != EOF) fail("the ROM has not 32,768 bytes");
    fclose(file);
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strcmp(line, "new")) { new_game(); puts("ok"); }
        else if (!strcmp(line, "display")) printf("display %s\n", display());
        else fail("a line that means nothing here");
        fflush(stdout);
    }
    return 0;
}
