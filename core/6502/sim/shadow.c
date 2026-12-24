/* The 6502 core against the model, routine by routine, during the model's own searches.
 *
 *   shadow IMAGE POSITIONS NODES
 *
 * IMAGE.bin and IMAGE.sym are the linked core and its symbols. POSITIONS has a line per
 * position, as run_timing's: startpos|fen FEN [moves MOVE...]; the position two moves
 * earlier is searched first, uncounted, as in a game. Each search has NODES nodes.
 *
 * The model runs with its functions wrapped. Every call also runs the assembly routine, if
 * the image has it, and compares its answer; the first difference ends the run. At every
 * third node all pseudo-legal moves are tried too, uncounted.
 *
 * A routine must leave every byte of memory as it was, but for the stack and what the table
 * may_change allows it. Registers and flags that are not its input hold junk, and so do its
 * scratch and patched operands. All of it is done twice, with memory full of 0xAA and then
 * 0x55 before the image is loaded, so that reading what was never set shows.
 *
 * To add a routine: a line in the enum and in routines, lines in may_change for what it
 * writes, and a wrapper that calls run() and compares what it promises.
 * Cycles include the JSR and RTS. A call made by another wrapped routine is checked but
 * not counted, since the cycles of the outer one include it. */
#include <ctype.h>

#include "moves.h"

/* The model in one piece, each wrapped function under another name where it is defined and
 * under its own where it is called. */
#define square_attacked model_square_attacked
#include "position.c"
#undef square_attacked

#define in_check      model_in_check
#define move_legal_if model_move_legal_if
#define gen_captures  model_gen_captures
#define gen_quiets    model_gen_quiets
#include "moves.c"
#undef in_check
#undef move_legal_if
#undef gen_captures
#undef gen_quiets

#include "search.c"
#define main     model_main
#define is_quiet main_is_quiet      /* search.c has another one */
#include "main.c"
#undef main
#undef is_quiet

#include "nmos6502.h"

#define CALLER 0x0300
#define MAX_CYCLES 100000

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
    uint16_t acc_low, acc_high, hash, side, castle, ep, halfmove, reversible, game_history, ply;
    uint16_t others, king_w, king_b, checker, mv_from, mv_to, mv_code;
    uint16_t fullmove, edge_below, board, slots, edge_above, list_sq, list_piece;
    uint16_t undo_from, undo_to, undo_piece, undo_cap_sq, undo_cap_slot, undo_castle, undo_ep;
    uint16_t undo_halfmove, undo_reversible, past_hash, end, storage_from, storage_to;
} at;
static int storage_size;            /* moves that the image has room for */

static void find_layout(void)
{
#define FIND(name) at.name = symbol(#name)
    at.zp = symbol("ZP");
    at.work = symbol("WORK");
    at.joined = symbol("JOINED");
    FIND(zp_end); FIND(work_end);
    FIND(acc_low); FIND(acc_high); FIND(hash); FIND(side); FIND(castle); FIND(ep);
    FIND(halfmove); FIND(reversible); FIND(game_history); FIND(ply); FIND(others);
    FIND(king_w); FIND(king_b); FIND(checker); FIND(mv_from); FIND(mv_to); FIND(mv_code);
    FIND(fullmove); FIND(edge_below); FIND(board); FIND(slots); FIND(edge_above);
    FIND(list_sq); FIND(list_piece);
    FIND(undo_from); FIND(undo_to); FIND(undo_piece); FIND(undo_cap_sq); FIND(undo_cap_slot);
    FIND(undo_castle); FIND(undo_ep); FIND(undo_halfmove); FIND(undo_reversible);
    FIND(past_hash); FIND(end); FIND(storage_from); FIND(storage_to);
#undef FIND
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

/* Goes over all the model has. What it leaves behind as old data is left out: undo entries
 * from ply on, those a null move does not write, and history past the last position. */
static void visit_state(bool load, const Position *p)
{
#define BYTE(name, i, value) state_byte(load, #name, at.name, i, value)
    int past = p->game_history + p->ply;

    for (int side = 0; side < 2; side++)
        for (int u = 0; u < 8; u++) {
            /* The core's bytes may split a sum in two ways when low is out of range. */
            int sum = p->eval.sum[side][u], i = 8 * side + u;
            if (load) {
                cpu.mem[at.acc_low + i] = sum;
                cpu.mem[at.acc_high + i] = (sum - (int8_t)sum) / 256;
            } else if (sum != 256 * (int8_t)cpu.mem[at.acc_high + i] + (int8_t)cpu.mem[at.acc_low + i])
                BYTE(acc_low, i, ~cpu.mem[at.acc_low + i]);
        }
    for (int i = 0; i < 4; i++) BYTE(hash, i, p->hash >> 8 * i);
    BYTE(side, 0, p->side << 3);
    BYTE(castle, 0, p->castle);
    BYTE(ep, 0, p->ep);
    BYTE(halfmove, 0, p->halfmove);
    BYTE(reversible, 0, p->reversible);
    BYTE(game_history, 0, p->game_history);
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
        BYTE(undo_castle, i, p->undo_castle[i]);
        BYTE(undo_ep, i, p->undo_ep[i]);
        BYTE(undo_halfmove, i, p->undo_halfmove[i]);
        BYTE(undo_reversible, i, p->undo_reversible[i]);
        if (!node.move[i]) continue;
        BYTE(undo_from, i, p->undo_from[i]);
        BYTE(undo_to, i, p->undo_to[i]);
        BYTE(undo_piece, i, p->undo_piece[i]);
        BYTE(undo_cap_sq, i, p->undo_cap_sq[i]);
        if (p->undo_cap_sq[i] != NONE)
            BYTE(undo_cap_slot, i, slot_code(!PIECE_SIDE(p->undo_piece[i]), p->undo_cap_slot[i]));
    }
    for (int i = 0; i < past; i++)
        for (int k = 0; k < 4; k++)
            state_byte(load, "past_hash", at.past_hash + k * MAX_HISTORY, i, p->history[i] >> 8 * k);
#undef BYTE
}

