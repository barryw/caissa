/* A plain game of chess on the Caissa engine, for the C64: `make run` starts it in VICE.
 *
 * It shows how little a program needs to play chess with the engine: a hook that draws what the engine tells, and a loop
 * that gives it commands. The game itself knows no rule of chess. docs/EMBEDDING.md describes the interface.
 *
 * Memory: this program and its variables from $0801 to $1FFF, the engine from $2000 to $9FFF, the stack of the compiler
 * from $CFFF down. build/6502/chess.prg has program and engine in one piece.
 *
 * It has to be built with -mlto-zp=0: the engine works in the zero page, and what `tick` uses may not lie there. */
#include <c64.h>
#include <cbm.h>
#include <stdint.h>

#include "caissa_core.h"

#define SCREEN   ((uint8_t *)0x0400)
#define COLOURS  ((uint8_t *)0xD800)
#define JIFFIES  (*(volatile uint16_t *)0xA1)       /* of the KERNAL's clock, 60 a second; high byte first */
/* The low byte of the vector of RESTORE. The KERNAL (901227-03) has it at $FE47, and at $FEC1 an RTI. */
#define NMI_LOW  (*(volatile uint8_t *)0x0318)
#define RTI_LOW  0xC1

enum { RETURN = 13, DELETE = 20 };
enum { HUMAN, COMPUTER };
/* Where things are on the screen. */
enum { PANEL = 27, PLAYERS = 3, LEVEL = 7, LAST = 10, BEST = 13, STATE = 19, MESSAGE, PROMPT, HELP = 23 };

/* ---- what runs in the middle of a search ---- */

/* `tick` is in assembly, and these are its variables. */
__attribute__((used)) volatile uint8_t wish;        /* a key that ended the search, for the loop in main */
__attribute__((used)) volatile uint16_t began, limit;       /* of this search, in jiffies */

/* The engine calls it with the number of an event in A. The tick is like an interrupt: it may not touch the engine's zero
 * page, and so not be in C. It ends the search with an answer that is not 0, when the time is up or SPACE has been
 * pressed, and the move is played. After one of the keys for something else, 1 to 9 without the hint, it cancels it. */
void hook(void);
#define TEXT_OF(x) #x
#define TEXT(x) TEXT_OF(x)
__asm__(
    "        .text\n"
    "hook:   tax\n"
    "        beq tick\n"
    "        jmp heard\n"                       /* all else is in C */
    "tick:   lda 0xC6\n"                        /* how many keys wait */
    "        beq 2f\n"
    "        jsr 0xFFE4\n"                      /* GETIN: the first of them. The KERNAL needs nothing from $02 to $8F for it */
    "        cmp #0x20\n"
    "        beq 3f\n"
    "        cmp #0x31\n"
    "        bcc 2f\n"
    "        cmp #0x3A\n"
    "        bcs 2f\n"
    "        cmp #0x34\n"
    "        beq 2f\n"
    "        sta wish\n"
    "        jmp " TEXT(CAISSA_BASE) "+" TEXT(CAISSA_CANCEL) "\n"       /* answers 0 */
    "2:      ldy 0xA1\n"
    "        lda 0xA2\n"
    "        cpy 0xA1\n"
    "        bne 2b\n"
    "        sec\n"
    "        sbc began\n"
    "        tax\n"
    "        tya\n"
    "        sbc began+1\n"
    "        cpx limit\n"
    "        sbc limit+1\n"
    "        lda #0\n"
    "        rol\n"                             /* 1 if the limit is reached */
    "        rts\n"
    "3:      rts\n");

/* ---- the screen ---- */

/* The VIC shows 64 characters on four backgrounds: bits 6 and 7 of a cell choose one. */
enum { TEXT_CELL = 0x00, LIGHT_SQUARE = 0x40, DARK_SQUARE = 0x80, CURSOR = 0xC0 };

static uint8_t *out, *line_end;

static void at(uint8_t row, uint8_t column)
{
    out = SCREEN + 40 * row;
    line_end = out + 40;
    out += column;
}

