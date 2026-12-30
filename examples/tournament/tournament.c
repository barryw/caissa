/* Caissa for a tournament that is played by hand, and something to watch while it thinks: main lines, scores, depth, what it
 * tries at this moment, both clocks, and whether it had expected the move. docs/TOURNAMENT.md is for who sits before it.
 * `make tournament` makes the disk.
 *
 * Memory: a board and the graph from $0334, 500 bytes for colours at $0400 and the main lines behind them, the stack of the compiler from $07FF down, this program and its variables from $0801 to $43FF, the engine with its
 * book to $ABFF, its memory and table to $CBFF, the moves of the game to $CFFF. BASIC is switched out. The screen, the list
 * of the moves and the characters are in the RAM under the KERNAL, where the processor only writes and the VIC reads. The
 * engine's zero page begins at $22, so that $02 to $21 stay the compiler's: therefore the hook is in C here, the tick too.
 * It has to be built with -mlto-zp=0.
 *
 * With a table of 12 KB, which only the engine without a network has room for, the moves are before it, from $BC00, and it is
 * from $C000 to $DFFF and from $F000 to $FFFF, under the I/O and the KERNAL. */
#include <c64.h>
#include <cbm.h>
#include <stdint.h>

#include "caissa_core.h"
#include "places.h"

#define BYTE(address) (*(volatile uint8_t *)(address))
#include "line.h"

#define SCREEN  ((uint8_t *)0xE000)
#define COLOURS ((uint8_t *)0xD800)
#define LIST    ((uint8_t *)0xE400)
#define CHARS   ((uint8_t *)0xE800)
#define LOG     ((uint16_t *)(TT_KB == 12 ? 0xBC00 : 0xCC00))
#define LOG_MAX 512
#define KEPT    ((uint8_t *)0x0400)      /* the colours of the screen while the list is shown, two in a byte */
#define SECOND  60                      /* jiffies: the KERNAL's clock goes by a timer, also in a faster C64 */
#define DAY     5184000UL               /* where that clock begins again */

enum { RETURN = 13, DELETE = 20, SPACE = 32, F1 = 0x85, F3, F5, F7 };
enum { BLACK = 0, WHITE, RED, CYAN, PURPLE, GREEN, BLUE, YELLOW, ORANGE, BROWN, PINK, GREY1, GREY2, LIGHT_GREEN, LIGHT_BLUE, GREY3 };
enum { PANEL = 20, NOW = 11, LINES = 13, LINE_ROWS = 5, GRAPH = 19, SAYS = 21, MESSAGE, PROMPT, KEYS };     /* rows */

/* ---- the screen ---- */

static uint8_t *page = SCREEN;
static uint16_t cell, line_end;
static uint8_t tint = GREY3, reverse, list_shown;

static void at(uint8_t row, uint8_t column)
{
    cell = 40 * row;
    line_end = cell + 40;
    cell += column;
}

static void put(char c)                 /* from ASCII to the character set with small letters */
{
    if (cell >= line_end) return;
    page[cell] = ((c & 0x60) == 0x60 ? c & 0x1F : c) | reverse;
    if (!list_shown) COLOURS[cell] = tint;
    cell++;
}

static void print(const char *text) { while (*text) put(*text++); }
static void to_column(uint8_t column) { for (uint16_t end = line_end - 40 + column; cell < end; ) put(' '); }
static void clear_line(void) { while (cell < line_end) put(' '); }

static void print_at(uint8_t row, uint8_t column, uint8_t colour, const char *text)
{
    at(row, column);
    tint = colour;
    print(text);
    clear_line();
}

/* `width` characters at least, with `fill` before the number. By subtraction: there is no division in a 6502. */
static void print_number(uint32_t number, uint8_t width, char fill)
{
    static const uint32_t TENS[] = { 1000000, 100000, 10000, 1000, 100, 10, 1 };
    uint8_t begun = 0;

    for (uint8_t i = 0; i < 7; i++) {
        char digit = '0';
        while (number >= TENS[i]) { number -= TENS[i]; digit++; }
        if (digit != '0' || i == 6) begun = 1;
        if (begun) put(digit); else if (7 - i <= width) put(fill);
    }
}

static void print_time(int32_t jiffies, uint8_t hours)      /* h:mm:ss or mmm:ss */
{
    uint8_t h = 0, second = 0;
    uint16_t m = 0;

    if (jiffies < 0) { jiffies = -jiffies; put('-'); } else put(' ');
    if (hours) {
        while (jiffies >= 3600L * SECOND) { jiffies -= 3600L * SECOND; h++; }
        print_number(h, 1, ' ');
        put(':');
    }
    while (jiffies >= 60 * SECOND) { jiffies -= 60 * SECOND; m++; }
    print_number(m, 2, hours ? '0' : ' ');
    put(':');
    for (uint16_t rest = jiffies; rest >= SECOND; rest -= SECOND) second++;
    print_number(second, 2, '0');
}

