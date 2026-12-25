/* The interface every evaluation provides. EVAL= in the Makefile picks one:
 * model/eval_EVAL.h defines its EvalState and model/eval_EVAL.c the functions.
 * position.h includes this file, so it must not include position.h. */
#ifndef EVAL_H
#define EVAL_H

#include <stdint.h>

struct Position;

#include EVAL_HEADER

_Static_assert(sizeof(EvalState) <= 64, "the state is part of the 4 KB working memory");

/* Builds the state from the piece lists. */
void eval_reset(struct Position *p);

/* The same for a position that is set up, or where a search begins: there an evaluation may
 * choose how it looks at the board. Its header then defines eval_root. */
#ifndef eval_root
#define eval_root eval_reset
#endif

/* Adds (sign 1) or removes (sign -1) a piece. Make and unmake call this for
 * every piece that appears or leaves a square. */
void eval_piece(struct Position *p, uint8_t piece, uint8_t sq, int8_t sign);

/* Centipawns for the side to move, within -10000 to 10000. */
int16_t eval(const struct Position *p);

/* Empties whatever the evaluation caches between calls. Only search_clear calls
 * it: the same searches after that give the same results. */
void eval_clear(void);

#endif