static void put(char c)
{
    if (out < line_end) *out++ = c < 0x40 ? c : c & 0x1F;       /* from ASCII, small letters or capitals */
}

static void print(const char *text)
{
    while (*text) put(*text++);
}

static void print_number(uint16_t number)
{
    if (number >= 10) print_number(number / 10);
    put('0' + number % 10);
}

static void clear_line(void)
{
    while (out < line_end) *out++ = ' ';
}

static void print_at(uint8_t row, uint8_t column, const char *text)
{
    at(row, column);
    print(text);
    clear_line();
}

static void print_move(void)
{
    caissa_write_text();                        /* the move of the event, as E7E8Q; one of the calls that a hook may make */
    print((const char *)CAISSA->text);
}

static void draw_square(uint8_t square)
{
    uint8_t rank = square >> 4, file = square & 7, piece = caissa_piece_at(square);
    uint8_t shade = (rank + file) & 1 ? LIGHT_SQUARE : DARK_SQUARE;
    uint16_t cell = 40 * (1 + 2 * (7 - rank)) + 2 + 3 * file;

    for (uint8_t i = 0; i < 3; i++) SCREEN[cell + i] = SCREEN[cell + 40 + i] = shade | ' ';
    SCREEN[cell + 1] = shade | (" PNBRQK"[piece & 7] & 0x3F);
    COLOURS[cell + 1] = piece & CAISSA_BLACK ? COLOR_BLACK : COLOR_WHITE;
}

static const char *const SIDES[] = { "WHITE", "BLACK" };

/* ---- what the engine tells ---- */

static void show_move(uint8_t taken_back)
{
    uint16_t number = CAISSA->number;

    draw_square(CAISSA->from);
    draw_square(CAISSA->to);
    if (CAISSA->taken_at != CAISSA_NONE) draw_square(CAISSA->taken_at);     /* not `to` when a pawn is taken en passant */
    if (CAISSA->rook_from != CAISSA_NONE) {                                 /* castling */
        draw_square(CAISSA->rook_from);
        draw_square(CAISSA->rook_to);
    }
    print_at(LAST, PANEL, taken_back ? "TAKEN BACK" : "LAST MOVE");
    at(LAST + 1, PANEL + 1);
    if (!taken_back) {
        print_number((number + 1) / 2);
        print(number & 1 ? "." : "...");
    }
    print_move();
    clear_line();
}

/* The best move so far, its score for the side that moves, and how deep the search has looked. */
static void show_best(void)
{
    int16_t score = CAISSA->score;
    uint16_t size = score < 0 ? -score : score;

    print_at(BEST, PANEL, "ITS BEST MOVE");
    at(BEST + 1, PANEL + 1);
    print_move();
    clear_line();
    at(BEST + 2, PANEL + 1);
    if (size > 29000) {
        print(score < 0 ? "MATED IN " : "MATE IN ");
        print_number((30000 - size + 1) / 2);
    } else {
        put(score < 0 ? '-' : '+');
        print_number(size / 100);
        put('.');
        put('0' + size / 10 % 10);
        put('0' + size % 10);
    }
    clear_line();
    at(BEST + 3, PANEL + 1);
    print("DEPTH ");
    print_number(CAISSA->depth_done);
    clear_line();
}

static void show_end(void)
{
    static const char *const DRAWS[] = { "STALEMATE", "POSITION THREE TIMES", "FIFTY MOVES, NO PROGRESS", "NOBODY CAN MATE" };
    uint8_t loser = CAISSA->result == CAISSA_WHITE_WON;

    at(STATE, 0);
    if (CAISSA->result == CAISSA_DRAWN) {
        print("DRAW: ");
        print(DRAWS[CAISSA->game_state - CAISSA_STALEMATE]);
    } else {
        print(SIDES[!loser]);
        print(" WINS: ");
        if (CAISSA->game_state == CAISSA_RESIGNED) {
            print(SIDES[loser]);
            print(" RESIGNS");
        } else {
            print("CHECKMATE");
        }
    }
    clear_line();
}

