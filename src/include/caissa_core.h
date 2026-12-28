/* The Caissa chess core for a host in C. docs/API.md says what each call and each field does; game.s and api.s are the
 * contract. `make headers` makes the includes for ACME, KickAssembler and ca65 out of this file: see tools/headers.py.
 *
 * The host loads the image at CAISSA_BASE, fills in the fields of CAISSA that a call reads, calls, and reads the
 * answer there. Define CAISSA_BASE before including this if the image has another BASE.
 *
 * While a call runs the core uses the zero page from ZP on ($02 to $5A by default), and so does the compiler. Compiled
 * code is fine again on return, and in every event of the hook but the tick. But an interrupt, the tick and the
 * callback must be in assembly, with their variables elsewhere, or the image needs a ZP that the compiler does not use. */
#ifndef CAISSA_CORE_H
#define CAISSA_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifndef CAISSA_BASE
#define CAISSA_BASE 0x2000
#endif

/* Entries for a user interface, from CAISSA_BASE on. They tell the hook what happens. */
#define CAISSA_NEW_GAME   0x5800
#define CAISSA_FROM_FEN   0x5803
#define CAISSA_FROM_BOARD 0x5806
#define CAISSA_PLAY       0x5809
#define CAISSA_BACK       0x580C
#define CAISSA_GO         0x580F
#define CAISSA_HINT       0x5812
#define CAISSA_MOVE_NOW   0x5815
#define CAISSA_CANCEL     0x5818
#define CAISSA_RESIGN     0x581B
#define CAISSA_DRAW       0x581E
#define CAISSA_FLAG       0x5821
#define CAISSA_TARGETS    0x5824
#define CAISSA_WRITE_TEXT 0x5827
#define CAISSA_READ_TEXT  0x582A
#define CAISSA_RESET      0x582D
#define CAISSA_PONDER     0x5830
#define CAISSA_REPLY      0x5833

/* Entries of the bare core, from CAISSA_BASE on. The hook hears nothing of them. */
#define CAISSA_INIT      0x00
#define CAISSA_SET_FEN   0x03
#define CAISSA_SET_BOARD 0x06
#define CAISSA_MAKE      0x09
#define CAISSA_TAKE_BACK 0x0C
#define CAISSA_LEGAL     0x0F
#define CAISSA_STATE     0x12
#define CAISSA_SEARCH    0x15
#define CAISSA_STOP      0x18

/* The address of an entry as text, for assembly in C: __asm__("jsr " CAISSA_ASM(CAISSA_CANCEL)). */
#define CAISSA_ASM(entry) CAISSA_TEXT(CAISSA_BASE) "+" CAISSA_TEXT(entry)
#define CAISSA_TEXT(name) CAISSA_TEXT_OF(name)
#define CAISSA_TEXT_OF(text) #text

/* The answer of a call: status. */
enum {
    CAISSA_DONE = 0,
    CAISSA_BAD_POSITION = 1,        /* set_fen, set_board: refused, and there is no position now */
    CAISSA_BAD_MOVE = 2,            /* make: not legal, nothing changed */
    CAISSA_NO_TAKE_BACK = 3,        /* take_back: no move in the log, it missed one, or none is set */
    CAISSA_NO_POSITION = 4,         /* any call that needs one */
    CAISSA_NO_LIMIT = 5,            /* search: it would never end, or jiffies without callback */
    /* Of the entries for a user interface alone: */
    CAISSA_GAME_IS_OVER = 6,        /* only a new game or caissa_back goes on */
    CAISSA_WHICH_PIECE = 7,         /* play: the move is right, but promotion is missing */
    CAISSA_BUSY = 8,                /* another command runs. Returned, not in status */
    CAISSA_NOT_THINKING = 9,        /* move_now, cancel, reply: no search runs. Returned, not in status */
    CAISSA_NO_ANSWER = 10           /* ponder: nothing was played; reply: the engine expected another move */
};

/* What legal and state say of the game: game_state. From CAISSA_REPEATED on it is a draw. */
enum {
    CAISSA_IN_PLAY = 0,
    CAISSA_CHECK = 1,
    CAISSA_CHECKMATE = 2,
    CAISSA_STALEMATE = 3,
    CAISSA_REPEATED = 4,            /* the position is there for the third time */
    CAISSA_FIFTY_MOVES = 5,
    CAISSA_INSUFFICIENT = 6,        /* nobody can mate */
    /* What the host has said: */
    CAISSA_RESIGNED = 7,
    CAISSA_AGREED = 8,              /* a draw */
    CAISSA_FLAG_FELL = 9            /* the time is lost */
};

