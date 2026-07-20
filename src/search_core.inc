/* search_core.inc -- the shared search engine behind the search.h contract
 * (search_bestmove). NOT compiled on its own: it is #included by exactly one of the
 * two plugin TUs, which the build links per host (see the pluggable-search design,
 * docs/plans/2026-06-20-pluggable-search-design.md):
 *
 *   search_fullwidth.c  -- #include "search_core.inc"            (CREF_SEARCH_SELECTIVE off)
 *   search_selective.c  -- #define CREF_SEARCH_SELECTIVE 1 then #include this
 *
 * Keeping the engine here (rather than de-static'ing it into a shared TU) means the
 * shared infrastructure -- the transposition table, move pool, move ordering,
 * quiescence, repetition stack, SearchConfig, and the iterative-deepening driver --
 * is written ONCE and compiled into whichever single plugin is linked, with no loss
 * of static inlining/DCE (which matters on the RAM-tight C64). Only the negamax
 * move-expansion policy differs between plugins, guarded by CREF_SEARCH_SELECTIVE:
 * full-width searches every legal move; selective searches a depth-indexed number
 * of ordered quiet moves while always retaining captures, promotions, and checks.
 * The root remains full-width so effort changes do not deliberately cripple choice.
 *
 * Negamax + alpha-beta + quiescence (check-aware, no stand-pat in check) +
 * a small transposition table + MVV-LVA move ordering. The eval (eval_full) is
 * the bit-exact part; this search is only "representative" per the fidelity
 * contract -- a better eval helps any reasonable search.
 *
 * All mutable engine state (TT, repetition stack) is plain file-scope static.
 * Host self-play parallelism is fork()-based (separate processes), so each
 * worker gets its own copy with no locking; on cc65 (6502) there are no threads
 * at all. g_w (eval weights) is likewise a plain global (see eval.c), set by the
 * caller before each search.
 */
#include "search.h"
#include "movegen.h"
#include "eval.h"
#include "egtb.h"
#include <string.h>

#define LAZY_EVAL_MARGIN 240   /* matches src/ai/search.s LAZY_EVAL_MARGIN */
#define MAX_QUIESCE_DEPTH CREF_MAX_QUIESCE_DEPTH  /* matches src/ai/search.s */
/* TT size is per memory profile (memcfg.h): a big table on the host (strong
 * measurement), a small one on a bare 6502 (RAM-fit; cc65 int is 16-bit so
 * 1<<16 would overflow). */
#define TT_BITS CREF_TT_BITS
#define TT_SIZE (1 << TT_BITS)
#define TT_MASK (TT_SIZE - 1)

enum { TT_EXACT, TT_LOWER, TT_UPPER };

/* Packed to 12 bytes (was 16): `value` fits int16 (scores are within
 * +-SEARCH_INF=32000, mate +-30013), depth (<= search depth) and flag (0..2) fit
 * int8. The stored numeric values are unchanged, so the search reads identical
 * entries -> bit-exact. Saves 4 bytes/entry (1 KB at TT_BITS=8). */
#if CREF_NO_TT
/* Keep declarations below profile-independent while allowing the C64 compiler
 * to eliminate every unused TT codec and byte of storage. */
typedef uint8_t TTEntry;
#elif CREF_COMPACT_TT == 1
/* Compact 6502 entry: the table index contributes the low hash bits; the
 * remaining signature cannot fit beside the payload in eight
 * bytes, so keep the upper 24-bit tag and accept one unverified hash bit.  The
 * effective 31-bit signature makes accidental hits negligible, while halving
 * the old entry footprint.  The move needs only from/to/promotion for ordering;
 * flags come from the generated legal move it is matched against. */
typedef struct {
    uint8_t key_hi[3];
    uint8_t meta;               /* bit7 valid, bits6..5 flag, bits4..0 depth */
    uint16_t move;
    int16_t value;
} TTEntry;
typedef char tt_entry_is_exactly_8_bytes[sizeof(TTEntry) == 8 ? 1 : -1];

static int tt_matches(const TTEntry *e, hash_t key) {
    return (e->meta & 0x80) &&
           e->key_hi[0] == (uint8_t)(key >> 8) &&
           e->key_hi[1] == (uint8_t)(key >> 16) &&
           e->key_hi[2] == (uint8_t)(key >> 24);
}
static Move tt_best(const TTEntry *e) {
    unsigned v = e->move;
    unsigned f = v & 63, t = (v >> 6) & 63;
    Move m;
    m.from = (uint8_t)(((f >> 3) << 4) | (f & 7));
    m.to = (uint8_t)(((t >> 3) << 4) | (t & 7));
    m.promo = (uint8_t)((v >> 12) & 7);
    m.flags = 0;
    return m;
}
static int tt_depth(const TTEntry *e) { return e->meta & 31; }
static int tt_flag(const TTEntry *e) { return (e->meta >> 5) & 3; }
static void tt_write(TTEntry *e, hash_t key, Move best, int value, int depth, int flag) {
    unsigned f = idx64_from_0x88(best.from), t = idx64_from_0x88(best.to);
    e->key_hi[0] = (uint8_t)(key >> 8);
    e->key_hi[1] = (uint8_t)(key >> 16);
    e->key_hi[2] = (uint8_t)(key >> 24);
    e->move = (uint16_t)(f | (t << 6) | ((unsigned)best.promo << 12));
    e->value = (int16_t)value;
    e->meta = (uint8_t)(0x80 | ((flag & 3) << 5) | (depth > 31 ? 31 : depth));
}
#elif CREF_COMPACT_TT == 2
/* Nova: keep exact/direct key and move fields while packing depth+flag.  Ten
 * bytes cuts the XRAM table by 8 KiB without paying 16-bit move codecs in the
 * 6502 hot path. */
typedef struct __attribute__((packed)) {
    hash_t key;
    int16_t value;
    uint8_t from, to, promo, meta;
} TTEntry;
typedef char tt_entry_is_exactly_10_bytes[sizeof(TTEntry) == 10 ? 1 : -1];
static int tt_matches(const TTEntry *e, hash_t key) {
    return (e->meta & 0x80) && e->key == key;
}
static Move tt_best(const TTEntry *e) {
    Move m = {e->from, e->to, e->promo, 0};
    return m;
}
static int tt_depth(const TTEntry *e) { return e->meta & 31; }
static int tt_flag(const TTEntry *e) { return (e->meta >> 5) & 3; }
static void tt_write(TTEntry *e, hash_t key, Move best, int value, int depth, int flag) {
    e->key = key; e->value = (int16_t)value;
    e->from = best.from; e->to = best.to; e->promo = best.promo;
    e->meta = (uint8_t)(0x80 | ((flag & 3) << 5) | (depth > 31 ? 31 : depth));
}
#else
typedef struct {
    hash_t key;
    Move best;
    int16_t value;
    int8_t depth;
    int8_t flag;
} TTEntry;
static int tt_matches(const TTEntry *e, hash_t key) { return e->key == key; }
static Move tt_best(const TTEntry *e) { return e->best; }
static int tt_depth(const TTEntry *e) { return e->depth; }
static int tt_flag(const TTEntry *e) { return e->flag; }
static void tt_write(TTEntry *e, hash_t key, Move best, int value, int depth, int flag) {
    e->key = key; e->best = best; e->value = (int16_t)value;
    e->depth = (int8_t)depth; e->flag = (int8_t)flag;
}
#endif

