/* Writes the fixed tables of the 6502 core as assembler source.
 *
 *   gen_tables tables       tables of the board, the hash keys and the evaluation
 *   gen_tables constants    the numbers that the evaluation and position.s need when assembled
 *
 * With EVAL_CLASSIC the evaluation is the one without a network, else the network.
 * The bits of JOINED have their names in layout.inc. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hash_keys.h"
#ifndef EVAL_CLASSIC
#include "curve_weights.h"
#endif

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

static void fail(const char *why)
{
    fprintf(stderr, "gen_tables: %s\n", why);
    exit(1);
}

#ifdef EVAL_CLASSIC
/* ---- the evaluation of Classic ---- */

#include "classic_tables.h"

#define PRINT(name, n, value) do { \
        uint8_t bytes[n]; \
        for (int i = 0; i < (n); i++) bytes[i] = value; \
        print_bytes(name, bytes, n); \
    } while (0)

static int small_entry(int i, int phase)
{
    int group = 0, value;

    while (i >= GROUP[group + 1]) group++;
    value = entry_value(i, phase) + entry_bias(group, phase);
    if (value < 0 || value > 255) fail("an entry does not fit a byte");
    return value;
}

/* By twice the code of a piece, at the start of a page: what does its quiet move, and from CHANGE_LOW on what adds
 * it. Adding a piece of Black subtracts. */
enum { CHANGE_LOW = 32 };

static void print_vectors(void)
{
    puts("        .globl QUIET\nQUIET:");
    for (int i = 0; i < CHANGE_LOW; i++) {
        int type = i & 7;
        if (type < PAWN || type > KING) puts("        .word 0");
        else if (i < 16) printf("        .word quiet_%d\n", type);
        else printf("        .word %s_%d\n", i & BLACK ? "minus" : "plus", type);
    }
}

/* Tables that are read with an index of up to 128 or 256 lie within a page, for speed.
 *
 * The last eight are by what a ray or a step meets: a piece, or outside the board EDGE, an empty slot or that of a
 * piece, at most 0xD1. For all of these from 0x80 on the answer is 0, so the tables share the zeros behind them. */
static void print_evaluation(void)
{
    enum { MOST_SLOT = 0xD1 };

    puts("        .section .eval,\"a\"\n        .p2align 8");
    PRINT("SQUARE", 6 * 512, square_byte(PAWN + (i >> 9), i >> 7 & 3, i & 127));
    PRINT("FILE_VALUE", 1024, file_value(i & 255, i >> 9) >> (i >> 8 & 1) * 8);
    PRINT("PRODUCT", 256, (i >> 4) * (i & 15));
    PRINT("PRODUCT_16", 256, (i >> 4) * (i & 15) / 16);
    PRINT("RUNNER", 256, runner_value(i & 63, i >> 7) >> (i >> 6 & 1) * 8);
    PRINT("DISTANCE", 256, by_difference(i));
    print_vectors();
    PRINT("STOPS", 64, stops(i));
    PRINT("FILE", 128, (i & 7) + 1 + (i & 8 ? 10 : 0));
    PRINT("RANK", 128, (i >> 4) % 7 ? 1 << ((i & 8 ? 7 - (i >> 4) : i >> 4) - 1) : 0);
    PRINT("ROW_WHITE", 64, row(i, 0));
    PRINT("ROW_BLACK", 64, row(i, 1));
    PRINT("ENEMY_WHITE", 16, i > 8);
    PRINT("ENEMY_BLACK", 16, i > 0 && i < 7);
    PRINT("LANDING_WHITE", 16, i == 0 || i > 8);
    PRINT("LANDING_BLACK", 16, i < 7);
    PRINT("SHELTER_AHEAD_WHITE", 16, i == PAWN ? 5 : 0);
    PRINT("SHELTER_AHEAD_BLACK", 16, i == (PAWN | BLACK) ? 5 : 0);
    PRINT("SHELTER_BESIDE_WHITE", 16, i == PAWN);
    PRINT("SHELTER_BESIDE_BLACK", 16, i == (PAWN | BLACK));
    PRINT("NOTHING", 7 * 16 + MOST_SLOT + 1 - 8 * 16, 0);
    PRINT("MG", ENTRIES, small_entry(i, 0));
    PRINT("FILE_BIT", 9, i ? 1 << (i - 1) : 0);
    PRINT("BISHOP_TABLE", 10, i == 1 ? BISHOPS + 14 : BISHOPS);
    /* By side, 0 or BLACK, one in the gap of another: what an officer counts, and what the move is worth. */
    PRINT("OFFICER", BLACK + 3, i % BLACK == 0 ? (i ? 16 : 1) : i % BLACK < 3 ? move_value(i >= BLACK, i % BLACK - 1) : 0);
    puts("        .set MOVE_MG, OFFICER+1\n        .set MOVE_EG, OFFICER+2\n        .globl MOVE_MG, MOVE_EG\n        .p2align 8");
    PRINT("EG", ENTRIES, small_entry(i, 1));
}
#else
/* ---- the network ---- */

