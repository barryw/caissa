/* Choose a move within a limit. */
#ifndef SEARCH_H
#define SEARCH_H

#include "position.h"

/* A score of MATE_SCORE - n means the side to move mates in n half-moves,
 * n - MATE_SCORE that it is mated. Evaluations stay within -10000 to 10000. */
#define MATE_SCORE 30000

/* What ends a search, whichever comes first; 0 means no such limit. nodes
 * counts moves searched, main search and quiescence together, a move that is
 * searched again each time, and is never exceeded. Every node calls stop(ctx)
 * first; true ends the search. With uneven, nodes is what a search has as a rule: it may stop after half
 * of them when nothing changes, and take twice as many in trouble; see search(). Without a limit of nodes
 * uneven means nothing. */
typedef struct {
    uint32_t nodes;
    bool uneven;
    uint8_t depth;
    bool (*stop)(void *);
    void *ctx;
} Limits;

typedef struct {
    Move best;        /* legal; 0 only when there is no legal move */
    int16_t score;    /* for the side to move; mated or 0 when there is no legal move; only a
                       * bound when a limit fell while it was outside the root's window */
    uint32_t nodes;
    uint8_t depth;    /* last iteration completed, 0 when none was */
} Result;

/* p->ply must be 0: play game moves with pos_commit. On return p is unchanged but for p->eval, which is
 * what eval_root makes of the position: an evaluation may choose there how it looks at the board, and
 * eval(p) may differ from before.
 * When not even one root move could be searched, best is the first legal move
 * in search order and score the evaluation. */
void search(Position *p, const Limits *limits, Result *result);

/* Forgets everything earlier searches learned. Call it for a new game; the same
 * calls after it give the same results. */
void search_clear(void);

/* Turns a feature on (1) or off (0); search.c lists them. Returns false for a
 * name it does not know and for any other value. */
bool search_set_option(const char *name, int value);

/* Host only, for measurement: nodes that found the move storage full. */
extern uint32_t search_no_room;

#endif
