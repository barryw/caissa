/* Evaluation tests: it is near 0 at the start, a queen is worth over 600, colours are treated alike, the
 * state that make and unmake keep is exact, and the network does what eval_curve.c says. */
#include "moves.h"
#include "oracle.h"
#include "search.h"
#include "curve_weights.h"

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
    printf("start: %d\n", eval_fen(START));
    CHECK(abs(eval_fen(START)) <= 100);
}

static void test_extra_queen(void)
{
    CHECK(eval_fen("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1") > 600);
    CHECK(eval_fen("rnb1kbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR b KQkq - 0 1") < -600);
}

/* What the 6502 code takes for granted: bytes, and for the units with half a table that nothing
 * below 0 counts. And no sum leaves 16 bits, whatever the order of its additions: a side never has more
 * than a king and 15 other pieces, also halfway through a move or a reset. Each is taken at the greatest
 * weight that any piece and square give it, or at 0 when that adds nothing. */
static void test_curve_bounds(void)
{
    enum { OTHERS = 5 * 64 };
    int widest = 0, output = abs(OUTPUT_BIAS);

    CHECK(sizeof WEIGHT + sizeof BIAS + sizeof WHOLE + sizeof HALF + sizeof SIGN
          + sizeof OUTPUT_BIAS <= 8192);
    for (int unit = 0; unit < 8; unit++) {
        const uint8_t *table = unit < 4 ? WHOLE[unit] : HALF[unit - 4];
        int least = unit < 4 ? 255 : 0, most = 0;

        for (int direction = 1; direction >= -1; direction -= 2) {
            int total = abs(BIAS[unit]);
            for (int owner = 0; owner < 2; owner++) {
                int other = 0, king = 0;
                for (int i = 0; i < 6 * 64; i++) {
                    int w = WEIGHT[owner * 6 * 64 + i][unit] * direction;
                    int *greatest = i < OTHERS ? &other : &king;
                    if (w > *greatest) *greatest = w;
                }
                total += king + 15 * other;
            }
            if (total > widest) widest = total;
        }
        for (int i = 0; i < (unit < 4 ? 256 : 128); i++) {
            if (table[i] > most) most = table[i];
            if (table[i] < least) least = table[i];
        }
        output += most - least;
        CHECK(SIGN[unit] == 1 || SIGN[unit] == -1);
        if (unit >= 4) CHECK(table[0] == 0);
    }
    printf("curve: accumulators within %d, output sum within %d\n", widest, output);
    CHECK(widest <= INT16_MAX);
    CHECK(output <= 10000);
}

/* The output on sums that no position gives. */
static void test_curve_output(void)
{
    static const int16_t VALUE[] = { INT16_MIN, -129, -128, -1, 0, 1, 126, 127, 128, INT16_MAX };
    Position p = from_fen(START);

    for (int round = 0; round < 20000; round++) {
        int sum = OUTPUT_BIAS;
        p.side = round & 1;
        for (int i = 0; i < 16; i++) {
            int unit = i % 8, x = VALUE[rnd(10)], least = unit < 4 ? -128 : 0;
            p.eval.sum[i < 8 ? p.side : p.side ^ 1][unit] = x;
            x = x < least ? least : x > 127 ? 127 : x;
            x = unit < 4 ? WHOLE[unit][x & 0xFF] : HALF[unit - 4][x];
            sum += (i < 8 ? 1 : -1) * SIGN[unit] * x;
        }
        CHECK(eval(&p) == sum);
    }
}

/* A side whose king stands on the files a to d sees the board with its files exchanged. It is
 * the root that decides, and nothing in the search changes it. */
static void test_king_half(void)
{
    static const char *const PAIR[][2] = {
        { "3k4/pp3p2/2n5/8/4P3/5N2/PPP5/2K4R w - - 0 1", "4k3/2p3pp/5n2/8/3P4/2N5/5PPP/R4K2 w - - 0 1" },
        { "3k4/pp3p2/2n5/8/4P3/5N2/PPP5/5K1R b - - 0 1", "4k3/2p3pp/5n2/8/3P4/2N5/5PPP/R1K5 b - - 0 1" },
    };
    Position p, before;
    Limits limits = { .depth = 1 };
    Result result;

    for (size_t i = 0; i < sizeof PAIR / sizeof *PAIR; i++)
        CHECK(eval_fen(PAIR[i][0]) == eval_fen(PAIR[i][1]));

    before = p = from_fen("4k3/pp3p2/2n5/8/4P3/5N2/PPP5/3K3R w - - 0 1");
    pos_make(&p, move_new(0x03, 0x04, 0));
    check_incremental(&p);
    CHECK(!memcmp(p.eval.flip, before.eval.flip, sizeof p.eval.flip));
    pos_unmake(&p);
    check_same(&p, &before);

    pos_commit(&p, move_new(0x03, 0x04, 0));
    search(&p, &limits, &result);
    CHECK(memcmp(p.eval.flip, before.eval.flip, sizeof p.eval.flip));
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
            eval_root(&p);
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
    test_curve_bounds();
    test_curve_output();
    test_king_half();
    test_random_games();
    printf("test_eval: ok\n");
    return 0;
}
