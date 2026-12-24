/* Writes the fixed tables of the 6502 core as assembler source.
 *
 *   gen_tables tables       tables of the board, the hash keys and the network
 *   gen_tables constants    the numbers that eval.s and position.s need when assembled
 *
 * The bits of JOINED have their names in layout.inc. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hash_keys.h"
#include "net8_weights.h"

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

/* The first piece on a line, by the side it attacks: for one that slides along such lines the
 * other side, for all else 0xFF, which is neither. */
static void print_seen(const char *name, int slider)
{
    uint8_t seen[16];

    for (int piece = 0; piece < 16; piece++) {
        int type = piece & 7, colour = piece & BLACK;
        seen[piece] = type == slider || type == QUEEN ? colour ^ BLACK : 0xFF;
    }
    print_bytes(name, seen, 16);
}

/* The same for a piece on the next square, where kings attack too, and pawn, if there is one. */
static void print_next(const char *name, int slider, int pawn)
{
    uint8_t next[16];

    for (int piece = 0; piece < 16; piece++) {
        int type = piece & 7, colour = piece & BLACK;
        next[piece] = type == slider || type == QUEEN || type == KING || piece == pawn
                      ? colour ^ BLACK : 0xFF;
    }
    print_bytes(name, next, 16);
}

static void print_make_vectors(void)
{
    puts("        .globl MAKE_VECTORS\nMAKE_VECTORS:");
    for (int piece = 0; piece < 16; piece++) {
        int type = piece & 7;
        if (type < PAWN || type > KING) puts("        .word 0");
        else printf("        .word moved_%d\n", type);
    }
}

/* What an exchange counts a piece as, by its code. The king is 0: he takes only when nothing can
 * take him. */
static void print_values(void)
{
    static const uint8_t VALUE[8] = { [PAWN] = 1, [KNIGHT] = 3, [BISHOP] = 3, [ROOK] = 5, [QUEEN] = 9 };
    uint8_t both[16];

    for (int piece = 0; piece < 16; piece++) both[piece] = VALUE[piece & 7];
    print_bytes("VALUE", both, 16);
}

/* A half of the address of what history has for a piece, by its code: a square is added to it. */
static void print_history_rows(const char *name, const char *half)
{
    printf("        .globl %s\n%s:\n", name, name);
    for (int piece = 0; piece < 16; piece++) {
        int type = piece & 7, row = type < PAWN || type > KING ? 0 : 128 * (type - 1) + (piece & BLACK);
        printf("        .byte (WORK+%d) %s & 0xFF\n", row, half);
    }
}

/* ---- the network ---- */

/* What is added to a sum before it is split into high * 256 + low, both signed, is a free
 * choice for each unit: the score is the same. A unit's sum is taken from the table by its low
 * byte alone while high is 0, that is from CENTRE_OF - 128 to CENTRE_OF + 127, and every change
 * of high costs about 120 cycles. For these units, whose sums are often near 127, a table over
 * all 256 low bytes lets that range reach further up. The others have 0 and half a table, whose
 * place for low bytes under 0 is saved by a test. Counted in RESULTS.md. */
static const uint8_t CENTRE_OF[8] = { 88, 104, 0, 0, 0, 0, 104, 104 };

static void fail(const char *why)
{
    fprintf(stderr, "gen_tables: %s\n", why);
    exit(1);
}

/* 0x88 squares; the index of a row is a square, plus 8 for a piece of Black, for whom the ranks
 * are flipped. */
static int square_of_row(int index) { return ((index & 8 ? index ^ 0x70 : index) & 0x70) >> 1 | (index & 7); }

/* A row: what a piece adds to the 8 units of its own side's view, then of the other's. */
static int row_weight(int type, int square, int i)
{
    return i < 8 ? WEIGHT[(type - 1) * 64 + square][i]
                 : WEIGHT[(type - 1 + 6) * 64 + (square ^ 56)][i - 8];
}

static bool on_board(int type, int square) { return type != PAWN || (square >= 8 && square < 56); }

