/* A G65SC02: a 65C02 without RMB, SMB, BBR, BBS, WAI and STP, whose codes do nothing here. Counts cycles as
 * the data sheet does; the reads that a real one makes without use are left out.
 * With ROCKWELL defined it has RMB, SMB, BBR and BBS, as an R65C02 does.
 *
 * Whoever includes it first defines
 *   READ(address)          one byte
 *   WRITE(address, byte)
 * and may look at cpu.cycles in both: it is then the count before the instruction. */
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t cycles;
    uint16_t pc;
    uint8_t a, x, y, s, p;
    bool nmi;               /* an edge that has not been served */
} G65sc02;

enum { FLAG_C = 1, FLAG_Z = 2, FLAG_I = 4, FLAG_D = 8, FLAG_B = 16, FLAG_U = 32, FLAG_V = 64, FLAG_N = 128 };

static G65sc02 cpu;

/* Without what depends on the operands: a page crossed, a branch taken, decimal mode. */
static const uint8_t base_cycles[256] = {
    /*      0 1 2 3 4 5 6 7 8 9 a b c d e f */
    /* 0 */ 7,6,2,1,5,3,5,1,3,2,2,1,6,4,6,1,
    /* 1 */ 2,5,5,1,5,4,6,1,2,4,2,1,6,4,6,1,
    /* 2 */ 6,6,2,1,3,3,5,1,4,2,2,1,4,4,6,1,
    /* 3 */ 2,5,5,1,4,4,6,1,2,4,2,1,4,4,6,1,
    /* 4 */ 6,6,2,1,3,3,5,1,3,2,2,1,3,4,6,1,
    /* 5 */ 2,5,5,1,4,4,6,1,2,4,3,1,8,4,6,1,
    /* 6 */ 6,6,2,1,3,3,5,1,4,2,2,1,6,4,6,1,
    /* 7 */ 2,5,5,1,4,4,6,1,2,4,4,1,6,4,6,1,
    /* 8 */ 2,6,2,1,3,3,3,1,2,2,2,1,4,4,4,1,
    /* 9 */ 2,6,5,1,4,4,4,1,2,5,2,1,4,5,5,1,
    /* a */ 2,6,2,1,3,3,3,1,2,2,2,1,4,4,4,1,
    /* b */ 2,5,5,1,4,4,4,1,2,4,2,1,4,4,4,1,
    /* c */ 2,6,2,1,3,3,5,1,2,2,2,1,4,4,6,1,
    /* d */ 2,5,5,1,4,4,6,1,2,4,3,1,4,4,7,1,
    /* e */ 2,6,2,1,3,3,5,1,2,2,2,1,4,4,6,1,
    /* f */ 2,5,5,1,4,4,6,1,2,4,4,1,4,4,7,1,
};

static inline uint16_t read_word(uint16_t a) {
    uint8_t low = READ(a);
    return (uint16_t)(low | READ((uint16_t)(a + 1)) << 8);
}

static inline void push(uint8_t v) {
    WRITE((uint16_t)(0x100 | cpu.s), v);
    cpu.s--;
}

static inline uint8_t pull(void) {
    cpu.s++;
    return READ((uint16_t)(0x100 | cpu.s));
}

static inline void set_nz(uint8_t v) {
    cpu.p = (uint8_t)((cpu.p & ~(FLAG_N | FLAG_Z)) | (v & FLAG_N) | (v ? 0 : FLAG_Z));
}

static inline void set_flag(uint8_t flag, bool on) {
    cpu.p = (uint8_t)(on ? cpu.p | flag : cpu.p & ~flag);
}

static void add(uint8_t v) {
    int carry = cpu.p & FLAG_C, sum = cpu.a + v + carry;
    if (cpu.p & FLAG_D) {
        int low = (cpu.a & 15) + (v & 15) + carry;
        if (low > 9) low = ((low + 6) & 15) + 16;
        sum = (cpu.a & 0xF0) + (v & 0xF0) + low;
        set_flag(FLAG_V, ~(cpu.a ^ v) & (cpu.a ^ sum) & 0x80);
        if (sum > 0x9F) sum += 0x60;
        cpu.cycles++;
    } else {
        set_flag(FLAG_V, ~(cpu.a ^ v) & (cpu.a ^ sum) & 0x80);
    }
    set_flag(FLAG_C, sum > 0xFF);
    set_nz(cpu.a = (uint8_t)sum);
}

