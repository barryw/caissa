/* The finished 6502 core behind its jump table, alone or beside the model.
 *
 *   core_sim IMAGE                          the model's line protocol (see model/main.c), played
 *                                           by the core; no options
 *       go nodes N [depth D] [jiffies J] [cycles C] [calls K]
 *                                           N may be 0, no limit, if one of the others is given. An
 *                                           interrupt calls stop after C cycles; the callback ends the
 *                                           search when it is called for the Kth time
 *       go cycles C [nodes N] [depth D]     a move of a match: see below
 *   core_sim IMAGE --beside                 the same, and the model has to agree with every search: see check_beside
 *   core_sim IMAGE --compare FILE NODES[,NODES...]
 *                                           searches each position of FILE with both; the lines
 *                                           take the limits in turn
 *   core_sim IMAGE --fen FILE COUNT         each line of FILE as a FEN, and COUNT texts made from each by
 *                                           chance: taken or refused as by the model, and the same position
 *   core_sim IMAGE --host                   what the interface promises, but for the play
 *
 * IMAGE.bin and IMAGE.sym are the linked core and its symbols. An answer has the cycles of the
 * search, from the host's JSR to the RTS. A position line that goes on from the last one plays only its new
 * moves; any other begins a new game, as set_fen does, where the model would keep its table. FILE of
 * --compare has a line for each position, as shadow's: startpos|fen FEN [moves MOVE...]; the position two
 * moves earlier is searched first, as in a game.
 *
 * With the word cycles first, C is all that a move may take: the search, the moves made since the last search in
 * position lines that went on from another, and interrupts, IRQ cycles for every JIFFY, the first at once. stop is
 * called RESERVE cycles early. More than C is an error. The answer has the sum as its cycles, and ends with
 * "making M interrupts I", the cycles of the moves and the number of interrupts. What begins a game is not
 * counted: the first position line after new, or one that does not go on from the last.
 *
 * --compare ends at the first difference in move, score, nodes, depth, killers, history, table or
 * position. It prints for every line the nodes, the cycles and those before the first move, then
 * what search.s calls and the deepest stack, counted from before the host's JSR.
 *
 * With the environment variable CALL=N searches have a callback that takes N cycles, RTS included, and
 * --compare sets a time that does not run out. The callback leaves junk in A, X, Y and the flags, but A = 0
 * and the time where the search wants it. Its own cycles count as the search's, but not in the time between
 * two calls.
 *
 * A search that is told to end may go on until it knows a legal move, however long that takes; it is an error if
 * it plays another move after the next look at the stop flag, or returns more than 100,000 cycles after both.
 * An answer of the protocol has at its end the cycles from the order to the return, or 0.
 *
 * Every call is made with junk in the registers and the zero page, and must leave zero page, flags and stack as
 * they were. Before each search all of working memory but the game, and every operand that any
 * search has patched, are set to one value: 0xAA, or that of the environment variable FILL. Left
 * alone are the two operands that gen_captures puts back before it returns (see moves.s); they are
 * compared with the image instead. A write outside the core's own memory or to what the host sets in the
 * parameter block is an error, and so is a read from $D000 on or behind the end of a text. */
#include <setjmp.h>

#include "position.c"               /* state.h and the comparison see what is static in the model */
#include "moves.c"
/* search.c defines next_move(void) and calls next_move() before every step of a node: at_step comes first. */
#define next_move(nothing) NEXT_MOVE_##nothing
#define NEXT_MOVE_void     model_next_move(void)
#define NEXT_MOVE_         (at_step(), model_next_move())
static void at_step(void);
#include "search.c"
#undef next_move
#define main     model_main
#define is_quiet main_is_quiet      /* search.c has another one */
#include "main.c"
#undef main
#undef is_quiet

#include "state.h"

/* The host's side of the interface, on purpose not taken from the symbols: entries of the jump table and
 * places of the parameter block, both from the image's start. */
enum { INIT = 0x00, SET_FEN = 0x03, SET_BOARD = 0x06, MAKE_MOVE = 0x09, TAKE_BACK = 0x0C, LEGAL = 0x0F,
       STATE = 0x12, SEARCH = 0x15, STOP = 0x18, NAME = 0x20, STATUS = 0x40, IN = 0x42, MOVE = 0x44,
       JIFFIES = 0x46, NODES = 0x48, DEPTH = 0x4C, CALLBACK = 0x4D, LOG = 0x4F, BEST = 0x53, SCORE = 0x55,
       NODES_DONE = 0x57, DEPTH_DONE = 0x5B, STOPPED = 0x62, VALID = 0x63, PARAMETERS_END = 0x80 };
enum { DONE, BAD_POSITION, ILLEGAL_MOVE, NO_TAKE_BACK, NO_POSITION, NO_LIMIT, NOT_YET = 0xFF };

/* What the host has in memory besides: an interrupt handler, the callback, which is played here in C, and
 * the text of a position, whose 0 is the last byte before TEXT_END. */
#define HANDLER   0x0320
#define HOST_CALL 0x0340
#define TEXT_END  0x0800

#define JIFFY   16421               /* cycles */
#define IRQ     219                 /* what the KERNAL's interrupt takes, entry and RTI included: measured with
                                     * Colossus, see RESULTS.md */
#define RESERVE 100000              /* cycles from the order to end to the end of the time of a move */

static struct {
    uint16_t make, run, end, exchange, cleared, table;
    uint16_t killer_from, killer_to, best_from;
    uint16_t last_rank[2];
    uint8_t last[2];
} the;

typedef struct {
    Result result;
    uint64_t cycles, before_first, after_order;     /* order: to end the search; 0 = none */
} Answer;

static int image_start, image_end, parameters;
static uint8_t patched[65536];
static unsigned deepest;            /* bytes of stack, the host's return address included */
static uint64_t longest;            /* cycles without a look at the stop flag, from the JSR to the RTS; with a
                                     * callback, without a call */
static uint64_t looked;
static uint64_t all_nodes, all_cycles;
static uint8_t highest;             /* ply of a node */
static uint8_t host_zp[256], host_flags = FLAG_I | FLAG_C | FLAG_V;

