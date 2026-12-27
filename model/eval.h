/* The evaluation: a small network, described in eval_curve.c. position.h includes this file, so it must
 * not include position.h. */
#ifndef EVAL_H
#define EVAL_H

#include <stdint.h>

struct Position;

typedef struct {
    int16_t sum[2][8];      /* the hidden layer as White, as Black sees the board */
    uint8_t flip[2];        /* 7 for a side that sees the files exchanged, else 0 */
} EvalState;

/* Builds the sums from the piece lists. */
void eval_reset(struct Position *p);

/* The same for a position that is set up, or where a search begins: only there is it chosen how each side
 * sees the board. */
void eval_root(struct Position *p);

/* Adds (sign 1) or removes (sign -1) a piece. Make and unmake call this for
 * every piece that appears or leaves a square. */
void eval_piece(struct Position *p, uint8_t piece, uint8_t sq, int8_t sign);

/* Centipawns for the side to move, within -10000 to 10000. */
int16_t eval(const struct Position *p);

#endif