static void load_state(const Position *p) { visit_state(true, p); }

/* False when the core's memory differs, and the wrong_ variables say where. */
static bool check_state(const Position *p)
{
    wrong_name = NULL;
    visit_state(false, p);
    return !wrong_name;
}

/* ---- calls ---- */

enum { MOVE_LEGAL, IN_CHECK_AFTER, IN_CHECK, SQUARE_ATTACKED, GEN_CAPTURES, GEN_QUIETS, ROUTINES };

static struct {
    const char *name;
    int address;            /* -1 when the image does not have it yet */
    uint64_t calls, cycles;
} routines[ROUTINES] = {
    [MOVE_LEGAL] = { .name = "move_legal" },
    [IN_CHECK_AFTER] = { .name = "in_check_after" },
    [IN_CHECK] = { .name = "in_check" },
    [SQUARE_ATTACKED] = { .name = "square_attacked" },
    [GEN_CAPTURES] = { .name = "gen_captures" },
    [GEN_QUIETS] = { .name = "gen_quiets" },
};

/* What a routine may leave changed, by symbol + offset. */
enum { STATE, JUNK };               /* junk is overwritten before every call */
enum { STORAGE = -1 };              /* a size: both halves of the move storage */

static const struct { int routine; const char *name; int offset, size, kind; } may_change[] = {
    { MOVE_LEGAL, "scratch", 0, 16, JUNK },
    { MOVE_LEGAL, "legal_jump_w", 1, 1, JUNK },
    { MOVE_LEGAL, "legal_jump_b", 1, 1, JUNK },
    { MOVE_LEGAL, "walk_step", 1, 1, JUNK },
    { IN_CHECK_AFTER, "scratch", 0, 16, JUNK },
    { IN_CHECK_AFTER, "check_jump_w", 1, 1, JUNK },
    { IN_CHECK_AFTER, "check_jump_b", 1, 1, JUNK },
    { IN_CHECK_AFTER, "walk_step", 1, 1, JUNK },
    { IN_CHECK, "scratch", 0, 16, JUNK },
    { IN_CHECK, "walk_step", 1, 1, JUNK },
    { GEN_CAPTURES, "end", 0, 2, STATE },
    { GEN_CAPTURES, "scratch", 0, 4, JUNK },
    { GEN_CAPTURES, "put_from", 2, 1, JUNK },
    { GEN_CAPTURES, "put_to", 2, 1, JUNK },
    { GEN_CAPTURES, "storage_from", 0, STORAGE, STATE },
    { GEN_QUIETS, "end", 0, 2, STATE },
    { GEN_QUIETS, "scratch", 0, 5, JUNK },
    { GEN_QUIETS, "storage_from", 0, STORAGE, STATE },
};

