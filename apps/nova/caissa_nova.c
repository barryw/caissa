/* caissa_nova.c -- Caissa engine adapter for NovaChess.
 *
 * NovaChess is ca65 assembly while the shared engine is llvm-mos C. The UI calls
 * fixed no-argument jump-table entries and exchanges state through the exported
 * globals below. This keeps chess rules/search in src/ and preserves NovaChess's
 * established Board88/legal-list ABI during the engine replacement.
 */
#include "caissa_nova.h"
#include "board.h"
#include "movegen.h"
#include "eval.h"
#if !defined(CREF_NOVA_RULES_ONLY)
#include "search.h"
#endif

#if defined(__mos__)
#define NOVA_ABI(name) __attribute__((section(".nova_abi_data." name), used))
#else
#define NOVA_ABI(name)
#endif

#if defined(__clang__) && defined(CREF_NOVA_BANKED_CODE)
#pragma clang section text=".bank1.text" rodata=".bank1.rodata"
#endif

#define START_FEN "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
#define LEGACY_EMPTY 0x30
#define LEGACY_KNIGHT_PROMO 0x80

/* Keep every UI-visible byte in one explicitly ordered section. Full and rules-only
 * images therefore publish exactly the same addresses even though their internals
 * have very different code/BSS footprints. */
NOVA_ABI("00_effort") volatile uint16_t effort_seconds;
NOVA_ABI("01_elapsed") volatile uint16_t nova_search_elapsed_frames;
NOVA_ABI("02_result") volatile uint8_t nova_result;
NOVA_ABI("03_command") volatile uint8_t nova_command;
NOVA_ABI("04_difficulty") volatile uint8_t difficulty;
NOVA_ABI("05_player") volatile uint8_t currentplayer;
NOVA_ABI("06_board") volatile uint8_t Board88[128];
NOVA_ABI("07_best_from") volatile uint8_t BestMoveFrom;
NOVA_ABI("08_best_to") volatile uint8_t BestMoveTo;
NOVA_ABI("09_move_count") volatile uint8_t MoveCount;
NOVA_ABI("10_moves_from") volatile uint8_t MoveListFrom[256];
NOVA_ABI("11_moves_to") volatile uint8_t MoveListTo[256];
NOVA_ABI("12_move_from") volatile uint8_t nova_move_from;
NOVA_ABI("13_move_to") volatile uint8_t nova_move_to;
NOVA_ABI("14_tt_base") volatile uint8_t nova_tt_base[3];
NOVA_ABI("15_tt_ready") volatile uint8_t nova_tt_ready;

static Board game_board;
#if defined(CREF_NOVA_RULES_ONLY)
static hash_t game_hist[CREF_MAX_PATH];
#else
/* Search copies the played-position prefix before it appends any path hashes,
 * so the full adapter can keep game history in that same idle-time storage. */
#define game_hist (search_scratch_history())
#endif
static int game_hist_len;
#if defined(CREF_NOVA_RULES_ONLY)
static Move legal_cache[CREF_MAX_MOVES];
#else
/* Dispatch is synchronous: the UI asks for legal moves only while search is
 * idle, so the full engine can borrow its existing Move pool instead of
 * carrying a second 1 KiB cache in Nova low RAM. */
#define legal_cache (search_scratch_moves())
#endif

#if defined(__mos__)
extern unsigned char __data_load_start[], __data_start[], __data_size[];
extern unsigned char __bss_start[], __bss_size[];
extern unsigned char __zp_data_load_start[], __zp_data_start[], __zp_data_size[];
extern unsigned char __zp_bss_start[], __zp_bss_size[];

static void copy_bytes(unsigned char *dst, const unsigned char *src, unsigned n) {
    while (n--) *dst++ = *src++;
}

static void clear_bytes(unsigned char *dst, unsigned n) {
    while (n--) *dst++ = 0;
}

