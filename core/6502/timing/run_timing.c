/* Cycles of an evaluation's timing kernel during the model's own searches.
 *
 *   run_timing tables             write the kernel's tables and constants
 *   run_timing KERNEL IN [NODES]  search the positions of IN with NODES nodes each
 *                                 (default 1750), and run the kernel for every
 *                                 update and evaluation of those searches
 *
 * KERNEL.bin and KERNEL.sym are the linked kernel and its symbols. IN has a line
 * per position: startpos|fen FEN [moves MOVE...]. With two moves or more, the
 * position two moves earlier is searched first, uncounted: as in a game, that
 * fills the pawn cache and the transposition table.
 *
 * This is the model with its evaluation wrapped. The kernel must give the same
 * state after every update and the same score, or the run fails. Its program is
 * called by a JSR, so that and its RTS are counted. */
#include "position.h"

#define main model_main
#include "main.c"
#undef main

/* The model's evaluation under other names; its own are the wrappers below. */
#define eval(...)       model_eval(__VA_ARGS__)
#define eval_piece(...) model_eval_piece(__VA_ARGS__)
#define eval_reset(...) model_eval_reset(__VA_ARGS__)
#define eval_clear(...) model_eval_clear(__VA_ARGS__)
#include EVAL_SOURCE
#undef eval
#undef eval_piece
#undef eval_reset
#undef eval_clear

#include "cpu6502.h"

#define CODE 0x0800             /* where the Makefile links the kernel */
#define CALLER 0x0300
#define ZP_FIRST 2
#define ZP_BYTES 48
#define SPEC_CYCLES 5600        /* of a node without evaluation, from the design */
#define MOVE_CYCLES 14000000

static cpu6502_t cpu;
static uint16_t add_piece, remove_piece, evaluate, side_to_move;

/* ---- kernel ---- */

static struct { char name[32]; uint16_t address; } symbols[256];
static int symbol_count;

static uint16_t symbol(const char *name)
{
    for (int i = 0; i < symbol_count; i++)
        if (!strcmp(symbols[i].name, name)) return symbols[i].address;
    fail("the kernel has no symbol %s", name);
    return 0;
}

static void load_kernel(const char *kernel)
{
    char path[1024], type;
    unsigned long address;
    FILE *f;

    snprintf(path, sizeof path, "%s.sym", kernel);
    if (!(f = fopen(path, "r"))) fail("cannot read %s", path);
    while (symbol_count < 256
           && fscanf(f, "%lx %c %31s", &address, &type, symbols[symbol_count].name) == 3)
        symbols[symbol_count++].address = address;
    if (!feof(f)) fail("%s: malformed or too long", path);
    fclose(f);

    memset(cpu.mem, 0xAA, sizeof cpu.mem);
    snprintf(path, sizeof path, "%s.bin", kernel);
    if (!(f = fopen(path, "rb"))) fail("cannot read %s", path);
    if (!fread(cpu.mem + CODE, 1, sizeof cpu.mem - CODE, f) || !feof(f)) fail("%s: bad size", path);
    fclose(f);
}

/* Calls a routine and returns its cycles. */
static uint32_t call(uint16_t address, uint8_t a, uint8_t x, uint8_t y)
{
    cpu6502_reset(&cpu);
    cpu.pc = CALLER;
    cpu.mem[CALLER] = 0x20;     /* JSR */
    cpu.mem[CALLER + 1] = address & 0xFF;
    cpu.mem[CALLER + 2] = address >> 8;
    cpu.a = a;
    cpu.x = x;
    cpu.y = y;
    do {
        cpu6502_step(&cpu);
        if (cpu.cycles > 100000) fail("the kernel does not return");
    } while (cpu.pc != CALLER + 3);
    return cpu.cycles;
}

/* ---- state, tables and position, by evaluation ---- */

#ifdef EVAL_NET

static uint16_t lo, stride, hi[NET_HIDDEN];

static void find_state(void)
{
    lo = symbol("lo");
    stride = symbol("stride");
    for (int u = 0; u < NET_HIDDEN; u++) {
        char name[8];
        snprintf(name, sizeof name, "hi_%d", u);
        hi[u] = symbol(name);
    }
}

