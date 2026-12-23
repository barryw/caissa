#include "moves.h"

/* What joins two squares, by (to - from) as a byte: 0 nothing, 1 to 8 the line
 * LINE_STEP[n - 1], KNIGHT_JUMP a knight's jump. Any two squares on the board
 * give a byte that means the same thing everywhere. */
enum { FIRST_DIAGONAL = 5, KNIGHT_JUMP = 9 };

#define VECTOR(n) [(n) & 0xFF]
#define LINE(step, id) \
    VECTOR(step) = id, VECTOR(2 * (step)) = id, VECTOR(3 * (step)) = id, \
    VECTOR(4 * (step)) = id, VECTOR(5 * (step)) = id, VECTOR(6 * (step)) = id, \
    VECTOR(7 * (step)) = id

static const uint8_t JOINED[256] = {
    LINE(1, 1), LINE(-1, 2), LINE(16, 3), LINE(-16, 4),
    LINE(17, 5), LINE(15, 6), LINE(-15, 7), LINE(-17, 8),
    VECTOR(33) = KNIGHT_JUMP, VECTOR(31) = KNIGHT_JUMP,
    VECTOR(18) = KNIGHT_JUMP, VECTOR(14) = KNIGHT_JUMP,
    VECTOR(-14) = KNIGHT_JUMP, VECTOR(-18) = KNIGHT_JUMP,
    VECTOR(-31) = KNIGHT_JUMP, VECTOR(-33) = KNIGHT_JUMP,
};

static uint8_t pawn_step(uint8_t side) { return side == WHITE ? 0x10 : 0xF0; }

/* First or last rank. A pawn moving there promotes. */
static bool on_end_rank(uint8_t sq)
{
    uint8_t rank = sq & 0x70;
    return rank == 0x00 || rank == 0x70;
}

/* ---- generation ---- */

/* The side to move has the right, and nothing stands between king and rook. */
static bool can_castle(const Position *p, bool long_side)
{
    uint8_t right = long_side ? CASTLE_WQ : CASTLE_WK;
    const uint8_t *home = p->board;

    if (p->side == BLACK) {
        right <<= 2;
        home += 0x70;
    }
    if (!(p->castle & right)) return false;
    if (long_side) return home[1] == EMPTY && home[2] == EMPTY && home[3] == EMPTY;
    return home[5] == EMPTY && home[6] == EMPTY;
}

static int add_pawn_move(Move *out, int n, uint8_t from, uint8_t to)
{
    if (!on_end_rank(to)) {
        out[n++] = move_new(from, to, EMPTY);
        return n;
    }
    for (uint8_t promotion = QUEEN; promotion >= KNIGHT; promotion--)
        out[n++] = move_new(from, to, promotion);
    return n;
}

static int gen_pawn(const Position *p, Move *out, int n, uint8_t from, bool captures)
{
    uint8_t up = pawn_step(p->side), push = from + up;

    if (captures)
        for (uint8_t i = 0; i < 2; i++) {
            uint8_t to = push + LINE_STEP[i];
            if (OFF_BOARD(to)) continue;
            if (p->board[to] == EMPTY ? to == p->ep : PIECE_SIDE(p->board[to]) != p->side)
                n = add_pawn_move(out, n, from, to);
        }
    if (p->board[push] != EMPTY || on_end_rank(push) != captures) return n;
    n = add_pawn_move(out, n, from, push);
    if (!captures && (from & 0x70) == (p->side == WHITE ? 0x10 : 0x60)
        && p->board[(uint8_t)(push + up)] == EMPTY)
        out[n++] = move_new(from, push + up, EMPTY);
    return n;
}

static int generate(const Position *p, Move *out, bool captures)
{
    int n = 0;

    for (uint8_t slot = 0; slot < 16; slot++) {
        uint8_t from = p->list_sq[p->side][slot];
        if (from == NONE) continue;
        uint8_t type = PIECE_TYPE(p->list_piece[p->side][slot]);
        if (type == PAWN) {
            n = gen_pawn(p, out, n, from, captures);
            continue;
        }

        const uint8_t *steps = type == KNIGHT ? KNIGHT_STEP : LINE_STEP;
        bool slides = type != KNIGHT && type != KING;
        uint8_t end = type == ROOK ? 4 : 8;
        for (uint8_t i = type == BISHOP ? 4 : 0; i < end; i++) {
            uint8_t to = from;
            do {
                to += steps[i];
                if (OFF_BOARD(to)) break;
                if (p->board[to] != EMPTY) {
                    if (captures && PIECE_SIDE(p->board[to]) != p->side)
                        out[n++] = move_new(from, to, EMPTY);
                    break;
                }
                if (!captures) out[n++] = move_new(from, to, EMPTY);
            } while (slides);
        }
        if (type == KING && !captures) {
            if (can_castle(p, false)) out[n++] = move_new(from, from + 2, EMPTY);
            if (can_castle(p, true)) out[n++] = move_new(from, from - 2, EMPTY);
        }
    }
    return n;
}