#if defined(CREF_PROFILE_NOVA) || defined(CREF_PROFILE_C64)
#define BOOK_ENTRIES 103
#define BOOK_DATA "opening_book_nova.inc"
#else
#define BOOK_ENTRIES 219
#define BOOK_DATA "opening_book.inc"
#endif
typedef struct __attribute__((packed)) {
    uint8_t key[3];
    uint8_t from, to;
} BookEntry;
typedef char book_entry_is_exactly_5_bytes[sizeof(BookEntry) == 5 ? 1 : -1];

#if defined(CREF_TT_REU) && CREF_TT_REU
/* egtb.c places the EGTB table at REU offset (1<<CREF_TT_BITS)*12, i.e. it hard-codes
 * sizeof(TTEntry)==12 as the TT stride. If this struct ever grows, that base would
 * land INSIDE the TT and corrupt every probe -- catch it at compile time here. */
typedef char tt_entry_is_exactly_12_bytes[sizeof(TTEntry) == 12 ? 1 : -1];
#endif

/* No _Thread_local: cc65 has no threads (6502), and host parallelism is fork()-
 * based (separate processes), so plain file-scope statics are correct -- each
 * process gets its own copy. One game runs per process; no locking needed.
 *
 * CREF_TT_XRAM: a >64K transposition table lives off the 6502's 16-bit address
 * space (Nova 512K windowed XRAM / C64 REU DMA), accessed by copying one entry
 * in/out of a scratch via the platform's tt_xram_load/store/clear. Measured win:
 * a TT14 (16K entries) cuts ~25% of nodes at d6; the per-access window/DMA penalty
 * (~30 cyc x ~48K accesses/move = ~1.4M cyc) is ~0.15% of cyc/move -- negligible
 * vs the ~311M cyc the node cut saves. The DEFAULT (flat) path below keeps direct
 * entry pointers: zero-copy, byte-identical to the original. The copy-through
 * backing here is the VALIDATION shim (proves the in/out logic is bit-exact on the
 * flat mos-sim core); the real REU/Nova accessors swap memcpy for DMA/window. */
#if CREF_TT_XRAM
#  if CREF_TT_REU
/* C64 REU (1764/1750) DMA backing: the TT lives in the RAM Expansion Unit; each
 * probe/store copies one entry between a C64 scratch and REU[idx*sizeof] via the
 * $DF00 DMA controller (CPU halts ~sizeof cycles per transfer). $DF01 commands:
 * $91 = fetch REU->C64, $90 = stash C64->REU (bit7 execute, bit4 immediate). */
#define REU_REG ((volatile unsigned char *)0xDF00)
/* The eight $DF02-$DF0A registers are programmed one at a time and only the final
 * $DF01 write triggers the DMA, so the whole sequence MUST be atomic. The live
 * 60 Hz KERNAL IRQ otherwise preempts it mid-setup and clobbers the zero-page temps
 * holding the address/length parameters, sending the transfer to the wrong place --
 * a real, search-only corruption (the isolated micro-tests never tripped it; only a
 * full search did). SEI/CLI brackets the window: the engine always runs with IRQs
 * enabled during search (KERNAL is banked in), and reu_xfer is only ever called from
 * the search, so re-enabling unconditionally is correct here. (PHP/PLP to preserve
 * the caller's flag was measured LESS reliable -- it left an off-by-one node count
 * on one position -- so the simple, bit-exact SEI/CLI stays.) */
static void reu_xfer(const void *c64, unsigned long reu, unsigned len, unsigned char cmd) {
    unsigned a = (unsigned)c64;
    /* "memory" clobber is load-bearing: without it the compiler may hoist/sink the
     * volatile $DF02-$DF01 stores across the bare sei/cli, leaving part of the
     * non-atomic setup exposed to the IRQ again (passed d4 but corrupted d5/d6). */
    __asm__ volatile ("sei" ::: "memory");
    REU_REG[0x02] = (unsigned char)a;          REU_REG[0x03] = (unsigned char)(a >> 8);
    REU_REG[0x04] = (unsigned char)reu;        REU_REG[0x05] = (unsigned char)(reu >> 8);
    REU_REG[0x06] = (unsigned char)(reu >> 16);
    REU_REG[0x07] = (unsigned char)len;        REU_REG[0x08] = (unsigned char)(len >> 8);
    REU_REG[0x0A] = 0;                          /* increment both C64 and REU addrs */
    REU_REG[0x01] = cmd;                        /* execute (DMA runs before the next insn) */
    __asm__ volatile ("cli" ::: "memory");
}
#ifdef CREF_TT_REU_DEBUG
/* Dual REU+RAM-shadow self-check (small TT only): every store goes to BOTH the REU
 * and a flat shadow; every load reads from REU and compares vs the shadow, latching
 * the FIRST divergence (g_reu_err=count, g_reu_erridx/g_reu_errbyte/g_reu_got/_want
 * = first bad cell). Peek these symbols after a real search to localise the bug. */
volatile unsigned       g_reu_err     = 0;
volatile unsigned       g_reu_erridx  = 0xFFFF;
volatile unsigned char  g_reu_errbyte = 0xFF;
volatile unsigned char  g_reu_got     = 0;
volatile unsigned char  g_reu_want    = 0;
static TTEntry tt_shadow[TT_SIZE];
static inline void tt_xram_load(unsigned i, TTEntry *d) {
    const unsigned char *want = (const unsigned char *)&tt_shadow[i];
    unsigned char *got = (unsigned char *)d;
    unsigned k;
    reu_xfer(d, (unsigned long)i * sizeof(TTEntry), sizeof(TTEntry), 0x91);
    for (k = 0; k < sizeof(TTEntry); k++)
        if (got[k] != want[k]) {
            if (!g_reu_err) { g_reu_erridx = i; g_reu_errbyte = (unsigned char)k;
                              g_reu_got = got[k]; g_reu_want = want[k]; }
            g_reu_err++; break;
        }
}
static inline void tt_xram_store(unsigned i, const TTEntry *s) {
    reu_xfer(s, (unsigned long)i * sizeof(TTEntry), sizeof(TTEntry), 0x90);
    tt_shadow[i] = *s;
}
static void tt_xram_clear(void) {
    static const TTEntry zero = {0, {0,0,0,0}, 0, 0, 0};
    unsigned i;
    g_reu_err = 0; g_reu_erridx = 0xFFFF;
    for (i = 0; i < TT_SIZE; i++) tt_xram_store(i, &zero);
}
#else
static inline void tt_xram_load(unsigned i, TTEntry *d)
    { reu_xfer(d, (unsigned long)i * sizeof(TTEntry), sizeof(TTEntry), 0x91); }
static inline void tt_xram_store(unsigned i, const TTEntry *s)
    { reu_xfer(s, (unsigned long)i * sizeof(TTEntry), sizeof(TTEntry), 0x90); }
static void tt_xram_clear(void) {                 /* zero all entries (REU has no fill) */
    static const TTEntry zero = {0, {0,0,0,0}, 0, 0, 0};
    unsigned i;
    for (i = 0; i < TT_SIZE; i++) tt_xram_store(i, &zero);
}
#endif
#  elif CREF_TT_NOVA
/* Nova XRAM backing. NovaChess reserves one page-aligned TT range in the XMC
 * heap and writes its 24-bit base plus `nova_tt_ready=1` through the exported ABI.
 * Window 3 ($BF00-$BFFF) maps one 256-byte XRAM page at a time. TTEntry remains
 * the canonical packed 12 bytes; the small copy helper remaps once when an entry
 * crosses a page boundary, keeping host/REU/Nova search semantics identical. */