static void print_score(int16_t score)      /* six characters */
{
    uint16_t size = score < 0 ? -score : score;
    uint8_t pawns = 0;

    if (size > 20000) {
        print(score < 0 ? "-Mat" : "+Mat");
        print_number((uint16_t)(CAISSA_MATE + 1 - size) >> 1, 2, ' ');
        return;
    }
    while (size >= 100) { size -= 100; pawns++; }
    if (pawns < 10) put(' ');
    put(score < 0 ? '-' : '+');
    print_number(pawns, 1, ' ');
    put('.');
    print_number(size, 2, '0');
}

/* ---- the settings ---- */

static const struct { const char *name; uint16_t seconds; } LEVELS[] = {
    { "40 moves in 2 hours", 0 }, { "3 minutes a move", 180 }, { "1 minute a move", 60 }, { "30 seconds a move", 30 },
    { "10 seconds a move", 10 } };
static uint8_t level, brain = 1, book = 1, mine = CAISSA_BLACK;     /* mine: the side that the engine plays */

/* ---- the game as the screen has it ---- */

static struct board game, scratch;      /* game: with the moves that have been made, also one that the engine will play later */
static uint16_t played;                 /* half-moves in it */
static uint8_t last_from = CAISSA_NONE, last_to = CAISSA_NONE;

enum { PIECES = 0x59 };                 /* before the characters of the pieces, from pawn to king */

static void draw_square(uint8_t square)
{
    uint8_t rank = square >> 4, file = square & 7, piece = game.piece[square];
    uint8_t marked = square == last_from || square == last_to;

    at(8 - rank, 2 + 2 * file);
    tint = marked ? YELLOW : piece & 8 ? ORANGE : piece ? WHITE : GREY1;
    put(piece ? PIECES + (piece & 7) : (rank + file) & 1 ? '.' : ':');
}

static void draw_board(void)
{
    for (uint8_t square = 0; square < 0x78; square++) if (!(square & 0x88)) draw_square(square);
}

static void put_square(uint8_t square)
{
    put('a' + (square & 7));
    put('1' + (square >> 4));
}

/* As in a book, but without a file or rank where two pieces could go: Bb5, exd4, O-O. */
static void print_move(const struct board *b, uint16_t move)
{
    uint8_t from = (uint8_t)move & 0x77, code = move >> 8, to = code & 0x77, type = b->piece[from] & 7;

    if (type == 6 && ((to - from) & 0xFF) == 2) { print("O-O"); return; }
    if (type == 6 && ((from - to) & 0xFF) == 2) { print("O-O-O"); return; }
    if (type > 1) put(" PNBRQK"[type]);
    if (b->piece[to] || (type == 1 && ((from ^ to) & 7))) {
        if (type == 1) put('a' + (from & 7));
        put('x');
    }
    put_square(to);
    if (type == 1 && ((to & 0x70) == 0 || (to & 0x70) == 0x70)) {
        code &= 0x88;
        put(code == 0 ? 'Q' : code == CAISSA_ROOK ? 'R' : code == CAISSA_BISHOP ? 'B' : 'N');
    }
}

/* So many moves from scratch, which changes. One that does not fit is left out, and all after it. */
static void print_moves(const uint16_t *moves, uint8_t count)
{
    for (uint8_t i = 0; i < count; i++) {
        if (cell + 6 > line_end) break;
        print_move(&scratch, moves[i]);
        put(' ');
        line_play(&scratch, moves[i]);
    }
    clear_line();
}

static void set_up(void)
{
    static const uint8_t RANK[] = { 4, 2, 3, 5, 6, 3, 2, 4 };

    for (uint8_t i = 0; i < 128; i++) game.piece[i] = 0;
    for (uint8_t i = 0; i < 8; i++) {
        game.piece[i] = RANK[i];
        game.piece[0x10 + i] = 1;
        game.piece[0x60 + i] = 9;
        game.piece[0x70 + i] = RANK[i] | 8;
    }
    game.castle = 15;
    game.side = 0;
    played = 0;
    last_from = last_to = CAISSA_NONE;
}

static void draw_list(void);

static void show_played(uint16_t move)      /* one more */
{
    line_play(&game, move);
    played++;
    last_from = move;
    last_to = CAISSA_TO(move);
    draw_board();
    if (list_shown) draw_list();
}

/* The game as the engine has it: after a move taken back, or one that it was told of and did not play. */
static void show_game(void)
{
    set_up();
    for (uint16_t i = 0; i < CAISSA->number; i++) {
        line_play(&game, LOG[i]);
        last_from = LOG[i];
        last_to = CAISSA_TO(LOG[i]);
    }
    played = CAISSA->number;
    draw_board();
    if (list_shown) draw_list();
}

