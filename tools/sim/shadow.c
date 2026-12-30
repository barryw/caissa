/* The 6502 core against the model, routine by routine, during the model's own searches.
 *
 *   shadow IMAGE POSITIONS NODES       in searches of the model
 *   shadow IMAGE games COUNT           in random games, played with commit
 *   shadow IMAGE table COUNT           random stores, the whole table compared after each
 *   shadow IMAGE limits FEN...         has_room from every start, fifty_out_of_reach for all clocks
 *   shadow IMAGE perft DEPTH FEN...    the core alone counts the moves
 *
 * IMAGE.bin and IMAGE.sym are the linked core and its symbols. POSITIONS has a line per
 * position: startpos|fen FEN [moves MOVE...]; the position two moves
 * earlier is searched first, uncounted, as in a game. Each search has NODES nodes.
 *
 * The model runs with its functions wrapped. Every call also runs the assembly routine, if
 * the image has it, and compares its answer; the first difference ends the run. At every
 * third node and the root all pseudo-legal moves are tried too, uncounted, and at the root all
 * that puts moves in order.
 *
 * A routine must leave every byte of memory as it was, but for the stack and what the table
 * may_change allows it. Registers and flags that are not its input hold junk, and so do its
 * scratch and patched operands. All of it is done twice, with memory full of 0xAA and then
 * 0x55 before the image is loaded, so that reading what was never set shows.
 *
 * To add a routine: a line in the enum and in routines, lines in may_change for what it
 * writes, and a wrapper that calls run() and compares what it promises.
 *
 * The evaluation follows the game in the core's own memory: it is set up by eval_reset, which is the
 * model's eval_root, kept by make and unmake, and never written here. So does the table: only
 * table_store writes it. After each store the two entries it may write are compared, after each
 * search the whole table. All else is written before each call.
 *
 * Cycles include the JSR and RTS. A call made by another wrapped routine is checked but
 * not counted, since the cycles of the outer one include it. */
#include "moves.h"

static void reset_evaluation(Position *p);
static int16_t evaluate_both(Position *p);

/* The model in one piece, each wrapped function under another name where it is defined and
 * under its own where it is called. */
#define square_attacked   model_square_attacked
#define pos_make          model_pos_make
#define pos_unmake        model_pos_unmake
#define pos_make_null     model_pos_make_null
#define pos_unmake_null   model_pos_unmake_null
#define pos_commit        model_pos_commit
#define pos_is_repetition model_pos_is_repetition
#define eval_root(p)      reset_evaluation(p)
#include "position.c"
#undef square_attacked
#undef pos_make
#undef pos_unmake
#undef pos_make_null
#undef pos_unmake_null
#undef pos_commit
#undef pos_is_repetition

#define in_check      model_in_check
#define move_legal_if model_move_legal_if
#define gen_captures  model_gen_captures
#define gen_quiets    model_gen_quiets
#define exchange_sign     model_exchange_sign
#define move_pseudo_legal model_move_pseudo_legal
#include "moves.c"
#undef in_check
#undef move_legal_if
#undef gen_captures
#undef gen_quiets
#undef exchange_sign
#undef move_pseudo_legal

/* These are static in search.c. The Makefile makes a copy in which their definitions, not the
 * calls, have model_ before their names. */
static bool is_quiet(Move m);
static Move take_best_capture(uint8_t ply);
static bool wins_too_little(uint8_t ply, Move m);
static bool find_best_quiet(uint8_t ply);
static void add_history(const Position *p, Move m, uint8_t depth);
static void halve_history(void);
static void table_store(uint32_t hash, uint8_t ply, uint8_t depth, uint8_t bound, Move move,
                        int16_t score);
static int16_t evaluate(void);
static bool has_room(uint16_t start);
static bool has_piece(void);
static bool fifty_out_of_reach(void);
#ifdef EVAL_CLASSIC
static int16_t evaluate_near(uint8_t depth, int16_t alpha, int16_t beta);
#define eval_keep(p) evaluate_both(p)
#include "search_for_shadow.c"
#undef eval_keep
#else
#define eval(p) evaluate_both(p)
#include "search_for_shadow.c"
#undef eval
#endif
#define main     model_main
#define is_quiet main_is_quiet      /* search.c has another one */
#include "main.c"
#undef main
#undef is_quiet

#ifdef EVAL_CLASSIC
/* The evaluation in the same piece, for its pawn cache; what it calls is not wrapped. */
#undef eval_root
#include "eval_classic.c"
#endif
#include "state.h"

/* ---- calls ---- */

enum { MOVE_LEGAL, IN_CHECK_AFTER, IN_CHECK, ATTACK_SCAN, GEN_CAPTURES, GEN_QUIETS, MAKE,
       UNMAKE, MAKE_NULL, UNMAKE_NULL, COMMIT, IS_REPETITION, EVAL_RESET, EVALUATE_NET,
       MOVE_PSEUDO_LEGAL, IS_QUIET, EXCHANGE_OK, TAKE_BEST_CAPTURE, WINS_TOO_LITTLE,
       FIND_BEST_QUIET, ADD_HISTORY, HALVE_HISTORY, TABLE_FIND, TABLE_READ, TABLE_STORE, EVALUATE,
       HAS_ROOM, HAS_PIECE, FIFTY_OUT_OF_REACH, UPDATE_LATE,
#ifdef EVAL_CLASSIC
       EVALUATE_NEAR,
#endif
       ROUTINES };

/* What evaluates without regard to a bare king; and what make may take, with a king who goes to the other wing in
 * Classic, where all sums are made anew. */
#ifdef EVAL_CLASSIC
#define EVALUATION "evaluate_terms"
enum { MOST_MAKE = 9000 };
#else
#define EVALUATION "evaluate_net"
enum { MOST_MAKE = 2500 };
#endif

static struct {
    const char *name;
    int address;            /* -1 when the image does not have it yet */
    uint32_t limit, most;   /* cycles of a call: allowed, seen */
    uint64_t calls, cycles;
} routines[ROUTINES] = {
    [MOVE_LEGAL] = { .name = "move_legal", .limit = 1000 },
    [IN_CHECK_AFTER] = { .name = "in_check_after", .limit = 1000 },
    [IN_CHECK] = { .name = "in_check", .limit = 2000 },
    [ATTACK_SCAN] = { .name = "attack_scan", .limit = 1000 },
    [GEN_CAPTURES] = { .name = "gen_captures", .limit = 6000 },
    [GEN_QUIETS] = { .name = "gen_quiets", .limit = 10000 },
    [MAKE] = { .name = "make", .limit = MOST_MAKE },
    [UNMAKE] = { .name = "unmake", .limit = 2500 },
    [MAKE_NULL] = { .name = "make_null", .limit = 2500 },
    [UNMAKE_NULL] = { .name = "unmake_null", .limit = 2500 },
    [COMMIT] = { .name = "commit", .limit = 13000 },
    [IS_REPETITION] = { .name = "is_repetition", .limit = 2000 },
    [EVAL_RESET] = { .name = "eval_reset", .limit = 25000 },
    [EVALUATE_NET] = { .name = EVALUATION, .limit = 25000 },
    [MOVE_PSEUDO_LEGAL] = { .name = "move_pseudo_legal", .limit = 500 },
    [IS_QUIET] = { .name = "is_quiet", .limit = 100 },
    [EXCHANGE_OK] = { .name = "exchange_ok", .limit = 5000 },
    [TAKE_BEST_CAPTURE] = { .name = "take_best_capture", .limit = 5000 },
    [WINS_TOO_LITTLE] = { .name = "wins_too_little", .limit = 200 },
    [FIND_BEST_QUIET] = { .name = "find_best_quiet", .limit = 10000 },
    [ADD_HISTORY] = { .name = "add_history", .limit = 8000 },
    [HALVE_HISTORY] = { .name = "halve_history", .limit = 8000 },
    [TABLE_FIND] = { .name = "table_find", .limit = BANKED ? 600 : 200 },
    [TABLE_READ] = { .name = "table_read", .limit = BANKED ? 250 : 200 },
    [TABLE_STORE] = { .name = "table_store", .limit = BANKED ? 1200 : 600 },
    [EVALUATE] = { .name = "evaluate", .limit = 26000 },
    [HAS_ROOM] = { .name = "has_room", .limit = 1000 },
    [HAS_PIECE] = { .name = "has_piece", .limit = 500 },
    [FIFTY_OUT_OF_REACH] = { .name = "fifty_out_of_reach", .limit = 50 },
    [UPDATE_LATE] = { .name = "update_late", .limit = MOST_MAKE },
#ifdef EVAL_CLASSIC
    [EVALUATE_NEAR] = { .name = "evaluate_near", .limit = 26000 },
#endif
};

/* What a routine may leave changed, by symbol + offset. */
enum { STATE, JUNK };               /* junk is overwritten before every call */
/* Sizes. */
enum { TABLE = -3,                  /* the transposition table */
       STORAGE = -1,                /* both halves of the move storage */
       PATCHES = -2 };              /* where evaluate_net finds the units, from a copy of it on */