#define NOVA_XMC       ((volatile unsigned char *)0xBA00)
#define NOVA_WIN3      ((volatile unsigned char *)0xBF00)
#define NOVA_WIN3_BIT  0x08
extern volatile unsigned char nova_tt_base[3];
extern volatile unsigned char nova_tt_ready;
extern void nova_tt_clear_fast(void);

static unsigned long nova_tt_addr(unsigned i) {
    unsigned long base = (unsigned long)nova_tt_base[0]
                       | ((unsigned long)nova_tt_base[1] << 8)
                       | ((unsigned long)nova_tt_base[2] << 16);
    return base + (unsigned long)i * (unsigned)sizeof(TTEntry);
}

static void nova_map_window3(unsigned long addr) {
    NOVA_XMC[0x16] |= NOVA_WIN3_BIT;       /* XMC_WINCTL: enable window 3 */
    NOVA_XMC[0x21] = 0;                    /* XMC_W3AL: page aligned */
    NOVA_XMC[0x22] = (unsigned char)(addr >> 8);
    NOVA_XMC[0x23] = (unsigned char)(addr >> 16);
}

#if defined(__clang__) && defined(CREF_NOVA_BANKED_CODE)
#pragma clang section text=".nova_low2.text"
#endif
static void nova_xram_copy(void *ram, unsigned long addr, unsigned len, int store) {
    unsigned char *p = (unsigned char *)ram;
    while (len) {
        unsigned off = (unsigned char)addr;
        unsigned n = 256 - off;
        unsigned k;
        if (n > len) n = len;
        nova_map_window3(addr);
        if (store)
            for (k = 0; k < n; k++) NOVA_WIN3[off + k] = p[k];
        else
            for (k = 0; k < n; k++) p[k] = NOVA_WIN3[off + k];
        p += n;
        addr += n;
        len -= n;
    }
}
#if defined(__clang__) && defined(CREF_NOVA_BANKED_CODE)
#pragma clang section text=""
#endif

static inline void tt_xram_load(unsigned i, TTEntry *d) {
    if (!nova_tt_ready) { memset(d, 0, sizeof(*d)); return; }
    nova_xram_copy(d, nova_tt_addr(i), sizeof(*d), 0);
}
static inline void tt_xram_store(unsigned i, const TTEntry *s) {
    if (nova_tt_ready)
        nova_xram_copy((void *)s, nova_tt_addr(i), sizeof(*s), 1);
}
static void tt_xram_clear(void) {
    nova_tt_clear_fast();
}
#  else
static TTEntry tt_x[TT_SIZE];   /* validation backing (flat); real build = REU/XRAM */
static inline void tt_xram_load(unsigned i, TTEntry *d)        { *d = tt_x[i]; }
static inline void tt_xram_store(unsigned i, const TTEntry *s) { tt_x[i] = *s; }
static inline void tt_xram_clear(void) { memset(tt_x, 0, sizeof(tt_x)); }
#  endif
#else
#if !CREF_BOOK_OVERLAY && !CREF_NO_TT
static TTEntry tt[TT_SIZE];
#endif
#endif

/* repetition: game history copied in, search path pushed on top (MAX_PATH in search.h) */
#if !CREF_BOOK_OVERLAY
static hash_t rep[MAX_PATH];
#endif
static int rep_base;     /* number of game-history hashes */
static int rep_top;      /* current stack top */

static SearchInfo g_info;

/* Move buffers live in a single shared POOL (g_pool below), OFF the C stack:
 * cc65's ~256-byte call frame cannot hold a MAX_MOVES Move array, and each frame
 * needs its own list across recursion. The pool packs the actual per-node move
 * counts along the live path, which replaced the old [MAX_PLY][256] +
 * [Q+1][256] fixed banks (~15 KB) -- see the g_pool comment.
 *
 * MAX_PLY now sizes only g_killer + the `ply < MAX_PLY` killer bound. Negamax
 * recurses at most `depth` plies deep (check extensions off by default; measured:
 * depth 6 -> negamax ply 6 over 400 corpus positions), so MAX_PLY needs depth+1.
 * The host keeps a generous 48; a bare 6502 uses 7 (supports depth <= 6). Sized
 * per profile (memcfg.h). */
#define MAX_PLY CREF_MAX_PLY

/* Shared move pool (replaces the per-ply [MAX_PLY][256] negamax banks and the
 * per-qd quiescence banks). Each search frame takes its move list at g_pool_top,
 * RESERVES only the actual move count it will iterate (g_pool_top += count) for
 * the lifetime of its loop, and restores g_pool_top on exit -- so the pool packs
 * the real per-node counts along the live path instead of reserving 256 slots
 * per ply. A frame whose generate would not leave MAX_MOVES of headroom returns a
 * static-eval leaf rather than overflow (safe; CREF_POOL_SIZE is sized so this
 * never fires in normal play -- see g_pool_hw). gen_legal writes <= MAX_MOVES at
 * the top, so the MAX_MOVES headroom check makes the generate itself safe. */
static Move g_pool[CREF_POOL_SIZE];
static int  g_pool_top;
static int  g_pool_hw;                    /* high-water mark (instrumentation) */
#if !CREF_BOOK_OVERLAY
#if defined(__mos__) && defined(CREF_PROFILE_NOVA)
/* The Nova assembly legal generator aliases this eager-order scratch onto its
 * 1 KiB pseudo-move staging buffer. Their lifetimes never overlap: generation
 * returns before ordering begins, and eager ordering is finished before a
 * child can generate. */
extern int g_score[MAX_MOVES];
#else
static int  g_score[MAX_MOVES];           /* order_moves scratch (quiescence, transient) */
#endif
#endif
/* Per-node ordering scores for negamax LAZY selection: mirrors g_pool exactly
 * (same offset as a node's move list), so scores persist across the node's move
 * loop even though children recurse. Lets negamax pick the next-best move on
 * demand and skip sorting the tail it never searches (beta cutoff). */
#if CREF_LAZY_SELECT
static int  g_score_pool[CREF_POOL_SIZE];
#endif
#define POOL_ROOM (CREF_POOL_SIZE - g_pool_top >= MAX_MOVES)

/* Search-feature config + node budget (the A/B knobs). */
SearchConfig g_sc;
#if CREF_STATIC_SEARCH
#define SC_KILLERS       1
#define SC_HISTORY       0
#define SC_NULLMOVE      1
#define SC_NULL_R        2
#define SC_LMR           1
#define SC_PVS           0
#define SC_CHECK_EXT     0
#define SC_DELTA         1
#define SC_DELTA_MARGIN  200
#if defined(CREF_SEARCH_SELECTIVE)
#define SC_LAZY_MARGIN   40
#else
#define SC_LAZY_MARGIN   80
#endif
#define SC_SEE           1
#define SC_SEE_ORDER     1
#define SC_SEL_MIN_DEPTH 0
#else
#define SC_KILLERS       g_sc.killers
#define SC_HISTORY       g_sc.history
#define SC_NULLMOVE      g_sc.nullmove
#define SC_NULL_R        g_sc.null_r
#define SC_LMR           g_sc.lmr
#define SC_PVS           g_sc.pvs
#define SC_CHECK_EXT     g_sc.check_ext
#define SC_DELTA         g_sc.delta
#define SC_DELTA_MARGIN  g_sc.delta_margin
#define SC_LAZY_MARGIN   g_sc.lazy_margin
#define SC_SEE           g_sc.see
#define SC_SEE_ORDER     g_sc.see_order
#define SC_SEL_MIN_DEPTH g_sc.sel_min_depth
#endif
static long g_node_budget;    /* 0 = unlimited; charges main + quiescence nodes */
static long g_effort_nodes;
static SearchStopFn g_stop_fn;
static unsigned g_poll_interval = 1;
static unsigned g_poll_left = 1;
static int  g_stop;           /* set when any effort limit expires mid-iteration */
static int  g_book_enabled = 1;
static int  g_limits_active;

