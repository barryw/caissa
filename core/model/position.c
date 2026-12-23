#include "position.h"

#include <assert.h>
#include <string.h>

#include "hash_keys.h"   /* generated: build/hash_keys.h */

/* Castling rights lost when a move starts or ends on a square. */
static const uint8_t CASTLE_LOST[128] = {
    [0x00] = CASTLE_WQ, [0x04] = CASTLE_WK | CASTLE_WQ, [0x07] = CASTLE_WK,
    [0x70] = CASTLE_BQ, [0x74] = CASTLE_BK | CASTLE_BQ, [0x77] = CASTLE_BK,
};

const uint8_t LINE_STEP[8] = { 0x01, 0xFF, 0x10, 0xF0, 0x11, 0x0F, 0xF1, 0xEF };
const uint8_t KNIGHT_STEP[8] = { 0x21, 0x1F, 0x12, 0x0E, 0xF2, 0xEE, 0xE1, 0xDF };

static const char PIECE_CHAR[] = ".PNBRQK..pnbrqk";   /* by piece code */

static uint32_t piece_key(uint8_t piece, uint8_t sq)
{
    return HASH_PIECE[PIECE_TYPE(piece) - 1][sq | (piece & 8)];
}

bool square_attacked(const Position *p, uint8_t sq, uint8_t by_side)
{
    const uint8_t *board = p->board;
    uint8_t color = by_side << 3;
    uint8_t behind = by_side == WHITE ? 0xF0 : 0x10;   /* toward the attacker's pawns */

    for (uint8_t i = 0; i < 2; i++) {
        uint8_t s = sq + behind + LINE_STEP[i];
        if (!OFF_BOARD(s) && board[s] == (PAWN | color)) return true;
    }
    for (uint8_t i = 0; i < 8; i++) {
        uint8_t s = sq + KNIGHT_STEP[i];
        if (!OFF_BOARD(s) && board[s] == (KNIGHT | color)) return true;
    }
    for (uint8_t i = 0; i < 8; i++) {
        uint8_t slider = (i < 4 ? ROOK : BISHOP) | color;
        uint8_t s = sq + LINE_STEP[i];
        if (OFF_BOARD(s)) continue;
        if (board[s] == (KING | color)) return true;
        while (board[s] == EMPTY) {
            s += LINE_STEP[i];
            if (OFF_BOARD(s)) break;
        }
        if (!OFF_BOARD(s) && (board[s] == slider || board[s] == (QUEEN | color))) return true;
    }
    return false;
}

/* Can the side to move legally capture on ep, just passed by an enemy pawn?
 * Tries each capture on the board and puts it back. */
static bool ep_capture_legal(Position *p, uint8_t ep)
{
    uint8_t *board = p->board;
    uint8_t us = p->side, king = p->list_sq[us][0];
    uint8_t pushed_sq = ep ^ 0x10, pushed = board[pushed_sq];
    uint8_t pawn = PAWN | us << 3;
    bool legal = false;

    for (uint8_t i = 0; i < 2 && !legal; i++) {
        uint8_t from = i ? pushed_sq + 1 : pushed_sq - 1;
        if (OFF_BOARD(from) || board[from] != pawn) continue;
        board[from] = board[pushed_sq] = EMPTY;
        board[ep] = pawn;
        legal = !square_attacked(p, king, us ^ 1);
        board[from] = pawn;
        board[pushed_sq] = pushed;
        board[ep] = EMPTY;
    }
    return legal;
}

/* ---- make and unmake ---- */

/* Moves a piece on the board and in its list. The hash is separate because
 * unmake restores it whole. */
static void relocate(Position *p, uint8_t side, uint8_t from, uint8_t to)
{
    uint8_t slot = p->slot[from];

    p->board[to] = p->board[from];
    p->slot[to] = slot;
    p->list_sq[side][slot] = to;
    p->board[from] = EMPTY;
    p->slot[from] = NONE;
}