/* The moves with both squares, as one reads them to type them elsewhere: the last 66 of each side. */
static void draw_list(void)
{
    uint16_t first = 0;

    page = LIST;
    for (uint16_t i = 0; i < 1000; i++) LIST[i] = ' ';
    at(0, 0);
    print("The moves of the game");
    while (played > first + 132) first += 6;
    for (uint16_t i = first; i < played; i++) {
        uint16_t move = i < CAISSA->number ? LOG[i] : last_from | (uint16_t)last_to << 8;
        uint8_t n = i - first, column = 0;
        while (n >= 44) { n -= 44; column += 13; }
        at(2 + n / 2, column + (n & 1 ? 8 : 0));
        if (!(n & 1)) print_number((i >> 1) + 1, 3, ' ');
        put(' ');
        put_square((uint8_t)move & 0x77);
        put_square(CAISSA_TO(move));
    }
    print_at(24, 0, GREY3, "F5: back to the game");
    page = SCREEN;
}


/* ---- the clocks ---- */

static uint32_t spent[2];               /* jiffies of each side in this game */
static uint32_t mark;                   /* when they were last added up */
static uint8_t running;                 /* whose clock goes: 0, 1, or 2 for none */
static uint8_t warned;

static uint32_t jiffies(void)
{
    uint8_t high, middle, low;

    do { high = BYTE(0xA0); middle = BYTE(0xA1); low = BYTE(0xA2); } while (middle != BYTE(0xA1) || high != BYTE(0xA0));
    return (uint32_t)high << 16 | (uint16_t)(middle << 8 | low);
}

static uint16_t clocks_go(void)         /* returns what has passed since the last time */
{
    uint32_t now = jiffies(), passed = now >= mark ? now - mark : now + DAY - mark;

    mark = now;
    if (running < 2) spent[running] += passed;
    return passed;
}

static uint8_t moves_of(uint8_t black) { return (uint16_t)(played + !black) >> 1; }

/* 40 moves in 2 hours, and then 40 more in 2 hours each time. */
static int32_t left(uint8_t black)
{
    uint8_t moves = moves_of(black);
    int32_t budget = 7200L * SECOND;

    while (moves >= 40) { moves -= 40; budget += 7200L * SECOND; }
    return budget - spent[black];
}
static uint8_t moves_to_go(uint8_t black)
{
    uint8_t moves = moves_of(black);

    while (moves >= 40) moves -= 40;
    return 40 - moves;
}

static void message(uint8_t colour, const char *text) { print_at(MESSAGE, 0, colour, text); }

static void show_clocks(void)
{
    for (uint8_t black = 0; black < 2; black++) {
        int32_t shown = level ? (int32_t)spent[black] : left(black);

        at(2 + 2 * black, PANEL);
        reverse = running == black ? 0x80 : 0;
        tint = shown < 0 ? RED : running == black ? LIGHT_GREEN : GREY3;
        print_time(shown, 1);
        put(' ');
        reverse = 0;
        tint = GREY3;
        if (!level) {
            put(' ');
            print_number(moves_to_go(black), 2, ' ');
            print(" to go");
        }
        clear_line();
        if (shown < 0 && !(warned & (1 << black))) {
            warned |= 1 << black;
            message(RED, black ? "Black is over the time. The game goes on" : "White is over the time. The game goes on");
        }
    }
}

/* ---- what there is to watch ---- */

enum { NOTHING, THINKS, PONDERS, HINTS };
static uint8_t mode;                    /* what the engine does */
static uint8_t hit;                     /* the other's move was the one expected; the engine has not played it yet */
static uint16_t guess;                  /* while it ponders: the move that is on the engine's board */
static uint32_t searched, own;          /* jiffies of this search, and those that count as its move */
static uint32_t nodes;
static uint8_t shown_depth, rows, beat;
static uint16_t shown_best;
static int16_t shown_score;

struct entry { uint8_t depth, fresh, count; int16_t score; uint32_t time; uint16_t line[6]; };
#define row ((struct entry *)(KEPT + 500))         /* LINE_ROWS of them */
#define before (*(struct board *)0x0334)        /* the position that the rows begin from, in the buffer for tapes */

static void clear_search(void)
{
    shown_depth = rows = 0;
    shown_best = 0;
    searched = own = 0;
    nodes = 0;
    for (uint8_t i = 0; i < LINE_ROWS; i++) print_at(LINES + i, 0, GREY3, "");
    for (uint8_t i = 7; i < 11; i++) print_at(i, PANEL, GREY3, "");
}

