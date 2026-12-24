/* Writes the fixed tables of the 6502 core as assembler source. The bits of JOINED have
 * their names in layout.inc. */
#include <stdint.h>
#include <stdio.h>

enum { ON_LINE = 0x80, ORTHO = 0x40, DIAGONAL = 0x20, WHITE_PAWN = 0x10, BLACK_PAWN = 0x08,
       KNIGHT_JUMP = 0x01 };
enum { PAWN = 1, KNIGHT, BISHOP, ROOK, QUEEN, KING, BLACK = 8 };
enum { CENTRE = 0x78 };

/* By what JOINED has for a line: 2 * i is the direction, odd i stepping back. */
static const int STEP[2][4] = { { 0x01, -0x01, 0x10, -0x10 }, { 0x11, -0x11, 0x0F, -0x0F } };
static const char *const RAY[2][4] = { { "right", "left", "up", "down" },
                                       { "up_right", "down_left", "up_left", "down_right" } };

static uint8_t joined[256];

static void fill_joined(void)
{
    static const int JUMP[4] = { 0x21, 0x1F, 0x12, 0x0E };

    joined[CENTRE] = ON_LINE;
    for (int diagonal = 0; diagonal < 2; diagonal++)
        for (int i = 0; i < 4; i++)
            for (int n = 1; n <= 7; n++)
                joined[CENTRE + n * STEP[diagonal][i]] =
                    ON_LINE | (diagonal ? DIAGONAL : ORTHO) | i << 1
                    | (diagonal && n == 1 ? (STEP[1][i] < 0 ? WHITE_PAWN : BLACK_PAWN) : 0);
    for (int i = 0; i < 4; i++)
        joined[CENTRE + JUMP[i]] = joined[CENTRE - JUMP[i]] = KNIGHT_JUMP;
}

static void print_bytes(const char *name, const uint8_t *bytes, int count)
{
    printf("        .globl %s\n%s:\n", name, name);
    for (int i = 0; i < count; i++)
        printf("%s%d%s", i % 16 ? "," : "        .byte ", bytes[i],
               i % 16 == 15 || i == count - 1 ? "\n" : "");
}

/* A piece at the end of a ray: after EOR with the side to move, 0 is an enemy that slides
 * along such a line. */
static void print_seen(const char *name, int slider)
{
    uint8_t seen[16];

    for (int piece = 0; piece < 16; piece++) {
        int type = piece & 7, colour = piece & BLACK;
        seen[piece] = type == slider || type == QUEEN ? colour ^ BLACK : 0xFF;
    }
    print_bytes(name, seen, 16);
}

/* Attackers from the end of a diagonal: 0x80 for black ones, 0 for white, 1 for the rest. */
static void print_diagonal(const char *name, int king, int pawn)
{
    uint8_t table[16];

    for (int piece = 0; piece < 16; piece++) {
        int type = piece & 7, colour = piece & BLACK;
        int attacks = type == BISHOP || type == QUEEN || (type == KING && king)
                      || (type == PAWN && pawn);
        table[piece] = !attacks ? 1 : colour ? 0x80 : 0;
    }
    print_bytes(name, table, 16);
}

int main(void)
{
    static const uint8_t ATTACKS[16] = {
        [PAWN] = WHITE_PAWN, [PAWN | BLACK] = BLACK_PAWN,
        [KNIGHT] = KNIGHT_JUMP, [KNIGHT | BLACK] = KNIGHT_JUMP,
        [BISHOP] = DIAGONAL, [BISHOP | BLACK] = DIAGONAL, [ROOK] = ORTHO, [ROOK | BLACK] = ORTHO,
        [QUEEN] = ORTHO | DIAGONAL, [QUEEN | BLACK] = ORTHO | DIAGONAL,
    };
    uint8_t toward[40] = { 0 };

    fill_joined();
    puts("; Written by gen_tables.c.\n        .section .rodata.joined,\"a\"\n        .p2align 8");
    print_bytes("JOINED", joined, 256);

    /* One page. The vectors of the rays are at the offsets JOINED has for their lines, so
     * that byte can be the low half of the address in a JMP (). */
    puts("        .section .rodata.rays,\"a\"\n        .p2align 8\n        .globl RAYS\nRAYS:");
    print_bytes("ATTACKS", ATTACKS, 16);
    print_seen("SEEN_ORTHO", ROOK);
    print_seen("SEEN_DIAGONAL", BISHOP);
    print_diagonal("FAR_DIAGONAL", 0, 0);
    print_diagonal("DIAGONAL_OR_KING", 1, 0);
    print_diagonal("DIAGONAL_NEXT", 1, 1);
    puts("        .org RAYS+0xA0");
    for (int value = 0xA0; value < 0xC8; value += 2) {
        int i = value >> 1 & 3;
        if (value >= 0xB8 && value < 0xC0) puts("        .word 0");
        else printf("        .word ray_%s\n", RAY[value < 0xC0][i]);
        if (value < 0xB8 || value >= 0xC0) toward[value - 0xA0] = STEP[value < 0xC0][i];
    }
    /* From a square back to where its line began, as what SBX subtracts from the square. */
    print_bytes("TOWARD", toward, sizeof toward);
    return 0;
}
