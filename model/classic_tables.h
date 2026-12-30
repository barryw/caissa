/* The weights of Classic as its evaluation has them on the 6502: what stands in the tables of src/eval_classic.s, by
 * gen_tables.c, and in those of the kernel in tools/sim. For host programs, which have fail(), and the piece types. */
#ifndef CLASSIC_TABLES_H
#define CLASSIC_TABLES_H

#include <stdint.h>
#include <stdlib.h>

#include "eval_classic.h"
#include "classic_weights.h"

#define SUM_BIAS 0x4000         /* on both sums, so that they are never negative */

/* Entries of the tables of small terms, MG and EG. */
enum { KNIGHTS = 0, BISHOPS = 9, ROOKS = 37, SHELTERS = 82, HITS = 97, ENTRIES = 99 };
static const int GROUP[] = { KNIGHTS, BISHOPS, ROOKS, SHELTERS, HITS, ENTRIES };

/* What White gets for an entry; for HITS, what it loses. */
static inline int entry_value(int i, int phase)
{
    if (i < BISHOPS) return WEIGHT[F_KNIGHT_MOBILITY + i][phase];
    if (i < ROOKS)      /* then once more with the pair, for the second bishop */
        return WEIGHT[F_BISHOP_MOBILITY + (i - BISHOPS) % 14][phase]
               + (i - BISHOPS >= 14 ? WEIGHT[F_BISHOP_PAIR][phase] : 0);
    if (i < SHELTERS) {
        int files = (i - ROOKS) / 15;
        return WEIGHT[F_ROOK_MOBILITY + (i - ROOKS) % 15][phase]
               + (files ? WEIGHT[files == 2 ? F_ROOK_OPEN : F_ROOK_HALF_OPEN][phase] : 0);
    }
    if (i >= HITS) return -WEIGHT[F_PAWN_HITS + i - HITS][phase];
    i -= SHELTERS;
    return i / 5 * WEIGHT[F_SHELTER][phase] + i % 5 * WEIGHT[F_SHELTER + 1][phase];
}

/* The least number that keeps the entries of a group from being negative. HITS has none: the state
 * does not count them. */
static inline int entry_bias(int group, int phase)
{
    int least = INT16_MAX;
    for (int i = GROUP[group]; i < GROUP[group + 1]; i++) {
        int value = entry_value(i, phase);
        if (value < least) least = value;
    }
    if (GROUP[group] == HITS && least < 0) fail("a pawn's attack is worth something");
    return GROUP[group] == HITS ? 0 : -least;
}

/* What the evaluation adds with White, with Black to move; the start of the sums is lower by the mean. */
static inline int move_mean(int phase) { return abs(WEIGHT[F_TEMPO][phase]); }
static inline int move_value(int s, int phase)
{
    return move_mean(phase) + (s ? -1 : 1) * WEIGHT[F_TEMPO][phase];
}

/* What a sum of the 6502 has beyond the model's, by how many pieces of each side and type there are: White's
 * knights, bishops and rooks go without the biases of their entries, and Black's have them twice, so to say:
 * theirs are subtracted. Both shelters cancel out. */
static inline int state_bias(int count[2][7], int phase)
{
    int bias = SUM_BIAS - move_mean(phase);

    for (int type = KNIGHT; type <= ROOK; type++)
        bias -= (count[0][type] - count[1][type]) * entry_bias(type - KNIGHT, phase);
    return bias;
}

/* Byte part of the weights, low and high of the middlegame, then of the endgame,
 * for a turned square; 8 columns further right with the kings on two wings. */
static inline int square_byte(int type, int part, int i)
{
    int phase = part / 2, feature = F_SQUARE + (type - 1) * 64 + ((i & 0x70) >> 1) + (i & 7);
    int value = WEIGHT[feature][phase] + (i & 8 ? WEIGHT[F_WINGS + feature][phase] : 0);

    if (type >= KNIGHT && type <= ROOK)
        value -= entry_bias(type - KNIGHT, phase);
    /* The 6502 skips setting the carry between the two sums. */
    if (value < 0 && type != PAWN && type != KING) fail("a weight is negative");
    return value >> (part % 2 * 8) & 0xFF;
}

/* Value of a file whose pawns, as ranks 2 to 7, are bits 0 to 5 of i; bit 6 is
 * set when they are isolated and bit 7 when the foremost is passed. */
static inline int file_value(int i, int phase)
{
    int pawns_on_file = 0, front = 0;

    for (int rank = 0; rank < 6; rank++)
        if (i >> rank & 1) { pawns_on_file++; front = rank; }
    if (!pawns_on_file) return 0;
    return (pawns_on_file - 1) * WEIGHT[F_DOUBLED][phase]
           + (i & 64 ? pawns_on_file * WEIGHT[F_ISOLATED][phase] : 0)
           + (i & 128 ? WEIGHT[F_PASSED + front][phase] : 0);
}

/* The enemy ranks, as bits, from which a pawn stops the foremost of these. */
static inline int stops(int i)
{
    int front = 0;
    while (i >> 1 >> front) front++;
    return i ? (1 << (5 - front)) - 1 : 0;
}

/* The two distances of a runner, the own king's times 8. */
static inline int runner_value(int i, int phase)
{
    return (i >> 3) * WEIGHT[F_PASSED_KINGS][phase] + (i & 7) * WEIGHT[F_PASSED_KINGS + 1][phase];
}

/* For a runner's file by its ranks: 16 times the rank ahead of the foremost, less 2, for its file counts from 1
 * and the carry is set. */
static inline int row(int i, int side)
{
    int ahead = 2;
    while (i >> 1 >> (ahead - 2)) ahead++;
    return 16 * (side ? 7 - ahead : ahead) - 2;
}

/* The moves of a king from one square to another by their difference, 16 for a rank and 1 for a file. */
static inline int by_difference(int i)
{
    for (int ranks = -7; ranks <= 7; ranks++)
        for (int files = -7; files <= 7; files++)
            if (((16 * ranks + files) & 0xFF) == i) return abs(ranks) > abs(files) ? abs(ranks) : abs(files);
    return 0;
}

#endif
