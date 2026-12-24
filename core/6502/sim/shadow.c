/* The 6502 core against the model, routine by routine, during the model's own searches.
 *
 *   shadow IMAGE POSITIONS NODES       in searches of the model
 *   shadow --project IMAGE POSITIONS NODES     the same, and what the whole engine would cost
 *   shadow IMAGE games COUNT           in random games, played with commit
 *   shadow IMAGE table COUNT           random stores, the whole table compared after each
 *   shadow IMAGE limits FEN...         has_room from every start, fifty_out_of_reach for all clocks
 *   shadow IMAGE perft DEPTH FEN...    the core alone counts the moves
 *
 * IMAGE.bin and IMAGE.sym are the linked core and its symbols. POSITIONS has a line per
 * position, as run_timing's: startpos|fen FEN [moves MOVE...]; the position two moves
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
 * The evaluation follows the game in the core's own memory: it is set up by eval_reset, kept by
 * make and unmake, and never written here. So does the table: only table_store writes it. After
 * each store the two entries it may write are compared, after each search the whole table. All else
 * is written before each call.
 *
 * Cycles include the JSR and RTS. A call made by another wrapped routine is checked but
 * not counted, since the cycles of the outer one include it. */
#include <ctype.h>

#include "moves.h"
#include NET_WEIGHTS

static void reset_evaluation(Position *p);
static int16_t evaluate_both(const Position *p);

/* The model in one piece, each wrapped function under another name where it is defined and
 * under its own where it is called. */
#define square_attacked   model_square_attacked
#define pos_make          model_pos_make
#define pos_unmake        model_pos_unmake
#define pos_make_null     model_pos_make_null
#define pos_unmake_null   model_pos_unmake_null
#define pos_commit        model_pos_commit
#define pos_is_repetition model_pos_is_repetition
#define eval_reset(p)     reset_evaluation(p)
#include "position.c"
#undef square_attacked
#undef pos_make
#undef pos_unmake
#undef pos_make_null
#undef pos_unmake_null
#undef pos_commit
#undef pos_is_repetition
#undef eval_reset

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
#define eval(p) evaluate_both(p)
#include "search_for_shadow.c"
#undef eval
#define main     model_main
#define is_quiet main_is_quiet      /* search.c has another one */
#include "main.c"
#undef main
#undef is_quiet

#include "nmos6502.h"

#define CALLER 0x0300

static cpu6502_t cpu;
static uint8_t fill;

/* ---- image ---- */

static struct { char name[32]; char type; uint16_t address; } symbols[2048];
static int symbol_count;

static int find_symbol(const char *name)
{
    for (int i = 0; i < symbol_count; i++)
        if (!strcmp(symbols[i].name, name)) return symbols[i].address;
    return -1;
}

static uint16_t symbol(const char *name)
{
    int address = find_symbol(name);

    if (address < 0) fail("the image has no symbol %s", name);
    return address;
}

/* The name of what is at an address: the last symbol up to it. Constants, which are absolute
 * and in capitals, are no names of places. */
static const char *place(uint16_t address)
{
    static char text[64];
    int best = -1;

    for (int i = 0; i < symbol_count; i++) {
        if (tolower(symbols[i].type) == 'a' && isupper(symbols[i].name[0])) continue;
        if (symbols[i].address <= address
            && (best < 0 || symbols[i].address > symbols[best].address)) best = i;
    }
    if (best < 0) snprintf(text, sizeof text, "%04x", address);
    else snprintf(text, sizeof text, "%s+%d (%04x)", symbols[best].name,
                  address - symbols[best].address, address);
    return text;
}

static void read_symbols(const char *image)
{
    char path[1024];
    unsigned long address;
    FILE *f;

    snprintf(path, sizeof path, "%s.sym", image);
    if (!(f = fopen(path, "r"))) fail("cannot read %s", path);
    while (symbol_count < 2048
           && fscanf(f, "%lx %c %31s", &address, &symbols[symbol_count].type,
                     symbols[symbol_count].name) == 3)
        symbols[symbol_count++].address = address;
    if (!feof(f)) fail("%s: malformed or too long", path);
    fclose(f);
}

static void load_image(const char *image)
{
    char path[1024];
    uint16_t start = symbol("image_start");
    size_t size;
    FILE *f;

    memset(cpu.mem, fill, sizeof cpu.mem);
    snprintf(path, sizeof path, "%s.bin", image);
    if (!(f = fopen(path, "rb"))) fail("cannot read %s", path);
    size = fread(cpu.mem + start, 1, sizeof cpu.mem - start, f);
    if (!size || fgetc(f) != EOF) fail("%s: bad size", path);
    fclose(f);
}