/* killer + history tables (used only when the toggles are on).
 *
 * The full butterfly-history table is short[2][64][64] = 16 KB. On a bare 6502
 * that 16 KB does not coexist with the full eval's code, the per-ply move banks,
 * and the TT inside 64 KB, so the history HEURISTIC is disabled there
 * (search_reset_config sets g_sc.history=0) and the table shrinks to a 1-entry
 * stub (HISTORY_DIM from memcfg.h). The 6502 search keeps every other ordering
 * term (TT move, MVV-LVA captures, killers) plus null-move + LMR; only butterfly
 * history is off. The HOST keeps the full table and the heuristic ON. */
#define HISTORY_DIM CREF_HISTORY_DIM
#if !CREF_BOOK_OVERLAY
static Move  g_killer[MAX_PLY][2];
static short g_history[2][HISTORY_DIM][HISTORY_DIM]; /* [stm][from64][to64], idx64 0..63 */
#endif
#if CREF_BOOK_OVERLAY
/* The book is read exactly once, before TT/order/repetition state is touched.
 * Overlay it with that runtime-only workspace: the 103 target-book positions cost
 * five load bytes each but essentially no additional scarce C64 RAM. */
static union {
    struct {
#if !CREF_TT_XRAM && !CREF_NO_TT
        TTEntry tt[TT_SIZE];
#endif
        int score[MAX_MOVES];
        hash_t rep[MAX_PATH];
        Move killer[MAX_PLY][2];
        short history[2][HISTORY_DIM][HISTORY_DIM];
    } run;
    BookEntry book[BOOK_ENTRIES];
} g_workspace = { .book = {
#include BOOK_DATA
} };
#if !CREF_TT_XRAM && !CREF_NO_TT
#define tt g_workspace.run.tt
#endif
#define g_score  g_workspace.run.score
#define rep      g_workspace.run.rep
#define g_killer g_workspace.run.killer
#define g_history g_workspace.run.history
#define g_book   g_workspace.book
#else
static const BookEntry g_book[BOOK_ENTRIES] = {
#include BOOK_DATA
};
#endif

void search_reset_config(void) {
#if CREF_STATIC_SEARCH
    /* The stock target is intentionally immutable: removing runtime feature
     * branches saves both bytes and cycles for the safety/selective engine. */
    return;
#else
    /* Proven winners ON by default (each +Elo at fixed nodes, SPRT-confirmed as a
     * stack). Candidate features below stay off until measured. */
    g_sc.killers = 1;
    /* history needs the full butterfly table; only enable it when the profile
     * actually allocates one (HISTORY_DIM > 1). The stub profiles keep it off. */
#if CREF_HISTORY_DIM > 1
    g_sc.history = 1;
#else
    g_sc.history = 0;     /* 16 KB butterfly table does not fit; table is a stub */
#endif
    g_sc.nullmove = 1;
    g_sc.null_r = 2;
    g_sc.lmr = 1;          /* +78 Elo @ fixed nodes (SPRT H1) */
    g_sc.pvs = 0;          /* tested -26: re-search overhead doesn't pay here */
    g_sc.check_ext = 0;    /* tested -69: unconditional extension wastes the budget */
    g_sc.aspiration = 0;
    g_sc.asp_delta = 50;
    g_sc.delta = 1;          /* quiescence delta pruning: −10% cycles/move on-chip
                              * (same-corpus 6502 measure), fixed-depth strength-neutral
                              * (1000-game self-play 50.6%, noise). The cycle win is
                              * depth headroom at the chip's 1 MHz time control. */
    g_sc.delta_margin = 200;
    g_sc.lazy_margin =
#if defined(CREF_SEARCH_SELECTIVE)
        40;
#else
        80;
#endif
                              /* was 240. eval_full dominates (56% of cycles in the
                              * opening); paying the full positional eval only within
                              * 80cp of the window cuts −18% cyc/move and is strength
                              * neutral-or-better (1400-game self-play ~+12 Elo for 80,
                              * within noise). Coarser quiescence stand-pat, not the
                              * root/PV eval, so eval QUALITY where it matters is intact. */
    g_sc.see = 1;            /* quiescence SEE pruning: on (Elo-neutral @800g d4). */
    g_sc.see_order = 1;      /* main-search SEE move ordering: on (Elo-neutral @800g d4). */
#if defined(CREF_SEARCH_SELECTIVE)
    /* sel_width[d] caps ordered QUIET moves at remaining depth d; forcing moves
     * are always retained and the root is always full-width. The compact schedule
     * is the measured stock-C64 speed/strength tradeoff. Re-tune hosted selective
     * builds through CAISSA_SEL_WIDTH / CAISSA_SEL_MIN_DEPTH. */
    { static const int W[CREF_SEL_WIDTH_N] = {9999, 4, 4, 5, 5, 6, 6, 8}; int k;
      for (k = 0; k < CREF_SEL_WIDTH_N; k++) g_sc.sel_width[k] = W[k]; }
    g_sc.sel_min_depth = 0;
#endif
#endif /* !CREF_STATIC_SEARCH */
}

unsigned search_level_seconds(unsigned level) {
    switch (level) {
        case SEARCH_LEVEL_EASY:   return 5;
        case SEARCH_LEVEL_MEDIUM: return 15;
        case SEARCH_LEVEL_HARD:   return 45;
        default:                  return 120;
    }
}

void search_set_budget(long nodes) { g_node_budget = nodes; }

void search_set_stop_callback(SearchStopFn stop, unsigned poll_interval) {
    g_stop_fn = stop;
    g_poll_interval = poll_interval ? poll_interval : 1;
}

void search_clear_limits(void) {
    g_node_budget = 0;
    g_stop_fn = 0;
    g_poll_interval = 1;
}

void search_set_book_enabled(int enabled) { g_book_enabled = !!enabled; }

Move *search_scratch_moves(void) { return g_pool; }
hash_t *search_scratch_history(void) { return rep; }

/* Charge one unit of actual search work.  This deliberately lives on both the
 * negamax and quiescence entry paths: the old limiter counted only main nodes,
 * allowing capture explosions to overrun a nominal budget by several times. */
static int account_node(int quiescence_node) {
    if (g_stop) return 1;
    if (quiescence_node) g_info.qnodes++;
    else                 g_info.nodes++;
    g_effort_nodes++;
    g_info.effort_nodes = (hash_t)g_effort_nodes;

    if (g_limits_active && g_node_budget && g_effort_nodes >= g_node_budget)
        g_stop = 1;
    if (g_limits_active && !g_stop && g_stop_fn) {
        if (--g_poll_left == 0) {
            g_poll_left = g_poll_interval;
            if (g_stop_fn()) g_stop = 1;
        }
    }
    return g_stop;
}

#if CREF_ROOT_SAFETY
enum { ROOT_HANG = 1, ROOT_MATE1 = 2 };

