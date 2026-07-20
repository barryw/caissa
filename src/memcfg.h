/* memcfg.h -- search/movegen memory-profile knobs, one place per target.
 *
 * The search keeps several RAM-resident tables (transposition table, per-ply move
 * banks, killer/history tables, repetition stack). Their sizes must match the
 * target's available memory. Previously these were bound directly to the
 * `__mos__ || __CC65__` flag = ONE tight 64K profile for every bare-metal target.
 * That is wrong for a machine with more memory, so the knobs live here and are
 * selected by an explicit profile.
 *
 * Profiles
 * --------
 *   HOST -- 64-bit dev host. Generous everything (strong measurement, big TT).
 *   C64  -- stock 64K Commodore 64. The tight, PROVEN shipping config. This is
 *           also what the mos-sim measurement image and the cref_mos host proxy
 *           use, so `speed_gate.sh` measures exactly the C64 ship target.
 *   NOVA -- the Nova custom 6502, with 512 KB of banked/windowed XRAM. Engine
 *           BSS occupies $2000-$366F, low code/data $3670-$9FFF, and banked code
 *           $C000-$FFFF. The TT is the one intentionally enlarged structure: its
 *           40 KiB contiguous range is reserved in allocator-managed XRAM and
 *           accessed through XMC window 3. CPU stacks/move pools stay in low RAM.
 *
 * Selection (build-time): pass -DCREF_PROFILE_NOVA, -DCREF_PROFILE_C64, or
 * -DCREF_PROFILE_HOST to force a profile. Otherwise: a bare 6502 target
 * (__mos__/__CC65__) defaults to C64 (the safe small floor); a hosted build
 * defaults to HOST.
 */
#ifndef CREF_MEMCFG_H
#define CREF_MEMCFG_H

#if !defined(CREF_PROFILE_NOVA) && !defined(CREF_PROFILE_C64) && \
    !defined(CREF_PROFILE_HOST) && !defined(CREF_PROFILE_ULTIMATE) && \
    !defined(CREF_PROFILE_REU)
#  if defined(__mos__) || defined(__CC65__)
#    define CREF_PROFILE_C64 1
#  else
#    define CREF_PROFILE_HOST 1
#  endif
#endif

/* ---- per-profile knobs --------------------------------------------------- */
#if defined(CREF_PROFILE_HOST)
#  define CREF_TT_BITS      16    /* 65536-entry transposition table */
#  define CREF_MAX_PLY      48    /* killer banks + ply bound */
#  define CREF_MAX_PATH   1024    /* repetition stack (full game history) */
#  define CREF_HISTORY_DIM  64    /* full [stm][64][64] butterfly history */
#  define CREF_POOL_SIZE  8192    /* shared move pool (Move entries) */

#elif defined(CREF_PROFILE_ULTIMATE)
/* Ultimate 64 (64 MHz) / fast C64. Boots with the STOCK mos-c64 link script (no
 * banking, no linker surgery). The 64K overflow is reclaimed by dropping the
 * lazy-move-selection scratch (CREF_LAZY_SELECT 0 -> no g_score_pool, ~1.5 KB):
 * lazy-select skips sorting the move tail on a beta cutoff, a SPEED win that the
 * 64 MHz clock makes irrelevant, and eager in-place ordering is bit-exact. With
 * TT_BITS 7 (the other ~1.5 KB) the build fits and MAX_PLY rises to 8 -> d7 ~2013.
 * (A bigger TT needs the Ultimate REU / Nova XRAM -- separate follow-on.) */
#  define CREF_TT_BITS       7    /* 128-entry TT (RAM reclaimed for d7 + eager) */
#  define CREF_MAX_PLY       8    /* supports search depth <= 7 (d7 ~2013) */
#  define CREF_MAX_PATH     64
#  define CREF_HISTORY_DIM   1
#  define CREF_POOL_SIZE   768
#  define CREF_LAZY_SELECT   0    /* eager in-place ordering (bit-exact, frees RAM) */

