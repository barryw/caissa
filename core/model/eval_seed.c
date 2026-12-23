/* Seed evaluation, only to start self-play: material and a small centre bonus.
 * The king gets no bonus, or it would walk to the middle in the first games. */
#include "position.h"

#include <string.h>

#define LIMIT 10000

static const int16_t VALUE[7] = { 0, 100, 300, 300, 500, 900, 0 };

/* d: files from the d/e pair plus ranks from the 4th/5th pair, 0 to 6.
 * CENTRE[d] = 20 * (6 - d) / 6, rounded. */
static const uint8_t FROM_MIDDLE[8] = { 3, 2, 1, 0, 0, 1, 2, 3 };
static const uint8_t CENTRE[7] = { 20, 17, 13, 10, 7, 3, 0 };

/* |score| <= 10600: nine queens, two each of rook, bishop and knight (10300)
 * and 15 bonuses of 20, against a bare king. So int16_t holds it,
 * also halfway through a move, when the board has no more than that. */
void eval_piece(Position *p, uint8_t piece, uint8_t sq, int8_t sign)
{
    uint8_t type = PIECE_TYPE(piece);
    int16_t value = VALUE[type];

    if (type != KING) value += CENTRE[FROM_MIDDLE[sq & 7] + FROM_MIDDLE[sq >> 4]];

    if ((sign < 0) != (PIECE_SIDE(piece) == BLACK)) p->eval.score -= value;
    else p->eval.score += value;
}

void eval_reset(Position *p)
{
    memset(&p->eval, 0, sizeof p->eval);
    for (uint8_t side = 0; side < 2; side++)
        for (uint8_t i = 0; i < 16; i++)
            if (p->list_sq[side][i] != NONE)
                eval_piece(p, p->list_piece[side][i], p->list_sq[side][i], 1);
}

void eval_clear(void) { }     /* it caches nothing */

int16_t eval(const Position *p)
{
    int16_t score = p->side == WHITE ? p->eval.score : -p->eval.score;

    return score > LIMIT ? LIMIT : score < -LIMIT ? -LIMIT : score;
}