/* Several routines at once, as bits. */
enum { ONE_MOVE = 1 << MAKE | 1 << COMMIT, UPDATES = ONE_MOVE | 1 << UPDATE_LATE, TAKEN_BACK = 1 << UNMAKE,
       PASSES = 1 << MAKE_NULL | 1 << UNMAKE_NULL,
       BOTH_WAYS = ONE_MOVE | TAKEN_BACK,
#ifdef EVAL_CLASSIC
       EVALUATES = 1 << EVALUATE_NET | 1 << EVALUATE | 1 << EVALUATE_NEAR,
#else
       EVALUATES = 1 << EVALUATE_NET | 1 << EVALUATE,
#endif
       TAKES = 1 << TAKE_BEST_CAPTURE | 1 << FIND_BEST_QUIET };

static const struct { uint32_t routines; const char *name; int offset, size, kind; } may_change[] = {
    { 1 << MOVE_LEGAL, "scratch", 0, 16, JUNK },
    { 1 << MOVE_LEGAL, "legal_jump_w", 1, 1, JUNK },
    { 1 << MOVE_LEGAL, "legal_jump_b", 1, 1, JUNK },
    { 1 << MOVE_LEGAL, "walk_step", 1, 1, JUNK },
    { 1 << MOVE_LEGAL, "step_SEEN_ORTHO", 1, 1, JUNK },
    { 1 << MOVE_LEGAL, "step_SEEN_DIAGONAL", 1, 1, JUNK },
    { 1 << IN_CHECK_AFTER, "scratch", 0, 16, JUNK },
    { 1 << IN_CHECK_AFTER, "check_jump_w", 1, 1, JUNK },
    { 1 << IN_CHECK_AFTER, "check_jump_b", 1, 1, JUNK },
    { 1 << IN_CHECK_AFTER, "walk_step", 1, 1, JUNK },
    { 1 << IN_CHECK_AFTER, "step_SEEN_ORTHO", 1, 1, JUNK },
    { 1 << IN_CHECK_AFTER, "step_SEEN_DIAGONAL", 1, 1, JUNK },
    { 1 << IN_CHECK, "scratch", 0, 16, JUNK },
    { 1 << IN_CHECK, "walk_step", 1, 1, JUNK },
    { 1 << GEN_CAPTURES, "end", 0, 2, STATE },
    { 1 << GEN_CAPTURES, "scratch", 0, 4, JUNK },
    { 1 << GEN_CAPTURES, "put_from", 2, 1, JUNK },
    { 1 << GEN_CAPTURES, "put_to", 2, 1, JUNK },
    { 1 << GEN_CAPTURES, "capture_step", 1, 1, JUNK },
    { 1 << GEN_CAPTURES, "storage_from", 0, STORAGE, STATE },
    { 1 << GEN_QUIETS, "end", 0, 2, STATE },
    { 1 << GEN_QUIETS, "scratch", 0, 5, JUNK },
    { 1 << GEN_QUIETS, "storage_from", 0, STORAGE, STATE },
    { BOTH_WAYS, "scratch", 0, 16, JUNK },
    { UPDATES | 1 << MAKE_NULL, "seen", 0, 1, STATE },
    { 1 << TABLE_STORE, "seen", 0, 1, JUNK },
    { BOTH_WAYS | PASSES, "side", 0, 1, STATE },
    { BOTH_WAYS | PASSES, "ep", 0, 1, STATE },
    { BOTH_WAYS | PASSES, "ply", 0, 1, STATE },
    { BOTH_WAYS, "castle", 0, 1, STATE },
    { BOTH_WAYS, "others", 0, 2, STATE },
    { BOTH_WAYS, "king_w", 0, 1, STATE },
    { BOTH_WAYS, "king_b", 0, 1, STATE },
    { BOTH_WAYS, "board", 0, 128, STATE },      /* and slots */
    { BOTH_WAYS, "list_sq", 0, 16, STATE },
    { BOTH_WAYS, "list_sq", 34, 16, STATE },
    { BOTH_WAYS, "list_piece", 0, 16, STATE },
    { BOTH_WAYS, "list_piece", 34, 16, STATE },
    { ONE_MOVE, "mv_to", 0, 1, STATE },
    { ONE_MOVE, "make_jump", 1, 1, JUNK },
    { ONE_MOVE | PASSES, "undo_from", 0, 32, STATE },
    { ONE_MOVE | PASSES, "undo_to", 0, 32, STATE },
    { ONE_MOVE, "undo_cap_slot", 0, 32, STATE },
    { ONE_MOVE, "undo_castle", 0, 32, STATE },
    { ONE_MOVE | PASSES, "undo_ep", 0, 32, STATE },
    { ONE_MOVE | PASSES, "halfmoves", 0, 33, STATE },
    { ONE_MOVE | PASSES, "reversibles", 0, 33, STATE },
    { ONE_MOVE | PASSES, "past_hash", 0, 4 * 133, STATE },
    { 1 << COMMIT, "fullmove", 0, 2, STATE },
    /* The state of the evaluation. */
#ifdef EVAL_CLASSIC
    { UPDATES | PASSES | 1 << EVAL_RESET, "mg_low", 0, 4 * 33, STATE },
    { UPDATES | TAKEN_BACK | 1 << EVAL_RESET, "turn", 0, 1, STATE },
    { UPDATES | TAKEN_BACK | 1 << EVAL_RESET, "turn_black", 0, 1, STATE },
    { UPDATES | TAKEN_BACK | 1 << EVAL_RESET, "turn_left", 0, 1, JUNK },
    { BOTH_WAYS | 1 << EVAL_RESET, "pawn_key", 0, 4, STATE },
    { BOTH_WAYS | 1 << EVAL_RESET, "officers", 0, 1, STATE },
    { BOTH_WAYS | 1 << EVAL_RESET, "pawns", 0, 20, STATE },
    { UPDATES | 1 << EVAL_RESET, "change_from", 0, 1, JUNK },
    { UPDATES, "quiet_jump", 1, 1, JUNK },
    { UPDATES | PASSES | EVALUATES, "rest", 0, 33, STATE },
    { 1 << EVAL_RESET, "rest", 0, 1, STATE },
    { 1 << UPDATE_LATE, "scratch", 0, 16, JUNK },
    { EVALUATES, "cache", 0, 8 * CACHE_ENTRIES, STATE },
    { EVALUATES, "cache_black", 0, CACHE_ENTRIES, STATE },
#else
    { ONE_MOVE, "to_row", 0, 12, JUNK },        /* and the other rows */
    { 1 << UPDATE_LATE, "scratch", 13, 1, JUNK },      /* kept */
    { UPDATES | PASSES | 1 << EVAL_RESET, "acc_own", 0, 10 * 16, STATE },
    { UPDATES | PASSES | 1 << EVAL_RESET, "acc_other", 0, 10 * 16, STATE },
    { UPDATES | TAKEN_BACK | PASSES | 1 << EVAL_RESET, "acc_high", 0, 16, STATE },
    { UPDATES | TAKEN_BACK | PASSES | 1 << EVAL_RESET, "log_top", 0, 1, STATE },
    { 1 << EVAL_RESET, "ROW_LOW", 0, 128, STATE },
    { 1 << EVAL_RESET, "other_half", 0, 1, STATE },
    { UPDATES, "acc_log", 0, 64, STATE },
    { UPDATES | PASSES, "log_base", 0, 16, STATE },
    { UPDATES | PASSES, "deep_from", 0, 1, STATE },
    { UPDATES | TAKEN_BACK | PASSES | 1 << EVAL_RESET, "evaluate_ply", 0, 3, STATE },
    { UPDATES | TAKEN_BACK | PASSES | 1 << EVAL_RESET, "evaluate_white", 0, PATCHES, STATE },
    { UPDATES | TAKEN_BACK | PASSES | 1 << EVAL_RESET, "evaluate_black", 0, PATCHES, STATE },
    /* The last column, in a deep position. */
    { EVALUATES, "acc_own", 0, 8 * 16, STATE },
    { EVALUATES, "acc_other", 0, 8 * 16, STATE },
#endif
    { PASSES, "scratch", 0, 16, JUNK },
    { 1 << EVAL_RESET, "scratch", 0, 16, JUNK },
    { 1 << IS_REPETITION, "scratch", 0, 1, JUNK },
    { EVALUATES, "scratch", 0, 16, JUNK },
    { 1 << MOVE_PSEUDO_LEGAL, "mv_to", 0, 1, STATE },
    { 1 << MOVE_PSEUDO_LEGAL, "scratch", 0, 2, JUNK },
    { 1 << MOVE_PSEUDO_LEGAL, "pseudo_step", 1, 1, JUNK },
    { 1 << EXCHANGE_OK, "scratch", 0, 10, JUNK },
    { 1 << EXCHANGE_OK, "least_step", 1, 1, JUNK },
    { TAKES, "scratch", 0, 8, JUNK },
    { TAKES, "mv_from", 0, 1, STATE },
    { TAKES, "mv_to", 0, 1, STATE },
    { TAKES, "mv_code", 0, 1, STATE },
    { TAKES, "end", 0, 2, STATE },
    { TAKES, "storage_from", 0, STORAGE, STATE },
    { 1 << FIND_BEST_QUIET, "quiet_from", 1, 2, JUNK },
    { 1 << FIND_BEST_QUIET, "quiet_same", 1, 1, JUNK },
    { 1 << FIND_BEST_QUIET, "quiet_to", 1, 2, JUNK },
    { 1 << FIND_BEST_QUIET, "quiet_key", 1, 2, JUNK },
    { 1 << FIND_BEST_QUIET, "quiet_best", 1, 1, JUNK },
    { 1 << WINS_TOO_LITTLE, "scratch", 1, 1, JUNK },
    { 1 << WINS_TOO_LITTLE, "node_best_low", 0, 32, STATE },
    { 1 << WINS_TOO_LITTLE, "node_best_high", 0, 32, STATE },
    { 1 << ADD_HISTORY, "scratch", 0, 3, JUNK },
    { 1 << ADD_HISTORY | 1 << HALVE_HISTORY, "history", 0, 768, STATE },
    { 1 << TABLE_FIND | 1 << TABLE_STORE, "table_ptr", 0, 2, JUNK },
    { 1 << TABLE_READ, "table_ptr", 0, 2, STATE },
    { 1 << TABLE_READ, "mv_from", 0, 1, STATE },
    { 1 << TABLE_READ, "mv_to", 0, 1, STATE },
    { 1 << TABLE_READ, "mv_code", 0, 1, STATE },
    { 1 << TABLE_READ | 1 << TABLE_STORE, "value", 0, 2, JUNK },
    { 1 << TABLE_READ, "scratch", 4, 1, JUNK },
    { 1 << TABLE_STORE, "scratch", 0, 5, JUNK },
    { 1 << TABLE_STORE, "table_first", 0, TABLE, STATE },
    { 1 << HAS_ROOM, "scratch", 0, 2, JUNK },
};