#elif defined(CREF_PROFILE_REU)
/* C64 + RAM Expansion Unit (1764/1750/1700+). The transposition table lives in the
 * REU via $DF00 DMA (CREF_TT_XRAM + CREF_TT_REU), so the big TT costs ZERO low RAM
 * -> the stock 64K build fits with lazy ordering kept, and TT_BITS rises to 14 (16K
 * entries = 192 KB REU). Measured: ~-25% nodes at d6, access penalty ~0.15% of
 * cyc/move -> net ~-25% cyc/move (grows with depth). MAX_PLY 8 -> d7. */
#  define CREF_TT_XRAM       1
#  ifndef CREF_TT_REU            /* host oracle forces 0 -> flat shim, no $DF00 DMA */
#    define CREF_TT_REU      1
#  endif
#  ifndef CREF_TT_BITS          /* overridable for bisection (default TT14 = 192 KB) */
#    if defined(CREF_EGTB) && CREF_EGTB
/* EGTB build (-DCREF_EGTB=1): the 333 KB table sits in the REU just ABOVE the TT
 * (egtb.c base = (1<<TT_BITS)*12). TT14 (192 KB) + EGTB (333 KB) = 525 KB overflows
 * a 512 KB REU, so drop to TT13 (96 KB): 96 + 333 = 429 KB fits. Needs a >=512 KB
 * REU (1750 / Ultimate); the stock 256 KB 1764 can't hold 3-man + a TT at all. */
#      define CREF_TT_BITS  13    /* 8K-entry TT (96 KB), leaves REU room for EGTB */
#    else
#      define CREF_TT_BITS  14    /* 16K-entry TT in the REU (192 KB), 1764-safe */
#    endif
#  endif
#  define CREF_MAX_PLY       8    /* d7 ~2013 */
#  define CREF_MAX_PATH     64
#  define CREF_HISTORY_DIM   1
#  define CREF_POOL_SIZE   768

#elif defined(CREF_PROFILE_NOVA)
/* Nova has only ~$2000-$9FFF available to the engine below its $A000 MMIO window,
 * but it has 512 KB of windowed XRAM. Keep recursion/move storage in CPU RAM and
 * put the TT in an allocator-managed XRAM reservation. TT12 is 40 KiB (10-byte
 * entries), so it is represented by one contiguous page-bitmap range and cuts
 * nodes materially without a multi-range contract. Hosted PROFILE_NOVA builds
 * use the flat XRAM validation shim; only a real llvm-mos image touches Nova's
 * XMC windows. */
#  define CREF_TT_XRAM       1
#  if defined(__mos__)
#    define CREF_TT_NOVA     1
#  endif
#  define CREF_TT_BITS      12
#  define CREF_COMPACT_TT    2    /* exact 10-byte entries: 40 KiB, cheap direct fields */
#  define CREF_STATIC_SEARCH 1    /* fixed production knobs; remove dead branches */
#  define CREF_BOOK_OVERLAY  0    /* shorter Nova book is cheaper beside BSS scratch */
#  define CREF_ROOT_SAFETY   0    /* full-width d2 is Nova's equivalent floor */
#  define CREF_MIN_COMPLETE_DEPTH 2
#  define CREF_MAX_PLY       7
#  define CREF_MAX_PATH     64
#  define CREF_HISTORY_DIM   1
#  define CREF_POOL_SIZE   512    /* d6 measured peak < 512; frees Nova's $3C00 code page */
#  define CREF_MAX_MOVES   224    /* legal-position maximum is 218 */
#  define CREF_LAZY_SELECT   0    /* saves ~1.5 KB; Nova's 12 MHz clock absorbs it */

#else  /* CREF_PROFILE_C64 (and the default for any bare 6502 target) */
#  ifndef CREF_TT_BITS
#    define CREF_TT_BITS     5    /* 32 exact-key compact entries; leaves room for
                                  * selective search + the tactical safety floor */
