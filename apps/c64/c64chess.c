/* c64chess.c -- minimal playable Commodore 64 chess front-end for the shared C
 * engine (board.c/movegen.c/eval.c/search_selective.c), compiled with llvm-mos for the
 * real c64 target. This is the FIRST integration proving the engine is usable in
 * a real game on a real 6502 -- a text UI over the same engine the speed campaign
 * optimized. The UI is deliberately tiny; the engine is doing all the chess.
 *
 * Build: tools/build_c64.sh  (mos-c64-clang + the hand-asm overrides).
 * Run:   x64sc chess.prg     (VICE), then play e.g. "e2e4".
 *
 * Portability: nothing here is c64-specific except stdio (KERNAL CHROUT/CHRIN via
 * llvm-mos). The same source builds for Nova once a Nova llvm-mos platform exists.
 */
#include <stdio.h>     /* getchar/putchar (KERNAL-backed); NOT printf (too big) */
#include "board.h"
#include "search.h"
#include "eval.h"
#include "movegen.h"

/* putchar a NUL-terminated string. Used instead of printf/puts so the format
 * machinery (~1-2 KB) never gets linked -- it does not fit alongside the engine
 * in the c64's ~50 KB. */
static void prints(const char *s) { while (*s) putchar(*s++); }

#define START_FEN "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"

/* Strength is an effort deadline, never deliberate move degradation.  Search
 * uses iterative deepening through the maximum safe C64 depth and returns only
 * its last fully completed iteration.  Presets are shared with Nova through
 * search_level_seconds(); custom accepts 1..999 seconds. */
#define ENGINE_DEPTH_MAX 6

/* KERNAL jiffy clock: $A0-$A2 is a 24-bit interrupt-driven counter, with the
 * low 16 bits at $A1/$A2.  Our longest preset is 120 seconds, far below the
 * 16-bit wrap interval.  $02A6 is 0 on NTSC and nonzero on PAL. */
#define C64_JIFFY_MID (*(volatile uint8_t *)0x00A1)
#define C64_JIFFY_LO  (*(volatile uint8_t *)0x00A2)
#define C64_PAL_FLAG  (*(volatile uint8_t *)0x02A6)
static uint16_t search_started;
static uint16_t search_ticks;

static uint16_t c64_jiffy16(void) {
    uint8_t hi1, lo, hi2;
    do {
        hi1 = C64_JIFFY_MID;
        lo = C64_JIFFY_LO;
        hi2 = C64_JIFFY_MID;
    } while (hi1 != hi2);
    return (uint16_t)(((uint16_t)hi1 << 8) | lo);
}

static int c64_search_expired(void) {
    return (uint16_t)(c64_jiffy16() - search_started) >= search_ticks;
}

static void c64_start_search_clock(unsigned seconds) {
    unsigned hz = C64_PAL_FLAG ? 50 : 60;
    search_ticks = (uint16_t)(seconds * hz);
    search_started = c64_jiffy16();
    search_set_budget(0);
    search_set_stop_callback(c64_search_expired, 8);
}

static const char PIECE_CH[7] = { '.', 'P', 'N', 'B', 'R', 'Q', 'K' };

static void print_board(const Board *b) {
    int rank, file;
    putchar('\n');
    for (rank = 7; rank >= 0; rank--) {           /* rank 8 (top) down to 1 */
        putchar('1' + rank);
        putchar(' ');
        for (file = 0; file < 8; file++) {
            int idx = (7 - rank) * 16 + file;     /* 0x88: a8=0 .. h1=119 */
            uint8_t p = b->sq[idx];
            char c = PIECE_CH[p & 7];
            if ((p & 7) && !(p & WHITE_FLAG)) c += 32;   /* black -> lowercase */
            putchar(c);
            putchar(' ');
        }
        putchar('\n');
    }
    putchar(' ');
    putchar(' ');
    for (file = 0; file < 8; file++) { putchar('a' + file); putchar(' '); }
    putchar('\n');
    prints(b->wtm ? "White to move\n" : "Black to move\n");
}

/* Read a move like "e2e4" (or "e7e8q") from the keyboard into buf. Returns the
 * length (4 or 5), or 0 on a blank line / 'q' quit request. */
static int read_move(char *buf) {
    int n = 0, c;
    prints("your move> ");
    for (;;) {
        c = getchar();
        if (c == '\n' || c == '\r' || c == EOF) break;
        if (n < 5) buf[n++] = (char)c;
    }
    buf[n] = 0;
    return n;
}

static unsigned read_custom_seconds(void) {
    unsigned value = 0;
    int c;
    prints("seconds 1-999? ");
    for (;;) {
        c = getchar();
        if (c == '\n' || c == '\r' || c == EOF) break;
        if (c >= '0' && c <= '9' && value < 1000)
            value = value * 10 + (unsigned)(c - '0');
    }
    if (value < 1) value = 5;
    if (value > 999) value = 999;
    return value;
}

/* 1..4 select the shared presets; C accepts an exact wall-clock budget. */
static unsigned read_effort_seconds(void) {
    int c, choice;
    unsigned seconds = search_level_seconds(SEARCH_LEVEL_EASY);
    prints("level: 1 easy 5s, 2 medium 15s, 3 hard 45s, 4 expert 120s, c custom? ");
    c = getchar();
    choice = c;
    if (c >= '1' && c <= '4') seconds = search_level_seconds((unsigned)(c - '1'));
    while (c != '\n' && c != '\r' && c != EOF) c = getchar();   /* drain line */
    return (choice == 'c' || choice == 'C') ? read_custom_seconds() : seconds;
}

int main(void) {
    Board b;
    Undo u;
    char buf[8];
    SearchInfo info;
    unsigned engine_seconds;

    eval_reset_weights();
    search_reset_config();
    board_from_fen(&b, START_FEN);

    prints("CAISSA -- native C engine on 6502\n");
    prints("enter moves like e2e4, q to quit\n");
    engine_seconds = read_effort_seconds();

    for (;;) {
        print_board(&b);

        if (!board_any_legal_move(&b)) {
            prints(in_check(&b) ? "checkmate.\n" : "stalemate.\n");
            break;
        }

        /* ---- human (White) ---- */
        {
            Move m;
            int len = read_move(buf);
            if (len == 0 || buf[0] == 'q') { prints("bye\n"); break; }
            if (move_from_uci(&b, buf, &m) != 0) {
                prints("illegal move, try again\n");
                continue;
            }
            make_move(&b, m, &u);
        }

        print_board(&b);
        if (!board_any_legal_move(&b)) {
            prints(in_check(&b) ? "you win -- checkmate.\n" : "stalemate.\n");
            break;
        }

        /* ---- engine (Black) ---- */
        {
            char uci[6];
            Move m;
            hash_t hist[1];
            hist[0] = b.hash;
            prints("thinking...\n");
            c64_start_search_clock(engine_seconds);
            m = search_bestmove(&b, ENGINE_DEPTH_MAX, hist, 1, &info);
            search_clear_limits();
            move_to_uci(m, uci);
            prints("engine plays ");
            prints(uci);
            putchar('\n');
            make_move(&b, m, &u);
        }
    }
    return 0;
}