/* The rook's squares when a king castles to king_to. */
static uint8_t castle_rook_from(uint8_t king_to) { return king_to & 4 ? king_to + 1 : king_to - 2; }
static uint8_t castle_rook_to(uint8_t king_to)   { return king_to & 4 ? king_to - 1 : king_to + 1; }

static bool is_castling(uint8_t piece, uint8_t from, uint8_t to)
{
    uint8_t distance = to - from;
    return PIECE_TYPE(piece) == KING && (distance == 2 || distance == 0xFE);
}

/* Saves what every move changes, passes the turn, and forgets en passant. */
static void begin_ply(Position *p)
{
    uint8_t ply = p->ply;

    assert(ply < MAX_PLY);
    p->history[p->game_history + ply] = p->hash;
    p->undo_castle[ply] = p->castle;
    p->undo_ep[ply] = p->ep;
    p->undo_halfmove[ply] = p->halfmove;
    p->undo_reversible[ply] = p->reversible;
    p->ply++;

    if (p->ep != NONE) p->hash ^= HASH_EP[p->ep & 7];
    p->ep = NONE;
    p->hash ^= HASH_BLACK;
    p->side ^= 1;
}

static void end_ply(Position *p)
{
    uint8_t ply;

    assert(p->ply > 0);
    ply = --p->ply;
    p->side ^= 1;
    p->hash = p->history[p->game_history + ply];
    p->castle = p->undo_castle[ply];
    p->ep = p->undo_ep[ply];
    p->halfmove = p->undo_halfmove[ply];
    p->reversible = p->undo_reversible[ply];
}

void pos_make(Position *p, Move m)
{
    uint8_t from = move_from(m), to = move_to(m);
    uint8_t us = p->side, them = us ^ 1, ply = p->ply;
    uint8_t piece = p->board[from], type = PIECE_TYPE(piece);
    uint8_t cap_sq = NONE, lost;

    if (p->board[to] != EMPTY) cap_sq = to;
    else if (type == PAWN && to == p->ep) cap_sq = to ^ 0x10;

    begin_ply(p);
    p->undo_from[ply] = from;
    p->undo_to[ply] = to;
    p->undo_piece[ply] = piece;
    p->undo_cap_sq[ply] = cap_sq;

    if (cap_sq != NONE) {
        uint8_t slot = p->slot[cap_sq];
        p->undo_cap_slot[ply] = slot;
        p->hash ^= piece_key(p->board[cap_sq], cap_sq);
        eval_piece(p, p->board[cap_sq], cap_sq, -1);
        p->list_sq[them][slot] = NONE;
        p->others[them]--;
        p->board[cap_sq] = EMPTY;
        p->slot[cap_sq] = NONE;
    }

    p->hash ^= piece_key(piece, from);
    eval_piece(p, piece, from, -1);
    relocate(p, us, from, to);
    if (type == PAWN && ((to & 0x70) == 0x00 || (to & 0x70) == 0x70)) {
        piece = move_promotion(m) | us << 3;
        p->board[to] = piece;
        p->list_piece[us][p->slot[to]] = piece;
    }
    p->hash ^= piece_key(piece, to);
    eval_piece(p, piece, to, 1);

    if (is_castling(piece, from, to)) {
        uint8_t rook_from = castle_rook_from(to), rook_to = castle_rook_to(to);
        uint8_t rook = p->board[rook_from];
        p->hash ^= piece_key(rook, rook_from) ^ piece_key(rook, rook_to);
        eval_piece(p, rook, rook_from, -1);
        eval_piece(p, rook, rook_to, 1);
        relocate(p, us, rook_from, rook_to);
    }

    lost = p->castle & (CASTLE_LOST[from] | CASTLE_LOST[to]);
    if (lost) {
        p->hash ^= HASH_CASTLE[p->castle];
        p->castle ^= lost;
        p->hash ^= HASH_CASTLE[p->castle];
    }

    if (type == PAWN || cap_sq != NONE) {
        p->halfmove = 0;
        p->reversible = 0;
    } else {
        if (p->halfmove != 255) p->halfmove++;
        p->reversible++;
    }

    if (type == PAWN && (from ^ to) == 0x20 && ep_capture_legal(p, to ^ 0x10)) {
        p->ep = to ^ 0x10;
        p->hash ^= HASH_EP[p->ep & 7];
    }
}

