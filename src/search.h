/* search.h -- negamax/alpha-beta/quiescence/TT/MVV-LVA reference search. */
#ifndef CREF_SEARCH_H
#define CREF_SEARCH_H

#include "board.h"
#include "memcfg.h"

/* repetition stack: game history + search depth. Sized per memory profile
 * (memcfg.h): the host keeps a generous 1024 (full game history); a bare 6502
 * build only ever searches from a single position with no game history
 * (hist=NULL), so the stack just holds the search path (<= MAX_PLY) -- 64 is
 * ample and saves ~3.8KB of bss. */
#define MAX_PATH       CREF_MAX_PATH
#define MATE_SCORE     30000
#define MATE_THRESHOLD 29000
#define SEARCH_INF     32000

typedef struct {
    hash_t nodes, qnodes, tt_hits;
    hash_t effort_nodes;      /* nodes + qnodes charged to the active effort limit */
    int depth, score, book_hit;
    int pool_hw;            /* peak shared-move-pool occupancy (Move entries) */
    Move best;
} SearchInfo;

/* User-facing effort levels.  Strength is never reduced by randomness or by
 * deliberately choosing an inferior move: higher levels simply permit more
 * completed iterative-deepening work.  A target may expose a custom seconds
 * value in addition to these presets. */
enum {
    SEARCH_LEVEL_EASY = 0,
    SEARCH_LEVEL_MEDIUM,
    SEARCH_LEVEL_HARD,
    SEARCH_LEVEL_EXPERT,
    SEARCH_LEVEL_COUNT
};

unsigned search_level_seconds(unsigned level); /* 5 / 15 / 45 / 120 */

/* Selective search width-schedule length (indexed by remaining depth; deeper depths
 * clamp to the last slot). One constant so the struct field, the reset loop, the
 * clamp, and the env parser stay in lockstep. */
#define CREF_SEL_WIDTH_N 8

/* Search-feature toggles (the A/B knobs, analogous to EvalWeights). Defaults
 * (search_reset_config) reproduce the baseline search exactly, so an all-default
 * A vs B self-play is 50%. Each feature is measured by flipping one toggle. */
typedef struct {
    int killers;     /* killer-move ordering */
    int history;     /* history-heuristic ordering */
    int nullmove;    /* null-move pruning */
    int null_r;      /* null-move reduction (default 2) */
    int pvs;         /* principal variation search */
    int aspiration;  /* aspiration windows at the root */
    int asp_delta;   /* aspiration half-window (default 50) */
    int check_ext;   /* extend search by 1 ply when in check */
    int lmr;         /* late-move reductions */
    int delta;       /* quiescence delta pruning (futile-capture cutoff) */
    int delta_margin;/* delta-pruning safety margin in cp (default 100) */
    int lazy_margin; /* quiescence lazy-eval margin in cp (default 240); smaller
                      * = skip the full positional eval more often (faster, coarser) */
    int see;         /* quiescence SEE pruning: skip captures with see()<0 */
    int see_order;   /* main-search move ordering: rank see()<0 captures below quiets */
#if defined(CREF_SEARCH_SELECTIVE)
    /* Selective plausibility forward-pruning (search_selective only). sel_width[d] is
     * the max number of QUIET moves searched at remaining-depth d (forcing moves --
     * captures/promos/checks -- are always searched). Index clamped to the array. A
     * huge value = no prune = identical to full-width. */
    int sel_width[CREF_SEL_WIDTH_N];
    int sel_min_depth;   /* don't prune when depth <= this (keep shallow nodes wide) */
#endif
} SearchConfig;

extern SearchConfig g_sc;
void search_reset_config(void);     /* baseline defaults */
/* Effort limiting.  The node budget charges BOTH main and quiescence nodes.
 * The optional target callback returns nonzero once its wall-clock deadline
 * expires.  It is sampled every poll_interval charged nodes (0 means 1).
 * search_bestmove discards an interrupted iteration and returns the last fully
 * completed iteration, or its legal root fallback if none completed. */
typedef int (*SearchStopFn)(void);
void search_set_budget(long nodes); /* total node budget; 0 = unlimited */
void search_set_stop_callback(SearchStopFn stop, unsigned poll_interval);
void search_clear_limits(void);
void search_set_book_enabled(int enabled); /* default on; benchmarks may disable */

/* A target adapter may borrow the search move pool while no search is active.
 * Nova uses this for its public legal-move ABI, avoiding a redundant 1 KiB
 * Move[256] cache in scarce low RAM.  The pointer remains engine-owned. */
Move *search_scratch_moves(void);
hash_t *search_scratch_history(void);

/* Repetition/50-move context: `hist` holds the zobrist hashes of every position
 * already played in the game (root included), length `hist_len`. The search adds
 * its own path on top so a position repeated within the search or vs the game
 * counts as a draw. Pass hist=NULL,hist_len=0 for a context-free search. */
Move search_bestmove(const Board *b, int depth,
                     const hash_t *hist, int hist_len, SearchInfo *out);

#endif