__attribute__((used)) void heard(uint8_t event)
{
    switch (event) {
    case CAISSA_EVENT_POSITION:
        for (uint8_t square = 0; square < 0x80; square++)
            if (!(square & 0x88)) draw_square(square);
        print_at(LAST, PANEL, "LAST MOVE");
        for (uint8_t row = LAST + 1; row <= BEST + 3; row++) print_at(row, PANEL, "");
        break;
    case CAISSA_EVENT_MOVE:
    case CAISSA_EVENT_UNMOVE:
        show_move(event == CAISSA_EVENT_UNMOVE);
        break;
    case CAISSA_EVENT_INFO:
    case CAISSA_EVENT_BESTMOVE:
        show_best();
        break;
    case CAISSA_EVENT_HINT:
        if (CAISSA->why == CAISSA_WHY_CANCEL) break;
        show_best();
        at(MESSAGE, 0);
        print("HINT: ");
        print_move();
        clear_line();
        break;
    case CAISSA_EVENT_TURN:
        at(STATE, 0);
        print(SIDES[CAISSA->side != 0]);
        print(" TO MOVE");
        if (CAISSA->game_state == CAISSA_CHECK) print(": CHECK!");
        clear_line();
        break;
    case CAISSA_EVENT_GAMEOVER:
        show_end();
        break;
    case CAISSA_EVENT_REFUSED:
        if (CAISSA->status == CAISSA_GAME_IS_OVER) print_at(MESSAGE, 0, "THE GAME IS OVER");
        if (CAISSA->status == CAISSA_NO_TAKE_BACK) print_at(MESSAGE, 0, "NOTHING TO TAKE BACK");
        if (CAISSA->status == CAISSA_WHICH_PIECE) print_at(MESSAGE, 0, "WHICH PIECE? ADD Q, R, B OR N");
        break;
    }
}

/* ---- the game ---- */

static const uint8_t SECONDS[] = { 1, 5, 15, 30, 60, 120 };

static uint8_t player[2] = { HUMAN, COMPUTER };     /* White, Black: the engine does not ask who plays */
static uint8_t level = 1;
static char line[6];                                /* what is typed, and a 0 */
static uint8_t length;
static uint16_t game[600];                          /* the moves, for taking back */

static uint8_t plays(uint8_t side)
{
    return player[side != 0];
}

static void show_settings(void)
{
    for (uint8_t i = 0; i < 2; i++) print_at(PLAYERS + 1 + 2 * i, PANEL + 1, player[i] == HUMAN ? "HUMAN" : "COMPUTER");
    at(LEVEL + 1, PANEL + 1);
    print_number(SECONDS[level]);
    print(level ? " SECONDS" : " SECOND");
    clear_line();
}

static void show_prompt(void)
{
    at(PROMPT, 0);
    if (CAISSA->result) {
        print("9: NEW GAME. 5: TAKE THE LAST MOVE BACK");
    } else {
        print("MOVE (LIKE E2E4, THEN RETURN): ");
        print(line);
        *out++ = CURSOR | ' ';
    }
    clear_line();
}

/* Lets the engine think as long as the level says, or until a key ends it: see `hook`. */
static void think(uint8_t (*command)(void), const char *what)
{
    uint16_t now;

    print_at(PROMPT, 0, what);
    do now = JIFFIES; while (now != JIFFIES);
    began = now << 8 | now >> 8;
    limit = 60 * SECONDS[level];
    command();
}

static void set_line(uint8_t new_length)
{
    length = new_length;
    line[length] = 0;
}

static void enter_move(void)
{
    uint8_t status;

    if (!length) return;
    for (uint8_t i = 0; i <= length; i++) CAISSA->text[i] = line[i];
    if (caissa_read_text()) {
        at(MESSAGE, 0);
        print(line);
        print(" IS NO MOVE. TYPE E2E4 OR E7E8Q");
    } else {
        status = caissa_play(CAISSA->from, CAISSA->to, CAISSA->promotion);
        if (status == CAISSA_WHICH_PIECE) return;       /* the line stays, and the player adds it */
        if (status == CAISSA_BAD_MOVE) {
            at(MESSAGE, 0);
            print(line);
            print(" IS NOT A LEGAL MOVE");
        }
    }
    set_line(0);
}

