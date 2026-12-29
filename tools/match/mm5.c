/* The program of a Mephisto MM V (Ed Schroeder, 1990) in a simulator of its machine. The ROM is not ours and not in the
 * repository: see tests/test_mm5.py. The machine is that of MAME's hegenerglaser/mm2.cpp, without the module of openings.
 *
 *   mm5 ROM [LOG]  reads lines, answers each with one:
 *     new                    ok, a new game without the library of openings
 *     level tournament|1..5  ok SHOWN: 40 moves in 2 hours, or 5 s, 10 s, 20 s, 1 min, 2 min a move; before any move
 *     move UCI               ok, or refused
 *     go                     bestmove UCI cycles N, or over mate|draw cycles N; N from our last act to its answer
 *     display                display TEXT
 *     quit
 *   LOG gets a line for each thing that a hand does and for each new text of the display, with its cycle: mame_mm5.lua
 *   does the same to MAME's machine. A line that means nothing here, or no answer for 2^40 cycles: one line on stderr, exit 1.
 *
 * The keys, from the manual: LEV and a digit is the level, 6 for the tournament; LEV nine times comes to the library
 * ("th"), ENT switches it, CL leaves. MEM lets both sides' moves be entered without an answer. ENT makes it play the
 * side to move. It cannot be told not to think on our time; it gets none here but that of the moves on its board. */
#define ROCKWELL
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static uint8_t bus_read(uint16_t a);
static void bus_write(uint16_t a, uint8_t v);
#define READ(a) bus_read(a)
#define WRITE(a, v) bus_write((a), (uint8_t)(v))
#include "g65sc02.h"

#define HZ 4915200u
#define NMI 8192u                       /* cycles */
#define MS (HZ / 1000)

static uint8_t rom[0x8000];
static struct machine {
    uint8_t ram[0x2000];
    uint8_t mux, lamps, latch;          /* of the board: the ranks (low is on) and files; the outputs of $3400 */
    uint32_t shift;                     /* the display: the newest byte is the highest */
    uint8_t pieces[8];                  /* on the board, by rank, bit 0 for the file a */
    uint8_t keys[2];                    /* that are down, by row */
    uint64_t next_nmi, next_look;
    uint64_t written;                   /* for the log: when the display was last written, how often since a pause, */
    int bytes;
    uint32_t logged;                    /* and what was logged of it */
} m;
static FILE *note;

/* What the display has told since listen(). */
static struct {
    char ours[5], move[5];              /* the move we make; one that is not ours */
    bool taken, refused, over;          /* taken: our move has been shown, or if there is none, the last one is gone */
    const char *why;
    uint64_t at;                        /* the cycle of the answer */
} told;
static char now_shown[5];
static int looks;                       /* that saw the same */
static uint64_t shown_at;

static char board[8][8];                /* by rank and file, white is upper case, 0 is empty */
static enum { NEW, MEMORY, PLAY } mode;
static bool thinks;
static uint64_t since;                  /* our last act */

static void fail(const char *why) {
    fprintf(stderr, "mm5: %s\n", why);
    exit(1);
}

/* The display is written in four bytes, inverted every other time. */
static void note_display(void) {
    uint32_t text = m.shift >> 31 ? ~m.shift : m.shift;
    m.bytes = cpu.cycles - m.written > 1000 ? 1 : m.bytes + 1;
    m.written = cpu.cycles;
    if (m.bytes != 4 || text == m.logged) return;
    m.logged = text;
    fprintf(note, "show %llu %08x\n", (unsigned long long)cpu.cycles, text);
}

static uint8_t bus_read(uint16_t a) {
    if (a >= 0x8000) return rom[a & 0x7FFF];
    if (a < 0x2000) return m.ram[a];
    if (a >> 10 == 0x2C00 >> 10) return m.keys[m.latch >> 7] >> (a & 7) & 1 ? 0x7F : 0xFF;
    if (a >> 10 == 0x3000 >> 10) {
        uint8_t seen = 0xFF;
        for (int rank = 0; rank < 8; rank++)
            if (!(m.mux >> rank & 1)) seen &= (uint8_t)~m.pieces[rank];
        return seen;
    }
    return 0xFF;
}