/* A side sees the files exchanged or not, as eval_root of the model decides. For a row there are so four views:
 * bit 0 is for the side whose piece it is, bit 1 for the other. */
enum { VIEWS = 4 };

/* How the core has a unit, so that little happens on the way: found by trial over positions of searches.
 * The low byte of a sum is that of the sum less centre, so that the high byte seldom changes. The table
 * is by that byte, and with turned it has what is missing from the most: the unit then counts with the
 * other sign, and what that adds for one side it takes off for the other. whole: 256 entries, else those
 * from 0 up, and evaluate_net leaves out a byte below 0. */
static const struct { bool whole, turned; int centre; } FORM[8] = {
    { true, false, 7 }, { true, true, 64 }, { true, false, 20 }, { true, false, 0 },
    { false, false, 0 }, { true, true, 73 }, { true, true, 72 }, { false, false, 0 },
};

/* 0x88 squares; the index of a row is a square, plus 8 for a piece of Black, for whom the ranks
 * are flipped. */
static int square_of_row(int index) { return ((index & 8 ? index ^ 0x70 : index) & 0x70) >> 1 | (index & 7); }

/* A row: what a piece adds to the 8 units of its own side's view, then of the other's. */
static int row_weight(int type, int square, int i, int view)
{
    square ^= view >> (i >> 3) & 1 ? 7 : 0;
    return i < 8 ? WEIGHT[(type - 1) * 64 + square][i]
                 : WEIGHT[(type - 1 + 6) * 64 + (square ^ 56)][i - 8];
}

static bool on_board(int type, int square) { return type != PAWN || (square >= 8 && square < 56); }

/* Can the row of a square less that of another, for the same piece, leave -128 to 127? The view does not
 * matter: it is the same for both squares, and all of them are tried. */
