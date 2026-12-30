/* The evaluation: a small network, described in eval_curve.c, or with EVAL=classic one without, in
 * eval_classic.c. position.h includes this file, so it must
 * not include position.h. */
#ifndef EVAL_H
#define EVAL_H

#include <stdint.h>

struct Position;

/* eval_clear empties what the evaluation keeps from one position to the next: with search_clear the same
 * searches give the same results. */
#ifdef EVAL_CLASSIC
#include "eval_classic.h"
void eval_clear(void);
#else
typedef struct {
    int16_t sum[2][8];      /* the hidden layer as White, as Black sees the board */
    uint8_t flip[2];        /* 7 for a side that sees the files exchanged, else 0 */
} EvalState;
static inline void eval_clear(void) {}
#define eval_keep(p) eval(p)
#endif

/* Builds the state from the piece lists. */
void eval_reset(struct Position *p);

/* The same for a position that is set up, or where a search begins: only there is it chosen how each side
 * sees the board. */
void eval_root(struct Position *p);

/* Adds (sign 1) or removes (sign -1) a piece. Make and unmake call this for
 * every piece that appears or leaves a square. */
void eval_piece(struct Position *p, uint8_t piece, uint8_t sq, int8_t sign);

/* Make and unmake call this when a king has moved and the lists are right again. */
#ifdef EVAL_CLASSIC
void eval_king_moved(struct Position *p, uint8_t from, uint8_t to);
/* Make and a pass call this at the new ply. captured is the piece that is gone, or EMPTY. */
void eval_next(struct Position *p, uint8_t captured);
/* As eval, and notes in p->rest what eval_estimate needs, for this ply and those after it. */
int16_t eval_keep(struct Position *p);
/* What eval would nearly say, for a tenth of the work, once eval_keep was called at an earlier ply or this one. */
int16_t eval_estimate(const struct Position *p);
#else
static inline void eval_next(struct Position *p, uint8_t captured) { (void)p; (void)captured; }
static inline void eval_king_moved(struct Position *p, uint8_t from, uint8_t to) { (void)p; (void)from; (void)to; }
#endif

/* Centipawns for the side to move, within -10000 to 10000. */
int16_t eval(const struct Position *p);

#endif