/* ---- the model's state in the core's memory ---- */

/* Addresses of layout.inc. */
static struct {
    uint16_t zp, zp_end, work, work_end, joined;
    uint16_t acc_own, acc_other, acc_high, side, castle, ep, ply;
    uint16_t others, king_w, king_b, checker, mv_from, mv_to, mv_code;
    uint16_t fullmove, edge_below, board, slots, edge_above, list_sq, list_piece;
    uint16_t undo_from, undo_to, undo_cap_slot, undo_castle, undo_ep, halfmoves, reversibles;
    uint16_t now_hash, end, storage_from, storage_to;
    uint16_t history, losing, victim, node_alpha_low, node_alpha_high, node_best_low, node_best_high;
    uint16_t node_move_from, node_move_to, node_depth, other_search, found_score;
    uint16_t table_ptr, table_first, table_second;
    uint16_t PATCH, evaluate_ply, evaluate_white, evaluate_black, log_top, deep_from;
} at;
static int plies, past_size;        /* that have accumulators; bytes of a plane of hashes */
static int centre[8];               /* of the units: see gen_tables.c */
static int storage_size;            /* moves that the image has room for */

static void find_layout(void)
{
#define FIND(name) at.name = symbol(#name)
    at.zp = symbol("ZP");
    at.work = symbol("WORK");
    at.joined = symbol("JOINED");
    FIND(zp_end); FIND(work_end);
    FIND(acc_own); FIND(acc_other); FIND(acc_high); FIND(side); FIND(castle); FIND(ep);
    FIND(ply); FIND(others);
    FIND(king_w); FIND(king_b); FIND(checker); FIND(mv_from); FIND(mv_to); FIND(mv_code);
    FIND(fullmove); FIND(edge_below); FIND(board); FIND(slots); FIND(edge_above);
    FIND(list_sq); FIND(list_piece);
    FIND(undo_from); FIND(undo_to); FIND(undo_cap_slot); FIND(undo_castle); FIND(undo_ep);
    FIND(halfmoves); FIND(reversibles); FIND(now_hash); FIND(end);
    FIND(storage_from); FIND(storage_to); FIND(PATCH); FIND(evaluate_ply);
    FIND(history); FIND(losing); FIND(victim);
    FIND(node_alpha_low); FIND(node_alpha_high); FIND(node_best_low); FIND(node_best_high);
    FIND(node_move_from); FIND(node_move_to); FIND(node_depth); FIND(other_search);
    FIND(table_ptr); FIND(table_first); FIND(table_second);
    if (find_symbol("found_score") >= 0) FIND(found_score);
    FIND(evaluate_white); FIND(evaluate_black); FIND(log_top); FIND(deep_from);
#undef FIND
    plies = symbol("PLIES");
    past_size = symbol("PAST");
    storage_size = at.storage_to - at.storage_from;
}

static const char *wrong_name;      /* the first byte that differs, if any */
static int wrong_index, wrong_value, right_value;

/* Writes a byte of the state, or compares it. */
static void state_byte(bool load, const char *name, int address, int index, uint8_t value)
{
    uint8_t *byte = &cpu.mem[address + index];

    if (load) *byte = value;
    else if (*byte != value && !wrong_name) {
        wrong_name = name;
        wrong_index = index;
        wrong_value = *byte;
        right_value = value;
    }
}

static uint8_t slot_code(int side, uint8_t slot)
{
    return slot == NONE ? 0x80 : (side ? 0xC2 : 0xA0) + slot;
}

/* What unmake needs to know of the kind of move: see position.s. */
static uint8_t undo_kind(const Position *p, int i)
{
    uint8_t piece = p->undo_piece[i], to = p->undo_to[i], cap_sq = p->undo_cap_sq[i];
    uint8_t taken = cap_sq == NONE ? 0x80 : slot_code(!PIECE_SIDE(piece), p->undo_cap_slot[i]);

    if (is_castling(piece, p->undo_from[i], to)) return 0x01;
    if (PIECE_TYPE(piece) == PAWN && ((to & 0x70) == 0x00 || (to & 0x70) == 0x70)) return taken & 0x7F;
    if (cap_sq == NONE) return PIECE_TYPE(piece) == KING ? 0x81 : 0x80;
    return cap_sq == to ? taken : taken & 0x7F;
}

/* Has the core an evaluation that follows the model's? */
static bool following;

static void note(const char *name, int index, int value, int right)
{
    if (value == right || wrong_name) return;
    wrong_name = name;
    wrong_index = index;
    wrong_value = value & 0xFFFF;
    right_value = right & 0xFFFF;
}

