/* The Final ChessCard for the C64 (TASC, 1989) as an opponent: its own processor, a G65SC02 at 5 MHz, with its
 * 8 KB of RAM and the program ROM, and in place of the C64 what the C64's program says to it. The ROM is not
 * in the repository. How the two talk was found by watching the mailbox in MAME, whose src/devices/bus/c64/fcc.cpp
 * tells the hardware; see RESULTS.md.
 *
 *   chesscard ROM            answers lines, see main()
 *   chesscard ROM replay     reads "CYCLE BYTE" for each byte that a C64 wrote, the cycle one of the card since it was
 *                            reset, the byte in hex; prints the same for each byte that the card writes
 *
 * The mailbox is a latch each way. A byte for the card raises its NMI until it is read. The card answers every
 * byte but CLOCK, and turns bit 7 with each answer, so that the C64 sees a new one. The C64's program looks after
 * all this once a frame:
 *   CLOCK every 50 frames: the card has no other clock.
 *   A command that waits, and from the next frame on POLL until the card has taken it.
 *   POLL every 10 frames. The card answers with its state, and with an event if it has one. The bytes of
 *   an event are asked for by their numbers, the last first, then with 0. */
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t ram[0x2000], rom[0x8000];
static uint8_t to_card, to_c64;             /* the latches */
static bool card_wrote;

static uint8_t bus_read(uint16_t a) {
    if (a >= 0x8000) return rom[a - 0x8000];
    if (a < 0x2000) return ram[a];
    return a >= 0x7F00 ? to_card : 0;
}

static void bus_write(uint16_t a, uint8_t v) {
    if (a < 0x2000) ram[a] = v;
    else if (a >= 0x7F00 && a < 0x8000) to_c64 = v, card_wrote = true;
}
#define READ(a) bus_read(a)
#define WRITE(a, v) bus_write((a), (uint8_t)(v))
#include "g65sc02.h"

enum {
    CARD_HZ = 5000000, C64_HZ = 985248,
    FRAME = (int)(312LL * 63 * CARD_HZ / C64_HZ),       /* of a PAL C64, in cycles of the card */
    FRAMES_A_CLOCK = 50, FRAMES_A_POLL = 10,
    BETWEEN = 300,          /* cycles from an answer to the C64's next byte, about what it takes */
    PATIENCE = 5 * CARD_HZ, /* a card that has not answered a byte in this time hangs */

    START = 0x01, PLAY = 0x0A, SET_UP = 0x0B, NEW_GAME = 0x0C, THINK = 0x0D, SETTINGS = 0x13, PLAY_AND_THINK = 0x14,
    CLOCK = 0xFD, POLL = 0xFF,
    TAKEN = 8, MOVED = 7, INFO = 6, BUSY = 0x40,        /* events; BUSY: the command is not taken yet */
    REPORT = 21,                                        /* bytes of INFO and MOVED */
    DRAWN = 4,                                          /* state of the game from which on it is a draw */
    ROOM = 250,                                         /* half-moves that the card can store */
    /* Settings: 80 book, 40 "easy mode", which does not think on our time, 20 brute force, 10 beginner, 08 aggressive,
     * 06 what it thinks is shown, as it comes. Its own are 86. */
    OURS = 0x46,
    MOST_MOVES = 1024,
};

static uint64_t frame, busy_until;
static uint8_t report[REPORT + 1];
static uint8_t taken;               /* 0 for a move that the card refuses, else the state after it */
static int event;

static void fail(const char *why) {
    printf("error %s\n", why);
    exit(1);
}

static void run_until(uint64_t cycle) {
    while (cpu.cycles < cycle) cpu_step();
}

static void tell(uint8_t byte) {
    run_until(busy_until);
    to_card = byte;
    cpu.nmi = true;
}

static uint8_t say(uint8_t byte) {
    tell(byte);
    card_wrote = false;
    for (uint64_t end = cpu.cycles + PATIENCE; !card_wrote;) {
        cpu_step();
        if (cpu.cycles > end) fail("the card does not answer");
    }
    busy_until = cpu.cycles + BETWEEN;
    return to_c64 & 0x7F;
}

/* The card's state after a byte of polling; event gets what it brought. */
static uint8_t poll(void) {
    uint8_t state = say(POLL);
    event = state & 0x3F;
    if (event) {
        int count = event == TAKEN ? 1 : event == MOVED || event == INFO ? REPORT : 0;
        if (!count) fail("the card sends what this program does not know");
        for (int i = count; i; i--) {
            uint8_t byte = say((uint8_t)i);
            if (event == TAKEN) taken = byte;
            else report[i] = byte;
        }
        say(0);
    }
    return state;
}

/* The clock is the last that the C64 says in its frame. */
static void next_frame(void) {
    if (frame && frame % FRAMES_A_CLOCK == 0) tell(CLOCK);
    frame++;
    busy_until = frame * FRAME;
    run_until(busy_until);
}

/* The bytes go out from the last to the first. Returns when the card can take another command. */
static void command(uint8_t code, const uint8_t *bytes, int count) {
    next_frame();
    say(code);
    while (count) say(bytes[--count]);
    do next_frame();
    while (poll() & BUSY);
}