static void nova_crt_init(void) {
    copy_bytes(__zp_data_start, __zp_data_load_start, (unsigned)__zp_data_size);
    clear_bytes(__zp_bss_start, (unsigned)__zp_bss_size);
    copy_bytes(__data_start, __data_load_start, (unsigned)__data_size);
    clear_bytes(__bss_start, (unsigned)__bss_size);
}
#else
static void nova_crt_init(void) { }
#endif

static uint8_t legacy_piece(uint8_t p) {
    return p ? (uint8_t)((p & WHITE_FLAG) | LEGACY_EMPTY | PT(p)) : LEGACY_EMPTY;
}

static uint8_t legacy_to(Move m) {
    return (uint8_t)(m.to | (m.promo == PT_KNIGHT ? LEGACY_KNIGHT_PROMO : 0));
}

static void sync_public_board(void) {
    int i;
    for (i = 0; i < 128; i++) Board88[i] = legacy_piece(game_board.sq[i]);
    currentplayer = (uint8_t)game_board.wtm;
}

static void begin_game(void) {
    board_from_fen(&game_board, START_FEN);
    eval_acc_init(&game_board);
    game_hist_len = 1;
    game_hist[0] = game_board.hash;
    BestMoveFrom = BestMoveTo = 0xFF;
    MoveCount = 0;
    sync_public_board();
}

static int insufficient_material(void) {
    int idx, knights = 0, bishops = 0, bishop_colors = 0;
    for (idx = 0; idx < 128; idx++) {
        int p = game_board.sq[idx];
        if (OFFBOARD(idx) || p == 0) continue;
        switch (PT(p)) {
            case PT_PAWN: case PT_ROOK: case PT_QUEEN: return 0;
            case PT_KNIGHT: knights++; break;
            case PT_BISHOP:
                bishops++;
                bishop_colors |= 1 << (((idx & 7) + (idx >> 4)) & 1);
                break;
            default: break;
        }
    }
    if (knights + bishops <= 1) return 1;
    return knights == 0 && bishop_colors != 3;
}

#if defined(__clang__) && defined(CREF_NOVA_BANKED_CODE)
#pragma clang section text=".nova_low2.text"
#endif
static uint8_t game_state(void) {
    int i, reps = 0;
    if (gen_legal(&game_board, legal_cache) == 0)
        return (uint8_t)(in_check(&game_board) ? 2 : 3);
    if (game_board.halfmove >= 100) return 4;
    for (i = 0; i < game_hist_len; i++)
        if (game_hist[i] == game_board.hash) reps++;
    if (reps >= 3) return 5;
    if (insufficient_material()) return 6;
    return (uint8_t)(in_check(&game_board) ? 1 : 0);
}
#if defined(__clang__) && defined(CREF_NOVA_BANKED_CODE)
#pragma clang section text=".bank1.text"
#endif

static void generate_legal(void) {
    int i, n = gen_legal(&game_board, legal_cache);
    MoveCount = (uint8_t)n;
    for (i = 0; i < n; i++) {
        MoveListFrom[i] = legal_cache[i].from;
        MoveListTo[i] = legacy_to(legal_cache[i]);
    }
}

static uint8_t commit_public_move(void) {
    Undo u;
    int i, n = gen_legal(&game_board, legal_cache);
    uint8_t to = nova_move_to & 0x7F;
    uint8_t promo = (nova_move_to & LEGACY_KNIGHT_PROMO) ? PT_KNIGHT : PT_QUEEN;
    for (i = 0; i < n; i++) {
        Move m = legal_cache[i];
        if (m.from != nova_move_from || m.to != to) continue;
        if (m.promo && m.promo != promo) continue;
        make_move(&game_board, m, &u);
        if (game_hist_len < CREF_MAX_PATH)
            game_hist[game_hist_len++] = game_board.hash;
        sync_public_board();
        return game_state();
    }
    return 0xFF;
}

