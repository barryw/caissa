/* search_selective.c -- selective search plugin (#2), for the stock 1 MHz C64.
 *
 * Colossus-style plausibility forward-pruning: at each interior node, search only the
 * top-K most plausible quiet moves (a depth-narrowing width schedule), hard-prune the
 * rest, and always retain forcing moves (checks, captures, and promotions).
 * The point is narrow-and-deep instead of wide-and-shallow, to reach useful depth on a
 * machine that cannot afford full width. See the pluggable-search design doc for the
 * design, the accepted risk (a quiet winning move can be pruned), and the verification
 * contract (safety invariants + tactical suites + SPRT-beats-full-width + quiet-win
 * suite -- selective is NOT node-exact, so it gets a different bar than full-width).
 *
 * The root stays full-width. Target-independent legality/evaluation and the tactical
 * root floor remain in the shared core; only this interior expansion policy differs
 * from search_fullwidth.c.
 */
/* CREF_SEARCH_SELECTIVE is defined build-wide via -DCREF_SEARCH_SELECTIVE=1 (set by
 * the Makefile / build scripts when SEARCH=selective), NOT with a #define here: a
 * later task adds fields to SearchConfig (src/search.h), and EVERY TU in a selective
 * build must see the same struct for ABI consistency. Full-width builds leave it
 * undefined -> SearchConfig unchanged -> byte-identical reference preserved. */
#include "search_core.inc"