static void draw_row(uint8_t i)
{
    struct entry *r = &row[i];

    at(LINES + i, 0);
    tint = r->fresh ? YELLOW : i ? GREY2 : WHITE;
    print_number(r->depth, 2, ' ');
    put(' ');
    print_score(r->score);
    put(' ');
    print_time(r->time, 0);
    put(r->fresh ? '*' : ' ');
    scratch = before;
    print_moves(r->line, r->count);
}

/* The engine has another best move, or has looked deeper: a new line, above the others. */
static void note(void)
{
    uint8_t depth = CAISSA->depth_done;
    uint16_t best = CAISSA->best;

    if (!depth || !best || (depth == shown_depth && best == shown_best)) return;
    for (uint8_t i = LINE_ROWS - 1; i; i--) row[i] = row[i - 1];
    if (rows < LINE_ROWS) rows++;
    before = game;
    if (mode == PONDERS) line_play(&before, guess);
    scratch = before;
    row[0].count = line_read(&scratch, best, row[0].line, 6);
    row[0].depth = depth;
    row[0].fresh = shown_best && best != shown_best;
    row[0].score = mode == HINTS ? -CAISSA->score : CAISSA->score;      /* always as the engine's side sees it */
    row[0].time = searched;
    shown_depth = depth;
    shown_best = best;
    shown_score = row[0].score;
    for (uint8_t i = 0; i < rows; i++) draw_row(i);

    at(7, PANEL);
    tint = row[0].fresh ? YELLOW : WHITE;
    print(mode == HINTS ? "You: " : "Best ");
    scratch = before;
    print_move(&scratch, best);
    to_column(PANEL + 13);
    print_score(shown_score);
    print_at(8, PANEL, GREY3, "Depth");
    at(8, PANEL + 11);
    print_number(depth, 8, ' ');
}

/* There is one memory for colours, but two screens. */
static void toggle_list(void)
{
    if (!list_shown) {
        list_shown = 1;
        for (uint16_t i = 0; i < 500; i++) {
            KEPT[i] = (COLOURS[2 * i] & 15) | COLOURS[2 * i + 1] << 4;
            COLOURS[2 * i] = COLOURS[2 * i + 1] = GREY3;
        }
        draw_list();
        VIC.addr = 0x9A;
    } else {
        list_shown = 0;
        VIC.addr = 0x8A;
        for (uint16_t i = 0; i < 500; i++) {
            COLOURS[2 * i] = KEPT[i];
            COLOURS[2 * i + 1] = KEPT[i] >> 4;
        }
        draw_board();                   /* it may have changed */
        for (uint8_t i = 0; i < rows; i++) draw_row(i);
    }
}

static void show_count(void)
{
    uint32_t seconds = searched / SECOND;

    tint = GREY3;
    at(9, PANEL);
    print("Positions");
    to_column(PANEL + 12);
    print_number(nodes, 7, ' ');
    at(10, PANEL);
    print("a second");
    to_column(PANEL + 12);
    print_number(seconds ? nodes / seconds : 0, 7, ' ');
}

/* What stands on the engine's board at this moment: the moves that it has made on it, one after the other. */
static void show_now(void)
{
    uint8_t deep = BYTE(PLACE_ply);
    uint16_t moves[8];

    if (!deep || deep > 32) return;
    if (deep > 8) deep = 8;
    for (uint8_t i = 0; i < deep; i++) {
        moves[i] = BYTE(PLACE_undo_from + i) | (uint16_t)BYTE(PLACE_undo_to + i) << 8;
        if (!moves[i]) { deep = i; break; }         /* it lets a side pass, to see what threatens */
    }
    if (!deep) return;
    scratch = game;
    if (mode == PONDERS) line_play(&scratch, guess);
    at(NOW, 0);
    tint = CYAN;
    print("Tries ");
    print_moves(moves, deep);
}

/* The score after each of its moves, a column for each. Eight steps up and eight down. */
#define graph ((int8_t *)(0x0334 + sizeof(struct board)))       /* 36 bytes, in the buffer for tapes, too */
static uint8_t graphs;

static void draw_graph(void)
{
    static const uint8_t UP[] = { ' ', 0x64, 0x6F, 0x79, 0x62, 0xF8, 0xF7, 0xE3, 0xA0 };

    for (uint8_t i = 0; i < 36; i++) {
        int8_t bar = i < graphs ? graph[i] : 0;
        uint16_t place = 40 * GRAPH + 4 + i;

        SCREEN[place] = bar > 0 ? UP[bar] : i < graphs && !bar ? 0x64 : ' ';
        /* Down from the line: the same signs, inverted. */
        SCREEN[place + 40] = bar < 0 ? UP[8 + bar] ^ 0x80 : ' ';
    }
}

