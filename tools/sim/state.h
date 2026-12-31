/* What the tools that run the 6502 core share: its image and symbols, the model's state in the
 * core's memory, and files of positions. Included after the model, in one piece with it. */
#ifndef STATE_H
#define STATE_H

#include <ctype.h>

#include "nmos6502.h"
#ifdef EVAL_CLASSIC
#include "classic_tables.h"
enum { IS_CLASSIC = 1 };
#else
enum { IS_CLASSIC = 0 };
#endif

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
#ifdef COVERAGE
    coverage_begin(&cpu, start, size);
#endif
}

/* ---- the model's state in the core's memory ---- */

/* The core keeps a score as the score + 0x8000, so that an unsigned compare is right. */
static uint16_t core_score(int16_t score) { return score ^ 0x8000; }

/* Addresses of layout.inc. */
static struct {
    uint16_t zp, zp_end, work, work_end, joined;
    uint16_t side, castle, ep, ply;
    uint16_t others, king_w, king_b, checker, mv_from, mv_to, mv_code;
    uint16_t fullmove, edge_below, board, slots, edge_above, list_sq, list_piece;
    uint16_t undo_from, undo_to, undo_cap_slot, undo_castle, undo_ep, halfmoves, reversibles;
    uint16_t now_hash, end, storage_from, storage_to;
    uint16_t history, losing, victim, node_arrays, node_alpha_low, node_alpha_high, node_best_low, node_best_high;
    uint16_t node_move_from, node_move_to, node_depth, other_search, found_score;
    uint16_t table_ptr, table_first, table_second;
    uint16_t seen;
#ifdef EVAL_CLASSIC
    uint16_t mg_low, mg_high, eg_low, eg_high, turn, turn_black, pawn_key, officers, pawns, cache, cache_black, rest;
#else
    uint16_t acc_own, acc_other, acc_high;
    uint16_t PATCH, centre[8], evaluate_ply, evaluate_white, evaluate_black, log_top, deep_from, ROW_LOW, other_half;
#endif
} at;
static int plies, past_size;        /* that have accumulators; bytes of a plane of hashes */
static int storage_size;            /* moves that the image has room for */