void pos_unmake(Position *p)
{
    uint8_t ply, us, from, to, piece, cap_sq;

    end_ply(p);
    ply = p->ply;
    us = p->side;
    from = p->undo_from[ply];
    to = p->undo_to[ply];
    piece = p->undo_piece[ply];
    cap_sq = p->undo_cap_sq[ply];

    eval_piece(p, p->board[to], to, -1);
    eval_piece(p, piece, from, 1);
    relocate(p, us, to, from);
    p->board[from] = piece;                       /* undoes a promotion */
    p->list_piece[us][p->slot[from]] = piece;

    if (is_castling(piece, from, to)) {
        uint8_t rook_from = castle_rook_from(to), rook_to = castle_rook_to(to);
        uint8_t rook = p->board[rook_to];
        eval_piece(p, rook, rook_to, -1);
        eval_piece(p, rook, rook_from, 1);
        relocate(p, us, rook_to, rook_from);
    }

    if (cap_sq != NONE) {
        uint8_t them = us ^ 1, slot = p->undo_cap_slot[ply];
        p->board[cap_sq] = p->list_piece[them][slot];
        eval_piece(p, p->board[cap_sq], cap_sq, 1);
        p->slot[cap_sq] = slot;
        p->list_sq[them][slot] = cap_sq;
        p->others[them]++;
    }
}

void pos_make_null(Position *p)
{
    begin_ply(p);
    p->reversible = 0;
}

void pos_unmake_null(Position *p)
{
    end_ply(p);
}

/* ---- game history and repetition ---- */

/* fullmove is kept as of ply 0 so make and unmake need not touch it. */
static uint16_t current_fullmove(const Position *p)
{
    uint8_t started_black = p->side ^ (p->ply & 1);
    uint8_t black_moves = (p->ply + started_black) >> 1;

    return p->fullmove > 0xFFFF - black_moves ? 0xFFFF : p->fullmove + black_moves;
}

void pos_commit(Position *p, Move m)
{
    uint8_t stored, keep, drop;

    pos_make(p, m);

    p->fullmove = current_fullmove(p);

    /* Slide the entries that can still repeat to the front. */
    stored = p->game_history + p->ply;
    keep = p->reversible < MAX_GAME_HISTORY ? p->reversible : MAX_GAME_HISTORY;
    drop = stored - keep;
    if (drop)   /* else already in place */
        for (uint8_t i = 0; i < keep; i++) p->history[i] = p->history[i + drop];
    p->game_history = p->reversible = keep;
    p->ply = 0;
}

/* Is this hash among the last ones, going back from history entry end? */
static bool seen_before(const Position *p, uint32_t hash, uint8_t end, uint8_t reversible)
{
    /* The same side is to move every second ply, and two plies cannot return. */
    for (uint8_t back = 4; back <= reversible; back += 2)
        if (p->history[end - back] == hash) return true;
    return false;
}

bool pos_is_repetition(const Position *p)
{
    return seen_before(p, p->hash, p->game_history + p->ply, p->reversible);
}

bool pos_would_repeat(const Position *p, Move m)
{
    uint8_t from = move_from(m), piece = p->board[from];

    if (p->reversible < 3 || PIECE_TYPE(piece) == PAWN) return false;
    return seen_before(p, p->hash ^ piece_key(piece, from) ^ piece_key(piece, move_to(m)) ^ HASH_BLACK,
                       p->game_history + p->ply + 1, p->reversible + 1);
}

uint32_t pos_compute_hash(const Position *p)
{
    uint32_t hash = HASH_CASTLE[p->castle];

    for (uint8_t side = 0; side < 2; side++)
        for (uint8_t i = 0; i < 16; i++)
            if (p->list_sq[side][i] != NONE)
                hash ^= piece_key(p->list_piece[side][i], p->list_sq[side][i]);
    if (p->ep != NONE) hash ^= HASH_EP[p->ep & 7];
    if (p->side == BLACK) hash ^= HASH_BLACK;
    return hash;
}