static void add_to_graph(int16_t score)
{
    static const int16_t STEPS[] = { 15, 35, 70, 120, 200, 350, 600, 1000 };
    int16_t size = score < 0 ? -score : score;
    int8_t bar = 0;

    while (bar < 8 && size >= STEPS[bar]) bar++;
    if (graphs == 36) for (uint8_t i = 0; i < 35; i++) graph[i] = graph[i + 1]; else graphs++;
    graph[graphs - 1] = score < 0 ? -bar : bar;
    draw_graph();
}

static void status(uint8_t colour, const char *text) { print_at(6, PANEL, colour, text); }

static void wait(uint8_t count)
{
    while (count--) for (uint8_t now = BYTE(0xA2); now == BYTE(0xA2); ) ;
}

static void beep(uint8_t pitch)
{
    BYTE(0xD418) = 10;
    BYTE(0xD405) = 0x09;
    BYTE(0xD406) = 0x00;
    BYTE(0xD400) = 0;
    BYTE(0xD401) = pitch;
    BYTE(0xD404) = 0x11;
    wait(8);
    BYTE(0xD404) = 0x10;
    wait(1);
    BYTE(0xD404) = 0;                   /* a voice that has only faded out is still heard, faintly and for ever */
    BYTE(0xD401) = 0;
    BYTE(0xD418) = 0;
}

/* ---- keys ---- */

static char typed[6];
static uint8_t length;
static uint8_t entered;                 /* a move is complete: from, to, piece */
static uint8_t move_from, move_to, move_piece;
static uint8_t wish;                    /* F1 or F7, for the loop in main */
static uint8_t sure;

static void show_prompt(void)
{
    at(PROMPT, 0);
    tint = WHITE;
    if (mode == THINKS) {
        print("Caissa thinks. SPACE: move now");
    } else {
        print("Your move, like e2e4: ");
        print(typed);
        reverse = 0x80;
        put(' ');
        reverse = 0;
    }
    clear_line();
}

static void set_length(uint8_t new_length)
{
    length = new_length;
    typed[length] = 0;
    show_prompt();
}

/* Is what is typed a move of a piece of the side to move? Whether it is legal says the engine. */
static void enter_move(void)
{
    uint8_t good = length >= 4;

    for (uint8_t i = 0; i < 4 && good; i++) {
        uint8_t digit = typed[i] - (i & 1 ? '1' : 'a');
        if (digit > 7) good = 0;
    }
    if (good) {
        move_from = (typed[1] - '1') << 4 | (typed[0] - 'a');
        move_to = (typed[3] - '1') << 4 | (typed[2] - 'a');
        move_piece = 0;
        if ((game.piece[move_from] & 7) == 1 && ((move_to & 0x70) == 0 || (move_to & 0x70) == 0x70)) {
            move_piece = CAISSA_Q;
            for (uint8_t i = CAISSA_N; i <= CAISSA_R; i++) if (typed[4] == " pnbr"[i]) move_piece = i;
        }
        good = game.piece[move_from] && (game.piece[move_from] & 8) == game.side;
    }
    if (length) {
        if (good) { entered = 1; message(GREY3, ""); }
        else message(YELLOW, "No such move. Type it like e2e4 or e7e8q");
    }
    set_length(0);
}

static void pause(void)
{
    uint8_t key;

    clocks_go();
    show_clocks();
    message(YELLOW, "Pause: both clocks stand. F3 goes on");
    do {
        key = cbm_k_getin();
        if (key == F5) toggle_list();
    } while (key != F3);
    message(GREY3, "");
    mark = jiffies();
}

/* A key at any time. Out: 1 if the engine has to end its search and play. */
static uint8_t obey(uint8_t key)
{
    uint8_t letter = key & 0x7F, again = sure;

    sure = 0;
    if (key == F3) pause();
    else if (key == F5) toggle_list();
    else if (key == F1) wish = F1;
    else if (key == F7) {
        if (again || !played || CAISSA->result) wish = F7;
        else { sure = 1; message(YELLOW, "Really a new game? Then F7 again"); }
    } else if (mode == THINKS) return key == SPACE;
    else if (CAISSA->result) return 0;
    else if (letter == RETURN) enter_move();
    else if (letter == DELETE) { if (length) set_length(length - 1); }
    else if (length < 5 && ((letter >= 'A' && letter <= 'Z') || (letter >= '1' && letter <= '8'))) {
        typed[length] = letter >= 'A' ? letter | 0x20 : letter;
        set_length(length + 1);
    }
    return 0;
}

/* ---- in the middle of a search ---- */

/* How long to think: the rule of docs/INTEGRATION.md for uneven time. Half the usual time is enough if the best move has
 * stayed the same, and twice as long is allowed if it has just changed or the score falls. */
static uint32_t usual, limit;
static uint16_t rule_best;
static int16_t rule_score;
static uint8_t rule_depth, same;