/* Polls until the card has told of this event. */
static void await(int wanted, uint64_t frames) {
    for (uint64_t end = frame + frames; event != wanted;) {
        for (int i = 0; i < FRAMES_A_POLL; i++) next_frame();
        poll();
        if (frame > end) fail(wanted == MOVED ? "the card thinks for too long" : "the card does not take a move");
    }
}

static void power_on(void) {
    memset(ram, 0, sizeof ram);
    memset(&cpu, 0, sizeof cpu);
    cpu.s = 0;
    to_card = to_c64 = 0;
    frame = busy_until = 0;
    cpu_reset();
    while (frame < 8) next_frame();         /* the C64 takes that long to say something, too */
    say(START);
    say(0x00);                              /* at $8000 */
    say(0x80);
    while (frame < 36) next_frame();
    command(NEW_GAME, NULL, 0);
    command(SETTINGS, (uint8_t[]){OURS}, 1);
}

/* Squares are numbered by tens, a1 is 22. The square to promote on has the rank turned by the piece. */
static int square(const char *text) {
    if (text[0] < 'a' || text[0] > 'h' || text[1] < '1' || text[1] > '8') return -1;
    return 22 + (text[0] - 'a') + 10 * (text[1] - '1');
}

static void to_bytes(const char *move, uint8_t *bytes) {
    static const char pieces[] = "qrbn";
    int from = square(move), to = from < 0 ? -1 : square(move + 2);
    const char *piece = to < 0 || !move[4] ? NULL : strchr(pieces, move[4]);
    if (to < 0 || (move[4] && (!piece || move[5]))) fail("no such move");
    if (piece) {
        int rank = move[3] - '1';
        to += 10 * ((rank ^ (int)(piece - pieces)) - rank);
    }
    bytes[0] = (uint8_t)from;
    bytes[1] = (uint8_t)to;
}

static void to_text(const uint8_t *bytes, char *text) {
    for (int i = 0; i < 2; i++) {
        int n = bytes[i] - 22;
        if (n < 0 || n % 10 > 7 || n / 10 > 7) fail("the card's move is none");
        text[2 * i] = (char)('a' + n % 10);
        text[2 * i + 1] = (char)('1' + n / 10);
    }
    text[4] = 0;
}

static char played[MOST_MOVES][6];
static int count, known;            /* moves of the game, and how many of them the card has */
static int first;                   /* the half-move after which the card's own game begins */
static bool card_moved_last;

static void position(void) {
    char *word = strtok(NULL, " ");
    if (!word || strcmp(word, "startpos")) fail("only games from the start");
    int n = 0;
    word = strtok(NULL, " ");
    if (word && strcmp(word, "moves")) fail("no moves");
    while (word && (word = strtok(NULL, " "))) {
        if (n == MOST_MOVES - 1 || strlen(word) > 5) fail("too long");
        if (n < known) {            /* as bytes: a promotion of the card comes back with its piece */
            uint8_t before[2], again[2];
            to_bytes(played[n], before);
            to_bytes(word, again);
            if (memcmp(before, again, 2)) fail("another game: say new first");
        }
        strcpy(played[n++], word);
    }
    if (n < known) fail("a shorter game: say new first");
    count = n;
}

/* Sets up the board of a FEN: a1 first, black pieces with bit 7, then 1 for White to move. The card takes a king and a
 * rook at home as able to castle, and knows of no capture en passant in the first move: see _sound_board() in
 * chesscard.py. */
static void set_up(const char *board, char side) {
    static const char pieces[] = "pnbrqk";
    uint8_t bytes[65] = {0};
    int rank = 7, file = 0;
    for (; *board && rank >= 0; board++) {
        const char *piece = strchr(pieces, tolower((unsigned char)*board));
        if (*board == '/') rank--, file = 0;
        else if (*board >= '1' && *board <= '8') file += *board - '0';
        else if (!piece || file > 7) fail("no such board");
        else bytes[rank * 8 + file++] = (uint8_t)((piece - pieces + 1) | (islower((unsigned char)*board) ? 0x80 : 0));
    }
    if (rank || file != 8 || (side != 'w' && side != 'b')) fail("no such board");
    bytes[64] = side == 'w';
    command(SET_UP, bytes, 65);
    await(TAKEN, FRAMES_A_CLOCK);
    if (!taken || taken >= DRAWN) fail("the card refuses the board");
}

/* Plays the moves that the card has not heard of and lets it think. The time is the C64's: from the frame in
 * which it begins to speak to the one in which it has the answer.
 *
 * The card ends a game as drawn a half-move before the 50 moves are full, and when the pieces stand the same for the
 * third time, whether or not who may castle has changed. It then takes a move with PLAY_AND_THINK but does not think
 * about it; told to by THINK it does. The referee here may go on, so that is what it gets.
 *
 * With 250 half-moves it calls a draw too, has no room for more, and soon refuses moves. Before that it gets the board
 * after half-move "from" as a new game, and the moves since. It has forgotten what came before: what could repeat, and
 * how many moves the 50 have had. The time for this is not counted.
 *
 * The C64's program adds an eighth of the time that the opponent has left over by its own clock, at SECONDS a move.
 * That is not done here: SECONDS are what the card is told, whether chesscard.py gives it those of the level alone or
 * adds the credit. */