/* ---- FEN ---- */

static bool read_board(Position *p, const char **text)
{
    const char *s = *text;
    uint8_t next_slot[2] = { 1, 1 };

    for (uint8_t rank = 0x80; rank; ) {
        uint8_t sq, file = 0;
        bool after_digit = false;

        rank -= 0x10;
        for (; *s && *s != '/' && *s != ' '; s++) {
            if (*s >= '1' && *s <= '8') {
                if (after_digit) return false;
                after_digit = true;
                file += *s - '0';
                if (file > 8) return false;
                continue;
            }
            const char *found = strchr(PIECE_CHAR, *s);
            if (!found || *s == '.' || file > 7) return false;
            uint8_t piece = found - PIECE_CHAR, type = PIECE_TYPE(piece);
            uint8_t side = PIECE_SIDE(piece), slot;

            after_digit = false;
            sq = rank | file++;
            if (type == PAWN && (rank == 0x00 || rank == 0x70)) return false;
            if (type == KING) {
                slot = 0;
                if (p->list_sq[side][0] != NONE) return false;
            } else {
                slot = next_slot[side];
                if (slot == 16) return false;
                next_slot[side]++;
                p->others[side]++;
            }
            p->board[sq] = piece;
            p->slot[sq] = slot;
            p->list_sq[side][slot] = sq;
            p->list_piece[side][slot] = piece;
        }
        if (file != 8 || *s != (rank ? '/' : ' ')) return false;
        s++;
    }
    *text = s;
    return p->list_sq[WHITE][0] != NONE && p->list_sq[BLACK][0] != NONE;
}

/* Could a game give side these pieces? Each one beyond the starting set has
 * used up a pawn, so those and the pawns left come to at most 8. */
static bool material_possible(const Position *p, uint8_t side)
{
    uint8_t starting[7] = { [KNIGHT] = 2, [BISHOP] = 2, [ROOK] = 2, [QUEEN] = 1, [KING] = 1 };
    uint8_t from_pawns = 0;

    for (uint8_t i = 0; i < 16; i++) {
        uint8_t type = PIECE_TYPE(p->list_piece[side][i]);
        if (p->list_sq[side][i] == NONE) continue;
        if (starting[type]) starting[type]--;
        else from_pawns++;
    }
    return from_pawns <= 8;
}

static bool read_castling(Position *p, const char **text)
{
    static const char RIGHTS[] = "KQkq";
    const char *s = *text;

    if (*s == '-') s++;
    else {
        do {
            const char *found = *s ? strchr(RIGHTS, *s) : NULL;
            uint8_t right;
            if (!found) return false;
            right = 1 << (found - RIGHTS);
            if (p->castle & right) return false;
            p->castle |= right;
        } while (*++s != ' ');
    }
    if (*s != ' ') return false;
    *text = s + 1;

    if (p->board[0x04] != KING) p->castle &= ~(CASTLE_WK | CASTLE_WQ);
    if (p->board[0x07] != ROOK) p->castle &= ~CASTLE_WK;
    if (p->board[0x00] != ROOK) p->castle &= ~CASTLE_WQ;
    if (p->board[0x74] != (KING | 8)) p->castle &= ~(CASTLE_BK | CASTLE_BQ);
    if (p->board[0x77] != (ROOK | 8)) p->castle &= ~CASTLE_BK;
    if (p->board[0x70] != (ROOK | 8)) p->castle &= ~CASTLE_BQ;
    return true;
}