/* Can the row of a square less that of another, for the same piece, leave -128 to 127? */
static bool is_wide(int i)
{
    for (int type = PAWN; type <= KING; type++) {
        int least = 127, most = -127;
        for (int square = 0; square < 64; square++) {
            int w = row_weight(type, square, i);
            if (!on_board(type, square)) continue;
            if (w < least) least = w;
            if (w > most) most = w;
        }
        if (most - least > 127) return true;
    }
    return false;
}

/* An update takes the old square's weight from the new one's, then a captured piece's from that.
 * Each may overflow, and each overflow is an entry in the log. No more than this many in one
 * update: LOG_MOST in layout.inc counts on it, with one more for each unit. The captured piece's
 * row has its halves exchanged. left is the piece that leaves the old square. */
static void check_overflows(const char *what, int left, int type, int from, int to, int taken,
                            int square)
{
    enum { MOST = 11 };
    int count = 0;

    for (int i = 0; i < 16; i++) {
        int moved = row_weight(type, to, i) - row_weight(left, from, i);
        int rest = (int8_t)moved - row_weight(taken, square ^ 56, i ^ 8);
        count += (moved != (int8_t)moved) + (rest != (int8_t)rest);
    }
    if (count > MOST) fail(what);
}

static void check_updates(void)
{
    for (int type = PAWN; type <= KING; type++)
        for (int square = 0; square < 64; square++)
            for (int i = 0; i < 16; i++)
                if (on_board(type, square) && row_weight(type, square, i) == -128)
                    fail("a weight is -128, which cannot be taken from 0");
    for (int type = PAWN; type <= KING; type++)
        for (int from = 0; from < 64; from++)
            for (int to = 0; to < 64; to++)
                for (int taken = PAWN; taken < KING; taken++)
                    if (on_board(type, from) && on_board(type, to) && on_board(taken, to))
                        check_overflows("too many overflows in a capture: see LOG_MOST",
                                        type, type, from, to, taken, to);
    for (int type = KNIGHT; type <= QUEEN; type++)
        for (int from = 48; from < 56; from++)
            for (int to = from + 7 + (from == 48); to <= from + 9 && to < 64; to++)
                for (int taken = KNIGHT; taken <= QUEEN; taken++)
                    check_overflows("too many overflows in a promotion: see LOG_MOST",
                                    PAWN, type, from, to, taken, to);
    for (int from = 32; from < 40; from++)
        for (int file = 0; file < 8; file++)
            check_overflows("too many overflows in an en passant capture: see LOG_MOST",
                            PAWN, PAWN, from, 40 + file, PAWN, 32 + file);
}

/* The units, up to a negative one, where a promotion can overflow though no is_wide says so. */
static void print_promotion_units(void)
{
    puts("        .globl PROMOTION_UNITS\nPROMOTION_UNITS:");
    for (int i = 0; i < 16; i++) {
        bool wide = false;
        for (int type = KNIGHT; type <= QUEEN; type++)
            for (int from = 48; from < 56; from++)
                for (int to = from + 7 + (from == 48); to <= from + 9 && to < 64; to++) {
                    int change = row_weight(type, to, i) - row_weight(PAWN, from, i);
                    if (change != (int8_t)change) wide = true;
                }
        if (wide && !is_wide(i)) printf("        .byte %d\n", i);
    }
    puts("        .byte -1");
}

static int product(int v, int centre, int low)
{
    int a = low + centre;

    a = a < 0 ? 0 : a > 127 ? 127 : a;
    return PRODUCT[127 + a + v] - PRODUCT[127 + a - v];
}

/* Against a bare king the search adds or subtracts up to 768, and the model limits the network's score
 * before that so that the sum stays within 10,000. The 6502 has no such limit: the score is never
 * so great, whatever the units are. */
static void check_score(void)
{
    enum { MOST = 10000 - 768 };
    int least = OUTPUT_BIAS, most = OUTPUT_BIAS;

    for (int i = 0; i < 16; i++) {
        int v = OUTPUT[i / 8][i % 8], low = 0, high = 0;
        for (int a = 0; a <= 127; a++) {
            int term = PRODUCT[127 + a + v] - PRODUCT[127 + a - v];
            if (term < low) low = term;
            if (term > high) high = term;
        }
        least += low;
        most += high;
    }
    if (least < -MOST || most > MOST) fail("a score may be too great to add to against a bare king");
}

