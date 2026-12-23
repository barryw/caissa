/* Move generation, legality and exchange tests, checked against the oracle. */
#include "moves.h"
#include "oracle.h"

static const char *const PROMO_CHAR = "..nbrq";

static void move_text(const Position *p, Move m, char out[6])
{
    int f = move_from(m), t = move_to(m);
    bool promotes = PIECE_TYPE(p->board[f]) == PAWN && (t >> 4) % 7 == 0;
    snprintf(out, 6, "%c%c%c%c%c", 'a' + (f & 7), '1' + (f >> 4), 'a' + (t & 7), '1' + (t >> 4),
             promotes ? PROMO_CHAR[move_promotion(m)] : '\0');
}

static Move find_move(const Position *p, const char *text)
{
    Move moves[MAX_MOVES];
    int n = gen_captures(p, moves);
    char s[6];

    n += gen_quiets(p, moves + n);
    for (int i = 0; i < n; i++) {
        move_text(p, moves[i], s);
        if (!strcmp(s, text)) return moves[i];
    }
    fprintf(stderr, "no move %s\n", text);
    exit(1);
}

/* ---- order and counts ---- */

static void check_order(const char *fen, const char *captures, const char *quiets)
{
    Position p = from_fen(fen);
    for (int stage = 0; stage < 2; stage++) {
        const char *want = stage ? quiets : captures;
        Move moves[MAX_MOVES];
        char got[MAX_MOVES * 6 + 1] = "";
        size_t used = 0;
        int n = stage ? gen_quiets(&p, moves) : gen_captures(&p, moves);
        for (int i = 0; i < n; i++) {
            char s[6];
            move_text(&p, moves[i], s);
            used += snprintf(got + used, sizeof got - used, "%s%s", i ? " " : "", s);
        }
        if (strcmp(got, want)) {
            fprintf(stderr, "%s\n gave %s\nwant %s\n", fen, got, want);
            exit(1);
        }
    }
}

static void test_order(void)
{
    /* King before the earlier-listed rook; castling after the king's steps. */
    check_order("4k3/8/8/8/8/8/3p4/R3K2R w KQ - 0 1",
                "e1d2",
                "e1f1 e1d1 e1e2 e1f2 e1g1 e1c1 "
                "a1b1 a1c1 a1d1 a1a2 a1a3 a1a4 a1a5 a1a6 a1a7 a1a8 "
                "h1g1 h1f1 h1h2 h1h3 h1h4 h1h5 h1h6 h1h7 h1h8");
    /* Pawns: captures right then left, push, en passant in place. */
    check_order("r1n1k3/1P6/8/3pP3/8/8/P7/7K w - d6 0 1",
                "b7c8q b7c8r b7c8b b7c8n b7a8q b7a8r b7a8b b7a8n b7b8q b7b8r b7b8b b7b8n e5d6",
                "h1g1 h1h2 h1g2 e5e6 a2a3 a2a4");
    check_order("7k/p7/8/8/3Pp3/8/1p6/R1N1K3 b - d3 0 1",
                "e4d3 b2c1q b2c1r b2c1b b2c1n b2a1q b2a1r b2a1b b2a1n b2b1q b2b1r b2b1b b2b1n",
                "h8g8 h8h7 h8g7 a7a6 a7a5 e4e3");
    /* Bishop, knight and queen, stopping at friend and foe. */
    check_order("k7/8/8/8/1p6/N7/1B6/QK6 w - - 0 1", "",
                "b1c1 b1c2 b1a2 a3b5 a3c4 a3c2 b2c3 b2d4 b2e5 b2f6 b2g7 b2h8 b2c1 a1a2");
}

static void test_most_moves(void)
{
    Position p = from_fen("R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1");
    Move moves[MAX_MOVES];
    int n = gen_captures(&p, moves), legal = 0;
    n += gen_quiets(&p, moves + n);
    for (int i = 0; i < n; i++) legal += move_legal(&p, moves[i]);
    CHECK(legal == 218);
}

/* ---- exchange oracle: plays the captures on a board copy ---- */

static const int WORTH[] = { 0, 1, 3, 3, 5, 9 };

/* Square of side's next capturer of `to`, or -1. */
static int next_capturer(const uint8_t *b, int to, int side)
{
    static const int DF[] = { 1, -1, 0, 0, 1, -1, 1, -1 }, DR[] = { 0, 0, 1, -1, 1, 1, -1, -1 };
    int best = -1, best_rank = 1000;

    for (int f = 0; f < 128; f++) {
        if ((f & 0x88) || !b[f] || b[f] >> 3 != side || !attacks(b, f, to)) continue;
        int df = sign((f & 7) - (to & 7)), dr = sign((f >> 4) - (to >> 4)), dir = 0;
        while (DF[dir] != df || DR[dir] != dr) dir++;
        int rank = (b[f] & 7) * 8 + dir;
        if (rank < best_rank) { best_rank = rank; best = f; }
    }
    return best;
}