static bool is_wide(int i)
{
    for (int type = PAWN; type <= KING; type++) {
        int least = 127, most = -127;
        for (int square = 0; square < 64; square++) {
            int w = row_weight(type, square, i, 0);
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
 * row has its halves exchanged, and so the views. left is the piece that leaves the old square. A
 * move without a capture has no more of them than one that takes something. */
static void check_overflows(const char *what, int left, int type, int from, int to, int taken,
                            int square)
{
    enum { MOST = 11 };

    for (int view = 0; view < VIEWS; view++) {
        int count = 0;
        for (int i = 0; i < 16; i++) {
            int moved = row_weight(type, to, i, view) - row_weight(left, from, i, view);
            int rest = (int8_t)moved - row_weight(taken, square ^ 56, i ^ 8, view >> 1 | (view & 1) << 1);
            count += (moved != (int8_t)moved) + (rest != (int8_t)rest);
        }
        if (count > MOST) fail(what);
    }
}

static void check_updates(void)
{
    for (int type = PAWN; type <= KING; type++)
        for (int square = 0; square < 64; square++)
            for (int i = 0; i < 16; i++)
                if (on_board(type, square) && row_weight(type, square, i, 0) == -128)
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

/* The units, less 8, up to a negative one, where a promotion can overflow though no is_wide says so. */
static void print_promotion_units(void)
{
    puts("        .globl PROMOTION_UNITS\nPROMOTION_UNITS:");
    for (int i = 0; i < 16; i++) {
        bool wide = false;
        for (int type = KNIGHT; type <= QUEEN; type++)
            for (int from = 48; from < 56; from++)
                for (int to = from + 7 + (from == 48); to <= from + 9 && to < 64; to++)
                    for (int view = 0; view < VIEWS; view++) {
                        int change = row_weight(type, to, i, view) - row_weight(PAWN, from, i, view);
                        if (change != (int8_t)change) wide = true;
                    }
        if (!wide || is_wide(i)) continue;
        if (i < 8) fail("a promotion can overflow in a unit of its own side: promote looks at the other half only");
        printf("        .byte %d\n", i - 8);
    }
    puts("        .byte -1");
}

/* Against a bare king the search adds or subtracts up to 768, and the model limits the network's score
 * before that so that the sum stays within 10,000. The 6502 has no such limit: the score is never
 * so great, whatever the units are. */
static void check_score(void)
{
    enum { MOST = 10000 - 768 };
    int range = 0;                  /* a unit is added for one side and subtracted for the other */

    for (int u = 0; u < 8; u++) {
        const uint8_t *response = u < 4 ? WHOLE[u] : HALF[u - 4];
        int least = 255, most = 0;
        for (int i = 0; i < (u < 4 ? 256 : 128); i++) {
            if (response[i] < least) least = response[i];
            if (response[i] > most) most = response[i];
        }
        range += most - least;
    }
    if (abs(OUTPUT_BIAS) + range > MOST) fail("a score may be too great to add to against a bare king");
}

static int response(int u, int sum)
{
    if (sum > 127) sum = 127;
    if (u >= 4) return sum < 0 ? 0 : HALF[u - 4][sum];
    return WHOLE[u][(sum < -128 ? -128 : sum) & 0xFF];
}

/* The whole tables first, for each begins a page. */
static void print_responses(void)
{
    puts("        .p2align 8");
    for (int whole = 1; whole >= 0; whole--)
        for (int u = 0; u < 8; u++) {
            int centre = FORM[u].centre, most = 0;
            if (FORM[u].whole != whole) continue;
            for (int sum = -128; sum < -128 + centre; sum++)
                if (response(u, sum) != response(u, -128 + centre))
                    fail("a response still changes below the sums that have a place in its table: see FORM");
            for (int sum = -128; sum < 128; sum++)
                if (FORM[u].turned && response(u, sum) > most) most = response(u, sum);
            printf("        .globl RESPONSE_%d\nRESPONSE_%d:\n", u, u);
            for (int i = 0; i < (whole ? 256 : 128); i++) {
                int value = response(u, (int8_t)i + centre);
                printf("%s%d%s", i % 16 ? "," : "        .byte ", FORM[u].turned ? most - value : value,
                       i % 16 == 15 ? "\n" : "");
            }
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
    uint8_t low[8], high[8], castle[4][16];

    puts("        .section .eval,\"a\"\n        .p2align 8\n        .globl WEIGHT_ROWS\nWEIGHT_ROWS:");
    for (int type = PAWN; type <= KING; type++)
        for (int square = 0; square < 64; square++) {
            if (type == PAWN && square == 0) print_pawn_gap("ROW_LOW", 0, 0xFF);
            if (type == PAWN && square == 56) print_pawn_gap("ROW_PAGE", 8, 3);
            if (!on_board(type, square)) continue;
            for (int i = 0; i < 16; i++) {
                int w = row_weight(type, square, i, 0);
                printf("%s%d%s", i ? "," : "        .byte ", w, i == 15 ? "\n" : "");
            }
        }
    print_responses();

    for (int u = 0; u < 8; u++) {
        int bias = BIAS[u] - FORM[u].centre;
        low[u] = bias;
        high[u] = (bias - (int8_t)bias) / 256;
    }
    /* What castling adds to the units, king and rook in one row: short and long, then the same with
     * exchanged files for the other side. The side that castles has its king on e1, so it never has them. */
    for (int n = 0; n < 4; n++)
        for (int i = 0; i < 16; i++) {
            int wing = n & 1, view = n & 2;
            int change = row_weight(KING, wing ? 2 : 6, i, view) - row_weight(KING, 4, i, view)
                         + row_weight(ROOK, wing ? 3 : 5, i, view) - row_weight(ROOK, wing ? 0 : 7, i, view);
            if (change < -128 || change > 127) fail("castling changes a unit too much for a row");
            castle[n][i] = change;
        }
    puts("        .p2align 6");
    print_bytes("CASTLE_ROWS", castle[0], 64);
    print_bytes("ZERO_ROW", (const uint8_t[8]){ 0 }, 8);     /* half a row */
    print_bytes("BIAS_LOW", low, 8);
    print_bytes("BIAS_HIGH", high, 8);
    print_promotion_units();
}
#endif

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
#ifdef EVAL_CLASSIC
    printf("        .set CHANGE_LOW, %d\n", CHANGE_LOW);
    printf("        .set KNIGHT_MOBILITY, %d\n        .set ROOK_MOBILITY, %d\n        .set SHELTER, %d\n        .set HITS, %d\n",
           KNIGHTS, ROOKS, SHELTERS, HITS);
    printf("        .set START_MG, %d\n        .set START_EG, %d\n", SUM_BIAS - move_mean(0), SUM_BIAS - move_mean(1));
#else
    printf("        .set OUTPUT_BIAS, %d\n", OUTPUT_BIAS + 0x8000);
    for (int u = 0; u < 8; u++) {
        printf("        .set NEGATIVE_%d, %d\n", u, (SIGN[u] < 0) != FORM[u].turned);
        printf("        .set WHOLE_%d, %d\n", u, FORM[u].whole);
        printf("        .set CENTRE_%d, %d\n", u, FORM[u].centre);
    }
    for (int i = 0; i < 16; i++) printf("        .set WIDE_%d, %d\n", i, is_wide(i));
#endif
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

#ifndef EVAL_CLASSIC
    check_updates();
    check_score();
#endif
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
#ifdef EVAL_CLASSIC
    print_evaluation();
#else
    print_network();
#endif
    return 0;
}