static void subtract(uint8_t v) {
    int borrow = ~cpu.p & FLAG_C, difference = cpu.a - v - borrow, result = difference;
    if (cpu.p & FLAG_D) {
        if (difference < 0) result -= 0x60;
        if ((cpu.a & 15) - (v & 15) - borrow < 0) result -= 6;
        cpu.cycles++;
    }
    set_flag(FLAG_V, (cpu.a ^ v) & (cpu.a ^ difference) & 0x80);
    set_flag(FLAG_C, difference >= 0);
    set_nz(cpu.a = (uint8_t)result);
}

static inline void compare(uint8_t reg, uint8_t v) {
    set_flag(FLAG_C, reg >= v);
    set_nz((uint8_t)(reg - v));
}

static inline void bit(uint8_t v) {
    cpu.p = (uint8_t)((cpu.p & ~(FLAG_N | FLAG_V | FLAG_Z)) | (v & (FLAG_N | FLAG_V)) | (v & cpu.a ? 0 : FLAG_Z));
}

/* ASL, ROL, LSR, ROR as in bits 5 to 7 of their codes. */
static inline uint8_t shifted(int kind, uint8_t v) {
    uint8_t in = kind & 1 ? cpu.p & FLAG_C : 0, out;
    if (kind & 2) {
        out = (uint8_t)(v >> 1 | in << 7);
        set_flag(FLAG_C, v & 1);
    } else {
        out = (uint8_t)(v << 1 | in);
        set_flag(FLAG_C, v & 0x80);
    }
    set_nz(out);
    return out;
}

static inline void branch(bool taken) {
    int8_t offset = (int8_t)READ(cpu.pc);
    cpu.pc++;
    if (taken) {
        uint16_t to = (uint16_t)(cpu.pc + offset);
        cpu.cycles += 1 + ((to ^ cpu.pc) >> 8 != 0);
        cpu.pc = to;
    }
}

static inline void interrupt(uint16_t vector, uint8_t p) {
    push((uint8_t)(cpu.pc >> 8));
    push((uint8_t)cpu.pc);
    push(p);
    cpu.p = (uint8_t)((cpu.p | FLAG_I) & ~FLAG_D);
    cpu.pc = read_word(vector);
}

/* The registers keep what they hold, as on a real one. */
static inline void cpu_reset(void) {
    cpu.s = (uint8_t)(cpu.s - 3);
    cpu.p = (uint8_t)((cpu.p | FLAG_I | FLAG_U | FLAG_B) & ~FLAG_D);
    cpu.nmi = false;
    cpu.pc = read_word(0xFFFC);
    cpu.cycles += 7;
}

/* Addresses of operands. Those that end in _r cost a cycle more when they cross a page. */
static inline uint16_t indexed_r(uint16_t base, uint8_t index) {
    uint16_t a = (uint16_t)(base + index);
    cpu.cycles += (a ^ base) >> 8 != 0;
    return a;
}
static inline uint8_t zero(void) { return READ(cpu.pc++); }
static inline uint8_t zero_x(void) { return (uint8_t)(zero() + cpu.x); }
static inline uint8_t zero_y(void) { return (uint8_t)(zero() + cpu.y); }
static inline uint16_t absolute(void) { uint16_t a = read_word(cpu.pc); cpu.pc += 2; return a; }
static inline uint16_t pointer(uint8_t z) {
    uint8_t low = READ(z);
    return (uint16_t)(low | READ((uint8_t)(z + 1)) << 8);
}

/* The operand of ORA, AND, EOR, ADC, STA, LDA, CMP and SBC, by the low five bits of their codes. */
static inline uint16_t operand(uint8_t code, bool store) {
    uint16_t base;
    switch (code & 0x1F) {
    case 0x01: return pointer(zero_x());
    case 0x05: return zero();
    case 0x09: return cpu.pc++;
    case 0x0D: return absolute();
    case 0x11: base = pointer(zero()); return store ? (uint16_t)(base + cpu.y) : indexed_r(base, cpu.y);
    case 0x12: return pointer(zero());
    case 0x15: return zero_x();
    case 0x19: base = absolute(); return store ? (uint16_t)(base + cpu.y) : indexed_r(base, cpu.y);
    default:   base = absolute(); return store ? (uint16_t)(base + cpu.x) : indexed_r(base, cpu.x);
    }
}