static void bus_write(uint16_t a, uint8_t v) {
    if (a < 0x2000) m.ram[a] = v;
    else switch (a >> 10) {
    case 0x2000 >> 10: 
        m.shift = m.shift >> 8 | (uint32_t)v << 24;
        if (note) note_display();
        break;
    case 0x2400 >> 10: m.lamps = v; break;
    case 0x2800 >> 10: m.mux = v; break;
    case 0x3400 >> 10: m.latch = (uint8_t)((m.latch & ~(1 << (a & 7))) | (v >> 7) << (a & 7)); break;
    default: break;
    }
}

/* The four characters, by their seven segments, without the dots; ? is one that is not here. 0 is O, 5 is S as well. */
static const char *display(void) {
    static const uint8_t FONT[] = {
        ['0'] = 0x3F, ['1'] = 0x06, ['2'] = 0x5B, ['3'] = 0x4F, ['4'] = 0x66, ['5'] = 0x6D, ['6'] = 0x7D, ['7'] = 0x07,
        ['8'] = 0x7F, ['9'] = 0x6F, ['A'] = 0x77, ['B'] = 0x7C, ['C'] = 0x39, ['D'] = 0x5E, ['E'] = 0x79, ['F'] = 0x71,
        ['G'] = 0x3D, ['H'] = 0x76, ['L'] = 0x38, ['M'] = 0x37, ['P'] = 0x73, ['Y'] = 0x6E, ['r'] = 0x50, ['t'] = 0x31,
        ['-'] = 0x40, ['_'] = 0x08,
    };
    static char text[5];
    uint32_t data = m.latch >> 7 ? ~m.shift : m.shift;
    for (int i = 0; i < 4; i++) {
        uint8_t segments = data >> (24 - 8 * i) & 0x7F;
        text[i] = segments ? '?' : ' ';
        for (size_t c = 0; segments && c < sizeof FONT; c++)
            if (FONT[c] == segments) text[i] = (char)c;
    }
    return text;
}

static bool is_move(const char *t) {
    return t[0] >= 'A' && t[0] <= 'H' && t[1] >= '1' && t[1] <= '8' && t[2] >= 'A' && t[2] <= 'H' && t[3] >= '1' && t[3] <= '8';
}

/* Every millisecond. A text counts when it has stood for eight, from the first of them: it is written digit by digit,
 * and again every 20 ms. For the same reason a move is an answer only after another text: the last one still stands. */
static void look(void) {
    const char *text = display();
    if (strcmp(text, now_shown)) {
        strcpy(now_shown, text);
        looks = 0;
        shown_at = cpu.cycles;
    }
    if (++looks != 8 || told.move[0] || told.over) return;
    if (told.ours[0] ? !strcmp(text, told.ours) : !is_move(text)) told.taken = true;
    if (!strcmp(text, told.ours)) return;
    if (!strncmp(text, "Err", 3)) told.refused = true;
    else if (is_move(text) && told.taken) { strcpy(told.move, text); told.at = shown_at; }
    else if (!strcmp(text, "MAt ") || !strcmp(text, "PAtt") || !strncmp(text, "rE", 2)) {   /* patt, remis */
        told.over = true;
        told.why = text[0] == 'M' ? "mate" : "draw";
        told.at = shown_at;
    }
}

static void listen(const char *ours) {
    memset(&told, 0, sizeof told);
    strcpy(told.ours, ours);
    looks = 0;                                  /* what stands there is read again */
}

static void run(uint64_t cycles) {
    for (uint64_t end = cpu.cycles + cycles; cpu.cycles < end;) {
        if (cpu.cycles >= m.next_nmi) {
            cpu.nmi = true;
            m.next_nmi += NMI;
        }
        cpu_step();
        if (cpu.cycles >= m.next_look) {
            m.next_look += MS;
            look();
        }
    }
}

static void set_key(int row, int down) {
    m.keys[row] = (uint8_t)down;
    if (note) fprintf(note, "keys %llu %d %d\n", (unsigned long long)cpu.cycles, row, down);
    run(150 * MS);
}