static int same_move(Move a, Move b) {
    return a.from == b.from && a.to == b.to && a.promo == b.promo;
}

/* Independent one-move tactical guard.  It is deliberately outside the
 * selective tree and the effort limiter, so every level gets the same floor:
 * flag a root move when the opponent can mate immediately or can win one of
 * our non-pawn pieces at positive SEE.  Checking replies temporarily reuse the
 * root pool to generate evasions; the caller is told to regenerate its root
 * list afterward. */
static int root_move_danger(Board *b, Move root, int root_n, int *clobbered) {
    Undo ru;
    Move *replies = g_pool + root_n;
    int danger = 0, nr, i;

    make_move(b, root, &ru);
    nr = gen_legal(b, replies);
    for (i = 0; i < nr; i++) {
        Move r = replies[i];
        int victim = (r.flags & MF_EP) ? PT_PAWN : PT(b->sq[r.to]);
        if ((r.flags & MF_CAPTURE) && victim >= PT_KNIGHT && victim <= PT_QUEEN &&
            see(b, r) > 0) {
            danger |= ROOT_HANG;
            break;
        }
    }
    for (i = 0; i < nr && !(danger & ROOT_MATE1); i++) {
        Move r = replies[i];
        Undo u;
        make_move(b, r, &u);
        if (in_check(b)) {
            int evasions = gen_legal(b, g_pool);
            *clobbered = 1;
            unmake_move(b, r, &u);
            if (!evasions) {
                danger |= ROOT_MATE1;
                break;
            }
            /* g_pool may have overwritten both the root and reply lists. */
            nr = gen_legal(b, replies);
        } else {
            unmake_move(b, r, &u);
        }
    }
    unmake_move(b, root, &ru);
    return danger;
}
#endif

static int opening_book_move(Board *b, Move *out) {
    uint8_t k0 = (uint8_t)b->hash;
    uint8_t k1 = (uint8_t)(b->hash >> 8);
    uint8_t k2 = (uint8_t)(b->hash >> 16);
    int bi;
    if (!g_book_enabled) return 0;
    for (bi = 0; bi < BOOK_ENTRIES; bi++) {
        Move *legal;
        int n, i;
        if (g_book[bi].key[0] != k0 || g_book[bi].key[1] != k1 ||
            g_book[bi].key[2] != k2) continue;
        legal = g_pool;
        n = gen_legal(b, legal);
        for (i = 0; i < n; i++) {
            Move m = legal[i];
            if (m.from == g_book[bi].from && m.to == g_book[bi].to && !m.promo) {
#if CREF_ROOT_SAFETY
                { int clobbered = 0;
                  /* The offline Stockfish-d18 gate already distinguishes sound
                   * exchanges/sacrifices from blunders. Runtime revalidation
                   * enforces legality and the non-negotiable mate-in-one rule;
                   * applying the coarse hang flag here would reject sound BxN
                   * opening exchanges merely because another piece is attacked. */
                  if (!(root_move_danger(b, m, n, &clobbered) & ROOT_MATE1)) {
                    *out = m;
                    return 1;
                  }
                }
                return 0;
#else
                *out = m; /* legality checked here; safety was verified offline */
                return 1;
#endif
            }
        }
    }
    return 0;
}

/* Pick one cheap static fallback, then screen that move.  Safe positions pay
 * for one tactical probe, not one probe per legal move.  Only when the static
 * candidate actually fails do we walk alternatives until a safe defense is
 * found; this keeps the common-case floor well below a C64 second. */
#if CREF_ROOT_SAFETY
static Move root_safety_fallback(Board *b, int *have_safe, Move *no_mate,
                                 int *have_no_mate) {
    Move any = {0, 0, 0, 0};
    int any_score = -SEARCH_INF;
    int n = gen_legal(b, g_pool), i;
    int root_white = b->wtm;
    *have_safe = *have_no_mate = 0;
    for (i = 0; i < n; i++) {
        Move m = g_pool[i];
        Undo u;
        int score;
        make_move(b, m, &u);
        score = eval_material_pst(b);
        if (!root_white) score = -score;
        unmake_move(b, m, &u);
        if (score > any_score) { any_score = score; any = m; }
    }
    if (n) {
        int clobbered = 0;
        int danger = root_move_danger(b, any, n, &clobbered);
        if (clobbered) n = gen_legal(b, g_pool);
        if (!(danger & ROOT_MATE1)) {
            *no_mate = any;
            *have_no_mate = 1;
        }
        if (!danger) {
            *have_safe = 1;
            return any;
        }
        for (i = 0; i < n; i++) {
            Move m = g_pool[i];
            if (same_move(m, any)) continue;
            clobbered = 0;
            danger = root_move_danger(b, m, n, &clobbered);
            if (clobbered) n = gen_legal(b, g_pool);
            if (!(danger & ROOT_MATE1) && !*have_no_mate) {
                *no_mate = m;
                *have_no_mate = 1;
            }
            if (!danger) {
                *have_safe = 1;
                return m;
            }
        }
    }
    return *have_no_mate ? *no_mate : any;
}
#endif

/* MVV-LVA piece values (king as attacker = cheapest pinner avoidance). */
#if defined(__clang__) && defined(CREF_NOVA_BANKED_CODE)
static const int MVV[7] __attribute__((section(".nova_low2.rodata"))) =
#else
static const int MVV[7] =
#endif
    {0, 100, 320, 330, 500, 900, 20000};

#if defined(CREF_SEARCH_SELECTIVE)
static int sel_width(int depth) {
    int d = depth; if (d < 0) d = 0; if (d > CREF_SEL_WIDTH_N - 1) d = CREF_SEL_WIDTH_N - 1;
#if CREF_STATIC_SEARCH
    { static const uint8_t w[CREF_SEL_WIDTH_N] = {255, 4, 4, 5, 5, 6, 6, 8}; return w[d]; }
#else
    return g_sc.sel_width[d];
#endif
}
#endif

static int eval_stm(const Board *b) {
    int e = eval_full(b);
    return b->wtm ? e : -e;
}

/* side `white` has a knight/bishop/rook/queen (null-move zugzwang guard). */
#if defined(__clang__) && defined(CREF_NOVA_BANKED_CODE)
#pragma clang section text=".nova_low2.text"
#endif
static int has_nonpawn(const Board *b, int white) {
    uint8_t cf = white ? WHITE_FLAG : 0;
    int i;
    for (i = 0; i < 128; i++) {
        uint8_t p;
        int t;
        if (i & 0x88) continue;
        p = b->sq[i];
        if (!p || (p & WHITE_FLAG) != cf) continue;
        t = PT(p);
        if (t >= PT_KNIGHT && t <= PT_QUEEN) return 1;
    }
    return 0;
}
#if defined(__clang__) && defined(CREF_NOVA_BANKED_CODE)
#pragma clang section text=""
#endif

static int is_repetition(hash_t h) {
    int i;
    for (i = 0; i < rep_top; i++)
        if (rep[i] == h) return 1;
    return 0;
}

static int mvv_lva(const Board *b, Move m) {
    int victim = PT(b->sq[m.to]);
    int attacker, s;
    if (m.flags & MF_EP) victim = PT_PAWN;
    attacker = PT(b->sq[m.from]);
    s = MVV[victim] * 16 - MVV[attacker];
    if (m.flags & MF_PROMO) s += MVV[m.promo];
    return s;
}

