#include "nmos6502.h"

#include <stdio.h>
#include <stdlib.h>
#ifdef COVERAGE
#include <string.h>
#include <unistd.h>
#endif

static uint8_t rd(cpu6502_t *c, uint16_t a) { return c->read_hook ? c->read_hook(c, a) : c->mem[a]; }

static void wr(cpu6502_t *c, uint16_t a, uint8_t v)
{
    if (c->write_hook) c->write_hook(c, a, v);
    else c->mem[a] = v;
}

static void flag(cpu6502_t *c, uint8_t mask, int on)
{
    c->status = on ? c->status | mask : c->status & ~mask;
}

static void set_zn(cpu6502_t *c, uint8_t v)
{
    flag(c, FLAG_Z, v == 0);
    flag(c, FLAG_N, v & 0x80);
}

static void compare(cpu6502_t *c, uint8_t reg, uint8_t v)
{
    flag(c, FLAG_C, reg >= v);
    set_zn(c, reg - v);
}

static void add(cpu6502_t *c, uint8_t v)
{
    unsigned sum = c->a + v + (c->status & FLAG_C);

    flag(c, FLAG_C, sum > 0xFF);
    flag(c, FLAG_V, ~(c->a ^ v) & (c->a ^ sum) & 0x80);
    c->a = sum;
    set_zn(c, c->a);
}

static void refuse(const cpu6502_t *c, uint8_t op, const char *why)
{
    fprintf(stderr, "opcode %02X at %04X: %s\n", op, (unsigned)c->pc, why);
    exit(1);
}

static void immediate(cpu6502_t *c, uint8_t op)
{
    uint8_t v = rd(c, c->pc + 1), carry = c->status & FLAG_C;

    c->pc += 2;
    c->cycles += 2;
    switch (op) {
    case 0x0B: case 0x2B:                   /* ANC */
        c->a &= v;
        flag(c, FLAG_C, c->a & 0x80);
        break;
    case 0x4B:                              /* ALR */
        c->a &= v;
        flag(c, FLAG_C, c->a & 1);
        c->a >>= 1;
        break;
    case 0x6B:                              /* ARR */
        c->a = (c->a & v) >> 1 | carry << 7;
        flag(c, FLAG_C, c->a & 0x40);
        flag(c, FLAG_V, (c->a ^ c->a << 1) & 0x40);
        break;
    default:                                /* SBX */
        compare(c, c->a & c->x, v);         /* sets Z and N too */
        c->x = (c->a & c->x) - v;
        return;
    }
    set_zn(c, c->a);
}

/* Opcodes ending in binary 11, by bits 5 to 7. */
enum { SLO, RLA, SRE, RRA, SAX, LAX, DCP, ISC };

#ifdef COVERAGE
static uint8_t step(cpu6502_t *c);
static uint8_t happened[65536], loaded[65536];
static uint16_t image_at;
static size_t image_size;

static void coverage_end(void)
{
    char path[1024];
    const char *directory = getenv("COVERAGE_6502");
    int file;

    if (!directory) {                   /* a test that leaves it out would not be counted, and nobody would know */
        fputs("COVERAGE_6502 is not set\n", stderr);
        _exit(1);
    }
    snprintf(path, sizeof path, "%s/XXXXXX", directory);
    if ((file = mkstemp(path)) < 0 || write(file, loaded, image_size) != (ssize_t)image_size
        || write(file, happened + image_at, image_size) != (ssize_t)image_size || close(file)) {
        perror(path);
        _exit(1);
    }
}

void coverage_begin(const cpu6502_t *c, uint16_t start, size_t size)
{
    memcpy(loaded, c->mem + start, size);
    image_at = start;
    image_size = size;
    atexit(coverage_end);
}

uint8_t nmos6502_step(cpu6502_t *c)
{
    uint16_t pc = c->pc;
    uint8_t op = step(c);

    happened[pc] |= COVERAGE_RAN;
    if ((op & 0x1F) == 0x10) happened[pc] |= c->pc == (uint16_t)(pc + 2) ? COVERAGE_NOT_TAKEN : COVERAGE_TAKEN;
    return op;
}

#define nmos6502_step step
#endif