static void press(int row, int bit) {
    set_key(row, 1 << bit);
    set_key(row, 0);
}
#define CL    press(0, 0)
#define MEM   press(0, 2)
#define INFO  press(0, 3)
#define LEV   press(0, 4)
#define ENT   press(0, 5)
#define NEXT  press(0, 6)                       /* the key 0, by which INFO goes on */

static void digit(int n) {                      /* 1 to 6 */
    static const uint8_t BIT[] = { 0, 3, 5, 6, 7, 0, 1 };
    press(1, BIT[n]);
}

static void put(int square, bool on) {          /* rank * 8 + file */
    uint8_t bit = (uint8_t)(1 << (square & 7));
    if (on) m.pieces[square >> 3] |= bit;
    else m.pieces[square >> 3] &= (uint8_t)~bit;
    since = cpu.cycles;
    if (note) fprintf(note, "rank %llu %d %d\n", (unsigned long long)cpu.cycles, square >> 3, m.pieces[square >> 3]);
    run(200 * MS);
}

static char *on(int square) { return &board[square >> 3][square & 7]; }

/* Makes a move on the board as the manual has it: a captured piece goes first, except en passant, and a rook goes last.
 * False if it is refused, and then the board is as before. */
static bool carry_out(int from, int to, char promotion) {
    char piece = *on(from), taken = *on(to);
    bool pawn = piece == 'P' || piece == 'p', king = piece == 'K' || piece == 'k';
    if (!piece) return false;
    if (taken) put(to, false);
    put(from, false);
    put(to, true);
    run(100 * MS);
    if (told.refused) {
        put(to, false);
        put(from, true);
        if (taken) put(to, true);
        CL;                                         /* the error goes, the mode stays */
        return false;
    }
    if (pawn && !taken && (from & 7) != (to & 7)) {
        int passed = (from & 56) | (to & 7);
        put(passed, false);
        *on(passed) = 0;
    }
    if (king && abs(from - to) == 2) {
        int corner = to > from ? to + 1 : to - 2, beside = (from + to) / 2;
        put(corner, false);
        put(beside, true);
        *on(beside) = *on(corner);
        *on(corner) = 0;
    }
    if (promotion && told.ours[0]) {            /* ours; it knows its own */
        digit(promotion == 'q' ? 5 : promotion == 'n' ? 2 : promotion == 'b' ? 3 : 4);
        since = cpu.cycles;
        ENT;
    }
    if (promotion) piece = piece == 'P' ? (char)(promotion - 32) : promotion;
    *on(to) = piece;
    *on(from) = 0;
    return true;
}

static void new_game(void) {
    static const char *START[8] = { "RNBQKBNR", "PPPPPPPP", "", "", "", "", "pppppppp", "rnbqkbnr" };
    memset(&m, 0, sizeof m);
    memset(&cpu, 0, sizeof cpu);
    memset(board, 0, sizeof board);
    for (int rank = 0; rank < 8; rank++) {
        memcpy(board[rank], START[rank], strlen(START[rank]));
        m.pieces[rank] = START[rank][0] ? 0xFF : 0;
    }
    m.mux = 0xFF;
    m.next_nmi = NMI;
    m.next_look = MS;
    mode = NEW;
    thinks = false;
    listen("");
    cpu_reset();
    run(1000 * MS);
    for (int i = 0; i < 9; i++) LEV;
    ENT;
    if (strcmp(display(), "tH--")) fail("the library of openings does not go off");
    CL;
}

static void level(const char *name) {
    int n = !strcmp(name, "tournament") ? 6 : strlen(name) == 1 && *name >= '1' && *name <= '5' ? *name - '0' : 0;
    if (!n || mode != NEW) fail(n ? "the level comes before the moves" : "no such level");
    LEV;
    digit(n);
    printf("ok %s\n", display());
    ENT;
}