static int is_killer(int ply, Move m) {
    return (g_killer[ply][0].from == m.from && g_killer[ply][0].to == m.to) ? 1 :
           (g_killer[ply][1].from == m.from && g_killer[ply][1].to == m.to) ? 2 : 0;
}

/* Compute ordering scores (no sort) into score[0..n).
 * 16-bit-safe scores (cc65 int): TT 30000 > captures 10000+MVV-LVA > killers
 * 9000/8900 > history quiets 0..8000. */
static void score_moves(const Board *b, Move *list, int *score, int n, Move tt_move,
                        int ply, int see_ord) {
    int have_tt = (tt_move.from != tt_move.to);
    int stm = b->wtm ? 1 : 0;
    int i;
    for (i = 0; i < n; i++) {
        Move m;
        m = list[i];               /* cc65 rejects struct copy-init */
        if (have_tt && m.from == tt_move.from && m.to == tt_move.to &&
            m.promo == tt_move.promo) {
            score[i] = 30000;
        } else if (m.flags & (MF_CAPTURE | MF_EP | MF_PROMO)) {
            score[i] = 10000 + mvv_lva(b, m);
            /* SEE-demote losing captures below all quiets/killers so they are
             * searched last. Only captures that COULD lose need the costly see()
             * call: capturing a piece of value >= the attacker's is always SEE>=0.
             * Promotions add material -> treated as winning (never demoted). */
            if (see_ord && !(m.flags & MF_PROMO)) {
                int victim = (m.flags & MF_EP) ? PT_PAWN : PT(b->sq[m.to]);
                int attacker = PT(b->sq[m.from]);
                if (MVV[attacker] > MVV[victim]) {
                    int sv = see(b, m);
                    if (sv < 0) score[i] = sv;   /* < 0 -> below quiets (0..9000) */
                }
            }
        } else {
            int s = 0, k;
            /* Killers are only ever STORED for negamax plies (ply < MAX_PLY,
             * guarded at the cutoff). Quiescence can reach plies >= MAX_PLY where
             * g_killer would be out of bounds -- but those slots are always empty,
             * so skipping the lookup there is behavior-identical and lets MAX_PLY
             * size g_killer/g_ml to the negamax depth only (RAM diet on 6502). */
            if (SC_KILLERS && ply < MAX_PLY && (k = is_killer(ply, m))) {
                s = (k == 1) ? 9000 : 8900;
            } else if (SC_HISTORY) {
                s = g_history[stm][idx64_from_0x88(m.from)][idx64_from_0x88(m.to)];
                if (s > 8000) s = 8000;
            }
            score[i] = s;
        }
    }
}

/* One selection pass: swap the highest-scored move in [i,n) (first on ties) to
 * position i, keeping list[] and score[] in lockstep. Calling this for i=0..n-1
 * == a full selection sort; calling it on demand inside the move loop is LAZY
 * selection -- a node that beta-cuts after k moves pays O(n*k), not O(n^2). */
static void pick_best(Move *list, int *score, int n, int i) {
    int best = i, bestval = score[i], j;
    for (j = i + 1; j < n; j++)
        if (score[j] > bestval) { bestval = score[j]; best = j; }
    if (best != i) {
        Move tm;
        score[best] = score[i]; score[i] = bestval;
        tm = list[i]; list[i] = list[best]; list[best] = tm;
    }
}

/* Eager score + full sort (used by quiescence, where n is small). */
static void order_moves(const Board *b, Move *list, int n, Move tt_move, int ply,
                        int see_ord) {
    int i;
    score_moves(b, list, g_score, n, tt_move, ply, see_ord);
    for (i = 0; i < n; i++) pick_best(list, g_score, n, i);
}

static int quiesce(Board *b, int alpha, int beta, int ply, int qd) {
    int check;
    int best = -SEARCH_INF;
    Move *list;                   /* allocated from the shared pool below */
    int n, fn, i, pool_base;
    Move none = {0, 0, 0, 0};

    if (account_node(1)) return 0;
    if (b->halfmove >= 100) return 0;          /* 50-move draw reachable via quiescence */
#if CREF_EGTB
    if (b->acc_phase <= 4) {                    /* exact TB value for covered 3-man */
        int eg_sc;
        if (egtb_probe(b, ply, &eg_sc)) return eg_sc;
    }
#endif
    check = in_check(b);
    if (!check) {
        /* Lazy stand-pat with margin, mirroring the 6502 EvaluateLazy: the full
         * positional terms are paid for only when the cheap material+PST score is
         * within LAZY_EVAL_MARGIN of the window. Without this the native search
         * over-credits full-eval-only terms vs the real engine (see the d3
         * native +192 / 6502 ~0 transfer gap). */
        int lazy_w = eval_material_pst(b);
        int lazy = b->wtm ? lazy_w : -lazy_w;
        int stand;
        if (lazy >= beta + SC_LAZY_MARGIN) stand = lazy;
        else if (lazy <= alpha - SC_LAZY_MARGIN) stand = lazy;
        else stand = eval_stm(b);
        if (stand >= beta) return stand;
        if (stand > alpha) alpha = stand;
        best = stand;
    }
    /* Pool full -> treat as a leaf (cannot generate safely). Vanishingly rare. */
    if (!POOL_ROOM) return check ? eval_stm(b) : best;
    list = g_pool + g_pool_top;
    /* In check: all evasions (gen_legal). Else: ONLY legal captures, generated
     * directly -- gen_legal_captures never builds the quiet moves quiescence
     * would discard (89-97% of gen_legal's output). Same kept set, bit-exact. */
    if (check) {
        n = gen_legal(b, list);
        if (n == 0) return -MATE_SCORE + ply;        /* checkmate (pool not reserved) */
        fn = n;
    } else {
        fn = gen_legal_captures(b, list);
    }
    /* Quiescence depth cap (matches the 6502 limiter): stop expanding captures
     * past MAX_QUIESCE_DEPTH plies, return the stand-pat (a static eval when in
     * check, since no stand-pat was taken). */
    if (qd >= MAX_QUIESCE_DEPTH)
        return check ? eval_stm(b) : best;

    order_moves(b, list, fn, none, ply, 0);   /* quiescence: no SEE ordering (qsearch
                                                * already see-prunes; demote-below-quiets
                                                * is moot when there are no quiets) */

    pool_base = g_pool_top;
    g_pool_top += fn;                          /* reserve only the kept moves */
    if (g_pool_top > g_pool_hw) g_pool_hw = g_pool_top;

    for (i = 0; i < fn; i++) {
        Undo u;
        int score;
        /* Delta pruning: out of check, skip a capture whose best-case material
         * gain (victim value + safety margin) still cannot lift the stand-pat to
         * alpha -- it is futile. Promotions are never pruned (huge swing). This
         * is what reins in the qsearch explosion (qnodes were ~81% of effort). */
        if (SC_DELTA && !check && !(list[i].flags & MF_PROMO)) {
            int victim = (list[i].flags & MF_EP) ? PT_PAWN : PT(b->sq[list[i].to]);
            if (best + MVV[victim] + SC_DELTA_MARGIN <= alpha)
                continue;
        }
        /* SEE pruning: out of check, skip a capture that loses material outright
         * (the recapture sequence nets negative). More precise than delta's
         * victim+margin heuristic -- kills losing captures delta keeps. Only
         * captures that COULD lose need the see() call: capturing a piece of value
         * >= the attacker's is always SEE >= 0, so it can never be pruned. The
         * MVV[attacker] > MVV[victim] guard skips see() for those -- behavior-
         * identical (never skips a prune) and cuts see() calls (see ~12% of cyc). */
        if (SC_SEE && !check && !(list[i].flags & MF_PROMO)) {
            int sv = (list[i].flags & MF_EP) ? PT_PAWN : PT(b->sq[list[i].to]);
            int sa = PT(b->sq[list[i].from]);
            if (MVV[sa] > MVV[sv] && see(b, list[i]) < 0)
                continue;
        }
        make_move(b, list[i], &u);
        score = -quiesce(b, -beta, -alpha, ply + 1, qd + 1);
        unmake_move(b, list[i], &u);
        if (g_stop) break;
        if (score > best) best = score;
        if (score > alpha) alpha = score;
        if (alpha >= beta) break;              /* fail-high (== old score>=beta return) */
    }
    g_pool_top = pool_base;
    return best;
}