static void begin_rule(void)
{
    uint32_t time = LEVELS[level].seconds * (uint32_t)SECOND;

    if (!level) {
        int32_t have = left(mine != 0) - 10 * SECOND;
        time = have < 0 ? 0 : (uint32_t)have / (moves_to_go(mine != 0) + 1);
        if (time > 360UL * SECOND) time = 360UL * SECOND;
        if (time < 15 * SECOND) time = 15 * SECOND;     /* also when the time is over: the game goes on */
    }
    usual = limit = time;
}

static uint8_t enough(void)
{
    uint8_t depth = CAISSA->depth_done;

    if (depth && depth != rule_depth) {
        uint16_t best = CAISSA->best;
        int16_t score = CAISSA->score;

        same = best == rule_best ? same + 1 : 0;
        limit = usual;
        if (depth > 2 && (!same || score < rule_score - 30)) limit = 2 * usual;
        else if (same >= 2 && mode == THINKS && own >= usual >> 1) return 1;
        rule_best = best;
        rule_score = score;
        rule_depth = depth;
    }
    if (CAISSA->trouble) limit = 2 * usual;
    return mode == THINKS && own >= limit;
}

/* They change A and the flags, no more, and may be called in a tick. */
static uint8_t tell(void)
{
    uint8_t answer;

    __asm__ volatile("jsr " CAISSA_ASM(CAISSA_REPLY) : "=a"(answer) : : "c", "v", "memory");
    return answer;
}
static void cancel(void)
{
    uint8_t answer;

    __asm__ volatile("jsr " CAISSA_ASM(CAISSA_CANCEL) : "=a"(answer) : : "c", "v", "memory");
}

/* What it does on the other's time. 0: ponder; if no move is to be expected, 1: look for one; 2: ponder with that; 3: only
 * look, in the book; 4: nothing is left to do. */
static uint8_t stage;
static uint8_t surprise;

/* A move came while the engine thought on the other's time. Out: 1 to end that. */
static uint8_t answer_move(void)
{
    if (mode == PONDERS) {
        CAISSA->from = move_from;
        CAISSA->to = move_to;
        CAISSA->promotion = move_piece;
        if (tell() == CAISSA_DONE) {
            entered = 0;
            hit = 1;
            show_played(guess);
            running = mine != 0;
            mode = THINKS;
            own = 0;
            begin_rule();
            status(LIGHT_GREEN, "EXPECTED! Thinks on");
            show_prompt();
            return 0;
        }
        surprise = 1;                   /* if it is legal */
    }
    return 1;
}

static __attribute__((noinline)) uint8_t tick(void)
{
    static uint16_t second;
    uint8_t key, end = 0;
    uint16_t passed = clocks_go();

    if (!mode) return 0;                /* a move is taken back */
    searched += passed;
    own += passed;
    if (mode == PONDERS && !guess) {    /* the engine has just written it */
        static const uint8_t CODES[] = { 0, 0, CAISSA_KNIGHT, CAISSA_BISHOP, CAISSA_ROOK, 0 };
        guess = BYTE(PLACE_guess) | (uint16_t)(BYTE(PLACE_guess + 1) | CODES[BYTE(PLACE_guess + 2)]) << 8;
        at(6, PANEL);
        tint = CYAN;
        print("I expect ");
        print_move(&game, guess);
        clear_line();
    }
    if ((key = cbm_k_getin())) end = obey(key);
    if (wish) { cancel(); return 0; }
    if (entered) end = answer_move();
    note();
    if (enough()) end = 1;
    if (mode == HINTS && stage == 1 && shown_depth >= 5) end = 1;       /* now it knows what to expect: back to ponder */
    if (!(++beat & 3)) show_now();
    if ((second += passed) >= SECOND) {
        second = 0;
        nodes = *(volatile uint32_t *)PLACE_nodes + 1;
        show_clocks();
        show_count();
    }
    return end;
}

/* The engine has moved: large enough to be seen from the other board. The game is still without the move. */
static void announce(uint16_t move)
{
    at(SAYS, 0);
    tint = LIGHT_GREEN;
    reverse = 0x80;
    print(" Caissa plays ");
    print_move(&game, move);
    print("  ");
    put_square((uint8_t)move & 0x77);
    put('-');
    put_square(CAISSA_TO(move));
    put(' ');
    if (CAISSA->why == CAISSA_WHY_BOOK) print(" book"); else print_score(CAISSA->score);
    if (CAISSA->game_state == CAISSA_CHECK) print(" check!");
    clear_line();
    reverse = 0;
    add_to_graph(CAISSA->why == CAISSA_WHY_BOOK ? 0 : CAISSA->score);
    beep(0x22);
    beep(0x2D);
}