static void write_state(const Position *p)
{
    for (int side = 0; side < 2; side++)
        for (int u = 0; u < NET_HIDDEN; u++) {
            int sum = p->eval.sum[side][u];
            cpu.mem[lo + side * stride + u] = sum & 0xFF;
            cpu.mem[hi[u] + side * stride] = (sum - (int8_t)(sum & 0xFF)) / 256;
        }
}

static bool state_is(const Position *p)
{
    for (int side = 0; side < 2; side++)
        for (int u = 0; u < NET_HIDDEN; u++)
            if (p->eval.sum[side][u] != (int16_t)(256 * (int8_t)cpu.mem[hi[u] + side * stride]
                                                  + (int8_t)cpu.mem[lo + side * stride + u]))
                return false;
    return true;
}

static void note_update(uint8_t piece, uint8_t sq, int8_t sign) { (void)piece; (void)sq; (void)sign; }
static void note_reset(const Position *p) { (void)p; }
static void write_position(const Position *p) { (void)p; }
static bool cache_is(const Position *p) { (void)p; return true; }
static void clear_cache(void) { }

/* Accumulators no search gives: any value up to 32000, far beyond what test_eval
 * proves possible, or one near the ends of the activation. */
static void stress_state(Position *p, uint64_t *random)
{
    for (int i = 0; i < 2 * NET_HIDDEN; i++)
        p->eval.sum[i / NET_HIDDEN][i % NET_HIDDEN] =
            random_below(random, 2) ? (int)random_below(random, 64001) - 32000
                                    : (int)random_below(random, 400) - 136;
}

static void print_bytes(const char *label, int n, int (*byte)(int))
{
    printf("%s:\n", label);
    for (int i = 0; i < n; i++)
        printf("%s%d%s", i % 16 ? "," : ".byte ", byte(i) & 0xFF,
               i % 16 == 15 || i == n - 1 ? "\n" : "");
}

/* A row has NET_HIDDEN bytes, and a kind of piece 64 rows. */
#define KIND_PAGES (64 * NET_HIDDEN / 256)

static int row(int sq) { return (((sq & 0x70) >> 1) + (sq & 7)) * NET_HIDDEN; }
static int weight(int i) { return WEIGHT[i / NET_HIDDEN][i % NET_HIDDEN]; }
/* The high bytes use the 8 columns off the board. */
static int square_byte(int i) { return i & 8 ? row(i - 8) >> 8 : row(i) & 0xFF; }

static void print_tables(void)
{
    puts(".macro weights\n.p2align 8\nWEIGHT:");
    for (int i = 0; i < 768 * NET_HIDDEN; i++)
        printf("%s%d%s", i % 16 ? "," : ".byte ", weight(i), i % 16 == 15 ? "\n" : "");
    puts(".endm\n.macro squares\n.p2align 7");
    print_bytes("ROW_LOW", 128, square_byte);
    puts(".set ROW_HIGH, ROW_LOW+8");
    for (int view = 0; view < 2; view++) {
        puts(view ? "PAGE_BLACK:" : "PAGE_WHITE:");
        for (int piece = 0; piece < 16; piece++) {
            int kind = PIECE_TYPE(piece) - 1 + (PIECE_SIDE(piece) == view ? 0 : 6);
            if (PIECE_TYPE(piece) < PAWN || PIECE_TYPE(piece) > KING) puts(".byte 0");
            else printf(".set P_%d_%d, WEIGHT+%d\n.byte P_%d_%d@mos16hi\n", view, piece,
                        256 * (kind * KIND_PAGES + (view ? KIND_PAGES - 1 : -1)), view, piece);
        }
    }
    puts(".endm\n.macro products");
#if NET_HIDDEN == 8
    puts(".p2align 7");
    for (int n = 1; n <= 127; n++) {
        bool used = false;
        for (int i = 0; i < 16; i++) used |= abs(OUTPUT[i / 8][i % 8]) == n;
        if (!used) continue;
        printf("T_%d:\n", n);
        for (int a = 0; a < 128; a++)
            printf(".byte %d\n", PRODUCT[127 + a + n] - PRODUCT[127 + a - n]);
    }
#else
    puts(".p2align 8\nPRODUCT:");
    for (int i = 0; i < 382; i++) printf(".byte %d\n", PRODUCT[i]);
#endif
    puts(".endm");
    for (int k = 0; k < 2; k++)
        for (int u = 0; u < NET_HIDDEN; u++) {
            int v = OUTPUT[k][u];
            printf(".set V_%d_%d, %d\n.set NEGATIVE_%d_%d, %d\n", k, u, v, k, u, v < 0);
            if (NET_HIDDEN == 8) printf(".set T_%d_%d, T_%d\n", k, u, abs(v));
        }
    printf(".set OUTPUT_BIAS, %d\n", OUTPUT_BIAS);
}

