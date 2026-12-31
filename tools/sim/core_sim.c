/* The finished 6502 core behind its jump table, alone or beside the model.
 *
 *   core_sim IMAGE                          the model's line protocol (see model/main.c), played
 *                                           by the core; the only option is hz
 *       go nodes N [depth D] [jiffies J] [cycles C] [calls K]
 *                                           N may be 0, no limit, if one of the others is given. An
 *                                           interrupt calls stop after C cycles; the callback ends the
 *                                           search when it is called for the Kth time
 *       go cycles C [nodes N] [depth D]     a move of a match: see below
 *       go uneven U [nodes N] [depth D]     the same with uneven time: see says_stop
 *   core_sim IMAGE --beside                 the same, and the model has to agree with every search: see check_beside
 *   core_sim IMAGE --compare FILE NODES[,NODES...]
 *                                           searches each position of FILE with both; the lines
 *                                           take the limits in turn
 *   core_sim IMAGE --fen FILE COUNT         each line of FILE as a FEN, and COUNT texts made from each by
 *                                           chance: taken or refused as by the model, and the same position
 *   core_sim IMAGE --host                   what the interface promises, but for the play
 *   core_sim IMAGE --games FILE             games with what legal and state must say, and every move taken back:
 *                                           see play_games
 *   core_sim IMAGE --reports FILE NODES[,NODES...]
 *                                           what a search says after each iteration, and what a host with uneven
 *                                           time makes of it, are the model's: see check_reports, check_uneven
 *   core_sim IMAGE --book N                 an image with BOOK=1: every entry of the book, every Nth position a
 *                                           move behind it, and entries that are of no use: see check_book
 *   core_sim IMAGE --ui                     the commands and events of game.s, for a user interface that writes lines:
 *                                           see ui_when, and tests/test_game.py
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
 * An interrupt comes every JIFFY cycles of a PAL C64. After "option hz N" the processor makes N cycles a second, and the
 * interrupts still come by the clock on the wall; what one takes stays the same in cycles.
 * With the word uneven first, U is what a move takes as a rule, and twice that is all that it may take. The host
 * decides at each of the interrupts, which then take RULE cycles more.
 *
 * Thinking on the other's time, while the other is to move: "guess" answers with the reply that the table expects, or
 * 0000. "ponder MOVE cycles C" plays that, searches for C cycles and takes it back, which leaves the table and the
 * history of the search, and the moves of the game that were not counted yet are in C. The program for it is not in
 * the core: GUESS and UNPLAY are what it may take. If the guess came true, "ahead A" at the end of the line of go says
 * that the search began A cycles before the other's move came: they are neither in its cycles nor in its limit, and
 * the host does not stop it sooner.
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
 * With TICK=N an interrupt comes every N cycles of the core. It uses the registers, D, the stack and a byte of its
 * own; its cycles are not counted. So everything has to come out as without it, the cycles too. How many there
 * were, and in how many cycles, goes to stderr.
 *
 * The environment variable FLAGS=N is what the host has in FLAGS; without it 0, no book. --compare with the book
 * stops at a position that is in it, for there the model searches.
 *
 * A search that is told to end may go on until it knows a legal move, however long that takes; it is an error if
 * it plays another move after the next look at the stop flag, or returns more than 100,000 cycles after both.
 * An answer of the protocol has at its end the cycles from the order to the return, or 0.
 *
 * Every call is made with junk in the registers and the zero page, and must leave zero page, flags and stack as
 * they were, and I during it too. It may take 48 bytes of stack. Before each search all of working memory but the
 * game, and every operand that any search has patched, are set to one value: 0xAA, or that of the environment
 * variable FILL. Left alone are the two operands that gen_captures puts back before it returns (see moves.s); they are
 * compared with the image instead. A write outside the core's own memory or to what the host sets in the
 * parameter block is an error, and so is a read of what may be ROM or I/O, $A000 to $BFFF and from $D000 on, unless
 * the core itself lies there (ROMS=0), or behind the end of a text. Two instructions are excused from the first: see excused. */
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
       STATE = 0x12, SEARCH = 0x15, STOP = 0x18, NAME = 0x20, STATUS = 0x40, FLAGS_AT = 0x41, IN = 0x42, MOVE = 0x44,
       JIFFIES = 0x46, NODES = 0x48, DEPTH = 0x4C, CALLBACK = 0x4D, LOG = 0x4F, LOG_MAX = 0x51, BEST = 0x53,
       SCORE = 0x55, NODES_DONE = 0x57, DEPTH_DONE = 0x5B, GAME_STATE = 0x5C, COUNT = 0x5D, LIST = 0x5E,
       LOG_COUNT = 0x60, STOPPED = 0x62, VALID = 0x63, TROUBLE = 0x64, HOOK = 0x65, SIDE = 0x67, PARAMETERS_END = 0x80 };
/* The commands of game.s, and the events that this host has to tell from others. */
enum { GAME = 0x5800, UI_PLAY = GAME + 9, UI_BACK = GAME + 12, UI_GO = GAME + 15, UI_PONDER = GAME + 48, TICK_EVENT = 0, THINKING_EVENT = 2,
       BESTMOVE_EVENT = 6, HINT_EVENT = 8, MOVED_EVENT = 10, NO_TICK_FLAG = 2, BUSY = 8 };
enum { DONE, BAD_POSITION, ILLEGAL_MOVE, NO_TAKE_BACK, NO_POSITION, NO_LIMIT };
enum { IN_PLAY, CHECKED, CHECKMATE, STALEMATE, REPEATED, FIFTY_MOVES, INSUFFICIENT };

/* What the host has in memory besides: an interrupt handler, the callback, which is played here in C, the
 * text of a position, whose 0 is the last byte before TEXT_END, or its 70 bytes, that end there too, and the log
 * of the moves, which begins anywhere: at the first $xx33 where the core leaves room
 * and reads nothing: the BIT over lda #STAGE_KNOWN_QUIETS in search.s reads one byte wherever that is. */
#define HANDLER   0x0320
#define HOST_CALL 0x0340
#define HOST_HOOK 0x0344              /* what HOOK has, and where a command that the hook calls returns to */
#define HOOK_BACK 0x0348
#define TICKER    0x0350
#define TICKS     0x0370
#define TEXT_END  0x0800
#define LOG_ROOM  600               /* moves */
#define LOG_SPAN  (2 * LOG_ROOM + 256)      /* and what must not be read behind them */
#define BOARD     70

#define JIFFY   16421               /* cycles, at */
#define PAL_HZ  985248
#define IRQ     219                 /* what the KERNAL's interrupt takes, entry and RTI included: measured with
                                     * Colossus */
#define RULE    150                 /* and what says_stop would take in it, generously */
#define GUESS   57000               /* the look into the table, and legal */
#define UNPLAY  34000               /* as make */
#define RESERVE 100000              /* cycles from the order to end to the end of the time of a move */

static struct {
    uint16_t make, run, end, open_moves, exchange, cleared, start_position, board;
    uint16_t killer_from, killer_to, best_from, nodes, look;
    uint16_t last_rank[2];
    uint8_t last[2];
    uint16_t game, game_end, game_memory, game_memory_end;
} the;

typedef struct {
    Result result;
    uint64_t cycles, before_first, after_order;     /* order: to end the search; 0 = none */
} Answer;

static int image_start, image_end, load_end, parameters;    /* image_end: where the code ends */
static uint8_t patched[65536];
static unsigned deepest;            /* bytes of stack, the host's return address included */
static uint64_t longest;            /* cycles without a look at the stop flag, from the JSR to the RTS; with a
                                     * callback, without a call */
static uint64_t looked;
static uint64_t all_nodes, all_cycles;
static uint8_t highest;             /* ply of a node */
static uint64_t longest_replay;     /* the same in take_back, with a callback */
/* The calls that never ask the callback, by entry / 3: the most cycles of one, and a bound a little over the most
 * that was ever measured, which api.s gives. With Classic the first two may take PAWN_CACHE more, to clear that,
 * and with a table of 12 KB LARGE_TABLE. */
enum { PAWN_CACHE = 2000, LARGE_TABLE = BANKED ? 5200 : 0 };
static uint64_t longest_call[8];
static const struct { const char *name; uint64_t bound; } CALLS_WITHOUT[8] = {
    { "init", 31000 }, { "set_fen", 91000 }, { "set_board", 28000 }, { "make", 34000 }, { NULL, 0 },
    { "legal", 57000 }, { "state", 57000 } };
static uint16_t log_at = 0x0A33;
static uint16_t log_start, log_end, log_written;    /* what the host's log is, and how far it is filled */
static int entry_now;               /* of the call under way */
static uint8_t host_zp[256], host_flags = (BANKED ? 0 : FLAG_I) | FLAG_C | FLAG_V;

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
    bool uneven;                    /* says_stop is asked at each of them */
    uint64_t ahead;                 /* cycles before the time of the move begins */
} match;
static uint64_t hz = PAL_HZ;        /* of the processor; the timer of the interrupts keeps its own */
static uint64_t patience;           /* cycles over 20,000 million that a call may take */

/* The cycle at which the nth jiffy begins, and how many have begun and ended by a cycle: from the start each time, so
 * that no fraction adds up. */
static uint64_t jiffy_at(uint64_t n) { return n * JIFFY * hz / PAL_HZ; }
static uint64_t jiffies_in(uint64_t cycles) { return (unsigned __int128)cycles * PAL_HZ / (JIFFY * hz); }

static bool beside;                 /* the model searches too: so many times, */
static int searches_beside, searches_ended, latest_step;    /* up to its limit or an end, or left at a step */
static uint64_t steps;              /* instructions of the last call */
static uint16_t at_pc;              /* the instruction under way */
static uint64_t last_look;          /* the one that last read the stop flag */
static uint64_t step_of[65536];     /* the last time each was reached */

/* Interrupts that nobody should notice. */
static struct { uint64_t every, next, count, cycles; bool on; } tick;     /* cycles: of all calls */

/* By address: what search.s calls. */
static struct { uint64_t calls, cycles, most; } called[65536];

/* The four answers of a search as they were when DEPTH_DONE was last written, but for a 0. */
static uint8_t written[DEPTH_DONE + 1 - BEST];

static bool put_back(uint16_t address) { return address == the.last_rank[0] || address == the.last_rank[1]; }

static bool is_answer(int place)
{
    if (at_pc >= the.game && at_pc < the.game_end)
        return place != HOOK && place != HOOK + 1 && (place >= SIDE || (place >= MOVE && place < JIFFIES)
               || (place >= CALLBACK && place < LOG) || place == STATUS || (place >= BEST && place <= TROUBLE));
    return place == STATUS || (place >= BEST && place <= TROUBLE);
}

static void write_byte(cpu6502_t *c, uint16_t address, uint8_t value)
{
    if (closed(address)) fail("a write to %04x from %s: %s", address, place(c->pc), closed(address));
    if (BANKED && address == 1) {
        if ((value != ROMS_OUT && value != ROMS_IN) || !(c->status & FLAG_I)) fail("%02x in $01 from %s", value, place(c->pc));
    }
    else if (address >= at.zp && address < at.zp_end) {
        if ((address == the.best_from || address == the.best_from + 1) && value && !during.known
            && at_pc >= the.run && at_pc < the.end) during.known = c->cycles;
    }
    else if (address >= at.work && address < at.work_end) ;
    else if (is_table(address)) ;
    else if (address >= parameters && address < image_start + PARAMETERS_END) {
        if (!is_answer(address - image_start)) fail("a write to %04x from %s", address, place(c->pc));
    }
    else if (address >= image_start && address < image_end) patched[address] = !put_back(address);
    else if (address >= the.game_memory && address < the.game_memory_end) ;
#ifndef EVAL_CLASSIC
    else if (address >= at.ROW_LOW && address < at.ROW_LOW + 128) patched[address] = true;
#endif
    else if ((entry_now == MAKE_MOVE || entry_now == UI_PLAY || entry_now == UI_GO
              || (entry_now == UI_PONDER && cpu.mem[the.game_memory + 4]))      /* hit: only when the move has come */
             && address >= log_start && address < log_end) ;
    else if (tick.on && address == TICKS) ;
    else fail("a write to %04x from %s", address, place(c->pc));       /* pushes do not come here */
    c->mem[address] = value;
    if (address == image_start + DEPTH_DONE && value) memcpy(written, &c->mem[image_start + BEST], sizeof written);
}

