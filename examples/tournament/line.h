/* The main line, read from the engine's transposition table: what it would play, what it expects then, and so on.
 *
 * The engine tells one move. The table has the best move of every position that it has kept, so this plays the move on a
 * board of its own, works out the hash and looks there, again and again. It only reads. A line ends where an entry has been
 * overwritten: with 4 KB and three minutes at 5 MHz it has about 4 moves.
 *
 * It goes by things that are private to this version of the engine, and not promised in API.md: the layout of the table (see
 * src/table.s) and of the keys. PLACE_... are their addresses, from the symbols of the very image that is on the disk.
 * tests/test_tournament.py compares it with the model. The host defines BYTE(address). */
#include <stdint.h>

struct board {
    uint8_t piece[128];             /* 0x88, as the engine has them */
    uint8_t castle, side;           /* bits 0 to 3; 0 or 8 */
};

/* Plays a move that is legal. */
static void line_play(struct board *b, uint16_t move)
{
    static const struct { uint8_t square, keeps; } HOMES[] = {
        { 0x04, 0x0C }, { 0x07, 0x0E }, { 0x00, 0x0D }, { 0x74, 0x03 }, { 0x77, 0x0B }, { 0x70, 0x07 } };
    uint8_t from = move, code = move >> 8, to = code & 0x77, piece = b->piece[from], type = piece & 7;

    if (type == 1 && ((from ^ to) & 7) && !b->piece[to]) b->piece[(from & 0x70) | (to & 7)] = 0;       /* en passant */
    if (type == 6 && (uint8_t)(to - from + 2) == 4) {
        b->piece[to - 1] = b->piece[to + 1];
        b->piece[to + 1] = 0;
    } else if (type == 6 && (uint8_t)(to - from + 2) == 0) {
        b->piece[to + 1] = b->piece[to - 2];
        b->piece[to - 2] = 0;
    }
    if (type == 1 && ((to & 0x70) == 0 || (to & 0x70) == 0x70)) {
        code &= 0x88;
        piece = (piece & 8) | (code == 0 ? 5 : code == 0x08 ? 4 : code == 0x80 ? 3 : 2);
    }
    b->piece[from] = 0;
    b->piece[to] = piece;
    for (uint8_t i = 0; i < 6; i++) if (HOMES[i].square == from || HOMES[i].square == to) b->castle &= HOMES[i].keeps;
    b->side ^= 8;
}

static void line_state(uint8_t *hash, uint8_t which)
{
    hash[0] ^= BYTE(PLACE_HASH_STATE_0 + which);
    hash[1] ^= BYTE(PLACE_HASH_STATE_1 + which);
    hash[2] ^= BYTE(PLACE_HASH_STATE_2 + which);
    hash[3] ^= BYTE(PLACE_HASH_STATE_3 + which);
}

/* But for the en passant square. */
static void line_hash(const struct board *b, uint8_t *hash)
{
    hash[0] = hash[1] = hash[2] = hash[3] = 0;
    for (uint8_t square = 0; square < 0x78; square++) {
        uint8_t piece = b->piece[square];
        if ((square & 0x88) || !piece) continue;
        uint16_t key = PLACE_HASH_KEYS + 128 * ((piece & 7) - 1) + (square | (piece & 8));
        for (uint8_t k = 0; k < 4; k++) hash[k] ^= BYTE(key + k);
    }
    line_state(hash, b->castle);
    if (b->side) line_state(hash, 24);
}

/* The move that the table has for a position, or 0. */
static uint16_t line_look(const uint8_t *hash)
{
    uint8_t y = hash[0] >> 1 | hash[1] << 7;

#if TT_KB == 12
    /* It goes on under the I/O and the KERNAL: see src/table_12k.inc. Nothing else may come meanwhile. */
    uint16_t entry = PLACE_table_first + (hash[0] & 1 ? 0x300 : 0) + y, move = 0;

    __asm__ volatile("sei");
    BYTE(0x01) = 0x34;
    for (uint8_t i = 0; i < 3; i++, entry += 0x100)
        if (BYTE(entry + 0x600) && BYTE(entry) == hash[2] && BYTE(entry + 0xC00) == hash[3] && BYTE(entry + 0x1200) == hash[1]) {
            uint16_t to = entry + 0x1E00;
            if (to >= 0xE000) to += 0x1000;
            move = BYTE(entry + 0x1800) | (uint16_t)BYTE(to) << 8;
            break;
        }
    BYTE(0x01) = 0x36;
    __asm__ volatile("cli");
    return move;
#else
    for (uint8_t i = 0; i < 2; i++) {
        uint16_t entry = (i ? PLACE_table_second : PLACE_table_first) + y;
        if (BYTE(entry + 0x300) && BYTE(entry) == hash[2] && BYTE(entry + 0x100) == hash[3] && BYTE(entry + 0x200) == hash[1])
            return BYTE(entry + 0x400) | (uint16_t)BYTE(entry + 0x500) << 8;
    }
    return 0;
#endif
}

/* Up to `most` moves, 8 at most; the first is given. Changes b, which has the position before that. */
static uint8_t line_read(struct board *b, uint16_t move, uint16_t *line, uint8_t most)
{
    static uint8_t seen[8][4];
    uint8_t n = 0;

    while (move && n < most) {
        uint8_t from = move, to = (move >> 8) & 0x77, piece = b->piece[from & 0x77];
        /* Another position can have the same hash. That is rare, and this finds nearly all of it. */
        if ((from & 0x88) || !piece || (piece & 8) != b->side || (b->piece[to] && (b->piece[to] & 8) == b->side)) break;
        line[n] = move;
        line_play(b, move);
        uint8_t *hash = seen[n++];
        line_hash(b, hash);
        for (uint8_t i = 0; i + 1 < n; i++)
            if (seen[i][0] == hash[0] && seen[i][1] == hash[1] && seen[i][2] == hash[2] && seen[i][3] == hash[3]) return n;
        move = line_look(hash);
        if (!move && (piece & 7) == 1 && ((from ^ to) & 0x70) != 0x10 && ((from + to) & 1) == 0 && ((from ^ to) == 0x20 || (from ^ to) == 0x60)) {
            line_state(hash, 16 + (to & 7));        /* the engine has this only if such a capture is legal */
            move = line_look(hash);
        }
    }
    return n;
}