static bool read_ep(Position *p, const char **text)
{
    const char *s = *text;

    if (*s == '-') s++;
    else {
        uint8_t ep, pushed;
        if (*s < 'a' || *s > 'h' || s[1] < '1' || s[1] > '8') return false;
        ep = (s[1] - '1') << 4 | (*s - 'a');
        s += 2;
        pushed = ep ^ 0x10;
        if ((ep & 0x70) == (p->side == WHITE ? 0x50 : 0x20)
            && p->board[ep] == EMPTY
            && p->board[pushed ^ 0x20] == EMPTY      /* where the pawn came from */
            && p->board[pushed] == (PAWN | (p->side ^ 1) << 3)
            && ep_capture_legal(p, ep))
            p->ep = ep;
    }
    if (*s != ' ') return false;
    *text = s + 1;
    return true;
}

/* Reads digits up to end, stopping the value at max. */
static bool read_number(const char **text, char end, uint16_t max, uint16_t *value)
{
    const char *s = *text;
    uint16_t n = 0;

    if (*s < '0' || *s > '9') return false;
    for (; *s >= '0' && *s <= '9'; s++) {
        uint8_t digit = *s - '0';
        if (n > 6553 || (n == 6553 && digit > 5)) n = 0xFFFF;
        else n = (n << 3) + (n << 1) + digit;
        if (n > max) n = max;
    }
    if (*s != end) return false;
    *text = s + 1;
    *value = n;
    return true;
}

bool pos_from_fen(Position *p, const char *fen)
{
    uint16_t halfmove, fullmove;

    memset(p, 0, sizeof *p);
    memset(p->slot, NONE, sizeof p->slot);
    memset(p->list_sq, NONE, sizeof p->list_sq);
    p->ep = NONE;

    if (!read_board(p, &fen)) return false;
    if (!material_possible(p, WHITE) || !material_possible(p, BLACK)) return false;
    if (*fen != 'w' && *fen != 'b') return false;
    p->side = *fen++ == 'b';
    if (*fen++ != ' ') return false;
    if (!read_castling(p, &fen) || !read_ep(p, &fen)) return false;
    if (!read_number(&fen, ' ', 255, &halfmove)) return false;
    if (!read_number(&fen, '\0', 0xFFFF, &fullmove)) return false;
    if (square_attacked(p, p->list_sq[p->side ^ 1][0], p->side)) return false;

    p->halfmove = halfmove;
    p->fullmove = fullmove ? fullmove : 1;
    p->hash = pos_compute_hash(p);
    eval_reset(p);
    return true;
}

/* Writes n in decimal by repeated subtraction and returns the end. */
static char *write_number(char *s, uint16_t n)
{
    static const uint16_t POWER[4] = { 10000, 1000, 100, 10 };
    bool started = false;

    for (uint8_t i = 0; i < 4; i++) {
        char digit = '0';
        while (n >= POWER[i]) { n -= POWER[i]; digit++; }
        if (digit != '0') started = true;
        if (started) *s++ = digit;
    }
    *s++ = '0' + n;
    return s;
}

void pos_to_fen(const Position *p, char out[96])
{
    char *s = out;

    for (uint8_t rank = 0x80; rank; ) {
        uint8_t empty = 0;

        rank -= 0x10;
        for (uint8_t file = 0; file < 8; file++) {
            uint8_t piece = p->board[rank | file];
            if (piece == EMPTY) { empty++; continue; }
            if (empty) *s++ = '0' + empty;
            empty = 0;
            *s++ = PIECE_CHAR[piece];
        }
        if (empty) *s++ = '0' + empty;
        *s++ = rank ? '/' : ' ';
    }
    *s++ = p->side == WHITE ? 'w' : 'b';
    *s++ = ' ';
    if (!p->castle) *s++ = '-';
    for (uint8_t i = 0; i < 4; i++)
        if (p->castle & 1 << i) *s++ = "KQkq"[i];
    *s++ = ' ';
    if (p->ep == NONE) *s++ = '-';
    else {
        *s++ = 'a' + (p->ep & 7);
        *s++ = '1' + (p->ep >> 4);
    }
    *s++ = ' ';
    s = write_number(s, p->halfmove);
    *s++ = ' ';
    s = write_number(s, current_fullmove(p));
    *s = '\0';
}