#if !defined(CREF_NOVA_RULES_ONLY)
#if defined(__mos__)
#define NOVA_VGC_FRAME (*(volatile uint8_t *)0xA008)
static uint8_t search_last_frame;

static void nova_update_search_elapsed(void) {
    uint8_t now = NOVA_VGC_FRAME;
    nova_search_elapsed_frames += (uint8_t)(now - search_last_frame);
    search_last_frame = now;
}

#if defined(__clang__) && defined(CREF_NOVA_BANKED_CODE)
#pragma clang section text=".nova_low2.text"
#endif
static int nova_search_expired(void) {
    nova_update_search_elapsed();
    return nova_search_elapsed_frames >= (uint16_t)(effort_seconds * 60u);
}
#if defined(__clang__) && defined(CREF_NOVA_BANKED_CODE)
#pragma clang section text=".bank1.text"
#endif

static void nova_start_search_clock(void) {
    nova_search_elapsed_frames = 0;
    search_last_frame = NOVA_VGC_FRAME;
    search_set_budget(0);
    search_set_stop_callback(nova_search_expired, 8);
}
#endif

static void find_bestmove(void) {
    SearchInfo info;
    Move m;
#if defined(__mos__)
    uint8_t level = difficulty < SEARCH_LEVEL_COUNT ? difficulty : SEARCH_LEVEL_EXPERT;
    if (!effort_seconds) effort_seconds = (uint16_t)search_level_seconds(level);
    nova_start_search_clock();
    m = search_bestmove(&game_board, CREF_MAX_PLY - 1,
                        game_hist, game_hist_len, &info);
    nova_update_search_elapsed();
    search_clear_limits();
#else
    /* Host ABI tests have no Nova frame register; retain quick deterministic
     * fixed depths there while the real target exercises deadline search. */
    static const uint8_t depths[4] = {2, 4, 6, 6};
    uint8_t level = difficulty < 4 ? difficulty : 3;
    effort_seconds = (uint16_t)search_level_seconds(level);
    nova_search_elapsed_frames = 0;
    m = search_bestmove(&game_board, depths[level], game_hist, game_hist_len, &info);
#endif
    BestMoveFrom = m.from;
    BestMoveTo = legacy_to(m);
}
#else
static void find_bestmove(void) { BestMoveFrom = BestMoveTo = 0xFF; }
#endif

void nova_caissa_boot(void) {
    nova_crt_init();
    eval_reset_weights();
#if !defined(CREF_NOVA_RULES_ONLY)
    search_reset_config();
    effort_seconds = (uint16_t)search_level_seconds(SEARCH_LEVEL_EASY);
    nova_search_elapsed_frames = 0;
#endif
    begin_game();
    nova_result = 0;
}

void nova_caissa_dispatch(void) {
    switch (nova_command) {
        case NOVA_CAISSA_INIT_PIECES: sync_public_board(); nova_result = 0; break;
        case NOVA_CAISSA_GENERATE: generate_legal(); nova_result = 0; break;
        case NOVA_CAISSA_BESTMOVE: find_bestmove(); nova_result = 0; break;
        case NOVA_CAISSA_MAKE:
        case NOVA_CAISSA_COMMIT: nova_result = commit_public_move(); break;
        case NOVA_CAISSA_BEGIN:
        case NOVA_CAISSA_CLEAR_HISTORY: begin_game(); nova_result = 0; break;
        case NOVA_CAISSA_IN_CHECK: nova_result = (uint8_t)in_check(&game_board); break;
        case NOVA_CAISSA_REPETITION:
        case NOVA_CAISSA_STATE: nova_result = game_state(); break;
        case NOVA_CAISSA_UNDO:
        case NOVA_CAISSA_ATTACKED:
        case NOVA_CAISSA_RECORD:
        case NOVA_CAISSA_TT_CLEAR:
        default: nova_result = 0; break;
    }
}

#if defined(__clang__) && defined(CREF_NOVA_BANKED_CODE)
#pragma clang section text="" rodata=""
#endif