static uint32_t allowed[65536];     /* a bit for each routine that may change the byte */
_Static_assert(ROUTINES <= 32, "allowed and may_change have a bit for each routine");
static uint16_t junk[ROUTINES][64];
static int junk_count[ROUTINES];

static bool present(int routine) { return routines[routine].address >= 0; }

static void find_routines(void)
{
    for (int i = 0; i < ROUTINES; i++) {
        routines[i].address = find_symbol(routines[i].name);
        if (routines[i].address < 0) printf("%s: not in the image\n", routines[i].name);
    }
    for (size_t i = 0; i < sizeof may_change / sizeof *may_change; i++)
        for (int routine = 0; routine < ROUTINES; routine++) {
            int size = may_change[i].size;
            if (!(may_change[i].routines >> routine & 1) || !present(routine)) continue;
            if (size == STORAGE) size = 2 * storage_size;
            if (size == PATCHES) size = 16;
            if (size == TABLE) size = TABLE_SPAN;
            for (int k = 0; k < size; k++) {
                int offset = k;
#ifndef EVAL_CLASSIC
                if (may_change[i].size == PATCHES) offset = cpu.mem[at.PATCH + k];
#endif
                uint16_t address = symbol(may_change[i].name) + may_change[i].offset + offset;
                if (may_change[i].size == TABLE && !is_table(address)) continue;
                allowed[address] |= 1u << routine;
                if (may_change[i].kind != JUNK) continue;
                if (junk_count[routine] == 64) fail("too much junk");
                junk[routine][junk_count[routine]++] = address;
            }
        }
    following = present(EVAL_RESET) && present(MAKE) && present(UNMAKE) && present(MAKE_NULL)
                && present(UNMAKE_NULL) && present(COMMIT) && present(UPDATE_LATE);
}

/* Every byte written during a call, with the value it had before. */
static struct { uint16_t address; uint8_t before; } written[65536];
static int written_count;
static uint64_t written_in[65536];  /* the call that last wrote it */

static bool counting;
static int nesting;                 /* wrapped routines under way, or a call of our own */
static uint64_t checks;

static uint8_t open_read(cpu6502_t *c, uint16_t address)
{
    if (closed(address)) fail("a read of %04x: %s", address, closed(address));
    return c->mem[address];
}

static void log_write(cpu6502_t *c, uint16_t address, uint8_t value)
{
    if (closed(address)) fail("a write to %04x: %s", address, closed(address));
    if (written_in[address] != checks) {
        written_in[address] = checks;
        written[written_count].address = address;
        written[written_count++].before = c->mem[address];
    }
    c->mem[address] = value;
}

static uint32_t random_bits(void)
{
    static uint32_t bits = 1;

    bits ^= bits << 13;
    bits ^= bits >> 17;
    return bits ^= bits << 5;
}

static char asked[32];              /* the move or square that a routine is asked about */

static void wrong(int routine, const Position *p, const char *what)
{
    char fen[96];

    pos_to_fen(p, fen);
    fail("%s is wrong in %s: %s%s", routines[routine].name, fen, asked, what);
}

static bool late;                   /* the accumulators of the position wait: see seen in layout.inc */

/* False when the core's memory differs, and the wrong_ variables say where. */
static bool check_state(const Position *p)
{
    wrong_name = NULL;
    visit_state(false, p);
    if (following) check_sums(p, late);
    return !wrong_name;
}

/* Compares the memory a routine left. */
static void check_memory(int routine, const Position *p)
{
    char what[128];

    if (check_state(p)) return;
    snprintf(what, sizeof what, "%s+%d is %02x, not %02x", wrong_name, wrong_index, wrong_value,
             right_value);
    wrong(routine, p, what);
}

enum { ANY = -1 };                  /* a register that is no input */

/* The cycles a call may take. Promotions get more: they change the high byte of most units, and
 * with a capture that of some more than once. */
static uint32_t cycle_limit(int routine)
{
    uint8_t from = cpu.mem[at.mv_from], to = cpu.mem[at.mv_to] & 0x77;
    bool long_make = routine == MAKE && PIECE_TYPE(cpu.mem[at.board + (from & 0x77)]) == PAWN
                     && ((to & 0x70) == 0x00 || (to & 0x70) == 0x70);

    return routines[routine].limit + (long_make ? 1500 : 0);
}

/* Runs a routine; the registers are left in cpu. */
static void run(int routine, const Position *p, int a, int x, int y)
{
    uint32_t bits = random_bits();
    uint32_t limit = cycle_limit(routine);
    char what[128];

    checks++;
    written_count = 0;
    for (int i = 0; i < junk_count[routine]; i++)
        cpu.mem[junk[routine][i]] = bits >> i % 24;
    cpu6502_reset(&cpu);
    cpu.pc = CALLER;
    cpu.mem[CALLER] = 0x20;         /* JSR */
    cpu.mem[CALLER + 1] = routines[routine].address & 0xFF;
    cpu.mem[CALLER + 2] = routines[routine].address >> 8;
    cpu.a = a == ANY ? bits : a;
    cpu.x = x == ANY ? bits >> 8 : x;
    cpu.y = y == ANY ? bits >> 16 : y;
    cpu.status |= bits >> 24 & (FLAG_N | FLAG_V | FLAG_Z | FLAG_C);
    if (routine == ATTACK_SCAN) cpu.status &= ~FLAG_V;
    if (BANKED) cpu.status &= ~FLAG_I;      /* so that it shows where the table is open to an interrupt */
    do {
        nmos6502_step(&cpu);
        if (cpu.cycles > limit) wrong(routine, p, "over its limit of cycles");
    } while (cpu.pc != CALLER + 3);
    if (cpu.sp != 0xFD) wrong(routine, p, "stack");
    if ((cpu.status & (FLAG_I | FLAG_D)) != (BANKED ? 0 : FLAG_I)) wrong(routine, p, "I or D changed");
    for (int i = 0; i < written_count; i++) {
        uint16_t address = written[i].address;
        if (cpu.mem[address] == written[i].before || allowed[address] & 1u << routine) continue;
        snprintf(what, sizeof what, "it left %02x in %s, which held %02x", cpu.mem[address],
                 place(address), written[i].before);
        wrong(routine, p, what);
    }
    if (cpu.cycles > routines[routine].most) routines[routine].most = cpu.cycles;
    if (counting && !nesting) {
        routines[routine].calls++;
        routines[routine].cycles += cpu.cycles;
    }
}

/* Compares an answer given in the carry. */
static void check_carry(int routine, const Position *p, bool right, const char *what)
{
    if ((cpu.status & FLAG_C) != right) wrong(routine, p, what);
}

bool square_attacked(const Position *p, uint8_t sq, uint8_t by_side)
{
    bool attacked = model_square_attacked(p, sq, by_side);

    if (present(ATTACK_SCAN)) {
        load_state(p);
        snprintf(asked, sizeof asked, "square %02x by %s: ", sq, by_side ? "black" : "white");
        run(ATTACK_SCAN, p, !by_side << 3, ANY, sq);
        check_memory(ATTACK_SCAN, p);
        check_carry(ATTACK_SCAN, p, attacked, attacked ? "not attacked" : "attacked");
        if (cpu.y != sq) wrong(ATTACK_SCAN, p, "Y is not the square");
    }
    return attacked;
}