static int negamax(Board *b, int depth, int alpha, int beta, int ply) {
#if !CREF_NO_TT
    int alpha_orig = alpha;
    unsigned tt_idx = (unsigned)(b->hash & TT_MASK);
#if CREF_TT_XRAM
    TTEntry te;                 /* this node's entry: copied in below, flushed at store */
    TTEntry *e = &te;
    tt_xram_load(tt_idx, e);
#else
    TTEntry *e = &tt[tt_idx];
#endif
#endif
    Move tt_move = {0, 0, 0, 0};
    Move *list;                  /* allocated from the shared pool below */
#if CREF_LAZY_SELECT
    int *scores;                 /* parallel slice of g_score_pool (lazy order) */
#endif
    int n, i, pool_base;
#if defined(CREF_SEARCH_SELECTIVE)
    int quiet_searched = 0;
#endif
    int best_val;
#if !CREF_NO_TT
    Move best_move;
    int sv;
#endif

    if (account_node(0)) return 0;

    if (ply > 0 && (is_repetition(b->hash) || b->halfmove >= 100))
        return 0;

#if CREF_EGTB
    /* Endgame tablebase: exact value for covered 3-man positions. acc_phase<=4 is the
     * cheap gate (covered combos: Q=4,R=2,P=0); the root (ply 0) is searched normally
     * so it returns a move -- its children's TB scores guide the choice. */
    if (ply > 0 && b->acc_phase <= 4) {
        int eg_sc;
        if (egtb_probe(b, ply, &eg_sc)) return eg_sc;
    }
#endif

#if !CREF_NO_TT
    if (tt_matches(e, b->hash)) {
        tt_move = tt_best(e);
        if (tt_depth(e) >= depth) {
            /* mate scores are stored relative to the storing node's ply;
             * re-anchor to this node's ply before using them. */
            int tv = e->value;
            if (tv > MATE_THRESHOLD) tv -= ply;
            else if (tv < -MATE_THRESHOLD) tv += ply;
            g_info.tt_hits++;
            if (tt_flag(e) == TT_EXACT) return tv;
            if (tt_flag(e) == TT_LOWER && tv >= beta) return tv;   /* fail-high bound */
            if (tt_flag(e) == TT_UPPER && tv <= alpha) return tv;  /* fail-low bound */
        }
    }
#endif

    /* check extension: a node in check searches one ply deeper (don't let a
     * forcing line fall into quiescence early). */
    if (SC_CHECK_EXT && ply > 0 && ply < MAX_PLY - 4 && in_check(b)) depth++;

    if (depth <= 0) {
        /* Quiescence never reads b->hash (no TT probe, no repetition check), so
         * make_move can skip the zobrist update for the whole quiescence subtree.
         * The board is net-restored on return, leaving b->hash == this node's
         * hash. Save/restore the flag so nested calls stay correct. */
        int qv, saved = g_make_hash;
        g_make_hash = 0;
        qv = quiesce(b, alpha, beta, ply, 0);
        g_make_hash = saved;
        return qv;
    }

    /* null-move pruning: if passing the turn still fails high, prune. Skip at the
     * root, in check, near mate, and in likely-zugzwang (no non-pawn material). */
    if (SC_NULLMOVE && ply > 0 && depth >= 3 && beta < MATE_THRESHOLD &&
        !in_check(b) && has_nonpawn(b, b->wtm)) {
        Undo nu;
        int R = SC_NULL_R, nd, nscore;
        make_null(b, &nu);
        nd = depth - 1 - R; if (nd < 0) nd = 0;
        nscore = -negamax(b, nd, -beta, -beta + 1, ply + 1);
        unmake_null(b, &nu);
        if (g_stop) return 0;
        if (nscore >= beta) return beta;
    }

    /* Pool full -> static-eval leaf rather than overflow. Vanishingly rare. */
    if (!POOL_ROOM) return eval_stm(b);
    list = g_pool + g_pool_top;
    n = gen_legal(b, list);
    if (n == 0) return in_check(b) ? -MATE_SCORE + ply : 0;   /* nothing reserved */
#if CREF_LAZY_SELECT
    scores = g_score_pool + g_pool_top;        /* parallel slice, same base as list */
    score_moves(b, list, scores, n, tt_move, ply, SC_SEE_ORDER);   /* score only; sort lazily below */
#else
    /* Eager: sort the whole list in place now (uses the transient g_score scratch).
     * Bit-exact with lazy selection -- same first-on-ties selection order -- it just
     * does all the picks up front instead of on demand, trading a little speed for
     * the ~POOL_SIZE*2 bytes the parallel score pool would cost. */
    order_moves(b, list, n, tt_move, ply, SC_SEE_ORDER);
#endif

    best_val = -SEARCH_INF;
#if !CREF_NO_TT
    best_move = list[0];
#endif
    pool_base = g_pool_top;
    g_pool_top += n;                   /* reserve this node's list for its loop */
    if (g_pool_top > g_pool_hw) g_pool_hw = g_pool_top;
    rep[rep_top++] = b->hash;          /* current node is an ancestor for children */
    for (i = 0; i < n; i++) {
        Undo u;
        int val, nd, gives_check, is_quiet;
#if defined(CREF_SEARCH_SELECTIVE)
        int is_killer_move;
#endif
        /* Lazy selection: bring the next-best move to position i on demand. A
         * node that beta-cuts early never sorts the moves it won't search.
         * (Eager profiles already fully sorted list[] above -- skip per-move pick.) */
#if CREF_LAZY_SELECT
        pick_best(list, scores, n, i);
#endif
#if !CREF_NO_TT
        if (i == 0) best_move = list[0];   /* match eager sort's default best */
#endif
        make_move(b, list[i], &u);
        gives_check = in_check(b);
        is_quiet = !(list[i].flags & (MF_CAPTURE | MF_EP | MF_PROMO));
#if defined(CREF_SEARCH_SELECTIVE)
        is_killer_move = SC_KILLERS && ply < MAX_PLY && is_killer(ply, list[i]);
        /* Plausibility forward-pruning: past the per-depth quiet-move cap, search only
         * forcing moves (captures/promos are already excluded by is_quiet; checks are
         * kept via !gives_check) plus killer moves. Other quiet moves ranked beyond
         * the cap are hard-pruned -- the narrow-and-deep trade for a 1 MHz machine.
         * Never at the root (ply 0); never before at least one move has been searched
         * (the best_val guard => >=1 move always searched => a move is always returned);
         * never in shallow nodes when sel_min_depth requests that. */
        if (ply > 0 && depth > SC_SEL_MIN_DEPTH && is_quiet && !gives_check &&
            !is_killer_move) {
            if (quiet_searched >= sel_width(depth) && best_val > -SEARCH_INF) {
                unmake_move(b, list[i], &u);
                continue;
            }
            quiet_searched++;
        }
#endif
        nd = depth - 1;
        if (SC_LMR && depth >= 3 && i >= 3 && is_quiet && !gives_check &&
            best_val > -SEARCH_INF) {
            val = -negamax(b, nd - 1, -alpha - 1, -alpha, ply + 1);   /* reduced null-window */
            if (val > alpha)
                val = -negamax(b, nd, -beta, -alpha, ply + 1);        /* fail-high -> full re-search */
        } else if (SC_PVS && i > 0 && best_val > -SEARCH_INF) {
            val = -negamax(b, nd, -alpha - 1, -alpha, ply + 1);       /* null window */
            if (val > alpha && val < beta)
                val = -negamax(b, nd, -beta, -alpha, ply + 1);        /* re-search full */
        } else {
            val = -negamax(b, nd, -beta, -alpha, ply + 1);
        }
        unmake_move(b, list[i], &u);
        if (g_stop) break;
        if (val > best_val) {
            best_val = val;
#if !CREF_NO_TT
            best_move = list[i];
#endif
        }
        if (val > alpha) alpha = val;
        if (alpha >= beta) {
            /* beta cutoff on a quiet move -> reward it for ordering future nodes */
            if (!(list[i].flags & (MF_CAPTURE | MF_EP | MF_PROMO))) {
                if (SC_KILLERS && ply < MAX_PLY &&
                    !(g_killer[ply][0].from == list[i].from && g_killer[ply][0].to == list[i].to)) {
                    g_killer[ply][1] = g_killer[ply][0];
                    g_killer[ply][0] = list[i];
                }
                if (SC_HISTORY) {
                    int st = b->wtm ? 1 : 0;   /* b is unmade: wtm == the mover */
                    int f64 = idx64_from_0x88(list[i].from), t64 = idx64_from_0x88(list[i].to);
                    int hv = g_history[st][f64][t64] + depth * depth;
                    if (hv > 16000) hv = 16000;
                    g_history[st][f64][t64] = (short)hv;
                }
            }
            break;
        }
    }
    rep_top--;
    g_pool_top = pool_base;            /* free this node's move list */

#if !CREF_NO_TT
    sv = best_val;            /* store mate scores relative to THIS node's ply */
    if (sv > MATE_THRESHOLD) sv += ply;
    else if (sv < -MATE_THRESHOLD) sv -= ply;
    tt_write(e, b->hash, best_move, sv, depth,
             (best_val <= alpha_orig) ? TT_UPPER :
             (best_val >= beta)       ? TT_LOWER : TT_EXACT);
#if CREF_TT_XRAM
    tt_xram_store(tt_idx, e);   /* flush this node's entry back to XRAM */
#endif
#endif
    return best_val;
}