/* Most that side can still gain by capturing on `to`; 0 if it stops. */
static int best_gain(uint8_t *b, int to, int side)
{
    int from = next_capturer(b, to, side);
    if (from < 0) return 0;

    uint8_t piece = b[from], victim = b[to];
    int gain = WORTH[victim & 7];
    b[from] = EMPTY;
    b[to] = piece;
    if ((piece & 7) == KING) {
        if (attacked_by(b, to, side ^ 1)) gain = 0;
    } else {
        if ((piece & 7) == PAWN && to >> 4 == (side ? 0 : 7)) {
            b[to] = QUEEN | side << 3;
            gain += 8;
        }
        gain -= best_gain(b, to, side ^ 1);
    }
    return gain > 0 ? gain : 0;
}

static int slow_exchange(const Position *p, Move m)
{
    uint8_t b[128];
    int from = move_from(m), to = move_to(m), us = p->side;
    int type = PIECE_TYPE(p->board[from]), gain = WORTH[p->board[to] & 7];

    memcpy(b, p->board, sizeof b);
    b[to] = b[from];
    b[from] = EMPTY;
    if (type == PAWN && to == p->ep) { gain = 1; b[to ^ 16] = EMPTY; }
    if (type == PAWN && (to >> 4) % 7 == 0) {
        b[to] = move_promotion(m) | us << 3;
        gain += WORTH[move_promotion(m)] - 1;
    }
    if (type != KING) gain -= best_gain(b, to, us ^ 1);
    return sign(gain);
}

static void test_exchange(void)
{
    static const struct { const char *fen, *move; int sign; } CASES[] = {
        { "4k3/8/2p5/3p4/8/8/8/3QK3 w - - 0 1", "d1d5", -1 },     /* defended pawn */
        { "4k3/8/8/3p4/8/8/8/3QK3 w - - 0 1", "d1d5", 1 },
        { "4k3/8/2p5/3q4/4P3/8/8/4K3 w - - 0 1", "e4d5", 1 },     /* pawn takes queen */
        { "4k3/8/2p5/3p4/4P3/8/8/4K3 w - - 0 1", "e4d5", 0 },
        { "4k3/8/2p5/3n4/4B3/8/8/4K3 w - - 0 1", "e4d5", 0 },     /* bishop for knight */
        { "3rk3/8/8/3p4/8/8/3R4/3RK3 w - - 0 1", "d2d5", 1 },     /* rook behind rook */
        { "3rk3/3r4/8/3p4/8/8/3R4/3RK3 w - - 0 1", "d2d5", -1 },
        { "3rk3/8/8/3p4/8/8/3R4/3QK3 w - - 0 1", "d2d5", 1 },     /* queen behind rook */
        { "4k3/8/2p5/3p4/4P3/5B2/8/4K3 w - - 0 1", "e4d5", 1 },   /* bishop behind pawn */
        { "8/8/3k4/3p4/8/8/8/3RK3 w - - 0 1", "d1d5", -1 },       /* king defends */
        { "8/8/3k4/3p4/8/8/3R4/3RK3 w - - 0 1", "d2d5", 1 },      /* king may not */
        { "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", "e5d6", 1 },       /* en passant */
        { "4k3/2p5/8/3pP3/8/8/8/4K3 w - d6 0 1", "e5d6", 0 },
        { "3rk3/8/8/3pP3/8/8/8/3RK3 w - d6 0 1", "e5d6", 1 },     /* opens the file to d1 */
        { "4k3/P7/8/8/8/8/8/4K3 w - - 0 1", "a7a8q", 1 },
        { "1r2k3/P7/8/8/8/8/8/4K3 w - - 0 1", "a7a8q", -1 },      /* queen is taken */
        { "1r2k3/P7/8/8/8/8/8/4K3 w - - 0 1", "a7b8n", 1 },
        { "r3k3/1p6/8/8/8/8/1p6/R3K2R w KQ - 0 1", "a1a8", 1 },   /* ends on a8 */
        { "4k3/8/8/8/8/8/1p6/r2RK3 w - - 0 1", "d1a1", -1 },      /* recapture promotes */
        { "4k3/8/8/3p4/4K3/8/8/8 w - - 0 1", "e4d5", 1 },         /* king takes */
        { "4k3/8/2p5/8/8/8/8/3QK3 w - - 0 1", "d1d5", -1 },       /* quiet, but hangs */
        { "4k3/8/8/8/8/8/8/3QK3 w - - 0 1", "d1d5", 0 },
    };
    for (size_t i = 0; i < sizeof CASES / sizeof *CASES; i++) {
        Position p = from_fen(CASES[i].fen);
        Move m = find_move(&p, CASES[i].move);
        int got = exchange_sign(&p, m), slow = slow_exchange(&p, m);
        if (got != CASES[i].sign || slow != CASES[i].sign) {
            fprintf(stderr, "exchange %s in %s: %d, oracle %d, want %d\n",
                    CASES[i].move, CASES[i].fen, got, slow, CASES[i].sign);
            exit(1);
        }
    }
}