/* What checker must be: found from the definition, not with JOINED. */
static uint8_t find_checker(const Position *p)
{
    Position bare = *p;
    uint8_t king = p->list_sq[p->side][0], them = p->side ^ 1, checker = NONE;

    /* With the other enemy pieces turned into blockers, does this one attack? */
    for (int i = 1; i < 16; i++) {
        uint8_t sq = p->list_sq[them][i];
        if (sq == NONE) continue;
        for (int j = 0; j < 16; j++)
            if (p->list_sq[them][j] != NONE)
                bare.board[p->list_sq[them][j]] = j == i ? p->list_piece[them][j] : PAWN | p->side << 3;
        if (model_square_attacked(&bare, king, them)) checker = checker == NONE ? sq : king;
    }
    return checker;
}

/* A generator appends at end. In a search that is where the model has its own end; other
 * lists are put anywhere, up to the very end of the storage. */
static void check_generator(int routine, const Position *p, const Move *out, int n)
{
    uintptr_t offset = ((uintptr_t)out - (uintptr_t)storage) / sizeof *out;
    int start = offset + n <= (uintptr_t)storage_size ? (int)offset
                                                      : (int)(random_bits() % (storage_size - n + 1));
    uint16_t from = at.storage_from + start, to = at.storage_to + start;
    char what[64], got[8], right[8];
    int end;

    if (!present(routine)) return;
    load_state(p);
    cpu.mem[at.end] = from;
    cpu.mem[at.end + 1] = from >> 8;
    for (int i = 0; i < n; i++) {           /* what is not written then shows */
        cpu.mem[from + i] = ~move_from(out[i]);
        cpu.mem[to + i] = ~(out[i] >> 8);
    }
    *asked = '\0';
    run(routine, p, ANY, ANY, ANY);
    check_memory(routine, p);
    for (int i = 0; i < n; i++) {
        Move m = cpu.mem[from + i] | cpu.mem[to + i] << 8;
        if (m == out[i]) continue;
        move_text(p, out[i], right);
        move_text(p, m & 0xFF77, got);
        snprintf(what, sizeof what, "move %d is %04x %s, not %04x %s", i, m, got, out[i], right);
        wrong(routine, p, what);
    }
    end = (cpu.mem[at.end] | cpu.mem[at.end + 1] << 8) - at.storage_from;
    if (end != start + n) {
        snprintf(what, sizeof what, "%d moves, not %d", end - start, n);
        wrong(routine, p, what);
    }
    for (int i = 0; i < written_count; i++) {
        int k = written[i].address - at.storage_from;
        if (k < 0 || k >= 2 * storage_size) continue;
        if (k % storage_size >= start && k % storage_size < end) continue;
        snprintf(what, sizeof what, "it wrote to %s, outside its moves", place(written[i].address));
        wrong(routine, p, what);
    }
}

int gen_captures(const Position *p, Move *out)
{
    int n = model_gen_captures(p, out);

    check_generator(GEN_CAPTURES, p, out, n);
    return n;
}

int gen_quiets(const Position *p, Move *out)
{
    int n = model_gen_quiets(p, out);

    check_generator(GEN_QUIETS, p, out, n);
    return n;
}

static void set_move(Move m)
{
    cpu.mem[at.mv_from] = move_from(m);
    cpu.mem[at.mv_to] = move_to(m);
    cpu.mem[at.mv_code] = m >> 8;
}

static bool is_en_passant(const Position *p, Move m)
{
    return p->ep != NONE && move_to(m) == p->ep && PIECE_TYPE(p->board[move_from(m)]) == PAWN;
}

/* ---- make, unmake and evaluation ---- */

static void run_make(int routine, const Position *p, Move m)
{
    load_state(p);
    set_move(m);
    move_text(p, m, asked);
    strcat(asked, ": ");
    run(routine, p, ANY, ANY, ANY);
}

/* p is the position before the move, q after it. */
static void check_make(int routine, const Position *p, const Position *q, Move m)
{
    uint8_t from = move_from(m), to = move_to(m);

    if (is_castling(p->board[from], from, to)) to = castle_rook_to(to);
    check_memory(routine, q);
    check_carry(routine, q, is_en_passant(p, m), "the carry does not tell en passant");
    if (cpu.mem[at.mv_to] != to) wrong(routine, q, "mv_to");
}

/* Writes the accumulators if they still wait, before something needs them. */
static void settle(const Position *p)
{
    if (!late) return;
    late = false;
    load_state(p);
    *asked = '\0';
    run(UPDATE_LATE, p, ANY, ANY, ANY);
    check_memory(UPDATE_LATE, p);
}

/* Runs make. Half of the time the table has something that looks like the position to come. False if
 * make then says that it is new. */
static bool make_seen(const Position *p, Move m)
{
#if TT_ENTRIES
    Position after = *p;
    uint32_t bits = random_bits();
    uint8_t *place, before;
    bool right;

    model_pos_make(&after, m);
    place = &cpu.mem[table_place(first_place(after.hash) + (bits >> 8) % PLACES, HASH_16)];
    before = *place;
    if (bits & 2) *place = after.hash >> 16;
    run_make(MAKE, p, m);
    right = *place != (uint8_t)(after.hash >> 16) || cpu.mem[at.seen];
    *place = before;
    return right;
#else
    run_make(MAKE, p, m);
    return true;
#endif
}

void pos_make(Position *p, Move m)
{
    Position before = *p;
    bool right = true;

    settle(p);
    if (present(MAKE)) right = make_seen(p, m);
    model_pos_make(p, m);
    if (!present(MAKE)) return;
    late = cpu.mem[at.seen] == 1 || cpu.mem[at.seen] == 2;
    check_make(MAKE, &before, p, m);
    if (!right) wrong(MAKE, p, "it says that the table does not have the position");
}

void pos_commit(Position *p, Move m)
{
    Position before = *p;

    if (present(COMMIT)) run_make(COMMIT, p, m);
    model_pos_commit(p, m);
    if (!present(COMMIT)) return;
    late = true;                        /* it has no evaluation any more */
    check_make(COMMIT, &before, p, m);
    reset_evaluation(p);
}

/* The others that go from one position to the next. */
static void step(int routine, Position *p, void (*model)(Position *))
{
    if (routine == MAKE_NULL) settle(p);
    late = false;                       /* and what waits is not wanted when it is taken back */
    if (present(routine)) {
        load_state(p);
        *asked = '\0';
        run(routine, p, ANY, ANY, ANY);
    }
    model(p);
    if (present(routine)) check_memory(routine, p);
}

void pos_unmake(Position *p) { step(UNMAKE, p, model_pos_unmake); }
void pos_make_null(Position *p) { step(MAKE_NULL, p, model_pos_make_null); }
void pos_unmake_null(Position *p) { step(UNMAKE_NULL, p, model_pos_unmake_null); }
static void reset_evaluation(Position *p) { step(EVAL_RESET, p, eval_root); }

bool pos_is_repetition(const Position *p)
{
    bool repeated = model_pos_is_repetition(p);

    if (present(IS_REPETITION) && p->reversible >= 4) {     /* else the search does not ask */
        load_state(p);
        *asked = '\0';
        run(IS_REPETITION, p, p->reversible, p->ply, ANY);
        check_memory(IS_REPETITION, p);
        check_carry(IS_REPETITION, p, repeated, repeated ? "not seen" : "seen, but it was not");
    }
    return repeated;
}

#ifdef EVAL_CLASSIC
/* The core's pawn cache is as empty as the model's. */
static void clear_cache(void)
{
    eval_clear();
    memset(&cpu.mem[at.cache], 0, 8 * CACHE_ENTRIES);
    memset(&cpu.mem[at.cache_black], 0, CACHE_ENTRIES);
}

/* evaluate finds the cache and the rest of this ply as EVALUATION found them, not with what that has just stored: takes a copy, or writes it. */
static void keep_cache(bool write)
{
    static uint8_t copy[9][CACHE_ENTRIES], rest;

    for (int plane = 0; plane < 9; plane++) {
        uint8_t *core = &cpu.mem[plane < 8 ? at.cache + CACHE_ENTRIES * plane : at.cache_black];
        memcpy(write ? core : copy[plane], write ? copy[plane] : core, CACHE_ENTRIES);
    }
    if (write) cpu.mem[at.rest + pos->ply] = rest;
    else rest = cpu.mem[at.rest + pos->ply];
}

/* The entry of the position just evaluated, which the two may have found or made. */
static void check_cache(int r, const Position *p)
{
    int i = p->eval.pawn_key & (CACHE_ENTRIES - 1);
    const uint8_t right[8] = { cache.lock[0][i], cache.lock[1][i], cache.lock[2][i], cache.mg[i], cache.mg[i] >> 8,
                               cache.eg[i], cache.eg[i] >> 8, cache.runners[WHITE][i] };

    wrong_name = NULL;
    for (int plane = 0; plane < 8; plane++)
        note("cache", CACHE_ENTRIES * plane + i, cpu.mem[at.cache + CACHE_ENTRIES * plane + i], right[plane]);
    note("cache_black", i, cpu.mem[at.cache_black + i], cache.runners[BLACK][i]);
    if (wrong_name) wrong(r, p, "the pawn cache");
}
#else
static void clear_cache(void) {}
static void keep_cache(bool write) { (void)write; }
static void check_cache(int r, const Position *p) { (void)r; (void)p; }
#endif