uint8_t nmos6502_step(cpu6502_t *c)
{
    uint8_t op = rd(c, c->pc), kind = op >> 5, mode = op & 0x1F, carry, v;
    /* LAX and SAX index with Y where the others index with X. */
    uint8_t index = kind == SAX || kind == LAX ? c->y : c->x;
    uint16_t base, address;
    int extra;      /* cycles over those of a zero-page access */

    if (op == 0x0B || op == 0x2B || op == 0x4B || op == 0x6B || op == 0xCB) {
        if (op == 0x6B && c->status & FLAG_D) refuse(c, op, "decimal mode is not implemented");
        immediate(c, op);
        return op;
    }
    if ((op & 3) != 3) {
        /* The NOPs that take operands, SHX, SHY, the one-byte NOPs and the JAMs. */
        static const uint8_t UNDOCUMENTED[] = {
            0x02, 0x04, 0x0C, 0x12, 0x14, 0x1A, 0x1C, 0x22, 0x32, 0x34, 0x3A, 0x3C, 0x42, 0x44,
            0x52, 0x54, 0x5A, 0x5C, 0x62, 0x64, 0x72, 0x74, 0x7A, 0x7C, 0x80, 0x82, 0x89, 0x92,
            0x9C, 0x9E, 0xB2, 0xC2, 0xD2, 0xD4, 0xDA, 0xDC, 0xE2, 0xF2, 0xF4, 0xFA, 0xFC };
        for (unsigned i = 0; i < sizeof UNDOCUMENTED; i++)
            if (op == UNDOCUMENTED[i]) refuse(c, op, "undocumented and not allowed");
        return cpu6502_step(c);
    }
    if (mode == 0x0B                                    /* ANE, LAX #, SBC # */
        || (mode == 0x1B && (kind == SAX || kind == LAX))       /* TAS, LAS */
        || op == 0x93 || op == 0x9F)                            /* SHA */
        refuse(c, op, "undocumented and not allowed");
    if ((kind == RRA || kind == ISC) && c->status & FLAG_D)
        refuse(c, op, "decimal mode is not implemented");

    base = rd(c, c->pc + 1);
    c->pc += 2;
    if (mode >= 0x1B) index = mode == 0x1B ? c->y : index;
    if ((mode & 0x0C) == 0x0C || mode == 0x1B) base |= rd(c, c->pc++) << 8;
    switch (mode) {
    case 0x03:                                          /* (zp,X) */
        base = (uint8_t)(base + c->x);
        address = rd(c, base) | rd(c, (uint8_t)(base + 1)) << 8;
        extra = 3;
        break;
    case 0x07: address = base; extra = 0; break;        /* zp */
    case 0x0F: address = base; extra = 1; break;        /* abs */
    case 0x17: address = (uint8_t)(base + index); extra = 1; break;     /* zp,X or zp,Y */
    case 0x13:                                          /* (zp),Y */
        index = c->y;
        base = rd(c, base) | rd(c, (uint8_t)(base + 1)) << 8;
        /* fall through */
    default:                                            /* abs,X or abs,Y */
        address = base + index;
        extra = mode == 0x13 ? 2 : 1;
        /* A read pays for a page crossing, a read-modify-write always. */
        if (kind != LAX || (base ^ address) & 0xFF00) extra++;
    }

    c->cycles += extra + (kind == SAX || kind == LAX ? 3 : 5);
    if (kind == SAX) {
        wr(c, address, c->a & c->x);
        return op;
    }
    v = rd(c, address);
    if (kind == LAX) {
        c->a = c->x = v;
        set_zn(c, v);
        return op;
    }
    carry = c->status & FLAG_C;
    switch (kind) {
    case SLO: flag(c, FLAG_C, v & 0x80); v <<= 1; break;
    case RLA: flag(c, FLAG_C, v & 0x80); v = v << 1 | carry; break;
    case SRE: flag(c, FLAG_C, v & 1); v >>= 1; break;
    case RRA: flag(c, FLAG_C, v & 1); v = v >> 1 | carry << 7; break;
    case DCP: v--; break;
    case ISC: v++; break;
    }
    wr(c, address, v);
    switch (kind) {
    case SLO: c->a |= v; set_zn(c, c->a); break;
    case RLA: c->a &= v; set_zn(c, c->a); break;
    case SRE: c->a ^= v; set_zn(c, c->a); break;
    case RRA: add(c, v); break;
    case DCP: compare(c, c->a, v); break;
    case ISC: add(c, ~v); break;
    }
    return op;
}