__attribute__((used)) uint8_t hook(uint8_t event)
{
    static uint8_t last;

    if (event == CAISSA_EVENT_TICK) {
        uint8_t now = BYTE(0xA2);
        if ((uint8_t)(now - last) < 4) return 0;        /* 15 times a second is enough, and the rest is for the engine */
        last = now;
        return tick();
    }
    switch (event) {
    case CAISSA_EVENT_INFO:
        note();
        break;
    case CAISSA_EVENT_MOVE:
        if (hit) hit = 0;               /* it is on the screen already */
        else {
            if ((CAISSA->piece & 8) == mine) announce(LOG[CAISSA->log_count - 1]);
            show_played(LOG[CAISSA->log_count - 1]);
        }
        break;
    case CAISSA_EVENT_UNMOVE:
        if ((CAISSA->piece & 8) == mine && graphs) graphs--;
        draw_graph();
        /* fall through */
    case CAISSA_EVENT_POSITION:
        show_game();
        break;
    }
    return 0;
}

/* ---- the game ---- */

static uint8_t search(uint8_t what, uint8_t (*command)(void), uint8_t flags)
{
    uint8_t answer;

    clear_search();
    mode = what;
    guess = 0;
    rule_best = rule_depth = same = 0;
    CAISSA->flags = flags;
    CAISSA->depth_done = 0;
    begin_rule();
    show_prompt();
    answer = command();
    mode = NOTHING;
    print_at(NOW, 0, CYAN, "");
    return answer;
}

static void run_clock(uint8_t whose)
{
    clocks_go();
    running = whose;
    show_clocks();
}

static void own_turn(void)
{
    run_clock(mine != 0);
    if (!surprise) status(WHITE, "Thinks");
    surprise = 0;
    search(THINKS, caissa_go, book ? CAISSA_USE_BOOK : 0);
    stage = 0;
}

static void other_turn(void)
{
    uint8_t key, last = BYTE(0xA2);

    run_clock(mine == 0);
    status(WHITE, "Your turn");
    if (brain && stage < 4) {
        uint8_t look = stage & 1;
        uint8_t answer = search(look ? HINTS : PONDERS, look ? caissa_hint : caissa_ponder, look || !book ? 0 : CAISSA_USE_BOOK);

        if (hit) {                      /* cancelled after the right move: so that is not played either */
            hit = 0;
            show_game();
            if (wish == F1) wish = 0;
        } else if (!look && answer == CAISSA_DONE) {
            stage = 0;
        } else if (!entered && !wish) {
            stage++;
        }
        return;
    }
    show_prompt();
    while (!(key = cbm_k_getin())) {
        if ((uint8_t)(BYTE(0xA2) - last) < SECOND) continue;
        last = BYTE(0xA2);
        clocks_go();
        show_clocks();
    }
    obey(key);
}

static void play_entered(void)
{
    uint8_t answer;

    entered = 0;
    answer = caissa_play(move_from, move_to, move_piece);
    if (answer == CAISSA_DONE) {
        if (surprise) status(YELLOW, "SURPRISE! Thinks");
    } else {
        surprise = 0;
        message(YELLOW, "That move is not legal");
    }
    stage = 0;
}

static void end_of_game(void)
{
    static const char *const ENDS[] = { "Checkmate", "Stalemate", "Three times the same position", "Fifty moves without progress",
                                        "Nobody can mate" };
    uint8_t key;

    run_clock(2);
    message(YELLOW, ENDS[CAISSA->game_state - CAISSA_CHECKMATE]);
    status(YELLOW, CAISSA->result == CAISSA_DRAWN ? "Draw" : CAISSA->result == CAISSA_WHITE_WON ? "White wins" : "Black wins");
    print_at(PROMPT, 0, WHITE, "The game is over");
    while (!(key = cbm_k_getin())) ;
    obey(key);
}

static void take_back(void)
{
    while (!caissa_back() && CAISSA->number && CAISSA->side == mine) ;
    print_at(SAYS, 0, GREY3, "");
    message(GREY3, "Taken back");
    stage = surprise = 0;
}

/* The letters of the C64, with pieces in place of six signs that nothing here uses. */
static void copy_letters(void)
{
    static const uint8_t SHAPES[] = {
        0x00, 0x18, 0x3C, 0x3C, 0x18, 0x3C, 0x7E, 0x00,         /* pawn */
        0x10, 0x3C, 0x7E, 0xDE, 0x1E, 0x3C, 0x7E, 0x00,         /* knight */
        0x18, 0x3C, 0x76, 0x6E, 0x3C, 0x18, 0x7E, 0x00,         /* bishop */
        0xDB, 0xFF, 0x7E, 0x3C, 0x3C, 0x7E, 0xFF, 0x00,         /* rook */
        0x99, 0xDB, 0xDB, 0xFF, 0x7E, 0x3C, 0x7E, 0x00,         /* queen */
        0x18, 0x7E, 0x18, 0x7E, 0xFF, 0x7E, 0x7E, 0x00 };       /* king */

    __asm__ volatile("sei");
    BYTE(1) = 0x33;                     /* the ROM of the characters is there instead of the VIC */
    for (uint16_t i = 0; i < 2048; i++) CHARS[i] = BYTE(0xD800 + i);
    BYTE(1) = 0x36;
    __asm__ volatile("cli");
    for (uint8_t i = 0; i < sizeof SHAPES; i++) CHARS[8 * (PIECES + 1) + i] = SHAPES[i];
}