/* One table for all outputs with the same factor and centre. */
static void print_products(bool whole)
{
    bool done[16] = { false };

    printf("        .p2align %d\n", whole ? 8 : 7);
    for (int i = 0; i < 16; i++) {
        int v = abs(OUTPUT[i / 8][i % 8]), centre = CENTRE_OF[i % 8];
        if (done[i] || (centre != 0) != whole) continue;
        for (int j = i; j < 16; j++) {
            if (abs(OUTPUT[j / 8][j % 8]) != v || CENTRE_OF[j % 8] != centre) continue;
            done[j] = true;
            printf("        .globl PRODUCT_%d_%d\nPRODUCT_%d_%d:\n", j / 8, j % 8, j / 8, j % 8);
        }
        for (int low = 0; low < (whole ? 256 : 128); low++)
            printf("        .byte %d\n", product(v, centre, (int8_t)low));
    }
}

/* Rows on which no pawn can stand; two tables of 128 bytes fit there. */
static void print_pawn_gap(const char *name, int shift, int mask)
{
    uint8_t bytes[128];

    for (int i = 0; i < 128; i++) bytes[i] = square_of_row(i) * 16 >> shift & mask;
    print_bytes(name, bytes, 128);
}

static void print_network(void)
{
    uint8_t low[8], high[8], castle[2][16];

    puts("        .section .eval,\"a\"\n        .p2align 8\n        .globl WEIGHT_ROWS\nWEIGHT_ROWS:");
    for (int type = PAWN; type <= KING; type++)
        for (int square = 0; square < 64; square++) {
            if (type == PAWN && square == 0) print_pawn_gap("ROW_LOW", 0, 0xFF);
            if (type == PAWN && square == 56) print_pawn_gap("ROW_PAGE", 8, 3);
            if (!on_board(type, square)) continue;
            for (int i = 0; i < 16; i++) {
                int w = row_weight(type, square, i);
                printf("%s%d%s", i ? "," : "        .byte ", w, i == 15 ? "\n" : "");
            }
        }
    print_products(true);
    print_products(false);

    for (int u = 0; u < 8; u++) {
        int sum = BIAS[u] - CENTRE_OF[u];
        low[u] = sum;
        high[u] = (sum - (int8_t)sum) / 256;
    }
    /* What castling adds to the units, short and long: king and rook in one row. */
    for (int wing = 0; wing < 2; wing++)
        for (int i = 0; i < 16; i++) {
            int change = row_weight(KING, wing ? 2 : 6, i) - row_weight(KING, 4, i)
                         + row_weight(ROOK, wing ? 3 : 5, i) - row_weight(ROOK, wing ? 0 : 7, i);
            if (change < -128 || change > 127) fail("castling changes a unit too much for a row");
            castle[wing][i] = change;
        }
    puts("        .p2align 4");
    print_bytes("CASTLE_ROWS", castle[0], 32);
    print_bytes("ZERO_ROW", (const uint8_t[16]){ 0 }, 16);
    print_bytes("BIAS_LOW", low, 8);
    print_bytes("BIAS_HIGH", high, 8);
    print_promotion_units();
}

/* ---- the hash keys ---- */

static void print_keys(const char *name, const uint32_t *keys, int count)
{
    for (int k = 0; k < 4; k++) {
        uint8_t plane[25];
        char label[32];
        for (int i = 0; i < count; i++) plane[i] = keys[i] >> 8 * k;
        snprintf(label, sizeof label, "%s_%d", name, k);
        print_bytes(label, plane, count);
    }
}

/* By 2 * wing, plus 1 for Black: what moving the rook does to the hash. */
static void print_castle_keys(void)
{
    uint32_t keys[4];

    for (int i = 0; i < 4; i++) {
        int from = i & 2 ? 0 : 7, to = i & 2 ? 3 : 5, black = i & 1 ? 0x78 : 0;
        keys[i] = HASH_PIECE[ROOK - 1][from | black] ^ HASH_PIECE[ROOK - 1][to | black];
    }
    print_keys("CASTLE_ROOK_KEY", keys, 4);
}