#else   /* the hand evaluation */

#define SUM_BIAS 0x4000         /* on both sums, so that they are never negative */

/* Entries of the kernel's tables of small terms, one table per side and phase. */
enum { KNIGHTS = 0, BISHOPS = 9, ROOKS = 37, SHELTERS = 82, ENTRIES = 97 };
static const int GROUP[] = { KNIGHTS, BISHOPS, ROOKS, SHELTERS, ENTRIES };

/* What White gets for an entry. */
static int entry_value(int i, int phase)
{
    if (i < BISHOPS) return WEIGHT[F_KNIGHT_MOBILITY + i][phase];
    if (i < ROOKS)      /* then once more with the pair, for the second bishop */
        return WEIGHT[F_BISHOP_MOBILITY + (i - BISHOPS) % 14][phase]
               + (i - BISHOPS >= 14 ? WEIGHT[F_BISHOP_PAIR][phase] : 0);
    if (i < SHELTERS) {
        int files = (i - ROOKS) / 15;
        return WEIGHT[F_ROOK_MOBILITY + (i - ROOKS) % 15][phase]
               + (files ? WEIGHT[files == 2 ? F_ROOK_OPEN : F_ROOK_HALF_OPEN][phase] : 0);
    }
    i -= SHELTERS;
    return i / 5 * WEIGHT[F_SHELTER][phase] + i % 5 * WEIGHT[F_SHELTER + 1][phase];
}

/* The least number that keeps the side's entries of a group from being negative. */
static int entry_bias(int group, int side, int phase)
{
    int least = INT16_MAX;
    for (int i = GROUP[group]; i < GROUP[group + 1]; i++) {
        int value = side == WHITE ? entry_value(i, phase) : -entry_value(i, phase);
        if (value < least) least = value;
    }
    return -least;
}

static uint8_t pawn_ranks[20];  /* as the kernel keeps them */
static int count[2][7];         /* pieces by side and type */

/* The lists change only after the updates of a move, so this counts along. */
static void note_update(uint8_t piece, uint8_t sq, int8_t sign)
{
    int s = PIECE_SIDE(piece), rank = s == WHITE ? sq >> 4 : 7 - (sq >> 4);

    count[s][PIECE_TYPE(piece)] += sign;
    if (PIECE_TYPE(piece) == PAWN) pawn_ranks[10 * s + 1 + (sq & 7)] ^= 1 << (rank - 1);
}

static void note_reset(const Position *p)
{
    memset(count, 0, sizeof count);
    memset(pawn_ranks, 0, sizeof pawn_ranks);
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < 16; i++)
            if (p->list_sq[s][i] != NONE) note_update(p->list_piece[s][i], p->list_sq[s][i], 1);
}

/* What the state has beyond the model's sum: the knights, bishops and rooks go
 * without the biases of their entries, and so do both shelters. */
static int state_bias(int phase)
{
    int bias = SUM_BIAS - entry_bias(3, WHITE, phase) - entry_bias(3, BLACK, phase);

    for (int s = 0; s < 2; s++)
        for (int type = KNIGHT; type <= ROOK; type++)
            bias -= count[s][type] * entry_bias(type - KNIGHT, s, phase);
    return bias;
}

static uint16_t mg, eg, key, pieces, pawns, board, squares, codes, pawn_cache;

static void find_state(void)
{
    mg = symbol("mg");
    eg = symbol("eg");
    key = symbol("key");
    pieces = symbol("pieces");
    pawns = symbol("pawns");
    board = symbol("board");
    squares = symbol("squares");
    codes = symbol("codes");
    pawn_cache = symbol("cache");
    memset(cpu.mem + board - 64, 7, 256);       /* the edge */
}