/* The state of the evaluation: the sums, from the low bytes and the high ones, and what is
 * patched for the high ones in both copies of the evaluation. In a deep position it is that of
 * the ply the core left it at: see eval.s. */
static void check_sums(const Position *p)
{
    static int16_t sums[MAX_PLY + 1][2][8];
    bool deep = cpu.mem[at.log_top] == 0xFF;
    int ply = deep ? cpu.mem[at.deep_from] : p->ply, side = p->side ^ ((p->ply - ply) & 1);

    memcpy(sums[p->ply], p->eval.sum, sizeof sums[0]);
    note("evaluate_ply", 0, cpu.mem[at.evaluate_ply], deep ? 0x4C : 0xA6);
    if (ply > p->ply - deep || ply >= plies - 1) {
        note("deep_from", 0, ply, p->ply);
        return;
    }
    for (int i = 0; i < 16; i++) {
        int view = i >> 3, u = i & 7, high = (int8_t)cpu.mem[at.acc_high + i];
        uint8_t row = plies * (high == 0 ? u : high > 0 ? 8 : 9), place = cpu.mem[at.PATCH + i];
        int low = (int8_t)cpu.mem[(view == side ? at.acc_own : at.acc_other) + plies * u + ply];
        note("unit", i, centre[u] + 256 * high + low, sums[ply][view][u]);
        note("evaluate_white", place, cpu.mem[at.evaluate_white + place], row);
        note("evaluate_black", place, cpu.mem[at.evaluate_black + place], row);
    }
}

/* Goes over all the model has but the evaluation. What it leaves behind as old data is left
 * out: undo entries from ply on, and those a null move does not write. */
static void visit_state(bool load, const Position *p)
{
#define BYTE(name, i, value) state_byte(load, #name, at.name, i, value)
    int past = p->game_history + p->ply;

    BYTE(side, 0, p->side << 3);
    BYTE(castle, 0, p->castle);
    BYTE(ep, 0, p->ep);
    BYTE(ply, 0, p->ply);
    BYTE(others, 0, p->others[WHITE]);
    BYTE(others, 1, p->others[BLACK]);
    BYTE(king_w, 0, at.joined + 0x78 - p->list_sq[WHITE][0]);
    BYTE(king_w, 1, at.joined >> 8);
    BYTE(king_b, 0, at.joined + 0x78 - p->list_sq[BLACK][0]);
    BYTE(king_b, 1, at.joined >> 8);
    BYTE(fullmove, 0, p->fullmove);
    BYTE(fullmove, 1, p->fullmove >> 8);

    for (int i = at.edge_below; i < at.board; i++) BYTE(edge_below, i - at.edge_below, 0x80);
    for (int i = at.edge_above; i & 0xFF; i++) BYTE(edge_above, i - at.edge_above, 0x80);
    for (int sq = 0; sq < 128; sq = (sq + 9) & ~8) {
        BYTE(board, sq, p->board[sq]);
        BYTE(slots, sq, slot_code(PIECE_SIDE(p->board[sq]), p->slot[sq]));
    }
    for (int side = 0; side < 2; side++) {
        for (int i = 0; i < 16; i++) {
            BYTE(list_sq, 34 * side + i, p->list_sq[side][i]);
            BYTE(list_piece, 34 * side + i, p->list_piece[side][i]);
        }
        BYTE(list_sq, 34 * side + 16, 0x78);
        BYTE(list_piece, 34 * side + 16, 0);
    }

    for (int i = 0; i < p->ply; i++) {
        BYTE(undo_ep, i, p->undo_ep[i]);
        BYTE(halfmoves, i, p->undo_halfmove[i]);
        BYTE(reversibles, i, p->undo_reversible[i]);
        BYTE(undo_from, i, node.move[i]);
        BYTE(undo_to, i, node.move[i] >> 8);
        if (!node.move[i]) continue;
        BYTE(undo_castle, i, p->undo_castle[i]);
        BYTE(undo_cap_slot, i, undo_kind(p, i));
    }
    BYTE(halfmoves, p->ply, p->halfmove);
    BYTE(reversibles, p->ply, p->reversible);
    for (int i = 0; i <= past; i++)
        for (int k = 0; k < 4; k++)
            BYTE(now_hash, k * past_size + i - p->game_history,
                 (i < past ? p->history[i] : p->hash) >> 8 * k);
#undef BYTE
}

static void load_state(const Position *p) { visit_state(true, p); }

