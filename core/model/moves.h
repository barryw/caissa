/* Staged move generation, legality, and exchange evaluation.
 *
 * Generation order is part of the reference; the 6502 core must reproduce it:
 *  - pieces in list order, slot 0 (the king) to 15;
 *  - king and queen try LINE_STEP[0..7], rook [0..3], bishop [4..7], knight
 *    KNIGHT_STEP[0..7]; sliders go outward along each step before the next;
 *  - castling follows the king's steps, short side first;
 *  - a pawn captures toward the h-file, then the a-file, then pushes one, then
 *    two squares; each promotion is written queen, rook, bishop, knight.
 * gen_captures and gen_quiets each make that pass and write only their share.
 */
#ifndef MOVES_H
#define MOVES_H

#include "position.h"

/* Room for a position's captures and quiet moves together. The generators do
 * not check the buffer; they rely on pos_from_fen rejecting material no game can
 * give. Within that limit the most moves found by search is 218, not proven. */
#define MAX_MOVES 224

/* Both write pseudo-legal moves to out and return how many. A pseudo-legal move
 * may leave the king attacked, and castling may start in, pass through or end
 * in check; move_legal decides. */
int gen_captures(const Position *p, Move *out);   /* captures, en passant, all promotions */
int gen_quiets(const Position *p, Move *out);     /* everything else, with castling */

/* Would one of the generators emit m here? Exact for all 65536 values of m. */
bool move_pseudo_legal(const Position *p, Move m);

/* Is a pseudo-legal move legal? Test this before pos_make: pos_make followed by
 * an attack test would miss castling out of or through check. */
bool move_legal(const Position *p, Move m);

/* The same when the caller already has in_check(p). That answer holds for every
 * move of a position, so asking once saves an attack test per move. */
bool move_legal_if(const Position *p, Move m, bool checked);

/* Does a legal quiet move attack the enemy king? Says yes to every castling move,
 * which moves two pieces. */
bool quiet_gives_check(const Position *p, Move m);

/* These functions briefly write to the board through the const pointer and
 * restore it, so p must not point to an object defined const. */

bool in_check(const Position *p);   /* side to move */

/* Does a pseudo-legal move win (1), keep (0) or lose (-1) material once all
 * captures on its target square are played out? Either side may stop capturing
 * when going on would cost it.
 *  - Values: pawn 1, knight 3, bishop 3, rook 5, queen 9.
 *  - The least valuable attacker goes first, in the order pawn, knight, bishop,
 *    rook, queen, king; between equals, the lowest LINE_STEP index seen from
 *    the target. Attackers standing behind others join as the line opens.
 *  - En passant wins a pawn, and the captured pawn no longer blocks lines.
 *  - A promoting move gains the new piece less a pawn and risks the new piece.
 *    A pawn that recaptures on its last rank becomes a queen.
 *  - A king recaptures only when no enemy attacker is left. A king's own move
 *    is assumed legal, so it cannot be recaptured.
 *  - Pins and checks elsewhere are ignored.
 * A move that captures nothing is judged the same way, as a capture of nothing. */
int8_t exchange_sign(const Position *p, Move m);

#endif