/* The state as the kernel keeps it, but for the pawns: sums, key, pieces. */
static void expected_state(const Position *p, uint8_t state[9])
{
    uint16_t sum[2] = { p->eval.mg + state_bias(0), p->eval.eg + state_bias(1) };

    state[8] = 0;
    for (int i = 0; i < 4; i++) {
        state[i] = sum[i / 2] >> (i % 2 * 8);
        state[4 + i] = p->eval.pawn_key >> (8 * i);
    }
    for (int type = KNIGHT; type <= QUEEN; type++)
        state[8] += count[WHITE][type] + 16 * count[BLACK][type];
}

static void write_state(const Position *p)
{
    uint8_t state[9];

    expected_state(p, state);
    memcpy(cpu.mem + mg, state, 2);
    memcpy(cpu.mem + eg, state + 2, 2);
    memcpy(cpu.mem + key, state + 4, 4);
    cpu.mem[pieces] = state[8];
    memcpy(cpu.mem + pawns, pawn_ranks, 20);
}

static bool state_is(const Position *p)
{
    uint8_t state[9];

    expected_state(p, state);
    return !memcmp(cpu.mem + mg, state, 2) && !memcmp(cpu.mem + eg, state + 2, 2)
        && !memcmp(cpu.mem + key, state + 4, 4) && cpu.mem[pieces] == state[8]
        && !memcmp(cpu.mem + pawns, pawn_ranks, 20);
}

static void write_position(const Position *p)
{
    for (int sq = 0; sq < 128; sq++)
        if (!OFF_BOARD(sq)) cpu.mem[board + sq] = p->board[sq];
    memcpy(cpu.mem + squares, p->list_sq, 32);
    memcpy(cpu.mem + codes, p->list_piece, 32);
}

static void clear_cache(void) { memset(cpu.mem + pawn_cache, 0, 7 * CACHE_ENTRIES); }

/* The entry of the position just evaluated. The kernel does not store the files:
 * it has them in the pawns of its state. */
static bool cache_is(const Position *p)
{
    int i = p->eval.pawn_key & (CACHE_ENTRIES - 1);
    const uint8_t *entry = cpu.mem + pawn_cache + i;
    uint8_t files[2] = { 0, 0 };

    for (int f = 0; f < 16; f++) files[f / 8] |= (pawn_ranks[f / 8 * 10 + 1 + f % 8] != 0) << f % 8;
    return entry[0] == cache.lock[0][i] && entry[64] == cache.lock[1][i]
        && entry[128] == cache.lock[2][i]
        && (int16_t)(entry[192] | entry[256] << 8) == cache.mg[i]
        && (int16_t)(entry[320] | entry[384] << 8) == cache.eg[i]
        && files[WHITE] == cache.files[WHITE][i] && files[BLACK] == cache.files[BLACK][i];
}

/* Sums over most of the range that test_eval proves, for the taper and the limit. */
static void stress_state(Position *p, uint64_t *random)
{
    p->eval.mg = (int)random_below(random, 30001) - 15000;
    p->eval.eg = (int)random_below(random, 30001) - 15000;
}

/* Byte part of the weights, low and high of the middlegame, then of the endgame,
 * for a square of the board, Black's 8 columns further right. */
static int square_byte(int type, int part, int i)
{
    int s = i >> 3 & 1, phase = part / 2, sq = i & 0x77;
    int value = WEIGHT[square_feature(type | s << 3, sq)][phase];

    if (type >= KNIGHT && type <= ROOK)
        value += (s == WHITE ? -1 : 1) * entry_bias(type - KNIGHT, s, phase);
    /* The kernel skips setting the carry between the two sums. */
    if (value < 0 && type != PAWN && type != KING) fail("a weight is negative");
    return value >> (part % 2 * 8) & 0xFF;
}

/* Value of a file whose pawns, as ranks 2 to 7, are bits 0 to 5 of i; bit 6 is
 * set when they are isolated and bit 7 when the foremost is passed. */
static int file_value(int i, int phase)
{
    int pawns_on_file = 0, front = 0;

    for (int rank = 0; rank < 6; rank++)
        if (i >> rank & 1) { pawns_on_file++; front = rank; }
    if (!pawns_on_file) return 0;
    return (pawns_on_file - 1) * WEIGHT[F_DOUBLED][phase]
           + (i & 64 ? pawns_on_file * WEIGHT[F_ISOLATED][phase] : 0)
           + (i & 128 ? WEIGHT[F_PASSED + front][phase] : 0);
}