/* Places in the image, from CAISSA_BASE on: the version of the engine, a byte each for major, minor and patch. */
#define CAISSA_VERSION 0x5FFD

/* The version that this header came with. What caissa_is_loaded looks at is that of the interface. */
#define CAISSA_VERSION_MAJOR 1
#define CAISSA_VERSION_MINOR 1
#define CAISSA_VERSION_PATCH 0

/* The events: the hook gets one in A. A later version may have more; do nothing for one that you do not know. */
enum {
    CAISSA_EVENT_TICK = 0,          /* a search or caissa_back runs: return A = 0 to go on, X and Y the time */
    CAISSA_EVENT_THINKING = 2,      /* a search begins */
    CAISSA_EVENT_INFO = 4,          /* another best move or depth */
    CAISSA_EVENT_BESTMOVE = 6,      /* the search of go has ended; if why is not CAISSA_WHY_CANCEL, MOVE follows */
    CAISSA_EVENT_HINT = 8,          /* that of hint has ended */
    CAISSA_EVENT_MOVE = 10,         /* a move has been played, by whomever */
    CAISSA_EVENT_UNMOVE = 12,       /* the same, taken back */
    CAISSA_EVENT_POSITION = 14,     /* another position: draw all 64 squares */
    CAISSA_EVENT_TURN = 16,         /* side is to move */
    CAISSA_EVENT_GAMEOVER = 18,     /* see result and game_state */
    CAISSA_EVENT_REFUSED = 20       /* see status */
};

/* result: 0 while the game goes on. */
enum {
    CAISSA_WHITE_WON = 1,
    CAISSA_BLACK_WON = 2,
    CAISSA_DRAWN = 3
};

/* score: CAISSA_MATE - n if the side to move mates in n half-moves, n - CAISSA_MATE if it is mated. Everything over 20000
 * or under -20000 is a mate: no evaluation goes beyond 10000. */
#define CAISSA_MATE 30000

/* why the search ended. After CAISSA_WHY_CANCEL best, score and the rest are what it had found by then, as after any
 * other end. */
enum {
    CAISSA_WHY_DEPTH = 1,
    CAISSA_WHY_NODES = 2,
    CAISSA_WHY_TIME = 3,            /* jiffies, or the answer to a tick */
    CAISSA_WHY_MOVE_NOW = 4,
    CAISSA_WHY_BOOK = 5,
    CAISSA_WHY_CANCEL = 6
};

/* piece, taken and promotion; 0 is none. A black piece or taken has 8 more; promotion has no colour. */
enum {
    CAISSA_P = 1,
    CAISSA_N = 2,
    CAISSA_B = 3,
    CAISSA_R = 4,
    CAISSA_Q = 5,
    CAISSA_K = 6,
    CAISSA_BLACK = 8                /* side, too */
};
#define CAISSA_NONE 0xFF            /* taken_at, rook_from, rook_to */

#define CAISSA_USE_BOOK 1           /* flags */
#define CAISSA_NO_TICK  2           /*   no TICK and no INFO; callback is the host's */

/* A move: the square it leaves in the low byte, the square it reaches in the high one. A square is 16 * rank + file,
 * both from 0. The two spare bits of the high byte are the piece a pawn becomes; 0 is a queen, or no promotion. */
#define CAISSA_FROM(move)      ((uint8_t)(move))
#define CAISSA_TO(move)        ((uint8_t)((move) >> 8) & 0x77)
#define CAISSA_PROMOTION(move) ((uint8_t)((move) >> 8) & 0x88)
#define CAISSA_ROOK   0x08
#define CAISSA_BISHOP 0x80
#define CAISSA_KNIGHT 0x88