static void move(const char *uci) {
    size_t length = strlen(uci);
    if (length < 4 || length > 5 || uci[0] < 'a' || uci[0] > 'h' || uci[1] < '1' || uci[1] > '8' || uci[2] < 'a' ||
        uci[2] > 'h' || uci[3] < '1' || uci[3] > '8' || (length == 5 && !strchr("qrbn", uci[4]))) fail("no move");
    if (thinks) fail("a move while it thinks");
    if (mode == NEW) {
        MEM;
        mode = MEMORY;
    }
    char ours[5] = { (char)(uci[0] - 32), uci[1], (char)(uci[2] - 32), uci[3], 0 };
    listen(ours);
    if (!carry_out((uci[1] - '1') * 8 + uci[0] - 'a', (uci[3] - '1') * 8 + uci[2] - 'a', uci[4])) {
        puts("refused");
        return;
    }
    for (int i = 0; i < 20 && !told.taken; i++) run(100 * MS);
    if (!told.taken) fail("it does not see our move");
    if (mode == MEMORY) run(300 * MS);
    else thinks = true;
    puts("ok");
}

/* Into what it promotes, asked of a copy of the machine, for which the time then has not passed. */
static char its_promotion(void) {
    static struct machine machine;
    G65sc02 processor = cpu;
    FILE *kept = note;
    char piece = 0;
    note = NULL;
    machine = m;
    INFO;
    digit(1);
    for (int i = 0; i < 6 && !piece; i++) {
        const char *text = display();
        if (!strcmp(text, "____")) piece = 'q';     /* nothing to tell: it is mate. By a knight the next move would fail */
        if (!strncmp(text, "Pr", 2))
            piece = text[3] == 'D' ? 'q' : text[3] == 't' ? 'r' : text[3] == 'L' ? 'b' : text[3] == '5' ? 'n' : 0;
        NEXT;
    }
    m = machine;
    cpu = processor;
    note = kept;
    if (!piece) fail("it does not tell into what it promotes");
    return piece;
}

static void go(void) {
    if (!thinks) {
        if (mode == MEMORY) CL;
        listen("");
        since = cpu.cycles;
        ENT;
    }
    while (!told.move[0] && !told.over)
        if (run(MS), cpu.cycles - since > (uint64_t)1 << 40) fail("no answer");
    thinks = false;
    mode = PLAY;
    unsigned long long cycles = told.at - since;
    if (told.over) {
        printf("over %s cycles %llu\n", told.why, cycles);
        return;
    }
    char uci[6] = { (char)(told.move[0] + 32), told.move[1], (char)(told.move[2] + 32), told.move[3], 0, 0 };
    int from = (uci[1] - '1') * 8 + uci[0] - 'a', to = (uci[3] - '1') * 8 + uci[2] - 'a';
    if (!*on(from)) fail("it moves a piece that is not there");
    run(1000 * MS);                     /* a hand is not faster; keys and pieces are not seen while it beeps */
    if ((*on(from) == 'P' && to >= 56) || (*on(from) == 'p' && to < 8)) uci[4] = its_promotion();
    if (!strncmp(display(), "Err", 3)) CL;      /* rarely it shows one of itself: see AN_ERROR_OF_ITS_OWN in test_mm5.py */
    listen("");
    if (!carry_out(from, to, uci[4])) fail("it refuses its own move");
    printf("bestmove %s cycles %llu\n", uci, cycles);
}

int main(int argc, char **argv) {
    char line[256];
    bool on = false;
    bool known = argc == 2 || argc == 3;
    FILE *file = known ? fopen(argv[1], "rb") : NULL;

    if (!file) fail(known ? "cannot open the ROM" : "usage: mm5 ROM [LOG]");
    if (argc == 3 && !(note = fopen(argv[2], "w"))) fail("cannot write the log");
    if (fread(rom, 1, sizeof rom, file) != sizeof rom || fgetc(file) != EOF) fail("the ROM has not 32,768 bytes");
    fclose(file);
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strcmp(line, "new")) { new_game(); on = true; puts("ok"); }
        else if (!strcmp(line, "quit")) return 0;
        else if (!on) fail("first a new game");
        else if (!strcmp(line, "display")) printf("display %s\n", display());
        else if (!strncmp(line, "level ", 6)) level(line + 6);
        else if (!strncmp(line, "move ", 5)) move(line + 5);
        else if (!strcmp(line, "go")) go();
        else fail("a line that means nothing here");
        fflush(stdout);
    }
    return 0;
}