static void print_constants(void)
{
    puts("; Written by gen_tables.c.");
    for (int k = 0; k < 4; k++) printf("        .set HASH_BLACK_%d, %u\n", k, HASH_BLACK >> 8 * k & 0xFF);
    printf("        .set OUTPUT_BIAS, %d\n", OUTPUT_BIAS + 0x8000);
    for (int u = 0; u < 8; u++) {
        /* evaluate_net adds a unit for one side and subtracts it for the other. */
        if ((OUTPUT[0][u] < 0) == (OUTPUT[1][u] < 0)) fail("both outputs of a unit have one sign");
        printf("        .set NEGATIVE_%d, %d\n", u, OUTPUT[0][u] < 0);
        printf("        .set WHOLE_%d, %d\n", u, CENTRE_OF[u] != 0);
    }
    for (int i = 0; i < 16; i++) printf("        .set WIDE_%d, %d\n", i, is_wide(i));
}

int main(int argc, char **argv)
{
    static const uint8_t ATTACKS[16] = {
        [PAWN] = WHITE_PAWN, [PAWN | BLACK] = BLACK_PAWN,
        [KNIGHT] = KNIGHT_JUMP, [KNIGHT | BLACK] = KNIGHT_JUMP,
        [BISHOP] = DIAGONAL, [BISHOP | BLACK] = DIAGONAL, [ROOK] = ORTHO, [ROOK | BLACK] = ORTHO,
        [QUEEN] = ORTHO | DIAGONAL, [QUEEN | BLACK] = ORTHO | DIAGONAL,
    };
    static const uint8_t BONUS[8] = { 0, 1, 4, 9, 16, 25, 36, 49 };     /* depth squared */
    uint8_t toward[40] = { 0 };
    uint32_t state_keys[25];

    if (argc == 2 && !strcmp(argv[1], "constants")) {
        print_constants();
        return 0;
    }
    if (argc != 2 || strcmp(argv[1], "tables")) {
        fprintf(stderr, "usage: gen_tables tables | constants\n");
        return 2;
    }

    check_updates();
    check_score();
    fill_joined();
    puts("; Written by gen_tables.c.\n        .section .rodata.joined,\"a\"\n        .p2align 8");
    print_bytes("JOINED", joined, 256);

    /* One page. The vectors of the rays are at the offsets JOINED has for their lines, so
     * that byte can be the low half of the address in a JMP (). */
    puts("        .section .rodata.rays,\"a\"\n        .p2align 8\n        .globl RAYS\nRAYS:");
    /* By twice the piece: where make goes on for a piece that moves. */
    print_make_vectors();
    print_bytes("ATTACKS", ATTACKS, 16);
    print_seen("SEEN_ORTHO", ROOK);
    print_seen("SEEN_DIAGONAL", BISHOP);
    print_next("NEXT_ORTHO", ROOK, -1);
    print_next("NEXT_ABOVE", BISHOP, PAWN | BLACK);
    print_next("NEXT_BELOW", BISHOP, PAWN);
    print_values();
    print_history_rows("HISTORY_PAGE", ">> 8");
    puts("        .org RAYS+0xA0");
    for (int value = 0xA0; value < 0xC8; value += 2) {
        int i = value >> 1 & 3;
        if (value == 0xB8) print_bytes("BONUS", BONUS, 8);
        if (value < 0xB8 || value >= 0xC0) printf("        .word ray_%s\n", RAY[value < 0xC0][i]);
        if (value < 0xB8 || value >= 0xC0) toward[value - 0xA0] = STEP[value < 0xC0][i];
    }
    /* From a square back to where its line began, as what SBX subtracts from the square. */
    print_bytes("TOWARD", toward, sizeof toward);
    print_history_rows("HISTORY_LOW", "");

    puts("        .section .rodata.hash,\"a\"\n        .p2align 8");
    print_bytes("HASH_KEYS", HASH_BYTES, sizeof HASH_BYTES);
    /* For one routine that changes the hash by any: KEY_EP and KEY_BLACK in layout.inc are places here. */
    memcpy(state_keys, HASH_CASTLE, sizeof HASH_CASTLE);
    memcpy(state_keys + 16, HASH_EP, sizeof HASH_EP);
    state_keys[24] = HASH_BLACK;
    print_keys("HASH_STATE", state_keys, 25);
    print_castle_keys();
    print_network();
    return 0;
}
