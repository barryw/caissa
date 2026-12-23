/* Position tests. The move generator here is slow and shares no code with the
 * model, so its perft counts also check make/unmake. */
#include "position.h"
#include "hash_keys.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #cond); \
    exit(1); } } while (0)

#define START "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"

static const struct { const char *fen; int depth; long nodes; } PERFT[] = {
    { START, 3, 8902 },
    { "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1", 3, 97862 },
    { "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 4, 43238 },
    { "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1", 3, 9467 },
    { "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 3, 62379 },
    { "n1n5/PPPk4/8/8/8/8/4Kppp/5N1N b - - 0 1", 3, 9483 },
};
enum { N_PERFT = sizeof PERFT / sizeof *PERFT };

/* ---- slow legal move generator ---- */

static int sign(int x) { return (x > 0) - (x < 0); }

/* Could the piece on f move to t by geometry alone? Attack only: no pawn pushes. */
static bool attacks(const uint8_t *b, int f, int t)
{
    int df = (t & 7) - (f & 7), dr = (t >> 4) - (f >> 4);
    int af = abs(df), ar = abs(dr), piece = b[f];
    bool line = af == 0 || ar == 0, diag = af == ar;

    if (f == t) return false;
    switch (piece & 7) {
    case PAWN:   return af == 1 && dr == (piece & 8 ? -1 : 1);
    case KNIGHT: return af * ar == 2;
    case KING:   return af <= 1 && ar <= 1;
    case BISHOP: if (!diag) return false; break;
    case ROOK:   if (!line) return false; break;
    case QUEEN:  if (!diag && !line) return false; break;
    default:     return false;
    }
    int step = sign(dr) * 16 + sign(df);
    for (int s = f + step; s != t; s += step)
        if (b[s]) return false;
    return true;
}

static bool attacked_by(const uint8_t *b, int sq, int side)
{
    for (int f = 0; f < 128; f++)
        if (!(f & 0x88) && b[f] && b[f] >> 3 == side && attacks(b, f, sq)) return true;
    return false;
}

static bool king_attacked(const uint8_t *b, int side)
{
    int k = 0;
    while (k < 128 && b[k] != (KING | side << 3)) k++;
    CHECK(k < 128);
    return attacked_by(b, k, side ^ 1);
}

static bool pseudo(const Position *p, int f, int t)
{
    const uint8_t *b = p->board;
    int us = p->side, home = us ? 0x70 : 0;

    if (b[t] && b[t] >> 3 == us) return false;
    if ((b[f] & 7) == PAWN) {
        int up = us ? -16 : 16;
        if (t == f + up) return !b[t];
        if (t == f + 2 * up) return f >> 4 == (us ? 6 : 1) && !b[t] && !b[f + up];
        return attacks(b, f, t) && (b[t] || t == p->ep);
    }
    if ((b[f] & 7) == KING && f == home + 4 && (t == home + 6 || t == home + 2)) {
        bool shortside = t == home + 6;
        int right = (shortside ? 1 : 2) << (2 * us);
        if (!(p->castle & right) || b[t] || b[(f + t) / 2]) return false;
        if (!shortside && b[home + 1]) return false;
        return !attacked_by(b, f, us ^ 1) && !attacked_by(b, (f + t) / 2, us ^ 1);
    }
    return attacks(b, f, t);
}

/* The struct agrees with itself, and the running hash with a full recompute. */
static void check_consistent(const Position *p)
{
    int on_board = 0, listed = 0;

    CHECK(p->hash == pos_compute_hash(p));
    for (int sq = 0; sq < 128; sq++) {
        if (!p->board[sq]) { CHECK(p->slot[sq] == NONE); continue; }
        CHECK(!OFF_BOARD(sq) && p->slot[sq] < 16);
        int side = PIECE_SIDE(p->board[sq]);
        CHECK(p->list_sq[side][p->slot[sq]] == sq);
        CHECK(p->list_piece[side][p->slot[sq]] == p->board[sq]);
        on_board++;
    }
    for (int side = 0; side < 2; side++) {
        CHECK(p->list_piece[side][0] == (KING | side << 3) && p->list_sq[side][0] != NONE);
        for (int i = 0; i < 16; i++) listed += p->list_sq[side][i] != NONE;
    }
    CHECK(on_board == listed);
}

/* Live state is every byte before the undo arrays, plus undo and history
 * entries below the current ply. */
static void check_same(const Position *a, const Position *b)
{
    CHECK(!memcmp(a, b, offsetof(Position, undo_from)));
    const uint8_t *ua = a->undo_from, *ub = b->undo_from;
    for (int i = 0; i < 9; i++) CHECK(!memcmp(ua + i * MAX_PLY, ub + i * MAX_PLY, a->ply));
    CHECK(!memcmp(a->history, b->history, (size_t)(a->game_history + a->ply) * 4));
}

/* Makes and unmakes every pseudo-legal move, checking each. */
static int legal_moves(Position *p, Move *out)
{
    static const uint8_t PROMOTIONS[] = { QUEEN, ROOK, BISHOP, KNIGHT };
    int n = 0, us = p->side;
    Position before;

    memcpy(&before, p, sizeof before);
    for (int f = 0; f < 128; f++) {
        if ((f & 0x88) || !p->board[f] || p->board[f] >> 3 != us) continue;
        for (int t = 0; t < 128; t++) {
            if ((t & 0x88) || !pseudo(p, f, t)) continue;
            bool promotes = (p->board[f] & 7) == PAWN && (t >> 4 == 0 || t >> 4 == 7);
            for (int i = 0; i < (promotes ? 4 : 1); i++) {
                Move m = move_new(f, t, promotes ? PROMOTIONS[i] : EMPTY);
                pos_make(p, m);
                check_consistent(p);
                bool legal = !king_attacked(p->board, us);
                pos_unmake(p);
                check_same(p, &before);
                if (legal) out[n++] = m;
            }
        }
    }
    return n;
}

static long perft(Position *p, int depth)
{
    Move moves[256];
    int n = legal_moves(p, moves);
    long total = 0;

    if (depth == 1) return n;
    for (int i = 0; i < n; i++) {
        pos_make(p, moves[i]);
        total += perft(p, depth - 1);
        pos_unmake(p);
    }
    return total;
}

/* ---- helpers ---- */

static Position from_fen(const char *fen)
{
    Position p;
    if (!pos_from_fen(&p, fen)) { fprintf(stderr, "rejected: %s\n", fen); exit(1); }
    check_consistent(&p);
    return p;
}

static void check_fen(const char *in, const char *expected)
{
    Position p = from_fen(in);
    char out[96];
    pos_to_fen(&p, out);
    if (strcmp(out, expected)) {
        fprintf(stderr, "FEN %s\n gave %s\nwant %s\n", in, out, expected);
        exit(1);
    }
}

static Move uci(const char *s)
{
    return move_new((s[1] - '1') << 4 | (s[0] - 'a'), (s[3] - '1') << 4 | (s[2] - 'a'), EMPTY);
}

static void commit_all(Position *p, const char *moves)
{
    for (; *moves; moves += moves[4] ? 5 : 4) pos_commit(p, uci(moves));
}

/* ---- tests ---- */

static void test_moves_encoding(void)
{
    CHECK(move_new(0x64, 0x74, QUEEN) == 0x7464);
    CHECK(move_new(0x64, 0x74, ROOK) == 0x7C64);
    CHECK(move_new(0x64, 0x74, BISHOP) == 0xF464);
    CHECK(move_new(0x64, 0x74, KNIGHT) == 0xFC64);
    CHECK(move_new(0x14, 0x34, EMPTY) == 0x3414);
    for (int promo = KNIGHT; promo <= QUEEN; promo++) {
        Move m = move_new(0x17, 0x06, promo);
        CHECK(move_from(m) == 0x17 && move_to(m) == 0x06 && move_promotion(m) == promo);
    }
}

static void test_hash_keys(void)
{
    uint32_t k[6 * 128 + 16 + 8 + 1];
    int n = sizeof k / sizeof *k;
    memcpy(k, HASH_PIECE, sizeof HASH_PIECE);
    memcpy(k + 768, HASH_CASTLE, sizeof HASH_CASTLE);
    memcpy(k + 784, HASH_EP, sizeof HASH_EP);
    k[792] = HASH_BLACK;
    for (int i = 0; i < n; i++) {
        CHECK(k[i] != 0);
        for (int j = 0; j < i; j++) CHECK(k[i] != k[j]);
    }
}

static void test_fen(void)
{
    for (int i = 0; i < N_PERFT; i++) check_fen(PERFT[i].fen, PERFT[i].fen);

    static const char *const BAD[] = {
        "",
        "8/8/8/8/8/8/8/4K3 w - - 0 1",                              /* no black king */
        "4k3/8/8/8/8/8/8/8 w - - 0 1",                              /* no white king */
        "4k3/8/8/8/8/8/8/K3K3 w - - 0 1",                           /* two kings */
        "4k3/8/8/8/7N/PPPPPPPP/PPPPPPP1/K7 w - - 0 1",              /* 17 white */
        "k7/ppppppp1/pppppppp/7n/8/8/8/4K3 w - - 0 1",              /* 17 black */
        "P3k3/8/8/8/8/8/8/4K3 w - - 0 1",                           /* pawn on rank 8 */
        "4k3/8/8/8/8/8/8/p3K3 w - - 0 1",                           /* pawn on rank 1 */
        "4k3/8/8/8/8/8/8/4RK2 w - - 0 1",                           /* black in check */
        "4k3/8/8/8/8/8/5p2/4K3 b - - 0 1",                          /* white in check */
        "8/8/8/3kK3/8/8/8/8 w - - 0 1",                             /* adjacent kings */
        "4k3/8/8/8/8/8/8 w - - 0 1",                                /* seven ranks */
        "4k3/8/8/8/8/8/8/8/4K3 w - - 0 1",                          /* nine ranks */
        "4k4/8/8/8/8/8/8/4K3 w - - 0 1",                            /* nine files */
        "4k2/8/8/8/8/8/8/4K3 w - - 0 1",                            /* seven files */
        "4k3/44/8/8/8/8/8/4K3 w - - 0 1",                           /* split empties */
        "4k3/9/8/8/8/8/8/4K3 w - - 0 1", "4k3/0p7/8/8/8/8/8/4K3 w - - 0 1",
        "4k3/x7/8/8/8/8/8/4K3 w - - 0 1",
        "4k3/8/8/8/8/8/8/4K3", "4k3/8/8/8/8/8/8/4K3 ", "4k3/8/8/8/8/8/8/4K3 x - - 0 1",
        "4k3/8/8/8/8/8/8/4K3 w", "4k3/8/8/8/8/8/8/4K3 w  - 0 1",
        "4k3/8/8/8/8/8/8/4K3 w X - 0 1", "r3k2r/8/8/8/8/8/8/R3K2R w KK - 0 1",
        "4k3/8/8/8/8/8/8/4K3 w -- - 0 1",
        "4k3/8/8/8/8/8/8/4K3 w - e 0 1", "4k3/8/8/8/8/8/8/4K3 w - i6 0 1",
        "4k3/8/8/8/8/8/8/4K3 w - e9 0 1",
        "4k3/8/8/8/8/8/8/4K3 w - -", "4k3/8/8/8/8/8/8/4K3 w - - 0",
        "4k3/8/8/8/8/8/8/4K3 w - - -1 1", "4k3/8/8/8/8/8/8/4K3 w - - 0 x",
        "4k3/8/8/8/8/8/8/4K3 w - - 0 1 x",
    };
    Position p;
    for (size_t i = 0; i < sizeof BAD / sizeof *BAD; i++)
        if (pos_from_fen(&p, BAD[i])) {
            fprintf(stderr, "accepted bad FEN: %s\n", BAD[i]);
            exit(1);
        }

    /* 16 a side is fine. */
    from_fen("4k3/8/8/8/8/PPPPPPPP/PPPPPPP1/K7 w - - 0 1");
    /* Castling rights need king and rook at home. */
    check_fen("r3k3/8/8/8/8/8/8/R4K1R w KQkq - 0 1", "r3k3/8/8/8/8/8/8/R4K1R w q - 0 1");
    check_fen("r3k2r/8/8/8/8/8/8/R3K2N w qkQK - 0 1", "r3k2r/8/8/8/8/8/8/R3K2N w Qkq - 0 1");
    /* Clocks. */
    check_fen("4k3/8/8/8/8/8/8/4K3 b - - 99999999999 99999999999",
              "4k3/8/8/8/8/8/8/4K3 b - - 255 65535");
    check_fen("4k3/8/8/8/8/8/8/4K3 w - - 0 0", "4k3/8/8/8/8/8/8/4K3 w - - 0 1");

    static const char *const CLOCKS[][2] = {
        { "0 1", "0 1" }, { "9 10", "9 10" }, { "100 100", "100 100" },
        { "255 1005", "255 1005" }, { "256 6553", "255 6553" },
        { "2550 65529", "255 65529" }, { "65535 65530", "255 65530" },
        { "65536 65535", "255 65535" }, { "655360 65536", "255 65535" },
        { "70000 65540", "255 65535" }, { "0 655350", "0 65535" }, { "0 655360", "0 65535" },
        { "4294967296 4294967297", "255 65535" }, { "007 00042", "7 42" },
    };
    for (size_t i = 0; i < sizeof CLOCKS / sizeof *CLOCKS; i++) {
        char in[96], want[96];
        snprintf(in, sizeof in, "4k3/8/8/8/8/8/8/4K3 w - - %s", CLOCKS[i][0]);
        snprintf(want, sizeof want, "4k3/8/8/8/8/8/8/4K3 w - - %s", CLOCKS[i][1]);
        check_fen(in, want);
    }

    /* Move numbers during search and in the game. */
    char out[96];
    p = from_fen(START);
    pos_make(&p, uci("g1f3"));
    pos_make(&p, uci("g8f6"));
    pos_make(&p, uci("b1c3"));
    pos_to_fen(&p, out);
    CHECK(!strcmp(out, "rnbqkb1r/pppppppp/5n2/8/8/2N2N2/PPPPPPPP/R1BQKB1R b KQkq - 3 2"));
    p = from_fen("4k3/8/8/8/8/8/8/4K3 b - - 0 65535");
    commit_all(&p, "e8e7");
    pos_to_fen(&p, out);
    CHECK(!strcmp(out, "8/4k3/8/8/8/8/8/4K3 w - - 1 65535"));
}

static void test_en_passant(void)
{
    static const struct { const char *fen; uint8_t ep; } CASES[] = {
        { "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", 0x53 },
        { "4k3/8/8/8/3Pp3/8/8/4K3 b - d3 0 1", 0x23 },
        { "4k3/8/8/pP6/8/8/8/4K3 w - a6 0 1", 0x50 },
        { "4k3/8/8/6Pp/8/8/8/4K3 w - h6 0 1", 0x57 },
        { "4k3/8/8/3p4/8/8/8/4K3 w - d6 0 1", NONE },       /* no capturer */
        { "4k3/8/8/3p3P/8/8/8/4K3 w - d6 0 1", NONE },      /* capturer elsewhere */
        { "4k3/8/8/4P3/8/8/8/4K3 w - d6 0 1", NONE },       /* no pushed pawn */
        { "4k3/8/8/3pP3/8/8/8/4K3 w - d3 0 1", NONE },      /* wrong rank */
        { "4k3/8/8/3pP3/8/8/8/4K3 w - d5 0 1", NONE },
        { "4k3/8/3n4/3pP3/8/8/8/4K3 w - d6 0 1", NONE },    /* square occupied */
        { "4k3/3p4/8/3pP3/8/8/8/4K3 w - d6 0 1", NONE },    /* origin occupied */
        { "4k3/8/8/K2pP2r/8/8/8/8 w - d6 0 1", NONE },      /* both pawns leave the rank */
        { "4k3/4r3/8/3pP3/8/8/8/4K3 w - d6 0 1", NONE },    /* capturer pinned */
        { "4k3/4r3/8/2PpP3/8/8/8/4K3 w - d6 0 1", 0x53 },   /* the other one is free */
        { "4k3/8/8/3pP3/4K3/8/8/8 w - d6 0 1", 0x53 },      /* capture answers check */
    };
    for (size_t i = 0; i < sizeof CASES / sizeof *CASES; i++) {
        Position p = from_fen(CASES[i].fen);
        if (p.ep != CASES[i].ep) {
            fprintf(stderr, "ep %02x for %s\n", p.ep, CASES[i].fen);
            exit(1);
        }
    }

    /* The same rule after a push: in the hash only when capturable. */
    Position with = from_fen("4k3/3p4/8/4P3/8/8/8/4K3 b - - 0 1");
    pos_make(&with, uci("d7d5"));
    CHECK(with.ep == 0x53);
    CHECK(with.hash == from_fen("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 2").hash);
    CHECK(with.hash != from_fen("4k3/8/8/3pP3/8/8/8/4K3 w - - 0 2").hash);

    Position pinned = from_fen("4k3/3pr3/8/4P3/8/8/8/4K3 b - - 0 1");
    pos_make(&pinned, uci("d7d5"));
    CHECK(pinned.hash == from_fen("4k3/4r3/8/3pP3/8/8/8/4K3 w - - 0 2").hash);
}

/* Is an en passant capture legal after m reached this position? Worked out from
 * the board alone, not from p->ep. */
static bool capturable(const Position *p, Move m)
{
    uint8_t b[128];
    int to = move_to(m), us = p->side;

    if (PIECE_TYPE(p->board[to]) != PAWN || abs(to - move_from(m)) != 32) return false;
    for (int f = to - 1; f <= to + 1; f += 2) {
        if ((f & 0x88) || p->board[f] != (PAWN | us << 3)) continue;
        memcpy(b, p->board, sizeof b);
        b[(to + move_from(m)) / 2] = b[f];
        b[f] = b[to] = EMPTY;
        if (!king_attacked(b, us)) return true;
    }
    return false;
}

static uint32_t seed = 20261222;
static uint32_t rnd(uint32_t n)
{
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) % n;
}

static void test_random_games(void)
{
    int plies = 0, ep = 0, castles = 0, promotions = 0;

    for (int game = 0; game < 1000; game++) {
        /* Half from the start, half from the sharper perft positions. */
        Position p = from_fen(PERFT[game & 1 ? game / 2 % N_PERFT : 0].fen), q;
        Move moves[256];
        char fen[96];
        int n;

        for (int i = 0; i < 120 && (n = legal_moves(&p, moves)) > 0; i++, plies++) {
            Move m = moves[rnd(n)];
            uint8_t type = PIECE_TYPE(p.board[move_from(m)]);
            castles += type == KING && abs(move_to(m) - move_from(m)) == 2;
            promotions += type == PAWN && (move_to(m) >> 4) % 7 == 0;

            memcpy(&q, &p, sizeof q);
            pos_make_null(&q);
            CHECK(q.side != p.side && q.hash == pos_compute_hash(&q) && q.hash != p.hash);
            pos_unmake_null(&q);
            check_same(&q, &p);

            pos_commit(&p, m);
            check_consistent(&p);
            CHECK(p.ply == 0);
            CHECK((p.ep != NONE) == capturable(&p, m));
            ep += p.ep != NONE;
            for (int sq = 0; sq < 128; sq++)
                if (!OFF_BOARD(sq))
                    for (int side = 0; side < 2; side++)
                        CHECK(square_attacked(&p, sq, side) == attacked_by(p.board, sq, side));

            pos_to_fen(&p, fen);
            q = from_fen(fen);
            CHECK(q.hash == p.hash && !memcmp(q.board, p.board, sizeof q.board));
            CHECK(q.halfmove == p.halfmove && q.fullmove == p.fullmove && q.ep == p.ep);
        }
    }
    printf("random games: %d plies, %d en passant, %d castles, %d promotions\n",
           plies, ep, castles, promotions);
    CHECK(ep > 50 && castles > 50 && promotions > 50);
}

static void test_repetition(void)
{
    Position p = from_fen(START);
    CHECK(!pos_is_repetition(&p));
    commit_all(&p, "g1f3 g8f6 f3g1");
    CHECK(!pos_is_repetition(&p));
    commit_all(&p, "f6g8");
    CHECK(pos_is_repetition(&p));

    /* Half in the game, half in the search. */
    p = from_fen(START);
    commit_all(&p, "g1f3 g8f6");
    pos_make(&p, uci("f3g1"));
    CHECK(!pos_is_repetition(&p));
    pos_make(&p, uci("f6g8"));
    CHECK(pos_is_repetition(&p));
    pos_unmake(&p);
    CHECK(!pos_is_repetition(&p));

    /* Wholly in the search. */
    p = from_fen(START);
    pos_make(&p, uci("g1f3")); pos_make(&p, uci("g8f6"));
    pos_make(&p, uci("f3g1")); pos_make(&p, uci("f6g8"));
    CHECK(pos_is_repetition(&p));

    /* Same placement, but castling rights went. */
    p = from_fen("4k3/8/8/8/8/8/8/4K2R w K - 0 1");
    commit_all(&p, "h1h2 e8e7 h2h1 e7e8");
    CHECK(!pos_is_repetition(&p));
    commit_all(&p, "h1h2 e8e7 h2h1 e7e8");
    CHECK(pos_is_repetition(&p));

    /* A pawn move or capture drops history, in the game and in the search. */
    p = from_fen("4k2r/7p/8/8/8/8/P7/R3K3 w - - 0 1");
    commit_all(&p, "a1b1 h8g8 b1a1 g8h8");
    CHECK(pos_is_repetition(&p) && p.game_history == 4);
    pos_make(&p, uci("a2a3"));
    CHECK(p.reversible == 0 && !pos_is_repetition(&p));
    pos_unmake(&p);
    CHECK(pos_is_repetition(&p));
    commit_all(&p, "a2a3");
    CHECK(p.game_history == 0 && !pos_is_repetition(&p));
    p = from_fen("4k3/8/8/8/8/8/r7/R3K3 w - - 7 9");
    commit_all(&p, "e1d1 e8e7 a1a2");
    CHECK(p.game_history == 0 && p.halfmove == 0);

    /* Entries older than an irreversible move are ignored even if they match. */
    p = from_fen("4k2r/7p/8/8/8/8/P7/R3K3 w - - 0 1");
    commit_all(&p, "a1b1 h8g8 b1a1 g8h8 a2a3");
    pos_make(&p, uci("h8g8")); pos_make(&p, uci("a1b1"));
    pos_make(&p, uci("g8h8"));
    for (int i = 0; i < p.game_history + p.ply - p.reversible; i++) p.history[i] = p.hash;
    CHECK(!pos_is_repetition(&p));
    pos_make(&p, uci("b1a1"));
    CHECK(pos_is_repetition(&p));

    /* A pass is not a move, so nothing repeats across it. */
    p = from_fen("4k3/8/8/8/8/8/8/R3K3 w - - 0 1");
    commit_all(&p, "e1d1 e8d8 d1e1 d8e8");
    pos_make(&p, uci("a1b1"));
    pos_make_null(&p);
    pos_make(&p, uci("b1a1"));
    pos_make_null(&p);
    CHECK(p.hash == from_fen("4k3/8/8/8/8/8/8/R3K3 w - - 0 1").hash);
    CHECK(!pos_is_repetition(&p));

    /* Committing from inside a line keeps the line as game history. */
    p = from_fen(START);
    pos_make(&p, uci("g1f3")); pos_make(&p, uci("g8f6")); pos_make(&p, uci("f3g1"));
    pos_commit(&p, uci("f6g8"));
    CHECK(p.ply == 0 && p.game_history == 4 && pos_is_repetition(&p));
}

/* History stays in bounds whatever the clock says, and stays correct once full. */
static void test_history_bounds(void)
{
    static const char *const CYCLE[] = { "g1f3", "g8f6", "f3g1", "f6g8" };
    static const char *const FENS[] = {
        START, "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 254 200",
    };

    for (int f = 0; f < 2; f++) {
        Position p = from_fen(FENS[f]), before;
        CHECK(p.game_history == 0 && !pos_is_repetition(&p));
        for (int i = 0; i < 600; i++) {
            pos_commit(&p, uci(CYCLE[i % 4]));
            CHECK(p.game_history == (i < 99 ? i + 1 : MAX_GAME_HISTORY));
            CHECK(pos_is_repetition(&p) == (i >= 3));
            check_consistent(&p);
        }
        CHECK(p.halfmove == 255);
        memcpy(&before, &p, sizeof before);
        for (int i = 0; i < MAX_PLY; i++) {
            pos_make(&p, uci(CYCLE[i % 4]));
            CHECK(pos_is_repetition(&p));
        }
        CHECK(p.reversible == MAX_HISTORY);
        for (int i = 0; i < MAX_PLY; i++) pos_unmake(&p);
        check_same(&p, &before);
    }

    /* A position whose only earlier copy is the oldest kept entry is found. */
    Position p = from_fen("4k3/8/8/8/8/8/8/4K3 w - - 0 1");
    for (int i = 0; i < 100; i++) pos_commit(&p, uci(i % 4 == 0 ? "e1d1" : i % 4 == 1 ? "e8d8"
                                                    : i % 4 == 2 ? "d1e1" : "d8e8"));
    for (int i = 1; i < 100; i++) p.history[i] = ~p.hash;
    CHECK(pos_is_repetition(&p));
    p.history[0] = ~p.hash;
    CHECK(!pos_is_repetition(&p));
}

static void test_perft(void)
{
    for (int i = 0; i < N_PERFT; i++) {
        Position p = from_fen(PERFT[i].fen);
        long n = perft(&p, PERFT[i].depth);
        if (n != PERFT[i].nodes) {
            fprintf(stderr, "perft %s: %ld, want %ld\n", PERFT[i].fen, n, PERFT[i].nodes);
            exit(1);
        }
    }
}

int main(void)
{
    Position p;
    test_moves_encoding();
    test_hash_keys();
    test_fen();
    test_en_passant();
    test_repetition();
    test_history_bounds();
    test_perft();
    test_random_games();
    printf("sizeof(Position) %zu: board %zu, lists %zu, undo %zu, history %zu, other %zu\n",
           sizeof p, sizeof p.board + sizeof p.slot, sizeof p.list_sq + sizeof p.list_piece,
           offsetof(Position, history) - offsetof(Position, undo_from), sizeof p.history,
           offsetof(Position, board));
    printf("test_position: ok\n");
    return 0;
}