Move search_bestmove(const Board *b, int depth,
                     const hash_t *hist, int hist_len, SearchInfo *out) {
    Board work;
    Move best = {0, 0, 0, 0};
    int best_score = 0;
    int d;
#if CREF_ROOT_SAFETY
    Move safe_fallback, no_mate;
    int have_safe, have_no_mate;
#endif

    memset(&g_info, 0, sizeof(g_info));
    g_info.depth = 0;   /* last COMPLETED iteration depth (set in the ID loop below);
                         * under a node budget the requested depth is 64 but only a few
                         * plies finish -- the harness needs the depth actually reached. */

    work = *b;
    eval_acc_init(&work);   /* seed incremental material+PST under the live g_w */
    g_pool_top = 0;
    if (opening_book_move(&work, &best)) {
        g_info.best = best;
        g_info.book_hit = 1;
        if (out) *out = g_info;
        return best;
    }

#if CREF_NO_TT
    /* no table on the stock C64 profile */
#elif CREF_TT_XRAM
    tt_xram_clear();
#else
    memset(tt, 0, sizeof(tt));
#endif

    rep_base = 0;
    if (hist && hist_len > 0) {
        if (hist_len > MAX_PATH) hist_len = MAX_PATH;
        memcpy(rep, hist, hist_len * sizeof(hash_t));
        rep_base = hist_len;
    }

    g_stop = 0;
    g_effort_nodes = 0;
    g_limits_active = CREF_MIN_COMPLETE_DEPTH == 0;
    g_poll_left = 1;         /* sample the deadline at the first visited node */
    g_pool_top = 0; g_pool_hw = 0;
    if (SC_KILLERS) memset(g_killer, 0, sizeof(g_killer));
    if (SC_HISTORY) memset(g_history, 0, sizeof(g_history));

#if CREF_ROOT_SAFETY
    safe_fallback = root_safety_fallback(&work, &have_safe, &no_mate, &have_no_mate);
    best = safe_fallback;
#else
    { int nn = gen_legal(&work, g_pool); if (nn) best = g_pool[0]; }
#endif

    /* iterative deepening for better ordering via the TT */
    for (d = 1; d <= depth; d++) {
        int alpha = -SEARCH_INF, beta = SEARCH_INF;
        Move *list = g_pool;          /* root list at the pool base */
        int n, i;
        Move prev;
        int local_best;
        Move local_move;
        g_limits_active = d > CREF_MIN_COMPLETE_DEPTH;
        rep_top = rep_base;
        g_pool_top = 0;
        n = gen_legal(&work, list);
        if (n == 0) break;
        prev = best;
        order_moves(&work, list, n, prev, 0, SC_SEE_ORDER);
        g_pool_top = n;               /* reserve the root list for the root loop */
        if (g_pool_top > g_pool_hw) g_pool_hw = g_pool_top;
        local_best = -SEARCH_INF;
        local_move = list[0];
        /* root position is already in rep[] (passed via hist); children check
         * against it directly -- do not re-push here. */
        for (i = 0; i < n; i++) {
            Undo u;
            int val;
            make_move(&work, list[i], &u);
            val = -negamax(&work, d - 1, -beta, -alpha, 1);
            unmake_move(&work, list[i], &u);
            if (g_stop) break;
            if (val > local_best) { local_best = val; local_move = list[i]; }
            if (val > alpha) alpha = val;
        }
        if (g_stop) break;          /* budget hit mid-iteration -> discard it */
        best = local_move;
        best_score = local_best;
        g_info.depth = d;           /* this iteration completed in full */
        if (best_score > MATE_THRESHOLD || best_score < -MATE_THRESHOLD) break;
    }

    /* A deeper selective result may still miss an immediate quiet mating reply,
     * and a deliberately narrow level must never turn that into a user-visible
     * blunder.  Revalidate only the chosen move, then fall back to the best move
     * from the independent safety scan when a safe alternative existed. */
#if CREF_ROOT_SAFETY
    if (best.from != best.to && !same_move(best, safe_fallback)) {
        int rn = gen_legal(&work, g_pool), clobbered = 0;
        int danger = root_move_danger(&work, best, rn, &clobbered);
        if ((danger & ROOT_MATE1) && have_no_mate)
            best = have_safe ? safe_fallback : no_mate;
        else if ((danger & ROOT_HANG) && have_safe)
            best = safe_fallback;
    }
#endif

    g_info.score = best_score;
    g_info.best = best;
    g_info.pool_hw = g_pool_hw;
    if (out) *out = g_info;
    return best;
}