/* Is the instruction under way one of the two that may read $A000 to $BFFF? Both are a BIT before open_moves in
 * search.s that only skips the next instruction, and nothing there minds being read. The one over ldy #STAGE_HASH
 * reads $B7A0 in every layout: $A0 is LDY, $B7 the distance from stage_from back to stage_hash, -73. If the code
 * between them gets 25 bytes shorter, that is $D0A0: from $D000 on nothing is excused, so it is noticed. The one over sta value+1 reads there if the zero page
 * is at $79 to $98. */
static bool excused(void) { return at_pc == the.open_moves - 4 || at_pc == the.open_moves - 1; }

/* Of the image, the working memory or the table. */
static bool is_core(uint16_t address)
{
    return (address >= image_start && address < load_end) || (address >= at.work && address < at.work_end)
           || is_table(address);
}

/* Not even a BIT that only skips the next instruction may touch the I/O or the KERNAL ROM. */
static uint8_t read_byte(cpu6502_t *c, uint16_t address)
{
    if (closed(address)) fail("a read of %04x from %s: %s", address, place(c->pc), closed(address));
    if ((address >= 0xD000 && !is_core(address)) || (address >= TEXT_END && address < TEXT_END + 256))
        fail("a read of %04x from %s", address, place(c->pc));
    if (address >> 13 == 5 && !is_core(address) && !excused()) fail("a read of %04x from %s", address, place(c->pc));
    if (address >= log_at && address < log_at + LOG_SPAN
        && ((entry_now != TAKE_BACK && entry_now != UI_BACK) || address >= log_written))
        fail("a read of %d bytes into the log from %s", address - log_at, place(c->pc));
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
    load_end = symbol("load_end");
    parameters = image_start + STATUS;
    the.last_rank[0] = symbol("last_rank_w") + 1;
    the.last_rank[1] = symbol("last_rank_b") + 1;
    the.make = symbol("make");
    the.run = symbol("search_run");
    the.end = symbol("search_end");
    the.open_moves = symbol("open_moves");
    the.exchange = symbol("zp_exchange");
    the.cleared = symbol("stop_cleared");
    the.start_position = symbol("start_position"); the.board = symbol("board");
    the.killer_from = symbol("killer_from");
    the.killer_to = symbol("killer_to");
    the.best_from = symbol("best_from");
    the.nodes = symbol("nodes");
    the.look = symbol("look");
    the.game = symbol("game");
    the.game_end = the.game_memory = symbol("game_memory");
    the.game_memory_end = symbol("game_memory_end");
}

static bool overlap(int start, int end) { return log_at < end && log_at + LOG_SPAN > start; }

/* After load_image, which fills all of memory first. */
static void install_host(void)
{
    static const uint8_t PRESS[] = { 0x48, 0xF8, 0x20, 0, 0, 0x68, 0x40 };  /* PHA SED JSR stop PLA RTI */
    /* PHA TXA PHA TYA PHA SED INC TICKS LDA #$5A TAX TAY PLA TAY PLA TAX PLA RTI */
    static const uint8_t COUNT_UP[] = { 0x48, 0x8A, 0x48, 0x98, 0x48, 0xF8, 0xEE, TICKS & 0xFF, TICKS >> 8, 0xA9, 0x5A,
                                        0xAA, 0xA8, 0x68, 0xA8, 0x68, 0xAA, 0x68, 0x40 };

    for (int i = 0; i < 256; i++) host_zp[i] = 7 * i + 3;
    if (BANKED) host_zp[1] = ROMS_IN;
    memcpy(cpu.mem, host_zp, sizeof host_zp);
    memcpy(&cpu.mem[HANDLER], PRESS, sizeof PRESS);
    cpu.mem[HANDLER + 3] = image_start + STOP;
    cpu.mem[HANDLER + 4] = (image_start + STOP) >> 8;
    memcpy(&cpu.mem[TICKER], COUNT_UP, sizeof COUNT_UP);
    uint16_t skipped = symbol("STAGE_KNOWN_QUIETS") << 8 | 0xA9;
    while (overlap(skipped, skipped + 1) || overlap(image_start, load_end) || overlap(at.work, at.work_end)
           || overlap(at.table_first, at.table_first + TABLE_SPAN)) log_at += 0x100;
    if (log_at + LOG_SPAN > 0xA000) fail("no room for the host's log");
}

static void push(uint8_t value) { cpu.mem[0x100 + cpu.sp--] = value; }
static uint8_t pull(void) { return cpu.mem[0x100 + ++cpu.sp]; }

static void interrupt(uint16_t handler)
{
    push(cpu.pc >> 8);
    push(cpu.pc & 0xFF);
    push(cpu.status & ~0x10);
    cpu.pc = handler;
    cpu.status |= FLAG_I;
}

/* All of an interrupt that has nothing to do with the core. */
static void run_tick(void)
{
    uint64_t cycles = cpu.cycles;
    uint8_t sp = cpu.sp, ticks = cpu.mem[TICKS] + 1;

    tick.next += tick.every;
    tick.count++;
    tick.on = true;
    interrupt(TICKER);
    while (cpu.sp != sp) {
        at_pc = cpu.pc;
        nmos6502_step(&cpu);
    }
    tick.on = false;
    if (cpu.mem[TICKS] != ticks) fail("the interrupt does not do its work");
    cpu.cycles = cycles;
}

/* The host's callback. */
static void host_call(void)
{
    uint16_t now = during.clock + jiffies_in(cpu.cycles);
    bool timed = cpu.mem[image_start + JIFFIES] || cpu.mem[image_start + JIFFIES + 1];

    uint64_t *most = entry_now == SEARCH ? &longest : &longest_replay;

    if (entry_now == SEARCH && !during.calls && (cpu.mem[image_start + DEPTH_DONE] || cpu.mem[image_start + TROUBLE]))
        fail("the callback finds a depth or trouble when the search begins");
    if (cpu.cycles - looked > *most) *most = cpu.cycles - looked;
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

/* ---- uneven time ---- */

/* The host's side of it, to be copied by a real one: it needs the parameter block and a clock, no more. The rule is
 * that of is_enough and deepen in the model's search.c, with time for nodes. Before the call of search the host sets
 * usual and calls begin_uneven; while the search runs its interrupt asks says_stop, at any moment but often enough
 * to meet nearly every iteration, and calls stop when that says so.
 *
 * The time that it is given is not only what has passed since the host began to count: the time from the call of
 * stop to the end of the search comes on top, 100,000 cycles at most (RESERVE), and that to the next time it is
 * asked (JIFFY). Without these two a move can take more than twice the usual time.
 *
 * An iteration has ended when DEPTH_DONE is another than before and not 0. While it is 0 there is none yet, or the
 * core is writing the other answers. TROUBLE is 0 again before the depth is written, so that it never counts for
 * the iteration after. */
#define SCORE_FELL 30

static struct {
    uint64_t usual, limit;          /* in the clock's unit */
    uint16_t best;                  /* of the iteration before, like score and depth */
    int16_t score;
    uint8_t depth, same;            /* same: iterations in which the best move stayed */
} uneven;

static uint32_t get(uint16_t address, int bytes)
{
    uint32_t value = 0;

    while (bytes--) value = value << 8 | cpu.mem[address + bytes];
    return value;
}

/* The depth of the last search is there until the next begins, some 2,100 cycles after the call. */
static void begin_uneven(uint64_t usual)
{
    memset(&uneven, 0, sizeof uneven);
    uneven.usual = uneven.limit = usual;
    cpu.mem[image_start + DEPTH_DONE] = 0;
}

static bool says_stop(uint64_t time)
{
    uint8_t depth = cpu.mem[image_start + DEPTH_DONE];

    if (depth && depth != uneven.depth) {
        uint16_t best = get(image_start + BEST, 2);
        int16_t score = get(image_start + SCORE, 2);

        uneven.same = best == uneven.best ? uneven.same + 1 : 0;
        uneven.limit = uneven.usual;
        if (depth > 2 && (!uneven.same || score < uneven.score - SCORE_FELL)) uneven.limit = 2 * uneven.usual;
        else if (uneven.same >= 2 && time >= uneven.usual / 2) return true;
        uneven.best = best;
        uneven.score = score;
        uneven.depth = depth;
    }
    if (cpu.mem[image_start + TROUBLE]) uneven.limit = 2 * uneven.usual;
    return time >= uneven.limit;
}

/* ---- what a test sees of the reports ---- */

/* An iteration that ended, or, with depth 0, a fail low at the root, of which only nodes counts. */
typedef struct { Result list[4 * MAX_PLY]; int count; uint8_t depth; bool trouble; } Trace;

static struct {
    bool on, nodes_known;           /* on: look between any two instructions of a search */
    Trace trace;
    uint32_t nodes;                 /* searched so far */
    bool rule;                      /* ask says_stop, nodes being the time: */
    bool only_at_look;              /*   only before a step of a node */
    bool stopped, at_report;        /*   it has said so; just when an iteration ended */
} watch;

/* Hosts that look every so many cycles, each by the clock of its own interrupt: for each interval so many, spread
 * evenly over it, that one of them looks every 100 cycles. A report takes longer, so whatever is written there, one
 * of each kind looks into it, and has not seen the iteration before if that was shorter than the interval. */
static struct {
    uint32_t every, hosts;
    uint64_t looks;                 /* of all, in this search */
    uint8_t seen[1000];             /* the depth that each saw last */
    uint64_t changed;               /* in how many looks it was another, over all searches */
} lookers[] = { { .every = 1009 }, { .every = 16421 }, { .every = 100003 } };
enum { LOOKERS = sizeof lookers / sizeof *lookers };

static void begin_looking(void)
{
    for (int i = 0; i < LOOKERS; i++) {
        lookers[i].hosts = lookers[i].every / 101;
        lookers[i].looks = 0;
        memset(lookers[i].seen, 0, sizeof lookers[i].seen);
    }
}

/* What a host reads when it finds another depth has to be what was there when that was written. */
static void let_them_look(void)
{
    const uint8_t *answers = &cpu.mem[image_start + BEST];
    uint8_t depth = cpu.mem[image_start + DEPTH_DONE];

    for (int i = 0; i < LOOKERS; i++)
        while (lookers[i].looks * lookers[i].every / lookers[i].hosts <= cpu.cycles) {
            uint8_t *seen = &lookers[i].seen[lookers[i].looks++ % lookers[i].hosts];
            if (!depth || depth == *seen) continue;
            *seen = depth;
            lookers[i].changed++;
            if (memcmp(answers, written, sizeof written))
                fail("a host that looks every %u cycles finds depth %d with answers of another iteration",
                     lookers[i].every, depth);
        }
}

static void trace_event(Trace *t, Result r)
{
    if (t->count == sizeof t->list / sizeof *t->list) fail("too many iterations");
    t->list[t->count++] = r;
    t->trouble = !r.depth;
    if (r.depth) t->depth = r.depth;
}

static void look_on(uint16_t pc)
{
    uint8_t depth = cpu.mem[image_start + DEPTH_DONE], trouble = cpu.mem[image_start + TROUBLE];
    uint32_t nodes = get(the.nodes, 4) + get(image_start + NODES, 4) + 1;

    if (pc == the.look) watch.nodes_known = true;
    if (!watch.nodes_known) return;
    let_them_look();
    if (nodes == watch.nodes + 1) watch.nodes++;        /* else INC has not come to the high bytes yet */
    if (depth && depth != watch.trace.depth) {
        if (trouble) fail("an iteration has ended, and TROUBLE is set");
        trace_event(&watch.trace, (Result){ get(image_start + BEST, 2), get(image_start + SCORE, 2),
                                            get(image_start + NODES_DONE, 4), depth });
    }
    else if (trouble && !watch.trace.trouble) trace_event(&watch.trace, (Result){ .nodes = watch.nodes });
    if (pc == the.look && !trouble != !watch.trace.trouble) fail("TROUBLE is cleared in an iteration");
    if (!watch.rule || watch.stopped || (watch.only_at_look && pc != the.look)) return;
    uint8_t before = uneven.depth;
    if (!says_stop(watch.nodes)) return;
    watch.stopped = true;
    watch.at_report = depth && depth != before;
    during.cycle = 1;               /* the interrupt that calls stop, at once */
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
    entry_now = entry;
    log_start = cpu.mem[image_start + LOG] | cpu.mem[image_start + LOG + 1] << 8;
    log_end = log_start + 2 * (cpu.mem[image_start + LOG_MAX] | cpu.mem[image_start + LOG_MAX + 1] << 8);
    log_written = log_start + 2 * (cpu.mem[image_start + LOG_COUNT] | cpu.mem[image_start + LOG_COUNT + 1] << 8);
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
            match.next = jiffy_at(++match.interrupts);
            if (!match.uneven) continue;
            cpu.cycles += RULE;
            /* With what comes after it: see says_stop. */
            uint64_t time = match.making + cpu.cycles + RESERVE + jiffy_at(1);
            if (!says_stop(time > match.ahead ? time - match.ahead : 0) || time <= match.ahead) continue;
            match.uneven = false;       /* it need not ask again */
            during.cycle = 1;           /* stop is called at once */
        }
        if (pc == the.run && get(image_start + DEPTH_DONE, 1)) fail("a search begins with a depth");
        if (watch.on && before == 0xFF) look_on(pc);
        if (tick.every && before == 0xFF && cpu.cycles >= tick.next) run_tick();
        if (before == 0xFF) step_of[pc] = ++steps;
        if (before == 0xFF && ((during.cycle && cpu.cycles >= during.cycle) || during.step == steps)) {
            before = cpu.sp;
            during.told = cpu.cycles;
            interrupt(HANDLER);
            cpu.cycles += 7;
            during.cycle = during.step = 0;
        }
        at_pc = cpu.pc;
        nmos6502_step(&cpu);
        if (cpu.sp == before) before = 0xFF;
        if (before == 0xFF && cpu.sp < lowest) lowest = cpu.sp;
        if (before == 0xFF && !BANKED && (cpu.status ^ host_flags) & FLAG_I) fail("I changes at %s", place(at_pc));
        if (cpu.cycles > 20000000000u + patience) fail("the core does not come back: %s", place(cpu.pc));
    }
    if (entry == SEARCH && cpu.cycles - looked > longest) longest = cpu.cycles - looked;
    if (entry == TAKE_BACK && during.call_cycles && cpu.cycles - looked > longest_replay) longest_replay = cpu.cycles - looked;
    if (entry < SEARCH && CALLS_WITHOUT[entry / 3].name) {
        int i = entry / 3;
        if (cpu.cycles > longest_call[i]) longest_call[i] = cpu.cycles;
        uint64_t bound = CALLS_WITHOUT[i].bound + (i < 2 ? PAWN_CACHE * IS_CLASSIC + LARGE_TABLE : 0);
        if (cpu.cycles > bound)
            fail("%s takes %llu cycles, over %llu", CALLS_WITHOUT[i].name,
                 (unsigned long long)cpu.cycles, (unsigned long long)bound);
    }
    tick.cycles += cpu.cycles;
    tick.next = tick.next > cpu.cycles ? tick.next - cpu.cycles : 0;     /* it goes on in the next call */
    if (0xFFu - lowest > deepest) deepest = 0xFF - lowest;
    if (deepest > 48) fail("entry %02x takes %u bytes of stack", entry, deepest);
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