/* One instruction, or the service of an NMI. There is no IRQ on the card. */
static inline void cpu_step(void) {
    uint16_t a;
    uint8_t v;

    if (cpu.nmi) {
        cpu.nmi = false;
        interrupt(0xFFFA, (uint8_t)((cpu.p & ~FLAG_B) | FLAG_U));
        cpu.cycles += 7;
        return;
    }
    uint8_t code = READ(cpu.pc);
    cpu.pc++;
    unsigned cycles = base_cycles[code];

    switch (code) {
#define EIGHT(first) case first + 0x01: case first + 0x05: case first + 0x09: case first + 0x0D: case first + 0x11: \
                     case first + 0x12: case first + 0x15: case first + 0x19: case first + 0x1D
    EIGHT(0x00): set_nz(cpu.a |= READ(operand(code, false))); break;
    EIGHT(0x20): set_nz(cpu.a &= READ(operand(code, false))); break;
    EIGHT(0x40): set_nz(cpu.a ^= READ(operand(code, false))); break;
    EIGHT(0x60): add(READ(operand(code, false))); break;
    case 0x81: case 0x85: case 0x8D: case 0x91: case 0x92: case 0x95: case 0x99: case 0x9D:
        WRITE(operand(code, true), cpu.a); break;
    EIGHT(0xA0): set_nz(cpu.a = READ(operand(code, false))); break;
    EIGHT(0xC0): compare(cpu.a, READ(operand(code, false))); break;
    EIGHT(0xE0): subtract(READ(operand(code, false))); break;
#undef EIGHT

    case 0x89: v = zero(); set_flag(FLAG_Z, !(cpu.a & v)); break;      /* BIT # leaves N and V */
    case 0x24: bit(READ(zero())); break;
    case 0x34: bit(READ(zero_x())); break;
    case 0x2C: bit(READ(absolute())); break;
    case 0x3C: bit(READ(indexed_r(absolute(), cpu.x))); break;

    case 0x04: a = zero(); goto tsb;
    case 0x0C: a = absolute();
    tsb: v = READ(a); set_flag(FLAG_Z, !(cpu.a & v)); WRITE(a, v | cpu.a); break;
    case 0x14: a = zero(); goto trb;
    case 0x1C: a = absolute();
    trb: v = READ(a); set_flag(FLAG_Z, !(cpu.a & v)); WRITE(a, (uint8_t)(v & ~cpu.a)); break;

    case 0x06: case 0x26: case 0x46: case 0x66: a = zero(); goto shift;
    case 0x16: case 0x36: case 0x56: case 0x76: a = zero_x(); goto shift;
    case 0x0E: case 0x2E: case 0x4E: case 0x6E: a = absolute(); goto shift;
    case 0x1E: case 0x3E: case 0x5E: case 0x7E: a = indexed_r(absolute(), cpu.x);
    shift: v = shifted(code >> 5, READ(a)); WRITE(a, v); break;
    case 0x0A: case 0x2A: case 0x4A: case 0x6A: cpu.a = shifted(code >> 5, cpu.a); break;

    case 0xC6: a = zero(); goto decrement;
    case 0xD6: a = zero_x(); goto decrement;
    case 0xCE: a = absolute(); goto decrement;
    case 0xDE: a = (uint16_t)(absolute() + cpu.x);
    decrement: v = (uint8_t)(READ(a) - 1); set_nz(v); WRITE(a, v); break;
    case 0xE6: a = zero(); goto increment;
    case 0xF6: a = zero_x(); goto increment;
    case 0xEE: a = absolute(); goto increment;
    case 0xFE: a = (uint16_t)(absolute() + cpu.x);
    increment: v = (uint8_t)(READ(a) + 1); set_nz(v); WRITE(a, v); break;
    case 0x1A: set_nz(++cpu.a); break;
    case 0x3A: set_nz(--cpu.a); break;
    case 0xCA: set_nz(--cpu.x); break;
    case 0x88: set_nz(--cpu.y); break;
    case 0xE8: set_nz(++cpu.x); break;
    case 0xC8: set_nz(++cpu.y); break;

    case 0xA2: set_nz(cpu.x = READ(cpu.pc++)); break;
    case 0xA6: set_nz(cpu.x = READ(zero())); break;
    case 0xB6: set_nz(cpu.x = READ(zero_y())); break;
    case 0xAE: set_nz(cpu.x = READ(absolute())); break;
    case 0xBE: set_nz(cpu.x = READ(indexed_r(absolute(), cpu.y))); break;
    case 0xA0: set_nz(cpu.y = READ(cpu.pc++)); break;
    case 0xA4: set_nz(cpu.y = READ(zero())); break;
    case 0xB4: set_nz(cpu.y = READ(zero_x())); break;
    case 0xAC: set_nz(cpu.y = READ(absolute())); break;
    case 0xBC: set_nz(cpu.y = READ(indexed_r(absolute(), cpu.x))); break;
    case 0x86: WRITE(zero(), cpu.x); break;
    case 0x96: WRITE(zero_y(), cpu.x); break;
    case 0x8E: WRITE(absolute(), cpu.x); break;
    case 0x84: WRITE(zero(), cpu.y); break;
    case 0x94: WRITE(zero_x(), cpu.y); break;
    case 0x8C: WRITE(absolute(), cpu.y); break;
    case 0x64: WRITE(zero(), 0); break;
    case 0x74: WRITE(zero_x(), 0); break;
    case 0x9C: WRITE(absolute(), 0); break;
    case 0x9E: WRITE((uint16_t)(absolute() + cpu.x), 0); break;
    case 0xE0: compare(cpu.x, READ(cpu.pc++)); break;
    case 0xE4: compare(cpu.x, READ(zero())); break;
    case 0xEC: compare(cpu.x, READ(absolute())); break;
    case 0xC0: compare(cpu.y, READ(cpu.pc++)); break;
    case 0xC4: compare(cpu.y, READ(zero())); break;
    case 0xCC: compare(cpu.y, READ(absolute())); break;

    case 0xAA: set_nz(cpu.x = cpu.a); break;
    case 0x8A: set_nz(cpu.a = cpu.x); break;
    case 0xA8: set_nz(cpu.y = cpu.a); break;
    case 0x98: set_nz(cpu.a = cpu.y); break;
    case 0xBA: set_nz(cpu.x = cpu.s); break;
    case 0x9A: cpu.s = cpu.x; break;
    case 0x48: push(cpu.a); break;
    case 0xDA: push(cpu.x); break;
    case 0x5A: push(cpu.y); break;
    case 0x08: push(cpu.p | FLAG_B | FLAG_U); break;
    case 0x68: set_nz(cpu.a = pull()); break;
    case 0xFA: set_nz(cpu.x = pull()); break;
    case 0x7A: set_nz(cpu.y = pull()); break;
    case 0x28: cpu.p = pull() | FLAG_B | FLAG_U; break;
    case 0x18: set_flag(FLAG_C, false); break;
    case 0x38: set_flag(FLAG_C, true); break;
    case 0x58: set_flag(FLAG_I, false); break;
    case 0x78: set_flag(FLAG_I, true); break;
    case 0xB8: set_flag(FLAG_V, false); break;
    case 0xD8: set_flag(FLAG_D, false); break;
    case 0xF8: set_flag(FLAG_D, true); break;

    case 0x10: branch(!(cpu.p & FLAG_N)); break;
    case 0x30: branch(cpu.p & FLAG_N); break;
    case 0x50: branch(!(cpu.p & FLAG_V)); break;
    case 0x70: branch(cpu.p & FLAG_V); break;
    case 0x80: branch(true); break;
    case 0x90: branch(!(cpu.p & FLAG_C)); break;
    case 0xB0: branch(cpu.p & FLAG_C); break;
    case 0xD0: branch(!(cpu.p & FLAG_Z)); break;
    case 0xF0: branch(cpu.p & FLAG_Z); break;

    case 0x4C: cpu.pc = absolute(); break;
    case 0x6C: cpu.pc = read_word(absolute()); break;                   /* the right page, unlike NMOS */
    case 0x7C: cpu.pc = read_word((uint16_t)(absolute() + cpu.x)); break;
    case 0x20:
        v = READ(cpu.pc);
        cpu.pc++;
        push((uint8_t)(cpu.pc >> 8));
        push((uint8_t)cpu.pc);
        cpu.pc = (uint16_t)(v | READ(cpu.pc) << 8);
        break;
    case 0x60: v = pull(); cpu.pc = (uint16_t)((v | pull() << 8) + 1); break;
    case 0x40:
        cpu.p = pull() | FLAG_B | FLAG_U;
        v = pull();
        cpu.pc = (uint16_t)(v | pull() << 8);
        break;
    case 0x00: cpu.pc++; interrupt(0xFFFE, cpu.p | FLAG_B | FLAG_U); break;

    /* The rest does nothing, by the length of its operand. */
    case 0x5C: case 0xDC: case 0xFC: cpu.pc += 2; break;
    case 0x02: case 0x22: case 0x42: case 0x62: case 0x82: case 0xC2: case 0xE2: case 0x44: case 0x54:
    case 0xD4: case 0xF4: cpu.pc++; break;
    default:
#ifdef ROCKWELL
        if ((code & 7) == 7) {
            uint8_t bit = (uint8_t)(1 << (code >> 4 & 7));
            cycles = 5;
            a = zero();
            v = READ(a);
            if (code & 8) branch(!(v & bit) == !(code & 0x80));                 /* BBR, BBS */
            else WRITE(a, code & 0x80 ? v | bit : v & ~bit);                    /* RMB, SMB */
        }
#endif
        break;
    }
    cpu.cycles += cycles;
}