struct caissa_params {
    uint8_t status;
    /* Written by the host. */
    uint8_t flags;
    const void *in;                 /* for set_fen and set_board */
    uint16_t move;                  /* for make */
    uint16_t jiffies;               /* the limits of a search, 0 = none; jiffies needs a callback */
    uint32_t nodes;
    uint8_t depth;
    void (*callback)(void);         /* in assembly: see API.md */
    uint16_t *log;                  /* where make writes the moves of the game */
    uint16_t log_max;               /* how many have room there */
    /* Written by the core. */
    uint16_t best;                  /* 0 if there is no legal move */
    int16_t score;                  /* for the side to move */
    uint32_t nodes_done;
    uint8_t depth_done;             /* while a search runs, 0: leave the three before it alone */
    uint8_t game_state;
    uint8_t count;                  /* of the legal moves, */
    const uint16_t *list;           /*   which are there until the next call */
    uint16_t log_count;             /* of the moves in log */
    uint8_t stopped;                /* a host may write 0 when no call runs */
    uint8_t valid;
    uint8_t trouble;                /* not 0: the score is falling */
    /* For a user interface. */
    void (*hook)(void);             /* written by the host between commands; in assembly: see API.md */
    uint8_t side;                   /* to move; the host writes who loses, for resign and flag */
    uint8_t result;
    uint8_t why;
    uint8_t piece;                  /* the move of an event: what moves, */
    uint8_t taken;                  /*   what it captures, */
    uint8_t taken_at;               /*   where, */
    uint8_t rook_from;              /*   and the rook's way in castling, else CAISSA_NONE twice */
    uint8_t rook_to;
    uint8_t from;                   /* the host writes these three for play, and from alone for targets */
    uint8_t to;
    uint8_t promotion;
    uint16_t number;                /* of half-moves played since the position was set up; in
                                     *   UNMOVE without the one taken back */
    uint32_t check;                 /* another one for another position */
    char text[8];                   /* ASCII, ends with a 0 */
};