/* What happens during a call. */
static struct {
    uint64_t cycle, step;           /* an interrupt that calls stop: at a cycle, or before an instruction,
                                     * from 1; 0 = never */
    int call_cycles;                /* of the callback; 0: there is none */
    uint32_t cancel, calls;         /* the call that ends the search, 0 = none; calls so far */
    uint16_t clock;                 /* the callback's time when the host's call begins */
    uint64_t told;                  /* cycle of the callback's or the interrupt's order to end; 0 = none yet */
    uint64_t known;                 /* and of the first legal move the search knows */
    bool seen;                      /* the search has looked at the flag after both */
} during;
static struct {
    bool on;                        /* interrupts are counted */
    uint64_t making;                /* cycles of the moves made since the last search */
    uint64_t next;                  /* when the next interrupt comes, from the start of the moves */
    uint32_t interrupts;
} match;
static bool beside;                 /* the model searches too: so many times, */
static int searches_beside, searches_ended, latest_step;    /* up to its limit or an end, or left at a step */
static uint64_t steps;              /* instructions of the last call */
static uint16_t at_pc;              /* the instruction under way */
static uint64_t last_look;          /* the one that last read the stop flag */
static uint64_t step_of[65536];     /* the last time each was reached */

/* By address: what search.s calls. */
static struct { uint64_t calls, cycles, most; } called[65536];

static bool put_back(uint16_t address) { return address == the.last_rank[0] || address == the.last_rank[1]; }

static bool is_answer(int place)
{
    return place == STATUS || (place >= BEST && place <= DEPTH_DONE) || place == STOPPED || place == VALID;
}

static void write_byte(cpu6502_t *c, uint16_t address, uint8_t value)
{
    if (address >= at.zp && address < at.zp_end) {
        if ((address == the.best_from || address == the.best_from + 1) && value && !during.known
            && at_pc >= the.run && at_pc < the.end) during.known = c->cycles;
    }
    else if (address >= at.work && address < at.work_end) ;
    else if (TT_ENTRIES && address >= at.table_first && address < at.table_first + 8 * TT_ENTRIES) ;
    else if (address >= parameters && address < image_start + PARAMETERS_END) {
        if (!is_answer(address - image_start)) fail("a write to %s from %s", place(address), place(c->pc));
    }
    else if (address >= image_start && address < image_end) patched[address] = !put_back(address);
    else if (address >= at.ROW_LOW && address < at.ROW_LOW + 128) patched[address] = true;
    else if (address >> 8 != 1) fail("a write to %s from %s", place(address), place(c->pc));
    c->mem[address] = value;
}

/* Not even a BIT that only skips the next instruction may touch the I/O or the KERNAL ROM. */
static uint8_t read_byte(cpu6502_t *c, uint16_t address)
{
    if (address >= 0xD000 || (address >= TEXT_END && address < TEXT_END + 256))
        fail("a read of %04x from %s", address, place(c->pc));
    if (address == image_start + STOPPED && c->mem[at_pc] == 0xAD) {
        last_look = steps;
        if (during.told && during.known && c->mem[address]) during.seen = true;
        if (!during.call_cycles) {
            if (c->cycles - looked > longest) longest = c->cycles - looked;
            looked = c->cycles;
        }
    }
    return c->mem[address];
}

static void find_search(void)
{
    image_start = symbol("image_start");
    image_end = symbol("code_end");
    parameters = image_start + STATUS;
    the.last_rank[0] = symbol("last_rank_w") + 1;
    the.last_rank[1] = symbol("last_rank_b") + 1;
    the.make = symbol("make");
    the.run = symbol("search_run");
    the.end = symbol("search_end");
    the.exchange = symbol("zp_exchange");
    the.cleared = symbol("stop_cleared");
    the.killer_from = symbol("killer_from");
    the.killer_to = symbol("killer_to");
    the.best_from = symbol("best_from");
}

/* After load_image, which fills all of memory first. */
static void install_host(void)
{
    static const uint8_t PRESS[] = { 0x48, 0xF8, 0x20, 0, 0, 0x68, 0x40 };  /* PHA SED JSR stop PLA RTI */

    for (int i = 0; i < 256; i++) host_zp[i] = 7 * i + 3;
    memcpy(cpu.mem, host_zp, sizeof host_zp);
    memcpy(&cpu.mem[HANDLER], PRESS, sizeof PRESS);
    cpu.mem[HANDLER + 3] = image_start + STOP;
    cpu.mem[HANDLER + 4] = (image_start + STOP) >> 8;
}

static void push(uint8_t value) { cpu.mem[0x100 + cpu.sp--] = value; }
static uint8_t pull(void) { return cpu.mem[0x100 + ++cpu.sp]; }

/* The host's callback. */
static void host_call(void)
{
    uint16_t now = during.clock + cpu.cycles / JIFFY;
    bool timed = cpu.mem[image_start + JIFFIES] || cpu.mem[image_start + JIFFIES + 1];

    if (cpu.cycles - looked > longest) longest = cpu.cycles - looked;
    if (!(cpu.status & FLAG_I) != !(host_flags & FLAG_I) || cpu.status & FLAG_D)
        fail("the callback gets a wrong I or D");
    cpu.a = ++during.calls == during.cancel ? 0x40 : 0;
    cpu.x = timed ? now : 0x5C;
    cpu.y = timed ? now >> 8 : 0xE3;
    cpu.status = (cpu.status & (FLAG_I | FLAG_U)) | FLAG_D | (during.calls & 1 ? FLAG_C | FLAG_Z : FLAG_N | FLAG_V);
    cpu.pc = pull();
    cpu.pc |= pull() << 8;
    cpu.pc++;
    cpu.cycles += during.call_cycles;
    if (cpu.a) during.told = cpu.cycles;
    looked = cpu.cycles;
}

