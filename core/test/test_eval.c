/* Evaluation tests. Nothing here depends on the seed's values beyond material
 * order, except test_centre. */
#include "moves.h"
#include "oracle.h"

#include <ctype.h>

/* The same position with the colours swapped and the board flipped. */
static void mirror_fen(const char *fen, char out[96])
{
    char board[72], side, castle[5], ep[3], clocks[16], rows[8][9];
    int r = 0, f = 0, used = 0;

    CHECK(sscanf(fen, "%71s %c %4s %2s %15[0-9 ]", board, &side, castle, ep, clocks) == 5);
    for (const char *s = board; *s; s++) {
        if (*s == '/') { rows[r++][f] = '\0'; f = 0; continue; }
        rows[r][f++] = isupper((unsigned char)*s) ? tolower((unsigned char)*s)
                                                  : toupper((unsigned char)*s);
    }
    rows[r][f] = '\0';
    CHECK(r == 7);
    for (; r >= 0; r--) used += snprintf(out + used, 96 - used, "%s%s", rows[r], r ? "/" : " ");
    for (char *s = castle; *s; s++)
        *s = isupper((unsigned char)*s) ? tolower((unsigned char)*s) : toupper((unsigned char)*s);
    if (ep[0] != '-') ep[1] = '1' + '8' - ep[1];
    snprintf(out + used, 96 - used, "%c %s %s %s", side == 'w' ? 'b' : 'w', castle, ep, clocks);
}

static int eval_fen(const char *fen)
{
    Position p = from_fen(fen);
    return eval(&p);
}

static void check_mirror(const Position *p)
{
    char fen[96], mirrored[96];

    pos_to_fen(p, fen);
    mirror_fen(fen, mirrored);
    CHECK(eval_fen(mirrored) == eval(p));
}

/* The state kept by make and unmake equals one built from scratch. */
static void check_incremental(const Position *p)
{
    Position q = *p;

    eval_reset(&q);
    CHECK(!memcmp(&q.eval, &p->eval, sizeof q.eval));
}

static void test_start(void)
{
    CHECK(eval_fen(START) == 0);
}

static void test_extra_queen(void)
{
    CHECK(eval_fen("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1") > 600);
    CHECK(eval_fen("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR b KQkq - 0 1") < -600);
}

/* Nine queens and the other pieces are worth over 10000. */
static void test_saturation(void)
{
    static const char *const FEN = "R6R/3Q4/1Q4Q1/4Q3/2Q4Q/Q4Q2/pp1Q4/kBNN1KB1 w - - 0 1";
    char mirrored[96], black_to_move[96];

    CHECK(eval_fen(FEN) == 10000);
    mirror_fen(FEN, mirrored);
    CHECK(eval_fen(mirrored) == 10000);

    /* The same seen by the bare king. */
    strcpy(black_to_move, "4k3/8/8/8/8/8/QQQQQRBN/QQQQKBNR b - - 0 1");
    CHECK(eval_fen(black_to_move) == -10000);
    mirror_fen(black_to_move, mirrored);
    CHECK(eval_fen(mirrored) == -10000);
}

/* A centre bonus of 0 to 20, the same seen from any side of the board. */
static void test_centre(void)
{
    Position p;
    int on[128];

    memset(&p, 0, sizeof p);
    for (int sq = 0; sq < 128; sq++) {
        if (OFF_BOARD(sq)) continue;
        eval_piece(&p, KNIGHT, sq, 1);
        on[sq] = eval(&p);
        eval_piece(&p, KNIGHT, sq, -1);
        CHECK(eval(&p) == 0);
        CHECK(on[sq] >= 300 && on[sq] <= 320);
    }
    for (int sq = 0; sq < 128; sq++)
        if (!OFF_BOARD(sq)) CHECK(on[sq] == on[sq ^ 0x07] && on[sq] == on[sq ^ 0x70]);
    CHECK(on[0x00] == 300 && on[0x33] == 320);
}

/* The king gets no centre bonus: walking it in would skew the first training data. */
static void test_king_square(void)
{
    CHECK(eval_fen("4k3/8/8/8/8/8/8/K7 w - - 0 1") == eval_fen("4k3/8/8/8/3K4/8/8/8 w - - 0 1"));
    CHECK(eval_fen("k7/8/8/8/8/8/8/4K3 b - - 0 1") == eval_fen("8/8/8/3k4/8/8/8/4K3 b - - 0 1"));
    CHECK(eval_fen("4k3/8/8/8/3N4/8/8/4K3 w - - 0 1") > eval_fen("4k3/8/8/8/8/8/8/N3K3 w - - 0 1"));
}

static void test_random_games(void)
{
    int plies = 0, captures = 0, ep = 0, castles = 0, promotions = 0;

    for (int game = 0; game < 1000; game++) {
        Position p = from_fen(PERFT[game & 1 ? game / 2 % N_PERFT : 0].fen);

        for (int i = 0; i < 120; i++, plies++) {
            Move moves[MAX_MOVES], legal[MAX_MOVES], m;
            int n = gen_captures(&p, moves), n_legal = 0;

            n += gen_quiets(&p, moves + n);
            for (int j = 0; j < n; j++) {
                Position before = p;
                if (!move_legal(&p, moves[j])) continue;
                legal[n_legal++] = moves[j];
                pos_make(&p, moves[j]);
                check_incremental(&p);
                pos_unmake(&p);
                check_same(&p, &before);
            }
            if (!n_legal) break;
            m = legal[rnd(n_legal)];
            for (int j = 0; j < n_legal; j++)   /* rare by chance, so always taken */
                if (PIECE_TYPE(p.board[move_from(legal[j])]) == PAWN && move_to(legal[j]) == p.ep)
                    m = legal[j];

            uint8_t type = PIECE_TYPE(p.board[move_from(m)]);
            captures += p.board[move_to(m)] != EMPTY;
            ep += type == PAWN && move_to(m) == p.ep;
            castles += type == KING && abs(move_to(m) - move_from(m)) == 2;
            promotions += type == PAWN && (move_to(m) >> 4) % 7 == 0;

            pos_make_null(&p);
            check_incremental(&p);
            pos_unmake_null(&p);
            pos_commit(&p, m);
            check_incremental(&p);
            check_mirror(&p);
        }
    }
    printf("eval games: %d plies, %d captures, %d en passant, %d castles, %d promotions\n",
           plies, captures, ep, castles, promotions);
    CHECK(captures > 50 && ep > 50 && castles > 50 && promotions > 50);
}

int main(void)
{
    test_start();
    test_extra_queen();
    test_saturation();
    test_centre();
    test_king_square();
    test_random_games();
    printf("test_eval: ok\n");
    return 0;
}