static void clear_screen(void)
{
    for (uint8_t i = 0; i < 25; i++) print_at(i, 0, GREY3, "");
}

static void settings(void)
{
    uint8_t key;

    if (list_shown) toggle_list();
    clear_screen();
    print_at(1, 4, WHITE, /* as long: there is no room */ CLASSIC ? "Caissa Classic, tournament" : "Caissa  -  tournament test");
    print_at(5, 4, GREY3, "C  Caissa plays");
    print_at(7, 4, GREY3, "T  Time");
    print_at(9, 4, GREY3, "P  Permanent brain");
    print_at(11, 4, GREY3, "B  Opening book");
    print_at(15, 4, YELLOW, "RETURN  starts the game");
    print_at(18, 4, GREY2, "C, T, P and B change the setting.");
    do {
        print_at(5, 23, WHITE, mine ? "Black" : "White");
        print_at(7, 13, WHITE, LEVELS[level].name);
        print_at(9, 23, WHITE, brain ? "on" : "off");
        print_at(11, 23, WHITE, book ? "on" : "off");
        while (!(key = cbm_k_getin() & 0x7F)) ;
        if (key == 'C') mine ^= CAISSA_BLACK;
        if (key == 'T' && ++level == sizeof LEVELS / sizeof LEVELS[0]) level = 0;
        if (key == 'P') brain ^= 1;
        if (key == 'B') book ^= 1;
    } while (key != RETURN);

    clear_screen();
    print_at(0, 0, WHITE, "Caissa");
    at(0, 7);
    for (uint8_t i = 0; i < 3; i++) { print_number(((const volatile uint8_t *)(CAISSA_BASE + 0U + CAISSA_VERSION))[i], 1, ' '); if (i < 2) put('.'); }
    print_at(0, PANEL, GREY2, LEVELS[level].name);
    for (uint8_t i = 0; i < 8; i++) {
        at(8 - i, 0);
        put('1' + i);
        at(9, 2 + 2 * i);
        put('a' + i);
    }
    print_at(1, PANEL, GREY3, mine ? "White  You" : "White  Caissa");
    print_at(3, PANEL, GREY3, mine ? "Black  Caissa" : "Black  You");
    reverse = 0x80;
    print_at(LINES - 1, 0, LIGHT_BLUE, "Dp  Score   Time  Main line   *new move");
    print_at(GRAPH - 1, 0, LIGHT_BLUE, "The score, move by move");
    reverse = 0;
    print_at(GRAPH, 0, LIGHT_GREEN, "+");
    print_at(GRAPH + 1, 0, PINK, "-");
    print_at(KEYS, 0, GREY2, "F1 back  F3 pause  F5 moves  F7 new game");
    graphs = warned = stage = surprise = entered = hit = 0;
    set_length(0);
    draw_graph();
    spent[0] = spent[1] = 0;
    mark = jiffies();
    running = 2;
    caissa_new_game();
}

int main(void)
{
    BYTE(0x0318) = 0xC1;                /* RESTORE does nothing, as in chess.c */
#if TT_KB == 12
    /* And it may not come at all, for the table is also where its vector would be. The line of the NMI goes by its edge, so one
     * from a timer that is never acknowledged is the last. */
    CIA2.icr = 0x81;
    CIA2.cra = 0x19;
    BYTE(0x01) = 0x36;                  /* as the engine puts it back */
#endif
    BYTE(0x0291) = 0x80;                /* nor do SHIFT and C= together */
    VIC.bordercolor = VIC.bgcolor0 = BLACK;
    copy_letters();
    clear_screen();
    VIC.addr = 0x8A;
    CIA2.pra &= 0xFC;                   /* the VIC sees $C000 to $FFFF */
    CAISSA->hook = (void (*)(void))hook;
    CAISSA->log = LOG;
    CAISSA->log_max = LOG_MAX;
    CAISSA->jiffies = CAISSA->nodes = CAISSA->depth = 0;
    settings();
    for (;;) {
        uint8_t key = wish;

        wish = 0;
        if (key == F7) settings();
        else if (key == F1) take_back();
        else if (CAISSA->result) end_of_game();
        else if (CAISSA->side == mine) own_turn();
        else if (entered) play_entered();
        else other_turn();
    }
}