static int16_t evaluate_both(Position *p)
{
    int16_t score, got;
    char what[64];

    if (following && present(EVALUATE_NET)) settle(p);
    score = eval_keep(p);
    if (following && present(EVALUATE_NET)) {
        load_state(p);
        *asked = '\0';
        run(EVALUATE_NET, p, ANY, ANY, ANY);
        got = core_score(cpu.a | cpu.x << 8);
        snprintf(what, sizeof what, "score %d, not %d", got, score);
        if (got != score) wrong(EVALUATE_NET, p, what);
        check_memory(EVALUATE_NET, p);
        check_cache(EVALUATE_NET, p);
    }
    return score;
}

/* ---- legality and check ---- */

static void run_move_legal(const Position *p, Move m, bool legal)
{
    set_move(m);
    move_text(p, m, asked);
    strcat(asked, ": ");
    run(MOVE_LEGAL, p, ANY, ANY, ANY);
    check_carry(MOVE_LEGAL, p, legal, legal ? "called illegal" : "called legal");
}

bool move_legal_if(const Position *p, Move m, bool checked)
{
    bool legal;

    nesting++;
    legal = model_move_legal_if(p, m, checked);
    nesting--;
    if (present(MOVE_LEGAL)) {
        load_state(p);
        cpu.mem[at.checker] = checked ? find_checker(p) : NONE;
        run_move_legal(p, m, legal);
        check_memory(MOVE_LEGAL, p);
    }
    return legal;
}

/* ---- the order of moves ---- */

static void ask_move(const Position *p, Move m)
{
    set_move(m);
    move_text(p, m, asked);
    strcat(asked, ": ");
}

/* The reserved bits of a move are for move_pseudo_legal to see, and mv_to for it to set. */
static void run_pseudo_legal(const Position *p, Move m, bool right)
{
    ask_move(p, m);
    cpu.mem[at.mv_from] = m;
    cpu.mem[at.mv_to] = ~(m >> 8);
    run(MOVE_PSEUDO_LEGAL, p, ANY, ANY, ANY);
    check_carry(MOVE_PSEUDO_LEGAL, p, right, right ? "called impossible" : "called possible");
    if (cpu.mem[at.mv_to] != move_to(m)) wrong(MOVE_PSEUDO_LEGAL, p, "mv_to");
}

bool move_pseudo_legal(const Position *p, Move m)
{
    bool right = model_move_pseudo_legal(p, m);

    if (present(MOVE_PSEUDO_LEGAL)) {
        load_state(p);
        run_pseudo_legal(p, m, right);
        check_memory(MOVE_PSEUDO_LEGAL, p);
    }
    return right;
}

static void run_is_quiet(const Position *p, Move m, bool right)
{
    ask_move(p, m);
    run(IS_QUIET, p, ANY, ANY, ANY);
    check_carry(IS_QUIET, p, right, right ? "not called quiet" : "called quiet");
}

static bool is_quiet(Move m)
{
    bool right = model_is_quiet(m);

    if (present(IS_QUIET)) {
        load_state(pos);
        run_is_quiet(pos, m, right);
        check_memory(IS_QUIET, pos);
    }
    return right;
}

static void run_exchange(const Position *p, Move m, bool right)
{
    ask_move(p, m);
    run(EXCHANGE_OK, p, ANY, ANY, ANY);
    check_carry(EXCHANGE_OK, p, right, right ? "called losing" : "not called losing");
}

int8_t exchange_sign(const Position *p, Move m)
{
    int8_t sign = model_exchange_sign(p, m);

    if (present(EXCHANGE_OK)) {
        load_state(p);
        run_exchange(p, m, sign >= 0);
        check_memory(EXCHANGE_OK, p);
    }
    return sign;
}

/* Both routines that take a move from a node's list: before are its moves from losing on, n of
 * them, and the model has left m at the place that is no longer in the list. */
static void check_take(int routine, const Move *before, int start, int n, Move m)
{
    int first = start + n <= storage_size ? start : (int)(random_bits() % (storage_size - n + 1));
    uint16_t from = at.storage_from + first, to = at.storage_to + first, end = from + n - 1;
    char what[64];

    load_state(pos);
    memcpy(&cpu.mem[at.history], refuted, sizeof refuted);
    set_move(~m);
    cpu.mem[at.losing] = from;
    cpu.mem[at.losing + 1] = from >> 8;
    cpu.mem[at.end] = from + n;
    cpu.mem[at.end + 1] = (from + n) >> 8;
    for (int i = 0; i < n; i++) {
        cpu.mem[from + i] = move_from(before[i]);
        cpu.mem[to + i] = before[i] >> 8;
    }
    *asked = '\0';
    run(routine, pos, ANY, ANY, ANY);
    check_memory(routine, pos);
    note("mv_from", 0, cpu.mem[at.mv_from], move_from(m));
    note("mv_to", 0, cpu.mem[at.mv_to], move_to(m));
    note("mv_code", 0, cpu.mem[at.mv_code], m >> 8);
    note("end", 0, cpu.mem[at.end] | cpu.mem[at.end + 1] << 8, end);
    for (int i = 0; i < n - 1; i++) {
        note("from of move", i, cpu.mem[from + i], move_from(storage[start + i]));
        note("to of move", i, cpu.mem[to + i], storage[start + i] >> 8);
    }
    if (wrong_name) {
        snprintf(what, sizeof what, "%s+%d is %02x, not %02x", wrong_name, wrong_index, wrong_value,
                 right_value);
        wrong(routine, pos, what);
    }
    for (int i = 0; i < written_count; i++) {
        int k = written[i].address - at.storage_from;
        if (k < 0 || k >= 2 * storage_size) continue;
        if (k % storage_size >= first && k % storage_size < first + n) continue;
        snprintf(what, sizeof what, "it wrote to %s, outside its moves", place(written[i].address));
        wrong(routine, pos, what);
    }
}

/* What take_best_capture says of a capture for wins_too_little: its gain, with the enemy's
 * colour. */
static uint8_t victim_code(Move m) { return (capture_key(m) >> 3) + (pos->side ^ 1) * 8; }

static Move take_best_capture(uint8_t ply)
{
    static Move before[STORAGE_MOVES];
    int start = node.losing[ply], n = node.end[ply] - start;
    Move m;

    memcpy(before, storage + start, n * sizeof *before);
    m = model_take_best_capture(ply);
    if (present(TAKE_BEST_CAPTURE)) {
        check_take(TAKE_BEST_CAPTURE, before, start, n, m);
        if (cpu.mem[at.victim] != victim_code(m)) wrong(TAKE_BEST_CAPTURE, pos, "victim");
    }
    return m;
}

/* The core also takes the move it finds, and the last one when it finds none: the next that the
 * model does with it. */
static bool find_best_quiet(uint8_t ply)
{
    static Move before[STORAGE_MOVES];
    int start = node.losing[ply], n = node.end[ply] - start;
    bool found;

    memcpy(before, storage + start, n * sizeof *before);
    found = model_find_best_quiet(ply);
    if (present(FIND_BEST_QUIET)) {
        check_take(FIND_BEST_QUIET, before, start, n, storage[start + n - 1]);
        if (!(cpu.status & FLAG_Z) != found) wrong(FIND_BEST_QUIET, pos, "Z does not tell history");
    }
    return found;
}

static bool wins_too_little(uint8_t ply, Move m)
{
    int16_t before = node.best[ply];
    bool little = model_wins_too_little(ply, m);

    if (present(WINS_TOO_LITTLE)) {
        load_state(pos);
        cpu.mem[at.victim] = victim_code(m);
        for (int i = 0; i < 8 * MAX_PLY; i++) cpu.mem[at.node_arrays + i] = random_bits();
        cpu.mem[at.node_alpha_low + ply] = node.alpha[ply];
        cpu.mem[at.node_alpha_high + ply] = node.alpha[ply] >> 8;
        cpu.mem[at.node_best_low + ply] = before;
        cpu.mem[at.node_best_high + ply] = before >> 8;
        move_text(pos, m, asked);
        strcat(asked, ": ");
        run(WINS_TOO_LITTLE, pos, ANY, ANY, ANY);
        check_memory(WINS_TOO_LITTLE, pos);
        check_carry(WINS_TOO_LITTLE, pos, little, little ? "enough" : "too little");
        note("node_best", 0, (int16_t)(cpu.mem[at.node_best_low + ply]
                                       | cpu.mem[at.node_best_high + ply] << 8), node.best[ply]);
        if (wrong_name) wrong(WINS_TOO_LITTLE, pos, "node_best");
        for (int i = 0; i < 2 * MAX_PLY; i++)
            if (i % MAX_PLY != ply && written_in[at.node_best_low + i] == checks)
                wrong(WINS_TOO_LITTLE, pos, "it wrote another ply's score");
    }
    return little;
}