static void must_stop(void)
{
    Answer ignored;
    uint8_t status = cpu.mem[image_start + STATUS];
    uint8_t kept = host_flags;

    host_flags = (kept & (FLAG_I | FLAG_D | FLAG_V)) | FLAG_N;      /* what stop makes of them */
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

#define CHECK(condition) do { if (!(condition)) fail("line %d: %s", __LINE__, #condition); } while (0)

/* Between calls: the core has this position. */
static void must_be(const Position *p, const char *when)
{
    char fen[96];

    wrong_name = NULL;
    check_position(p);
    if (!wrong_name) return;
    pos_to_fen(p, fen);
    fail("%s, %s: %s+%d is %04x, not %04x", when, fen, wrong_name, wrong_index, wrong_value, right_value);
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

/* The 70 bytes of a position as set_board reads them. */
static void to_board(const Position *p, uint8_t *bytes)
{
    for (int i = 0; i < 64; i++) bytes[i] = p->board[(7 - i / 8) << 4 | (i & 7)];
    bytes[64] = p->side << 3;
    bytes[65] = p->castle;
    bytes[66] = p->ep;
    bytes[67] = p->halfmove;
    bytes[68] = p->fullmove;
    bytes[69] = p->fullmove >> 8;
}

static int set_board(const uint8_t *bytes)
{
    Answer ignored;

    memcpy(&cpu.mem[TEXT_END - BOARD], bytes, BOARD);
    put(image_start + IN, TEXT_END - BOARD, 2);
    return call(SET_BOARD, &ignored);
}

static void set_log(uint16_t address, int moves)
{
    put(image_start + LOG, address, 2);
    put(image_start + LOG_MAX, moves, 2);
}

static int log_count(void) { return get(image_start + LOG_COUNT, 2); }

/* It asks the callback, if there is one, once for each move of the log, and does not mind the answer. */
static int take_back(Answer *answer)
{
    int status, count = log_count();
    uint8_t stopped = cpu.mem[image_start + STOPPED];

    put(image_start + CALLBACK, during.call_cycles ? HOST_CALL : 0, 2);
    status = call(TAKE_BACK, answer);
    if (cpu.mem[image_start + STOPPED] != stopped) fail("take_back changes the stop flag");
    if (log_count() != count - (status == DONE)) fail("take_back leaves %d moves of %d", log_count(), count);
    if (during.calls != (status == DONE && during.call_cycles ? (unsigned)count : 0))
        fail("take_back calls the callback %u times for %d moves", during.calls, count);
    return status;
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

/* Junk everywhere but in the game p and where it began, in history and what the table needs, and in the parameter
 * block. */
static void spoil(const Position *p)
{
    uint8_t kept[768], start[BOARD], other = cpu.mem[at.other_search];

    memcpy(kept, &cpu.mem[at.history], sizeof kept);
    memcpy(start, &cpu.mem[the.start_position], sizeof start);
    memset(&cpu.mem[at.work], fill, at.work_end - at.work);
    for (int i = 0; i < 65536; i++) if (patched[i]) cpu.mem[i] = fill;
    memcpy(&cpu.mem[at.history], kept, sizeof kept);
    memcpy(&cpu.mem[the.start_position], start, sizeof start);
    cpu.mem[at.other_search] = other;
    exchange();
    load_state(p);
    cpu.mem[at.checker] = in_check(p) ? NONE : p->list_sq[p->side][0];     /* a call finds out anew: this is wrong */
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
    if (cpu.mem[image_start + TROUBLE]) fail("TROUBLE is set and no search runs");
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
    bool in_two = !strncmp(args, "uneven ", 7), whole = in_two || !strncmp(args, "cycles ", 7);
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
        else if (!strcmp(word, in_two ? "uneven" : "cycles")) during.cycle = read_integer(text, 1, INT64_MAX / 2);
        else if (!strcmp(word, "ahead") && whole) match.ahead = read_integer(text, 1, INT64_MAX / 4);
        else if (!strcmp(word, "calls")) during.cancel = read_integer(text, 1, UINT32_MAX);
        else fail("usage: go nodes N [depth D] [jiffies J] [cycles C] [calls K], or go cycles|uneven C [nodes N] [depth D]");
    }
    if (whole) {
        if (jiffies || during.cancel) fail("a match has no callback");
        if (in_two) begin_uneven(during.cycle);
        match.uneven = in_two;
        limit = during.cycle * (in_two ? 2 : 1) + match.ahead;
        during.cycle = in_two ? 0 : limit > RESERVE + match.making ? limit - RESERVE - match.making : 1;
        match.on = true;
        patience = limit;
        match.next = match.interrupts = 0;
    }
    if (!nodes && !depth && !jiffies && !whole && !during.cycle && !during.cancel) fail("go needs a limit");
    if ((jiffies || during.cancel) && !call_cycles) during.call_cycles = 16;
    if (!nodes && !during.call_cycles && !depth) depth = MAX_PLY;   /* the core knows nothing of the interrupt */
    search_core(p, nodes, depth, jiffies, &answer);
    during.call_cycles = call_cycles;
    during.cancel = 0;
    match.on = match.uneven = false;
    patience = 0;
    cycles = answer.cycles + (whole ? match.making : 0);
    if (whole && cycles > limit)
        fail("a move of %llu cycles is over the limit of %llu", (unsigned long long)cycles, (unsigned long long)limit);
    cycles = cycles > match.ahead ? cycles - match.ahead : 0;
    match.ahead = 0;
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

static void core_guess(Position *p)
{
    char text[6] = "0000";
#if TT_ENTRIES
    for (int i = first_place(p->hash), n = 0; n < PLACES; i++, n++) {
        uint8_t e[8];
        for (int page = 0; page < 8; page++) e[page] = cpu.mem[table_place(i, page)];
        Move m = e[4] | e[5] << 8;
        if (!e[BOUND_DEPTH_AT] || !m || e[2] != (uint8_t)(p->hash >> 8) || e[0] != (uint8_t)(p->hash >> 16)
            || e[1] != p->hash >> 24) continue;
        move_text(p, m, text);
        if (find_legal_move(p, text) == m) break;
        strcpy(text, "0000");
    }
#endif
    match.making += GUESS;
    printf("move %s\n", text);
    if (fflush(stdout)) fail("cannot write the answer");
}

static void core_ponder(const Position *p, char *args)
{
    static uint8_t mem[65536];
    Position there = *p;
    char *go = strchr(args, ' ');

    if (!go || strncmp(go, " cycles ", 8)) fail("usage: ponder MOVE cycles C");
    *go++ = '\0';
    Move m = find_legal_move(&there, args);
    if (!m) fail("illegal move: %s", args);
    memcpy(mem, cpu.mem, sizeof mem);
    play_move(&there, m);
    core_go(&there, go);
    memcpy(&mem[at.history], &cpu.mem[at.history], 768);
    mem[at.other_search] = cpu.mem[at.other_search];
    if (TT_ENTRIES) memcpy(&mem[at.table_first], &cpu.mem[at.table_first], TABLE_SPAN);
    memcpy(cpu.mem, mem, sizeof mem);
    match.making = UNPLAY;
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
            if (TT_ENTRIES) memset(&cpu.mem[at.table_first], fill, TABLE_SPAN);
            set_position(&p, start);
            *last_line = '\0';      /* the next position begins the game, whatever it is */
        }
        else if (!strncmp(line, "position ", 9)) set_position(&p, line + 9);
        else if (!strncmp(line, "go ", 3)) core_go(&p, line + 3);
        else if (!strcmp(line, "guess")) core_guess(&p);
        else if (!strncmp(line, "ponder ", 7)) core_ponder(&p, line + 7);
        else if (!strncmp(line, "option hz ", 10)) hz = read_integer(line + 10, PAL_HZ / 10, 1000000000);
        else fail("unknown command: %s", line);
    }
    if (ferror(stdin)) fail("cannot read the input");
    free(line);
    if (beside) fprintf(stderr, "%d searches agree with the model, %d of them left early, at step %d at most\n",
                        searches_beside, searches_beside - searches_ended, latest_step);
}

/* ---- comparison ---- */

static bool same(const Result *a, const Result *b)
{
    return a->best == b->best && a->score == b->score && a->nodes == b->nodes && a->depth == b->depth;
}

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
    check_sums(p, false);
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

/* The model's reports: what the core's have to be. Its search is given uneven time, with a limit out of reach; for that
 * is set to twice as much when the root fails low, and, in is_enough, for the next iteration, which is undone here. */
static struct { bool on; Trace trace; uint32_t nodes; } model_watch;

static bool model_has_enough(void *ignored) { (void)ignored; return result.nodes == model_watch.nodes; }

static void watch_model(void)
{
    if (result.depth != model_watch.trace.depth) {
        trace_event(&model_watch.trace, result);
        limits.nodes = usual_nodes;
    }
    if (limits.nodes != usual_nodes && !model_watch.trace.trouble)
        trace_event(&model_watch.trace, (Result){ .nodes = result.nodes });
}

static void at_step(void)
{
    if (model_watch.on) watch_model();
    if (leave_at.step >= 0 && result.nodes == leave_at.nodes && !leave_at.step--) longjmp(leave_at.out, 1);
}

/* The core has searched p until a stop. A stop falls on a step of a node, and the model knows only a node limit,
 * which lets it go on closing nodes until it needs another. So the model searches as many nodes and is left at the
 * first step after them, then at the second and so on, last by the limit itself. One of these has to give the
 * core's answer and leave the same table, history and killers. */
static void check_beside(const Position *p, int depth, const Result *got)
{
    static struct { uint8_t table[TABLE_SPAN + 1], refuted[sizeof refuted], bit; } kept;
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

static struct { int positions, iterations, troubles, deepest, shorter, longer, at_report, cut; } reports;

/* What a host sees between any two instructions, also in the middle of a report, against the model: best move, score,
 * nodes and depth of each iteration at the moment when the depth changes, and each fail low at the root. */
static void check_reports(const Position *p, uint32_t nodes)
{
    static Trace core;
    Limits all = { .nodes = 1u << 30, .uneven = true, .stop = model_has_enough };
    Position copy = *p;
    Answer answer;
    Result right;

    memset(&watch, 0, sizeof watch);
    watch.on = true;
    begin_looking();
    search_core(p, nodes, 0, 0, &answer);
    core = watch.trace;
    memset(&watch, 0, sizeof watch);
    memset(&model_watch, 0, sizeof model_watch);
    model_watch.nodes = nodes;
    model_watch.on = true;
    search(&copy, &all, &right);
    if (result.depth != model_watch.trace.depth) trace_event(&model_watch.trace, result);   /* the last there is */
    model_watch.on = false;
    check_search(&copy, &right, &answer.result);
    for (int i = 0; i < core.count || i < model_watch.trace.count; i++) {
        const Result *a = &core.list[i], *b = &model_watch.trace.list[i];
        if (i < core.count && i < model_watch.trace.count && same(a, b)) continue;
        fail("report %d is %04x score %d nodes %lu depth %d, not %04x score %d nodes %lu depth %d (0: fail low); %d of %d",
             i, a->best, a->score, (unsigned long)a->nodes, a->depth, b->best, b->score, (unsigned long)b->nodes,
             b->depth, core.count, model_watch.trace.count);
    }
    for (int i = 0; i < core.count; i++) *(core.list[i].depth ? &reports.iterations : &reports.troubles) += 1;
    if (right.depth > reports.deepest) reports.deepest = right.depth;
}

/* says_stop with nodes for time, asked between any two instructions or only before each step of a node, decides as the
 * model does. When it stops at the end of an iteration the answers are the same. When a limit stops it in the middle, the
 * model still closes nodes until it needs another, see check_beside: that must be the same search left at a step,
 * and as many nodes, unless the model came to the end of an iteration that way, or to a fail low, and went on or
 * said so: these are counted in cut. */
static void check_uneven(const Position *p, uint32_t usual, bool only_at_look)
{
    Limits all = { .nodes = usual, .uneven = true };
    Position copy = *p;
    Answer answer;
    Result right;

    search_clear();
    search(&copy, &all, &right);
    search_clear();
    memset(&watch, 0, sizeof watch);
    watch.on = watch.rule = true;
    watch.only_at_look = only_at_look;
    begin_looking();
    begin_uneven(usual);
    search_core(p, 0, MAX_PLY, 0, &answer);
    watch.on = false;
    const Result *got = &answer.result;
    CHECK(got->nodes <= 2 * usual);
    if (!watch.stopped || watch.at_report) {
        if (!same(got, &right))
            fail("uneven time: %04x score %d nodes %lu depth %d, the model %04x score %d nodes %lu depth %d", got->best,
                 got->score, (unsigned long)got->nodes, got->depth, right.best, right.score, (unsigned long)right.nodes,
                 right.depth);
    } else {
        if (got->nodes != usual && got->nodes != 2 * usual)
            fail("a limit of %lu or twice that stops the search at %lu nodes", (unsigned long)usual, (unsigned long)got->nodes);
        if (got->nodes != right.nodes || got->depth != right.depth) {
            CHECK(right.nodes >= got->nodes && right.depth >= got->depth);
            reports.cut++;
        }
    }
    check_beside(p, 0, got);
    reports.at_report += watch.at_report;
    reports.shorter += got->nodes < usual;
    reports.longer += got->nodes > usual;
}

static void check_file(const char *path, char *list)
{
    uint32_t nodes[16];
    int limits = 0, lines = 0;
    char *line = NULL, *copy;
    size_t size = 0;
    FILE *in = fopen(path, "r");

    if (!in) fail("cannot read %s", path);
    for (char *word = strtok(list, ","); word && limits < 16; word = strtok(NULL, ","))
        nodes[limits++] = read_integer(word, 1, 1 << 29);
    while (getline(&line, &size, in) >= 0) {
        uint32_t n = nodes[lines++ % limits];
        Position p;
        line[strcspn(line, "\n")] = '\0';
        for (int how = 0; how < 3; how++) {
            if (!(copy = strdup(line))) fail("out of memory");
            new_game();
            set_position(&p, copy);     /* which cuts it up */
            free(copy);
            if (how) check_uneven(&p, n, how == 1);
            else check_reports(&p, n);
        }
        reports.positions++;
    }
    free(line);
    fclose(in);
    printf("positions %d iterations %d troubles %d deepest %d shorter %d longer %d at_report %d cut %d "
           "every_1009 %llu every_16421 %llu every_100003 %llu\n",
           reports.positions, reports.iterations, reports.troubles, reports.deepest, reports.shorter, reports.longer,
           reports.at_report, reports.cut, (unsigned long long)lookers[0].changed,
           (unsigned long long)lookers[1].changed, (unsigned long long)lookers[2].changed);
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
    if (right) {
        static uint8_t work[4096];
        uint8_t bytes[BOARD];
        int zp = the.exchange - at.work, size = at.zp_end - at.zp;
        memcpy(work, &cpu.mem[at.work], sizeof work);
        to_board(&p, bytes);
        CHECK(!set_board(bytes));
        must_be(&p, "after set_board");
        /* and all else of working memory, but the zero page and where the game began, which has the text's words */
        CHECK(!memcmp(work, &cpu.mem[at.work], zp) && the.start_position > the.exchange);
        CHECK(!memcmp(work + zp + size, &cpu.mem[the.exchange + size], the.start_position - the.exchange - size));
    }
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

    CHECK(!memcmp(name, "CAISSA\2", 7));
    CHECK((name[7] | name[8] << 8) == at.work && (name[9] | name[10] << 8) == at.table_first);
    CHECK(name[11] == TT_ENTRIES / 32 && name[12] == at.zp);
    CHECK((name[13] | name[14] << 8) == symbol("load_end") - image_start);
    CHECK((name[29] | name[30] << 8) == the.board && the.game == image_start + GAME);
    for (int i = 0; i < 18; i++) CHECK(cpu.mem[the.game + 3 * i] == 0x4C);
    for (int i = 0; i < 9; i++) CHECK(cpu.mem[image_start + 3 * i] == 0x4C);
}

/* No call but init and set_fen does anything without a position. */
static void check_no_position(void)
{
    static uint8_t before[65536];
    const int CALLS[] = { MAKE_MOVE, TAKE_BACK, LEGAL, STATE, SEARCH };

    memcpy(before, cpu.mem, sizeof before);
    for (int i = 0; i < 5; i++) must(CALLS[i], NO_POSITION);
    before[image_start + STATUS] = NO_POSITION;
    for (int i = 0x200; i < 65536; i++)
        if (cpu.mem[i] != before[i] && i != TICKS) fail("without a position %s changes", place(i));
}

/* Bytes for set_board, some right and some not: taken or refused as the model does with a text that says the
 * same, and the same position. The text cannot say codes that are no piece, which are refused, and of the other
 * bytes: any side but 0 is Black, castling has 4 bits, a square off the board is none. */
static bool try_board(uint8_t *bytes)
{
    static const char PIECES[] = " PNBRQK  pnbrqk ";
    char text[128], *t = text;
    uint8_t ep = bytes[66];
    bool right = true;
    Position p;

    for (int i = 0; i < 64; i++) {
        uint8_t piece = bytes[i];
        if (i && !(i & 7)) *t++ = '/';
        if (!piece) {
            if ((i & 7) && t[-1] >= '1' && t[-1] <= '7') t[-1]++;
            else *t++ = '1';
        }
        else if (piece > 15 || PIECES[piece] == ' ') right = false;
        else *t++ = PIECES[piece];
    }
    t += sprintf(t, " %c ", bytes[64] ? 'b' : 'w');
    for (int i = 0; i < 4; i++) if (bytes[65] >> i & 1) *t++ = "KQkq"[i];
    if (!(bytes[65] & 15)) *t++ = '-';
    if (ep & 0x88) t += sprintf(t, " -");
    else t += sprintf(t, " %c%c", 'a' + (ep & 7), '1' + (ep >> 4));
    sprintf(t, " %d %d", bytes[67], bytes[68] | bytes[69] << 8);

    right = right && pos_from_fen(&p, text);
    if (set_board(bytes) != (right ? DONE : BAD_POSITION)) fail("status %d for %s", cpu.mem[image_start + STATUS], text);
    if (right) must_be(&p, "after set_board");
    else must(LEGAL, NO_POSITION);
    CHECK(!right || !log_count());
    return right;
}

/* The position p, and some made from it by chance. */
static int try_boards(const Position *p, int count)
{
    uint8_t bytes[BOARD], changed[BOARD];
    int taken = 0;

    to_board(p, bytes);
    CHECK(try_board(bytes));
    while (count--) {
        memcpy(changed, bytes, sizeof bytes);
        for (int n = chance(3); n--; ) changed[chance(64)] = chance(12) ? chance(15) : chance(256);
        for (int n = chance(3); n--; ) changed[64 + chance(6)] = chance(3) ? chance(256) : 0;
        if (!chance(4)) {                       /* a pawn has just gone two squares, perhaps */
            int file = chance(8), black = chance(2);
            changed[64] = black ? 8 : 0;
            changed[66] = (black ? 0x20 : 0x50) + file;
            changed[(black ? 32 : 24) + file] = black ? 1 : 9;
            changed[(black ? 40 : 16) + file] = changed[(black ? 48 : 8) + file] = 0;
            if (file) changed[(black ? 32 : 24) + file - 1] = black ? 9 : 1;
        }
        taken += try_board(changed);
    }
    return taken;
}

/* All that set_board promises but the play, which is that after the same position as a text. */
static void check_boards(void)
{
    static const char *const FENS[] = { START_FEN, MIDDLE, "r3k2r/1P5p/8/3pP3/8/8/8/R3K2R w KQkq d6 0 1",
        "r3k2r/8/8/8/3pP3/8/1p5P/R3K2R b KQkq e3 99 65535", "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 255 1",
        "4k3/8/8/8/8/8/8/4K3 w - - 0 1" };
    uint8_t bytes[BOARD];
    Position p;
    int taken = 0;

    for (int i = 0; i < 6; i++) {
        pos_from_fen(&p, FENS[i]);
        taken += try_boards(&p, 400);
    }
    CHECK(taken > 300 && taken < 2100);
    pos_from_fen(&p, FENS[2]);
    for (int code = 0; code < 256; code++) {    /* on f4, which is empty */
        to_board(&p, bytes);
        bytes[4 * 8 + 5] = code;
        CHECK(try_board(bytes) == (code < 15 && (code & 7) != 7 && code != 8 && code != 6 && code != 14));
    }
    for (int place = 64; place < BOARD; place++)
        for (int value = 0; value < 256; value++) {
            to_board(&p, bytes);
            bytes[place] = value;
            /* What lies behind the board array looks like pawns that could take en passant, if a square from
             * there on is not refused. The moves are there, and it may hold anything. */
            for (int i = 0xA1; i < 0x100; i++)
                cpu.mem[the.board + i] = i >> 4 != 0xC ? 0 : i & 1 ? 9 : 1;
            try_board(bytes);
        }
}

/* The core has nothing left over from p but what the host saves, wherever it is asked to go on. */
static void spoil_rest(void)
{
    uint8_t start[BOARD];

    memcpy(start, &cpu.mem[the.start_position], sizeof start);
    for (int i = at.work; i < at.work_end; i++) cpu.mem[i] = chance(256);
    memcpy(&cpu.mem[the.start_position], start, sizeof start);
    for (int i = 0; i < 65536; i++) if (patched[i]) cpu.mem[i] = chance(256);
}

/* The log: what is written, when it is full, when there is none, and when a new position comes. */
static void check_log(void)
{
    static char *const MOVES[] = { "e2e4", "g8f6", "e4e5", "d7d5", "e5d6", "e7d6", "g1f3", "f8e7", "f1e2", "e8g8", "e1g1" };
    enum { N = sizeof MOVES / sizeof *MOVES };
    static Position p[N + 1];
    static uint8_t before[2 * LOG_ROOM];
    uint8_t *log = &cpu.mem[log_at];
    Answer a;
    Move played[N];

    /* no room for `max` moves, no log at all, one in the zero page, which is none */
    for (int max = 0; max <= N + 2; max++) {
        int room = max <= N ? max : 0;
        set_log(max <= N ? log_at : max == N + 1 ? 0 : 0xF0, max <= N ? max : LOG_ROOM);
        for (int i = 0; i < 2 * LOG_ROOM; i++) before[i] = log[i] = chance(256);
        begin(&p[0], START_FEN);
        CHECK(!log_count() && take_back(&a) == NO_TAKE_BACK);
        must_be(&p[0], "at the start");
        for (int i = 0; i < N; i++) {
            p[i + 1] = p[i];
            played[i] = find_legal_move(&p[i], MOVES[i]);
            CHECK(make_in_core(0x0202) == ILLEGAL_MOVE && log_count() == (i < room ? i : room));
            play_move(&p[i + 1], played[i]);
            if (i < room) before[2 * i] = played[i], before[2 * i + 1] = played[i] >> 8;
            CHECK(log_count() == (i < room ? i + 1 : room));
            CHECK(!memcmp(log, before, sizeof before));
        }
        if (room < N) {
            CHECK(take_back(&a) == NO_TAKE_BACK);
            must_be(&p[N], "after a take-back that is refused");
            set_log(log_at, LOG_ROOM);          /* too late, also for the next move */
            CHECK(take_back(&a) == NO_TAKE_BACK);
            play_move(&p[N], find_legal_move(&p[N], "h7h6"));
            CHECK(take_back(&a) == NO_TAKE_BACK);
            begin(&p[0], START_FEN);
            CHECK(!log_count());
            p[1] = p[0];
            play_move(&p[1], played[0]);
        }
        CHECK(log_count() == (room < N ? 1 : N));
        memcpy(before, log, sizeof before);
        for (int i = log_count(); i--; ) {
            /* With no log now, as when a host has loaded a game and forgotten to set it: refused, whatever the low
             * byte and the host's zero page, where the moves would be read from. */
            for (int low = 0; low < 256; low += 85) {
                put(image_start + LOG, low, 2);
                cpu.mem[0] = 0x2F, cpu.mem[1] = 0x37;       /* as on a C64 */
                CHECK(take_back(&a) == NO_TAKE_BACK);
                must_be(&p[i + 1], "after a take-back without a log");
                CHECK(!memcmp(log, before, sizeof before) && get(image_start + LOG, 2) == (uint32_t)low);
            }
            set_log(log_at, LOG_ROOM);
            spoil_rest();
            CHECK(!take_back(&a));
            must_be(&p[i], "after a take-back");
            CHECK(!memcmp(log, before, 2 * i));
        }
        CHECK(take_back(&a) == NO_TAKE_BACK);
    }
    /* Any position empties it, and one that is refused leaves none. */
    uint8_t bytes[BOARD];
    for (int how = 0; how < 3; how++) {
        begin(&p[0], START_FEN);
        p[1] = p[0];
        play_move(&p[1], played[0]);
        CHECK(log_count() == 1);
        to_board(&p[0], bytes);
        if (how == 0) must(INIT, DONE);
        else if (how == 1) CHECK(!set_board(bytes));
        else CHECK(!set_text(START_FEN));
        CHECK(!log_count() && take_back(&a) == NO_TAKE_BACK);
    }
    /* A stop is not invented by the callback's answer, and one that is there waits for the next search. */
    begin(&p[0], START_FEN);
    for (int i = 0; i < N; i++) {
        p[i + 1] = p[i];
        play_move(&p[i + 1], played[i]);
    }
    during.call_cycles = 16;
    during.cancel = 3;
    CHECK(!take_back(&a) && !cpu.mem[image_start + STOPPED]);
    must_be(&p[N - 1], "after a take-back");
    during.cancel = 0;
    must_stop();
    CHECK(!take_back(&a) && cpu.mem[image_start + STOPPED]);
    must_be(&p[N - 2], "after a take-back");
    during.call_cycles = 0;
    CHECK(!search_with(12, 0, 0, &a) && a.result.nodes == 1);
    CHECK(!search_with(12, 0, 0, &a) && a.result.nodes == 12);
    /* With one move nothing is played again, but the way there and back is long: over 50,000 cycles here. */
    Position crowded;
    Move moves[MAX_MOVES];
    during.call_cycles = 16;
    begin(&crowded, "1bq2Q1R/2PRPn1r/Q1K5/B4qQq/1r4pP/NB1N1Rq1/Qq1qq1q1/1b1Qn1k1 b q h3 0 1");
    for (int n = legal_moves(&crowded, moves); n--; ) {
        Position after = crowded;
        play_move(&after, moves[n]);
        CHECK(!take_back(&a));
        must_be(&crowded, "after a take-back");
    }
    during.call_cycles = 0;
    printf("take_back %llu without a call\n", (unsigned long long)longest_replay);
    if (longest_replay > 50000) fail("take_back goes on for %llu cycles without a call", (unsigned long long)longest_replay);
}

/* What legal and state say, which are one, in turn. */
static void check_state(const Position *p, int state)
{
    static int turn;
    static const int CALLS[] = { LEGAL, STATE };
    Move moves[MAX_MOVES];
    int n = legal_moves(p, moves);

    put(image_start + GAME_STATE, 0xEEEEEEEE, 4);
    must(CALLS[turn ^= 1], DONE);
    if (cpu.mem[image_start + GAME_STATE] != state || cpu.mem[image_start + COUNT] != n) {
        char fen[96];
        pos_to_fen(p, fen);
        fail("state %d with %d moves, not %d with %d: %s", cpu.mem[image_start + GAME_STATE],
             cpu.mem[image_start + COUNT], state, n, fen);
    }
    uint16_t list = get(image_start + LIST, 2);
    for (int k = 0; k < n; k++) CHECK(get(list + 2 * k, 2) == moves[k]);
    must_be(p, "after state");
}

static void check_states(void)
{
    static const struct { const char *fen; int state; } CASES[] = {
        { START_FEN, IN_PLAY }, { "4k3/8/8/8/8/8/4r3/4K3 w - - 0 1", CHECKED },
        { "7k/5Q2/6K1/8/8/8/8/8 b - - 0 1", STALEMATE }, { "7k/6Q1/6K1/8/8/8/8/8 b - - 0 1", CHECKMATE },
        { "7k/6Q1/6K1/8/8/8/8/8 b - - 120 90", CHECKMATE }, { "7k/5Q2/6K1/8/8/8/8/8 b - - 120 90", STALEMATE },
        { "4k3/8/8/8/8/8/4P3/4K3 w - - 99 90", IN_PLAY }, { "4k3/8/8/8/8/8/4P3/4K3 w - - 100 90", FIFTY_MOVES },
        { "4k3/8/8/8/8/8/4P3/4K3 w - - 255 90", FIFTY_MOVES }, { "4k3/8/8/8/8/8/8/4K3 w - - 100 90", INSUFFICIENT },
        { "4k3/8/8/8/8/8/4r3/4K3 w - - 100 90", FIFTY_MOVES }, { "4k3/8/8/8/8/8/4n3/4K3 w - - 0 90", INSUFFICIENT },
        { "4k3/8/8/8/8/8/6n1/4K3 w - - 0 90", INSUFFICIENT },           /* also in check */
        { "4k3/8/8/8/8/8/8/2B1K3 b - - 0 90", INSUFFICIENT }, { "4k3/8/8/8/8/8/8/1NB1K3 b - - 0 90", IN_PLAY },
        { "4k3/8/8/8/8/8/8/1N2K1N1 b - - 0 90", IN_PLAY }, { "1n2k3/8/8/8/8/8/8/1N2K3 b - - 0 90", IN_PLAY },
        { "2b1k3/8/8/8/8/8/8/4KB2 b - - 0 90", INSUFFICIENT }, { "4kb2/8/8/8/8/8/8/4KB2 b - - 0 90", IN_PLAY },
        { "2b1k3/3b4/8/8/8/8/5B2/4K3 w - - 0 90", IN_PLAY }, { "1n2k3/8/8/8/8/8/8/4KB2 b - - 0 90", IN_PLAY },
        { "b1b1k3/8/4b3/8/8/8/6B1/4KB2 w - - 0 90", INSUFFICIENT },
        { "4k3/8/8/8/8/8/8/4K2R b - - 0 90", IN_PLAY }, { "3qk3/8/8/8/8/8/8/4K3 b - - 0 90", IN_PLAY },
        /* 16 knights, 6 and 10 */
        { "nnnnnnnn/3nk2n/8/8/8/8/8/1NNNNNNK w - - 0 90", IN_PLAY },
        { "R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1", IN_PLAY },    /* 218 moves */
        /* the longest known, 166 moves; 56,661 and 56,404 cycles when they were found */
        { "NBRNqNqR/b1q4B/b6K/Q4q1N/q6q/2q4N/2krqRqR/Rr3Nnn b KQq c3 0 1", IN_PLAY },
        { "NkqR1q1R/r6N/1q4qB/B3q2N/q5qb/1q5N/3q3Q/RRr1NbnK b Q h3 0 1", IN_PLAY } };

    uint8_t bytes[BOARD];
    char text[300];
    for (size_t i = 0; i < sizeof CASES / sizeof *CASES; i++) {
        Position p;
        begin(&p, CASES[i].fen);
        check_state(&p, CASES[i].state);
        check_state(&p, CASES[i].state);
        to_board(&p, bytes);
        CHECK(!set_board(bytes));
        must_be(&p, "after set_board");
    }
    /* A text of 254 characters that is right: each 0 of a number costs 310 cycles. */
    snprintf(text, sizeof text, "4k3/8/8/8/8/8/8/4K3 w - - 0 %0226d", 1);
    CHECK(!set_text(text));
}

static void print_calls(void)
{
    for (int i = 0; i < 8; i++)
        if (CALLS_WITHOUT[i].name) printf("%s %llu ", CALLS_WITHOUT[i].name, (unsigned long long)longest_call[i]);
    printf("\nstack %u\n", deepest);
}

/* Games as test_embed.py writes them: a line "game FEN", then one for each position with its state, the move
 * played, 0 at the end, and the legal moves. After every move the core must have the model's position, and state
 * must say the same; every ninth is taken back and played again. In the end all are taken back one by one, with a
 * search now and then, which has to be the model's in that position with the same history. */
static void play_games(const char *path)
{
    static Position stack[LOG_ROOM];
    char *line = NULL;
    size_t size = 0;
    int games = 0, moves = 0, searches = 0, states[7] = { 0 }, ply = 0;
    uint64_t longest_take_back = 0;
    int from = 0;
    FILE *in = fopen(path, "r");

    if (!in) fail("cannot read %s", path);
    set_log(log_at, LOG_ROOM);
    while (getline(&line, &size, in) >= 0) {
        Position *p = &stack[ply];
        Move given[MAX_MOVES], own[MAX_MOVES], m;
        int n = 0, state;
        Answer a;

        line[strcspn(line, "\n")] = '\0';
        if (!strncmp(line, "game ", 5)) {
            ply = 0;
            begin(&stack[0], line + 5);
            if (games++ & 1) {
                uint8_t bytes[BOARD];
                to_board(&stack[0], bytes);
                CHECK(!set_board(bytes));
                must_be(&stack[0], "after set_board");
            }
            during.call_cycles = games & 2 ? 0 : 16;
            continue;
        }
        state = strtol(strtok(line, " "), NULL, 10);
        m = strtol(strtok(NULL, " "), NULL, 16);
        for (char *word; (word = strtok(NULL, " ")); ) given[n++] = strtol(word, NULL, 16);
        CHECK(n == legal_moves(p, own));
        for (int i = 0; i < n; i++) CHECK(is_legal(p, given[i]));
        check_state(p, state);
        states[state]++;
        if (m) {
            CHECK(ply + 1 < LOG_ROOM);
            stack[ply + 1] = *p;
            play_move(&stack[++ply], m);
            CHECK(log_count() == ply && get(log_at + 2 * ply - 2, 2) == m);
            if (ply % 9 == 0) {
                spoil_rest();
                CHECK(!take_back(&a));
                must_be(p, "after a take-back");
                stack[ply] = *p;
                play_move(&stack[ply], m);
            }
            moves++;
            continue;
        }
        while (ply--) {
            spoil_rest();
            CHECK(!take_back(&a));
            if (a.cycles > longest_take_back) longest_take_back = a.cycles, from = ply + 1;
            must_be(&stack[ply], "after a take-back");
            if (ply % 40 == 7) {
                int call_cycles = during.call_cycles;
                during.call_cycles = 0;
                Position q = stack[ply];
                search_clear();
                search_here(&q, 60, false);
                during.call_cycles = call_cycles;
                searches++;
            }
        }
        CHECK(take_back(&a) == NO_TAKE_BACK);
        must_be(&stack[0], "at the start");
        ply = 0;
    }
    free(line);
    fclose(in);
    printf("%d games, %d moves, %d searches, states", games, moves, searches);
    for (int i = 0; i < 7; i++) printf(" %d", states[i]);
    printf("\ntake-back of %d moves %llu cycles, %llu without a call\n", from,
           (unsigned long long)longest_take_back, (unsigned long long)longest_replay);
    print_calls();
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

/* Junk in all that the evaluation keeps, and in what it has patched; log_top is the network's. */
static void spoil_evaluation(uint8_t log_top)
{
#ifdef EVAL_CLASSIC
    cpu.mem[the.exchange + at.turn - at.zp] = log_top;
    for (int i = at.turn + 1; i <= at.turn_black; i++) cpu.mem[the.exchange + i - at.zp] = chance(256);
    for (int i = 0; i < 20; i++) cpu.mem[the.exchange + at.pawns + i - at.zp] = chance(256);
    for (int i = 0; i < 4 * plies; i++) cpu.mem[at.mg_low + i] = chance(256);
#else
    cpu.mem[the.exchange + at.log_top - at.zp] = log_top;
    for (int i = 0; i < 16; i++) cpu.mem[the.exchange + at.acc_high + i - at.zp] = chance(256);
    for (int i = 0; i < symbol("OUT_BELOW") + plies; i++) {
        cpu.mem[at.acc_own + i] = chance(256);
        cpu.mem[at.acc_other + i] = chance(256);
    }
    for (int i = 0; i < symbol("LOG_SIZE"); i++) cpu.mem[symbol("acc_log") + i] = chance(256);
    for (int i = 0; i < plies; i++) cpu.mem[symbol("log_base") + i] = chance(256);
    cpu.mem[at.deep_from] = chance(256);
#endif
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
        "4k3/8/8/8/7b/8/3P1P2/4K3 w - - 0 1", "4k3/8/8/8/8/8/4r3/4K3 w - - 0 1",
        "4k3/8/8/K1pP3q/8/8/8/8 w - c6 0 2", "4k3/4r3/8/B7/8/8/8/4RK2 b - - 0 1" };
    static cpu6502_t before;

    for (int i = 0; i < 7; i++) {       /* also those that leave the king in check */
        Position p, q;
        Move moves[MAX_MOVES];
        int n;
        begin(&p, FENS[i]);
        n = gen_captures(&p, moves);
        n += gen_quiets(&p, moves + n);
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

/* The answers of a search stay through every other call and one that is refused, until the next search has come to
 * the end of an iteration; only the depth is 0 from its beginning on: see call and host_call. */
static void check_old_answers(void)
{
    Position p;
    Answer first, a;
    uint8_t answers[DEPTH_DONE + 1 - BEST];
#define KEPT CHECK(!memcmp(answers, &cpu.mem[image_start + BEST], sizeof answers) && !cpu.mem[image_start + TROUBLE])

    begin(&p, MIDDLE);
    CHECK(!search_with(300, 0, 0, &first) && first.result.depth);
    memcpy(answers, &cpu.mem[image_start + BEST], sizeof answers);
    play_move(&p, find_legal_move(&p, "e1g1"));
    KEPT;
    must(STATE, DONE);
    CHECK(!take_back(&a));
    KEPT;
    CHECK(search_with(0, 0, 0, &a) == NO_LIMIT);
    KEPT;
    CHECK(set_text("") == BAD_POSITION && search_with(300, 0, 0, &a) == NO_POSITION);
    KEPT;
    begin(&p, MIDDLE);
    KEPT;
    for (int how = 0; how < 2; how++) {             /* one that ends before its first iteration does */
        during.call_cycles = how ? 16 : 0;
        CHECK(!search_with(1, 0, 0, &a) && !a.result.depth && a.result.nodes == 1 && is_legal(&p, a.result.best));
        CHECK(!search_with(300, 0, 0, &a) && a.result.depth);
    }
    during.call_cycles = 0;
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
        CHECK(log_count() == 1);
        check_state(&p, IN_PLAY);
        uint8_t bytes[BOARD];
        char fen[96];
        to_board(&p, bytes);
        pos_to_fen(&p, fen);
        CHECK(!set_board(bytes) && pos_from_fen(&p, fen));
        play_move(&p, find_legal_move(&p, "e8g8"));
        CHECK(log_count() == 1 && !take_back(&a) && take_back(&a) == NO_TAKE_BACK);
        CHECK(!search_with(60, 0, 0, &a));
        if (!i) first = a;
        CHECK(same(&a.result, &first.result));
        must_stop();
        cpu.mem[image_start + STOPPED] = 0;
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
    must(STATE, DONE);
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

/* All that a host could save, put away, overwritten and put back. */
static struct {
    uint8_t work[4096], table[TABLE_SPAN + 1], parameters[PARAMETERS_END - STATUS], log[2 * LOG_ROOM];
} saved;

static void save(void)
{
    memcpy(saved.work, &cpu.mem[at.work], sizeof saved.work);
    memcpy(saved.table, &cpu.mem[at.table_first], TABLE_SPAN);
    memcpy(saved.parameters, &cpu.mem[parameters], sizeof saved.parameters);
    memcpy(saved.log, &cpu.mem[log_at], sizeof saved.log);
}

static void overwrite_and_put_back(void)
{
    for (int i = 0; i < 65536; i++) if (patched[i]) cpu.mem[i] = chance(256);
    for (size_t i = 0; i < sizeof saved.work; i++) cpu.mem[at.work + i] = chance(256);
    for (int i = 0; i < TABLE_SPAN; i++) cpu.mem[at.table_first + i] = chance(256);
    for (size_t i = 0; i < sizeof saved.parameters; i++) cpu.mem[parameters + i] = chance(256);
    for (size_t i = 0; i < sizeof saved.log; i++) cpu.mem[log_at + i] = chance(256);
    set_log(log_at, LOG_ROOM);
    must(INIT, DONE);                           /* another game */
    CHECK(!make_in_core(0x2414));
    must(STATE, DONE);
    memcpy(&cpu.mem[at.work], saved.work, sizeof saved.work);
    memcpy(&cpu.mem[at.table_first], saved.table, TABLE_SPAN);
    memcpy(&cpu.mem[parameters], saved.parameters, sizeof saved.parameters);
    memcpy(&cpu.mem[log_at], saved.log, sizeof saved.log);
}

/* What api.s tells a host to save is all of a game; and with the table the next search is the one it would have
 * been. */
static void check_saving(void)
{
    static uint8_t kept[4096];
    uint8_t flags[4], log[2];
    Position p, start;
    Answer a;

    begin(&p, MIDDLE);
    start = p;
    play_move(&p, find_legal_move(&p, "e1g1"));
    CHECK(!search_with(60, 0, 0, &a));
    memcpy(kept, &cpu.mem[at.work], sizeof kept);
    memcpy(flags, &cpu.mem[image_start + STATUS + 32], 4);
    memcpy(log, &cpu.mem[log_at], 2);
    must(INIT, DONE);
    CHECK(!make_in_core(0x2414));               /* e2e3 takes the place in the log */
    CHECK(!search_with(60, 0, 0, &a));
    CHECK(set_text("") == BAD_POSITION);
    memcpy(&cpu.mem[at.work], kept, sizeof kept);
    memcpy(&cpu.mem[image_start + STATUS + 32], flags, 4);
    memcpy(&cpu.mem[log_at], log, 2);
    if (TT_ENTRIES) memset(&cpu.mem[at.table_first], 0, TABLE_SPAN);
    wrong_name = NULL;
    check_position(&p);
    CHECK(!wrong_name);
    CHECK(!search_with(60, 0, 0, &a) && is_legal(&p, a.result.best) && a.result.nodes == 60);
    CHECK(log_count() == 1 && !take_back(&a));
    must_be(&start, "after a take-back in a saved game");

    Answer next;
    begin(&p, MIDDLE);
    play_move(&p, find_legal_move(&p, "e1g1"));
    CHECK(!search_with(300, 0, 0, &a));
    save();
    CHECK(!search_with(300, 0, 0, &next));
    overwrite_and_put_back();
    must_be(&p, "in a saved game");
    CHECK(!search_with(300, 0, 0, &a) && same(&a.result, &next.result) && a.cycles == next.cycles);
    if (TT_ENTRIES) {                           /* which does depend on the table */
        overwrite_and_put_back();
        memset(&cpu.mem[at.table_first], 0, TABLE_SPAN);
        CHECK(!search_with(300, 0, 0, &a) && a.cycles != next.cycles);
    }
}

/* The callback ends searches at 200 calls taken by chance out of all: a legal move, the position as it was, what the
 * model has when it is left there, and the next search is the model's. No position that the book has. */
static void check_cancel(void)
{
    static const char *const FENS[] = { MIDDLE, "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1", "8/5pk1/8/8/8/8/1K1P4/8 w - - 0 1",
        "4k3/8/8/8/8/8/PPPP4/4K3 b - - 99 65" };
    enum { N = sizeof FENS / sizeof *FENS };
    uint32_t calls[N];
    Position p, q;
    Answer a;
    int early = 0;

    during.call_cycles = 16;
    for (int i = -N; i < 200; i++) {
        int k = (i + N) % N;
        uint32_t at_call = i < 0 ? 0 : 1 + chance(calls[k]);
        begin(&p, FENS[k]);
        search_clear();
        during.cancel = at_call;
        search_core(&p, 100, 0, 0, &a);
        during.cancel = 0;
        if (i < 0) {
            calls[k] = during.calls;
            continue;
        }
        CHECK(during.calls >= at_call && is_legal(&p, a.result.best));
        must_be(&p, "after a search that was ended");
        early += a.result.nodes < 100;
        check_beside(&p, 0, &a.result);
        q = p;
        search_here(&q, 30, false);
    }
    during.call_cycles = 0;
    CHECK(early > 150);
    printf("cancelled 200 searches, %d before their last node\n", early);
}

static bool asks_book(void) { return find_symbol("book") >= 0 && cpu.mem[image_start + FLAGS_AT] & 1; }

/* Stop, from an interrupt before each instruction on the way into the search and out of it, and before some
 * of the others; if the book is asked first, in vain, before every seventh of the way in. Until there is a move, it
 * is remembered; and none outlives the search it was for. */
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
    int stride = asks_book() ? 7 : 1;
    CHECK(stride == 1 || in > 4000);            /* the way through the book is in it */

    cpu = start;
    must_stop();
    CHECK(!search_with(12, 0, 0, &stopped));
    CHECK(is_legal(&p, stopped.result.best) && stopped.result.nodes == 1 && !cpu.mem[image_start + STOPPED]);

    for (uint64_t step = 1; step <= all; step += step > last ? 1 : step <= in ? stride : 23, tried++) {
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
    set_log(log_at, LOG_ROOM);
    if (!asks_book()) check_boards();           /* the book has no part in these three, and they take long */
    check_log();
    check_states();
    if (!asks_book()) {
        check_first_move();
        check_moves();
    }
    check_limits();
    check_old_answers();
    check_no_move();
    check_flags();
    check_saving();
    check_cancel();
    check_stops(0);
    check_stops(16);
    print_calls();
}

/* ---- the opening book ---- */

enum { BOOK_ENTRY = 5, BOOK_MOST = 409 };   /* an entry: hash bits 8 to 31, low byte first, and the move */

static struct {
    uint8_t *data;                  /* in the core's memory */
    int count, met, outside, every, left_out, deepest;
    bool seen[BOOK_MOST];
    uint64_t most, sum, answers;    /* cycles of a search that the book answers */
} book;

static uint8_t *book_entry(int i) { return book.data + 2 + BOOK_ENTRY * i; }

static int find_in_book(const Position *p)
{
    for (int i = 0; i < book.count; i++) {
        const uint8_t *e = book_entry(i);
        if ((uint32_t)(e[0] | e[1] << 8 | e[2] << 16) == p->hash >> 8) return i;
    }
    return -1;
}

static Move book_move(int i) { return book_entry(i)[3] | book_entry(i)[4] << 8; }

/* The book answers p with m, and that leaves no trace. In turn alone, with a callback, which is asked once, and
 * with a callback that says to stop after a stop that is there already: neither matters, and both are dropped. */
static void must_answer(const Position *p, Move m)
{
    static uint8_t before[65536];
    int how = book.answers % 3, zp = the.exchange, zp_end = the.exchange + at.zp_end - at.zp;
    Answer a;

    spoil(p);
    if (how == 2) must_stop();
    during.call_cycles = how ? 16 : 0;
    during.cancel = how == 2;
    memset(&cpu.mem[image_start + BEST], 0x77, DEPTH_DONE + 1 - BEST);
    memcpy(before, cpu.mem, sizeof before);
    CHECK(!search_with(4100, 0, how == 1 ? 60 : 0, &a));
    if (a.result.best != m || a.result.score || a.result.nodes || a.result.depth) {
        char fen[96];
        pos_to_fen(p, fen);
        fail("the book has %04x, the answer is %04x, score %d, nodes %lu, depth %d: %s", m, a.result.best,
             a.result.score, (unsigned long)a.result.nodes, a.result.depth, fen);
    }
    CHECK(during.calls == (how ? 1 : 0) && !cpu.mem[image_start + STOPPED]);
    for (int i = at.work; i < at.work_end; i++)
        if (cpu.mem[i] != before[i] && (i < zp || i >= zp_end)) fail("an answer of the book changes %s", place(i));
    if (TT_ENTRIES) CHECK(!memcmp(&cpu.mem[at.table_first], &before[at.table_first], TABLE_SPAN));
    must_be(p, "after an answer of the book");
    during.call_cycles = during.cancel = 0;
    book.answers++;
    book.sum += a.cycles;
    if (a.cycles > book.most) book.most = a.cycles;
}

/* The search goes on as if there were no book: as the model's, from an empty table. */
static void must_search(const Position *p, uint32_t nodes)
{
    Position copy = *p;

    search_clear();
    search_here(&copy, nodes, false);
}

/* From p on all that the book can meet, the core playing along: for the side with the book its move, for the other
 * every one. Of the positions that are not in it, every so many. */
static void walk_book(const Position *p, bool ours, int depth)
{
    cpu6502_t *kept = malloc(sizeof *kept);
    Move moves[MAX_MOVES];
    int n = 0, i = ours ? find_in_book(p) : -1;

    if (!kept) fail("out of memory");
    if (depth > book.deepest) book.deepest = depth;
    if (!ours) n = legal_moves(p, moves);
    else if (i < 0) must_search(p, 12);
    else {
        if (!is_legal(p, book_move(i))) fail("entry %d is not legal", i);
        must_answer(p, book_move(i));
        if (!book.seen[i]) moves[n++] = book_move(i);
        book.met += !book.seen[i];
        book.seen[i] = true;
    }
    *kept = cpu;
    while (n--) {
        Position next = *p;
        pos_commit(&next, moves[n]);
        if (!ours && find_in_book(&next) < 0) {
            book.outside++;
            if (++book.left_out < book.every) continue;
            book.left_out = 0;
        }
        next = *p;
        play_move(&next, moves[n]);
        walk_book(&next, !ours, depth + 1);
        cpu = *kept;
    }
    free(kept);
}

/* An entry made for a position, with one move after another: the book answers with those that are legal. */
static void check_strange_moves(void)
{
    static const char *const FENS[] = { "4r1k1/8/8/8/8/5n2/4B3/4K3 w - - 0 1", "4r1k1/8/8/8/8/8/4B3/4K3 w - - 0 1",
        "r3k2r/8/8/8/2b5/8/8/R3K2R w KQkq - 0 1", "4k3/8/8/2PpP3/8/8/8/4K3 w - d6 0 1",
        "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1", "7k/6Q1/6K1/8/8/8/8/8 b - - 0 1" };
    int answered = 0, refused = 0;

    for (int i = 0; i < 6; i++) {
        Move moves[MAX_MOVES + 40];
        Position p;
        uint8_t *entry = book_entry(book.count - 1);
        begin(&p, FENS[i]);
        int n = gen_captures(&p, moves);
        n += gen_quiets(&p, moves + n);
        moves[n++] = 0;
        for (int k = 0; k < 20; k++) moves[n++] = chance(65536);
        for (int k = 0; k < 3; k++) entry[k] = p.hash >> 8 * (k + 1);
        while (n--) {
            entry[3] = moves[n];
            entry[4] = moves[n] >> 8;
            if (is_legal(&p, moves[n])) must_answer(&p, moves[n]), answered++;
            else {
                begin(&p, FENS[i]);         /* empties the table */
                must_search(&p, 3);
                refused++;
            }
        }
    }
    CHECK(answered > 40 && refused > 100);
}

/* Books of other lengths: the last entry counts, the one behind it does not. */
static void check_lengths(Position *p)
{
    static const int COUNTS[] = { 0, 1, 2, 255, 256, 257, 408, 409 };

    memset(book_entry(0), 0, BOOK_ENTRY * BOOK_MOST);
    for (int i = 0; i < 8; i++)
        for (int behind = 0; behind < 2; behind++) {
            int k = COUNTS[i] - 1 + behind;
            if (k < 0 || k == BOOK_MOST) continue;
            begin(p, START_FEN);
            uint8_t *entry = book_entry(k);
            for (int b = 0; b < 3; b++) entry[b] = p->hash >> 8 * (b + 1);
            entry[3] = 0x14;
            entry[4] = 0x34;
            book.data[0] = COUNTS[i];
            book.data[1] = COUNTS[i] >> 8;
            if (behind) must_search(p, 3);
            else must_answer(p, 0x3414);
            for (int b = 0; b < 3; b++) {   /* one byte of the hash is another */
                begin(p, START_FEN);
                entry[b] ^= 0x10;
                must_search(p, 3);
                entry[b] ^= 0x10;
            }
            memset(entry, 0, BOOK_ENTRY);
        }
}

/* The core has p and answers with the book's move, without help: must_answer writes the position anew. */
static void must_know(const Position *p, const char *how)
{
    int i = find_in_book(p);
    Answer a;

    CHECK(i >= 0);
    must_be(p, how);
    CHECK(!search_with(60, 0, 0, &a));
    if (a.result.best != book_move(i) || a.result.nodes) fail("the book does not answer %s", how);
}

/* A position of the book is one however the core came to it. */
static void check_ways(void)
{
    Position start, p, after;
    uint8_t bytes[BOARD];
    Move moves[MAX_MOVES];
    Answer a;

    set_log(log_at, LOG_ROOM);
    begin(&start, START_FEN);
    after = start;
    play_move(&after, book_move(find_in_book(&start)));
    for (int n = legal_moves(&after, moves); ; ) {      /* the answer that the book knows */
        CHECK(n--);
        p = after;
        pos_commit(&p, moves[n]);
        if (find_in_book(&p) < 0) continue;
        p = after;
        play_move(&p, moves[n]);
        break;
    }
    must_know(&p, "after moves");
    after = p;
    play_move(&after, book_move(find_in_book(&p)));
    CHECK(!take_back(&a));
    must_know(&p, "after a take-back");

    save();
    overwrite_and_put_back();
    must_know(&p, "in a saved game");

    to_board(&p, bytes);
    must(INIT, DONE);
    CHECK(!set_board(bytes));
    char fen[96];
    pos_to_fen(&p, fen);
    CHECK(pos_from_fen(&p, fen));               /* it has no history now */
    must_know(&p, "after set_board");
}

static void check_book(int every)
{
    Position p;
    Answer a, b;
    uint8_t *flags = &cpu.mem[image_start + FLAGS_AT];

    book.data = &cpu.mem[symbol("book")];
    book.count = book.data[0] | book.data[1] << 8;
    book.every = every;
    if (book.count > BOOK_MOST) fail("a book of %d entries", book.count);

    *flags = 1;
    check_no_position();
    /* Only bit 0 asks for the book. */
    begin(&p, START_FEN);
    CHECK(find_in_book(&p) >= 0);
    *flags = 0xFE;
    must_search(&p, 60);
    /* A search needs a limit, whether the book knows the position or not. */
    *flags = 0xFF;
    begin(&p, START_FEN);
    search_with(60, 0, 0, &a);
    must_stop();
    CHECK(search_with(0, 0, 0, &b) == NO_LIMIT && same(&a.result, &b.result) && !cpu.mem[image_start + STOPPED]);
    CHECK(search_with(60, 0, 5, &b) == NO_LIMIT);

    check_ways();
    begin(&p, START_FEN);
    walk_book(&p, true, 0);
    walk_book(&p, false, 0);
    printf("entries %d met %d outside %d deepest %d\n", book.count, book.met, book.outside, book.deepest);
    printf("answers %llu cycles %llu most %llu\n", (unsigned long long)book.answers,
           (unsigned long long)(book.sum / book.answers), (unsigned long long)book.most);
    if (book.met != book.count) fail("the lines of the book meet %d of %d entries", book.met, book.count);
    check_strange_moves();
    check_lengths(&p);
    printf("stack %u polls %llu\n", deepest, (unsigned long long)longest);
}

/* ---- a user interface ---- */

/* Lines from the standard input, numbers in hex but for N:
 *   block PLACE BYTES       the host writes to the parameter block
 *   fen TEXT | bytes BYTES  puts them into memory, and IN to them
 *   log N                   a log with room for so many moves; 0: none
 *   hook                    HOOK is this host
 *   when WHAT N ENTRY       in the next call, once: ENTRY is called by an interrupt before step N or at cycle N, or by the hook
 *                           at the Nth tick, or at the Nth other event. ENTRY 0 with a tick: the hook says to stop.
 *                           ENTRY FFFF: "asks CYCLE", and there the host reads lines, these but call, and
 *     enter ENTRY           calls it, answers "answer A", and reads on
 *     on                    returns to the core
 *     quit                  never does: the command is broken off, with junk in the whole zero page. The call answers "broken"
 *   call ENTRY              answers "event E CYCLE BLOCK" for each but TICK; "answer A" for that of when; and last
 *                           "status A cycles C ticks T gap G stack S known K": the longest time between two ticks of
 *                           a search or take_back; when the first legal move was known; cycles are of the call
 *   read ADDRESS N          N bytes of memory
 *
 * Whatever call and its checks promise of a call of version 1 has to be so here too. In every event but TICK the host uses
 * all of its zero page, and changes it. Every operand that was ever patched holds junk when a command begins, and D is set
 * or not. */
static struct { char what; uint64_t at; int entry; } ui_when;
static struct { uint32_t ticks, events; uint64_t last_tick, gap; bool counts, in_command, asks, interrupts, quits; } ui;
static cpu6502_t ui_before;             /* the interrupt that asks */

static bool ui_lines(bool asked);

static void ui_time_since_tick(void)
{
    if (!cpu.mem[image_start + HOOK + 1] || cpu.mem[image_start + FLAGS_AT] & NO_TICK_FLAG) return;
    if (ui.counts && cpu.cycles - ui.last_tick > ui.gap) ui.gap = cpu.cycles - ui.last_tick;
}

static void print_bytes(uint16_t address, int count)
{
    while (count--) printf("%02x", cpu.mem[address++]);
    putchar('\n');
}

static void ui_return(void)
{
    uint16_t now = during.clock + cpu.cycles / JIFFY;

    cpu.a = during.cancel ? 0x40 : 0;
    during.cancel = 0;
    cpu.x = now;
    cpu.y = now >> 8;
    cpu.status = (cpu.status & (FLAG_I | FLAG_U)) | FLAG_D | (ui.ticks & 1 ? FLAG_C | FLAG_Z : FLAG_N | FLAG_V);
    cpu.pc = pull();
    cpu.pc |= pull() << 8;
    cpu.pc++;
    cpu.cycles += 6;                /* it does nothing but RTS */
    ui.last_tick = cpu.cycles;
}

/* A command of the hook, or of an interrupt that asks. */
static void ui_enter(int entry)
{
    push((HOOK_BACK - 1) >> 8);
    push((HOOK_BACK - 1) & 0xFF);
    cpu.pc = image_start + entry;
    ui.in_command = true;
}

static void ui_ask(void)
{
    if (ui_lines(true)) return;
    ui.asks = false;
    if (ui.quits) return;
    if (!ui.interrupts) {
        ui_return();
        return;
    }
    cpu.a = ui_before.a, cpu.x = ui_before.x, cpu.y = ui_before.y;
    cpu.sp = ui_before.sp, cpu.pc = ui_before.pc, cpu.status = ui_before.status;
    ui.interrupts = false;
}

static void ui_begin_to_ask(void)
{
    ui.asks = true;
    printf("asks %llu\n", (unsigned long long)cpu.cycles);
    fflush(stdout);
    ui_ask();
}

static void ui_hook(void)
{
    int event = cpu.a;
    bool now;

    if ((cpu.status ^ host_flags) & FLAG_I || cpu.status & FLAG_D) fail("the hook gets a wrong I or D");
    if (event == TICK_EVENT) {
        if (entry_now == UI_PONDER && !ui.events) ui.counts = ui.ticks > 0;
        ui_time_since_tick();
        now = ui_when.what == 't' && ++ui.ticks == ui_when.at;
        if (ui_when.what != 't') ui.ticks++;
        for (int i = 0; i < 256; i++)
            if ((i < at.zp || i >= at.zp_end) && cpu.mem[i] != host_zp[i]) fail("a tick finds the host's zero page changed");
    } else {
        ui.events++;
        now = ui_when.what == 'e' && ui.events == ui_when.at;
        if (event == BESTMOVE_EVENT || event == HINT_EVENT) ui_time_since_tick(), ui.counts = false;
        else if (event == THINKING_EVENT) ui.counts = true;
        else if (event == MOVED_EVENT) ui.counts = false;      /* of ponder: the search has ended, and it is as play */
        if (memcmp(cpu.mem, host_zp, sizeof host_zp)) fail("event %d does not find the host's zero page", event);
        for (int i = 0; i < 256; i++) cpu.mem[i] = host_zp[i] = BANKED && i == 1 ? ROMS_IN : chance(256);
        printf("event %d %llu ", event, (unsigned long long)cpu.cycles);
        print_bytes(parameters, 64);
    }
    if (!now) {
        ui_return();
        return;
    }
    ui_when.what = 0;
    if (!ui_when.entry) {
        during.cancel = 1;
        ui_return();
        return;
    }
    if (ui_when.entry == 0xFFFF) ui_begin_to_ask();
    else ui_enter(ui_when.entry);
}

static void ui_call(int entry)
{
    uint8_t lowest = 0xFF, before = 0xFF;       /* as in call */
    uint8_t *mem = cpu.mem;

    for (int i = 0; i < 65536; i++) if (patched[i]) mem[i] = fill;
    memcpy(mem, host_zp, sizeof host_zp);
    cpu.a = cpu.x = cpu.y = fill;
    cpu.status = FLAG_U | host_flags | (chance(2) ? FLAG_D : 0);
    cpu.sp = 0xFF;
    push((CALLER + 2) >> 8);
    push((CALLER + 2) & 0xFF);
    cpu.pc = image_start + entry;
    cpu.cycles = 6;
    entry_now = entry;
    log_start = get(image_start + LOG, 2);
    log_end = log_start + 2 * get(image_start + LOG_MAX, 2);
    log_written = log_start + 2 * get(image_start + LOG_COUNT, 2);
    memset(&ui, 0, sizeof ui);
    ui.last_tick = 6;
    ui.counts = entry == UI_BACK;
    steps = during.known = during.told = 0;
    while (cpu.pc != CALLER + 3) {
        if (ui.quits) {
            for (int i = 0; i < 256; i++) mem[i] = host_zp[i] = BANKED && i == 1 ? ROMS_IN : chance(256);
            printf("broken\n");
            return;
        }
        if (cpu.pc == HOST_HOOK) {
            ui_hook();
            continue;
        }
        if (cpu.pc == HOOK_BACK) {
            printf("answer %d\n", cpu.a);
            fflush(stdout);
            ui.in_command = false;
            if (ui.asks) ui_ask();
            else ui_return();
            if (!ui.interrupts) before = 0xFF;
            continue;
        }
        if (before != 0xFF && cpu.pc == HANDLER + 5) printf("answer %d\n", cpu.a);
        if (tick.every && before == 0xFF && !ui.in_command && cpu.cycles >= tick.next) run_tick();
        if (before == 0xFF && !ui.in_command) steps++;
        if (before == 0xFF && ((ui_when.what == 's' && steps == ui_when.at) || (ui_when.what == 'c' && cpu.cycles >= ui_when.at))) {
            ui_when.what = 0;
            if (ui_when.entry == 0xFFFF) {
                ui_before = cpu;
                interrupt(HOOK_BACK);
                before = ui_before.sp;
                ui.interrupts = true;
                ui_begin_to_ask();
                if (!ui.interrupts) before = 0xFF;
                continue;
            }
            before = cpu.sp;
            put(HANDLER + 3, image_start + ui_when.entry, 2);
            interrupt(HANDLER);
            cpu.cycles += 7;
        }
        at_pc = cpu.pc;
        nmos6502_step(&cpu);
        if (cpu.sp == before) before = 0xFF;
        if (before == 0xFF && !ui.in_command && cpu.sp < lowest) lowest = cpu.sp;
        if (before == 0xFF && !BANKED && (cpu.status ^ host_flags) & FLAG_I) fail("I changes at %s", place(at_pc));
        if (cpu.cycles > 20000000000u) fail("the core does not come back: %s", place(cpu.pc));
    }
    tick.cycles += cpu.cycles;
    tick.next = tick.next > cpu.cycles ? tick.next - cpu.cycles : 0;
    ui_time_since_tick();
    if (cpu.status & FLAG_D || !cpu.a != !!(cpu.status & FLAG_Z)) fail("command %04x returns with flags %02x", entry, cpu.status);
    if (cpu.sp != 0xFF) fail("command %04x leaves the stack at %02x", entry, cpu.sp);
    if (memcmp(mem, host_zp, sizeof host_zp)) fail("command %04x changes the host's zero page", entry);
    if (mem[image_start + STOPPED]) fail("command %04x leaves an order to stop", entry);
    for (int i = the.game_memory; i < the.game_memory + 2; i++) if (mem[i] && cpu.a != BUSY) fail("command %04x leaves %s set", entry, place(i));
    printf("status %d cycles %llu ticks %u gap %llu stack %u known %llu\n", cpu.a, (unsigned long long)cpu.cycles, ui.ticks,
           (unsigned long long)ui.gap, 0xFFu - lowest, (unsigned long long)during.known);
}

/* Until there are no more; or, asked in a call, until one of the three for that. True: a command has to run first. */
static bool ui_lines(bool asked)
{
    char *line = NULL;
    size_t size = 0;
    bool enters = false;

    while (getline(&line, &size, stdin) >= 0) {
        char *rest = strtok(line, "\n");
        char *word = strtok(rest, " ");
        rest = strtok(NULL, "");
        if (!strcmp(word, "hook")) put(image_start + HOOK, HOST_HOOK, 2);
        else if (!strcmp(word, "log")) {
            int room = atoi(rest);
            if (room > LOG_ROOM) fail("the log has %d moves", LOG_ROOM);
            set_log(room ? log_at : 0, room);
        }
        else if (!strcmp(word, "fen")) {
            if (!rest) rest = "";
            size_t length = strlen(rest) + 1;
            memcpy(&cpu.mem[TEXT_END - length], rest, length);
            put(image_start + IN, TEXT_END - length, 2);
        }
        else if (!strcmp(word, "block") || !strcmp(word, "bytes")) {
            uint16_t address = parameters;
            if (*word == 'b' && word[1] == 'l') address += strtol(strtok(rest, " "), &rest, 16), rest = strtok(NULL, "");
            else address = TEXT_END - strlen(rest) / 2, put(image_start + IN, address, 2);
            for (; rest[0] && rest[1]; rest += 2) {
                char digits[3] = { rest[0], rest[1] };
                cpu.mem[address++] = strtol(digits, NULL, 16);
            }
        }
        else if (!strcmp(word, "when")) {
            ui_when.what = *strtok(rest, " ");
            ui_when.at = strtoull(strtok(NULL, " "), NULL, 10);
            ui_when.entry = strtol(strtok(NULL, " "), NULL, 16);
        }
        else if (!asked && !strcmp(word, "call")) {
            ui_call(strtol(rest, NULL, 16));
            ui_when.what = 0;
        }
        else if (!strcmp(word, "read")) {
            uint16_t address = strtol(strtok(rest, " "), NULL, 16);
            print_bytes(address, atoi(strtok(NULL, " ")));
        }
        else if (asked && !strcmp(word, "enter")) {
            ui_enter(strtol(rest, NULL, 16));
            enters = true;
            break;
        }
        else if (asked && (!strcmp(word, "on") || !strcmp(word, "quit"))) {
            ui.quits = *word == 'q';
            break;
        }
        else fail("unknown: %s", word);
        fflush(stdout);
    }
    free(line);
    return enters;
}

int main(int argc, char **argv)
{
    const char *text = getenv("FILL"), *call_text = getenv("CALL"), *flags_text = getenv("FLAGS");
    const char *tick_text = getenv("TICK");
    const char *mode = argc > 2 ? argv[2] : "";

    if (argc != 2 && !(argc == 3 && (!strcmp(mode, "--host") || !strcmp(mode, "--beside") || !strcmp(mode, "--ui")))
        && !(argc == 4 && (!strcmp(mode, "--games") || !strcmp(mode, "--book"))) && !(argc == 5 && (!strcmp(mode, "--compare") || !strcmp(mode, "--fen") || !strcmp(mode, "--reports")))) {
        fprintf(stderr, "usage: core_sim IMAGE [--beside | --host | --ui | --games FILE | --book N | --fen FILE COUNT | --compare|--reports FILE NODES[,NODES...]]\n");
        return 2;
    }
    fill = text ? strtol(text, NULL, 0) : 0xAA;
    read_symbols(argv[1]);
    find_layout();
    find_search();
    load_image(argv[1]);
    for (int i = 0; i < 2; i++) the.last[i] = cpu.mem[the.last_rank[i]];
    install_host();
    if (flags_text) cpu.mem[image_start + FLAGS_AT] = read_integer(flags_text, 0, 255);
    cpu.write_hook = write_byte;
    cpu.read_hook = read_byte;
    during.call_cycles = call_text ? read_integer(call_text, 0, 1000000) : 0;
    tick.every = tick.next = tick_text ? read_integer(tick_text, 0, 1000000) : 0;
    beside = !strcmp(mode, "--beside");
    if (argc == 2 || beside) run_core_protocol();
    else if (!strcmp(mode, "--host")) check_host();
    else if (!strcmp(mode, "--ui")) ui_lines(false);
    else if (!strcmp(mode, "--games")) play_games(argv[3]);
    else if (!strcmp(mode, "--book")) check_book(read_integer(argv[3], 1, 1000000));
    else if (!strcmp(mode, "--fen")) try_texts(argv[3], read_integer(argv[4], 0, 1000000));
    else if (!strcmp(mode, "--reports")) check_file(argv[3], argv[4]);
    else compare(argv[3], argv[4]);
    if (tick.every) fprintf(stderr, "%llu interrupts in %llu cycles\n", (unsigned long long)tick.count,
                             (unsigned long long)tick.cycles);
    return 0;
}