/* A JSR of the host to an entry of the jump table, up to the RTS. Returns STATUS. */
static int call(int entry, Answer *answer)
{
    uint64_t began = 0;
    uint16_t routine = 0, back = 0;
    uint8_t lowest = 0xFF, sp = 0, before = 0xFF;   /* the stack before an interrupt, else 0xFF */

    memcpy(cpu.mem, host_zp, sizeof host_zp);
    cpu.a = cpu.x = cpu.y = fill;
    cpu.status = FLAG_U | host_flags;
    cpu.sp = 0xFF;
    push((CALLER + 2) >> 8);
    push((CALLER + 2) & 0xFF);
    cpu.pc = image_start + entry;
    cpu.cycles = 6;
    looked = steps = during.calls = during.known = during.seen = 0;
    during.told = entry == SEARCH && cpu.mem[image_start + STOPPED];
    answer->before_first = 0;
    memset(step_of, 0, sizeof step_of);
    while (cpu.pc != CALLER + 3) {
        uint16_t pc = cpu.pc;

        if (routine && pc == back && cpu.sp == sp) {
            uint64_t cycles = cpu.cycles - began;
            called[routine].calls++;
            called[routine].cycles += cycles;
            if (cycles > called[routine].most) called[routine].most = cycles;
            routine = 0;
        }
        if (pc == HOST_CALL) {
            host_call();
            continue;
        }
        if (!routine && cpu.mem[pc] == 0x20 && pc >= the.run && pc < the.end) {
            uint16_t target = cpu.mem[pc + 1] | cpu.mem[pc + 2] << 8;
            if (target < the.run || target >= the.end) {
                routine = target;
                if (cpu.mem[at.ply] > highest) highest = cpu.mem[at.ply];
                back = pc + 3;
                sp = cpu.sp;
                began = cpu.cycles;
            }
        }
        if (pc == the.make && during.seen) fail("a move is played after the order to end was seen");
        if (pc == the.make && !answer->before_first) answer->before_first = cpu.cycles;
        while (match.on && match.making + cpu.cycles >= match.next) {
            cpu.cycles += IRQ;
            match.next += JIFFY;
            match.interrupts++;
        }
        if (before == 0xFF) step_of[pc] = ++steps;
        if (before == 0xFF && ((during.cycle && cpu.cycles >= during.cycle) || during.step == steps)) {
            before = cpu.sp;
            during.told = cpu.cycles;
            push(cpu.pc >> 8);
            push(cpu.pc & 0xFF);
            push(cpu.status & ~0x10);
            cpu.pc = HANDLER;
            cpu.status |= FLAG_I;
            cpu.cycles += 7;
            during.cycle = during.step = 0;
        }
        at_pc = cpu.pc;
        nmos6502_step(&cpu);
        if (cpu.sp == before) before = 0xFF;
        if (before == 0xFF && cpu.sp < lowest) lowest = cpu.sp;
        if (cpu.cycles > 20000000000u) fail("the core does not come back: %s", place(cpu.pc));
    }
    if (entry == SEARCH && cpu.cycles - looked > longest) longest = cpu.cycles - looked;
    if (0xFFu - lowest > deepest) deepest = 0xFF - lowest;
    answer->cycles = cpu.cycles;
    answer->after_order = during.told ? cpu.cycles - during.told : 0;
    if (during.told && during.known) {
        uint64_t both = during.told > during.known ? during.told : during.known;
        if (cpu.cycles - both > 100000)
            fail("%llu cycles from the order to end and a legal move to the return",
                 (unsigned long long)(cpu.cycles - both));
    }
    during.cycle = during.step = 0;
    if ((cpu.status ^ host_flags) & 0xCF) fail("entry %02x changes the flags: %02x", entry, cpu.status);
    if (cpu.sp != 0xFF) fail("entry %02x leaves the stack at %02x", entry, cpu.sp);
    if (memcmp(cpu.mem, host_zp, sizeof host_zp)) fail("entry %02x changes the host's zero page", entry);
    for (int i = 0; i < 2; i++)
        if (cpu.mem[the.last_rank[i]] != the.last[i]) fail("gen_captures left its operands changed");
    return cpu.mem[image_start + STATUS];
}