static void run_history(int routine, const Position *p, const void *before, int depth)
{
    load_state(p);
    memcpy(&cpu.mem[at.history], before, sizeof refuted);
    run(routine, p, depth, ANY, ANY);
}

static void end_history(int routine, const Position *p)
{
    char what[64];

    check_memory(routine, p);
    for (int i = 0; i < 768; i++) note("history", i, cpu.mem[at.history + i], refuted[i >> 7][i & 127]);
    if (!wrong_name) return;
    snprintf(what, sizeof what, "%s+%d is %02x, not %02x", wrong_name, wrong_index, wrong_value,
             right_value);
    wrong(routine, p, what);
}

static void add_history(const Position *p, Move m, uint8_t depth)
{
    uint8_t before[768];

    memcpy(before, refuted, sizeof before);
    nesting++;                      /* halve_history may run on the way */
    model_add_history(p, m, depth);
    nesting--;
    if (!present(ADD_HISTORY)) return;
    ask_move(p, m);
    run_history(ADD_HISTORY, p, before, depth);
    end_history(ADD_HISTORY, p);
}

static void halve_history(void)
{
    if (present(HALVE_HISTORY)) {
        *asked = '\0';
        run_history(HALVE_HISTORY, pos, refuted, ANY);
    }
    model_halve_history();
    if (present(HALVE_HISTORY)) end_history(HALVE_HISTORY, pos);
}

/* ---- transposition table ---- */

static void wrong_byte(int routine, const Position *p)
{
    char what[128];

    if (!wrong_name) return;
    snprintf(what, sizeof what, "%s+%d is %02x, not %02x", wrong_name, wrong_index, wrong_value,
             right_value);
    wrong(routine, p, what);
}

static void check_table(void)
{
    wrong_name = NULL;
    *asked = '\0';
#if TT_ENTRIES
    for (int i = 0; present(TABLE_STORE) && i < TT_ENTRIES; i++) check_entry(i);
#endif
    wrong_byte(TABLE_STORE, pos);
}

/* A new game, for both. Of an empty entry only one byte means anything. */
static int positions;
static uint64_t searched;

static void new_game(void)
{
    search_clear();
    clear_cache();
#if TT_ENTRIES
    for (int i = 0; i < TT_ENTRIES; i++) cpu.mem[table_place(i, BOUND_DEPTH_AT)] = 0;
#endif
}

static void set_position(Position *p, char *args) { read_position(p, args); }
static void play_move(Position *p, Move m) { pos_commit(p, m); }

/* The state, but with a hash and a ply that need not be the position's. */
static void load_node(uint32_t hash, uint8_t ply)
{
    load_state(pos);
    cpu.mem[at.ply] = ply;
    for (int k = 0; k < 4; k++) cpu.mem[at.now_hash + k * past_size + ply] = hash >> 8 * k;
    cpu.mem[at.other_search] = search_bit ^ THIS_SEARCH;
}

static uint8_t table_ply = NONE;    /* of the store under way, else NONE: the position's */

/* The core finds what the model finds and, unless a store asks, reads it. */
static TableEntry *table_entry(uint32_t hash, uint8_t *lock, bool *found)
{
    TableEntry *e = model_table_entry(hash, lock, found);
    uint8_t ply = nesting && table_ply != NONE ? table_ply : pos->ply;

    if (!present(TABLE_FIND)) return e;
    load_node(hash, ply);
    snprintf(asked, sizeof asked, "hash %08x: ", (unsigned)hash);
    run(TABLE_FIND, pos, ANY, ANY, ANY);
    check_carry(TABLE_FIND, pos, *found, *found ? "not found" : "found, but it is not there");
#if TT_ENTRIES
    if (cpu.x != ply) wrong(TABLE_FIND, pos, "X is not the ply");
    if (cpu.y != (hash & (BANKED ? 511 : TT_ENTRIES - 1)) >> 1) wrong(TABLE_FIND, pos, "Y is not the place");
    if (*found) {
        int16_t score = e->score;
        uint16_t got;
        uint16_t place = cpu.mem[at.table_ptr] | cpu.mem[at.table_ptr + 1] << 8;
        if (cpu.a != e->bound_depth) wrong(TABLE_FIND, pos, "bound and depth");
        if (place + cpu.y != table_place(e - table, BOUND_DEPTH_AT)) wrong(TABLE_FIND, pos, "table_ptr");
        if (!present(TABLE_READ)) return e;
        if (score >= MATE_FOUND) score -= ply;
        else if (score <= -MATE_FOUND) score += ply;
        run(TABLE_READ, pos, ANY, ANY, cpu.y);
        got = cpu.mem[at.found_score] | cpu.mem[at.found_score + 1] << 8;
        wrong_name = NULL;
        note("mv_from", 0, cpu.mem[at.mv_from], (uint8_t)e->move);
        note("mv_code", 0, cpu.mem[at.mv_code], e->move >> 8);
        note("mv_to", 0, cpu.mem[at.mv_to], move_to(e->move));
        note("found_score", 0, got, core_score(score));
        wrong_byte(TABLE_READ, pos);
    }
#endif
    return e;
}

/* The entry that changes is one of two or three; that the core writes nothing else of the table shows here,
 * so that the whole of it stays the model's. */
static void table_store(uint32_t hash, uint8_t ply, uint8_t depth, uint8_t bound, Move move,
                        int16_t score)
{
    nesting++;
    table_ply = ply;
    model_table_store(hash, ply, depth, bound, move, score);
    table_ply = NONE;
    nesting--;
    if (!present(TABLE_STORE)) return;
    load_node(hash, ply);
    for (int i = 0; i < 8 * MAX_PLY; i++) cpu.mem[at.node_arrays + i] = random_bits();
    cpu.mem[at.node_best_low + ply] = score;
    cpu.mem[at.node_best_high + ply] = core_score(score) >> 8;
    cpu.mem[at.node_move_from + ply] = move;
    cpu.mem[at.node_move_to + ply] = move >> 8;
    cpu.mem[at.node_depth + ply] = depth;
    snprintf(asked, sizeof asked, "hash %08x: ", (unsigned)hash);
    run(TABLE_STORE, pos, bound | THIS_SEARCH, ANY, ANY);
#if TT_ENTRIES
    wrong_name = NULL;
    for (int i = 0; i < PLACES; i++) check_entry(first_place(hash) + i);
    wrong_byte(TABLE_STORE, pos);
    for (int k = 0; k < written_count; k++)
        if (is_table(written[k].address)
            && (written[k].address ^ table_place(first_place(hash), 0)) & (BANKED ? 255 : TT_ENTRIES / 2 - 1))
            wrong(TABLE_STORE, pos, "it wrote to another entry");
#endif
}

/* Random stores, few hashes for many of them, and the whole table after each. */
static void check_stores(int count)
{
    static const uint8_t BOUNDS[3] = { BOUND_UPPER, BOUND_LOWER, BOUND_EXACT };
    int found[2] = { 0, 0 };
    Position p;

    read_position(&p, "startpos");
    pos = &p;
    new_game();
    memset(&cpu.mem[at.table_first], 0, TABLE_SPAN);    /* an empty entry can look like a hash */
    for (int i = 0; i < count; i++) {
        uint32_t bits = random_bits(), hash = (random_bits() & 0x03010380) | (bits & 7);
        uint8_t ply = random_bits() % MAX_PLY, depth = bits >> 8 & 1 ? 0 : random_bits() % (MAX_PLY + 1);
        uint8_t lock[3];
        int16_t score = (int)(random_bits() % 20001) - 10000;
        bool there;
        if (bits >> 9 & 1) score = MATE_SCORE - ply - random_bits() % (MAX_PLY + 1);
        if (bits >> 10 & 1) score = -score;
        if (bits % 64 == 0) search_bit ^= THIS_SEARCH;
        table_ply = ply;
        nesting++;
        table_entry(hash, lock, &there);
        nesting--;
        found[there]++;
        table_store(hash, ply, depth, BOUNDS[random_bits() % 3], random_bits(), score);
        check_table();
    }
    printf("%d stores agree, %d replace the same position\n", count, found[1]);
}

/* ---- what the search asks of a node ---- */

/* The routines that answer yes or no about pos. */
static bool answered(int routine, bool right)
{
    if (present(routine)) {
        run(routine, pos, ANY, ANY, ANY);
        check_carry(routine, pos, right, right ? "no, not yes" : "yes, not no");
    }
    return right;
}

/* The image may have less storage than the model. If its storage has no such place, another is asked
 * about. */
static bool has_room(uint16_t start)
{
    int first = start <= storage_size ? start : (int)(random_bits() % (storage_size + 1));
    uint16_t end = at.storage_from + first;

    if (present(HAS_ROOM) && storage_size - first < MOST_MOVES_EVER) {  /* else it does not ask */
        load_state(pos);
        cpu.mem[at.end] = end;
        cpu.mem[at.end + 1] = end >> 8;
        snprintf(asked, sizeof asked, "start %d: ", first);
        answered(HAS_ROOM, model_has_room(first + STORAGE_MOVES - storage_size));
        check_memory(HAS_ROOM, pos);
    }
    return model_has_room(start);
}