static void think(unsigned seconds, unsigned pause, const char *board, char side, int from) {
    static uint8_t bytes[6];        /* move and times; a command without a move has the one before, as from the C64 */
    for (; pause; pause--) next_frame();
    if (count - first >= ROOM) {
        if (!board || from > count || count - from >= ROOM) fail("the card has no room for more moves");
        set_up(board, side);
        known = first = from;
        card_moved_last = false;
    }
    bool at_once = card_moved_last && count == known + 1;
    while (known < count) {
        to_bytes(played[known++], bytes);
        if (at_once) break;
        command(PLAY, bytes, 2);
        await(TAKEN, FRAMES_A_CLOCK);
        if (!taken) fail("the card refuses a move");
    }
    bytes[2] = (uint8_t)seconds, bytes[3] = (uint8_t)(seconds >> 8);
    /* The longest time: meant is four times that, but the C64 forgets the carry. At 180 s this is 208 s. */
    bytes[4] = (uint8_t)(4 * bytes[2]), bytes[5] = (uint8_t)(4 * bytes[3]);
    uint64_t start = frame + 1;
    if (at_once) {
        command(PLAY_AND_THINK, bytes, 6);
        await(TAKEN, FRAMES_A_CLOCK);
        if (!taken) fail("the card refuses a move");
    }
    if (!at_once || taken >= DRAWN) command(THINK, bytes, 6);
    await(MOVED, (8 * seconds + 60) * (uint64_t)FRAMES_A_CLOCK);

    char text[5];
    to_text(report + 2, text);
    strcpy(played[count++], text);
    known = count;
    card_moved_last = true;
    /* Pawns, 80 is none, and a fraction, in pieces of 7 bits. */
    int pawns = (report[19] << 2 | report[20] >> 5) & 0xFF, part = (report[18] << 1 | report[19] >> 6) & 0xFF;
    int score = ((pawns - 0x80) * 256 + part) * 100 / 256;
    printf("move %s cycles %llu score %d depth %d state %d\n", text,
           (unsigned long long)(frame - start) * (312 * 63), score, report[21], report[1]);
}

static void replay(void) {
    unsigned long long cycle;
    unsigned byte;
    cpu_reset();
    cpu.cycles = 0;
    while (scanf("%llu %x", &cycle, &byte) == 2) {
        while (cpu.cycles < cycle) {
            cpu_step();
            if (card_wrote) printf("%llu %02x\n", (unsigned long long)cpu.cycles, to_c64);
            card_wrote = false;
        }
        to_card = (uint8_t)byte;
        cpu.nmi = true;
    }
}

/*   new
 *   position startpos [moves e2e4 ...]
 *   go seconds N [pause FRAMES [board PLACEMENT SIDE PLY]]  -> move e7e5 cycles C score S depth D state T
 *   quit
 * "go" is for the card to move; the C64 waits the pause first. The board is that of the FEN after PLY half-moves, w or
 * b to move, for a card without room for more: see think(). C counts cycles of a PAL C64, 985,248 a second, as the
 * other engines here do. S is in hundredths of a pawn. A move that promotes has the rank turned by the piece, as in
 * to_bytes(). State 1 is a game that goes on, 2 check, 3 mate, more a draw. After "error ..." the program ends. */
int main(int argc, char **argv) {
    static char line[MOST_MOVES * 6 + 64];
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (!f || fread(rom, 1, sizeof rom, f) != sizeof rom || fgetc(f) != EOF) {
        fprintf(stderr, "usage: chesscard ROM [replay]; the ROM has 32 KB\n");
        return 2;
    }
    fclose(f);
    if (argc > 2 && !strcmp(argv[2], "replay")) {
        replay();
        return 0;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    bool on = false;
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        char *word = strtok(line, " ");
        if (!word) continue;
        if (!strcmp(word, "quit")) break;
        if (!strcmp(word, "new")) {
            power_on();
            on = true;
            count = known = first = 0;
            card_moved_last = false;
        } else if (!on) {
            fail("say new first");
        } else if (!strcmp(word, "position")) {
            position();
        } else if (!strcmp(word, "go")) {
            unsigned seconds = 0, pause = 0;
            char board[72], side = 0, *rest = strtok(NULL, "");
            int from = 0, told = !rest ? 0 : sscanf(rest, "seconds %u pause %u board %71s %c %d", &seconds, &pause,
                                                    board, &side, &from);
            if (told < 1 || told == 3 || told == 4 || !seconds || seconds > 9999 || from < 0)
                fail("go seconds N [pause FRAMES [board PLACEMENT SIDE PLY]]");
            think(seconds, pause, told == 5 ? board : NULL, side, from);
        } else {
            fail("unknown command");
        }
    }
    return 0;
}