/* False when the core's memory differs, and the wrong_ variables say where. */
static bool check_state(const Position *p)
{
    wrong_name = NULL;
    visit_state(false, p);
    if (following) check_sums(p);
    return !wrong_name;
}

/* ---- calls ---- */

enum { MOVE_LEGAL, IN_CHECK_AFTER, IN_CHECK, ATTACK_SCAN, GEN_CAPTURES, GEN_QUIETS, MAKE,
       UNMAKE, MAKE_NULL, UNMAKE_NULL, COMMIT, IS_REPETITION, EVAL_RESET, EVALUATE_NET,
       MOVE_PSEUDO_LEGAL, IS_QUIET, EXCHANGE_OK, TAKE_BEST_CAPTURE, WINS_TOO_LITTLE,
       FIND_BEST_QUIET, ADD_HISTORY, HALVE_HISTORY, TABLE_FIND, TABLE_READ, TABLE_STORE, EVALUATE,
       HAS_ROOM, HAS_PIECE, FIFTY_OUT_OF_REACH, ROUTINES };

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
    [MAKE] = { .name = "make", .limit = 2500 },
    [UNMAKE] = { .name = "unmake", .limit = 2500 },
    [MAKE_NULL] = { .name = "make_null", .limit = 2500 },
    [UNMAKE_NULL] = { .name = "unmake_null", .limit = 2500 },
    [COMMIT] = { .name = "commit", .limit = 10000 },
    [IS_REPETITION] = { .name = "is_repetition", .limit = 2000 },
    [EVAL_RESET] = { .name = "eval_reset", .limit = 25000 },
    [EVALUATE_NET] = { .name = "evaluate_net", .limit = 25000 },
    [MOVE_PSEUDO_LEGAL] = { .name = "move_pseudo_legal", .limit = 500 },
    [IS_QUIET] = { .name = "is_quiet", .limit = 100 },
    [EXCHANGE_OK] = { .name = "exchange_ok", .limit = 5000 },
    [TAKE_BEST_CAPTURE] = { .name = "take_best_capture", .limit = 5000 },
    [WINS_TOO_LITTLE] = { .name = "wins_too_little", .limit = 200 },
    [FIND_BEST_QUIET] = { .name = "find_best_quiet", .limit = 10000 },
    [ADD_HISTORY] = { .name = "add_history", .limit = 8000 },
    [HALVE_HISTORY] = { .name = "halve_history", .limit = 8000 },
    [TABLE_FIND] = { .name = "table_find", .limit = 200 },
    [TABLE_READ] = { .name = "table_read", .limit = 200 },
    [TABLE_STORE] = { .name = "table_store", .limit = 600 },
    [EVALUATE] = { .name = "evaluate", .limit = 26000 },
    [HAS_ROOM] = { .name = "has_room", .limit = 1000 },
    [HAS_PIECE] = { .name = "has_piece", .limit = 500 },
    [FIFTY_OUT_OF_REACH] = { .name = "fifty_out_of_reach", .limit = 50 },
};

/* What a routine may leave changed, by symbol + offset. */
enum { STATE, JUNK };               /* junk is overwritten before every call */
/* Sizes. */
enum { TABLE = -3,                  /* the transposition table */
       STORAGE = -1,                /* both halves of the move storage */
       PATCHES = -2 };              /* where evaluate_net finds the units, from a copy of it on */

/* Several routines at once, as bits. */
enum { ONE_MOVE = 1 << MAKE | 1 << COMMIT, TAKEN_BACK = 1 << UNMAKE,
       PASSES = 1 << MAKE_NULL | 1 << UNMAKE_NULL,
       BOTH_WAYS = ONE_MOVE | TAKEN_BACK,
       EVALUATES = 1 << EVALUATE_NET | 1 << EVALUATE,
       TAKES = 1 << TAKE_BEST_CAPTURE | 1 << FIND_BEST_QUIET };