int gen_captures(const Position *p, Move *out) { return generate(p, out, true); }
int gen_quiets(const Position *p, Move *out)   { return generate(p, out, false); }

bool move_pseudo_legal(const Position *p, Move m)
{
    uint8_t from = move_from(m), to = move_to(m), vector = to - from;
    uint8_t piece = p->board[from], target = p->board[to], joined;
    bool promotion_bits = m & 0x8800;

    if (m & 0x0088) return false;
    if (piece == EMPTY || PIECE_SIDE(piece) != p->side) return false;
    if (target != EMPTY && PIECE_SIDE(target) == p->side) return false;

    if (PIECE_TYPE(piece) == PAWN) {
        uint8_t up = pawn_step(p->side);
        if (promotion_bits && !on_end_rank(to)) return false;
        if (vector == up) return target == EMPTY;
        if (vector == (uint8_t)(up + up))
            return (from & 0x70) == (p->side == WHITE ? 0x10 : 0x60)
                && target == EMPTY && p->board[(uint8_t)(from + up)] == EMPTY;
        if (vector == (uint8_t)(up + 1) || vector == (uint8_t)(up - 1))
            return target != EMPTY || to == p->ep;
        return false;
    }
    if (promotion_bits) return false;

    joined = JOINED[vector];
    if (joined == 0) return false;
    switch (PIECE_TYPE(piece)) {
    case KNIGHT: return joined == KNIGHT_JUMP;
    case KING:
        if (vector == 0x02) return can_castle(p, false);
        if (vector == 0xFE) return can_castle(p, true);
        return joined != KNIGHT_JUMP && vector == LINE_STEP[joined - 1];
    case BISHOP: if (joined < FIRST_DIAGONAL) return false; break;
    case ROOK:   if (joined >= FIRST_DIAGONAL) return false; break;
    }
    if (joined == KNIGHT_JUMP) return false;
    for (uint8_t sq = from + LINE_STEP[joined - 1]; sq != to; sq += LINE_STEP[joined - 1])
        if (p->board[sq] != EMPTY) return false;
    return true;
}

/* ---- legality ---- */

bool in_check(const Position *p)
{
    return square_attacked(p, p->list_sq[p->side][0], p->side ^ 1);
}

bool move_legal_if(const Position *p, Move m, bool checked)
{
    /* Plays the move on the bare board for the attack test, then puts it back,
     * so the caller never sees a change. */
    uint8_t *board = (uint8_t *)p->board;
    uint8_t from = move_from(m), to = move_to(m), them = p->side ^ 1;
    uint8_t piece = board[from], captured = board[to], passed = EMPTY;
    uint8_t king = p->list_sq[p->side][0];
    bool en_passant = PIECE_TYPE(piece) == PAWN && to == p->ep, legal;

    if (from == king) {
        uint8_t vector = to - from;
        if (vector == 0x02 || vector == 0xFE) {
            uint8_t crossed = vector == 0x02 ? from + 1 : from - 1;
            if (checked || square_attacked(p, crossed, them)) return false;
        }
        king = to;
    } else if (!checked && !en_passant) {
        uint8_t joined = JOINED[(uint8_t)(from - king)];
        if (joined == 0 || joined == KNIGHT_JUMP) return true;
    }

    board[from] = EMPTY;
    board[to] = piece;
    if (en_passant) {
        passed = board[to ^ 0x10];
        board[to ^ 0x10] = EMPTY;
    }
    legal = !square_attacked(p, king, them);
    if (en_passant) board[to ^ 0x10] = passed;
    board[to] = captured;
    board[from] = piece;
    return legal;
}

bool move_legal(const Position *p, Move m)
{
    return move_legal_if(p, m, in_check(p));
}

bool quiet_gives_check(const Position *p, Move m)
{
    uint8_t *board = (uint8_t *)p->board;
    uint8_t from = move_from(m), to = move_to(m), vector = to - from;
    uint8_t king = p->list_sq[p->side ^ 1][0], piece = board[from];
    uint8_t opened = JOINED[(uint8_t)(from - king)];
    bool gives;

    if (PIECE_TYPE(piece) == KING && (vector == 0x02 || vector == 0xFE)) return true;
    if (JOINED[(uint8_t)(to - king)] == 0 && (opened == 0 || opened == KNIGHT_JUMP)) return false;

    board[from] = EMPTY;
    board[to] = piece;
    gives = square_attacked(p, king, p->side);
    board[to] = EMPTY;
    board[from] = piece;
    return gives;
}