/* The enemy ranks, as bits, from which a pawn stops the foremost of these. */
static int stops(int i)
{
    int front = 0;
    while (i >> 1 >> front) front++;
    return i ? (1 << (5 - front)) - 1 : 0;
}

#define PRINT(label, n, value) do { \
        printf("%s:\n", label); \
        for (int i = 0; i < (n); i++) printf(".byte %d\n", (value) & 0xFF); \
    } while (0)

static void print_tables(void)
{
    puts(".macro weights\n.p2align 8\nSQUARE:");
    for (int type = PAWN; type <= KING; type++)
        for (int part = 0; part < 4; part++)
            for (int i = 0; i < 128; i++) printf(".byte %d\n", square_byte(type, part, i));
    puts(".endm\n.macro tables\n.p2align 8");
    PRINT("FILE_VALUE", 1024, file_value(i & 255, i >> 9) >> (i >> 8 & 1) * 8);
    PRINT("PRODUCT", 256, (i >> 4) * (i & 15));
    PRINT("PRODUCT_16", 256, (i >> 4) * (i & 15) / 16);
    for (int i = 0; i < 4; i++) {
        static const char *const LABEL[] = { "MG_WHITE", "EG_WHITE", "MG_BLACK", "EG_BLACK" };
        int s = i / 2, phase = i % 2;
        printf("%s:\n", LABEL[i]);
        for (int j = 0; j < ENTRIES; j++) {
            int group = 0, value = entry_value(j, phase);
            while (j >= GROUP[group + 1]) group++;
            value = (s == WHITE ? value : -value) + entry_bias(group, s, phase);
            if (value < 0 || value > 255) fail("an entry does not fit a byte");
            printf(".byte %d\n", value);
        }
        if (i == 2) puts(".p2align 7");         /* so that no table crosses a page */
    }
    PRINT("FILE", 128, (i & 7) + 1 + (i & 8 ? 10 : 0));
    PRINT("RANK", 128, (i >> 4) % 7 ? 1 << ((i & 8 ? 7 - (i >> 4) : i >> 4) - 1) : 0);
    PRINT("STOPS", 64, stops(i));
    PRINT("COLOUR", 16, i & 8);
    PRINT("BISHOP_TABLE", 10, i == 1 ? BISHOPS + 14 : BISHOPS);
    PRINT("COUNT_PLUS", 16, i & 8 ? -16 : 1);       /* the carry is clear */
    PRINT("COUNT_MINUS", 16, i & 8 ? 15 : -2);      /* and here set */
    PRINT("ENEMY_WHITE", 16, i > 8);
    PRINT("ENEMY_BLACK", 16, i > 0 && i < 7);
    PRINT("LANDING_WHITE", 16, i == 0 || i > 8);
    PRINT("LANDING_BLACK", 16, i < 7);
    PRINT("SHELTER_AHEAD_WHITE", 16, i == PAWN ? 5 : 0);
    PRINT("SHELTER_AHEAD_BLACK", 16, i == (PAWN | 8) ? 5 : 0);
    PRINT("SHELTER_BESIDE_WHITE", 16, i == PAWN);
    PRINT("SHELTER_BESIDE_BLACK", 16, i == (PAWN | 8));
    puts(".endm\n.macro keys");
    PRINT("PAWN_KEY", 512, HASH_PIECE[PAWN - 1][i & 127] >> (i >> 7) * 8);
    printf(".endm\n.set KNIGHT_MOBILITY, %d\n.set ROOK_MOBILITY, %d\n.set SHELTER, %d\n",
           KNIGHTS, ROOKS, SHELTERS);
}

#endif

/* ---- the wrappers ---- */

static bool counting;
static uint64_t updates, update_cycles, evaluations, evaluation_cycles, checks;

static void check(bool same, const Position *p, const char *what)
{
    char fen[96];

    checks++;
    if (same) return;
    pos_to_fen(p, fen);
    fail("the kernel's %s is wrong near %s", what, fen);
}

void eval_reset(Position *p)
{
    model_eval_reset(p);
    note_reset(p);
    write_state(p);
}

void eval_clear(void)
{
    model_eval_clear();
    clear_cache();
}

