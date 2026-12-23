/* Board state: piece lists, exact make/unmake, hash, and repetition.
 *
 * Reference for the 6502 core. State is bytes indexed by square, slot, or ply.
 * The 32-bit hash is only ever XORed and compared, so it splits into bytes.
 */
#ifndef POSITION_H
#define POSITION_H

#include <stdbool.h>
#include <stdint.h>

#include "eval.h"

/* Low byte: from; high byte: to (0x88 squares, a1 = 0x00, h1 = 0x07, a8 = 0x70).
 * Promotion is 0=Q 1=R 2=B 3=N, its low bit in bit 3 of the high byte and its
 * high bit in bit 7. A promotion is any pawn move to the last rank. 0 = none. */
typedef uint16_t Move;

enum { EMPTY, PAWN, KNIGHT, BISHOP, ROOK, QUEEN, KING };  /* black pieces add 8 */
enum { WHITE, BLACK };
enum { CASTLE_WK = 1, CASTLE_WQ = 2, CASTLE_BK = 4, CASTLE_BQ = 8 };

#define PIECE_TYPE(piece) ((piece) & 7)
#define PIECE_SIDE(piece) ((piece) >> 3)
#define OFF_BOARD(sq)     ((sq) & 0x88)

#define NONE      0xFF   /* no square, no slot */
#define MAX_PLY   32     /* moves that can be made and not yet unmade */
#define MAX_GAME_HISTORY 100   /* committed positions kept for repetition */
#define MAX_HISTORY (MAX_GAME_HISTORY + MAX_PLY)

/* Square steps, wrapping as bytes. Lines: right, left, up, down, then the
 * diagonals. Move generation order follows both tables. */
extern const uint8_t LINE_STEP[8];
extern const uint8_t KNIGHT_STEP[8];

typedef struct Position {
    uint32_t hash;
    uint16_t fullmove;           /* as of ply 0 */
    uint8_t side;                /* to move */
    uint8_t castle;
    uint8_t ep;                  /* NONE unless an en passant capture is legal now */
    uint8_t halfmove;            /* stops at 255 */
    uint8_t reversible;          /* newest history entries that could still repeat */
    uint8_t game_history;        /* history entries that came from pos_commit */
    uint8_t ply;                 /* moves made since the last commit */
    uint8_t others[2];           /* pieces of each side besides the king */

    EvalState eval;              /* kept up to date by make and unmake */

    uint8_t board[128];          /* piece on each square */
    uint8_t slot[128];           /* its list slot; NONE when the square is empty */
    uint8_t list_sq[2][16];      /* NONE when unused or captured; king is slot 0 */
    uint8_t list_piece[2][16];   /* same code as board; kept after capture */

    /* Undo, indexed by ply. Entries at ply and above are leftovers. A null move
     * writes only castle, ep, halfmove and reversible; the rest of its entry is
     * a leftover too. */
    uint8_t undo_from[MAX_PLY];
    uint8_t undo_to[MAX_PLY];
    uint8_t undo_piece[MAX_PLY];     /* mover before any promotion */
    uint8_t undo_cap_sq[MAX_PLY];    /* NONE when nothing was captured */
    uint8_t undo_cap_slot[MAX_PLY];
    uint8_t undo_castle[MAX_PLY];
    uint8_t undo_ep[MAX_PLY];
    uint8_t undo_halfmove[MAX_PLY];
    uint8_t undo_reversible[MAX_PLY];

    /* Hashes of earlier positions, oldest first: game_history committed ones,
     * then one per ply. Entries past those are leftovers. */
    uint32_t history[MAX_HISTORY];
} Position;

static inline uint8_t move_from(Move m) { return m & 0x77; }
static inline uint8_t move_to(Move m)   { return (m >> 8) & 0x77; }

/* Piece type chosen if this move promotes; QUEEN for every other move. */
static inline uint8_t move_promotion(Move m)
{
    uint8_t to = m >> 8;
    return QUEEN - (((to >> 3) & 1) | ((to >> 6) & 2));
}

/* promotion: QUEEN, ROOK, BISHOP or KNIGHT, or EMPTY for other moves. */
static inline Move move_new(uint8_t from, uint8_t to, uint8_t promotion)
{
    uint8_t code = promotion ? QUEEN - promotion : 0;
    return (Move)(((to | (code & 1) << 3 | (code & 2) << 6) << 8) | from);
}

/* Reads a six-field FEN. Returns false, leaving *p unusable, when the text is
 * malformed, a side has no king, two kings, or more than 16 pieces, a pawn is
 * on the first or last rank, or the side not to move is in check. Also false
 * when a side has material no game can give it: its pawns, plus knights,
 * bishops and rooks beyond two of each, plus queens beyond one, exceed 8.
 * MAX_MOVES in moves.h relies on that limit.
 *
 * Corrected instead of rejected:
 *  - a castling right without its king and rook at home is cleared;
 *  - an en passant square is cleared when it does not follow from a double pawn
 *    push, or when no legal capture on it exists (so pos_to_fen prints "-");
 *  - a halfmove clock over 255 becomes 255, a move number over 65535 becomes
 *    65535, and move number 0 becomes 1. */
bool pos_from_fen(Position *p, const char *fen);
void pos_to_fen(const Position *p, char out[96]);

/* Moves must be pseudo-legal. At most MAX_PLY may be outstanding. pos_make may
 * leave the mover in check; the caller tests that and unmakes. */
void pos_make(Position *p, Move m);
void pos_unmake(Position *p);
void pos_make_null(Position *p);     /* pass; earlier positions stop counting as repeats */
void pos_unmake_null(Position *p);

/* Plays a legal game move and resets ply; it cannot be unmade. Like pos_make it
 * needs ply < MAX_PLY. Positions since
 * the last capture or pawn move stay visible to pos_is_repetition, up to the
 * newest MAX_GAME_HISTORY. The 50-move rule already allows a draw by then. */
void pos_commit(Position *p, Move m);

/* Has the current position occurred since the last irreversible move? */
bool pos_is_repetition(const Position *p);

/* Would it have after this quiet move? No for castling, which cannot repeat. */
bool pos_would_repeat(const Position *p, Move m);

uint32_t pos_compute_hash(const Position *p);   /* from scratch, for checking */

/* Does by_side attack sq? Whatever stands on sq is ignored. */
bool square_attacked(const Position *p, uint8_t sq, uint8_t by_side);

#endif