static uint32_t allowed[65536];     /* a bit for each routine that may change the byte */
static uint16_t junk[ROUTINES][64];
static int junk_count[ROUTINES];

static void find_routines(void)
{
    for (int i = 0; i < ROUTINES; i++) {
        routines[i].address = find_symbol(routines[i].name);
        if (routines[i].address < 0) printf("%s: not in the image\n", routines[i].name);
    }
    for (size_t i = 0; i < sizeof may_change / sizeof *may_change; i++) {
        int routine = may_change[i].routine;
        int size = may_change[i].size == STORAGE ? 2 * storage_size : may_change[i].size;
        if (routines[routine].address < 0) continue;
        for (int k = 0; k < size; k++) {
            uint16_t address = symbol(may_change[i].name) + may_change[i].offset + k;
            allowed[address] |= 1u << routine;
            if (may_change[i].kind != JUNK) continue;
            if (junk_count[routine] == 64) fail("too much junk");
            junk[routine][junk_count[routine]++] = address;
        }
    }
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

static bool present(int routine) { return routines[routine].address >= 0; }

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
    char what[64];

    if (check_state(p)) return;
    snprintf(what, sizeof what, "%s+%d is %02x, not %02x", wrong_name, wrong_index, wrong_value,
             right_value);
    wrong(routine, p, what);
}

enum { ANY = -1 };                  /* a register that is no input */

/* Runs a routine; the registers are left in cpu. */
static void run(int routine, const Position *p, int a, int x, int y)
{
    uint32_t bits = random_bits();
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
    do {
        nmos6502_step(&cpu);
        if (cpu.cycles > MAX_CYCLES) wrong(routine, p, "it does not return");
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

    if (present(SQUARE_ATTACKED)) {
        load_state(p);
        snprintf(asked, sizeof asked, "square %02x by %s: ", sq, by_side ? "black" : "white");
        run(SQUARE_ATTACKED, p, by_side << 3, sq, ANY);
        check_memory(SQUARE_ATTACKED, p);
        check_carry(SQUARE_ATTACKED, p, attacked, attacked ? "not attacked" : "attacked");
        if (cpu.y != sq) wrong(SQUARE_ATTACKED, p, "Y is not the square");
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

/* Every pseudo-legal move of a node, not only those the search asks about. */
static void check_all_moves(const Position *p, bool checked, uint8_t checker)
{
    Move moves[MAX_MOVES];
    bool legal[MAX_MOVES];
    int n = gen_captures(p, moves);

    n += gen_quiets(p, moves + n);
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
    bool checked, after_move = p->ply && (p->undo_cap_sq[p->ply - 1] == NONE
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
    if (++nodes % 3 == 0) {         /* odd, so both sides get their turn */
        nesting++;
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
    search_clear();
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

int main(int argc, char **argv)
{
    char *end;
    long nodes = argc == 4 ? strtol(argv[3], &end, 10) : 0;
    uint64_t searched = 0;
    int positions = 0;
    double all = 0;

    if (argc != 4 || *end || nodes < 1 || nodes > 1000000) {
        fprintf(stderr, "usage: shadow IMAGE POSITIONS NODES\n");
        return 2;
    }
    read_symbols(argv[1]);
    find_layout();
    find_routines();
    cpu.write_hook = log_write;
    for (int pass = 0; pass < 2; pass++) {
        fill = pass ? 0x55 : 0xAA;
        load_image(argv[1]);
        search_file(argv[2], nodes, &positions, &searched);
    }
    if (!checks) fail("nothing was checked");

    printf("%-18s %10s %10s %10s\n", "", "calls/node", "cycles", "per node");
    for (int i = 0; i < ROUTINES; i++) {
        double calls = (double)routines[i].calls / searched;
        double cycles = (double)routines[i].cycles / searched;
        if (!present(i)) continue;
        printf("%-18s %10.4f %10.1f %10.1f\n", routines[i].name, calls,
               calls > 0 ? cycles / calls : 0, cycles);
        all += cycles;
    }
    printf("%-18s %10s %10s %10.1f\n", "all", "", "", all);
    printf("%d positions, %llu nodes, %llu calls agree\n", positions / 2,
           (unsigned long long)searched / 2, (unsigned long long)checks);
    return 0;
}