static void must(int entry, int status)
{
    Answer ignored;
    int got = call(entry, &ignored);

    if (got != status) fail("entry %02x gives status %d, not %d", entry, got, status);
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

static void must_stop(void)
{
    Answer ignored;
    uint8_t status = cpu.mem[image_start + STATUS];
    uint8_t kept = host_flags;

    host_flags = 0x80;              /* what stop makes of them */
    if (call(STOP, &ignored) != status || !cpu.mem[image_start + STOPPED]) fail("stop does not set its flag");
    host_flags = kept;
}

/* The core's zero page as it is during a call, for a look at it, and back. */
static void exchange(void)
{
    for (int i = 0; i < at.zp_end - at.zp; i++) {
        uint8_t kept = cpu.mem[at.zp + i];
        cpu.mem[at.zp + i] = cpu.mem[the.exchange + i];
        cpu.mem[the.exchange + i] = kept;
    }
}

/* Between calls: notes the first difference from the model's position. */
static void check_position(const Position *p)
{
    exchange();
    visit_state(false, p);
    exchange();
}

static int set_text(const char *text)
{
    size_t size = strlen(text) + 1;
    uint16_t address = TEXT_END - size;
    Answer ignored;

    if (size > 1024) fail("a text of %zu characters", size);
    memcpy(&cpu.mem[address], text, size);
    put(image_start + IN, address, 2);
    return call(SET_FEN, &ignored);
}

static int make_in_core(Move m)
{
    Answer answer;
    int status;

    put(image_start + MOVE, m, 2);
    status = call(MAKE_MOVE, &answer);
    match.making += answer.cycles;
    return status;
}

/* The core plays it too, and has then the same position. */
static void play_move(Position *p, Move m)
{
    char text[6], fen[96];

    move_text(p, m, text);
    if (make_in_core(m)) fail("the core does not play %s", text);
    pos_commit(p, m);
    wrong_name = NULL;
    check_position(p);
    if (!wrong_name) return;
    pos_to_fen(p, fen);
    fail("after %s, %s: %s+%d is %04x, not %04x", text, fen, wrong_name, wrong_index, wrong_value, right_value);
}

static char last_line[65536];       /* the position in the core */

static void set_position(Position *p, char *args)
{
    size_t length = strlen(last_line);
    char *rest = args + length, *moves;
    bool begins = false;

    if (strlen(args) >= sizeof last_line) fail("a line is too long");
    if (length && !strncmp(args, last_line, length) && (!*rest || *rest == ' ')) {
        strcpy(last_line, args);
        if (!strncmp(rest, " moves ", 7)) rest += 7;
    } else {
        begins = true;
        strcpy(last_line, args);
        moves = strstr(args, " moves ");
        rest = moves ? moves + 7 : args + strlen(args);
        if (moves) *moves = '\0';
        read_position(p, args);
        if (!strcmp(args, "startpos")) must(INIT, DONE);
        else if (set_text(args + 4)) fail("the core refuses %s", args);
        wrong_name = NULL;
        check_position(p);
        if (wrong_name) fail("%s: %s+%d is %04x, not %04x", args, wrong_name, wrong_index, wrong_value, right_value);
    }
    for (char *text = strtok(rest, " "); text; text = strtok(NULL, " ")) {
        Move m = find_legal_move(p, text);
        if (!m) fail("illegal move: %s", text);
        play_move(p, m);
    }
    if (begins) match.making = 0;
}

/* Junk everywhere but in the game p, in history and what the table needs, and in the parameter block. */
static void spoil(const Position *p)
{
    uint8_t kept[768], other = cpu.mem[at.other_search];

    memcpy(kept, &cpu.mem[at.history], sizeof kept);
    memset(&cpu.mem[at.work], fill, at.work_end - at.work);
    for (int i = 0; i < 65536; i++) if (patched[i]) cpu.mem[i] = fill;
    memcpy(&cpu.mem[at.history], kept, sizeof kept);
    cpu.mem[at.other_search] = other;
    exchange();
    load_state(p);
    exchange();
}

/* Limits as the host gives them, 0 for none. */
static int search_with(uint32_t nodes, int depth, int jiffies, Answer *answer)
{
    put(image_start + NODES, nodes, 4);
    put(image_start + DEPTH, depth, 1);
    put(image_start + JIFFIES, jiffies, 2);
    put(image_start + CALLBACK, during.call_cycles ? HOST_CALL : 0, 2);
    int status = call(SEARCH, answer);
    answer->result.best = get(image_start + BEST, 2);
    answer->result.score = get(image_start + SCORE, 2);
    answer->result.nodes = get(image_start + NODES_DONE, 4);
    answer->result.depth = cpu.mem[image_start + DEPTH_DONE];
    return status;
}

static void search_core(const Position *p, uint32_t nodes, int depth, int jiffies, Answer *answer)
{
    spoil(p);
    if (search_with(nodes, depth, jiffies, answer)) fail("search gives status %d", cpu.mem[image_start + STATUS]);
    if (cpu.mem[image_start + STOPPED]) fail("the stop flag is still set");
}

/* ---- line protocol ---- */

static void check_beside(const Position *p, int depth, const Result *got);

static void core_go(const Position *p, char *args)
{
    bool whole = !strncmp(args, "cycles ", 7);
    uint64_t limit = 0, cycles;
    uint32_t nodes = 0;
    int depth = 0, jiffies = 0, call_cycles = during.call_cycles;
    char best[6] = "0000", *word = strtok(args, " ");
    Answer answer;

    for (; word; word = strtok(NULL, " ")) {
        char *text = strtok(NULL, " ");
        if (!strcmp(word, "nodes")) nodes = read_integer(text, 0, UINT32_MAX);
        else if (!strcmp(word, "depth")) depth = read_integer(text, 1, MAX_PLY);
        else if (!strcmp(word, "jiffies")) jiffies = read_integer(text, 1, UINT16_MAX);
        else if (!strcmp(word, "cycles")) during.cycle = read_integer(text, 1, INT64_MAX);
        else if (!strcmp(word, "calls")) during.cancel = read_integer(text, 1, UINT32_MAX);
        else fail("usage: go nodes N [depth D] [jiffies J] [cycles C] [calls K], or go cycles C [nodes N] [depth D]");
    }
    if (whole) {
        if (jiffies || during.cancel) fail("a match has no callback");
        limit = during.cycle;
        during.cycle = limit > RESERVE + match.making ? limit - RESERVE - match.making : 1;
        match.on = true;
        match.next = match.interrupts = 0;
    }
    if (!nodes && !depth && !jiffies && !during.cycle && !during.cancel) fail("go needs a limit");
    if ((jiffies || during.cancel) && !call_cycles) during.call_cycles = 16;
    if (!nodes && !during.call_cycles && !depth) depth = MAX_PLY;   /* the core knows nothing of the interrupt */
    search_core(p, nodes, depth, jiffies, &answer);
    during.call_cycles = call_cycles;
    during.cancel = 0;
    match.on = false;
    cycles = answer.cycles + (whole ? match.making : 0);
    if (whole && cycles > limit)
        fail("a move of %llu cycles is over the limit of %llu", (unsigned long long)cycles, (unsigned long long)limit);
    if (beside) check_beside(p, depth, &answer.result);
    if (answer.result.best) move_text(p, answer.result.best, best);
    printf("move %s score %d nodes %lu depth %d cycles %llu after %llu", best, answer.result.score,
           (unsigned long)answer.result.nodes, answer.result.depth, (unsigned long long)cycles,
           (unsigned long long)answer.after_order);
    if (whole) printf(" making %llu interrupts %u", (unsigned long long)match.making, match.interrupts);
    putchar('\n');
    match.making = 0;
    if (fflush(stdout)) fail("cannot write the answer");
}

static void new_game(void)
{
    search_clear();
    *last_line = '\0';              /* so that the next position begins with set_fen */
}

static void run_core_protocol(void)
{
    static char start[] = "startpos";
    Position p;
    char *line = NULL;
    size_t size = 0;
    ssize_t length;

    set_position(&p, start);
    while ((length = getline(&line, &size, stdin)) >= 0) {
        if (length && line[length - 1] == '\n') line[--length] = '\0';
        if (!strcmp(line, "quit")) break;
        if (!strcmp(line, "new")) {
            new_game();
            /* As loaded: init leaves old bytes in the table, and what a look at them takes depends on them. */
            if (TT_ENTRIES) memset(&cpu.mem[at.table_first], fill, 8 * TT_ENTRIES);
            set_position(&p, start);
            *last_line = '\0';      /* the next position begins the game, whatever it is */
        }
        else if (!strncmp(line, "position ", 9)) set_position(&p, line + 9);
        else if (!strncmp(line, "go ", 3)) core_go(&p, line + 3);
        else fail("unknown command: %s", line);
    }
    if (ferror(stdin)) fail("cannot read the input");
    free(line);
    if (beside) fprintf(stderr, "%d searches agree with the model, %d of them left early, at step %d at most\n",
                        searches_beside, searches_beside - searches_ended, latest_step);
}

/* ---- comparison ---- */

/* Notes the first difference in what a search answers and leaves. */
static void compare_search(const Position *p, const Result *right, const Result *got)
{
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
    exchange();
    visit_state(false, p);
    check_sums(p);
    exchange();
}

static void check_search(const Position *p, const Result *right, const Result *got)
{
    char fen[96];

    compare_search(p, right, got);
    if (!wrong_name) return;
    pos_to_fen(p, fen);
    fail("the core differs from the model in %s after %lu nodes: %s+%d is %04x, not %04x", fen,
         (unsigned long)right->nodes, wrong_name, wrong_index, wrong_value, right_value);
}

/* The step of a node at which the model's search is left, counted after so many nodes; -1: at none. */
static struct { uint32_t nodes; int step; jmp_buf out; } leave_at = { .step = -1 };

static void at_step(void)
{
    if (leave_at.step >= 0 && result.nodes == leave_at.nodes && !leave_at.step--) longjmp(leave_at.out, 1);
}

/* The core has searched p until a stop. A stop falls on a step of a node, and the model knows only a node limit,
 * which lets it go on closing nodes until it needs another. So the model searches as many nodes and is left at the
 * first step after them, then at the second and so on, last by the limit itself. One of these has to give the
 * core's answer and leave the same table, history and killers. */
static void check_beside(const Position *p, int depth, const Result *got)
{
    static struct { uint8_t table[8 * TT_ENTRIES + 1], refuted[sizeof refuted], bit; } kept;
    static Position copy;
    static Result right;
    static int step;
    static bool ended;
    Limits all = { .nodes = got->nodes, .depth = depth };

#if TT_ENTRIES
    memcpy(kept.table, table, sizeof table);
#endif
    memcpy(kept.refuted, refuted, sizeof refuted);
    kept.bit = search_bit;
    for (step = 0, ended = false; ; step++) {
#if TT_ENTRIES
        memcpy(table, kept.table, sizeof table);
#endif
        memcpy(refuted, kept.refuted, sizeof refuted);
        search_bit = kept.bit;
        copy = *p;
        leave_at.nodes = got->nodes;
        leave_at.step = step;
        if (!setjmp(leave_at.out)) {
            search(&copy, &all, &right);
            ended = true;
        } else {
            while (pos->ply) unmake();
            right = result;
        }
        leave_at.step = -1;
        /* With copy, for the search has chosen its view of the board. */
        if (ended) check_search(&copy, &right, got);
        else compare_search(&copy, &right, got);
        if (ended || !wrong_name) break;
    }
    searches_beside++;
    if (ended) searches_ended++;
    else if (step > latest_step) latest_step = step;
}

static void search_here(Position *p, uint32_t nodes, bool counted)
{
    Limits limits = { .nodes = nodes };
    Answer answer;
    Result right;

    search_core(p, nodes, 0, during.call_cycles ? UINT16_MAX : 0, &answer);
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

/* ---- texts ---- */

static uint32_t chance(uint32_t n)
{
    static uint32_t state = 2463534242u;

    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state % n;
}

/* One to three places changed. */
static void mutate(char *text)
{
    static const char LIKELY[] = "pnbrqkPNBRQKPPpp1122334455667788//  wb--KQkqabcdefgh0909";

    for (int n = 1 + chance(3); n--; ) {
        size_t length = strlen(text), i = chance(length + 1);
        char c = chance(8) ? LIKELY[chance(sizeof LIKELY - 1)] : (char)(1 + chance(255));
        switch (chance(4)) {
        case 0: if (i < length) memmove(text + i, text + i + 1, length - i); break;
        case 1: memmove(text + i + 1, text + i, length - i + 1); text[i] = c; break;
        case 2: if (i < length) text[i] = c; break;
        default: if (!chance(3)) text[i] = '\0';
                 else if (i + 1 < length) { c = text[i]; text[i] = text[i + 1]; text[i + 1] = c; }
        }
    }
}

/* Returns whether the text is a position; the model must say the same. */
static bool try_text(const char *text)
{
    Position p;
    bool right = strlen(text) < 256 && pos_from_fen(&p, text);
    int status = set_text(text);

    if (status != (right ? DONE : BAD_POSITION)) fail("status %d for the text: %s", status, text);
    wrong_name = NULL;
    if (right) check_position(&p);
    else must(MAKE_MOVE, NO_POSITION);
    if (wrong_name) fail("%s+%d is %04x, not %04x, for: %s", wrong_name, wrong_index, wrong_value, right_value, text);
    return right;
}

static void try_texts(const char *path, int count)
{
    char *line = NULL, text[1024];
    size_t size = 0;
    ssize_t length;
    int given = 0, taken = 0, made = 0, made_taken = 0;
    FILE *in = fopen(path, "r");

    if (!in) fail("cannot read %s", path);
    while ((length = getline(&line, &size, in)) >= 0) {
        if (length && line[length - 1] == '\n') line[--length] = '\0';
        if (length > 1000) fail("a line is too long");
        given++;
        taken += try_text(line);
        for (int i = 0; i < count; i++, made++) {
            strcpy(text, line);
            mutate(text);
            made_taken += try_text(text);
        }
    }
    free(line);
    fclose(in);
    printf("texts %d taken %d, made of them %d taken %d\n", given, taken, made, made_taken);
}

/* ---- the interface ---- */

#define MIDDLE "r1bqk2r/pppp1ppp/2n2n2/2b1p3/2B1P3/2N2N2/PPPP1PPP/R1BQK2R w KQkq - 6 5"

#define CHECK(condition) do { if (!(condition)) fail("line %d: %s", __LINE__, #condition); } while (0)

static bool same(const Result *a, const Result *b)
{
    return a->best == b->best && a->score == b->score && a->nodes == b->nodes && a->depth == b->depth;
}

static bool is_legal(const Position *p, Move m)
{
    Move moves[MAX_MOVES];

    for (int n = legal_moves(p, moves); n--; ) if (moves[n] == m) return true;
    return false;
}

static void begin(Position *p, const char *fen)
{
    CHECK(pos_from_fen(p, fen));
    CHECK(!set_text(fen));
}

static void check_identity(void)
{
    const uint8_t *name = &cpu.mem[image_start + NAME];

    CHECK(!memcmp(name, "CAISSA\1", 7));
    CHECK((name[7] | name[8] << 8) == at.work && (name[9] | name[10] << 8) == at.table_first);
    CHECK(name[11] == TT_ENTRIES / 32 && name[12] == at.zp);
    CHECK((name[13] | name[14] << 8) == symbol("eval_end") - image_start);
    for (int i = 0; i < 9; i++) CHECK(cpu.mem[image_start + 3 * i] == 0x4C);
}

/* No call but init and set_fen does anything without a position. */
static void check_no_position(void)
{
    static uint8_t before[65536];
    const int CALLS[] = { SET_BOARD, MAKE_MOVE, TAKE_BACK, LEGAL, STATE, SEARCH };

    memcpy(before, cpu.mem, sizeof before);
    for (int i = 0; i < 6; i++) must(CALLS[i], NO_POSITION);
    before[image_start + STATUS] = NO_POSITION;
    for (int i = 0x200; i < 65536; i++)
        if (cpu.mem[i] != before[i]) fail("without a position %s changes", place(i));
}

static void check_calls_to_come(void)
{
    const int CALLS[] = { SET_BOARD, TAKE_BACK, LEGAL, STATE };
    Position p;

    begin(&p, MIDDLE);
    for (int i = 0; i < 4; i++) must(CALLS[i], NOT_YET);
    wrong_name = NULL;
    check_position(&p);
    CHECK(!wrong_name);
}

/* What the host sets is not touched: write_byte sees to that. Here, that init needs none of it. */
static void check_init(void)
{
    Position p;

    pos_from_fen(&p, START_FEN);
    memset(&cpu.mem[image_start + IN], 0xFF, BEST - IN);
    must(INIT, DONE);
    wrong_name = NULL;
    check_position(&p);
    CHECK(!wrong_name);
}

/* Junk in all that the evaluation keeps, and in what it has patched. */
static void spoil_evaluation(uint8_t log_top)
{
    cpu.mem[the.exchange + at.log_top - at.zp] = log_top;
    for (int i = 0; i < 16; i++) cpu.mem[the.exchange + at.acc_high + i - at.zp] = chance(256);
    for (int i = 0; i < symbol("OUT_BELOW") + plies; i++) {
        cpu.mem[at.acc_own + i] = chance(256);
        cpu.mem[at.acc_other + i] = chance(256);
    }
    for (int i = 0; i < symbol("LOG_SIZE"); i++) cpu.mem[symbol("acc_log") + i] = chance(256);
    for (int i = 0; i < plies; i++) cpu.mem[symbol("log_base") + i] = chance(256);
    cpu.mem[at.deep_from] = chance(256);
    for (int i = 0; i < 65536; i++) if (patched[i]) cpu.mem[i] = chance(256);
}

/* The first move after a position is set up, with an en passant capture that is not played: the state is
 * the model's whatever the evaluation kept before, above all log_top, which says where make writes. */
static void check_first_move(void)
{
    static const struct { const char *fen, *moves[4]; } CASES[] = {
        { "1nbB1k1r/p1N4p/3p3b/4Ppp1/2p5/1Qn4q/PP2PPPP/R3KBNR w K f6 0 20", { "e5d6", "b3c3", "g2h3", "e5e6" } },
        { "r3kbnr/pp2pppp/1qN4Q/2P5/4pPP1/3P3B/P1n4P/1NBb1K1R b k f3 0 20", { "e4d3", "b6c6", "g7h6", "e4e3" } },
        { "r3k2r/1P5p/8/3pP3/8/8/8/R3K2R w KQkq d6 0 1", { "e1g1", "e1c1", "b7b8q", "b7a8n" } } };

    for (int i = 0; i < 3; i++) {
        static cpu6502_t start;
        Position p;
        begin(&p, CASES[i].fen);
        start = cpu;
        for (int j = 0; j < 4; j++) {
            Move m = find_legal_move(&p, (char *)CASES[i].moves[j]);
            CHECK(m);
            for (int log_top = 0; log_top < 256; log_top++) {
                Position q = p;
                cpu = start;
                spoil_evaluation(log_top);
                play_move(&q, m);
            }
        }
    }
}

static void check_moves(void)
{
    static const char *const FENS[] = { "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1", "4k3/8/8/2PpP3/8/8/8/4K3 w - d6 0 1",
        "4k3/8/8/8/7b/8/3P1P2/4K3 w - - 0 1" };
    static cpu6502_t before;

    for (int i = 0; i < 4; i++) {
        Position p, q;
        Move moves[MAX_MOVES];
        int n;
        begin(&p, FENS[i]);
        n = legal_moves(&p, moves);
        for (int j = 0; j < n + 150; j++) {
            Move m = j < n ? moves[j] : j < n + 50 ? (moves[chance(n)] ^ 1 << chance(16)) : chance(65536);
            bool legal = is_legal(&p, m);
            before = cpu;
            spoil_evaluation(chance(256));
            q = p;
            if (legal) play_move(&q, m);
            else {
                CHECK(make_in_core(m) == ILLEGAL_MOVE);
                wrong_name = NULL;
                check_position(&p);
                CHECK(!wrong_name);
            }
            cpu = before;
        }
    }
}

static void check_limits(void)
{
    static const struct { uint32_t nodes; int depth, jiffies; bool callback; int status; } CASES[] = {
        { 0, 0, 0, false, NO_LIMIT }, { 0, 0, 5, false, NO_LIMIT }, { 50, 0, 5, false, NO_LIMIT },
        { 50, 0, 0x100, false, NO_LIMIT },
        { 0, 1, 5, false, NO_LIMIT }, { 50, 0, 0, false, DONE }, { 0, 1, 0, false, DONE },
        { 0x01000000, 1, 0, false, DONE }, { 0x100, 1, 0, false, DONE }, { 50, 0, 0, true, DONE },
        { 0, 1, 0, true, DONE }, { 0, 0, 5, true, DONE }, { 0, 0, 0x100, true, DONE }, { 50, 0, 0x100, true, DONE },
        { 0, 2, 0xFFFF, true, DONE },
    };
    Position p;
    Answer a, b;

    for (size_t i = 0; i < sizeof CASES / sizeof *CASES; i++) {
        begin(&p, MIDDLE);
        during.call_cycles = CASES[i].callback ? 16 : 0;
        during.clock = 0xFFFE;                      /* the time goes over 65535 */
        CHECK(search_with(CASES[i].nodes, CASES[i].depth, CASES[i].jiffies, &a) == CASES[i].status);
        CHECK(!cpu.mem[image_start + STOPPED]);
        if (CASES[i].status) continue;
        CHECK(is_legal(&p, a.result.best) && a.result.nodes);
        if (CASES[i].nodes) CHECK(a.result.nodes <= CASES[i].nodes);
        if (CASES[i].depth) CHECK(a.result.depth == CASES[i].depth);
        if (CASES[i].jiffies && !CASES[i].nodes && !CASES[i].depth) {
            CHECK(a.cycles > (CASES[i].jiffies - 1) * (uint64_t)JIFFY);
            CHECK(a.cycles < (CASES[i].jiffies + 1) * (uint64_t)JIFFY + 50000);
        }
    }
    during.clock = 0;

    /* A callback in the zero page is none. */
    during.call_cycles = 0;
    put(image_start + JIFFIES, 0, 2);
    put(image_start + NODES, 0, 4);
    put(image_start + DEPTH, 0, 1);
    put(image_start + CALLBACK, 0x00FF, 2);
    must(SEARCH, NO_LIMIT);

    /* Over 32 is 32: two kings, whose lines are short. */
    begin(&p, "7k/8/8/8/8/p1p5/P1P5/K7 w - - 98 80");
    CHECK(!search_with(0, 32, 0, &a));
    CHECK(a.result.depth == 32);
    for (int depth = 33; depth < 256; depth += 111) {
        begin(&p, "7k/8/8/8/8/p1p5/P1P5/K7 w - - 98 80");
        CHECK(!search_with(0, depth, 0, &b) && same(&a.result, &b.result));
    }
}

static void check_no_move(void)
{
    static const struct { const char *fen; int score; } CASES[] = {
        { "7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", 0 }, { "7k/6Q1/6K1/8/8/8/8/8 b - - 0 1", -30000 },
        { "8/8/8/8/8/6k1/5q2/7K w - - 0 1", 0 }, { "8/8/8/8/8/6k1/6q1/7K w - - 0 1", -30000 } };

    for (int i = 0; i < 4; i++)
        for (int how = 0; how < 3; how++) {         /* also with a stop, which must not wait for a move */
            Position p;
            Answer a;
            begin(&p, CASES[i].fen);
            memset(&cpu.mem[image_start + BEST], 0x77, DEPTH_DONE + 1 - BEST);
            during.call_cycles = how ? 16 : 0;
            during.cancel = how == 2;
            CHECK(!search_with(how ? 0 : 100, 0, how ? 2 : 0, &a));
            CHECK(!a.result.best && a.result.score == CASES[i].score && !a.result.nodes && !a.result.depth);
        }
    during.call_cycles = during.cancel = 0;
}

/* The host may have any flags, and D set. */
static void check_flags(void)
{
    static const uint8_t FLAGS[] = { 0x00, FLAG_D, FLAG_I, FLAG_D | FLAG_I, 0xCF, FLAG_Z, FLAG_N | FLAG_C, FLAG_V };
    uint8_t kept = host_flags;
    Answer first, a;

    for (int i = 0; i < 8; i++) {
        Position p;
        host_flags = FLAGS[i];
        begin(&p, MIDDLE);
        CHECK(make_in_core(0x3414) == ILLEGAL_MOVE);
        play_move(&p, find_legal_move(&p, "e1g1"));
        must(STATE, NOT_YET);
        CHECK(!search_with(60, 0, 0, &a));
        if (!i) first = a;
        CHECK(same(&a.result, &first.result));
        must(INIT, DONE);
        CHECK(set_text("x") == BAD_POSITION);
        must(SEARCH, NO_POSITION);
    }
    host_flags = kept;
}

/* A stop that comes when no search runs ends the next one, also in a new game; but the host can drop it. Of
 * the calls only search and those refused for want of a position clear it. */
static void check_late_stop(const Position *p, const Result *plain)
{
    Answer a;

    must_stop();
    must(INIT, DONE);
    must(STATE, NOT_YET);
    CHECK(make_in_core(0) == ILLEGAL_MOVE);
    CHECK(!set_text(MIDDLE));
    CHECK(!search_with(12, 0, 0, &a) && is_legal(p, a.result.best) && a.result.nodes == 1);
    CHECK(!search_with(12, 0, 0, &a) && a.result.nodes == 12);

    CHECK(!set_text(MIDDLE));
    must_stop();
    cpu.mem[image_start + STATUS + 34] = 0;
    CHECK(!search_with(12, 0, 0, &a) && same(&a.result, plain));

    must_stop();
    int call_cycles = during.call_cycles;
    during.call_cycles = 0;
    CHECK(search_with(0, 0, 0, &a) == NO_LIMIT && !cpu.mem[image_start + STOPPED]);
    during.call_cycles = call_cycles;
    must_stop();
    CHECK(set_text("") == BAD_POSITION && cpu.mem[image_start + STOPPED]);
    must(MAKE_MOVE, NO_POSITION);
    CHECK(!cpu.mem[image_start + STOPPED]);
}

/* What api.s tells a host to save is all of a game. */
static void check_saving(void)
{
    static uint8_t kept[4096];
    uint8_t flags[2];
    Position p;
    Answer a;

    begin(&p, MIDDLE);
    play_move(&p, find_legal_move(&p, "e1g1"));
    CHECK(!search_with(60, 0, 0, &a));
    memcpy(kept, &cpu.mem[at.work], sizeof kept);
    memcpy(flags, &cpu.mem[image_start + STATUS + 34], 2);
    must(INIT, DONE);
    CHECK(!search_with(60, 0, 0, &a));
    CHECK(set_text("") == BAD_POSITION);
    memcpy(&cpu.mem[at.work], kept, sizeof kept);
    memcpy(&cpu.mem[image_start + STATUS + 34], flags, 2);
    if (TT_ENTRIES) memset(&cpu.mem[at.table_first], 0, 8 * TT_ENTRIES);
    wrong_name = NULL;
    check_position(&p);
    CHECK(!wrong_name);
    CHECK(!search_with(60, 0, 0, &a) && is_legal(&p, a.result.best) && a.result.nodes == 60);
}

/* Stop, from an interrupt before each instruction on the way into the search and out of it, and before some
 * of the others. Until there is a move, it is remembered; and none outlives the search it was for. */
static void check_stops(int call_cycles)
{
    static cpu6502_t start;
    Position p;
    Answer plain, stopped, a;
    uint64_t in, last, cleared, all, tried = 0;
    uint32_t nodes = 0;

    during.call_cycles = call_cycles;
    begin(&p, MIDDLE);
    start = cpu;
    CHECK(!search_with(12, 0, 0, &plain));
    CHECK(plain.result.nodes == 12);
    all = steps;
    in = step_of[the.run];
    last = last_look;
    cleared = step_of[the.cleared];
    CHECK(in > 400 && last > in && cleared > last && all > cleared);

    cpu = start;
    must_stop();
    CHECK(!search_with(12, 0, 0, &stopped));
    CHECK(is_legal(&p, stopped.result.best) && stopped.result.nodes == 1 && !cpu.mem[image_start + STOPPED]);

    for (uint64_t step = 1; step <= all; step += step <= in || step > last ? 1 : 23, tried++) {
        cpu = start;
        during.step = step;
        CHECK(!search_with(12, 0, 0, &a));
        CHECK(is_legal(&p, a.result.best));
        /* In the middle it ends the search early: nothing is played after the next look. */
        CHECK(during.seen == (step <= last));
        CHECK(a.result.nodes >= nodes && (step > all / 2 || a.result.nodes < 12));
        nodes = a.result.nodes;
        if (step <= in) CHECK(same(&a.result, &stopped.result));
        if (step > last) CHECK(same(&a.result, &plain.result));
        CHECK(!cpu.mem[image_start + STOPPED] == (step < cleared));
        wrong_name = NULL;
        check_position(&p);
        CHECK(!wrong_name);
    }
    /* The last one came after the search: it is for the next. */
    CHECK(!search_with(12, 0, 0, &a) && a.result.nodes == 1);
    CHECK(!search_with(12, 0, 0, &a) && a.result.nodes == 12);

    check_late_stop(&p, &plain.result);

    /* The callback says so, at each of its calls. */
    for (uint32_t call = 1; call_cycles && call < 60; call++, tried++) {
        cpu = start;
        during.cancel = call;
        CHECK(!search_with(12, 0, 0, &a));
        CHECK(is_legal(&p, a.result.best) && a.result.nodes <= 12);
        if (call == 1) CHECK(same(&a.result, &stopped.result));
        CHECK(!cpu.mem[image_start + STOPPED]);
    }
    during.cancel = during.call_cycles = 0;
    printf("stops %llu\n", (unsigned long long)tried);
}

static void check_host(void)
{
    check_identity();
    check_no_position();
    CHECK(set_text("4k3/8/8/8/8/8/8/4K3 w - - 0") == BAD_POSITION);
    check_no_position();
    check_init();
    CHECK(set_text("4k3/8/8/8/8/8/8/4K3 w - - 0") == BAD_POSITION);     /* the old position is gone */
    check_no_position();
    check_calls_to_come();
    check_first_move();
    check_moves();
    check_limits();
    check_no_move();
    check_flags();
    check_saving();
    check_stops(0);
    check_stops(16);
    printf("stack %u\n", deepest);
}

int main(int argc, char **argv)
{
    const char *text = getenv("FILL"), *call_text = getenv("CALL");
    const char *mode = argc > 2 ? argv[2] : "";

    if (argc != 2 && !(argc == 3 && (!strcmp(mode, "--host") || !strcmp(mode, "--beside")))
        && !(argc == 5 && (!strcmp(mode, "--compare") || !strcmp(mode, "--fen")))) {
        fprintf(stderr, "usage: core_sim IMAGE [--beside | --host | --fen FILE COUNT | --compare FILE NODES[,NODES...]]\n");
        return 2;
    }
    fill = text ? strtol(text, NULL, 0) : 0xAA;
    read_symbols(argv[1]);
    find_layout();
    find_search();
    load_image(argv[1]);
    for (int i = 0; i < 2; i++) the.last[i] = cpu.mem[the.last_rank[i]];
    install_host();
    cpu.write_hook = write_byte;
    cpu.read_hook = read_byte;
    during.call_cycles = call_text ? read_integer(call_text, 0, 1000000) : 0;
    beside = !strcmp(mode, "--beside");
    if (argc == 2 || beside) run_core_protocol();
    else if (!strcmp(mode, "--host")) check_host();
    else if (!strcmp(mode, "--fen")) try_texts(argv[3], read_integer(argv[4], 0, 1000000));
    else compare(argv[3], argv[4]);
    return 0;
}
