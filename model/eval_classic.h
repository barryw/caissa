/* State and features of the evaluation of Classic.
 *
 * The score is linear: every feature has a middlegame and an endgame weight,
 * White's features count plus and Black's minus, and the two sums are blended by
 * the phase. classic_weights.h holds the weights, fitted to games of this
 * evaluation and those before it against themselves. */
#ifndef EVAL_CLASSIC_H
#define EVAL_CLASSIC_H

#include <stdint.h>

typedef struct {
    uint32_t pawn_key;      /* XOR of the hash keys of all pawns; 0 without pawns */
    int16_t mg, eg;         /* material and piece-square sums, White's less Black's */
    /* By side, what makes a square of the board its number in the piece-square sets when it is added by
     * exclusive or: 0x70 for Black, 7 with the own king on files a to d, 8 with the kings on two wings. */
    uint8_t turn[2];
} EvalState;

/* Feature numbers. Squares and ranks are seen from the piece's own side: Black's
 * are flipped top to bottom. */
enum {
    /* Piece on a square, a1, b1, ... h8, for pawn, knight, ... king. The mean of
     * a piece's 64 weights is its material value. The files are exchanged for a
     * side whose king is on a to d. */
    F_SQUARE = 0,
    /* The foremost pawn of a file, by rank 2 to 7, when no enemy pawn stands
     * further on, on its file or the files beside it. */
    F_PASSED = F_SQUARE + 6 * 64,
    F_ISOLATED = F_PASSED + 6,          /* each pawn without own pawns on the files beside it */
    F_DOUBLED,                          /* each pawn of a file after the first */
    F_BISHOP_PAIR,                      /* two or more bishops, whatever their colours */
    F_ROOK_OPEN,                        /* rook on a file without pawns */
    F_ROOK_HALF_OPEN,                   /* rook on a file with enemy pawns only */
    /* Each own pawn one or two ranks in front of the king, on the king's file (0)
     * or on a file beside it (1). */
    F_SHELTER,
    /* One per piece, by how many squares it attacks that hold no piece of its
     * own side. Pins and attacks on those squares are ignored. */
    F_KNIGHT_MOBILITY = F_SHELTER + 2,  /* 0 to 8 */
    F_BISHOP_MOBILITY = F_KNIGHT_MOBILITY + 9,      /* 0 to 13 */
    F_ROOK_MOBILITY = F_BISHOP_MOBILITY + 14,       /* 0 to 14 */
    F_PAWN_HITS = F_ROOK_MOBILITY + 15, /* knight or bishop (0), rook or queen (1) that a pawn attacks */
    F_TEMPO = F_PAWN_HITS + 2,          /* the side to move */
    F_WINGS,                /* as F_SQUARE, and beside it, when one king is on a to d and one on e to h */
    /* For each pawn of F_PASSED from the fourth rank on, how far the own king (0)
     * and the enemy's (1) are from the square before it, in moves of a king. */
    F_PASSED_KINGS = F_WINGS + 6 * 64,
    EVAL_FEATURES = F_PASSED_KINGS + 2
};

/* 16 with all pieces on the board, 0 with only kings and pawns: 1 for a knight,
 * bishop or rook, 2 for a queen, and never more than 16. */
#define PHASE_MAX 16

/* What the 6502 leaves out of its sums for each knight, bishop and rook, in the middlegame and the endgame, for its
 * tables of mobility give it back, so that none of their entries is negative. gen_tables.c checks it against the weights. */
static const uint8_t LEFT_OUT[3][2] = { { 16, 23 }, { 39, 56 }, { 20, 76 } };

/* By type, the mean of what a piece brings beyond its square and beyond that, in units of 2, over searches. */
static const uint8_t TAKEN[8] = { 0, 5, 5, 26, 38, 3, 0, 0 };

#ifndef CACHE_ENTRIES
#define CACHE_ENTRIES 32    /* pawn structures that are kept, a power of 2 */
#endif

struct Position;

/* ---- host only, for training and tests ---- */

typedef struct { const char *name; int count; } FeatureGroup;
extern const FeatureGroup eval_groups[];        /* in feature order; ends with a NULL name */

/* The position's features, White's count less Black's, without the pawn cache.
 * Returns the phase. */
uint8_t eval_features(const struct Position *p, int8_t count[EVAL_FEATURES]);

extern uint32_t eval_pawn_misses;               /* pawn structures not found in the cache */

#endif
