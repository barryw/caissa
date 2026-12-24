/* The finished 6502 core, alone or beside the model.
 *
 *   core_sim IMAGE                          the model's line protocol (see model/main.c), played
 *                                           by the core; no options
 *       go nodes N [depth D] [cycles C]     C sets the stop flag after so many cycles; N may be 0,
 *                                           no limit, if one of the others is given
 *   core_sim IMAGE --compare FILE NODES[,NODES...]
 *                                           searches each position of FILE with both; the lines
 *                                           take the limits in turn
 *
 * IMAGE.bin and IMAGE.sym are the linked core and its symbols. An answer ends with the cycles of the
 * search, from the JSR to the RTS. FILE has a line for each position, as shadow's: startpos|fen
 * FEN [moves MOVE...]; the position two moves earlier is searched first, as in a game.
 *
 * --compare ends at the first difference in move, score, nodes, depth, killers, history, table or
 * position. It prints for every line the nodes, the cycles and those before the first move, then
 * what search.s calls and the deepest stack.
 *
 * Before each search all of zero page and working memory but the game, and every operand that any
 * search has patched, are set to one value: 0xAA, or that of the environment variable FILL. Left
 * alone are the two operands that gen_captures puts back before it returns (see moves.s); they are
 * compared with the image instead. A write outside the core's own memory is an error, and so is a
 * read from $D000 on. */
#include "position.c"               /* state.h and the comparison see what is static in the model */
#include "moves.c"
#include "search.c"
#define main     model_main
#define is_quiet main_is_quiet      /* search.c has another one */
#include "main.c"
#undef main
#undef is_quiet

#include "state.h"

static struct {
    uint16_t run, clear, make, limit_nodes, limit_depth, stop, nodes, best, score, reached;
    uint16_t killer_from, killer_to, begin, end;
    uint16_t last_rank[2];
    uint8_t last[2];
} the;

typedef struct {
    Result result;
    uint64_t cycles, before_first;
} Answer;

static int image_start, image_end;
static uint8_t patched[65536];
static unsigned deepest;            /* bytes of stack, the return address of search_run included */
static uint64_t longest;            /* cycles without a look at the stop flag, from the JSR to the RTS */
static uint64_t all_nodes, all_cycles;
static uint8_t highest;             /* ply of a node */

/* By address: what search.s calls. */
static struct { uint64_t calls, cycles, most; } called[65536];

static bool put_back(uint16_t address) { return address == the.last_rank[0] || address == the.last_rank[1]; }

static void write_byte(cpu6502_t *c, uint16_t address, uint8_t value)
{
    if (address >= at.zp && address < at.zp_end) ;
    else if (address >= at.work && address < at.work_end) ;
    else if (TT_ENTRIES && address >= at.table_first && address < at.table_first + 8 * TT_ENTRIES) ;
    else if (address >= image_start && address < image_end) patched[address] = !put_back(address);
    else if (address >> 8 != 1) fail("a write to %s from %s", place(address), place(c->pc));
    c->mem[address] = value;
}

/* Not even a BIT that only skips the next instruction may touch the I/O or the KERNAL ROM. */
static uint8_t read_byte(cpu6502_t *c, uint16_t address)
{
    if (address >= 0xD000) fail("a read of %04x from %s", address, place(c->pc));
    return c->mem[address];
}

static void find_search(void)
{
    image_start = symbol("image_start");
    image_end = symbol("code_end");
    the.last_rank[0] = symbol("last_rank_w") + 1;
    the.last_rank[1] = symbol("last_rank_b") + 1;
    the.run = symbol("search_run");
    the.clear = symbol("search_clear");
    the.make = symbol("make");
    the.end = symbol("search_end");
    the.limit_nodes = symbol("node_limit");
    the.limit_depth = symbol("depth_limit");
    the.stop = symbol("stop");
    the.nodes = symbol("nodes");
    the.best = symbol("best_from");
    the.score = symbol("best_score");
    the.reached = symbol("reached");
    the.killer_from = symbol("killer_from");
    the.killer_to = symbol("killer_to");
    the.begin = the.clear < the.run ? the.clear : the.run;
}