static bool has_piece(void)
{
    load_state(pos);
    *asked = '\0';
    return answered(HAS_PIECE, model_has_piece());
}

static bool fifty_out_of_reach(void)
{
    load_state(pos);
    *asked = '\0';
    return answered(FIFTY_OUT_OF_REACH, model_fifty_out_of_reach());
}

static void load_window(uint8_t depth, int16_t alpha, int16_t beta)
{
    uint16_t a = alpha + 0x8000, b = beta + 0x8000;
    uint8_t *core = &cpu.mem[symbol("alpha")];

    core[0] = a, core[1] = a >> 8, core[2] = b, core[3] = b >> 8, core[4] = depth;
}

/* evaluate runs on into EVALUATION, which is measured by itself: what is counted here is the
 * rest, the test for a bare king and what follows from it. */
static int16_t evaluate_by(int routine, int16_t (*model)(uint8_t, int16_t, int16_t), uint8_t depth, int16_t alpha,
                           int16_t beta)
{
    uint64_t net = routines[EVALUATE_NET].cycles;
    int16_t score, got;
    char what[64];

    settle(pos);
    keep_cache(false);
    score = model(depth, alpha, beta);
    if (!following || !present(routine)) return score;
    keep_cache(true);
    load_state(pos);
    load_window(depth, alpha, beta);
    *asked = '\0';
    run(routine, pos, ANY, ANY, ANY);
    routines[routine].cycles -= routines[EVALUATE_NET].cycles - net;
    got = core_score(cpu.a | cpu.x << 8);
    snprintf(what, sizeof what, "score %d, not %d", got, score);
    if (got != score) wrong(routine, pos, what);
    check_memory(routine, pos);
    if (routine == EVALUATE) check_cache(routine, pos);
    return score;
}

static int16_t evaluate_full(uint8_t depth, int16_t alpha, int16_t beta)
{
    (void)depth, (void)alpha, (void)beta;
    return model_evaluate();
}

static int16_t evaluate(void) { return evaluate_by(EVALUATE, evaluate_full, 0, 0, 0); }

#ifdef EVAL_CLASSIC
static int16_t evaluate_near(uint8_t depth, int16_t alpha, int16_t beta)
{
    return evaluate_by(EVALUATE_NEAR, model_evaluate_near, depth, alpha, beta);
}
#endif

/* Every start of a list of moves, and every clock at every ply. */
static void check_limits(char *const *fens, int count)
{
    int rooms = 0;

    for (int i = 0; i < count; i++) {
        Position p;
        if (!pos_from_fen(&p, fens[i])) fail("bad position: %s", fens[i]);
        pos = &p;
        for (int start = 0; start <= storage_size; start++) rooms += has_room(start);
        has_piece();
        for (int clock = 0; clock < 256; clock++)
            for (int ply = 0; ply <= MAX_PLY; ply++) {
                p.halfmove = clock;
                p.ply = ply;
                fifty_out_of_reach();
            }
        printf("room from %d starts of %d\n", rooms, storage_size + 1);
        rooms = 0;
    }
}

/* At the root, before its node is opened, so that the arrays of the node and the move storage
 * are free: takes all moves of the position with a history full of equals, and adds to a history
 * that is nearly full. */
static void check_order(void)
{
    static uint8_t kept[6][128];
    int n;

    has_piece();
    has_room(random_bits() % (STORAGE_MOVES + 1));
    memcpy(kept, refuted, sizeof kept);
    for (int i = 0; i < 768; i++) refuted[i >> 7][i & 127] = random_bits() % 8 ? 0 : random_bits() % 4;
    node.losing[0] = random_bits() % 100;
    node.end[0] = node.losing[0] + gen_captures(pos, storage + node.losing[0]);
    node.depth[0] = 0;
    while (node.end[0] > node.losing[0]) {
        Move m = take_best_capture(0);
        node.best[0] = (int)(random_bits() % 20001) - 10000;
        node.alpha[0] = random_bits() % 8 ? node.best[0] + random_bits() % 1000 : INFINITE;
        wins_too_little(0, m);
    }
    n = gen_quiets(pos, storage + node.losing[0]);
    node.end[0] = node.losing[0] + n;
    while (node.end[0] > node.losing[0]) {
        find_best_quiet(0);
        node.end[0]--;
        if (random_bits() % 8 == 0) refuted[random_bits() % 6][random_bits() & 0x7F] = 255;
    }
    if (n) {
        Move m = storage[node.losing[0] + random_bits() % n];
        for (int i = 0; i < 768; i++) refuted[i >> 7][i & 127] = random_bits();
        for (int i = 0; i < 4; i++) add_history(pos, m, 1 + random_bits() % (i ? 9 : 31));
    }
    memcpy(refuted, kept, sizeof kept);
}

/* Every pseudo-legal move of a node, not only those the search asks about, and some that are
 * not. */
static void check_all_moves(const Position *p, bool checked, uint8_t checker)
{
    Move moves[MAX_MOVES];
    bool legal[MAX_MOVES];
    int captures = gen_captures(p, moves), n = captures + gen_quiets(p, moves + captures);

    load_state(p);
    for (int i = 0; i < n + 10; i++) {
        Move m = i < n ? moves[i] : (Move)random_bits();
        uint8_t king = p->list_sq[p->side][0];
        if (i >= n && i % 2)                /* by a piece of the side to move */
            m = (m & 0xFF00) | p->list_sq[p->side][m & 15];
        if (i == n) m = (uint8_t)(king + 2) << 8 | king;    /* as if castling */
        if (i == n + 1) m = (uint8_t)(king - 2) << 8 | king;
        if (present(MOVE_PSEUDO_LEGAL)) run_pseudo_legal(p, m, i < n || model_move_pseudo_legal(p, m));
        if (present(IS_QUIET) && i < n) run_is_quiet(p, m, i >= captures);
        if (present(IS_QUIET) && i >= n && p == pos)        /* a move of another position */
            run_is_quiet(p, m & 0x7777, model_is_quiet(m & 0x7777));
        if (present(EXCHANGE_OK) && i < captures) run_exchange(p, m, model_exchange_sign(p, m) >= 0);
    }
    check_memory(EXCHANGE_OK, p);
    /* Before the state is loaded: these answers run square_attacked with a move on the board. */
    if (!present(MOVE_LEGAL)) return;
    for (int i = 0; i < n; i++) legal[i] = model_move_legal_if(p, moves[i], checked);
    load_state(p);
    cpu.mem[at.checker] = checker;
    for (int i = 0; i < n; i++) run_move_legal(p, moves[i], legal[i]);
    check_memory(MOVE_LEGAL, p);
}

static void run_in_check(int routine, const Position *p, bool checked, uint8_t checker)
{
    load_state(p);
    if (routine == IN_CHECK_AFTER) {
        uint8_t i = p->ply - 1, from = p->undo_from[i], to = p->undo_to[i];
        set_move(node.move[i]);
        if (is_castling(p->undo_piece[i], from, to)) cpu.mem[at.mv_to] = castle_rook_to(to);
    }
    *asked = '\0';
    run(routine, p, ANY, ANY, ANY);
    check_memory(routine, p);
    check_carry(routine, p, checked, checked ? "no check found" : "a check found");
    if ((checked || routine == IN_CHECK) && cpu.a != checker) wrong(routine, p, "checker");
}

/* The search asks at the root, and else after a move. make will send en passant captures to
 * in_check. */
bool in_check(const Position *p)
{
    static uint64_t nodes;
    bool checked, after_move = p->ply && node.move[p->ply - 1]
                               && (p->undo_cap_sq[p->ply - 1] == NONE
                                   || p->undo_cap_sq[p->ply - 1] == p->undo_to[p->ply - 1]);
    uint8_t checker;

    nesting++;
    checked = model_in_check(p);
    nesting--;
    checker = checked ? find_checker(p) : NONE;
    if (after_move && present(IN_CHECK_AFTER)) run_in_check(IN_CHECK_AFTER, p, checked, checker);
    if (present(IN_CHECK)) {
        nesting += after_move;
        run_in_check(IN_CHECK, p, checked, checker);
        nesting -= after_move;
    }
    if (++nodes % 3 == 0 || !p->ply) {      /* odd, so both sides get their turn */
        nesting++;
        if (!p->ply && p == pos) check_order();
        check_all_moves(p, checked, checker);
        square_attacked(p, checks & 0x77, WHITE);
        square_attacked(p, checks & 0x77, BLACK);
        nesting--;
    }
    return checked;
}

/* ---- measurement ---- */

static void search_here(Position *p, uint32_t nodes, bool counted)
{
    Limits l = { .nodes = nodes };
    Result r;

    counting = counted;
    search(p, &l, &r);
    counting = false;
    if (!counted) return;
    check_table();
    searched += r.nodes;
    positions++;
}

/* ---- random games ---- */

