/* The Caissa chess core for a host in C. EMBEDDING.md says what each call and each field does; api.s is the contract.
 *
 * The host loads the image at CAISSA_BASE, fills in the fields of CAISSA that a call reads, calls, and reads the
 * answer there. Define CAISSA_BASE before including this if the image was built with another BASE.
 *
 * While a call runs the core uses the zero page from ZP on ($02 to $5A by default), and so does the compiler. Compiled
 * code is fine again on return, but an interrupt and the callback must be in assembly, with their variables
 * elsewhere, or the image needs a ZP that the compiler does not use. */
#ifndef CAISSA_CORE_H
#define CAISSA_CORE_H

#include <stddef.h>
#include <stdint.h>

#ifndef CAISSA_BASE
#define CAISSA_BASE 0x2000
#endif

/* The entries of the jump table, from CAISSA_BASE on, for assembly too. */
#define CAISSA_INIT      0x00
#define CAISSA_SET_FEN   0x03
#define CAISSA_SET_BOARD 0x06
#define CAISSA_MAKE      0x09
#define CAISSA_TAKE_BACK 0x0C
#define CAISSA_LEGAL     0x0F
#define CAISSA_STATE     0x12
#define CAISSA_SEARCH    0x15
#define CAISSA_STOP      0x18

/* The answer of a call: status. */
enum {
    CAISSA_DONE = 0,
    CAISSA_BAD_POSITION = 1,        /* set_fen, set_board: refused, and there is no position now */
    CAISSA_BAD_MOVE = 2,            /* make: not legal, nothing changed */
    CAISSA_NO_TAKE_BACK = 3,        /* take_back: no move in the log, it missed one, or none is set */
    CAISSA_NO_POSITION = 4,         /* any call that needs one */
    CAISSA_NO_LIMIT = 5             /* search: it would never end, or jiffies without callback */
};

/* What legal and state say of the game: game_state. From CAISSA_REPEATED on it is a draw. */
enum {
    CAISSA_IN_PLAY = 0,
    CAISSA_CHECK = 1,
    CAISSA_CHECKMATE = 2,
    CAISSA_STALEMATE = 3,
    CAISSA_REPEATED = 4,            /* the position is there for the third time */
    CAISSA_FIFTY_MOVES = 5,
    CAISSA_INSUFFICIENT = 6         /* nobody can mate */
};

#define CAISSA_USE_BOOK 1           /* flags */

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
    void (*callback)(void);         /* in assembly: see EMBEDDING.md */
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
    uint8_t reserved[27];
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
CAISSA_AT(reserved, 37);
_Static_assert(sizeof(struct caissa_params) == 64, "the parameter block has 64 bytes");

#define CAISSA ((volatile struct caissa_params *)(CAISSA_BASE + 0x40))

/* Is the core there, with the interface of this header? Ask before the first call: a file may be missing. */
static inline uint8_t caissa_is_loaded(void)
{
    const volatile uint8_t *name = (const volatile uint8_t *)(CAISSA_BASE + 0x20);

    /* In ASCII, whatever the compiler makes of a string. */
    return name[0] == 0x43 && name[1] == 0x41 && name[2] == 0x49 && name[3] == 0x53 && name[4] == 0x53
           && name[5] == 0x41 && name[6] == 1;
}

static inline uint8_t caissa_call(uint8_t entry)
{
    ((void (*)(void))(CAISSA_BASE + entry))();
    return CAISSA->status;
}

/* A new game from the usual position. */
static inline uint8_t caissa_init(void) { return caissa_call(CAISSA_INIT); }

/* A new game from a FEN: ASCII, ends with a 0, 255 characters at most. */
static inline uint8_t caissa_set_fen(const char *fen)
{
    CAISSA->in = fen;
    return caissa_call(CAISSA_SET_FEN);
}

/* A new game from 70 bytes: see EMBEDDING.md. */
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