#define CAISSA_AT(field, place) \
    _Static_assert(offsetof(struct caissa_params, field) == (place), #field " is not where the core has it")
CAISSA_AT(status, 0);
CAISSA_AT(flags, 1);
CAISSA_AT(in, 2);
CAISSA_AT(move, 4);
CAISSA_AT(jiffies, 6);
CAISSA_AT(nodes, 8);
CAISSA_AT(depth, 12);
CAISSA_AT(callback, 13);
CAISSA_AT(log, 15);
CAISSA_AT(log_max, 17);
CAISSA_AT(best, 19);
CAISSA_AT(score, 21);
CAISSA_AT(nodes_done, 23);
CAISSA_AT(depth_done, 27);
CAISSA_AT(game_state, 28);
CAISSA_AT(count, 29);
CAISSA_AT(list, 30);
CAISSA_AT(log_count, 32);
CAISSA_AT(stopped, 34);
CAISSA_AT(valid, 35);
CAISSA_AT(trouble, 36);
CAISSA_AT(hook, 37);
CAISSA_AT(side, 39);
CAISSA_AT(result, 40);
CAISSA_AT(why, 41);
CAISSA_AT(piece, 42);
CAISSA_AT(taken, 43);
CAISSA_AT(taken_at, 44);
CAISSA_AT(rook_from, 45);
CAISSA_AT(rook_to, 46);
CAISSA_AT(from, 47);
CAISSA_AT(to, 48);
CAISSA_AT(promotion, 49);
CAISSA_AT(number, 50);
CAISSA_AT(check, 52);
CAISSA_AT(text, 56);
_Static_assert(sizeof(struct caissa_params) == 64, "the parameter block has 64 bytes");

#define CAISSA ((volatile struct caissa_params *)(CAISSA_BASE + 0x40))

/* Is the core there, with the interface of this header? Ask before the first call: a file may be missing. */
static inline uint8_t caissa_is_loaded(void)
{
    const volatile uint8_t *name = (const volatile uint8_t *)(CAISSA_BASE + 0x20);

    /* In ASCII, whatever the compiler makes of a string. */
    return name[0] == 0x43 && name[1] == 0x41 && name[2] == 0x49 && name[3] == 0x53 && name[4] == 0x53
           && name[5] == 0x41 && name[6] == 2;
}

static inline uint8_t caissa_call(uint8_t entry)
{
    ((void (*)(void))(CAISSA_BASE + entry))();
    return CAISSA->status;
}

/* The piece on a square between calls, and in every event but the tick. */
static inline uint8_t caissa_piece_at(uint8_t square)
{
    return (*(const volatile uint8_t *const volatile *)(CAISSA_BASE + 0x3D))[square];
}

/* ---- for a user interface ---- */

/* They return their status: CAISSA->status stays as it was if that is CAISSA_BUSY or CAISSA_NOT_THINKING. Those that take
 * something have written it by then, so do not call them from the hook: after it the core says what it says in the next
 * event, but in the last event of a command side and the move stay as you wrote them. */
static inline uint8_t caissa_command(uint16_t entry) { return ((uint8_t (*)(void))(CAISSA_BASE + entry))(); }

static inline uint8_t caissa_new_game(void) { return caissa_command(CAISSA_NEW_GAME); }
static inline uint8_t caissa_from_fen(const char *fen)              /* as caissa_set_fen */
{
    CAISSA->in = fen;
    return caissa_command(CAISSA_FROM_FEN);
}
static inline uint8_t caissa_from_board(const uint8_t *board)       /* as caissa_set_board */
{
    CAISSA->in = board;
    return caissa_command(CAISSA_FROM_BOARD);
}

/* promotion: 0, or CAISSA_N to CAISSA_Q. */
static inline uint8_t caissa_play(uint8_t from, uint8_t to, uint8_t promotion)
{
    CAISSA->from = from;
    CAISSA->to = to;
    CAISSA->promotion = promotion;
    return caissa_command(CAISSA_PLAY);
}
static inline uint8_t caissa_back(void) { return caissa_command(CAISSA_BACK); }

/* The core thinks within the limits, and plays; or only says what it would play. */
static inline uint8_t caissa_go(void) { return caissa_command(CAISSA_GO); }
static inline uint8_t caissa_hint(void) { return caissa_command(CAISSA_HINT); }

/* While the other side is to move: the core expects a move and thinks about its answer. When the move comes the tick or an
 * interrupt writes it to from, to and promotion and calls CAISSA_ASM(CAISSA_REPLY). CAISSA_DONE: that and the answer are
 * played. CAISSA_NO_ANSWER: nothing is, go on with caissa_play and caissa_go. */
static inline uint8_t caissa_ponder(void) { return caissa_command(CAISSA_PONDER); }

/* loser: 0 or CAISSA_BLACK. */
static inline uint8_t caissa_resign(uint8_t loser)
{
    CAISSA->side = loser;
    return caissa_command(CAISSA_RESIGN);
}
static inline uint8_t caissa_flag(uint8_t loser)
{
    CAISSA->side = loser;
    return caissa_command(CAISSA_FLAG);
}
static inline uint8_t caissa_draw(void) { return caissa_command(CAISSA_DRAW); }

/* Where the piece on this square can go: count squares, 1 byte each, at list. */
static inline uint8_t caissa_targets(uint8_t from)
{
    CAISSA->from = from;
    return caissa_command(CAISSA_TARGETS);
}

/* From from, to and promotion to text, as e7e8q, and back. */
static inline uint8_t caissa_write_text(void) { return caissa_command(CAISSA_WRITE_TEXT); }
static inline uint8_t caissa_read_text(void) { return caissa_command(CAISSA_READ_TEXT); }

/* Only when no command runs any more, though one has not returned: the program was broken off. See INTEGRATION.md. */
static inline uint8_t caissa_reset(void) { return caissa_command(CAISSA_RESET); }

/* They end the search that runs: for C in the events of the hook but the tick. That and an interrupt are in assembly, and
 * have the address from CAISSA_ASM. */
static inline uint8_t caissa_move_now(void) { return caissa_command(CAISSA_MOVE_NOW); }
static inline uint8_t caissa_cancel(void) { return caissa_command(CAISSA_CANCEL); }

/* ---- the bare core ---- */

/* A new game from the usual position. */
static inline uint8_t caissa_init(void) { return caissa_call(CAISSA_INIT); }

/* A new game from a FEN: ASCII, ends with a 0, 255 characters at most. */
static inline uint8_t caissa_set_fen(const char *fen)
{
    CAISSA->in = fen;
    return caissa_call(CAISSA_SET_FEN);
}

/* A new game from 70 bytes: see API.md. */
static inline uint8_t caissa_set_board(const uint8_t *board)
{
    CAISSA->in = board;
    return caissa_call(CAISSA_SET_BOARD);
}

/* Plays a move of either side, if it is legal. */
static inline uint8_t caissa_make(uint16_t move)
{
    CAISSA->move = move;
    return caissa_call(CAISSA_MAKE);
}

/* Takes back the last move in log. */
static inline uint8_t caissa_take_back(void) { return caissa_call(CAISSA_TAKE_BACK); }

/* Both write count, list and game_state. */
static inline uint8_t caissa_legal(void) { return caissa_call(CAISSA_LEGAL); }
static inline uint8_t caissa_state(void) { return caissa_call(CAISSA_STATE); }

/* Looks for the best move within the limits, and does not play it. */
static inline uint8_t caissa_search(void) { return caissa_call(CAISSA_SEARCH); }

/* Ends the search that runs, or the next one if none does. An interrupt calls CAISSA_BASE + CAISSA_STOP itself. */
static inline void caissa_stop(void) { ((void (*)(void))(CAISSA_BASE + CAISSA_STOP))(); }

#endif