/* Runs a routine to its RTS; stop is set after so many cycles, if not 0. */
static void call(uint16_t address, uint64_t limit, Answer *answer)
{
    uint64_t looked = 0, began = 0;
    uint16_t routine = 0, back = 0;
    uint8_t lowest = 0xFF, sp = 0;

    cpu.a = cpu.x = cpu.y = fill;
    cpu.status = FLAG_U | FLAG_I | FLAG_C | FLAG_V;
    cpu.sp = 0xFF;
    cpu.mem[0x100 + cpu.sp--] = (CALLER + 2) >> 8;
    cpu.mem[0x100 + cpu.sp--] = (CALLER + 2) & 0xFF;
    cpu.pc = address;
    cpu.cycles = 6;
    answer->before_first = 0;
    while (cpu.pc != CALLER + 3) {
        uint16_t pc = cpu.pc;
        if (routine) {
            if (pc == back && cpu.sp == sp) {
                uint64_t cycles = cpu.cycles - began;
                called[routine].calls++;
                called[routine].cycles += cycles;
                if (cycles > called[routine].most) called[routine].most = cycles;
                routine = 0;
            }
        }
        if (!routine && cpu.mem[pc] == 0x20 && pc >= the.begin && pc < the.end) {
            uint16_t target = cpu.mem[pc + 1] | cpu.mem[pc + 2] << 8;
            if (target < the.begin || target >= the.end) {
                routine = target;
                if (cpu.mem[at.ply] > highest) highest = cpu.mem[at.ply];
                back = pc + 3;
                sp = cpu.sp;
                began = cpu.cycles;
            }
        }
        if (cpu.mem[pc] == 0xA5 && cpu.mem[pc + 1] == the.stop) {
            if (cpu.cycles - looked > longest) longest = cpu.cycles - looked;
            looked = cpu.cycles;
        }
        if (pc == the.make && !answer->before_first) answer->before_first = cpu.cycles;
        if (limit && cpu.cycles >= limit) {
            cpu.mem[the.stop] = 1;
            limit = 0;
        }
        nmos6502_step(&cpu);
        if (cpu.sp < lowest) lowest = cpu.sp;
        if (cpu.cycles > 20000000000u) fail("the core does not come back: %s", place(cpu.pc));
    }
    if (address == the.run && cpu.cycles - looked > longest) longest = cpu.cycles - looked;
    if (0xFFu - lowest > deepest) deepest = 0xFF - lowest;
    answer->cycles = cpu.cycles;
    if (!(cpu.status & FLAG_I) || cpu.status & FLAG_D) fail("I or D changed");
    for (int i = 0; i < 2; i++)
        if (cpu.mem[the.last_rank[i]] != the.last[i]) fail("gen_captures left its operands changed");
}

static void clear_core(void)
{
    Answer ignored;

    call(the.clear, 0, &ignored);
}

static void put(uint16_t address, uint32_t value, int bytes)
{
    while (bytes--) {
        cpu.mem[address++] = value;
        value >>= 8;
    }
}

static uint32_t get(uint16_t address, int bytes)
{
    uint32_t value = 0;

    while (bytes--) value = value << 8 | cpu.mem[address + bytes];
    return value;
}

static void search_core(const Position *p, const Limits *l, uint64_t cycles, Answer *answer)
{
    uint8_t kept[768], other = cpu.mem[at.other_search];

    memcpy(kept, &cpu.mem[at.history], sizeof kept);
    memset(&cpu.mem[at.zp], fill, at.zp_end - at.zp);
    memset(&cpu.mem[at.work], fill, at.work_end - at.work);
    for (int i = image_start; i < image_end; i++) if (patched[i]) cpu.mem[i] = fill;
    memcpy(&cpu.mem[at.history], kept, sizeof kept);
    cpu.mem[at.other_search] = other;
    load_state(p);
    put(the.limit_nodes, l->nodes ? l->nodes : UINT32_MAX, 4);
    put(the.limit_depth, l->depth ? l->depth : MAX_PLY, 1);
    cpu.mem[the.stop] = 0;
    call(the.run, cycles, answer);
    answer->result.best = get(the.best, 2);
    answer->result.score = core_score(get(the.score, 2));
    answer->result.nodes = get(the.nodes, 4);
    answer->result.depth = cpu.mem[the.reached];
    if (cpu.mem[the.stop]) fail("the stop flag is still set");
}

/* ---- line protocol ---- */

static void core_go(const Position *p, char *args)
{
    Limits limits = { 0 };
    uint64_t cycles = 0;
    char best[6] = "0000", *word = strtok(args, " ");
    Answer answer;

    for (; word; word = strtok(NULL, " ")) {
        char *text = strtok(NULL, " ");
        if (!strcmp(word, "nodes")) limits.nodes = read_integer(text, 0, UINT32_MAX);
        else if (!strcmp(word, "depth")) limits.depth = read_integer(text, 1, MAX_PLY);
        else if (!strcmp(word, "cycles")) cycles = read_integer(text, 1, INT64_MAX);
        else fail("usage: go nodes N [depth D] [cycles C]");
    }
    if (!limits.nodes && !limits.depth && !cycles) fail("go needs a limit");
    search_core(p, &limits, cycles, &answer);
    if (answer.result.best) move_text(p, answer.result.best, best);
    printf("move %s score %d nodes %lu depth %d cycles %llu\n", best, answer.result.score,
           (unsigned long)answer.result.nodes, answer.result.depth, (unsigned long long)answer.cycles);
    if (fflush(stdout)) fail("cannot write the answer");
}