static const struct { uint32_t routines; const char *name; int offset, size, kind; } may_change[] = {
    { 1 << MOVE_LEGAL, "scratch", 0, 16, JUNK },
    { 1 << MOVE_LEGAL, "legal_jump_w", 1, 1, JUNK },
    { 1 << MOVE_LEGAL, "legal_jump_b", 1, 1, JUNK },
    { 1 << MOVE_LEGAL, "walk_step", 1, 1, JUNK },
    { 1 << IN_CHECK_AFTER, "scratch", 0, 16, JUNK },
    { 1 << IN_CHECK_AFTER, "check_jump_w", 1, 1, JUNK },
    { 1 << IN_CHECK_AFTER, "check_jump_b", 1, 1, JUNK },
    { 1 << IN_CHECK_AFTER, "walk_step", 1, 1, JUNK },
    { 1 << IN_CHECK, "scratch", 0, 16, JUNK },
    { 1 << IN_CHECK, "walk_step", 1, 1, JUNK },
    { 1 << GEN_CAPTURES, "end", 0, 2, STATE },
    { 1 << GEN_CAPTURES, "scratch", 0, 4, JUNK },
    { 1 << GEN_CAPTURES, "put_from", 2, 1, JUNK },
    { 1 << GEN_CAPTURES, "put_to", 2, 1, JUNK },
    { 1 << GEN_CAPTURES, "storage_from", 0, STORAGE, STATE },
    { 1 << GEN_QUIETS, "end", 0, 2, STATE },
    { 1 << GEN_QUIETS, "scratch", 0, 5, JUNK },
    { 1 << GEN_QUIETS, "storage_from", 0, STORAGE, STATE },
    { BOTH_WAYS, "scratch", 0, 16, JUNK },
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
    { ONE_MOVE | PASSES | 1 << EVAL_RESET, "acc_own", 0, 10 * 16, STATE },
    { ONE_MOVE | PASSES | 1 << EVAL_RESET, "acc_other", 0, 10 * 16, STATE },
    { BOTH_WAYS | PASSES | 1 << EVAL_RESET, "acc_high", 0, 16, STATE },
    { BOTH_WAYS | PASSES | 1 << EVAL_RESET, "log_top", 0, 1, STATE },
    { ONE_MOVE, "acc_log", 0, 64, STATE },
    { ONE_MOVE | PASSES, "log_base", 0, 16, STATE },
    { ONE_MOVE | PASSES, "deep_from", 0, 1, STATE },
    { BOTH_WAYS | PASSES | 1 << EVAL_RESET, "evaluate_ply", 0, 3, STATE },
    { BOTH_WAYS | PASSES | 1 << EVAL_RESET, "evaluate_white", 0, PATCHES, STATE },
    { BOTH_WAYS | PASSES | 1 << EVAL_RESET, "evaluate_black", 0, PATCHES, STATE },
    /* The last column, in a deep position. */
    { EVALUATES, "acc_own", 0, 8 * 16, STATE },
    { EVALUATES, "acc_other", 0, 8 * 16, STATE },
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
    { 1 << TABLE_READ, "scratch", 2, 3, JUNK },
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
            if (size == TABLE) size = 8 * TT_ENTRIES;
            for (int k = 0; k < size; k++) {
                int offset = may_change[i].size == PATCHES ? cpu.mem[at.PATCH + k] : k;
                uint16_t address = symbol(may_change[i].name) + may_change[i].offset + offset;
                allowed[address] |= 1u << routine;
                if (may_change[i].kind != JUNK) continue;
                if (junk_count[routine] == 64) fail("too much junk");
                junk[routine][junk_count[routine]++] = address;
            }
        }
    following = present(EVAL_RESET) && present(MAKE) && present(UNMAKE) && present(MAKE_NULL)
                && present(UNMAKE_NULL) && present(COMMIT);
}

/* Every byte written during a call, with the value it had before. */
static struct { uint16_t address; uint8_t before; } written[65536];
static int written_count;
static uint64_t written_in[65536];  /* the call that last wrote it */

static bool counting;
static int nesting;                 /* wrapped routines under way, or a call of our own */
static uint64_t checks;