/* Letters are moves, and digits on an empty line are for all the rest. */
static void obey(uint8_t key)
{
    uint8_t loser;

    key &= 0x7F;                                        /* the same with SHIFT */
    if (key > ' ' && key <= 'Z' && (length || key >= 'A')) {
        if (length < sizeof line - 1) {
            line[length] = key;
            set_line(length + 1);
        }
        return;
    }
    if (key == DELETE && length) set_line(length - 1);
    if (length && key != RETURN) return;
    print_at(MESSAGE, 0, "");
    switch (key) {
    case RETURN:
        enter_move();
        break;
    case '1':
    case '2':
        player[key - '1'] ^= HUMAN ^ COMPUTER;
        show_settings();
        break;
    case '3':
        level = (level + 1) % sizeof SECONDS;
        show_settings();
        break;
    case '4':
        if (!CAISSA->result) think(caissa_hint, "LOOKING FOR A HINT. SPACE: AT ONCE");
        break;
    case '5':                                           /* against the computer its move, too */
        while (!caissa_back() && plays(CAISSA->side) == COMPUTER && plays(CAISSA->side ^ CAISSA_BLACK) == HUMAN) ;
        break;
    case '6':                                           /* a human does, also while the computer thinks */
        loser = CAISSA->side;
        if (plays(loser) == COMPUTER) loser ^= CAISSA_BLACK;
        if (plays(loser) == HUMAN) caissa_resign(loser);
        break;
    case '9':
        caissa_new_game();
        break;
    }
}

static void draw_frame(void)
{
    VIC.bordercolor = VIC.bgcolor0 = COLOR_BLACK;
    VIC.bgcolor1 = COLOR_GRAY2;                         /* light squares, dark squares, cursor */
    VIC.bgcolor2 = COLOR_ORANGE;
    VIC.bgcolor3 = COLOR_GRAY3;
    VIC.ctrl1 |= 0x40;
    VIC.addr = 0x15;                                    /* capitals, screen at $0400 */
    for (uint16_t i = 0; i < 1000; i++) {
        SCREEN[i] = ' ';
        COLOURS[i] = i / 40 == STATE ? COLOR_WHITE : i / 40 == MESSAGE ? COLOR_YELLOW : COLOR_GRAY3;
    }
    for (uint8_t i = 0; i < 8; i++) {
        SCREEN[40 * (1 + 2 * i)] = '8' - i;
        SCREEN[40 * 17 + 3 + 3 * i] = 1 + i;            /* A to H */
    }
    print_at(1, PANEL, "CAISSA");
    print_at(PLAYERS, PANEL, "1 WHITE");
    print_at(PLAYERS + 2, PANEL, "2 BLACK");
    print_at(LEVEL, PANEL, "3 LEVEL");
    print_at(HELP, 0, "KEYS 1 2 3 CHANGE PLAYERS AND LEVEL");
    print_at(HELP + 1, 0, "4 HINT 5 TAKE BACK 6 RESIGN 9 NEW GAME");
}

int main(void)
{
    /* RUN/STOP with RESTORE would go to BASIC, which is switched out. To come back here by CAISSA_RESET is possible, but
     * the game would be lost if the engine was thinking. So RESTORE does nothing. */
    NMI_LOW = RTI_LOW;
    draw_frame();
    show_settings();
    CAISSA->hook = hook;
    CAISSA->log = game;
    CAISSA->log_max = sizeof game / sizeof *game;
    CAISSA->flags = CAISSA->jiffies = CAISSA->nodes = CAISSA->depth = 0;     /* `tick` ends every search */
    caissa_new_game();
    for (;;) {
        uint8_t key = wish;

        wish = 0;
        if (key) {
            obey(key);
        } else if (!CAISSA->result && plays(CAISSA->side) == COMPUTER) {
            think(caissa_go, "THE COMPUTER THINKS. SPACE: MOVE NOW");
        } else {
            show_prompt();
            while (!(key = cbm_k_getin())) ;
            obey(key);
        }
    }
}