static void run_core_protocol(void)
{
    Position p;
    char *line = NULL;
    size_t size = 0;
    ssize_t length;

    pos_from_fen(&p, START_FEN);
    while ((length = getline(&line, &size, stdin)) >= 0) {
        if (length && line[length - 1] == '\n') line[--length] = '\0';
        if (!strcmp(line, "quit")) break;
        if (!strcmp(line, "new")) {
            clear_core();
            pos_from_fen(&p, START_FEN);
        }
        else if (!strncmp(line, "position ", 9)) read_position(&p, line + 9);
        else if (!strncmp(line, "go ", 3)) core_go(&p, line + 3);
        else fail("unknown command: %s", line);
    }
    if (ferror(stdin)) fail("cannot read the input");
    free(line);
}

/* ---- comparison ---- */

static void new_game(void)
{
    search_clear();
    clear_core();
}

static void check_search(const Position *p, const Result *right, const Result *got)
{
    char fen[96];

    wrong_name = NULL;
    note("move", 0, got->best, right->best);
    note("score", 0, (uint16_t)got->score, (uint16_t)right->score);
    note("nodes", 0, got->nodes, right->nodes);
    note("depth", 0, got->depth, right->depth);
    note("other_search", 0, cpu.mem[at.other_search], search_bit ^ THIS_SEARCH);
    for (int i = 0; i < 2 * MAX_PLY; i++) {
        Move m = node.killer[i / MAX_PLY][i % MAX_PLY];
        note("killer", i, cpu.mem[the.killer_from + i] | cpu.mem[the.killer_to + i] << 8, m);
    }
    for (int i = 0; i < 768; i++) note("history", i, cpu.mem[at.history + i], refuted[i >> 7][i & 127]);
#if TT_ENTRIES
    for (int i = 0; i < TT_ENTRIES; i++) check_entry(i);
#endif
    visit_state(false, p);
    check_sums(p);
    if (!wrong_name) return;
    pos_to_fen(p, fen);
    fail("the core differs from the model in %s after %lu nodes: %s+%d is %04x, not %04x", fen,
         (unsigned long)right->nodes, wrong_name, wrong_index, wrong_value, right_value);
}

static void search_here(Position *p, uint32_t nodes, bool counted)
{
    Limits limits = { .nodes = nodes };
    Answer answer;
    Result right;

    search_core(p, &limits, 0, &answer);
    search(p, &limits, &right);
    check_search(p, &right, &answer.result);
    all_nodes += right.nodes;
    all_cycles += answer.cycles;
    if (counted)
        printf("nodes %lu cycles %llu before %llu\n", (unsigned long)right.nodes,
               (unsigned long long)answer.cycles, (unsigned long long)answer.before_first);
}

static void compare(const char *path, char *list)
{
    uint32_t nodes[16];
    int limits = 0;

    for (char *word = strtok(list, ","); word; word = strtok(NULL, ",")) {
        if (limits == 16) fail("more than 16 limits");
        nodes[limits++] = read_integer(word, 1, UINT32_MAX - 1);
    }
    if (!limits) fail("no limit");
    search_file(path, nodes, limits);
    for (int i = 0; i < 65536; i++)
        if (called[i].calls)
            printf("call %.*s calls %llu cycles %llu most %llu\n", (int)strcspn(place(i), "+"), place(i),
                   (unsigned long long)called[i].calls, (unsigned long long)called[i].cycles,
                   (unsigned long long)called[i].most);
    printf("all nodes %llu cycles %llu\n", (unsigned long long)all_nodes, (unsigned long long)all_cycles);
    printf("stack %u polls %llu ply %u\n", deepest, (unsigned long long)longest, highest);
}

int main(int argc, char **argv)
{
    const char *text = getenv("FILL");

    if (argc != 2 && (argc != 5 || strcmp(argv[2], "--compare"))) {
        fprintf(stderr, "usage: core_sim IMAGE | core_sim IMAGE --compare FILE NODES[,NODES...]\n");
        return 2;
    }
    fill = text ? strtol(text, NULL, 0) : 0xAA;
    read_symbols(argv[1]);
    find_layout();
    find_search();
    load_image(argv[1]);
    find_centres();
    for (int i = 0; i < 2; i++) the.last[i] = cpu.mem[the.last_rank[i]];
    cpu.write_hook = write_byte;
    cpu.read_hook = read_byte;
    clear_core();
    if (argc == 2) run_core_protocol();
    else compare(argv[3], argv[4]);
    return 0;
}