#  endif
#  define CREF_COMPACT_TT    1    /* 8-byte entry: implicit index + 24-bit key tag */
#  define CREF_STATIC_SEARCH 1    /* shipping knobs are compile-time constants */
#  define CREF_BOOK_OVERLAY  1    /* book bytes share pre-search scratch storage */
#  define CREF_NO_TT         1    /* the 1 MHz tree gets more value from book/safety */
#  define CREF_ROOT_SAFETY   1
#  define CREF_MIN_COMPLETE_DEPTH 0
#  ifndef CREF_MAX_PLY          /* overridable for bug-2 bisection */
#    define CREF_MAX_PLY     7    /* supports search depth <= 6 */
#  endif
#  define CREF_MAX_PATH     64    /* search-path-only repetition stack */
#  define CREF_HISTORY_DIM   1    /* 16 KB butterfly table does not fit -> stub off */
/* Shared move pool: replaces the old [MAX_PLY][256] negamax banks + [Q+1][256]
 * quiescence banks (~15 KB). It packs the ACTUAL per-node move counts (~35) along
 * the live path. MEASURED peak occupancy is 333 at d6 / 380 at d7 (kiwipete), and
 * a frame generates only when >= CREF_MAX_MOVES headroom remains, so 768 entries
 * (3 KB) keeps the static-eval-leaf fallback from ever firing in normal play
 * (fallback triggers above 768-256=512; peak is 380). Bit-exact in all tested
 * cases; the fallback is a safety net that degrades, never corrupts. */
#  define CREF_POOL_SIZE   640
#endif

/* ---- knobs that are the same on every profile ---------------------------- */
#ifndef CREF_MAX_MOVES
#  define CREF_MAX_MOVES       256   /* worst-case legal move count is ~218 */
#endif
#define CREF_MAX_QUIESCE_DEPTH   6

/* Lazy move selection (negamax): keep per-node ordering scores in a pool parallel
 * to g_pool so the next-best move is picked on demand and the tail is never sorted
 * after a beta cutoff. A speed win that costs ~POOL_SIZE*2 bytes of RAM. Profiles
 * that can't spare it (or don't need it -- fast clocks) set CREF_LAZY_SELECT 0 to
 * fall back to eager in-place ordering (bit-exact, just sorts the whole list). */
#ifndef CREF_LAZY_SELECT
#  define CREF_LAZY_SELECT 1
#endif

/* TT off-address-space backing (Nova XRAM / C64 REU). Default off: the TT is a flat
 * in-RAM array. A profile sets CREF_TT_XRAM (copy entries in/out) and CREF_TT_REU
 * (the $DF00 DMA accessor) to host a >64K TT. */
#ifndef CREF_TT_XRAM
#  define CREF_TT_XRAM 0
#endif
#ifndef CREF_COMPACT_TT
#  define CREF_COMPACT_TT 0
#endif
#ifndef CREF_STATIC_SEARCH
#  define CREF_STATIC_SEARCH 0
#endif
#ifndef CREF_BOOK_OVERLAY
#  define CREF_BOOK_OVERLAY 0
#endif
#ifndef CREF_NO_TT
#  define CREF_NO_TT 0
#endif
#ifndef CREF_ROOT_SAFETY
#  define CREF_ROOT_SAFETY 1
#endif
#ifndef CREF_MIN_COMPLETE_DEPTH
#  define CREF_MIN_COMPLETE_DEPTH 0
#endif
#ifndef CREF_TT_REU
#  define CREF_TT_REU 0
#endif
#ifndef CREF_TT_NOVA
#  define CREF_TT_NOVA 0
#endif

/* Endgame tablebases (Phase 1: 3-man KQK/KRK/KPK, 333 KB). Needs host RAM or the
 * REU (tables sit above the TT). DEFAULT-ON for HOST; OPT-IN (-DCREF_EGTB=1) on REU
 * because it requires a >=512 KB REU and forces TT13 (see the REU profile block) --
 * leaving it off keeps the shipped REU build 1764-safe (256 KB, TT14, no EGTB). OFF
 * on the flat C64/Ultimate/Nova (no room). Inert until the .bin is loaded
 * (egtb_set_data on host / REU preload on chip), so a build with it on but no table
 * behaves exactly as before. */
#ifndef CREF_EGTB
#  if defined(CREF_PROFILE_HOST)
#    define CREF_EGTB 1            /* host: integrated + validated (KPK perfect) */
#  else
#    define CREF_EGTB 0            /* REU = opt-in (-DCREF_EGTB=1, needs 512 KB REU);
                                     C64/Ultimate/Nova have no room for the table */
#  endif
#endif

#endif /* CREF_MEMCFG_H */