/* The legal moves of p, by the model alone. */
static int model_legal_moves(const Position *p, Move *legal)
{
    Move moves[MAX_MOVES];
    int n = model_gen_captures(p, moves), count = 0;
    bool checked = model_in_check(p);

    n += model_gen_quiets(p, moves + n);
    for (int i = 0; i < n; i++)
        if (model_move_legal_if(p, moves[i], checked)) legal[count++] = moves[i];
    return count;
}

/* Random moves and passes from p to the last ply, then up and down, most of it about where
 * positions become deep, and back to p. Every second one is evaluated, for that must not change
 * what the others find. */
static void walk(Position *p)
{
    int steps = 0;

    pos = p;
    while (steps < 100 || p->ply) {
        Move moves[MAX_MOVES], m = 0;
        bool up = p->ply < 14 || (steps < MAX_PLY ? p->ply < MAX_PLY : random_bits() % 32 >= p->ply);
        int legal = up && steps < 100 ? model_legal_moves(p, moves) : 0;
        steps++;
        if (legal) {
            if (model_in_check(p) || random_bits() % 16) m = moves[random_bits() % legal];
            node.move[p->ply] = m;
            if (m) pos_make(p, m);
            else pos_make_null(p);
        } else if (!p->ply) return;
        else if (node.move[p->ply - 1]) pos_unmake(p);
        else pos_unmake_null(p);
        pos_is_repetition(p);
        if (random_bits() % 2) evaluate();
#ifdef EVAL_CLASSIC
        for (int i = 0; i < 4; i++) {
            int16_t beta = eval_estimate(p) + (int)(random_bits() % 1300) - 650;
            evaluate_near(random_bits() % 6, beta - (random_bits() % 8 ? 1 : 256 + (random_bits() & 1)), beta);
        }
#endif
    }
}

/* Plays as many games, each of up to 300 half-moves, and prints what they had. Every third
 * keeps to moves that can be taken back while it has any. Castling and en passant are too rare in
 * random play, so they are taken wherever they are legal. */
static void play_games(const char *image, int count)
{
    int longest = 0, moves_made = 0, castled[2][2] = { { 0 } }, en_passant = 0, promoted[6] = { 0 };

    for (int game = 0; game < count; game++) {
        Position p;
        fill ^= 0xFF;
        load_image(image);
        clear_cache();
        read_position(&p, "startpos");
        for (int i = 0; i < 300; i++) {
            Move moves[MAX_MOVES], quiet[MAX_MOVES], m;
            int legal = model_legal_moves(&p, moves), back = 0;
            if (!legal) break;
            for (int k = 0; k < legal; k++)
                if (p.board[move_to(moves[k])] == EMPTY
                    && PIECE_TYPE(p.board[move_from(moves[k])]) != PAWN) quiet[back++] = moves[k];
            m = game % 3 == 0 && i > 20 && back ? quiet[random_bits() % back]
                                                : moves[random_bits() % legal];
            for (int k = 0; k < legal; k++) {
                uint8_t from = move_from(moves[k]);
                if (is_en_passant(&p, moves[k])
                    || is_castling(p.board[from], from, move_to(moves[k]))) m = moves[k];
            }
            uint8_t from = move_from(m), to = move_to(m), piece = p.board[from];
            if (is_castling(piece, from, to)) castled[p.side][to < from]++;
            en_passant += is_en_passant(&p, m);
            if (PIECE_TYPE(piece) == PAWN && ((to & 0x70) == 0x00 || (to & 0x70) == 0x70))
                promoted[move_promotion(m)]++;
            node.move[0] = m;
            pos_make(&p, m);                /* commit leaves no evaluation that could be compared */
            evaluate_both(&p);
            pos_unmake(&p);
            pos_commit(&p, m);
            pos_is_repetition(&p);
            evaluate_both(&p);
            moves_made++;
            if (p.halfmove > longest) longest = p.halfmove;
            if (i == game) walk(&p);
        }
    }
    printf("%d games, %d moves agree: %d reversible in a row, castling %d %d %d %d, "
           "en passant %d, promotions %d %d %d %d\n", count, moves_made, longest,
           castled[WHITE][0], castled[WHITE][1], castled[BLACK][0], castled[BLACK][1],
           en_passant, promoted[QUEEN], promoted[ROOK], promoted[BISHOP], promoted[KNIGHT]);
}

/* ---- perft ---- */

/* Counts the legal moves at a depth with the core's routines on the core's memory alone; the
 * position is only for messages. */
static uint64_t count_moves(const Position *root, int depth)
{
    uint16_t start = cpu.mem[at.end] | cpu.mem[at.end + 1] << 8, stop;
    uint8_t checker = cpu.mem[at.checker];
    uint64_t count = 0;

    run(GEN_CAPTURES, root, ANY, ANY, ANY);
    run(GEN_QUIETS, root, ANY, ANY, ANY);
    stop = cpu.mem[at.end] | cpu.mem[at.end + 1] << 8;
    for (uint16_t i = start; i < stop; i++) {
        set_move(cpu.mem[i] | cpu.mem[i + storage_size] << 8);
        run(MOVE_LEGAL, root, ANY, ANY, ANY);
        if (!(cpu.status & FLAG_C)) continue;
        run(MAKE, root, ANY, ANY, ANY);
        if (depth == 1) count++;
        else {
            run(cpu.status & FLAG_C ? IN_CHECK : IN_CHECK_AFTER, root, ANY, ANY, ANY);
            cpu.mem[at.checker] = cpu.status & FLAG_C ? cpu.a : NONE;
            count += count_moves(root, depth - 1);
        }
        run(UNMAKE, root, ANY, ANY, ANY);
        cpu.mem[at.checker] = checker;
    }
    cpu.mem[at.end] = start;
    cpu.mem[at.end + 1] = start >> 8;
    return count;
}

static void count_positions(int depth, char *const *fens, int count)
{
    for (int i = 0; i < count; i++) {
        Position p;
        uint64_t moves;
        if (!pos_from_fen(&p, fens[i])) fail("bad position: %s", fens[i]);
        load_state(&p);
        cpu.mem[at.checker] = find_checker(&p);
        cpu.mem[at.end] = at.storage_from;
        cpu.mem[at.end + 1] = at.storage_from >> 8;
        *asked = '\0';
        moves = count_moves(&p, depth);
        check_memory(UNMAKE, &p);
        evaluate_both(&p);
        printf("%llu\n", (unsigned long long)moves);
    }
}

/* ---- main ---- */

static long number(const char *text)
{
    char *end;
    long n = strtol(text, &end, 10);

    if (*end || n < 1 || n > 1000000) fail("not a number from 1 to 1000000: %s", text);
    return n;
}

int main(int argc, char **argv)
{
    bool games = argc == 4 && !strcmp(argv[2], "games");
    bool counts = argc > 4 && !strcmp(argv[2], "perft");
    bool stores = argc == 4 && !strcmp(argv[2], "table");
    bool limits = argc > 3 && !strcmp(argv[2], "limits");
    bool alone = games || counts || stores || limits;
    double all = 0;

    if (argc != 4 && !alone) {
        fprintf(stderr, "usage: shadow IMAGE POSITIONS NODES | shadow IMAGE games COUNT"
                        " | shadow IMAGE perft DEPTH FEN...\n"
                        "       shadow IMAGE table COUNT | shadow IMAGE limits FEN...\n");
        return 2;
    }
    read_symbols(argv[1]);
    find_layout();
    cpu.write_hook = log_write;
    if (BANKED) cpu.read_hook = open_read;
    for (int pass = 0; pass < (alone ? 1 : 2); pass++) {
        fill = pass ? 0x55 : 0xAA;
        load_image(argv[1]);
        if (BANKED) cpu.mem[1] = ROMS_IN;
        if (!pass) find_routines();
        if (games) play_games(argv[1], number(argv[3]));
        else if (counts) count_positions(number(argv[3]), argv + 4, argc - 4);
        else if (stores) check_stores(number(argv[3]));
        else if (limits) check_limits(argv + 3, argc - 3);
        else {
            uint32_t nodes = number(argv[3]);
            search_file(argv[2], &nodes, 1);
        }
    }
    if (!checks) fail("nothing was checked");
    if (alone) {
        printf("most cycles of a call:");
        for (int i = 0; i < ROUTINES; i++) printf(" %s %u", routines[i].name, routines[i].most);
        puts("");
        return 0;
    }

    printf("%-18s %10s %10s %10s %10s\n", "", "calls/node", "cycles", "per node", "most");
    for (int i = 0; i < ROUTINES; i++) {
        double calls = (double)routines[i].calls / searched;
        double cycles = (double)routines[i].cycles / searched;
        if (!present(i)) continue;
        printf("%-18s %10.4f %10.1f %10.1f %10u\n", routines[i].name, calls,
               calls > 0 ? cycles / calls : 0, cycles, routines[i].most);
        all += cycles;
    }
    printf("%-18s %10s %10s %10.1f\n", "all", "", "", all);
    printf("%d positions, %llu nodes, %llu calls agree\n", positions / 2,
           (unsigned long long)searched / 2, (unsigned long long)checks);
    return 0;
}