void eval_piece(Position *p, uint8_t piece, uint8_t sq, int8_t sign)
{
    uint32_t cycles = call(sign > 0 ? add_piece : remove_piece, sq, sq, piece);

    model_eval_piece(p, piece, sq, sign);
    note_update(piece, sq, sign);
    check(state_is(p), p, "state");
    if (counting) {
        updates++;
        update_cycles += cycles;
    }
}

int16_t eval(const Position *p)
{
    int16_t score = model_eval(p);
    uint32_t cycles;

    write_position(p);
    cpu.mem[side_to_move] = p->side;
    cycles = call(evaluate, 0, 0, 0);
    check((int16_t)(cpu.a | cpu.x << 8) == score, p, "score");
    check(state_is(p), p, "state after an evaluation");
    check(cache_is(p), p, "pawn cache");
    if (counting) {
        evaluations++;
        evaluation_cycles += cycles;
    }
    return score;
}

/* Scores from states that play does not reach. */
static void stress(const Position *p, uint64_t *random)
{
    for (int i = 0; i < 100; i++) {
        Position q = *p;
        stress_state(&q, random);
        q.side = i & 1;
        write_state(&q);
        eval(&q);
    }
    write_state(p);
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
    Limits limits = { .nodes = nodes };
    Result result;
    char *moves = strstr(line, " moves ");
    const char *last[2] = { NULL, NULL };

    if (moves && strchr(moves + 7, ' ')) {
        last[1] = cut_word(line);
        last[0] = cut_word(line);
        if (!strcmp(moves, " moves")) *moves = '\0';
    }
    search_clear();
    read_position(&p, line);
    if (last[0]) search(&p, &limits, &result);
    for (int i = 0; i < 2 && last[i]; i++) {
        Move m = find_legal_move(&p, last[i]);
        if (!m) fail("illegal move: %s", last[i]);
        pos_commit(&p, m);
    }
    counting = true;
    search(&p, &limits, &result);
    counting = false;
    *searched += result.nodes;
    stress(&p, &(uint64_t){ p.hash });
}

int main(int argc, char **argv)
{
    char *line = NULL, *end;
    size_t size = 0;
    ssize_t length;
    long nodes = 1750;
    uint64_t searched = 0;
    int positions = 0;
    double per_update, per_evaluation, per_node;
    FILE *in;

    if (argc == 2 && !strcmp(argv[1], "tables")) {
        print_tables();
        return 0;
    }
    if (argc == 4) nodes = strtol(argv[3], &end, 10);
    if (argc < 3 || argc > 4 || (argc == 4 && (*end || nodes < 1 || nodes > 1000000))) {
        fprintf(stderr, "usage: run_timing tables | run_timing KERNEL IN [NODES]\n");
        return 2;
    }
    load_kernel(argv[1]);
    add_piece = symbol("add");
    remove_piece = symbol("remove");
    evaluate = symbol("eval");
    side_to_move = symbol("side");
    find_state();

    if (!(in = fopen(argv[2], "r"))) fail("cannot read %s", argv[2]);
    while ((length = getline(&line, &size, in)) >= 0) {
        if (length && line[length - 1] == '\n') line[--length] = '\0';
        if (!length) continue;
        search_line(line, nodes, &searched);
        positions++;
    }
    free(line);
    if (ferror(in) || !positions || !updates || !evaluations || !searched)
        fail("%s: nothing measured", argv[2]);
    fclose(in);
    for (int i = 0; i < 256; i++)
        if ((i < ZP_FIRST || i >= ZP_FIRST + ZP_BYTES) && cpu.mem[i] != 0xAA)
            fail("the kernel wrote to zero page %02x", i);

    per_update = (double)update_cycles / updates;
    per_evaluation = (double)evaluation_cycles / evaluations;
    per_node = SPEC_CYCLES + (double)(update_cycles + evaluation_cycles) / searched;
    printf("update %.1f cycles\nevaluation %.1f cycles\n", per_update, per_evaluation);
    printf("%d positions, %llu nodes, %.4f updates and %.4f evaluations per node\n", positions,
           (unsigned long long)searched, (double)updates / searched,
           (double)evaluations / searched);
    printf("%.1f cycles per node, limit %d nodes\n", per_node, (int)(MOVE_CYCLES / per_node));
    printf("%llu checks passed\n", (unsigned long long)checks);
    return 0;
}