/* ---- exchanges ---- */

static const uint8_t VALUE[7] = { [PAWN] = 1, [KNIGHT] = 3, [BISHOP] = 3, [ROOK] = 5, [QUEEN] = 9 };

/* Who can still capture on a square. A piece that captures leaves its line, so
 * the next piece out takes its place; the board itself is never changed. */
typedef struct Attackers {
    uint8_t front[8];     /* nearest piece left along each LINE_STEP, or NONE */
    uint8_t knights[2];   /* knights left, by side */
} Attackers;

enum { BY_KNIGHT = 8 };   /* stands in for a line index */

/* Nearest piece from sq along a line, looking through two vacated squares. */
static uint8_t next_piece(const Position *p, uint8_t sq, uint8_t line, uint8_t gone1, uint8_t gone2)
{
    for (;;) {
        sq += LINE_STEP[line];
        if (OFF_BOARD(sq)) return NONE;
        if (p->board[sq] != EMPTY && sq != gone1 && sq != gone2) return sq;
    }
}

/* Side's least valuable attacker of `to`: a line, BY_KNIGHT, or NONE. */
static uint8_t least_attacker(const Position *p, const Attackers *a, uint8_t to, uint8_t side,
                              uint8_t *type)
{
    uint8_t best = NONE, pawn_lines = side == WHITE ? 6 : 4;   /* and the next one */

    *type = NONE;
    if (a->knights[side]) {
        best = BY_KNIGHT;
        *type = KNIGHT;
    }
    for (uint8_t line = 0; line < 8; line++) {
        uint8_t sq = a->front[line], found;
        if (sq == NONE || PIECE_SIDE(p->board[sq]) != side) continue;
        found = PIECE_TYPE(p->board[sq]);
        if (found >= *type) continue;
        switch (found) {
        case PAWN:   if ((line & 6) != pawn_lines) continue;   /* fall through */
        case KING:   if (sq != (uint8_t)(to + LINE_STEP[line])) continue; break;
        case KNIGHT: continue;
        case BISHOP: if (line < 4) continue; break;
        case ROOK:   if (line >= 4) continue; break;
        }
        best = line;
        *type = found;
    }
    return best;
}

int8_t exchange_sign(const Position *p, Move m)
{
    uint8_t from = move_from(m), to = move_to(m), side = p->side;
    uint8_t type = PIECE_TYPE(p->board[from]), passed = NONE;
    int8_t score = VALUE[PIECE_TYPE(p->board[to])];   /* for the side to move */
    int8_t low = -1, high = 1;   /* what each side is already sure of, within the sign */
    Attackers a = { .knights = { 0, 0 } };

    if (type == KING) return score != 0;
    if (type == PAWN) {
        if (to == p->ep) {
            passed = to ^ 0x10;
            score = VALUE[PAWN];
        } else if (on_end_rank(to)) {
            type = move_promotion(m);
            score += VALUE[type] - VALUE[PAWN];
        }
    }

    for (uint8_t i = 0; i < 8; i++) {
        uint8_t sq = to + KNIGHT_STEP[i];
        a.front[i] = next_piece(p, to, i, from, passed);
        if (!OFF_BOARD(sq) && sq != from && PIECE_TYPE(p->board[sq]) == KNIGHT)
            a.knights[PIECE_SIDE(p->board[sq])]++;
    }

    for (;;) {
        uint8_t on_square = VALUE[type], attacker, unused;

        /* The side about to capture may stop here instead. */
        side ^= 1;
        if (side != p->side) {
            if (score <= low) return low;
            if (score < high) high = score;
        } else {
            if (score >= high) return high;
            if (score > low) low = score;
        }

        attacker = least_attacker(p, &a, to, side, &type);
        if (attacker == BY_KNIGHT) a.knights[side]--;
        else if (attacker != NONE)
            a.front[attacker] = next_piece(p, a.front[attacker], attacker, from, passed);
        if (attacker == NONE
            || (type == KING && least_attacker(p, &a, to, side ^ 1, &unused) != NONE))
            return side != p->side ? high : low;

        if (type == PAWN && on_end_rank(to)) {
            type = QUEEN;
            on_square += VALUE[QUEEN] - VALUE[PAWN];
        }
        if (side == p->side) score += on_square;
        else score -= on_square;
    }
}