/* ---- random positions ---- */

/* The generators, both legality tests, quiet_gives_check and exchange_sign against
 * the oracle. */
static void check_position(Position *p, int seen[3])
{
    static bool listed[65536];
    Move moves[MAX_MOVES], legal[256];
    Position before;
    int captures = gen_captures(p, moves), n = captures + gen_quiets(p, moves + captures);
    int n_legal = 0;
    bool checked = king_attacked(p->board, p->side);

    memcpy(&before, p, sizeof before);
    CHECK(in_check(p) == checked);
    for (int i = 0; i < n; i++) {
        Move m = moves[i];
        int from = move_from(m), to = move_to(m), type = PIECE_TYPE(p->board[from]);
        bool noisy = p->board[to] || (type == PAWN && (to == p->ep || (to >> 4) % 7 == 0));

        CHECK(noisy == (i < captures));
        CHECK(!listed[m]);
        listed[m] = true;
        n_legal += move_legal(p, m);
        CHECK(move_legal_if(p, m, checked) == move_legal(p, m));
        if (!noisy && move_legal(p, m)) {
            Position after = *p;
            pos_make(&after, m);
            CHECK(quiet_gives_check(p, m) == (king_attacked(after.board, after.side)
                  || (type == KING && abs((to & 7) - (from & 7)) == 2)));
        }

        int sign = exchange_sign(p, m);
        if (sign != slow_exchange(p, m)) {
            char fen[96], s[6];
            pos_to_fen(p, fen);
            move_text(p, m, s);
            fprintf(stderr, "exchange %s in %s: %d\n", s, fen, sign);
            exit(1);
        }
        seen[sign + 1]++;
    }
    for (long m = 0; m < 65536; m++) CHECK(move_pseudo_legal(p, m) == listed[m]);
    CHECK(!memcmp(p, &before, sizeof before));

    /* Same count, and every oracle move is listed and legal: the same set. */
    CHECK(legal_moves(p, legal) == n_legal);
    for (int i = 0; i < n_legal; i++) CHECK(listed[legal[i]] && move_legal(p, legal[i]));

    for (int i = 0; i < n; i++) listed[moves[i]] = false;
}

static void test_random_positions(void)
{
    int positions = 0, seen[3] = { 0 };

    for (int game = 0; positions < 2000; game++) {
        Position p = from_fen(PERFT[game % N_PERFT].fen);
        Move moves[256];
        for (int i = 0, n; i < 60 && (n = legal_moves(&p, moves)) > 0; i++) {
            check_position(&p, seen);
            positions++;
            pos_commit(&p, moves[rnd(n)]);
        }
    }
    printf("random positions: %d; exchanges: %d lose, %d keep, %d win\n",
           positions, seen[0], seen[1], seen[2]);
}

/* Positions random play seldom reaches. */
static void test_special_positions(void)
{
    static const char *const FENS[] = {
        "4k3/4r3/8/2PpP3/8/8/8/4K3 w - d6 0 1",        /* one of two en passant captures is pinned */
        "4k3/8/8/3pP3/4K3/8/8/8 w - d6 0 1",           /* en passant answers check */
        "4k3/8/8/8/8/8/8/R2rK2R w KQ - 0 1",           /* castling out of check */
        "4kr2/8/8/8/8/8/8/R3K2R w KQ - 0 1",           /* through check */
        "4k1r1/8/8/8/8/8/8/R3K2R w KQ - 0 1",          /* into check */
        "1r2k3/8/8/8/8/8/8/R3K2R w KQ - 0 1",          /* b1 attacked, still allowed */
        "r3k2r/8/8/8/8/8/8/RN2KB1R w KQkq - 0 1",      /* blocked */
        "4k3/8/8/8/r2K4/8/8/8 w - - 0 1",              /* king may not retreat along the line */
        "4k3/8/8/8/1b6/2n5/8/4K3 w - - 0 1",
        "4k3/8/8/b7/8/8/3r4/4K3 w - - 0 1",
        "4k3/8/8/8/1b6/8/3Q4/4K3 w - - 0 1",           /* pinned piece moves on the line */
        "3rk3/3r4/8/8/3p4/2p1p3/3Q4/3RK3 w - - 0 1",
    };
    int seen[3] = { 0 };
    for (size_t i = 0; i < sizeof FENS / sizeof *FENS; i++) {
        Position p = from_fen(FENS[i]);
        check_position(&p, seen);
    }
}

int main(void)
{
    test_order();
    test_most_moves();
    test_exchange();
    test_special_positions();
    test_random_positions();
    printf("test_moves: ok\n");
    return 0;
}