static void log_write(cpu6502_t *c, uint16_t address, uint8_t value)
{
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
    do {
        nmos6502_step(&cpu);
        if (cpu.cycles > limit) wrong(routine, p, "over its limit of cycles");
    } while (cpu.pc != CALLER + 3);
    if (cpu.sp != 0xFD) wrong(routine, p, "stack");
    if ((cpu.status & (FLAG_I | FLAG_D)) != FLAG_I) wrong(routine, p, "I or D changed");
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

void pos_make(Position *p, Move m)
{
    Position before = *p;

    if (present(MAKE)) run_make(MAKE, p, m);
    model_pos_make(p, m);
    if (present(MAKE)) check_make(MAKE, &before, p, m);
}

void pos_commit(Position *p, Move m)
{
    Position before = *p;

    if (present(COMMIT)) run_make(COMMIT, p, m);
    model_pos_commit(p, m);
    if (present(COMMIT)) check_make(COMMIT, &before, p, m);
}

/* The others that go from one position to the next. */
static void step(int routine, Position *p, void (*model)(Position *))
{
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
static void reset_evaluation(Position *p) { step(EVAL_RESET, p, eval_reset); }

bool pos_is_repetition(const Position *p)
{
    bool repeated = model_pos_is_repetition(p);

    if (present(IS_REPETITION)) {
        load_state(p);
        *asked = '\0';
        run(IS_REPETITION, p, ANY, ANY, ANY);
        check_memory(IS_REPETITION, p);
        check_carry(IS_REPETITION, p, repeated, repeated ? "not seen" : "seen, but it was not");
    }
    return repeated;
}

static int16_t evaluate_both(const Position *p)
{
    int16_t score = eval(p), got;
    char what[64];

    if (following && present(EVALUATE_NET)) {
        load_state(p);
        *asked = '\0';
        run(EVALUATE_NET, p, ANY, ANY, ANY);
        check_memory(EVALUATE_NET, p);
        got = cpu.a | cpu.x << 8;
        snprintf(what, sizeof what, "score %d, not %d", got, score);
        if (got != score) wrong(EVALUATE_NET, p, what);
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
        for (int i = 0; i < 4 * MAX_PLY; i++) cpu.mem[at.node_alpha_low + i] = random_bits();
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

#if TT_ENTRIES
/* Where the core has a byte of the model's entry i: see table.s. */
enum { HASH_16, HASH_24, HASH_8, BOUND_DEPTH_AT, MOVE_FROM, MOVE_TO, SCORE_LOW, SCORE_HIGH };

static uint16_t table_place(int i, int page)
{
    return (i & 1 ? at.table_second : at.table_first) + 256 * page + (i >> 1);
}

static void check_entry(int i)
{
    const TableEntry *e = &table[i];
    const uint8_t right[8] = { e->lock[1], e->lock[2], e->lock[0], e->bound_depth, e->move,
                               e->move >> 8, e->score, e->score >> 8 };
    static const char *const NAMES[8] = { "hash bits 16 of entry", "hash bits 24 of entry",
        "hash bits 8 of entry", "bound and depth of entry", "from of entry", "to of entry",
        "score, low, of entry", "score, high, of entry" };

    note(NAMES[BOUND_DEPTH_AT], i, cpu.mem[table_place(i, BOUND_DEPTH_AT)], e->bound_depth);
    for (int page = 0; e->bound_depth && page < 8; page++)
        note(NAMES[page], i, cpu.mem[table_place(i, page)], right[page]);
}
#endif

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
static void clear_all(void)
{
    search_clear();
#if TT_ENTRIES
    for (int i = 0; i < TT_ENTRIES; i++) cpu.mem[table_place(i, BOUND_DEPTH_AT)] = 0;
#endif
}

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
    if (cpu.y != (hash & (TT_ENTRIES - 1)) >> 1) wrong(TABLE_FIND, pos, "Y is not the place");
    if (*found) {
        int16_t score = e->score, got;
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
        note("found_score", 0, got, score);
        wrong_byte(TABLE_READ, pos);
    }
#endif
    return e;
}

/* The entry that changes is one of two; that the core writes nothing else of the table shows here,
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
    for (int i = 0; i < 7 * MAX_PLY; i++) cpu.mem[at.node_alpha_low + i] = random_bits();
    cpu.mem[at.node_best_low + ply] = score;
    cpu.mem[at.node_best_high + ply] = score >> 8;
    cpu.mem[at.node_move_from + ply] = move;
    cpu.mem[at.node_move_to + ply] = move >> 8;
    cpu.mem[at.node_depth + ply] = depth;
    snprintf(asked, sizeof asked, "hash %08x: ", (unsigned)hash);
    run(TABLE_STORE, pos, bound | THIS_SEARCH, ANY, ANY);
#if TT_ENTRIES
    int i = hash & (TT_ENTRIES - 1);
    wrong_name = NULL;
    check_entry(i);
    check_entry(i ^ 1);
    wrong_byte(TABLE_STORE, pos);
    for (int k = 0; k < written_count; k++)
        if ((uint16_t)(written[k].address - at.table_first) < 8 * TT_ENTRIES
            && (written[k].address ^ table_place(i, 0)) & (TT_ENTRIES / 2 - 1))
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
    clear_all();
    memset(&cpu.mem[at.table_first], 0, 8 * TT_ENTRIES);    /* an empty entry can look like a hash */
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

    if (present(HAS_ROOM)) {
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

/* evaluate runs on into evaluate_net, which is measured by itself: what is counted here is the
 * rest, the test for a bare king and what follows from it. */
static int16_t evaluate(void)
{
    uint64_t net = routines[EVALUATE_NET].cycles;
    int16_t score = model_evaluate(), got;
    char what[64];

    if (!following || !present(EVALUATE)) return score;
    load_state(pos);
    *asked = '\0';
    run(EVALUATE, pos, ANY, ANY, ANY);
    routines[EVALUATE].cycles -= routines[EVALUATE_NET].cycles - net;
    check_memory(EVALUATE, pos);
    got = cpu.a | cpu.x << 8;
    snprintf(what, sizeof what, "score %d, not %d", got, score);
    if (got != score) wrong(EVALUATE, pos, what);
    return score;
}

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

/* Cuts the last word off line and returns it. */
static char *cut_word(char *line)
{
    char *space = strrchr(line, ' ');
    *space = '\0';
    return space + 1;
}

static void search_line(char *line, uint32_t nodes, uint64_t *searched)
{
    Position p;
    Limits l = { .nodes = nodes };
    Result r;
    char *moves = strstr(line, " moves ");
    const char *last[2] = { NULL, NULL };

    if (moves && strchr(moves + 7, ' ')) {
        last[1] = cut_word(line);
        last[0] = cut_word(line);
        if (!strcmp(moves, " moves")) *moves = '\0';
    }
    clear_all();
    read_position(&p, line);
    if (last[0]) search(&p, &l, &r);
    for (int i = 0; i < 2 && last[i]; i++) {
        Move m = find_legal_move(&p, last[i]);
        if (!m) fail("illegal move: %s", last[i]);
        pos_commit(&p, m);
    }
    counting = true;
    search(&p, &l, &r);
    counting = false;
    check_table();
    *searched += r.nodes;
}

static void search_file(const char *path, uint32_t nodes, int *positions, uint64_t *searched)
{
    char *line = NULL;
    size_t size = 0;
    ssize_t length;
    FILE *in = fopen(path, "r");

    if (!in) fail("cannot read %s", path);
    while ((length = getline(&line, &size, in)) >= 0) {
        if (length && line[length - 1] == '\n') line[--length] = '\0';
        if (!length) continue;
        search_line(line, nodes, searched);
        ++*positions;
    }
    free(line);
    if (ferror(in) || !*searched) fail("%s: nothing measured", path);
    fclose(in);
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

/* ---- projection ---- */

enum { MOVE_CYCLES = 14000000, CODE_LIMIT = 14336 };

/* The budgets of the plan, but for ordering and what follows it: those are operations a node of
 * the search of 2026-12-24 times the cycles assumed for each, as listed in RESULTS.md. The table
 * and control flow had targets, not counts; they keep them, plus or minus what the search changed.
 * A routine is measured in the line that planned for it. When all the routines of a line are in
 * the image and nothing else belongs to it, the line is written and nothing is left of its
 * budget; until then what they do not use of it is still to come. */
static const struct { const char *name; int budget; uint32_t routines; bool all_listed; }
cycle_lines[] = {
    { "make, unmake, evaluation", 1200 + 1830,
      BOTH_WAYS | PASSES | 1 << EVAL_RESET | 1 << EVALUATE_NET, true },
    { "generation, legality, in_check", 2200,
      1 << GEN_CAPTURES | 1 << GEN_QUIETS | 1 << MOVE_LEGAL | 1 << IN_CHECK_AFTER | 1 << IN_CHECK, true },
    { "ordering", 615,
      1 << MOVE_PSEUDO_LEGAL | 1 << IS_QUIET | 1 << EXCHANGE_OK | 1 << TAKE_BEST_CAPTURE
      | 1 << FIND_BEST_QUIET | 1 << ADD_HISTORY | 1 << HALVE_HISTORY, true },
    { "delta pruning", 12, 1 << WINS_TOO_LITTLE, true },
    { "rest of pruning", 157 - 12, 1 << HAS_PIECE | 1 << FIFTY_OUT_OF_REACH, false },
    { "hash table, repetition", 500 + 193 - 15,
      1 << IS_REPETITION | 1 << TABLE_FIND | 1 << TABLE_READ | 1 << TABLE_STORE, true },
    { "bound and window of an entry", 15, 0, false },
    { "bare-king test", 10, 1 << EVALUATE, true },
    { "control flow", 1000 - 105, 1 << HAS_ROOM, false },
};

/* The size table. A part is written when the image has its symbol; "" is not written yet. */
static const struct { const char *name; int estimate; const char *symbol; } size_parts[] = {
    { "hash keys", 871, "HASH_KEYS" },
    { "small tables", 480, "JOINED" },
    { "eval.s", 1500, "evaluate_net" },
    { "position.s", 1500, "make" },
    { "attack.s, attacks and legality", 800, "move_legal" },
    { "moves.s", 900, "gen_captures" },
    { "pseudo-legal", 300, "move_pseudo_legal" },
    { "exchange.s", 750, "exchange_ok" },
    { "table.s", 300, "table_find" },       /* the plan has 2,900 for both */
    { "search.s", 2900 - 300, "" },
    { "bareking.s", 300, "has_room" },
    { "api.s, fen.s", 1350, "" },
    { "book.s", 100, "" },
    { "jump table, header, parameters", 128, "" },
};

static void project(uint64_t searched)
{
    double budget = 0, measured = 0, left = 0;
    int estimate = 0, unwritten = 0, size = symbol("code_end") - symbol("image_start");

    printf("\nBudget, cycles per node            planned   measured       left\n");
    for (size_t i = 0; i < sizeof cycle_lines / sizeof *cycle_lines; i++) {
        bool written = cycle_lines[i].all_listed;
        double cycles = 0, rest;
        for (int k = 0; k < ROUTINES; k++) {
            if (!(cycle_lines[i].routines >> k & 1)) continue;
            if (present(k)) cycles += (double)routines[k].cycles / searched;
            else written = false;
        }
        rest = written || cycles > cycle_lines[i].budget ? 0 : cycle_lines[i].budget - cycles;
        printf("%-31s %10d %10.1f %10.1f\n", cycle_lines[i].name, cycle_lines[i].budget, cycles, rest);
        budget += cycle_lines[i].budget;
        measured += cycles;
        left += rest;
    }
    printf("%-31s %10.0f %10.1f %10.1f\n", "sum", budget, measured, left);
    printf("projected cycles per node: %.1f\n", measured + left);
    printf("node limit: %d\n", (int)(MOVE_CYCLES / (measured + left)));

    printf("\nSize, bytes                       estimate   measured  unwritten\n");
    for (size_t i = 0; i < sizeof size_parts / sizeof *size_parts; i++) {
        bool written = find_symbol(size_parts[i].symbol) >= 0;
        int rest = written ? 0 : size_parts[i].estimate;
        printf("%-31s %10d %10s %10d\n", size_parts[i].name, size_parts[i].estimate, "", rest);
        estimate += size_parts[i].estimate;
        unwritten += rest;
    }
    printf("%-31s %10d %10d %10d\n", "sum", estimate, size, unwritten);
    printf("projected bytes, estimates as they are: %d\n", size + unwritten);
    printf("projected bytes, estimates off as before: %.0f\n",
           size + (double)unwritten * size / (estimate - unwritten));
    printf("limit: %d\n", CODE_LIMIT);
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
    bool projecting = argc == 5 && !strcmp(argv[1], "--project");
    if (projecting) {
        argc--;
        argv++;
    }
    bool games = !projecting && argc == 4 && !strcmp(argv[2], "games");
    bool counts = argc > 4 && !strcmp(argv[2], "perft");
    bool stores = !projecting && argc == 4 && !strcmp(argv[2], "table");
    bool limits = argc > 3 && !strcmp(argv[2], "limits");
    bool alone = games || counts || stores || limits;
    uint64_t searched = 0;
    int positions = 0;
    double all = 0;

    if (argc != 4 && !alone) {
        fprintf(stderr, "usage: shadow IMAGE POSITIONS NODES | shadow IMAGE games COUNT"
                        " | shadow IMAGE perft DEPTH FEN...\n"
                        "       shadow IMAGE table COUNT | shadow IMAGE limits FEN...\n"
                        "       shadow --project IMAGE POSITIONS NODES\n");
        return 2;
    }
    read_symbols(argv[1]);
    find_layout();
    if (symbol("TT_KB") * 128 != TT_ENTRIES)
        fail("the image has a table of %d KB, this shadow one of %d", symbol("TT_KB"), TT_ENTRIES / 128);
    cpu.write_hook = log_write;
    for (int pass = 0; pass < (alone ? 1 : 2); pass++) {
        fill = pass ? 0x55 : 0xAA;
        load_image(argv[1]);
        if (!pass) {
            find_routines();
            for (int u = 0; following && u < 8; u++)
                centre[u] = BIAS[u] - 256 * (int8_t)cpu.mem[symbol("BIAS_HIGH") + u]
                            - (int8_t)cpu.mem[symbol("BIAS_LOW") + u];
        }
        if (games) play_games(argv[1], number(argv[3]));
        else if (counts) count_positions(number(argv[3]), argv + 4, argc - 4);
        else if (stores) check_stores(number(argv[3]));
        else if (limits) check_limits(argv + 3, argc - 3);
        else search_file(argv[2], number(argv[3]), &positions, &searched);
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
    if (projecting) project(searched);
    return 0;
}
