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
} EvalState;

/* Feature numbers. Squares and ranks are seen from the piece's own side: Black's
 * are flipped top to bottom. */
enum {
    /* Piece on a square, a1, b1, ... h8, for pawn, knight, ... king. The mean of
     * a piece's 64 weights is its material value. */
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
    EVAL_FEATURES = F_ROOK_MOBILITY + 15
};

/* 16 with all pieces on the board, 0 with only kings and pawns: 1 for a knight,
 * bishop or rook, 2 for a queen, and never more than 16. */
#define PHASE_MAX 16

#ifndef CACHE_ENTRIES
#define CACHE_ENTRIES 64    /* pawn structures that are kept, a power of 2 */
#endif

#ifndef LAZY
#define LAZY 50             /* eval_outside() takes the dear terms for at most this; 100 did not gain */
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