static void find_layout(void)
{
#define FIND(name) at.name = symbol(#name)
    at.zp = symbol("ZP");
    at.work = symbol("WORK");
    at.joined = symbol("JOINED");
    FIND(zp_end); FIND(work_end);
    FIND(side); FIND(castle); FIND(ep);
    FIND(ply); FIND(others);
    FIND(king_w); FIND(king_b); FIND(checker); FIND(mv_from); FIND(mv_to); FIND(mv_code);
    FIND(fullmove); FIND(edge_below); FIND(board); FIND(slots); FIND(edge_above);
    FIND(list_sq); FIND(list_piece);
    FIND(undo_from); FIND(undo_to); FIND(undo_cap_slot); FIND(undo_castle); FIND(undo_ep);
    FIND(halfmoves); FIND(reversibles); FIND(now_hash); FIND(end);
    FIND(storage_from); FIND(storage_to); FIND(seen);
    FIND(history); FIND(losing); FIND(victim);
    FIND(node_arrays); FIND(node_alpha_low); FIND(node_alpha_high); FIND(node_best_low); FIND(node_best_high);
    FIND(node_move_from); FIND(node_move_to); FIND(node_depth); FIND(other_search);
    FIND(table_ptr); FIND(table_first); FIND(table_second);
    at.found_score = symbol("value");
#ifdef EVAL_CLASSIC
    FIND(mg_low); FIND(mg_high); FIND(eg_low); FIND(eg_high); FIND(turn); FIND(turn_black); FIND(pawn_key);
    FIND(officers); FIND(pawns); FIND(cache); FIND(cache_black); FIND(rest);
#else
    FIND(acc_own); FIND(acc_other); FIND(acc_high); FIND(PATCH); FIND(evaluate_ply);
    FIND(evaluate_white); FIND(evaluate_black); FIND(log_top); FIND(deep_from); FIND(ROW_LOW); FIND(other_half);
    for (int u = 0; u < 8; u++) {
        char name[] = "CENTRE_0";
        name[7] += u;
        at.centre[u] = symbol(name);
    }
#endif
#undef FIND
    if (symbol("CLASSIC") != IS_CLASSIC) fail("the image has another evaluation than this program");
    plies = symbol("PLIES");
    past_size = symbol("PAST");
    storage_size = at.storage_to - at.storage_from;
    if (symbol("TT_KB") * 128 != TT_ENTRIES)
        fail("the image has a table of %d KB, this program one of %d", symbol("TT_KB"), TT_ENTRIES / 128);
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

#ifdef EVAL_CLASSIC
/* The state of the evaluation: the pawns and the officers of the position on the board, and unless they wait, how
 * the two sides see it and the sums of its ply. */
static void check_sums(const Position *p, bool late)
{
    int count[2][7] = { { 0 } }, mg, eg;
    uint8_t pawns[20] = { 0 };

    for (int side = 0; side < 2; side++)
        for (int i = 0; i < 16; i++) {
            uint8_t sq = p->list_sq[side][i], type = PIECE_TYPE(p->list_piece[side][i]);
            if (sq == NONE) continue;
            count[side][type]++;
            if (type == PAWN) pawns[10 * side + 1 + (sq & 7)] ^= 1 << ((side ? 7 - (sq >> 4) : sq >> 4) - 1);
        }
    for (int i = 0; i < 20; i++) note("pawns", i, cpu.mem[at.pawns + i], pawns[i]);
    for (int i = 0; i < 4; i++) note("pawn_key", i, cpu.mem[at.pawn_key + i], p->eval.pawn_key >> 8 * i & 0xFF);
    note("officers", 0, cpu.mem[at.officers], count[WHITE][KNIGHT] + count[WHITE][BISHOP] + count[WHITE][ROOK]
         + count[WHITE][QUEEN] + 16 * (count[BLACK][KNIGHT] + count[BLACK][BISHOP] + count[BLACK][ROOK] + count[BLACK][QUEEN]));
    if (late) return;
    note("turn", 0, cpu.mem[at.turn], p->eval.turn[WHITE]);
    note("turn_black", 0, cpu.mem[at.turn_black], p->eval.turn[BLACK]);
    note("rest", p->ply, cpu.mem[at.rest + p->ply], (uint8_t)p->rest[p->ply]);
    mg = cpu.mem[at.mg_low + p->ply] | cpu.mem[at.mg_high + p->ply] << 8;
    eg = cpu.mem[at.eg_low + p->ply] | cpu.mem[at.eg_high + p->ply] << 8;
    note("sum of the middlegame", p->ply, mg, p->eval.mg + state_bias(count, 0));
    note("sum of the endgame", p->ply, eg, p->eval.eg + state_bias(count, 1));
}
#else
/* The state of the evaluation: how the two sides see the board; the sums, from the low bytes and the
 * high ones; and what is patched for the high ones in both copies of the evaluation. In a deep position
 * the sums are those of the ply the core left them at: see eval.s. */
static void check_sums(const Position *p, bool late)
{
    static int16_t sums[MAX_PLY + 1][2][8];
    bool deep = cpu.mem[at.log_top] == 0xFF;
    int ply = deep ? cpu.mem[at.deep_from] : p->ply, side = p->side ^ ((p->ply - ply) & 1);

    if (late) return;
    memcpy(sums[p->ply], p->eval.sum, sizeof sums[0]);
    for (int i = 0; i < 128; i++)
        note("ROW_LOW", i, cpu.mem[at.ROW_LOW + i],
             ((i & 7) << 4 ^ p->eval.flip[i >> 3 & 1] << 4) | (((i >> 4) ^ (i & 8 ? 7 : 0)) & 1) << 7);
    note("other_half", 0, cpu.mem[at.other_half], (p->eval.flip[WHITE] ^ p->eval.flip[BLACK]) << 4 | 8);
    note("evaluate_ply", 0, cpu.mem[at.evaluate_ply], deep ? 0x4C : 0xA6);
    if (ply > p->ply - deep || ply >= plies - 1) {
        note("deep_from", 0, ply, p->ply);
        return;
    }
    for (int i = 0; i < 16; i++) {
        int view = i >> 3, u = i & 7, high = (int8_t)cpu.mem[at.acc_high + i];
        uint8_t row = plies * (high == 0 ? u : high > 0 ? 8 : 9), place = cpu.mem[at.PATCH + i];
        int low = (int8_t)cpu.mem[(view == side ? at.acc_own : at.acc_other) + plies * u + ply];
        note("unit", i, 256 * high + low + at.centre[u], sums[ply][view][u]);
        note("evaluate_white", place, cpu.mem[at.evaluate_white + place], row);
        note("evaluate_black", place, cpu.mem[at.evaluate_black + place], row);
    }
}
#endif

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

/* ---- transposition table ---- */

/* From table_first on. The one of 12 KB has a hole, $E000 to $EFFF, and is under the I/O and the KERNAL from $D000 on: the
 * core gets there only with $01 = $34 and interrupts off, and must put back $36 before they are on again. */
enum { BANKED = TT_ENTRIES == 1536, TABLE_SPAN = BANKED ? 0x4000 : 8 * TT_ENTRIES, ROMS_OUT = 0x34, ROMS_IN = 0x36 };

static bool is_table(uint16_t address)
{
    return TT_ENTRIES && address >= at.table_first && address < at.table_first + TABLE_SPAN
           && !(BANKED && address >> 12 == 0xE);
}

/* What it may not do with this address now, or NULL. */
static const char *closed(uint16_t address)
{
    if (!BANKED || !is_table(address) || address < 0xD000) return NULL;
    if (cpu.mem[1] != ROMS_OUT) return "the I/O or the KERNAL is there";
    return cpu.status & FLAG_I ? NULL : "interrupts are on";
}

#if TT_ENTRIES
/* Where the core has a byte of the model's entry i: see table.s. */
enum { HASH_16, HASH_24, HASH_8, BOUND_DEPTH_AT, MOVE_FROM, MOVE_TO, SCORE_LOW, SCORE_HIGH };

static uint16_t table_place(int i, int page)
{
#if TT_ENTRIES == 1536
    static const uint8_t PLANE[8] = { 0, 2, 3, 1, 4, 5, 6, 7 };
    int set = i / 3, up = 6 * PLANE[page] + 3 * (set & 1) + i % 3;
    return at.table_first + 256 * (up < 0x20 ? up : up + 0x10) + (set >> 1);
#endif
    return (i & 1 ? at.table_second : at.table_first) + 256 * page + (i >> 1);
}

/* The first of the entries where a position can be, and how many they are. */
#if TT_ENTRIES == 1536
enum { PLACES = 3 };
static int first_place(uint32_t hash) { return 3 * (hash & 511); }
#else
enum { PLACES = 2 };
static int first_place(uint32_t hash) { return hash & (TT_ENTRIES - 2); }
#endif

static void check_entry(int i)
{
    const TableEntry *e = &table[i];
    const uint8_t right[8] = { e->lock[1], e->lock[2], e->lock[0], e->bound_depth, e->move,
                               e->move >> 8, e->score, core_score(e->score) >> 8 };
    static const char *const NAMES[8] = { "hash bits 16 of entry", "hash bits 24 of entry",
        "hash bits 8 of entry", "bound and depth of entry", "from of entry", "to of entry",
        "score, low, of entry", "score, high, of entry" };

    note(NAMES[BOUND_DEPTH_AT], i, cpu.mem[table_place(i, BOUND_DEPTH_AT)], e->bound_depth);
    for (int page = 0; e->bound_depth && page < 8; page++)
        note(NAMES[page], i, cpu.mem[table_place(i, page)], right[page]);
}
#endif

/* ---- files of positions ---- */

/* What each tool does for a file: begins a new game, for both sides; sets up a position from startpos|fen
 * FEN [moves MOVE...] and plays a legal move in it; and searches a position. The search two moves earlier,
 * which only prepares the table, is not counted. */
static void new_game(void);
static void set_position(Position *p, char *args);
static void play_move(Position *p, Move m);
static void search_here(Position *p, uint32_t nodes, bool counted);

/* Cuts the last word off line and returns it. */
static char *cut_word(char *line)
{
    char *space = strrchr(line, ' ');
    *space = '\0';
    return space + 1;
}

/* A line is startpos|fen FEN [moves MOVE...]. The position two moves earlier is searched first, as
 * in a game. */
static void search_line(char *line, uint32_t nodes)
{
    Position p;
    char *moves = strstr(line, " moves ");
    const char *last[2] = { NULL, NULL };

    if (moves && strchr(moves + 7, ' ')) {
        last[1] = cut_word(line);
        last[0] = cut_word(line);
        if (!strcmp(moves, " moves")) *moves = '\0';
    }
    new_game();
    set_position(&p, line);
    if (last[0]) search_here(&p, nodes, false);
    for (int i = 0; i < 2 && last[i]; i++) {
        Move m = find_legal_move(&p, last[i]);
        if (!m) fail("illegal move: %s", last[i]);
        play_move(&p, m);
    }
    search_here(&p, nodes, true);
}

/* nodes has a limit for each line, in turn. */
static void search_file(const char *path, const uint32_t *nodes, int limits)
{
    char *line = NULL;
    size_t size = 0;
    ssize_t length;
    int lines = 0;
    FILE *in = fopen(path, "r");

    if (!in) fail("cannot read %s", path);
    while ((length = getline(&line, &size, in)) >= 0) {
        if (length && line[length - 1] == '\n') line[--length] = '\0';
        if (length) search_line(line, nodes[lines++ % limits]);
    }
    free(line);
    if (ferror(in) || !lines) fail("%s: nothing measured", path);
    fclose(in);
}

#endif
